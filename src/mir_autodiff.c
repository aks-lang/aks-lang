// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_autodiff.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *AdStrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}

static const MIRFunc *FindMirFnConst(const MIRModule *m, const char *name) {
    if (!m || !name) return NULL;
    for (int i = 0; i < m->func_count; i++) {
        if (m->funcs[i].name && strcmp(m->funcs[i].name, name) == 0) return &m->funcs[i];
    }
    return NULL;
}

static MIRFunc *AllocMirFunc(MIRModule *m, const char *name, MIRType ret_ty, int param_count) {
    if (!m || !name) return NULL;
    if (m->func_count >= m->func_cap) {
        int nc = m->func_cap ? m->func_cap * 2 : 16;
        MIRFunc *nf = (MIRFunc *)realloc(m->funcs, (size_t)nc * sizeof(MIRFunc));
        if (!nf) return NULL;
        memset(nf + m->func_cap, 0, (size_t)(nc - m->func_cap) * sizeof(MIRFunc));
        m->funcs = nf;
        m->func_cap = nc;
    }
    MIRFunc *fn = &m->funcs[m->func_count++];
    memset(fn, 0, sizeof(*fn));
    fn->name = AdStrdup(name);
    fn->ret_ty = ret_ty;
    fn->param_count = param_count;

    fn->block_cap = 4;
    fn->blocks = (MIRBlock *)calloc((size_t)fn->block_cap, sizeof(MIRBlock));
    fn->block_count = 1;
    snprintf(fn->blocks[0].label, sizeof(fn->blocks[0].label), "entry");
    fn->blocks[0].id = 0;
    return fn;
}

static MIRInst *AdEmit(MIRFunc *fn, MIROp op, MIRTypeKind tk, int lhs, int rhs,
                       double fval, int64_t ival, const char *sval) {
    if (!fn || fn->block_count <= 0) return NULL;
    MIRBlock *bb = &fn->blocks[0];
    if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 32;
        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (!ni) return NULL;
        bb->insts = ni;
        bb->inst_cap = nc;
    }
    MIRInst *in = &bb->insts[bb->inst_count++];
    memset(in, 0, sizeof(*in));
    in->op = op;
    in->ty = MIRMkTy(tk);
    in->lhs = lhs;
    in->rhs = rhs;
    in->val = -1;
    in->cond = -1;
    in->fval = fval;
    in->ival = ival;
    in->target_bb = -1;
    in->else_bb = -1;
    if (sval) in->sval = AdStrdup(sval);
    int no_dst = (tk == MIR_TY_VOID || op == MIR_STORE || op == MIR_INDEX_STORE ||
                  op == MIR_RET || op == MIR_BR || op == MIR_CONDBR || op == MIR_NOP);
    in->dst = no_dst ? -1 : (fn->next_vreg++);
    return in;
}

static int AdAddCall1(MIRFunc *fn, const char *cname, int arg0) {
    MIRInst *c = AdEmit(fn, MIR_CALL, MIR_TY_F64, -1, -1, 0.0, 0, cname);
    if (!c) return -1;
    c->args = (int *)malloc(sizeof(int));
    c->args[0] = arg0;
    c->argc = 1;
    return c->dst;
}

static int AdConstF(MIRFunc *fn, double v) {
    MIRInst *c = AdEmit(fn, MIR_CONST_FLOAT, MIR_TY_F64, -1, -1, v, 0, NULL);
    return c ? c->dst : -1;
}

static int AdBin(MIRFunc *fn, MIROp op, int l, int r) {
    MIRInst *c = AdEmit(fn, op, MIR_TY_F64, l, r, 0.0, 0, NULL);
    return c ? c->dst : -1;
}

static int AdAccum(MIRFunc *fn, int *adj_map, int nv, int target_v, int delta_v) {
    if (target_v < 0 || target_v >= nv || delta_v < 0) return -1;
    if (adj_map[target_v] < 0) {
        adj_map[target_v] = delta_v;
    } else {
        adj_map[target_v] = AdBin(fn, MIR_ADD, adj_map[target_v], delta_v);
    }
    return adj_map[target_v];
}

typedef struct {
    MIRInst inst;
    int orig_dst;
} TapeEntry;

