// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "aksmir.h"
#include "typer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static char *MirStrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static const char *MirIntern(MIRModule *m, const char *s) {
    if (!s || !m) return NULL;
    for (int i = 0; i < m->intern_count; i++) {
        if (strcmp(m->intern_strs[i], s) == 0) return m->intern_strs[i];
    }
    if (m->intern_count >= m->intern_cap) {
        int nc = m->intern_cap ? m->intern_cap * 2 : 32;
        char **np = (char **)realloc(m->intern_strs, (size_t)nc * sizeof(char *));
        if (!np) return NULL;
        m->intern_strs = np;
        m->intern_cap = nc;
    }
    char *cp = MirStrdup(s);
    if (!cp) return NULL;
    m->intern_strs[m->intern_count++] = cp;
    return cp;
}

const char *MIRTypeName(MIRTypeKind k) {
    switch (k) {
        case MIR_TY_VOID:   return "void";
        case MIR_TY_I1:     return "i1";
        case MIR_TY_I32:    return "i32";
        case MIR_TY_I64:    return "i64";
        case MIR_TY_F64:    return "f64";
        case MIR_TY_PTR:    return "ptr";
        case MIR_TY_STR:    return "str";
        case MIR_TY_STRUCT: return "struct";
        case MIR_TY_ARRAY:  return "array";
        case MIR_TY_VEC4F:  return "vec4f";
        default:            return "any";
    }
}

const char *MIROpName(MIROp op) {
    switch (op) {
        case MIR_NOP:         return "nop";
        case MIR_CONST_INT:   return "const.i64";
        case MIR_CONST_FLOAT: return "const.f64";
        case MIR_CONST_BOOL:  return "const.i1";
        case MIR_CONST_STR:   return "const.str";
        case MIR_CONST_NULL:  return "const.null";
        case MIR_ADD:         return "add";
        case MIR_SUB:         return "sub";
        case MIR_MUL:         return "mul";
        case MIR_DIV:         return "div";
        case MIR_MOD:         return "mod";
        case MIR_NEG:         return "neg";
        case MIR_NOT:         return "not";
        case MIR_BITNOT:      return "bitnot";
        case MIR_SHL:         return "shl";
        case MIR_SHR:         return "shr";
        case MIR_AND:         return "and";
        case MIR_OR:          return "or";
        case MIR_XOR:         return "xor";
        case MIR_EQ:          return "eq";
        case MIR_NEQ:         return "neq";
        case MIR_LT:          return "lt";
        case MIR_GT:          return "gt";
        case MIR_LTE:         return "lte";
        case MIR_GTE:         return "gte";
        case MIR_LOG_AND:     return "log_and";
        case MIR_LOG_OR:      return "log_or";
        case MIR_ALLOCA:      return "alloca";
        case MIR_LOAD:        return "load";
        case MIR_STORE:       return "store";
        case MIR_GEP_FIELD:   return "gep.field";
        case MIR_GEP_INDEX:   return "gep.index";
        case MIR_CALL:        return "call";
        case MIR_CAST:        return "cast";
        case MIR_PHI:         return "phi";
        case MIR_BR:          return "br";
        case MIR_CONDBR:      return "condbr";
        case MIR_RET:         return "ret";
        case MIR_UNREACHABLE: return "unreachable";
        default:              return "unknown";
    }
}

static MIRType MIRTypeFromName(MIRModule *m, const char *tname) {
    MIRType t;
    memset(&t, 0, sizeof(t));
    if (!tname || !*tname || strcmp(tname, "void") == 0) {
        t.kind = MIR_TY_VOID;
        return t;
    }
    if (strcmp(tname, "int") == 0 || strcmp(tname, "i64") == 0 || strcmp(tname, "int64") == 0) {
        t.kind = MIR_TY_I64;
    } else if (strcmp(tname, "i32") == 0 || strcmp(tname, "int32") == 0) {
        t.kind = MIR_TY_I32;
    } else if (strcmp(tname, "float") == 0 || strcmp(tname, "f64") == 0 || strcmp(tname, "double") == 0) {
        t.kind = MIR_TY_F64;
    } else if (strcmp(tname, "bool") == 0 || strcmp(tname, "i1") == 0) {
        t.kind = MIR_TY_I1;
    } else if (strcmp(tname, "str") == 0 || strcmp(tname, "string") == 0) {
        t.kind = MIR_TY_STR;
    } else if (strcmp(tname, "vec4f") == 0 || strcmp(tname, "float4") == 0) {
        t.kind = MIR_TY_VEC4F;
        t.vec_len = 4;
    } else if (strchr(tname, '[')) {
        t.kind = MIR_TY_ARRAY;
        t.name = MirIntern(m, tname);
    } else {
        t.kind = MIR_TY_STRUCT;
        t.name = MirIntern(m, tname);
    }
    return t;
}

static MIRType MIRTypeFromNode(MIRModule *m, Node *n, void *typer) {
    (void)typer;
    MIRType t;
    memset(&t, 0, sizeof(t));
    if (!n) {
        t.kind = MIR_TY_VOID;
        return t;
    }
    if (n->stype) {
        switch (n->stype->kind) {
            case STYPE_INT:    t.kind = MIR_TY_I64; return t;
            case STYPE_FLOAT:  t.kind = MIR_TY_F64; return t;
            case STYPE_BOOL:   t.kind = MIR_TY_I1; return t;
            case STYPE_STR:    t.kind = MIR_TY_STR; return t;
            case STYPE_VOID:   t.kind = MIR_TY_VOID; return t;
            case STYPE_ARRAY:  t.kind = MIR_TY_ARRAY; return t;
            case STYPE_STRUCT: t.kind = MIR_TY_STRUCT; t.name = MirIntern(m, n->stype->name); return t;
            default: break;
        }
    }
    switch (n->type) {
        case NINT:   t.kind = MIR_TY_I64; return t;
        case NFLOAT: t.kind = MIR_TY_F64; return t;
        case NBOOL:  t.kind = MIR_TY_I1; return t;
        case NSTR:   t.kind = MIR_TY_STR; return t;
        case NNULL:  t.kind = MIR_TY_PTR; return t;
        default:     t.kind = MIR_TY_I64; return t;
    }
}

typedef struct {
    int break_bb;
    int continue_bb;
} MIRLoopCtx;

typedef struct {
    MIRModule *mod;
    MIRFunc *fn;
    void *typer;
    int cur_bb;
    MIRLoopCtx *loops;
    int loop_depth;
    int loop_cap;
} MIRBuilder;

static int MIRNewBlock(MIRFunc *fn, const char *label) {
    if (fn->block_count >= fn->block_cap) {
        int nc = fn->block_cap ? fn->block_cap * 2 : 8;
        MIRBlock *nb = (MIRBlock *)realloc(fn->blocks, (size_t)nc * sizeof(MIRBlock));
        if (!nb) return -1;
        memset(nb + fn->block_cap, 0, (size_t)(nc - fn->block_cap) * sizeof(MIRBlock));
        fn->blocks = nb;
        fn->block_cap = nc;
    }
    int id = fn->block_count++;
    MIRBlock *b = &fn->blocks[id];
    b->id = id;
    snprintf(b->label, sizeof(b->label), "%s%d", label ? label : "bb", id);
    return id;
}

