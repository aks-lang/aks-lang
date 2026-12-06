// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_hybrid_inv.h"
#include "mir_egraph.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int valid;
    double a; /* x^2 */
    double b; /* x^1 */
    double c; /* x^0 */
} QuadPoly;

static QuadPoly PolyConst(double v) { QuadPoly p = {1, 0.0, 0.0, v}; return p; }
static QuadPoly PolyVarX(void)      { QuadPoly p = {1, 0.0, 1.0, 0.0}; return p; }

static QuadPoly PolyAdd(QuadPoly x, QuadPoly y) {
    if (!x.valid || !y.valid) { QuadPoly z = {0,0,0,0}; return z; }
    QuadPoly r = {1, x.a + y.a, x.b + y.b, x.c + y.c};
    return r;
}

static QuadPoly PolySub(QuadPoly x, QuadPoly y) {
    if (!x.valid || !y.valid) { QuadPoly z = {0,0,0,0}; return z; }
    QuadPoly r = {1, x.a - y.a, x.b - y.b, x.c - y.c};
    return r;
}

static QuadPoly PolyMul(QuadPoly x, QuadPoly y) {
    QuadPoly z = {0,0,0,0};
    if (!x.valid || !y.valid) return z;
    /* Keep polynomial degree <= 2 */
    int deg_x = (fabs(x.a) > 1e-15) ? 2 : ((fabs(x.b) > 1e-15) ? 1 : 0);
    int deg_y = (fabs(y.a) > 1e-15) ? 2 : ((fabs(y.b) > 1e-15) ? 1 : 0);
    if (deg_x + deg_y > 2) return z;
    QuadPoly r = {1, x.a * y.c + x.b * y.b + x.c * y.a,
                     x.b * y.c + x.c * y.b,
                     x.c * y.c};
    return r;
}

static int TryExtractQuad1Param(const MIRFunc *fn, QuadPoly *out) {
    if (!fn || fn->param_count != 1 || fn->block_count != 1 || fn->next_vreg <= 0) return 0;
    const MIRBlock *bb = &fn->blocks[0];
    int nv = fn->next_vreg;
    QuadPoly *vals = (QuadPoly *)calloc((size_t)nv, sizeof(QuadPoly));
    QuadPoly *slots = (QuadPoly *)calloc((size_t)nv, sizeof(QuadPoly));
    if (!vals || !slots) { free(vals); free(slots); return 0; }

    int p0_slot = (fn->local_count > 0 && fn->locals[0].alloca_val >= 0) ? fn->locals[0].alloca_val : 0;
    if (p0_slot >= 0 && p0_slot < nv) slots[p0_slot] = PolyVarX();
    vals[0] = PolyVarX();

    int found_ret = 0;
    QuadPoly ret_poly = {0,0,0,0};
    for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        int d = in->dst;
        if (in->op == MIR_NOP || in->op == MIR_ALLOCA || in->op == MIR_ASSUME) continue;
        if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
            if (d >= 0 && d < nv) vals[d] = PolyConst((double)in->ival);
        } else if (in->op == MIR_CONST_FLOAT) {
            if (d >= 0 && d < nv) vals[d] = PolyConst(in->fval);
        } else if (in->op == MIR_LOAD) {
            if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) vals[d] = slots[in->lhs];
        } else if (in->op == MIR_STORE) {
            if (in->lhs >= 0 && in->lhs < nv && in->rhs >= 0 && in->rhs < nv) slots[in->lhs] = vals[in->rhs];
        } else if (in->op == MIR_CAST) {
            if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) vals[d] = vals[in->lhs];
        } else if (in->op == MIR_NEG) {
            if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) {
                QuadPoly q = vals[in->lhs];
                q.a = -q.a; q.b = -q.b; q.c = -q.c;
                vals[d] = q;
            }
        } else if (in->op == MIR_ADD && d >= 0 && d < nv) {
            vals[d] = PolyAdd(vals[in->lhs], vals[in->rhs]);
        } else if (in->op == MIR_SUB && d >= 0 && d < nv) {
            vals[d] = PolySub(vals[in->lhs], vals[in->rhs]);
        } else if (in->op == MIR_MUL && d >= 0 && d < nv) {
            vals[d] = PolyMul(vals[in->lhs], vals[in->rhs]);
        } else if (in->op == MIR_DIV && d >= 0 && d < nv) {
            QuadPoly num = vals[in->lhs], den = vals[in->rhs];
            if (num.valid && den.valid && fabs(den.a) < 1e-15 && fabs(den.b) < 1e-15 && fabs(den.c) > 1e-15) {
                QuadPoly q = {1, num.a / den.c, num.b / den.c, num.c / den.c};
                vals[d] = q;
            } else {
                vals[d].valid = 0;
            }
        } else if (in->op == MIR_RET) {
            if (in->lhs >= 0 && in->lhs < nv && vals[in->lhs].valid) {
                ret_poly = vals[in->lhs];
                found_ret = 1;
            }
            break;
        } else {
            free(vals); free(slots);
            return 0;
        }
    }
    free(vals); free(slots);
    if (!found_ret || !ret_poly.valid) return 0;
    *out = ret_poly;
    return 1;
}

