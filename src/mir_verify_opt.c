// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_verify_opt.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define IV_INF_MIN (-(1LL << 58))
#define IV_INF_MAX (1LL << 58)

typedef struct {
    int reachable;
    int has_lo;
    int has_hi;
    int64_t min_v;
    int64_t max_v;
    int non_zero;
    int non_null;
} MIRFact;

static int FactBounded(MIRFact f) {
    return f.has_lo && f.has_hi;
}

static int FactIsConst(MIRFact f) {
    return f.has_lo && f.has_hi && f.min_v == f.max_v;
}

static MIRFact FactUnknown(void) {
    MIRFact f;
    f.reachable = 1;
    f.has_lo = 0;
    f.has_hi = 0;
    f.min_v = IV_INF_MIN;
    f.max_v = IV_INF_MAX;
    f.non_zero = 0;
    f.non_null = 0;
    return f;
}

static MIRFact FactConst(int64_t v) {
    MIRFact f;
    f.reachable = 1;
    if (v <= IV_INF_MIN || v >= IV_INF_MAX) {
        f.has_lo = 0;
        f.has_hi = 0;
        f.min_v = IV_INF_MIN;
        f.max_v = IV_INF_MAX;
    } else {
        f.has_lo = 1;
        f.has_hi = 1;
        f.min_v = v;
        f.max_v = v;
    }
    f.non_zero = (v != 0) ? 1 : 0;
    f.non_null = (v != 0) ? 1 : 0;
    return f;
}

static int IvSafeAddInRange(int64_t a, int64_t b, int64_t *out) {
    if (a <= IV_INF_MIN || a >= IV_INF_MAX || b <= IV_INF_MIN || b >= IV_INF_MAX)
        return 0;
    int64_t s = a + b;
    if (s <= IV_INF_MIN || s >= IV_INF_MAX)
        return 0;
    *out = s;
    return 1;
}

static int IvSafeSubInRange(int64_t a, int64_t b, int64_t *out) {
    if (a <= IV_INF_MIN || a >= IV_INF_MAX || b <= IV_INF_MIN || b >= IV_INF_MAX)
        return 0;
    int64_t d = a - b;
    if (d <= IV_INF_MIN || d >= IV_INF_MAX)
        return 0;
    *out = d;
    return 1;
}

static int64_t ClampIv(int64_t v) {
    if (v < IV_INF_MIN) return IV_INF_MIN;
    if (v > IV_INF_MAX) return IV_INF_MAX;
    return v;
}

static MIRFact FactJoin(MIRFact a, MIRFact b) {
    if (!a.reachable) return b;
    if (!b.reachable) return a;
    MIRFact r;
    r.reachable = 1;
    r.has_lo = (a.has_lo && b.has_lo);
    r.has_hi = (a.has_hi && b.has_hi);
    r.min_v = r.has_lo ? ((a.min_v < b.min_v) ? a.min_v : b.min_v) : IV_INF_MIN;
    r.max_v = r.has_hi ? ((a.max_v > b.max_v) ? a.max_v : b.max_v) : IV_INF_MAX;
    if ((r.has_lo && r.min_v > 0) || (r.has_hi && r.max_v < 0)) r.non_zero = 1;
    else r.non_zero = (a.non_zero && b.non_zero);
    r.non_null = (a.non_null && b.non_null);
    return r;
}

static int FactEqual(MIRFact a, MIRFact b) {
    return a.reachable == b.reachable &&
           a.has_lo == b.has_lo &&
           a.has_hi == b.has_hi &&
           a.min_v == b.min_v &&
           a.max_v == b.max_v &&
           a.non_zero == b.non_zero &&
           a.non_null == b.non_null;
}

static int64_t SafeMulClamped(int64_t x, int64_t y) {
    double dx = (double)x;
    double dy = (double)y;
    double prod = dx * dy;
    if (prod >= (double)IV_INF_MAX) return IV_INF_MAX;
    if (prod <= (double)IV_INF_MIN) return IV_INF_MIN;
    return x * y;
}

static MIRFact EvalArithFact(MIROp op, MIRFact a, MIRFact b) {
    MIRFact r = FactUnknown();
    if (!FactBounded(a) || !FactBounded(b)) return r;
    switch (op) {
    case MIR_ADD: {
        int64_t mn = 0, mx = 0;
        if (IvSafeAddInRange(a.min_v, b.min_v, &mn) &&
            IvSafeAddInRange(a.max_v, b.max_v, &mx)) {
            r.has_lo = 1;
            r.has_hi = 1;
            r.min_v = mn;
            r.max_v = mx;
            if (r.min_v > 0 || r.max_v < 0) r.non_zero = 1;
        }
        return r;
    }
    case MIR_SUB: {
        int64_t mn = 0, mx = 0;
        if (IvSafeSubInRange(a.min_v, b.max_v, &mn) &&
            IvSafeSubInRange(a.max_v, b.min_v, &mx)) {
            r.has_lo = 1;
            r.has_hi = 1;
            r.min_v = mn;
            r.max_v = mx;
            if (r.min_v > 0 || r.max_v < 0) r.non_zero = 1;
        }
        return r;
    }
    case MIR_MUL: {
        int64_t p1 = SafeMulClamped(a.min_v, b.min_v);
        int64_t p2 = SafeMulClamped(a.min_v, b.max_v);
        int64_t p3 = SafeMulClamped(a.max_v, b.min_v);
        int64_t p4 = SafeMulClamped(a.max_v, b.max_v);
        int64_t mn = p1, mx = p1;
        if (p2 < mn) mn = p2;
        if (p2 > mx) mx = p2;
        if (p3 < mn) mn = p3;
        if (p3 > mx) mx = p3;
        if (p4 < mn) mn = p4;
        if (p4 > mx) mx = p4;
        r.has_lo = 1;
        r.has_hi = 1;
        r.min_v = ClampIv(mn);
        r.max_v = ClampIv(mx);
        /* Only guarantee non_zero when interval strictly excludes 0 (64-bit mul can wrap to 0). */
        r.non_zero = (r.min_v > 0 || r.max_v < 0);
        return r;
    }
    case MIR_DIV:
        if (b.min_v == b.max_v && b.min_v != 0 &&
            a.min_v > IV_INF_MIN && a.max_v < IV_INF_MAX) {
            int64_t q1 = a.min_v / b.min_v;
            int64_t q2 = a.max_v / b.min_v;
            r.has_lo = 1;
            r.has_hi = 1;
            r.min_v = (q1 < q2) ? q1 : q2;
            r.max_v = (q1 > q2) ? q1 : q2;
            if (r.min_v > 0 || r.max_v < 0) r.non_zero = 1;
            return r;
        }
        return r;
    case MIR_MOD:
        if (b.min_v > 0 && b.min_v == b.max_v) {
            r.has_lo = 1;
            r.has_hi = 1;
            if (a.min_v >= 0) {
                r.min_v = 0;
                r.max_v = b.max_v - 1;
            } else {
                r.min_v = -(b.max_v - 1);
                r.max_v = b.max_v - 1;
            }
            return r;
        }
        return r;
    case MIR_AND:
        if (a.min_v >= 0 && b.min_v >= 0) {
            r.has_lo = 1;
            r.has_hi = 1;
            r.min_v = 0;
            r.max_v = (a.max_v < b.max_v) ? a.max_v : b.max_v;
            return r;
        }
        return r;
    case MIR_SHL:
        if (b.min_v == b.max_v && b.min_v >= 0 && b.min_v < 30 &&
            a.min_v > -(1LL << 26) && a.max_v < (1LL << 26)) {
            int64_t scale = 1LL << b.min_v;
            r.has_lo = 1;
            r.has_hi = 1;
            r.min_v = ClampIv(a.min_v * scale);
            r.max_v = ClampIv(a.max_v * scale);
            r.non_zero = a.non_zero;
            return r;
        }
        return r;
    case MIR_SHR:
        if (b.min_v == b.max_v && b.min_v >= 0 && b.min_v < 60 && a.min_v >= 0) {
            r.has_lo = 1;
            r.has_hi = 1;
            r.min_v = a.min_v >> b.min_v;
            r.max_v = a.max_v >> b.min_v;
            if (r.min_v > 0) r.non_zero = 1;
            return r;
        }
        return r;
    default:
        return r;
    }
}

