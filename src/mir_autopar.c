// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_autopar.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

static const MIRFunc *FindParFn(const MIRModule *m, const char *fn_name) {
    if (!m) return NULL;
    if (!fn_name && m->func_count > 0) return &m->funcs[0];
    for (int i = 0; i < m->func_count; i++) {
        if (m->funcs[i].name && fn_name && strcmp(m->funcs[i].name, fn_name) == 0) {
            return &m->funcs[i];
        }
    }
    return NULL;
}

int MIRAnalyzeLoopParallelism(const MIRModule *m, const char *fn_name, MIRAutoParReport *rep_out) {
    MIRAutoParReport rep;
    memset(&rep, 0, sizeof(rep));
    const MIRFunc *fn = FindParFn(m, fn_name);
    if (!fn || fn->block_count <= 0) {
        if (rep_out) *rep_out = rep;
        return 0;
    }

    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int s = 0; s < bb->succ_count; s++) {
            int hdr = bb->succs[s];
            if (hdr < 0 || hdr > b) continue;
            rep.loops_analyzed++;

            int has_ind_phi = 0;
            const MIRBlock *hbb = &fn->blocks[hdr];
            for (int i = 0; i < hbb->inst_count; i++) {
                if (hbb->insts[i].op == MIR_PHI) {
                    has_ind_phi = 1;
                    break;
                }
            }

            int pure = 1;
            int has_red = 0;
            int has_idx_store = 0;
            int has_idx_load = 0;
            int has_load_step = 0;
            int has_store_step = 0;
            int store_bases[8];
            int store_idxs[8];
            int store_rec_count = 0;
            int load_bases[16];
            int load_idxs[16];
            int load_rec_count = 0;
            for (int lb = hdr; lb <= b; lb++) {
                const MIRBlock *lblk = &fn->blocks[lb];
                for (int i = 0; i < lblk->inst_count; i++) {
                    const MIRInst *in = &lblk->insts[i];
                    if (in->op == MIR_PRINT || in->op == MIR_THROW ||
                        in->op == MIR_PERFORM || in->op == MIR_HANDLE ||
                        in->op == MIR_CALL_INDIRECT || in->op == MIR_SPAWN ||
                        in->op == MIR_AWAIT || in->op == MIR_PTR_STORE ||
                        in->op == MIR_FIELD_STORE || in->op == MIR_CLOSURE) {
                        pure = 0;
                    }
                    if (in->op == MIR_CALL) {
                        const char *cn = in->sval ? in->sval : "";
                        if (strcmp(cn, "abs") != 0 && strcmp(cn, "min") != 0 &&
                            strcmp(cn, "max") != 0 && strcmp(cn, "sqrt") != 0) {
                            pure = 0;
                        }
                    }
                    if (in->op == MIR_LOAD) has_load_step = 1;
                    if (in->op == MIR_STORE) has_store_step = 1;
                    if (in->op == MIR_INDEX_STORE) {
                        has_idx_store = 1;
                        if (store_rec_count < 8) {
                            store_bases[store_rec_count] = in->lhs;
                            store_idxs[store_rec_count] = in->rhs;
                            store_rec_count++;
                        } else {
                            pure = 0;
                        }
                    }
                    if (in->op == MIR_GEP_INDEX || in->op == MIR_PTR_LOAD) {
                        has_idx_load = 1;
                        if (load_rec_count < 16) {
                            load_bases[load_rec_count] = in->lhs;
                            load_idxs[load_rec_count] = in->rhs;
                            load_rec_count++;
                        } else {
                            pure = 0;
                        }
                    }
                    /* Only associative integer/bitwise operations form safe parallel reductions */
                    if ((in->op == MIR_ADD || in->op == MIR_MUL ||
                         in->op == MIR_AND || in->op == MIR_OR || in->op == MIR_XOR) &&
                        in->ty.kind != MIR_TY_F64) {
                        has_red = 1;
                    }
                }
            }
            if (has_idx_store && has_idx_load) {
                for (int si = 0; si < store_rec_count && pure; si++) {
                    for (int li = 0; li < load_rec_count; li++) {
                        if (store_bases[si] == load_bases[li] && store_idxs[si] != load_idxs[li]) {
                            pure = 0;
                            break;
                        }
                    }
                }
            }

            if (pure && (has_ind_phi || (has_load_step && has_store_step)) && (has_red || has_idx_store)) {
                rep.parallelizable_loops++;
                if (has_red) rep.reduction_loops++;
                if (has_idx_store) rep.disjoint_store_loops++;
            }
        }
    }
    rep.is_parallel_safe = (rep.parallelizable_loops > 0) ? 1 : 0;
    if (rep_out) *rep_out = rep;
    return rep.parallelizable_loops;
}