static MIRFunc *BuildAdjointCore(MIRModule *m, const char *fn_name,
                                 const char *out_name, int single_param_idx) {
    if (!m || !fn_name || !out_name) return NULL;
    MIRPromoteMemToReg(m);
    const MIRFunc *fwd = FindMirFnConst(m, fn_name);
    if (!fwd || fwd->block_count <= 0 || fwd->next_vreg <= 0 || fwd->unsupported_nodes)
        return NULL;

    int P = fwd->param_count;
    int NV = fwd->next_vreg;
    if (P <= 0 || NV > 8192) return NULL;

    int total_insts = 0;
    for (int b = 0; b < fwd->block_count; b++) total_insts += fwd->blocks[b].inst_count;
    if (total_insts <= 0 || total_insts > 4096) return NULL;

    /* Snapshot forward ops cleanly before growing m->funcs */
    char fwd_name_buf[128];
    snprintf(fwd_name_buf, sizeof(fwd_name_buf), "%.127s", fwd->name);
    int is_array_grad = (single_param_idx < 0);
    int out_params = is_array_grad ? (P + 1) : P;

    int *param_vreg = (int *)malloc((size_t)P * sizeof(int));
    int *primal_map = (int *)malloc((size_t)NV * sizeof(int));
    int *adj_map = (int *)malloc((size_t)NV * sizeof(int));
    TapeEntry *tape = (TapeEntry *)calloc((size_t)total_insts, sizeof(TapeEntry));
    char **param_names = (char **)calloc((size_t)out_params, sizeof(char *));
    if (!param_vreg || !primal_map || !adj_map || !tape || !param_names) {
        free(param_vreg); free(primal_map); free(adj_map); free(tape); free(param_names);
        return NULL;
    }
    for (int v = 0; v < NV; v++) { primal_map[v] = -1; adj_map[v] = -1; }

    for (int p = 0; p < P; p++) {
        param_names[p] = AdStrdup((p < fwd->local_count && fwd->locals[p].name) ? fwd->locals[p].name : "x");
        param_vreg[p] = -1;
    }
    if (is_array_grad) {
        param_names[P] = AdStrdup("__grad_out");
    }

    /* Record linear tape across blocks (requires straight-line or acyclic lowered forward DAG) */
    int tape_len = 0;
    int ret_v = -1;
    int can_diff = 1;
    for (int b = 0; b < fwd->block_count && can_diff; b++) {
        const MIRBlock *bb = &fwd->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP || in->op == MIR_ALLOCA || in->op == MIR_ASSUME) continue;
            if (in->op == MIR_LOAD && in->lhs >= 0 && in->lhs < P) {
                if (param_vreg[in->lhs] < 0) param_vreg[in->lhs] = in->dst;
            }
            if (in->op == MIR_RET) {
                if (in->lhs >= 0) ret_v = in->lhs;
                continue;
            }
            if (in->op == MIR_BR) continue;
            if (in->op == MIR_CONDBR || in->op == MIR_PHI) {
                can_diff = 0;
                break;
            }
            tape[tape_len].inst = *in;
            tape[tape_len].orig_dst = in->dst;
            tape[tape_len].inst.sval = in->sval ? AdStrdup(in->sval) : NULL;
            if (in->argc > 0 && in->args) {
                tape[tape_len].inst.args = (int *)malloc((size_t)in->argc * sizeof(int));
                memcpy(tape[tape_len].inst.args, in->args, (size_t)in->argc * sizeof(int));
            } else {
                tape[tape_len].inst.args = NULL;
            }
            tape_len++;
        }
    }

    if (!can_diff || ret_v < 0) {
        for (int t = 0; t < tape_len; t++) {
            free(tape[t].inst.sval);
            free(tape[t].inst.args);
        }
        for (int p = 0; p < out_params; p++) free(param_names[p]);
        free(param_vreg); free(primal_map); free(adj_map); free(tape); free(param_names);
        return NULL;
    }

    MIRFunc *gfn = AllocMirFunc(m, out_name, MIRMkTy(MIR_TY_F64), out_params);
    if (!gfn) {
        for (int t = 0; t < tape_len; t++) {
            free(tape[t].inst.sval);
            free(tape[t].inst.args);
        }
        for (int p = 0; p < out_params; p++) free(param_names[p]);
        free(param_vreg); free(primal_map); free(adj_map); free(tape); free(param_names);
        return NULL;
    }

    gfn->local_count = out_params;
    gfn->local_cap = out_params;
    gfn->locals = (MIRLocal *)calloc((size_t)out_params, sizeof(MIRLocal));
    for (int p = 0; p < out_params; p++) {
        gfn->locals[p].name = param_names[p];
        gfn->locals[p].is_param = 1;
        gfn->locals[p].ty = (p < P) ? MIRMkTy(MIR_TY_F64) : MIRMkTy(MIR_TY_ARRAY);
    }

    /* Emit parameter loads into primal_map */
    int *g_param_vreg = (int *)malloc((size_t)P * sizeof(int));
    for (int p = 0; p < P; p++) {
        MIRInst *ld = AdEmit(gfn, MIR_LOAD, MIR_TY_F64, p, -1, 0.0, 0, NULL);
        g_param_vreg[p] = ld ? ld->dst : -1;
        if (param_vreg[p] >= 0 && param_vreg[p] < NV) {
            primal_map[param_vreg[p]] = g_param_vreg[p];
        }
    }

    /* Forward pass replay into gfn */
    for (int t = 0; t < tape_len; t++) {
        const MIRInst *in = &tape[t].inst;
        int d = tape[t].orig_dst;
        if (in->op == MIR_LOAD && in->lhs >= 0 && in->lhs < P) {
            if (d >= 0 && d < NV) primal_map[d] = g_param_vreg[in->lhs];
            continue;
        }
        if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
            int cv = AdConstF(gfn, (double)in->ival);
            if (d >= 0 && d < NV) primal_map[d] = cv;
        } else if (in->op == MIR_CONST_FLOAT) {
            int cv = AdConstF(gfn, in->fval);
            if (d >= 0 && d < NV) primal_map[d] = cv;
        } else if (in->op == MIR_CAST && in->lhs >= 0 && in->lhs < NV) {
            if (d >= 0 && d < NV) primal_map[d] = primal_map[in->lhs];
        } else if (in->op == MIR_NEG && in->lhs >= 0 && in->lhs < NV) {
            MIRInst *ng = AdEmit(gfn, MIR_NEG, MIR_TY_F64, primal_map[in->lhs], -1, 0.0, 0, NULL);
            if (d >= 0 && d < NV && ng) primal_map[d] = ng->dst;
        } else if ((in->op == MIR_ADD || in->op == MIR_SUB || in->op == MIR_MUL || in->op == MIR_DIV) &&
                   in->lhs >= 0 && in->lhs < NV && in->rhs >= 0 && in->rhs < NV) {
            int bv = AdBin(gfn, in->op, primal_map[in->lhs], primal_map[in->rhs]);
            if (d >= 0 && d < NV) primal_map[d] = bv;
        } else if (in->op == MIR_CALL && in->sval && in->argc == 1 &&
                   in->args[0] >= 0 && in->args[0] < NV) {
            int cv = AdAddCall1(gfn, in->sval, primal_map[in->args[0]]);
            if (d >= 0 && d < NV) primal_map[d] = cv;
        }
    }

    /* Reverse pass: d(ret_v)/d(ret_v) = 1.0 */
    adj_map[ret_v] = AdConstF(gfn, 1.0);
    for (int t = tape_len - 1; t >= 0; t--) {
        const MIRInst *in = &tape[t].inst;
        int d = tape[t].orig_dst;
        if (d < 0 || d >= NV || adj_map[d] < 0) continue;
        int dc = adj_map[d];

        if (in->op == MIR_LOAD && in->lhs >= 0 && in->lhs < P) {
            int pv = param_vreg[in->lhs];
            if (pv >= 0 && pv != d) AdAccum(gfn, adj_map, NV, pv, dc);
            continue;
        }
        if (in->op == MIR_CAST && in->lhs >= 0 && in->lhs < NV) {
            AdAccum(gfn, adj_map, NV, in->lhs, dc);
        } else if (in->op == MIR_NEG && in->lhs >= 0 && in->lhs < NV) {
            MIRInst *ng = AdEmit(gfn, MIR_NEG, MIR_TY_F64, dc, -1, 0.0, 0, NULL);
            if (ng) AdAccum(gfn, adj_map, NV, in->lhs, ng->dst);
        } else if (in->op == MIR_ADD && in->lhs >= 0 && in->rhs >= 0) {
            AdAccum(gfn, adj_map, NV, in->lhs, dc);
            AdAccum(gfn, adj_map, NV, in->rhs, dc);
        } else if (in->op == MIR_SUB && in->lhs >= 0 && in->rhs >= 0) {
            AdAccum(gfn, adj_map, NV, in->lhs, dc);
            MIRInst *ng = AdEmit(gfn, MIR_NEG, MIR_TY_F64, dc, -1, 0.0, 0, NULL);
            if (ng) AdAccum(gfn, adj_map, NV, in->rhs, ng->dst);
        } else if (in->op == MIR_MUL && in->lhs >= 0 && in->rhs >= 0) {
            int da = AdBin(gfn, MIR_MUL, dc, primal_map[in->rhs]);
            int db = AdBin(gfn, MIR_MUL, dc, primal_map[in->lhs]);
            AdAccum(gfn, adj_map, NV, in->lhs, da);
            AdAccum(gfn, adj_map, NV, in->rhs, db);
        } else if (in->op == MIR_DIV && in->lhs >= 0 && in->rhs >= 0) {
            int pb = primal_map[in->rhs];
            int pa = primal_map[in->lhs];
            int da = AdBin(gfn, MIR_DIV, dc, pb);
            int bb = AdBin(gfn, MIR_MUL, pb, pb);
            int num = AdBin(gfn, MIR_MUL, dc, pa);
            int neg_num = -1;
            MIRInst *ng = AdEmit(gfn, MIR_NEG, MIR_TY_F64, num, -1, 0.0, 0, NULL);
            neg_num = ng ? ng->dst : -1;
            int db = AdBin(gfn, MIR_DIV, neg_num, bb);
            AdAccum(gfn, adj_map, NV, in->lhs, da);
            AdAccum(gfn, adj_map, NV, in->rhs, db);
        } else if (in->op == MIR_CALL && in->sval && in->argc == 1 && in->args[0] >= 0) {
            int px = primal_map[in->args[0]];
            int dx = -1;
            if (strcmp(in->sval, "sin") == 0) {
                dx = AdBin(gfn, MIR_MUL, dc, AdAddCall1(gfn, "cos", px));
            } else if (strcmp(in->sval, "cos") == 0) {
                int s = AdAddCall1(gfn, "sin", px);
                MIRInst *ns = AdEmit(gfn, MIR_NEG, MIR_TY_F64, s, -1, 0.0, 0, NULL);
                if (ns) dx = AdBin(gfn, MIR_MUL, dc, ns->dst);
            } else if (strcmp(in->sval, "exp") == 0) {
                dx = AdBin(gfn, MIR_MUL, dc, primal_map[d]);
            } else if (strcmp(in->sval, "log") == 0) {
                dx = AdBin(gfn, MIR_DIV, dc, px);
            } else if (strcmp(in->sval, "sqrt") == 0) {
                int two = AdConstF(gfn, 2.0);
                int denom = AdBin(gfn, MIR_MUL, two, primal_map[d]);
                dx = AdBin(gfn, MIR_DIV, dc, denom);
            } else if (strcmp(in->sval, "abs") == 0 || strcmp(in->sval, "fabs") == 0) {
                int sgn = AdBin(gfn, MIR_DIV, px, AdAddCall1(gfn, "fabs", AdBin(gfn, MIR_ADD, px, AdConstF(gfn, 1e-18))));
                dx = AdBin(gfn, MIR_MUL, dc, sgn);
            }
            if (dx >= 0) AdAccum(gfn, adj_map, NV, in->args[0], dx);
        }
    }

    int final_ret = -1;
    if (is_array_grad) {
        MIRInst *arr_ld = AdEmit(gfn, MIR_LOAD, MIR_TY_ARRAY, P, -1, 0.0, 0, NULL);
        int arr_v = arr_ld ? arr_ld->dst : -1;
        for (int p = 0; p < P; p++) {
            int gv = (param_vreg[p] >= 0 && adj_map[param_vreg[p]] >= 0)
                         ? adj_map[param_vreg[p]]
                         : AdConstF(gfn, 0.0);
            MIRInst *idx_c = AdEmit(gfn, MIR_CONST_INT, MIR_TY_I64, -1, -1, 0.0, p, NULL);
            int idx_v = idx_c ? idx_c->dst : -1;
            MIRInst *st = AdEmit(gfn, MIR_INDEX_STORE, MIR_TY_VOID, arr_v, idx_v, 0.0, 0, NULL);
            if (st) st->val = gv;
        }
        final_ret = primal_map[ret_v];
    } else {
        int pk = single_param_idx;
        if (pk >= 0 && pk < P && param_vreg[pk] >= 0 && adj_map[param_vreg[pk]] >= 0) {
            final_ret = adj_map[param_vreg[pk]];
        } else {
            final_ret = AdConstF(gfn, 0.0);
        }
    }
    AdEmit(gfn, MIR_RET, MIR_TY_VOID, final_ret, -1, 0.0, 0, NULL);
    gfn->blocks[0].terminated = 1;

    for (int t = 0; t < tape_len; t++) {
        free(tape[t].inst.sval);
        free(tape[t].inst.args);
    }
    free(g_param_vreg);
    free(param_vreg);
    free(primal_map);
    free(adj_map);
    free(tape);
    free(param_names);
    return gfn;
}

