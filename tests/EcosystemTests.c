// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "compiler.h"
#include "parser.h"
#include "pkg.h"
#include "pkg_internal.h"
#include "cap_sandbox.h"
#include "opcode.h"
#include "prelude.h"
#include "crypto_internal.h"
#include "secret_taint.h"
#include "vm.h"
#include "sec_workbench.h"
#include "sec_re.h"
#include "sec_proto.h"
#include "crdt_fabric.h"
#include "dp_privacy.h"
#include "hot_upgrade.h"
#include "time_travel.h"
#include "zkvm_prover.h"
#include "zk_pq_auth.h"
#include <math.h>
#ifndef _WIN32
#include <pthread.h>
#endif
#include "vm_stdlib.h"
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

char *gProgramName = "ecosystem_tests";

static int g_pass_count = 0;
static int g_fail_count = 0;

static int FileContainsText(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL;
}

static int RunPublishCapturedExpectFail(const char *log_path, int *no_success_msg) {
    *no_success_msg = 0;
    fflush(stdout);
#ifdef _WIN32
    int saved_fd = _dup(_fileno(stdout));
#else
    int saved_fd = dup(STDOUT_FILENO);
#endif
    FILE *redir = freopen(log_path, "wb", stdout);
    int rc = PkgPublishTo(NULL);
    fflush(stdout);
    if (saved_fd >= 0) {
#ifdef _WIN32
        _dup2(saved_fd, _fileno(stdout));
        _close(saved_fd);
#else
        dup2(saved_fd, STDOUT_FILENO);
        close(saved_fd);
#endif
        clearerr(stdout);
    }
    if (redir) {
        int has_ok = FileContainsText(log_path, "Package published successfully.");
        int has_reg = FileContainsText(log_path, "Local registry:");
        *no_success_msg = (!has_ok && !has_reg);
        remove(log_path);
    }
    return rc != 0;
}

static void assert_compile_success(const char *test_name, const char *source) {
    int parseError = 0;
    Node *ast = Parse(source, &parseError);
    if (parseError || !ast) {
        printf("FAIL: [%s] Parse failed unexpectedly\n", test_name);
        g_fail_count++;
        if (ast) NodeFree(ast);
        return;
    }
    Compiler *c = CompNew();
    int ok = CompCompile(c, ast);
    NodeFree(ast);
    CompFree(c);
    if (ok) {
        printf("PASS: [%s] (Compiled cleanly)\n", test_name);
        g_pass_count++;
    } else {
        printf("FAIL: [%s] Expected clean compilation, but compile error occurred\n", test_name);
        g_fail_count++;
    }
}

static int eco_compile_src(const char *src, const char *out_aksb) {
    int pe = 0;
    Compiler *c = CompNew();
    if (!c) return 0;
    int si = gImmutableByDefault, st = gTypeCheckingEnabled, sb = gBorrowCheckerEnabled;
    gImmutableByDefault = 0;
    gTypeCheckingEnabled = 0;
    gBorrowCheckerEnabled = 0;
    Node *pre = Parse(AKSPRELUDE, &pe);
    if (pe || !pre) {
        if (pre) NodeFree(pre);
        CompFree(c);
        gImmutableByDefault = si; gTypeCheckingEnabled = st; gBorrowCheckerEnabled = sb;
        return 0;
    }
    c->is_prelude_compile = 1;
    int pre_ok = CompCompile(c, pre);
    c->is_prelude_compile = 0;
    NodeFree(pre);
    if (!pre_ok) {
        CompFree(c);
        gImmutableByDefault = si; gTypeCheckingEnabled = st; gBorrowCheckerEnabled = sb;
        return 0;
    }
    if (c->fns[0]->chunk.count > 0 &&
        c->fns[0]->chunk.code[c->fns[0]->chunk.count - 1] == OPHALT) {
        c->fns[0]->chunk.count--;
    }
    gImmutableByDefault = si; gTypeCheckingEnabled = st; gBorrowCheckerEnabled = sb;
    Node *ast = Parse(src, &pe);
    if (pe || !ast) {
        if (ast) NodeFree(ast);
        CompFree(c);
        return 0;
    }
    int ok = CompCompile(c, ast);
    NodeFree(ast);
    if (ok && out_aksb) {
        ok = CompWrt(c, out_aksb);
    }
    CompFree(c);
    return ok;
}

static int eco_run_bin(const char *bin_path) {
    VM *vm = VMNew();
    if (!vm) return 0;
    int ok = VMLoad(vm, bin_path);
    if (ok) ok = VMRun(vm);
    VMFree(vm);
    return ok ? 1 : 0;
}

static int eco_run_src(const char *src) {
    if (!eco_compile_src(src, "eco_tmp_m1.aksb")) return 0;
    int ok = eco_run_bin("eco_tmp_m1.aksb");
    remove("eco_tmp_m1.aksb");
    return ok;
}

static void eco_reset_sec(void) {
    gLockdownMode = 0;
    gCapAllowMask = AKS_CAP_ALL;
    gStrictSecrets = 0;
    gRequireSignedBytecode = 0;
    gVerifyPubkeySet = 0;
    memset(gVerifyPubkey, 0, sizeof(gVerifyPubkey));
}


typedef struct {
  SOCKET listen_sock;
  int port;
  int max_conns;
} EcoLoopSrv;

#ifdef _WIN32
static DWORD WINAPI EcoLoopThread(LPVOID arg)
#else
static void *EcoLoopThread(void *arg)
#endif
{
  EcoLoopSrv *srv = (EcoLoopSrv *)arg;
  for (int i = 0; i < srv->max_conns; i++) {
    struct sockaddr_in cli;
    socklen_t clen = (socklen_t)sizeof(cli);
    SOCKET cs = accept(srv->listen_sock, (struct sockaddr *)&cli, &clen);
    if (cs == INVALID_SOCKET) break;
    char req[512];
    int nr = recv(cs, req, sizeof(req) - 1, 0);
    if (nr > 0) {
      const char *resp = "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nPONG";
      send(cs, resp, (int)strlen(resp), 0);
    } else {
      const char *banner = "AKS-BANNER\r\n";
      send(cs, banner, (int)strlen(banner), 0);
    }
    closesocket(cs);
  }
  closesocket(srv->listen_sock);
#ifdef _WIN32
  return 0;
#else
  return NULL;
#endif
}

static int EcoStartLoopback(EcoLoopSrv *srv, int max_conns) {
#ifdef _WIN32
  WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
#endif
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) return 0;
  int opt = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
  struct sockaddr_in sin;
  memset(&sin, 0, sizeof(sin));
  sin.sin_family = AF_INET;
  sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sin.sin_port = 0;
  if (bind(s, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(s, 8) != 0) {
    closesocket(s);
    return 0;
  }
  socklen_t sl = (socklen_t)sizeof(sin);
  if (getsockname(s, (struct sockaddr *)&sin, &sl) != 0) {
    closesocket(s);
    return 0;
  }
  srv->listen_sock = s;
  srv->port = (int)ntohs(sin.sin_port);
  srv->max_conns = max_conns;
  return 1;
}

