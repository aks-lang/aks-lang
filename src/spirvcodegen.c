// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "spirvcodegen.h"
#include "aksmir.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    FILE *out;
    int is_binary;
    uint32_t *words;
    size_t word_count;
    size_t word_cap;

    /* Separate preamble/type/function word streams for binary mode */
    uint32_t *hdr_words; size_t hdr_count; size_t hdr_cap;
    uint32_t *fn_words;  size_t fn_count;  size_t fn_cap;

    int next_id;
    int t_void;
    int t_i32;
    int t_f32;
    int t_vec4_f32;
    int t_bool;
    int t_fn_void;
    int t_rt_arr_i32;
    int t_buf_struct;
    int t_ptr_buf_i32;
    int t_ptr_storage_buf;
    int buf_var_id;

    char locals[128][64];
    int  local_ids[128];
    int  local_count;
    int  has_storage_buf;
    int  has_simd_vec;
} SpirvCtx;

static void PushWord(uint32_t **arr, size_t *cnt, size_t *cap, uint32_t w) {
    if (*cnt >= *cap) {
        size_t ncap = (*cap == 0) ? 256 : (*cap * 2);
        uint32_t *np = (uint32_t *)realloc(*arr, ncap * sizeof(uint32_t));
        if (!np) return;
        *arr = np;
        *cap = ncap;
    }
    (*arr)[(*cnt)++] = w;
}

static void EmitBinOpWords(uint32_t **arr, size_t *cnt, size_t *cap,
                           uint16_t opcode, const uint32_t *operands, int nops) {
    uint32_t word_count = (uint32_t)(1 + nops);
    PushWord(arr, cnt, cap, (word_count << 16) | (uint32_t)opcode);
    for (int i = 0; i < nops; i++) PushWord(arr, cnt, cap, operands[i]);
}

static void EmitBinStr(uint32_t **arr, size_t *cnt, size_t *cap, const char *s) {
    size_t len = strlen(s) + 1;
    size_t words = (len + 3) / 4;
    for (size_t w = 0; w < words; w++) {
        uint32_t val = 0;
        for (size_t b = 0; b < 4; b++) {
            size_t idx = w * 4 + b;
            uint8_t ch = (idx < len) ? (uint8_t)s[idx] : 0;
            val |= ((uint32_t)ch << (b * 8));
        }
        PushWord(arr, cnt, cap, val);
    }
}

/* Core SPIR-V OpCodes (Khronos SPIR-V 1.3 specification) */
enum {
    SPV_OP_NOP                 = 0,
    SPV_OP_ENTRY_POINT         = 15,
    SPV_OP_EXECUTION_MODE      = 16,
    SPV_OP_CAPABILITY          = 17,
    SPV_OP_TYPE_VOID           = 19,
    SPV_OP_TYPE_BOOL           = 20,
    SPV_OP_TYPE_INT            = 21,
    SPV_OP_TYPE_FLOAT          = 22,
    SPV_OP_TYPE_VECTOR         = 23,
    SPV_OP_TYPE_RUNTIME_ARRAY  = 29,
    SPV_OP_TYPE_STRUCT         = 30,
    SPV_OP_TYPE_POINTER        = 32,
    SPV_OP_TYPE_FUNCTION       = 33,
    SPV_OP_CONSTANT            = 43,
    SPV_OP_FUNCTION            = 54,
    SPV_OP_FUNCTION_END        = 56,
    SPV_OP_VARIABLE            = 59,
    SPV_OP_LOAD                = 61,
    SPV_OP_STORE               = 62,
    SPV_OP_ACCESS_CHAIN        = 65,
    SPV_OP_DECORATE            = 71,
    SPV_OP_MEMBER_DECORATE     = 72,
    SPV_OP_IADD                = 128,
    SPV_OP_ISUB                = 130,
    SPV_OP_IMUL                = 132,
    SPV_OP_SDIV                = 135,
    SPV_OP_SLESS_THAN          = 177,
    SPV_OP_SGREATER_THAN       = 179,
    SPV_OP_IEQUAL              = 170,
    SPV_OP_SELECTION_MERGE     = 247,
    SPV_OP_LOOP_MERGE          = 246,
    SPV_OP_LABEL               = 248,
    SPV_OP_BRANCH              = 249,
    SPV_OP_BRANCH_CONDITIONAL  = 250,
    SPV_OP_RETURN              = 253,
    SPV_OP_MEMORY_MODEL        = 14
};

static int SpvId(SpirvCtx *ctx) { return ctx->next_id++; }

static int SpvLookupLocal(SpirvCtx *ctx, const char *name) {
    if (!name) return -1;
    for (int i = 0; i < ctx->local_count; i++) {
        if (strcmp(ctx->locals[i], name) == 0) return ctx->local_ids[i];
    }
    return -1;
}

