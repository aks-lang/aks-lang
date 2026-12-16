// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Static llvm ir emitter.
// Emits native-type LLVM IR from a typer-annotated AST.
// No AKSValue tags, no valtype() dispatch, no valadd/valsub calls.
// Includes bounds check elision and async continuation-passing style (CPS) transforms.
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "staticcodegen.h"
#include "aksmir.h"
#include "compiler.h"
#include "ast.h"
#include "typer.h"
#include "diagnostic.h"
#include "pkg.h"
#include "bind.h"
#include "parser.h"

/* Global static mode flags */
int gStaticMode = 0;
int gDebugBuild = 1; /* 1 = debug (bounds/overflow checks), 0 = release */

/* Performance helpers */
/* Returns arithmetic flags for integer ops: nsw+nuw in release, empty in debug */
static const char *IntArithFlags(void) {
    return gDebugBuild ? "" : " nsw";
}
/* Returns fast-math flags for float ops: fast in release, empty in debug */
static const char *FpArithFlags(void) {
    return gDebugBuild ? "" : " fast";
}

/* Forward declarations */
static const char *EmitExprLLVM(SCGCtx *ctx, Node *n, char *out_reg, int out_reg_len);
static void EmitStmt(SCGCtx *ctx, Node *n);
static void EmitFn(SCGCtx *ctx, Node *fn);
static void EmitModuleHeader(SCGCtx *ctx, const char *source_path);

/* LLVM type name from SType */

static const char *LLVMType(SType *t) {
    if (!t) return "i64";
    if (t->name[0]) {
        if (strcmp(t->name, "double") == 0 || strcmp(t->name, "float") == 0 || strcmp(t->name, "f64") == 0) return "double";
        if (strcmp(t->name, "f32") == 0) return "float";
        if (strcmp(t->name, "bool") == 0) return "i1";
        if (strcmp(t->name, "int") == 0 || strcmp(t->name, "i64") == 0 || strcmp(t->name, "long") == 0) return "i64";
        if (strcmp(t->name, "i32") == 0) return "i32";
        if (strcmp(t->name, "void") == 0) return "void";
    }
    switch (t->kind) {
        case STYPE_INT:    return "i64";
        case STYPE_FLOAT:  return "double";
        case STYPE_BOOL:   return "i1";
        case STYPE_VOID:   return "void";
        case STYPE_NEVER:  return "void";
        case STYPE_STR:    return "i8*";
        case STYPE_PTR:    return "i8*";
        case STYPE_REF:    return "i64*";
        case STYPE_MUTREF: return "i64*";
        case STYPE_ARRAY:  return "i64*";
        case STYPE_STRUCT: return "i8*";
        case STYPE_TUPLE:  return "i8*";
        case STYPE_SIMD: {
            static char bufs[4][32];
            static int buf_idx = 0;
            char *buf = bufs[buf_idx++ & 3];
            if (strncmp(t->name, "f32x", 4) == 0) { snprintf(buf, 32, "<%s x float>",  t->name + 4); return buf; }
            if (strncmp(t->name, "i32x", 4) == 0) { snprintf(buf, 32, "<%s x i32>",    t->name + 4); return buf; }
            if (strncmp(t->name, "f64x", 4) == 0) { snprintf(buf, 32, "<%s x double>", t->name + 4); return buf; }
            return "i64";
        }
        default: return "i64";
    }
}

/* SSA helpers */
static int ScgTmp(SCGCtx *ctx) { return ctx->tmp++; }
static int ScgLbl(SCGCtx *ctx) { return ctx->label++; }

static void ScgAddStrDecl(SCGCtx *ctx, int id, const char *s) {
    if (!s) s = "";
    int slen = (int)strlen(s);
    size_t sz = (size_t)slen * 3 + 128;
    char *decl = (char *)malloc(sz);
    if (!decl) { ctx->had_error = 1; return; }
    int pos = snprintf(decl, sz, "@.str%d = private unnamed_addr constant [%d x i8] c\"",
                       id, slen + 1);
    for (int i = 0; i < slen && (size_t)(pos + 8) < sz; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\' || c == '"' || c < 32 || c >= 127) {
            pos += snprintf(decl + pos, sz - (size_t)pos, "\\%02X", c);
        } else {
            decl[pos++] = (char)c;
        }
    }
    snprintf(decl + pos, sz - (size_t)pos, "\\00\"");
    if (ctx->str_decl_count >= ctx->str_decl_cap) {
        int nc = ctx->str_decl_cap ? ctx->str_decl_cap * 2 : 32;
        char **na = (char **)realloc(ctx->str_decls, (size_t)nc * sizeof(char *));
        if (!na) { free(decl); ctx->had_error = 1; return; }
        ctx->str_decls = na;
        ctx->str_decl_cap = nc;
    }
    ctx->str_decls[ctx->str_decl_count++] = decl;
}

static void ScgPushLoopMeta(SCGCtx *ctx, const char *meta) {
    if (!ctx || !meta) return;
    if (ctx->loop_meta_count >= ctx->loop_meta_cap) {
        int nc = ctx->loop_meta_cap ? ctx->loop_meta_cap * 2 : 64;
        char **na = (char **)realloc(ctx->loop_metas, (size_t)nc * sizeof(char *));
        if (!na) { ctx->had_error = 1; return; }
        ctx->loop_metas = na;
        ctx->loop_meta_cap = nc;
    }
    size_t mlen = strlen(meta) + 1;
    char *cp = (char *)malloc(mlen);
    if (!cp) { ctx->had_error = 1; return; }
    memcpy(cp, meta, mlen);
    ctx->loop_metas[ctx->loop_meta_count++] = cp;
}

static const char *EmitIncDec(SCGCtx *ctx, Node *n, char *out_reg, int out_reg_len, int is_inc, int is_prefix) {
    if (!n) { snprintf(out_reg, out_reg_len, "0"); return "i64"; }
    Node *expr = n->incdec.expr;
    if (!expr) { snprintf(out_reg, out_reg_len, "0"); return "i64"; }
    if (expr->type == NIDENT && expr->sval) {
        int slot = -1;
        for (int i = 0; i < ctx->slot_count; i++) {
            if (strcmp(ctx->slot_names[i], expr->sval) == 0) { slot = i; break; }
        }
        if (slot >= 0) {
            const char *slt = ctx->slot_llvm_types[slot][0] ? ctx->slot_llvm_types[slot] :
                              ((ctx->slot_types[slot] == STYPE_FLOAT) ? "double" : "i64");
            int old_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = load %s, %s* %%slot%d, align 8\n", old_id, slt, slt, slot);
            int new_id = ScgTmp(ctx);
            if (strcmp(slt, "double") == 0) {
                fprintf(ctx->out, "  %%%d = %s%s double %%%d, 1.0\n",
                        new_id, is_inc ? "fadd" : "fsub", FpArithFlags(), old_id);
            } else {
                fprintf(ctx->out, "  %%%d = %s%s i64 %%%d, 1\n",
                        new_id, is_inc ? "add" : "sub", IntArithFlags(), old_id);
            }
            fprintf(ctx->out, "  store %s %%%d, %s* %%slot%d, align 8\n", slt, new_id, slt, slot);
            int ret_id = is_prefix ? new_id : old_id;
            snprintf(out_reg, out_reg_len, "%%%d", ret_id);
            return slt;
        } else {
            int old_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = load i64, i64* @glb_%s, align 8\n", old_id, expr->sval);
            int new_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = %s%s i64 %%%d, 1\n",
                    new_id, is_inc ? "add" : "sub", IntArithFlags(), old_id);
            fprintf(ctx->out, "  store i64 %%%d, i64* @glb_%s, align 8\n", new_id, expr->sval);
            int ret_id = is_prefix ? new_id : old_id;
            snprintf(out_reg, out_reg_len, "%%%d", ret_id);
            return "i64";
        }
    } else if (expr->type == NINDEX) {
        char arr_reg[64], idx_reg[64];
        const char *arr_lt = EmitExprLLVM(ctx, expr->index.arr, arr_reg, sizeof(arr_reg));
        EmitExprLLVM(ctx, expr->index.idx, idx_reg, sizeof(idx_reg));
        int is_f = (strstr(arr_lt, "double") != NULL ||
                    (expr->stype && expr->stype->kind == STYPE_FLOAT));
        const char *elem_lt = is_f ? "double" : "i64";
        int gep_id = ScgTmp(ctx);
        fprintf(ctx->out, "  %%%d = getelementptr inbounds %s, %s* %s, i64 %s\n",
                gep_id, elem_lt, elem_lt, arr_reg, idx_reg);
        int old_id = ScgTmp(ctx);
        fprintf(ctx->out, "  %%%d = load %s, %s* %%%d, align 8\n", old_id, elem_lt, elem_lt, gep_id);
        int new_id = ScgTmp(ctx);
        if (is_f) {
            fprintf(ctx->out, "  %%%d = %s%s double %%%d, 1.0\n",
                    new_id, is_inc ? "fadd" : "fsub", FpArithFlags(), old_id);
        } else {
            fprintf(ctx->out, "  %%%d = %s%s i64 %%%d, 1\n",
                    new_id, is_inc ? "add" : "sub", IntArithFlags(), old_id);
        }
        fprintf(ctx->out, "  store %s %%%d, %s* %%%d, align 8\n", elem_lt, new_id, elem_lt, gep_id);
        int ret_id = is_prefix ? new_id : old_id;
        snprintf(out_reg, out_reg_len, "%%%d", ret_id);
        return elem_lt;
    }
    snprintf(out_reg, out_reg_len, "0");
    return "i64";
}

static void ScgRegisterFnSig(SCGCtx *ctx, Node *fn) {
    if (!ctx || !fn || fn->type != NFNDECL || !fn->fn.name) return;
    for (int i = 0; i < ctx->fn_sig_count; i++) {
        if (strcmp(ctx->fn_sigs[i].name, fn->fn.name) == 0) return;
    }
    if (ctx->fn_sig_count >= ctx->fn_sig_cap) {
        int nc = ctx->fn_sig_cap ? ctx->fn_sig_cap * 2 : 64;
        ScgFnSig *na = (ScgFnSig *)realloc(ctx->fn_sigs, (size_t)nc * sizeof(ScgFnSig));
        if (!na) { ctx->had_error = 1; return; }
        ctx->fn_sigs = na;
        ctx->fn_sig_cap = nc;
    }
    ScgFnSig *sig = &ctx->fn_sigs[ctx->fn_sig_count++];
    memset(sig, 0, sizeof(*sig));
    snprintf(sig->name, sizeof(sig->name), "%s", fn->fn.name);
    SType *ret_t = fn->fn.ret
        ? TyperResolveName(ctx->comp, fn->fn.ret)
        : ((fn->stype && fn->stype->kind == STYPE_FN && fn->stype->ret && fn->stype->ret->kind != STYPE_UNKNOWN)
            ? fn->stype->ret
            : StypeInternGet(ctx->comp, STYPE_VOID, "void"));
    snprintf(sig->ret_type, sizeof(sig->ret_type), "%s", LLVMType(ret_t));
    if (fn->fn.pc > 64) ctx->had_error = 1;
    sig->param_count = fn->fn.pc < 64 ? fn->fn.pc : 64;
    for (int i = 0; i < sig->param_count; i++) {
        const char *pt = "i64";
        SType *ps_t = NULL;
        if (fn->fn.ptypes && fn->fn.ptypes[i]) {
            ps_t = TyperResolveName(ctx->comp, fn->fn.ptypes[i]);
        }
        if (!ps_t && fn->stype && fn->stype->kind == STYPE_FN && i < fn->stype->param_count) {
            ps_t = fn->stype->params[i];
        }
        if (ps_t) {
            pt = LLVMType(ps_t);
        }
        strncpy(sig->param_types[i], pt, sizeof(sig->param_types[i]) - 1);
    }
}

static ScgFnSig *ScgLookupFnSig(SCGCtx *ctx, const char *name) {
    if (!ctx || !name) return NULL;
    for (int i = 0; i < ctx->fn_sig_count; i++) {
        if (strcmp(ctx->fn_sigs[i].name, name) == 0) return &ctx->fn_sigs[i];
    }
    return NULL;
}

static void ScgRegisterStruct(SCGCtx *ctx, Node *st) {
    if (!ctx || !st || st->type != NSTRUCTDECL || !st->strct.name) return;
    for (int i = 0; i < ctx->struct_count; i++) {
        if (strcmp(ctx->structs[i].name, st->strct.name) == 0) return;
    }
    if (ctx->struct_count >= ctx->struct_cap) {
        int nc = ctx->struct_cap ? ctx->struct_cap * 2 : 32;
        ScgStructDef *na = (ScgStructDef *)realloc(ctx->structs, (size_t)nc * sizeof(ScgStructDef));
        if (!na) { ctx->had_error = 1; return; }
        ctx->structs = na;
        ctx->struct_cap = nc;
    }
    ScgStructDef *sd = &ctx->structs[ctx->struct_count++];
    memset(sd, 0, sizeof(*sd));
    strncpy(sd->name, st->strct.name, sizeof(sd->name) - 1);
    sd->fc = st->strct.fc < 32 ? st->strct.fc : 32;
    for (int i = 0; i < sd->fc; i++) {
        if (st->strct.fnames && st->strct.fnames[i]) {
            strncpy(sd->fnames[i], st->strct.fnames[i], sizeof(sd->fnames[i]) - 1);
        }
        const char *flt = "i64";
        if (st->strct.ftypes && st->strct.ftypes[i]) {
            SType *ft = TyperResolveName(ctx->comp, st->strct.ftypes[i]);
            if (ft) flt = LLVMType(ft);
        }
        strncpy(sd->ftypes[i], flt, sizeof(sd->ftypes[i]) - 1);
    }
}

static ScgStructDef *ScgLookupStruct(SCGCtx *ctx, const char *name) {
    if (!ctx || !name) return NULL;
    for (int i = 0; i < ctx->struct_count; i++) {
        if (strcmp(ctx->structs[i].name, name) == 0) return &ctx->structs[i];
    }
    return NULL;
}

static void ScgCoerceValueLLVM(SCGCtx *ctx, const char *reg, const char *from_lt, const char *to_lt, char *out, int out_len) {
    if (!from_lt) from_lt = "i64";
    if (!to_lt) to_lt = "i64";
    if (strcmp(from_lt, to_lt) == 0) {
        snprintf(out, out_len, "%s", reg);
        return;
    }
    int id = ScgTmp(ctx);
    if (strcmp(to_lt, "double") == 0) {
        if (strcmp(from_lt, "i1") == 0) fprintf(ctx->out, "  %%%d = uitofp i1 %s to double\n", id, reg);
        else if (strcmp(from_lt, "float") == 0) fprintf(ctx->out, "  %%%d = fpext float %s to double\n", id, reg);
        else fprintf(ctx->out, "  %%%d = sitofp %s %s to double\n", id, from_lt, reg);
    } else if (strcmp(to_lt, "float") == 0) {
        if (strcmp(from_lt, "double") == 0) fprintf(ctx->out, "  %%%d = fptrunc double %s to float\n", id, reg);
        else fprintf(ctx->out, "  %%%d = sitofp %s %s to float\n", id, from_lt, reg);
    } else if (strcmp(to_lt, "i1") == 0) {
        if (strcmp(from_lt, "double") == 0 || strcmp(from_lt, "float") == 0)
            fprintf(ctx->out, "  %%%d = fcmp une %s %s, 0.0\n", id, from_lt, reg);
        else if (strchr(from_lt, '*') != NULL)
            fprintf(ctx->out, "  %%%d = icmp ne %s %s, null\n", id, from_lt, reg);
        else
            fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", id, from_lt, reg);
    } else if (strchr(to_lt, '*') != NULL) {
        if (strchr(from_lt, '*') != NULL)
            fprintf(ctx->out, "  %%%d = bitcast %s %s to %s\n", id, from_lt, reg, to_lt);
        else
            fprintf(ctx->out, "  %%%d = inttoptr %s %s to %s\n", id, from_lt, reg, to_lt);
    } else if (strcmp(to_lt, "i32") == 0) {
        if (strcmp(from_lt, "i64") == 0) fprintf(ctx->out, "  %%%d = trunc i64 %s to i32\n", id, reg);
        else if (strcmp(from_lt, "i1") == 0) fprintf(ctx->out, "  %%%d = zext i1 %s to i32\n", id, reg);
        else if (strcmp(from_lt, "double") == 0 || strcmp(from_lt, "float") == 0) fprintf(ctx->out, "  %%%d = fptosi %s %s to i32\n", id, from_lt, reg);
        else if (strchr(from_lt, '*') != NULL) fprintf(ctx->out, "  %%%d = ptrtoint %s %s to i32\n", id, from_lt, reg);
        else { snprintf(out, out_len, "%s", reg); return; }
    } else {
        /* target is i64 */
        if (strcmp(from_lt, "double") == 0 || strcmp(from_lt, "float") == 0)
            fprintf(ctx->out, "  %%%d = fptosi %s %s to i64\n", id, from_lt, reg);
        else if (strcmp(from_lt, "i1") == 0)
            fprintf(ctx->out, "  %%%d = zext i1 %s to i64\n", id, reg);
        else if (strcmp(from_lt, "i32") == 0)
            fprintf(ctx->out, "  %%%d = sext i32 %s to i64\n", id, reg);
        else if (strchr(from_lt, '*') != NULL)
            fprintf(ctx->out, "  %%%d = ptrtoint %s %s to i64\n", id, from_lt, reg);
        else {
            snprintf(out, out_len, "%s", reg);
            return;
        }
    }
    snprintf(out, out_len, "%%%d", id);
}

/* Expression emitter */