static void MIRBlockAddEdge(MIRFunc *fn, int from_bb, int to_bb) {
    if (from_bb < 0 || to_bb < 0 || from_bb >= fn->block_count || to_bb >= fn->block_count) return;
    MIRBlock *fb = &fn->blocks[from_bb];
    MIRBlock *tb = &fn->blocks[to_bb];
    int *ns = (int *)realloc(fb->succs, (size_t)(fb->succ_count + 1) * sizeof(int));
    if (ns) { fb->succs = ns; fb->succs[fb->succ_count++] = to_bb; }
    int *np = (int *)realloc(tb->preds, (size_t)(tb->pred_count + 1) * sizeof(int));
    if (np) { tb->preds = np; tb->preds[tb->pred_count++] = from_bb; }
}

static MIRInst *MIREmitRaw(MIRBuilder *b, MIROp op, MIRType ty, int line) {
    MIRBlock *bb = &b->fn->blocks[b->cur_bb];
    if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (!ni) return NULL;
        memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
        bb->insts = ni;
        bb->inst_cap = nc;
    }
    MIRInst *inst = &bb->insts[bb->inst_count++];
    memset(inst, 0, sizeof(*inst));
    inst->op = op;
    inst->ty = ty;
    inst->dst = (ty.kind != MIR_TY_VOID && op != MIR_STORE && op != MIR_BR &&
                 op != MIR_CONDBR && op != MIR_RET && op != MIR_UNREACHABLE)
                    ? b->fn->next_vreg++
                    : -1;
    inst->lhs = -1;
    inst->rhs = -1;
    inst->cond = -1;
    inst->target_bb = -1;
    inst->else_bb = -1;
    inst->line = line;
    return inst;
}

static int MIRAddLocal(MIRBuilder *b, const char *name, MIRType ty, int is_param, int line) {
    if (b->fn->local_count >= b->fn->local_cap) {
        int nc = b->fn->local_cap ? b->fn->local_cap * 2 : 16;
        MIRLocal *nl = (MIRLocal *)realloc(b->fn->locals, (size_t)nc * sizeof(MIRLocal));
        if (!nl) return -1;
        memset(nl + b->fn->local_cap, 0, (size_t)(nc - b->fn->local_cap) * sizeof(MIRLocal));
        b->fn->locals = nl;
        b->fn->local_cap = nc;
    }
    MIRInst *alloca_i = MIREmitRaw(b, MIR_ALLOCA, ty, line);
    int alloca_v = alloca_i ? alloca_i->dst : -1;
    int idx = b->fn->local_count++;
    b->fn->locals[idx].name = MirStrdup(name);
    b->fn->locals[idx].ty = ty;
    b->fn->locals[idx].alloca_val = alloca_v;
    b->fn->locals[idx].is_param = is_param;
    return alloca_v;
}

static int MIRFindLocal(MIRBuilder *b, const char *name, MIRType *out_ty) {
    if (!name) return -1;
    for (int i = b->fn->local_count - 1; i >= 0; i--) {
        if (b->fn->locals[i].name && strcmp(b->fn->locals[i].name, name) == 0) {
            if (out_ty) *out_ty = b->fn->locals[i].ty;
            return b->fn->locals[i].alloca_val;
        }
    }
    return -1;
}

static MIROp MapBinOp(const char *op) {
    if (!op) return MIR_NOP;
    if (strcmp(op, "+") == 0) return MIR_ADD;
    if (strcmp(op, "-") == 0) return MIR_SUB;
    if (strcmp(op, "*") == 0) return MIR_MUL;
    if (strcmp(op, "/") == 0) return MIR_DIV;
    if (strcmp(op, "%") == 0) return MIR_MOD;
    if (strcmp(op, "<<") == 0) return MIR_SHL;
    if (strcmp(op, ">>") == 0) return MIR_SHR;
    if (strcmp(op, "&") == 0) return MIR_AND;
    if (strcmp(op, "|") == 0) return MIR_OR;
    if (strcmp(op, "^") == 0) return MIR_XOR;
    if (strcmp(op, "==") == 0) return MIR_EQ;
    if (strcmp(op, "!=") == 0) return MIR_NEQ;
    if (strcmp(op, "<") == 0) return MIR_LT;
    if (strcmp(op, ">") == 0) return MIR_GT;
    if (strcmp(op, "<=") == 0) return MIR_LTE;
    if (strcmp(op, ">=") == 0) return MIR_GTE;
    if (strcmp(op, "&&") == 0) return MIR_LOG_AND;
    if (strcmp(op, "||") == 0) return MIR_LOG_OR;
    return MIR_NOP;
}

static int MIRLowerExpr(MIRBuilder *b, Node *n, MIRType *out_ty);
static void MIRLowerStmt(MIRBuilder *b, Node *n);