/* Returns -1 if unknown, 0 if proven false, 1 if proven true */
static int EvalCmpFact(MIROp op, MIRFact a, MIRFact b) {
    switch (op) {
    case MIR_LT:
        if (a.has_hi && b.has_lo && a.max_v < b.min_v) return 1;
        if (a.has_lo && b.has_hi && a.min_v >= b.max_v) return 0;
        return -1;
    case MIR_LTE:
        if (a.has_hi && b.has_lo && a.max_v <= b.min_v) return 1;
        if (a.has_lo && b.has_hi && a.min_v > b.max_v) return 0;
        return -1;
    case MIR_GT:
        if (a.has_lo && b.has_hi && a.min_v > b.max_v) return 1;
        if (a.has_hi && b.has_lo && a.max_v <= b.min_v) return 0;
        return -1;
    case MIR_GTE:
        if (a.has_lo && b.has_hi && a.min_v >= b.max_v) return 1;
        if (a.has_hi && b.has_lo && a.max_v < b.min_v) return 0;
        return -1;
    case MIR_EQ:
        if (FactIsConst(a) && FactIsConst(b)) {
            return (a.min_v == b.min_v) ? 1 : 0;
        }
        if ((a.has_hi && b.has_lo && a.max_v < b.min_v) ||
            (b.has_hi && a.has_lo && b.max_v < a.min_v)) return 0;
        if (FactIsConst(b) && b.min_v == 0 && (a.non_zero || a.non_null)) return 0;
        if (FactIsConst(a) && a.min_v == 0 && (b.non_zero || b.non_null)) return 0;
        return -1;
    case MIR_NEQ:
        if (FactIsConst(a) && FactIsConst(b)) {
            return (a.min_v != b.min_v) ? 1 : 0;
        }
        if ((a.has_hi && b.has_lo && a.max_v < b.min_v) ||
            (b.has_hi && a.has_lo && b.max_v < a.min_v)) return 1;
        if (FactIsConst(b) && b.min_v == 0 && (a.non_zero || a.non_null)) return 1;
        if (FactIsConst(a) && a.min_v == 0 && (b.non_zero || b.non_null)) return 1;
        return -1;
    default:
        return -1;
    }
}

#define MAX_SYM_RELS 64

typedef struct {
    int lhs_sym;
    MIROp op;
    int64_t off; /* meaning: lhs_sym + off <op> rhs_sym */
    int rhs_sym;
} SymRel;

typedef struct {
    SymRel rels[MAX_SYM_RELS];
    int count;
} SymFactSet;

static int SymCanonId(const int *vreg_slot, const uint8_t *vreg_valid, int nv, int v) {
    if (v >= 0 && v < nv && vreg_slot && vreg_slot[v] >= 0 &&
        (!vreg_valid || vreg_valid[v])) {
        return 100000 + vreg_slot[v];
    }
    return v;
}

static void SymDecomposeAffine(const MIRInst *const *defs, const int *vreg_slot,
                               const uint8_t *vreg_valid, const MIRFact *facts, int nv,
                               int v, int *out_sym, int64_t *out_off) {
    int cur = v;
    int64_t acc_off = 0;
    for (int hop = 0; hop < 4 && cur >= 0 && cur < nv; hop++) {
        const MIRInst *d = defs ? defs[cur] : NULL;
        if (!d) break;
        if (d->op == MIR_CAST && d->lhs >= 0 && d->lhs < nv) {
            cur = d->lhs;
            continue;
        }
        if (d->op == MIR_ADD && d->lhs >= 0 && d->lhs < nv && d->rhs >= 0 && d->rhs < nv) {
            if (facts && FactIsConst(facts[d->rhs])) {
                acc_off += facts[d->rhs].min_v;
                cur = d->lhs;
                continue;
            }
            if (defs[d->rhs] && defs[d->rhs]->op == MIR_CONST_INT) {
                acc_off += defs[d->rhs]->ival;
                cur = d->lhs;
                continue;
            }
            if (facts && FactIsConst(facts[d->lhs])) {
                acc_off += facts[d->lhs].min_v;
                cur = d->rhs;
                continue;
            }
            if (defs[d->lhs] && defs[d->lhs]->op == MIR_CONST_INT) {
                acc_off += defs[d->lhs]->ival;
                cur = d->rhs;
                continue;
            }
        }
        if (d->op == MIR_SUB && d->lhs >= 0 && d->lhs < nv && d->rhs >= 0 && d->rhs < nv) {
            if (facts && FactIsConst(facts[d->rhs])) {
                acc_off -= facts[d->rhs].min_v;
                cur = d->lhs;
                continue;
            }
            if (defs[d->rhs] && defs[d->rhs]->op == MIR_CONST_INT) {
                acc_off -= defs[d->rhs]->ival;
                cur = d->lhs;
                continue;
            }
        }
        break;
    }
    *out_sym = SymCanonId(vreg_slot, vreg_valid, nv, cur);
    *out_off = acc_off;
}

static void SymAddRel(SymFactSet *sfs, int ls, MIROp op, int64_t off, int rs) {
    if (!sfs || ls < 0 || rs < 0) return;
    for (int i = 0; i < sfs->count; i++) {
        if (sfs->rels[i].lhs_sym == ls && sfs->rels[i].rhs_sym == rs &&
            sfs->rels[i].op == op && sfs->rels[i].off == off) {
            return;
        }
    }
    if (sfs->count < MAX_SYM_RELS) {
        sfs->rels[sfs->count].lhs_sym = ls;
        sfs->rels[sfs->count].op = op;
        sfs->rels[sfs->count].off = off;
        sfs->rels[sfs->count].rhs_sym = rs;
        sfs->count++;
    }
}