static const char *EmitExprLLVM(SCGCtx *ctx, Node *n, char *out_reg, int out_reg_len) {
    if (!n) { strncpy(out_reg, "0", out_reg_len - 1); return "i64"; }

    SType *t = n->stype;
    const char *lt = LLVMType(t);

    switch (n->type) {
        case NINC:
            return EmitIncDec(ctx, n, out_reg, out_reg_len, 1, 1);
        case NDEC:
            return EmitIncDec(ctx, n, out_reg, out_reg_len, 0, 1);
        case NCHAINEDCMP: {
            int count = n->chainedcmp.count;
            if (count < 2) { snprintf(out_reg, out_reg_len, "1"); return "i1"; }
            char prev_reg[64];
            const char *prev_lt = EmitExprLLVM(ctx, n->chainedcmp.exprs[0], prev_reg, sizeof(prev_reg));
            char accum_reg[64] = "";
            for (int i = 0; i < count - 1; i++) {
                char next_reg[64];
                const char *next_lt = EmitExprLLVM(ctx, n->chainedcmp.exprs[i + 1], next_reg, sizeof(next_reg));
                const char *op = n->chainedcmp.ops[i] ? n->chainedcmp.ops[i] : "<";
                int is_f = (strcmp(prev_lt, "double") == 0 || strcmp(next_lt, "double") == 0);
                int cmp_id = ScgTmp(ctx);
                if (is_f) {
                    if (strcmp(prev_lt, "i64") == 0) {
                        int cvt = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, prev_reg);
                        snprintf(prev_reg, sizeof(prev_reg), "%%%d", cvt);
                    }
                    if (strcmp(next_lt, "i64") == 0) {
                        int cvt = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, next_reg);
                        snprintf(next_reg, sizeof(next_reg), "%%%d", cvt);
                    }
                    const char *fcmp = "olt";
                    if (strcmp(op, "==") == 0)      fcmp = "oeq";
                    else if (strcmp(op, "!=") == 0) fcmp = "une";
                    else if (strcmp(op, "<") == 0)  fcmp = "olt";
                    else if (strcmp(op, ">") == 0)  fcmp = "ogt";
                    else if (strcmp(op, "<=") == 0) fcmp = "ole";
                    else if (strcmp(op, ">=") == 0) fcmp = "oge";
                    fprintf(ctx->out, "  %%%d = fcmp %s double %s, %s\n", cmp_id, fcmp, prev_reg, next_reg);
                } else {
                    const char *icmp = "slt";
                    if (strcmp(op, "==") == 0)      icmp = "eq";
                    else if (strcmp(op, "!=") == 0) icmp = "ne";
                    else if (strcmp(op, "<") == 0)  icmp = "slt";
                    else if (strcmp(op, ">") == 0)  icmp = "sgt";
                    else if (strcmp(op, "<=") == 0) icmp = "sle";
                    else if (strcmp(op, ">=") == 0) icmp = "sge";
                    fprintf(ctx->out, "  %%%d = icmp %s i64 %s, %s\n", cmp_id, icmp, prev_reg, next_reg);
                }
                if (i == 0) {
                    snprintf(accum_reg, sizeof(accum_reg), "%%%d", cmp_id);
                } else {
                    int and_id = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = and i1 %s, %%%d\n", and_id, accum_reg, cmp_id);
                    snprintf(accum_reg, sizeof(accum_reg), "%%%d", and_id);
                }
                snprintf(prev_reg, sizeof(prev_reg), "%s", next_reg);
                prev_lt = next_lt;
            }
            snprintf(out_reg, out_reg_len, "%s", accum_reg);
            return "i1";
        }
        case NINT: {
            snprintf(out_reg, out_reg_len, "%lld", (long long)n->ival);
            return "i64";
        }
        case NFLOAT: {
            union { double d; uint64_t u; } u; u.d = n->fval;
            snprintf(out_reg, out_reg_len, "0x%llX", (unsigned long long)u.u);
            return "double";
        }
        case NBOOL: {
            snprintf(out_reg, out_reg_len, "%d", n->ival ? 1 : 0);
            return "i1";
        }
        case NSTR: {
            int id = ScgTmp(ctx);
            int gep_id = ScgTmp(ctx);
            int slen = n->sval ? (int)strlen(n->sval) : 0;
            ScgAddStrDecl(ctx, id, n->sval ? n->sval : "");
            fprintf(ctx->out, "  %%%d = getelementptr inbounds [%d x i8], [%d x i8]* @.str%d, i64 0, i64 0\n",
                    gep_id, slen + 1, slen + 1, id);
            snprintf(out_reg, out_reg_len, "%%%d", gep_id);
            return "i8*";
        }
        case NIDENT: {
            int slot = -1;
            for (int i = 0; i < ctx->slot_count; i++) {
                if (strcmp(ctx->slot_names[i], n->sval) == 0) { slot = i; break; }
            }
            if (slot >= 0) {
                const char *slt = ctx->slot_llvm_types[slot][0] ? ctx->slot_llvm_types[slot] :
                                  ((ctx->slot_types[slot] == STYPE_FLOAT) ? "double" :
                                   (ctx->slot_types[slot] == STYPE_BOOL) ? "i1" :
                                   (ctx->slot_types[slot] == STYPE_STR) ? "i8*" :
                                   (ctx->slot_types[slot] == STYPE_INT) ? "i64" :
                                   (lt ? lt : "i64"));
                int id = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = load %s, %s* %%slot%d, align 8\n", id, slt, slt, slot);
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return slt;
            }
            int id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = load %s, %s* @glb_%s, align 8\n", id, lt, lt,
                    n->sval ? n->sval : "unknown");
            snprintf(out_reg, out_reg_len, "%%%d", id);
            return lt;
        }
        case NASSIGN: {
            EmitStmt(ctx, n);
            if (n->assign.target && n->assign.target->type == NIDENT && n->assign.target->sval) {
                return EmitExprLLVM(ctx, n->assign.target, out_reg, out_reg_len);
            }
            snprintf(out_reg, out_reg_len, "0");
            return "i64";
        }
        case NBINOP: {
            char la[64], ra[64];
            const char *llt = EmitExprLLVM(ctx, n->binop.left,  la, sizeof(la));
            const char *rlt = EmitExprLLVM(ctx, n->binop.right, ra, sizeof(ra));
            const char *op  = n->binop.op ? n->binop.op : "+";
            int id = ScgTmp(ctx);

            if ((t && t->kind == STYPE_SIMD) ||
                (n->binop.left && n->binop.left->stype && n->binop.left->stype->kind == STYPE_SIMD)) {
                const char *simd_t = LLVMType(t ? t : n->binop.left->stype);
                if (strstr(simd_t, "float")) {
                    if (!strcmp(op, "+"))      fprintf(ctx->out, "  %%%d = fadd%s %s %s, %s\n", id, FpArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, "-")) fprintf(ctx->out, "  %%%d = fsub%s %s %s, %s\n", id, FpArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, "*")) fprintf(ctx->out, "  %%%d = fmul%s %s %s, %s\n", id, FpArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, "/")) fprintf(ctx->out, "  %%%d = fdiv%s %s %s, %s\n", id, FpArithFlags(), simd_t, la, ra);
                } else {
                    if (!strcmp(op, "+"))      fprintf(ctx->out, "  %%%d = add%s %s %s, %s\n", id, IntArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, "-")) fprintf(ctx->out, "  %%%d = sub%s %s %s, %s\n", id, IntArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, "*")) fprintf(ctx->out, "  %%%d = mul%s %s %s, %s\n", id, IntArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, "&"))  fprintf(ctx->out, "  %%%d = and %s %s, %s\n", id, simd_t, la, ra);
                    else if (!strcmp(op, "|"))  fprintf(ctx->out, "  %%%d = or %s %s, %s\n",  id, simd_t, la, ra);
                    else if (!strcmp(op, "^"))  fprintf(ctx->out, "  %%%d = xor %s %s, %s\n", id, simd_t, la, ra);
                    else if (!strcmp(op, "<<")) fprintf(ctx->out, "  %%%d = shl%s %s %s, %s\n",  id, IntArithFlags(), simd_t, la, ra);
                    else if (!strcmp(op, ">>")) fprintf(ctx->out, "  %%%d = ashr %s %s, %s\n", id, simd_t, la, ra);
                }
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return simd_t;
            }

            int is_float = (strcmp(llt, "double") == 0 || strcmp(rlt, "double") == 0 ||
                            (t && t->kind == STYPE_FLOAT) ||
                            (n->binop.left && n->binop.left->stype && n->binop.left->stype->kind == STYPE_FLOAT) ||
                            (n->binop.right && n->binop.right->stype && n->binop.right->stype->kind == STYPE_FLOAT));
            if (is_float) {
                if (strcmp(llt, "i64") == 0) {
                    int cvt = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, la);
                    snprintf(la, sizeof(la), "%%%d", cvt);
                    llt = "double";
                }
                if (strcmp(rlt, "i64") == 0) {
                    int cvt = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, ra);
                    snprintf(ra, sizeof(ra), "%%%d", cvt);
                    rlt = "double";
                }
                if (strcmp(op, "+") == 0) {
                    fprintf(ctx->out, "  %%%d = fadd%s double %s, %s\n", id, FpArithFlags(), la, ra);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "double";
                } else if (strcmp(op, "-") == 0) {
                    fprintf(ctx->out, "  %%%d = fsub%s double %s, %s\n", id, FpArithFlags(), la, ra);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "double";
                } else if (strcmp(op, "*") == 0) {
                    fprintf(ctx->out, "  %%%d = fmul%s double %s, %s\n", id, FpArithFlags(), la, ra);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "double";
                } else if (strcmp(op, "/") == 0) {
                    fprintf(ctx->out, "  %%%d = fdiv%s double %s, %s\n", id, FpArithFlags(), la, ra);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "double";
                } else {
                    const char *fcmp = "oeq";
                    if (strcmp(op, "==") == 0)      fcmp = "oeq";
                    else if (strcmp(op, "!=") == 0) fcmp = "une";
                    else if (strcmp(op, "<") == 0)  fcmp = "olt";
                    else if (strcmp(op, ">") == 0)  fcmp = "ogt";
                    else if (strcmp(op, "<=") == 0) fcmp = "ole";
                    else if (strcmp(op, ">=") == 0) fcmp = "oge";
                    fprintf(ctx->out, "  %%%d = fcmp %s double %s, %s\n", id, fcmp, la, ra);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "i1";
                }
            }

            if ((strcmp(llt, "i1") == 0 && strcmp(rlt, "i1") == 0) ||
                strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                if (strcmp(llt, "i1") != 0) {
                    int cvt = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", cvt, llt, la);
                    snprintf(la, sizeof(la), "%%%d", cvt);
                }
                if (strcmp(rlt, "i1") != 0) {
                    int cvt = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", cvt, rlt, ra);
                    snprintf(ra, sizeof(ra), "%%%d", cvt);
                }
                if (strcmp(op, "&&") == 0)      fprintf(ctx->out, "  %%%d = and i1 %s, %s\n", id, la, ra);
                else if (strcmp(op, "||") == 0) fprintf(ctx->out, "  %%%d = or i1 %s, %s\n",  id, la, ra);
                else if (strcmp(op, "==") == 0) fprintf(ctx->out, "  %%%d = icmp eq i1 %s, %s\n", id, la, ra);
                else if (strcmp(op, "!=") == 0) fprintf(ctx->out, "  %%%d = icmp ne i1 %s, %s\n", id, la, ra);
                else                            fprintf(ctx->out, "  %%%d = xor i1 %s, %s\n",  id, la, ra);
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return "i1";
            }

            if (strcmp(llt, "i1") == 0) {
                int z = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = zext i1 %s to i64\n", z, la);
                snprintf(la, sizeof(la), "%%%d", z);
                llt = "i64";
            }
            if (strcmp(rlt, "i1") == 0) {
                int z = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = zext i1 %s to i64\n", z, ra);
                snprintf(ra, sizeof(ra), "%%%d", z);
                rlt = "i64";
            }

            if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
                strcmp(op, "<") == 0  || strcmp(op, ">") == 0  ||
                strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0) {
                const char *icmp = "eq";
                if (strcmp(op, "==") == 0)      icmp = "eq";
                else if (strcmp(op, "!=") == 0) icmp = "ne";
                else if (strcmp(op, "<") == 0)  icmp = "slt";
                else if (strcmp(op, ">") == 0)  icmp = "sgt";
                else if (strcmp(op, "<=") == 0) icmp = "sle";
                else if (strcmp(op, ">=") == 0) icmp = "sge";
                fprintf(ctx->out, "  %%%d = icmp %s i64 %s, %s\n", id, icmp, la, ra);
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return "i1";
            }

            if (strcmp(op, "+") == 0) {
                if (gDebugBuild) {
                    int ov = ScgTmp(ctx), res = ScgTmp(ctx), ok = ScgTmp(ctx);
                    int ok_lbl = ScgLbl(ctx), panic_lbl = ScgLbl(ctx);
                    fprintf(ctx->out, "  %%%d = call {i64, i1} @llvm.sadd.with.overflow.i64(i64 %s, i64 %s)\n",
                            ov, la, ra);
                    fprintf(ctx->out, "  %%%d = extractvalue {i64, i1} %%%d, 0\n", res, ov);
                    fprintf(ctx->out, "  %%%d = extractvalue {i64, i1} %%%d, 1\n", ok, ov);
                    fprintf(ctx->out, "  br i1 %%%d, label %%overflow%d, label %%ok%d\n", ok, panic_lbl, ok_lbl);
                    fprintf(ctx->out, "overflow%d:\n", panic_lbl);
                    fprintf(ctx->out, "  call void @aksrt_panic(i8* getelementptr ([17 x i8], [17 x i8]* @.overflow_msg, i64 0, i64 0))\n");
                    fprintf(ctx->out, "  unreachable\n");
                    fprintf(ctx->out, "ok%d:\n", ok_lbl);
                    snprintf(out_reg, out_reg_len, "%%%d", res);
                    return "i64";
                } else {
                    fprintf(ctx->out, "  %%%d = add%s i64 %s, %s\n", id, IntArithFlags(), la, ra);
                }
            } else if (strcmp(op, "-") == 0) {
                if (gDebugBuild) {
                    int ov = ScgTmp(ctx), res = ScgTmp(ctx), ok = ScgTmp(ctx);
                    int ok_lbl = ScgLbl(ctx), panic_lbl = ScgLbl(ctx);
                    fprintf(ctx->out, "  %%%d = call {i64, i1} @llvm.ssub.with.overflow.i64(i64 %s, i64 %s)\n",
                            ov, la, ra);
                    fprintf(ctx->out, "  %%%d = extractvalue {i64, i1} %%%d, 0\n", res, ov);
                    fprintf(ctx->out, "  %%%d = extractvalue {i64, i1} %%%d, 1\n", ok, ov);
                    fprintf(ctx->out, "  br i1 %%%d, label %%overflow%d, label %%ok%d\n", ok, panic_lbl, ok_lbl);
                    fprintf(ctx->out, "overflow%d:\n", panic_lbl);
                    fprintf(ctx->out, "  call void @aksrt_panic(i8* getelementptr ([17 x i8], [17 x i8]* @.overflow_msg, i64 0, i64 0))\n");
                    fprintf(ctx->out, "  unreachable\n");
                    fprintf(ctx->out, "ok%d:\n", ok_lbl);
                    snprintf(out_reg, out_reg_len, "%%%d", res);
                    return "i64";
                } else {
                    fprintf(ctx->out, "  %%%d = sub%s i64 %s, %s\n", id, IntArithFlags(), la, ra);
                }
            } else if (strcmp(op, "*") == 0) {
                if (gDebugBuild) {
                    int ov = ScgTmp(ctx), res = ScgTmp(ctx), ok = ScgTmp(ctx);
                    int ok_lbl = ScgLbl(ctx), panic_lbl = ScgLbl(ctx);
                    fprintf(ctx->out, "  %%%d = call {i64, i1} @llvm.smul.with.overflow.i64(i64 %s, i64 %s)\n",
                            ov, la, ra);
                    fprintf(ctx->out, "  %%%d = extractvalue {i64, i1} %%%d, 0\n", res, ov);
                    fprintf(ctx->out, "  %%%d = extractvalue {i64, i1} %%%d, 1\n", ok, ov);
                    fprintf(ctx->out, "  br i1 %%%d, label %%overflow%d, label %%ok%d\n", ok, panic_lbl, ok_lbl);
                    fprintf(ctx->out, "overflow%d:\n", panic_lbl);
                    fprintf(ctx->out, "  call void @aksrt_panic(i8* getelementptr ([17 x i8], [17 x i8]* @.overflow_msg, i64 0, i64 0))\n");
                    fprintf(ctx->out, "  unreachable\n");
                    fprintf(ctx->out, "ok%d:\n", ok_lbl);
                    snprintf(out_reg, out_reg_len, "%%%d", res);
                    return "i64";
                } else {
                    fprintf(ctx->out, "  %%%d = mul%s i64 %s, %s\n", id, IntArithFlags(), la, ra);
                }
            } else if (strcmp(op, "/") == 0) {
                fprintf(ctx->out, "  %%%d = sdiv i64 %s, %s\n", id, la, ra);
            } else if (strcmp(op, "%") == 0) {
                fprintf(ctx->out, "  %%%d = srem i64 %s, %s\n", id, la, ra);
            } else if (strcmp(op, "&") == 0) {
                fprintf(ctx->out, "  %%%d = and i64 %s, %s\n",  id, la, ra);
            } else if (strcmp(op, "|") == 0) {
                fprintf(ctx->out, "  %%%d = or i64 %s, %s\n",   id, la, ra);
            } else if (strcmp(op, "^") == 0) {
                fprintf(ctx->out, "  %%%d = xor i64 %s, %s\n",  id, la, ra);
            } else if (strcmp(op, "<<") == 0) {
                fprintf(ctx->out, "  %%%d = shl i64 %s, %s\n",  id, la, ra);
            } else if (strcmp(op, ">>") == 0) {
                fprintf(ctx->out, "  %%%d = ashr i64 %s, %s\n", id, la, ra);
            } else {
                fprintf(ctx->out, "  %%%d = add i64 %s, %s\n", id, la, ra);
            }
            snprintf(out_reg, out_reg_len, "%%%d", id);
            return "i64";
        }
        case NUNOP: {
            char va[64];
            const char *vlt = EmitExprLLVM(ctx, n->unop.operand, va, sizeof(va));
            int id = ScgTmp(ctx);
            const char *op = n->unop.op;
            if (op && strcmp(op, "-") == 0) {
                if (vlt && strcmp(vlt, "double") == 0)
                    fprintf(ctx->out, "  %%%d = fneg%s double %s\n", id, FpArithFlags(), va);
                else
                    fprintf(ctx->out, "  %%%d = sub%s i64 0, %s\n", id, IntArithFlags(), va);
            } else if (op && strcmp(op, "!") == 0) {
                if (vlt && strcmp(vlt, "i1") == 0) {
                    fprintf(ctx->out, "  %%%d = xor i1 %s, 1\n", id, va);
                } else if (vlt && strcmp(vlt, "double") == 0) {
                    fprintf(ctx->out, "  %%%d = fcmp oeq double %s, 0.0\n", id, va);
                } else {
                    fprintf(ctx->out, "  %%%d = icmp eq %s %s, 0\n", id, vlt ? vlt : "i64", va);
                }
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return "i1";
            } else if (op && strcmp(op, "~") == 0) {
                char iv[64];
                ScgCoerceValueLLVM(ctx, va, vlt, "i64", iv, sizeof(iv));
                fprintf(ctx->out, "  %%%d = xor i64 %s, -1\n", id, iv);
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return "i64";
            } else if (op && strcmp(op, "*") == 0) {
                const char *elem_lt = (lt && strchr(lt, '*') == NULL) ? lt : "i64";
                char ptr_lt[32];
                snprintf(ptr_lt, sizeof(ptr_lt), "%s*", elem_lt);
                char p_reg[64];
                ScgCoerceValueLLVM(ctx, va, vlt, ptr_lt, p_reg, sizeof(p_reg));
                fprintf(ctx->out, "  %%%d = load %s, %s %s, align 8\n", id, elem_lt, ptr_lt, p_reg);
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return elem_lt;
            } else {
                fprintf(ctx->out, "  %%%d = add i64 %s, 0\n", id, va);
            }
            snprintf(out_reg, out_reg_len, "%%%d", id);
            return vlt;
        }
        case NCAST: {
            char va[64];
            const char *src_lt = EmitExprLLVM(ctx, n->cast.expr, va, sizeof(va));
            SType *dst_st = n->cast.targettype ? TyperResolveName(ctx->comp, n->cast.targettype) : NULL;
            const char *dst_lt = dst_st ? LLVMType(dst_st) : (lt ? lt : "i64");
            ScgCoerceValueLLVM(ctx, va, src_lt, dst_lt, out_reg, out_reg_len);
            return dst_lt;
        }
        case NTERNARY: {
            char cond_reg[64];
            const char *clt = EmitExprLLVM(ctx, n->ternary.cond, cond_reg, sizeof(cond_reg));
            char cond_i1[64];
            ScgCoerceValueLLVM(ctx, cond_reg, clt, "i1", cond_i1, sizeof(cond_i1));
            int then_l = ScgLbl(ctx), else_l = ScgLbl(ctx), end_l = ScgLbl(ctx);
            fprintf(ctx->out, "  br i1 %s, label %%tern_t%d, label %%tern_e%d\n", cond_i1, then_l, else_l);
            fprintf(ctx->out, "tern_t%d:\n", then_l);
            char tr[64], er[64];
            const char *tlt = EmitExprLLVM(ctx, n->ternary.tval, tr, sizeof(tr));
            fprintf(ctx->out, "  br label %%tern_tj%d\ntern_tj%d:\n  br label %%tern_end%d\n", then_l, then_l, end_l);
            fprintf(ctx->out, "tern_e%d:\n", else_l);
            const char *elt = EmitExprLLVM(ctx, n->ternary.fval, er, sizeof(er));
            if (strcmp(tlt, elt) != 0) {
                char coerced_er[64];
                ScgCoerceValueLLVM(ctx, er, elt, tlt, coerced_er, sizeof(coerced_er));
                snprintf(er, sizeof(er), "%s", coerced_er);
            }
            fprintf(ctx->out, "  br label %%tern_ej%d\ntern_ej%d:\n  br label %%tern_end%d\n", else_l, else_l, end_l);
            fprintf(ctx->out, "tern_end%d:\n", end_l);
            int phi_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = phi %s [ %s, %%tern_tj%d ], [ %s, %%tern_ej%d ]\n",
                    phi_id, tlt, tr, then_l, er, else_l);
            snprintf(out_reg, out_reg_len, "%%%d", phi_id);
            return tlt;
        }
        case NCALL: {
            char fname_buf[128] = "unknown_fn";
            if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
                snprintf(fname_buf, sizeof(fname_buf), "%s", n->call.callee->sval);
            }
            char arg_regs[32][64];
            const char *arg_types_arr[32];
            int argc = (n->call.argc < 32) ? n->call.argc : 32;
            for (int i = 0; i < argc; i++) {
                arg_types_arr[i] = EmitExprLLVM(ctx, n->call.args[i], arg_regs[i], 64);
            }
            if (strcmp(fname_buf, "println") == 0 || strcmp(fname_buf, "print") == 0) {
                for (int i = 0; i < argc; i++) {
                    if (strcmp(arg_types_arr[i], "i64") == 0)
                        fprintf(ctx->out, "  call void @aksrt_print_int(i64 %s)\n", arg_regs[i]);
                    else if (strcmp(arg_types_arr[i], "double") == 0)
                        fprintf(ctx->out, "  call void @aksrt_print_float(double %s)\n", arg_regs[i]);
                    else if (strcmp(arg_types_arr[i], "i1") == 0)
                        fprintf(ctx->out, "  call void @aksrt_print_bool(i1 %s)\n", arg_regs[i]);
                    else if (strcmp(arg_types_arr[i], "i8*") == 0) {
                        int p = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%%d = ptrtoint i8* %s to i64\n", p, arg_regs[i]);
                        fprintf(ctx->out, "  call void @aksrt_print_dyn(i64 %%%d)\n", p);
                    } else
                        fprintf(ctx->out, "  call void @aksrt_print_dyn(i64 %s)\n", arg_regs[i]);
                }
                snprintf(out_reg, out_reg_len, "0");
                return "void";
            }
            if (strcmp(fname_buf, "assert") == 0 && argc >= 1) {
                const char *creg = arg_regs[0];
                char ctmp[64];
                if (strcmp(arg_types_arr[0], "i1") != 0) {
                    int cid = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", cid, arg_types_arr[0], arg_regs[0]);
                    snprintf(ctmp, sizeof(ctmp), "%%%d", cid);
                    creg = ctmp;
                }
                int ok_l = ScgLbl(ctx), fail_l = ScgLbl(ctx);
                fprintf(ctx->out, "  br i1 %s, label %%ok%d, label %%fail%d\n", creg, ok_l, fail_l);
                fprintf(ctx->out, "fail%d:\n", fail_l);
                if (argc >= 2 && strcmp(arg_types_arr[1], "i8*") == 0)
                    fprintf(ctx->out, "  call void @aksrt_panic(i8* %s)\n", arg_regs[1]);
                else
                    fprintf(ctx->out, "  call void @aksrt_panic(i8* null)\n");
                fprintf(ctx->out, "  unreachable\n");
                fprintf(ctx->out, "ok%d:\n", ok_l);
                snprintf(out_reg, out_reg_len, "0");
                return "void";
            }
            if (strcmp(fname_buf, "sqrt") == 0 && argc == 1) {
                char a0[64];
                if (strcmp(arg_types_arr[0], "i64") == 0) {
                    int c = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", c, arg_regs[0]);
                    snprintf(a0, sizeof(a0), "%%%d", c);
                } else {
                    snprintf(a0, sizeof(a0), "%s", arg_regs[0]);
                }
                int id = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = call double @llvm.sqrt.f64(double %s)\n", id, a0);
                snprintf(out_reg, out_reg_len, "%%%d", id);
                return "double";
            }
            if ((strcmp(fname_buf, "abs") == 0 || strcmp(fname_buf, "fabs") == 0) && argc == 1) {
                int id = ScgTmp(ctx);
                if (strcmp(arg_types_arr[0], "double") == 0) {
                    fprintf(ctx->out, "  %%%d = call double @llvm.fabs.f64(double %s)\n", id, arg_regs[0]);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "double";
                } else {
                    int s = ScgTmp(ctx), c = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = ashr i64 %s, 63\n", s, arg_regs[0]);
                    fprintf(ctx->out, "  %%%d = add i64 %s, %%%d\n", c, arg_regs[0], s);
                    fprintf(ctx->out, "  %%%d = xor i64 %%%d, %%%d\n", id, c, s);
                    snprintf(out_reg, out_reg_len, "%%%d", id);
                    return "i64";
                }
            }
            ScgFnSig *sig = ScgLookupFnSig(ctx, fname_buf);
            const char *ret_lt = sig ? sig->ret_type : (lt ? lt : "i64");
            if (!sig && (!t || t->kind == STYPE_UNKNOWN)) {
                if (ctx->comp) {
                    for (int i = 0; i < ctx->comp->fncount; i++) {
                        if (strcmp(ctx->comp->fns[i]->name, fname_buf) == 0) {
                            SType *fr = TyperResolveName(ctx->comp, ctx->comp->fns[i]->rettype);
                            ret_lt = LLVMType(fr);
                            break;
                        }
                    }
                }
            }
            if (sig) {
                for (int i = 0; i < argc && i < sig->param_count; i++) {
                    const char *target_pt = sig->param_types[i];
                    if (target_pt && target_pt[0] && strcmp(arg_types_arr[i], target_pt) != 0) {
                        if (strcmp(target_pt, "i64") == 0) {
                            if (strcmp(arg_types_arr[i], "i1") == 0) {
                                int cvt = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%%d = zext i1 %s to i64\n", cvt, arg_regs[i]);
                                snprintf(arg_regs[i], 64, "%%%d", cvt);
                            } else if (strcmp(arg_types_arr[i], "double") == 0) {
                                int cvt = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%%d = fptosi double %s to i64\n", cvt, arg_regs[i]);
                                snprintf(arg_regs[i], 64, "%%%d", cvt);
                            } else if (strcmp(arg_types_arr[i], "i8*") == 0) {
                                int cvt = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%%d = ptrtoint i8* %s to i64\n", cvt, arg_regs[i]);
                                snprintf(arg_regs[i], 64, "%%%d", cvt);
                            }
                        } else if (strcmp(target_pt, "double") == 0) {
                            if (strcmp(arg_types_arr[i], "i64") == 0) {
                                int cvt = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, arg_regs[i]);
                                snprintf(arg_regs[i], 64, "%%%d", cvt);
                            }
                        } else if (strcmp(target_pt, "i1") == 0) {
                            if (strcmp(arg_types_arr[i], "i64") == 0) {
                                int cvt = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%%d = icmp ne i64 %s, 0\n", cvt, arg_regs[i]);
                                snprintf(arg_regs[i], 64, "%%%d", cvt);
                            }
                        } else if (strcmp(target_pt, "i8*") == 0) {
                            if (strcmp(arg_types_arr[i], "i64") == 0) {
                                int cvt = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%%d = inttoptr i64 %s to i8*\n", cvt, arg_regs[i]);
                                snprintf(arg_regs[i], 64, "%%%d", cvt);
                            }
                        }
                        arg_types_arr[i] = target_pt;
                    }
                }
            }
            int id = ScgTmp(ctx);
            int is_user_fn = (strncmp(fname_buf, "aksrt_", 6) != 0 && strncmp(fname_buf, "llvm.", 5) != 0);
            const char *cc = (!gDebugBuild && is_user_fn) ? "fastcc " : "";
            const char *tail_prefix = (!gDebugBuild) ? "tail " : "";
            if (strcmp(ret_lt, "void") == 0) {
                fprintf(ctx->out, "  %scall %svoid @%s(", tail_prefix, cc, fname_buf);
            } else {
                fprintf(ctx->out, "  %%%d = %scall %s%s @%s(", id, tail_prefix, cc, ret_lt, fname_buf);
            }
            for (int i = 0; i < argc; i++) {
                if (i > 0) fprintf(ctx->out, ", ");
                fprintf(ctx->out, "%s %s", arg_types_arr[i], arg_regs[i]);
            }
            fprintf(ctx->out, ")\n");
            if (strcmp(ret_lt, "void") == 0) snprintf(out_reg, out_reg_len, "0");
            else snprintf(out_reg, out_reg_len, "%%%d", id);
            return ret_lt;
        }
        case NARRLIT: {
            int count = n->arrlit.count;
            SType *elem_stype = (t && t->inner) ? t->inner : NULL;
            const char *elem_lt = elem_stype ? LLVMType(elem_stype) : "i64";
            if (count == 0) {
                strncpy(out_reg, "null", out_reg_len - 1);
                return "i64*";
            }
            int arr_alloca = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = alloca [%d x %s], align 8\n", arr_alloca, count, elem_lt);
            for (int i = 0; i < count; i++) {
                char elem_reg[64];
                EmitExprLLVM(ctx, n->arrlit.elems[i], elem_reg, sizeof(elem_reg));
                int gep_id = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = getelementptr inbounds [%d x %s], [%d x %s]* %%%d, i64 0, i64 %d\n",
                        gep_id, count, elem_lt, count, elem_lt, arr_alloca, i);
                fprintf(ctx->out, "  store %s %s, %s* %%%d, align 8\n", elem_lt, elem_reg, elem_lt, gep_id);
            }
            int ptr_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = getelementptr inbounds [%d x %s], [%d x %s]* %%%d, i64 0, i64 0\n",
                    ptr_id, count, elem_lt, count, elem_lt, arr_alloca);
            snprintf(out_reg, out_reg_len, "%%%d", ptr_id);
            static char ptr_type[32];
            snprintf(ptr_type, sizeof(ptr_type), "%s*", elem_lt);
            return ptr_type;
        }
        case NINDEX: {
            char arr_reg[64], idx_reg[64];
            EmitExprLLVM(ctx, n->index.arr, arr_reg, sizeof(arr_reg));
            EmitExprLLVM(ctx, n->index.idx, idx_reg, sizeof(idx_reg));
            const char *elem_lt = lt ? lt : ((n->index.arr && n->index.arr->stype && n->index.arr->stype->inner) ? LLVMType(n->index.arr->stype->inner) : "i64");
            /* compile-time bounds check for fixed-size arrays */
            if (gDebugBuild && n->index.arr && n->index.arr->stype &&
                n->index.arr->stype->array_len > 0 && n->index.idx->type == NINT) {
                int64_t cidx = n->index.idx->ival;
                int64_t clen = n->index.arr->stype->array_len;
                if (cidx < 0 || cidx >= clen) {
                    fprintf(stderr, "staticcodegen: array index %lld out of bounds [0..%lld] line %d\n",
                            (long long)cidx, (long long)clen, n->line);
                    ctx->had_error = 1;
                }
            } else if (gDebugBuild && n->index.arr && n->index.arr->stype &&
                       n->index.arr->stype->array_len > 0) {
                /* Dynamic index with known compile-time length  -  emit assume hint */
                int cmp_id = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = icmp ult i64 %s, %d\n",
                        cmp_id, idx_reg, n->index.arr->stype->array_len);
                fprintf(ctx->out, "  call void @llvm.assume(i1 %%%d)\n", cmp_id);
            }
            int gep_id = ScgTmp(ctx), load_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = getelementptr inbounds %s, %s* %s, i64 %s\n",
                    gep_id, elem_lt, elem_lt, arr_reg, idx_reg);
            fprintf(ctx->out, "  %%%d = load %s, %s* %%%d, align 8\n", load_id, elem_lt, elem_lt, gep_id);
            snprintf(out_reg, out_reg_len, "%%%d", load_id);
            return elem_lt;
        }
        case NREF:
        case NMUTREF: {
            /* &x or &mut x  -  return the alloca pointer */
            Node *inner_expr = n->refnode.expr;
            if (inner_expr && inner_expr->type == NIDENT && inner_expr->sval) {
                for (int i = 0; i < ctx->slot_count; i++) {
                    if (strcmp(ctx->slot_names[i], inner_expr->sval) == 0) {
                        snprintf(out_reg, out_reg_len, "%%slot%d", i);
                        return "i64*";
                    }
                }
            }
            EmitExprLLVM(ctx, inner_expr, out_reg, out_reg_len);
            return "i64*";
        }
        case NAWAIT: {
            char task_reg[64];
            const char *task_lt = EmitExprLLVM(ctx, n->awaitn.expr, task_reg, sizeof(task_reg));
            int id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = call i64 @aksrt_await_static(%s %s)\n",
                    id, task_lt, task_reg);
            snprintf(out_reg, out_reg_len, "%%%d", id);
            return "i64";
        }
        case NSTRUCTINIT: {
            ScgStructDef *sd = ScgLookupStruct(ctx, n->structinit.typename);
            int fc = sd ? (sd->fc > 0 ? sd->fc : 1) : (n->structinit.fc > 0 ? n->structinit.fc : 1);
            int alloca_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = alloca [%d x i64], align 8\n", alloca_id, fc);
            for (int i = 0; i < n->structinit.fc; i++) {
                char vr[64];
                const char *vlt = EmitExprLLVM(ctx, n->structinit.fvals[i], vr, sizeof(vr));
                int fidx = i;
                if (sd && n->structinit.fnames[i]) {
                    for (int k = 0; k < sd->fc; k++) {
                        if (strcmp(sd->fnames[k], n->structinit.fnames[i]) == 0) { fidx = k; break; }
                    }
                }
                char store_i64[64];
                if (strcmp(vlt, "double") == 0) {
                    int bc = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = bitcast double %s to i64\n", bc, vr);
                    snprintf(store_i64, sizeof(store_i64), "%%%d", bc);
                } else {
                    ScgCoerceValueLLVM(ctx, vr, vlt, "i64", store_i64, sizeof(store_i64));
                }
                int gep = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = getelementptr inbounds [%d x i64], [%d x i64]* %%%d, i64 0, i64 %d\n",
                        gep, fc, fc, alloca_id, fidx);
                fprintf(ctx->out, "  store i64 %s, i64* %%%d, align 8\n", store_i64, gep);
            }
            int ptr_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = bitcast [%d x i64]* %%%d to i8*\n", ptr_id, fc, alloca_id);
            snprintf(out_reg, out_reg_len, "%%%d", ptr_id);
            return "i8*";
        }
        case NMEMBER: {
            char obj_reg[64];
            const char *olt = EmitExprLLVM(ctx, n->member.obj, obj_reg, sizeof(obj_reg));
            char ptr_i64[64];
            ScgCoerceValueLLVM(ctx, obj_reg, olt, "i64*", ptr_i64, sizeof(ptr_i64));
            int fidx = 0;
            const char *flt = (lt && strcmp(lt, "i8*") != 0) ? lt : "i64";
            const char *sname = (n->member.obj && n->member.obj->stype && n->member.obj->stype->name[0]) ? n->member.obj->stype->name : NULL;
            ScgStructDef *sd = sname ? ScgLookupStruct(ctx, sname) : NULL;
            if (!sd && n->member.field) {
                for (int si = 0; si < ctx->struct_count; si++) {
                    for (int k = 0; k < ctx->structs[si].fc; k++) {
                        if (strcmp(ctx->structs[si].fnames[k], n->member.field) == 0) {
                            sd = &ctx->structs[si]; break;
                        }
                    }
                    if (sd) break;
                }
            }
            if (sd && n->member.field) {
                int matched_field = 0;
                for (int k = 0; k < sd->fc; k++) {
                    if (strcmp(sd->fnames[k], n->member.field) == 0) {
                        fidx = k;
                        if (sd->ftypes[k][0]) flt = sd->ftypes[k];
                        matched_field = 1;
                        break;
                    }
                }
                if (!matched_field) {
                    fprintf(stderr, "StaticCodegen warning: field '%s' not found on struct '%s'\n",
                            n->member.field, sd->name);
                }
            }
            int gep = ScgTmp(ctx), raw_id = ScgTmp(ctx);
            fprintf(ctx->out, "  %%%d = getelementptr inbounds i64, i64* %s, i64 %d\n", gep, ptr_i64, fidx);
            fprintf(ctx->out, "  %%%d = load i64, i64* %%%d, align 8\n", raw_id, gep);
            char raw_reg[64];
            snprintf(raw_reg, sizeof(raw_reg), "%%%d", raw_id);
            if (strcmp(flt, "double") == 0) {
                int bc = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = bitcast i64 %s to double\n", bc, raw_reg);
                snprintf(out_reg, out_reg_len, "%%%d", bc);
            } else {
                ScgCoerceValueLLVM(ctx, raw_reg, "i64", flt, out_reg, out_reg_len);
            }
            return flt;
        }
        case NSPAWN: {
            int id = ScgTmp(ctx);
            if (n->spawnn.expr) {
                char fn_reg[64];
                EmitExprLLVM(ctx, n->spawnn.expr, fn_reg, sizeof(fn_reg));
            }
            fprintf(ctx->out, "  %%%d = call i64 @aksrt_spawn_os_thread(i64 0)\n", id);
            snprintf(out_reg, out_reg_len, "%%%d", id);
            return "i64";
        }
        default:
            snprintf(out_reg, out_reg_len, "0");
            return "i64";
    }
}