int AksAutoParDetectThreads(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors;
#else
    long v = sysconf(_SC_NPROCESSORS_ONLN);
    int n = (int)(v > 0 ? v : 2);
#endif
    if (n < 1) n = 1;
    if (n > 16) n = 16;
    return n;
}

typedef struct {
    int64_t start;
    int64_t end;
    AksAutoParSliceFn slice_fn;
    void *userdata;
    double partial_result;
} AutoParWorkerCtx;

#ifdef _WIN32
static DWORD WINAPI AutoParWinWorker(LPVOID arg) {
    AutoParWorkerCtx *w = (AutoParWorkerCtx *)arg;
    w->partial_result = w->slice_fn(w->start, w->end, w->userdata);
    return 0;
}
#else
static void *AutoParPosixWorker(void *arg) {
    AutoParWorkerCtx *w = (AutoParWorkerCtx *)arg;
    w->partial_result = w->slice_fn(w->start, w->end, w->userdata);
    return NULL;
}
#endif

int AksAutoParExecute(int64_t total_iters, AksAutoParSliceFn slice_fn, void *userdata,
                      int requested_threads, double *out_total_reduce) {
    if (!slice_fn || total_iters <= 0) {
        if (out_total_reduce) *out_total_reduce = 0.0;
        return 0;
    }
    int nt = (requested_threads > 0) ? requested_threads : AksAutoParDetectThreads();
    if (nt > 16) nt = 16;
    if (total_iters < nt || nt == 1) {
        double r = slice_fn(0, total_iters, userdata);
        if (out_total_reduce) *out_total_reduce = r;
        return 1;
    }

    AutoParWorkerCtx ctxs[16];
    memset(ctxs, 0, sizeof(ctxs));
    int64_t chunk = total_iters / nt;
    int64_t rem = total_iters % nt;
    int64_t cur = 0;
    for (int t = 0; t < nt; t++) {
        int64_t sz = chunk + (t < rem ? 1 : 0);
        ctxs[t].start = cur;
        ctxs[t].end = cur + sz;
        ctxs[t].slice_fn = slice_fn;
        ctxs[t].userdata = userdata;
        cur += sz;
    }

#ifdef _WIN32
    HANDLE th[16] = {0};
    for (int t = 1; t < nt; t++) {
        th[t] = CreateThread(NULL, 0, AutoParWinWorker, &ctxs[t], 0, NULL);
    }
    ctxs[0].partial_result = ctxs[0].slice_fn(ctxs[0].start, ctxs[0].end, ctxs[0].userdata);
    for (int t = 1; t < nt; t++) {
        if (th[t]) {
            WaitForSingleObject(th[t], INFINITE);
            CloseHandle(th[t]);
        } else {
            ctxs[t].partial_result = ctxs[t].slice_fn(ctxs[t].start, ctxs[t].end, ctxs[t].userdata);
        }
    }
#else
    pthread_t th[16];
    int ok_th[16] = {0};
    for (int t = 1; t < nt; t++) {
        if (pthread_create(&th[t], NULL, AutoParPosixWorker, &ctxs[t]) == 0) ok_th[t] = 1;
    }
    ctxs[0].partial_result = ctxs[0].slice_fn(ctxs[0].start, ctxs[0].end, ctxs[0].userdata);
    for (int t = 1; t < nt; t++) {
        if (ok_th[t]) pthread_join(th[t], NULL);
        else ctxs[t].partial_result = ctxs[t].slice_fn(ctxs[t].start, ctxs[t].end, ctxs[t].userdata);
    }
#endif

    double total = 0.0;
    for (int t = 0; t < nt; t++) total += ctxs[t].partial_result;
    if (out_total_reduce) *out_total_reduce = total;
    return nt;
}