static void SymInvalidateSlot(SymFactSet *sfs, int slot) {
    if (!sfs || slot < 0) return;
    int canon = 100000 + slot;
    int w = 0;
    for (int i = 0; i < sfs->count; i++) {
        if (sfs->rels[i].lhs_sym != canon && sfs->rels[i].rhs_sym != canon) {
            sfs->rels[w++] = sfs->rels[i];
        }
    }
    sfs->count = w;
}

static int SymJoinSet(SymFactSet *dst, const SymFactSet *edge) {
    int old_cnt = dst->count;
    int w = 0;
    for (int i = 0; i < dst->count; i++) {
        int keep = 0;
        for (int j = 0; j < edge->count; j++) {
            if (dst->rels[i].lhs_sym == edge->rels[j].lhs_sym &&
                dst->rels[i].rhs_sym == edge->rels[j].rhs_sym &&
                dst->rels[i].op == edge->rels[j].op &&
                dst->rels[i].off == edge->rels[j].off) {
                keep = 1;
                break;
            }
        }
        if (keep) dst->rels[w++] = dst->rels[i];
    }
    dst->count = w;
    return (w != old_cnt);
}

static MIROp FlipRelOp(MIROp op) {
    switch (op) {
    case MIR_LT:  return MIR_GT;
    case MIR_LTE: return MIR_GTE;
    case MIR_GT:  return MIR_LT;
    case MIR_GTE: return MIR_LTE;
    case MIR_EQ:  return MIR_EQ;
    case MIR_NEQ: return MIR_NEQ;
    default:      return MIR_NOP;
    }
}

/* Check sl + qd <query_op> sr knowing sl + kd <know_op> sr */
static int EvalKnownAffineRel(MIROp know_op, int64_t kd, MIROp query_op, int64_t qd) {
    if (know_op == MIR_LT) {
        if (query_op == MIR_LT && qd <= kd) return 1;
        if (query_op == MIR_LTE && qd <= kd + 1) return 1;
        if (query_op == MIR_NEQ && qd <= kd) return 1;
        if (query_op == MIR_GTE && qd <= kd) return 0;
        if (query_op == MIR_GT && qd <= kd + 1) return 0;
        if (query_op == MIR_EQ && qd <= kd) return 0;
    } else if (know_op == MIR_LTE) {
        if (query_op == MIR_LTE && qd <= kd) return 1;
        if (query_op == MIR_LT && qd <= kd - 1) return 1;
        if (query_op == MIR_GT && qd <= kd) return 0;
        if (query_op == MIR_GTE && qd <= kd - 1) return 0;
    } else if (know_op == MIR_GT) {
        if (query_op == MIR_GT && qd >= kd) return 1;
        if (query_op == MIR_GTE && qd >= kd - 1) return 1;
        if (query_op == MIR_NEQ && qd >= kd) return 1;
        if (query_op == MIR_LTE && qd >= kd) return 0;
        if (query_op == MIR_LT && qd >= kd - 1) return 0;
        if (query_op == MIR_EQ && qd >= kd) return 0;
    } else if (know_op == MIR_GTE) {
        if (query_op == MIR_GTE && qd >= kd) return 1;
        if (query_op == MIR_GT && qd >= kd + 1) return 1;
        if (query_op == MIR_LT && qd >= kd) return 0;
        if (query_op == MIR_LTE && qd >= kd + 1) return 0;
    } else if (know_op == MIR_EQ) {
        int64_t d = qd - kd;
        if (query_op == MIR_EQ)  return d == 0;
        if (query_op == MIR_NEQ) return d != 0;
        if (query_op == MIR_LT)  return d < 0;
        if (query_op == MIR_LTE) return d <= 0;
        if (query_op == MIR_GT)  return d > 0;
        if (query_op == MIR_GTE) return d >= 0;
    } else if (know_op == MIR_NEQ && qd == kd) {
        if (query_op == MIR_NEQ) return 1;
        if (query_op == MIR_EQ)  return 0;
    }
    return -1;
}

static int SymUpperBound(MIROp op, int64_t off, int strict_req, int64_t *max_diff) {
    /* Convert (a + off <op> b) into a - b <= *max_diff, optionally returning strictness */
    if (op == MIR_LT)  { *max_diff = -off - 1; return 1; }
    if (op == MIR_LTE) { *max_diff = -off; return 0; }
    if (op == MIR_EQ)  { *max_diff = -off; return 0; }
    (void)strict_req;
    return -1;
}

static int EvalSymRel(const SymFactSet *sfs, const MIRInst *const *defs,
                      const int *vreg_slot, const uint8_t *vreg_valid, const MIRFact *facts,
                      int nv, MIROp query_op, int l, int r) {
    int sl = -1, sr = -1;
    int64_t ol = 0, or_v = 0;
    SymDecomposeAffine(defs, vreg_slot, vreg_valid, facts, nv, l, &sl, &ol);
    SymDecomposeAffine(defs, vreg_slot, vreg_valid, facts, nv, r, &sr, &or_v);
    if (sl < 0 || sr < 0) return -1;
    int64_t qd = ol - or_v;
    if (sl == sr) {
        if (query_op == MIR_EQ)  return qd == 0;
        if (query_op == MIR_NEQ) return qd != 0;
        if (query_op == MIR_LT)  return qd < 0;
        if (query_op == MIR_LTE) return qd <= 0;
        if (query_op == MIR_GT)  return qd > 0;
        if (query_op == MIR_GTE) return qd >= 0;
    }
    if (!sfs) return -1;
    for (int i = 0; i < sfs->count; i++) {
        MIROp know = MIR_NOP;
        int64_t kd = 0;
        if (sfs->rels[i].lhs_sym == sl && sfs->rels[i].rhs_sym == sr) {
            know = sfs->rels[i].op;
            kd = sfs->rels[i].off;
        } else if (sfs->rels[i].lhs_sym == sr && sfs->rels[i].rhs_sym == sl) {
            know = FlipRelOp(sfs->rels[i].op);
            kd = -sfs->rels[i].off;
        }
        if (know != MIR_NOP) {
            int res = EvalKnownAffineRel(know, kd, query_op, qd);
            if (res >= 0) return res;
        }
    }
    /* 1-hop transitive difference-bound closure: sl - mid <= ub1 && mid - sr <= ub2 */
    for (int i = 0; i < sfs->count; i++) {
        MIROp op1 = MIR_NOP;
        int64_t off1 = 0;
        int mid = -1;
        if (sfs->rels[i].lhs_sym == sl) {
            op1 = sfs->rels[i].op; off1 = sfs->rels[i].off; mid = sfs->rels[i].rhs_sym;
        } else if (sfs->rels[i].rhs_sym == sl) {
            op1 = FlipRelOp(sfs->rels[i].op); off1 = -sfs->rels[i].off; mid = sfs->rels[i].lhs_sym;
        }
        int64_t ub1 = 0;
        if (mid < 0 || SymUpperBound(op1, off1, 0, &ub1) < 0) continue;
        for (int j = 0; j < sfs->count; j++) {
            MIROp op2 = MIR_NOP;
            int64_t off2 = 0;
            int ok_hit = 0;
            if (sfs->rels[j].lhs_sym == mid && sfs->rels[j].rhs_sym == sr) {
                op2 = sfs->rels[j].op; off2 = sfs->rels[j].off; ok_hit = 1;
            } else if (sfs->rels[j].rhs_sym == mid && sfs->rels[j].lhs_sym == sr) {
                op2 = FlipRelOp(sfs->rels[j].op); off2 = -sfs->rels[j].off; ok_hit = 1;
            }
            int64_t ub2 = 0;
            if (!ok_hit || SymUpperBound(op2, off2, 0, &ub2) < 0) continue;
            /* sl - sr <= ub1 + ub2 => sl + (-(ub1 + ub2)) <= sr */
            int res = EvalKnownAffineRel(MIR_LTE, -(ub1 + ub2), query_op, qd);
            if (res >= 0) return res;
        }
    }
    return -1;
}