static void SpvBindLocal(SpirvCtx *ctx, const char *name, int id) {
    if (!name || !name[0]) return;
    for (int i = 0; i < ctx->local_count; i++) {
        if (strcmp(ctx->locals[i], name) == 0) {
            ctx->local_ids[i] = id;
            return;
        }
    }
    if (ctx->local_count < 128) {
        strncpy(ctx->locals[ctx->local_count], name, 63);
        ctx->locals[ctx->local_count][63] = '\0';
        ctx->local_ids[ctx->local_count++] = id;
    }
}

static int SpvConstI32(SpirvCtx *ctx, int32_t v) {
    int id = SpvId(ctx);
    if (ctx->is_binary) {
        uint32_t ops[3] = { (uint32_t)ctx->t_i32, (uint32_t)id, (uint32_t)v };
        EmitBinOpWords(&ctx->hdr_words, &ctx->hdr_count, &ctx->hdr_cap, SPV_OP_CONSTANT, ops, 3);
    } else {
        fprintf(ctx->out, "%%%d = OpConstant %%%d %d\n", id, ctx->t_i32, (int)v);
    }
    return id;
}

static int EmitSpvExpr(SpirvCtx *ctx, Node *n) {
    if (!n) return SpvConstI32(ctx, 0);
    if (n->type == NINT) {
        return SpvConstI32(ctx, (int32_t)n->ival);
    }
    if (n->type == NFLOAT) {
        int id = SpvId(ctx);
        float fv = (float)n->fval;
        uint32_t fbits = 0;
        memcpy(&fbits, &fv, 4);
        if (ctx->is_binary) {
            uint32_t ops[3] = { (uint32_t)ctx->t_f32, (uint32_t)id, fbits };
            EmitBinOpWords(&ctx->hdr_words, &ctx->hdr_count, &ctx->hdr_cap, SPV_OP_CONSTANT, ops, 3);
        } else {
            fprintf(ctx->out, "%%%d = OpConstant %%%d %g\n", id, ctx->t_f32, n->fval);
        }
        return id;
    }
    if (n->type == NIDENT && n->sval) {
        int id = SpvLookupLocal(ctx, n->sval);
        if (id > 0) return id;
        return SpvConstI32(ctx, 0);
    }
    if (n->type == NINDEX && ctx->has_storage_buf && ctx->buf_var_id > 0) {
        int idx_id = EmitSpvExpr(ctx, n->index.idx);
        int zero_id = SpvConstI32(ctx, 0);
        int ptr_id = SpvId(ctx);
        int val_id = SpvId(ctx);
        if (ctx->is_binary) {
            uint32_t ac_ops[5] = { (uint32_t)ctx->t_ptr_buf_i32, (uint32_t)ptr_id, (uint32_t)ctx->buf_var_id, (uint32_t)zero_id, (uint32_t)idx_id };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_ACCESS_CHAIN, ac_ops, 5);
            uint32_t ld_ops[3] = { (uint32_t)ctx->t_i32, (uint32_t)val_id, (uint32_t)ptr_id };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_LOAD, ld_ops, 3);
        } else {
            fprintf(ctx->out, "%%%d = OpAccessChain %%%d %%%d %%%d %%%d\n",
                    ptr_id, ctx->t_ptr_buf_i32, ctx->buf_var_id, zero_id, idx_id);
            fprintf(ctx->out, "%%%d = OpLoad %%%d %%%d\n", val_id, ctx->t_i32, ptr_id);
        }
        return val_id;
    }
    if (n->type == NBINOP && n->binop.op) {
        int l = EmitSpvExpr(ctx, n->binop.left);
        int r = EmitSpvExpr(ctx, n->binop.right);
        int id = SpvId(ctx);
        const char *op = n->binop.op;
        int res_type = ctx->t_i32;
        uint16_t spv_op = SPV_OP_IADD;
        const char *op_str = "OpIAdd";
        if (strcmp(op, "+") == 0) { spv_op = SPV_OP_IADD; op_str = "OpIAdd"; }
        else if (strcmp(op, "-") == 0) { spv_op = SPV_OP_ISUB; op_str = "OpISub"; }
        else if (strcmp(op, "*") == 0) { spv_op = SPV_OP_IMUL; op_str = "OpIMul"; }
        else if (strcmp(op, "/") == 0) { spv_op = SPV_OP_SDIV; op_str = "OpSDiv"; }
        else if (strcmp(op, "<") == 0) { spv_op = SPV_OP_SLESS_THAN; op_str = "OpSLessThan"; res_type = ctx->t_bool; }
        else if (strcmp(op, ">") == 0) { spv_op = SPV_OP_SGREATER_THAN; op_str = "OpSGreaterThan"; res_type = ctx->t_bool; }
        else if (strcmp(op, "==") == 0) { spv_op = SPV_OP_IEQUAL; op_str = "OpIEqual"; res_type = ctx->t_bool; }
        if (ctx->is_binary) {
            uint32_t ops[4] = { (uint32_t)res_type, (uint32_t)id, (uint32_t)l, (uint32_t)r };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, spv_op, ops, 4);
        } else {
            fprintf(ctx->out, "%%%d = %s %%%d %%%d %%%d\n", id, op_str, res_type, l, r);
        }
        return id;
    }
    return SpvConstI32(ctx, 0);
}