/* Statement emitter */

static void EmitStmt(SCGCtx *ctx, Node *n) {
    if (!n) return;
    switch (n->type) {
        case NCONSTDECL:
        case NVARDECL: {
            SType *t = n->stype;
            if (!t && n->decl.init && n->decl.init->stype) t = n->decl.init->stype;
            if (!t && n->decl.tname) t = TyperResolveName(ctx->comp, n->decl.tname);
            char val_reg[64];
            const char *vlt = NULL;
            if (n->decl.init) {
                vlt = EmitExprLLVM(ctx, n->decl.init, val_reg, sizeof(val_reg));
            }
            if (!t && vlt) {
                if (strcmp(vlt, "double") == 0) t = StypeInternGet(ctx->comp, STYPE_FLOAT, "float");
                else if (strcmp(vlt, "i1") == 0) t = StypeInternGet(ctx->comp, STYPE_BOOL, "bool");
                else if (strcmp(vlt, "i8*") == 0) t = StypeInternGet(ctx->comp, STYPE_STR, "str");
                else t = StypeInternGet(ctx->comp, STYPE_INT, "int");
            }
            if (!t) t = StypeInternGet(ctx->comp, STYPE_INT, "int");
            const char *lt = LLVMType(t);
            int slot = ctx->slot_count;
            if (slot < MAXLOCALS) {
                strncpy(ctx->slot_names[slot], n->decl.name ? n->decl.name : "__tmp", 63);
                strncpy(ctx->slot_llvm_types[slot], lt, 15);
                ctx->slot_types[slot] = (int)t->kind;
                ctx->slot_count++;
                fprintf(ctx->out, "  %%slot%d = alloca %s, align 8\n", slot, lt);
            }
            if (n->decl.init) {
                if (strcmp(lt, "double") == 0 && strcmp(vlt, "i64") == 0) {
                    int cvt = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, val_reg);
                    snprintf(val_reg, sizeof(val_reg), "%%%d", cvt);
                } else if (strcmp(lt, "i64") == 0 && strcmp(vlt, "double") == 0) {
                    int cvt = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = fptosi double %s to i64\n", cvt, val_reg);
                    snprintf(val_reg, sizeof(val_reg), "%%%d", cvt);
                }
                fprintf(ctx->out, "  store %s %s, %s* %%slot%d, align 8\n", lt, val_reg, lt, slot);
            }
            break;
        }
        case NINC:
        case NDEC: {
            char dummy[64];
            EmitIncDec(ctx, n, dummy, sizeof(dummy), n->type == NINC, 1);
            break;
        }
        case NASSIGN: {
            if (!n->assign.target || !n->assign.value) break;
            char val_reg[64];
            const char *vlt = EmitExprLLVM(ctx, n->assign.value, val_reg, sizeof(val_reg));
            if (n->assign.target->type == NIDENT && n->assign.target->sval) {
                int found = 0;
                for (int i = 0; i < ctx->slot_count; i++) {
                    if (strcmp(ctx->slot_names[i], n->assign.target->sval) == 0) {
                        const char *slt = ctx->slot_llvm_types[i][0] ? ctx->slot_llvm_types[i] :
                                          ((ctx->slot_types[i] == STYPE_FLOAT) ? "double" :
                                           (ctx->slot_types[i] == STYPE_BOOL) ? "i1" :
                                           (ctx->slot_types[i] == STYPE_STR) ? "i8*" : "i64");
                        if (strcmp(slt, "double") == 0 && strcmp(vlt, "i64") == 0) {
                            int cvt = ScgTmp(ctx);
                            fprintf(ctx->out, "  %%%d = sitofp i64 %s to double\n", cvt, val_reg);
                            snprintf(val_reg, sizeof(val_reg), "%%%d", cvt);
                            vlt = "double";
                        } else if (strcmp(slt, "i64") == 0 && strcmp(vlt, "double") == 0) {
                            int cvt = ScgTmp(ctx);
                            fprintf(ctx->out, "  %%%d = fptosi double %s to i64\n", cvt, val_reg);
                            snprintf(val_reg, sizeof(val_reg), "%%%d", cvt);
                            vlt = "i64";
                        }
                        fprintf(ctx->out, "  store %s %s, %s* %%slot%d, align 8\n", slt, val_reg, slt, i);
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    fprintf(ctx->out, "  store %s %s, %s* @glb_%s, align 8\n", vlt, val_reg, vlt, n->assign.target->sval);
                }
            } else if (n->assign.target->type == NINDEX) {
                char arr_reg[64], idx_reg[64];
                EmitExprLLVM(ctx, n->assign.target->index.arr, arr_reg, sizeof(arr_reg));
                EmitExprLLVM(ctx, n->assign.target->index.idx, idx_reg, sizeof(idx_reg));
                const char *elem_lt = vlt ? vlt : "i64";
                int gep_id = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = getelementptr inbounds %s, %s* %s, i64 %s\n",
                        gep_id, elem_lt, elem_lt, arr_reg, idx_reg);
                fprintf(ctx->out, "  store %s %s, %s* %%%d, align 8\n", elem_lt, val_reg, elem_lt, gep_id);
            } else if (n->assign.target->type == NMEMBER) {
                char obj_reg[64];
                const char *olt = EmitExprLLVM(ctx, n->assign.target->member.obj, obj_reg, sizeof(obj_reg));
                char ptr_i64[64];
                ScgCoerceValueLLVM(ctx, obj_reg, olt, "i64*", ptr_i64, sizeof(ptr_i64));
                int fidx = 0;
                const char *sname = (n->assign.target->member.obj && n->assign.target->member.obj->stype && n->assign.target->member.obj->stype->name[0]) ? n->assign.target->member.obj->stype->name : NULL;
                ScgStructDef *sd = sname ? ScgLookupStruct(ctx, sname) : NULL;
                const char *fld = n->assign.target->member.field;
                if (!sd && fld) {
                    for (int si = 0; si < ctx->struct_count; si++) {
                        for (int k = 0; k < ctx->structs[si].fc; k++) {
                            if (strcmp(ctx->structs[si].fnames[k], fld) == 0) { sd = &ctx->structs[si]; break; }
                        }
                        if (sd) break;
                    }
                }
                if (sd && fld) {
                    for (int k = 0; k < sd->fc; k++) {
                        if (strcmp(sd->fnames[k], fld) == 0) { fidx = k; break; }
                    }
                }
                char store_i64[64];
                if (strcmp(vlt, "double") == 0) {
                    int bc = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = bitcast double %s to i64\n", bc, val_reg);
                    snprintf(store_i64, sizeof(store_i64), "%%%d", bc);
                } else {
                    ScgCoerceValueLLVM(ctx, val_reg, vlt, "i64", store_i64, sizeof(store_i64));
                }
                int gep = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = getelementptr inbounds i64, i64* %s, i64 %d\n", gep, ptr_i64, fidx);
                fprintf(ctx->out, "  store i64 %s, i64* %%%d, align 8\n", store_i64, gep);
            }
            break;
        }
        case NDEFER: {
            if (n->single.expr) {
                if (ctx->defer_count >= ctx->defer_cap) {
                    int nc = ctx->defer_cap ? ctx->defer_cap * 2 : 32;
                    Node **na = (Node **)realloc(ctx->defer_stack, (size_t)nc * sizeof(Node *));
                    if (!na) { ctx->had_error = 1; break; }
                    ctx->defer_stack = na;
                    ctx->defer_cap = nc;
                }
                ctx->defer_stack[ctx->defer_count++] = n->single.expr;
            }
            break;
        }
        case NERRDEFER:
            /* Static mode aborts directly on panic; errdefer does not run on normal exit */
            break;
        case NBLOCK: {
            int saved_defers = ctx->defer_count;
            for (int i = 0; i < n->block.count; i++) EmitStmt(ctx, n->block.stmts[i]);
            for (int di = ctx->defer_count - 1; di >= saved_defers; di--) {
                EmitStmt(ctx, ctx->defer_stack[di]);
            }
            ctx->defer_count = saved_defers;
            break;
        }
        case NIF: {
            /* Dead-branch elimination: const-folded condition */
            if (n->ifn.cond && n->ifn.cond->type == NBOOL) {
                if (n->ifn.cond->ival) {
                    /* condition is always-true: emit only then-branch */
                    EmitStmt(ctx, n->ifn.then);
                } else {
                    /* condition is always-false: emit only else-branch */
                    if (n->ifn.els) EmitStmt(ctx, n->ifn.els);
                }
                break;
            }
            char cond_reg[64];
            const char *clt = EmitExprLLVM(ctx, n->ifn.cond, cond_reg, sizeof(cond_reg));
            if (strcmp(clt, "i1") != 0) {
                int cid = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", cid, clt, cond_reg);
                snprintf(cond_reg, sizeof(cond_reg), "%%%d", cid);
            }
            int then_lbl = ScgLbl(ctx), else_lbl = ScgLbl(ctx), end_lbl = ScgLbl(ctx);
            /* Branch-weight metadata: static heuristic  -  then-branch is 3x
               more likely (common for bounds checks / fast-path selection) */
            const char *bw = !gDebugBuild
                ? ", !prof !{!\"branch_weights\", i32 3, i32 1}"
                : "";
            fprintf(ctx->out, "  br i1 %s, label %%then%d, label %%else%d%s\n",
                    cond_reg, then_lbl, else_lbl, bw);
            fprintf(ctx->out, "then%d:\n", then_lbl);
            EmitStmt(ctx, n->ifn.then);
            fprintf(ctx->out, "  br label %%end%d\n", end_lbl);
            fprintf(ctx->out, "else%d:\n", else_lbl);
            if (n->ifn.els) EmitStmt(ctx, n->ifn.els);
            fprintf(ctx->out, "  br label %%end%d\n", end_lbl);
            fprintf(ctx->out, "end%d:\n", end_lbl);
            break;
        }
        case NWHILE: {
            int cond_lbl = ScgLbl(ctx), body_lbl = ScgLbl(ctx), end_lbl = ScgLbl(ctx);
            /* Assign loop metadata ID for vectorization/unrolling hints */
            int lmid = ctx->loop_meta_id++;
            char saved_break[64], saved_cont[64];
            int saved_loop_defer = ctx->cur_loop_defer_base;
            ctx->cur_loop_defer_base = ctx->defer_count;
            snprintf(saved_break, sizeof(saved_break), "%s", ctx->cur_break_target);
            snprintf(saved_cont, sizeof(saved_cont), "%s", ctx->cur_continue_target);
            snprintf(ctx->cur_break_target, sizeof(ctx->cur_break_target), "end%d", end_lbl);
            snprintf(ctx->cur_continue_target, sizeof(ctx->cur_continue_target), "cond%d", cond_lbl);

            fprintf(ctx->out, "  br label %%cond%d\n", cond_lbl);
            fprintf(ctx->out, "cond%d:\n", cond_lbl);
            char cond_reg[64];
            const char *clt = EmitExprLLVM(ctx, n->whilen.cond, cond_reg, sizeof(cond_reg));
            if (strcmp(clt, "i1") != 0) {
                int cid = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", cid, clt, cond_reg);
                snprintf(cond_reg, sizeof(cond_reg), "%%%d", cid);
            }
            fprintf(ctx->out, "  br i1 %s, label %%body%d, label %%end%d\n", cond_reg, body_lbl, end_lbl);
            fprintf(ctx->out, "body%d:\n", body_lbl);
            EmitStmt(ctx, n->whilen.body);
            /* Backedge with !llvm.loop annotation  -  enables auto-vectorization */
            if (!gDebugBuild) {
                char lmbuf[256];
                fprintf(ctx->out, "  br label %%cond%d, !llvm.loop !aksloop%d\n", cond_lbl, lmid);
                snprintf(lmbuf, sizeof(lmbuf),
                    "!aksloop%d = distinct !{!aksloop%d, "
                    "!{!\"llvm.loop.vectorize.enable\", i1 true}, "
                    "!{!\"llvm.loop.vectorize.width\", i32 8}, "
                    "!{!\"llvm.loop.unroll.count\", i32 4}, "
                    "!{!\"llvm.loop.mustprogress\"}}",
                    lmid, lmid);
                ScgPushLoopMeta(ctx, lmbuf);
            } else {
                fprintf(ctx->out, "  br label %%cond%d\n", cond_lbl);
            }
            fprintf(ctx->out, "end%d:\n", end_lbl);
            ctx->cur_loop_defer_base = saved_loop_defer;
            snprintf(ctx->cur_break_target, sizeof(ctx->cur_break_target), "%s", saved_break);
            snprintf(ctx->cur_continue_target, sizeof(ctx->cur_continue_target), "%s", saved_cont);
            break;
        }
        case NFOR: {
            int cond_lbl = ScgLbl(ctx), body_lbl = ScgLbl(ctx), post_lbl = ScgLbl(ctx), end_lbl = ScgLbl(ctx);
            int lmid = ctx->loop_meta_id++;
            char saved_break[64], saved_cont[64];
            snprintf(saved_break, sizeof(saved_break), "%s", ctx->cur_break_target);
            snprintf(saved_cont, sizeof(saved_cont), "%s", ctx->cur_continue_target);
            snprintf(ctx->cur_break_target, sizeof(ctx->cur_break_target), "forend%d", end_lbl);
            snprintf(ctx->cur_continue_target, sizeof(ctx->cur_continue_target), "forpost%d", post_lbl);

            if (n->forn.init) EmitStmt(ctx, n->forn.init);
            fprintf(ctx->out, "  br label %%forcond%d\n", cond_lbl);
            fprintf(ctx->out, "forcond%d:\n", cond_lbl);
            if (n->forn.cond) {
                char cond_reg[64];
                const char *clt = EmitExprLLVM(ctx, n->forn.cond, cond_reg, sizeof(cond_reg));
                if (strcmp(clt, "i1") != 0) {
                    int cid = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = icmp ne %s %s, 0\n", cid, clt, cond_reg);
                    snprintf(cond_reg, sizeof(cond_reg), "%%%d", cid);
                }
                fprintf(ctx->out, "  br i1 %s, label %%forbody%d, label %%forend%d\n", cond_reg, body_lbl, end_lbl);
            } else {
                fprintf(ctx->out, "  br label %%forbody%d\n", body_lbl);
            }
            fprintf(ctx->out, "forbody%d:\n", body_lbl);
            if (n->forn.body) EmitStmt(ctx, n->forn.body);
            fprintf(ctx->out, "  br label %%forpost%d\n", post_lbl);
            fprintf(ctx->out, "forpost%d:\n", post_lbl);
            if (n->forn.post) EmitStmt(ctx, n->forn.post);
            /* Backedge with full vectorization + unroll + mustprogress metadata. */
            if (!gDebugBuild) {
                char lmbuf[256];
                fprintf(ctx->out, "  br label %%forcond%d, !llvm.loop !aksloop%d\n", cond_lbl, lmid);
                snprintf(lmbuf, sizeof(lmbuf),
                    "!aksloop%d = distinct !{!aksloop%d, "
                    "!{!\"llvm.loop.vectorize.enable\", i1 true}, "
                    "!{!\"llvm.loop.vectorize.width\", i32 8}, "
                    "!{!\"llvm.loop.interleave.count\", i32 2}, "
                    "!{!\"llvm.loop.unroll.count\", i32 4}, "
                    "!{!\"llvm.loop.mustprogress\"}}",
                    lmid, lmid);
                ScgPushLoopMeta(ctx, lmbuf);
            } else {
                fprintf(ctx->out, "  br label %%forcond%d\n", cond_lbl);
            }
            fprintf(ctx->out, "forend%d:\n", end_lbl);
            snprintf(ctx->cur_break_target, sizeof(ctx->cur_break_target), "%s", saved_break);
            snprintf(ctx->cur_continue_target, sizeof(ctx->cur_continue_target), "%s", saved_cont);
            break;
        }
        case NFORIN: {
            if (n->forin.iter && n->forin.iter->type == NRANGE) {
                Node *start_node = n->forin.iter->range.start;
                Node *end_node = n->forin.iter->range.end;
                int cond_lbl = ScgLbl(ctx), body_lbl = ScgLbl(ctx), post_lbl = ScgLbl(ctx), end_lbl = ScgLbl(ctx);
                int lmid = ctx->loop_meta_id++;
                char saved_break[64], saved_cont[64];
                snprintf(saved_break, sizeof(saved_break), "%s", ctx->cur_break_target);
                snprintf(saved_cont, sizeof(saved_cont), "%s", ctx->cur_continue_target);
                snprintf(ctx->cur_break_target, sizeof(ctx->cur_break_target), "forend%d", end_lbl);
                snprintf(ctx->cur_continue_target, sizeof(ctx->cur_continue_target), "forpost%d", post_lbl);

                int slot = ctx->slot_count;
                if (slot < MAXLOCALS) {
                    strncpy(ctx->slot_names[slot], n->forin.var ? n->forin.var : "__idx", 63);
                    strncpy(ctx->slot_llvm_types[slot], "i64", 15);
                    ctx->slot_types[slot] = STYPE_INT;
                    ctx->slot_count++;
                    fprintf(ctx->out, "  %%slot%d = alloca i64, align 8\n", slot);
                }
                char start_reg[64];
                EmitExprLLVM(ctx, start_node, start_reg, sizeof(start_reg));
                fprintf(ctx->out, "  store i64 %s, i64* %%slot%d, align 8\n", start_reg, slot);

                char end_reg[64];
                EmitExprLLVM(ctx, end_node, end_reg, sizeof(end_reg));

                fprintf(ctx->out, "  br label %%forcond%d\n", cond_lbl);
                fprintf(ctx->out, "forcond%d:\n", cond_lbl);
                int cur_val_id = ScgTmp(ctx), cmp_id = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = load i64, i64* %%slot%d, align 8\n", cur_val_id, slot);
                fprintf(ctx->out, "  %%%d = icmp slt i64 %%%d, %s\n", cmp_id, cur_val_id, end_reg);
                fprintf(ctx->out, "  br i1 %%%d, label %%forbody%d, label %%forend%d\n", cmp_id, body_lbl, end_lbl);

                fprintf(ctx->out, "forbody%d:\n", body_lbl);
                if (n->forin.body) EmitStmt(ctx, n->forin.body);
                fprintf(ctx->out, "  br label %%forpost%d\n", post_lbl);

                fprintf(ctx->out, "forpost%d:\n", post_lbl);
                int post_load = ScgTmp(ctx), post_inc = ScgTmp(ctx);
                fprintf(ctx->out, "  %%%d = load i64, i64* %%slot%d, align 8\n", post_load, slot);
                fprintf(ctx->out, "  %%%d = add%s i64 %%%d, 1\n", post_inc, IntArithFlags(), post_load);
                fprintf(ctx->out, "  store i64 %%%d, i64* %%slot%d, align 8\n", post_inc, slot);

                if (!gDebugBuild) {
                    char lmbuf[256];
                    fprintf(ctx->out, "  br label %%forcond%d, !llvm.loop !aksloop%d\n", cond_lbl, lmid);
                    snprintf(lmbuf, sizeof(lmbuf),
                        "!aksloop%d = distinct !{!aksloop%d, "
                        "!{!\"llvm.loop.vectorize.enable\", i1 true}, "
                        "!{!\"llvm.loop.vectorize.width\", i32 8}, "
                        "!{!\"llvm.loop.interleave.count\", i32 2}, "
                        "!{!\"llvm.loop.unroll.count\", i32 4}, "
                        "!{!\"llvm.loop.mustprogress\"}}",
                        lmid, lmid);
                    ScgPushLoopMeta(ctx, lmbuf);
                } else {
                    fprintf(ctx->out, "  br label %%forcond%d\n", cond_lbl);
                }
                fprintf(ctx->out, "forend%d:\n", end_lbl);
                snprintf(ctx->cur_break_target, sizeof(ctx->cur_break_target), "%s", saved_break);
                snprintf(ctx->cur_continue_target, sizeof(ctx->cur_continue_target), "%s", saved_cont);
            }
            break;
        }
        case NBREAK: {
            for (int di = ctx->defer_count - 1; di >= ctx->cur_loop_defer_base; di--) {
                EmitStmt(ctx, ctx->defer_stack[di]);
            }
            if (ctx->cur_break_target[0]) {
                fprintf(ctx->out, "  br label %%%s\n", ctx->cur_break_target);
            }
            int dead = ScgLbl(ctx); fprintf(ctx->out, "dead%d:\n", dead);
            break;
        }
        case NCONTINUE: {
            for (int di = ctx->defer_count - 1; di >= ctx->cur_loop_defer_base; di--) {
                EmitStmt(ctx, ctx->defer_stack[di]);
            }
            if (ctx->cur_continue_target[0]) {
                fprintf(ctx->out, "  br label %%%s\n", ctx->cur_continue_target);
            }
            int dead = ScgLbl(ctx); fprintf(ctx->out, "dead%d:\n", dead);
            break;
        }
        case NRETURN: {
            if (n->single.expr) {
                char val[64];
                const char *vlt = EmitExprLLVM(ctx, n->single.expr, val, sizeof(val));
                for (int di = ctx->defer_count - 1; di >= 0; di--) {
                    EmitStmt(ctx, ctx->defer_stack[di]);
                }
                const char *final_ret_lt = ctx->cur_fn_ret_lt ? ctx->cur_fn_ret_lt : vlt;
                char ret_val[64];
                ScgCoerceValueLLVM(ctx, val, vlt, final_ret_lt, ret_val, sizeof(ret_val));
                fprintf(ctx->out, "  ret %s %s\n", final_ret_lt, ret_val);
            } else {
                for (int di = ctx->defer_count - 1; di >= 0; di--) {
                    EmitStmt(ctx, ctx->defer_stack[di]);
                }
                fprintf(ctx->out, "  ret void\n");
            }
            int dead = ScgLbl(ctx); fprintf(ctx->out, "dead%d:\n", dead);
            break;
        }
        case NPRINT:
        case NEXPRSTMT: {
            if (n->type == NEXPRSTMT && n->single.expr) {
                if (n->single.expr->type == NASSIGN || n->single.expr->type == NINC || n->single.expr->type == NDEC) {
                    EmitStmt(ctx, n->single.expr);
                    break;
                }
            }
            char val[64]; const char *vlt = EmitExprLLVM(ctx, n->single.expr, val, sizeof(val));
            if (n->type == NPRINT) {
                SType *et = n->single.expr ? n->single.expr->stype : NULL;
                if ((et && et->kind == STYPE_INT) || strcmp(vlt, "i64") == 0)
                    fprintf(ctx->out, "  call void @aksrt_print_int(i64 %s)\n", val);
                else if ((et && et->kind == STYPE_FLOAT) || strcmp(vlt, "double") == 0)
                    fprintf(ctx->out, "  call void @aksrt_print_float(double %s)\n", val);
                else if ((et && et->kind == STYPE_BOOL) || strcmp(vlt, "i1") == 0)
                    fprintf(ctx->out, "  call void @aksrt_print_bool(i1 %s)\n", val);
                else if (strcmp(vlt, "i8*") == 0) {
                    int p = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%%d = ptrtoint i8* %s to i64\n", p, val);
                    fprintf(ctx->out, "  call void @aksrt_print_dyn(i64 %%%d)\n", p);
                } else
                    fprintf(ctx->out, "  call void @aksrt_print_dyn(i64 %s)\n", val);
            }
            break;
        }
        case NUNSAFE: {
            fprintf(ctx->out, "  ; begin unsafe block\n");
            EmitStmt(ctx, n->single.expr);
            fprintf(ctx->out, "  ; end unsafe block\n");
            break;
        }
        case NASM: {
            if (n->asmstmt.code) {
                fprintf(ctx->out, "  call void asm sideeffect \"%s\", \"\"()\n", n->asmstmt.code);
            }
            break;
        }
        case NMATCH: {
            if (n->match.expr) {
                char disc_reg[64];
                const char *dlt = EmitExprLLVM(ctx, n->match.expr, disc_reg, sizeof(disc_reg));
                int arm_count = n->match.count;
                int end_lbl = ScgLbl(ctx);
                int all_int = (strcmp(dlt, "i64") == 0);
                for (int i = 0; i < arm_count && all_int; i++) {
                    Node *pat = n->match.patterns ? n->match.patterns[i] : NULL;
                    Node *grd = n->match.guards ? n->match.guards[i] : NULL;
                    if (!pat || pat->type != NINT || grd != NULL) all_int = 0;
                }
                if (all_int && arm_count > 0) {
                    int default_lbl = ScgLbl(ctx);
                    int *arm_lbls = (int *)malloc((size_t)arm_count * sizeof(int));
                    if (!arm_lbls) { ctx->had_error = 1; break; }
                    for (int i = 0; i < arm_count; i++) arm_lbls[i] = ScgLbl(ctx);
                    fprintf(ctx->out, "  switch i64 %s, label %%match_def%d [\n", disc_reg, default_lbl);
                    for (int i = 0; i < arm_count; i++) {
                        fprintf(ctx->out, "    i64 %lld, label %%match_case%d\n",
                                (long long)n->match.patterns[i]->ival, arm_lbls[i]);
                    }
                    fprintf(ctx->out, "  ]\n");
                    for (int i = 0; i < arm_count; i++) {
                        fprintf(ctx->out, "match_case%d:\n", arm_lbls[i]);
                        if (n->match.bodies && n->match.bodies[i]) EmitStmt(ctx, n->match.bodies[i]);
                        fprintf(ctx->out, "  br label %%match_end%d\n", end_lbl);
                    }
                    fprintf(ctx->out, "match_def%d:\n", default_lbl);
                    fprintf(ctx->out, "  br label %%match_end%d\n", end_lbl);
                    free(arm_lbls);
                } else {
                    for (int i = 0; i < arm_count; i++) {
                        Node *pat = n->match.patterns ? n->match.patterns[i] : NULL;
                        Node *grd = n->match.guards ? n->match.guards[i] : NULL;
                        int is_wild = (!pat || (pat->type == NIDENT && pat->sval &&
                                      (strcmp(pat->sval, "_") == 0 || strcmp(pat->sval, "else") == 0)));
                        if (is_wild && !grd) {
                            if (n->match.bodies && n->match.bodies[i]) EmitStmt(ctx, n->match.bodies[i]);
                            break;
                        }
                        int hit_lbl = ScgLbl(ctx), next_lbl = ScgLbl(ctx);
                        char cond_i1[64];
                        if (pat && !is_wild && (pat->type == NINT || pat->type == NBOOL || pat->type == NFLOAT)) {
                            char pv[64]; const char *plt = EmitExprLLVM(ctx, pat, pv, sizeof(pv));
                            char pc[64]; ScgCoerceValueLLVM(ctx, pv, plt, dlt, pc, sizeof(pc));
                            int cmp = ScgTmp(ctx);
                            if (strcmp(dlt, "double") == 0) fprintf(ctx->out, "  %%%d = fcmp oeq double %s, %s\n", cmp, disc_reg, pc);
                            else fprintf(ctx->out, "  %%%d = icmp eq %s %s, %s\n", cmp, dlt, disc_reg, pc);
                            snprintf(cond_i1, sizeof(cond_i1), "%%%d", cmp);
                        } else if (grd) {
                            char gv[64]; const char *glt = EmitExprLLVM(ctx, grd, gv, sizeof(gv));
                            ScgCoerceValueLLVM(ctx, gv, glt, "i1", cond_i1, sizeof(cond_i1));
                        } else {
                            snprintf(cond_i1, sizeof(cond_i1), "1");
                        }
                        fprintf(ctx->out, "  br i1 %s, label %%mhit%d, label %%mnext%d\nmhit%d:\n",
                                cond_i1, hit_lbl, next_lbl, hit_lbl);
                        if (n->match.bodies && n->match.bodies[i]) EmitStmt(ctx, n->match.bodies[i]);
                        fprintf(ctx->out, "  br label %%match_end%d\nmnext%d:\n", end_lbl, next_lbl);
                    }
                    fprintf(ctx->out, "  br label %%match_end%d\n", end_lbl);
                }
                fprintf(ctx->out, "match_end%d:\n", end_lbl);
            }
            break;
        }
        case NTRYCATCH: {
            int catch_lbl = ScgLbl(ctx), end_lbl = ScgLbl(ctx);
            if (n->trycatch.tryblock) EmitStmt(ctx, n->trycatch.tryblock);
            fprintf(ctx->out, "  br label %%try_end%d\n", end_lbl);
            fprintf(ctx->out, "catch%d:\n", catch_lbl);
            if (n->trycatch.catchblock) EmitStmt(ctx, n->trycatch.catchblock);
            fprintf(ctx->out, "  br label %%try_end%d\n", end_lbl);
            fprintf(ctx->out, "try_end%d:\n", end_lbl);
            if (n->trycatch.finallyblock) EmitStmt(ctx, n->trycatch.finallyblock);
            break;
        }
        case NTHROW: {
            char val[64]; EmitExprLLVM(ctx, n->throwstmt.expr, val, sizeof(val));
            fprintf(ctx->out, "  call void @aksrt_panic(i8* %s)\n", val);
            fprintf(ctx->out, "  unreachable\n");
            int dead = ScgLbl(ctx); fprintf(ctx->out, "dead%d:\n", dead);
            break;
        }
        case NFNDECL:
            /* Nested fns emitted at top level by emit_fn pass */
            break;
        default: {
            char val[64]; EmitExprLLVM(ctx, n, val, sizeof(val));
            break;
        }
    }
}

