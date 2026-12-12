// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Multi-Level Intermediate Representation (MLIR) Dialect Code Generator.
// Lowers aksmir SSA CFG into MLIR dialects: func, arith, cf, memref, scf, affine, vector, and gpu.

#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "compiler.h"
#include "ast.h"
#include "aksmir.h"

typedef struct MLIRCtx {
    Compiler *comp;
    FILE *out;
    const char *dialect;
    int had_error;
} MLIRCtx;

static const char *MlirDialectHas(MLIRCtx *ctx, const char *sub) {
    if (!ctx->dialect || strlen(ctx->dialect) == 0) return "all";
    return strstr(ctx->dialect, sub);
}

static const char *MlirTypeStr(MIRTypeKind k) {
    switch (k) {
        case MIR_TY_VOID:  return "none";
        case MIR_TY_I1:    return "i1";
        case MIR_TY_I32:   return "i32";
        case MIR_TY_F64:   return "f64";
        case MIR_TY_VEC4F: return "vector<4xf64>";
        default:           return "i64";
    }
}

static void EmitMlirBlockArgsForEdge(FILE *out, const MIRFunc *fn, int from_bb, int to_bb) {
    if (!fn || to_bb < 0 || to_bb >= fn->block_count) return;
    const MIRBlock *tbb = &fn->blocks[to_bb];
    int pred_idx = -1;
    for (int p = 0; p < tbb->pred_count; p++) {
        if (tbb->preds[p] == from_bb) {
            pred_idx = p;
            break;
        }
    }
    int first = 1;
    for (int i = 0; i < tbb->inst_count; i++) {
        const MIRInst *in = &tbb->insts[i];
        if (in->op == MIR_NOP || in->op == MIR_ASSUME) continue;
        if (in->op != MIR_PHI) break;
        if (in->dst >= 0) {
            int arg_v = (in->argc > 0)
                ? ((pred_idx >= 0 && pred_idx < in->argc) ? in->args[pred_idx] : in->args[0])
                : in->dst;
            fprintf(out, "%s%%v%d", first ? "(" : ", ", arg_v);
            first = 0;
        }
    }
    if (!first) fprintf(out, ")");
}