static void EmitSpvLabel(SpirvCtx *ctx, int lbl_id) {
    if (ctx->is_binary) {
        uint32_t op = (uint32_t)lbl_id;
        EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_LABEL, &op, 1);
    } else {
        fprintf(ctx->out, "%%%d = OpLabel\n", lbl_id);
    }
}

static void EmitSpvStmt(SpirvCtx *ctx, Node *n) {
    if (!n) return;
    switch (n->type) {
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) EmitSpvStmt(ctx, n->block.stmts[i]);
        break;
    case NVARDECL:
    case NCONSTDECL:
        if (n->decl.init && n->decl.name) {
            int val = EmitSpvExpr(ctx, n->decl.init);
            SpvBindLocal(ctx, n->decl.name, val);
        }
        break;
    case NASSIGN:
        if (n->assign.target && n->assign.target->type == NIDENT && n->assign.value) {
            int val = EmitSpvExpr(ctx, n->assign.value);
            SpvBindLocal(ctx, n->assign.target->sval, val);
        } else if (n->assign.target && n->assign.target->type == NINDEX &&
                   ctx->has_storage_buf && ctx->buf_var_id > 0) {
            int idx_id = EmitSpvExpr(ctx, n->assign.target->index.idx);
            int val_id = EmitSpvExpr(ctx, n->assign.value);
            int zero_id = SpvConstI32(ctx, 0);
            int ptr_id = SpvId(ctx);
            if (ctx->is_binary) {
                uint32_t ac_ops[5] = { (uint32_t)ctx->t_ptr_buf_i32, (uint32_t)ptr_id, (uint32_t)ctx->buf_var_id, (uint32_t)zero_id, (uint32_t)idx_id };
                EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_ACCESS_CHAIN, ac_ops, 5);
                uint32_t st_ops[2] = { (uint32_t)ptr_id, (uint32_t)val_id };
                EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_STORE, st_ops, 2);
            } else {
                fprintf(ctx->out, "%%%d = OpAccessChain %%%d %%%d %%%d %%%d\n",
                        ptr_id, ctx->t_ptr_buf_i32, ctx->buf_var_id, zero_id, idx_id);
                fprintf(ctx->out, "OpStore %%%d %%%d\n", ptr_id, val_id);
            }
        }
        break;
    case NIF: {
        int cond = EmitSpvExpr(ctx, n->ifn.cond);
        int l_then = SpvId(ctx);
        int l_else = n->ifn.els ? SpvId(ctx) : 0;
        int l_merge = SpvId(ctx);
        int target_false = n->ifn.els ? l_else : l_merge;
        if (ctx->is_binary) {
            uint32_t sm_ops[2] = { (uint32_t)l_merge, 0 };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_SELECTION_MERGE, sm_ops, 2);
            uint32_t bc_ops[3] = { (uint32_t)cond, (uint32_t)l_then, (uint32_t)target_false };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH_CONDITIONAL, bc_ops, 3);
        } else {
            fprintf(ctx->out, "OpSelectionMerge %%%d None\n", l_merge);
            fprintf(ctx->out, "OpBranchConditional %%%d %%%d %%%d\n", cond, l_then, target_false);
        }
        EmitSpvLabel(ctx, l_then);
        EmitSpvStmt(ctx, n->ifn.then);
        if (ctx->is_binary) {
            uint32_t br = (uint32_t)l_merge;
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH, &br, 1);
        } else {
            fprintf(ctx->out, "OpBranch %%%d\n", l_merge);
        }
        if (n->ifn.els) {
            EmitSpvLabel(ctx, l_else);
            EmitSpvStmt(ctx, n->ifn.els);
            if (ctx->is_binary) {
                uint32_t br = (uint32_t)l_merge;
                EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH, &br, 1);
            } else {
                fprintf(ctx->out, "OpBranch %%%d\n", l_merge);
            }
        }
        EmitSpvLabel(ctx, l_merge);
        break;
    }
    case NWHILE: {
        int l_hdr = SpvId(ctx);
        int l_body = SpvId(ctx);
        int l_cont = SpvId(ctx);
        int l_merge = SpvId(ctx);
        if (ctx->is_binary) {
            uint32_t br = (uint32_t)l_hdr;
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH, &br, 1);
        } else {
            fprintf(ctx->out, "OpBranch %%%d\n", l_hdr);
        }
        EmitSpvLabel(ctx, l_hdr);
        int cond = EmitSpvExpr(ctx, n->whilen.cond);
        if (ctx->is_binary) {
            uint32_t lm_ops[3] = { (uint32_t)l_merge, (uint32_t)l_cont, 0 };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_LOOP_MERGE, lm_ops, 3);
            uint32_t bc_ops[3] = { (uint32_t)cond, (uint32_t)l_body, (uint32_t)l_merge };
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH_CONDITIONAL, bc_ops, 3);
        } else {
            fprintf(ctx->out, "OpLoopMerge %%%d %%%d None\n", l_merge, l_cont);
            fprintf(ctx->out, "OpBranchConditional %%%d %%%d %%%d\n", cond, l_body, l_merge);
        }
        EmitSpvLabel(ctx, l_body);
        EmitSpvStmt(ctx, n->whilen.body);
        if (ctx->is_binary) {
            uint32_t br = (uint32_t)l_cont;
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH, &br, 1);
        } else {
            fprintf(ctx->out, "OpBranch %%%d\n", l_cont);
        }
        EmitSpvLabel(ctx, l_cont);
        if (ctx->is_binary) {
            uint32_t br = (uint32_t)l_hdr;
            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH, &br, 1);
        } else {
            fprintf(ctx->out, "OpBranch %%%d\n", l_hdr);
        }
        EmitSpvLabel(ctx, l_merge);
        break;
    }
    case NRETURN:
        if (n->single.expr) (void)EmitSpvExpr(ctx, n->single.expr);
        break;
    case NEXPRSTMT:
        (void)EmitSpvExpr(ctx, n->single.expr);
        break;
    default:
        break;
    }
}

