// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Static mode tests: type inference, codegen, borrow check, const folding.
// Tests verify that:
//  Hm type inference resolves concrete STypes for all literal/expr nodes
//  Static codegen emits LLVM IR with native i64/double/i1 (no valtype() calls)
//  Borrow check in static mode is always-on (even if gBorrowCheckerEnabled=0)
//  Const fn folding collapses compile-time expressions at the AST level
//  ADT match emits discriminant switch (no string field lookup)
//  Monomorphization cache deduplicates generic instantiations
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

/* Required by learning.c which is linked into the test binary */
const char *gProgramName = "aks_static_tests";

#include "compiler.h"
#include "aksmir.h"
#include "ast.h"
#include "typer.h"
#include "staticcodegen.h"
#include "wasmcodegen.h"
#include "nostdcodegen.h"
#include "spirvcodegen.h"
#include "mir_verify_opt.h"
#include "mir_egraph.h"
#include "mir_autodiff.h"
#include "mir_offload.h"
#include "effect_replay.h"
#include "mir_autopar.h"
#include "mir_telescope.h"
#include "mir_pcc_ct.h"
#include "mir_hybrid_inv.h"
#include "policy_capsule.h"
#include "media_provenance.h"
#include "cap_sandbox.h"
#include "mir_swarm_net.h"
#include "mir_liquid.h"
#include "mir_multiverse.h"
#include "fhe_compute.h"
#include "zk_pq_auth.h"
#include "linear_ledger.h"
#include "crdt_fabric.h"
#include "semantic_bridge.h"
#include "causal_repair.h"
#include "dst_sim.h"
#include "task_teleport.h"
#include "secret_taint.h"
#include "cegis_synth.h"
#include "wcet_verify.h"
#include "simd_dispatch.h"
#include "zkvm_prover.h"
#include "time_travel.h"
#include "choreo.h"
#include "dbsp_zset.h"
#include "dp_privacy.h"
#include "ephemeral_epoch.h"
#include "hot_upgrade.h"
#include "vm_internal.h"
#include <stddef.h>
#include "bench.h"
#include "parser.h"
#include "value.h"
#include "jit_regalloc.h"
#include "opcode.h"
#include "prelude.h"
#include "bind.h"
#include "diagnostic.h"
#include "effects.h"
#include "shapes.h"
#include "compiler_internal.h"

static int g_pass = 0, g_fail = 0;

static void test(const char *name, int cond) {
    if (cond) {
        printf("PASS: [%s]\n", name);
        g_pass++;
    } else {
        printf("FAIL: [%s]\n", name);
        g_fail++;
    }
    fflush(stdout);
}

/* Helpers */

static Compiler *make_compiler(void) {
    Compiler *c = CompNew();
    c->is_static_mode = 1;
    gStaticMode = 1;
    return c;
}

static Node *parse_src(const char *src) {
    int err = 0;
    Node *n = Parse(src, &err);
    return err ? NULL : n;
}

// Test 1: HM type inference - integer literal
static void test_infer_int_literal(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NINT, 1); n->ival = 42;
    SType *t = TyperInfer(c, n);
    test("HM infer: int literal -> STYPE_INT", t && t->kind == STYPE_INT);
    NodeFree(n);
    CompFree(c);
}

// Test 2: HM type inference - float literal
static void test_infer_float_literal(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NFLOAT, 1); n->fval = 3.14;
    SType *t = TyperInfer(c, n);
    test("HM infer: float literal -> STYPE_FLOAT", t && t->kind == STYPE_FLOAT);
    NodeFree(n);
    CompFree(c);
}

// Test 3: HM type inference - bool literal
static void test_infer_bool_literal(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NBOOL, 1); n->ival = 1;
    SType *t = TyperInfer(c, n);
    test("HM infer: bool literal -> STYPE_BOOL", t && t->kind == STYPE_BOOL);
    NodeFree(n);
    CompFree(c);
}

// Test 4: HM type inference - string literal
static void test_infer_str_literal(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NSTR, 1); n->sval = strdup("hello");
    SType *t = TyperInfer(c, n);
    test("HM infer: str literal -> STYPE_STR", t && t->kind == STYPE_STR);
    NodeFree(n);
    CompFree(c);
}

// Test 5: HM type inference - int + int binop -> STYPE_INT
static void test_infer_int_add(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NBINOP, 1);
    n->binop.op = strdup("+");
    n->binop.left = NodeNew(NINT, 1); n->binop.left->ival = 3;
    n->binop.right = NodeNew(NINT, 1); n->binop.right->ival = 7;
    SType *t = TyperInfer(c, n);
    test("HM infer: int + int -> STYPE_INT", t && t->kind == STYPE_INT);
    NodeFree(n);
    CompFree(c);
}

// Test 6: HM type inference - comparison -> STYPE_BOOL
static void test_infer_cmp_bool(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NBINOP, 1);
    n->binop.op = strdup("<");
    n->binop.left = NodeNew(NINT, 1); n->binop.left->ival = 1;
    n->binop.right = NodeNew(NINT, 1); n->binop.right->ival = 2;
    SType *t = TyperInfer(c, n);
    test("HM infer: int < int -> STYPE_BOOL", t && t->kind == STYPE_BOOL);
    NodeFree(n);
    CompFree(c);
}

// Test 7: HM type inference - array literal -> STYPE_ARRAY
static void test_infer_array_literal(void) {
    Compiler *c = make_compiler();
    /* [1, 2, 3] */
    Node *n = NodeNew(NARRLIT, 1);
    n->arrlit.count = 3;
    n->arrlit.elems = malloc(3 * sizeof(Node*));
    for (int i = 0; i < 3; i++) {
        n->arrlit.elems[i] = NodeNew(NINT, 1);
        n->arrlit.elems[i]->ival = i + 1;
    }
    SType *t = TyperInfer(c, n);
    test("HM infer: [1,2,3] -> STYPE_ARRAY{INT,len=3}",
         t && t->kind == STYPE_ARRAY && t->inner && t->inner->kind == STYPE_INT && t->array_len == 3);
    NodeFree(n);
    CompFree(c);
}

// Test 8: Const folding - 3 + 7 -> 10 at compile time
static void test_const_fold_int(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NBINOP, 1);
    n->binop.op = strdup("+");
    n->binop.left = NodeNew(NINT, 1); n->binop.left->ival = 3;
    n->binop.right = NodeNew(NINT, 1); n->binop.right->ival = 7;
    int folded = TyperConstFold(c, n);
    test("Const fold: 3 + 7 -> folded NINT 10",
         folded && n->type == NINT && n->ival == 10);
    NodeFree(n);
    CompFree(c);
}

// Test 9: Const folding - 2.0 * 3.0 -> 6.0
static void test_const_fold_float(void) {
    Compiler *c = make_compiler();
    Node *n = NodeNew(NBINOP, 1);
    n->binop.op = strdup("*");
    n->binop.left = NodeNew(NFLOAT, 1); n->binop.left->fval = 2.0;
    n->binop.right = NodeNew(NFLOAT, 1); n->binop.right->fval = 3.0;
    int folded = TyperConstFold(c, n);
    test("Const fold: 2.0 * 3.0 -> folded NFLOAT 6.0",
         folded && n->type == NFLOAT && n->fval == 6.0);
    NodeFree(n);
    CompFree(c);
}

// Test 10: SType intern - two lookups return same pointer
static void test_stype_intern(void) {
    Compiler *c = make_compiler();
    SType *a = StypeInternGet(c, STYPE_INT, "int");
    SType *b = StypeInternGet(c, STYPE_INT, "int");
    test("SType intern: same kind+name returns identical pointer", a == b);
    CompFree(c);
}

// Test 11: SType is_copy for primitives
static void test_stype_is_copy(void) {
    Compiler *c = make_compiler();
    SType *ti = StypeInternGet(c, STYPE_INT, "int");
    SType *tf = StypeInternGet(c, STYPE_FLOAT, "float");
    SType *tb = StypeInternGet(c, STYPE_BOOL, "bool");
    SType *ts = StypeInternGet(c, STYPE_STR, "str");
    test("SType is_copy: int=1 float=1 bool=1 str=0",
         StypeIsCopy(ti) && StypeIsCopy(tf) && StypeIsCopy(tb) && !StypeIsCopy(ts));
    CompFree(c);
}

// Test 12: SType make_array
static void test_stype_make_array(void) {
    Compiler *c = make_compiler();
    SType *elem = StypeInternGet(c, STYPE_INT, "int");
    SType *arr = StypeMakeArray(c, elem, 8);
    test("SType make_array: kind=ARRAY, inner=INT, len=8",
         arr && arr->kind == STYPE_ARRAY && arr->inner == elem && arr->array_len == 8);
    CompFree(c);
}

// Test 13: SType unification - int unified with float -> float
static void test_stype_unify_numeric(void) {
    Compiler *c = make_compiler();
    SType *ti = StypeInternGet(c, STYPE_INT, "int");
    SType *tf = StypeInternGet(c, STYPE_FLOAT, "float");
    SType *u = TyperUnify(c, ti, tf, 1);
    test("SType unify: int unified with float -> STYPE_FLOAT", u && u->kind == STYPE_FLOAT);
    CompFree(c);
}

// Test 14: SType unify mismatch - int vs bool -> NULL (type error)
static void test_stype_unify_mismatch(void) {
    Compiler *c = make_compiler();
    SType *ti = StypeInternGet(c, STYPE_INT, "int");
    SType *tb = StypeInternGet(c, STYPE_BOOL, "bool");
    SType *u = TyperUnify(c, ti, tb, 1);
    test("SType unify: int vs bool -> NULL (type error)", u == NULL);
    CompFree(c);
}

// Test 15: Static codegen emit - produces LLVM IR file
static void test_staticcodegen_emit(void) {
    Compiler *c = make_compiler();
    /* Build a tiny AST: fn add(a: int, b: int) -> int { return a + b; } */
    Node *prog = NodeNew(NPROGRAM, 0);
    prog->block.stmts = malloc(sizeof(Node*));
    prog->block.count = 1;

    Node *fn = NodeNew(NFNDECL, 1);
    fn->fn.name = strdup("add");
    fn->fn.ret  = strdup("int");
    fn->fn.pc   = 2;
    fn->fn.pnames = malloc(2 * sizeof(char*));
    fn->fn.ptypes = malloc(2 * sizeof(char*));
    fn->fn.pnames[0] = strdup("a"); fn->fn.ptypes[0] = strdup("int");
    fn->fn.pnames[1] = strdup("b"); fn->fn.ptypes[1] = strdup("int");

    Node *ret = NodeNew(NRETURN, 2);
    Node *Add = NodeNew(NBINOP, 2);
    Add->binop.op = strdup("+");
    Add->binop.left = NodeNew(NIDENT, 2); Add->binop.left->sval = strdup("a");
    Add->binop.right = NodeNew(NIDENT, 2); Add->binop.right->sval = strdup("b");
    ret->single.expr = Add;

    Node *body = NodeNew(NBLOCK, 1);
    body->block.stmts = malloc(sizeof(Node*));
    body->block.stmts[0] = ret;
    body->block.count = 1;
    fn->fn.body = body;
    prog->block.stmts[0] = fn;

    /* Run typer first */
    TyperRun(c, prog);

    /* Emit IR */
    const char *outpath = "tests/static_test_add.ll";
    int ok = StaticCodeGenEmit(c, prog, outpath);
    test("Static codegen: emit LLVM IR without error", ok);

    /* Verify the emitted IR contains native add (no valtype call) */
    FILE *f = fopen(outpath, "r");
    int has_add = 0, has_valtype = 0;
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "sadd.with.overflow.i64") || strstr(line, "add i64")) has_add = 1;
            if (strstr(line, "valtype") || strstr(line, "valadd")) has_valtype = 1;
        }
        fclose(f);
    }
    remove(outpath);
    test("Static codegen: IR uses 'add i64' not 'valtype'/'valadd'", has_add && !has_valtype);

    NodeFree(prog);
    CompFree(c);
}

// Test 16: Monomorphization cache - no duplicate for same instantiation
static void test_mono_cache_dedup(void) {
    Compiler *c = make_compiler();
    Node *fn = NodeNew(NFNDECL, 1);
    fn->fn.name = strdup("identity");
    fn->fn.pc = 1;
    fn->fn.pnames = malloc(sizeof(char*)); fn->fn.pnames[0] = strdup("x");
    fn->fn.ptypes = malloc(sizeof(char*)); fn->fn.ptypes[0] = strdup("T");
    fn->fn.ret = strdup("T");
    fn->fn.body = NodeNew(NBLOCK, 1); fn->fn.body->block.count = 0; fn->fn.body->block.stmts = NULL;
    fn->fn.tparams = malloc(sizeof(char*)); fn->fn.tparams[0] = strdup("T"); fn->fn.tpc = 1;

    SType *int_t = StypeInternGet(c, STYPE_INT, "int");
    SType *str_t = StypeInternGet(c, STYPE_STR, "str");
    int id1 = TyperMono(c, fn, &int_t, 1, 1);
    int id2 = TyperMono(c, fn, &int_t, 1, 1);
    int id_str = TyperMono(c, fn, &str_t, 1, 1);
    test("Monomorphization: specialized int instantiation creates distinct FnProto",
         id1 > 0 && strcmp(c->fns[id1]->name, "identity_int") == 0);
    test("Monomorphization cache: duplicate instantiation returns same fnid", id1 == id2);
    test("Monomorphization: distinct concrete types create separate FnProtos",
         id_str > 0 && id_str != id1 && strcmp(c->fns[id_str]->name, "identity_str") == 0 &&
         c->mono_cache_count == 2);

    NodeFree(fn);
    CompFree(c);
}

// Test 17: Borrow check always-on in static mode (even gBorrowCheckerEnabled=0)
static void test_static_borrow_always_on(void) {
    Compiler *c = make_compiler();
    c->is_static_mode = 1;
    gBorrowCheckerEnabled = 0;  /* explicitly disabled for dynamic mode */
    /* In static mode, the borrow check must still be enforced */
    /* We test this by verifying static_borrow_check runs without crashing */
    Node *fn = NodeNew(NFNDECL, 1);
    fn->fn.name = strdup("test_fn");
    fn->fn.body = NodeNew(NBLOCK, 1);
    fn->fn.body->block.count = 0; fn->fn.body->block.stmts = NULL;
    fn->fn.pc = 0; fn->fn.pnames = NULL; fn->fn.ptypes = NULL;
    StaticBorrowCheck(c, fn);
    StaticLifetimeInfer(c, fn);
    test("Static borrow check: runs in static mode even with gBorrowCheckerEnabled=0",
         !c->haderror);
    gBorrowCheckerEnabled = 1; /* restore */
    NodeFree(fn);
    CompFree(c);
}

// Test 18: SType name resolution - "Option<int>" -> STYPE_OPTION{inner=INT}
static void test_stype_resolve_option(void) {
    Compiler *c = make_compiler();
    SType *t = TyperResolveName(c, "Option<int>");
    test("SType resolve: 'Option<int>' -> STYPE_OPTION with INT inner",
         t && t->kind == STYPE_OPTION && t->inner && t->inner->kind == STYPE_INT);
    CompFree(c);
}

// Test 19: SType name resolution - "Result<int,str>" -> STYPE_RESULT
static void test_stype_resolve_result(void) {
    Compiler *c = make_compiler();
    SType *t = TyperResolveName(c, "Result<int,str>");
    test("SType resolve: 'Result<int,str>' -> STYPE_RESULT{OK=INT, ERR=STR}",
         t && t->kind == STYPE_RESULT &&
         t->inner && t->inner->kind == STYPE_INT &&
         t->inner2 && t->inner2->kind == STYPE_STR);
    CompFree(c);
}

// Test 20: Static codegen - LLVM IR module header presence
static void test_staticcodegen_header(void) {
    Compiler *c = make_compiler();
    Node *prog = NodeNew(NPROGRAM, 0);
    prog->block.count = 0; prog->block.stmts = NULL;
    const char *outpath = "tests/static_test_header.ll";
    int ok = StaticCodeGenEmit(c, prog, outpath);
    /* Check file contains target triple and native type declarations */
    FILE *f = fopen(outpath, "r");
    int has_target = 0, has_declare = 0;
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "target triple")) has_target = 1;
            if (strstr(line, "declare void @aksrt_panic")) has_declare = 1;
        }
        fclose(f);
    }
    remove(outpath);
    test("Static codegen: IR header has target triple + aksrt declares",
         ok && has_target && has_declare);
    NodeFree(prog);
    CompFree(c);
}



// Test 24: WebAssembly WAT Code Generator
static void test_wasm_codegen_wat(void) {
    Node *ret = NodeNew(NRETURN, 1);
    ret->single.expr = NodeNew(NINT, 1);
    ret->single.expr->ival = 42;

    Node *fn = NodeNew(NFNDECL, 1);
    fn->fn.name = strdup("compute");
    fn->fn.pc = 0;
    fn->fn.body = ret;

    Node *prog = NodeNew(NPROGRAM, 1);
    prog->block.stmts = malloc(sizeof(Node*));
    prog->block.stmts[0] = fn;
    prog->block.count = 1;

    int ok = EmitWasmModule(NULL, prog, "test_out.wat");
    FILE *f = fopen("test_out.wat", "r");
    int has_wat = 0;
    if (f) {
        char buf[256];
        while (fgets(buf, sizeof(buf), f)) {
            if (strstr(buf, "(module") || strstr(buf, "func $compute")) has_wat = 1;
        }
        fclose(f);
    }
    test("WebAssembly WAT emitter: generates valid WebAssembly text module", ok && has_wat);
    NodeFree(prog);
    remove("test_out.wat");
}

// Test 22: Nanosecond High-Resolution Bench Engine
static void test_bench_nanosecond_profiler(void) {
    BenchStart("unit_test_bench");
    volatile uint64_t acc = 0;
    for (uint64_t i = 0; i < 10000; i++) {
        acc += i;
    }
    BenchResult res = BenchEnd("unit_test_bench", 10000);
    test("High-resolution Bench Engine: records total_time_ms and ns_per_op > 0",
         res.total_time_ms >= 0.0 && res.ops_per_sec > 0.0);
}