static void RefineFactsByCond(const MIRInst *def_inst, int nv, const MIRInst *const *defs,
                              int truth, MIRFact *facts,
                              const int *vreg_slot, MIRFact *slot_facts, int nslots,
                              SymFactSet *sfs) {
    if (!def_inst) return;
    if (def_inst->dst >= 0 && def_inst->dst < nv) {
        MIRFact cf = FactConst(truth ? 1 : 0);
        facts[def_inst->dst] = cf;
    }
    MIROp op = def_inst->op;
    if (op == MIR_NOT && def_inst->lhs >= 0 && def_inst->lhs < nv) {
        RefineFactsByCond(defs[def_inst->lhs], nv, defs, !truth, facts, vreg_slot, slot_facts, nslots, sfs);
        return;
    }
    if (op == MIR_LOG_AND && truth) {
        if (def_inst->lhs >= 0 && def_inst->lhs < nv) {
            RefineFactsByCond(defs[def_inst->lhs], nv, defs, 1, facts, vreg_slot, slot_facts, nslots, sfs);
        }
        if (def_inst->rhs >= 0 && def_inst->rhs < nv) {
            RefineFactsByCond(defs[def_inst->rhs], nv, defs, 1, facts, vreg_slot, slot_facts, nslots, sfs);
        }
        return;
    }
    if (op == MIR_LOG_OR && !truth) {
        if (def_inst->lhs >= 0 && def_inst->lhs < nv) {
            RefineFactsByCond(defs[def_inst->lhs], nv, defs, 0, facts, vreg_slot, slot_facts, nslots, sfs);
        }
        if (def_inst->rhs >= 0 && def_inst->rhs < nv) {
            RefineFactsByCond(defs[def_inst->rhs], nv, defs, 0, facts, vreg_slot, slot_facts, nslots, sfs);
        }
        return;
    }
    if (def_inst->lhs < 0 || def_inst->lhs >= nv ||
        def_inst->rhs < 0 || def_inst->rhs >= nv) {
        return;
    }

    if (!truth) {
        switch (op) {
        case MIR_LT:  op = MIR_GTE; break;
        case MIR_LTE: op = MIR_GT;  break;
        case MIR_GT:  op = MIR_LTE; break;
        case MIR_GTE: op = MIR_LT;  break;
        case MIR_EQ:  op = MIR_NEQ; break;
        case MIR_NEQ: op = MIR_EQ;  break;
        default: return;
        }
    }

    if (def_inst->ty.kind == MIR_TY_F64 || def_inst->ty.kind == MIR_TY_I32)
        return;
    int l = def_inst->lhs;
    int r = def_inst->rhs;
    MIRFact lf = facts[l];
    MIRFact rf = facts[r];

    switch (op) {
    case MIR_LT:
        if (rf.has_hi && rf.max_v > IV_INF_MIN && rf.max_v <= IV_INF_MAX &&
            (!lf.has_hi || rf.max_v - 1 < lf.max_v)) {
            lf.max_v = rf.max_v - 1;
            lf.has_hi = 1;
        }
        if (lf.has_lo && lf.min_v >= IV_INF_MIN && lf.min_v < IV_INF_MAX &&
            (!rf.has_lo || lf.min_v + 1 > rf.min_v)) {
            rf.min_v = lf.min_v + 1;
            rf.has_lo = 1;
        }
        break;
    case MIR_LTE:
        if (rf.has_hi && (!lf.has_hi || rf.max_v < lf.max_v)) {
            lf.max_v = rf.max_v;
            lf.has_hi = 1;
        }
        if (lf.has_lo && (!rf.has_lo || lf.min_v > rf.min_v)) {
            rf.min_v = lf.min_v;
            rf.has_lo = 1;
        }
        break;
    case MIR_GT:
        if (rf.has_lo && rf.min_v >= IV_INF_MIN && rf.min_v < IV_INF_MAX &&
            (!lf.has_lo || rf.min_v + 1 > lf.min_v)) {
            lf.min_v = rf.min_v + 1;
            lf.has_lo = 1;
        }
        if (lf.has_hi && lf.max_v > IV_INF_MIN && lf.max_v <= IV_INF_MAX &&
            (!rf.has_hi || lf.max_v - 1 < rf.max_v)) {
            rf.max_v = lf.max_v - 1;
            rf.has_hi = 1;
        }
        break;
    case MIR_GTE:
        if (rf.has_lo && (!lf.has_lo || rf.min_v > lf.min_v)) {
            lf.min_v = rf.min_v;
            lf.has_lo = 1;
        }
        if (lf.has_hi && (!rf.has_hi || lf.max_v < rf.max_v)) {
            rf.max_v = lf.max_v;
            rf.has_hi = 1;
        }
        break;
    case MIR_EQ:
        if (rf.has_lo && (!lf.has_lo || rf.min_v > lf.min_v)) { lf.min_v = rf.min_v; lf.has_lo = 1; }
        if (rf.has_hi && (!lf.has_hi || rf.max_v < lf.max_v)) { lf.max_v = rf.max_v; lf.has_hi = 1; }
        if (lf.has_lo && (!rf.has_lo || lf.min_v > rf.min_v)) { rf.min_v = lf.min_v; rf.has_lo = 1; }
        if (lf.has_hi && (!rf.has_hi || lf.max_v < rf.max_v)) { rf.max_v = lf.max_v; rf.has_hi = 1; }
        lf.non_zero = (lf.non_zero || rf.non_zero || (lf.has_lo && lf.min_v > 0) || (lf.has_hi && lf.max_v < 0));
        rf.non_zero = (rf.non_zero || lf.non_zero || (rf.has_lo && rf.min_v > 0) || (rf.has_hi && rf.max_v < 0));
        lf.non_null = (lf.non_null || rf.non_null);
        rf.non_null = (rf.non_null || lf.non_null);
        break;
    case MIR_NEQ:
        if (FactIsConst(rf) && rf.min_v == 0) {
            lf.non_zero = 1;
            lf.non_null = 1;
        }
        if (FactIsConst(lf) && lf.min_v == 0) {
            rf.non_zero = 1;
            rf.non_null = 1;
        }
        break;
    default:
        break;
    }
    if ((lf.has_lo && lf.min_v > 0) || (lf.has_hi && lf.max_v < 0)) lf.non_zero = 1;
    if ((rf.has_lo && rf.min_v > 0) || (rf.has_hi && rf.max_v < 0)) rf.non_zero = 1;
    facts[l] = lf;
    facts[r] = rf;
    /* Caller passes active vreg_slot (or NULL when invalidated); refine slots if matching */
    if (vreg_slot && slot_facts) {
        if (vreg_slot[l] >= 0 && vreg_slot[l] < nslots) slot_facts[vreg_slot[l]] = lf;
        if (vreg_slot[r] >= 0 && vreg_slot[r] < nslots) slot_facts[vreg_slot[r]] = rf;
    }
    if (sfs) {
        int sl = -1, sr = -1;
        int64_t ol = 0, or_v = 0;
        SymDecomposeAffine(defs, vreg_slot, NULL, facts, nv, l, &sl, &ol);
        SymDecomposeAffine(defs, vreg_slot, NULL, facts, nv, r, &sr, &or_v);
        SymAddRel(sfs, sl, op, ol - or_v, sr);
    }
}