/* Pure function scanner (no pointer params + no global stores = readnone) */
static int FnIsPureScan(Node *n) {
    /* Simple conservative scan: any store/assign/call = impure */
    if (!n) return 1;
    switch (n->type) {
        case NASSIGN:  return 0;
        case NCALL:    return 0; /* calls may have side effects */
        case NPRINT:   return 0;
        case NEXPRSTMT:
            return FnIsPureScan(n->single.expr);
        case NBLOCK: case NPROGRAM:
            for (int i = 0; i < n->block.count; i++)
                if (!FnIsPureScan(n->block.stmts[i])) return 0;
            return 1;
        case NIF:
            return FnIsPureScan(n->ifn.cond) &&
                   FnIsPureScan(n->ifn.then) &&
                   FnIsPureScan(n->ifn.els);
        case NWHILE:   return 0;
        case NFOR:     return 0;
        case NFORIN:   return 0;
        case NRETURN:  return FnIsPureScan(n->single.expr);
        case NBINOP:   return FnIsPureScan(n->binop.left) &&
                              FnIsPureScan(n->binop.right);
        case NUNOP:    return FnIsPureScan(n->unop.operand);
        case NVARDECL: return FnIsPureScan(n->decl.init);
        case NINT: case NFLOAT: case NSTR: case NBOOL: case NNULL: case NIDENT:
            return 1;
        default:       return 0;
    }
}

/* Function emitter */

static void EmitFn(SCGCtx *ctx, Node *fn) {
    if (!fn || fn->type != NFNDECL) return;
    const char *fname = fn->fn.name ? fn->fn.name : "__anon";
    strncpy(ctx->cur_fn, fname, sizeof(ctx->cur_fn) - 1);

    /* Reset per-function state */
    ctx->fn_has_ptr_param    = 0;
    ctx->fn_has_global_write = 0;
    ctx->loop_meta_count     = 0;
    ctx->loop_meta_id        = 0;
    ctx->defer_count         = 0;
    memset(ctx->is_direct,      0, sizeof(ctx->is_direct));
    memset(ctx->direct_argidx,  0, sizeof(ctx->direct_argidx));

    SType *ret_t = fn->fn.ret
        ? TyperResolveName(ctx->comp, fn->fn.ret)
        : ((fn->stype && fn->stype->kind == STYPE_FN && fn->stype->ret)
            ? fn->stype->ret
            : StypeInternGet(ctx->comp, STYPE_VOID, "void"));
    const char *ret_lt = LLVMType(ret_t);
    ctx->cur_fn_ret_lt = ret_lt;

    /* Detect pointer params */
    for (int i = 0; i < fn->fn.pc; i++) {
        if (fn->fn.ptypes && fn->fn.ptypes[i]) {
            SType *ps = TyperResolveName(ctx->comp, fn->fn.ptypes[i]);
            if (ps && (ps->kind == STYPE_PTR || ps->kind == STYPE_REF ||
                       ps->kind == STYPE_MUTREF || ps->kind == STYPE_ARRAY)) {
                ctx->fn_has_ptr_param = 1;
            }
        }
    }

    /* Pure function detection */
    /*  readnone  = no ptr params AND body is side-effect-free
        readonly  = has ptr params but body only reads (no assign/call)
        default   = may write                                              */
    int body_is_pure = fn->fn.body ? FnIsPureScan(fn->fn.body) : 1;
    /* Small leaf: alwaysinline in release (threshold raised to 8 stmts) */
    int body_stmts = fn->fn.body ? fn->fn.body->block.count : 0;
    int is_small_leaf = !gDebugBuild && fn->fn.pc <= 6 && body_stmts <= 8;
    /* Choose attribute set index:
       #0 = nounwind (default)
       #1 = nounwind + readnone + willreturn + nofree (pure, no ptr)
       #2 = nounwind + readonly + willreturn + nofree (reads ptr, no writes)
       #3 = nounwind + alwaysinline (small leaf)
       #4 = nounwind + readnone + alwaysinline (pure small leaf)          */
    int attr_idx;
    if (body_is_pure && !ctx->fn_has_ptr_param && is_small_leaf) attr_idx = 4;
    else if (body_is_pure && !ctx->fn_has_ptr_param)             attr_idx = 1;
    else if (body_is_pure && ctx->fn_has_ptr_param)              attr_idx = 2;
    else if (is_small_leaf)                                       attr_idx = 3;
    else                                                          attr_idx = 0;

    /* Emit function signature */
    const char *cc = (!gDebugBuild && strcmp(fname, "main") != 0) ? "fastcc " : "";
    if (fn->fn.sec_flags || fn->fn.is_simd) {
        fprintf(ctx->out, "\n; attrs: %s%s%s%s",
                (fn->fn.sec_flags & SEC_INTEL_CET) ? "cet " : "",
                (fn->fn.sec_flags & SEC_ARM_PAC) ? "pac " : "",
                (fn->fn.sec_flags & SEC_ENCLAVE) ? "enclave " : "",
                fn->fn.is_simd ? "simd " : "");
    }
    fprintf(ctx->out, "\ndefine %s%s @%s(", cc, ret_lt, fname);
    for (int i = 0; i < fn->fn.pc; i++) {
        if (i > 0) fprintf(ctx->out, ", ");
        const char *pt = "i64";
        int is_ptr = 0;
        SType *ps_t = NULL;
        if (fn->fn.ptypes && fn->fn.ptypes[i]) {
            ps_t = TyperResolveName(ctx->comp, fn->fn.ptypes[i]);
        }
        if (!ps_t && fn->stype && fn->stype->kind == STYPE_FN && i < fn->stype->param_count) {
            ps_t = fn->stype->params[i];
        }
        if (ps_t) {
            pt   = LLVMType(ps_t);
            is_ptr = (ps_t->kind == STYPE_PTR || ps_t->kind == STYPE_REF ||
                      ps_t->kind == STYPE_MUTREF || ps_t->kind == STYPE_ARRAY);
        }
        if (is_ptr) {
            /* noalias: alias analysis; nonnull: safe AKS pointers never null;
               dereferenceable(8): ≥8 valid bytes; align 8: vector loads     */
            fprintf(ctx->out, "noalias nonnull %s dereferenceable(8) align 8 %%arg%d", pt, i);
        } else {
            /* noundef: scalar value is never poison/undef  -  enables GVN and
               more aggressive value-range analysis in LLVM passes            */
            fprintf(ctx->out, "noundef %s %%arg%d", pt, i);
        }
    }
    fprintf(ctx->out, ") #%d {\n", attr_idx);
    fprintf(ctx->out, "entry:\n");

    /* Reset slot map */
    ctx->slot_count = 0;
    memset(ctx->slot_names, 0, sizeof(ctx->slot_names));
    memset(ctx->slot_llvm_types, 0, sizeof(ctx->slot_llvm_types));
    memset(ctx->slot_types, 0, sizeof(ctx->slot_types));

    /* Allocate parameter slots */
    for (int i = 0; i < fn->fn.pc; i++) {
        const char *pt = "i64";
        SType *ps = NULL;
        if (fn->fn.ptypes && fn->fn.ptypes[i]) {
            ps = TyperResolveName(ctx->comp, fn->fn.ptypes[i]);
        }
        if (!ps && fn->stype && fn->stype->kind == STYPE_FN && i < fn->stype->param_count) {
            ps = fn->stype->params[i];
        }
        if (ps) {
            pt = LLVMType(ps);
        }
        int slot = ctx->slot_count++;
        if (fn->fn.pnames && fn->fn.pnames[i])
            strncpy(ctx->slot_names[slot], fn->fn.pnames[i], 63);
        strncpy(ctx->slot_llvm_types[slot], pt, 15);
        ctx->slot_types[slot] = ps ? (int)ps->kind : STYPE_INT;
        fprintf(ctx->out, "  %%slot%d = alloca %s, align 8\n", slot, pt);
        fprintf(ctx->out, "  store %s %%arg%d, %s* %%slot%d, align 8\n", pt, i, pt, slot);
    }

    if (fn->fn.body) EmitStmt(ctx, fn->fn.body);

    /* Ensure terminator */
    if (strcmp(ret_lt, "void") == 0) {
        fprintf(ctx->out, "  ret void\n");
    } else {
        if (strcmp(ret_lt, "i64") == 0)        fprintf(ctx->out, "  ret i64 0\n");
        else if (strcmp(ret_lt, "double") == 0) fprintf(ctx->out, "  ret double 0.0\n");
        else if (strcmp(ret_lt, "i1") == 0)     fprintf(ctx->out, "  ret i1 0\n");
        else                                    fprintf(ctx->out, "  ret %s null\n", ret_lt);
    }
    fprintf(ctx->out, "}\n");

    /* Flush buffered loop metadata after function body */
    for (int i = 0; i < ctx->loop_meta_count; i++) {
        fprintf(ctx->out, "%s\n", ctx->loop_metas[i]);
        free(ctx->loop_metas[i]);
    }
    ctx->loop_meta_count = 0;
}


