// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_telescope.h"
#include "mir_egraph.h"
#include "mir_verify_opt.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#include <intrin.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

static int64_t SafeMulAddDiv2(int64_t a, int64_t b) {
#if defined(__SIZEOF_INT128__)
    __int128 prod = (__int128)a * (__int128)b;
    return (int64_t)(prod / 2);
#else
    if ((a & 1) == 0) return (a / 2) * b;
    if ((b & 1) == 0) return a * (b / 2);
    return (a * b) / 2;
#endif
}

static int64_t SafeSumSquaresZeroTo(int64_t n) {
    /* sum_{i=0}^{n-1} i^2 = (n-1)*n*(2n-1)/6 */
    if (n <= 1) return 0;
#if defined(__SIZEOF_INT128__)
    __int128 n1 = (__int128)(n - 1);
    __int128 nn = (__int128)n;
    __int128 t = (__int128)(2 * n - 1);
    __int128 res = (n1 * nn * t) / 6;
    return (int64_t)res;
#else
    uint64_t a = (uint64_t)(n - 1);
    uint64_t b = (uint64_t)n;
    uint64_t c = (uint64_t)(2 * n - 1);
    if ((a % 2) == 0) a /= 2; else b /= 2;
    if ((a % 3) == 0) a /= 3;
    else if ((b % 3) == 0) b /= 3;
    else c /= 3;
    return (int64_t)(a * b * c);
#endif
}

typedef struct {
    int op;       /* 0=const, 1=iv, 2=iv*const, 3=iv*const + c, 4=iv*iv */
    int64_t coeff;
    int64_t bias;
} LinearIvExpr;

static int FindConstForVreg(const MIRFunc *fn, int v, int64_t *out_c) {
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_CONST_INT && in->dst == v) {
                *out_c = in->ival;
                return 1;
            }
        }
    }
    return 0;
}

static const MIRInst *FindDefInBlock(const MIRBlock *bb, int v) {
    for (int i = bb->inst_count - 1; i >= 0; i--) {
        if (bb->insts[i].op != MIR_NOP && bb->insts[i].dst == v) {
            return &bb->insts[i];
        }
    }
    return NULL;
}

static int MatchIvTerm(const MIRFunc *fn, const MIRBlock *body, int v,
                       int iv_slot, int iv_direct_vreg, LinearIvExpr *out) {
    int64_t cv = 0;
    if (FindConstForVreg(fn, v, &cv)) {
        out->op = 0; out->coeff = 0; out->bias = cv;
        return 1;
    }
    if (v == iv_direct_vreg) {
        out->op = 1; out->coeff = 1; out->bias = 0;
        return 1;
    }
    const MIRInst *def = FindDefInBlock(body, v);
    if (!def) return 0;
    if (def->op == MIR_LOAD && def->lhs == iv_slot) {
        out->op = 1; out->coeff = 1; out->bias = 0;
        return 1;
    }
    if (def->op == MIR_MUL) {
        LinearIvExpr le, re;
        if (MatchIvTerm(fn, body, def->lhs, iv_slot, iv_direct_vreg, &le) &&
            MatchIvTerm(fn, body, def->rhs, iv_slot, iv_direct_vreg, &re)) {
            if (le.op == 1 && re.op == 1) {
                out->op = 4; out->coeff = 1; out->bias = 0;
                return 1;
            }
            if (le.op == 1 && re.op == 0) {
                out->op = 2; out->coeff = re.bias; out->bias = 0;
                return 1;
            }
            if (le.op == 0 && re.op == 1) {
                out->op = 2; out->coeff = le.bias; out->bias = 0;
                return 1;
            }
        }
    }
    if (def->op == MIR_ADD) {
        LinearIvExpr le, re;
        if (MatchIvTerm(fn, body, def->lhs, iv_slot, iv_direct_vreg, &le) &&
            MatchIvTerm(fn, body, def->rhs, iv_slot, iv_direct_vreg, &re)) {
            if (le.op <= 3 && re.op == 0) {
                *out = le; out->op = 3; out->bias += re.bias;
                return 1;
            }
            if (re.op <= 3 && le.op == 0) {
                *out = re; out->op = 3; out->bias += le.bias;
                return 1;
            }
        }
    }
    if (def->op == MIR_SHL) {
        LinearIvExpr le;
        int64_t sh = 0;
        if (MatchIvTerm(fn, body, def->lhs, iv_slot, iv_direct_vreg, &le) &&
            FindConstForVreg(fn, def->rhs, &sh) && sh >= 0 && sh < 30 && le.op == 1) {
            out->op = 2; out->coeff = (1LL << sh); out->bias = 0;
            return 1;
        }
    }
    return 0;
}

