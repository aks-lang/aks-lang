// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "compiler.h"
#include "parser.h"
#include "pkg.h"
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

char *gProgramName = "ecosystem_tests";

static int g_pass_count = 0;
static int g_fail_count = 0;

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

int main(void) {
    printf("Running Ecosystem & Package Manager C Unit Tests\n\n");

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

    // Cleanup generated test files
    remove("aks.json");
    remove("test_sec_key.private.pem");
    remove("test_sec_key.public.pem");
    remove("test_sbom.json");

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

    printf("\nTest Results: %d Passed, %d Failed\n", g_pass_count, g_fail_count);
    return g_fail_count > 0 ? 1 : 0;
}