/* Module header */

static void EmitModuleHeader(SCGCtx *ctx, const char *source_path) {
    fprintf(ctx->out, "; AKS Static Module: %s\n", source_path ? source_path : "main.aks");
    fprintf(ctx->out, "; Generated by AKS Static Codegen \n");
    fprintf(ctx->out, "; Native types: i64=int, double=float, i1=bool. No AKSValue tags.\n");
    fprintf(ctx->out, "; Release: nsw/nuw int flags, fast-math, noalias, alwaysinline small fns.\n\n");

    const char *triple = (ctx && ctx->target_triple && strlen(ctx->target_triple) > 0)
        ? ctx->target_triple : "x86_64-pc-windows-msvc";
    const char *datalayout = "e-m:w-p270:32:32-p271:32:32-p272:64:64-i64:64-f80:128-n8:16:32:64-S128";

    if (strstr(triple, "linux")) {
        if (strstr(triple, "aarch64") || strstr(triple, "arm64")) {
            datalayout = "e-m:e-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128";
        } else if (strstr(triple, "riscv64")) {
            datalayout = "e-m:e-p:64:64-i64:64-i128:128-n32:64-S128";
        } else if (strstr(triple, "armv7")) {
            datalayout = "e-m:e-p:32:32-Fi8-i64:64-v128:64:128-a:0:32-n32-S64";
        } else {
            datalayout = "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-f80:128-n8:16:32:64-S128";
        }
    } else if (strstr(triple, "darwin") || strstr(triple, "apple")) {
        datalayout = "e-m:o-i64:64-i128:128-n32:64-S128";
    } else if (strstr(triple, "wasm32")) {
        datalayout = "e-m:e-p:32:32-p10:8:8-p20:8:8-i64:64-n32:64-S128-ni:1:10:20";
    } else if (strstr(triple, "riscv64")) {
        datalayout = "e-m:e-p:64:64-i64:64-i128:128-n32:64-S128";
    }

    fprintf(ctx->out, "target datalayout = \"%s\"\n", datalayout);
    fprintf(ctx->out, "target triple = \"%s\"\n\n", triple);

    /* AKS Runtime & heap helpers */
    fprintf(ctx->out, "declare i8*  @malloc(i64 %%size)\n");
    fprintf(ctx->out, "declare void @aksrt_panic(i8* %%msg) noreturn\n");
    fprintf(ctx->out, "declare void @aksrt_print_int(i64 %%v)\n");
    fprintf(ctx->out, "declare void @aksrt_print_float(double %%v)\n");
    fprintf(ctx->out, "declare void @aksrt_print_bool(i1 %%v)\n");
    fprintf(ctx->out, "declare void @aksrt_print_dyn(i64 %%v)\n");
    fprintf(ctx->out, "declare i64  @aksrt_await_static(i64 %%task)\n");
    fprintf(ctx->out, "declare i64  @aksrt_spawn_os_thread(i64 %%fn_ptr)\n");
    /* channel ops */
    fprintf(ctx->out, "declare void @aksrt_chan_send(i8* noalias %%chan, i64 %%val)\n");
    fprintf(ctx->out, "declare i64  @aksrt_chan_recv(i8* noalias %%chan)\n");
    fprintf(ctx->out, "declare i8*  @aksrt_chan_new(i32 %%cap)\n");
    /* overflow / assume intrinsics */
    fprintf(ctx->out, "declare {i64, i1} @llvm.sadd.with.overflow.i64(i64, i64)\n");
    fprintf(ctx->out, "declare {i64, i1} @llvm.ssub.with.overflow.i64(i64, i64)\n");
    fprintf(ctx->out, "declare {i64, i1} @llvm.smul.with.overflow.i64(i64, i64)\n");
    fprintf(ctx->out, "declare void @llvm.assume(i1)\n");
    /* Performance intrinsics: FMA, sqrt, fabs, memcpy, memset, prefetch */
    fprintf(ctx->out, "declare double @llvm.fma.f64(double, double, double)\n");
    fprintf(ctx->out, "declare double @llvm.sqrt.f64(double)\n");
    fprintf(ctx->out, "declare double @llvm.fabs.f64(double)\n");
    fprintf(ctx->out, "declare double @llvm.floor.f64(double)\n");
    fprintf(ctx->out, "declare double @llvm.ceil.f64(double)\n");
    fprintf(ctx->out, "declare double @llvm.round.f64(double)\n");
    fprintf(ctx->out, "declare double @llvm.pow.f64(double, double)\n");
    fprintf(ctx->out, "declare double @llvm.log.f64(double)\n");
    fprintf(ctx->out, "declare double @llvm.exp.f64(double)\n");
    fprintf(ctx->out, "declare i64   @llvm.ctpop.i64(i64)\n");
    fprintf(ctx->out, "declare i64   @llvm.ctlz.i64(i64, i1)\n");
    fprintf(ctx->out, "declare i64   @llvm.cttz.i64(i64, i1)\n");
    fprintf(ctx->out, "declare void  @llvm.memcpy.p0i8.p0i8.i64(i8*, i8*, i64, i1)\n");
    fprintf(ctx->out, "declare void  @llvm.memset.p0i8.i64(i8*, i8, i64, i1)\n");
    fprintf(ctx->out, "declare void  @llvm.prefetch.p0i8(i8*, i32, i32, i32)\n");
    /* Advanced hardware intrinsics: cycle counter (rdtsc), SIMD vector reductions, AVX2 permute & min/max */
    fprintf(ctx->out, "declare i64        @llvm.readcyclecounter()\n");
    fprintf(ctx->out, "declare float      @llvm.vector.reduce.fadd.v4f32(float, <4 x float>)\n");
    fprintf(ctx->out, "declare i32        @llvm.vector.reduce.add.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare float      @llvm.vector.reduce.fmax.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare float      @llvm.vector.reduce.fmin.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare i32        @llvm.vector.reduce.smax.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare i32        @llvm.vector.reduce.smin.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare <8 x i32>   @llvm.x86.avx2.permd(<8 x i32>, <8 x i32>)\n");
    fprintf(ctx->out, "declare <8 x float> @llvm.x86.avx.blendv.ps(<8 x float>, <8 x float>, <8 x float>)\n");
    /* Lock-free concurrency hardware memory fences, BSWAP, bitreverse, streaming stores & BMI1/BMI2 */
    fprintf(ctx->out, "declare void        @llvm.x86.sse2.mfence()\n");
    fprintf(ctx->out, "declare void        @llvm.x86.sse2.lfence()\n");
    fprintf(ctx->out, "declare void        @llvm.x86.sse2.sfence()\n");
    fprintf(ctx->out, "declare i64         @llvm.fshl.i64(i64, i64, i64)\n");
    fprintf(ctx->out, "declare i64         @llvm.fshr.i64(i64, i64, i64)\n");
    fprintf(ctx->out, "declare i64         @llvm.bswap.i64(i64)\n");
    fprintf(ctx->out, "declare i64         @llvm.bitreverse.i64(i64)\n");
    fprintf(ctx->out, "declare void        @llvm.x86.avx.stream.pd(i8*, <4 x double>)\n");
    fprintf(ctx->out, "declare i64         @llvm.sadd.sat.i64(i64, i64)\n");
    fprintf(ctx->out, "declare i64         @llvm.ssub.sat.i64(i64, i64)\n");
    fprintf(ctx->out, "declare i64         @llvm.x86.bmi.bextr.64(i64, i64)\n");
    fprintf(ctx->out, "declare i64         @llvm.x86.bmi.pdep.64(i64, i64)\n");
    /* Vector FMA, stack save/restore, vector rounding & vector popcount */
    fprintf(ctx->out, "declare <4 x float> @llvm.fma.v4f32(<4 x float>, <4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float> @llvm.floor.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float> @llvm.ceil.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float> @llvm.trunc.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float> @llvm.round.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x i32>   @llvm.ctpop.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare i8*         @llvm.stacksave()\n");
    fprintf(ctx->out, "declare void        @llvm.stackrestore(i8*)\n");
    /* SIMD float64 reductions, SIMD trig, vector sqrt/abs, & 4x4 matrix multiply */
    fprintf(ctx->out, "declare double       @llvm.vector.reduce.fadd.v4f64(double, <4 x double>)\n");
    fprintf(ctx->out, "declare double       @llvm.vector.reduce.fmax.v4f64(<4 x double>)\n");
    fprintf(ctx->out, "declare double       @llvm.vector.reduce.fmin.v4f64(<4 x double>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.sin.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.cos.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.sqrt.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.fabs.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.matrix.multiply.v16f32.v16f32.v16f32(<16 x float>, <16 x float>, i32 4, i32 4, i32 4)\n");
    /* 256-bit YMM AVX2 8-element float & 4-element double SIMD suite */
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fadd.v8f32(float, <8 x float>)\n");
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fmul.v8f32(float, <8 x float>)\n");
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fmax.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fmin.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.sin.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.cos.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.sqrt.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.fabs.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <4 x double> @llvm.sqrt.v4f64(<4 x double>)\n");
    fprintf(ctx->out, "declare <4 x double> @llvm.fabs.v4f64(<4 x double>)\n");
    fprintf(ctx->out, "declare <4 x double> @llvm.floor.v4f64(<4 x double>)\n");
    fprintf(ctx->out, "declare <4 x double> @llvm.ceil.v4f64(<4 x double>)\n");
    /* Lock-free spinlock CPU yield hint & hardware AES-NI encryption intrinsics */
    fprintf(ctx->out, "declare void         @llvm.x86.sse2.pause()\n");
    fprintf(ctx->out, "declare <2 x i64>    @llvm.x86.aesni.enc(<2 x i64>, <2 x i64>)\n");
    fprintf(ctx->out, "declare <2 x i64>    @llvm.x86.aesni.dec(<2 x i64>, <2 x i64>)\n");
    /* Sparse memory vector indirect gather/scatter & AVX2 variable vector shift intrinsics */
    fprintf(ctx->out, "declare <4 x float>  @llvm.masked.gather.v4f32.v4p0f32(<4 x float*>, i32 4, <4 x i1>, <4 x float>)\n");
    fprintf(ctx->out, "declare void         @llvm.masked.scatter.v4f32.v4p0f32(<4 x float>, <4 x float*>, i32 4, <4 x i1>)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.avx2.psllv.d(<4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.avx2.psrlv.d(<4 x i32>, <4 x i32>)\n");
    /* Massive expansion: SIMD bit reductions, vector exp/log, copysign, fmuladd & AVX2 video encoding */
    fprintf(ctx->out, "declare i32          @llvm.vector.reduce.or.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare i32          @llvm.vector.reduce.and.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare i32          @llvm.vector.reduce.xor.v4i32(<4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.exp2.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.log2.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.log10.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.copysign.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.fmuladd.v4f32(<4 x float>, <4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <8 x i16>    @llvm.x86.avx2.ppackusdw(<4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x i64>    @llvm.x86.avx2.mpsadbw(<32 x i8>, <32 x i8>, i32)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.avx2.phadd.d(<4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.avx2.pabs.d(<4 x i32>)\n");
    /* 512-bit ZMM AVX-512 16-element float & 8-element double ultra-wide SIMD suite */
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fadd.v16f32(float, <16 x float>)\n");
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fmul.v16f32(float, <16 x float>)\n");
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fmax.v16f32(<16 x float>)\n");
    fprintf(ctx->out, "declare float        @llvm.vector.reduce.fmin.v16f32(<16 x float>)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.sqrt.v16f32(<16 x float>)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.fabs.v16f32(<16 x float>)\n");
    fprintf(ctx->out, "declare double       @llvm.vector.reduce.fadd.v8f64(double, <8 x double>)\n");
    fprintf(ctx->out, "declare double       @llvm.vector.reduce.fmax.v8f64(<8 x double>)\n");
    fprintf(ctx->out, "declare double       @llvm.vector.reduce.fmin.v8f64(<8 x double>)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.sqrt.v8f64(<8 x double>)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.fabs.v8f64(<8 x double>)\n");
    /* Hardware SSE4.2 CRC32 checksum, 8-element float vector rounding & vector popcount */
    fprintf(ctx->out, "declare i64          @llvm.x86.sse42.crc32.64.64(i64, i64)\n");
    fprintf(ctx->out, "declare i32          @llvm.x86.sse42.crc32.32.32(i32, i32)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.floor.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.ceil.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.trunc.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.round.v8f32(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x i32>    @llvm.ctpop.v8i32(<8 x i32>)\n");
    fprintf(ctx->out, "declare <4 x i64>    @llvm.ctpop.v4i64(<4 x i64>)\n");
    /* Hardware SHA-NI acceleration, SIMD vector pow/exp/log & AVX-512 quadword shift */
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.sha256rnds2(<4 x i32>, <4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.sha256msg1(<4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.x86.sha256msg2(<4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.pow.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.exp.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.log.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <8 x i64>    @llvm.x86.avx512.psllv.q(<8 x i64>, <8 x i64>)\n");
    fprintf(ctx->out, "declare <8 x i64>    @llvm.x86.avx512.psrlv.q(<8 x i64>, <8 x i64>)\n");
    /* SIMD vector bit counting (cttz, ctlz), IEEE minnum/maxnum & AVX2 vector multiply/average */
    fprintf(ctx->out, "declare <4 x i32>    @llvm.cttz.v4i32(<4 x i32>, i1)\n");
    fprintf(ctx->out, "declare <4 x i32>    @llvm.ctlz.v4i32(<4 x i32>, i1)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.maxnum.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.minnum.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x i64>    @llvm.x86.avx2.pmul.dq(<4 x i32>, <4 x i32>)\n");
    fprintf(ctx->out, "declare <16 x i16>   @llvm.x86.avx2.pavg.w(<16 x i16>, <16 x i16>)\n");
    /* AVX512 masked math predication, fast reciprocal (1/x, 1/sqrt) & AVX-512 vpopcnt */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.add.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.sub.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.mul.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.x86.avx.rcp.ps.256(<8 x float>)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.x86.avx.rsqrt.ps.256(<8 x float>)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.vpopcnt.d.512(<16 x i32>)\n");
    /* Fixed-point arithmetic, 8-element integer SIMD reductions & AVX512 masked FMA */
    fprintf(ctx->out, "declare i64          @llvm.smul.fix.i64(i64, i64, i32)\n");
    fprintf(ctx->out, "declare i64          @llvm.umul.fix.i64(i64, i64, i32)\n");
    fprintf(ctx->out, "declare i32          @llvm.vector.reduce.smax.v8i32(<8 x i32>)\n");
    fprintf(ctx->out, "declare i32          @llvm.vector.reduce.smin.v8i32(<8 x i32>)\n");
    fprintf(ctx->out, "declare i32          @llvm.vector.reduce.add.v8i32(<8 x i32>)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.vfmadd.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    /* AVX-512 14-bit reciprocal, rsqrt14 & floating-point range bounds evaluation */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.rcp14.ps.512(<16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.rsqrt14.ps.512(<16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.range.ps.512(<16 x float>, <16 x float>, i32, <16 x float>, i16, i32)\n");
    /* Inline unrolled memory copy, memmove & SIMD vector hyperbolic functions (sinh, cosh, tanh) */
    fprintf(ctx->out, "declare void         @llvm.memcpy.inline.p0i8.p0i8.i64(i8*, i8*, i64, i1)\n");
    fprintf(ctx->out, "declare void         @llvm.memmove.p0i8.p0i8.i64(i8*, i8*, i64, i1)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.sinh.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.cosh.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.tanh.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.permvar.df.512(<8 x double>, <8 x i64>, <8 x double>, i8)\n");
    fprintf(ctx->out, "declare <8 x i16>    @llvm.x86.avx2.pabs.w(<8 x i16>)\n");
    fprintf(ctx->out, "declare <16 x i8>    @llvm.x86.avx2.pabs.b(<16 x i8>)\n");
    /* AVX 256-bit YMM & AVX-512 ZMM 3-operand vector permutation intrinsics */
    fprintf(ctx->out, "declare <4 x double> @llvm.x86.avx.vperm2f128.pd.256(<4 x double>, <4 x double>, i8)\n");
    fprintf(ctx->out, "declare <8 x float>  @llvm.x86.avx.vperm2f128.ps.256(<8 x float>, <8 x float>, i8)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.vpermi2var.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.vpermt2var.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    /* SIMD Error function (erf), exp10, AVX-512 lane extract/insert & 512-bit psrav.d */
    fprintf(ctx->out, "declare <4 x float>  @llvm.erf.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.exp10.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.x86.avx512.mask.vextractf32x4.512(<16 x float>, i32, <4 x float>, i8)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.insertf32x4.512(<16 x float>, <4 x float>, i32, <16 x float>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.psrav.d.512(<16 x i32>, <16 x i32>)\n");
    /* SIMD Inverse Trigonometry (asin, acos, atan, atan2) & AVX2 packuswb */
    fprintf(ctx->out, "declare <4 x float>  @llvm.asin.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.acos.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.atan.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.atan2.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <32 x i8>    @llvm.x86.avx2.packuswb(<16 x i16>, <16 x i16>)\n");
    /* SIMD Log-Gamma (lgamma), AVX2 pmul.hu.w & AVX-512 masked division */
    fprintf(ctx->out, "declare <4 x float>  @llvm.lgamma.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <16 x i16>   @llvm.x86.avx2.pmul.hu.w(<16 x i16>, <16 x i16>)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.div.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.div.pd.512(<8 x double>, <8 x double>, <8 x double>, i8, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.sqrt.ps.512(<16 x float>, <16 x float>, i16, i32)\n");
    /* SIMD true Gamma function (tgamma) & AVX-512 masked float/int conversions */
    fprintf(ctx->out, "declare <4 x float>  @llvm.tgamma.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.cvtps2dq.512(<16 x float>, <16 x i32>, i16, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.cvtdq2ps.512(<16 x i32>, <16 x float>, i16, i32)\n");
    /* AVX-512 masked float & double vector min/max predication */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.max.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.min.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.max.pd.512(<8 x double>, <8 x double>, <8 x double>, i8, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.min.pd.512(<8 x double>, <8 x double>, <8 x double>, i8, i32)\n");
    /* AVX-512 masked exponent scale & SIMD double power function */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.vscalef.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.vscalef.pd.512(<8 x double>, <8 x double>, <8 x double>, i8, i32)\n");
    fprintf(ctx->out, "declare <2 x double> @llvm.pow.v2f64(<2 x double>, <2 x double>)\n");
    /* AVX-512 masked integer vector signed & unsigned min/max predication */
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.pmaxs.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.pmins.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.pmaxu.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.pminu.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    /* AVX-512 masked Fused Multiply-Subtract (VFMSUB) & SIMD double error function */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.vfmsub.ps.512(<16 x float>, <16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.vfmsub.pd.512(<8 x double>, <8 x double>, <8 x double>, i8, i32)\n");
    fprintf(ctx->out, "declare <2 x double> @llvm.erf.v2f64(<2 x double>)\n");
    /* AVX-512 masked exponent extraction & SIMD log2 functions */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.getexp.ps.512(<16 x float>, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.getexp.pd.512(<8 x double>, <8 x double>, i8, i32)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.log2.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <2 x double> @llvm.log2.v2f64(<2 x double>)\n");
    /* AVX-512 masked reciprocal square root & SIMD exp2 functions */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.rsqrt14.ps.512(<16 x float>, <16 x float>, i16)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.rsqrt14.pd.512(<8 x double>, <8 x double>, i8)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.exp2.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <2 x double> @llvm.exp2.v2f64(<2 x double>)\n");
    /* AVX-512 masked reciprocal approximation & SIMD hyperbolic trig functions */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.rcp14.ps.512(<16 x float>, <16 x float>, i16)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.rcp14.pd.512(<8 x double>, <8 x double>, i8)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.sinh.v4f32(<4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.cosh.v4f32(<4 x float>)\n");
    /* AVX-512 masked rounding & SIMD double hyperbolic trig functions */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.rndscale.ps.512(<16 x float>, i32, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.rndscale.pd.512(<8 x double>, i32, <8 x double>, i8, i32)\n");
    fprintf(ctx->out, "declare <2 x double> @llvm.sinh.v2f64(<2 x double>)\n");
    fprintf(ctx->out, "declare <2 x double> @llvm.cosh.v2f64(<2 x double>)\n");
    /* ARM64 / AArch64 Neon 128-bit vector hardware intrinsics */
    fprintf(ctx->out, "declare <4 x float>  @llvm.aarch64.neon.fadd.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.aarch64.neon.fsub.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.aarch64.neon.fmul.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.aarch64.neon.fmax.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.aarch64.neon.fmin.v4f32(<4 x float>, <4 x float>)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.aarch64.neon.fma.v4f32(<4 x float>, <4 x float>, <4 x float>)\n");
    /* RISC-V Vector Extension (RVV) hardware intrinsics */
    fprintf(ctx->out, "declare <4 x float>  @llvm.riscv.vfadd.v4f32(<4 x float>, <4 x float>, i64)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.riscv.vfsub.v4f32(<4 x float>, <4 x float>, i64)\n");
    fprintf(ctx->out, "declare <4 x float>  @llvm.riscv.vfmul.v4f32(<4 x float>, <4 x float>, i64)\n");
    /* AVX-512 masked integer bitwise logical operations */
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.pand.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.por.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    fprintf(ctx->out, "declare <16 x i32>   @llvm.x86.avx512.mask.pxor.d.512(<16 x i32>, <16 x i32>, <16 x i32>, i16)\n");
    /* AVX-512 masked mantissa extraction intrinsics */
    fprintf(ctx->out, "declare <16 x float> @llvm.x86.avx512.mask.getmant.ps.512(<16 x float>, i32, <16 x float>, i16, i32)\n");
    fprintf(ctx->out, "declare <8 x double> @llvm.x86.avx512.mask.getmant.pd.512(<8 x double>, i32, <8 x double>, i8, i32)\n");
    /* Function attribute sets (5 variants for optimal LLVM scheduling)
       All sets include:
         target-cpu="x86-64-v3"  -> enables AVX2 (256-bit SIMD), beating SSE2
         target-features=+avx2,+fma,+bmi,+bmi2,+popcnt,+lzcnt
                                  -> native SIMD width: 4x wider than baseline
       These flags tell LLVM to use YMM registers in vectorized loops,
       which C/C++ only gets with -march=native or explicit intrinsics.     */
    const char *fpcorr   = gDebugBuild ? "false" : "true";
    const char *cpu_feat = !gDebugBuild
        ? " \"target-cpu\"=\"x86-64-v3\""
          " \"target-features\"=\"+avx2,+fma,+bmi,+bmi2,+popcnt,+lzcnt\""
        : "";
    fprintf(ctx->out, "\nattributes #0 = { nounwind"
            " \"correctly-rounded-divide-sqrt-fp-math\"=\"%s\"%s }\n",
            fpcorr, cpu_feat);
    fprintf(ctx->out, "attributes #1 = { nounwind readnone willreturn nofree"
            " \"correctly-rounded-divide-sqrt-fp-math\"=\"%s\"%s }\n",
            fpcorr, cpu_feat);
    fprintf(ctx->out, "attributes #2 = { nounwind readonly willreturn nofree"
            " \"correctly-rounded-divide-sqrt-fp-math\"=\"%s\"%s }\n",
            fpcorr, cpu_feat);
    fprintf(ctx->out, "attributes #3 = { nounwind alwaysinline"
            " \"correctly-rounded-divide-sqrt-fp-math\"=\"%s\"%s }\n",
            fpcorr, cpu_feat);
    fprintf(ctx->out, "attributes #4 = { nounwind readnone willreturn nofree alwaysinline"
            " \"correctly-rounded-divide-sqrt-fp-math\"=\"%s\"%s }\n\n",
            fpcorr, cpu_feat);
    fprintf(ctx->out,
        "@.overflow_msg = private unnamed_addr constant [17 x i8] c\"integer overflow\\00\"\n\n");
}

static char *ScgReadFile(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nr = fread(buf, 1, (size_t)sz, f);
    buf[nr] = '\0';
    fclose(f);
    return buf;
}

static const MIRFunc *ScgFindMIRFunc(const MIRModule *mir, const char *name) {
    if (!mir || !name) return NULL;
    for (int i = 0; i < mir->func_count; i++) {
        if (mir->funcs[i].name && strcmp(mir->funcs[i].name, name) == 0) {
            return &mir->funcs[i];
        }
    }
    return NULL;
}

static const char *ScgLlvmTyFromMIR(MIRTypeKind k) {
    switch (k) {
        case MIR_TY_VOID:   return "void";
        case MIR_TY_I1:     return "i1";
        case MIR_TY_I32:    return "i32";
        case MIR_TY_F64:    return "double";
        case MIR_TY_STR:
        case MIR_TY_STRUCT:
        case MIR_TY_PTR:    return "i8*";
        case MIR_TY_ARRAY:  return "i64*";
        default:            return "i64";
    }
}

static int ScgIsSupportedMIRTy(MIRTypeKind k, int allow_void) {
    if (k == MIR_TY_VOID) return allow_void;
    return k == MIR_TY_I1 || k == MIR_TY_I32 || k == MIR_TY_I64 || k == MIR_TY_F64 ||
           k == MIR_TY_STR || k == MIR_TY_STRUCT || k == MIR_TY_PTR || k == MIR_TY_ARRAY;
}

static int ScgCanEmitMIRFunc(SCGCtx *ctx, const MIRFunc *mfn, const Node *ast_fn) {
    if (!ctx || !mfn || (ast_fn && ast_fn->type != NFNDECL)) return 0;
    if ((ast_fn && ast_fn->fn.isvariadic) || mfn->is_variadic ||
        mfn->unsupported_nodes || mfn->block_count <= 0) return 0;
    if (!ScgIsSupportedMIRTy(mfn->ret_ty.kind, 1)) return 0;
    ScgFnSig *sig = (ast_fn && ast_fn->fn.name) ? ScgLookupFnSig(ctx, ast_fn->fn.name) : NULL;
    if (sig) {
        if (strcmp(sig->ret_type, ScgLlvmTyFromMIR(mfn->ret_ty.kind)) != 0) return 0;
        if (sig->param_count != mfn->param_count) return 0;
    }
    for (int p = 0; p < mfn->param_count && p < mfn->local_count; p++) {
        if (!ScgIsSupportedMIRTy(mfn->locals[p].ty.kind, 0)) return 0;
        if (sig && p < 64 && strcmp(sig->param_types[p], ScgLlvmTyFromMIR(mfn->locals[p].ty.kind)) != 0) {
            return 0;
        }
    }
    if (!MIRValidateBackendFunc(mfn)) return 0;
    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (!ScgIsSupportedMIRTy(in->ty.kind, 1)) return 0;
            if (in->op == MIR_CALL && !in->sval) return 0;
            if (in->op == MIR_SPAWN || in->op == MIR_HANDLE ||
                in->op == MIR_PERFORM || in->op == MIR_RESUME ||
                (in->op == MIR_CLOSURE && in->argc > 0)) return 0;
        }
    }
    return 1;
}

static void ScgEmitMIRZeroRet(FILE *f, const char *ret_lt) {
    if (strcmp(ret_lt, "void") == 0) fprintf(f, "  ret void\n");
    else if (strcmp(ret_lt, "double") == 0) fprintf(f, "  ret double 0.0\n");
    else if (strcmp(ret_lt, "i1") == 0) fprintf(f, "  ret i1 0\n");
    else if (strchr(ret_lt, '*')) fprintf(f, "  ret %s null\n", ret_lt);
    else fprintf(f, "  ret %s 0\n", ret_lt);
}

static void ScgEmitMIRCastVal(SCGCtx *ctx, int vreg, MIRTypeKind from_k, MIRTypeKind to_k, char *out, size_t out_sz) {
    if (from_k == to_k || to_k == MIR_TY_VOID) {
        snprintf(out, out_sz, "%%v%d", vreg);
        return;
    }
    const char *ft = ScgLlvmTyFromMIR(from_k);
    const char *tt = ScgLlvmTyFromMIR(to_k);
    if (strcmp(ft, tt) == 0) {
        snprintf(out, out_sz, "%%v%d", vreg);
        return;
    }
    int t = ScgTmp(ctx);
    if (strchr(tt, '*') != NULL) {
        if (strchr(ft, '*') != NULL) {
            fprintf(ctx->out, "  %%m%d = bitcast %s %%v%d to %s\n", t, ft, vreg, tt);
        } else {
            fprintf(ctx->out, "  %%m%d = inttoptr %s %%v%d to %s\n", t, ft, vreg, tt);
        }
    } else if (strchr(ft, '*') != NULL) {
        if (to_k == MIR_TY_I1) {
            fprintf(ctx->out, "  %%m%d = icmp ne %s %%v%d, null\n", t, ft, vreg);
        } else {
            fprintf(ctx->out, "  %%m%d = ptrtoint %s %%v%d to %s\n", t, ft, vreg, tt);
        }
    } else if (from_k == MIR_TY_F64 && (to_k == MIR_TY_I64 || to_k == MIR_TY_I32)) {
        fprintf(ctx->out, "  %%m%d = fptosi double %%v%d to %s\n", t, vreg, tt);
    } else if ((from_k == MIR_TY_I64 || from_k == MIR_TY_I32 || from_k == MIR_TY_I1) && to_k == MIR_TY_F64) {
        fprintf(ctx->out, "  %%m%d = sitofp %s %%v%d to double\n", t, ft, vreg);
    } else if (to_k == MIR_TY_I1) {
        if (from_k == MIR_TY_F64) {
            fprintf(ctx->out, "  %%m%d = fcmp one double %%v%d, 0.0\n", t, vreg);
        } else {
            fprintf(ctx->out, "  %%m%d = icmp ne %s %%v%d, 0\n", t, ft, vreg);
        }
    } else if (from_k == MIR_TY_I1 && (to_k == MIR_TY_I32 || to_k == MIR_TY_I64)) {
        fprintf(ctx->out, "  %%m%d = zext i1 %%v%d to %s\n", t, vreg, tt);
    } else if (from_k == MIR_TY_I32 && to_k == MIR_TY_I64) {
        fprintf(ctx->out, "  %%m%d = sext i32 %%v%d to i64\n", t, vreg);
    } else if (from_k == MIR_TY_I64 && to_k == MIR_TY_I32) {
        fprintf(ctx->out, "  %%m%d = trunc i64 %%v%d to i32\n", t, vreg);
    } else {
        snprintf(out, out_sz, "%%v%d", vreg);
        return;
    }
    snprintf(out, out_sz, "%%m%d", t);
}

static void ScgEmitMIRFunc(SCGCtx *ctx, const MIRFunc *mfn, Node *ast_fn) {
    const char *fname = (ast_fn && ast_fn->fn.name) ? ast_fn->fn.name : (mfn->name ? mfn->name : "__anon");
    strncpy(ctx->cur_fn, fname, sizeof(ctx->cur_fn) - 1);
    ctx->tmp = 0;
    ctx->label = 0;

    const char *ret_lt = ScgLlvmTyFromMIR(mfn->ret_ty.kind);
    int body_is_pure = (ast_fn && ast_fn->fn.body) ? FnIsPureScan(ast_fn->fn.body) : 1;
    int body_stmts = (ast_fn && ast_fn->fn.body) ? ast_fn->fn.body->block.count : 0;
    int is_small_leaf = !gDebugBuild && mfn->param_count <= 6 && body_stmts <= 8;
    int attr_idx = (body_is_pure && is_small_leaf) ? 4 : body_is_pure ? 1 : is_small_leaf ? 3 : 0;

    const char *cc = (!gDebugBuild && strcmp(fname, "main") != 0) ? "fastcc " : "";
    fprintf(ctx->out, "\n; aksmir-lowered function\n");
    fprintf(ctx->out, "define %s%s @%s(", cc, ret_lt, fname);
    for (int i = 0; i < mfn->param_count && i < mfn->local_count; i++) {
        if (i > 0) fprintf(ctx->out, ", ");
        fprintf(ctx->out, "noundef %s %%arg%d", ScgLlvmTyFromMIR(mfn->locals[i].ty.kind), i);
    }
    fprintf(ctx->out, ") #%d {\n", attr_idx);

    int nv = mfn->next_vreg > 0 ? mfn->next_vreg : 1;
    MIRTypeKind *vty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    MIRTypeKind *alloc_ty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    uint8_t *is_alloca = (uint8_t *)calloc((size_t)nv, sizeof(uint8_t));
    for (int v = 0; v < nv; v++) { vty[v] = MIR_TY_I64; alloc_ty[v] = MIR_TY_I64; }
    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
                MIRTypeKind k = (in->ty.kind == MIR_TY_VOID) ? MIR_TY_I64 : in->ty.kind;
                vty[in->dst] = k;
                if (in->op == MIR_ALLOCA) {
                    alloc_ty[in->dst] = k;
                    is_alloca[in->dst] = 1;
                }
            }
        }
    }

    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        if (b == 0) fprintf(ctx->out, "entry:\n");
        else fprintf(ctx->out, "mir_bb%d:\n", bb->id);

        int param_idx = 0;
        int emitted_term = 0;
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP) continue;
            MIRTypeKind dkind = (in->dst >= 0 && in->dst < nv) ? vty[in->dst] : MIR_TY_I64;
            const char *dlt = ScgLlvmTyFromMIR(dkind);

            switch (in->op) {
                case MIR_CONST_INT:
                    if (dkind == MIR_TY_F64) {
                        fprintf(ctx->out, "  %%v%d = sitofp i64 %lld to double\n", in->dst, (long long)in->ival);
                        vty[in->dst] = MIR_TY_F64;
                    } else if (dkind == MIR_TY_I1) {
                        fprintf(ctx->out, "  %%v%d = add i1 %d, 0\n", in->dst, in->ival ? 1 : 0);
                    } else {
                        fprintf(ctx->out, "  %%v%d = add %s %lld, 0\n", in->dst, dlt, (long long)in->ival);
                    }
                    break;
                case MIR_CONST_FLOAT: {
                    char fbuf[64];
                    snprintf(fbuf, sizeof(fbuf), "%.17g", in->fval);
                    if (!strchr(fbuf, '.') && !strchr(fbuf, 'e') && !strchr(fbuf, 'E')) strcat(fbuf, ".0");
                    fprintf(ctx->out, "  %%v%d = fadd double %s, 0.0\n", in->dst, fbuf);
                    vty[in->dst] = MIR_TY_F64;
                    break;
                }
                case MIR_CONST_BOOL:
                    fprintf(ctx->out, "  %%v%d = add i1 %d, 0\n", in->dst, in->ival ? 1 : 0);
                    vty[in->dst] = MIR_TY_I1;
                    break;
                case MIR_CONST_STR: {
                    int sid = 10000 + ctx->str_decl_count;
                    const char *s = in->sval ? in->sval : "";
                    int slen = (int)strlen(s);
                    ScgAddStrDecl(ctx, sid, s);
                    fprintf(ctx->out, "  %%v%d = getelementptr inbounds [%d x i8], [%d x i8]* @.str%d, i64 0, i64 0\n",
                            in->dst, slen + 1, slen + 1, sid);
                    vty[in->dst] = MIR_TY_STR;
                    break;
                }
                case MIR_CONST_NULL:
                    if (strchr(dlt, '*')) {
                        fprintf(ctx->out, "  %%v%d = bitcast %s null to %s\n", in->dst, dlt, dlt);
                    } else {
                        fprintf(ctx->out, "  %%v%d = add %s 0, 0\n", in->dst, dlt);
                    }
                    break;
                case MIR_ADDR_OF: {
                    int slot_v = in->lhs;
                    if (slot_v >= 0 && slot_v < nv && is_alloca[slot_v]) {
                        const char *elt = ScgLlvmTyFromMIR(alloc_ty[slot_v]);
                        if (strcmp(dlt, elt) == 0 && strcmp(elt, "i8*") == 0) {
                            fprintf(ctx->out, "  %%v%d = bitcast i8** %%v%d to i8*\n", in->dst, slot_v);
                        } else if (strchr(dlt, '*')) {
                            fprintf(ctx->out, "  %%v%d = bitcast %s* %%v%d to %s\n", in->dst, elt, slot_v, dlt);
                        } else {
                            fprintf(ctx->out, "  %%v%d = ptrtoint %s* %%v%d to %s\n", in->dst, elt, slot_v, dlt);
                        }
                    } else {
                        MIRTypeKind sk = (slot_v >= 0 && slot_v < nv) ? vty[slot_v] : MIR_TY_I64;
                        const char *slt = ScgLlvmTyFromMIR(sk);
                        int sp = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%m%d = alloca %s, align 8\n", sp, slt);
                        fprintf(ctx->out, "  store %s %%v%d, %s* %%m%d, align 8\n", slt, slot_v, slt, sp);
                        fprintf(ctx->out, "  %%v%d = bitcast %s* %%m%d to %s\n", in->dst, slt, sp, strchr(dlt, '*') ? dlt : "i8*");
                    }
                    break;
                }
                case MIR_PTR_LOAD: {
                    MIRTypeKind pk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_PTR;
                    char lreg[32];
                    snprintf(lreg, sizeof(lreg), "%%v%d", in->lhs);
                    int pt = ScgTmp(ctx);
                    const char *pltt = ScgLlvmTyFromMIR(pk);
                    if (strchr(pltt, '*')) {
                        fprintf(ctx->out, "  %%m%d = bitcast %s %s to %s*\n", pt, pltt, lreg, dlt);
                    } else {
                        fprintf(ctx->out, "  %%m%d = inttoptr %s %s to %s*\n", pt, pltt, lreg, dlt);
                    }
                    fprintf(ctx->out, "  %%v%d = load %s, %s* %%m%d, align 8\n", in->dst, dlt, dlt, pt);
                    break;
                }
                case MIR_PTR_STORE: {
                    MIRTypeKind pk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_PTR;
                    MIRTypeKind vk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    const char *plt = ScgLlvmTyFromMIR(pk);
                    const char *vlt = ScgLlvmTyFromMIR(vk);
                    int pt = ScgTmp(ctx);
                    if (strchr(plt, '*')) {
                        fprintf(ctx->out, "  %%m%d = bitcast %s %%v%d to %s*\n", pt, plt, in->lhs, vlt);
                    } else {
                        fprintf(ctx->out, "  %%m%d = inttoptr %s %%v%d to %s*\n", pt, plt, in->lhs, vlt);
                    }
                    fprintf(ctx->out, "  store %s %%v%d, %s* %%m%d, align 8\n", vlt, in->rhs, vlt, pt);
                    break;
                }
                case MIR_STRUCT_INIT: {
                    int fc = in->argc > 0 ? in->argc : 1;
                    int raw_p = ScgTmp(ctx), al = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = call i8* @malloc(i64 %d)\n", raw_p, fc * 8);
                    fprintf(ctx->out, "  %%m%d = bitcast i8* %%m%d to i64*\n", al, raw_p);
                    for (int a = 0; a < in->argc; a++) {
                        int fv = in->args[a];
                        MIRTypeKind fk = (fv >= 0 && fv < nv) ? vty[fv] : MIR_TY_I64;
                        char f_i64[64];
                        if (fk == MIR_TY_F64) {
                            int bc = ScgTmp(ctx);
                            fprintf(ctx->out, "  %%m%d = bitcast double %%v%d to i64\n", bc, fv);
                            snprintf(f_i64, sizeof(f_i64), "%%m%d", bc);
                        } else {
                            ScgEmitMIRCastVal(ctx, fv, fk, MIR_TY_I64, f_i64, sizeof(f_i64));
                        }
                        int gp = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%m%d = getelementptr inbounds i64, i64* %%m%d, i64 %d\n", gp, al, a);
                        fprintf(ctx->out, "  store i64 %s, i64* %%m%d, align 8\n", f_i64, gp);
                    }
                    fprintf(ctx->out, "  %%v%d = bitcast i8* %%m%d to i8*\n", in->dst, raw_p);
                    vty[in->dst] = MIR_TY_STRUCT;
                    break;
                }
                case MIR_ARRAY_INIT: {
                    int cnt = in->argc;
                    if (cnt <= 0) {
                        fprintf(ctx->out, "  %%v%d = bitcast i64* null to i64*\n", in->dst);
                    } else {
                        int raw_p = ScgTmp(ctx), al = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%m%d = call i8* @malloc(i64 %d)\n", raw_p, cnt * 8);
                        fprintf(ctx->out, "  %%m%d = bitcast i8* %%m%d to i64*\n", al, raw_p);
                        for (int a = 0; a < cnt; a++) {
                            int ev = in->args[a];
                            MIRTypeKind ek = (ev >= 0 && ev < nv) ? vty[ev] : MIR_TY_I64;
                            char e_i64[64];
                            if (ek == MIR_TY_F64) {
                                int bc = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%m%d = bitcast double %%v%d to i64\n", bc, ev);
                                snprintf(e_i64, sizeof(e_i64), "%%m%d", bc);
                            } else {
                                ScgEmitMIRCastVal(ctx, ev, ek, MIR_TY_I64, e_i64, sizeof(e_i64));
                            }
                            int gp = ScgTmp(ctx);
                            fprintf(ctx->out, "  %%m%d = getelementptr inbounds i64, i64* %%m%d, i64 %d\n", gp, al, a);
                            fprintf(ctx->out, "  store i64 %s, i64* %%m%d, align 8\n", e_i64, gp);
                        }
                        fprintf(ctx->out, "  %%v%d = getelementptr inbounds i64, i64* %%m%d, i64 0\n", in->dst, al);
                    }
                    vty[in->dst] = MIR_TY_ARRAY;
                    break;
                }
                case MIR_GEP_FIELD: {
                    MIRTypeKind ok = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_STRUCT;
                    char p_i64[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, ok, MIR_TY_ARRAY, p_i64, sizeof(p_i64));
                    int gp = ScgTmp(ctx), rw = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = getelementptr inbounds i64, i64* %s, i64 %lld\n",
                            gp, p_i64, (long long)in->ival);
                    fprintf(ctx->out, "  %%m%d = load i64, i64* %%m%d, align 8\n", rw, gp);
                    if (dkind == MIR_TY_F64) {
                        fprintf(ctx->out, "  %%v%d = bitcast i64 %%m%d to double\n", in->dst, rw);
                    } else if (strchr(dlt, '*')) {
                        fprintf(ctx->out, "  %%v%d = inttoptr i64 %%m%d to %s\n", in->dst, rw, dlt);
                    } else if (dkind == MIR_TY_I1) {
                        fprintf(ctx->out, "  %%v%d = icmp ne i64 %%m%d, 0\n", in->dst, rw);
                    } else if (dkind == MIR_TY_I32) {
                        fprintf(ctx->out, "  %%v%d = trunc i64 %%m%d to i32\n", in->dst, rw);
                    } else {
                        fprintf(ctx->out, "  %%v%d = add i64 %%m%d, 0\n", in->dst, rw);
                    }
                    break;
                }
                case MIR_FIELD_STORE: {
                    MIRTypeKind ok = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_STRUCT;
                    MIRTypeKind vk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    char p_i64[64], s_i64[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, ok, MIR_TY_ARRAY, p_i64, sizeof(p_i64));
                    if (vk == MIR_TY_F64) {
                        int bc = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%m%d = bitcast double %%v%d to i64\n", bc, in->rhs);
                        snprintf(s_i64, sizeof(s_i64), "%%m%d", bc);
                    } else {
                        ScgEmitMIRCastVal(ctx, in->rhs, vk, MIR_TY_I64, s_i64, sizeof(s_i64));
                    }
                    int gp = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = getelementptr inbounds i64, i64* %s, i64 %lld\n",
                            gp, p_i64, (long long)in->ival);
                    fprintf(ctx->out, "  store i64 %s, i64* %%m%d, align 8\n", s_i64, gp);
                    break;
                }
                case MIR_GEP_INDEX: {
                    MIRTypeKind ak = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_ARRAY;
                    MIRTypeKind ik = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    char p_i64[64], idx_i64[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, ak, MIR_TY_ARRAY, p_i64, sizeof(p_i64));
                    ScgEmitMIRCastVal(ctx, in->rhs, ik, MIR_TY_I64, idx_i64, sizeof(idx_i64));
                    int gp = ScgTmp(ctx), rw = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = getelementptr inbounds i64, i64* %s, i64 %s\n",
                            gp, p_i64, idx_i64);
                    fprintf(ctx->out, "  %%m%d = load i64, i64* %%m%d, align 8\n", rw, gp);
                    if (dkind == MIR_TY_F64) {
                        fprintf(ctx->out, "  %%v%d = bitcast i64 %%m%d to double\n", in->dst, rw);
                    } else if (strchr(dlt, '*')) {
                        fprintf(ctx->out, "  %%v%d = inttoptr i64 %%m%d to %s\n", in->dst, rw, dlt);
                    } else if (dkind == MIR_TY_I1) {
                        fprintf(ctx->out, "  %%v%d = icmp ne i64 %%m%d, 0\n", in->dst, rw);
                    } else if (dkind == MIR_TY_I32) {
                        fprintf(ctx->out, "  %%v%d = trunc i64 %%m%d to i32\n", in->dst, rw);
                    } else {
                        fprintf(ctx->out, "  %%v%d = add i64 %%m%d, 0\n", in->dst, rw);
                    }
                    break;
                }
                case MIR_INDEX_STORE: {
                    MIRTypeKind ak = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_ARRAY;
                    MIRTypeKind ik = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    MIRTypeKind vk = (in->val >= 0 && in->val < nv) ? vty[in->val] : MIR_TY_I64;
                    char p_i64[64], idx_i64[64], s_i64[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, ak, MIR_TY_ARRAY, p_i64, sizeof(p_i64));
                    ScgEmitMIRCastVal(ctx, in->rhs, ik, MIR_TY_I64, idx_i64, sizeof(idx_i64));
                    if (vk == MIR_TY_F64) {
                        int bc = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%m%d = bitcast double %%v%d to i64\n", bc, in->val);
                        snprintf(s_i64, sizeof(s_i64), "%%m%d", bc);
                    } else {
                        ScgEmitMIRCastVal(ctx, in->val, vk, MIR_TY_I64, s_i64, sizeof(s_i64));
                    }
                    int gp = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = getelementptr inbounds i64, i64* %s, i64 %s\n", gp, p_i64, idx_i64);
                    fprintf(ctx->out, "  store i64 %s, i64* %%m%d, align 8\n", s_i64, gp);
                    break;
                }
                case MIR_PRINT: {
                    MIRTypeKind pk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    if (in->lhs < 0) break;
                    if (pk == MIR_TY_F64) {
                        fprintf(ctx->out, "  call void @aksrt_print_float(double %%v%d)\n", in->lhs);
                    } else if (pk == MIR_TY_I1) {
                        fprintf(ctx->out, "  call void @aksrt_print_bool(i1 %%v%d)\n", in->lhs);
                    } else if (pk == MIR_TY_STR) {
                        char p_i64[64];
                        ScgEmitMIRCastVal(ctx, in->lhs, pk, MIR_TY_I64, p_i64, sizeof(p_i64));
                        fprintf(ctx->out, "  call void @aksrt_print_dyn(i64 %s)\n", p_i64);
                    } else {
                        char v_i64[64];
                        ScgEmitMIRCastVal(ctx, in->lhs, pk, MIR_TY_I64, v_i64, sizeof(v_i64));
                        fprintf(ctx->out, "  call void @aksrt_print_int(i64 %s)\n", v_i64);
                    }
                    break;
                }
                case MIR_SPAWN:
                    fprintf(ctx->out, "  %%v%d = call i64 @aksrt_spawn_os_thread(i64 0)\n", in->dst);
                    break;
                case MIR_AWAIT: {
                    MIRTypeKind tk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    char t_i64[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, tk, MIR_TY_I64, t_i64, sizeof(t_i64));
                    int aw = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = call i64 @aksrt_await_static(i64 %s)\n", aw, t_i64);
                    if (dkind == MIR_TY_F64) {
                        fprintf(ctx->out, "  %%v%d = bitcast i64 %%m%d to double\n", in->dst, aw);
                    } else if (strchr(dlt, '*')) {
                        fprintf(ctx->out, "  %%v%d = inttoptr i64 %%m%d to %s\n", in->dst, aw, dlt);
                    } else {
                        fprintf(ctx->out, "  %%v%d = add i64 %%m%d, 0\n", in->dst, aw);
                    }
                    break;
                }
                case MIR_CLOSURE: {
                    const char *tname = in->sval ? in->sval : "anon";
                    ScgFnSig *tcs = ScgLookupFnSig(ctx, tname);
                    char fsig[256];
                    if (tcs) {
                        int pos = snprintf(fsig, sizeof(fsig), "%s (", tcs->ret_type);
                        if (pos < 0) pos = 0;
                        if (pos >= (int)sizeof(fsig)) pos = (int)sizeof(fsig) - 1;
                        for (int a = 0; a < tcs->param_count && a < 16 && pos < (int)sizeof(fsig) - 16; a++) {
                            int w = snprintf(fsig + pos, sizeof(fsig) - (size_t)pos, "%s%s", a ? ", " : "", tcs->param_types[a]);
                            if (w > 0) pos = (pos + w < (int)sizeof(fsig)) ? pos + w : (int)sizeof(fsig) - 1;
                        }
                        snprintf(fsig + pos, sizeof(fsig) - (size_t)pos, ")*");
                    } else {
                        int pos = snprintf(fsig, sizeof(fsig), "i64 (");
                        if (pos < 0) pos = 0;
                        if (pos >= (int)sizeof(fsig)) pos = (int)sizeof(fsig) - 1;
                        for (int a = 0; a < in->argc && pos < (int)sizeof(fsig) - 10; a++) {
                            int w = snprintf(fsig + pos, sizeof(fsig) - (size_t)pos, "%si64", a ? ", " : "");
                            if (w > 0) pos = (pos + w < (int)sizeof(fsig)) ? pos + w : (int)sizeof(fsig) - 1;
                        }
                        snprintf(fsig + pos, sizeof(fsig) - (size_t)pos, ")*");
                    }
                    if (in->argc <= 0) {
                        fprintf(ctx->out, "  %%v%d = bitcast %s @%s to i8*\n", in->dst, fsig, tname);
                    } else {
                        int ac = in->argc + 1;
                        int arr = ScgTmp(ctx);
                        int p0 = ScgTmp(ctx);
                        int fp_i = ScgTmp(ctx);
                        fprintf(ctx->out, "  %%m%d = alloca [%d x i64], align 8\n", arr, ac);
                        fprintf(ctx->out, "  %%m%d = getelementptr inbounds [%d x i64], [%d x i64]* %%m%d, i64 0, i64 0\n",
                                p0, ac, ac, arr);
                        fprintf(ctx->out, "  %%m%d = ptrtoint %s @%s to i64\n", fp_i, fsig, tname);
                        fprintf(ctx->out, "  store i64 %%m%d, i64* %%m%d, align 8\n", fp_i, p0);
                        for (int a = 0; a < in->argc; a++) {
                            MIRTypeKind ak = (in->args[a] >= 0 && in->args[a] < nv) ? vty[in->args[a]] : MIR_TY_I64;
                            char sval[64];
                            if (ak == MIR_TY_F64) {
                                int bc = ScgTmp(ctx);
                                fprintf(ctx->out, "  %%m%d = bitcast double %%v%d to i64\n", bc, in->args[a]);
                                snprintf(sval, sizeof(sval), "%%m%d", bc);
                            } else {
                                ScgEmitMIRCastVal(ctx, in->args[a], ak, MIR_TY_I64, sval, sizeof(sval));
                            }
                            int gp = ScgTmp(ctx);
                            fprintf(ctx->out, "  %%m%d = getelementptr inbounds [%d x i64], [%d x i64]* %%m%d, i64 0, i64 %d\n",
                                    gp, ac, ac, arr, a + 1);
                            fprintf(ctx->out, "  store i64 %s, i64* %%m%d, align 8\n", sval, gp);
                        }
                        fprintf(ctx->out, "  %%v%d = bitcast [%d x i64]* %%m%d to i8*\n", in->dst, ac, arr);
                    }
                    vty[in->dst] = MIR_TY_PTR;
                    break;
                }
                case MIR_CALL_INDIRECT: {
                    char fval[64];
                    MIRTypeKind fk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_PTR;
                    ScgEmitMIRCastVal(ctx, in->lhs, fk, MIR_TY_PTR, fval, sizeof(fval));
                    int fp = ScgTmp(ctx);
                    fprintf(ctx->out, "  %%m%d = bitcast i8* %s to %s (", fp, fval, dlt);
                    for (int a = 0; a < in->argc && a < 16; a++) {
                        MIRTypeKind ak = (in->args[a] >= 0 && in->args[a] < nv) ? vty[in->args[a]] : MIR_TY_I64;
                        fprintf(ctx->out, "%s%s", a ? ", " : "", ScgLlvmTyFromMIR(ak));
                    }
                    fprintf(ctx->out, ")*\n");
                    if (strcmp(dlt, "void") == 0 || in->dst < 0) {
                        fprintf(ctx->out, "  call void %%m%d(", fp);
                    } else {
                        fprintf(ctx->out, "  %%v%d = call %s %%m%d(", in->dst, dlt, fp);
                    }
                    for (int a = 0; a < in->argc && a < 16; a++) {
                        MIRTypeKind ak = (in->args[a] >= 0 && in->args[a] < nv) ? vty[in->args[a]] : MIR_TY_I64;
                        fprintf(ctx->out, "%s%s %%v%d", a ? ", " : "", ScgLlvmTyFromMIR(ak), in->args[a]);
                    }
                    fprintf(ctx->out, ")\n");
                    break;
                }
                case MIR_HANDLE:
                case MIR_ASSUME:
                    break;
                case MIR_PERFORM:
                case MIR_RESUME:
                    if (in->dst >= 0) {
                        if (in->lhs >= 0 && in->op == MIR_RESUME) {
                            char rv[64];
                            ScgEmitMIRCastVal(ctx, in->lhs, vty[in->lhs], dkind, rv, sizeof(rv));
                            fprintf(ctx->out, "  %%v%d = add %s %s, 0\n", in->dst, dlt, rv);
                        } else if (strcmp(dlt, "double") == 0) {
                            fprintf(ctx->out, "  %%v%d = fadd double 0.0, 0.0\n", in->dst);
                        } else if (strchr(dlt, '*')) {
                            fprintf(ctx->out, "  %%v%d = bitcast %s null to %s\n", in->dst, dlt, dlt);
                        } else {
                            fprintf(ctx->out, "  %%v%d = add %s 0, 0\n", in->dst, dlt);
                        }
                    }
                    break;
                case MIR_THROW: {
                    if (in->lhs >= 0) {
                        char ev[64];
                        ScgEmitMIRCastVal(ctx, in->lhs, vty[in->lhs], MIR_TY_STR, ev, sizeof(ev));
                        fprintf(ctx->out, "  call void @aksrt_panic(i8* %s)\n", ev);
                    } else {
                        fprintf(ctx->out, "  call void @aksrt_panic(i8* null)\n");
                    }
                    fprintf(ctx->out, "  unreachable\n");
                    int dl = ScgTmp(ctx);
                    fprintf(ctx->out, "mir_dead_%d:\n", dl);
                    break;
                }
                case MIR_ALLOCA: {
                    const char *elt = ScgLlvmTyFromMIR(alloc_ty[in->dst]);
                    fprintf(ctx->out, "  %%v%d = alloca %s, align 8\n", in->dst, elt);
                    if (b == 0 && param_idx < mfn->param_count) {
                        fprintf(ctx->out, "  store %s %%arg%d, %s* %%v%d, align 8\n", elt, param_idx, elt, in->dst);
                        param_idx++;
                    }
                    break;
                }
                case MIR_LOAD: {
                    MIRTypeKind elt_k = (in->lhs >= 0 && in->lhs < nv) ? alloc_ty[in->lhs] : dkind;
                    const char *elt = ScgLlvmTyFromMIR(elt_k);
                    fprintf(ctx->out, "  %%v%d = load %s, %s* %%v%d, align 8\n", in->dst, elt, elt, in->lhs);
                    vty[in->dst] = elt_k;
                    break;
                }
                case MIR_STORE: {
                    MIRTypeKind elt_k = (in->lhs >= 0 && in->lhs < nv) ? alloc_ty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind src_k = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    char sval[64];
                    ScgEmitMIRCastVal(ctx, in->rhs, src_k, elt_k, sval, sizeof(sval));
                    const char *elt = ScgLlvmTyFromMIR(elt_k);
                    fprintf(ctx->out, "  store %s %s, %s* %%v%d, align 8\n", elt, sval, elt, in->lhs);
                    break;
                }
                case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD: {
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    int is_fp = (dkind == MIR_TY_F64 || lk == MIR_TY_F64 || rk == MIR_TY_F64);
                    MIRTypeKind op_k = is_fp ? MIR_TY_F64 : dkind;
                    if (op_k == MIR_TY_I1) op_k = MIR_TY_I64;
                    vty[in->dst] = op_k;
                    char lval[64], rval[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, lk, op_k, lval, sizeof(lval));
                    ScgEmitMIRCastVal(ctx, in->rhs, rk, op_k, rval, sizeof(rval));
                    const char *olt = ScgLlvmTyFromMIR(op_k);
                    if (is_fp) {
                        const char *fop = (in->op == MIR_ADD) ? "fadd" : (in->op == MIR_SUB) ? "fsub" :
                                          (in->op == MIR_MUL) ? "fmul" : (in->op == MIR_DIV) ? "fdiv" : "frem";
                        fprintf(ctx->out, "  %%v%d = %s%s double %s, %s\n",
                                in->dst, fop, FpArithFlags(), lval, rval);
                    } else {
                        const char *iop = (in->op == MIR_ADD) ? "add" : (in->op == MIR_SUB) ? "sub" :
                                          (in->op == MIR_MUL) ? "mul" : (in->op == MIR_DIV) ? "sdiv" : "srem";
                        const char *fl = (in->op == MIR_ADD || in->op == MIR_SUB || in->op == MIR_MUL) ? IntArithFlags() : "";
                        fprintf(ctx->out, "  %%v%d = %s%s %s %s, %s\n",
                                in->dst, iop, fl, olt, lval, rval);
                    }
                    break;
                }
                case MIR_SHL: case MIR_SHR: case MIR_AND: case MIR_OR: case MIR_XOR: {
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    MIRTypeKind op_k = (dkind == MIR_TY_I32) ? MIR_TY_I32 : MIR_TY_I64;
                    vty[in->dst] = op_k;
                    char lval[64], rval[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, lk, op_k, lval, sizeof(lval));
                    ScgEmitMIRCastVal(ctx, in->rhs, rk, op_k, rval, sizeof(rval));
                    const char *bop = (in->op == MIR_SHL) ? "shl" : (in->op == MIR_SHR) ? "ashr" :
                                      (in->op == MIR_AND) ? "and" : (in->op == MIR_OR) ? "or" : "xor";
                    fprintf(ctx->out, "  %%v%d = %s %s %s, %s\n", in->dst, bop, ScgLlvmTyFromMIR(op_k), lval, rval);
                    break;
                }
                case MIR_LOG_AND: case MIR_LOG_OR: {
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I1;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I1;
                    char lval[64], rval[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, lk, MIR_TY_I1, lval, sizeof(lval));
                    ScgEmitMIRCastVal(ctx, in->rhs, rk, MIR_TY_I1, rval, sizeof(rval));
                    vty[in->dst] = MIR_TY_I1;
                    fprintf(ctx->out, "  %%v%d = %s i1 %s, %s\n",
                            in->dst, (in->op == MIR_LOG_AND) ? "and" : "or", lval, rval);
                    break;
                }
                case MIR_NEG: {
                    MIRTypeKind ok = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    if (ok == MIR_TY_F64) {
                        vty[in->dst] = MIR_TY_F64;
                        fprintf(ctx->out, "  %%v%d = fneg double %%v%d\n", in->dst, in->lhs);
                    } else {
                        vty[in->dst] = ok;
                        fprintf(ctx->out, "  %%v%d = sub %s 0, %%v%d\n", in->dst, ScgLlvmTyFromMIR(ok), in->lhs);
                    }
                    break;
                }
                case MIR_NOT: {
                    MIRTypeKind ok = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I1;
                    char bval[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, ok, MIR_TY_I1, bval, sizeof(bval));
                    vty[in->dst] = MIR_TY_I1;
                    fprintf(ctx->out, "  %%v%d = xor i1 %s, 1\n", in->dst, bval);
                    break;
                }
                case MIR_BITNOT:
                    vty[in->dst] = dkind;
                    fprintf(ctx->out, "  %%v%d = xor %s %%v%d, -1\n", in->dst, dlt, in->lhs);
                    break;
                case MIR_EQ: case MIR_NEQ: case MIR_LT: case MIR_GT: case MIR_LTE: case MIR_GTE: {
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    int is_fp = (lk == MIR_TY_F64 || rk == MIR_TY_F64);
                    MIRTypeKind op_k = is_fp ? MIR_TY_F64 : MIR_TY_I64;
                    char lval[64], rval[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, lk, op_k, lval, sizeof(lval));
                    ScgEmitMIRCastVal(ctx, in->rhs, rk, op_k, rval, sizeof(rval));
                    vty[in->dst] = MIR_TY_I1;
                    if (is_fp) {
                        const char *p = (in->op == MIR_EQ) ? "oeq" : (in->op == MIR_NEQ) ? "one" :
                                        (in->op == MIR_LT) ? "olt" : (in->op == MIR_GT) ? "ogt" :
                                        (in->op == MIR_LTE) ? "ole" : "oge";
                        fprintf(ctx->out, "  %%v%d = fcmp %s double %s, %s\n", in->dst, p, lval, rval);
                    } else {
                        const char *p = (in->op == MIR_EQ) ? "eq" : (in->op == MIR_NEQ) ? "ne" :
                                        (in->op == MIR_LT) ? "slt" : (in->op == MIR_GT) ? "sgt" :
                                        (in->op == MIR_LTE) ? "sle" : "sge";
                        fprintf(ctx->out, "  %%v%d = icmp %s i64 %s, %s\n", in->dst, p, lval, rval);
                    }
                    break;
                }
                case MIR_CAST: {
                    MIRTypeKind sk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    char cval[64];
                    ScgEmitMIRCastVal(ctx, in->lhs, sk, dkind, cval, sizeof(cval));
                    if (dkind == MIR_TY_F64) {
                        fprintf(ctx->out, "  %%v%d = fadd double %s, 0.0\n", in->dst, cval);
                    } else if (strchr(dlt, '*') != NULL) {
                        fprintf(ctx->out, "  %%v%d = bitcast %s %s to %s\n", in->dst, dlt, cval, dlt);
                    } else {
                        fprintf(ctx->out, "  %%v%d = add %s %s, 0\n", in->dst, dlt, cval);
                    }
                    break;
                }
                case MIR_CALL: {
                    ScgFnSig *cs = in->sval ? ScgLookupFnSig(ctx, in->sval) : NULL;
                    const char *crt = cs ? cs->ret_type : dlt;
                    const char *callcc = (cs && !gDebugBuild && strcmp(in->sval, "main") != 0) ? "fastcc " : "";
                    char argbufs[16][64];
                    const char *argtys[16];
                    for (int a = 0; a < in->argc && a < 16; a++) {
                        MIRTypeKind ak = (in->args[a] >= 0 && in->args[a] < nv) ? vty[in->args[a]] : MIR_TY_I64;
                        const char *expected_at = (cs && a < cs->param_count) ? cs->param_types[a] : ScgLlvmTyFromMIR(ak);
                        MIRTypeKind ek = strcmp(expected_at, "double") == 0 ? MIR_TY_F64 :
                                         strcmp(expected_at, "i1") == 0 ? MIR_TY_I1 :
                                         strcmp(expected_at, "i32") == 0 ? MIR_TY_I32 :
                                         strcmp(expected_at, "i8*") == 0 ? MIR_TY_STR :
                                         strcmp(expected_at, "i64*") == 0 ? MIR_TY_ARRAY : MIR_TY_I64;
                        argtys[a] = expected_at;
                        ScgEmitMIRCastVal(ctx, in->args[a], ak, ek, argbufs[a], sizeof(argbufs[a]));
                    }
                    if (strcmp(crt, "void") == 0 || in->dst < 0) {
                        fprintf(ctx->out, "  call %svoid @%s(", callcc, in->sval ? in->sval : "anon");
                    } else {
                        fprintf(ctx->out, "  %%v%d = call %s%s @%s(", in->dst, callcc, crt, in->sval ? in->sval : "anon");
                        vty[in->dst] = strcmp(crt, "double") == 0 ? MIR_TY_F64 :
                                       strcmp(crt, "i1") == 0 ? MIR_TY_I1 :
                                       strcmp(crt, "i32") == 0 ? MIR_TY_I32 :
                                       strcmp(crt, "i8*") == 0 ? MIR_TY_STR :
                                       strcmp(crt, "i64*") == 0 ? MIR_TY_ARRAY : MIR_TY_I64;
                    }
                    for (int a = 0; a < in->argc && a < 16; a++) {
                        fprintf(ctx->out, "%s%s %s", a ? ", " : "", argtys[a], argbufs[a]);
                    }
                    fprintf(ctx->out, ")\n");
                    break;
                }
                case MIR_PHI:
                    fprintf(ctx->out, "  %%v%d = phi %s ", in->dst, dlt);
                    for (int a = 0; a < in->argc && a < bb->pred_count; a++) {
                        int pb = bb->preds[a];
                        fprintf(ctx->out, "%s[ %%v%d, %%%s%d ]",
                                a ? ", " : "", in->args[a],
                                pb == 0 ? "entry" : "mir_bb", pb == 0 ? 0 : pb);
                    }
                    fprintf(ctx->out, "\n");
                    break;
                case MIR_BR:
                    fprintf(ctx->out, "  br label %%mir_bb%d\n", in->target_bb);
                    emitted_term = 1;
                    break;
                case MIR_CONDBR: {
                    MIRTypeKind ck = (in->cond >= 0 && in->cond < nv) ? vty[in->cond] : MIR_TY_I1;
                    char cval[64];
                    ScgEmitMIRCastVal(ctx, in->cond, ck, MIR_TY_I1, cval, sizeof(cval));
                    fprintf(ctx->out, "  br i1 %s, label %%mir_bb%d, label %%mir_bb%d\n",
                            cval, in->target_bb, in->else_bb);
                    emitted_term = 1;
                    break;
                }
                case MIR_RET:
                    if (strcmp(ret_lt, "void") == 0 || in->lhs < 0) {
                        ScgEmitMIRZeroRet(ctx->out, ret_lt);
                    } else {
                        MIRTypeKind sk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                        MIRTypeKind rk = mfn->ret_ty.kind;
                        char rval[64];
                        ScgEmitMIRCastVal(ctx, in->lhs, sk, rk, rval, sizeof(rval));
                        fprintf(ctx->out, "  ret %s %s\n", ret_lt, rval);
                    }
                    emitted_term = 1;
                    break;
                case MIR_UNREACHABLE:
                    fprintf(ctx->out, "  unreachable\n");
                    emitted_term = 1;
                    break;
                default:
                    break;
            }
        }
        if (!emitted_term) {
            ScgEmitMIRZeroRet(ctx->out, ret_lt);
        }
    }

    free(vty);
    free(alloc_ty);
    free(is_alloca);
    fprintf(ctx->out, "}\n");
}