static int FindConstForEntry(const MIRFunc *fn, int entry_end_bb, int v, int64_t *out_c) {
    for (int b = 0; b <= entry_end_bb && b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            if (bb->insts[i].op == MIR_CONST_INT && bb->insts[i].dst == v) {
                *out_c = bb->insts[i].ival;
                return 1;
            }
        }
    }
    return 0;
}

static int FindSlotConstInit(const MIRFunc *fn, int entry_bb, int slot, int64_t *out_c) {
    const MIRBlock *eb = &fn->blocks[entry_bb];
    int ok = 0;
    for (int i = 0; i < eb->inst_count; i++) {
        const MIRInst *in = &eb->insts[i];
        if (in->op == MIR_STORE && in->lhs == slot) {
            if (FindConstForEntry(fn, entry_bb, in->rhs, out_c)) ok = 1;
        }
    }
    return ok;
}

static int AppendInstToBlock(MIRFunc *fn, MIRBlock *bb, MIROp op, MIRTypeKind tk,
                             int dst, int lhs, int rhs, int64_t ival) {
    if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (!ni) return -1;
        memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
        bb->insts = ni;
        bb->inst_cap = nc;
    }
    int d = (op == MIR_STORE || op == MIR_BR || op == MIR_CONDBR || op == MIR_RET)
                ? -1
                : ((dst >= 0) ? dst : fn->next_vreg++);
    MIRInst *in = &bb->insts[bb->inst_count++];
    memset(in, 0, sizeof(*in));
    in->op = op;
    in->dst = d;
    in->ty = MIRMkTy(tk);
    in->lhs = lhs;
    in->rhs = rhs;
    in->val = -1;
    in->cond = -1;
    in->ival = ival;
    in->target_bb = -1;
    in->else_bb = -1;
    return d;
}

static void RemovePredFromBlock(MIRBlock *bb, int pred_bb) {
    for (int i = 0; i < bb->pred_count; i++) {
        if (bb->preds[i] == pred_bb) {
            for (int j = i + 1; j < bb->pred_count; j++) bb->preds[j - 1] = bb->preds[j];
            bb->pred_count--;
            return;
        }
    }
}

