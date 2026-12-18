// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "compiler.h"
#include "compiler_internal.h"
#include "diagnostic.h"
#include "parser.h"

char *gProgramName = "borrow_checker_tests";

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
        printf("FAIL: [%s] Expected clean compilation, but borrow check or compile error occurred\n", test_name);
        g_fail_count++;
    }
}

typedef struct {
    char codes[64][16];
    char messages[64][256];
    int count;
} DiagCapture;

static void capture_diag(const Diagnostic *d, void *userdata) {
    DiagCapture *cap = (DiagCapture *)userdata;
    if (!d || !cap || cap->count >= 64) return;
    snprintf(cap->codes[cap->count], sizeof(cap->codes[cap->count]), "%s", d->code);
    snprintf(cap->messages[cap->count], sizeof(cap->messages[cap->count]), "%s", d->message);
    cap->count++;
}

static void assert_compile_failure(const char *test_name, const char *source, const char *expected_substr) {
    int parseError = 0;
    Node *ast = Parse(source, &parseError);
    if (parseError || !ast) {
        if (ast) NodeFree(ast);
        printf("FAIL: [%s] Unexpected parse/syntax error instead of diagnostic '%s'\n",
               test_name, expected_substr ? expected_substr : "");
        g_fail_count++;
        return;
    }
    DiagCapture cap;
    memset(&cap, 0, sizeof(cap));
    DiagnosticSetHandler(capture_diag, &cap);
    Compiler *c = CompNew();
    int ok = CompCompile(c, ast);
    DiagnosticSetHandler(NULL, NULL);
    NodeFree(ast);
    CompFree(c);
    if (ok) {
        printf("FAIL: [%s] Expected compilation failure, but code compiled successfully\n", test_name);
        g_fail_count++;
        return;
    }
    if (expected_substr && expected_substr[0]) {
        int matched = 0;
        for (int i = 0; i < cap.count; i++) {
            if (strstr(cap.codes[i], expected_substr) != NULL ||
                strstr(cap.messages[i], expected_substr) != NULL) {
                matched = 1;
                break;
            }
        }
        if (!matched) {
            printf("FAIL: [%s] Expected diagnostic matching '%s', captured %d diagnostics (first='%s': '%s')\n",
                   test_name, expected_substr, cap.count,
                   cap.count > 0 ? cap.codes[0] : "",
                   cap.count > 0 ? cap.messages[0] : "");
            g_fail_count++;
            return;
        }
    }
    printf("PASS: [%s] (Diagnostic '%s' verified)\n",
           test_name, expected_substr ? expected_substr : "error");
    g_pass_count++;
}