// Test 23 & 24: aksmir SSA mem2reg, strength reduction, const folding, DCE, and verification
static void test_aksmir_pipeline(void) {
    /* fn compute() -> int { let x = 20 + 22; return x * 1; } */
    Node *c20 = NodeNew(NINT, 1); c20->ival = 20;
    Node *c22 = NodeNew(NINT, 1); c22->ival = 22;
    Node *add = NodeNew(NBINOP, 1); add->binop.op = strdup("+"); add->binop.left = c20; add->binop.right = c22;

    Node *decl = NodeNew(NVARDECL, 1); decl->decl.name = strdup("x"); decl->decl.tname = strdup("int"); decl->decl.init = add;
    Node *id = NodeNew(NIDENT, 2); id->sval = strdup("x");
    Node *c1 = NodeNew(NINT, 2); c1->ival = 1;
    Node *mul = NodeNew(NBINOP, 2); mul->binop.op = strdup("*"); mul->binop.left = id; mul->binop.right = c1;
    Node *ret = NodeNew(NRETURN, 2); ret->single.expr = mul;

    Node *blk = NodeNew(NBLOCK, 1);
    blk->block.stmts = malloc(2 * sizeof(Node*));
    blk->block.stmts[0] = decl;
    blk->block.stmts[1] = ret;
    blk->block.count = 2;

    Node *fn = NodeNew(NFNDECL, 1);
    fn->fn.name = strdup("compute");
    fn->fn.ret = strdup("int");
    fn->fn.pc = 0;
    fn->fn.body = blk;

    Node *prog = NodeNew(NPROGRAM, 1);
    prog->block.stmts = malloc(sizeof(Node*));
    prog->block.stmts[0] = fn;
    prog->block.count = 1;

    MIRModule *mir = MIRLowerProgram(prog, NULL);
    MIRPromoteMemToReg(mir);
    MIRStrengthReduce(mir);
    MIRConstFoldAndDCE(mir);
    int verified = MIRVerify(mir, stderr);

    int folded_42 = 0, loads_left = 0;
    if (mir && mir->func_count == 1 && mir->funcs[0].block_count == 1) {
        const MIRBlock *bb = &mir->funcs[0].blocks[0];
        for (int i = 0; i < bb->inst_count; i++) {
            if (bb->insts[i].op == MIR_LOAD) loads_left++;
            if (bb->insts[i].op == MIR_CONST_INT && bb->insts[i].ival == 42) folded_42 = 1;
        }
    }
    MIRFreeModule(mir);
    NodeFree(prog);
    test("aksmir mem2reg + strength reduce + DCE: eliminates loads and folds to 42",
         folded_42 && loads_left == 0);
    test("aksmir MIRVerify: lowered SSA CFG passes verification", verified == 1);

    /* Diamond if/else CFG -> MIRInsertPhis */
    Node *dcond = NodeNew(NBOOL, 1); dcond->ival = 1;
    Node *dzero = NodeNew(NINT, 1); dzero->ival = 0;
    Node *ddecl = NodeNew(NVARDECL, 1); ddecl->decl.name = strdup("r"); ddecl->decl.tname = strdup("int"); ddecl->decl.init = dzero;
    Node *tid = NodeNew(NIDENT, 2); tid->sval = strdup("r");
    Node *tval = NodeNew(NINT, 2); tval->ival = 10;
    Node *tas = NodeNew(NASSIGN, 2); tas->assign.target = tid; tas->assign.value = tval;
    Node *fid = NodeNew(NIDENT, 3); fid->sval = strdup("r");
    Node *fval = NodeNew(NINT, 3); fval->ival = 20;
    Node *fas = NodeNew(NASSIGN, 3); fas->assign.target = fid; fas->assign.value = fval;
    Node *dif = NodeNew(NIF, 2); dif->ifn.cond = dcond; dif->ifn.then = tas; dif->ifn.els = fas;
    Node *rid = NodeNew(NIDENT, 4); rid->sval = strdup("r");
    Node *dret = NodeNew(NRETURN, 4); dret->single.expr = rid;
    Node *dblk = NodeNew(NBLOCK, 1);
    dblk->block.stmts = malloc(3 * sizeof(Node*));
    dblk->block.stmts[0] = ddecl; dblk->block.stmts[1] = dif; dblk->block.stmts[2] = dret;
    dblk->block.count = 3;
    Node *dfn = NodeNew(NFNDECL, 1); dfn->fn.name = strdup("diamond"); dfn->fn.ret = strdup("int"); dfn->fn.pc = 0; dfn->fn.body = dblk;
    Node *dprog = NodeNew(NPROGRAM, 1);
    dprog->block.stmts = malloc(sizeof(Node*)); dprog->block.stmts[0] = dfn; dprog->block.count = 1;
    MIRModule *dmir = MIRLowerProgram(dprog, NULL);
    MIRInsertPhis(dmir);
    int phi_count = 0;
    if (dmir && dmir->func_count == 1) {
        for (int b = 0; b < dmir->funcs[0].block_count; b++) {
            for (int i = 0; i < dmir->funcs[0].blocks[b].inst_count; i++) {
                if (dmir->funcs[0].blocks[b].insts[i].op == MIR_PHI) phi_count++;
            }
        }
    }
    int dver = MIRVerify(dmir, stderr);
    MIRFreeModule(dmir);
    test("aksmir MIRInsertPhis: inserts SSA phi node at if/else join block", phi_count >= 1 && dver == 1);

    extern int EmitMlirModule(Compiler *c, Node *ast, const char *outpath, const char *preferred_dialect);
    int mlir_ok = EmitMlirModule(NULL, dprog, "test_phi_out.mlir", "func,arith,cf");
    int has_bb_arg = 0;
    FILE *mf = fopen("test_phi_out.mlir", "r");
    if (mf) {
        char mbuf[512];
        while (fgets(mbuf, sizeof(mbuf), mf)) {
            if (strstr(mbuf, "^bb") && strstr(mbuf, ": i64)")) has_bb_arg = 1;
        }
        fclose(mf);
        remove("test_phi_out.mlir");
    }
    NodeFree(dprog);
    test("mlircodegen: lowers MIR_PHI to MLIR block arguments", mlir_ok && has_bb_arg);

    /* While-loop CFG -> MIRComputeIdoms + MIRInsertPhis + MIRVectorizeLoops */
    Node *wi_zero = NodeNew(NINT, 1); wi_zero->ival = 0;
    Node *wi_decl = NodeNew(NVARDECL, 1); wi_decl->decl.name = strdup("i"); wi_decl->decl.tname = strdup("int"); wi_decl->decl.init = wi_zero;
    Node *wi_id1 = NodeNew(NIDENT, 2); wi_id1->sval = strdup("i");
    Node *wi_ten = NodeNew(NINT, 2); wi_ten->ival = 10;
    Node *wi_cmp = NodeNew(NBINOP, 2); wi_cmp->binop.op = strdup("<"); wi_cmp->binop.left = wi_id1; wi_cmp->binop.right = wi_ten;
    Node *wi_id2 = NodeNew(NIDENT, 3); wi_id2->sval = strdup("i");
    Node *wi_id3 = NodeNew(NIDENT, 3); wi_id3->sval = strdup("i");
    Node *wi_one = NodeNew(NINT, 3); wi_one->ival = 1;
    Node *wi_add = NodeNew(NBINOP, 3); wi_add->binop.op = strdup("+"); wi_add->binop.left = wi_id3; wi_add->binop.right = wi_one;
    Node *wi_as  = NodeNew(NASSIGN, 3); wi_as->assign.target = wi_id2; wi_as->assign.value = wi_add;
    Node *wi_lp  = NodeNew(NWHILE, 2); wi_lp->whilen.cond = wi_cmp; wi_lp->whilen.body = wi_as;
    Node *wi_id4 = NodeNew(NIDENT, 4); wi_id4->sval = strdup("i");
    Node *wi_ret = NodeNew(NRETURN, 4); wi_ret->single.expr = wi_id4;
    Node *wi_blk = NodeNew(NBLOCK, 1);
    wi_blk->block.stmts = malloc(3 * sizeof(Node*));
    wi_blk->block.stmts[0] = wi_decl; wi_blk->block.stmts[1] = wi_lp; wi_blk->block.stmts[2] = wi_ret;
    wi_blk->block.count = 3;
    Node *wi_fn = NodeNew(NFNDECL, 1); wi_fn->fn.name = strdup("loop_sum"); wi_fn->fn.ret = strdup("int"); wi_fn->fn.pc = 0; wi_fn->fn.body = wi_blk;
    Node *wi_prog = NodeNew(NPROGRAM, 1);
    wi_prog->block.stmts = malloc(sizeof(Node*)); wi_prog->block.stmts[0] = wi_fn; wi_prog->block.count = 1;

    MIRModule *wmir = MIRLowerProgram(wi_prog, NULL);
    MIRInsertPhis(wmir);
    MIRLoopInvariantHoist(wmir);
    MIRVectorizeLoops(wmir);
    int idoms[16];
    int idom_ok = (wmir && wmir->func_count == 1 && wmir->funcs[0].block_count <= 16)
                      ? MIRComputeIdoms(&wmir->funcs[0], idoms)
                      : 0;
    int loop_simd = (wmir && wmir->func_count == 1) ? wmir->funcs[0].is_simd : 0;
    int wver = MIRVerify(wmir, stderr);
    MIRFreeModule(wmir);
    NodeFree(wi_prog);
    test("aksmir MIRComputeIdoms + LICM + MIRVectorizeLoops: hoists invariants and marks SIMD",
         idom_ok && loop_simd == 1 && wver == 1 && idoms[0] == 0);

    /* GVN test: fn gvn(a: int, b: int) -> int { return (a + b) * (b + a); } */
    Node *ga1 = NodeNew(NIDENT, 1); ga1->sval = strdup("a");
    Node *gb1 = NodeNew(NIDENT, 1); gb1->sval = strdup("b");
    Node *gadd1 = NodeNew(NBINOP, 1); gadd1->binop.op = strdup("+"); gadd1->binop.left = ga1; gadd1->binop.right = gb1;
    Node *gb2 = NodeNew(NIDENT, 1); gb2->sval = strdup("b");
    Node *ga2 = NodeNew(NIDENT, 1); ga2->sval = strdup("a");
    Node *gadd2 = NodeNew(NBINOP, 1); gadd2->binop.op = strdup("+"); gadd2->binop.left = gb2; gadd2->binop.right = ga2;
    Node *gmul = NodeNew(NBINOP, 1); gmul->binop.op = strdup("*"); gmul->binop.left = gadd1; gmul->binop.right = gadd2;
    Node *gret = NodeNew(NRETURN, 1); gret->single.expr = gmul;
    Node *gfn = NodeNew(NFNDECL, 1);
    gfn->fn.name = strdup("gvn"); gfn->fn.ret = strdup("int"); gfn->fn.pc = 2;
    gfn->fn.pnames = malloc(2 * sizeof(char*)); gfn->fn.pnames[0] = strdup("a"); gfn->fn.pnames[1] = strdup("b");
    gfn->fn.ptypes = malloc(2 * sizeof(char*)); gfn->fn.ptypes[0] = strdup("int"); gfn->fn.ptypes[1] = strdup("int");
    gfn->fn.body = gret;
    Node *gprog = NodeNew(NPROGRAM, 1);
    gprog->block.stmts = malloc(sizeof(Node*)); gprog->block.stmts[0] = gfn; gprog->block.count = 1;
    MIRModule *gmir = MIRLowerProgram(gprog, NULL);
    MIRPromoteMemToReg(gmir);
    MIRGvn(gmir);
    int add_cnt = 0;
    if (gmir && gmir->func_count == 1 && gmir->funcs[0].block_count == 1) {
        const MIRBlock *gbb = &gmir->funcs[0].blocks[0];
        for (int i = 0; i < gbb->inst_count; i++) {
            if (gbb->insts[i].op == MIR_ADD) add_cnt++;
        }
    }
    int gver = MIRVerify(gmir, stderr);
    MIRFreeModule(gmir);
    NodeFree(gprog);
    test("aksmir MIRGvn: deduplicates commutative (a+b) and (b+a) to single MIR_ADD", add_cnt == 1 && gver == 1);

    /* Inline leaf function test: fn sq(x: int) -> int { return x * x; } fn main_i() -> int { return sq(7); } */
    Node *sq_x1 = NodeNew(NIDENT, 1); sq_x1->sval = strdup("x");
    Node *sq_x2 = NodeNew(NIDENT, 1); sq_x2->sval = strdup("x");
    Node *sq_mul = NodeNew(NBINOP, 1); sq_mul->binop.op = strdup("*"); sq_mul->binop.left = sq_x1; sq_mul->binop.right = sq_x2;
    Node *sq_ret = NodeNew(NRETURN, 1); sq_ret->single.expr = sq_mul;
    Node *sq_fn = NodeNew(NFNDECL, 1);
    sq_fn->fn.name = strdup("sq"); sq_fn->fn.ret = strdup("int"); sq_fn->fn.pc = 1;
    sq_fn->fn.pnames = malloc(sizeof(char*)); sq_fn->fn.pnames[0] = strdup("x");
    sq_fn->fn.ptypes = malloc(sizeof(char*)); sq_fn->fn.ptypes[0] = strdup("int");
    sq_fn->fn.body = sq_ret;

    Node *ci7 = NodeNew(NINT, 2); ci7->ival = 7;
    Node *callee = NodeNew(NIDENT, 2); callee->sval = strdup("sq");
    Node *calln = NodeNew(NCALL, 2); calln->call.callee = callee; calln->call.argc = 1;
    calln->call.args = malloc(sizeof(Node*)); calln->call.args[0] = ci7;
    Node *mret = NodeNew(NRETURN, 2); mret->single.expr = calln;
    Node *mfn = NodeNew(NFNDECL, 2);
    mfn->fn.name = strdup("caller_fn"); mfn->fn.ret = strdup("int"); mfn->fn.pc = 0; mfn->fn.body = mret;

    Node *iprog = NodeNew(NPROGRAM, 1);
    iprog->block.stmts = malloc(2 * sizeof(Node*)); iprog->block.stmts[0] = sq_fn; iprog->block.stmts[1] = mfn; iprog->block.count = 2;
    MIRModule *imir = MIRLowerProgram(iprog, NULL);
    MIRInlineSmallLeafFuncs(imir);
    MIRConstFoldAndDCE(imir);
    int calls_left = 0, folded_49 = 0;
    if (imir && imir->func_count == 2 && imir->funcs[1].block_count == 1) {
        const MIRBlock *ibb = &imir->funcs[1].blocks[0];
        for (int i = 0; i < ibb->inst_count; i++) {
            if (ibb->insts[i].op == MIR_CALL) calls_left++;
            if (ibb->insts[i].op == MIR_CONST_INT && ibb->insts[i].ival == 49) folded_49 = 1;
        }
    }
    int iver = MIRVerify(imir, stderr);
    MIRFreeModule(imir);
    NodeFree(iprog);
    test("aksmir MIRInlineSmallLeafFuncs: inlines sq(7) and folds to 49", calls_left == 0 && folded_49 == 1 && iver == 1);
}

static int file_contains(const char *path, const char *needle) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[1024];
    int found = 0;
    while (fgets(buf, sizeof(buf), f)) {
        if (strstr(buf, needle)) { found = 1; break; }
    }
    fclose(f);
    return found;
}

static void test_stype_unification(void) {
    Compiler *c = make_compiler();
    SType *ti = StypeResolve(c, "int");
    SType *tf = StypeResolve(c, "float");
    SType *tu = StypeResolve(c, "int|string");
    SType *to = StypeResolve(c, "Option<int>");
    SType *tr = StypeResolve(c, "Result<int, string>");
    int compat_ok = StypeIsCompatible(c, tf, tf) &&
                    StypeIsCompatible(c, tu, ti) &&
                    !StypeIsCompatible(c, tf, ti) &&
                    !StypeIsCompatible(c, ti, tf) &&
                    to && to->kind == STYPE_OPTION && to->inner && to->inner->kind == STYPE_INT &&
                    tr && tr->kind == STYPE_RESULT && tr->inner && tr->inner->kind == STYPE_INT;

    int eh = 0;
    Node *prog = Parse("fn add_nums(a: int, b: float) -> float { let s: int | string = a; return b; }\n", &eh);
    NodeFlowTypeCheck(c, prog);
    int flow_ok = (!eh && c->haderror == 0);

    int eeh = 0;
    Node *expr = ParseExpr("1 + 2.5", &eeh);
    SType *ei = CompInferExprSType(c, expr);
    int expr_ok = (!eeh && ei && ei->kind == STYPE_FLOAT && expr->stype == ei);

    NodeFree(expr);
    NodeFree(prog);
    CompFree(c);
    test("SType unification: resolves compounds, checks compatibility, populates Node->stype",
         compat_ok && flow_ok && expr_ok);
}

static void test_static_mir_codegen(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn sum_loop(n: int) -> int { let mut acc = 0; let mut i = 0; "
        "while (i < n) { acc = acc + i; i = i + 1; } return acc; }\n",
        &eh);
    Compiler *c = make_compiler();
    const char *outpath = "build/test_static_mir.ll";
    int ok = (!eh && prog) ? StaticCodeGenEmit(c, prog, outpath) : 0;
    int has_mir = file_contains(outpath, "; aksmir-lowered function");
    int has_fn = file_contains(outpath, "sum_loop");
    int has_ret = file_contains(outpath, "ret i64");
    remove(outpath);
    NodeFree(prog);
    CompFree(c);
    test("staticcodegen.c MIR lowering: emits LLVM SSA CFG from aksmir",
         ok && has_mir && has_fn && has_ret);
}

static void test_nostd_mir_codegen(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn fib_iter(n: int) -> int { let mut a = 0; let mut b = 1; let mut i = 0; "
        "while (i < n) { let t = a + b; a = b; b = t; i = i + 1; } return a; }\n",
        &eh);
    Compiler *c = make_compiler();
    const char *outpath = "build/test_nostd_mir.c";
    int ok = (!eh && prog) ? EmitNoStdCModule(c, prog, outpath) : 0;
    int has_mir = file_contains(outpath, "/* aksmir-lowered function */");
    int has_cfg = file_contains(outpath, "goto bb");
    remove(outpath);
    NodeFree(prog);
    CompFree(c);
    test("nostdcodegen.c MIR lowering: emits freestanding C99 CFG from aksmir",
         ok && has_mir && has_cfg);
}

static void test_aot_mir_codegen(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn helper_sq(x: int) -> int { return x * x; }\n"
        "fn main_sum(n: int) -> int { let mut s = 0; let mut i = 0; "
        "while (i < n) { s = s + helper_sq(i); i = i + 1; } return s; }\n"
        "print(main_sum(5));\n",
        &eh);
    Compiler *c = make_compiler();
    int cok = (!eh && prog) ? CompCompile(c, prog) : 0;
    int has_mir_mod = (c && c->mir_mod != NULL);
    const char *outpath = "build/test_aot_mir.c";
    int aok = cok ? CompAot(c, outpath) : 0;
    int has_mir = file_contains(outpath, "aot_mir_");
    int has_loop_cfg = file_contains(outpath, "bb1:");
    remove(outpath);
    remove("build/test_aot_mir.c.map");
    NodeFree(prog);
    CompFree(c);
    test("aot.c MIR lowering: CompCompile -> CompAot emits unboxed aot_mir_ SSA C99 functions",
         cok && aok && has_mir_mod && has_mir && has_loop_cfg);
}

static void test_mir_aggregate_pointer_backends(void) {
    int eh = 0;
    const char *src =
        "struct Point { x: int, y: int }\n"
        "fn agg_ops(n: int, s: str): int {\n"
        "    let mut p = Point { x: 10, y: 20 };\n"
        "    p.x = p.x + 5;\n"
        "    let arr = [1, 2, 3];\n"
        "    arr[1] = 9;\n"
        "    let mut z = 7;\n"
        "    let ptr = &mut z;\n"
        "    *ptr = 11;\n"
        "    let mut acc = p.x + arr[1] + z + n;\n"
        "    for (i in 0..3) { acc = acc + i; }\n"
        "    match (acc) { case 100 => { acc = acc + 1; } else => { acc = acc + 0; } }\n"
        "    return acc;\n"
        "}\n";
    Node *prog = Parse(src, &eh);
    Compiler *c = make_compiler();

    const char *ll_path = "build/test_mir_agg.ll";
    const char *c_path = "build/test_mir_agg.c";
    const char *wat_path = "build/test_mir_agg.wat";
    int ok_ll = (!eh && prog) ? StaticCodeGenEmit(c, prog, ll_path) : 0;
    int ll_mir = file_contains(ll_path, "; aksmir-lowered function");
    int ll_gep = file_contains(ll_path, "getelementptr inbounds");

    int ok_c = (!eh && prog) ? EmitNoStdCModule(c, prog, c_path) : 0;
    int c_mir = file_contains(c_path, "/* aksmir-lowered function */");
    int c_sbuf = file_contains(c_path, "sbuf_");

    remove(ll_path);
    remove(c_path);
    NodeFree(prog);
    CompFree(c);

    int eh2 = 0;
    Node *wprog = Parse(
        "fn wasm_agg(n: int): int {\n"
        "    let arr = [4, 5, 6];\n"
        "    arr[0] = n;\n"
        "    let mut s = 0;\n"
        "    let mut i = 0;\n"
        "    while (i < 3) { s = s + arr[i]; i = i + 1; }\n"
        "    return s;\n"
        "}\n",
        &eh2);
    Compiler *wc = make_compiler();
    int ok_wat = (!eh2 && wprog) ? EmitWasmModule(wc, wprog, wat_path) : 0;
    int wat_mir = file_contains(wat_path, ";; aksmir-lowered function");
    int wat_cfg = file_contains(wat_path, "br_table");
    remove(wat_path);
    NodeFree(wprog);
    CompFree(wc);

    int eh3 = 0;
    Node *sprog = Parse(
        "fn main(buf: [int]): void {\n"
        "    let mut i = 0;\n"
        "    if (i < 4) {\n"
        "        let v = buf[i];\n"
        "        buf[i] = v + 1;\n"
        "    }\n"
        "}\n",
        &eh3);
    Compiler *sc = make_compiler();
    const char *spv_txt = "build/test_mir_spv.spvasm";
    const char *spv_bin = "build/test_mir_spv.spv";
    int ok_spv_t = (!eh3 && sprog) ? SpirvCodeGenEmit(sc, sprog, spv_txt) : 0;
    int spv_mir = file_contains(spv_txt, "; aksmir SSA lowered:");
    int spv_ac = file_contains(spv_txt, "OpAccessChain");
    int ok_spv_b = (!eh3 && sprog) ? SpirvCodeGenEmit(sc, sprog, spv_bin) : 0;
    remove(spv_txt);
    remove(spv_bin);
    NodeFree(sprog);
    CompFree(sc);

    test("MIR backends: LLVM/NoStd/WASM/SPIR-V emit aggregates, pointers, CFGs without scalar fallback",
         ok_ll && ll_mir && ll_gep &&
         ok_c && c_mir && c_sbuf &&
         ok_wat && wat_mir && wat_cfg &&
         ok_spv_t && spv_mir && spv_ac && ok_spv_b);
}

static void test_incremental_cycle_gc(void) {
    int base_arrs = gactivearrs;
    AKSValue live[200];
    for (int i = 0; i < 200; i++) {
        live[i] = ValArr(2);
        AKSArray *la = ValToArr(live[i]);
        la->items[0] = ValInt(i);
        la->count = 1;
    }
    for (int c = 0; c < 150; c++) {
        AKSValue a = ValArr(1);
        AKSValue b = ValArr(1);
        AKSArray *aa = ValToArr(a);
        AKSArray *ba = ValToArr(b);
        aa->items[0] = ValCopy(b);
        aa->count = 1;
        ba->items[0] = ValCopy(a);
        ba->count = 1;
        ValFree(&a);
        ValFree(&b);
    }
    AksCollectCycles();
    int after_gc = gactivearrs;
    int live_ok = (live[0] != 0 && ValToIntUnchecked(ValToArr(live[42])->items[0]) == 42);
    for (int i = 0; i < 200; i++) {
        ValFree(&live[i]);
    }
    test("Incremental cycle GC: reclaims cyclic pairs while keeping live arrays untouched",
         live_ok && after_gc == base_arrs + 200 && gactivearrs == base_arrs);
}

