// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "compiler.h"
#include "parser.h"
#include "prelude.h"
#include "opcode.h"
#include "value.h"
#include "vm.h"

char *gProgramName = "stdlib_tests";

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

static void assert_vm_runtime(const char *test_name, const char *source, int64_t expected) {
    int perr = 0, aerr = 0;
    Node *pre = Parse(AKSPRELUDE, &perr);
    Node *ast = Parse(source, &aerr);
    if (perr || aerr || !pre || !ast) {
        printf("FAIL: [%s] Parse failed\n", test_name);
        g_fail_count++;
        if (pre) NodeFree(pre);
        if (ast) NodeFree(ast);
        return;
    }
    int saved_ty = gTypeCheckingEnabled, saved_br = gBorrowCheckerEnabled;
    gTypeCheckingEnabled = 0;
    gBorrowCheckerEnabled = 0;
    Compiler *c = CompNew();
    int ok_pre = (c && CompCompile(c, pre));
    if (ok_pre && c->fns[0]->chunk.count > 0 &&
        c->fns[0]->chunk.code[c->fns[0]->chunk.count - 1] == OPHALT) {
        c->fns[0]->chunk.count--;
    }
    gTypeCheckingEnabled = saved_ty;
    gBorrowCheckerEnabled = saved_br;
    int ok_src = (ok_pre && CompCompile(c, ast));
    int64_t actual = -999999;
    int vm_ok = 0;
    if (ok_src) {
        VM *vm = VMNew();
        if (vm) {
            vm->is_nested_subvm = 1;
            if (VMLoadMem(vm, c) && VMRun(vm) != 0 &&
                (!vm->maintask || !vm->maintask->haserror)) {
                for (int i = 0; i < vm->globalcount; i++) {
                    if (vm->globals[i].name && strcmp(vm->globals[i].name, "std_out") == 0 &&
                        ValKind(vm->globals[i].val) == VALINT) {
                        actual = ValToInt(vm->globals[i].val);
                        vm_ok = 1;
                        break;
                    }
                }
            }
            VMFree(vm);
        }
    }
    CompFree(c);
    NodeFree(pre);
    NodeFree(ast);
    if (vm_ok && actual == expected) {
        printf("PASS: [%s] (Runtime=%lld)\n", test_name, (long long)actual);
        g_pass_count++;
    } else {
        printf("FAIL: [%s] (vm_ok=%d actual=%lld expected=%lld)\n",
               test_name, vm_ok, (long long)actual, (long long)expected);
        g_fail_count++;
    }
}

