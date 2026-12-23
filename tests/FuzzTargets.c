// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Unified compiler, parser, MIR, and bytecode deserializer fuzz/crash harness.
// Supports both coverage-guided libFuzzer (`-DAKS_LIBFUZZER`) and standalone
// deterministic seeded mutation runs compiled into CI and ASan+UBSan gates.

#include "value.h"
#include "parser.h"
#include "ast.h"
#include "compiler.h"
#include "aksmir.h"
#include "vm.h"
#include "secret_taint.h"
#include "cap_sandbox.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef AKS_LIBFUZZER
const char *gProgramName = "aks_fuzzer";
#else
const char *gProgramName = "aks_fuzz_targets";
#endif

static uint64_t FuzzXorShift64(uint64_t *state) {
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static void FuzzSourceInput(const uint8_t *data, size_t size) {
    if (!data || size == 0 || size > 16384) return;
    char *src = (char *)malloc(size + 1);
    if (!src) return;
    memcpy(src, data, size);
    src[size] = '\0';

    int had_err = 0;
    Node *prog = Parse(src, &had_err);
    if (prog && !had_err) {
        Compiler *c = CompNew();
        if (c) {
            if (CompCompile(c, prog)) {
                AksSecretVerifyReport srep;
                (void)AksSecretVerifyAst(prog, 1, &srep);
                MIRModule *m = MIRLowerProgram(prog, NULL);
                if (m) {
                    (void)MIRVerify(m, NULL);
                    MIRFreeModule(m);
                }
            }
            CompFree(c);
        }
    }
    if (prog) {
        NodeFree(prog);
    }
    free(src);
}

static void FuzzBytecodeInput(const uint8_t *data, size_t size) {
    if (!data || size > 65536) return;
    const char *tmp_path = "build_fuzz_input.aksb";
    FILE *f = fopen(tmp_path, "wb");
    if (!f) return;
    if (size > 0) {
        fwrite(data, 1, size, f);
    }
    fclose(f);

    VM *vm = VMNew();
    if (vm) {
        vm->is_nested_subvm = 1;
        (void)VMLoad(vm, tmp_path);
        VMFree(vm);
    }
    remove(tmp_path);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size < 2) return 0;
    if ((data[0] & 1u) == 0) {
        FuzzSourceInput(data + 1, size - 1);
    } else {
        FuzzBytecodeInput(data + 1, size - 1);
    }
    return 0;
}

#ifndef AKS_LIBFUZZER
static const char *kSeedSources[] = {
    "fn main(): int { return 42; }\n",
    "let x = 1 ? 2 : 3;\n",
    "struct P { x: int, y: int }\nlet p = P { x: 1, y: 2 };\n",
    "let mut s = \"hi\"; let t = s; s;\n",
    "fn f(a: int): int { if (a > 0) { return a - 1; } else { return 0; } }\n",
    "@zkprove fn z(x: int): int { return x * x + 1; }\n",
    "@realtime(50) fn r(n: int): int { let mut s = 0; for (i in 0..4) { s = s + n; } return s; }\n",
    "enum E { A, B(int) }\nlet e = B(10);\nmatch (e) { case A => { 1; } case B(v) => { v; } }\n",
    "let a = [1, 2, 3]; let m = {\"k\": 1, \"v\": true};\n",
    "fn bad( {\n",
    "let x = 1 + * / ;\n",
    "struct { : : }\n",
    "let y = true ? (false ? 1 : 2) : ; ;\n",
    "\"unterminated string\\n\x01\x02",
    "((((((((((((((((((((((((1))))))))))))))))))))))))\n",
    "fn rec() { return rec(); }\n",
    "@secret let k = \"s\"; println(k);\n",
    "@secret let k = \"s\"; let fns = [LogInfo]; fns[0](k);\n",
    "fn apply(cb, x) { cb(x); } @secret let k = \"s\"; apply(LogInfo, k);\n",
    "@secret let k = \"s\"; let d = SecretDeclassify(k, \"\");\n",
    "@secret let k = \"s\"; let d = SecretDeclassify(k, \"ok\"); println(d);\n",
    "fn r(x, n) { if (n <= 0) { return x; } return r(x, n - 1); } @secret let k = \"s\"; r(k, 1);\n",
    "@secret let k = \"s\"; let m = HashMap(); m.Put(\"t\", k); println(m.Get(\"t\"));\n",
    "@secret let k = \"s\"; let m = { \"t\": k }; println(m);\n",
    "@secret let k = \"s\"; panic(k);\n",
    "@secret let k = \"s\"; let f = fn(x) { println(x); }; f(k);\n",
    NULL
};