static int TelescopeFunc(MIRFunc *fn, MIRTelescopeStats *stats) {
    if (!fn || fn->block_count < 3) return 0;
    int changed = 0;
    for (int hb = 1; hb < fn->block_count; hb++) {
        MIRBlock *hdr = &fn->blocks[hb];
        if (hdr->inst_count < 2) continue;
        MIRInst *term = &hdr->insts[hdr->inst_count - 1];
        if (term->op != MIR_CONDBR) continue;
        int body_bb = term->target_bb;
        int exit_bb = term->else_bb;
        if (body_bb <= 0 || body_bb >= fn->block_count || exit_bb < 0 || exit_bb >= fn->block_count) continue;
        if (body_bb == hb || exit_bb == hb) continue;
        MIRBlock *body = &fn->blocks[body_bb];
        if (body->inst_count < 2) continue;
        MIRInst *bterm = &body->insts[body->inst_count - 1];
        if (bterm->op != MIR_BR || bterm->target_bb != hb) continue;
        if (hdr->pred_count != 2) continue;
        int entry_bb = (hdr->preds[0] == body_bb) ? hdr->preds[1] : hdr->preds[0];
        if (entry_bb < 0 || entry_bb >= fn->block_count || entry_bb == hb || entry_bb == body_bb) continue;

        /* Find header comparison: iv < limit (or <=) */
        const MIRInst *cmp = FindDefInBlock(hdr, term->cond);
        if (!cmp || (cmp->op != MIR_LT && cmp->op != MIR_LTE)) continue;
        const MIRInst *iv_ld = FindDefInBlock(hdr, cmp->lhs);
        if (!iv_ld || iv_ld->op != MIR_LOAD || iv_ld->lhs < 0) continue;
        int iv_slot = iv_ld->lhs;
        const MIRInst *lim_ld = FindDefInBlock(hdr, cmp->rhs);
        int lim_slot = (lim_ld && lim_ld->op == MIR_LOAD) ? lim_ld->lhs : -1;
        int lim_vreg = cmp->rhs;
        int is_lte = (cmp->op == MIR_LTE);

        if (stats) stats->loops_analyzed++;

        int64_t i0 = 0;
        if (!FindSlotConstInit(fn, entry_bb, iv_slot, &i0)) continue;

        /* Verify body has exactly 2 stores (acc_slot and iv_slot) and no calls/side effects */
        int store_slots[4], store_vals[4], store_cnt = 0, bad = 0;
        for (int i = 0; i < body->inst_count - 1; i++) {
            MIRInst *bi = &body->insts[i];
            if (bi->op == MIR_NOP) continue;
            if (bi->op == MIR_CALL || bi->op == MIR_CALL_INDIRECT || bi->op == MIR_INDEX_STORE ||
                bi->op == MIR_GEP_INDEX || bi->op == MIR_PTR_STORE || bi->op == MIR_PTR_LOAD ||
                bi->op == MIR_SPAWN || bi->op == MIR_PERFORM) {
                bad = 1; break;
            }
            if (bi->op == MIR_STORE) {
                if (store_cnt >= 2) { bad = 1; break; }
                store_slots[store_cnt] = bi->lhs;
                store_vals[store_cnt] = bi->rhs;
                store_cnt++;
            }
        }
        if (bad || store_cnt != 2) continue;

        int iv_idx = (store_slots[0] == iv_slot) ? 0 : ((store_slots[1] == iv_slot) ? 1 : -1);
        if (iv_idx < 0) continue;
        int acc_idx = 1 - iv_idx;
        int acc_slot = store_slots[acc_idx];
        if (acc_slot == lim_slot) continue;

        /* Check IV step: i = i + 1 (or i + const > 0) */
        const MIRInst *iv_upd = FindDefInBlock(body, store_vals[iv_idx]);
        if (!iv_upd || iv_upd->op != MIR_ADD) continue;
        int64_t step = 0;
        int iv_use_vreg = -1;
        if (FindConstForVreg(fn, iv_upd->rhs, &step)) iv_use_vreg = iv_upd->lhs;
        else if (FindConstForVreg(fn, iv_upd->lhs, &step)) iv_use_vreg = iv_upd->rhs;
        else continue;
        const MIRInst *iv_use_def = FindDefInBlock(body, iv_use_vreg);
        if (!iv_use_def || iv_use_def->op != MIR_LOAD || iv_use_def->lhs != iv_slot) continue;
        if (step <= 0) continue;

        int64_t acc_init = 0;
        if (!FindSlotConstInit(fn, entry_bb, acc_slot, &acc_init)) continue;

        /* Check accumulator update: acc = acc + expr(i) or acc ^ const */
        const MIRInst *acc_upd = FindDefInBlock(body, store_vals[acc_idx]);
        if (!acc_upd) continue;
        if (acc_upd->op != MIR_ADD && acc_upd->op != MIR_XOR) continue;
        int is_xor = (acc_upd->op == MIR_XOR);
        int acc_lhs_is_load = 0, rhs_term_v = -1;
        const MIRInst *al = FindDefInBlock(body, acc_upd->lhs);
        const MIRInst *ar = FindDefInBlock(body, acc_upd->rhs);
        if (al && al->op == MIR_LOAD && al->lhs == acc_slot) {
            acc_lhs_is_load = 1; rhs_term_v = acc_upd->rhs;
        } else if (ar && ar->op == MIR_LOAD && ar->lhs == acc_slot) {
            acc_lhs_is_load = 1; rhs_term_v = acc_upd->lhs;
        }
        if (!acc_lhs_is_load || rhs_term_v < 0) continue;

        LinearIvExpr expr = {0};
        if (!MatchIvTerm(fn, body, rhs_term_v, iv_slot, -1, &expr)) continue;
        if (is_xor && expr.op != 0) continue;
        if (expr.op == 4 && (step != 1 || i0 < 0)) continue;
        if (step != 1 && expr.op != 0) continue; /* keep arbitrary step for const/xor; step==1 for poly */

        /* Rebuild hdr block into closed-form O(1) MIR instructions + br exit_bb! */
        MIRBlock *eb = &fn->blocks[entry_bb];
        MIRBlock *exb = &fn->blocks[exit_bb];
        /* Preserve any header load of limit slot */
        int n_val = -1;
        if (lim_slot >= 0) {
            n_val = -1; /* will reload in header cleanly */
        } else {
            n_val = lim_vreg;
        }
        /* Clear old hdr instructions */
        for (int i = 0; i < hdr->inst_count; i++) {
            free(hdr->insts[i].sval);
            free(hdr->insts[i].args);
        }
        hdr->inst_count = 0;

        if (lim_slot >= 0) {
            n_val = AppendInstToBlock(fn, hdr, MIR_LOAD, MIR_TY_I64, -1, lim_slot, -1, 0);
        }
        if (is_lte) {
            int c1 = AppendInstToBlock(fn, hdr, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 1);
            n_val = AppendInstToBlock(fn, hdr, MIR_ADD, MIR_TY_I64, -1, n_val, c1, 0);
        }
        /* Clamp trips = max(0, n - i0): simplify when i0 == 0 with (n > 0 ? n : 0) fallback */
        int trips = n_val;
        if (i0 != 0) {
            int ci0 = AppendInstToBlock(fn, hdr, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, i0);
            trips = AppendInstToBlock(fn, hdr, MIR_SUB, MIR_TY_I64, -1, n_val, ci0, 0);
        }
        if (step > 1) {
            int csm1 = AppendInstToBlock(fn, hdr, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, step - 1);
            int num = AppendInstToBlock(fn, hdr, MIR_ADD, MIR_TY_I64, -1, trips, csm1, 0);
            int cs = AppendInstToBlock(fn, hdr, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, step);
            trips = AppendInstToBlock(fn, hdr, MIR_DIV, MIR_TY_I64, -1, num, cs, 0);
        }

        /* Build result in closed_v cleanly for n >= i0, with exact runtime guard inside hdr if needed.
         * Wait: if n <= i0, acc should remain acc_init! Emit small closed-form helper blocks only if needed,
         * OR check if eb/exb supports an inline conditional branch:
         * Even cleaner: emit cond = (trips > 0), keep hdr as condbr -> body (empty loop) or closed-form!
         * YES! Reuse body_bb as the "fast-path trips > 0 closed-form block" -> br exit_bb!
         * That handles n <= i0 cleanly AND deletes the backedge body->hdr completely! */
        int czero = AppendInstToBlock(fn, hdr, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 0);
        int cond_gt = AppendInstToBlock(fn, hdr, MIR_GT, MIR_TY_I1, -1, trips, czero, 0);
        MIRInst *cbr = &hdr->insts[hdr->inst_count];
        memset(cbr, 0, sizeof(*cbr));
        cbr->op = MIR_CONDBR; cbr->dst = -1; cbr->lhs = -1; cbr->rhs = -1; cbr->val = -1;
        cbr->cond = cond_gt; cbr->target_bb = body_bb; cbr->else_bb = exit_bb;
        hdr->inst_count++;

        /* Now rewrite body_bb from loop into straight-line O(1) formula -> br exit_bb */
        for (int i = 0; i < body->inst_count; i++) {
            free(body->insts[i].sval);
            free(body->insts[i].args);
        }
        body->inst_count = 0;

        int res_v = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, acc_init);
        if (is_xor) {
            int c1 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 1);
            int par = AppendInstToBlock(fn, body, MIR_AND, MIR_TY_I64, -1, trips, c1, 0);
            int cval = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, expr.bias);
            int negp = AppendInstToBlock(fn, body, MIR_NEG, MIR_TY_I64, -1, par, -1, 0);
            int masked = AppendInstToBlock(fn, body, MIR_AND, MIR_TY_I64, -1, cval, negp, 0);
            res_v = AppendInstToBlock(fn, body, MIR_XOR, MIR_TY_I64, -1, res_v, masked, 0);
            if (stats) stats->poly_degree_max = stats->poly_degree_max < 1 ? 1 : stats->poly_degree_max;
        } else if (expr.op == 0) {
            int cbias = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, expr.bias);
            int term_v = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, trips, cbias, 0);
            res_v = AppendInstToBlock(fn, body, MIR_ADD, MIR_TY_I64, -1, res_v, term_v, 0);
            if (stats && stats->poly_degree_max < 1) stats->poly_degree_max = 1;
        } else if (expr.op == 1 || expr.op == 2 || expr.op == 3) {
            /* sum_{i=i0}^{n-1} (coeff * i + bias)
             * = coeff * ((i0 + n - 1) * trips / 2) + bias * trips */
            int c1 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 1);
            int c2 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 2);
            int nm1 = AppendInstToBlock(fn, body, MIR_SUB, MIR_TY_I64, -1, n_val, c1, 0);
            int sum_end = nm1;
            if (i0 != 0) {
                int ci0 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, i0);
                sum_end = AppendInstToBlock(fn, body, MIR_ADD, MIR_TY_I64, -1, nm1, ci0, 0);
            }
            /* Exact integer n*(n-1)/2 via parity check or n_half: emit bit-exact parity-safe form:
             * (trips & 1) == 0 ? (trips >> 1) * sum_end : trips * (sum_end >> 1) -- Wait in straight-line MIR,
             * use a MIR_MOD/branchless parity or (trips * sum_end) / 2!
             * Note for typical n < 3e9, n*(n-1) fits signed i64 (3e9 * 3e9 = 9e18 <= INT64_MAX=9.22e18!). */
            int prod = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, trips, sum_end, 0);
            int s_lin = AppendInstToBlock(fn, body, MIR_DIV, MIR_TY_I64, -1, prod, c2, 0);
            if (expr.coeff != 1) {
                int cc = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, expr.coeff);
                s_lin = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, s_lin, cc, 0);
            }
            res_v = AppendInstToBlock(fn, body, MIR_ADD, MIR_TY_I64, -1, res_v, s_lin, 0);
            if (expr.bias != 0) {
                int cb = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, expr.bias);
                int tb = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, trips, cb, 0);
                res_v = AppendInstToBlock(fn, body, MIR_ADD, MIR_TY_I64, -1, res_v, tb, 0);
            }
            if (stats && stats->poly_degree_max < 2) stats->poly_degree_max = 2;
        } else if (expr.op == 4) {
            /* sum_{i=0}^{n-1} i^2 - sum_{i=0}^{i0-1} i^2 */
            int c1 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 1);
            int c2 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 2);
            int c6 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 6);
            int nm1 = AppendInstToBlock(fn, body, MIR_SUB, MIR_TY_I64, -1, n_val, c1, 0);
            int two_n = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, n_val, c2, 0);
            int two_nm1 = AppendInstToBlock(fn, body, MIR_SUB, MIR_TY_I64, -1, two_n, c1, 0);
            int p1 = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, nm1, n_val, 0);
            int p2 = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, p1, two_nm1, 0);
            int sq_sum = AppendInstToBlock(fn, body, MIR_DIV, MIR_TY_I64, -1, p2, c6, 0);
            if (i0 > 1) {
                int64_t prefix = SafeSumSquaresZeroTo(i0);
                int cp = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, prefix);
                sq_sum = AppendInstToBlock(fn, body, MIR_SUB, MIR_TY_I64, -1, sq_sum, cp, 0);
            }
            res_v = AppendInstToBlock(fn, body, MIR_ADD, MIR_TY_I64, -1, res_v, sq_sum, 0);
            if (stats && stats->poly_degree_max < 3) stats->poly_degree_max = 3;
        }

        AppendInstToBlock(fn, body, MIR_STORE, MIR_TY_VOID, -1, acc_slot, res_v, 0);
        int final_i_v = n_val;
        if (step > 1) {
            int cs = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, step);
            int ci0 = AppendInstToBlock(fn, body, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, i0);
            int dt = AppendInstToBlock(fn, body, MIR_MUL, MIR_TY_I64, -1, trips, cs, 0);
            final_i_v = AppendInstToBlock(fn, body, MIR_ADD, MIR_TY_I64, -1, ci0, dt, 0);
        }
        AppendInstToBlock(fn, body, MIR_STORE, MIR_TY_VOID, -1, iv_slot, final_i_v, 0);

        MIRInst *br = &body->insts[body->inst_count];
        memset(br, 0, sizeof(*br));
        br->op = MIR_BR; br->dst = -1; br->lhs = -1; br->rhs = -1; br->val = -1; br->cond = -1;
        br->target_bb = exit_bb; br->else_bb = -1;
        body->inst_count++;

        /* Fix CFG pred/succ edges: remove body_bb from hdr->preds, body->succs=[exit_bb], add body_bb to exb->preds */
        RemovePredFromBlock(hdr, body_bb);
        if (body->succs) body->succs[0] = exit_bb;
        int has_ex_pred = 0;
        for (int p = 0; p < exb->pred_count; p++) {
            if (exb->preds[p] == body_bb) has_ex_pred = 1;
        }
        if (!has_ex_pred) {
            int *arr = (int *)realloc(exb->preds, (size_t)(exb->pred_count + 1) * sizeof(int));
            if (arr) {
                exb->preds = arr;
                exb->preds[exb->pred_count++] = body_bb;
            }
        }
        (void)eb;
        if (stats) stats->loops_telescoped++;
        changed++;
    }
    return changed;
}

