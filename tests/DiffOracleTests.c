// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Cross-backend differential execution oracle verifying bit-identical results
// across Stack VM, Register VM, Tracing/Method JIT, Precompiled .aksb,
// MIR verification, C99 AOT emission, and WebAssembly WAT emission.

#include "aksmir.h"
#include "ast.h"
#include "compiler.h"
#include "opcode.h"
#include "parser.h"
#include "prelude.h"
#include "value.h"
#include "vm.h"
#include "wasmcodegen.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *gProgramName = "aks_diff_oracle_tests";

static int ExtractGlobalInt(VM *vm, const char *name, int64_t *out_val) {
  if (!vm || !name || !out_val)
    return 0;
  for (int i = 0; i < vm->globalcount; i++) {
    if (vm->globals[i].name && strcmp(vm->globals[i].name, name) == 0 &&
        ValKind(vm->globals[i].val) == VALINT) {
      *out_val = ValToInt(vm->globals[i].val);
      return 1;
    }
  }
  return 0;
}

typedef enum {
  BACKEND_STACK_VM = 0,
  BACKEND_REG_VM = 1,
  BACKEND_JIT = 2,
  BACKEND_AKSB = 3
} DiffBackend;

static int RunWithBackend(const char *src, DiffBackend backend,
                          int64_t *out_val) {
  int had_err = 0, pre_err = 0;
  Node *pre_ast = Parse(AKSPRELUDE, &pre_err);
  Node *ast = Parse(src, &had_err);
  if (pre_err || had_err || !pre_ast || !ast) {
    if (pre_ast)
      NodeFree(pre_ast);
    if (ast)
      NodeFree(ast);
    return 0;
  }
  int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled,
      saved_br = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;
  Compiler *comp = CompNew();
  if (!comp || !CompCompile(comp, pre_ast)) {
    if (comp)
      CompFree(comp);
    NodeFree(pre_ast);
    NodeFree(ast);
    gImmutableByDefault = saved_imm;
    gTypeCheckingEnabled = saved_ty;
    gBorrowCheckerEnabled = saved_br;
    return 0;
  }
  if (comp->fns[0]->chunk.count > 0 &&
      comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
    comp->fns[0]->chunk.count--;
  }
  gImmutableByDefault = saved_imm;
  gTypeCheckingEnabled = saved_ty;
  gBorrowCheckerEnabled = saved_br;
  if (!CompCompile(comp, ast)) {
    CompFree(comp);
    NodeFree(pre_ast);
    NodeFree(ast);
    return 0;
  }

  int ok = 0;
  VM *vm = VMNew();
  if (vm) {
    vm->is_nested_subvm = 1;
    if (backend == BACKEND_STACK_VM) {
      vm->disable_reg_vm = 1;
      vm->jitmode = 0;
      ok = VMLoadMem(vm, comp) && (VMRun(vm) != 0);
    } else if (backend == BACKEND_REG_VM) {
      vm->disable_reg_vm = 0;
      vm->jitmode = 0;
      ok = VMLoadMem(vm, comp) && (VMRun(vm) != 0);
    } else if (backend == BACKEND_JIT) {
      vm->disable_reg_vm = 0;
      vm->jitmode = 1;
      vm->hot_loop_threshold = 4;
      vm->hot_func_threshold = 4;
      ok = VMLoadMem(vm, comp) && (VMRun(vm) != 0);
    } else if (backend == BACKEND_AKSB) {
      const char *bin_path = "diff_oracle_tmp.aksb";
      if (CompWrt(comp, bin_path)) {
        ok = VMLoad(vm, bin_path) && (VMRun(vm) != 0);
      }
      remove(bin_path);
    }
    if (ok) {
      ok = (!vm->maintask || !vm->maintask->haserror) &&
           ExtractGlobalInt(vm, "diff_out", out_val);
    }
    VMFree(vm);
  }

  CompFree(comp);
  NodeFree(pre_ast);
  NodeFree(ast);
  return ok;
}