static void RemovePredEdge(MIRBlock *bb, int from_bb) {
    if (!bb || bb->pred_count <= 0) return;
    int w = 0;
    for (int p = 0; p < bb->pred_count; p++) {
        if (bb->preds[p] != from_bb) bb->preds[w++] = bb->preds[p];
    }
    bb->pred_count = w;
}

static void ReplaceSuccEdge(MIRBlock *bb, int keep_bb) {
    if (!bb) return;
    if (bb->succs && bb->succ_count > 0) {
        bb->succs[0] = keep_bb;
        bb->succ_count = 1;
    }
}

static void MergeSuccFacts(int dst_bb, int *bb_reach,
                           MIRFact *in_facts, MIRFact *in_slots, SymFactSet *in_syms,
                           const MIRFact *edge, const MIRFact *edge_slots, const SymFactSet *edge_sym,
                           int nv, int nslots, int *changed) {
    int first = !bb_reach[dst_bb];
    bb_reach[dst_bb] = 1;
    for (int v = 0; v < nv; v++) {
        MIRFact nf = first ? edge[v] : FactJoin(in_facts[dst_bb * nv + v], edge[v]);
        if (!FactEqual(in_facts[dst_bb * nv + v], nf)) {
            in_facts[dst_bb * nv + v] = nf;
            *changed = 1;
        }
    }
    for (int s = 0; s < nslots; s++) {
        MIRFact nf = first ? edge_slots[s] : FactJoin(in_slots[dst_bb * nslots + s], edge_slots[s]);
        if (!FactEqual(in_slots[dst_bb * nslots + s], nf)) {
            in_slots[dst_bb * nslots + s] = nf;
            *changed = 1;
        }
    }
    if (first) {
        in_syms[dst_bb] = *edge_sym;
        if (edge_sym->count > 0) *changed = 1;
    } else if (SymJoinSet(&in_syms[dst_bb], edge_sym)) {
        *changed = 1;
    }
}