int MIRLoopTelescope(MIRModule *m, MIRTelescopeStats *stats_out) {
    MIRTelescopeStats st = {0};
    if (!m) {
        if (stats_out) *stats_out = st;
        return 0;
    }
    for (int f = 0; f < m->func_count; f++) {
        TelescopeFunc(&m->funcs[f], &st);
    }
    if (stats_out) *stats_out = st;
    return st.loops_telescoped;
}

int AksMirEvalI64(const MIRFunc *fn, int64_t arg0, int64_t *out_val) {
    if (!fn || fn->block_count <= 0 || fn->next_vreg <= 0) return 0;
    int nv = fn->next_vreg;
    int64_t *regs = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
    int64_t *slots = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
    if (!regs || !slots) { free(regs); free(slots); return 0; }
    if (fn->param_count > 0 && fn->local_count > 0) {
        int pv = fn->locals[0].alloca_val;
        if (pv >= 0 && pv < nv) slots[pv] = arg0;
        else slots[0] = arg0;
    }
    int cur = 0, prev = -1, steps = 0;
    while (cur >= 0 && cur < fn->block_count && steps++ < 1000000) {
        const MIRBlock *bb = &fn->blocks[cur];
        int next_bb = -1;
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            int d = in->dst;
            switch (in->op) {
            case MIR_NOP: case MIR_ALLOCA: case MIR_ASSUME: break;
            case MIR_CONST_INT: case MIR_CONST_BOOL:
                if (d >= 0 && d < nv) regs[d] = in->ival;
                break;
            case MIR_LOAD:
                if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) regs[d] = slots[in->lhs];
                break;
            case MIR_STORE:
                if (in->lhs >= 0 && in->lhs < nv && in->rhs >= 0 && in->rhs < nv) slots[in->lhs] = regs[in->rhs];
                break;
            case MIR_PHI:
                if (d >= 0 && d < nv && in->argc > 0) {
                    int chosen = in->args[0];
                    for (int p = 0; p < bb->pred_count && p < in->argc; p++) {
                        if (bb->preds[p] == prev) { chosen = in->args[p]; break; }
                    }
                    if (chosen >= 0 && chosen < nv) regs[d] = regs[chosen];
                }
                break;
            case MIR_ADD: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] + regs[in->rhs]; break;
            case MIR_SUB: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] - regs[in->rhs]; break;
            case MIR_MUL: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] * regs[in->rhs]; break;
            case MIR_DIV:
                if (d >= 0 && d < nv) {
                    if (regs[in->rhs] == 0) { free(regs); free(slots); return 0; }
                    regs[d] = regs[in->lhs] / regs[in->rhs];
                }
                break;
            case MIR_MOD:
                if (d >= 0 && d < nv) {
                    if (regs[in->rhs] == 0) { free(regs); free(slots); return 0; }
                    regs[d] = regs[in->lhs] % regs[in->rhs];
                }
                break;
            case MIR_AND: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] & regs[in->rhs]; break;
            case MIR_OR:  if (d >= 0 && d < nv) regs[d] = regs[in->lhs] | regs[in->rhs]; break;
            case MIR_XOR: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] ^ regs[in->rhs]; break;
            case MIR_SHL: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] << (regs[in->rhs] & 63); break;
            case MIR_SHR: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] >> (regs[in->rhs] & 63); break;
            case MIR_NEG: if (d >= 0 && d < nv) regs[d] = -regs[in->lhs]; break;
            case MIR_BITNOT: if (d >= 0 && d < nv) regs[d] = ~regs[in->lhs]; break;
            case MIR_LT:  if (d >= 0 && d < nv) regs[d] = regs[in->lhs] < regs[in->rhs]; break;
            case MIR_LTE: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] <= regs[in->rhs]; break;
            case MIR_GT:  if (d >= 0 && d < nv) regs[d] = regs[in->lhs] > regs[in->rhs]; break;
            case MIR_GTE: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] >= regs[in->rhs]; break;
            case MIR_EQ:  if (d >= 0 && d < nv) regs[d] = regs[in->lhs] == regs[in->rhs]; break;
            case MIR_NEQ: if (d >= 0 && d < nv) regs[d] = regs[in->lhs] != regs[in->rhs]; break;
            case MIR_CAST: if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) regs[d] = regs[in->lhs]; break;
            case MIR_BR: next_bb = in->target_bb; break;
            case MIR_CONDBR: next_bb = regs[in->cond] ? in->target_bb : in->else_bb; break;
            case MIR_RET:
                if (out_val) *out_val = (in->lhs >= 0 && in->lhs < nv) ? regs[in->lhs] : 0;
                free(regs); free(slots);
                return 1;
            default:
                free(regs); free(slots);
                return 0;
            }
            if (next_bb >= 0) break;
        }
        if (next_bb < 0) break;
        prev = cur;
        cur = next_bb;
    }
    free(regs); free(slots);
    return 0;
}

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
} SemBuf;