int main(void) {
    printf("Running Borrow Checker C Unit Tests\n\n");

    // Should pass tests
    assert_compile_success("Simple immutable borrow",
        "fn main() { let x = 42; let r = &x; print(str(r)); } main();\n");

    assert_compile_success("Multiple immutable borrows",
        "fn main() { let x = 42; let r1 = &x; let r2 = &x; print(str(r1)); print(str(r2)); } main();\n");

    assert_compile_success("Borrow ends at scope exit",
        "fn main() {\n"
        "    let mut x = 42;\n"
        "    {\n"
        "        let r = &x;\n"
        "        print(str(r));\n"
        "    }\n"
        "    let m = &mut x;\n"
        "    print(str(m));\n"
        "}\n"
        "main();\n");

    assert_compile_success("Move without subsequent use",
        "fn main() { let x = \"hello\"; let y = x; print(y); } main();\n");

    assert_compile_success("Conditional move with re-initialization",
        "fn main() { let mut x = \"hello\"; let cond = true; if (cond) { let y = x; x = \"world\"; } print(x); } main();\n");

    assert_compile_success("Move inside loop with re-initialization",
        "fn main() { let mut x = \"item\"; let mut i = 0; while (i < 3) { let y = x; x = \"fresh\"; i = i + 1; } } main();\n");

    // Should fail tests
    assert_compile_failure("Mutable + immutable borrow simultaneously (E0502)",
        "fn main() { let mut x = 42; let r1 = &x; let r2 = &mut x; print(str(r1)); } main();\n",
        "E0502");

    assert_compile_failure("Custom variable names borrow conflict (E0502)",
        "fn main() { let mut custom_val = 42; let my_immut_ref = &custom_val; let my_mut_ref = &mut custom_val; print(str(my_immut_ref)); } main();\n",
        "E0502");

    assert_compile_failure("Two mutable borrows of same variable (E0499)",
        "fn main() { let mut x = 42; let r1 = &mut x; let r2 = &mut x; print(str(r1)); } main();\n",
        "E0499");

    assert_compile_failure("Use after move (E0382)",
        "fn main() { let x = \"hello\"; let y = x; print(x); } main();\n",
        "E0382");

    assert_compile_failure("Conditional move without re-initialization (E0382)",
        "fn main() { let x = \"hello\"; let cond = true; if (cond) { let y = x; } print(x); } main();\n",
        "E0382");

    assert_compile_failure("Move inside loop without re-initialization (E0382)",
        "fn main() { let x = \"item\"; let mut i = 0; while (i < 3) { let y = x; i = i + 1; } } main();\n",
        "E0382");

    assert_compile_failure("Return reference to local variable (E0515)",
        "fn getRef() { let x = 42; return &x; } fn main() { let r = getRef(); } main();\n",
        "E0515");

    assert_compile_failure("Mutate through immutable reference (E0596)",
        "fn main() { let x = 42; let r = &x; x = 100; print(str(r)); } main();\n",
        "E0596");

    /* Dynamic >256 borrows (exceeds old fixed 256 limit) */
    {
        size_t cap = 32768;
        char *src = (char *)malloc(cap);
        size_t pos = 0;
        pos += (size_t)snprintf(src + pos, cap - pos, "fn big_borrows() { let mut x = 10;\n");
        for (int i = 0; i < 300; i++) {
            pos += (size_t)snprintf(src + pos, cap - pos, "let b%d = &x;\n", i);
        }
        pos += (size_t)snprintf(src + pos, cap - pos, "let mut_conflict = &mut x;\nprint(str(b0));\n} big_borrows();\n");
        int pe = 0;
        Node *ast = Parse(src, &pe);
        Compiler *c = ast && !pe ? CompNew() : NULL;
        int ok = c ? CompCompile(c, ast) : 1;
        int errs = c ? c->error_count : 0;
        if (ast) NodeFree(ast);
        if (c) CompFree(c);
        free(src);
        if (!ok && errs >= 1) {
            printf("PASS: [>256 borrows conflict detected without silent drop]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [>256 borrows conflict was silently ignored!]\n");
            g_fail_count++;
        }
    }

    /* Dynamic >128 moves (exceeds old fixed 128 limit) */
    {
        size_t cap = 32768;
        char *src = (char *)malloc(cap);
        size_t pos = 0;
        pos += (size_t)snprintf(src + pos, cap - pos, "fn big_moves() {\n");
        for (int i = 0; i < 160; i++) {
            pos += (size_t)snprintf(src + pos, cap - pos, "let s%d = \"v\"; let m%d = s%d;\n", i, i, i);
        }
        pos += (size_t)snprintf(src + pos, cap - pos, "print(s159);\n} big_moves();\n");
        int pe = 0;
        Node *ast = Parse(src, &pe);
        Compiler *c = ast && !pe ? CompNew() : NULL;
        int ok = c ? CompCompile(c, ast) : 1;
        if (ast) NodeFree(ast);
        if (c) CompFree(c);
        free(src);
        if (!ok) {
            printf("PASS: [>128 moves use-after-move detected without silent drop]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [>128 moves use-after-move was silently ignored!]\n");
            g_fail_count++;
        }
    }

    /* Loop fixed-point emits single non-duplicate error on while/for */
    {
        int pe1 = 0, pe2 = 0, pe3 = 0;
        Node *a1 = Parse("fn wl() { let x = \"item\"; let mut i = 0; while (i < 3) { let y = x; i = i + 1; } } wl();\n", &pe1);
        Node *a2 = Parse("fn fl() { let x = \"item\"; for (let mut i = 0; i < 3; i = i + 1) { let y = x; } } fl();\n", &pe2);
        Node *a3 = Parse("fn fl_ok() { let mut x = \"item\"; for (let mut i = 0; i < 3; i = i + 1) { let y = x; x = \"ok\"; } } fl_ok();\n", &pe3);
        Compiler *c1 = CompNew(), *c2 = CompNew(), *c3 = CompNew();
        int ok1 = CompCompile(c1, a1), err1 = c1->error_count;
        int ok2 = CompCompile(c2, a2), err2 = c2->error_count;
        int ok3 = CompCompile(c3, a3), err3 = c3->error_count;
        NodeFree(a1); NodeFree(a2); NodeFree(a3);
        CompFree(c1); CompFree(c2); CompFree(c3);
        if (!ok1 && err1 == 1 && !ok2 && err2 == 1 && ok3 && err3 == 0) {
            printf("PASS: [Loop fixed-point analysis catches while/for moves with 0 duplicate errors]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Loop fixed-point failed: ok1=%d err1=%d ok2=%d err2=%d ok3=%d err3=%d]\n",
                   ok1, err1, ok2, err2, ok3, err3);
            g_fail_count++;
        }
    }

    /* Multi-Compiler state isolation (stale borrows/moves must never leak between sessions) */
    {
        int pe1 = 0, pe2 = 0;
        Node *bad_ast = Parse("fn f() { let mut x = \"a\"; let r = &mut x; let y = x; print(x); print(str(r)); } f();\n", &pe1);
        Node *ok_ast = Parse("fn f() { let mut x = 10; let r = &mut x; print(str(r)); } f();\n", &pe2);
        Compiler *c1 = CompNew();
        int bad_res = CompCompile(c1, bad_ast);
        Compiler *c2 = CompNew();
        int ok_res = CompCompile(c2, ok_ast);
        NodeFree(bad_ast); NodeFree(ok_ast);
        CompFree(c1); CompFree(c2);
        if (!bad_res && ok_res) {
            printf("PASS: [Per-Compiler OwnershipState isolation across interleaved compilations]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [OwnershipState leaked across Compiler instances]\n");
            g_fail_count++;
        }
    }

    /* Nested branch & aliasing & escaping ref tests */
    {
        int pe1 = 0, pe2 = 0, pe3 = 0;
        Node *a_branch = Parse("fn bm(c: int) { let x = \"moved\"; if (c > 0) { let y = x; } print(x); } bm(1);\n", &pe1);
        Node *a_alias = Parse("fn al() { let mut x = 10; let r1 = &x; let r2 = &mut x; print(str(r1)); print(str(r2)); } al();\n", &pe2);
        Node *a_esc = Parse("fn esc() -> &int { let x = 42; return &x; } esc();\n", &pe3);
        Compiler *c1 = CompNew(), *c2 = CompNew(), *c3 = CompNew();
        int ok1 = a_branch && !pe1 ? CompCompile(c1, a_branch) : 1;
        int ok2 = a_alias && !pe2 ? CompCompile(c2, a_alias) : 1;
        int ok3 = a_esc && !pe3 ? CompCompile(c3, a_esc) : 1;
        if (a_branch) NodeFree(a_branch);
        if (a_alias) NodeFree(a_alias);
        if (a_esc) NodeFree(a_esc);
        CompFree(c1); CompFree(c2); CompFree(c3);
        if (!ok1 && !ok2 && !ok3) {
            printf("PASS: [Branch move, &/&mut aliasing, and escaping local ref rejected cleanly]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Branch/Alias/Escape borrow rule missed: ok1=%d ok2=%d ok3=%d]\n", ok1, ok2, ok3);
            g_fail_count++;
        }
    }

    /* Shadowing symbol identity regressions (Case A: outer str / inner int; Case B: outer int / inner str) */
    assert_compile_success("Shadowing Case A: outer string shadowed by inner copy int compiles",
        "let x = \"outer\";\n"
        "{\n"
        "    let x = 42;\n"
        "    let y = x;\n"
        "    print(x);\n"
        "}\n");

    assert_compile_failure("Shadowing Case B: outer int shadowed by moved inner string fails E0382",
        "let x = 42;\n"
        "{\n"
        "    let x = \"inner\";\n"
        "    let y = x;\n"
        "    print(x);\n"
        "}\n",
        "E0382");

    assert_compile_success("Shadowed inner string move does not taint outer string",
        "fn shadow_fn() {\n"
        "    let x = \"outer\";\n"
        "    {\n"
        "        let x = \"inner\";\n"
        "        let y = x;\n"
        "    }\n"
        "    print(x);\n"
        "}\n"
        "shadow_fn();\n");

    assert_compile_success("Outer borrow unaffected by inner shadowed mutable variable",
        "fn shadow_borrow() {\n"
        "    let mut x = 10;\n"
        "    let r = &x;\n"
        "    {\n"
        "        let mut x = 20;\n"
        "        x = 30;\n"
        "    }\n"
        "    print(str(r));\n"
        "}\n"
        "shadow_borrow();\n");

    assert_compile_success("Shadowed borrower identifier in for/nested block does not extend outer borrow",
        "fn shadow_ref_lifetime() {\n"
        "    let mut x = 10;\n"
        "    let r = &x;\n"
        "    print(str(r));\n"
        "    for (let mut r = 0; r < 2; r = r + 1) {\n"
        "        print(str(r));\n"
        "    }\n"
        "    x = 25;\n"
        "}\n"
        "shadow_ref_lifetime();\n");

    assert_compile_failure("Same-scope borrow conflict E0502 rejected with diagnostic code",
        "fn conflict_after_shadow() {\n"
        "    let mut x = 1;\n"
        "    let r1 = &x;\n"
        "    {\n"
        "        let mut x = 2;\n"
        "        let ok_mut = &mut x;\n"
        "        print(str(ok_mut));\n"
        "    }\n"
        "    let bad_mut = &mut x;\n"
        "    print(str(r1));\n"
        "}\n"
        "conflict_after_shadow();\n",
        "E0502");

    /* Direct CanBorrowMutable/CanBorrowImmutable symbol-ID isolation on shadowed Locals */
    {
        Compiler *c = CompNew();
        FnProto *fn = (FnProto *)calloc(1, sizeof(FnProto));
        c->current = fn;
        int outer_slot = CompAddLocal(c, "x", 0);
        fn->scopedepth = 1;
        int inner_slot = CompAddLocal(c, "x", 0);
        RecordBorrow(c, "r_inner", "x", 1, 1, 10);
        int inner_blocked = !CanBorrowImmutable(c, inner_slot, 1) && !CanBorrowMutable(c, inner_slot, 1);
        int outer_unaffected = CanBorrowMutable(c, outer_slot, 1) && CanBorrowImmutable(c, outer_slot, 1);
        /* Swap: remove borrows and borrow ONLY outer_slot by sym_id */
        c->ownership.borrow_count = 0;
        c->ownership.borrows[0].borrower_sym_id = 9001;
        c->ownership.borrows[0].target_sym_id = fn->locals[outer_slot].sym_id;
        snprintf(c->ownership.borrows[0].target, 128, "x");
        c->ownership.borrows[0].scope_depth = 0;
        c->ownership.borrows[0].is_mutable = 1;
        c->ownership.borrow_count = 1;
        int outer_blocked = !CanBorrowMutable(c, outer_slot, 1) && !CanBorrowImmutable(c, outer_slot, 1);
        int inner_isolated = CanBorrowMutable(c, inner_slot, 1) && CanBorrowImmutable(c, inner_slot, 1);
        free(fn->locals);
        free(fn);
        c->current = NULL;
        CompFree(c);
        if (inner_blocked && outer_unaffected && outer_blocked && inner_isolated) {
            printf("PASS: [CanBorrowMutable/Immutable distinguish shadowed Locals by sym_id]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [CanBorrowMutable/Immutable confused shadowed Locals by name]\n");
            g_fail_count++;
        }
    }

    /* Per-instance c->immutable_by_default = 1 rejects reassignment without global toggle */
    {
        const char *imm_src =
            "fn mut_test() {\n"
            "    let x = 10;\n"
            "    x = 20;\n"
            "}\n"
            "mut_test();\n";
        int perr = 0;
        Node *ast = Parse(imm_src, &perr);
        Compiler *c = CompNew();
        c->immutable_by_default = 1;
        int ok = (!perr && ast) ? CompCompile(c, ast) : -1;
        if (ast) NodeFree(ast);
        CompFree(c);
        if (ok == 0) {
            printf("PASS: [BorrowChecker: per-instance c->immutable_by_default=1 enforces ConstError]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [BorrowChecker: per-instance c->immutable_by_default=1] ok=%d\n", ok);
            g_fail_count++;
        }
    }

    /* Static ownership mode: passing non-Copy struct by value inside branch moves it */
    {
        const char *branch_src =
            "struct OwnBuf { v: int; }\n"
            "fn consume_buf(b: OwnBuf) -> int { return b.v; }\n"
            "fn test_branch_move(flag: bool) -> int {\n"
            "    let b = OwnBuf { v: 7 };\n"
            "    if (flag) { consume_buf(b); }\n"
            "    return b.v;\n"
            "}\n"
            "test_branch_move(true);\n";
        int perr = 0;
        Node *ast = Parse(branch_src, &perr);
        Compiler *c = CompNew();
        c->is_static_mode = 1;
        c->borrow_checker_enabled = 1;
        int ok = (!perr && ast) ? CompCompile(c, ast) : -1;
        if (ast) NodeFree(ast);
        CompFree(c);
        if (ok == 0) {
            printf("PASS: [Static ownership: branch call-by-value move followed by field read rejected]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Static ownership: branch call-by-value move] ok=%d\n", ok);
            g_fail_count++;
        }
    }

    /* Borrow through NREF/NMUTREF of moved var & ternary conditional move */
    {
        const char *ref_moved_src =
            "fn bad_ref_move() {\n"
            "    let s: string = \"secret\";\n"
            "    let t = s;\n"
            "    let r = &s;\n"
            "    print(t + r);\n"
            "}\n"
            "bad_ref_move();\n";
        const char *tern_moved_src =
            "struct BoxStr { s: string; }\n"
            "fn take_box(v: BoxStr) -> int { return 1; }\n"
            "fn bad_tern(flag: bool) {\n"
            "    let b: BoxStr = BoxStr { s: \"hi\" };\n"
            "    let x = flag ? take_box(b) : 0;\n"
            "    print(b.s);\n"
            "}\n"
            "bad_tern(true);\n";
        int p1 = 0, p2 = 0;
        Node *a1 = Parse(ref_moved_src, &p1), *a2 = Parse(tern_moved_src, &p2);
        Compiler *c1 = CompNew(), *c2 = CompNew();
        c1->is_static_mode = 1; c1->borrow_checker_enabled = 1;
        c2->is_static_mode = 1; c2->borrow_checker_enabled = 1;
        int ok1 = (!p1 && a1) ? CompCompile(c1, a1) : -1;
        int ok2 = (!p2 && a2) ? CompCompile(c2, a2) : -1;
        if (a1) NodeFree(a1);
        if (a2) NodeFree(a2);
        CompFree(c1); CompFree(c2);
        if (ok1 == 0 && ok2 == 0) {
            printf("PASS: [BorrowChecker C3: NREF on moved var & NTERNARY branch move caught]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [BorrowChecker C3: ok1=%d ok2=%d]\n", ok1, ok2);
            g_fail_count++;
        }
    }

    printf("\nTest Results: %d Passed, %d Failed\n", g_pass_count, g_fail_count);
    return g_fail_count > 0 ? 1 : 0;
}