static int OptimizeFuncProofs(MIRFunc *fn, MIRProofStats *stats) {
    if (!fn || fn->block_count <= 0 || fn->next_vreg <= 0 || fn->next_vreg > 16384)
        return 0;

    int nb = fn->block_count;
    int nv = fn->next_vreg;
    int nslots = nv;
    const MIRInst **defs = (const MIRInst **)calloc((size_t)nv, sizeof(MIRInst *));
    MIRFact *in_facts = (MIRFact *)calloc((size_t)(nb * nv), sizeof(MIRFact));
    MIRFact *in_slots = (MIRFact *)calloc((size_t)(nb * nslots), sizeof(MIRFact));
    SymFactSet *in_syms = (SymFactSet *)calloc((size_t)nb, sizeof(SymFactSet));
    MIRFact *work = (MIRFact *)calloc((size_t)nv, sizeof(MIRFact));
    MIRFact *work_slots = (MIRFact *)calloc((size_t)nslots, sizeof(MIRFact));
    MIRFact *edge = (MIRFact *)calloc((size_t)nv, sizeof(MIRFact));
    MIRFact *edge_slots = (MIRFact *)calloc((size_t)nslots, sizeof(MIRFact));
    int *vreg_slot = (int *)malloc((size_t)nv * sizeof(int));
    int *eff_vreg_slot = (int *)malloc((size_t)nv * sizeof(int));
    uint8_t *slot_addr = (uint8_t *)calloc((size_t)nslots, sizeof(uint8_t));
    uint8_t *in_valid = (uint8_t *)calloc((size_t)(nb * nv), sizeof(uint8_t));
    uint8_t *work_valid = (uint8_t *)calloc((size_t)nv, sizeof(uint8_t));
    uint8_t *edge_valid = (uint8_t *)calloc((size_t)nv, sizeof(uint8_t));
    int *bb_reach = (int *)calloc((size_t)nb, sizeof(int));
    if (!defs || !in_facts || !in_slots || !in_syms || !work || !work_slots ||
        !edge || !edge_slots || !vreg_slot || !eff_vreg_slot || !slot_addr ||
        !in_valid || !work_valid || !edge_valid || !bb_reach) {
        free(defs); free(in_facts); free(in_slots); free(in_syms); free(work);
        free(work_slots); free(edge); free(edge_slots); free(vreg_slot);
        free(eff_vreg_slot); free(slot_addr); free(in_valid); free(work_valid);
        free(edge_valid); free(bb_reach);
        return 0;
    }
    for (int v = 0; v < nv; v++) vreg_slot[v] = -1;

    for (int b = 0; b < nb; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_ADDR_OF && in->lhs >= 0 && in->lhs < nslots) {
                slot_addr[in->lhs] = 1;
            }
            if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
                defs[in->dst] = in;
                if (in->op == MIR_LOAD && in->lhs >= 0 && in->lhs < nslots) {
                    vreg_slot[in->dst] = in->lhs;
                }
            }
        }
    }

    bb_reach[0] = 1;
    for (int v = 0; v < nv; v++) in_facts[v] = FactUnknown();
    for (int s = 0; s < nslots; s++) in_slots[s] = FactUnknown();

    int changed = 1;
    for (int iter = 0; iter < 64 && changed; iter++) {
        changed = 0;
        /* Widen unstable loop ranges to unknown so loop-heavy functions converge cleanly. */
        if (iter == 12) {
            for (int i = 0; i < nb * nv; i++) {
                if (!FactIsConst(in_facts[i])) {
                    in_facts[i].has_lo = 0;
                    in_facts[i].has_hi = 0;
                }
            }
            for (int i = 0; i < nb * nslots; i++) {
                if (!FactIsConst(in_slots[i])) {
                    in_slots[i].has_lo = 0;
                    in_slots[i].has_hi = 0;
                }
            }
        }
        for (int b = 0; b < nb; b++) {
            if (!bb_reach[b]) continue;
            MIRBlock *bb = &fn->blocks[b];
            int first_in_join = 0;
            (void)first_in_join;
            memcpy(work, &in_facts[b * nv], (size_t)nv * sizeof(MIRFact));
            memcpy(work_slots, &in_slots[b * nslots], (size_t)nslots * sizeof(MIRFact));
            memcpy(work_valid, &in_valid[b * nv], (size_t)nv * sizeof(uint8_t));
            SymFactSet work_sym = in_syms[b];

            for (int i = 0; i < bb->inst_count; i++) {
                MIRInst *in = &bb->insts[i];
                if (in->op == MIR_NOP) continue;

                switch (in->op) {
                case MIR_CONST_INT:
                    if (in->dst >= 0 && in->dst < nv) work[in->dst] = FactConst(in->ival);
                    break;
                case MIR_CONST_BOOL:
                    if (in->dst >= 0 && in->dst < nv) work[in->dst] = FactConst(in->ival ? 1 : 0);
                    break;
                case MIR_CONST_NULL:
                    if (in->dst >= 0 && in->dst < nv) {
                        work[in->dst] = FactConst(0);
                        work[in->dst].non_null = 0;
                    }
                    break;
                case MIR_LOAD:
                    if (in->dst >= 0 && in->dst < nv) {
                        work[in->dst] = (in->lhs >= 0 && in->lhs < nslots)
                                            ? work_slots[in->lhs]
                                            : FactUnknown();
                        work_valid[in->dst] =
                            (in->lhs >= 0 && in->lhs < nslots) ? 1 : 0;
                    }
                    break;
                case MIR_STORE:
                    if (in->lhs >= 0 && in->lhs < nslots && in->rhs >= 0 && in->rhs < nv) {
                        work_slots[in->lhs] = work[in->rhs];
                        SymInvalidateSlot(&work_sym, in->lhs);
                        for (int vv = 0; vv < nv; vv++) {
                            if (vreg_slot[vv] == in->lhs) work_valid[vv] = 0;
                        }
                    }
                    break;
                case MIR_ALLOCA:
                case MIR_STRUCT_INIT:
                case MIR_ARRAY_INIT:
                case MIR_CLOSURE:
                case MIR_ADDR_OF:
                case MIR_CONST_STR:
                    if (in->dst >= 0 && in->dst < nv) {
                        work[in->dst] = FactUnknown();
                        work[in->dst].non_null = 1;
                        work[in->dst].non_zero = 1;
                    }
                    break;
                case MIR_CAST:
                    if (in->dst >= 0 && in->dst < nv && in->lhs >= 0 && in->lhs < nv) {
                        work[in->dst] = work[in->lhs];
                    }
                    break;
                case MIR_NEG:
                    if (in->dst >= 0 && in->dst < nv && in->lhs >= 0 && in->lhs < nv) {
                        MIRFact a = work[in->lhs];
                        MIRFact r = FactUnknown();
                        if (FactBounded(a) &&
                            a.min_v > IV_INF_MIN && a.max_v < IV_INF_MAX) {
                            r.has_lo = 1;
                            r.has_hi = 1;
                            r.min_v = -a.max_v;
                            r.max_v = -a.min_v;
                            r.non_zero = a.non_zero;
                        }
                        work[in->dst] = r;
                    }
                    break;
                case MIR_NOT:
                    if (in->dst >= 0 && in->dst < nv && in->lhs >= 0 && in->lhs < nv) {
                        MIRFact a = work[in->lhs];
                        if (FactIsConst(a)) {
                            work[in->dst] = FactConst(a.min_v == 0 ? 1 : 0);
                        } else {
                            work[in->dst] = FactUnknown();
                            work[in->dst].has_lo = 1;
                            work[in->dst].has_hi = 1;
                            work[in->dst].min_v = 0;
                            work[in->dst].max_v = 1;
                        }
                    }
                    break;
                case MIR_ADD:
                case MIR_SUB:
                case MIR_MUL:
                case MIR_DIV:
                case MIR_MOD:
                case MIR_AND:
                case MIR_SHL:
                case MIR_SHR:
                    if (in->dst >= 0 && in->dst < nv &&
                        in->lhs >= 0 && in->lhs < nv &&
                        in->rhs >= 0 && in->rhs < nv) {
                        work[in->dst] = EvalArithFact(in->op, work[in->lhs], work[in->rhs]);
                    }
                    break;
                case MIR_LT:
                case MIR_LTE:
                case MIR_GT:
                case MIR_GTE:
                case MIR_EQ:
                case MIR_NEQ:
                    if (in->dst >= 0 && in->dst < nv &&
                        in->lhs >= 0 && in->lhs < nv &&
                        in->rhs >= 0 && in->rhs < nv) {
                        int tv = EvalCmpFact(in->op, work[in->lhs], work[in->rhs]);
                        if (tv < 0) tv = EvalSymRel(&work_sym, defs, vreg_slot, work_valid, work, nv, in->op, in->lhs, in->rhs);
                        if (tv >= 0) {
                            work[in->dst] = FactConst(tv);
                        } else {
                            work[in->dst] = FactUnknown();
                            work[in->dst].min_v = 0;
                            work[in->dst].max_v = 1;
                        }
                    }
                    break;
                case MIR_PHI:
                    if (in->dst >= 0 && in->dst < nv && in->argc > 0) {
                        MIRFact j = FactUnknown();
                        j.reachable = 0;
                        for (int p = 0; p < in->argc; p++) {
                            int pred_bb = (p < bb->pred_count) ? bb->preds[p] : -1;
                            if (pred_bb >= 0 && !bb_reach[pred_bb]) continue;
                            int av = in->args[p];
                            if (av >= 0 && av < nv) j = FactJoin(j, work[av]);
                        }
                        if (!j.reachable) j = FactUnknown();
                        work[in->dst] = j;
                    }
                    break;
                case MIR_ASSUME:
                    if (in->cond >= 0 && in->cond < nv) {
                        for (int vv = 0; vv < nv; vv++)
                            eff_vreg_slot[vv] = work_valid[vv] ? vreg_slot[vv] : -1;
                        RefineFactsByCond(defs[in->cond], nv, defs, 1, work, eff_vreg_slot, work_slots, nslots, &work_sym);
                    }
                    if (in->lhs >= 0 && in->lhs < nv && in->sval) {
                        if (strcmp(in->sval, "nonnull") == 0) {
                            work[in->lhs].non_null = 1;
                            work[in->lhs].non_zero = 1;
                        }
                    }
                    break;
                case MIR_PTR_STORE:
                case MIR_CALL:
                case MIR_CALL_INDIRECT:
                case MIR_RESUME:
                    for (int ss = 0; ss < nslots; ss++) {
                        if (slot_addr[ss]) {
                            work_slots[ss] = FactUnknown();
                            SymInvalidateSlot(&work_sym, ss);
                            for (int vv = 0; vv < nv; vv++) {
                                if (vreg_slot[vv] == ss) work_valid[vv] = 0;
                            }
                        }
                    }
                    if (in->dst >= 0 && in->dst < nv) {
                        work[in->dst] = FactUnknown();
                    }
                    break;
                default:
                    if (in->dst >= 0 && in->dst < nv) {
                        work[in->dst] = FactUnknown();
                    }
                    break;
                }
            }

            if (bb->inst_count > 0) {
                MIRInst *term = &bb->insts[bb->inst_count - 1];
                if (term->op == MIR_BR && term->target_bb >= 0 && term->target_bb < nb) {
                    int had_reach = bb_reach[term->target_bb];
                    MergeSuccFacts(term->target_bb, bb_reach, in_facts, in_slots, in_syms,
                                   work, work_slots, &work_sym, nv, nslots, &changed);
                    for (int vv = 0; vv < nv; vv++) {
                        uint8_t nv_b = had_reach ? (in_valid[term->target_bb * nv + vv] & work_valid[vv]) : work_valid[vv];
                        if (in_valid[term->target_bb * nv + vv] != nv_b) {
                            in_valid[term->target_bb * nv + vv] = nv_b;
                            changed = 1;
                        }
                    }
                } else if (term->op == MIR_CONDBR && term->cond >= 0 && term->cond < nv) {
                    MIRFact cf = work[term->cond];
                    int go_true = !(FactIsConst(cf) && cf.min_v == 0);
                    int go_false = !(cf.has_lo && cf.non_zero && cf.min_v > 0);
                    if (FactIsConst(cf)) {
                        go_true = (cf.min_v != 0);
                        go_false = (cf.min_v == 0);
                    }
                    if (go_true && term->target_bb >= 0 && term->target_bb < nb) {
                        int had_reach = bb_reach[term->target_bb];
                        memcpy(edge, work, (size_t)nv * sizeof(MIRFact));
                        memcpy(edge_slots, work_slots, (size_t)nslots * sizeof(MIRFact));
                        memcpy(edge_valid, work_valid, (size_t)nv * sizeof(uint8_t));
                        SymFactSet edge_sym = work_sym;
                        for (int vv = 0; vv < nv; vv++)
                            eff_vreg_slot[vv] = edge_valid[vv] ? vreg_slot[vv] : -1;
                        RefineFactsByCond(defs[term->cond], nv, defs, 1, edge, eff_vreg_slot, edge_slots, nslots, &edge_sym);
                        MergeSuccFacts(term->target_bb, bb_reach, in_facts, in_slots, in_syms,
                                       edge, edge_slots, &edge_sym, nv, nslots, &changed);
                        for (int vv = 0; vv < nv; vv++) {
                            uint8_t nv_b = had_reach ? (in_valid[term->target_bb * nv + vv] & edge_valid[vv]) : edge_valid[vv];
                            if (in_valid[term->target_bb * nv + vv] != nv_b) {
                                in_valid[term->target_bb * nv + vv] = nv_b;
                                changed = 1;
                            }
                        }
                    }
                    if (go_false && term->else_bb >= 0 && term->else_bb < nb) {
                        int had_reach = bb_reach[term->else_bb];
                        memcpy(edge, work, (size_t)nv * sizeof(MIRFact));
                        memcpy(edge_slots, work_slots, (size_t)nslots * sizeof(MIRFact));
                        memcpy(edge_valid, work_valid, (size_t)nv * sizeof(uint8_t));
                        SymFactSet edge_sym = work_sym;
                        for (int vv = 0; vv < nv; vv++)
                            eff_vreg_slot[vv] = edge_valid[vv] ? vreg_slot[vv] : -1;
                        RefineFactsByCond(defs[term->cond], nv, defs, 0, edge, eff_vreg_slot, edge_slots, nslots, &edge_sym);
                        MergeSuccFacts(term->else_bb, bb_reach, in_facts, in_slots, in_syms,
                                       edge, edge_slots, &edge_sym, nv, nslots, &changed);
                        for (int vv = 0; vv < nv; vv++) {
                            uint8_t nv_b = had_reach ? (in_valid[term->else_bb * nv + vv] & edge_valid[vv]) : edge_valid[vv];
                            if (in_valid[term->else_bb * nv + vv] != nv_b) {
                                in_valid[term->else_bb * nv + vv] = nv_b;
                                changed = 1;
                            }
                        }
                    }
                }
            }
        }
    }

    if (changed) {
        free(defs);
        free(in_facts);
        free(in_slots);
        free(in_syms);
        free(work);
        free(work_slots);
        free(edge);
        free(edge_slots);
        free(vreg_slot);
        free(eff_vreg_slot);
        free(slot_addr);
        free(in_valid);
        free(work_valid);
        free(edge_valid);
        free(bb_reach);
        return 0;
    }

    int local_changes = 0;
    for (int b = 0; b < nb; b++) {
        MIRBlock *bb = &fn->blocks[b];
        if (!bb_reach[b]) {
            for (int i = 0; i < bb->inst_count; i++) {
                if (bb->insts[i].op != MIR_NOP) {
                    bb->insts[i].op = MIR_NOP;
                    local_changes++;
                }
            }
            if (stats) stats->dead_blocks_pruned++;
            continue;
        }
        memcpy(work, &in_facts[b * nv], (size_t)nv * sizeof(MIRFact));
        memcpy(work_slots, &in_slots[b * nslots], (size_t)nslots * sizeof(MIRFact));
        memcpy(work_valid, &in_valid[b * nv], (size_t)nv * sizeof(uint8_t));
        SymFactSet work_sym = in_syms[b];
        for (int i = 0; i < bb->inst_count; i++) {
            MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP) continue;
            switch (in->op) {
            case MIR_CONST_INT:
                if (in->dst >= 0 && in->dst < nv) work[in->dst] = FactConst(in->ival);
                break;
            case MIR_CONST_BOOL:
                if (in->dst >= 0 && in->dst < nv) work[in->dst] = FactConst(in->ival ? 1 : 0);
                break;
            case MIR_LOAD:
                if (in->dst >= 0 && in->dst < nv) {
                    work[in->dst] = (in->lhs >= 0 && in->lhs < nslots) ? work_slots[in->lhs] : FactUnknown();
                    work_valid[in->dst] = (in->lhs >= 0 && in->lhs < nslots) ? 1 : 0;
                }
                break;
            case MIR_STORE:
                if (in->lhs >= 0 && in->lhs < nslots && in->rhs >= 0 && in->rhs < nv) {
                    work_slots[in->lhs] = work[in->rhs];
                    SymInvalidateSlot(&work_sym, in->lhs);
                    for (int vv = 0; vv < nv; vv++) {
                        if (vreg_slot[vv] == in->lhs) work_valid[vv] = 0;
                    }
                }
                break;
            case MIR_ASSUME:
                if (in->cond >= 0 && in->cond < nv) {
                    for (int vv = 0; vv < nv; vv++)
                        eff_vreg_slot[vv] = work_valid[vv] ? vreg_slot[vv] : -1;
                    RefineFactsByCond(defs[in->cond], nv, defs, 1, work, eff_vreg_slot, work_slots, nslots, &work_sym);
                }
                if (in->lhs >= 0 && in->lhs < nv && in->sval && strcmp(in->sval, "nonnull") == 0) {
                    work[in->lhs].non_null = 1;
                    work[in->lhs].non_zero = 1;
                }
                if (stats) stats->assumptions_consumed++;
                in->op = MIR_NOP;
                local_changes++;
                break;
            case MIR_PHI:
                if (in->dst >= 0 && in->dst < nv && in->argc > 0) {
                    MIRFact j = FactUnknown();
                    j.reachable = 0;
                    for (int p = 0; p < in->argc; p++) {
                        int pred_bb = (p < bb->pred_count) ? bb->preds[p] : -1;
                        if (pred_bb >= 0 && !bb_reach[pred_bb]) continue;
                        int av = in->args[p];
                        if (av >= 0 && av < nv) j = FactJoin(j, work[av]);
                    }
                    work[in->dst] = j.reachable ? j : FactUnknown();
                }
                break;
            case MIR_CAST:
                if (in->dst >= 0 && in->dst < nv && in->lhs >= 0 && in->lhs < nv) work[in->dst] = work[in->lhs];
                break;
            case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD:
            case MIR_AND: case MIR_SHL: case MIR_SHR:
                if (in->dst >= 0 && in->dst < nv && in->lhs >= 0 && in->lhs < nv && in->rhs >= 0 && in->rhs < nv) {
                    work[in->dst] = EvalArithFact(in->op, work[in->lhs], work[in->rhs]);
                    if (FactIsConst(work[in->dst]) &&
                        in->ty.kind == MIR_TY_I64) {
                        in->op = MIR_CONST_INT;
                        in->ival = work[in->dst].min_v;
                        in->lhs = -1; in->rhs = -1;
                        if (stats) stats->constants_proven++;
                        local_changes++;
                    }
                }
                break;
            case MIR_LT: case MIR_LTE: case MIR_GT: case MIR_GTE: case MIR_EQ: case MIR_NEQ:
                if (in->dst >= 0 && in->dst < nv && in->lhs >= 0 && in->lhs < nv && in->rhs >= 0 && in->rhs < nv) {
                    int tv = EvalCmpFact(in->op, work[in->lhs], work[in->rhs]);
                    if (tv < 0) tv = EvalSymRel(&work_sym, defs, vreg_slot, work_valid, work, nv, in->op, in->lhs, in->rhs);
                    if (tv >= 0) {
                        in->op = MIR_CONST_BOOL;
                        in->ival = tv;
                        in->lhs = -1; in->rhs = -1;
                        work[in->dst] = FactConst(tv);
                        if (stats) { stats->checks_elided++; stats->constants_proven++; }
                        local_changes++;
                    } else {
                        work[in->dst] = FactUnknown();
                        work[in->dst].has_lo = 1; work[in->dst].has_hi = 1;
                        work[in->dst].min_v = 0; work[in->dst].max_v = 1;
                    }
                }
                break;
            case MIR_CONDBR:
                if (in->cond >= 0 && in->cond < nv) {
                    MIRFact cf = work[in->cond];
                    if (FactIsConst(cf) || (cf.has_lo && cf.min_v > 0)) {
                        int take_then = (cf.min_v != 0);
                        int keep = take_then ? in->target_bb : in->else_bb;
                        int drop = take_then ? in->else_bb : in->target_bb;
                        in->op = MIR_BR;
                        in->target_bb = keep;
                        in->else_bb = -1;
                        in->cond = -1;
                        if (drop >= 0 && drop < nb && drop != keep) {
                            RemovePredEdge(&fn->blocks[drop], b);
                        }
                        ReplaceSuccEdge(bb, keep);
                        if (stats) stats->branches_folded++;
                        local_changes++;
                    }
                }
                break;
            case MIR_PTR_STORE:
            case MIR_CALL:
            case MIR_CALL_INDIRECT:
            case MIR_RESUME:
                for (int ss = 0; ss < nslots; ss++) {
                    if (slot_addr[ss]) {
                        work_slots[ss] = FactUnknown();
                        SymInvalidateSlot(&work_sym, ss);
                        for (int vv = 0; vv < nv; vv++) {
                            if (vreg_slot[vv] == ss) work_valid[vv] = 0;
                        }
                    }
                }
                if (in->dst >= 0 && in->dst < nv) work[in->dst] = FactUnknown();
                break;
            default:
                if (in->dst >= 0 && in->dst < nv) work[in->dst] = FactUnknown();
                break;
            }
        }
    }

    free(defs);
    free(in_facts);
    free(in_slots);
    free(in_syms);
    free(work);
    free(work_slots);
    free(edge);
    free(edge_slots);
    free(vreg_slot);
    free(eff_vreg_slot);
    free(slot_addr);
    free(in_valid);
    free(work_valid);
    free(edge_valid);
    free(bb_reach);
    return local_changes;
}

int MIRPropagateProofsAndElide(MIRModule *m, MIRProofStats *stats_out) {
    MIRProofStats local = {0};
    if (!m) {
        if (stats_out) *stats_out = local;
        return 0;
    }
    int total_edits = 0;
    for (int pass = 0; pass < 3; pass++) {
        int pass_edits = 0;
        for (int f = 0; f < m->func_count; f++) {
            pass_edits += OptimizeFuncProofs(&m->funcs[f], &local);
        }
        total_edits += pass_edits;
        if (pass_edits == 0) break;
    }
    if (total_edits > 0) {
        MIRConstFoldAndDCE(m);
    }
    if (stats_out) *stats_out = local;
    return total_edits;
}