int MIRHybridSolveInverse(MIRModule *m, const char *fn_name, double target_val,
                          const double *init_params, int param_count,
                          int max_iters, double tol,
                          double *out_params, MIRHybridInvReport *report_out) {
    MIRHybridInvReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!m || !fn_name || !init_params || !out_params || param_count <= 0) {
        if (report_out) *report_out = rep;
        return 0;
    }

    MIREGraphOptimize(m, NULL);
    MIRFunc *fn = NULL;
    for (int f = 0; f < m->func_count; f++) {
        if (m->funcs[f].name && strcmp(m->funcs[f].name, fn_name) == 0) {
            fn = &m->funcs[f]; break;
        }
    }

    QuadPoly q = {0,0,0,0};
    if (fn && param_count == 1 && TryExtractQuad1Param(fn, &q)) {
        double guess = init_params[0];
        if (fabs(q.a) < 1e-12 && fabs(q.b) > 1e-12) {
            double root = (target_val - q.c) / q.b;
            out_params[0] = root;
            double fv = q.b * root + q.c;
            rep.solved = 1;
            rep.symbolic_closed_form = 1;
            rep.degree = 1;
            rep.iterations = 0;
            rep.final_val = fv;
            rep.abs_error = fabs(fv - target_val);
            if (report_out) *report_out = rep;
            return 1;
        }
        if (fabs(q.a) >= 1e-12) {
            double disc = q.b * q.b - 4.0 * q.a * (q.c - target_val);
            if (disc >= 0.0) {
                double sd = sqrt(disc);
                double r1 = (-q.b + sd) / (2.0 * q.a);
                double r2 = (-q.b - sd) / (2.0 * q.a);
                double root = (fabs(r1 - guess) <= fabs(r2 - guess)) ? r1 : r2;
                out_params[0] = root;
                double fv = q.a * root * root + q.b * root + q.c;
                rep.solved = 1;
                rep.symbolic_closed_form = 1;
                rep.degree = 2;
                rep.iterations = 0;
                rep.final_val = fv;
                rep.abs_error = fabs(fv - target_val);
                if (report_out) *report_out = rep;
                return 1;
            }
        }
    }

    MIRInverseReport nr = {0};
    int ok = MIRSolveInverse(m, fn_name, target_val, init_params, param_count, max_iters, tol, out_params, &nr);
    rep.solved = nr.converged;
    rep.symbolic_closed_form = 0;
    rep.iterations = nr.iterations;
    rep.final_val = nr.final_val;
    rep.abs_error = nr.abs_error;
    if (report_out) *report_out = rep;
    return ok && nr.converged;
}

int MIRReverseBlame(const MIRModule *m, const char *fn_name,
                    const double *args, int argc, double expected_target,
                    const AksEffectCapsule *cap, AksReverseBlameReport *report_out) {
    AksReverseBlameReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!m || !fn_name || !args || argc <= 0) {
        if (report_out) *report_out = rep;
        return 0;
    }

    double actual_val = 0.0;
    double grads[16];
    memset(grads, 0, sizeof(grads));
    int gcap = (argc < 16) ? argc : 16;
    if (!MIREvalFuncWithGradCFG(m, fn_name, args, argc, grads, gcap, &actual_val)) {
        if (report_out) *report_out = rep;
        return 0;
    }

    const MIRFunc *fn = NULL;
    for (int f = 0; f < m->func_count; f++) {
        if (m->funcs[f].name && strcmp(m->funcs[f].name, fn_name) == 0) {
            fn = &m->funcs[f]; break;
        }
    }

    rep.actual_val = actual_val;
    rep.expected_val = expected_target;
    rep.total_error = expected_target - actual_val;

    double mag_sum = 0.0;
    for (int p = 0; p < gcap; p++) {
        AksBlameEntry *e = &rep.entries[rep.entry_count++];
        e->slot_or_event_idx = p;
        e->is_capsule_event = 0;
        const char *pn = (fn && p < fn->local_count && fn->locals[p].name) ? fn->locals[p].name : "param";
        snprintf(e->label, sizeof(e->label), "%s", pn);
        e->value = args[p];
        e->sensitivity = grads[p];
        e->suggested_delta = (fabs(grads[p]) > 1e-12) ? (rep.total_error / grads[p]) : 0.0;
        double scale = fabs(args[p]) > 1.0 ? fabs(args[p]) : 1.0;
        double impact = fabs(grads[p]) * scale;
        e->causal_share = impact;
        mag_sum += impact;
    }

    if (cap && cap->count > 0) {
        for (int k = 0; k < cap->count && rep.entry_count < 16; k++) {
            const AksEffectEvent *ev = &cap->events[k];
            if (ev->val_kind != AKS_CAP_INT && ev->val_kind != AKS_CAP_FLOAT) continue;
            AksBlameEntry *e = &rep.entries[rep.entry_count++];
            e->slot_or_event_idx = k;
            e->is_capsule_event = 1;
            snprintf(e->label, sizeof(e->label), "cap:%.44s#%d", ev->op_name[0] ? ev->op_name : "evt", k);
            e->value = (ev->val_kind == AKS_CAP_FLOAT) ? ev->fval : (double)ev->ival;
            /* Attribute proportional effect weight if param sensitivity exists */
            e->sensitivity = (gcap > 0) ? grads[k % gcap] : 0.0;
            e->suggested_delta = (fabs(e->sensitivity) > 1e-12) ? (rep.total_error / e->sensitivity) : 0.0;
            double impact = fabs(e->sensitivity) * (fabs(e->value) > 1.0 ? fabs(e->value) : 1.0) * 0.25;
            e->causal_share = impact;
            mag_sum += impact;
        }
    }

    if (mag_sum > 1e-15) {
        for (int i = 0; i < rep.entry_count; i++) {
            rep.entries[i].causal_share /= mag_sum;
        }
    }

    /* Sort descending by |sensitivity| * share */
    for (int i = 0; i < rep.entry_count; i++) {
        for (int j = i + 1; j < rep.entry_count; j++) {
            if (rep.entries[j].causal_share > rep.entries[i].causal_share) {
                AksBlameEntry tmp = rep.entries[i];
                rep.entries[i] = rep.entries[j];
                rep.entries[j] = tmp;
            }
        }
    }

    if (report_out) *report_out = rep;
    return 1;
}