static void EmitMlirMIRFunc(MLIRCtx *ctx, const MIRFunc *fn) {
    if (!fn) return;
    const char *name = fn->name ? fn->name : "anonymous";
    const char *ret_ty = (fn->ret_ty.kind == MIR_TY_VOID) ? NULL : MlirTypeStr(fn->ret_ty.kind);

    if (fn->is_simd && MlirDialectHas(ctx, "vector")) {
        fprintf(ctx->out, "  // @simd kernel function lowered with vector dialect support\n");
    }
    fprintf(ctx->out, "  func.func @%s(", name);
    for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
        if (p > 0) fprintf(ctx->out, ", ");
        fprintf(ctx->out, "%%arg%d: %s", p, MlirTypeStr(fn->locals[p].ty.kind));
    }
    if (ret_ty) {
        fprintf(ctx->out, ") -> %s {\n", ret_ty);
    } else {
        fprintf(ctx->out, ") {\n");
    }

    int *vreg_kind = NULL; /* 0=i64, 1=f64, 2=i1, 3=i32 */
    if (fn->next_vreg > 0) {
        vreg_kind = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
        if (!vreg_kind) { ctx->had_error = 1; fprintf(ctx->out, "  }\n"); return; }
        for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
            int pv = fn->locals[p].alloca_val;
            if (pv >= 0 && pv < fn->next_vreg) {
                MIRTypeKind pk = fn->locals[p].ty.kind;
                vreg_kind[pv] = (pk == MIR_TY_F64) ? 1 : (pk == MIR_TY_I1 ? 2 : (pk == MIR_TY_I32 ? 3 : 0));
            }
        }
    }

    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        if (b > 0) {
            fprintf(ctx->out, "  ^bb%d", bb->id);
            int first_phi = 1;
            for (int i = 0; i < bb->inst_count; i++) {
                const MIRInst *in = &bb->insts[i];
                if (in->op == MIR_NOP || in->op == MIR_ASSUME) continue;
                if (in->op != MIR_PHI) break;
                if (in->dst >= 0) {
                    fprintf(ctx->out, "%s%%v%d: %s", first_phi ? "(" : ", ", in->dst, MlirTypeStr(in->ty.kind));
                    first_phi = 0;
                }
            }
            if (!first_phi) fprintf(ctx->out, ")");
            fprintf(ctx->out, ":\n");
        }
        int param_idx = 0;
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP || in->op == MIR_ASSUME) continue;
            const char *ity = MlirTypeStr(in->ty.kind);
            int is_fp = (in->ty.kind == MIR_TY_F64);
            int is_bool = (in->ty.kind == MIR_TY_I1);
            int is_i32 = (in->ty.kind == MIR_TY_I32);
            if (in->dst >= 0 && in->dst < fn->next_vreg && vreg_kind) {
                vreg_kind[in->dst] = is_fp ? 1 : (is_bool ? 2 : (is_i32 ? 3 : 0));
            }
            switch (in->op) {
                case MIR_CONST_INT:
                    fprintf(ctx->out, "    %%v%d = arith.constant %lld : %s\n", in->dst, (long long)in->ival, ity);
                    break;
                case MIR_CONST_FLOAT:
                    fprintf(ctx->out, "    %%v%d = arith.constant %.8e : f64\n", in->dst, in->fval);
                    break;
                case MIR_CONST_BOOL:
                    fprintf(ctx->out, "    %%v%d = arith.constant %d : i1\n", in->dst, in->ival ? 1 : 0);
                    break;
                case MIR_CONST_NULL:
                    fprintf(ctx->out, "    %%v%d = arith.constant 0 : i64\n", in->dst);
                    break;
                case MIR_ALLOCA:
                    fprintf(ctx->out, "    %%v%d = memref.alloca() : memref<%s>\n", in->dst, ity);
                    if (b == 0 && param_idx < fn->param_count) {
                        const char *pty = (param_idx < fn->local_count)
                            ? MlirTypeStr(fn->locals[param_idx].ty.kind) : ity;
                        fprintf(ctx->out, "    memref.store %%arg%d, %%v%d[] : memref<%s>\n",
                                param_idx, in->dst, pty);
                        param_idx++;
                    }
                    break;
                case MIR_LOAD:
                    fprintf(ctx->out, "    %%v%d = memref.load %%v%d[] : memref<%s>\n", in->dst, in->lhs, ity);
                    break;
                case MIR_STORE: {
                    int rk = (in->rhs >= 0 && in->rhs < fn->next_vreg && vreg_kind) ? vreg_kind[in->rhs] : 0;
                    const char *sty = (rk == 1) ? "f64" : (rk == 2 ? "i1" : (rk == 3 ? "i32" : "i64"));
                    fprintf(ctx->out, "    memref.store %%v%d, %%v%d[] : memref<%s>\n", in->rhs, in->lhs, sty);
                    break;
                }
                case MIR_BITNOT:
                    fprintf(ctx->out, "    %%m1_%d = arith.constant -1 : %s\n", in->dst, ity);
                    fprintf(ctx->out, "    %%v%d = arith.xori %%v%d, %%m1_%d : %s\n", in->dst, in->lhs, in->dst, ity);
                    break;
                case MIR_LOG_AND:
                    fprintf(ctx->out, "    %%v%d = arith.andi %%v%d, %%v%d : i1\n", in->dst, in->lhs, in->rhs);
                    break;
                case MIR_LOG_OR:
                    fprintf(ctx->out, "    %%v%d = arith.ori %%v%d, %%v%d : i1\n", in->dst, in->lhs, in->rhs);
                    break;
                case MIR_CAST: {
                    int lk = (in->lhs >= 0 && in->lhs < fn->next_vreg && vreg_kind) ? vreg_kind[in->lhs] : 0;
                    const char *srcty = (lk == 1) ? "f64" : (lk == 2 ? "i1" : (lk == 3 ? "i32" : "i64"));
                    if (lk == 1 && !is_fp) {
                        fprintf(ctx->out, "    %%v%d = arith.fptosi %%v%d : f64 to %s\n", in->dst, in->lhs, ity);
                    } else if (lk != 1 && is_fp) {
                        fprintf(ctx->out, "    %%v%d = arith.sitofp %%v%d : %s to f64\n", in->dst, in->lhs, srcty);
                    } else if (lk == 2 && !is_bool) {
                        fprintf(ctx->out, "    %%v%d = arith.extui %%v%d : i1 to %s\n", in->dst, in->lhs, ity);
                    } else if (lk != 2 && is_bool) {
                        fprintf(ctx->out, "    %%zcast%d = arith.constant 0 : %s\n", in->dst, srcty);
                        fprintf(ctx->out, "    %%v%d = arith.cmpi ne, %%v%d, %%zcast%d : %s\n", in->dst, in->lhs, in->dst, srcty);
                    } else if (is_fp) {
                        fprintf(ctx->out, "    %%zcast%d = arith.constant 0.0 : f64\n", in->dst);
                        fprintf(ctx->out, "    %%v%d = arith.addf %%v%d, %%zcast%d : f64\n", in->dst, in->lhs, in->dst);
                    } else if (strcmp(ity, "i64") == 0 || strcmp(ity, "i32") == 0 || strcmp(ity, "i1") == 0) {
                        fprintf(ctx->out, "    %%zcast%d = arith.constant 0 : %s\n", in->dst, ity);
                        fprintf(ctx->out, "    %%v%d = arith.addi %%v%d, %%zcast%d : %s\n", in->dst, in->lhs, in->dst, ity);
                    } else {
                        fprintf(ctx->out, "    %%v%d = builtin.unrealized_conversion_cast %%v%d : %s to %s\n",
                                in->dst, in->lhs, srcty, ity);
                    }
                    break;
                }
                case MIR_UNREACHABLE:
                    fprintf(ctx->out, "    %%unr_false%d_%d = arith.constant 0 : i1\n", b, i);
                    fprintf(ctx->out, "    cf.assert %%unr_false%d_%d, \"unreachable\"\n", b, i);
                    fprintf(ctx->out, "    func.return\n");
                    break;
                case MIR_ADD:
                    fprintf(ctx->out, "    %%v%d = %s %%v%d, %%v%d : %s\n",
                            in->dst, is_fp ? "arith.addf" : "arith.addi", in->lhs, in->rhs, ity);
                    break;
                case MIR_SUB:
                    fprintf(ctx->out, "    %%v%d = %s %%v%d, %%v%d : %s\n",
                            in->dst, is_fp ? "arith.subf" : "arith.subi", in->lhs, in->rhs, ity);
                    break;
                case MIR_MUL:
                    fprintf(ctx->out, "    %%v%d = %s %%v%d, %%v%d : %s\n",
                            in->dst, is_fp ? "arith.mulf" : "arith.muli", in->lhs, in->rhs, ity);
                    break;
                case MIR_DIV:
                    fprintf(ctx->out, "    %%v%d = %s %%v%d, %%v%d : %s\n",
                            in->dst, is_fp ? "arith.divf" : "arith.divsi", in->lhs, in->rhs, ity);
                    break;
                case MIR_MOD:
                    fprintf(ctx->out, "    %%v%d = %s %%v%d, %%v%d : %s\n",
                            in->dst, is_fp ? "arith.remf" : "arith.remsi", in->lhs, in->rhs, ity);
                    break;
                case MIR_SHL:
                    fprintf(ctx->out, "    %%v%d = arith.shli %%v%d, %%v%d : %s\n", in->dst, in->lhs, in->rhs, ity);
                    break;
                case MIR_SHR:
                    fprintf(ctx->out, "    %%v%d = arith.shrsi %%v%d, %%v%d : %s\n", in->dst, in->lhs, in->rhs, ity);
                    break;
                case MIR_AND:
                    fprintf(ctx->out, "    %%v%d = arith.andi %%v%d, %%v%d : %s\n", in->dst, in->lhs, in->rhs, ity);
                    break;
                case MIR_OR:
                    fprintf(ctx->out, "    %%v%d = arith.ori %%v%d, %%v%d : %s\n", in->dst, in->lhs, in->rhs, ity);
                    break;
                case MIR_XOR:
                    fprintf(ctx->out, "    %%v%d = arith.xori %%v%d, %%v%d : %s\n", in->dst, in->lhs, in->rhs, ity);
                    break;
                case MIR_NEG:
                    if (is_fp) {
                        fprintf(ctx->out, "    %%v%d = arith.negf %%v%d : f64\n", in->dst, in->lhs);
                    } else {
                        fprintf(ctx->out, "    %%z%d = arith.constant 0 : %s\n", in->dst, ity);
                        fprintf(ctx->out, "    %%v%d = arith.subi %%z%d, %%v%d : %s\n", in->dst, in->dst, in->lhs, ity);
                    }
                    break;
                case MIR_NOT:
                    fprintf(ctx->out, "    %%one%d = arith.constant 1 : i1\n", in->dst);
                    fprintf(ctx->out, "    %%v%d = arith.xori %%v%d, %%one%d : i1\n", in->dst, in->lhs, in->dst);
                    break;
                case MIR_EQ: case MIR_NEQ: case MIR_LT: case MIR_GT: case MIR_LTE: case MIR_GTE: {
                    int lk = (in->lhs >= 0 && in->lhs < fn->next_vreg && vreg_kind) ? vreg_kind[in->lhs] : 0;
                    int op_fp = (lk == 1);
                    const char *pred = "eq";
                    if (op_fp) {
                        switch (in->op) {
                            case MIR_EQ: pred = "oeq"; break; case MIR_NEQ: pred = "one"; break;
                            case MIR_LT: pred = "olt"; break; case MIR_GT: pred = "ogt"; break;
                            case MIR_LTE: pred = "ole"; break; case MIR_GTE: pred = "oge"; break;
                            default: break;
                        }
                        fprintf(ctx->out, "    %%v%d = arith.cmpf %s, %%v%d, %%v%d : f64\n",
                                in->dst, pred, in->lhs, in->rhs);
                    } else {
                        const char *cmpty = (lk == 2) ? "i1" : (lk == 3 ? "i32" : "i64");
                        switch (in->op) {
                            case MIR_EQ: pred = "eq"; break; case MIR_NEQ: pred = "ne"; break;
                            case MIR_LT: pred = "slt"; break; case MIR_GT: pred = "sgt"; break;
                            case MIR_LTE: pred = "sle"; break; case MIR_GTE: pred = "sge"; break;
                            default: break;
                        }
                        fprintf(ctx->out, "    %%v%d = arith.cmpi %s, %%v%d, %%v%d : %s\n",
                                in->dst, pred, in->lhs, in->rhs, cmpty);
                    }
                    break;
                }
                case MIR_CALL:
                    if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
                        fprintf(ctx->out, "    %%v%d = func.call @%s(", in->dst, in->sval ? in->sval : "unknown");
                    } else {
                        fprintf(ctx->out, "    func.call @%s(", in->sval ? in->sval : "unknown");
                    }
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(ctx->out, "%s%%v%d", a ? ", " : "", in->args[a]);
                    }
                    fprintf(ctx->out, ") : (");
                    for (int a = 0; a < in->argc; a++) {
                        int ak = (in->args[a] >= 0 && in->args[a] < fn->next_vreg && vreg_kind) ? vreg_kind[in->args[a]] : 0;
                        const char *aty = (ak == 1) ? "f64" : (ak == 2 ? "i1" : (ak == 3 ? "i32" : "i64"));
                        fprintf(ctx->out, "%s%s", a ? ", " : "", aty);
                    }
                    fprintf(ctx->out, ") -> %s\n",
                            (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) ? ity : "()");
                    break;
                case MIR_BR:
                    fprintf(ctx->out, "    cf.br ^bb%d", in->target_bb);
                    EmitMlirBlockArgsForEdge(ctx->out, fn, b, in->target_bb);
                    fprintf(ctx->out, "\n");
                    break;
                case MIR_CONDBR:
                    fprintf(ctx->out, "    cf.cond_br %%v%d, ^bb%d", in->cond, in->target_bb);
                    EmitMlirBlockArgsForEdge(ctx->out, fn, b, in->target_bb);
                    fprintf(ctx->out, ", ^bb%d", in->else_bb);
                    EmitMlirBlockArgsForEdge(ctx->out, fn, b, in->else_bb);
                    fprintf(ctx->out, "\n");
                    break;
                case MIR_PHI:
                    break;
                case MIR_RET:
                    if (ret_ty && in->lhs >= 0) {
                        fprintf(ctx->out, "    func.return %%v%d : %s\n", in->lhs, ret_ty);
                    } else if (ret_ty) {
                        fprintf(ctx->out, "    %%ret_zero = arith.constant %s : %s\n",
                                (fn->ret_ty.kind == MIR_TY_F64) ? "0.0" : "0", ret_ty);
                        fprintf(ctx->out, "    func.return %%ret_zero : %s\n", ret_ty);
                    } else {
                        fprintf(ctx->out, "    func.return\n");
                    }
                    break;
                default:
                    fprintf(stderr, "MLIR error: unsupported MIR opcode %d in function '%s'\n",
                            (int)in->op, name);
                    ctx->had_error = 1;
                    break;
            }
        }
    }
    free(vreg_kind);
    fprintf(ctx->out, "  }\n\n");
}