int main(void) {
    printf("Running Ecosystem & Package Manager C Unit Tests\n\n");

    /* Run PkgInit / PkgAdd / Keygen / SBOM inside an isolated temp dir so the repo root stays clean */
    {
        char init_orig_cwd[1024] = "";
        int init_ch_ok = 0;
        PkgRemoveDirRecursive("eco_init_tmp");
        PkgMkDirp("eco_init_tmp");
#ifdef _WIN32
        if (_getcwd(init_orig_cwd, sizeof(init_orig_cwd)) != NULL)
            init_ch_ok = (_chdir("eco_init_tmp") == 0);
#else
        if (getcwd(init_orig_cwd, sizeof(init_orig_cwd)) != NULL)
            init_ch_ok = (chdir("eco_init_tmp") == 0);
#endif

        // & 5.2 Package Manager & Registry Initialization
        int res_init = PkgInit(".");
        if (res_init == 0) {
            printf("PASS: [aks-pkg init & manifest generation]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [aks-pkg init]\n");
            g_fail_count++;
        }

        int res_add = PkgAdd("aks-http@1.0.0-alpha");
        if (res_add == 0) {
            printf("PASS: [aks-pkg add with semantic versioning]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [aks-pkg add]\n");
            g_fail_count++;
        }

        // Security & Supply Chain (Keygen, Sign, Verify, SBOM)
        int res_key = PkgKeygen("test_sec_key");
        if (res_key == 0) {
            printf("PASS: [Package Security: Ed25519 Keygen]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Package Security: Keygen]\n");
            g_fail_count++;
        }

        int res_sbom = PkgExportSbom("test_sbom.json");
        if (res_sbom == 0) {
            printf("PASS: [Supply Chain: CycloneDX SBOM Export]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Supply Chain: SBOM Export]\n");
            g_fail_count++;
        }

        if (init_ch_ok) {
#ifdef _WIN32
            if (_chdir(init_orig_cwd) == 0)
                PkgRemoveDirRecursive("eco_init_tmp");
#else
            if (chdir(init_orig_cwd) == 0)
                PkgRemoveDirRecursive("eco_init_tmp");
#endif
        } else {
            PkgRemoveDirRecursive("eco_init_tmp");
        }
    }

    // SemVer constraint solver verification (^, ~, >=, <, ranges, 0.x semantics)
    int sv_ok =
        PkgVersionSatisfies("1.4.2", "^1.2.3") &&
        !PkgVersionSatisfies("2.0.0", "^1.2.3") &&
        !PkgVersionSatisfies("1.1.9", "^1.2.3") &&
        PkgVersionSatisfies("0.2.5", "^0.2.3") &&
        !PkgVersionSatisfies("0.3.0", "^0.2.3") &&
        PkgVersionSatisfies("0.0.3", "^0.0.3") &&
        !PkgVersionSatisfies("0.0.4", "^0.0.3") &&
        PkgVersionSatisfies("1.2.9", "~1.2.3") &&
        !PkgVersionSatisfies("1.3.0", "~1.2.3") &&
        PkgVersionSatisfies("1.5.0", ">=1.0.0 <2.0.0") &&
        !PkgVersionSatisfies("2.0.0", ">=1.0.0 <2.0.0") &&
        PkgVersionSatisfies("1.8.0", "1.x") &&
        !PkgVersionSatisfies("1.2.3", ">=1.0.0 !=1.2.3");
    if (sv_ok) {
        printf("PASS: [SemVer Constraint Solver (^, ~, ranges, 0.y.z)]\n");
        g_pass_count++;
    } else {
        printf("FAIL: [SemVer Constraint Solver]\n");
        g_fail_count++;
    }

    // First-Party Libraries (aks-async, aks-http, aks-web, aks-db, aks-cli)
    assert_compile_success("aks-async & aks-http first-party library integration",
        "fn test_first_party() {\n"
        "    let res = http_get(\"http://localhost:8080/\");\n"
        "    let db = sqlite_open(\":memory:\");\n"
        "}\n"
        "fn main() { test_first_party(); } main();\n");

    // Package extraction confinement & write-error propagation
    {
        const char *bdir = "pkg_sec_src_tmp";
        const char *bpkg = "pkg_sec_bundle.akspkg";
        const char *dest_ok = "pkg_sec_dest_ok";
        const char *dest_block = "pkg_sec_dest_block";
        const char *dest_sym = "pkg_sec_dest_sym";
        const char *outside_dir = "pkg_sec_outside";

#ifdef _WIN32
        _mkdir(bdir);
        _mkdir("pkg_sec_src_tmp\\src");
        _mkdir("pkg_sec_src_tmp\\src\\nested");
        _mkdir(outside_dir);
#else
        mkdir(bdir, 0755);
        mkdir("pkg_sec_src_tmp/src", 0755);
        mkdir("pkg_sec_src_tmp/src/nested", 0755);
        mkdir(outside_dir, 0755);
#endif
        FILE *f1 = fopen("pkg_sec_src_tmp/aks.json", "wb");
        if (f1) { fputs("{\"name\":\"sec\",\"version\":\"1.0.0\"}\n", f1); fclose(f1); }
        FILE *f2 = fopen("pkg_sec_src_tmp/src/nested/mod.aks", "wb");
        if (f2) { fputs("fn ok() { return 1; }\n", f2); fclose(f2); }

        char sha[65] = {0};
        int bundled = PkgCreateBundle(bdir, "src/nested/mod.aks", bpkg, sha);
        int ok_nested = bundled && PkgExtractBundle(bpkg, dest_ok, NULL);
        FILE *chk_ok = fopen("pkg_sec_dest_ok/src/nested/mod.aks", "rb");
        int has_nested = chk_ok != NULL;
        if (chk_ok) fclose(chk_ok);

        /* Write failure must return 0 and roll back partial files */
#ifdef _WIN32
        _mkdir(dest_block);
#else
        mkdir(dest_block, 0755);
#endif
        FILE *blocker = fopen("pkg_sec_dest_block/src", "wb");
        if (blocker) { fputs("blocking_regular_file", blocker); fclose(blocker); }
        int fail_blocked = !PkgExtractBundle(bpkg, dest_block, NULL);
        FILE *stale = fopen("pkg_sec_dest_block/aks.json", "rb");
        int cleaned_partial = (stale == NULL);
        if (stale) fclose(stale);

        /* Symlink / Reparse-point escape must fail cleanly and never write outside */
#ifdef _WIN32
        _mkdir(dest_sym);
        int sym_created = (system("cmd /c mklink /J pkg_sec_dest_sym\\src pkg_sec_outside >nul 2>nul") == 0);
#else
        mkdir(dest_sym, 0755);
        int sym_created = (symlink("../pkg_sec_outside", "pkg_sec_dest_sym/src") == 0);
#endif
        int sym_blocked = 1;
        int outside_untouched = 1;
        if (sym_created) {
            sym_blocked = !PkgExtractBundle(bpkg, dest_sym, NULL);
            FILE *esc = fopen("pkg_sec_outside/nested/mod.aks", "rb");
            outside_untouched = (esc == NULL);
            if (esc) fclose(esc);
        }

        /* Cleanup all temporary test artifacts */
        remove("pkg_sec_dest_ok/src/nested/mod.aks");
        remove("pkg_sec_dest_ok/aks.json");
        remove("pkg_sec_dest_block/src");
        remove("pkg_sec_dest_block/aks.json");
        remove("pkg_sec_dest_sym/aks.json");
        remove("pkg_sec_src_tmp/src/nested/mod.aks");
        remove("pkg_sec_src_tmp/aks.json");
        remove(bpkg);
#ifdef _WIN32
        _rmdir("pkg_sec_dest_ok\\src\\nested");
        _rmdir("pkg_sec_dest_ok\\src");
        _rmdir(dest_ok);
        _rmdir(dest_block);
        _rmdir("pkg_sec_dest_sym\\src");
        _rmdir(dest_sym);
        _rmdir(outside_dir);
        _rmdir("pkg_sec_src_tmp\\src\\nested");
        _rmdir("pkg_sec_src_tmp\\src");
        _rmdir(bdir);
#else
        rmdir("pkg_sec_dest_ok/src/nested");
        rmdir("pkg_sec_dest_ok/src");
        rmdir(dest_ok);
        rmdir(dest_block);
        unlink("pkg_sec_dest_sym/src");
        rmdir(dest_sym);
        rmdir(outside_dir);
        rmdir("pkg_sec_src_tmp/src/nested");
        rmdir("pkg_sec_src_tmp/src");
        rmdir(bdir);
#endif

        if (ok_nested && has_nested && fail_blocked && cleaned_partial &&
            sym_created && sym_blocked && outside_untouched) {
            printf("PASS: [PkgExtractBundle nested confinement, symlink/junction escape block & error propagation]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [PkgExtractBundle confinement: ok_nested=%d has_nested=%d fail_blocked=%d cleaned_partial=%d sym_created=%d sym_blocked=%d outside=%d]\n",
                   ok_nested, has_nested, fail_blocked, cleaned_partial, sym_created, sym_blocked, outside_untouched);
            g_fail_count++;
        }
    }

    /* Rollback must preserve pre-existing overwritten files instead of deleting them */
    {
        const char *bdir = "pkg_keep_src";
        const char *bpkg = "pkg_keep.akspkg";
        const char *dest_keep = "pkg_keep_dest";
#ifdef _WIN32
        _mkdir(bdir);
        _mkdir("pkg_keep_src\\src");
        _mkdir(dest_keep);
#else
        mkdir(bdir, 0755);
        mkdir("pkg_keep_src/src", 0755);
        mkdir(dest_keep, 0755);
#endif
        FILE *s1 = fopen("pkg_keep_src/aks.json", "wb");
        if (s1) { fputs("{\"name\":\"new\",\"version\":\"2.0.0\"}\n", s1); fclose(s1); }
        FILE *s2 = fopen("pkg_keep_src/src/app.aks", "wb");
        if (s2) { fputs("print(1);\n", s2); fclose(s2); }

        FILE *k1 = fopen("pkg_keep_dest/aks.json", "wb");
        if (k1) { fputs("PRE_EXISTING_MANIFEST", k1); fclose(k1); }
        FILE *k2 = fopen("pkg_keep_dest/extra.txt", "wb");
        if (k2) { fputs("UNRELATED_DATA", k2); fclose(k2); }
        FILE *blk = fopen("pkg_keep_dest/src", "wb");
        if (blk) { fputs("blocker_file", blk); fclose(blk); }

        int bundled = PkgCreateBundle(bdir, "src/app.aks", bpkg, NULL);
        int failed_ext = bundled && !PkgExtractBundle(bpkg, dest_keep, NULL);

        char buf1[64] = {0}, buf2[64] = {0};
        FILE *r1 = fopen("pkg_keep_dest/aks.json", "rb");
        if (r1) { size_t n = fread(buf1, 1, sizeof(buf1) - 1, r1); buf1[n] = '\0'; fclose(r1); }
        FILE *r2 = fopen("pkg_keep_dest/extra.txt", "rb");
        if (r2) { size_t n = fread(buf2, 1, sizeof(buf2) - 1, r2); buf2[n] = '\0'; fclose(r2); }

        remove("pkg_keep_dest/aks.json");
        remove("pkg_keep_dest/extra.txt");
        remove("pkg_keep_dest/src");
        remove("pkg_keep_src/src/app.aks");
        remove("pkg_keep_src/aks.json");
        remove(bpkg);
#ifdef _WIN32
        _rmdir(dest_keep);
        _rmdir("pkg_keep_src\\src");
        _rmdir(bdir);
#else
        rmdir(dest_keep);
        rmdir("pkg_keep_src/src");
        rmdir(bdir);
#endif
        if (failed_ext &&
            strcmp(buf1, "PRE_EXISTING_MANIFEST") == 0 &&
            strcmp(buf2, "UNRELATED_DATA") == 0) {
            printf("PASS: [PkgExtractBundle rollback restores pre-existing overwritten files safely]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [PkgExtractBundle rollback lost pre-existing data: failed_ext=%d buf1='%s' buf2='%s']\n",
                   failed_ext, buf1, buf2);
            g_fail_count++;
        }
    }

    /* PkgCreateBundle rejects symlinks/reparse points, escaping entrypoints & cleans failed outputs */
    {
        const char *bdir = "pkg_pack_sec";
        const char *out_dir = "pkg_pack_outside";
        const char *out_pkg = "pkg_pack_bad.akspkg";
        const char *missing_pkg = "pkg_pack_missing.akspkg";
#ifdef _WIN32
        _mkdir(bdir);
        _mkdir("pkg_pack_sec\\src");
        _mkdir(out_dir);
#else
        mkdir(bdir, 0755);
        mkdir("pkg_pack_sec/src", 0755);
        mkdir(out_dir, 0755);
#endif
        FILE *f_ext = fopen("pkg_pack_outside/secret.aks", "wb");
        if (f_ext) { fputs("let secret = 1;\n", f_ext); fclose(f_ext); }
        FILE *f_m = fopen("pkg_pack_sec/aks.json", "wb");
        if (f_m) { fputs("{\"name\":\"packsec\",\"version\":\"1.0.0\"}\n", f_m); fclose(f_m); }
        FILE *f_s = fopen("pkg_pack_sec/src/main.aks", "wb");
        if (f_s) { fputs("print(1);\n", f_s); fclose(f_s); }

#ifdef _WIN32
        int link_ok = (system("cmd /c mklink /J pkg_pack_sec\\src\\esc pkg_pack_outside >nul 2>nul") == 0);
#else
        int link_ok = (symlink("../../pkg_pack_outside/secret.aks", "pkg_pack_sec/src/esc.aks") == 0);
#endif
        int sym_rejected = link_ok && !PkgCreateBundle(bdir, "src/main.aks", out_pkg, NULL);
        FILE *chk_bad = fopen(out_pkg, "rb");
        int cleaned_sym_pkg = (chk_bad == NULL);
        if (chk_bad) fclose(chk_bad);

        /* Remove symlink/junction so directory itself is clean, test missing entrypoint failure cleanup */
#ifdef _WIN32
        _rmdir("pkg_pack_sec\\src\\esc");
#else
        unlink("pkg_pack_sec/src/esc.aks");
#endif
        int trav_rejected = !PkgCreateBundle(bdir, "../pkg_pack_outside/secret.aks", missing_pkg, NULL);
        char deep_entry[512];
        size_t dp = 0;
        for (int s = 0; s < 65 && dp + 3 < sizeof(deep_entry); s++) {
            deep_entry[dp++] = 'a';
            deep_entry[dp++] = '/';
        }
        snprintf(deep_entry + dp, sizeof(deep_entry) - dp, "f.aks");
        int deep_pack_rejected = !PkgCreateBundle(bdir, deep_entry, missing_pkg, NULL);
        /* Forged SHA-256-valid bundle with 66 segments (>64 limit) must fail extraction without truncation */
        const char *deep_bundle = "pkg_pack_deep65.akspkg";
        const char *deep_dest = "pkg_pack_deep_dest";
        int deep_ext_rejected = 0;
        {
            char body[1024];
            int blen = snprintf(body, sizeof(body), "AKSPKG1\nFILE %s\n2\nhi\n", deep_entry);
            FILE *df = (blen > 0) ? fopen(deep_bundle, "wb") : NULL;
            if (df) {
                PKGSHA256CTX dsha;
                PkgSha256Init(&dsha);
                PkgSha256Update(&dsha, (const uint8_t *)body, (size_t)blen);
                uint8_t ddig[32];
                PkgSha256Final(&dsha, ddig);
                char dhex[65];
                for (int hi = 0; hi < 32; hi++) sprintf(dhex + hi * 2, "%02x", ddig[hi]);
                dhex[64] = '\0';
                fwrite(body, 1, (size_t)blen, df);
                fprintf(df, "SHA256 %s\n", dhex);
                fclose(df);
                deep_ext_rejected = !PkgExtractBundle(deep_bundle, deep_dest, NULL);
                remove(deep_bundle);
#ifdef _WIN32
                _rmdir(deep_dest);
#else
                rmdir(deep_dest);
#endif
            }
        }
        int miss_rejected = !PkgCreateBundle(bdir, "nonexistent_entry.aks", missing_pkg, NULL);
        FILE *chk_miss = fopen(missing_pkg, "rb");
        int cleaned_miss_pkg = (chk_miss == NULL);
        if (chk_miss) fclose(chk_miss);

        remove("pkg_pack_sec/src/main.aks");
        remove("pkg_pack_sec/aks.json");
        remove("pkg_pack_outside/secret.aks");
        remove(out_pkg);
        remove(missing_pkg);
#ifdef _WIN32
        _rmdir("pkg_pack_sec\\src");
        _rmdir(bdir);
        _rmdir(out_dir);
#else
        rmdir("pkg_pack_sec/src");
        rmdir(bdir);
        rmdir(out_dir);
#endif
        if (link_ok && sym_rejected && cleaned_sym_pkg &&
            trav_rejected && deep_pack_rejected && deep_ext_rejected && miss_rejected && cleaned_miss_pkg) {
            printf("PASS: [PkgCreateBundle rejects symlinks/reparse points & missing entries with cleanup]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [PkgCreateBundle hardening: link=%d sym_rej=%d clean_sym=%d trav=%d deep=%d deep_ext=%d miss=%d clean_miss=%d]\n",
                   link_ok, sym_rejected, cleaned_sym_pkg, trav_rejected, deep_pack_rejected, deep_ext_rejected, miss_rejected, cleaned_miss_pkg);
            g_fail_count++;
        }
    }

    /* PkgCopyFile, PkgCopyDirRecursive & PkgPublishTo failure propagation */
    {
        PkgRemoveDirRecursive("pkg_cp_src");
        PkgRemoveDirRecursive("pkg_cp_dst");
        PkgRemoveDirRecursive("pkg_pub_src");
        PkgRemoveDirRecursive("pkg_pub_reg");
        remove("pkg_cp_blk");

        PkgMkDirp("pkg_cp_src/sub");
        FILE *f = fopen("pkg_cp_src/sub/hello.aks", "wb");
        if (f) {
            fputs("let x = 42;\n", f);
            fclose(f);
        }
        /* Regular file blocking parent/child directory creation */
        FILE *bf = fopen("pkg_cp_blk", "wb");
        if (bf) {
            fputs("block", bf);
            fclose(bf);
        }

        int cf_missing = !PkgCopyFile("pkg_cp_src/does_not_exist.aks", "pkg_cp_dst/miss.aks");
        int cf_dir_src = !PkgCopyFile("pkg_cp_src/sub", "pkg_cp_dst/dir_as_file.aks");
        int cf_blk_dst = !PkgCopyFile("pkg_cp_src/sub/hello.aks", "pkg_cp_blk/out.aks");
        int cf_ok = PkgCopyFile("pkg_cp_src/sub/hello.aks", "pkg_cp_dst/sub/hello.aks");
        FILE *cf_chk = fopen("pkg_cp_dst/sub/hello.aks", "rb");
        int cf_exists = (cf_chk != NULL);
        if (cf_chk) fclose(cf_chk);

        /* Child failure propagation in PkgCopyDirRecursive (blocked destination subdir) */
        PkgMkDirp("pkg_cp_dst_blk");
        FILE *sub_blk = fopen("pkg_cp_dst_blk/sub", "wb");
        if (sub_blk) {
            fputs("file_not_dir", sub_blk);
            fclose(sub_blk);
        }
        int cd_missing = !PkgCopyDirRecursive("pkg_cp_nonexistent_dir", "pkg_cp_dst_none");
        int cd_child_fail = !PkgCopyDirRecursive("pkg_cp_src", "pkg_cp_dst_blk");
        int cd_ok = PkgCopyDirRecursive("pkg_cp_src", "pkg_cp_dst2");

        /* PkgPublishTo error propagation and cleanup on local publish failures */
        char orig_cwd[1024] = "";
        char abs_reg[1280] = "";
#ifdef _WIN32
        int cwd_ok = (_getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
#else
        int cwd_ok = (getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
#endif
        int pub_bad_entry_fail = 0;
        int pub_bad_entry_clean = 0;
        int pub_bad_src_fail = 0;
        int pub_bad_name_fail = 0;
        int pub_ok = 0;
        int pub_bundle_ok = 0;

        if (cwd_ok) {
            PkgMkDirp("pkg_pub_reg");
            snprintf(abs_reg, sizeof(abs_reg), "%s/pkg_pub_reg", orig_cwd);
#ifdef _WIN32
            _putenv_s("AKS_REGISTRY_DIR", abs_reg);
#else
            setenv("AKS_REGISTRY_DIR", abs_reg, 1);
#endif
            PkgMkDirp("pkg_pub_src/src/sub");
            FILE *sf = fopen("pkg_pub_src/src/sub/helper.aks", "wb");
            if (sf) {
                fputs("fn helper() -> int { return 7; }\n", sf);
                fclose(sf);
            }
            FILE *mf = fopen("pkg_pub_src/src/main.aks", "wb");
            if (mf) {
                fputs("print(7);\n", mf);
                fclose(mf);
            }
            FILE *jm = fopen("pkg_pub_src/aks.json", "wb");
            if (jm) {
                fputs("{\n  \"name\": \"pubtest\",\n  \"version\": \"1.0.0\",\n  \"entrypoint\": \"src/missing.aks\"\n}\n", jm);
                fclose(jm);
            }

#ifdef _WIN32
            int ch_ok = (_chdir("pkg_pub_src") == 0);
#else
            int ch_ok = (chdir("pkg_pub_src") == 0);
#endif
            if (ch_ok) {
                /* 1) Missing entrypoint must fail PkgPublishTo and remove partial destdir */
                pub_bad_entry_fail = (PkgPublishTo(NULL) != 0);
                char check_manifest[1536];
                snprintf(check_manifest, sizeof(check_manifest), "%s/pubtest/1.0.0/aks.json", abs_reg);
                FILE *cm = fopen(check_manifest, "rb");
                pub_bad_entry_clean = (cm == NULL);
                if (cm) fclose(cm);

                /* 2) Unsafe package name must fail PkgPublishTo */
                FILE *jb = fopen("aks.json", "wb");
                if (jb) {
                    fputs("{\n  \"name\": \"../evil\",\n  \"version\": \"1.0.0\",\n  \"entrypoint\": \"src/main.aks\"\n}\n", jb);
                    fclose(jb);
                }
                pub_bad_name_fail = (PkgPublishTo(NULL) != 0);

                /* 3) Symlink/reparse point inside src/ must propagate child error through PkgCopyDirRecursive */
                FILE *jg = fopen("aks.json", "wb");
                if (jg) {
                    fputs("{\n  \"name\": \"pubtest\",\n  \"version\": \"1.0.0\",\n  \"entrypoint\": \"src/main.aks\"\n}\n", jg);
                    fclose(jg);
                }
                int pub_sym_created = 0;
#ifdef _WIN32
                {
                    char cmd[2048];
                    snprintf(cmd, sizeof(cmd), "mklink /J \"src\\bad_link\" \"%s\\pkg_cp_src\" >NUL 2>&1", orig_cwd);
                    pub_sym_created = (system(cmd) == 0);
                }
#else
                pub_sym_created = (symlink("/tmp", "src/bad_link") == 0);
#endif
                if (pub_sym_created) {
                    pub_bad_src_fail = (PkgPublishTo(NULL) != 0);
#ifdef _WIN32
                    _rmdir("src\\bad_link");
#else
                    unlink("src/bad_link");
#endif
                } else {
                    pub_bad_src_fail = 1;
                }

                /* 4) Clean package must publish and produce an extractable .akspkg bundle */
                pub_ok = (PkgPublishTo(NULL) == 0);
                char check_bundle[1536];
                snprintf(check_bundle, sizeof(check_bundle), "%s/pubtest/1.0.0/pubtest-1.0.0.akspkg", abs_reg);
                char pub_ext_dir[1536];
                snprintf(pub_ext_dir, sizeof(pub_ext_dir), "%s/pubtest/1.0.0/ext_verify", abs_reg);
                pub_bundle_ok = pub_ok && PkgExtractBundle(check_bundle, pub_ext_dir, NULL);

#ifdef _WIN32
                if (_chdir(orig_cwd) != 0) g_fail_count++;
#else
                if (chdir(orig_cwd) != 0) g_fail_count++;
#endif
            }
#ifdef _WIN32
            _putenv_s("AKS_REGISTRY_DIR", "");
#else
            unsetenv("AKS_REGISTRY_DIR");
#endif
        }

        PkgRemoveDirRecursive("pkg_cp_src");
        PkgRemoveDirRecursive("pkg_cp_dst");
        PkgRemoveDirRecursive("pkg_cp_dst_blk");
        PkgRemoveDirRecursive("pkg_cp_dst2");
        PkgRemoveDirRecursive("pkg_pub_src");
        PkgRemoveDirRecursive("pkg_pub_reg");
        remove("pkg_cp_blk");

        if (cf_missing && cf_dir_src && cf_blk_dst && cf_ok && cf_exists &&
            cd_missing && cd_child_fail && cd_ok &&
            pub_bad_entry_fail && pub_bad_entry_clean &&
            pub_bad_src_fail && pub_bad_name_fail && pub_ok && pub_bundle_ok) {
            printf("PASS: [PkgCopyFile, PkgCopyDirRecursive & PkgPublishTo propagate all errors safely]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [PkgCopy/Publish errors: cf=(%d,%d,%d,%d,%d) cd=(%d,%d,%d) pub=(%d,%d,%d,%d,%d,%d)]\n",
                   cf_missing, cf_dir_src, cf_blk_dst, cf_ok, cf_exists,
                   cd_missing, cd_child_fail, cd_ok,
                   pub_bad_entry_fail, pub_bad_entry_clean, pub_bad_src_fail,
                   pub_bad_name_fail, pub_ok, pub_bundle_ok);
            g_fail_count++;
        }
    }

    /* Transactional staging + real failure conditions matrix */
    {
        PkgRemoveDirRecursive("pkg_tx_src");
        PkgRemoveDirRecursive("pkg_tx_reg");

        char orig_cwd[1024] = "";
        char abs_reg[1280] = "";
#ifdef _WIN32
        int cwd_ok = (_getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
#else
        int cwd_ok = (getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
#endif
        int tx_v1_ok = 0;
        int disk_full_copy_fail = 0;
        int disk_full_pub_fail = 0;
        int disk_full_no_msg = 0;
        int disk_full_kept_v1 = 0;
        int dev_full_ok = 1;
        int vanish_pub_fail = 0;
        int vanish_kept_v1 = 0;
        int ro_pub_fail = 0;
        int ro_kept_v1 = 0;
        int bundle_pub_fail = 0;
        int bundle_no_msg = 0;
        int bundle_kept_v1 = 0;
        int intr_over_fail = 0;
        int intr_kept_v1 = 0;
        int intr_fresh_fail = 0;
        int intr_fresh_clean = 0;
        int tx_v2_commit_ok = 0;

        if (cwd_ok) {
            PkgMkDirp("pkg_tx_reg");
            PkgMkDirp("pkg_tx_src/src/sub");
            snprintf(abs_reg, sizeof(abs_reg), "%s/pkg_tx_reg", orig_cwd);
#ifdef _WIN32
            _putenv_s("AKS_REGISTRY_DIR", abs_reg);
#else
            setenv("AKS_REGISTRY_DIR", abs_reg, 1);
#endif
            FILE *mf = fopen("pkg_tx_src/src/main.aks", "wb");
            if (mf) {
                fputs("// V1_ORIGINAL\nprint(1);\n", mf);
                fclose(mf);
            }
            FILE *bf = fopen("pkg_tx_src/src/sub/big.aks", "wb");
            if (bf) {
                for (int k = 0; k < 256; k++) fputs("// chunked payload line 0123456789abcdef\n", bf);
                fclose(bf);
            }
            FILE *jm = fopen("pkg_tx_src/aks.json", "wb");
            if (jm) {
                fputs("{\n  \"name\": \"pubtx\",\n  \"version\": \"1.0.0\",\n  \"entrypoint\": \"src/main.aks\"\n}\n", jm);
                fclose(jm);
            }

#ifdef _WIN32
            int ch_ok = (_chdir("pkg_tx_src") == 0);
#else
            int ch_ok = (chdir("pkg_tx_src") == 0);
#endif
            if (ch_ok) {
                char reg_main[2048], reg_sent[2048], reg_ver[1536];
                snprintf(reg_ver, sizeof(reg_ver), "%s/pubtx/1.0.0", abs_reg);
                snprintf(reg_main, sizeof(reg_main), "%s/src/main.aks", reg_ver);
                snprintf(reg_sent, sizeof(reg_sent), "%s/sentinel.txt", reg_ver);

                /* Seed intact v1.0.0 in registry with sentinel file */
                tx_v1_ok = (PkgPublishTo(NULL) == 0);
                FILE *sf = fopen(reg_sent, "wb");
                if (sf) {
                    fputs("KEEP_V1", sf);
                    fclose(sf);
                }

                /* Mutate working copy to V2 before running failure matrix */
                FILE *m2 = fopen("src/main.aks", "wb");
                if (m2) {
                    fputs("// V2_MUTATED\nprint(2);\n", m2);
                    fclose(m2);
                }

                /* 1) Disk full during copying */
                PkgSetTestFaultForTest(PKG_TEST_FAULT_DISK_FULL_AFTER_BYTES, 4096);
                disk_full_copy_fail = !PkgCopyFile("src/sub/big.aks", "partial_out.aks");
                FILE *pfchk = fopen("partial_out.aks", "rb");
                if (pfchk) {
                    fclose(pfchk);
                    remove("partial_out.aks");
                    disk_full_copy_fail = 0;
                }
                PkgSetTestFaultForTest(PKG_TEST_FAULT_NONE, 0);

#ifndef _WIN32
                if (access("/dev/full", W_OK) == 0) {
                    dev_full_ok = !PkgCopyFile("src/sub/big.aks", "/dev/full");
                }
#endif

                PkgSetTestFaultForTest(PKG_TEST_FAULT_DISK_FULL_AFTER_BYTES, 4096);
                disk_full_pub_fail = RunPublishCapturedExpectFail("tx_log1.tmp", &disk_full_no_msg);
                PkgSetTestFaultForTest(PKG_TEST_FAULT_NONE, 0);
                disk_full_kept_v1 = FileContainsText(reg_main, "V1_ORIGINAL") &&
                                    !FileContainsText(reg_main, "V2_MUTATED") &&
                                    FileContainsText(reg_sent, "KEEP_V1");

                /* 2) Source file disappears mid-publish */
                PkgSetTestFaultForTest(PKG_TEST_FAULT_SRC_DISAPPEARS, 3);
                vanish_pub_fail = (PkgPublishTo(NULL) != 0);
                PkgSetTestFaultForTest(PKG_TEST_FAULT_NONE, 0);
                vanish_kept_v1 = FileContainsText(reg_main, "V1_ORIGINAL") &&
                                 FileContainsText(reg_sent, "KEEP_V1");

                /* 3) Destination is read-only / locked */
#ifdef _WIN32
                HANDLE hLock = CreateFileA(
                    reg_sent, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                if (hLock != INVALID_HANDLE_VALUE) {
                    ro_pub_fail = (PkgPublishTo(NULL) != 0);
                    CloseHandle(hLock);
                }
                ro_kept_v1 = FileContainsText(reg_main, "V1_ORIGINAL") &&
                             FileContainsText(reg_sent, "KEEP_V1");
#else
                if (geteuid() != 0) {
                    chmod(reg_ver, 0555);
                    if (access(reg_ver, W_OK) != 0) {
                        ro_pub_fail = (PkgPublishTo(NULL) != 0);
                        chmod(reg_ver, 0755);
                    } else {
                        chmod(reg_ver, 0755);
                        /* Native POSIX tmpfs/ext4 check when cwd is WSL DrvFs */
                        const char *ro_root = "/tmp/aks_pub_ro_reg";
                        PkgRemoveDirRecursive(ro_root);
                        PkgMkDirp("/tmp/aks_pub_ro_reg/pubtx");
                        chmod("/tmp/aks_pub_ro_reg/pubtx", 0555);
                        setenv("AKS_REGISTRY_DIR", ro_root, 1);
                        ro_pub_fail = (PkgPublishTo(NULL) != 0);
                        setenv("AKS_REGISTRY_DIR", abs_reg, 1);
                        chmod("/tmp/aks_pub_ro_reg/pubtx", 0755);
                        PkgRemoveDirRecursive(ro_root);
                    }
                } else {
                    ro_pub_fail = 1;
                }
                ro_kept_v1 = FileContainsText(reg_main, "V1_ORIGINAL") &&
                             FileContainsText(reg_sent, "KEEP_V1");
#endif

                /* 4) Bundle creation fails -> no success message + intact v1 */
                PkgSetTestFaultForTest(PKG_TEST_FAULT_BUNDLE_FAIL, 1);
                bundle_pub_fail = RunPublishCapturedExpectFail("tx_log2.tmp", &bundle_no_msg);
                PkgSetTestFaultForTest(PKG_TEST_FAULT_NONE, 0);
                bundle_kept_v1 = FileContainsText(reg_main, "V1_ORIGINAL") &&
                                 FileContainsText(reg_sent, "KEEP_V1");

                /* 5) Publishing interrupted mid-commit -> backup restored (overwrite) & no partial dir (fresh) */
                PkgSetTestFaultForTest(PKG_TEST_FAULT_COMMIT_INTERRUPTED, 1);
                intr_over_fail = (PkgPublishTo(NULL) != 0);
                PkgSetTestFaultForTest(PKG_TEST_FAULT_NONE, 0);
                intr_kept_v1 = FileContainsText(reg_main, "V1_ORIGINAL") &&
                               FileContainsText(reg_sent, "KEEP_V1");

                FILE *j2 = fopen("aks.json", "wb");
                if (j2) {
                    fputs("{\n  \"name\": \"pubtx\",\n  \"version\": \"2.0.0\",\n  \"entrypoint\": \"src/main.aks\"\n}\n", j2);
                    fclose(j2);
                }
                PkgSetTestFaultForTest(PKG_TEST_FAULT_COMMIT_INTERRUPTED, 1);
                intr_fresh_fail = (PkgPublishTo(NULL) != 0);
                PkgSetTestFaultForTest(PKG_TEST_FAULT_NONE, 0);
                char fresh_manifest[1536];
                snprintf(fresh_manifest, sizeof(fresh_manifest), "%s/pubtx/2.0.0/aks.json", abs_reg);
                FILE *fchk = fopen(fresh_manifest, "rb");
                intr_fresh_clean = (fchk == NULL);
                if (fchk) fclose(fchk);

                /* 6) Clean transactional overwrite commits V2 atomically */
                FILE *j1 = fopen("aks.json", "wb");
                if (j1) {
                    fputs("{\n  \"name\": \"pubtx\",\n  \"version\": \"1.0.0\",\n  \"entrypoint\": \"src/main.aks\"\n}\n", j1);
                    fclose(j1);
                }
                tx_v2_commit_ok = (PkgPublishTo(NULL) == 0) &&
                                  FileContainsText(reg_main, "V2_MUTATED") &&
                                  !FileContainsText(reg_main, "V1_ORIGINAL");

#ifdef _WIN32
                if (_chdir(orig_cwd) != 0) g_fail_count++;
#else
                if (chdir(orig_cwd) != 0) g_fail_count++;
#endif
            }
#ifdef _WIN32
            _putenv_s("AKS_REGISTRY_DIR", "");
#else
            unsetenv("AKS_REGISTRY_DIR");
#endif
        }

        PkgRemoveDirRecursive("pkg_tx_src");
        PkgRemoveDirRecursive("pkg_tx_reg");

        if (tx_v1_ok && disk_full_copy_fail && disk_full_pub_fail && disk_full_no_msg &&
            disk_full_kept_v1 && dev_full_ok && vanish_pub_fail && vanish_kept_v1 &&
            ro_pub_fail && ro_kept_v1 && bundle_pub_fail && bundle_no_msg && bundle_kept_v1 &&
            intr_over_fail && intr_kept_v1 && intr_fresh_fail && intr_fresh_clean && tx_v2_commit_ok) {
            printf("PASS: [Transactional staging & failure matrix: disk-full/vanish/RO/bundle/interrupt preserve V1]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Transactional matrix: v1=%d df=(%d,%d,%d,%d,%d) van=(%d,%d) ro=(%d,%d) bun=(%d,%d,%d) intr=(%d,%d,%d,%d) v2=%d]\n",
                   tx_v1_ok, disk_full_copy_fail, disk_full_pub_fail, disk_full_no_msg, disk_full_kept_v1, dev_full_ok,
                   vanish_pub_fail, vanish_kept_v1, ro_pub_fail, ro_kept_v1,
                   bundle_pub_fail, bundle_no_msg, bundle_kept_v1,
                   intr_over_fail, intr_kept_v1, intr_fresh_fail, intr_fresh_clean, tx_v2_commit_ok);
            g_fail_count++;
        }
    }

    /* Capability sandboxing, @secret taint analysis, and signed bytecode verification */
    {
        /* Verify @secret taint tracking and --strict-secrets behavior. */
        eco_reset_sec();
        int bad_secret_print = !eco_compile_src("@secret let api_key = \"sk_live\";\nprint(api_key);\n", NULL);
        int bad_secret_fn = !eco_compile_src(
            "@secret fn get_tok() { return \"tok\"; }\n"
            "let x = get_tok();\n"
            "WriteFile(\"eco_sec_leak.txt\", x);\n", NULL);
        remove("eco_sec_leak.txt");
        int bad_secret_branch = !eco_compile_src("@secret let s = 42;\nif (s > 0) { let y = 1; }\n", NULL);

        gStrictSecrets = 1;
        int safe_secret_flow = eco_run_src(
            "let h = SecretBind(\"pw123\");\n"
            "@secret let sh = h;\n"
            "let d = SecretDeclassify(SecretHash(sh), \"eco_fingerprint_check\");\n"
            "let eq = SecretVerifyEqual(sh, \"pw123\");\n"
            "if (!eq) { throw \"eco_err_1\"; }\n"
            "if (len(d) != 64) { throw \"eco_err_2\"; }\n");
        eco_reset_sec();

        int bad_raw_hash = !eco_compile_src("@secret let s = \"pw123\";\nprint(SecretHash(s));\n", NULL);

        int normal_heur_ok = eco_compile_src("let secret_token = \"xyz\";\nprint(secret_token);\n", NULL);
        gStrictSecrets = 1;
        int strict_heur_fail = !eco_compile_src("let secret_token = \"xyz\";\nprint(secret_token);\n", NULL);
        eco_reset_sec();

        if (bad_secret_print && bad_secret_fn && bad_secret_branch && bad_raw_hash &&
            safe_secret_flow && strict_heur_fail && normal_heur_ok) {
            printf("PASS: [@secret taint, audited SecretDeclassify & --strict-secrets]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [@secret: p=%d f=%d b=%d rh=%d safe=%d str=%d norm=%d]\n",
                   bad_secret_print, bad_secret_fn, bad_secret_branch, bad_raw_hash,
                   safe_secret_flow, strict_heur_fail, normal_heur_ok);
            g_fail_count++;
        }

        /* Verify lockdown deny-all defaults and selective FS_READ grants. */
        {
            FILE *fi = fopen("eco_lock_input.txt", "wb");
            if (fi) { fputs("LOCK_OK", fi); fclose(fi); }

            const char *lock_src =
                "let env_blocked = 0;\n"
                "try { let p = GetEnv(\"PATH\"); } catch (e) { env_blocked = 1; }\n"
                "let read_blocked = 0;\n"
                "try { let d = ReadFile(\"eco_lock_input.txt\"); } catch (e) { read_blocked = 1; }\n"
                "let write_blocked = 0;\n"
                "try { WriteFile(\"eco_lock_out.txt\", \"x\"); } catch (e) { write_blocked = 1; }\n"
                "let exec_blocked = 0;\n"
                "try { Exec(\"echo hi\"); } catch (e) { exec_blocked = 1; }\n"
                "let net_blocked = 0;\n"
                "try { TcpConnect(\"127.0.0.1\", 1); } catch (e) { net_blocked = 1; }\n"
                "if (!(env_blocked == 1 && read_blocked == 1 && write_blocked == 1 && "
                "exec_blocked == 1 && net_blocked == 1)) { throw \"eco_err_1\"; }\n";
            gLockdownMode = 1;
            gCapAllowMask = AKS_CAP_EMPTY;
            int lockdown_blocks_all = eco_run_src(lock_src);
            remove("eco_lock_out.txt");

            gLockdownMode = 1;
            gCapAllowMask = AKS_CAP_FS_READ;
            int allow_read_ok = eco_run_src(
                "let d = ReadFile(\"eco_lock_input.txt\");\n"
                "if (d != \"LOCK_OK\") { throw \"eco_err_2\"; }\n"
                "let write_blocked = 0;\n"
                "try { WriteFile(\"eco_lock_out2.txt\", \"x\"); } catch (e) { write_blocked = 1; }\n"
                "if (write_blocked != 1) { throw \"eco_err_3\"; }\n");
            eco_reset_sec();
            remove("eco_lock_out2.txt");
            remove("eco_lock_input.txt");

            if (lockdown_blocks_all && allow_read_ok) {
                printf("PASS: [lockdown deny-all & selective FS_READ allow mask]\n");
                g_pass_count++;
            } else {
                printf("FAIL: [lockdown=%d allow_read=%d]\n",
                       lockdown_blocks_all, allow_read_ok);
                g_fail_count++;
            }
        }

        /* Verify per-function @cap narrowing, unwind restore, and non-escalation. */
        {
            FILE *fi = fopen("eco_cap_in.txt", "wb");
            if (fi) { fputs("CAP_DATA", fi); fclose(fi); }

            const char *cap_src =
                "@cap(\"FS_READ\")\n"
                "fn safe_read(p) {\n"
                "    let wb = 0;\n"
                "    try { WriteFile(\"eco_cap_denied.txt\", \"no\"); } catch (e) { wb = 1; }\n"
                "    if (wb != 1) { return \"BAD\"; }\n"
                "    return ReadFile(p);\n"
                "}\n"
                "@cap(\"NONE\")\n"
                "fn throw_in_none() {\n"
                "    ReadFile(\"eco_cap_in.txt\");\n"
                "}\n"
                "let r = safe_read(\"eco_cap_in.txt\");\n"
                "if (r != \"CAP_DATA\") { throw \"eco_err_1\"; }\n"
                "let unwound = 0;\n"
                "try { throw_in_none(); } catch (e) { unwound = 1; }\n"
                "if (unwound != 1) { throw \"eco_err_2\"; }\n"
                "WriteFile(\"eco_cap_restored.txt\", \"RESTORED\");\n";
            eco_reset_sec();
            int cap_narrow_ok = eco_run_src(cap_src) &&
                                FileContainsText("eco_cap_restored.txt", "RESTORED");
            remove("eco_cap_denied.txt");
            remove("eco_cap_restored.txt");

            gLockdownMode = 1;
            gCapAllowMask = AKS_CAP_FS_READ;
            int no_esc_ok = eco_run_src(
                "@cap(\"ALL\")\n"
                "fn try_escalate() {\n"
                "    let blocked = 0;\n"
                "    try { WriteFile(\"eco_cap_esc.txt\", \"x\"); } catch (e) { blocked = 1; }\n"
                "    return blocked;\n"
                "}\n"
                "if (try_escalate() != 1) { throw \"eco_err_4\"; }\n");
            eco_reset_sec();
            remove("eco_cap_esc.txt");
            remove("eco_cap_in.txt");

            if (cap_narrow_ok && no_esc_ok) {
                printf("PASS: [@cap narrowing, unwind restore, and non-escalation]\n");
                g_pass_count++;
            } else {
                printf("FAIL: [@cap: narrow=%d no_esc=%d]\n", cap_narrow_ok, no_esc_ok);
                g_fail_count++;
            }
        }

        /* Verify AKSBSEC1 Ed25519 bytecode signing, embedded cap policies, and tamper checks. */
        {
            uint8_t pk1[32], sk1[64], pk2[32], sk2[64];
            int kg = (AksCryptoSignKeypair(pk1, sk1) == 0 && AksCryptoSignKeypair(pk2, sk2) == 0);
            int craw = eco_compile_src(
                "let x = GetEnv(\"PATH\");\n"
                "let wb = 0;\n"
                "try { WriteFile(\"eco_sig_deny.txt\", \"bad\"); } catch (e) { wb = 1; }\n"
                "if (wb != 1) { throw \"eco_err_9\"; }\n",
                "eco_raw.aksb");
            int csig = craw && AksBytecodeSignFile("eco_raw.aksb", "eco_signed.aksb", sk1, AKS_CAP_ENV, 1);
            AksCryptoSecureZero(sk1, sizeof(sk1));
            AksCryptoSecureZero(sk2, sizeof(sk2));

            eco_reset_sec();
            memcpy(gVerifyPubkey, pk1, 32);
            gVerifyPubkeySet = 1;
            gRequireSignedBytecode = 1;
            int signed_run_ok = eco_run_bin("eco_signed.aksb");
            int unsigned_rejected = !eco_run_bin("eco_raw.aksb");

            memcpy(gVerifyPubkey, pk2, 32);
            int wrong_key_rejected = !eco_run_bin("eco_signed.aksb");

            gVerifyPubkeySet = 0;
            gRequireSignedBytecode = 1;
            int req_unsigned_rej = !eco_run_bin("eco_raw.aksb");

            memcpy(gVerifyPubkey, pk1, 32);
            gVerifyPubkeySet = 1;
            int tamper_cap_rej = 0, tamper_pay_rej = 0;
            FILE *fr = fopen("eco_signed.aksb", "rb");
            if (fr) {
                fseek(fr, 0, SEEK_END);
                long fsz = ftell(fr);
                fseek(fr, 0, SEEK_SET);
                if (fsz > 130) {
                    uint8_t *buf = (uint8_t *)malloc((size_t)fsz);
                    if (buf && fread(buf, 1, (size_t)fsz, fr) == (size_t)fsz) {
                        FILE *ft1 = fopen("eco_tamper_cap.aksb", "wb");
                        if (ft1) {
                            buf[12] ^= 0xFFu;
                            fwrite(buf, 1, (size_t)fsz, ft1);
                            fclose(ft1);
                            buf[12] ^= 0xFFu;
                            tamper_cap_rej = !eco_run_bin("eco_tamper_cap.aksb");
                        }
                        FILE *ft2 = fopen("eco_tamper_pay.aksb", "wb");
                        if (ft2) {
                            buf[fsz - 2] ^= 0x5Au;
                            fwrite(buf, 1, (size_t)fsz, ft2);
                            fclose(ft2);
                            tamper_pay_rej = !eco_run_bin("eco_tamper_pay.aksb");
                        }
                    }
                    free(buf);
                }
                fclose(fr);
            }
            eco_reset_sec();
            remove("eco_sig_deny.txt");
            remove("eco_signed.aksb");
            remove("eco_raw.aksb");
            remove("eco_tamper_cap.aksb");
            remove("eco_tamper_pay.aksb");

            if (kg && csig && craw && signed_run_ok && unsigned_rejected &&
                wrong_key_rejected && req_unsigned_rej && tamper_cap_rej && tamper_pay_rej) {
                printf("PASS: [Ed25519 AKSBSEC1 sign/verify/policy/tamper]\n");
                g_pass_count++;
            } else {
                printf("FAIL: [AKSBSEC1: kg=%d cs=%d cr=%d ok=%d ur=%d wk=%d rq=%d tc=%d tp=%d]\n",
                       kg, csig, craw, signed_run_ok, unsigned_rejected,
                       wrong_key_rejected, req_unsigned_rej, tamper_cap_rej, tamper_pay_rej);
                g_fail_count++;
            }
        }
    }

    {
        /* Verify scoped FS & Net rules plus JSONL capability audit trail. */
#ifdef _WIN32
        _mkdir("eco_scope_ok");
        _mkdir("eco_scope_ok_evil");
#else
        mkdir("eco_scope_ok", 0755);
        mkdir("eco_scope_ok_evil", 0755);
#endif
        FILE *fok = fopen("eco_scope_ok/good.txt", "wb");
        if (fok) { fputs("SCOPED_OK", fok); fclose(fok); }
        FILE *fbad = fopen("eco_scope_ok_evil/bad.txt", "wb");
        if (fbad) { fputs("EVIL", fbad); fclose(fbad); }

        eco_reset_sec();
        AksCapResetRules();
        gLockdownMode = 1;
        gCapAllowMask = AKS_CAP_FS_READ | AKS_CAP_FS_WRITE | AKS_CAP_NET;
        AksCapAddFsScope(AKS_CAP_FS_READ, "eco_scope_ok");
        AksCapAddFsScope(AKS_CAP_FS_WRITE, "eco_scope_ok");
        int net_cfg_ok = AksCapAddNetScope("10.0.0.0/24:80,443") &&
                         AksCapAddNetScope("*.trusted.local:8443");
        int trace_open_ok = AksCapSetTraceFile("eco_cap_trace.jsonl");

        int fs_scope_run_ok = eco_run_src(
            "let d = ReadFile(\"eco_scope_ok/good.txt\");\n"
            "if (d != \"SCOPED_OK\") { throw \"eco_err_10\"; }\n"
            "WriteFile(\"eco_scope_ok/written.txt\", \"WRITTEN\");\n"
            "let b1 = 0; try { ReadFile(\"eco_scope_ok_evil/bad.txt\"); } catch (e) { b1 = 1; }\n"
            "let b2 = 0; try { ReadFile(\"eco_scope_ok/../eco_scope_ok_evil/bad.txt\"); } catch (e) { b2 = 1; }\n"
            "let b3 = 0; try { WriteFile(\"eco_scope_ok_evil/wbad.txt\", \"no\"); } catch (e) { b3 = 1; }\n"
            "if (!(b1 == 1 && b2 == 1 && b3 == 1)) { throw \"eco_err_11\"; }\n");

        /* Direct AksCapCheckCallAndAudit checks on net rules (CIDR, port, wildcard subdomain) */
        VM *tvm = VMNew();
        FnProto dummy_fn;
        memset(&dummy_fn, 0, sizeof(dummy_fn));
        snprintf(dummy_fn.name, sizeof(dummy_fn.name), "__eco_scope_probe__");
        VMTask *ttask = TaskNew(tvm, &dummy_fn, 0);
        ttask->cap_enforced = 1;
        ttask->cap_mask = AKS_CAP_FS_READ | AKS_CAP_FS_WRITE | AKS_CAP_NET;
        AKSValue a_ok[2] = { ValStr("10.0.0.42"), ValInt(443) };
        AKSValue a_bad_port[2] = { ValStr("10.0.0.42"), ValInt(22) };
        AKSValue a_bad_ip[2] = { ValStr("10.0.1.5"), ValInt(443) };
        AKSValue a_wild_ok[2] = { ValStr("api.trusted.local"), ValInt(8443) };
        AKSValue a_wild_bad[2] = { ValStr("api.evil.local"), ValInt(8443) };
        int n1 = AksCapCheckCallAndAudit(ttask, "TcpConnect", 2, a_ok);
        int n2 = !AksCapCheckCallAndAudit(ttask, "TcpConnect", 2, a_bad_port);
        int n3 = !AksCapCheckCallAndAudit(ttask, "TcpConnect", 2, a_bad_ip);
        int n4 = AksCapCheckCallAndAudit(ttask, "TcpConnect", 2, a_wild_ok);
        int n5 = !AksCapCheckCallAndAudit(ttask, "TcpConnect", 2, a_wild_bad);
        for (int k = 0; k < 2; k++) {
            ValFree(&a_ok[k]); ValFree(&a_bad_port[k]); ValFree(&a_bad_ip[k]);
            ValFree(&a_wild_ok[k]); ValFree(&a_wild_bad[k]);
        }
        TaskReLease(tvm, ttask);
        VMFree(tvm);

        AksCapCloseTraceFile();
        int trace_has_allow = FileContainsText("eco_cap_trace.jsonl", "\"decision\":\"allow\"");
        int trace_has_deny = FileContainsText("eco_cap_trace.jsonl", "\"decision\":\"deny\"");
        int trace_has_net = FileContainsText("eco_cap_trace.jsonl", "\"target\":\"10.0.0.42:443\"");
        AksCapResetRules();
        eco_reset_sec();

        remove("eco_cap_trace.jsonl");
        PkgRemoveDirRecursive("eco_scope_ok");
        PkgRemoveDirRecursive("eco_scope_ok_evil");

        if (net_cfg_ok && trace_open_ok && fs_scope_run_ok && n1 && n2 && n3 && n4 && n5 &&
            trace_has_allow && trace_has_deny && trace_has_net) {
            printf("PASS: [Scoped FS/Net capabilities & JSONL audit tracing]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Scoped caps: net=%d tr=%d fs=%d n=(%d,%d,%d,%d,%d) log=(%d,%d,%d)]\n",
                   net_cfg_ok, trace_open_ok, fs_scope_run_ok, n1, n2, n3, n4, n5,
                   trace_has_allow, trace_has_deny, trace_has_net);
            g_fail_count++;
        }
    }

    {
        /* Verify SecBin packing, cyclic, entropy, XOR, ConstantTimeEq, and ELF64/PE64 BinInspect. */
        uint8_t elf[512];
        memset(elf, 0, sizeof(elf));
        elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 2; elf[5] = 1; elf[6] = 1;
        elf[16] = 3; elf[17] = 0;   /* ET_DYN */
        elf[18] = 62; elf[19] = 0;  /* EM_X86_64 */
        elf[32] = 64;               /* e_phoff = 64 */
        elf[54] = 56; elf[56] = 3;  /* phentsize = 56, phnum = 3 */
        /* PHDR 0: PT_GNU_STACK (0x6474e551) RW (no PF_X) */
        uint8_t *p0 = elf + 64;
        p0[0] = 0x51; p0[1] = 0xe5; p0[2] = 0x74; p0[3] = 0x64; p0[4] = 6;
        /* PHDR 1: PT_GNU_RELRO (0x6474e552) */
        uint8_t *p1 = elf + 64 + 56;
        p1[0] = 0x52; p1[1] = 0xe5; p1[2] = 0x74; p1[3] = 0x64;
        /* PHDR 2: PT_DYNAMIC (2) at offset 256, size 32 with DT_BIND_NOW (24) */
        uint8_t *p2 = elf + 64 + 112;
        p2[0] = 2; p2[8] = 0; p2[9] = 1; /* offset 256 */ p2[32] = 32;
        elf[256] = 24; /* DT_BIND_NOW */
        memcpy(elf + 320, "__stack_chk_fail", 16);
        FILE *fe = fopen("eco_test.elf", "wb");
        if (fe) { fwrite(elf, 1, sizeof(elf), fe); fclose(fe); }

        uint8_t pe[512];
        memset(pe, 0, sizeof(pe));
        pe[0] = 'M'; pe[1] = 'Z';
        pe[60] = 0x80; /* e_lfanew = 128 */
        memcpy(pe + 128, "PE\0\0", 4);
        pe[132] = 0x64; pe[133] = 0x86; /* x86_64 */
        pe[134] = 1; /* 1 section */
        pe[148] = 240; /* opt size = 240 */
        uint8_t *opt = pe + 152;
        opt[0] = 0x0b; opt[1] = 0x02; /* PE32+ */
        opt[70] = 0x40; opt[71] = 0x01; /* DYNAMIC_BASE | NX_COMPAT */
        opt[108] = 16; /* NumberOfRvaAndSizes = 16 */
        opt[112 + 4 * 8 + 4] = 0x80; /* Non-zero Security Dir size */
        memcpy(opt + 240, ".text", 5);
        FILE *fp = fopen("eco_test.pe", "wb");
        if (fp) { fwrite(pe, 1, sizeof(pe), fp); fclose(fp); }

        int bin_ok = eco_run_src(
            "let b16 = SecBin.PackU16BE(0x1234);\n"
            "if (SecBin.UnpackU16BE(b16, 0) != 0x1234) { throw \"eco_err_20\"; }\n"
            "let b32 = SecBin.PackU32LE(0xCAFEBABE);\n"
            "if (SecBin.UnpackU32LE(b32, 0) != 0xCAFEBABE) { throw \"eco_err_21\"; }\n"
            "let b64 = SecBin.PackU64LE(0x112233445566);\n"
            "if (SecBin.UnpackU64LE(b64, 0) != 0x112233445566) { throw \"eco_err_22\"; }\n"
            "if (SecBin.UnpackU32LE(b32, 2) != -1) { throw \"eco_err_23\"; }\n"
            "let pat = SecBin.Cyclic(500);\n"
            "let sub = Substring(pat, 137, 4);\n"
            "if (SecBin.CyclicFind(sub) != 137) { throw \"eco_err_24\"; }\n"
            "let enc = SecBin.Xor(\"HELLO\", \"K\");\n"
            "if (SecBin.Xor(enc, \"K\") != \"HELLO\") { throw \"eco_err_25\"; }\n"
            "if (SecBin.Entropy(\"AAAAAAAA\") != 0.0) { throw \"eco_err_26\"; }\n"
            "let ct1 = SecBin.ConstTimeEq(\"abc\", \"abc\");\n"            "let ct2 = SecBin.ConstTimeEq(\"abc\", \"abd\");\n"            "if (!ct1 || ct2) { throw \"eco_err_27\"; }\n"
            "if (len(SecBin.Hexdump(\"ABCD\", 0)) < 20) { throw \"eco_err_28\"; }\n"
            "let ei = SecBin.InspectFile(\"eco_test.elf\");\n"
            "if (!(ei.format == \"ELF\" && ei.bits == 64 && ei.arch == \"x86_64\" && "
            "ei.nx && ei.pie && ei.relro == \"full\" && ei.canary)) { throw \"eco_err_29\"; }\n"
            "let pi = SecBin.InspectFile(\"eco_test.pe\");\n"
            "if (!(pi.format == \"PE\" && pi.bits == 64 && pi.arch == \"x86_64\" && "
            "pi.nx && pi.pie && pi.signed && pi.section_count == 1)) { throw \"eco_err_30\"; }\n");
        remove("eco_test.elf");
        remove("eco_test.pe");
        if (bin_ok) {
            printf("PASS: [SecBin workbench: pack/unpack, cyclic, entropy, XOR, ELF64 & PE64 inspect]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [SecBin workbench]\n");
            g_fail_count++;
        }
    }

    {
        /* Verify SecPcap, SecTls.ParseX509, SecJwt, and VM edge coverage tracking. */
        uint8_t der[128];
        /* Build minimal DER X.509 Certificate:
         * SEQ { SEQ { [0] v3, INT 0x2a, SEQ {OID}, SEQ(issuer CN=AKSRoot),
         *   SEQ(UTC "260101000000Z", UTC "300101000000Z"),
         *   SEQ(subject CN=aks.test) } } */
        uint8_t tbs_inner[110];
        size_t p = 0;
        /* INT 0x2a */
        tbs_inner[p++] = 0x02; tbs_inner[p++] = 1; tbs_inner[p++] = 0x2a;
        /* AlgId SEQ(NULL) */
        tbs_inner[p++] = 0x30; tbs_inner[p++] = 2; tbs_inner[p++] = 0x05; tbs_inner[p++] = 0x00;
        /* Issuer CN=AKSRoot */
        tbs_inner[p++] = 0x30; tbs_inner[p++] = 18;
        tbs_inner[p++] = 0x31; tbs_inner[p++] = 16;
        tbs_inner[p++] = 0x30; tbs_inner[p++] = 14;
        tbs_inner[p++] = 0x06; tbs_inner[p++] = 3; tbs_inner[p++] = 0x55; tbs_inner[p++] = 0x04; tbs_inner[p++] = 3;
        tbs_inner[p++] = 0x0C; tbs_inner[p++] = 7; memcpy(tbs_inner + p, "AKSRoot", 7); p += 7;
        /* Validity */
        tbs_inner[p++] = 0x30; tbs_inner[p++] = 30;
        tbs_inner[p++] = 0x17; tbs_inner[p++] = 13; memcpy(tbs_inner + p, "260101000000Z", 13); p += 13;
        tbs_inner[p++] = 0x17; tbs_inner[p++] = 13; memcpy(tbs_inner + p, "300101000000Z", 13); p += 13;
        /* Subject CN=aks.test */
        tbs_inner[p++] = 0x30; tbs_inner[p++] = 19;
        tbs_inner[p++] = 0x31; tbs_inner[p++] = 17;
        tbs_inner[p++] = 0x30; tbs_inner[p++] = 15;
        tbs_inner[p++] = 0x06; tbs_inner[p++] = 3; tbs_inner[p++] = 0x55; tbs_inner[p++] = 0x04; tbs_inner[p++] = 3;
        tbs_inner[p++] = 0x0C; tbs_inner[p++] = 8; memcpy(tbs_inner + p, "aks.test", 8); p += 8;

        size_t dp = 0;
        der[dp++] = 0x30; der[dp++] = (uint8_t)(p + 2);
        der[dp++] = 0x30; der[dp++] = (uint8_t)p;
        memcpy(der + dp, tbs_inner, p); dp += p;
        FILE *fx = fopen("eco_cert.der", "wb");
        if (fx) { fwrite(der, 1, dp, fx); fclose(fx); }

        /* Build valid HS256 & Ed25519 JWTs to verify */
        const char *hdr_b64 = "eyJhbGciOiJIUzI1NiJ9";
        const char *pay_b64 = "eyJzdWIiOiJhZG1pbiJ9";
        char signing[128];
        snprintf(signing, sizeof(signing), "%s.%s", hdr_b64, pay_b64);
        uint8_t hmac_out[32];
        CryptoHMAC(BCRYPT_SHA256_ALGORITHM, (const uint8_t *)"topsecret", 9,
                   (const uint8_t *)signing, strlen(signing), hmac_out, 32);
        char *sig_b64 = Base64EncodeStr(hmac_out, 32);
        for (char *q = sig_b64; q && *q; q++) { if (*q == '+') *q = '-'; else if (*q == '/') *q = '_'; }
        if (sig_b64) { char *eq = strchr(sig_b64, '='); if (eq) *eq = '\0'; }

        uint8_t jpk[32], jsk[64];
        AksCryptoSignKeypair(jpk, jsk);
        char jpk_hex[65]; HexEncodeC(jpk, 32, jpk_hex);
        const char *ed_hdr = "eyJhbGciOiJFZERTQSJ9";
        char ed_msg[128];
        snprintf(ed_msg, sizeof(ed_msg), "%s.%s", ed_hdr, pay_b64);
        uint8_t sm[256]; uint64_t smlen = 0;
        AksCryptoSign(sm, &smlen, (const uint8_t *)ed_msg, (uint64_t)strlen(ed_msg), jsk);
        AksCryptoSecureZero(jsk, sizeof(jsk));
        char *ed_sig = Base64EncodeStr(sm, 64);
        for (char *q = ed_sig; q && *q; q++) { if (*q == '+') *q = '-'; else if (*q == '/') *q = '_'; }
        if (ed_sig) { char *eq = strchr(ed_sig, '='); if (eq) *eq = '\0'; }

        char aks_src[2048];
        snprintf(aks_src, sizeof(aks_src),
            "let eth = SecBin.HexDecode(\"00112233445566778899aabb0800\");\n"
            "let ip4 = SecBin.HexDecode(\"4500002d00010000400600000a0000010a000002\");\n"
            "let t_sp = SecBin.PackU16BE(12345);\n"
            "let t_dp = SecBin.PackU16BE(443);\n"
            "let t_rest = SecBin.HexDecode(\"00000001000000005002200000000000\");\n"
            "let pkt = eth + ip4 + t_sp + t_dp + t_rest + \"HELLO\";\n"
            "if (!SecPcap.Write(\"eco_test.pcap\", [pkt])) { throw \"eco_err_31\"; }\n"
            "let pkts = SecPcap.Read(\"eco_test.pcap\");\n"
            "if (len(pkts) != 1) { throw \"eco_err_32\"; }\n"
            "let p = pkts[0];\n"
            "if (!(p.eth_type == 2048 && p.ip_proto == 6 && p.src_ip == \"10.0.0.1\" && "
            "p.dst_ip == \"10.0.0.2\" && p.src_port == 12345 && p.dst_port == 443 && p.payload == \"HELLO\")) { throw \"eco_err_33\"; }\n"
            "let der = SecBin.ReadBytes(\"eco_cert.der\");\n"
            "let xi = SecTls.ParseX509(der);\n"
            "let xi2 = SecTls.ParseX509File(\"eco_cert.der\");\n"
            "if (!(xi2.valid && xi2.serial_hex == \"2a\")) { throw \"e34b\"; }\n"
            "if (!(xi.valid && xi.serial_hex == \"2a\" && contains(xi.subject, \"aks.test\") && contains(xi.issuer, \"AKSRoot\"))) { throw \"eco_err_34\"; }\n"
            "let hs_tok = \"%s.%s\";\n"
            "let dec = SecJwt.Decode(hs_tok);\n"
            "let jv1 = SecJwt.VerifyHs256(hs_tok, \"topsecret\");\n"
            "let jv2 = SecJwt.VerifyHs256(hs_tok, \"wrong\");\n"
            "if (!(contains(dec.payload, \"admin\") && jv1 && !jv2)) { throw \"eco_err_35\"; }\n"
            "let ed_tok = \"%s.%s\";\n"
            "let ev1 = SecJwt.VerifyEd25519(ed_tok, \"%s\");\n"
            "let ev2 = SecJwt.VerifyHs256(ed_tok, \"topsecret\");\n"
            "if (!(ev1 && !ev2)) { throw \"eco_err_36\"; }\n",
            signing, sig_b64 ? sig_b64 : "", ed_msg, ed_sig ? ed_sig : "", jpk_hex);
        free(sig_b64);
        free(ed_sig);

        int pcap_x509_jwt_ok = eco_run_src(aks_src);
        remove("eco_test.pcap");
        remove("eco_cert.der");

        /* Coverage edge tracking unit check */
        AksFuzzCovResetAll();
        AksFuzzCovResetRun();
        g_aks_fuzz_cov_active = 1;
        AksFuzzCovHit(3u, 10u);
        AksFuzzCovHit(3u, 22u);
        g_aks_fuzz_cov_active = 0;
        uint32_t edges = 0;
        int cov1 = (AksFuzzCovMergeNew(&edges) == 2 && edges == 2);
        AksFuzzCovResetRun();
        g_aks_fuzz_cov_active = 1;
        AksFuzzCovHit(3u, 10u);
        g_aks_fuzz_cov_active = 0;
        int cov2 = (AksFuzzCovMergeNew(&edges) == 0 && edges == 2);
        AksFuzzCovResetAll();

        if (pcap_x509_jwt_ok && cov1 && cov2) {
            printf("PASS: [SecPcap, SecTls.ParseX509, SecJwt & VM fuzz edge coverage]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [SecPcap/X509/JWT/Cov: ok=%d cov1=%d cov2=%d]\n",
                   pcap_x509_jwt_ok, cov1, cov2);
            g_fail_count++;
        }
    }

    {
        /* Verify RE introspection: PE64 Sections/Imports/Exports, Strings, YaraScan, Disasm & Gadgets. */
        uint8_t pe[1024];
        memset(pe, 0, sizeof(pe));
        pe[0] = 'M'; pe[1] = 'Z'; pe[60] = 0x80;
        memcpy(pe + 128, "PE\0\0", 4);
        pe[132] = 0x64; pe[133] = 0x86; /* AMD64 */
        pe[134] = 1;                    /* 1 section */
        pe[148] = 240;                  /* OptHdrSize = 240 */
        uint8_t *opt = pe + 152;
        opt[0] = 0x0b; opt[1] = 0x02;   /* PE32+ */
        opt[108] = 16;
        /* Export Dir at RVA 0x1000 (file 0x200), size 64 */
        opt[112 + 0] = 0x00; opt[112 + 1] = 0x10; opt[112 + 4] = 64;
        /* Import Dir at RVA 0x1100 (file 0x300), size 40 */
        opt[112 + 8] = 0x00; opt[112 + 9] = 0x11; opt[112 + 12] = 40;
        /* Section header ".text" at RVA 0x1000 -> file off 0x200, size 0x200, RWX */
        uint8_t *sh = opt + 240;
        memcpy(sh, ".text", 5);
        sh[8] = 0x00; sh[9] = 0x02;     /* VirtualSize = 0x200 */
        sh[12] = 0x00; sh[13] = 0x10;   /* VirtualAddress = 0x1000 */
        sh[16] = 0x00; sh[17] = 0x02;   /* SizeOfRawData = 0x200 */
        sh[20] = 0x00; sh[21] = 0x02;   /* PointerToRawData = 0x200 */
        sh[36] = 0x00; sh[37] = 0x00; sh[38] = 0x00; sh[39] = 0xE0; /* RWX */

        /* Export table at file 0x200 (RVA 0x1000) */
        uint8_t *ex = pe + 0x200;
        ex[20] = 1; ex[24] = 1; /* NumberOfFunctions=1, NumberOfNames=1 */
        ex[28] = 0x50; ex[29] = 0x10; /* AddrOfFunctions RVA 0x1050 */
        ex[32] = 0x54; ex[33] = 0x10; /* NamePtr RVA 0x1054 */
        ex[36] = 0x58; ex[37] = 0x10; /* Ordinals RVA 0x1058 */
        pe[0x250] = 0x90; pe[0x251] = 0x10; /* Export RVA 0x1090 */
        pe[0x254] = 0x60; pe[0x255] = 0x10; /* Export name RVA 0x1060 */
        memcpy(pe + 0x260, "AksExploitEntry", 16);

        /* Import table at file 0x300 (RVA 0x1100) */
        uint8_t *im = pe + 0x300;
        im[0] = 0x30; im[1] = 0x11;   /* ILT RVA 0x1130 */
        im[12] = 0x40; im[13] = 0x11; /* DLL name RVA 0x1140 */
        pe[0x330] = 0x50; pe[0x331] = 0x11; /* Hint/Name RVA 0x1150 */
        memcpy(pe + 0x340, "KERNEL32.dll", 13);
        memcpy(pe + 0x352, "VirtualAlloc", 13);

        FILE *fpe = fopen("eco_re_test.pe", "wb");
        if (fpe) { fwrite(pe, 1, sizeof(pe), fpe); fclose(fpe); }

        int re_ok = eco_run_src(
            "let b = SecBin.ReadBytes(\"eco_re_test.pe\");\n"
            "let secs = SecBin.Sections(b);\n"
            "if (!(len(secs) == 1 && secs[0].name == \".text\" && secs[0].rwx == \"rwx\")) { throw \"re_1\"; }\n"
            "let imps = SecBin.Imports(b);\n"
            "if (!(len(imps) == 1 && imps[0] == \"KERNEL32.dll!VirtualAlloc\")) { throw \"re_2\"; }\n"
            "let exps = SecBin.Exports(b);\n"
            "if (!(len(exps) == 1 && exps[0].name == \"AksExploitEntry\")) { throw \"re_3\"; }\n"
            "let strs = SecBin.Strings(b, 8);\n"
            "if (len(strs) < 3) { throw \"re_4\"; }\n"
            "let yh = SecBin.YaraScan(b, \"4D 5A ?? ??\");\n"
            "if (!(len(yh) >= 1 && yh[0] == 0)) { throw \"re_5\"; }\n"
            "let x64 = SecBin.HexDecode(\"554889e55fc3\");\n"
            "let d = SecAsm.Disasm(x64, \"x86_64\", 4096);\n"
            "if (!(len(d) == 4 && d[0].mnemonic == \"push\" && d[2].mnemonic == \"pop\" && d[3].mnemonic == \"ret\")) { throw \"re_6\"; }\n"
            "let g = SecAsm.FindGadgets(x64, \"x86_64\", \"pop rdi\");\n"
            "if (!(len(g) >= 1 && contains(g[0].text, \"pop rdi\"))) { throw \"re_7\"; }\n");
        remove("eco_re_test.pe");
        if (re_ok) {
            printf("PASS: [SecBin/SecAsm RE: Sections, Imports, Exports, Strings, YARA, Disasm & ROP]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [SecBin/SecAsm RE]\n");
            g_fail_count++;
        }
    }

    {
        /* Verify baked AKSROE01 inside AKSBSEC1 signed bytecode + lockdown escape-hatch enforcement. */
#ifdef _WIN32
        _mkdir("eco_roe_ok");
        _mkdir("eco_roe_evil");
#else
        mkdir("eco_roe_ok", 0755);
        mkdir("eco_roe_evil", 0755);
#endif
        FILE *f1 = fopen("eco_roe_ok/loot.txt", "wb");
        if (f1) { fputs("ROE_LOOT", f1); fclose(f1); }
        FILE *f2 = fopen("eco_roe_evil/secret.txt", "wb");
        if (f2) { fputs("OUT_OF_SCOPE", f2); fclose(f2); }

        uint8_t pk[32], sk[64];
        AksCryptoSignKeypair(pk, sk);

        int comp_ok = eco_compile_src(
            "let r = ReadFile(\"eco_roe_ok/loot.txt\");\n"
            "if (r != \"ROE_LOOT\") { throw \"roe_1\"; }\n"
            "let b1 = 0; try { ReadFile(\"eco_roe_evil/secret.txt\"); } catch (e) { b1 = 1; }\n"
            "let b2 = 0; try { RemoveFile(\"eco_roe_evil/secret.txt\"); } catch (e) { b2 = 1; }\n"
            "let b3 = 0; try { Execute(\"echo hi\"); } catch (e) { b3 = 1; }\n"
            "let b4 = 0; try { FFILoad(\"libc.so.6\"); } catch (e) { b4 = 1; }\n"
            "let b5 = 0; try { NetBannerScan([\"1.1.1.1\"], [80], 100, \"\"); } catch (e) { b5 = 1; }\n"
            "if (!(b1 == 1 && b2 == 1 && b3 == 1 && b4 == 1 && b5 == 1)) { throw \"roe_2\"; }\n",
            "eco_roe_raw.aksb");
        const char *roe_policy = "read=eco_roe_ok\nnet=10.10.0.0/24:80,443\ntrace=eco_roe_trace.jsonl\n";
        int sign_roe_ok = comp_ok && AksBytecodeSignFileWithRoe(
            "eco_roe_raw.aksb", "eco_roe_signed.aksb", sk,
            AKS_CAP_FS_READ | AKS_CAP_NET, 1, roe_policy);
        AksCryptoSecureZero(sk, sizeof(sk));

        int roe_run_ok = 0;
        int roe_tamper_rejected = 0;
        if (sign_roe_ok) {
            eco_reset_sec();
            gRequireSignedBytecode = 1;
            memcpy(gVerifyPubkey, pk, 32);
            gVerifyPubkeySet = 1;
            VM *vm = VMNew();
            if (VMLoad(vm, "eco_roe_signed.aksb") && VMRun(vm)) roe_run_ok = 1;
            VMFree(vm);
            AksCapSetRoeLock(0);
            AksCapCloseTraceFile();

            /* Tamper 1 byte inside embedded AKSROE01 metadata and ensure verification rejects */
            FILE *ft = fopen("eco_roe_signed.aksb", "r+b");
            if (ft) {
                fseek(ft, 136, SEEK_SET);
                uint8_t ch = 0;
                if (fread(&ch, 1, 1, ft) == 1) {
                    fseek(ft, 136, SEEK_SET);
                    ch ^= 0xFFu;
                    fwrite(&ch, 1, 1, ft);
                }
                fclose(ft);
                VM *vm2 = VMNew();
                roe_tamper_rejected = !VMLoad(vm2, "eco_roe_signed.aksb");
                VMFree(vm2);
            }
            AksCapResetRules();
            eco_reset_sec();
        }
        int roe_trace_ok = FileContainsText("eco_roe_trace.jsonl", "\"decision\":\"deny\"") &&
                           FileContainsText("eco_roe_trace.jsonl", "\"decision\":\"allow\"");
        remove("eco_roe_raw.aksb");
        remove("eco_roe_signed.aksb");
        remove("eco_roe_trace.jsonl");
        PkgRemoveDirRecursive("eco_roe_ok");
        PkgRemoveDirRecursive("eco_roe_evil");

        if (comp_ok && sign_roe_ok && roe_run_ok && roe_tamper_rejected && roe_trace_ok) {
            printf("PASS: [AKSBSEC1 + AKSROE01 baked rules-of-engagement, tamper check & lockdown audit]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [ROE/Lockdown: comp=%d sign=%d run=%d tamper=%d trace=%d]\n",
                   comp_ok, sign_roe_ok, roe_run_ok, roe_tamper_rejected, roe_trace_ok);
            g_fail_count++;
        }
    }

    {
        /* Verify SecHttp.SendRaw, SecNet.CidrHosts, SecNet.BannerScan & grammar fuzz helpers. */
        EcoLoopSrv srv;
        int srv_ok = EcoStartLoopback(&srv, 2);
        if (srv_ok) {
#ifdef _WIN32
            HANDLE th = CreateThread(NULL, 0, EcoLoopThread, &srv, 0, NULL);
#else
            pthread_t th;
            pthread_create(&th, NULL, EcoLoopThread, &srv);
#endif
            char scope_spec[64];
            snprintf(scope_spec, sizeof(scope_spec), "127.0.0.1:%d", srv.port);
            eco_reset_sec();
            AksCapResetRules();
            gLockdownMode = 1;
            gCapAllowMask = AKS_CAP_NET;
            AksCapAddNetScope(scope_spec);

            char src_buf[1024];
            snprintf(src_buf, sizeof(src_buf),
                "let cidrs = SecNet.CidrHosts(\"192.168.10.0/30\");\n"
                "if (!(len(cidrs) == 2 && cidrs[0] == \"192.168.10.1\")) { throw \"proto_1\"; }\n"
                "let raw = \"GET /smug HTTP/1.1\\r\\nHost: test\\r\\nX-Raw: 1\\r\\n\\r\\n\";\n"
                "let r = SecHttp.SendRaw(\"127.0.0.1\", %d, false, raw, 2000);\n"
                "if (!(r.ok && r.status == 200 && contains(r.raw, \"PONG\"))) { throw \"proto_2\"; }\n"
                "let scan = SecNet.BannerScan([\"127.0.0.1\"], [%d], 1500, \"PING\");\n"
                "if (!(len(scan) == 1 && scan[0].open && contains(scan[0].banner, \"PONG\"))) { throw \"proto_3\"; }\n"
                "let blocked = 0; try { SecNet.BannerScan([\"127.0.0.1\"], [22], 100, \"\"); } catch (e) { blocked = 1; }\n"
                "if (blocked != 1) { throw \"proto_4\"; }\n",
                srv.port, srv.port);
            int proto_ok = eco_run_src(src_buf);
            AksCapResetRules();
            eco_reset_sec();
#ifdef _WIN32
            if (th) { WaitForSingleObject(th, 5000); CloseHandle(th); }
#else
            pthread_join(th, NULL);
#endif
            AksFuzzSeed seeds[1];
            seeds[0].data = (uint8_t *)"{}"; seeds[0].len = 2;
            uint8_t mut[256];
            srand(42);
            int got_http = 0, got_json = 0, got_tlv = 0;
            for (int i = 0; i < 40; i++) {
                size_t l1 = AksFuzzMutateWithMode("http", seeds, 1, NULL, 0, mut, sizeof(mut));
                for (size_t k = 0; k + 8 <= l1; k++) { if (memcmp(mut + k, "HTTP/1.1", 8) == 0) got_http = 1; }
            }
            for (int i = 0; i < 40; i++) {
                size_t l2 = AksFuzzMutateWithMode("json", seeds, 1, NULL, 0, mut, sizeof(mut));
                if (l2 >= 2 && (mut[0] == '{' || mut[0] == '[')) got_json = 1;
            }
            for (int i = 0; i < 40; i++) {
                size_t l3 = AksFuzzMutateWithMode("tlv", seeds, 1, NULL, 0, mut, sizeof(mut));
                if (l3 >= 4) got_tlv = 1;
            }
            if (proto_ok && got_http && got_json && got_tlv) {
                printf("PASS: [SecHttp.SendRaw, SecNet.CidrHosts/BannerScan & grammar fuzz modes]\n");
                g_pass_count++;
            } else {
                printf("FAIL: [Proto/Fuzz: proto=%d h=%d j=%d t=%d]\n",
                       proto_ok, got_http, got_json, got_tlv);
                g_fail_count++;
            }
        } else {
            printf("FAIL: [Could not bind loopback socket]\n");
            g_fail_count++;
        }
    }

    /* Core/Beta/Experimental hardening regressions */
    {
        /* Core >32-arg async + spread OPAPPLY + Beta Yara nibble wildcards + FheFree ctx isolation */
        int aks_hard_ok = eco_run_src(
            "async fn asum(...rest): int {\n"
            "  let mut s = 0;\n"
            "  for (x in rest) { s = s + x; }\n"
            "  return s;\n"
            "}\n"
            "fn vsum(...rest): int {\n"
            "  let mut s = 0;\n"
            "  for (x in rest) { s = s + x; }\n"
            "  return s;\n"
            "}\n"
            "let t36 = asum(1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1);\n"
            "let a40 = [1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1];\n"
            "if (await t36 != 36 || vsum(...a40) != 40) { throw \"var36\"; }\n"
            "let raw_b = SecBin.HexDecode(\"4d5a1f2b\");\n"
            "let y_ok = SecBin.YaraScan(raw_b, \"4D ?A 1? 2B\");\n"
            "let y_no = SecBin.YaraScan(raw_b, \"4D ?B 1? 2B\");\n"
            "if (!(len(y_ok) == 1 && y_ok[0] == 0 && len(y_no) == 0)) { throw \"yara_nib\"; }\n"
            "let fk1 = FheKeygen();\n"
            "let fk2 = FheKeygen();\n"
            "let fct2 = FheEncrypt(fk2, 77);\n"
            "FheFree(fk1);\n"
            "if (FheDecrypt(fk2, fct2) != 77) { throw \"fhe_iso\"; }\n"
            "FheFree(fk2);\n");

        /* Beta ChaCha20-Poly1305 short key/iv/tag bounds rejection */
        uint8_t k16[16] = {0}, iv8[8] = {0}, pt4[4] = {1,2,3,4}, ct4[4] = {0}, tag16[16] = {0};
        uint8_t k32[32] = {0}, iv12[12] = {0};
        int cc_rej_k = !Chacha20Poly1305EncryptC(k16, 16, iv12, 12, NULL, 0, pt4, 4, ct4, tag16, 16);
        int cc_rej_iv = !Chacha20Poly1305EncryptC(k32, 32, iv8, 8, NULL, 0, pt4, 4, ct4, tag16, 16);
        int cc_rej_tag = !Chacha20Poly1305DecryptC(k32, 32, iv12, 12, NULL, 0, ct4, 4, tag16, 8, ct4);

        /* Experimental CRDT state-hash convergence + corrupt payload rejection */
        AksCrdtReplica cr1, cr2;
        AksCrdtInit(&cr1, 1);
        AksCrdtInit(&cr2, 2);
        AksCrdtMapPut(&cr1, "k1", "value_prefix_0123456789012345678901234567890123456789_A", 10);
        AksCrdtMapPut(&cr2, "k1", "value_prefix_0123456789012345678901234567890123456789_B", 11);
        uint8_t *cb1 = NULL, *cb2 = NULL; size_t cl1 = 0, cl2 = 0;
        AksCrdtSerialize(&cr1, &cb1, &cl1);
        AksCrdtSerialize(&cr2, &cb2, &cl2);
        uint8_t bad_crdt[3] = {0x41, 0x4b, 0x53};
        int cr_bad = !AksCrdtMergeBytes(&cr1, bad_crdt, sizeof(bad_crdt));
        int cr_m1 = cb2 && AksCrdtMergeBytes(&cr1, cb2, cl2);
        int cr_m2 = cb1 && AksCrdtMergeBytes(&cr2, cb1, cl1);
        char h1[65] = {0}, h2[65] = {0};
        AksCrdtStateHash(&cr1, h1);
        AksCrdtStateHash(&cr2, h2);
        free(cb1); free(cb2);
        int crdt_ok = cr_bad && cr_m1 && cr_m2 && strcmp(h1, h2) == 0;

        /* Experimental @dp NaN release rejection + un-noised branch leak detection */
        AksDpLedger dpl; AksDpLedgerInit(&dpl, 1.0, 1e-6);
        AksDpReleaseReport dpr = {0};
        int dp_nan_rej = !AksDpReleaseLaplace(&dpl, (double)NAN, 10.0, 0.5, &dpr);
        AksDpAnalyzeReport dpa = {0};
        int dp_branch_rej = !AksDpAnalyzeProgram(
            "fn bad_br(priv_x: int): int { if (priv_x > 10) { return 1; } return 0; }\n", &dpa);

        /* Experimental ZK-VM is_arith tamper rejection + HotUpgrade forbidden AST rejection */
        AksZkExecProof *zpf = (AksZkExecProof *)calloc(1, sizeof(AksZkExecProof));
        AksZkReport zrp = {0};
        int zk_p = zpf && AksZkProveProgram("let mut s = 1; s = s + 2; let __aks_zk_ret = s;\n", zpf, &zrp);
        if (zpf) zpf->boundary_first.row.is_arith ^= 1;
        int zk_tamper_rej = zk_p && !AksZkVerifyExecProof(zpf, zpf->program_digest, NULL);
        free(zpf);

        AksHotUpgradeReport hup = {0};
        int hu_rej = !AksHotUpgradeSimulate(
            "let mut x = 1;\nfn ok(): int { return x; }\n",
            "let mut x = 1;\nfn ok(): int { unsafe { asm { \"nop\" }; } return x; }\n",
            "x", "ok", 0, &hup) && !hup.upgraded && !hup.rolled_back;

        /* Experimental TimeTravel delta replay counterfactual fork */
        AksTtSession *tts = AksTtRunSession("let mut x = 10; x = x + 5; let y = x * 2;\n");
        AksTtForkReport tfr = {0};
        int tt_ok = (tts && tts->step_count > 2 &&
                     AksTtForkCounterfactual(tts, 1, "x", 100, &tfr) && tfr.forked);
        AksTtFreeSession(tts);

        /* Beta B2 CryptoScrypt validation + JWT alg-confusion + CapSandbox port=0 guard */
        uint8_t dk_bad[16] = {0};
        int sc_bad_n = !CryptoScrypt((const uint8_t *)"p", 1, (const uint8_t *)"s", 1, 1000, 8, 1, dk_bad, 16);
        int jwt_none_rej = eco_run_src(
            "let none_tok = \"eyJhbGciOiJub25lIn0.eyJhZG1pbiI6dHJ1ZX0.YWJj\";\n"
            "if (SecJwt.VerifyHs256(none_tok, \"secret\")) { throw \"jwt_none\"; }\n");
        eco_reset_sec();
        AksCapResetRules();
        gLockdownMode = 1;
        gCapAllowMask = AKS_CAP_NET;
        AksCapAddNetScope("127.0.0.1:443");
        int net_p0_ok = eco_run_src(
            "let blk = 0; try { SecNet.BannerScan([\"127.0.0.1\"], [80], 50, \"\"); } catch (e) { blk = 1; }\n"
            "if (blk != 1) { throw \"net_p0\"; }\n");
        AksCapResetRules();
        eco_reset_sec();
        if (!(sc_bad_n && jwt_none_rej && net_p0_ok)) {
            printf("FAIL: [Beta B1/B2 guards sc=%d jwt=%d]\n", sc_bad_n, jwt_none_rej);
            g_fail_count++;
        }

        /* Phase 3 Experimental regressions: FO KEM tamper rejection, ZkPq no-overwrite, FHE ctx isolation, CRDT >16 replica IDs */
        PqKemPublicKey pk_fo; PqKemSecretKey sk_fo; PqKemCiphertext ct_fo;
        uint8_t k_enc[32] = {0}, k_dec_ok[32] = {0}, k_dec_bad[32] = {0};
        AksPqKemKeygen(&pk_fo, &sk_fo);
        AksPqKemEncaps(&pk_fo, &ct_fo, k_enc);
        AksPqKemDecaps(&sk_fo, &pk_fo, &ct_fo, k_dec_ok);
        ct_fo.v.coeff[0] ^= 1u;
        AksPqKemDecaps(&sk_fo, &pk_fo, &ct_fo, k_dec_bad);
        int kem_fo_ok = (memcmp(k_enc, k_dec_ok, 32) == 0 && memcmp(k_enc, k_dec_bad, 32) != 0);
        uint8_t u1_pk[32] = {1}, u2_pk[32] = {2};
        int zku_ok = AksZkPqRegisterUser("alice_p3", u1_pk) && !AksZkPqRegisterUser("alice_p3", u2_pk);
        int fhe_ctx_iso = eco_run_src(
            "let k1 = FheKeygen(); let k2 = FheKeygen();\n"
            "let c1 = FheEncrypt(k1, 5); let c2 = FheEncrypt(k2, 7);\n"
            "if (FheAdd(c1, c2) != -1 || FheDecrypt(k2, c1) != 0) { throw \"fhe_ctx\"; }\n"
            "FheFree(k1); FheFree(k2);\n");
        AksCrdtReplica cr17; AksCrdtInit(&cr17, 17);
        int crdt_id_ok = (cr17.self_id == 17);

        if (kem_fo_ok && zku_ok && fhe_ctx_iso && crdt_id_ok && sc_bad_n && jwt_none_rej && net_p0_ok && aks_hard_ok && cc_rej_k && cc_rej_iv && cc_rej_tag &&
            crdt_ok && dp_nan_rej && dp_branch_rej && zk_tamper_rej && hu_rej && tt_ok) {
            printf("PASS: [Hardening Regressions: async/apply36, Yara nibble, FheFree, ChaCha, CRDT, DP, ZK, HotUp, TT]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Hardening Regressions] aks=%d cc=%d/%d/%d crdt=%d dp=%d/%d zk=%d hu=%d tt=%d\n",
                   aks_hard_ok, cc_rej_k, cc_rej_iv, cc_rej_tag, crdt_ok,
                   dp_nan_rej, dp_branch_rej, zk_tamper_rej, hu_rej, tt_ok);
            g_fail_count++;
        }
    }

    printf("\nTest Results: %d Passed, %d Failed\n", g_pass_count, g_fail_count);
    return g_fail_count > 0 ? 1 : 0;
}