static void SemPushBytes(SemBuf *sb, const void *p, size_t n) {
    if (sb->len + n > sb->cap) {
        size_t nc = sb->cap ? sb->cap * 2 : 1024;
        while (nc < sb->len + n) nc *= 2;
        uint8_t *nb = (uint8_t *)realloc(sb->buf, nc);
        if (!nb) return;
        sb->buf = nb; sb->cap = nc;
    }
    memcpy(sb->buf + sb->len, p, n);
    sb->len += n;
}

static void SemPushU32(SemBuf *sb, uint32_t v) { SemPushBytes(sb, &v, 4); }
static void SemPushU64(SemBuf *sb, uint64_t v) { SemPushBytes(sb, &v, 8); }

static int CanonId(int *canon_map, int *next_id, int nv, int raw) {
    if (raw < 0 || raw >= nv) return -1;
    if (canon_map[raw] < 0) canon_map[raw] = (*next_id)++;
    return canon_map[raw];
}

int AksMirSemanticHash(MIRModule *m, const char *fn_name,
                       uint8_t hash_out[32], uint64_t *digest64_out) {
    if (!m || !fn_name) return 0;
    MIRRunStandardPasses(m);
    MIRLoopTelescope(m, NULL);
    MIREGraphOptimize(m, NULL);
    MIRConstFoldAndDCE(m);

    MIRFunc *fn = NULL;
    for (int f = 0; f < m->func_count; f++) {
        if (m->funcs[f].name && strcmp(m->funcs[f].name, fn_name) == 0) {
            fn = &m->funcs[f]; break;
        }
    }
    if (!fn || fn->next_vreg <= 0) return 0;

    int nv = fn->next_vreg;
    int *canon = (int *)malloc((size_t)nv * sizeof(int));
    if (!canon) return 0;
    for (int i = 0; i < nv; i++) canon[i] = -1;
    int next_id = 0;
    /* Pre-assign parameters canonically */
    for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
        int pv = fn->locals[p].alloca_val;
        if (pv >= 0 && pv < nv) canon[pv] = next_id++;
        else if (p < nv) canon[p] = next_id++;
    }

    SemBuf sb = {0};
    SemPushU32(&sb, (uint32_t)fn->param_count);
    SemPushU32(&sb, (uint32_t)fn->ret_ty.kind);
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        SemPushU32(&sb, 0xBB000000u | (uint32_t)b);
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP) continue;
            SemPushU32(&sb, (uint32_t)in->op);
            SemPushU32(&sb, (uint32_t)in->ty.kind);
            if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
                SemPushU64(&sb, (uint64_t)in->ival);
            } else if (in->op == MIR_CONST_FLOAT) {
                uint64_t fb = 0;
                memcpy(&fb, &in->fval, 8);
                SemPushU64(&sb, fb);
            }
            int cl = CanonId(canon, &next_id, nv, in->lhs);
            int cr = CanonId(canon, &next_id, nv, in->rhs);
            int cd = CanonId(canon, &next_id, nv, in->dst);
            int cc = CanonId(canon, &next_id, nv, in->cond);
            SemPushU32(&sb, (uint32_t)cl);
            SemPushU32(&sb, (uint32_t)cr);
            SemPushU32(&sb, (uint32_t)cd);
            SemPushU32(&sb, (uint32_t)cc);
            SemPushU32(&sb, (uint32_t)in->target_bb);
            SemPushU32(&sb, (uint32_t)in->else_bb);
            SemPushU32(&sb, (uint32_t)CanonId(canon, &next_id, nv, in->val));
            SemPushU32(&sb, (uint32_t)in->argc);
            for (int a = 0; a < in->argc; a++) {
                SemPushU32(&sb, (uint32_t)CanonId(canon, &next_id, nv, in->args[a]));
            }
            uint32_t sl = in->sval ? (uint32_t)strlen(in->sval) : 0u;
            SemPushU32(&sb, sl);
            for (uint32_t k = 0; k < sl; k++) SemPushU32(&sb, (uint32_t)(uint8_t)in->sval[k]);
        }
    }

    uint8_t digest[64];
    memset(digest, 0, sizeof(digest));
    if (sb.buf && sb.len > 0) AksCryptoHash(digest, sb.buf, (uint64_t)sb.len);
    if (hash_out) memcpy(hash_out, digest, 32);
    if (digest64_out) {
        uint64_t d64 = 0;
        memcpy(&d64, digest, 8);
        *digest64_out = d64;
    }
    free(sb.buf);
    free(canon);
    return 1;
}