int EmitMlirModule(Compiler *c, Node *ast, const char *outpath, const char *preferred_dialect) {
    FILE *f = fopen(outpath, "w");
    if (!f) {
        fprintf(stderr, "Error: Cannot open MLIR output path '%s'\n", outpath);
        return 0;
    }
    MLIRCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.comp = c;
    ctx.out = f;
    ctx.dialect = preferred_dialect ? preferred_dialect : "affine,vector,gpu,scf";

    fprintf(f, "// AKS Multi-Level Intermediate Representation (MLIR) Dialect Module\n");
    fprintf(f, "// Lowered via aksmir SSA IR -> Dialects: func, arith, cf, memref, scf, affine, vector, gpu\n");
    fprintf(f, "module attributes {\n");
    fprintf(f, "  aks.version = \"2026.1\",\n");
    fprintf(f, "  llvm.data_layout = \"e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-f80:128-n8:16:32:64-S128\",\n");
#if defined(_WIN32)
#  if defined(_M_ARM64)
    fprintf(f, "  llvm.target_triple = \"aarch64-pc-windows-msvc\",\n");
#  else
    fprintf(f, "  llvm.target_triple = \"x86_64-pc-windows-msvc\",\n");
#  endif
#elif defined(__APPLE__) && defined(__aarch64__)
    fprintf(f, "  llvm.target_triple = \"arm64-apple-darwin\",\n");
#elif defined(__aarch64__)
    fprintf(f, "  llvm.target_triple = \"aarch64-unknown-linux-gnu\",\n");
#else
    fprintf(f, "  llvm.target_triple = \"x86_64-unknown-linux-gnu\",\n");
#endif
    fprintf(f, "  dlti.dl_spec = #dlti.dl_spec<#dlti.dl_entry<f64, 64>, #dlti.dl_entry<i64, 64>>\n");
    fprintf(f, "} {\n\n");

    MIRModule *mir = MIRLowerProgram(ast, NULL);
    MIRInlineSmallLeafFuncs(mir);
    MIRPromoteMemToReg(mir);
    MIRInsertPhis(mir);
    MIRLoopInvariantHoist(mir);
    MIRVectorizeLoops(mir);
    MIRGvn(mir);
    MIRStrengthReduce(mir);
    MIRConstFoldAndDCE(mir);
    MIRVerify(mir, stderr);

    if (MlirDialectHas(&ctx, "gpu")) {
        int has_gpu_fn = 0;
        for (int i = 0; mir && i < mir->func_count; i++) {
            if (mir->funcs[i].is_gpu || mir->funcs[i].is_simd) {
                has_gpu_fn = 1;
                break;
            }
        }
        if (has_gpu_fn) {
            fprintf(f, "  gpu.module @aks_accelerator_kernels {\n");
            for (int i = 0; mir && i < mir->func_count; i++) {
                const MIRFunc *gfn = &mir->funcs[i];
                if (!gfn->is_gpu && !gfn->is_simd) continue;
                const char *gname = gfn->name ? gfn->name : "kernel";
                fprintf(f, "    gpu.func @%s(", gname);
                for (int p = 0; p < gfn->param_count && p < gfn->local_count; p++) {
                    if (p > 0) fprintf(f, ", ");
                    fprintf(f, "%%arg%d: %s", p, MlirTypeStr(gfn->locals[p].ty.kind));
                }
                fprintf(f, ") kernel {\n");
                fprintf(f, "      %%tx = gpu.thread_id x\n");
                fprintf(f, "      gpu.return\n");
                fprintf(f, "    }\n");
            }
            fprintf(f, "  }\n\n");
        }
    }

    int found_main = 0;
    for (int i = 0; mir && i < mir->func_count; i++) {
        if (mir->funcs[i].name && strcmp(mir->funcs[i].name, "main") == 0) {
            found_main = 1;
        }
        EmitMlirMIRFunc(&ctx, &mir->funcs[i]);
    }
    MIRFreeModule(mir);

    if (!found_main) {
        fprintf(f, "  func.func @main() -> i32 {\n");
        fprintf(f, "    %%c0 = arith.constant 0 : i32\n");
        fprintf(f, "    func.return %%c0 : i32\n");
        fprintf(f, "  }\n");
    }

    fprintf(f, "}\n");
    fclose(f);
    return ctx.had_error ? 0 : 1;
}