MIRFunc *MIRBuildAdjointFunc(MIRModule *m, const char *fn_name, const char *grad_fn_name) {
    char buf[160];
    if (!grad_fn_name && fn_name) {
        snprintf(buf, sizeof(buf), "%.140s__grad", fn_name);
        grad_fn_name = buf;
    }
    return BuildAdjointCore(m, fn_name, grad_fn_name, -1);
}

MIRFunc *MIRBuildAdjointPartial(MIRModule *m, const char *fn_name, int param_idx, const char *partial_name) {
    char buf[160];
    if (!partial_name && fn_name) {
        snprintf(buf, sizeof(buf), "%.140s__d%d", fn_name, param_idx);
        partial_name = buf;
    }
    return BuildAdjointCore(m, fn_name, partial_name, param_idx);
}

typedef enum {
    TP_CONST = 0,
    TP_ADD,
    TP_SUB,
    TP_MUL,
    TP_DIV,
    TP_NEG,
    TP_SIN,
    TP_COS,
    TP_EXP,
    TP_LOG,
    TP_SQRT,
    TP_ABS
} AdTapeOp;

typedef struct {
    AdTapeOp op;
    int lhs;
    int rhs;
    double val;
    double adj;
} AdDynNode;

typedef struct {
    AdDynNode *nodes;
    int count;
    int cap;
} AdDynTape;