static int MIRLowerExpr(MIRBuilder *b, Node *n, MIRType *out_ty) {
    MIRType dummy;
    if (!out_ty) out_ty = &dummy;
    memset(out_ty, 0, sizeof(*out_ty));
    if (!n) {
        out_ty->kind = MIR_TY_VOID;
        return -1;
    }
    MIRType ty = MIRTypeFromNode(b->mod, n, b->typer);
    *out_ty = ty;

    switch (n->type) {
        case NINT: {
            MIRInst *i = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
            if (i) i->ival = n->ival;
            return i ? i->dst : -1;
        }
        case NFLOAT: {
            MIRInst *i = MIREmitRaw(b, MIR_CONST_FLOAT, ty, n->line);
            if (i) i->fval = n->fval;
            return i ? i->dst : -1;
        }
        case NBOOL: {
            MIRInst *i = MIREmitRaw(b, MIR_CONST_BOOL, ty, n->line);
            if (i) i->ival = n->ival ? 1 : 0;
            return i ? i->dst : -1;
        }
        case NSTR: {
            b->fn->unsupported_nodes++;
            MIRInst *i = MIREmitRaw(b, MIR_CONST_STR, ty, n->line);
            if (i) i->sval = MirStrdup(n->sval);
            return i ? i->dst : -1;
        }
        case NNULL: {
            b->fn->unsupported_nodes++;
            MIRInst *i = MIREmitRaw(b, MIR_CONST_NULL, ty, n->line);
            return i ? i->dst : -1;
        }
        case NIDENT: {
            MIRType lty;
            int ptr = MIRFindLocal(b, n->sval, &lty);
            if (ptr >= 0) {
                *out_ty = lty;
                MIRInst *ld = MIREmitRaw(b, MIR_LOAD, lty, n->line);
                if (ld) ld->lhs = ptr;
                return ld ? ld->dst : -1;
            }
            b->fn->unsupported_nodes++;
            MIRInst *c = MIREmitRaw(b, MIR_CONST_NULL, ty, n->line);
            if (c) c->sval = MirStrdup(n->sval);
            return c ? c->dst : -1;
        }
        case NUNOP: {
            MIRType oty;
            int operand = MIRLowerExpr(b, n->unop.operand, &oty);
            MIROp op = MIR_NEG;
            if (n->unop.op && strcmp(n->unop.op, "!") == 0) {
                op = MIR_NOT;
                oty.kind = MIR_TY_I1;
            } else if (n->unop.op && strcmp(n->unop.op, "~") == 0) {
                op = MIR_BITNOT;
            }
            *out_ty = oty;
            MIRInst *i = MIREmitRaw(b, op, oty, n->line);
            if (i) i->lhs = operand;
            return i ? i->dst : -1;
        }
        case NBINOP: {
            MIRType lty, rty;
            int lhs = MIRLowerExpr(b, n->binop.left, &lty);
            int rhs = MIRLowerExpr(b, n->binop.right, &rty);
            MIROp op = MapBinOp(n->binop.op);
            MIRType res_ty = lty;
            if (op >= MIR_EQ && op <= MIR_LOG_OR) {
                res_ty.kind = MIR_TY_I1;
            } else if (lty.kind == MIR_TY_F64 || rty.kind == MIR_TY_F64) {
                res_ty.kind = MIR_TY_F64;
            }
            *out_ty = res_ty;
            MIRInst *i = MIREmitRaw(b, op, res_ty, n->line);
            if (i) { i->lhs = lhs; i->rhs = rhs; }
            return i ? i->dst : -1;
        }
        case NCALL: {
            int *argv = NULL;
            if (n->call.argc > 0) {
                argv = (int *)malloc((size_t)n->call.argc * sizeof(int));
                for (int a = 0; a < n->call.argc; a++) {
                    argv[a] = MIRLowerExpr(b, n->call.args[a], NULL);
                }
            }
            MIRInst *i = MIREmitRaw(b, MIR_CALL, ty, n->line);
            if (i) {
                if (n->call.callee && n->call.callee->type == NIDENT) {
                    i->sval = MirStrdup(n->call.callee->sval);
                }
                i->args = argv;
                i->argc = n->call.argc;
            } else {
                free(argv);
            }
            return i ? i->dst : -1;
        }
        case NINDEX: {
            MIRType aty;
            int arr = MIRLowerExpr(b, n->index.arr, &aty);
            int idx = MIRLowerExpr(b, n->index.idx, NULL);
            MIRInst *gep = MIREmitRaw(b, MIR_GEP_INDEX, ty, n->line);
            if (gep) { gep->lhs = arr; gep->rhs = idx; }
            return gep ? gep->dst : -1;
        }
        case NMEMBER: {
            int obj = MIRLowerExpr(b, n->member.obj, NULL);
            MIRInst *gep = MIREmitRaw(b, MIR_GEP_FIELD, ty, n->line);
            if (gep) { gep->lhs = obj; gep->sval = MirStrdup(n->member.field); }
            return gep ? gep->dst : -1;
        }
        case NTERNARY: {
            int cval = MIRLowerExpr(b, n->ternary.cond, NULL);
            int tbb = MIRNewBlock(b->fn, "tern_t");
            int fbb = MIRNewBlock(b->fn, "tern_f");
            int mbb = MIRNewBlock(b->fn, "tern_m");
            int res_slot = MIRAddLocal(b, "__tern", ty, 0, n->line);
            MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
            if (cbr) { cbr->cond = cval; cbr->target_bb = tbb; cbr->else_bb = fbb; }
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, b->cur_bb, tbb);
            MIRBlockAddEdge(b->fn, b->cur_bb, fbb);

            b->cur_bb = tbb;
            int tv = MIRLowerExpr(b, n->ternary.tval, NULL);
            MIRInst *st1 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
            if (st1) { st1->lhs = res_slot; st1->rhs = tv; }
            MIRInst *br1 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
            if (br1) br1->target_bb = mbb;
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, b->cur_bb, mbb);

            b->cur_bb = fbb;
            int fv = MIRLowerExpr(b, n->ternary.fval, NULL);
            MIRInst *st2 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
            if (st2) { st2->lhs = res_slot; st2->rhs = fv; }
            MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
            if (br2) br2->target_bb = mbb;
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, b->cur_bb, mbb);

            b->cur_bb = mbb;
            MIRInst *ld = MIREmitRaw(b, MIR_LOAD, ty, n->line);
            if (ld) ld->lhs = res_slot;
            return ld ? ld->dst : -1;
        }
        case NCAST: {
            int src = MIRLowerExpr(b, n->cast.expr, NULL);
            MIRType dst_ty = n->cast.targettype ? MIRTypeFromName(b->mod, n->cast.targettype) : ty;
            *out_ty = dst_ty;
            MIRInst *c = MIREmitRaw(b, MIR_CAST, dst_ty, n->line);
            if (c) c->lhs = src;
            return c ? c->dst : -1;
        }
        case NINC:
        case NDEC: {
            if (n->incdec.expr && n->incdec.expr->type == NIDENT && n->incdec.expr->sval) {
                MIRType lty;
                int ptr = MIRFindLocal(b, n->incdec.expr->sval, &lty);
                if (ptr >= 0) {
                    *out_ty = lty;
                    MIRInst *ld = MIREmitRaw(b, MIR_LOAD, lty, n->line);
                    if (ld) ld->lhs = ptr;
                    int cur = ld ? ld->dst : -1;
                    MIRInst *one = MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
                    if (one) one->ival = 1;
                    int one_v = one ? one->dst : -1;
                    MIRInst *upd = MIREmitRaw(b, (n->type == NINC) ? MIR_ADD : MIR_SUB, lty, n->line);
                    if (upd) { upd->lhs = cur; upd->rhs = one_v; }
                    int upd_v = upd ? upd->dst : -1;
                    MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
                    if (st) { st->lhs = ptr; st->rhs = upd_v; }
                    return cur;
                }
            }
            b->fn->unsupported_nodes++;
            MIRInst *c = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
            return c ? c->dst : -1;
        }
        case NASSIGN: {
            if (n->assign.target && n->assign.target->type == NIDENT && n->assign.target->sval) {
                MIRType lty;
                int ptr = MIRFindLocal(b, n->assign.target->sval, &lty);
                if (ptr >= 0) {
                    MIRType vt = lty;
                    int val = MIRLowerExpr(b, n->assign.value, &vt);
                    MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
                    if (st) { st->lhs = ptr; st->rhs = val; }
                    *out_ty = lty;
                    return val;
                }
            }
            b->fn->unsupported_nodes++;
            MIRInst *c = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
            return c ? c->dst : -1;
        }
        default: {
            b->fn->unsupported_nodes++;
            MIRInst *c = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
            return c ? c->dst : -1;
        }
    }
}

static void MIRPushLoop(MIRBuilder *b, int brk, int cont) {
    if (b->loop_depth >= b->loop_cap) {
        int nc = b->loop_cap ? b->loop_cap * 2 : 8;
        MIRLoopCtx *nl = (MIRLoopCtx *)realloc(b->loops, (size_t)nc * sizeof(MIRLoopCtx));
        if (!nl) return;
        b->loops = nl;
        b->loop_cap = nc;
    }
    b->loops[b->loop_depth].break_bb = brk;
    b->loops[b->loop_depth].continue_bb = cont;
    b->loop_depth++;
}