int main(void) {
    printf("Running AKS Compiler & Bytecode Fuzz/Crash Regression Suite...\n");

    int source_cases = 0;
    uint64_t rng = 0x5A17C0DECAFEBABEULL;
    for (int s = 0; kSeedSources[s] != NULL; s++) {
        size_t len = strlen(kSeedSources[s]);
        FuzzSourceInput((const uint8_t *)kSeedSources[s], len);
        source_cases++;

        char mutbuf[512];
        for (int m = 0; m < 6; m++) {
            size_t copylen = len < sizeof(mutbuf) - 1 ? len : sizeof(mutbuf) - 1;
            memcpy(mutbuf, kSeedSources[s], copylen);
            if (copylen > 0) {
                uint64_t r = FuzzXorShift64(&rng);
                size_t idx = (size_t)(r % copylen);
                if (m % 3 == 0) {
                    mutbuf[idx] ^= (char)(1u << ((r >> 8) & 7u));
                } else if (m % 3 == 1) {
                    copylen = idx;
                } else {
                    mutbuf[idx] = (char)((r >> 16) & 0x7Fu);
                }
            }
            FuzzSourceInput((const uint8_t *)mutbuf, copylen);
            source_cases++;
        }
    }

    int bytecode_cases = 0;
    uint8_t bbuf[256];
    static const uint8_t valid_hdr[16] = {
        0x41, 0x4B, 0x53, 0x42, /* magic/probe header bytes */
        0x01, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x00, 0x00,
        0xFF, 0xFF, 0xFF, 0x7F
    };
    FuzzBytecodeInput(NULL, 0);
    for (size_t trunc = 0; trunc <= sizeof(valid_hdr); trunc++) {
        FuzzBytecodeInput(valid_hdr, trunc);
        bytecode_cases++;
    }
    for (int iter = 0; iter < 40; iter++) {
        size_t sz = (size_t)(FuzzXorShift64(&rng) % (sizeof(bbuf) - 1)) + 1;
        for (size_t i = 0; i < sz; i++) {
            bbuf[i] = (uint8_t)(FuzzXorShift64(&rng) & 0xFFu);
        }
        if (iter % 4 == 0 && sz >= 4) {
            memcpy(bbuf, valid_hdr, 4);
        } else if (iter % 4 == 1 && sz >= 4) {
            /* Real AKSMAGIC (0x534B4100) little-endian + valid version (AKSVERSION) + random body */
            bbuf[0] = 0x00; bbuf[1] = 0x41; bbuf[2] = 0x4B; bbuf[3] = 0x53;
            if (sz >= 8) { bbuf[4] = (uint8_t)AKSVERSION; bbuf[5] = 0x00; bbuf[6] = 0x00; bbuf[7] = 0x00; }
        }
        FuzzBytecodeInput(bbuf, sz);
        bytecode_cases++;
    }

    int url_cases = 0;
    static const struct { const char *url; int expect_ok; const char *expect_host; int expect_port; } kUrlCases[] = {
        { "https://api.example.com/v1/me", 1, "api.example.com", 443 },
        { "HTTPS://API.EXAMPLE.COM:8443/x", 1, "api.example.com", 8443 },
        { "http://localhost:8080/", 1, "localhost", 8080 },
        { "https://[::1]:9443/check", 1, "::1", 9443 },
        { "https://user:pass@api.example.com/me", 0, "", 0 },
        { "https://api.example.com@evil.test/x", 0, "", 0 },
        { "https://api.example.com:443abc/me", 0, "", 0 },
        { "https://api.example.com:+443/me", 0, "", 0 },
        { "https://api.example.com:0/me", 0, "", 0 },
        { "https://api.example.com:70000/me", 0, "", 0 },
        { "https://api.example.com./me", 0, "", 0 },
        { "https://api.example.com%2eevil.test/me", 0, "", 0 },
        { "https://evil\\@api.example.com/me", 0, "", 0 },
        { "https://api.example.com\r\n/me", 0, "", 0 },
        { "https://[::1]:443:80/x", 0, "", 0 },
        { "https://[::1", 0, "", 0 },
        { "", 0, "", 0 },
        { NULL, 0, NULL, 0 }
    };
    for (int i = 0; kUrlCases[i].url != NULL; i++) {
        char host[256]; int port = -1;
        int ok = AksCapParseUrlHostPort(kUrlCases[i].url, host, sizeof(host), &port);
        if (ok != kUrlCases[i].expect_ok || port != kUrlCases[i].expect_port) {
            fprintf(stderr, "FAIL: URL parse case %d (%s): got ok=%d host='%s' port=%d\n",
                    i, kUrlCases[i].url, ok, host, port);
            return 1;
        }
        if (!ok && (host[0] != '\0' || port != 0)) {
            fprintf(stderr, "FAIL: URL parse failure did not clear outputs for case %d\n", i);
            return 1;
        }
        if (ok && kUrlCases[i].expect_host) {
            const char *a = host, *b = kUrlCases[i].expect_host;
            while (*a && *b) {
                char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
                char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
                if (ca != cb) break;
                a++; b++;
            }
            if (*a || *b) {
                fprintf(stderr, "FAIL: URL parse host mismatch case %d: got '%s', expected '%s'\n",
                        i, host, kUrlCases[i].expect_host);
                return 1;
            }
        }
        url_cases++;
    }
    for (int i = 0; i < 64; i++) {
        char ubuf[128];
        size_t n = (size_t)(FuzzXorShift64(&rng) % 80) + 1;
        memcpy(ubuf, "https://", n < 8 ? n : 8);
        for (size_t j = (n < 8 ? n : 8); j < n; j++) {
            ubuf[j] = (char)(FuzzXorShift64(&rng) & 0x7Fu);
        }
        ubuf[n] = '\0';
        char host[256]; int port = -1;
        int ok = AksCapParseUrlHostPort(ubuf, host, sizeof(host), &port);
        if (!ok && (host[0] != '\0' || port != 0)) {
            fprintf(stderr, "FAIL: fuzz URL failure did not clear output\n");
            return 1;
        }
        url_cases++;
    }
    if (AksCapRequiredForStdlib("FileSystemMakeDir") != AKS_CAP_FS_WRITE) {
        fprintf(stderr, "FAIL: FileSystemMakeDir must require AKS_CAP_FS_WRITE\n");
        return 1;
    }
    AksCapResetRules();
    if (AksCapAddNetScope("api.example.com:443xyz") != 0 ||
        AksCapAddNetScope("1.2.3.0/24foo") != 0 ||
        AksCapAddNetScope("[::1]:443") != 1) {
        fprintf(stderr, "FAIL: AksCapAddNetScope validation mismatch\n");
        return 1;
    }
    {
        char exp[64], tiny[4]; int restr = 0;
        if (AksCapExportNetAllowList(exp, sizeof(exp), &restr) != 1 || !restr || strcmp(exp, "[::1]:443") != 0) {
            fprintf(stderr, "FAIL: AksCapExportNetAllowList IPv6 export got '%s' (restr=%d)\n", exp, restr);
            return 1;
        }
        if (AksCapExportNetAllowList(tiny, sizeof(tiny), &restr) != -1 || tiny[0] != '\0') {
            fprintf(stderr, "FAIL: AksCapExportNetAllowList must fail closed on truncation\n");
            return 1;
        }
    }
    AksCapResetRules();
    {
        int he = 0;
        const char *leak_cases[] = {
            "@secret let k = \"s\"; let m = HashMap(); m.Put(\"t\", k); println(m.Get(\"t\"));\n",
            "@secret let k = \"s\"; let m = { \"t\": k }; println(m);\n",
            "@secret let k = \"s\"; panic(k);\n",
            "@secret let k = \"s\"; TcpWrite(0, k);\n",
            "@secret let k = \"s\"; HttpPut(\"https://example.com\", k);\n",
            NULL
        };
        for (int i = 0; leak_cases[i] != NULL; i++) {
            Node *nast = Parse(leak_cases[i], &he);
            AksSecretVerifyReport srep;
            if (!nast || he || AksSecretVerifyAst(nast, 1, &srep)) {
                fprintf(stderr, "FAIL: SecretFlow failed to block bypass case %d: %s\n", i, leak_cases[i]);
                if (nast) NodeFree(nast);
                return 1;
            }
            NodeFree(nast);
        }
    }
    printf("PASS: [Compiler + Parser + MIR Fuzz Corpus: %d inputs cleanly processed]\n",
           source_cases);
    printf("PASS: [Bytecode Deserializer (.aksb) Fuzz Corpus: %d malformed payloads rejected safely]\n",
           bytecode_cases);
    printf("PASS: [URL Authority Fuzz & Invariant Corpus: %d cases verified]\n",
           url_cases);
    return 0;
}
#endif