static int AdTapePush(AdDynTape *t, AdTapeOp op, int lhs, int rhs, double val) {
    if (!t) return -1;
    if (t->count >= t->cap) {
        int nc = t->cap ? t->cap * 2 : 256;
        AdDynNode *nn = (AdDynNode *)realloc(t->nodes, (size_t)nc * sizeof(AdDynNode));
        if (!nn) return -1;
        t->nodes = nn;
        t->cap = nc;
    }
    int id = t->count++;
    t->nodes[id].op = op;
    t->nodes[id].lhs = lhs;
    t->nodes[id].rhs = rhs;
    t->nodes[id].val = val;
    t->nodes[id].adj = 0.0;
    return id;
}

static int EvalFuncCFGCore(const MIRModule *m, const char *fn_name,
                           const double *args, int argc,
                           double *out_arr, int out_arr_len,
                           double *grads_out, int grad_cap,
                           double *out_val, int record_grad) {
    const MIRFunc *fn = FindMirFnConst(m, fn_name);
    if (!fn || fn->block_count <= 0 || fn->next_vreg <= 0 || fn->next_vreg > 16384) return 0;

    int nv = fn->next_vreg;
    int nslots = nv + fn->local_count + 64;
    double *vregs = (double *)calloc((size_t)nv, sizeof(double));
    double *slots = (double *)calloc((size_t)nslots, sizeof(double));
    int *vreg_tid = record_grad ? (int *)malloc((size_t)nv * sizeof(int)) : NULL;
    int *slot_tid = record_grad ? (int *)malloc((size_t)nslots * sizeof(int)) : NULL;
    if (!vregs || !slots || (record_grad && (!vreg_tid || !slot_tid))) {
        free(vregs); free(slots); free(vreg_tid); free(slot_tid);
        return 0;
    }

    AdDynTape tape = {0};
    if (record_grad) {
        for (int i = 0; i < nv; i++) vreg_tid[i] = -1;
        for (int i = 0; i < nslots; i++) slot_tid[i] = -1;
    }

    for (int p = 0; p < argc && p < nslots; p++) {
        slots[p] = args[p];
        if (record_grad) {
            int tid = AdTapePush(&tape, TP_CONST, -1, -1, args[p]);
            slot_tid[p] = tid;
        }
    }

    int cur_bb = 0;
    int prev_bb = -1;
    int steps = 0;
    double retval = 0.0;
    int ret_tid = -1;
    int ok = 1;

    while (cur_bb >= 0 && cur_bb < fn->block_count && steps < 500000) {
        const MIRBlock *bb = &fn->blocks[cur_bb];
        int next_bb = -1;
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            steps++;
            int d = in->dst;
            switch (in->op) {
            case MIR_NOP:
            case MIR_ALLOCA:
            case MIR_ASSUME:
                break;
            case MIR_CONST_INT:
            case MIR_CONST_BOOL:
                if (d >= 0 && d < nv) {
                    vregs[d] = (double)in->ival;
                    if (record_grad) vreg_tid[d] = AdTapePush(&tape, TP_CONST, -1, -1, vregs[d]);
                }
                break;
            case MIR_CONST_FLOAT:
                if (d >= 0 && d < nv) {
                    vregs[d] = in->fval;
                    if (record_grad) vreg_tid[d] = AdTapePush(&tape, TP_CONST, -1, -1, vregs[d]);
                }
                break;
            case MIR_LOAD:
                if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nslots) {
                    vregs[d] = slots[in->lhs];
                    if (record_grad) vreg_tid[d] = slot_tid[in->lhs];
                }
                break;
            case MIR_STORE:
                if (in->lhs >= 0 && in->lhs < nslots && in->rhs >= 0 && in->rhs < nv) {
                    slots[in->lhs] = vregs[in->rhs];
                    if (record_grad) slot_tid[in->lhs] = vreg_tid[in->rhs];
                }
                break;
            case MIR_INDEX_STORE:
                if (out_arr && in->rhs >= 0 && in->rhs < nv && in->val >= 0 && in->val < nv) {
                    int idx = (int)llround(vregs[in->rhs]);
                    if (idx >= 0 && idx < out_arr_len) out_arr[idx] = vregs[in->val];
                }
                break;
            case MIR_CAST:
                if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) {
                    vregs[d] = vregs[in->lhs];
                    if (record_grad) vreg_tid[d] = vreg_tid[in->lhs];
                }
                break;
            case MIR_NEG:
                if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) {
                    vregs[d] = -vregs[in->lhs];
                    if (record_grad) vreg_tid[d] = AdTapePush(&tape, TP_NEG, vreg_tid[in->lhs], -1, vregs[d]);
                }
                break;
            case MIR_NOT:
                if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) {
                    vregs[d] = (vregs[in->lhs] == 0.0) ? 1.0 : 0.0;
                    if (record_grad) vreg_tid[d] = AdTapePush(&tape, TP_CONST, -1, -1, vregs[d]);
                }
                break;
            case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV:
            case MIR_LT: case MIR_LTE: case MIR_GT: case MIR_GTE: case MIR_EQ: case MIR_NEQ: {
                double a = (in->lhs >= 0 && in->lhs < nv) ? vregs[in->lhs] : 0.0;
                double b = (in->rhs >= 0 && in->rhs < nv) ? vregs[in->rhs] : 0.0;
                double r = 0.0;
                AdTapeOp top = TP_CONST;
                if (in->op == MIR_ADD)      { r = a + b; top = TP_ADD; }
                else if (in->op == MIR_SUB) { r = a - b; top = TP_SUB; }
                else if (in->op == MIR_MUL) { r = a * b; top = TP_MUL; }
                else if (in->op == MIR_DIV) { r = (b != 0.0) ? (a / b) : 0.0; top = TP_DIV; }
                else if (in->op == MIR_LT)  r = (a < b) ? 1.0 : 0.0;
                else if (in->op == MIR_LTE) r = (a <= b) ? 1.0 : 0.0;
                else if (in->op == MIR_GT)  r = (a > b) ? 1.0 : 0.0;
                else if (in->op == MIR_GTE) r = (a >= b) ? 1.0 : 0.0;
                else if (in->op == MIR_EQ)  r = (a == b) ? 1.0 : 0.0;
                else if (in->op == MIR_NEQ) r = (a != b) ? 1.0 : 0.0;
                if (d >= 0 && d < nv) {
                    vregs[d] = r;
                    if (record_grad) {
                        vreg_tid[d] = (top != TP_CONST)
                                          ? AdTapePush(&tape, top, vreg_tid[in->lhs], vreg_tid[in->rhs], r)
                                          : AdTapePush(&tape, TP_CONST, -1, -1, r);
                    }
                }
                break;
            }
            case MIR_PHI:
                if (d >= 0 && d < nv && in->argc > 0) {
                    int pi = 0;
                    for (int p = 0; p < bb->pred_count; p++) {
                        if (bb->preds[p] == prev_bb) { pi = p; break; }
                    }
                    int av = (pi < in->argc) ? in->args[pi] : in->args[0];
                    if (av >= 0 && av < nv) {
                        vregs[d] = vregs[av];
                        if (record_grad) vreg_tid[d] = vreg_tid[av];
                    }
                }
                break;
            case MIR_CALL:
                if (in->sval && in->argc >= 1 && in->args[0] >= 0 && in->args[0] < nv) {
                    double x = vregs[in->args[0]];
                    double r = 0.0;
                    AdTapeOp top = TP_CONST;
                    if (strcmp(in->sval, "sin") == 0)       { r = sin(x); top = TP_SIN; }
                    else if (strcmp(in->sval, "cos") == 0)  { r = cos(x); top = TP_COS; }
                    else if (strcmp(in->sval, "tan") == 0)  r = tan(x);
                    else if (strcmp(in->sval, "exp") == 0)  { r = exp(x); top = TP_EXP; }
                    else if (strcmp(in->sval, "log") == 0)  { r = (x > 0.0) ? log(x) : 0.0; top = TP_LOG; }
                    else if (strcmp(in->sval, "sqrt") == 0) { r = (x >= 0.0) ? sqrt(x) : 0.0; top = TP_SQRT; }
                    else if (strcmp(in->sval, "abs") == 0 || strcmp(in->sval, "fabs") == 0) {
                        r = fabs(x); top = TP_ABS;
                    } else {
                        double sub_args[16];
                        int sa = (in->argc < 16) ? in->argc : 16;
                        for (int k = 0; k < sa; k++) sub_args[k] = vregs[in->args[k]];
                        EvalFuncCFGCore(m, in->sval, sub_args, sa, NULL, 0, NULL, 0, &r, 0);
                    }
                    if (d >= 0 && d < nv) {
                        vregs[d] = r;
                        if (record_grad) {
                            vreg_tid[d] = (top != TP_CONST)
                                              ? AdTapePush(&tape, top, vreg_tid[in->args[0]], -1, r)
                                              : AdTapePush(&tape, TP_CONST, -1, -1, r);
                        }
                    }
                }
                break;
            case MIR_BR:
                next_bb = in->target_bb;
                break;
            case MIR_CONDBR:
                if (in->cond >= 0 && in->cond < nv) {
                    next_bb = (vregs[in->cond] != 0.0) ? in->target_bb : in->else_bb;
                }
                break;
            case MIR_RET:
                retval = (in->lhs >= 0 && in->lhs < nv) ? vregs[in->lhs] : 0.0;
                if (record_grad && in->lhs >= 0 && in->lhs < nv) ret_tid = vreg_tid[in->lhs];
                goto done;
            default:
                break;
            }
        }
        prev_bb = cur_bb;
        cur_bb = next_bb;
        if (cur_bb < 0) break;
    }