static void MIRLowerStmt(MIRBuilder *b, Node *n) {
    if (!n || b->fn->blocks[b->cur_bb].terminated) return;
    switch (n->type) {
        case NBLOCK:
            for (int i = 0; i < n->block.count; i++) {
                MIRLowerStmt(b, n->block.stmts[i]);
                if (b->fn->blocks[b->cur_bb].terminated) break;
            }
            break;
        case NVARDECL:
        case NCONSTDECL: {
            MIRType ty = n->decl.tname ? MIRTypeFromName(b->mod, n->decl.tname) : MIRTypeFromNode(b->mod, n->decl.init, b->typer);
            if (ty.kind == MIR_TY_VOID) ty.kind = MIR_TY_I64;
            int ptr = MIRAddLocal(b, n->decl.name, ty, 0, n->line);
            if (n->decl.init) {
                int v = MIRLowerExpr(b, n->decl.init, NULL);
                MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
                if (st) { st->lhs = ptr; st->rhs = v; }
            }
            break;
        }
        case NASSIGN: {
            if (n->assign.target && n->assign.target->type == NIDENT) {
                MIRType lty;
                int ptr = MIRFindLocal(b, n->assign.target->sval, &lty);
                int v = MIRLowerExpr(b, n->assign.value, NULL);
                if (ptr >= 0) {
                    MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
                    if (st) { st->lhs = ptr; st->rhs = v; }
                } else {
                    b->fn->unsupported_nodes++;
                }
            } else {
                b->fn->unsupported_nodes++;
                MIRLowerExpr(b, n->assign.value, NULL);
            }
            break;
        }
        case NEXPRSTMT:
            MIRLowerExpr(b, n->single.expr, NULL);
            break;
        case NRETURN: {
            MIRType rty = MIRMkTy(MIR_TY_VOID);
            int val = n->single.expr ? MIRLowerExpr(b, n->single.expr, &rty) : -1;
            if (b->fn->ret_ty.kind == MIR_TY_VOID && val >= 0 && rty.kind != MIR_TY_VOID) {
                b->fn->ret_ty = rty;
            }
            MIRInst *r = MIREmitRaw(b, MIR_RET, MIRMkTy(MIR_TY_VOID), n->line);
            if (r) r->lhs = val;
            b->fn->blocks[b->cur_bb].terminated = 1;
            break;
        }
        case NIF: {
            int cval = MIRLowerExpr(b, n->ifn.cond, NULL);
            int tbb = MIRNewBlock(b->fn, "if_then");
            int fbb = n->ifn.els ? MIRNewBlock(b->fn, "if_else") : -1;
            int mbb = MIRNewBlock(b->fn, "if_end");
            int else_target = (fbb >= 0) ? fbb : mbb;
            MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
            if (cbr) { cbr->cond = cval; cbr->target_bb = tbb; cbr->else_bb = else_target; }
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, b->cur_bb, tbb);
            MIRBlockAddEdge(b->fn, b->cur_bb, else_target);

            b->cur_bb = tbb;
            MIRLowerStmt(b, n->ifn.then);
            if (!b->fn->blocks[b->cur_bb].terminated) {
                MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                if (br) br->target_bb = mbb;
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, b->cur_bb, mbb);
            }
            if (fbb >= 0) {
                b->cur_bb = fbb;
                MIRLowerStmt(b, n->ifn.els);
                if (!b->fn->blocks[b->cur_bb].terminated) {
                    MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                    if (br) br->target_bb = mbb;
                    b->fn->blocks[b->cur_bb].terminated = 1;
                    MIRBlockAddEdge(b->fn, b->cur_bb, mbb);
                }
            }
            b->cur_bb = mbb;
            break;
        }
        case NWHILE: {
            int hbb = MIRNewBlock(b->fn, "while_hdr");
            int bbb = MIRNewBlock(b->fn, "while_body");
            int ebb = MIRNewBlock(b->fn, "while_exit");
            MIRInst *br0 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
            if (br0) br0->target_bb = hbb;
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, b->cur_bb, hbb);

            b->cur_bb = hbb;
            int cval = MIRLowerExpr(b, n->whilen.cond, NULL);
            MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
            if (cbr) { cbr->cond = cval; cbr->target_bb = bbb; cbr->else_bb = ebb; }
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, hbb, bbb);
            MIRBlockAddEdge(b->fn, hbb, ebb);

            MIRPushLoop(b, ebb, hbb);
            b->cur_bb = bbb;
            MIRLowerStmt(b, n->whilen.body);
            if (!b->fn->blocks[b->cur_bb].terminated) {
                MIRInst *br1 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                if (br1) br1->target_bb = hbb;
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, b->cur_bb, hbb);
            }
            b->loop_depth--;
            b->cur_bb = ebb;
            break;
        }
        case NFOR: {
            if (n->forn.init) MIRLowerStmt(b, n->forn.init);
            int hbb = MIRNewBlock(b->fn, "for_hdr");
            int bbb = MIRNewBlock(b->fn, "for_body");
            int pbb = MIRNewBlock(b->fn, "for_post");
            int ebb = MIRNewBlock(b->fn, "for_exit");
            MIRInst *br0 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
            if (br0) br0->target_bb = hbb;
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, b->cur_bb, hbb);

            b->cur_bb = hbb;
            if (n->forn.cond) {
                int cval = MIRLowerExpr(b, n->forn.cond, NULL);
                MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
                if (cbr) { cbr->cond = cval; cbr->target_bb = bbb; cbr->else_bb = ebb; }
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, hbb, bbb);
                MIRBlockAddEdge(b->fn, hbb, ebb);
            } else {
                MIRInst *br1 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                if (br1) br1->target_bb = bbb;
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, hbb, bbb);
            }

            MIRPushLoop(b, ebb, pbb);
            b->cur_bb = bbb;
            MIRLowerStmt(b, n->forn.body);
            if (!b->fn->blocks[b->cur_bb].terminated) {
                MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                if (br2) br2->target_bb = pbb;
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, b->cur_bb, pbb);
            }
            b->cur_bb = pbb;
            if (n->forn.post) MIRLowerExpr(b, n->forn.post, NULL);
            MIRInst *br3 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
            if (br3) br3->target_bb = hbb;
            b->fn->blocks[b->cur_bb].terminated = 1;
            MIRBlockAddEdge(b->fn, pbb, hbb);
            b->loop_depth--;
            b->cur_bb = ebb;
            break;
        }
        case NBREAK:
            if (b->loop_depth > 0) {
                int target = b->loops[b->loop_depth - 1].break_bb;
                MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                if (br) br->target_bb = target;
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, b->cur_bb, target);
            }
            break;
        case NCONTINUE:
            if (b->loop_depth > 0) {
                int target = b->loops[b->loop_depth - 1].continue_bb;
                MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
                if (br) br->target_bb = target;
                b->fn->blocks[b->cur_bb].terminated = 1;
                MIRBlockAddEdge(b->fn, b->cur_bb, target);
            }
            break;
        case NDEFER:
        case NERRDEFER:
        case NASM:
        case NMATCH:
        case NTRYCATCH:
        case NFORIN:
        case NTHROW:
        case NPRINT:
            b->fn->unsupported_nodes++;
            break;
        default:
            b->fn->unsupported_nodes++;
            MIRLowerExpr(b, n, NULL);
            break;
    }
}

static void MIRLowerFn(MIRModule *m, Node *fn_node, void *typer) {
    if (!fn_node || fn_node->type != NFNDECL) return;
    if (m->func_count >= m->func_cap) {
        int nc = m->func_cap ? m->func_cap * 2 : 16;
        MIRFunc *nf = (MIRFunc *)realloc(m->funcs, (size_t)nc * sizeof(MIRFunc));
        if (!nf) return;
        memset(nf + m->func_cap, 0, (size_t)(nc - m->func_cap) * sizeof(MIRFunc));
        m->funcs = nf;
        m->func_cap = nc;
    }
    MIRFunc *fn = &m->funcs[m->func_count++];
    memset(fn, 0, sizeof(*fn));
    fn->name = MirStrdup(fn_node->fn.name ? fn_node->fn.name : "anon");
    fn->ret_ty = MIRTypeFromName(m, fn_node->fn.ret);
    if (!fn_node->fn.ret && fn_node->stype && fn_node->stype->kind == STYPE_FN && fn_node->stype->ret) {
        Node fake = {0};
        fake.stype = fn_node->stype->ret;
        fn->ret_ty = MIRTypeFromNode(m, &fake, typer);
    }
    fn->param_count = fn_node->fn.pc;
    fn->is_simd = fn_node->fn.is_simd;

    MIRBuilder b;
    memset(&b, 0, sizeof(b));
    b.mod = m;
    b.fn = fn;
    b.typer = typer;
    b.cur_bb = MIRNewBlock(fn, "entry");

    for (int i = 0; i < fn_node->fn.pc; i++) {
        MIRType pty = (fn_node->fn.ptypes && fn_node->fn.ptypes[i])
                          ? MIRTypeFromName(m, fn_node->fn.ptypes[i])
                          : MIRMkTy(MIR_TY_I64);
        if (pty.kind == MIR_TY_VOID) pty.kind = MIR_TY_I64;
        MIRAddLocal(&b, fn_node->fn.pnames[i], pty, 1, fn_node->line);
    }

    MIRLowerStmt(&b, fn_node->fn.body);
    if (!fn->blocks[b.cur_bb].terminated) {
        MIRInst *ret = MIREmitRaw(&b, MIR_RET, MIRMkTy(MIR_TY_VOID), fn_node->line);
        if (ret) ret->lhs = -1;
        fn->blocks[b.cur_bb].terminated = 1;
    }
    free(b.loops);
}