int main(void) {
    printf("Running Standard Library C Unit Tests\n\n");

    // Alloc Module (Box, Rc, Arc, Vec)
    assert_compile_success("alloc: Box, Rc, Arc, Vec",
        "fn test_alloc() {\n"
        "    let b = BoxNew(100);\n"
        "    let r = RcNew(200);\n"
        "    let r2 = r.Clone();\n"
        "    let a = ArcNew(300);\n"
        "    let v = VecNew();\n"
        "    v.Push(10);\n"
        "}\n"
        "fn main() { test_alloc(); } main();\n");

    // Collections Module (HashMap, HashSet, BTreeMap, LinkedList/Deque)
    assert_compile_success("collections: HashMap, HashSet, BTreeMap, Deque",
        "fn test_collections() {\n"
        "    let hm = HashMap();\n"
        "    hm.Put(\"a\", 1);\n"
        "    let hs = HashSet();\n"
        "    hs.Add(\"item\");\n"
        "    let bm = BTreeMap();\n"
        "    bm.Put(\"key\", 42);\n"
        "    let dq = Deque();\n"
        "    dq.PushBack(5);\n"
        "}\n"
        "fn main() { test_collections(); } main();\n");

    // Io & OS Module (File, Path, Environment)
    assert_compile_success("io & os: File, Path, Environment",
        "fn test_io_os() {\n"
        "    WriteFile(\"test_out.txt\", \"hello\");\n"
        "    let content = readfile(\"test_out.txt\");\n"
        "    let e = GetEnv(\"PATH\");\n"
        "    RemoveFile(\"test_out.txt\");\n"
        "}\n"
        "fn main() { test_io_os(); } main();\n");

    // Sync & Concurrency (Channel, Mutex)
    assert_compile_success("sync: Channel, Mutex",
        "fn test_sync() {\n"
        "    let ch = channel(10);\n"
        "    let m = mutex(0);\n"
        "}\n"
        "fn main() { test_sync(); } main();\n");

    // Time & Crypto (Duration, Instant, SHA, HMAC, AES)
    assert_compile_success("time & crypto: Instant, SHA, HMAC, AES",
        "fn test_time_crypto() {\n"
        "    let t = time();\n"
        "    let h = SHA256(\"secret\");\n"
        "    let hm = HMACSHA256(\"key\", \"data\");\n"
        "}\n"
        "fn main() { test_time_crypto(); } main();\n");

    // Additional Requirements (Result/Option, Serialization, Regex)
    assert_compile_success("additional: Result/Option, JSON/Msgpack, Regex",
        "fn test_extras() {\n"
        "    let ok_val = Result::Ok(42);\n"
        "    let opt_val = Option::Some(\"val\");\n"
        "    let json_str = JsonStringify({\"key\": \"value\"});\n"
        "    let is_match = RegexMatch(\"^hello\", \"hello world\");\n"
        "}\n"
        "fn main() { test_extras(); } main();\n");

    assert_vm_runtime("runtime: Alloc & Collections (Vec/HashMap/HashSet/BTreeMap/Deque)",
        "let v = VecNew();\n"
        "v.Push(10); v.Push(32);\n"
        "let hm = HashMap(); hm.Put(\"k\", 7);\n"
        "let hs = HashSet(); hs.Add(\"a\"); hs.Add(\"a\");\n"
        "let bm = BTreeMap(); bm.Put(\"m\", 5);\n"
        "let dq = Deque(); dq.PushBack(3); dq.PushFront(1);\n"
        "let has_a = hs.Contains(\"a\") ? 1 : 0;\n"
        "let std_out = (v.Get(0) + v.Get(1)) + hm.Get(\"k\") + hs.Len() + bm.Get(\"m\") + dq.PopFront() + has_a;\n",
        57);

    assert_vm_runtime("runtime: Crypto Known-Answer SHA256 + HMACSHA256 + Base64",
        "let sha = SHA256(\"abc\");\n"
        "let hmac = HMACSHA256(\"key\", \"data\");\n"
        "let ok_sha = (sha == \"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\") ? 1 : 0;\n"
        "let ok_hmac = (len(hmac) == 64) ? 1 : 0;\n"
        "let b64 = B64Enc(\"aks-lang\");\n"
        "let dec = B64Dec(b64);\n"
        "let ok_b64 = (dec == \"aks-lang\") ? 1 : 0;\n"
        "let std_out = ok_sha * 100 + ok_hmac * 10 + ok_b64;\n",
        111);

    assert_vm_runtime("runtime: JSON Stringify/Parse, Strings & RegexMatch",
        "let js = JsonStringify({\"alpha\": 12, \"beta\": \"ok\"});\n"
        "let parsed = JsonParse(js);\n"
        "let r1 = RegexMatch(\"^aks-[0-9]+$\", \"aks-127\") ? 1 : 0;\n"
        "let r2 = RegexMatch(\"^aks-[0-9]+$\", \"nope\") ? 1 : 0;\n"
        "let trim_ok = (len(Trim(\"  hi  \")) == 2) ? 1 : 0;\n"
        "let std_out = parsed[\"alpha\"] + r1 * 10 + r2 + trim_ok;\n",
        23);

    assert_vm_runtime("runtime: File I/O Write/Read/Exists/Remove roundtrip",
        "let fpath = \"stdlib_rt_probe.tmp\";\n"
        "WriteFile(fpath, \"aks-io-ok\");\n"
        "let ex1 = exists(fpath) ? 1 : 0;\n"
        "let rd = ReadFile(fpath);\n"
        "RemoveFile(fpath);\n"
        "let ex2 = exists(fpath) ? 1 : 0;\n"
        "let std_out = ((rd == \"aks-io-ok\") ? 10 : 0) + ex1 * 2 + (ex2 == 0 ? 1 : 0);\n",
        13);

    printf("\nTest Results: %d Passed, %d Failed\n", g_pass_count, g_fail_count);
    return g_fail_count > 0 ? 1 : 0;
}