typedef struct {
    MIROp op;
    int dst;
    int lhs;
    int rhs;
    int64_t ival;
} ParOp;

typedef struct {
    int i_vreg;
    int acc_vreg;
    int next_i_vreg;
    int next_acc_vreg;
    int n_vreg;
    int64_t init_i;
    int64_t init_acc;
    int64_t step_i;
    int max_vreg;
    int init_cnt;
    ParOp init_ops[64];
    int body_cnt;
    ParOp body_ops[128];
} AksAutoParPlan;

static int IsPureIntParOp(MIROp op) {
    switch (op) {
    case MIR_CONST_INT: case MIR_CONST_BOOL: case MIR_CAST:
    case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD:
    case MIR_SHL: case MIR_SHR: case MIR_AND: case MIR_OR: case MIR_XOR:
    case MIR_NEG: case MIR_BITNOT:
    case MIR_EQ: case MIR_NEQ: case MIR_LT: case MIR_LTE: case MIR_GT: case MIR_GTE:
        return 1;
    default:
        return 0;
    }
}

static int64_t EvalParOp(const ParOp *op, const int64_t *regs, int64_t cur_i, int64_t n) {
    int64_t l = (op->lhs >= 0 && op->lhs < 256) ? regs[op->lhs] : 0;
    int64_t r = (op->rhs >= 0 && op->rhs < 256) ? regs[op->rhs] : 0;
    switch (op->op) {
    case MIR_LOAD:       return (op->ival == 1) ? cur_i : ((op->ival == 2) ? 0 : n);
    case MIR_CONST_INT:  return op->ival;
    case MIR_CONST_BOOL: return op->ival ? 1 : 0;
    case MIR_CAST:       return l;
    case MIR_NEG:        return (int64_t)(0ULL - (uint64_t)l);
    case MIR_BITNOT:     return ~l;
    case MIR_ADD:        return (int64_t)((uint64_t)l + (uint64_t)r);
    case MIR_SUB:        return (int64_t)((uint64_t)l - (uint64_t)r);
    case MIR_MUL:        return (int64_t)((uint64_t)l * (uint64_t)r);
    case MIR_DIV:        return (r != 0) ? (l / r) : 0;
    case MIR_MOD:        return (r != 0) ? (l % r) : 0;
    case MIR_SHL:        return (r >= 0 && r < 63) ? (int64_t)((uint64_t)l << r) : 0;
    case MIR_SHR:        return (r >= 0 && r < 63) ? (l >> r) : 0;
    case MIR_AND:        return l & r;
    case MIR_OR:         return l | r;
    case MIR_XOR:        return l ^ r;
    case MIR_EQ:         return l == r;
    case MIR_NEQ:        return l != r;
    case MIR_LT:         return l < r;
    case MIR_LTE:        return l <= r;
    case MIR_GT:         return l > r;
    case MIR_GTE:        return l >= r;
    default:             return 0;
    }
}