static void MIRLowerProgramNode(MIRModule *m, Node *prog, void *typer) {
    if (!prog) return;
    if (prog->type == NPROGRAM || prog->type == NBLOCK) {
        for (int i = 0; i < prog->block.count; i++) {
            Node *st = prog->block.stmts[i];
            if (!st) continue;
            if (st->type == NFNDECL) {
                MIRLowerFn(m, st, typer);
            } else if (st->type == NMODULE && st->single.expr) {
                MIRLowerProgramNode(m, st->single.expr, typer);
            }
        }
    } else if (prog->type == NFNDECL) {
        MIRLowerFn(m, prog, typer);
    } else if (prog->type == NMODULE && prog->single.expr) {
        MIRLowerProgramNode(m, prog->single.expr, typer);
    }
}

MIRModule *MIRLowerProgram(Node *prog, void *typer) {
    MIRModule *m = (MIRModule *)calloc(1, sizeof(MIRModule));
    if (!m || !prog) return m;
    MIRLowerProgramNode(m, prog, typer);
    return m;
}

static void MIRRewriteVregUsesInBlock(MIRBlock *bb, int start_idx, int old_v, int new_v) {
    for (int i = start_idx; i < bb->inst_count; i++) {
        MIRInst *in = &bb->insts[i];
        if (in->op == MIR_NOP) continue;
        if (in->lhs == old_v) in->lhs = new_v;
        if (in->rhs == old_v) in->rhs = new_v;
        if (in->cond == old_v) in->cond = new_v;
        for (int a = 0; a < in->argc; a++) {
            if (in->args[a] == old_v) in->args[a] = new_v;
        }
    }
}

static void MIRRewriteVregUsesInFunc(MIRFunc *fn, int old_v, int new_v) {
    for (int b = 0; b < fn->block_count; b++) {
        MIRRewriteVregUsesInBlock(&fn->blocks[b], 0, old_v, new_v);
    }
}

void MIRPromoteMemToReg(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        if (fn->next_vreg <= 0) continue;
        int *last_val = (int *)malloc((size_t)fn->next_vreg * sizeof(int));
        int *is_param_alloca = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
        int *has_load = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
        if (!last_val || !is_param_alloca || !has_load) {
            free(last_val); free(is_param_alloca); free(has_load);
            continue;
        }
        for (int l = 0; l < fn->local_count; l++) {
            if (fn->locals[l].is_param && fn->locals[l].alloca_val >= 0 && fn->locals[l].alloca_val < fn->next_vreg) {
                is_param_alloca[fn->locals[l].alloca_val] = 1;
            }
        }
        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int v = 0; v < fn->next_vreg; v++) last_val[v] = -1;
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->op == MIR_NOP) continue;
                if (in->op == MIR_STORE && in->lhs >= 0 && in->lhs < fn->next_vreg) {
                    last_val[in->lhs] = in->rhs;
                } else if (in->op == MIR_LOAD && in->lhs >= 0 && in->lhs < fn->next_vreg) {
                    if (last_val[in->lhs] >= 0 && in->dst >= 0) {
                        int rep = last_val[in->lhs];
                        MIRRewriteVregUsesInFunc(fn, in->dst, rep);
                        in->op = MIR_NOP;
                    } else {
                        has_load[in->lhs] = 1;
                        if (in->dst >= 0) last_val[in->lhs] = in->dst;
                    }
                }
            }
        }
        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if ((in->op == MIR_STORE && in->lhs >= 0 && in->lhs < fn->next_vreg &&
                     !is_param_alloca[in->lhs] && !has_load[in->lhs]) ||
                    (in->op == MIR_ALLOCA && in->dst >= 0 && in->dst < fn->next_vreg &&
                     !is_param_alloca[in->dst] && !has_load[in->dst])) {
                    in->op = MIR_NOP;
                }
            }
        }
        free(last_val);
        free(is_param_alloca);
        free(has_load);
    }
}

static int MIRIntersect(const int *idom, int b1, int b2) {
    int f1 = b1, f2 = b2;
    int guard = 0;
    while (f1 != f2 && guard++ < 4096) {
        while (f1 > f2 && f1 >= 0) f1 = idom[f1];
        while (f2 > f1 && f2 >= 0) f2 = idom[f2];
        if (f1 < 0 || f2 < 0) return 0;
    }
    return f1;
}

int MIRComputeIdoms(const MIRFunc *fn, int *idom_out) {
    if (!fn || !idom_out || fn->block_count <= 0) return 0;
    int n = fn->block_count;
    for (int i = 0; i < n; i++) idom_out[i] = -1;
    idom_out[0] = 0;
    int changed = 1;
    int iter = 0;
    while (changed && iter++ < n * 4 + 8) {
        changed = 0;
        for (int b = 1; b < n; b++) {
            const MIRBlock *bb = &fn->blocks[b];
            int new_idom = -1;
            for (int p = 0; p < bb->pred_count; p++) {
                int pr = bb->preds[p];
                if (pr >= 0 && pr < n && idom_out[pr] != -1) {
                    if (new_idom == -1) new_idom = pr;
                    else new_idom = MIRIntersect(idom_out, pr, new_idom);
                }
            }
            if (new_idom != -1 && idom_out[b] != new_idom) {
                idom_out[b] = new_idom;
                changed = 1;
            }
        }
    }
    return 1;
}

void MIRVectorizeLoops(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        int has_backedge = 0;
        int pure_arith = 1;
        for (int b = 0; b < fn->block_count; b++) {
            const MIRBlock *bb = &fn->blocks[b];
            for (int s = 0; s < bb->succ_count; s++) {
                if (bb->succs[s] <= b) has_backedge = 1;
            }
            for (int i = 0; i < bb->inst_count; i++) {
                if (bb->insts[i].op == MIR_CALL) pure_arith = 0;
            }
        }
        if (has_backedge && pure_arith) {
            fn->is_simd = 1;
        }
    }
}

static int MIRDominates(const int *idom, int a, int b) {
    int cur = b;
    int guard = 0;
    while (cur >= 0 && guard++ < 4096) {
        if (cur == a) return 1;
        if (cur == idom[cur]) break;
        cur = idom[cur];
    }
    return 0;
}