done:
    if (record_grad && grads_out && grad_cap > 0) {
        for (int p = 0; p < grad_cap; p++) grads_out[p] = 0.0;
        if (ret_tid >= 0 && ret_tid < tape.count) {
            tape.nodes[ret_tid].adj = 1.0;
            for (int t = tape.count - 1; t >= 0; t--) {
                const AdDynNode *nd = &tape.nodes[t];
                double dc = nd->adj;
                if (dc == 0.0) continue;
                int l = nd->lhs, r = nd->rhs;
                switch (nd->op) {
                case TP_ADD:
                    if (l >= 0) tape.nodes[l].adj += dc;
                    if (r >= 0) tape.nodes[r].adj += dc;
                    break;
                case TP_SUB:
                    if (l >= 0) tape.nodes[l].adj += dc;
                    if (r >= 0) tape.nodes[r].adj -= dc;
                    break;
                case TP_MUL:
                    if (l >= 0 && r >= 0) {
                        tape.nodes[l].adj += dc * tape.nodes[r].val;
                        tape.nodes[r].adj += dc * tape.nodes[l].val;
                    }
                    break;
                case TP_DIV:
                    if (l >= 0 && r >= 0 && tape.nodes[r].val != 0.0) {
                        double vb = tape.nodes[r].val;
                        double va = tape.nodes[l].val;
                        tape.nodes[l].adj += dc / vb;
                        tape.nodes[r].adj -= dc * va / (vb * vb);
                    }
                    break;
                case TP_NEG:
                    if (l >= 0) tape.nodes[l].adj -= dc;
                    break;
                case TP_SIN:
                    if (l >= 0) tape.nodes[l].adj += dc * cos(tape.nodes[l].val);
                    break;
                case TP_COS:
                    if (l >= 0) tape.nodes[l].adj -= dc * sin(tape.nodes[l].val);
                    break;
                case TP_EXP:
                    if (l >= 0) tape.nodes[l].adj += dc * nd->val;
                    break;
                case TP_LOG:
                    if (l >= 0 && tape.nodes[l].val != 0.0) tape.nodes[l].adj += dc / tape.nodes[l].val;
                    break;
                case TP_SQRT:
                    if (l >= 0 && nd->val != 0.0) tape.nodes[l].adj += dc / (2.0 * nd->val);
                    break;
                case TP_ABS:
                    if (l >= 0) tape.nodes[l].adj += (tape.nodes[l].val >= 0.0) ? dc : -dc;
                    break;
                default:
                    break;
                }
            }
            for (int p = 0; p < argc && p < grad_cap && p < tape.count; p++) {
                grads_out[p] = tape.nodes[p].adj;
            }
        }
    }
    free(tape.nodes);
    free(vreg_tid);
    free(slot_tid);
    free(vregs);
    free(slots);
    if (out_val) *out_val = retval;
    return ok;
}