static int VerifyStaticLowerings(const char *src) {
  int had_err = 0;
  Node *ast = Parse(src, &had_err);
  if (had_err || !ast) {
    if (ast)
      NodeFree(ast);
    return 0;
  }
  Compiler *comp = CompNew();
  int mir_ok = 0, aot_ok = 0, wat_ok = 0;
  if (comp && CompCompile(comp, ast)) {
    MIRModule *m = MIRLowerProgram(ast, NULL);
    if (m) {
      mir_ok = MIRVerify(m, NULL);
      MIRFreeModule(m);
    }
    const char *c_out = "diff_oracle_tmp.c";
    const char *wat_out = "diff_oracle_tmp.wat";
    aot_ok = CompAot(comp, c_out);
    wat_ok = EmitWasmModule(comp, ast, wat_out);
    remove(c_out);
    remove(wat_out);
  }
  if (comp)
    CompFree(comp);
  NodeFree(ast);
  return mir_ok && aot_ok && wat_ok;
}

typedef struct {
  const char *name;
  const char *src;
  int64_t expected;
} DiffCase;

int main(void) {
  printf("Running Cross-Backend Differential Execution Oracle...\n");

  static const DiffCase cases[] = {
      {"Fibonacci Recursion",
       "fn fib(n: int): int {\n"
       "    if (n <= 1) { return n; }\n"
       "    return fib(n - 1) + fib(n - 2);\n"
       "}\n"
       "fn run_case(): int {\n"
       "    let mut acc = 0;\n"
       "    let mut i = 0;\n"
       "    while (i < 10) { acc = acc + fib(i); i = i + 1; }\n"
       "    return acc;\n"
       "}\n"
       "let diff_out = run_case();\n",
       88},
      {"Hot Arithmetic + XOR Loop",
       "fn loop_kernel(n: int): int {\n"
       "    let mut acc = 0;\n"
       "    let mut i = 1;\n"
       "    while (i <= n) {\n"
       "        acc = (acc + i * 3) ^ (i & 15);\n"
       "        i = i + 1;\n"
       "    }\n"
       "    return acc;\n"
       "}\n"
       "let diff_out = loop_kernel(200);\n",
       59408},
      {"Branches, Ternary & Boolean Logic",
       "fn branch_kernel(n: int): int {\n"
       "    let mut s = 0;\n"
       "    for (i in 0..n) {\n"
       "        let flag = (i % 2 == 0);\n"
       "        s = s + (flag ? i : (i * 2));\n"
       "    }\n"
       "    return s;\n"
       "}\n"
       "let diff_out = branch_kernel(40);\n",
       1180},
      {"Nested Function Calls & Loop Bounds",
       "fn step(x: int, k: int): int {\n"
       "    return (x + k) * 2 - k;\n"
       "}\n"
       "fn driver(): int {\n"
       "    let mut v = 1;\n"
       "    for (i in 1..10) { v = v + step(i, 3); }\n"
       "    return v;\n"
       "}\n"
       "let diff_out = driver();\n",
       118},
      {"Conditional Division & Modulo Guard Equivalence",
       "fn safe_ratio(n: int): int {\n"
       "    let mut acc = 0;\n"
       "    for (i in 0..n) {\n"
       "        if (i != 0) {\n"
       "            acc = acc + (120 / i) + (i % 5);\n"
       "        } else {\n"
       "            acc = acc + 7;\n"
       "        }\n"
       "    }\n"
       "    return acc;\n"
       "}\n"
       "let diff_out = safe_ratio(25);\n",
       505},
      {"Higher-Order Function Values & Indirect Calls",
       "fn step_lin(x: int): int { return x * 3 + 5; }\n"
       "fn step_quad(x: int): int { return x * x + 1; }\n"
       "fn pick_step(flag: int) {\n"
       "    if (flag == 0) { return step_lin; }\n"
       "    return step_quad;\n"
       "}\n"
       "fn apply_two(f, g, x: int): int { return f(x) + g(x); }\n"
       "fn eval_chain(): int {\n"
       "    let f1 = pick_step(0);\n"
       "    let f2 = pick_step(1);\n"
       "    let mut acc = 0;\n"
       "    for (i in 0..10) { acc = acc + apply_two(f1, f2, i); }\n"
       "    return acc;\n"
       "}\n"
       "let diff_out = eval_chain();\n",
       480},
      {"Bitwise Shifts, Masks & Arithmetic Negation",
       "fn bit_mix(n: int): int {\n"
       "    let mut h = 17;\n"
       "    for (i in 1..n) {\n"
       "        let s = ((i << 2) ^ (i >> 1)) + (~i & 63);\n"
       "        h = (h * 5 + s) & 65535;\n"
       "    }\n"
       "    return h;\n"
       "}\n"
       "let diff_out = bit_mix(64);\n",
       28970},
      {"Try/Catch/Finally & Defer Stack Unwinding",
       "let mut g_trace = 0;\n"
       "fn inner_work(fail: bool): int {\n"
       "    defer { g_trace = g_trace + 10; }\n"
       "    if (fail) { throw 99; }\n"
       "    return 4;\n"
       "}\n"
       "fn unwind_driver(): int {\n"
       "    let mut total = inner_work(false);\n"
       "    try {\n"
       "        total = total + inner_work(true);\n"
       "    } catch (e) {\n"
       "        total = total + 100;\n"
       "    } finally {\n"
       "        total = total + 7;\n"
       "    }\n"
       "    return total + g_trace;\n"
       "}\n"
       "let diff_out = unwind_driver();\n",
       131},
      {"Array Reduction with Break & Continue",
       "fn fold_filtered(n: int): int {\n"
       "    let mut arr = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];\n"
       "    let mut sum = 0;\n"
       "    for (i in 0..10) {\n"
       "        let v = arr[i];\n"
       "        if (v % 2 == 0) { continue; }\n"
       "        if (v > n) { break; }\n"
       "        sum = sum + v * v;\n"
       "    }\n"
       "    return sum;\n"
       "}\n"
       "let diff_out = fold_filtered(8);\n",
       84},
      {"Struct State & Loop Mutation",
       "struct Accum { val: int; }\n"
       "fn run_struct_loop(): int {\n"
       "    let mut a = Accum { val: 1 };\n"
       "    for (i in 1..8) {\n"
       "        a.val = a.val + i * 3;\n"
       "    }\n"
       "    return a.val;\n"
       "}\n"
       "let diff_out = run_struct_loop();\n",
       85},
      {"Match Expr+Stmt & Neg Div",
       "fn eval_match(x: int): int {\n"
       "    let mut acc = match (x) {\n"
       "        case 1 => { 10; }\n"
       "        case 2 => 20\n"
       "        default => 0\n"
       "    };\n"
       "    match (x) {\n"
       "        case 2 => { acc = acc + 5; }\n"
       "        default => { acc = acc + 1; }\n"
       "    }\n"
       "    return acc + ((-7) / 2);\n"
       "}\n"
       "let diff_out = eval_match(2);\n",
       22},
      {"Coalesce OPJUMPIFNULL Parity",
       "fn check_coal(a: any, b: any): int {\n"
       "    let x = a ?? 42;\n"
       "    let y = b ?? 99;\n"
       "    return x + y;\n"
       "}\n"
       "let diff_out = check_coal(null, 7);\n",
       49}};

  int passed = 0, failed = 0;
  int count = (int)(sizeof(cases) / sizeof(cases[0]));
  for (int i = 0; i < count; i++) {
    int64_t r_stack = -1, r_reg = -1, r_jit = -1, r_bin = -1;
    int ok_s = RunWithBackend(cases[i].src, BACKEND_STACK_VM, &r_stack);
    int ok_r = RunWithBackend(cases[i].src, BACKEND_REG_VM, &r_reg);
    int ok_j = RunWithBackend(cases[i].src, BACKEND_JIT, &r_jit);
    int ok_b = RunWithBackend(cases[i].src, BACKEND_AKSB, &r_bin);
    int ok_st = VerifyStaticLowerings(cases[i].src);

    int parity = ok_s && ok_r && ok_j && ok_b && ok_st && r_stack == r_reg &&
                 r_reg == r_jit && r_jit == r_bin &&
                 r_stack == cases[i].expected;
    if (parity) {
      printf("PASS: [DiffOracle %s] stack=%lld reg=%lld jit=%lld aksb=%lld "
             "mir+aot+wat=ok\n",
             cases[i].name, (long long)r_stack, (long long)r_reg,
             (long long)r_jit, (long long)r_bin);
      fflush(stdout);
      passed++;
    } else {
      fprintf(stderr,
              "FAIL: [DiffOracle %s] ok=(s:%d r:%d j:%d b:%d st:%d) "
              "vals=(%lld, %lld, %lld, %lld) expected=%lld\n",
              cases[i].name, ok_s, ok_r, ok_j, ok_b, ok_st, (long long)r_stack,
              (long long)r_reg, (long long)r_jit, (long long)r_bin,
              (long long)cases[i].expected);
      failed++;
    }
  }

  printf("\nDifferential Oracle Summary: %d Passed, %d Failed\n", passed,
         failed);
  return failed > 0 ? 1 : 0;
}