void MIRLoopInvariantHoist(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        if (fn->block_count < 2) continue;
        int *idom = (int *)malloc((size_t)fn->block_count * sizeof(int));
        if (!idom) continue;
        if (!MIRComputeIdoms(fn, idom)) { free(idom); continue; }

        for (int b = 1; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            int is_loop_body = 0;
            for (int s = 0; s < bb->succ_count; s++) {
                int hdr = bb->succs[s];
                if (hdr >= 0 && hdr <= b && MIRDominates(idom, hdr, b)) {
                    is_loop_body = 1;
                    break;
                }
            }
            if (!is_loop_body) continue;

            MIRBlock *entry = &fn->blocks[0];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->op == MIR_CONST_INT || in->op == MIR_CONST_FLOAT || in->op == MIR_CONST_BOOL) {
                    if (entry->inst_count >= entry->inst_cap) {
                        int nc = entry->inst_cap ? entry->inst_cap * 2 : 16;
                        MIRInst *ni = (MIRInst *)realloc(entry->insts, (size_t)nc * sizeof(MIRInst));
                        if (!ni) break;
                        memset(ni + entry->inst_cap, 0, (size_t)(nc - entry->inst_cap) * sizeof(MIRInst));
                        entry->insts = ni;
                        entry->inst_cap = nc;
                        if (bb == entry) in = &bb->insts[i];
                    }
                    if (entry->inst_count > 0 &&
                        (entry->insts[entry->inst_count - 1].op == MIR_BR ||
                         entry->insts[entry->inst_count - 1].op == MIR_CONDBR ||
                         entry->insts[entry->inst_count - 1].op == MIR_RET)) {
                        int pos = entry->inst_count - 1;
                        entry->insts[entry->inst_count] = entry->insts[pos];
                        entry->insts[pos] = *in;
                        entry->inst_count++;
                    } else {
                        entry->insts[entry->inst_count++] = *in;
                    }
                    in->op = MIR_NOP;
                }
            }
        }
        free(idom);
    }
}

static int MIRIsPureValueOp(MIROp op) {
    return (op >= MIR_ADD && op <= MIR_LOG_OR && op != MIR_NEG && op != MIR_NOT && op != MIR_BITNOT) ||
           op == MIR_NEG || op == MIR_NOT || op == MIR_BITNOT;
}

void MIRGvn(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        if (fn->block_count <= 0) continue;
        int *idom = (int *)malloc((size_t)fn->block_count * sizeof(int));
        if (!idom) continue;
        if (!MIRComputeIdoms(fn, idom)) { free(idom); continue; }

        typedef struct { MIROp op; int lhs; int rhs; int dst; int block; } GvnEntry;
        int cap = 64, cnt = 0;
        GvnEntry *tbl = (GvnEntry *)malloc((size_t)cap * sizeof(GvnEntry));
        if (!tbl) { free(idom); continue; }

        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (!MIRIsPureValueOp(in->op) || in->dst < 0) continue;
                int l = in->lhs, r = in->rhs;
                if ((in->op == MIR_ADD || in->op == MIR_MUL || in->op == MIR_AND ||
                     in->op == MIR_OR || in->op == MIR_XOR || in->op == MIR_EQ || in->op == MIR_NEQ) &&
                    l > r) {
                    int tmp = l; l = r; r = tmp;
                }
                int found_dst = -1;
                for (int e = 0; e < cnt; e++) {
                    if (tbl[e].op == in->op && tbl[e].lhs == l && tbl[e].rhs == r &&
                        MIRDominates(idom, tbl[e].block, b)) {
                        found_dst = tbl[e].dst;
                        break;
                    }
                }
                if (found_dst >= 0) {
                    MIRRewriteVregUsesInFunc(fn, in->dst, found_dst);
                    in->op = MIR_NOP;
                } else {
                    if (cnt >= cap) {
                        int nc = cap * 2;
                        GvnEntry *nt = (GvnEntry *)realloc(tbl, (size_t)nc * sizeof(GvnEntry));
                        if (!nt) continue;
                        tbl = nt; cap = nc;
                    }
                    tbl[cnt++] = (GvnEntry){ in->op, l, r, in->dst, b };
                }
            }
        }
        free(tbl);
        free(idom);
    }
}

static const MIRFunc *MIRFindLeafCandidate(const MIRModule *m, const char *name, const MIRFunc *caller) {
    if (!m || !name) return NULL;
    for (int f = 0; f < m->func_count; f++) {
        const MIRFunc *fn = &m->funcs[f];
        if (fn == caller || !fn->name || strcmp(fn->name, name) != 0) continue;
        if (fn->block_count != 1 || fn->blocks[0].inst_count > 24 || fn->next_vreg <= 0) continue;
        int ok = 1;
        const MIRBlock *bb = &fn->blocks[0];
        for (int i = 0; i < bb->inst_count; i++) {
            MIROp op = bb->insts[i].op;
            if (op == MIR_CALL || op == MIR_BR || op == MIR_CONDBR || op == MIR_PHI) {
                ok = 0;
                break;
            }
        }
        if (ok) return fn;
    }
    return NULL;
}

void MIRInlineSmallLeafFuncs(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *caller = &m->funcs[f];
        for (int b = 0; b < caller->block_count; b++) {
            MIRBlock *bb = &caller->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *call = &bb->insts[i];
                if (call->op != MIR_CALL || !call->sval) continue;
                const MIRFunc *callee = MIRFindLeafCandidate(m, call->sval, caller);
                if (!callee || call->argc != callee->param_count) continue;

                const MIRBlock *cbb = &callee->blocks[0];
                int *vmap = (int *)malloc((size_t)callee->next_vreg * sizeof(int));
                if (!vmap) continue;
                for (int v = 0; v < callee->next_vreg; v++) vmap[v] = -1;

                int param_idx = 0;
                int ret_vreg = -1;
                int extra_insts = 0;
                for (int k = 0; k < cbb->inst_count; k++) {
                    const MIRInst *ci = &cbb->insts[k];
                    if (ci->op == MIR_NOP) continue;
                    if (ci->op == MIR_ALLOCA && param_idx < callee->param_count) {
                        if (ci->dst >= 0 && ci->dst < callee->next_vreg) {
                            vmap[ci->dst] = -2 - param_idx; /* special: maps to arg */
                        }
                        param_idx++;
                        continue;
                    }
                    if (ci->op == MIR_LOAD && ci->lhs >= 0 && ci->lhs < callee->next_vreg && vmap[ci->lhs] <= -2) {
                        int p = -(vmap[ci->lhs] + 2);
                        if (ci->dst >= 0 && ci->dst < callee->next_vreg) {
                            vmap[ci->dst] = call->args[p];
                        }
                        continue;
                    }
                    if (ci->op == MIR_RET) {
                        if (ci->lhs >= 0 && ci->lhs < callee->next_vreg) {
                            ret_vreg = vmap[ci->lhs];
                        }
                        continue;
                    }
                    if (ci->dst >= 0 && ci->dst < callee->next_vreg) {
                        vmap[ci->dst] = caller->next_vreg++;
                    }
                    extra_insts++;
                }

                if (extra_insts > 0) {
                    int need = bb->inst_count + extra_insts;
                    if (need > bb->inst_cap) {
                        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
                        while (nc < need) nc *= 2;
                        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
                        if (!ni) { free(vmap); continue; }
                        memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
                        bb->insts = ni;
                        bb->inst_cap = nc;
                        call = &bb->insts[i];
                    }
                    int tail_cnt = bb->inst_count - (i + 1);
                    if (tail_cnt > 0) {
                        memmove(&bb->insts[i + 1 + extra_insts], &bb->insts[i + 1], (size_t)tail_cnt * sizeof(MIRInst));
                    }
                    bb->inst_count += extra_insts;

                    int wpos = i + 1;
                    param_idx = 0;
                    for (int k = 0; k < cbb->inst_count; k++) {
                        const MIRInst *ci = &cbb->insts[k];
                        if (ci->op == MIR_NOP || ci->op == MIR_RET) continue;
                        if (ci->op == MIR_ALLOCA && param_idx < callee->param_count) { param_idx++; continue; }
                        if (ci->op == MIR_LOAD && ci->lhs >= 0 && ci->lhs < callee->next_vreg && vmap[ci->lhs] <= -2) continue;

                        MIRInst cloned = *ci;
                        cloned.sval = ci->sval ? MirStrdup(ci->sval) : NULL;
                        cloned.args = NULL;
                        cloned.argc = 0;
                        if (cloned.dst >= 0 && cloned.dst < callee->next_vreg) cloned.dst = vmap[cloned.dst];
                        if (cloned.lhs >= 0 && cloned.lhs < callee->next_vreg && vmap[cloned.lhs] >= 0) cloned.lhs = vmap[cloned.lhs];
                        if (cloned.rhs >= 0 && cloned.rhs < callee->next_vreg && vmap[cloned.rhs] >= 0) cloned.rhs = vmap[cloned.rhs];
                        if (cloned.cond >= 0 && cloned.cond < callee->next_vreg && vmap[cloned.cond] >= 0) cloned.cond = vmap[cloned.cond];
                        bb->insts[wpos++] = cloned;
                    }
                }

                if (call->dst >= 0 && ret_vreg >= 0) {
                    MIRRewriteVregUsesInFunc(caller, call->dst, ret_vreg);
                }
                call->op = MIR_NOP;
                free(vmap);
            }
        }
    }
}