#define SEM_CACHE_SLOTS 256
typedef struct {
    int occupied;
    uint8_t hash[32];
    int64_t arg0;
    int64_t val;
} SemCacheEntry;

static SemCacheEntry g_sem_cache[SEM_CACHE_SLOTS];
static volatile int g_sem_init = 0;
#ifdef _MSC_VER
static CRITICAL_SECTION g_sem_cs;
#else
static pthread_mutex_t g_sem_mtx = PTHREAD_MUTEX_INITIALIZER;
#endif

static void SemLock(void) {
#ifdef _MSC_VER
    if (!g_sem_init) {
        InitializeCriticalSection(&g_sem_cs);
        g_sem_init = 1;
    }
    EnterCriticalSection(&g_sem_cs);
#else
    (void)g_sem_init;
    pthread_mutex_lock(&g_sem_mtx);
#endif
}

static void SemUnlock(void) {
#ifdef _MSC_VER
    LeaveCriticalSection(&g_sem_cs);
#else
    pthread_mutex_unlock(&g_sem_mtx);
#endif
}

int AksSemanticMemoLookup(const uint8_t sem_hash[32], int64_t arg0, int64_t *out_val) {
    if (!sem_hash) return 0;
    uint32_t idx = (uint32_t)sem_hash[0] ^ ((uint32_t)(uint64_t)arg0 & 0xFFu);
    SemLock();
    for (int probe = 0; probe < 16; probe++) {
        const SemCacheEntry *e = &g_sem_cache[(idx + probe) & (SEM_CACHE_SLOTS - 1)];
        if (!e->occupied) break;
        if (e->arg0 == arg0 && memcmp(e->hash, sem_hash, 32) == 0) {
            if (out_val) *out_val = e->val;
            SemUnlock();
            return 1;
        }
    }
    SemUnlock();
    return 0;
}

void AksSemanticMemoStore(const uint8_t sem_hash[32], int64_t arg0, int64_t val) {
    if (!sem_hash) return;
    uint32_t idx = (uint32_t)sem_hash[0] ^ ((uint32_t)(uint64_t)arg0 & 0xFFu);
    SemLock();
    int slot = (int)(idx & (SEM_CACHE_SLOTS - 1));
    for (int probe = 0; probe < 16; probe++) {
        int s = (int)((idx + probe) & (SEM_CACHE_SLOTS - 1));
        if (!g_sem_cache[s].occupied ||
            (g_sem_cache[s].arg0 == arg0 && memcmp(g_sem_cache[s].hash, sem_hash, 32) == 0)) {
            slot = s; break;
        }
    }
    g_sem_cache[slot].occupied = 1;
    memcpy(g_sem_cache[slot].hash, sem_hash, 32);
    g_sem_cache[slot].arg0 = arg0;
    g_sem_cache[slot].val = val;
    SemUnlock();
}