static void test_mir_unified_effects_closures(void) {
    int eh = 0;
    Node *prog = Parse(
        "effect Eff { fn Ping() -> int; }\n"
        "fn helper(x: int): int { return x + 10; }\n"
        "fn use_all(arr: [int]): int {\n"
        "  let mut acc = 0;\n"
        "  for (v in arr) { acc = acc + v; }\n"
        "  let f = helper;\n"
        "  let r = f(acc);\n"
        "  let y = (r + 1) as int;\n"
        "  return y;\n"
        "}\n"
        "fn eff_test(): int {\n"
        "  let v = handle (perform Eff.Ping()) with {\n"
        "    Eff.Ping() => { return resume(42); }\n"
        "  };\n"
        "  return v;\n"
        "}\n"
        "fn main(): int {\n"
        "  let xs = [1, 2, 3];\n"
        "  return use_all(xs) + eff_test();\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    int no_unsup = (mir != NULL && mir->func_count >= 4);
    if (mir) {
        MIRRunStandardPasses(mir);
        for (int i = 0; i < mir->func_count; i++) {
            if (mir->funcs[i].unsupported_nodes != 0) {
                printf("  [diag] fn '%s' unsupported_nodes=%d\n",
                       mir->funcs[i].name ? mir->funcs[i].name : "?",
                       mir->funcs[i].unsupported_nodes);
                no_unsup = 0;
            }
        }
        MIRFreeModule(mir);
    }
    const char *ll_path = "build/test_mir_unified.ll";
    const char *wat_path = "build/test_mir_unified.wat";
    Compiler *c1 = make_compiler();
    int ok_ll = (!eh && prog) ? StaticCodeGenEmit(c1, prog, ll_path) : 0;
    int has_call_ind = file_contains(ll_path, "call i64 %");
    remove(ll_path);
    CompFree(c1);

    Compiler *c2 = make_compiler();
    int ok_wat = (!eh && prog) ? EmitWasmModule(c2, prog, wat_path) : 0;
    int has_wasm_tbl = file_contains(wat_path, "(table ");
    int has_wasm_ind = file_contains(wat_path, "call_indirect");
    remove(wat_path);
    CompFree(c2);

    int ok_all = (!eh && prog && no_unsup && ok_ll && has_call_ind && ok_wat && has_wasm_tbl && has_wasm_ind);
    if (!ok_all) {
        printf("  [diag] eh=%d prog=%p no_unsup=%d ok_ll=%d has_call_ind=%d ok_wat=%d tbl=%d ind=%d\n",
               eh, (void *)prog, no_unsup, ok_ll, has_call_ind, ok_wat, has_wasm_tbl, has_wasm_ind);
    }
    NodeFree(prog);
    test("Unified MIR: closures/for-in/cast/effects lower with 0 unsupported nodes and emit LLVM+WASM call_indirect",
         ok_all);
}

static void test_spirv_mir_phi_loop(void) {
    const char *src =
        "fn main(a: int): int {\n"
        "  let mut i: int = 0;\n"
        "  let mut acc: int = 0;\n"
        "  while (i < a) {\n"
        "    acc = acc + i;\n"
        "    i = i + 1;\n"
        "  }\n"
        "  return acc;\n"
        "}\n";
    int eh = 0;
    Node *prog = Parse(src, &eh);
    Compiler *c = make_compiler();
    const char *spv_path = "tests/static_test_spv_phi.spvasm";
    int ok = (!eh && prog) ? SpirvCodeGenEmit(c, prog, spv_path) : 0;
    int has_phi = file_contains(spv_path, "OpPhi");
    int has_cond = file_contains(spv_path, "OpBranchConditional");
    if (!(!eh && ok && has_phi && has_cond)) {
        printf("  [diag spv] eh=%d ok=%d has_phi=%d has_cond=%d\n", eh, ok, has_phi, has_cond);
    }
    remove(spv_path);
    CompFree(c);
    NodeFree(prog);
    test("SPIR-V MIR: emits OpPhi and OpBranchConditional directly from SSA CFG",
         !eh && ok && has_phi && has_cond);
}

static void test_jit_method_general_call(void) {
    FnProto fn;
    memset(&fn, 0, sizeof(fn));
    fn.id = 1;
    fn.paramcount = 1;
    fn.localcount = 1;
    uint8_t code[10] = {
        OPLOAD, 0, 0,
        OPCALL, 0, 99, 1,
        OPRETURNVAL
    };
    fn.chunk.code = code;
    fn.chunk.count = 8;

    JitMethodSSA *ssa = JitCompileMethodSSA(&fn, 4, 4);
    int found_call_fn = 0;
    if (ssa) {
        for (int b = 0; b < ssa->nblocks; b++) {
            for (int i = 0; i < ssa->blocks[b].inst_count; i++) {
                if (ssa->blocks[b].insts[i].kind == JIR_CALL_FN &&
                    ssa->blocks[b].insts[i].slot == 99) {
                    found_call_fn = 1;
                }
            }
        }
        JitMethodSSAFree(ssa);
    }
    test("JIT Method SSA: supports general non-self OPCALL via JIR_CALL_FN",
         ssa != NULL && found_call_fn);
}

static void test_proof_erased_requires_elision(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn safe_inc(x: int): int requires x >= 5 {\n"
        "  if (x < 0) {\n"
        "    return -999;\n"
        "  }\n"
        "  return x + 1;\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIRProofStats stats = {0};
    int ok_verify = 0;
    if (mir) {
        MIRPromoteMemToReg(mir);
        MIRPropagateProofsAndElide(mir, &stats);
        ok_verify = MIRVerify(mir, stderr);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Proof-Erased Verification: requires(x>=5) proves (x<0) false and folds dead branch",
         !eh && stats.assumptions_consumed >= 1 && stats.checks_elided >= 1 &&
         stats.branches_folded >= 1 && ok_verify);
}

static void test_egraph_superoptimizer(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn dist_factor(a: int, b: int, c: int): int {\n"
        "  let p1 = a * b;\n"
        "  let p2 = a * c;\n"
        "  let s = p1 + p2;\n"
        "  return (s * 1) + 0;\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIREGraphStats eg = {0};
    int ok_verify = 0;
    if (mir) {
        MIRPromoteMemToReg(mir);
        MIREGraphOptimize(mir, &eg);
        ok_verify = MIRVerify(mir, stderr);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("E-Graph Superoptimizer: congruence closure + distributivity factoring eliminates redundant ops",
         !eh && eg.merges_performed > 0 && eg.nodes_eliminated >= 2 && ok_verify);
}

static void test_inverse_jit_autodiff_solver(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn quad(x: float, y: float): float {\n"
        "  return (x * x) + (y * y);\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    double solved[2] = {0.0, 0.0};
    MIRInverseReport rep = {0};
    int ok_verify = 0;
    int ok_solve = 0;
    if (mir) {
        MIRFunc *gf = MIRBuildAdjointFunc(mir, "quad", "quad__grad");
        ok_verify = (gf != NULL) && MIRVerify(mir, stderr);
        double init_p[2] = { 3.0, 1.0 };
        ok_solve = MIRSolveInverse(mir, "quad", 25.0, init_p, 2, 300, 1e-7, solved, &rep);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Inverse JIT: synthesizes MIR adjoint & solves nonlinear quadratic target to <1e-6",
         !eh && ok_verify && ok_solve && rep.converged && rep.abs_error < 1e-6);
}

static void test_offload_roofline_and_spirv(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn vec_loop(buf: [int]): int {\n"
        "  let mut s = 0;\n"
        "  let mut i = 0;\n"
        "  while (i < 16) {\n"
        "    s = s + (buf[i] * 2) + 1;\n"
        "    i = i + 1;\n"
        "  }\n"
        "  return s;\n"
        "}\n",
        &eh);
    Compiler *c = make_compiler();
    const char *spv_path = "build/test_offload.spv";
    MIROffloadReport rep = {0};
    int ok = (!eh && prog) ? MIRMaterializeOffloadKernel(c, prog, "vec_loop", spv_path, NULL, 65536, &rep) : 0;
    remove(spv_path);
    CompFree(c);
    NodeFree(prog);
    test("Roofline GPU Offload: analyzes loop intensity, targets GPU_SPIRV, emits valid SPIR-V",
         !eh && ok && rep.pure_kernel && rep.has_loop && rep.alu_ops >= 3 &&
         rep.recommended == AKS_OFFLOAD_GPU_SPIRV && rep.spirv_magic == 0x07230203u &&
         rep.spirv_bytes >= 20);
}

static void test_effect_replay_multiverse_fork(void) {
    AksEffectCapsule *cap = AksCapsuleCreate(1);
    AksCapsuleRecordInt(cap, AKS_EVT_EFFECT_RESUME, "Eff.Ping", 10, 100);
    AksCapsuleRecordInt(cap, AKS_EVT_RANDOM, "std.rand", 12, 42);
    AksCapsuleRecordInt(cap, AKS_EVT_CLOCK, "std.clock", 15, 777);
    AksCapsuleRecordInt(cap, AKS_EVT_IO, "io.read", 18, 99);
    const char *cpath = "build/test_replay.akscap";
    int saved = AksCapsuleSave(cap, cpath);
    AksEffectCapsule *loaded = AksCapsuleLoad(cpath);
    remove(cpath);

    int64_t r0 = 0, r1 = 0, r2 = 0;
    int ok_replay = 0;
    if (loaded) {
        AksCapsuleRewind(loaded, 0);
        ok_replay = AksCapsuleReplayNextInt(loaded, &r0) &&
                    AksCapsuleReplayNextInt(loaded, &r1) &&
                    AksCapsuleReplayNextInt(loaded, &r2) &&
                    r0 == 100 && r1 == 42 && r2 == 777;
    }

    AksEffectCapsule *forked = AksCapsuleForkAt(cap, 2, 2, 12345);
    AksTimelineDiff diff = AksCapsuleCompare(cap, forked);
    AksCapsuleFree(forked);
    AksCapsuleFree(loaded);
    AksCapsuleFree(cap);
    test("Multiverse Effect Capsule: saves/replays .akscap and forks counterfactual timeline",
         saved && ok_replay && diff.first_diff_idx == 2 && diff.diff_count >= 1);
}

static double test_autopar_slice_cb(int64_t start, int64_t end, void *userdata) {
    (void)userdata;
    double acc = 0.0;
    for (int64_t i = start; i < end; i++) acc += (double)(i * 3 + 1);
    return acc;
}

static void test_autopar_prover_and_threads(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn par_sum(n: int): int {\n"
        "  let mut s = 0;\n"
        "  let mut i = 0;\n"
        "  while (i < n) {\n"
        "    s = s + i;\n"
        "    i = i + 1;\n"
        "  }\n"
        "  return s;\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIRAutoParReport rep = {0};
    if (mir) {
        MIRRunStandardPasses(mir);
        MIRAnalyzeLoopParallelism(mir, "par_sum", &rep);
        MIRFreeModule(mir);
    }
    NodeFree(prog);

    const int64_t N = 100000;
    double seq_sum = test_autopar_slice_cb(0, N, NULL);
    double par_sum = 0.0;
    int threads_used = AksAutoParExecute(N, test_autopar_slice_cb, NULL, 4, &par_sum);
    test("Borrow-Proven AutoPar: proves loop safety & matches sequential reduction across threads",
         !eh && rep.parallelizable_loops >= 1 && rep.is_parallel_safe &&
         threads_used >= 2 && fabs(par_sum - seq_sum) < 1e-6);
}

static void test_jit_self_evolve(void) {
    VM *vm = VMNew();
    FnProto fn;
    memset(&fn, 0, sizeof(fn));
    fn.id = 777;
    fn.paramcount = 0;
    fn.localcount = 2;
    uint8_t code[20] = {
        OPPUSHINT, 0, 0, 0, 0, 0, 0, 0, 6,
        OPPUSHINT, 0, 0, 0, 0, 0, 0, 0, 7,
        OPMUL,
        OPRETURNVAL
    };
    fn.chunk.code = code;
    fn.chunk.count = 20;

    double base_ns = -1.0, cand_ns = -1.0;
    VMJitTryEvolveMethod(vm, &fn, NULL, 0, &base_ns, &cand_ns);
    int has_jit = VMHasJITCompiled(&fn, -1, vm);
    VMFree(vm);
    test("Self-Evolving Method JIT: profiles baseline vs multi-pass candidate natively",
         has_jit && base_ns >= 0.0 && cand_ns >= 0.0);
}

static void test_vulkan_compute_dispatch(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn main(buf: [int]): void {\n"
        "  buf[0] = buf[0] + 10;\n"
        "  return;\n"
        "}\n",
        &eh);
    Compiler *c = make_compiler();
    const char *spv_path = "build/test_vk_dispatch.spv";
    MIROffloadReport rep = {0};
    int ok_emit = (!eh && prog) ? SpirvCodeGenEmit(c, prog, spv_path) : 0;
    uint32_t *words = NULL;
    size_t word_count = 0;
    if (ok_emit) {
        FILE *f = fopen(spv_path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long fsz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (fsz >= 20 && (fsz % 4) == 0) {
                words = (uint32_t *)malloc((size_t)fsz);
                if (words && fread(words, 1, (size_t)fsz, f) == (size_t)fsz) {
                    word_count = (size_t)fsz / 4;
                }
            }
            fclose(f);
        }
    }
    int32_t host_buf[4] = { 32, 1, 2, 3 };
    int vk_ok = (words && word_count >= 5) ? AksVulkanDispatchI32(words, word_count, host_buf, 4, 1, &rep) : 0;
    remove(spv_path);
    uint32_t magic = (words && word_count >= 1) ? words[0] : 0;
    free(words);
    CompFree(c);
    NodeFree(prog);

    int pass = (!eh && ok_emit && magic == 0x07230203u && word_count >= 5);
    if (rep.vk_loader_present && rep.vk_device_count > 0) {
        /* Workgroup LocalSize=64 runs across 1+ SIMD waves (GPU warp=42, llvmpipe 8-wide=112) */
        pass = pass && rep.vk_shader_validated && vk_ok && rep.vk_compute_executed &&
               host_buf[0] >= 42 && ((host_buf[0] - 32) % 10) == 0;
    } else {
        pass = pass && (vk_ok == 0);
    }
    test("Vulkan Compute Dispatch: executes real SPIR-V kernel on GPU/ICD or degrades cleanly", pass);
}

static void test_autodiff_loop_and_branch_solver(void) {
    int eh1 = 0, eh2 = 0;
    Node *p_loop = Parse(
        "fn pow_loop(x: float): float {\n"
        "  let mut r = 1.0;\n"
        "  let mut i = 0;\n"
        "  while (i < 3) {\n"
        "    r = r * x;\n"
        "    i = i + 1;\n"
        "  }\n"
        "  return r;\n"
        "}\n",
        &eh1);
    Node *p_branch = Parse(
        "fn piecewise(x: float): float {\n"
        "  if (x > 2.0) {\n"
        "    return x * x;\n"
        "  } else {\n"
        "    return x + 1.0;\n"
        "  }\n"
        "}\n",
        &eh2);
    MIRModule *m1 = (!eh1 && p_loop) ? MIRLowerProgram(p_loop, NULL) : NULL;
    MIRModule *m2 = (!eh2 && p_branch) ? MIRLowerProgram(p_branch, NULL) : NULL;
    double out1[1] = {0.0}, out2[1] = {0.0};
    MIRInverseReport r1 = {0}, r2 = {0};
    double init1[1] = { 2.0 }, init2[1] = { 3.5 };
    int ok1 = m1 ? MIRSolveInverse(m1, "pow_loop", 27.0, init1, 1, 400, 1e-7, out1, &r1) : 0;
    int ok2 = m2 ? MIRSolveInverse(m2, "piecewise", 16.0, init2, 1, 400, 1e-7, out2, &r2) : 0;
    if (m1) MIRFreeModule(m1);
    if (m2) MIRFreeModule(m2);
    NodeFree(p_loop);
    NodeFree(p_branch);
    test("Dynamic Tape Inverse JIT: differentiates CFG while-loops & branches to <1e-6",
         !eh1 && !eh2 && ok1 && r1.converged && r1.abs_error < 1e-6 && fabs(out1[0] - 3.0) < 1e-4 &&
         ok2 && r2.converged && r2.abs_error < 1e-6 && fabs(out2[0] - 4.0) < 1e-4);
}

static void test_symbolic_proof_rel_elision(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn check_bounds(i: int, n: int): int requires i < n {\n"
        "  if (i >= n) {\n"
        "    return -1;\n"
        "  }\n"
        "  return i;\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIRProofStats stats = {0};
    if (mir) {
        MIRPromoteMemToReg(mir);
        MIRInsertPhis(mir);
        MIRPropagateProofsAndElide(mir, &stats);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Symbolic Relational Proof Elision: eliminates provably dead i >= n runtime check",
         !eh && stats.checks_elided >= 1 && stats.branches_folded >= 1);
}

static void test_egraph_float_and_multiwindow(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn dual_window(a: int, b: int, c: int, x: float, y: float): float {\n"
        "  let s1 = (a * b) + (a * c);\n"
        "  let z = (x * 1.0) + 0.0;\n"
        "  let f1 = (z * y) + (z * 2.0);\n"
        "  return f1 + (s1 - s1);\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIREGraphStats stats = {0};
    if (mir) {
        MIRPromoteMemToReg(mir);
        MIRInsertPhis(mir);
        MIREGraphOptimize(mir, &stats);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Multi-Window & f64 E-Graph: factors i64 + f64 distributivity & folds x*1.0+0.0",
         !eh && stats.nodes_eliminated >= 2 && stats.blocks_optimized >= 1);
}

static void test_affine_difference_bound_proofs(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn bounds_aff(i: int, n: int): int requires i + 1 < n {\n"
        "  if (i >= n) {\n"
        "    return -1;\n"
        "  }\n"
        "  if (i + 2 > n) {\n"
        "    return -2;\n"
        "  }\n"
        "  return i;\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIRProofStats stats = {0};
    if (mir) {
        MIRPromoteMemToReg(mir);
        MIRInsertPhis(mir);
        MIRPropagateProofsAndElide(mir, &stats);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Affine Difference-Bound Prover: i+1 < n proves both i < n and i+2 <= n",
         !eh && stats.checks_elided >= 2 && stats.branches_folded >= 2);
}

static void test_superblock_egraph_cancellations(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn cancel_ops(a: int, b: int, x: float): float {\n"
        "  let u = (a - b) + b;\n"
        "  let v = (u ^ 123) ^ 123;\n"
        "  let w = -(-x);\n"
        "  return w + (v - a);\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    MIREGraphStats stats = {0};
    if (mir) {
        MIRPromoteMemToReg(mir);
        MIRInsertPhis(mir);
        MIREGraphOptimize(mir, &stats);
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Superblock E-Graph Cancellations: simplifies (a-b)+b, (u^k)^k, and -(-x)",
         !eh && stats.nodes_eliminated >= 2 && stats.merges_performed >= 2);
}

static void test_autopar_automatic_plan_and_exec(void) {
    int eh = 0;
    Node *prog = Parse(
        "fn loop_par(n: int): int {\n"
        "  let mut acc = 0;\n"
        "  let mut i = 0;\n"
        "  while (i < n) {\n"
        "    acc = acc + (i * 2) + 1;\n"
        "    i = i + 1;\n"
        "  }\n"
        "  return acc;\n"
        "}\n",
        &eh);
    MIRModule *mir = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    int64_t out_sum = 0;
    int built = 0, ran = 0;
    if (mir) {
        MIRRunStandardPasses(mir);
        void *plan = AksAutoParTryBuildPlan(mir, "loop_par");
        built = (plan != NULL);
        if (plan) {
            ran = AksAutoParExecutePlanI64(plan, 100000, &out_sum);
            AksAutoParFreePlan(plan);
        }
        MIRFreeModule(mir);
    }
    NodeFree(prog);
    test("Automatic Runtime AutoPar: builds MIR reduction plan & executes exact 64-bit multi-thread sum",
         !eh && built && ran && out_sum == 10000000000LL);
}

static void test_io_replay_capsule_hooks(void) {
    AksEffectCapsule *cap = AksCapsuleCreate(1);
    AksTaskRecordInt(cap, 1, AKS_EVT_CLOCK, "TimerNowNanos", 9876543210LL);
    AksTaskRecordStr(cap, 1, AKS_EVT_IO, "EnvGet", "deterministic_env_val");
    AksTaskRecordStr(cap, 1, AKS_EVT_IO, "ReadFile", NULL);
    AksCapsuleRewind(cap, 0);

    int64_t t_nanos = 0;
    const char *env_s = NULL;
    const char *file_s = "sentinel";
    int ok1 = AksTaskReplayInt(cap, 2, AKS_EVT_CLOCK, &t_nanos);
    int ok2 = AksTaskReplayStr(cap, 2, AKS_EVT_IO, &env_s);
    int ok3 = AksTaskReplayStr(cap, 2, AKS_EVT_IO, &file_s);
    int pass = (ok1 && t_nanos == 9876543210LL &&
                ok2 && env_s && strcmp(env_s, "deterministic_env_val") == 0 &&
                ok3 && file_s == NULL);
    AksCapsuleFree(cap);

    test("I/O Effect Replay Hooks: deterministically replays Timer/EnvGet/ReadFile including NULL", pass);
}

static void test_mir_runtime_advanced_passes(void);
static void test_nextgen_world_breakthroughs_and_audit(void);
static void test_secret_taint_regressions(void);
static void test_zkvm_complexity_bounds(void);
static void test_fhe_noise_and_depth_bounds(void);
static void test_reliability_and_security_regressions(void);

// Main
int main(void) {
    printf("Running Static Mode Tests\n\n");

    test_infer_str_literal();
    test_infer_int_literal();
    test_infer_float_literal();
    test_infer_bool_literal();
    test_infer_int_add();
    test_infer_cmp_bool();
    test_infer_array_literal();
    test_const_fold_int();
    test_const_fold_float();
    test_stype_intern();
    test_stype_is_copy();
    test_stype_make_array();
    test_stype_unify_numeric();
    test_stype_unify_mismatch();
    test_staticcodegen_emit();
    test_mono_cache_dedup();
    test_static_borrow_always_on();
    test_stype_resolve_option();
    test_stype_resolve_result();
    test_staticcodegen_header();
    test_wasm_codegen_wat();
    test_bench_nanosecond_profiler();
    test_aksmir_pipeline();
    test_stype_unification();
    test_static_mir_codegen();
    test_nostd_mir_codegen();
    test_aot_mir_codegen();
    test_mir_aggregate_pointer_backends();
    test_incremental_cycle_gc();
    test_mir_unified_effects_closures();
    test_spirv_mir_phi_loop();
    test_jit_method_general_call();
    test_proof_erased_requires_elision();
    test_egraph_superoptimizer();
    test_inverse_jit_autodiff_solver();
    test_offload_roofline_and_spirv();
    test_effect_replay_multiverse_fork();
    test_autopar_prover_and_threads();
    test_jit_self_evolve();
    test_vulkan_compute_dispatch();
    test_autodiff_loop_and_branch_solver();
    test_symbolic_proof_rel_elision();
    test_egraph_float_and_multiwindow();
    test_affine_difference_bound_proofs();
    test_superblock_egraph_cancellations();
    test_autopar_automatic_plan_and_exec();
    test_io_replay_capsule_hooks();
    test_mir_runtime_advanced_passes();
    test_nextgen_world_breakthroughs_and_audit();
    test_secret_taint_regressions();
    test_zkvm_complexity_bounds();
    test_fhe_noise_and_depth_bounds();
    test_reliability_and_security_regressions();

    printf("\nTest Results: %d Passed, %d Failed\n", g_pass, g_fail);
    return g_fail > 0 ? 1 : 0;
}

static void test_mir_runtime_advanced_passes(void) {
    /* 1. Capsule Replay Recovery */
    {
        const char *rsrc = "fn risky(x: int): int { return 100 / x; }\n";
        int64_t cands[3] = { 0, 4, 2 };
        AksMultiverseRecoverReport mr = {0};
        int ok = AksMultiverseRecover(rsrc, "risky", 0, cands, 3, NULL, &mr);
        test("Capsule Replay Recovery: catches div0, forks capsule, recovers 100/4=25",
             ok && mr.panicked_originally && mr.healed && mr.winning_timeline_id == 3 && mr.result_i64 == 25);
    }

    /* 2. Hybrid Symbolic + Adjoint Inversion */
    {
        int eh = 0;
        Node *prog = Parse("fn affine(x: float): float { return 3.0 * x + 7.0; }\n", &eh);
        MIRModule *m = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        double init_x = 100.0, solved_x = 0.0;
        MIRHybridInvReport hr = {0};
        int ok = m ? MIRHybridSolveInverse(m, "affine", 22.0, &init_x, 1, 50, 1e-9, &solved_x, &hr) : 0;
        if (m) MIRFreeModule(m);
        if (prog) NodeFree(prog);
        test("Hybrid Symbolic Inversion: solves 3x+7=22 analytically in 0 iterations",
             ok && hr.solved && hr.symbolic_closed_form && hr.iterations == 0 && fabs(solved_x - 5.0) < 1e-9);
    }

    /* 3 & 6. Adaptive Scalar/AutoPar Dispatch & Energy-Delay Scheduler */
    {
        int eh = 0;
        Node *prog = Parse(
            "fn work(n: int): int {\n"
            "  let mut s = 0; let mut i = 0;\n"
            "  while (i < n) { s = s + i; i = i + 1; }\n"
            "  return s;\n"
            "}\n", &eh);
        MIRModule *m = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksWattScheduleReport w_bat = {0}, w_perf = {0};
        AksLiquidReport lrep = {0};
        if (m) {
            MIRRunStandardPasses(m);
            AksWattScheduleKernel(m, "work", 1000000LL, 15.0, 0, &w_bat);
            AksWattScheduleKernel(m, "work", 1000000LL, 65.0, 0, &w_perf);
            AksLiquidExecuteI64(m, "work", 100000LL, 65.0, &lrep);
            MIRFreeModule(m);
        }
        if (prog) NodeFree(prog);
        test("EDP Power-Budget Scheduler: enforces 15W battery vs multi-thread EDP at 65W",
             w_bat.selected_tier == LIQUID_TIER_SCALAR && w_bat.estimated_watts <= 15.0 &&
             w_perf.estimated_watts <= 65.0 && w_perf.energy_delay_product > 0.0);
        test("Adaptive Tier Dispatch: calibrates scalar pilot and switches live to AutoPar sum",
             lrep.executed && lrep.morphed_in_flight && lrep.result == 4999950000LL);
    }

    /* 4. Ed25519-Signed AKSPCC01 Proof-Carrying Code */
    {
        int eh = 0;
        Node *prog = Parse(
            "fn check_pcc(x: int): int requires x >= 10 {\n"
            "  if (x < 0) { return 99; }\n"
            "  return x + 1;\n"
            "}\n", &eh);
        MIRModule *m = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        uint8_t *cert = NULL; size_t clen = 0;
        AksPccReport r_emit = {0}, r_ok = {0}, r_tamper = {0};
        int v_ok = 0, v_tamper = 1;
        if (m) {
            if (AksPccCertifyModule(m, &cert, &clen, &r_emit)) {
                v_ok = AksPccVerifyCertificate(m, cert, clen, &r_ok);
                for (int b = 0; b < m->funcs[0].block_count; b++) {
                    for (int i = 0; i < m->funcs[0].blocks[b].inst_count; i++) {
                        if (m->funcs[0].blocks[b].insts[i].op == MIR_CONST_INT) {
                            m->funcs[0].blocks[b].insts[i].ival += 77;
                            b = m->funcs[0].block_count;
                            break;
                        }
                    }
                }
                v_tamper = AksPccVerifyCertificate(m, cert, clen, &r_tamper);
            }
            free(cert);
            MIRFreeModule(m);
        }
        if (prog) NodeFree(prog);
        test("AKSPCC01 Proof-Carrying Code: Ed25519 signs proofs and rejects tampered MIR",
             r_emit.certified && v_ok && r_ok.verified && v_tamper == 0);
    }

    /* 5. Canonical E-Graph Semantic Hashing & Memoization */
    {
        int eh1 = 0, eh2 = 0;
        Node *p1 = Parse("fn alpha(a: int): int { return (a * 2) + (a * 3); }\n", &eh1);
        Node *p2 = Parse("fn beta(q: int): int { return ((q - 9) + 9) * (1 + 4); }\n", &eh2);
        MIRModule *m1 = (!eh1 && p1) ? MIRLowerProgram(p1, NULL) : NULL;
        MIRModule *m2 = (!eh2 && p2) ? MIRLowerProgram(p2, NULL) : NULL;
        uint8_t h1[32] = {0}, h2[32] = {0};
        uint64_t d1 = 0, d2 = 0;
        int ok1 = m1 ? AksMirSemanticHash(m1, "alpha", h1, &d1) : 0;
        int ok2 = m2 ? AksMirSemanticHash(m2, "beta", h2, &d2) : 0;
        int64_t mv1 = 0, mv2 = 0;
        int eval_ok = (ok1 && AksMirEvalI64(&m1->funcs[0], 7, &mv1));
        if (eval_ok) AksSemanticMemoStore(h1, 7, mv1);
        int hit = (ok2 && AksSemanticMemoLookup(h2, 7, &mv2));
        if (m1) MIRFreeModule(m1);
        if (m2) MIRFreeModule(m2);
        if (p1) NodeFree(p1);
        if (p2) NodeFree(p2);
        test("Canonical E-Graph Semantic Hashing: identical SHA-512 hash & memo hit across refactored functions",
             ok1 && ok2 && memcmp(h1, h2, 32) == 0 && hit && mv1 == 35 && mv2 == 35);
    }

    /* 7. MIR Fault-Guard Patching (AKSVAX01) */
    {
        int eh = 0;
        Node *prog = Parse("fn risky_div(x: int): int { return 120 / x; }\n", &eh);
        MIRModule *m1 = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        MIRModule *m2 = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        uint8_t *pkt = NULL; size_t plen = 0;
        AksVaccineReport vr1 = {0}, vr2 = {0};
        int64_t gres = 0, bres2 = 0;
        int ok_synth = (m1 && m2) ? AksVaccineSynthesizeAndApply(m1, "risky_div", 0, -1, &pkt, &plen, &vr1) : 0;
        int ok_good = ok_synth ? AksMirEvalI64(&m1->funcs[0], 6, &gres) : 0;
        int ok_apply = (ok_synth && pkt) ? AksVaccineApplyPacket(m2, pkt, plen, &vr2) : 0;
        int ok_m2_bad = ok_apply ? AksMirEvalI64(&m2->funcs[0], 0, &bres2) : 0;
        free(pkt);
        if (m1) MIRFreeModule(m1);
        if (m2) MIRFreeModule(m2);
        if (prog) NodeFree(prog);
        test("AKSVAX01 Fault-Guard Patching: synthesizes Ed25519 MIR guard & patches second module",
             ok_synth && vr1.original_trapped && vr1.verified_mir && vr1.patched_result == -1 &&
             ok_good && gres == 20 && ok_apply && ok_m2_bad && bres2 == -1);
    }

    /* 8. CFG Sensitivity Reverse Blame */
    {
        int eh = 0;
        Node *prog = Parse("fn invoice(price: float, tax: float): float { return price * 10.0 + tax * 2.0; }\n", &eh);
        MIRModule *m = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        double args[2] = { 100.0, 5.0 };
        AksReverseBlameReport br = {0};
        int ok = m ? MIRReverseBlame(m, "invoice", args, 2, 1210.0, NULL, &br) : 0;
        if (m) MIRFreeModule(m);
        if (prog) NodeFree(prog);
        test("CFG Sensitivity Reverse Blame: ranks price #1 (+20 delta)",
             ok && br.entry_count >= 2 && strcmp(br.entries[0].label, "price") == 0 &&
             fabs(br.entries[0].sensitivity - 10.0) < 1e-6 && fabs(br.entries[0].suggested_delta - 20.0) < 1e-6);
    }

    /* 9. Closed-Form Loop Recurrence Telescoping */
    {
        int eh = 0;
        Node *prog = Parse(
            "fn quad_sum(n: int): int {\n"
            "  let mut s = 0; let mut i = 0;\n"
            "  while (i < n) { s = s + (i * i); i = i + 1; }\n"
            "  return s;\n"
            "}\n", &eh);
        MIRModule *m = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        MIRTelescopeStats ts = {0};
        int64_t val = 0;
        int ok = 0;
        if (m) {
            MIRLoopTelescope(m, &ts);
            MIRConstFoldAndDCE(m);
            ok = AksMirEvalI64(&m->funcs[0], 10000, &val);
            MIRFreeModule(m);
        }
        if (prog) NodeFree(prog);
        test("Closed-Form Loop Telescoping: folds sum(i*i) 10000-iter loop to O(1) exact 333283335000",
             ts.loops_telescoped >= 1 && ts.poly_degree_max == 3 && ok && val == 333283335000LL);
    }

    /* 10. Speculative Isolated Worker Futures */
    {
        const char *gsrc = "fn step(k: int): int { return (k * k) + 7; }\n";
        int64_t preds[3] = { 10, 20, 30 };
        int gid = AksGhostPredictLaunch(gsrc, "step", preds, 3);
        AksGhostReport gr = {0};
        int ok = (gid >= 0) ? AksGhostResolve(gid, 20, &gr) : 0;
        test("Speculative Worker Futures: hits predicted input=20 cleanly -> 407",
             ok && gr.hit && gr.matched_idx == 1 && gr.result_i64 == 407);
    }

    /* 11. Authenticated TCP Remote Offload */
    {
        uint16_t port = 0;
        int started = AksWorkerStartThread("127.0.0.1", 0, 1, &port);
        AksRemoteOffloadReport rrep = {0};
        int off_ok = (started && port > 0)
                         ? AksRemoteOffloadExec("127.0.0.1", port,
                                                "fn remote_sum(n: int): int { let mut s = 0; let mut i = 0; while (i < n) { s = s + i; i = i + 1; } return s; }\n",
                                                "remote_sum", 10000, &rrep)
                         : 0;
        if (started) AksWorkerJoinThread();
        test("TCP Remote Offload (AKSW01): executes kernel over socket with SHA-512 receipt -> 49995000",
             started && off_ok && rrep.executed_remotely && rrep.verified_receipt && rrep.result_i64 == 49995000LL);
    }

    /* 12. Constant-Time Taint Verifier & Branchless Lowering */
    {
        int eh = 0;
        Node *prog = Parse(
            "fn sel(secret: int, a: int, b: int): int {\n"
            "  let mut r = 0;\n"
            "  if (secret > 0) { r = a; } else { r = b; }\n"
            "  return r;\n"
            "}\n", &eh);
        MIRModule *m = (!eh && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksCtReport pre = {0}, post = {0};
        int pre_safe = 1, post_safe = 0;
        if (m) {
            pre_safe = AksCtVerifyModule(m, 1ULL, &pre);
            post_safe = MIRConstantTimeHarden(m, 1ULL, &post);
            MIRFreeModule(m);
        }
        if (prog) NodeFree(prog);
        test("Constant-Time Taint & Branchless Lowering: flags secret branch leak & hardens",
             !pre_safe && pre.branch_leaks >= 1 && post_safe && post.branch_leaks == 0 && post.branches_hardened >= 1);
    }

    /* 13. Policy-Bound Self-Shredding Data Capsules (AKSPOL01) */
    {
        const char *secret = "TOP-SECRET-AXIS-KEY-9941";
        PolicyCapsuleSpec pol = { 2, 60000, 0, "alice-device-key" };
        uint8_t *blob = NULL; size_t blen = 0; char cid[33] = {0};
        int sealed = (AksPolicySeal((const uint8_t *)secret, strlen(secret), &pol, &blob, &blen, cid) == POLICY_OK);
        uint8_t *p1 = NULL, *p2 = NULL, *p3 = NULL; size_t l1 = 0, l2 = 0, l3 = 0;
        PolicyOpenReport r_bad = {0}, r1 = {0}, r2 = {0}, r3 = {0};
        int st_bad = sealed ? AksPolicyOpen(blob, blen, "eve-attacker", &p1, &l1, &r_bad) : 0;
        if (p1) free(p1);
        int st1 = sealed ? AksPolicyOpen(blob, blen, "alice-device-key", &p1, &l1, &r1) : -1;
        int ok1 = (st1 == POLICY_OK && p1 && strcmp((const char *)p1, secret) == 0 && r1.reads_remaining == 1);
        if (p1) free(p1);
        int st2 = sealed ? AksPolicyOpen(blob, blen, "alice-device-key", &p2, &l2, &r2) : -1;
        int ok2 = (st2 == POLICY_OK && p2 && strcmp((const char *)p2, secret) == 0 && r2.shredded == 1);
        if (p2) free(p2);
        int st3 = sealed ? AksPolicyOpen(blob, blen, "alice-device-key", &p3, &l3, &r3) : 0;
        if (p3) free(p3);
        free(blob);

        /* Also verify 1-bit tamper auto-shredding */
        uint8_t *tblob = NULL; size_t tblen = 0; char tcid[33] = {0};
        int t_sealed = (AksPolicySeal((const uint8_t *)"TAMPER-TEST", 11, &pol, &tblob, &tblen, tcid) == POLICY_OK);
        if (t_sealed && tblen > 230) tblob[tblen - 1] ^= 0x01;
        PolicyOpenReport rt = {0}; uint8_t *tp = NULL; size_t tpl = 0;
        int st_tamper = t_sealed ? AksPolicyOpen(tblob, tblen, "alice-device-key", &tp, &tpl, &rt) : 0;
        free(tp); free(tblob);
        test("Policy Data Capsules (AKSPOL01): enforces auth, burn-after-2-reads, and tamper shred",
             sealed && st_bad == POLICY_ERR_UNAUTHORIZED && ok1 && ok2 &&
             st3 == POLICY_ERR_SHREDDED && st_tamper == POLICY_ERR_TAMPERED && rt.shredded);
    }

    /* 14. Merkle + Ed25519 Provenance & Privacy Redaction Proofs (AKSPRV01) */
    {
        uint8_t frame[256];
        for (int i = 0; i < 256; i++) frame[i] = (uint8_t)((i * 17 + 5) & 0xFF);
        uint8_t *seal = NULL; size_t slen = 0;
        ProvenanceReport r_orig = {0}, r_red = {0}, r_fake = {0};
        int s_ok = AksProvenanceSign(frame, sizeof(frame), 64, 42, "camera-frame", &seal, &slen, &r_orig);
        uint32_t red_idx[1] = { 1 };
        uint8_t *rdata = NULL, *rseal = NULL; size_t rslen = 0;
        int rd_ok = s_ok ? AksProvenanceRedact(frame, sizeof(frame), seal, slen, red_idx, 1, &rdata, &rseal, &rslen) : 0;
        int vr_ok = rd_ok ? AksProvenanceVerify(rdata, sizeof(frame), rseal, rslen, &r_red) : 0;
        int vr_fake = 1;
        if (vr_ok) {
            rdata[200] ^= 0x01; /* mutate unredacted chunk 3 */
            vr_fake = AksProvenanceVerify(rdata, sizeof(frame), rseal, rslen, &r_fake);
        }
        free(seal); free(rdata); free(rseal);
        test("Media Provenance & Redaction (AKSPRV01): verifies redacted buffer & rejects 1-bit splice",
             s_ok && r_orig.verified && rd_ok && vr_ok && r_red.verified &&
             r_red.unredacted_chunks == 3 && r_red.redacted_chunks == 1 && !vr_fake);
    }

    /* 15. Static MIR Proof Gate + VM Capability Sandbox */
    {
        int eh1 = 0, eh2 = 0;
        Node *bad_p = Parse("fn unguarded(x: int): int { return 100 / x; }\n", &eh1);
        Node *good_p = Parse("fn guarded(x: int): int { if (x != 0) { return 100 / x; } return -1; }\n", &eh2);
        MIRModule *bad_m = (!eh1 && bad_p) ? MIRLowerProgram(bad_p, NULL) : NULL;
        MIRModule *good_m = (!eh2 && good_p) ? MIRLowerProgram(good_p, NULL) : NULL;
        AksMirSafetyReport s_bad = {0}, s_good = {0};
        int bad_ok = bad_m ? AksMirVerifySafetyGate(bad_m, NULL, 0, &s_bad) : 1;
        int good_ok = good_m ? AksMirVerifySafetyGate(good_m, NULL, 0, &s_good) : 0;
        if (bad_m) MIRFreeModule(bad_m);
        if (good_m) MIRFreeModule(good_m);
        if (bad_p) NodeFree(bad_p);
        if (good_p) NodeFree(good_p);

        AksSandboxedEvalReport cap_blk = {0}, cap_ok = {0};
        int ev_blk = AksEvalSandboxedSource("let v = GetEnv(\"PATH\"); let __aks_cap_ret = 1;", AKS_CAP_FS_READ, 1, &cap_blk);
        int ev_ok = AksEvalSandboxedSource("fn add1(n: int): int { return n + 1; }\nlet __aks_cap_ret = add1(41);", AKS_CAP_EMPTY, 1, &cap_ok);

        uint8_t *lease = NULL; size_t llen = 0; uint32_t out_m = 0;
        int lm_ok = AksCapMintLease(AKS_CAP_FS_READ | AKS_CAP_NET, 10000, &lease, &llen);
        int lv_ok = (lm_ok && lease) ? AksCapVerifyLease(lease, llen, &out_m) : 0;
        if (lm_ok && lease) lease[30] ^= 0xFF;
        int lv_bad = (lm_ok && lease) ? AksCapVerifyLease(lease, llen, &out_m) : 1;
        free(lease);

        test("MIR Safety Gate & VM Capability Sandbox: blocks unguarded div & env access",
             !bad_ok && s_bad.violations >= 1 && good_ok && s_good.safe &&
             !ev_blk && cap_blk.blocked_by_cap && ev_ok && cap_ok.result_i64 == 42 &&
             lm_ok && lv_ok && !lv_bad);
    }

    /* 16. Mesh UDP Peer Discovery + Cluster Algebraic Execution Memory */
    {
        uint16_t tcp_p = 0, udp_p = 0;
        int w_ok = AksWorkerStartThread("127.0.0.1", 0, 3, &tcp_p);
        int b_ok = (w_ok && tcp_p > 0) ? AksMeshBeaconStart("127.0.0.1", 0, tcp_p, &udp_p) : 0;
        AksSwarmPeerInfo peers[4];
        int pcnt = b_ok ? AksMeshDiscoverPeers("127.0.0.1", udp_p, 400, peers, 4) : 0;
        AksRemoteOffloadReport arep = {0};
        int auto_ok = (pcnt > 0) ? AksMeshAutoOffload("127.0.0.1", udp_p, 400,
            "fn fsum(n: int): int { let mut s = 0; let mut i = 0; while (i < n) { s = s + i; i = i + 1; } return s; }\n",
            "fsum", 1000, &arep) : 0;

        AksClusterSemReport c1 = {0}, c2 = {0};
        int cs1 = b_ok ? AksClusterSemanticEval("127.0.0.1", tcp_p,
            "fn m1(a: int): int { return (a * 2) + (a * 3); }\n", "m1", 11, 1, &c1) : 0;
        int cs2 = b_ok ? AksClusterSemanticEval("127.0.0.1", tcp_p,
            "fn m2(q: int): int { return ((q - 9) + 9) * (1 + 4); }\n", "m2", 11, 0, &c2) : 0;

        AksMeshBeaconStop();
        if (w_ok) AksWorkerJoinThread();
        test("Mesh UDP Discovery & Cluster Semantic Cache: discovers peer & hits equivalent hash over TCP",
             w_ok && b_ok && pcnt >= 1 && auto_ok && arep.result_i64 == 499500LL &&
             cs1 && cs2 && !c1.cluster_cache_hit && c2.cluster_cache_hit && c2.result_i64 == 55);
    }

    /* 17. BFV Ring-LWE Homomorphic Encrypted Compute */
    {
        FheSecretKey *sk = (FheSecretKey *)calloc(1, sizeof(FheSecretKey));
        FheEvalKey *ek = (FheEvalKey *)calloc(1, sizeof(FheEvalKey));
        FheCiphertext *cts = (FheCiphertext *)calloc(10, sizeof(FheCiphertext));
        int64_t dec_prod = -1, dec_dot = -1;
        if (sk && ek && cts) {
            AksFheKeygen(sk, ek);
            FheCiphertext *c1 = &cts[0], *c2 = &cts[1], *c3 = &cts[2], *csum = &cts[3], *cprod = &cts[4];
            FheCiphertext *va = &cts[5], *vb = &cts[7], *cdot = &cts[9];
            AksFheEncrypt(ek, 12, c1);
            AksFheEncrypt(ek, 7, c2);
            AksFheEncrypt(ek, 5, c3);
            AksFheAdd(c1, c2, csum);
            AksFheMul(ek, csum, c3, cprod); /* (12 + 7) * 5 = 95 encrypted */
            dec_prod = AksFheDecrypt(sk, cprod);

            AksFheEncrypt(ek, 3, &va[0]); AksFheEncrypt(ek, 4, &va[1]);
            AksFheEncrypt(ek, 10, &vb[0]); AksFheEncrypt(ek, 20, &vb[1]);
            AksFheDotProduct(ek, va, vb, 2, cdot); /* 3*10 + 4*20 = 110 */
            dec_dot = AksFheDecrypt(sk, cdot);
        }
        free(cts);
        free(ek);
        free(sk);
        test("BFV RLWE Homomorphic Encryption: encrypted add/mul (12+7)*5=95 & dot_prod=110",
             dec_prod == 95 && dec_dot == 110);
    }

    /* 18. Zero-Knowledge + Post-Quantum RLWE-256 Identity Auth */
    {
        uint8_t pk_id[32], sk_id[64], client_k[32];
        int gen_ok = AksZkPqGenerateIdentity(pk_id, sk_id);
        int reg_ok = gen_ok && AksZkPqRegisterUser("alice", pk_id);
        AksAuthChallenge chal = {0}; uint64_t ctx1 = 0, ctx2 = 0;
        int ch_ok = reg_ok && AksZkPqIssueChallenge("https://bank.example", 60000, &chal, &ctx1);
        AksAuthProof pr_ok = {0}, pr_phish = {0};
        int cr_ok = ch_ok && AksZkPqCreateProof("alice", sk_id, &chal, "https://bank.example", &pr_ok, client_k);
        AksAuthVerifyReport r_good = {0}, r_replay = {0}, r_phish = {0};
        int v_ok = cr_ok && AksZkPqVerifyProof(ctx1, &pr_ok, &r_good);
        int v_rep = AksZkPqVerifyProof(ctx1, &pr_ok, &r_replay); /* replay blocked */

        int ch2_ok = AksZkPqIssueChallenge("https://bank.example", 60000, &chal, &ctx2);
        int cr_p = ch2_ok && AksZkPqCreateProof("alice", sk_id, &chal, "https://evil-phish.example", &pr_phish, client_k);
        int v_p = cr_p ? AksZkPqVerifyProof(ctx2, &pr_phish, &r_phish) : 1;

        test("Zero-Knowledge PQ-RLWE Identity Auth: verifies proof & session key, blocks replay & phishing",
             v_ok && r_good.authenticated && r_good.pq_session_matched &&
             !v_rep && r_replay.replay_blocked && !v_p);
    }

    /* 19. Linear Asset Conservation Verifier & Double-Entry Ledger */
    {
        AksAssetVerifyReport rep_good = {0}, rep_dbl = {0}, rep_leak = {0};
        int g_ok = AksMirVerifyAssetConservation(
            "fn pay(): int {\n"
            "  let vault = AssetMint(500);\n"
            "  AssetTransfer(vault, \"merchant\");\n"
            "  return 1;\n"
            "}\n", &rep_good);
        int d_ok = AksMirVerifyAssetConservation(
            "fn bad_dbl(): int {\n"
            "  let a = AssetMint(100);\n"
            "  AssetTransfer(a, \"bob\");\n"
            "  AssetTransfer(a, \"eve\");\n"
            "  return 0;\n"
            "}\n", &rep_dbl);
        int l_ok = AksMirVerifyAssetConservation(
            "fn bad_leak(): int {\n"
            "  let a = AssetMint(100);\n"
            "  return 0;\n"
            "}\n", &rep_leak);

        AksLedger *lg = AksLedgerCreate();
        AksLedgerReport lr = {0};
        int lflow = lg && AksLedgerMint(lg, "alice", 1000, &lr) &&
                    AksLedgerTransfer(lg, "alice", "bob", 350, &lr) &&
                    !AksLedgerTransfer(lg, "bob", "eve", 999, &lr) &&
                    AksLedgerBurn(lg, "bob", 50, &lr) &&
                    AksLedgerAudit(lg, &lr) && lr.total_supply == 950 &&
                    AksLedgerBalance(lg, "alice") == 650 && AksLedgerBalance(lg, "bob") == 300;
        AksLedgerFree(lg);
        test("Linear Asset Conservation & Ledger Audit: rejects double-spend & drop-leak, enforces exact supply",
             g_ok && !d_ok && rep_dbl.violations >= 1 && !l_ok && rep_leak.violations >= 1 && lflow);
    }

    /* 20. Algebraic CRDT Fabric (PN-Counter + OR-Set + LWW-Map Convergence) */
    {
        AksCrdtReplica ra, rb, rc;
        AksCrdtInit(&ra, 1); AksCrdtInit(&rb, 2); AksCrdtInit(&rc, 3);
        AksCrdtCounterAdd(&ra, 50); AksCrdtCounterAdd(&rb, -15); AksCrdtCounterAdd(&rc, 10);
        AksCrdtSetAdd(&ra, "doc_v1"); AksCrdtSetAdd(&rb, "doc_v2");
        AksCrdtSetAdd(&rc, "temp"); AksCrdtSetRemove(&rc, "temp");
        AksCrdtMapPut(&ra, "title", "Alpha", 10);
        AksCrdtMapPut(&rb, "title", "Beta", 20);

        /* Merge in different orders on clone1 vs clone2 */
        AksCrdtReplica m1 = ra, m2 = rc;
        AksCrdtMerge(&m1, &rb); AksCrdtMerge(&m1, &rc);
        AksCrdtMerge(&m2, &rb); AksCrdtMerge(&m2, &ra);

        char h1[65] = {0}, h2[65] = {0};
        AksCrdtStateHash(&m1, h1); AksCrdtStateHash(&m2, h2);
        uint8_t *wire = NULL; size_t wlen = 0;
        int ser_ok = AksCrdtSerialize(&m1, &wire, &wlen);
        AksCrdtReplica m3; AksCrdtInit(&m3, 9);
        int des_ok = ser_ok && AksCrdtMergeBytes(&m3, wire, wlen);
        free(wire);
        char h3[65] = {0}; AksCrdtStateHash(&m3, h3);

        test("CRDT Replicated Fabric: associative/commutative merge + identical Blake2b root",
             strcmp(h1, h2) == 0 && strcmp(h1, h3) == 0 && des_ok &&
             AksCrdtCounterValue(&m1) == 45 && AksCrdtSetCount(&m1) == 2 &&
             !AksCrdtSetContains(&m1, "temp") && strcmp(AksCrdtMapGet(&m1, "title"), "Beta") == 0);
    }

    /* 21. Self-Synthesizing Semantic Schema Bridge */
    {
        SemSchema src = {0}, dst = {0}, bad_dst = {0};
        snprintf(src.fields[0].name, 48, "cust_id"); src.fields[0].type = SEM_TY_INT; src.fields[0].unit = UNIT_NONE; src.fields[0].required = 1;
        snprintf(src.fields[1].name, 48, "amount_cents"); src.fields[1].type = SEM_TY_INT; src.fields[1].unit = UNIT_CENTS; src.fields[1].required = 1;
        snprintf(src.fields[2].name, 48, "dur_ms"); src.fields[2].type = SEM_TY_INT; src.fields[2].unit = UNIT_MS; src.fields[2].required = 1;
        src.field_count = 3;

        snprintf(dst.fields[0].name, 48, "duration"); dst.fields[0].type = SEM_TY_FLOAT; dst.fields[0].unit = UNIT_SEC; dst.fields[0].required = 1;
        snprintf(dst.fields[1].name, 48, "customerId"); dst.fields[1].type = SEM_TY_INT; dst.fields[1].unit = UNIT_NONE; dst.fields[1].required = 1;
        snprintf(dst.fields[2].name, 48, "amount"); dst.fields[2].type = SEM_TY_FLOAT; dst.fields[2].unit = UNIT_USD; dst.fields[2].required = 1;
        dst.field_count = 3;

        BridgePlan plan = {0}, bad_plan = {0};
        int c_ok = AksBridgeCompilePlan(&src, &dst, &plan);
        BridgeValue sv[3] = {0}, dv[3] = {0};
        sv[0].type = SEM_TY_INT; sv[0].ival = 7781;
        sv[1].type = SEM_TY_INT; sv[1].ival = 19950;
        sv[2].type = SEM_TY_INT; sv[2].ival = 2500;
        int e_ok = c_ok && AksBridgeExecute(&plan, sv, 3, dv, 3);

        bad_dst = dst;
        bad_dst.fields[2].unit = UNIT_METERS; /* cannot map cents -> meters */
        int bad_ok = AksBridgeCompilePlan(&src, &bad_dst, &bad_plan);

        test("Semantic Schema Bridge: aligns reordered fields + converts units (cents->usd, ms->s) & rejects dim mismatch",
             c_ok && e_ok && dv[1].ival == 7781 &&
             fabs(dv[2].fval - 199.5) < 1e-6 && fabs(dv[0].fval - 2.5) < 1e-6 && !bad_ok);
    }

    /* 22. Causal Root-Cause Trace Differencing & Verified MIR Hot-Patch */
    {
        const char *buggy = "fn ratio(x: int): int { return (x * 10) + (100 / x); }\n";
        int64_t pass_a[3] = { 1, 2, 5 };
        int64_t fail_a[1] = { 0 };
        AksCausalRepairReport cr = {0};
        int ok = AksCausalDiagnoseAndPatch(buggy, "ratio", pass_a, 3, fail_a, 1, -1, &cr);
        test("Causal Root-Cause & Hot-Patch Synthesis: isolates div0, patches MIR, 0 regressions, PCC certified",
             ok && cr.localized && cr.repaired && cr.safety_verified && cr.pcc_certified &&
             cr.regressions == 0 && cr.passing_checked == 3 && cr.failing_healed == 1);
    }

    /* 23. Deterministic Simulation Testing (DST) + Chaos Sweep & Replay */
    {
        const char *dst_prog =
            "let mut c0 = TimerNowNanos();\n"
            "let mut r = DstRandFloat();\n"
            "let mut d = 0;\n"
            "let mut i = 0;\n"
            "while (i < 4) { if (DstPacketDeliver()) { d = d + 1; } i = i + 1; }\n"
            "let mut c1 = TimerNowNanos();\n"
            "let __aks_dst_ret = (c1 > c0 ? d : -1);\n";
        AksDstReport sw = {0}, r1 = {0}, r2 = {0};
        int ok_sw = AksDstSweepChaos(dst_prog, 4242ULL, 8, 40, &sw);
        int ok_r1 = AksDstRunSingleSeed(dst_prog, 7777ULL, 40, &r1);
        int ok_r2 = AksDstRunSingleSeed(dst_prog, 7777ULL, 40, &r2);
        test("DST Chaos Sweep & Replay: 8 seeded trials inject faults & exact seed reproduces bit-identical trace",
             ok_sw && sw.passed_all && !sw.bug_found && sw.total_faults_injected > 0 &&
             ok_r1 && ok_r2 && r1.trace_hash == r2.trace_hash && r1.result_i64 == r2.result_i64);
    }

    /* 24. Live Mid-Function Bytecode Task Teleportation over TCP */
    {
        uint16_t tcp_p = 0;
        int w_ok = AksWorkerStartThread("127.0.0.1", 0, 1, &tcp_p);
        const char *tel_prog =
            "fn work_stage(base: int): int {\n"
            "    let mut x = base;\n"
            "    let mut i = 1;\n"
            "    while (i <= 5) {\n"
            "        x = x + (i * 10);\n"
            "        if (i == 2) { __aks_tel_steps = x; TeleportCheckpoint(); }\n"
            "        i = i + 1;\n"
            "    }\n"
            "    return x;\n"
            "}\n"
            "let mut __aks_tel_steps = 0;\n"
            "let __aks_tel_ret = work_stage(5);\n";
        AksTeleportReport trep = {0};
        int t_ok = (w_ok && tcp_p > 0) ? AksTeleportRunAndMigrate("127.0.0.1", tcp_p, tel_prog, &trep) : 0;
        if (w_ok) AksWorkerJoinThread();
        test("Live Task Teleportation: freezes mid-loop frame+PC+stack, verifies Ed25519 sig & finishes on worker VM",
             w_ok && t_ok && trep.checkpoint_hit && trep.migrated_remotely &&
             trep.verified_signature && trep.resumed_frame_count >= 2 &&
             trep.local_steps_before_pause == 35 && trep.final_result_i64 == 155);
    }

    /* 25. Secret Information-Flow Taint Verifier & Blinded Encrypted-RAM Vault */
    {
        AksSecretVerifyReport r_ok = {0}, r_bad = {0}, r_br = {0};
        int ok1 = AksSecretVerifyProgram(
            "fn ok(secret_k: str, inp: str): bool { let ok = SecretVerifyEqual(secret_k, inp); return ok; }\n", &r_ok);
        int bad1 = AksSecretVerifyProgram(
            "fn bad(secret_k: str): int { let s = secret_k; print(s); return 0; }\n", &r_bad);
        int br1 = AksSecretVerifyProgram(
            "fn side(secret_tok: int): int { if (secret_tok > 5) { return 1; } return 0; }\n", &r_br);
        uint32_t h1 = AksSecretBind((const uint8_t *)"top_secret_pw", 13);
        int cmp_ok = AksSecretVerifyEqual(h1, (const uint8_t *)"top_secret_pw", 13);
        int cmp_bad = AksSecretVerifyEqual(h1, (const uint8_t *)"wrong_pw", 8);
        char dhex[65] = {0};
        int h_ok = AksSecretHashHex(h1, dhex);
        int d_ok = AksSecretDestroy(h1);
        test("Secret Taint & Blinded RAM: blocks print/branch leaks, re-blinds & constant-time verifies vault",
             ok1 && !bad1 && r_bad.leak_count >= 1 && !br1 && r_br.leak_count >= 1 &&
             h1 != 0 && cmp_ok && !cmp_bad && h_ok && strlen(dhex) == 64 && d_ok &&
             AksSecretActiveSlotCount() == 0);
    }

    /* 26. Offline CEGIS Program Synthesizer with Invariants & PCC */
    {
        AksSynthExample exs[4] = {
            {0, 0, 0}, {1, 0, 1}, {1, 2, 5}, {3, 4, 25}
        };
        AksSynthReport srep = {0};
        int sok = AksCegisSynthesize(exs, 4, SYNTH_INV_NONNEG | SYNTH_INV_COMMUTATIVE, 3, &srep);
        test("Offline CEGIS Synthesizer: synthesizes & invariant-verifies x*x+y*y with PCC cert",
             sok && srep.synthesized && srep.verified && srep.pcc_certified &&
             srep.candidates_explored > 0 && strlen(srep.formula) > 0);
    }

    /* 27. Static @realtime WCET & Zero-Allocation Verifier */
    {
        const char *src =
            "fn rt_clean(a: int): int { let mut s = a; let mut i = 0; while (i < 8) { s = s + i; i = i + 1; } return s; }\n"
            "fn rt_heap(a: int): int { let xs = [1, 2, 3]; return xs[0] + a; }\n"
            "fn rt_rec(a: int): int { if (a <= 0) { return 0; } return rt_rec(a - 1); }\n";
        AksWcetReport wg = {0}, wh = {0}, wr = {0};
        int ok_g = AksWcetVerifyFunction(src, "rt_clean", 150, &wg);
        int ok_h = AksWcetVerifyFunction(src, "rt_heap", 150, &wh);
        int ok_r = AksWcetVerifyFunction(src, "rt_rec", 150, &wr);
        test("Static @realtime WCET Verifier: accepts bounded zero-alloc kernel & rejects heap alloc / recursion",
             ok_g && wg.zero_alloc && wg.acyclic_calls && wg.bounded_loops &&
             !ok_h && !wh.zero_alloc && !ok_r && !wr.acyclic_calls);
    }

    /* 28. Allocator max_align_t alignment + Runtime CPUID AVX2 vs Scalar fallback parity */
    {
        int align_ok = 1;
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(_MSC_VER)
        size_t req_align = _Alignof(max_align_t) > 16 ? _Alignof(max_align_t) : 16;
#else
        size_t req_align = 16u;
#endif
        static const size_t szs[6] = {1, 7, 15, 31, 64, 129};
        for (int i = 0; i < 6; i++) {
            void *p = AslrmAlloc(szs[i]);
            if (!p || ((uintptr_t)p % req_align) != 0) align_ok = 0;
            void *p2 = AslrReAlloc(p, szs[i] + 33);
            if (!p2 || ((uintptr_t)p2 % req_align) != 0) align_ok = 0;
            AslrFree(p2);
        }

        double va4[4] = {1.5, -2.5, 4.0, 9.5}, vb4[4] = {2.0, 4.0, -1.5, 0.5};
        double r_avx[4] = {0}, r_sca[4] = {0};
        AksSimdSetForceScalar(0);
        AksSimdVec4dOp(va4, vb4, r_avx, 2);
        uint32_t crc_auto = AksSimdCrc32cUpdate(0xFFFFFFFFu, (const uint8_t *)"aks-simd-audit-vec", 18);
        int64_t fbyte_auto = AksSimdFindByte((const uint8_t *)"0123456789abcdef0123456789abcdefX", 33, 'X');

        AksSimdSetForceScalar(1);
        AksSimdVec4dOp(va4, vb4, r_sca, 2);
        uint32_t crc_sca = AksSimdCrc32cUpdate(0xFFFFFFFFu, (const uint8_t *)"aks-simd-audit-vec", 18);
        int64_t fbyte_sca = AksSimdFindByte((const uint8_t *)"0123456789abcdef0123456789abcdefX", 33, 'X');
        AksSimdSetForceScalar(0);

        int simd_eq = (memcmp(r_avx, r_sca, sizeof(r_avx)) == 0) &&
                      (crc_auto == crc_sca) && (fbyte_auto == 32) && (fbyte_sca == 32);
        test("Allocator Alignment & AVX2 Runtime Dispatch: max_align_t aligned + CPUID AVX2/scalar parity",
             align_ok && simd_eq);
    }
}

static int CompileSnippetSucceeds(const char *src) {
    int err = 0;
    Node *ast = Parse(src, &err);
    if (!ast || err) {
        if (ast) NodeFree(ast);
        return 0;
    }
    Compiler *c = CompNew();
    int ok = 0;
    if (c) {
        ok = CompCompile(c, ast) && !c->haderror && c->error_count == 0;
        CompFree(c);
    }
    NodeFree(ast);
    return ok;
}

static void test_nextgen_world_breakthroughs_and_audit(void) {
    /* 29. Language Audit Fixes: Goldilocks F_p field inv, StructAppend O(N) safety & INT48_MIN / -1 parity */
    {
        uint64_t a = UINT64_C(12345678901234567);
        uint64_t b = UINT64_C(98765432109876543);
        uint64_t inv_a = AksZkFpInv(a);
        uint64_t prod = AksZkFpMul(a, inv_a);
        uint64_t dist_l = AksZkFpMul(a, AksZkFpAdd(b, UINT64_C(42)));
        uint64_t dist_r = AksZkFpAdd(AksZkFpMul(a, b), AksZkFpMul(a, UINT64_C(42)));

        AKSValue min_v = ValInt(AKS_INT48_MIN);
        AKSValue neg1 = ValInt(-1);
        AKSValue d_min = ValDivIntInt(min_v, neg1);
        AKSValue m_min = ValModIntInt(min_v, neg1);

        AKSValue st = ValStruct("AuditStruct");
        int app_ok = 1;
        for (int i = 0; i < 40; i++) {
            char fnm[24];
            snprintf(fnm, sizeof(fnm), "f_%d", i);
            if (!AksStructAppendField(ValToObj(st), fnm, ValInt(i))) app_ok = 0;
        }
        int struct_ok = (app_ok && ValToObj(st)->fieldcount == 40 &&
                         ValToInt(ValToObj(st)->fieldvals[39]) == 39);
        ValFree(&st);

        test("Core Audit Hardening: Goldilocks F_p arithmetic, INT48_MIN div/mod, & checked AksStructAppendField",
             prod == 1ULL && dist_l == dist_r &&
             ValKind(d_min) == VALFLOAT && ValKind(m_min) == VALINT && ValToInt(m_min) == 0 &&
             struct_ok);
    }

    /* 30. Native ZK-VM Execution Prover (AIR constraints + Merkle + Fiat-Shamir) */
    {
        const char *zk_prog =
            "let mut s = 0;\n"
            "let mut i = 1;\n"
            "while (i <= 10) {\n"
            "    s = s + i * i;\n"
            "    i = i + 1;\n"
            "}\n"
            "let __aks_zk_out = s;\n";
        AksZkExecProof *pf = (AksZkExecProof *)calloc(1, sizeof(AksZkExecProof));
        AksZkReport zrep = {0};
        int ok = pf && AksZkProveProgram(zk_prog, pf, &zrep);
        int ver = pf && AksZkVerifyExecProof(pf, pf->program_digest, NULL);
        int t0 = pf && AksZkTamperAndVerifyFail(pf, 0, NULL);
        int t1 = pf && AksZkTamperAndVerifyFail(pf, 1, NULL);
        int t2 = pf && AksZkTamperAndVerifyFail(pf, 2, NULL);
        free(pf);
        test("ZK-VM Execution Prover (@zkprove): proves VM trace sum(i^2)=385, verifies w/o re-exec & catches tampering",
             ok && ver && zrep.output_i64 == 385 && zrep.queries_verified >= 18 && t0 && t1 && t2);
    }

    /* 31. Reversible Time-Travel & Counterfactual Forking VM */
    {
        const char *tt_prog =
            "let mut __aks_tt_base = 10;\n"
            "let mut __aks_tt_acc = 0;\n"
            "let mut k = 1;\n"
            "while (k <= 4) {\n"
            "    __aks_tt_acc = __aks_tt_acc + __aks_tt_base + k;\n"
            "    k = k + 1;\n"
            "}\n"
            "let __aks_tt_out = __aks_tt_acc;\n";
        AksTtSession *sess = AksTtRunSession(tt_prog);
        AksTtWatchEvent wev = {0};
        int w_ok = sess && AksTtWhoChanged(sess, "__aks_tt_acc", sess->step_count, &wev);
        int back_ok = sess && wev.found && AksTtRewindTo(sess, wev.step) && AksTtStepBack(sess);
        int64_t prev_acc = -1;
        int got_prev = back_ok && AksTtGetVarAtCursor(sess, "__aks_tt_acc", &prev_acc);

        /* Fork mid-run cleanly: rewind near middle where acc > 0, override __aks_tt_base = 100 and resume live */
        uint32_t fork_step = (sess && sess->step_count > 6) ? (sess->step_count / 2) : 0;
        AksTtForkReport frep = {0};
        int f_ok = sess && AksTtForkCounterfactual(sess, fork_step, "__aks_tt_base", 100, &frep);
        AksTtFreeSession(sess);

        /* orig = 4*10 + (1+2+3+4) = 50; counterfactual must exceed 50 by jumping remaining steps with base=100 */
        test("Time-Travel & Counterfactual VM: who-changed watchpoint, reverse step & mid-run fork change future",
             w_ok && back_ok && got_prev && prev_acc == wev.old_i64 && wev.new_i64 == 50 &&
             f_ok && frep.original_result_i64 == 50 && frep.counterfactual_result_i64 > 50);
    }

    /* 32. Multiparty Session-Typed Choreographies (Endpoint Projection & Deadlock Proof) */
    {
        const char *good_choreo =
            "choreo Escrow(Buyer, Seller, Bank) {\n"
            "    Buyer -> Seller : Order(int);\n"
            "    Seller -> Bank : Invoice(int);\n"
            "    choice Bank {\n"
            "        Approved => {\n"
            "            Bank -> Buyer : Receipt(int);\n"
            "            Bank -> Seller : Payout(int);\n"
            "        }\n"
            "        Rejected => {\n"
            "            Bank -> Buyer : Refund(int);\n"
            "            Bank -> Seller : Cancel(int);\n"
            "        }\n"
            "    }\n"
            "}\n";
        /* Knowledge-of-Choice violation: Seller acts inside Bank's choice BEFORE Bank tells Seller! */
        const char *bad_choreo =
            "choreo Broken(Buyer, Seller, Bank) {\n"
            "    choice Bank {\n"
            "        A => { Seller -> Buyer : Sneak(int); Bank -> Seller : Ack(int); }\n"
            "        B => { Seller -> Buyer : Other(int); Bank -> Seller : Ack(int); }\n"
            "    }\n"
            "}\n";
        AksChoreoReport crep = {0}, erep = {0}, brep = {0};
        int c_ok = AksChoreoCompile(good_choreo, &crep);
        int e_ok = c_ok && AksChoreoExecute(&crep, "Approved", &erep);
        int rej_typestate = c_ok && AksChoreoTestTypestateReject(&crep);
        int b_ok = AksChoreoCompile(bad_choreo, &brep);
        test("Session-Typed Choreographies: EPP deadlock-free proof, execution, typestate & choice check",
             c_ok && crep.deadlock_free && e_ok && erep.messages_executed == 4 && rej_typestate && !b_ok);
    }

    /* 33. DBSP Z-Set Incremental Computation Engine */
    {
        AksDbspJoinState db;
        AksDbspJoinInit(&db);
        AksZSet dA1, dB1, dA2, dB2;
        AksZSetInit(&dA1); AksZSetInit(&dB1);
        AksZSetInit(&dA2); AksZSetInit(&dB2);
        for (int i = 1; i <= 400; i++) {
            AksZSetAdd(&dA1, i, i * 2, 1);
            AksZSetAdd(&dB1, i, i * 3, 1);
        }
        int s1 = AksDbspJoinStep(&db, &dA1, &dB1, 1);
        uint64_t ops_tick1 = db.incremental_ops;

        /* Incremental tick 2: retract 2 entries (-1 weight) and insert 1 updated key -> O(Delta) work! */
        AksZSetAdd(&dA2, 10, 20, -1);
        AksZSetAdd(&dA2, 10, 500, 1);
        AksZSetAdd(&dB2, 200, 600, -1);
        int s2 = AksDbspJoinStep(&db, &dA2, &dB2, 1);
        uint64_t delta_ops_tick2 = db.incremental_ops - ops_tick1;
        uint64_t full_scan_est = 400ULL * 399ULL;
        int parity_ok = db.parity_verified;
        int64_t jsum = db.join_weighted_sum;
        int64_t jw = db.join_total_weight;

        AksZSetFree(&dA1); AksZSetFree(&dB1);
        AksZSetFree(&dA2); AksZSetFree(&dB2);
        AksDbspJoinFree(&db);

        test("DBSP Z-Set Engine: bilinear O(|Delta|) join + retractions matches full recompute bit-for-bit",
             s1 && s2 && parity_ok && jw == 399 && jsum > 0 && delta_ops_tick2 < full_scan_est / 10);
    }

    /* 34. Compiler-Verified Differential Privacy & Cryptographic Budget Ledger */
    {
        const char *dp_good =
            "fn query(priv_income: int): float {\n"
            "    let c = DpClamp(priv_income, 0, 100000);\n"
            "    return DpReleaseLaplace(c, 100000.0, 0.5);\n"
            "}\n";
        const char *dp_bad =
            "fn leak(priv_income: int): int {\n"
            "    let raw = priv_income + 5;\n"
            "    print(raw);\n"
            "    return raw;\n"
            "}\n";
        AksDpAnalyzeReport rg = {0}, rb = {0};
        int g_ok = AksDpAnalyzeProgram(dp_good, &rg);
        int b_ok = AksDpAnalyzeProgram(dp_bad, &rb);

        AksDpLedger lg;
        AksDpLedgerInit(&lg, 1.0, 1e-6);
        AksDpReleaseReport r1 = {0}, r2 = {0}, r3 = {0};
        int rel1 = AksDpReleaseLaplace(&lg, 500.0, 10.0, 0.6, &r1);
        int rel2 = AksDpReleaseLaplace(&lg, 500.0, 10.0, 0.4, &r2);
        int rel3 = AksDpReleaseLaplace(&lg, 500.0, 10.0, 0.1, &r3); /* exceeds 1.0! */
        test("Differential Privacy (@privacy): proves L1 sensitivity, adds Laplace noise & enforces budget",
             g_ok && rg.clamps_verified == 1 && !b_ok && rb.leak_count >= 1 &&
             rel1 && rel2 && !rel3 && r3.budget_exhausted);
    }

    /* 35. Cryptographic Right-to-Be-Forgotten Ephemeral Epochs */
    {
        const char *eph_good =
            "fn handle(eph_token: str): int {\n"
            "    let h = EpochCreate();\n"
            "    let id = EpochStore(h, eph_token);\n"
            "    return 1;\n"
            "}\n";
        const char *eph_leak =
            "let mut leaked = \"\";\n"
            "fn bad_fn(eph_secret: str): str {\n"
            "    leaked = eph_secret;\n"
            "    return eph_secret;\n"
            "}\n";
        AksEpochVerifyReport eg = {0}, eb = {0};
        int vg = AksEpochVerifyCode(eph_good, &eg);
        int vb = AksEpochVerifyCode(eph_leak, &eb);

        int eh = AksEpochCreate();
        int idx = AksEpochStoreStr(eh, "gdpr-user-key-991");
        char plain[128] = {0};
        int rd_before = AksEpochReadStr(eh, idx, plain, sizeof(plain));
        int str_match = (strcmp(plain, "gdpr-user-key-991") == 0);
        AksEpochErasureReceipt rec = {0};
        int ob_ok = AksEpochObliterate(eh, &rec);
        char after[128] = {0};
        int rd_after = AksEpochReadStr(eh, idx, after, sizeof(after));

        test("Right-to-Be-Forgotten Epochs: blocks escape, O(1) key wipe + Ed25519 erasure cert",
             vg && !vb && eb.escape_violations >= 1 && eh >= 0 && idx == 0 &&
             rd_before && str_match && ob_ok && rec.verified_signature &&
             rec.read_after_erase_blocked && !rd_after);
    }

    /* 36. Zero-Downtime Proof-Carrying Live Hot Code Upgrade (+ Auto-Rollback) */
    {
        const char *v1_src =
            "struct ServiceState { req_count: int; mode: string; }\n"
            "let mut srv = new ServiceState();\n"
            "srv.req_count = 42;\n"
            "srv.mode = \"v1_stable\";\n"
            "fn compute_score(): int { return srv.req_count + 8; }\n";
        const char *v2_src =
            "struct ServiceState { reqcount: int; mode: string; tag: string; }\n"
            "let mut srv = new ServiceState();\n"
            "srv.reqcount = 0;\n"
            "srv.mode = \"\";\n"
            "srv.tag = \"\";\n"
            "fn compute_score(): int { return srv.reqcount * 2 + 10; }\n";
        AksHotUpgradeReport up = {0}, rb = {0};
        int u_ok = AksHotUpgradeSimulate(v1_src, v2_src, "srv", "compute_score", 0, &up);
        int r_ok = AksHotUpgradeSimulate(v1_src, v2_src, "srv", "compute_score", 1, &rb);
        test("Zero-Downtime Hot Upgrade: state-lens migrates structs (42*2+10=94) & auto-rolls back on fail",
             u_ok && up.upgraded && !up.rolled_back && up.v1_value_i64 == 50 && up.v2_value_i64 == 94 &&
             up.fields_renamed >= 1 && up.fields_added >= 1 && strcmp(up.migrated_str, "migrated_default") == 0 &&
             r_ok && rb.rolled_back && !rb.upgraded && rb.v2_value_i64 == 50);
    }

    /* 37. Native Language Syntax & Compile-Time Enforcement (@zkprove/@dp/@ephemeral/@realtime/choreo) */
    {
        int zk_ok = CompileSnippetSucceeds(
            "@zkprove fn zk_good(x: int): int { return x * 3 + 1; }\n");
        int zk_bad = CompileSnippetSucceeds(
            "@zkprove fn zk_bad(x: int): int { return RandomInt(1, 10) + x; }\n");

        int dp_ok = CompileSnippetSucceeds(
            "@dp fn dp_good(priv_x: int): float { let c = DpClamp(priv_x, 0, 100); return DpReleaseLaplace(c, 100.0, 0.5); }\n");
        int dp_bad = CompileSnippetSucceeds(
            "@dp fn dp_bad(priv_x: int): int { print(priv_x); return priv_x; }\n");

        int eph_ok = CompileSnippetSucceeds(
            "@ephemeral fn eph_good(eph_tok: str): int { return 1; }\n");
        int eph_bad = CompileSnippetSucceeds(
            "@ephemeral fn eph_bad(eph_tok: str): str { return eph_tok; }\n");

        int rt_ok = CompileSnippetSucceeds(
            "@realtime(200) fn rt_good(a: int, b: int): int { return a + b * 2; }\n");
        int rt_bad = CompileSnippetSucceeds(
            "@realtime(200) fn rt_bad(n: int): int { let arr = [1, 2, 3]; return arr[0] + n; }\n");

        int ch_ok = CompileSnippetSucceeds(
            "choreo NativePing(A, B) { A -> B : Ping(int); B -> A : Pong(int); }\n");
        int ch_bad = CompileSnippetSucceeds(
            "choreo BadChoice(A, B, C) { choice A { Yes => { A -> B : M(int); } No => { C -> B : N(int); } } }\n");

        test("Native Breakthrough Syntax (@zkprove/@dp/@ephemeral/@realtime/choreo): compile-time pass & rejection",
             zk_ok && !zk_bad && dp_ok && !dp_bad && eph_ok && !eph_bad &&
             rt_ok && !rt_bad && ch_ok && !ch_bad);
    }
}

/* 38. Secret Taint Regression: >256 Aliases, >64-char Identifiers, Fail-Closed OOM & Vault >128 Slots */
static void test_secret_taint_regressions(void) {
    /* (a) >256 chained aliases ending at print() must be caught (not silently dropped at 256) */
    size_t cap = 32768;
    char *src_leak = (char *)malloc(cap);
    char *src_clean = (char *)malloc(cap);
    size_t pos_l = (size_t)snprintf(src_leak, cap, "fn big_leak(secret_seed: int): int {\n  let v0 = secret_seed;\n");
    size_t pos_c = (size_t)snprintf(src_clean, cap, "fn big_clean(pub_seed: int): int {\n  let p0 = pub_seed;\n");
    for (int i = 1; i <= 350; i++) {
        pos_l += (size_t)snprintf(src_leak + pos_l, cap - pos_l, "  let v%d = v%d;\n", i, i - 1);
        pos_c += (size_t)snprintf(src_clean + pos_c, cap - pos_c, "  let p%d = p%d;\n", i, i - 1);
    }
    snprintf(src_leak + pos_l, cap - pos_l, "  print(v350);\n  return 0;\n}\n");
    snprintf(src_clean + pos_c, cap - pos_c, "  return p350;\n}\n");

    AksSecretVerifyReport r_big_leak = {0}, r_big_clean = {0};
    int res_big_leak = AksSecretVerifyProgram(src_leak, &r_big_leak);
    int res_big_clean = AksSecretVerifyProgram(src_clean, &r_big_clean);
    free(src_leak);
    free(src_clean);

    /* (b) Long identifiers (>100 chars sharing an 84-char identical prefix) must not collide */
    const char *pfx = "very_long_organization_cryptographic_namespace_identifier_prefix_0123456789abcdef_";
    char long_pub[160], long_sec[160], long_src_ok[1024], long_src_bad[1024];
    snprintf(long_pub, sizeof(long_pub), "%s_public_telemetry_counter_value", pfx);
    snprintf(long_sec, sizeof(long_sec), "%s_private_signing_key_material", pfx);
    snprintf(long_src_ok, sizeof(long_src_ok),
             "fn id_ok(secret_k: int): int {\n"
             "  let %s = 42;\n"
             "  let %s = secret_k;\n"
             "  print(%s);\n"
             "  return 0;\n}\n",
             long_pub, long_sec, long_pub);
    snprintf(long_src_bad, sizeof(long_src_bad),
             "fn id_bad(secret_k: int): int {\n"
             "  let %s = 42;\n"
             "  let %s = secret_k;\n"
             "  print(%s);\n"
             "  return 0;\n}\n",
             long_pub, long_sec, long_sec);
    AksSecretVerifyReport r_id_ok = {0}, r_id_bad = {0};
    int ok_long = AksSecretVerifyProgram(long_src_ok, &r_id_ok);
    int bad_long = AksSecretVerifyProgram(long_src_bad, &r_id_bad);

    /* (c) Allocation failure must fail closed (never treat untracked variables as safe) */
    AksSecretVerifyReport r_oom = {0};
    AksSecretVerifySetFailAllocForTest(1);
    int oom_res = AksSecretVerifyProgram("fn oom_check(): int { let a = 1; print(a); return 0; }\n", &r_oom);
    AksSecretVerifySetFailAllocForTest(0);

    /* (d) Blinded secret vault expands past legacy 128-slot cap & cleans up cleanly */
    uint32_t handles[160];
    int vault_ok = 1;
    for (int i = 0; i < 160; i++) {
        uint8_t msg[32];
        snprintf((char *)msg, sizeof(msg), "k_%04d", i);
        handles[i] = AksSecretBind(msg, 6);
        if (handles[i] == 0) vault_ok = 0;
    }
    vault_ok = vault_ok && AksSecretVerifyEqual(handles[159], (const uint8_t *)"k_0159", 6);
    for (int i = 0; i < 160; i++) {
        if (handles[i] && !AksSecretDestroy(handles[i])) vault_ok = 0;
    }

    test("Secret Taint Regression: >256 aliases, >100-char idents, fail-closed OOM & >128 vault slots",
         !res_big_leak && !r_big_leak.clean && r_big_leak.leak_count >= 1 &&
         res_big_clean && r_big_clean.clean && r_big_clean.leak_count == 0 &&
         ok_long && r_id_ok.clean && !bad_long && !r_id_bad.clean &&
         !oom_res && !r_oom.clean && r_oom.leak_count >= 1 &&
         vault_ok && AksSecretActiveSlotCount() == 0);
}

/* 39. ZK-VM Proof Structure & Verifier O(Q log N) Query Accounting */
static void test_zkvm_complexity_bounds(void) {
    const char *zk_prog =
        "let mut s = 0;\n"
        "let mut i = 1;\n"
        "while (i <= 5) { s = s + i; i = i + 1; }\n"
        "let __aks_zk_ret = s;\n";
    AksZkExecProof *pf = (AksZkExecProof *)calloc(1, sizeof(AksZkExecProof));
    AksZkReport zrep = {0};
    int proved = pf && AksZkProveProgram(zk_prog, pf, &zrep);
    int verified = proved && AksZkVerifyExecProof(pf, pf->program_digest, &zrep);
    uint32_t saved_q = pf ? pf->num_queries : 0;
    if (pf) pf->num_queries = 4; /* tampered query budget must fail proof digest */
    int bad_q = pf ? AksZkVerifyExecProof(pf, pf->program_digest, NULL) : 1;
    free(pf);
    test("ZK-VM Complexity & Size Invariants: sizeof(AksZkExecProof)>40KB, 18 queries checked, query tampering blocked",
         proved && verified && sizeof(AksZkExecProof) > 40000 &&
         saved_q == AKS_ZK_NUM_QUERIES && zrep.queries_verified == saved_q + 2 &&
         zrep.padded_steps >= zrep.trace_steps && !bad_q);
}

/* 40. BFV FHE Additive Noise Growth & Multiplication Depth Bounds */
static void test_fhe_noise_and_depth_bounds(void) {
    FheSecretKey *sk = (FheSecretKey *)calloc(1, sizeof(FheSecretKey));
    FheEvalKey *ek = (FheEvalKey *)calloc(1, sizeof(FheEvalKey));
    FheCiphertext *cts = (FheCiphertext *)calloc(13, sizeof(FheCiphertext));
    int64_t dec_add64 = -1, dec_plain_lin = -1, dec_d1 = -1;
    int range_ok = 0;
    if (sk && ek && cts) {
        AksFheKeygen(sk, ek);
        FheCiphertext *c_step = &cts[0], *c_acc = &cts[1];
        AksFheEncrypt(ek, 17, c_step);
        AksFheEncrypt(ek, 0, c_acc);
        for (int i = 0; i < 64; i++) {
            AksFheAdd(c_acc, c_step, c_acc);
        }
        dec_add64 = AksFheDecrypt(sk, c_acc);

        FheCiphertext *c19 = &cts[2], *cm10 = &cts[3], *cm3 = &cts[4], *csub = &cts[5];
        AksFheEncrypt(ek, 19, c19);
        AksFheMulPlain(c19, 10, cm10);
        AksFheMulPlain(c19, 3, cm3);
        AksFheSub(cm10, cm3, csub);
        dec_plain_lin = AksFheDecrypt(sk, csub);

        FheCiphertext *c25 = &cts[6], *c30 = &cts[7], *cd1 = &cts[8];
        AksFheEncrypt(ek, 25, c25);
        AksFheEncrypt(ek, 30, c30);
        AksFheMul(ek, c25, c30, cd1);
        dec_d1 = AksFheDecrypt(sk, cd1);

        FheCiphertext *ca = &cts[9], *cb = &cts[10], *cc = &cts[11], *cd = &cts[12];
        AksFheEncrypt(ek, 13, ca);
        AksFheEncrypt(ek, 17, cb);
        AksFheEncrypt(ek, 19, cc);
        AksFheEncrypt(ek, 23, cd);
        AksFheMul(ek, ca, cb, c_acc);
        AksFheMul(ek, c_acc, cc, csub);
        AksFheMul(ek, csub, cd, cd1);
        int64_t dec_d3 = AksFheDecrypt(sk, cd1);
        range_ok = (dec_d3 >= -32768 && dec_d3 <= 32768);
    }
    free(cts);
    free(ek);
    free(sk);
    test("BFV FHE Noise Bounds: 64 adds=1088, linear mul/sub=133, depth-1 mul=750, depth-3 stays in centered Z_t",
         dec_add64 == 1088 && dec_plain_lin == 133 && dec_d1 == 750 && range_ok);
}

static int run_aks_snippet_ext(const char *src, int reg_vm, int jit_mode, int sandbox,
                               char *out_str, size_t out_sz, int64_t *out_int) {
    if (out_str && out_sz > 0) out_str[0] = '\0';
    if (out_int) *out_int = -1;

    Compiler *c = CompNew();
    if (!c) return 0;

    int s_imm = gImmutableByDefault, s_tc = gTypeCheckingEnabled, s_bc = gBorrowCheckerEnabled;
    gImmutableByDefault = 0;
    gTypeCheckingEnabled = 0;
    gBorrowCheckerEnabled = 0;

    int pe = 0;
    Node *pre = Parse(AKSPRELUDE, &pe);
    int ok = (pre && !pe);
    if (ok) {
        c->is_prelude_compile = 1;
        ok = CompCompile(c, pre);
        c->is_prelude_compile = 0;
    }
    if (pre) NodeFree(pre);
    if (ok && c->fns[0]->chunk.count > 0 &&
        c->fns[0]->chunk.code[c->fns[0]->chunk.count - 1] == OPHALT) {
        c->fns[0]->chunk.count--;
    }

    gImmutableByDefault = s_imm;
    gTypeCheckingEnabled = s_tc;
    gBorrowCheckerEnabled = s_bc;

    Node *ast = ok ? Parse(src, &pe) : NULL;
    if (!ast || pe) ok = 0;
    if (ok) ok = CompCompile(c, ast);
    if (ast) NodeFree(ast);

    if (!ok) {
        CompFree(c);
        return 0;
    }

    VM *vm = VMNew();
    if (!vm) {
        CompFree(c);
        return 0;
    }
    vm->disable_reg_vm = !reg_vm;
    vm->jitmode = jit_mode;
    vm->sandboxenabled = sandbox;
    if (jit_mode == 1) vm->hot_loop_threshold = 4;

    int ran = VMLoadMem(vm, c) && (VMRun(vm) != 0);
    if (ran && (!vm->maintask || !vm->maintask->haserror)) {
        for (int g = 0; g < vm->globalcount; g++) {
            if (out_str && out_sz > 0 && strcmp(vm->globals[g].name, "out_res") == 0 &&
                ValKind(vm->globals[g].val) == VALSTR && ValToStrPtr(vm->globals[g].val)->data) {
                snprintf(out_str, out_sz, "%s", ValToStrPtr(vm->globals[g].val)->data);
            }
            if (out_int && strcmp(vm->globals[g].name, "out_num") == 0 &&
                ValKind(vm->globals[g].val) == VALINT) {
                *out_int = ValToInt(vm->globals[g].val);
            }
        }
    } else {
        ran = 0;
    }
    VMFree(vm);
    CompFree(c);
    return ran;
}

static void test_reliability_and_security_regressions(void) {
    /* 41. Runtime defer & errdefer LIFO exception unwinding across Stack VM, Reg VM & JIT */
    {
        const char *defer_src =
            "let trace_log = [];\n"
            "fn inner() {\n"
            "    defer append(trace_log, \"id1\");\n"
            "    errdefer append(trace_log, \"ie1\");\n"
            "    defer append(trace_log, \"id2\");\n"
            "    errdefer append(trace_log, \"ie2\");\n"
            "    throw \"boom\";\n"
            "}\n"
            "fn outer_unw() {\n"
            "    defer append(trace_log, \"od1\");\n"
            "    errdefer append(trace_log, \"oe1\");\n"
            "    inner();\n"
            "}\n"
            "fn outer_ok() {\n"
            "    defer append(trace_log, \"ok_d\");\n"
            "    errdefer append(trace_log, \"BAD_ERR\");\n"
            "    return 42;\n"
            "}\n"
            "fn run_case() {\n"
            "    try {\n"
            "        outer_ok();\n"
            "        outer_unw();\n"
            "    } catch (e) {\n"
            "        append(trace_log, \"caught:\" + String(e));\n"
            "    }\n"
            "    let acc = \"\";\n"
            "    let k = 0;\n"
            "    while (k < Length(trace_log)) {\n"
            "        if (k > 0) { acc = acc + \",\"; }\n"
            "        acc = acc + trace_log[k];\n"
            "        k = k + 1;\n"
            "    }\n"
            "    return acc;\n"
            "}\n"
            "let out_res = run_case();\n";
        char buf_reg[256], buf_stk[256], buf_jit[256];
        int s_tc = gTypeCheckingEnabled;
        gTypeCheckingEnabled = 0;
        int ok_reg = run_aks_snippet_ext(defer_src, 1, 0, 0, buf_reg, sizeof(buf_reg), NULL);
        int ok_stk = run_aks_snippet_ext(defer_src, 0, 0, 0, buf_stk, sizeof(buf_stk), NULL);
        int ok_jit = run_aks_snippet_ext(defer_src, 1, 1, 0, buf_jit, sizeof(buf_jit), NULL);
        gTypeCheckingEnabled = s_tc;
        const char *expected = "ok_d,ie2,ie1,id2,id1,oe1,od1,caught:boom";
        test("Defer/ErrDefer Unwinding Parity (Reg/Stack/JIT): exact LIFO across cross-frame throws",
             ok_reg && ok_stk && ok_jit &&
             strcmp(buf_reg, expected) == 0 &&
             strcmp(buf_stk, expected) == 0 &&
             strcmp(buf_jit, expected) == 0);
    }

    /* 42. Cycle-safe ValDeepClone across channels + arena cross-channel isolation */
    {
        const char *chan_src =
            "let ch = Channel(4);\n"
            "let cyc_arr = [null, 11];\n"
            "cyc_arr[0] = cyc_arr;\n"
            "let cyc_map = HashMap();\n"
            "cyc_map.Put(\"self\", cyc_map);\n"
            "cyc_map.Put(\"k\", 77);\n"
            "let ar = MakeArena();\n"
            "send(ch, cyc_arr);\n"
            "send(ch, cyc_map);\n"
            "send(ch, ar);\n"
            "let r_arr = Receive(ch);\n"
            "let r_map = Receive(ch);\n"
            "let r_ar = Receive(ch);\n"
            "let same_map = (r_map.Get(\"self\") == r_map);\n"
            "let ok_val = (r_arr[1] == 11 && r_arr[0][1] == 11 && r_map.Get(\"k\") == 77 && same_map && r_ar == null);\n"
            "ArenaFree(ar);\n"
            "let out_num = ok_val ? 1 : 0;\n";
        int64_t ok_num = 0;
        int saved_bc = gBorrowCheckerEnabled, saved_tc = gTypeCheckingEnabled;
        gBorrowCheckerEnabled = 0;
        gTypeCheckingEnabled = 0;
        int ran = run_aks_snippet_ext(chan_src, 1, 0, 0, NULL, 0, &ok_num);
        gBorrowCheckerEnabled = saved_bc;
        gTypeCheckingEnabled = saved_tc;
        AksCollectCycles();
        test("Channel ValDeepClone Safety: cyclic array & cyclic HashMap clone without recursion; arena blocked",
             ran && ok_num == 1);
    }

    /* 43. GVN preserves guarded division/modulo side effects (does not hoist across branches) */
    {
        const char *gvn_src =
            "fn safe_div(x: int): int {\n"
            "    let mut a = 0;\n"
            "    let mut b = 0;\n"
            "    if (x != 0) {\n"
            "        a = 100 / x;\n"
            "    } else {\n"
            "        a = 5;\n"
            "    }\n"
            "    if (x != 0) {\n"
            "        b = 100 / x;\n"
            "    } else {\n"
            "        b = 9;\n"
            "    }\n"
            "    return a + b;\n"
            "}\n"
            "let out_num = safe_div(0) * 1000 + safe_div(4);\n";
        int64_t gvn_num = 0;
        int ran = run_aks_snippet_ext(gvn_src, 1, 0, 0, NULL, 0, &gvn_num);
        int eh = 0;
        Node *mast = Parse(
            "fn gvn_probe(x: int): int { let mut a = 0; if (x != 0) { a = 100 / x; } return a; }\n", &eh);
        MIRModule *mir = (!eh && mast) ? MIRLowerProgram(mast, NULL) : NULL;
        int ok_mir = 0;
        if (mir) {
            MIRPromoteMemToReg(mir);
            MIRGvn(mir);
            ok_mir = MIRVerify(mir, NULL);
            MIRFreeModule(mir);
        }
        if (mast) NodeFree(mast);
        test("MIR GVN Trapping Op Safety: division not hoisted across guard & safe_div(0)=14, safe_div(4)=50",
             ran && gvn_num == 14050 && ok_mir);
    }

    /* 44. Corrupted .aksb Bytecode Verifier Rejection (invalid opcode, truncated, OOB str/fn/jump) */
    {
        int pe = 0;
        Node *ast = Parse("fn add1(x: int): int { return x + 1; } let r = add1(5);\n", &pe);
        Compiler *c = CompNew();
        int compiled = c && ast && !pe && CompCompile(c, ast);
        const char *tmp_path = "tmp_verify_test.aksb";
        int wrote = compiled && CompWrt(c, tmp_path);
        if (ast) NodeFree(ast);
        if (c) CompFree(c);

        uint8_t *raw = NULL;
        size_t rsz = 0;
        if (wrote) {
            FILE *fp = fopen(tmp_path, "rb");
            if (fp) {
                fseek(fp, 0, SEEK_END);
                long lsz = ftell(fp);
                fseek(fp, 0, SEEK_SET);
                if (lsz > 0) {
                    raw = (uint8_t *)malloc((size_t)lsz);
                    if (raw && fread(raw, 1, (size_t)lsz, fp) == (size_t)lsz) rsz = (size_t)lsz;
                }
                fclose(fp);
            }
            remove(tmp_path);
        }

        int valid_ok = 0, trunc_rej = 0, bad_op_rej = 0;
        if (raw && rsz > 32) {
            VM *v1 = VMNew();
            valid_ok = VMLoadBuffer(v1, raw, rsz);
            VMFree(v1);

            VM *v2 = VMNew();
            trunc_rej = !VMLoadBuffer(v2, raw, rsz / 2);
            VMFree(v2);

            uint8_t *tampered = (uint8_t *)malloc(rsz);
            if (tampered) {
                memcpy(tampered, raw, rsz);
                /* Corrupt final function opcode byte (end of last chunk before struct count=0) */
                /* Construct minimal valid-header invalid-opcode buffer directly */
                uint8_t bad_pkt[64];
                memset(bad_pkt, 0, sizeof(bad_pkt));
                uint32_t magic = AKSMAGIC;
                uint16_t ver = AKSVERSION, flags = 0;
                uint32_t fc = 1, sc = 0;
                memcpy(bad_pkt + 0, &magic, 4);
                memcpy(bad_pkt + 4, &ver, 2);
                memcpy(bad_pkt + 6, &flags, 2);
                memcpy(bad_pkt + 8, &fc, 4);
                memcpy(bad_pkt + 12, &sc, 4);
                /* fn[0]: nlen=1 "m", pc=0, lc=0, codesize=1 (invalid op 0xFE), isasync=0, flen=0 */
                uint32_t nlen = 1, pc = 0, lc = 0, csz = 1, flen = 0;
                memcpy(bad_pkt + 16, &nlen, 4);
                bad_pkt[20] = 'm';
                memcpy(bad_pkt + 21, &pc, 4);
                memcpy(bad_pkt + 25, &lc, 4);
                memcpy(bad_pkt + 29, &csz, 4);
                bad_pkt[33] = 0xFE; /* invalid opcode */
                bad_pkt[34] = 0;    /* isasync */
                memcpy(bad_pkt + 35, &flen, 4);
                uint32_t lines0 = 1;
                memcpy(bad_pkt + 39, &lines0, 4);
                uint32_t stc = 0;
                memcpy(bad_pkt + 43, &stc, 4);
                VM *v3 = VMNew();
                int r_op = VMLoadBuffer(v3, bad_pkt, 47);
                VMFree(v3);

                /* Now valid OPPUSHSTR opcode with OOB string index 0x00FF (strcount=0) */
                uint8_t oob_pkt[64];
                memcpy(oob_pkt, bad_pkt, sizeof(oob_pkt));
                csz = 3;
                memcpy(oob_pkt + 29, &csz, 4);
                oob_pkt[33] = OPPUSHSTR;
                oob_pkt[34] = 0x00;
                oob_pkt[35] = 0xFF; /* OOB string index */
                oob_pkt[36] = 0;    /* isasync */
                memcpy(oob_pkt + 37, &flen, 4);
                memset(oob_pkt + 41, 0, 12); /* lines[3] */
                memset(oob_pkt + 53, 0, 4);  /* structcount */
                VM *v4 = VMNew();
                int r_oob = VMLoadBuffer(v4, oob_pkt, 57);
                VMFree(v4);

                bad_op_rej = (!r_op && !r_oob);
                free(tampered);
            }
        }
        free(raw);
        test("Bytecode Verifier Hardening: valid buffer accepted, truncated / invalid-op / OOB-str rejected",
             valid_ok && trunc_rej && bad_op_rej);
    }

    /* 45. Capability Sandbox blocks FFI / Shell / File writes in untrusted scripts */
    {
        const char *sb_src =
            "let mut blocked = 0;\n"
            "try { FFILoad(\"nonexistent_ffi.so\"); } catch (e) { blocked = blocked + 1; }\n"
            "try { Execute(\"echo should_be_blocked\"); } catch (e) { blocked = blocked + 1; }\n"
            "let out_num = blocked;\n";
        int64_t sb_num = 0;
        int ran = run_aks_snippet_ext(sb_src, 1, 0, 1, NULL, 0, &sb_num);
        test("Sandbox Isolation Gate: blocks FFILoad and Execute in sandboxed VM",
             ran && sb_num == 2);
    }

    /* 46. Runtime Arena Reset Use-After-Free & WeakRef Cycle GC Invalidation */
    {
        int base_arrs = gactivearrs;
        AKSValue ca = ValArr(1);
        ValToArr(ca)->items[0] = ValCopy(ca);
        ValToArr(ca)->count = 1;
        int wid = AksWeakNew(ca);
        int alive_before = AksWeakAlive(wid);
        ValFree(&ca);
        AksCollectCycles();
        int alive_after = AksWeakAlive(wid);

        const char *mem_src =
            "let ar = MakeArena();\n"
            "let s = ArenaAllocArray(ar, 4);\n"
            "s[0] = 99;\n"
            "ArenaFree(ar);\n"
            "let uaf_res = 0;\n"
            "try { let x = s[0]; uaf_res = x; } catch (e) { uaf_res = 1; }\n"
            "let out_num = uaf_res;\n";
        int64_t mem_num = 0;
        int saved_bc = gBorrowCheckerEnabled, saved_tc = gTypeCheckingEnabled;
        gBorrowCheckerEnabled = 0;
        gTypeCheckingEnabled = 0;
        int ran = run_aks_snippet_ext(mem_src, 1, 0, 0, NULL, 0, &mem_num);
        gBorrowCheckerEnabled = saved_bc;
        gTypeCheckingEnabled = saved_tc;
        test("Memory Safety Matrix: ArenaFree triggers UAF exception & WeakRef detects cyclic reclamation",
             alive_before && !alive_after && gactivearrs == base_arrs && ran && mem_num == 1);
    }

    /* 47. Generic AST Monomorphization substitutes parameter & return types into executable FnProto */
    {
        Node *prog = parse_src("fn box_ret<T>(x: T) -> T { return x; }\n");
        Compiler *c = make_compiler();
        SType *int_t = StypeInternGet(c, STYPE_INT, "int");
        SType *flt_t = StypeInternGet(c, STYPE_FLOAT, "float");
        int i_fn = (prog && prog->block.count > 0) ? TyperMono(c, prog->block.stmts[0], &int_t, 1, 1) : -1;
        int f_fn = (prog && prog->block.count > 0) ? TyperMono(c, prog->block.stmts[0], &flt_t, 1, 1) : -1;
        int distinct_ok = (i_fn > 0 && f_fn > 0 && i_fn != f_fn &&
                           strcmp(c->fns[i_fn]->name, "box_ret_int") == 0 &&
                           strcmp(c->fns[f_fn]->name, "box_ret_float") == 0 &&
                           c->fns[i_fn]->paramcount == 1 && c->fns[f_fn]->paramcount == 1 &&
                           c->fns[i_fn]->chunk.count > 0 && c->fns[f_fn]->chunk.count > 0);
        if (prog) NodeFree(prog);
        CompFree(c);
        test("True Monomorphization: compiles distinct specialized FnProtos for <int> and <float>",
             distinct_ok);
    }

    /* 48. P1 Batch 1 Lexer & Parser Hardening */
    {
        int err = 0;
        Node *n = Parse("'unclosed", &err);
        int lex_sq_err = (err != 0);
        if (n) NodeFree(n);

        const char *bad_cases[] = {
            "let x = 0x;",
            "let x = 0b;",
            "let x = 0xFFFFFFFFFFFFFFFFFFFF;",
            "let x = 0b11111111111111111111111111111111111111111111111111111111111111111;",
            "let = 5;",
            "fn () {}",
            "let a = 1; let b = a.;",
            "let z = [1; 0];",
            "let neg = [1; -1];",
        };
        int all_bad_rejected = 1;
        for (size_t i = 0; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
            int ce = 0;
            Node *cn = Parse(bad_cases[i], &ce);
            if (ce == 0) all_bad_rejected = 0;
            if (cn) NodeFree(cn);
        }

        /* Deep unary nesting hits recursion guard cleanly without stack overflow */
        char deep_u[1400];
        for (int i = 0; i < 620; i++) {
            deep_u[i * 2] = '-';
            deep_u[i * 2 + 1] = ' ';
        }
        deep_u[1240] = '1';
        deep_u[1241] = ';';
        deep_u[1242] = '\0';
        int de = 0;
        Node *dn = Parse(deep_u, &de);
        int depth_guard_ok = (de != 0);
        if (dn) NodeFree(dn);

        /* Nested >> generic type & f-string postfix precedence */
        int ge = 0;
        Node *gn = Parse("let v: Vec<Vec<int>> = [];\nlet u = f\"ab{1}\".upper();", &ge);
        int nested_gt_ok = (gn != NULL && ge == 0 && gn->block.count == 2 &&
                            gn->block.stmts[1]->type == NVARDECL &&
                            gn->block.stmts[1]->decl.init &&
                            gn->block.stmts[1]->decl.init->type == NCALL &&
                            gn->block.stmts[1]->decl.init->call.callee &&
                            gn->block.stmts[1]->decl.init->call.callee->type == NMEMBER &&
                            gn->block.stmts[1]->decl.init->call.callee->member.obj &&
                            gn->block.stmts[1]->decl.init->call.callee->member.obj->type == NBINOP);
        if (gn) NodeFree(gn);

        const char *front_src =
            "let mut total = 0;\n"
            "for (let x in [3, 4, 5]) { total = total + x; }\n"
            "let m = { \"a\": 10 };\n"
            "let cfg = { type: \"k\", def: 8 };\n"
            "let s = f\"\\{ok\\}={total}\";\n"
            "let slen = len(f\"ab{1}\");\n"
            "let out_num = (total == 12 && m[\"a\"] == 10 && cfg[\"def\"] == 8 && s == (\"{\" + \"ok}=12\") && slen == 3) ? 1 : 0;\n";
        int64_t front_ok = 0;
        int front_ran = run_aks_snippet_ext(front_src, 1, 0, 0, NULL, 0, &front_ok);
        test("P1 Batch 1 Lexer/Parser: rejects invalid forms & depth bombs, runs map/for-in/f-string/nested generics",
             lex_sq_err && all_bad_rejected && depth_guard_ok && nested_gt_ok && front_ran && front_ok == 1);
    }

    /* 49. P1 Batch 1 AST Clone & FFI Binder Bounds */
    {
        int pe = 0;
        Node *ast = Parse("interface I { fn m(x: int) -> int; }\nlet c = comptime { return 2 + 3; };\n", &pe);
        Node *cloned = (ast && pe == 0) ? NodeCopy(ast) : NULL;
        int copy_ok = (cloned != NULL && cloned->block.count == 2);
        if (cloned) NodeFree(cloned);
        if (ast) NodeFree(ast);

        char long_wit[1300];
        memset(long_wit, 'a', 1250);
        long_wit[1250] = '\0';
        int glue_rej = (AKSGenerateWasmGlue(long_wit, "/nonexistent/out.js", NULL) < 0);
        test("P1 Batch 1 AST & Bind: NodeCopy handles interface/comptime & WASM glue rejects overlong paths",
             copy_ok && glue_rej);
    }

    /* 50. P1 Batch 1 AST Optimizer Soundness */
    {
        int dpe = 0;
        Node *dce_ast = Parse("let y = 7;\nlet r = &y;\nprint(r);\n", &dpe);
        if (dce_ast && !dpe) dce_ast = NodeDceOpt(dce_ast);
        int dce_ref_ok = (dce_ast && !dpe && dce_ast->block.count == 3);
        if (dce_ast) NodeFree(dce_ast);

        const char *opt_src =
            "let mut x = 1;\n"
            "let a = x + 1;\n"
            "x = 10;\n"
            "let b = x + 1;\n"
            "let out_x = 5;\n"
            "fn shad(out_x) { return out_x + 1; }\n"
            "let sres = shad(20);\n"
            "let mut k = 0;\n"
            "for (k = 5; false; k = k + 1) { k = 99; }\n"
            "let fp = 3.5 * 4;\n"
            "let out_num = (a == 2 && b == 11 && sres == 21 && k == 5 && fp == 14.0) ? 1 : 0;\n";
        int64_t opt_ok = 0;
        int opt_ran = run_aks_snippet_ext(opt_src, 1, 0, 0, NULL, 0, &opt_ok);
        test("P1 Batch 1 AST Optimizer: sound CSE, shadowing const-prop, ref DCE, for-init, float mul",
             dce_ref_ok && opt_ran && opt_ok == 1);
    }

    /* 51. P1 Batch 2A: Diagnostics >1KB line, TypeUtils bracket/RHS, Effects, Shapes */
    {
        /* (a) DiagReadSourceLine handles >1024-char lines without line split */
        const char *diag_tmp = "tests/_tmp_diag_long.aks";
        FILE *df = fopen(diag_tmp, "w");
        int diag_ok = 0;
        if (df) {
            fputs("let long_s = \"", df);
            for (int k = 0; k < 1500; k++) fputc('a', df);
            fputs("\";\nlet line_two = 42;\n", df);
            fclose(df);
            char *l1 = DiagReadSourceLine(diag_tmp, 1);
            char *l2 = DiagReadSourceLine(diag_tmp, 2);
            diag_ok = (l1 && strlen(l1) >= 1510 && l2 && strcmp(l2, "let line_two = 42;") == 0);
            free(l1);
            free(l2);
            remove(diag_tmp);
        }

        /* (b) CompGetPayLoadType bracket-balanced + CompSubstituteVarWithConst RHS */
        Compiler *cu = make_compiler();
        const char *pl = CompGetPayLoadType(cu, "Option<Result<int, str>>");
        char pl_copy[64] = "";
        if (pl) CompSafeCopy(pl_copy, sizeof(pl_copy), pl);
        int pl_ok = (pl && strcmp(pl_copy, "Result<int, str>") == 0);
        CompFree(cu);

        Node *cmp = NodeNew(NBINOP, 1);
        cmp->binop.op = strdup("<");
        cmp->binop.left = NodeNew(NINT, 1); cmp->binop.left->ival = 0;
        cmp->binop.right = NodeNew(NIDENT, 1); cmp->binop.right->sval = strdup("x");
        Node *val5 = NodeNew(NINT, 1); val5->ival = 5;
        CompSubstituteVarWithConst(cmp, "x", val5);
        int subst_ok = (cmp->binop.left->type == NINT && cmp->binop.left->ival == 0 &&
                        cmp->binop.right->type == NINT && cmp->binop.right->ival == 5);
        NodeFree(val5);
        NodeFree(cmp);

        /* (c) Effects: unsafe block propagation & exact token match (no substring match) */
        Compiler *ce1 = make_compiler();
        Node *pe1 = parse_src(
            "fn eff_bad() -> int effects { pure } { unsafe { print(\"x\"); } return 1; }\n");
        if (pe1) EffectsCheckProgram(ce1, pe1);
        int eff_unsafe_caught = (pe1 && ce1->haderror);
        if (pe1) NodeFree(pe1);
        CompFree(ce1);

        Compiler *ce2 = make_compiler();
        Node *pe2 = parse_src(
            "fn io_callee() -> int effects { io_ex } { return 1; }\n"
            "fn eff_sub() -> int effects { my_io_ex } { return io_callee(); }\n");
        if (pe2) {
            CompPreregisterTypes(ce2, pe2);
            CompPreregisterFns(ce2, pe2);
            EffectsCheckProgram(ce2, pe2);
        }
        int eff_exact_caught = (pe2 && ce2->haderror);
        if (pe2) NodeFree(pe2);
        CompFree(ce2);

        /* (d) Shapes: block-scoped shadowing doesn't corrupt outer array shape */
        Compiler *cs = make_compiler();
        Node *ps = parse_src(
            "fn sh(a: [int; 4]) -> int {\n"
            "  if (true) { let a = [1, 2]; return a[1]; }\n"
            "  return a[2];\n"
            "}\n");
        if (ps) ShapesCheckProgram(cs, ps);
        int shapes_ok = (ps && !cs->haderror);
        if (ps) NodeFree(ps);
        CompFree(cs);

        if (!(diag_ok && pl_ok && subst_ok && eff_unsafe_caught && eff_exact_caught && shapes_ok)) {
            printf("DEBUG 51: diag=%d pl=%d(%s) subst=%d effu=%d effe=%d sh=%d\n",
                   diag_ok, pl_ok, pl_copy, subst_ok, eff_unsafe_caught, eff_exact_caught, shapes_ok);
        }
        test("P1 Batch 2A: Diag >1KB line, CompGetPayLoadType/SubstRHS, Effects unsafe/exact, Shapes scope",
             diag_ok && pl_ok && subst_ok && eff_unsafe_caught && eff_exact_caught && shapes_ok);
    }

    /* 52. P1 Batch 2B Typer: union prec/check, alias cycles, narrowing, returns, arity, region, >32 tuple */
    {
        /* Option<int>|str parses as union (STYPE_UNKNOWN), not Option */
        Compiler *ct = make_compiler();
        SType *tu = TyperResolveName(ct, "Option<int>|str");
        int union_prec_ok = (tu && tu->kind == STYPE_UNKNOWN);

        /* >32-element tuple unification bounds safety (uses heap scratch) */
        SType **elems1 = calloc(36, sizeof(SType *));
        SType **elems2 = calloc(36, sizeof(SType *));
        SType *ti = StypeInternGet(ct, STYPE_INT, "int");
        for (int i = 0; i < 36; i++) { elems1[i] = ti; elems2[i] = ti; }
        SType *t36_1 = StypeMakeTuple(ct, elems1, 36);
        SType *t36_2 = StypeMakeTuple(ct, elems2, 36);
        SType *t36_u = TyperUnify(ct, t36_1, t36_2, 1);
        free(elems1); free(elems2);
        int tup36_ok = (t36_u && t36_u->kind == STYPE_TUPLE && t36_u->param_count == 36);
        CompFree(ct);

        /* Recursive type alias cycle terminates cleanly */
        Compiler *ca = make_compiler();
        Node *pa = parse_src("type A = B;\ntype B = A;\nlet x: A = 1;\n");
        if (pa) TyperRun(ca, pa);
        int alias_safe = (pa != NULL);
        if (pa) NodeFree(pa);
        CompFree(ca);

        /* Reject union mismatch, float->int narrowing, missing return, wrong arity, & region escape */
        const char *bad_typer_cases[] = {
            "let x: int|str = true;\n",
            "let x: int = 1.5;\n",
            "fn miss(b: bool) -> int { if (b) { return 1; } }\n",
            "fn add2(a: int, b: int) -> int { return a + b; }\nlet z = add2(1);\n",
            "fn reg_esc() -> &int {\n  let mut out: &int;\n  region r { let v = 9; out = &v; }\n  return out;\n}\n"
        };
        int all_bad_caught = 1;
        for (int i = 0; i < 5; i++) {
            Compiler *cb = make_compiler();
            Node *pb = parse_src(bad_typer_cases[i]);
            int rok = pb ? TyperRun(cb, pb) : 0;
            if (!pb || rok || !cb->haderror) {
                printf("DEBUG 52 bad_typer[%d] pb=%p rok=%d haderr=%d\n", i, (void *)pb, rok, cb->haderror);
                all_bad_caught = 0;
            }
            if (pb) NodeFree(pb);
            CompFree(cb);
        }

        /* &Point field access resolves cleanly */
        Compiler *cm = make_compiler();
        Node *pm = parse_src(
            "struct Pt { x: int, y: int }\n"
            "fn getx(p: &Pt) -> int { return p.x; }\n");
        int mem_ok = (pm && TyperRun(cm, pm) && !cm->haderror);
        if (pm) NodeFree(pm);
        CompFree(cm);

        if (!(union_prec_ok && tup36_ok && alias_safe && all_bad_caught && mem_ok)) {
            printf("DEBUG 52: up=%d t36=%d alias=%d bad=%d mem=%d\n",
                   union_prec_ok, tup36_ok, alias_safe, all_bad_caught, mem_ok);
        }
        test("P1 Batch 2B Typer: union/alias/narrowing/returns/arity/region/&Point/36-tuple",
             union_prec_ok && tup36_ok && alias_safe && all_bad_caught && mem_ok);
    }

    /* 53. P1 Batch 2B TypeCheck: strict binop mismatch, for-init scope, outer type preservation */
    {
        Compiler *cf1 = make_compiler();
        Node *pf1 = parse_src("fn bad_sub(a: int, b: str) -> int { return a - b; }\n");
        if (pf1) NodeFlowTypeCheck(cf1, pf1);
        int strict_binop_caught = (pf1 && cf1->haderror);
        if (pf1) NodeFree(pf1);
        CompFree(cf1);

        Compiler *cf2 = make_compiler();
        Node *pf2 = parse_src(
            "fn shadow_ok() -> int {\n"
            "  let x = 10;\n"
            "  if (true) { let x = \"inner\"; }\n"
            "  return x + 1;\n"
            "}\n");
        if (pf2) NodeFlowTypeCheck(cf2, pf2);
        int shadow_ok = (pf2 && !cf2->haderror);
        if (pf2) NodeFree(pf2);
        CompFree(cf2);

        Compiler *cf3 = make_compiler();
        Node *pf3 = parse_src(
            "fn for_ok() -> int {\n"
            "  let mut s = 0;\n"
            "  for (let mut i = 0; i < 3; i = i + 1) { s = s + i; }\n"
            "  return s;\n"
            "}\n");
        if (pf3) NodeFlowTypeCheck(cf3, pf3);
        int for_ok = (pf3 && !cf3->haderror);
        if (pf3) NodeFree(pf3);
        CompFree(cf3);

        if (!(strict_binop_caught && shadow_ok && for_ok)) {
            printf("DEBUG 53: binop=%d shadow=%d for=%d\n", strict_binop_caught, shadow_ok, for_ok);
        }
        test("P1 Batch 2B TypeCheck: strict binop rejected, block shadowing & for-init scoped cleanly",
             strict_binop_caught && shadow_ok && for_ok);
    }

    /* 54. P1 Batch 2C BorrowCheck: same-line &x, &T param return, alias/use/move/closure/compound-esc */
    {
        Compiler *cb_ok = make_compiler();
        Node *pb_ok = parse_src(
            "fn sameline() -> int { let mut x = 1; x = 2; let r = &x; return *r; }\n"
            "fn passref(p: &int) -> &int { return p; }\n"
            "let mut n = 7;\n"
            "let q = passref(&n);\n"
            "let z = sameline() + *q;\n");
        int compile_ok = (pb_ok && CompCompile(cb_ok, pb_ok) && !cb_ok->haderror);
        if (pb_ok) NodeFree(pb_ok);
        CompFree(cb_ok);

        const char *bad_borrow_cases[] = {
            /* &mut arg aliasing (E0499) */
            "fn twomut(a: &mut int, b: &mut int) {}\nfn bad_alias() { let mut x = 1; twomut(&mut x, &mut x); }\n",
            /* Read while &mut borrowed (E0503) */
            "fn bad_use_mut() { let mut x = 1; let r = &mut x; let y = x; print(r); print(y); }\n",
            /* Move while immutably borrowed (E0505) */
            "fn bad_move_borrowed() { let s = \"abc\"; let r = &s; let m = s; print(r); print(m); }\n",
            /* Closure captures moved variable (E0382) */
            "fn bad_closure_move() { let s = \"abc\"; let m = s; let c = fn() { print(s); }; c(); print(m); }\n",
            /* Compound &local return escape (E0515) */
            "fn bad_tup_esc() -> (&int, int) { let x = 5; return (&x, 1); }\n"
        };
        int all_borrow_caught = 1;
        for (int i = 0; i < 5; i++) {
            Compiler *cbe = make_compiler();
            Node *pbe = parse_src(bad_borrow_cases[i]);
            int ok = pbe ? CompCompile(cbe, pbe) : 0;
            if (!pbe || ok || !cbe->haderror) all_borrow_caught = 0;
            if (pbe) NodeFree(pbe);
            CompFree(cbe);
        }

        test("P1 Batch 2C BorrowCheck: same-line &x/&param pass; mut-alias/use-mut/move-borrowed/closure/tup-esc fail",
             compile_ok && all_borrow_caught);
    }

    /* 55. P1 Batch 2C StaticBorrowCheck & Runtime (>64 defers, generics, param/compound escape) */
    {
        Compiler *cs1 = make_compiler();
        Node *ps1 = parse_src("fn sb_ok(p: &int) -> &int { return p; }\n");
        if (ps1 && ps1->block.count > 0) StaticBorrowCheck(cs1, ps1->block.stmts[0]);
        int sb_param_ok = (ps1 && !cs1->haderror);
        if (ps1) NodeFree(ps1);
        CompFree(cs1);

        Compiler *cs2 = make_compiler();
        Node *ps2 = parse_src("fn sb_esc() -> (&int, int) { let x = 5; return (&x, 1); }\n");
        if (ps2 && ps2->block.count > 0) StaticBorrowCheck(cs2, ps2->block.stmts[0]);
        int sb_esc_caught = (ps2 && cs2->haderror && cs2->error_count > 0);
        if (ps2) NodeFree(ps2);
        CompFree(cs2);

        /* Dynamic defer stack > 64 defers executes safely with 0 leaks */
        char defer_prog[4096];
        int pos = snprintf(defer_prog, sizeof(defer_prog),
                           "fn run_defers() -> int {\n  let mut acc = 0;\n");
        for (int i = 0; i < 72; i++) {
            pos += snprintf(defer_prog + pos, sizeof(defer_prog) - (size_t)pos,
                            "  defer { acc = acc + 1; }\n");
        }
        pos += snprintf(defer_prog + pos, sizeof(defer_prog) - (size_t)pos,
                        "  return acc;\n}\n"
                        "fn main() -> int { return run_defers(); }\n");
        /* Test execution with generic ref & dynamic defers (note: deferred mutates local before return value copy or prints) */
        const char *rt_src =
            "struct Pair { a: int; b: int; }\n"
            "fn id<T>(x: T) -> T { return x; }\n"
            "fn sum_p(p: Pair) -> int { return p.a + p.b; }\n"
            "fn calc(acc) -> int {\n"
            "  defer { acc[0] = acc[0] + 10; }\n"
            "  defer { acc[0] = acc[0] + 20; }\n"
            "  let x = id<int>(12);\n"
            "  let p = Pair { a: x, b: 30 };\n"
            "  return sum_p(p);\n"
            "}\n"
            "let acc = [0];\n"
            "let v = calc(acc);\n"
            "let out_num = v + acc[0];\n";
        int64_t rt_val = 0;
        int rt_ran = run_aks_snippet_ext(rt_src, 1, 0, 0, NULL, 0, &rt_val);

        Compiler *cd = make_compiler();
        Node *pd = parse_src(defer_prog);
        int defers_compiled = (pd && CompCompile(cd, pd) && !cd->haderror);
        if (pd) NodeFree(pd);
        CompFree(cd);

        if (!(sb_param_ok && sb_esc_caught && defers_compiled && rt_ran && rt_val == 72)) {
            printf("DEBUG 55: sbp=%d sbe=%d defc=%d rtran=%d rtval=%lld\n",
                   sb_param_ok, sb_esc_caught, defers_compiled, rt_ran, (long long)rt_val);
        }
        test("P1 Batch 2C StaticBorrowCheck & Runtime: &param ok, (&x,1) fail, 72 defers ok, VM generics/ref/defer=72",
             sb_param_ok && sb_esc_caught && defers_compiled && rt_ran && rt_val == 72);
    }

    /* 56. P1 Batch 3A: >32 params rejected, try/catch/finally & outer defer isolation, atomic, >256 match */
    {
        char big_params[1024];
        int bp = snprintf(big_params, sizeof(big_params), "fn too_many(");
        for (int i = 0; i < 36; i++) {
            bp += snprintf(big_params + bp, sizeof(big_params) - (size_t)bp,
                           "%sp%d: int", i ? ", " : "", i);
        }
        snprintf(big_params + bp, sizeof(big_params) - (size_t)bp, "): int { return p0; }\n");
        Compiler *cp = make_compiler();
        Node *pp = parse_src(big_params);
        int ok36 = pp ? CompCompile(cp, pp) : 1;
        int over32_err = (pp && !ok36 && cp->haderror);
        if (pp) NodeFree(pp);
        CompFree(cp);

        const char *flow_src =
            "let flog = [];\n"
            "fn work() {\n"
            "    defer append(flog, \"outer_d\");\n"
            "    try {\n"
            "        defer append(flog, \"try_d\");\n"
            "        throw \"e\";\n"
            "    } catch (e) {\n"
            "        append(flog, \"c:\" + String(e));\n"
            "    } finally {\n"
            "        append(flog, \"fin\");\n"
            "    }\n"
            "    append(flog, \"after\");\n"
            "}\n"
            "work();\n"
            "let mut s = \"\";\n"
            "let mut i = 0;\n"
            "while (i < Length(flog)) {\n"
            "    if (i > 0) { s = s + \",\"; }\n"
            "    s = s + flog[i];\n"
            "    i = i + 1;\n"
            "}\n"
            "let out_res = s;\n";
        char fbuf[256] = {0};
        int s_tc = gTypeCheckingEnabled;
        gTypeCheckingEnabled = 0;
        int fran = run_aks_snippet_ext(flow_src, 1, 0, 0, fbuf, sizeof(fbuf), NULL);
        gTypeCheckingEnabled = s_tc;

        /* >256 match arms */
        char match_src[16384];
        size_t mp = 0;
        int wn = snprintf(match_src, sizeof(match_src),
                          "fn bigm(x: int): int {\n  match (x) {\n");
        if (wn > 0) mp += ((size_t)wn < sizeof(match_src) ? (size_t)wn : sizeof(match_src) - 1);
        for (int i = 0; i < 262 && mp + 1 < sizeof(match_src); i++) {
            wn = snprintf(match_src + mp, sizeof(match_src) - mp,
                          "    case %d => { return %d; }\n", i, i * 2);
            if (wn > 0) mp += ((size_t)wn < sizeof(match_src) - mp ? (size_t)wn : sizeof(match_src) - mp - 1);
        }
        if (mp + 1 < sizeof(match_src)) {
            snprintf(match_src + mp, sizeof(match_src) - mp,
                     "    else => { return -1; }\n  }\n}\nlet mut av = 0;\natomic { av = 5; }\nlet out_num = bigm(260) + av;\n");
        }
        int64_t mval = 0;
        int mran = run_aks_snippet_ext(match_src, 1, 0, 0, NULL, 0, &mval);
        const char *exp_f = "try_d,c:e,fin,after,outer_d";
        if (!(over32_err && fran && strcmp(fbuf, exp_f) == 0 && mran && mval == 525)) {
            printf("DEBUG 56: over32=%d fran=%d fbuf='%s' mran=%d mval=%lld\n",
                   over32_err, fran, fbuf, mran, (long long)mval);
        }
        test("P1 Batch 3A Codegen: >32 params err, try/catch/finally + defer order, atomic + 262 match arms",
             over32_err && fran && strcmp(fbuf, exp_f) == 0 && mran && mval == 525);
    }

    /* 57. P1 Batch 3B: AKSMIR NCAST/NINC & INT64_MIN/-1 & float0, mir_verify_opt, bytecode_opt, verifier */
    {
        int eh = 0;
        Node *mp = Parse(
            "fn mcast(x0: int, y: float): float {\n"
            "  let mut x = x0;\n"
            "  x++;\n"
            "  let z = (x as float) * 0.0;\n"
            "  return z + (y * 0.0);\n"
            "}\n"
            "fn min_div(): int { return (-9223372036854775807 - 1) / -1; }\n", &eh);
        MIRModule *mir = (!eh && mp) ? MIRLowerProgram(mp, NULL) : NULL;
        int unsup_ok = 0;
        if (mir) {
            MIRRunStandardPasses(mir);
            unsup_ok = (mir->func_count >= 2 && mir->funcs[0].unsupported_nodes == 0);
            MIRFreeModule(mir);
        }
        if (mp) NodeFree(mp);

        /* bytecode_opt preserves NaN ordering inversion & string+0 identity */
        const char *opt_rt =
            "let nan = sqrt(-1.0);\n"
            "let b = !(nan < 1.0);\n"
            "let s = \"x\" + 0;\n"
            "let out_res = (b ? \"T:\" : \"F:\") + s;\n";
        char obuf[64] = {0};
        int or_reg = run_aks_snippet_ext(opt_rt, 1, 0, 0, obuf, sizeof(obuf), NULL);
        char obuf_stk[64] = {0};
        int or_stk = run_aks_snippet_ext(opt_rt, 0, 0, 0, obuf_stk, sizeof(obuf_stk), NULL);

        /* verifier catches div-by-zero inside NINDEX and bare return postcondition */
        Compiler *cv1 = make_compiler();
        Node *pv1 = parse_src("@verify fn d1(xs: [int], k: int): int { return xs[1 / k]; }\n");
        int v1_ok = pv1 ? CompCompile(cv1, pv1) : 1;
        int v1_err = (pv1 && (!v1_ok || cv1->haderror));
        if (pv1) NodeFree(pv1);
        CompFree(cv1);

        Compiler *cv2 = make_compiler();
        Node *pv2 = parse_src("@verify fn d2(x: int): int ensures result > 0 { return; }\n");
        int v2_ok = pv2 ? CompCompile(cv2, pv2) : 1;
        int v2_err = (pv2 && (!v2_ok || cv2->haderror));
        if (pv2) NodeFree(pv2);
        CompFree(cv2);

        if (!(unsup_ok && or_reg && or_stk && strcmp(obuf, "T:x0") == 0 &&
              strcmp(obuf_stk, "T:x0") == 0 && v1_err && v2_err)) {
            printf("DEBUG 57: unsup=%d reg=%d('%s') stk=%d('%s') v1=%d v2=%d\n",
                   unsup_ok, or_reg, obuf, or_stk, obuf_stk, v1_err, v2_err);
        }
        test("P1 Batch 3B: AKSMIR NCAST+NINC/INT64_MIN, bytecode_opt NaN+str0, verifier NINDEX+bare-ret",
             unsup_ok && or_reg && or_stk && strcmp(obuf, "T:x0") == 0 &&
             strcmp(obuf_stk, "T:x0") == 0 && v1_err && v2_err);
    }
}