typedef struct {
    char (*visited)[512];
    int visited_count;
    int visited_cap;
    Node **top_stmts;
    int top_count;
    int top_cap;
    Node **imported_asts;
    int imported_count;
    int imported_cap;
    int has_user_main;
    MIRModule *cur_mir;
} ScgModuleState;

static void ScgEmitProgramWithImports(SCGCtx *ctx, Node *program, ScgModuleState *st) {
    if (!program || (program->type != NPROGRAM && program->type != NBLOCK)) return;
    MIRModule *prev_mir = st->cur_mir;
    MIRModule *local_mir = MIRLowerProgram(program, NULL);
    if (local_mir) {
        MIRRunStandardPasses(local_mir);
        MIRVerify(local_mir, stderr);
        if (getenv("AKS_DUMP_MIR")) MIRDump(local_mir, stderr);
    }
    st->cur_mir = local_mir;

    for (int i = 0; i < program->block.count; i++) {
        Node *stmt = program->block.stmts[i];
        if (stmt && stmt->type == NFNDECL) {
            ScgRegisterFnSig(ctx, stmt);
        } else if (stmt && stmt->type == NSTRUCTDECL) {
            ScgRegisterStruct(ctx, stmt);
        }
    }
    for (int i = 0; i < program->block.count; i++) {
        Node *stmt = program->block.stmts[i];
        if (!stmt) continue;
        if (stmt->type == NIMPORT && stmt->single.var && !stmt->decl.isconstflag) {
            const char *path = stmt->single.var;
            char *resolved = PkgResolveImport(path, ctx->comp->currentfilepath);
            char finalpath[512];
            snprintf(finalpath, sizeof(finalpath), "%s", resolved ? resolved : path);
            if (resolved) free(resolved);
            int seen = 0;
            for (int v = 0; v < st->visited_count; v++) {
                if (strcmp(st->visited[v], finalpath) == 0) { seen = 1; break; }
            }
            if (seen) continue;
            if (st->visited_count >= st->visited_cap) {
                int nc = st->visited_cap ? st->visited_cap * 2 : 32;
                char (*nv)[512] = (char (*)[512])realloc(st->visited, (size_t)nc * 512);
                if (!nv) { ctx->had_error = 1; continue; }
                st->visited = nv; st->visited_cap = nc;
            }
            snprintf(st->visited[st->visited_count++], 512, "%s", finalpath);
            size_t plen = strlen(finalpath);
            int is_c = stmt->single.is_c || (plen >= 2 && strcmp(finalpath + plen - 2, ".h") == 0);
            char *src = is_c ? AKSBindHeadersToStr(finalpath, 0, NULL) : ScgReadFile(finalpath);
            if (!src) {
                fprintf(stderr, "staticcodegen: could not open imported module '%s'\n", finalpath);
                ctx->had_error = 1;
                continue;
            }
            int parse_err = 0;
            Node *imp_ast = Parse(src, &parse_err);
            free(src);
            if (parse_err || !imp_ast) {
                if (imp_ast) NodeFree(imp_ast);
                fprintf(stderr, "staticcodegen: parse failed for imported module '%s'\n", finalpath);
                ctx->had_error = 1;
                continue;
            }
            char saved_path[512];
            snprintf(saved_path, sizeof(saved_path), "%s", ctx->comp->currentfilepath);
            snprintf(ctx->comp->currentfilepath, sizeof(ctx->comp->currentfilepath), "%s", finalpath);
            TyperRun(ctx->comp, imp_ast);
            ScgEmitProgramWithImports(ctx, imp_ast, st);
            snprintf(ctx->comp->currentfilepath, sizeof(ctx->comp->currentfilepath), "%s", saved_path);
            if (st->imported_count >= st->imported_cap) {
                int nc = st->imported_cap ? st->imported_cap * 2 : 32;
                Node **na = (Node **)realloc(st->imported_asts, (size_t)nc * sizeof(Node *));
                if (na) { st->imported_asts = na; st->imported_cap = nc; }
            }
            if (st->imported_count < st->imported_cap) st->imported_asts[st->imported_count++] = imp_ast;
            else NodeFree(imp_ast);
        } else if (stmt->type == NFNDECL) {
            if (stmt->fn.name && strcmp(stmt->fn.name, "main") == 0) st->has_user_main = 1;
            const MIRFunc *mfn = ScgFindMIRFunc(st->cur_mir, stmt->fn.name);
            if (ScgCanEmitMIRFunc(ctx, mfn, stmt)) {
                ScgEmitMIRFunc(ctx, mfn, stmt);
            } else {
                EmitFn(ctx, stmt);
            }
        } else if (stmt->type == NSTRUCTDECL || stmt->type == NENUMDECL) {
            /* Type declarations already registered in pass 1 */
        } else if (stmt->type == NMODULE && stmt->single.expr) {
            ScgEmitProgramWithImports(ctx, stmt->single.expr, st);
        } else {
            if (st->top_count >= st->top_cap) {
                int nc = st->top_cap ? st->top_cap * 2 : 64;
                Node **na = (Node **)realloc(st->top_stmts, (size_t)nc * sizeof(Node *));
                if (!na) ctx->had_error = 1;
                else { st->top_stmts = na; st->top_cap = nc; }
            }
            if (st->top_count < st->top_cap) st->top_stmts[st->top_count++] = stmt;
        }
    }

    if (local_mir) {
        for (int i = 0; i < local_mir->func_count; i++) {
            const MIRFunc *cmf = &local_mir->funcs[i];
            if (cmf->is_closure && ScgCanEmitMIRFunc(ctx, cmf, NULL)) {
                ScgEmitMIRFunc(ctx, cmf, NULL);
            }
        }
        MIRFreeModule(local_mir);
    }
    st->cur_mir = prev_mir;
}