static int SpvConstF32(SpirvCtx *ctx, float fv) {
    int id = SpvId(ctx);
    uint32_t fbits = 0;
    memcpy(&fbits, &fv, 4);
    if (ctx->is_binary) {
        uint32_t ops[3] = { (uint32_t)ctx->t_f32, (uint32_t)id, fbits };
        EmitBinOpWords(&ctx->hdr_words, &ctx->hdr_count, &ctx->hdr_cap, SPV_OP_CONSTANT, ops, 3);
    } else {
        fprintf(ctx->out, "%%%d = OpConstant %%%d %g\n", id, ctx->t_f32, (double)fv);
    }
    return id;
}

static const MIRFunc *SpvSelectKernelMIR(const MIRModule *mir, const Node *kernel) {
    if (!mir || mir->func_count <= 0) return NULL;
    const char *kname = (kernel && (kernel->type == NFNDECL || kernel->type == NGPUFN)) ? kernel->fn.name : NULL;
    if (kname) {
        for (int i = 0; i < mir->func_count; i++) {
            if (mir->funcs[i].name && strcmp(mir->funcs[i].name, kname) == 0 &&
                mir->funcs[i].block_count > 0 && !mir->funcs[i].unsupported_nodes) {
                return &mir->funcs[i];
            }
        }
    }
    for (int i = 0; i < mir->func_count; i++) {
        if ((mir->funcs[i].is_gpu || mir->funcs[i].is_simd) &&
            mir->funcs[i].block_count > 0 && !mir->funcs[i].unsupported_nodes) {
            return &mir->funcs[i];
        }
    }
    return NULL;
}

static int SpvGetVal(SpirvCtx *ctx, int *spv_id, int nv, int vreg) {
    if (vreg >= 0 && vreg < nv && spv_id[vreg] > 0) return spv_id[vreg];
    return SpvConstI32(ctx, 0);
}