void MIRInsertPhis(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        if (fn->block_count < 2 || fn->local_count <= 0 || fn->next_vreg <= 0) continue;
        /* Track last stored vreg per (block, local_alloca) */
        int *out_val = (int *)malloc((size_t)fn->block_count * (size_t)fn->local_count * sizeof(int));
        if (!out_val) continue;
        for (int i = 0; i < fn->block_count * fn->local_count; i++) out_val[i] = -1;

        for (int b = 0; b < fn->block_count; b++) {
            const MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                const MIRInst *in = &bb->insts[i];
                if (in->op == MIR_STORE && in->lhs >= 0) {
                    for (int l = 0; l < fn->local_count; l++) {
                        if (fn->locals[l].alloca_val == in->lhs) {
                            out_val[b * fn->local_count + l] = in->rhs;
                            break;
                        }
                    }
                }
            }
        }

        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            if (bb->pred_count < 2) continue;
            for (int l = 0; l < fn->local_count; l++) {
                int incoming_cnt = 0;
                int distinct = 0;
                int first_v = -1;
                for (int p = 0; p < bb->pred_count; p++) {
                    int pb = bb->preds[p];
                    if (pb >= 0 && pb < fn->block_count) {
                        int v = out_val[pb * fn->local_count + l];
                        if (v >= 0) {
                            incoming_cnt++;
                            if (first_v < 0) first_v = v;
                            else if (v != first_v) distinct = 1;
                        }
                    }
                }
                if (incoming_cnt >= 2 && distinct) {
                    if (bb->inst_count >= bb->inst_cap) {
                        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
                        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
                        if (!ni) continue;
                        memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
                        bb->insts = ni;
                        bb->inst_cap = nc;
                    }
                    memmove(&bb->insts[1], &bb->insts[0], (size_t)bb->inst_count * sizeof(MIRInst));
                    bb->inst_count++;
                    MIRInst *phi = &bb->insts[0];
                    memset(phi, 0, sizeof(*phi));
                    phi->op = MIR_PHI;
                    phi->dst = fn->next_vreg++;
                    phi->ty = fn->locals[l].ty;
                    phi->lhs = -1;
                    phi->rhs = -1;
                    phi->cond = -1;
                    phi->target_bb = -1;
                    phi->else_bb = -1;
                    phi->argc = bb->pred_count;
                    phi->args = (int *)malloc((size_t)bb->pred_count * sizeof(int));
                    for (int p = 0; p < bb->pred_count; p++) {
                        int pb = bb->preds[p];
                        int v = (pb >= 0 && pb < fn->block_count) ? out_val[pb * fn->local_count + l] : -1;
                        phi->args[p] = (v >= 0) ? v : first_v;
                    }
                    int phi_dst = phi->dst;
                    int alloca_v = fn->locals[l].alloca_val;
                    for (int k = 1; k < bb->inst_count; k++) {
                        MIRInst *ki = &bb->insts[k];
                        if (ki->op == MIR_STORE && ki->lhs == alloca_v) break;
                        if (ki->op == MIR_LOAD && ki->lhs == alloca_v && ki->dst >= 0) {
                            MIRRewriteVregUsesInFunc(fn, ki->dst, phi_dst);
                            ki->op = MIR_NOP;
                        }
                    }
                }
            }
        }
        free(out_val);
    }
}

void MIRStrengthReduce(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        if (fn->next_vreg <= 0) continue;
        int *is_ci = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
        int64_t *ci = (int64_t *)calloc((size_t)fn->next_vreg, sizeof(int64_t));
        if (!is_ci || !ci) { free(is_ci); free(ci); continue; }
        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->op == MIR_CONST_INT && in->dst >= 0 && in->dst < fn->next_vreg) {
                    is_ci[in->dst] = 1;
                    ci[in->dst] = in->ival;
                } else if (in->dst >= 0 && in->lhs >= 0 && in->rhs >= 0 &&
                           in->lhs < fn->next_vreg && in->rhs < fn->next_vreg) {
                    if ((in->op == MIR_ADD && is_ci[in->rhs] && ci[in->rhs] == 0) ||
                        (in->op == MIR_SUB && is_ci[in->rhs] && ci[in->rhs] == 0) ||
                        (in->op == MIR_MUL && is_ci[in->rhs] && ci[in->rhs] == 1) ||
                        (in->op == MIR_DIV && is_ci[in->rhs] && ci[in->rhs] == 1)) {
                        MIRRewriteVregUsesInFunc(fn, in->dst, in->lhs);
                        in->op = MIR_NOP;
                    } else if ((in->op == MIR_ADD && is_ci[in->lhs] && ci[in->lhs] == 0) ||
                               (in->op == MIR_MUL && is_ci[in->lhs] && ci[in->lhs] == 1)) {
                        MIRRewriteVregUsesInFunc(fn, in->dst, in->rhs);
                        in->op = MIR_NOP;
                    } else if (in->op == MIR_MUL &&
                               ((is_ci[in->rhs] && ci[in->rhs] == 0) ||
                                (is_ci[in->lhs] && ci[in->lhs] == 0))) {
                        in->op = MIR_CONST_INT;
                        in->ival = 0;
                        in->lhs = -1;
                        in->rhs = -1;
                        is_ci[in->dst] = 1;
                        ci[in->dst] = 0;
                    }
                }
            }
        }
        free(is_ci);
        free(ci);
    }
}

