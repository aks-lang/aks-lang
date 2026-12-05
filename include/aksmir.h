// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKSMIR_H
#define AKSMIR_H

#include "ast.h"
#include <stdint.h>
#include <stdio.h>

typedef enum {
    MIR_TY_VOID = 0,
    MIR_TY_I1,
    MIR_TY_I32,
    MIR_TY_I64,
    MIR_TY_F64,
    MIR_TY_PTR,
    MIR_TY_STR,
    MIR_TY_STRUCT,
    MIR_TY_ARRAY,
    MIR_TY_VEC4F,
    MIR_TY_ANY
} MIRTypeKind;

typedef struct MIRType {
    MIRTypeKind kind;
    const char *name;
    struct MIRType *elem;
    int vec_len;
} MIRType;

static inline MIRType MIRMkTy(MIRTypeKind k) {
    MIRType t;
    t.kind = k;
    t.name = NULL;
    t.elem = NULL;
    t.vec_len = 0;
    return t;
}

typedef enum {
    MIR_NOP = 0,
    MIR_CONST_INT,
    MIR_CONST_FLOAT,
    MIR_CONST_BOOL,
    MIR_CONST_STR,
    MIR_CONST_NULL,
    MIR_ADD,
    MIR_SUB,
    MIR_MUL,
    MIR_DIV,
    MIR_MOD,
    MIR_NEG,
    MIR_NOT,
    MIR_BITNOT,
    MIR_SHL,
    MIR_SHR,
    MIR_AND,
    MIR_OR,
    MIR_XOR,
    MIR_EQ,
    MIR_NEQ,
    MIR_LT,
    MIR_GT,
    MIR_LTE,
    MIR_GTE,
    MIR_LOG_AND,
    MIR_LOG_OR,
    MIR_ALLOCA,
    MIR_LOAD,
    MIR_STORE,
    MIR_GEP_FIELD,
    MIR_GEP_INDEX,
    MIR_ADDR_OF,
    MIR_PTR_LOAD,
    MIR_PTR_STORE,
    MIR_STRUCT_INIT,
    MIR_ARRAY_INIT,
    MIR_FIELD_STORE,
    MIR_INDEX_STORE,
    MIR_CLOSURE,
    MIR_CALL_INDIRECT,
    MIR_PRINT,
    MIR_SPAWN,
    MIR_AWAIT,
    MIR_PERFORM,
    MIR_HANDLE,
    MIR_RESUME,
    MIR_THROW,
    MIR_CALL,
    MIR_CAST,
    MIR_ASSUME,
    MIR_PHI,
    MIR_BR,
    MIR_CONDBR,
    MIR_RET,
    MIR_UNREACHABLE
} MIROp;

typedef struct {
    MIROp op;
    int dst;
    MIRType ty;
    int lhs;
    int rhs;
    int val;
    int cond;
    int64_t ival;
    double fval;
    char *sval;
    int *args;
    int argc;
    int target_bb;
    int else_bb;
    int line;
} MIRInst;

typedef struct {
    int id;
    char label[64];
    MIRInst *insts;
    int inst_count;
    int inst_cap;
    int *preds;
    int pred_count;
    int *succs;
    int succ_count;
    int terminated;
} MIRBlock;

typedef struct {
    char *name;
    MIRType ty;
    int alloca_val;
    int is_param;
} MIRLocal;

typedef struct {
    char *name;
    char **field_names;
    MIRType *field_types;
    int field_count;
} MIRStructDef;

typedef struct {
    char *name;
    MIRType ret_ty;
    MIRLocal *locals;
    int local_count;
    int local_cap;
    int param_count;
    MIRBlock *blocks;
    int block_count;
    int block_cap;
    int next_vreg;
    int is_gpu;
    int is_simd;
    int is_variadic;
    int is_async;
    int is_closure;
    int unsupported_nodes;
} MIRFunc;

typedef struct {
    MIRFunc *funcs;
    int func_count;
    int func_cap;
    MIRStructDef *structs;
    int struct_count;
    int struct_cap;
    char **fn_names;
    int fn_name_count;
    int fn_name_cap;
    int lambda_counter;
    char **intern_strs;
    int intern_count;
    int intern_cap;
} MIRModule;

MIRModule *MIRLowerProgram(Node *prog, void *typer);
void MIRInlineSmallLeafFuncs(MIRModule *m);
void MIRPromoteMemToReg(MIRModule *m);
void MIRInsertPhis(MIRModule *m);
void MIRVectorizeLoops(MIRModule *m);
void MIRLoopInvariantHoist(MIRModule *m);
void MIRGvn(MIRModule *m);
void MIRStrengthReduce(MIRModule *m);
void MIRConstFoldAndDCE(MIRModule *m);
void MIRRunStandardPasses(MIRModule *m);
int  MIRComputeIdoms(const MIRFunc *fn, int *idom_out);
int  MIRVerify(const MIRModule *m, FILE *err_out);
void MIRDump(const MIRModule *m, FILE *out);
void MIRFreeModule(MIRModule *m);
const char *MIRTypeName(MIRTypeKind k);
const char *MIROpName(MIROp op);
const MIRStructDef *MIRFindStruct(const MIRModule *m, const char *name);
int MIRFindFieldIndex(const MIRModule *m, const char *sname, const char *fname, MIRType *out_ty);

typedef void (*MIRPhiCopyFn)(void *ctx, MIRTypeKind ty, int dst_vreg, int src_vreg);
int  MIRIsStandardBackendOp(MIROp op);
int  MIRValidateBackendFunc(const MIRFunc *mfn);
void MIRForEachPhiCopyOnEdge(const MIRFunc *mfn, int from_bb, int to_bb,
                             MIRPhiCopyFn cb, void *ctx);

#endif