static void FillParInitOps(AksAutoParPlan *plan, const MIRFunc *fn, int pre_bb,
                           int nv, int param_slot) {
    for (int pb = 0; pb <= pre_bb && pb < fn->block_count; pb++) {
        const MIRBlock *pblk = &fn->blocks[pb];
        for (int k = 0; k < pblk->inst_count && plan->init_cnt < 64; k++) {
            const MIRInst *pi = &pblk->insts[k];
            if (pi->op == MIR_NOP || pi->dst < 0 || pi->dst >= nv) continue;
            if (IsPureIntParOp(pi->op)) {
                plan->init_ops[plan->init_cnt++] = (ParOp){ pi->op, pi->dst, pi->lhs, pi->rhs, pi->ival };
            } else if (pi->op == MIR_LOAD && pi->lhs == param_slot) {
                plan->init_ops[plan->init_cnt++] = (ParOp){ MIR_LOAD, pi->dst, -1, -1, 3 };
            }
        }
    }
}

void *AksAutoParTryBuildPlan(const MIRModule *m, const char *fn_name) {
    const MIRFunc *fn = FindParFn(m, fn_name);
    if (!fn || fn->param_count != 1 || fn->next_vreg <= 0 || fn->next_vreg > 256 ||
        fn->block_count < 3) {
        return NULL;
    }

    int nv = fn->next_vreg;
    const MIRInst *defs[256];
    memset((void *)defs, 0, sizeof(defs));
    int param_slot = -1;
    for (int l = 0; l < fn->local_count; l++) {
        if (fn->locals[l].is_param) { param_slot = fn->locals[l].alloca_val; break; }
    }
    if (param_slot < 0) return NULL;
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
                defs[in->dst] = in;
            }
        }
    }

    for (int b = 1; b < fn->block_count; b++) {
        const MIRBlock *hdr = &fn->blocks[b];
        if (hdr->pred_count != 2 || hdr->inst_count < 2) continue;
        const MIRInst *term = NULL;
        for (int k = hdr->inst_count - 1; k >= 0; k--) {
            if (hdr->insts[k].op != MIR_NOP) { term = &hdr->insts[k]; break; }
        }
        if (!term || term->op != MIR_CONDBR || term->cond < 0 || term->cond >= nv) continue;
        const MIRInst *cmp = defs[term->cond];
        if (!cmp || cmp->op != MIR_LT || cmp->rhs < 0 || cmp->rhs >= nv ||
            cmp->lhs < 0 || cmp->lhs >= nv) continue;
        int n_vreg = cmp->rhs;
        int rhs_is_param = (n_vreg == param_slot) ||
                           (defs[n_vreg] && defs[n_vreg]->op == MIR_LOAD && defs[n_vreg]->lhs == param_slot);
        if (!rhs_is_param) continue;
        int i_vreg = cmp->lhs;
        int body_bb = term->target_bb;
        int exit_bb = term->else_bb;
        if (body_bb < 0 || body_bb >= fn->block_count ||
            exit_bb < 0 || exit_bb >= fn->block_count) continue;
        const MIRBlock *bb_body = &fn->blocks[body_bb];
        const MIRBlock *bb_exit = &fn->blocks[exit_bb];
        const MIRInst *bterm = NULL;
        for (int k = bb_body->inst_count - 1; k >= 0; k--) {
            if (bb_body->insts[k].op != MIR_NOP) { bterm = &bb_body->insts[k]; break; }
        }
        if (!bterm || bterm->op != MIR_BR || bterm->target_bb != b) continue;

        /* Exit block must load (if slot-based) and MIR_RET */
        const MIRInst *exit_ret = NULL;
        int exit_pure = 1;
        for (int k = 0; k < bb_exit->inst_count; k++) {
            const MIRInst *ei = &bb_exit->insts[k];
            if (ei->op == MIR_NOP || ei->op == MIR_LOAD) continue;
            if (ei->op == MIR_RET && !exit_ret) { exit_ret = ei; continue; }
            exit_pure = 0;
            break;
        }
        int ret_v = exit_ret ? ((exit_ret->lhs >= 0) ? exit_ret->lhs : exit_ret->val) : -1;
        if (!exit_pure || !exit_ret || ret_v < 0 || ret_v >= nv) continue;

        const MIRInst *phi_i = NULL, *phi_acc = NULL;
        int phi_cnt = 0;
        for (int k = 0; k < hdr->inst_count; k++) {
            if (hdr->insts[k].op != MIR_PHI) continue;
            phi_cnt++;
            if (hdr->insts[k].dst == i_vreg) phi_i = &hdr->insts[k];
            else if (hdr->insts[k].dst == ret_v) phi_acc = &hdr->insts[k];
            else { phi_cnt = 99; break; }
        }

        int pre_slot = (hdr->preds[0] == body_bb) ? 1 : 0;
        int back_slot = 1 - pre_slot;
        int pre_bb = hdr->preds[pre_slot];
        if (pre_bb < 0 || pre_bb >= fn->block_count) continue;

        if (phi_cnt == 2 && phi_i && phi_acc && phi_i->argc == 2 && phi_acc->argc == 2) {
            int acc_vreg = ret_v;
            int init_iv = phi_i->args[pre_slot];
            int next_iv = phi_i->args[back_slot];
            int init_av = phi_acc->args[pre_slot];
            int next_av = phi_acc->args[back_slot];
            if (init_iv < 0 || init_iv >= nv || !defs[init_iv] || defs[init_iv]->op != MIR_CONST_INT) continue;
            if (init_av < 0 || init_av >= nv || !defs[init_av] || defs[init_av]->op != MIR_CONST_INT) continue;
            if (next_iv < 0 || next_iv >= nv || !defs[next_iv] || defs[next_iv]->op != MIR_ADD) continue;
            const MIRInst *step_add = defs[next_iv];
            int step_cv = (step_add->lhs == i_vreg) ? step_add->rhs : ((step_add->rhs == i_vreg) ? step_add->lhs : -1);
            if (step_cv < 0 || step_cv >= nv || !defs[step_cv] || defs[step_cv]->op != MIR_CONST_INT ||
                defs[step_cv]->ival <= 0) continue;

            int pure_ok = 1;
            int lin_acc[256];
            memset(lin_acc, 0, sizeof(lin_acc));
            lin_acc[acc_vreg] = 1;
            int body_cnt = 0;
            for (int k = 0; k < bb_body->inst_count && &bb_body->insts[k] != bterm; k++) {
                const MIRInst *bi = &bb_body->insts[k];
                if (bi->op == MIR_NOP) continue;
                if (!IsPureIntParOp(bi->op) || body_cnt >= 128) { pure_ok = 0; break; }
                int ul = (bi->lhs >= 0 && bi->lhs < nv) ? lin_acc[bi->lhs] : 0;
                int ur = (bi->rhs >= 0 && bi->rhs < nv) ? lin_acc[bi->rhs] : 0;
                if ((ul || ur) && bi->dst >= 0 && bi->dst < nv) {
                    if (bi->op == MIR_ADD && !(ul && ur)) lin_acc[bi->dst] = 1;
                    else { pure_ok = 0; break; }
                }
                body_cnt++;
            }
            if (!pure_ok || !lin_acc[next_av]) continue;

            AksAutoParPlan *plan = (AksAutoParPlan *)calloc(1, sizeof(AksAutoParPlan));
            if (!plan) return NULL;
            plan->i_vreg = i_vreg;
            plan->acc_vreg = acc_vreg;
            plan->next_i_vreg = next_iv;
            plan->next_acc_vreg = next_av;
            plan->n_vreg = n_vreg;
            plan->init_i = defs[init_iv]->ival;
            plan->init_acc = defs[init_av]->ival;
            plan->step_i = defs[step_cv]->ival;
            plan->max_vreg = nv;

            FillParInitOps(plan, fn, pre_bb, nv, param_slot);
            for (int k = 0; k < bb_body->inst_count && &bb_body->insts[k] != bterm; k++) {
                const MIRInst *bi = &bb_body->insts[k];
                if (bi->op == MIR_NOP) continue;
                plan->body_ops[plan->body_cnt++] = (ParOp){ bi->op, bi->dst, bi->lhs, bi->rhs, bi->ival };
            }
            return plan;
        } else if (phi_cnt == 0) {
            /* Pre-PHI alloca/load/store while(i < n) reduction pattern */
            if (!defs[i_vreg] || defs[i_vreg]->op != MIR_LOAD) continue;
            if (!defs[ret_v] || defs[ret_v]->op != MIR_LOAD) continue;
            int i_slot = defs[i_vreg]->lhs;
            int acc_slot = defs[ret_v]->lhs;
            if (i_slot < 0 || acc_slot < 0 || i_slot == acc_slot ||
                i_slot == param_slot || acc_slot == param_slot) continue;

            int init_iv = -1, init_av = -1;
            for (int pb = 0; pb <= pre_bb && pb < fn->block_count; pb++) {
                const MIRBlock *pblk = &fn->blocks[pb];
                for (int k = 0; k < pblk->inst_count; k++) {
                    const MIRInst *pi = &pblk->insts[k];
                    if (pi->op == MIR_STORE && pi->lhs == i_slot) init_iv = pi->rhs;
                    if (pi->op == MIR_STORE && pi->lhs == acc_slot) init_av = pi->rhs;
                }
            }
            if (init_iv < 0 || init_iv >= nv || !defs[init_iv] || defs[init_iv]->op != MIR_CONST_INT) continue;
            if (init_av < 0 || init_av >= nv || !defs[init_av] || defs[init_av]->op != MIR_CONST_INT) continue;

            int next_iv = -1, next_av = -1;
            int pure_ok = 1;
            int lin_acc[256];
            memset(lin_acc, 0, sizeof(lin_acc));
            int body_cnt = 0;
            for (int k = 0; k < bb_body->inst_count && &bb_body->insts[k] != bterm; k++) {
                const MIRInst *bi = &bb_body->insts[k];
                if (bi->op == MIR_NOP) continue;
                if (bi->op == MIR_STORE) {
                    if (bi->lhs == i_slot) { next_iv = bi->rhs; continue; }
                    if (bi->lhs == acc_slot) { next_av = bi->rhs; continue; }
                    pure_ok = 0; break;
                }
                if (bi->op == MIR_LOAD) {
                    if (bi->lhs != i_slot && bi->lhs != acc_slot && bi->lhs != param_slot) { pure_ok = 0; break; }
                    if (bi->lhs == acc_slot && bi->dst >= 0 && bi->dst < nv) lin_acc[bi->dst] = 1;
                    body_cnt++;
                    continue;
                }
                if (!IsPureIntParOp(bi->op) || body_cnt >= 128) { pure_ok = 0; break; }
                int ul = (bi->lhs >= 0 && bi->lhs < nv) ? lin_acc[bi->lhs] : 0;
                int ur = (bi->rhs >= 0 && bi->rhs < nv) ? lin_acc[bi->rhs] : 0;
                if ((ul || ur) && bi->dst >= 0 && bi->dst < nv) {
                    if (bi->op == MIR_ADD && !(ul && ur)) lin_acc[bi->dst] = 1;
                    else { pure_ok = 0; break; }
                }
                body_cnt++;
            }
            if (!pure_ok || next_iv < 0 || next_iv >= nv || next_av < 0 || next_av >= nv || !lin_acc[next_av]) continue;
            if (!defs[next_iv] || defs[next_iv]->op != MIR_ADD) continue;
            const MIRInst *step_add = defs[next_iv];
            int step_lhs_is_i = (step_add->lhs >= 0 && step_add->lhs < nv &&
                                 defs[step_add->lhs] && defs[step_add->lhs]->op == MIR_LOAD &&
                                 defs[step_add->lhs]->lhs == i_slot);
            int step_rhs_is_i = (step_add->rhs >= 0 && step_add->rhs < nv &&
                                 defs[step_add->rhs] && defs[step_add->rhs]->op == MIR_LOAD &&
                                 defs[step_add->rhs]->lhs == i_slot);
            int step_cv = step_lhs_is_i ? step_add->rhs : (step_rhs_is_i ? step_add->lhs : -1);
            if (step_cv < 0 || step_cv >= nv || !defs[step_cv] || defs[step_cv]->op != MIR_CONST_INT ||
                defs[step_cv]->ival <= 0) continue;

            AksAutoParPlan *plan = (AksAutoParPlan *)calloc(1, sizeof(AksAutoParPlan));
            if (!plan) return NULL;
            plan->i_vreg = -1;
            plan->acc_vreg = -1;
            plan->next_i_vreg = next_iv;
            plan->next_acc_vreg = next_av;
            plan->n_vreg = n_vreg;
            plan->init_i = defs[init_iv]->ival;
            plan->init_acc = defs[init_av]->ival;
            plan->step_i = defs[step_cv]->ival;
            plan->max_vreg = nv;

            FillParInitOps(plan, fn, pre_bb, nv, param_slot);
            for (int k = 0; k < bb_body->inst_count && &bb_body->insts[k] != bterm; k++) {
                const MIRInst *bi = &bb_body->insts[k];
                if (bi->op == MIR_NOP || bi->op == MIR_STORE) continue;
                if (bi->op == MIR_LOAD) {
                    int64_t tag = (bi->lhs == i_slot) ? 1 : ((bi->lhs == acc_slot) ? 2 : 3);
                    plan->body_ops[plan->body_cnt++] = (ParOp){ MIR_LOAD, bi->dst, -1, -1, tag };
                } else {
                    plan->body_ops[plan->body_cnt++] = (ParOp){ bi->op, bi->dst, bi->lhs, bi->rhs, bi->ival };
                }
            }
            return plan;
        }
    }
    return NULL;
}