int MIREvalFuncF64(const MIRModule *m, const char *fn_name,
                   const double *args, int argc,
                   double *out_arr, int out_arr_len,
                   double *out_val) {
    return EvalFuncCFGCore(m, fn_name, args, argc, out_arr, out_arr_len, NULL, 0, out_val, 0);
}

int MIREvalFuncWithGradCFG(const MIRModule *m, const char *fn_name,
                           const double *args, int argc,
                           double *grads_out, int grad_cap,
                           double *out_val) {
    return EvalFuncCFGCore(m, fn_name, args, argc, NULL, 0, grads_out, grad_cap, out_val, 1);
}

static int EvalInverseStep(const MIRModule *m, const char *eval_name, int use_cfg_tape,
                           const double *theta, int param_count,
                           double *grads_out, double *val_out) {
    if (use_cfg_tape) {
        return MIREvalFuncWithGradCFG(m, eval_name, theta, param_count, grads_out, param_count, val_out);
    }
    return MIREvalFuncF64(m, eval_name, theta, param_count, grads_out, param_count, val_out);
}

int MIRSolveInverse(MIRModule *m, const char *fn_name, double target_val,
                    const double *init_params, int param_count,
                    int max_iters, double tol,
                    double *out_params, MIRInverseReport *report) {
    MIRInverseReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.target_val = target_val;
    if (!m || !fn_name || !init_params || !out_params || param_count <= 0 || param_count > 64) {
        if (report) *report = rep;
        return 0;
    }
    if (max_iters <= 0) max_iters = 500;
    if (tol <= 0.0) tol = 1e-7;

    char grad_name[160];
    snprintf(grad_name, sizeof(grad_name), "%.140s__grad", fn_name);
    int use_cfg_tape = 0;
    const char *eval_name = grad_name;
    if (!FindMirFnConst(m, grad_name)) {
        MIRFunc *gf = MIRBuildAdjointFunc(m, fn_name, grad_name);
        if (gf) {
            rep.grad_fn_generated = 1;
        } else {
            /* CFG contains branches or loops; execute dynamic Wengert tape over original CFG */
            use_cfg_tape = 1;
            eval_name = fn_name;
        }
    }

    double theta[64], grads[64], m_adam[64], v_adam[64];
    for (int i = 0; i < param_count; i++) {
        theta[i] = init_params[i];
        grads[i] = 0.0;
        m_adam[i] = 0.0;
        v_adam[i] = 0.0;
    }

    double cur_val = 0.0;
    EvalInverseStep(m, eval_name, use_cfg_tape, theta, param_count, grads, &cur_val);
    rep.initial_val = cur_val;

    const double b1 = 0.9, b2 = 0.999, eps = 1e-8;
    double lr = 0.08;
    double b1_pow = 1.0, b2_pow = 1.0;

    for (int it = 1; it <= max_iters; it++) {
        double err = cur_val - target_val;
        if (fabs(err) <= tol) {
            rep.converged = 1;
            rep.iterations = it - 1;
            break;
        }
        /* Damped Gauss-Newton / Levenberg-Marquardt step mixed with Adam robustness */
        double gnorm2 = 0.0;
        for (int k = 0; k < param_count; k++) gnorm2 += grads[k] * grads[k];
        if (gnorm2 > 1e-18) {
            double cand[64];
            double step_gn = err / (gnorm2 + 1e-4);
            double alpha = 1.0;
            int accepted = 0;
            for (int ls = 0; ls < 8; ls++) {
                for (int k = 0; k < param_count; k++) {
                    cand[k] = theta[k] - alpha * step_gn * grads[k];
                }
                double cval = 0.0, cgrads[64] = {0};
                if (EvalInverseStep(m, eval_name, use_cfg_tape, cand, param_count, cgrads, &cval) &&
                    fabs(cval - target_val) < fabs(err)) {
                    for (int k = 0; k < param_count; k++) {
                        theta[k] = cand[k];
                        grads[k] = cgrads[k];
                    }
                    cur_val = cval;
                    accepted = 1;
                    break;
                }
                alpha *= 0.5;
            }
            if (accepted) {
                rep.iterations = it;
                continue;
            }
        }

        b1_pow *= b1;
        b2_pow *= b2;
        for (int k = 0; k < param_count; k++) {
            double gk = err * grads[k];
            m_adam[k] = b1 * m_adam[k] + (1.0 - b1) * gk;
            v_adam[k] = b2 * v_adam[k] + (1.0 - b2) * gk * gk;
            double mhat = m_adam[k] / (1.0 - b1_pow);
            double vhat = v_adam[k] / (1.0 - b2_pow);
            theta[k] -= lr * mhat / (sqrt(vhat) + eps);
        }
        EvalInverseStep(m, eval_name, use_cfg_tape, theta, param_count, grads, &cur_val);
        rep.iterations = it;
    }

    if (fabs(cur_val - target_val) <= tol) rep.converged = 1;
    rep.final_val = cur_val;
    rep.abs_error = fabs(cur_val - target_val);
    for (int i = 0; i < param_count; i++) out_params[i] = theta[i];
    if (report) *report = rep;
    return rep.converged;
}