void MIRConstFoldAndDCE(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        if (fn->next_vreg <= 0) continue;
        int *is_const_i = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
        int64_t *const_i = (int64_t *)calloc((size_t)fn->next_vreg, sizeof(int64_t));
        int *uses = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
        if (!is_const_i || !const_i || !uses) {
            free(is_const_i); free(const_i); free(uses);
            continue;
        }
        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
                    if (in->dst >= 0 && in->dst < fn->next_vreg) {
                        is_const_i[in->dst] = 1;
                        const_i[in->dst] = in->ival;
                    }
                } else if (in->lhs >= 0 && in->rhs >= 0 &&
                           in->lhs < fn->next_vreg && in->rhs < fn->next_vreg &&
                           is_const_i[in->lhs] && is_const_i[in->rhs]) {
                    int64_t a = const_i[in->lhs], c = const_i[in->rhs], res = 0;
                    int folded = 1;
                    switch (in->op) {
                        case MIR_ADD: res = a + c; break;
                        case MIR_SUB: res = a - c; break;
                        case MIR_MUL: res = a * c; break;
                        case MIR_DIV: if (c != 0) res = a / c; else folded = 0; break;
                        case MIR_MOD: if (c != 0) res = a % c; else folded = 0; break;
                        case MIR_EQ:  res = (a == c); break;
                        case MIR_NEQ: res = (a != c); break;
                        case MIR_LT:  res = (a < c); break;
                        case MIR_GT:  res = (a > c); break;
                        case MIR_LTE: res = (a <= c); break;
                        case MIR_GTE: res = (a >= c); break;
                        default: folded = 0; break;
                    }
                    if (folded && in->dst >= 0 && in->dst < fn->next_vreg) {
                        in->op = (in->ty.kind == MIR_TY_I1) ? MIR_CONST_BOOL : MIR_CONST_INT;
                        in->ival = res;
                        in->lhs = -1;
                        in->rhs = -1;
                        is_const_i[in->dst] = 1;
                        const_i[in->dst] = res;
                    }
                } else if (in->op == MIR_CONDBR && in->cond >= 0 && in->cond < fn->next_vreg && is_const_i[in->cond]) {
                    in->op = MIR_BR;
                    in->target_bb = const_i[in->cond] ? in->target_bb : in->else_bb;
                    in->else_bb = -1;
                    in->cond = -1;
                }
            }
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->lhs >= 0 && in->lhs < fn->next_vreg) uses[in->lhs]++;
                if (in->rhs >= 0 && in->rhs < fn->next_vreg) uses[in->rhs]++;
                if (in->cond >= 0 && in->cond < fn->next_vreg) uses[in->cond]++;
                for (int a = 0; a < in->argc; a++) {
                    if (in->args[a] >= 0 && in->args[a] < fn->next_vreg) uses[in->args[a]]++;
                }
            }
        }
        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->op != MIR_NOP && in->dst >= 0 && in->dst < fn->next_vreg && uses[in->dst] == 0 &&
                    in->op != MIR_ALLOCA && in->op != MIR_CALL) {
                    in->op = MIR_NOP;
                }
            }
        }
        free(is_const_i);
        free(const_i);
        free(uses);
    }
}

void MIRRunStandardPasses(MIRModule *m) {
    if (!m) return;
    MIRInlineSmallLeafFuncs(m);
    MIRPromoteMemToReg(m);
    MIRLoopInvariantHoist(m);
    MIRGvn(m);
    MIRStrengthReduce(m);
    MIRConstFoldAndDCE(m);
}

int MIRVerify(const MIRModule *m, FILE *err_out) {
    if (!m) return 1;
    int ok = 1;
    for (int f = 0; f < m->func_count; f++) {
        const MIRFunc *fn = &m->funcs[f];
        if (fn->block_count <= 0) {
            if (err_out) fprintf(err_out, "MIRVerify: function '%s' has no blocks\n", fn->name ? fn->name : "?");
            ok = 0;
            continue;
        }
        int *defined = fn->next_vreg > 0 ? (int *)calloc((size_t)fn->next_vreg, sizeof(int)) : NULL;
        for (int b = 0; b < fn->block_count; b++) {
            const MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                const MIRInst *in = &bb->insts[i];
                if (in->op == MIR_NOP) continue;
                if (in->dst >= 0 && defined) {
                    if (in->dst >= fn->next_vreg) {
                        if (err_out) fprintf(err_out, "MIRVerify: vreg %%%d out of range in '%s'\n", in->dst, fn->name ? fn->name : "?");
                        ok = 0;
                    } else {
                        defined[in->dst]++;
                    }
                }
                if ((in->op == MIR_BR || in->op == MIR_CONDBR) &&
                    (in->target_bb < 0 || in->target_bb >= fn->block_count)) {
                    if (err_out) fprintf(err_out, "MIRVerify: invalid target_bb %d in '%s'\n", in->target_bb, fn->name ? fn->name : "?");
                    ok = 0;
                }
                if (in->op == MIR_CONDBR && (in->else_bb < 0 || in->else_bb >= fn->block_count)) {
                    if (err_out) fprintf(err_out, "MIRVerify: invalid else_bb %d in '%s'\n", in->else_bb, fn->name ? fn->name : "?");
                    ok = 0;
                }
            }
        }
        free(defined);
    }
    return ok;
}

void MIRDump(const MIRModule *m, FILE *out) {
    if (!m || !out) return;
    for (int f = 0; f < m->func_count; f++) {
        const MIRFunc *fn = &m->funcs[f];
        fprintf(out, "func @%s(", fn->name ? fn->name : "anon");
        for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
            fprintf(out, "%s%s: %s", p ? ", " : "",
                    fn->locals[p].name ? fn->locals[p].name : "arg",
                    MIRTypeName(fn->locals[p].ty.kind));
        }
        fprintf(out, ") -> %s {\n", MIRTypeName(fn->ret_ty.kind));
        for (int b = 0; b < fn->block_count; b++) {
            const MIRBlock *bb = &fn->blocks[b];
            fprintf(out, "  %s:\n", bb->label);
            for (int i = 0; i < bb->inst_count; i++) {
                const MIRInst *in = &bb->insts[i];
                if (in->op == MIR_NOP) continue;
                fprintf(out, "    ");
                if (in->dst >= 0) fprintf(out, "%%%d = ", in->dst);
                fprintf(out, "%s", MIROpName(in->op));
                if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
                    fprintf(out, " %lld", (long long)in->ival);
                } else if (in->op == MIR_CONST_FLOAT) {
                    fprintf(out, " %g", in->fval);
                } else if (in->op == MIR_CONST_STR && in->sval) {
                    fprintf(out, " \"%s\"", in->sval);
                } else if (in->op == MIR_PHI) {
                    fprintf(out, " [");
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(out, "%s%%%d", a ? ", " : "", in->args[a]);
                    }
                    fprintf(out, "]");
                } else if (in->op == MIR_CALL) {
                    fprintf(out, " @%s(", in->sval ? in->sval : "unknown");
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(out, "%s%%%d", a ? ", " : "", in->args[a]);
                    }
                    fprintf(out, ")");
                } else if (in->op == MIR_BR) {
                    fprintf(out, " bb%d", in->target_bb);
                } else if (in->op == MIR_CONDBR) {
                    fprintf(out, " %%%d, bb%d, bb%d", in->cond, in->target_bb, in->else_bb);
                } else if (in->op == MIR_RET) {
                    if (in->lhs >= 0) fprintf(out, " %%%d", in->lhs);
                } else {
                    if (in->lhs >= 0) fprintf(out, " %%%d", in->lhs);
                    if (in->rhs >= 0) fprintf(out, ", %%%d", in->rhs);
                }
                fprintf(out, " : %s\n", MIRTypeName(in->ty.kind));
            }
        }
        fprintf(out, "}\n\n");
    }
}

void MIRFreeModule(MIRModule *m) {
    if (!m) return;
    for (int f = 0; f < m->func_count; f++) {
        MIRFunc *fn = &m->funcs[f];
        free(fn->name);
        for (int l = 0; l < fn->local_count; l++) {
            free(fn->locals[l].name);
        }
        free(fn->locals);
        for (int b = 0; b < fn->block_count; b++) {
            MIRBlock *bb = &fn->blocks[b];
            for (int i = 0; i < bb->inst_count; i++) {
                free(bb->insts[i].sval);
                free(bb->insts[i].args);
            }
            free(bb->insts);
            free(bb->preds);
            free(bb->succs);
        }
        free(fn->blocks);
    }
    for (int i = 0; i < m->intern_count; i++) {
        free(m->intern_strs[i]);
    }
    free(m->intern_strs);
    free(m->funcs);
    free(m);
}