void *AksAutoParClonePlan(const void *plan_ptr) {
    if (!plan_ptr) return NULL;
    AksAutoParPlan *copy = (AksAutoParPlan *)malloc(sizeof(AksAutoParPlan));
    if (copy) memcpy(copy, plan_ptr, sizeof(AksAutoParPlan));
    return copy;
}

void AksAutoParFreePlan(void *plan_ptr) {
    free(plan_ptr);
}

typedef struct {
    const AksAutoParPlan *plan;
    int64_t n;
    int64_t base_regs[256];
    int nt;
    int64_t iters;
} ParExecCtx;

typedef struct {
    const ParExecCtx *exec;
    int64_t start_it;
    int64_t end_it;
    int64_t partial;
} ParSliceCtx;

static void RunParSliceRange(ParSliceCtx *sc) {
    const AksAutoParPlan *p = sc->exec->plan;
    int64_t regs[256];
    memcpy(regs, sc->exec->base_regs, sizeof(regs));
    uint64_t acc = 0;
    int64_t cur_i = p->init_i + sc->start_it * p->step_i;
    for (int64_t it = sc->start_it; it < sc->end_it; it++, cur_i += p->step_i) {
        if (p->i_vreg >= 0 && p->i_vreg < 256) regs[p->i_vreg] = cur_i;
        if (p->acc_vreg >= 0 && p->acc_vreg < 256) regs[p->acc_vreg] = 0;
        for (int k = 0; k < p->body_cnt; k++) {
            const ParOp *op = &p->body_ops[k];
            if (op->dst >= 0 && op->dst < 256) regs[op->dst] = EvalParOp(op, regs, cur_i, sc->exec->n);
        }
        acc += (uint64_t)regs[p->next_acc_vreg];
    }
    sc->partial = (int64_t)acc;
}

