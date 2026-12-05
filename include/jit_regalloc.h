// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef JIT_REGALLOC_H
#define JIT_REGALLOC_H

#include "vm.h"
#include <stdint.h>

typedef enum {
    JIR_NOP = 0,
    JIR_PHI,
    JIR_ENTRY_LOCAL,
    JIR_CONST_INT,
    JIR_CONST_FLOAT,
    JIR_CONST_BOOL,
    JIR_CONST_NULL,
    JIR_MOV,
    JIR_ADD,
    JIR_SUB,
    JIR_MUL,
    JIR_DIV,
    JIR_MOD,
    JIR_SHL,
    JIR_SHR,
    JIR_BITAND,
    JIR_BITOR,
    JIR_BITXOR,
    JIR_EQ,
    JIR_NEQ,
    JIR_LT,
    JIR_GT,
    JIR_LTE,
    JIR_GTE,
    JIR_AND,
    JIR_OR,
    JIR_NEG,
    JIR_NOT,
    JIR_BITNOT,
    JIR_INC,
    JIR_DEC,
    JIR_CASTINT,
    JIR_CASTFLOAT,
    JIR_CASTBOOL,
    JIR_ARRGET,
    JIR_ARRSET,
    JIR_LOADGLOBAL,
    JIR_STOREGLOBAL,
    JIR_CALL_SELF,
    JIR_CALL_FN,
    JIR_RELEASE_VAL,
    JIR_JMP,
    JIR_JIF,
    JIR_JIN,
    JIR_RET,
    JIR_RETVAL
} JitIRKind;

typedef enum {
    JVT_ANY = 0,
    JVT_INT,
    JVT_FLOAT,
    JVT_BOOL,
    JVT_NULL
} JitValType;

#define JIT_MAX_PHI_ARGS 16
#define JIT_MAX_CALL_ARGS 16

typedef struct {
    JitIRKind kind;
    JitValType vtype;
    int dst;          /* SSA virtual register >= 0, or -1 */
    int src1;
    int src2;
    int src3;
    int64_t ival;
    double fval;
    int slot;         /* local slot / const pool string id / argc */
    int target_blk;   /* JIR_JMP target, or fallthrough / true branch */
    int target_blk2;  /* false / taken conditional target */
    int phi_count;
    int phi_preds[JIT_MAX_PHI_ARGS];
    int phi_args[JIT_MAX_PHI_ARGS];
    int call_argc;
    int call_args[JIT_MAX_CALL_ARGS];
    int pos;          /* linear RPO instruction index */
} JitIRInst;

typedef struct {
    int id;
    int start_ip;
    int end_ip;
    int entry_vtop;
    int exit_vtop;
    int reachable;
    int rpo_idx;
    int loop_depth;
    int idom;
    int succs[2];
    int succ_count;
    int *preds;
    int pred_count;
    int pred_cap;
    JitIRInst *insts;
    int inst_count;
    int inst_cap;
    int start_pos;    /* first linear pos in this block */
    int end_pos;      /* last linear pos in this block */
} JitCfgBlock;

typedef struct {
    int vreg;
    JitValType vtype;
    int start;
    int end;
    int phys_reg;     /* 0..total_regs-1, or -1 if spilled */
    int spill_slot;   /* >= 0 if spilled, or -1 */
    int crosses_call;
    int loop_weight;
    int is_owned_heap;
} JitLiveInterval;

typedef struct {
    int dst_vreg;
    int src_vreg;
} JitPhiMove;

typedef struct {
    int pred_blk;
    int succ_blk;
    JitPhiMove *moves;
    int move_count;
    int move_cap;
} JitEdgeMoves;

typedef struct {
    FnProto *fn;
    int nlocals;
    int nvregs;
    int has_heap_ops;
    int has_calls;
    JitCfgBlock *blocks;
    int nblocks;
    int *rpo_order;
    int n_rpo;
    JitLiveInterval *intervals;
    int num_spills;
    JitEdgeMoves *edge_moves;
    int num_edge_moves;
} JitMethodSSA;

/* Build SSA IR over general CFG from bytecode and run linear-scan register allocation.
 * Returns NULL if function contains unsupported opcodes or malformed control flow. */
JitMethodSSA *JitCompileMethodSSA(FnProto *fn, int num_callee_regs, int num_caller_regs);
void JitMethodSSAFree(JitMethodSSA *ssa);

/* Helper to look up edge moves needed when branching pred_blk -> succ_blk. */
const JitEdgeMoves *JitGetEdgeMoves(const JitMethodSSA *ssa, int pred_blk, int succ_blk);

/* Shared runtime helpers used by x64 and ARM64 CFG method JITs */
AKSValue JitMethodLoadGlobal(VM *vm, uint64_t gsid);
void JitMethodStoreGlobal(VM *vm, uint64_t gsid, AKSValue val);
AKSValue JitMethodNeg(AKSValue v);
AKSValue JitMethodNot(AKSValue v);
AKSValue JitMethodAnd(AKSValue a, AKSValue b);
AKSValue JitMethodOr(AKSValue a, AKSValue b);
AKSValue JitMethodCastInt(AKSValue v);
AKSValue JitMethodCastFloat(AKSValue v);
AKSValue JitMethodCastBool(AKSValue v);
AKSValue JitMethodCopy(AKSValue v);
void JitMethodRelease(AKSValue v);
AKSValue JitMethodArrGet(AKSValue arrval, AKSValue idxval);
void JitMethodArrSet(AKSValue val, AKSValue arrval, AKSValue idxval);
AKSValue JitMethodShl(AKSValue a, AKSValue b);
AKSValue JitMethodShr(AKSValue a, AKSValue b);
AKSValue JitMethodBitAnd(AKSValue a, AKSValue b);
AKSValue JitMethodBitOr(AKSValue a, AKSValue b);
AKSValue JitMethodBitXor(AKSValue a, AKSValue b);
AKSValue JitMethodBitNot(AKSValue a);
AKSValue JitMethodCallFn(VM *vm, int64_t fnid, int64_t argc, AKSValue *argv);

#endif /* JIT_REGALLOC_H */