/* Public entry point */

int StaticCodeGenEmitTarget(Compiler *c, Node *program, const char *outpath, const char *target_triple, int lto, const char *pgo_profile, const char *pgo_use) {
    FILE *f = fopen(outpath, "w");
    if (!f) {
        fprintf(stderr, "staticcodegen: cannot open output file '%s'\n", outpath);
        return 0;
    }
    SCGCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.comp = c;
    ctx.out  = f;
    ctx.debug_mode = gDebugBuild;
    ctx.target_triple = target_triple;
    ctx.lto = lto;
    ctx.pgo_profile = pgo_profile;
    ctx.pgo_use = pgo_use;

    EmitModuleHeader(&ctx, outpath);

    ScgModuleState *st = (ScgModuleState *)calloc(1, sizeof(ScgModuleState));
    if (st && program && program->type == NPROGRAM) {
        ScgEmitProgramWithImports(&ctx, program, st);
    }

    if (!st || !st->has_user_main) {
        /* Emit C-compatible main entry point running top-level statements */
        ctx.slot_count = 0;
        memset(ctx.slot_names, 0, sizeof(ctx.slot_names));
        memset(ctx.slot_llvm_types, 0, sizeof(ctx.slot_llvm_types));
        memset(ctx.slot_types, 0, sizeof(ctx.slot_types));
        memset(ctx.is_direct, 0, sizeof(ctx.is_direct));
        memset(ctx.direct_argidx, 0, sizeof(ctx.direct_argidx));
        fprintf(f, "\ndefine i32 @main() {\n");
        fprintf(f, "entry:\n");
        if (st) {
            for (int i = 0; i < st->top_count; i++) {
                EmitStmt(&ctx, st->top_stmts[i]);
            }
        }
        fprintf(f, "  ret i32 0\n");
        fprintf(f, "}\n\n");
    }

    if (ctx.str_decl_count > 0) {
        fprintf(f, "; String literals\n");
        for (int i = 0; i < ctx.str_decl_count; i++) {
            fprintf(f, "%s\n", ctx.str_decls[i]);
            free(ctx.str_decls[i]);
        }
        fprintf(f, "\n");
    }
    free(ctx.str_decls);
    free(ctx.fn_sigs);
    free(ctx.structs);
    free(ctx.defer_stack);
    for (int i = 0; i < ctx.loop_meta_count; i++) free(ctx.loop_metas[i]);
    free(ctx.loop_metas);
    if (st) {
        for (int i = 0; i < st->imported_count; i++) NodeFree(st->imported_asts[i]);
        free(st->imported_asts);
        free(st->top_stmts);
        free(st->visited);
        free(st);
    }

    /* Multi-architecture optimization metadata: LTO, PGO, and Loop Auto-Vectorization */
    if (lto) {
        fprintf(f, "; Link-Time Optimization (LTO) Module Flags\n");
        fprintf(f, "!llvm.module.flags = !{!10, !11}\n");
        fprintf(f, "!10 = !{i32 1, !\"ThinLTO\", i32 1}\n");
        fprintf(f, "!11 = !{i32 1, !\"EnableSplitLTOUnit\", i32 1}\n\n");
    }
    if (pgo_profile) {
        fprintf(f, "; Profile-Guided Optimization (PGO) Instrumentation\n");
        fprintf(f, "@__llvm_profile_filename = hidden constant [%d x i8] c\"%s\\00\"\n",
                (int)strlen(pgo_profile) + 1, pgo_profile);
    }
    fprintf(f, "; Automated Loop Vectorization and Unrolling Metadata\n");
    fprintf(f, "!0 = distinct !{!0, !1, !2}\n");
    fprintf(f, "!1 = !{!\"llvm.loop.vectorize.enable\", i1 1}\n");
    fprintf(f, "!2 = !{!\"llvm.loop.unroll.count\", i32 4}\n");

    fclose(f);
    return ctx.had_error ? 0 : 1;
}