#ifdef _WIN32
static DWORD WINAPI ParWinExec(LPVOID arg) { RunParSliceRange((ParSliceCtx *)arg); return 0; }
#else
static void *ParPosixExec(void *arg) { RunParSliceRange((ParSliceCtx *)arg); return NULL; }
#endif

int64_t AksAutoParPlanTripCount(const void *plan_ptr, int64_t n) {
    const AksAutoParPlan *p = (const AksAutoParPlan *)plan_ptr;
    if (!p || n <= p->init_i || p->step_i <= 0) return 0;
    return (n - p->init_i + p->step_i - 1) / p->step_i;
}

int AksAutoParExecutePlanSliceI64(const void *plan_ptr, int64_t n,
                                  int64_t start_it, int64_t end_it,
                                  int requested_threads, int include_init_acc,
                                  int64_t *out_total) {
    const AksAutoParPlan *p = (const AksAutoParPlan *)plan_ptr;
    if (!p || !out_total) return 0;
    int64_t total_iters = AksAutoParPlanTripCount(plan_ptr, n);
    if (start_it < 0) start_it = 0;
    if (end_it > total_iters) end_it = total_iters;
    if (end_it <= start_it) {
        *out_total = include_init_acc ? p->init_acc : 0;
        return 1;
    }
    int64_t iters = end_it - start_it;
    ParExecCtx exec;
    memset(&exec, 0, sizeof(exec));
    exec.plan = p;
    exec.n = n;
    exec.iters = total_iters;
    exec.base_regs[p->n_vreg] = n;
    for (int k = 0; k < p->init_cnt; k++) {
        if (p->init_ops[k].dst >= 0 && p->init_ops[k].dst < 256) {
            exec.base_regs[p->init_ops[k].dst] = EvalParOp(&p->init_ops[k], exec.base_regs, p->init_i, n);
        }
    }

    int nt = (requested_threads > 0) ? requested_threads : ((iters >= 4096) ? AksAutoParDetectThreads() : 1);
    if (nt > 16) nt = 16;
    if (nt < 1) nt = 1;
    if (iters < (int64_t)nt) nt = (int)iters;

    ParSliceCtx slices[16];
    int64_t chunk = iters / nt;
    int64_t rem = iters % nt;
    int64_t cur = start_it;
    for (int t = 0; t < nt; t++) {
        int64_t sz = chunk + (t < rem ? 1 : 0);
        slices[t].exec = &exec;
        slices[t].start_it = cur;
        slices[t].end_it = cur + sz;
        slices[t].partial = 0;
        cur += sz;
    }

    if (nt > 1) {
#ifdef _WIN32
        HANDLE th[16] = {0};
        for (int t = 1; t < nt; t++) th[t] = CreateThread(NULL, 0, ParWinExec, &slices[t], 0, NULL);
        RunParSliceRange(&slices[0]);
        for (int t = 1; t < nt; t++) {
            if (th[t]) { WaitForSingleObject(th[t], INFINITE); CloseHandle(th[t]); }
            else RunParSliceRange(&slices[t]);
        }
#else
        pthread_t th[16];
        int ok[16] = {0};
        for (int t = 1; t < nt; t++) {
            if (pthread_create(&th[t], NULL, ParPosixExec, &slices[t]) == 0) ok[t] = 1;
        }
        RunParSliceRange(&slices[0]);
        for (int t = 1; t < nt; t++) {
            if (ok[t]) pthread_join(th[t], NULL);
            else RunParSliceRange(&slices[t]);
        }
#endif
    } else {
        RunParSliceRange(&slices[0]);
    }

    uint64_t total = include_init_acc ? (uint64_t)p->init_acc : 0ULL;
    for (int t = 0; t < nt; t++) total += (uint64_t)slices[t].partial;
    *out_total = (int64_t)total;
    return 1;
}

int AksAutoParExecutePlanI64(const void *plan_ptr, int64_t n, int64_t *out_total) {
    int64_t total_iters = AksAutoParPlanTripCount(plan_ptr, n);
    return AksAutoParExecutePlanSliceI64(plan_ptr, n, 0, total_iters, 0, 1, out_total);
}