static int SpvEmitMIRFunc(SpirvCtx *ctx, const MIRFunc *mfn, int entry_lbl) {
    if (!ctx || !mfn || mfn->block_count <= 0) return 0;
    int nv = mfn->next_vreg > 0 ? mfn->next_vreg : 1;
    int *spv_id = (int *)calloc((size_t)nv, sizeof(int));
    MIRTypeKind *vty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    int *blk_lbl = (int *)calloc((size_t)mfn->block_count, sizeof(int));
    if (!spv_id || !vty || !blk_lbl) {
        free(spv_id); free(vty); free(blk_lbl);
        return 0;
    }
    for (int v = 0; v < nv; v++) vty[v] = MIR_TY_I32;
    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
                vty[in->dst] = in->ty.kind;
            }
        }
        blk_lbl[b] = (b == 0) ? entry_lbl : SpvId(ctx);
    }

    int returned = 0;
    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        EmitSpvLabel(ctx, blk_lbl[b]);
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP || in->op == MIR_PHI) continue;
            switch (in->op) {
                case MIR_CONST_INT:
                case MIR_CONST_BOOL:
                    if (in->dst >= 0 && in->dst < nv)
                        spv_id[in->dst] = SpvConstI32(ctx, (int32_t)in->ival);
                    break;
                case MIR_CONST_FLOAT:
                    if (in->dst >= 0 && in->dst < nv)
                        spv_id[in->dst] = SpvConstF32(ctx, (float)in->fval);
                    break;
                case MIR_CONST_NULL:
                case MIR_CONST_STR:
                    if (in->dst >= 0 && in->dst < nv)
                        spv_id[in->dst] = SpvConstI32(ctx, 0);
                    break;
                case MIR_ALLOCA:
                    if (in->dst >= 0 && in->dst < nv)
                        spv_id[in->dst] = SpvConstI32(ctx, 0);
                    break;
                case MIR_LOAD:
                    if (in->dst >= 0 && in->dst < nv)
                        spv_id[in->dst] = SpvGetVal(ctx, spv_id, nv, in->lhs);
                    break;
                case MIR_STORE:
                    if (in->lhs >= 0 && in->lhs < nv)
                        spv_id[in->lhs] = SpvGetVal(ctx, spv_id, nv, in->rhs);
                    break;
                case MIR_GEP_INDEX:
                    if (in->dst >= 0 && in->dst < nv) {
                        if (ctx->has_storage_buf && ctx->buf_var_id > 0) {
                            int idx_id = SpvGetVal(ctx, spv_id, nv, in->rhs);
                            int zero_id = SpvConstI32(ctx, 0);
                            int ptr_id = SpvId(ctx);
                            int val_id = SpvId(ctx);
                            if (ctx->is_binary) {
                                uint32_t ac_ops[5] = { (uint32_t)ctx->t_ptr_buf_i32, (uint32_t)ptr_id, (uint32_t)ctx->buf_var_id, (uint32_t)zero_id, (uint32_t)idx_id };
                                EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_ACCESS_CHAIN, ac_ops, 5);
                                uint32_t ld_ops[3] = { (uint32_t)ctx->t_i32, (uint32_t)val_id, (uint32_t)ptr_id };
                                EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_LOAD, ld_ops, 3);
                            } else {
                                fprintf(ctx->out, "%%%d = OpAccessChain %%%d %%%d %%%d %%%d\n",
                                        ptr_id, ctx->t_ptr_buf_i32, ctx->buf_var_id, zero_id, idx_id);
                                fprintf(ctx->out, "%%%d = OpLoad %%%d %%%d\n", val_id, ctx->t_i32, ptr_id);
                            }
                            spv_id[in->dst] = val_id;
                        } else {
                            spv_id[in->dst] = SpvConstI32(ctx, 0);
                        }
                    }
                    break;
                case MIR_INDEX_STORE:
                    if (ctx->has_storage_buf && ctx->buf_var_id > 0) {
                        int idx_id = SpvGetVal(ctx, spv_id, nv, in->rhs);
                        int val_id = SpvGetVal(ctx, spv_id, nv, in->val);
                        int zero_id = SpvConstI32(ctx, 0);
                        int ptr_id = SpvId(ctx);
                        if (ctx->is_binary) {
                            uint32_t ac_ops[5] = { (uint32_t)ctx->t_ptr_buf_i32, (uint32_t)ptr_id, (uint32_t)ctx->buf_var_id, (uint32_t)zero_id, (uint32_t)idx_id };
                            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_ACCESS_CHAIN, ac_ops, 5);
                            uint32_t st_ops[2] = { (uint32_t)ptr_id, (uint32_t)val_id };
                            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_STORE, st_ops, 2);
                        } else {
                            fprintf(ctx->out, "%%%d = OpAccessChain %%%d %%%d %%%d %%%d\n",
                                    ptr_id, ctx->t_ptr_buf_i32, ctx->buf_var_id, zero_id, idx_id);
                            fprintf(ctx->out, "OpStore %%%d %%%d\n", ptr_id, val_id);
                        }
                    }
                    break;
                case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV:
                case MIR_LT: case MIR_GT: case MIR_EQ: {
                    int l = SpvGetVal(ctx, spv_id, nv, in->lhs);
                    int r = SpvGetVal(ctx, spv_id, nv, in->rhs);
                    int id = SpvId(ctx);
                    int is_cmp = (in->op == MIR_LT || in->op == MIR_GT || in->op == MIR_EQ);
                    int res_ty = is_cmp ? ctx->t_bool : ctx->t_i32;
                    uint16_t spv_op = (in->op == MIR_ADD) ? SPV_OP_IADD :
                                      (in->op == MIR_SUB) ? SPV_OP_ISUB :
                                      (in->op == MIR_MUL) ? SPV_OP_IMUL :
                                      (in->op == MIR_DIV) ? SPV_OP_SDIV :
                                      (in->op == MIR_LT)  ? SPV_OP_SLESS_THAN :
                                      (in->op == MIR_GT)  ? SPV_OP_SGREATER_THAN : SPV_OP_IEQUAL;
                    const char *op_str = (in->op == MIR_ADD) ? "OpIAdd" :
                                         (in->op == MIR_SUB) ? "OpISub" :
                                         (in->op == MIR_MUL) ? "OpIMul" :
                                         (in->op == MIR_DIV) ? "OpSDiv" :
                                         (in->op == MIR_LT)  ? "OpSLessThan" :
                                         (in->op == MIR_GT)  ? "OpSGreaterThan" : "OpIEqual";
                    if (ctx->is_binary) {
                        uint32_t ops[4] = { (uint32_t)res_ty, (uint32_t)id, (uint32_t)l, (uint32_t)r };
                        EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, spv_op, ops, 4);
                    } else {
                        fprintf(ctx->out, "%%%d = %s %%%d %%%d %%%d\n", id, op_str, res_ty, l, r);
                    }
                    if (in->dst >= 0 && in->dst < nv) spv_id[in->dst] = id;
                    break;
                }
                case MIR_BR:
                    if (in->target_bb >= 0 && in->target_bb < mfn->block_count) {
                        if (ctx->is_binary) {
                            uint32_t br = (uint32_t)blk_lbl[in->target_bb];
                            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH, &br, 1);
                        } else {
                            fprintf(ctx->out, "OpBranch %%%d\n", blk_lbl[in->target_bb]);
                        }
                    }
                    break;
                case MIR_CONDBR:
                    if (in->target_bb >= 0 && in->target_bb < mfn->block_count &&
                        in->else_bb >= 0 && in->else_bb < mfn->block_count) {
                        int cond = SpvGetVal(ctx, spv_id, nv, in->cond);
                        if (ctx->is_binary) {
                            uint32_t bc_ops[3] = { (uint32_t)cond, (uint32_t)blk_lbl[in->target_bb], (uint32_t)blk_lbl[in->else_bb] };
                            EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_BRANCH_CONDITIONAL, bc_ops, 3);
                        } else {
                            fprintf(ctx->out, "OpBranchConditional %%%d %%%d %%%d\n",
                                    cond, blk_lbl[in->target_bb], blk_lbl[in->else_bb]);
                        }
                    }
                    break;
                case MIR_RET:
                    if (ctx->is_binary) EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_RETURN, NULL, 0);
                    else fprintf(ctx->out, "OpReturn\n");
                    if (b + 1 == mfn->block_count) returned = 1;
                    break;
                default:
                    if (in->dst >= 0 && in->dst < nv) spv_id[in->dst] = SpvConstI32(ctx, 0);
                    break;
            }
        }
    }
    if (!returned) {
        if (ctx->is_binary) EmitBinOpWords(&ctx->fn_words, &ctx->fn_count, &ctx->fn_cap, SPV_OP_RETURN, NULL, 0);
        else fprintf(ctx->out, "OpReturn\n");
    }
    free(spv_id);
    free(vty);
    free(blk_lbl);
    return 1;
}