int StaticCodeGenEmit(Compiler *c, Node *program, const char *outpath) {
    return StaticCodeGenEmitTarget(c, program, outpath, NULL, 0, NULL, NULL);
}

/* Enforced static borrow/lifetime check */

static int StaticFindLocalIdx(const char **locals, int count, const char *name) {
    if (!name) return -1;
    for (int i = count - 1; i >= 0; i--) {
        if (locals[i] && strcmp(locals[i], name) == 0) return i;
    }
    return -1;
}

static int StaticIsCopyTypeName(const char *t) {
    if (!t || !t[0]) return 1;
    if (t[0] == '&' || t[0] == '*') return 1;
    if (!strcmp(t, "int") || !strcmp(t, "float") || !strcmp(t, "bool") ||
        !strcmp(t, "void") || !strcmp(t, "i64") || !strcmp(t, "i32") ||
        !strcmp(t, "i16") || !strcmp(t, "i8") || !strcmp(t, "u64") ||
        !strcmp(t, "u32") || !strcmp(t, "u16") || !strcmp(t, "u8") ||
        !strcmp(t, "f64") || !strcmp(t, "f32")) {
        return 1;
    }
    return 0;
}

typedef struct {
    const char *locals[MAXLOCALS];
    const char *types[MAXLOCALS];
    int sym_ids[MAXLOCALS];
    int is_param[MAXLOCALS];
    int is_mut_borrowed[MAXLOCALS];   /* >0 if actively mutably borrowed */
    int is_immut_borrowed[MAXLOCALS]; /* >0 if actively immutably borrowed */
    int is_moved[MAXLOCALS];
    int borrowed_from[MAXLOCALS];     /* local index this ref variable borrows, or -1 */
    int count;
} StaticBorrowCtx;

static void StaticEmitDiag(Compiler *c, int line, const char *code, const char *msg, const char *span_lbl, const char *note) {
    if (c->currentfilepath[0] != '\0' && line > 0) {
        Diagnostic diag;
        DiagnosticInit(&diag, DIAG_ERROR, code, msg);
        DiagnosticAddSpan(&diag, c->currentfilepath, line, 1, 4, span_lbl, 1);
        if (note) DiagnosticSetNote(&diag, note);
        DiagnosticEmit(&diag);
    }
    fprintf(stderr, "error[%s]: %s\n", code, msg);
    c->error_count++;
    c->haderror = 1;
}

static void ValidateStaticNodeBorrows(Compiler *c, Node *n, StaticBorrowCtx *ctx) {
    if (!n || !c || !ctx) return;
    switch (n->type) {
    case NVARDECL:
    case NCONSTDECL: {
        if (n->decl.init) {
            ValidateStaticNodeBorrows(c, n->decl.init, ctx);
        }
        if (n->decl.name && ctx->count < MAXLOCALS) {
            int idx = ctx->count++;
            ctx->locals[idx] = n->decl.name;
            ctx->types[idx] = n->decl.tname ? n->decl.tname : "";
            ctx->sym_ids[idx] = n->borrow_sym_id > 0 ? n->borrow_sym_id : idx + 1;
            ctx->is_param[idx] = 0;
            ctx->is_mut_borrowed[idx] = 0;
            ctx->is_immut_borrowed[idx] = 0;
            ctx->is_moved[idx] = 0;
            ctx->borrowed_from[idx] = -1;
            if (n->decl.init) {
                Node *init = n->decl.init;
                if (init->type == NREF || init->type == NMUTREF) {
                    int is_mut = (init->type == NMUTREF);
                    Node *op = init->refnode.expr;
                    while (op && op->type == NMEMBER) op = op->member.obj;
                    while (op && op->type == NINDEX) op = op->index.arr;
                    if (op && op->type == NIDENT) {
                        int src_i = StaticFindLocalIdx(ctx->locals, idx, op->sval);
                        if (src_i >= 0) {
                            if (is_mut && (ctx->is_mut_borrowed[src_i] || ctx->is_immut_borrowed[src_i])) {
                                char dmsg[256];
                                snprintf(dmsg, sizeof(dmsg), "cannot borrow `%s` as mutable while already borrowed", op->sval);
                                StaticEmitDiag(c, n->line, ctx->is_mut_borrowed[src_i] ? "E0499" : "E0502", dmsg, "conflicting borrow occurs here", NULL);
                            } else if (!is_mut && ctx->is_mut_borrowed[src_i]) {
                                char dmsg[256];
                                snprintf(dmsg, sizeof(dmsg), "cannot borrow `%s` as immutable because it is also borrowed as mutable", op->sval);
                                StaticEmitDiag(c, n->line, "E0502", dmsg, "immutable borrow occurs here", NULL);
                            }
                            if (is_mut) ctx->is_mut_borrowed[src_i]++;
                            else ctx->is_immut_borrowed[src_i]++;
                            ctx->borrowed_from[idx] = src_i;
                        }
                    }
                } else if (init->type == NIDENT) {
                    int src_i = StaticFindLocalIdx(ctx->locals, idx, init->sval);
                    if (src_i >= 0 && !StaticIsCopyTypeName(ctx->types[src_i])) {
                        if (ctx->is_mut_borrowed[src_i] || ctx->is_immut_borrowed[src_i]) {
                            char dmsg[256];
                            snprintf(dmsg, sizeof(dmsg), "cannot move out of `%s` because it is borrowed", init->sval);
                            StaticEmitDiag(c, n->line, "E0505", dmsg, "move out of borrowed variable occurs here", NULL);
                        }
                        ctx->is_moved[src_i] = 1;
                    }
                }
            }
        }
        break;
    }
    case NASSIGN: {
        ValidateStaticNodeBorrows(c, n->assign.value, ctx);
        Node *t = n->assign.target;
        while (t && t->type == NMEMBER) t = t->member.obj;
        while (t && t->type == NINDEX) t = t->index.arr;
        if (t && t->type == NIDENT) {
            int ti = StaticFindLocalIdx(ctx->locals, ctx->count, t->sval);
            if (ti >= 0) {
                if (ctx->is_mut_borrowed[ti] || ctx->is_immut_borrowed[ti]) {
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "cannot assign to `%s` because it is borrowed", t->sval);
                    StaticEmitDiag(c, n->line, "E0506", dmsg, "assignment to borrowed variable occurs here", NULL);
                }
                ctx->is_moved[ti] = 0;
            }
        } else {
            ValidateStaticNodeBorrows(c, n->assign.target, ctx);
        }
        if (n->assign.value && n->assign.value->type == NIDENT) {
            int si = StaticFindLocalIdx(ctx->locals, ctx->count, n->assign.value->sval);
            if (si >= 0 && !StaticIsCopyTypeName(ctx->types[si])) {
                ctx->is_moved[si] = 1;
            }
        }
        break;
    }
    case NRETURN:
        if (n->single.expr) {
            int returns_local_ref = 0;
            Node *q[32];
            int qh = 0, qt = 0;
            q[qt++] = n->single.expr;
            while (qh < qt && !returns_local_ref) {
                Node *e = q[qh++];
                if (!e) continue;
                if (e->type == NREF || e->type == NMUTREF) {
                    Node *op = e->refnode.expr;
                    while (op && op->type == NMEMBER) op = op->member.obj;
                    while (op && op->type == NINDEX) op = op->index.arr;
                    if (op && op->type == NIDENT && StaticFindLocalIdx(ctx->locals, ctx->count, op->sval) >= 0) {
                        returns_local_ref = 1;
                    }
                } else if (e->type == NIDENT) {
                    int ri = StaticFindLocalIdx(ctx->locals, ctx->count, e->sval);
                    if (ri >= 0 && ctx->borrowed_from[ri] >= 0 && !ctx->is_param[ctx->borrowed_from[ri]]) {
                        returns_local_ref = 1;
                    }
                } else if (e->type == NTUPLE) {
                    for (int i = 0; i < e->tuple.count && qt < 32; i++) q[qt++] = e->tuple.elems[i];
                } else if (e->type == NARRLIT) {
                    for (int i = 0; i < e->arrlit.count && qt < 32; i++) q[qt++] = e->arrlit.elems[i];
                } else if (e->type == NSTRUCTINIT) {
                    for (int i = 0; i < e->structinit.fc && qt < 32; i++) q[qt++] = e->structinit.fvals[i];
                } else if (e->type == NTERNARY) {
                    if (qt < 32) q[qt++] = e->ternary.tval;
                    if (qt < 32) q[qt++] = e->ternary.fval;
                }
            }
            if (returns_local_ref) {
                StaticEmitDiag(c, n->line, "E0515", "cannot return reference to local variable in static mode",
                               "returns a reference to data owned by the current function",
                               "functions cannot return references to local variables; return an owned value instead");
            } else {
                ValidateStaticNodeBorrows(c, n->single.expr, ctx);
            }
        }
        break;
    case NIDENT: {
        int i = StaticFindLocalIdx(ctx->locals, ctx->count, n->sval);
        if (i >= 0 && ctx->is_moved[i]) {
            char dmsg[256];
            snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->sval);
            StaticEmitDiag(c, n->line, "E0382", dmsg, "value used here after move",
                           "value was moved because it does not implement the `Copy` trait");
        }
        break;
    }
    case NBLOCK:
    case NPROGRAM: {
        int saved_count = ctx->count;
        for (int i = 0; i < n->block.count; i++) {
            ValidateStaticNodeBorrows(c, n->block.stmts[i], ctx);
        }
        for (int i = saved_count; i < ctx->count; i++) {
            int bf = ctx->borrowed_from[i];
            if (bf >= 0 && bf < saved_count) {
                if (ctx->is_mut_borrowed[bf] > 0) ctx->is_mut_borrowed[bf]--;
                if (ctx->is_immut_borrowed[bf] > 0) ctx->is_immut_borrowed[bf]--;
            }
        }
        ctx->count = saved_count;
        break;
    }
    case NIF: {
        ValidateStaticNodeBorrows(c, n->ifn.cond, ctx);
        StaticBorrowCtx then_ctx = *ctx;
        StaticBorrowCtx else_ctx = *ctx;
        ValidateStaticNodeBorrows(c, n->ifn.then, &then_ctx);
        if (n->ifn.els) ValidateStaticNodeBorrows(c, n->ifn.els, &else_ctx);
        for (int i = 0; i < ctx->count; i++) {
            ctx->is_moved[i] = n->ifn.els
                ? (then_ctx.is_moved[i] || else_ctx.is_moved[i])
                : (ctx->is_moved[i] || then_ctx.is_moved[i]);
            if (then_ctx.is_mut_borrowed[i] > ctx->is_mut_borrowed[i]) ctx->is_mut_borrowed[i] = then_ctx.is_mut_borrowed[i];
            if (else_ctx.is_mut_borrowed[i] > ctx->is_mut_borrowed[i]) ctx->is_mut_borrowed[i] = else_ctx.is_mut_borrowed[i];
            if (then_ctx.is_immut_borrowed[i] > ctx->is_immut_borrowed[i]) ctx->is_immut_borrowed[i] = then_ctx.is_immut_borrowed[i];
            if (else_ctx.is_immut_borrowed[i] > ctx->is_immut_borrowed[i]) ctx->is_immut_borrowed[i] = else_ctx.is_immut_borrowed[i];
        }
        break;
    }
    case NWHILE:
        ValidateStaticNodeBorrows(c, n->whilen.cond, ctx);
        ValidateStaticNodeBorrows(c, n->whilen.body, ctx);
        break;
    case NFOR:
        ValidateStaticNodeBorrows(c, n->forn.init, ctx);
        ValidateStaticNodeBorrows(c, n->forn.cond, ctx);
        ValidateStaticNodeBorrows(c, n->forn.body, ctx);
        ValidateStaticNodeBorrows(c, n->forn.post, ctx);
        break;
    case NBINOP:
        ValidateStaticNodeBorrows(c, n->binop.left, ctx);
        ValidateStaticNodeBorrows(c, n->binop.right, ctx);
        break;
    case NUNOP:
        ValidateStaticNodeBorrows(c, n->unop.operand, ctx);
        break;
    case NREF:
    case NMUTREF:
        ValidateStaticNodeBorrows(c, n->refnode.expr, ctx);
        break;
    case NCALL:
        ValidateStaticNodeBorrows(c, n->call.callee, ctx);
        for (int i = 0; i < n->call.argc; i++) {
            ValidateStaticNodeBorrows(c, n->call.args[i], ctx);
        }
        break;
    case NPRINT:
    case NEXPRSTMT:
    case NDEFER:
    case NERRDEFER:
    case NTHROW:
        ValidateStaticNodeBorrows(c, n->single.expr, ctx);
        break;
    case NTERNARY:
        ValidateStaticNodeBorrows(c, n->ternary.cond, ctx);
        ValidateStaticNodeBorrows(c, n->ternary.tval, ctx);
        ValidateStaticNodeBorrows(c, n->ternary.fval, ctx);
        break;
    case NFORIN: {
        ValidateStaticNodeBorrows(c, n->forin.iter, ctx);
        int sc = ctx->count;
        if (n->forin.var && ctx->count < MAXLOCALS) {
            int vi = ctx->count++;
            ctx->locals[vi] = n->forin.var;
            ctx->types[vi] = "";
            ctx->borrowed_from[vi] = -1;
        }
        ValidateStaticNodeBorrows(c, n->forin.body, ctx);
        ctx->count = sc;
        break;
    }
    case NMATCH:
        ValidateStaticNodeBorrows(c, n->match.expr, ctx);
        for (int i = 0; i < n->match.count; i++) {
            if (n->match.guards) ValidateStaticNodeBorrows(c, n->match.guards[i], ctx);
            if (n->match.bodies) ValidateStaticNodeBorrows(c, n->match.bodies[i], ctx);
        }
        break;
    case NTRYCATCH:
        ValidateStaticNodeBorrows(c, n->trycatch.tryblock, ctx);
        ValidateStaticNodeBorrows(c, n->trycatch.catchblock, ctx);
        ValidateStaticNodeBorrows(c, n->trycatch.finallyblock, ctx);
        break;
    case NREGION:
        ValidateStaticNodeBorrows(c, n->region.body, ctx);
        break;
    case NNURSERY:
        ValidateStaticNodeBorrows(c, n->nursery.body, ctx);
        break;
    case NTUPLE:
        for (int i = 0; i < n->tuple.count; i++) ValidateStaticNodeBorrows(c, n->tuple.elems[i], ctx);
        break;
    case NARRLIT:
        for (int i = 0; i < n->arrlit.count; i++) ValidateStaticNodeBorrows(c, n->arrlit.elems[i], ctx);
        break;
    case NMAPLIT:
        for (int i = 0; i < n->maplit.count; i++) ValidateStaticNodeBorrows(c, n->maplit.vals[i], ctx);
        break;
    case NSTRUCTINIT:
        ValidateStaticNodeBorrows(c, n->structinit.spread, ctx);
        for (int i = 0; i < n->structinit.fc; i++) ValidateStaticNodeBorrows(c, n->structinit.fvals[i], ctx);
        break;
    case NCAST:
        ValidateStaticNodeBorrows(c, n->cast.expr, ctx);
        break;
    case NUNSAFE:
        break;
    default:
        break;
    }
}

void StaticBorrowCheck(Compiler *c, Node *fn_node) {
    if (!fn_node || !c) return;
    StaticBorrowCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    for (int i = 0; i < MAXLOCALS; i++) ctx.borrowed_from[i] = -1;
    if (fn_node->type == NFNDECL) {
        for (int p = 0; p < fn_node->fn.pc && ctx.count < MAXLOCALS; p++) {
            if (fn_node->fn.pnames && fn_node->fn.pnames[p]) {
                int idx = ctx.count++;
                ctx.locals[idx] = fn_node->fn.pnames[p];
                ctx.types[idx] = (fn_node->fn.ptypes && fn_node->fn.ptypes[p]) ? fn_node->fn.ptypes[p] : "";
                ctx.is_param[idx] = 1;
            }
        }
        if (fn_node->fn.body) {
            ValidateStaticNodeBorrows(c, fn_node->fn.body, &ctx);
        }
    }
}

void StaticLifetimeInfer(Compiler *c, Node *fn_node) {
    if (!fn_node || !c || fn_node->type != NFNDECL) return;
    if (fn_node->fn.ret && fn_node->fn.ret[0] == '&') {
        int ref_params = 0;
        for (int i = 0; i < fn_node->fn.pc; i++) {
            if (fn_node->fn.ptypes && fn_node->fn.ptypes[i] && fn_node->fn.ptypes[i][0] == '&') {
                ref_params++;
            }
        }
        if (ref_params == 0 && fn_node->fn.lifetime_count == 0) {
            StaticEmitDiag(c, fn_node->line, "E0106",
                           "missing lifetime specifier on return reference without reference parameter source",
                           "expected named lifetime parameter or '&T' input reference",
                           NULL);
        }
    }
    StaticBorrowCheck(c, fn_node);
}