int SpirvCodeGenEmit(Compiler *c, Node *program, const char *outpath) {
    (void)c;
    if (!program || !outpath) return 0;

    size_t plen = strlen(outpath);
    int is_binary = (plen >= 4 && strcmp(outpath + plen - 4, ".spv") == 0);
    FILE *out = fopen(outpath, is_binary ? "wb" : "w");
    if (!out) return 0;

    SpirvCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.out = out;
    ctx.is_binary = is_binary;
    ctx.next_id = 1;

    Node *kernel = NULL;
    if (program->type == NPROGRAM || program->type == NBLOCK) {
        for (int i = 0; i < program->block.count; i++) {
            Node *s = program->block.stmts[i];
            if (s && (s->type == NGPUFN || (s->type == NFNDECL && (s->fn.is_simd || strcmp(s->fn.name, "main") == 0)))) {
                kernel = s;
                if (s->fn.pc > 0) ctx.has_storage_buf = 1;
                if (s->fn.is_simd) ctx.has_simd_vec = 1;
                break;
            }
        }
    }

    MIRModule *mir = MIRLowerProgram(program, NULL);
    MIRPromoteMemToReg(mir);
    MIRStrengthReduce(mir);
    MIRConstFoldAndDCE(mir);
    MIRVerify(mir, stderr);
    const MIRFunc *mir_kernel = SpvSelectKernelMIR(mir, kernel);

    int entry_id = SpvId(&ctx);
    ctx.t_void = SpvId(&ctx);
    ctx.t_i32 = SpvId(&ctx);
    ctx.t_f32 = SpvId(&ctx);
    ctx.t_vec4_f32 = SpvId(&ctx);
    ctx.t_bool = SpvId(&ctx);
    ctx.t_fn_void = SpvId(&ctx);
    if (ctx.has_storage_buf) {
        ctx.t_rt_arr_i32 = SpvId(&ctx);
        ctx.t_buf_struct = SpvId(&ctx);
        ctx.t_ptr_buf_i32 = SpvId(&ctx);
        ctx.t_ptr_storage_buf = SpvId(&ctx);
        ctx.buf_var_id = SpvId(&ctx);
    }

    if (!is_binary) {
        fprintf(out, "; SPIR-V Assembly generated by AKS Compiler\n");
        fprintf(out, "OpCapability Shader\n");
        fprintf(out, "OpMemoryModel Logical GLSL450\n");
        if (ctx.has_storage_buf) {
            fprintf(out, "OpEntryPoint GLCompute %%%d \"main\" %%%d\n", entry_id, ctx.buf_var_id);
        } else {
            fprintf(out, "OpEntryPoint GLCompute %%%d \"main\"\n", entry_id);
        }
        fprintf(out, "OpExecutionMode %%%d LocalSize 64 1 1\n", entry_id);
        if (ctx.has_storage_buf) {
            fprintf(out, "OpDecorate %%%d ArrayStride 4\n", ctx.t_rt_arr_i32);
            fprintf(out, "OpDecorate %%%d BufferBlock\n", ctx.t_buf_struct);
            fprintf(out, "OpMemberDecorate %%%d 0 Offset 0\n", ctx.t_buf_struct);
            fprintf(out, "OpDecorate %%%d DescriptorSet 0\n", ctx.buf_var_id);
            fprintf(out, "OpDecorate %%%d Binding 0\n", ctx.buf_var_id);
        }
        fprintf(out, "%%%d = OpTypeVoid\n", ctx.t_void);
        fprintf(out, "%%%d = OpTypeInt 32 1\n", ctx.t_i32);
        fprintf(out, "%%%d = OpTypeFloat 32\n", ctx.t_f32);
        fprintf(out, "%%%d = OpTypeVector %%%d 4\n", ctx.t_vec4_f32, ctx.t_f32);
        fprintf(out, "%%%d = OpTypeBool\n", ctx.t_bool);
        fprintf(out, "%%%d = OpTypeFunction %%%d\n", ctx.t_fn_void, ctx.t_void);
        if (ctx.has_storage_buf) {
            fprintf(out, "%%%d = OpTypeRuntimeArray %%%d\n", ctx.t_rt_arr_i32, ctx.t_i32);
            fprintf(out, "%%%d = OpTypeStruct %%%d\n", ctx.t_buf_struct, ctx.t_rt_arr_i32);
            fprintf(out, "%%%d = OpTypePointer StorageBuffer %%%d\n", ctx.t_ptr_buf_i32, ctx.t_i32);
            fprintf(out, "%%%d = OpTypePointer StorageBuffer %%%d\n", ctx.t_ptr_storage_buf, ctx.t_buf_struct);
            fprintf(out, "%%%d = OpVariable %%%d StorageBuffer\n", ctx.buf_var_id, ctx.t_ptr_storage_buf);
        }
        int lbl = SpvId(&ctx);
        fprintf(out, "; aksmir SSA lowered: %d function(s)\n", mir ? mir->func_count : 0);
        fprintf(out, "%%%d = OpFunction %%%d None %%%d\n", entry_id, ctx.t_void, ctx.t_fn_void);
        if (mir_kernel && SpvEmitMIRFunc(&ctx, mir_kernel, lbl)) {
            /* emitted from aksmir CFG */
        } else {
            fprintf(out, "%%%d = OpLabel\n", lbl);
            EmitSpvStmt(&ctx, (kernel && (kernel->type == NFNDECL || kernel->type == NGPUFN)) ? kernel->fn.body : program);
            fprintf(out, "OpReturn\n");
        }
        fprintf(out, "OpFunctionEnd\n");
        MIRFreeModule(mir);
        fclose(out);
        return 1;
    }

    /* Binary SPIR-V 1.3 stream emission */
    uint32_t cap_shader = 1; /* Shader */
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_CAPABILITY, &cap_shader, 1);
    uint32_t mem_ops[2] = { 0 /* Logical */, 1 /* GLSL450 */ };
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_MEMORY_MODEL, mem_ops, 2);

    /* OpEntryPoint GLCompute (5), %entry_id, "main", [interfaces] */
    uint32_t ep_wc = (uint32_t)(3 + 2 + (ctx.has_storage_buf ? 1 : 0)); /* "main\0" = 2 words (5 bytes) */
    PushWord(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, (ep_wc << 16) | SPV_OP_ENTRY_POINT);
    PushWord(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, 5 /* GLCompute */);
    PushWord(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, (uint32_t)entry_id);
    EmitBinStr(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, "main");
    if (ctx.has_storage_buf) PushWord(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, (uint32_t)ctx.buf_var_id);

    uint32_t em_ops[5] = { (uint32_t)entry_id, 17 /* LocalSize */, 64, 1, 1 };
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_EXECUTION_MODE, em_ops, 5);

    if (ctx.has_storage_buf) {
        uint32_t d1[3] = { (uint32_t)ctx.t_rt_arr_i32, 6 /* ArrayStride */, 4 };
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_DECORATE, d1, 3);
        uint32_t d2[2] = { (uint32_t)ctx.t_buf_struct, 3 /* BufferBlock */ };
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_DECORATE, d2, 2);
        uint32_t md[4] = { (uint32_t)ctx.t_buf_struct, 0, 35 /* Offset */, 0 };
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_MEMBER_DECORATE, md, 4);
        uint32_t d3[3] = { (uint32_t)ctx.buf_var_id, 34 /* DescriptorSet */, 0 };
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_DECORATE, d3, 3);
        uint32_t d4[3] = { (uint32_t)ctx.buf_var_id, 33 /* Binding */, 0 };
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_DECORATE, d4, 3);
    }

    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_VOID, (uint32_t[]){ (uint32_t)ctx.t_void }, 1);
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_INT, (uint32_t[]){ (uint32_t)ctx.t_i32, 32, 1 }, 3);
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_FLOAT, (uint32_t[]){ (uint32_t)ctx.t_f32, 32 }, 2);
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_VECTOR, (uint32_t[]){ (uint32_t)ctx.t_vec4_f32, (uint32_t)ctx.t_f32, 4 }, 3);
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_BOOL, (uint32_t[]){ (uint32_t)ctx.t_bool }, 1);
    EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_FUNCTION, (uint32_t[]){ (uint32_t)ctx.t_fn_void, (uint32_t)ctx.t_void }, 2);
    if (ctx.has_storage_buf) {
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_RUNTIME_ARRAY, (uint32_t[]){ (uint32_t)ctx.t_rt_arr_i32, (uint32_t)ctx.t_i32 }, 2);
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_STRUCT, (uint32_t[]){ (uint32_t)ctx.t_buf_struct, (uint32_t)ctx.t_rt_arr_i32 }, 2);
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_POINTER, (uint32_t[]){ (uint32_t)ctx.t_ptr_buf_i32, 12 /* StorageBuffer */, (uint32_t)ctx.t_i32 }, 3);
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_TYPE_POINTER, (uint32_t[]){ (uint32_t)ctx.t_ptr_storage_buf, 12, (uint32_t)ctx.t_buf_struct }, 3);
        EmitBinOpWords(&ctx.hdr_words, &ctx.hdr_count, &ctx.hdr_cap, SPV_OP_VARIABLE, (uint32_t[]){ (uint32_t)ctx.t_ptr_storage_buf, (uint32_t)ctx.buf_var_id, 12 }, 3);
    }

    int lbl = SpvId(&ctx);
    EmitBinOpWords(&ctx.fn_words, &ctx.fn_count, &ctx.fn_cap, SPV_OP_FUNCTION, (uint32_t[]){ (uint32_t)ctx.t_void, (uint32_t)entry_id, 0, (uint32_t)ctx.t_fn_void }, 4);
    if (mir_kernel && SpvEmitMIRFunc(&ctx, mir_kernel, lbl)) {
        /* emitted from aksmir CFG */
    } else {
        EmitSpvLabel(&ctx, lbl);
        EmitSpvStmt(&ctx, (kernel && (kernel->type == NFNDECL || kernel->type == NGPUFN)) ? kernel->fn.body : program);
        EmitBinOpWords(&ctx.fn_words, &ctx.fn_count, &ctx.fn_cap, SPV_OP_RETURN, NULL, 0);
    }
    EmitBinOpWords(&ctx.fn_words, &ctx.fn_count, &ctx.fn_cap, SPV_OP_FUNCTION_END, NULL, 0);
    MIRFreeModule(mir);

    /* Write SPIR-V binary header (magic, version 1.3, generator, bound, schema) */
    uint32_t spv_hdr[5] = {
        0x07230203u,
        0x00010300u,
        0x00000000u,
        (uint32_t)ctx.next_id,
        0x00000000u
    };
    fwrite(spv_hdr, sizeof(uint32_t), 5, out);
    if (ctx.hdr_count > 0) fwrite(ctx.hdr_words, sizeof(uint32_t), ctx.hdr_count, out);
    if (ctx.fn_count > 0) fwrite(ctx.fn_words, sizeof(uint32_t), ctx.fn_count, out);
    free(ctx.hdr_words);
    free(ctx.fn_words);
    fclose(out);
    return 1;
}
