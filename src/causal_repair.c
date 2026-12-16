// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "causal_repair.h"
#include "aksmir.h"
#include "ast.h"
#include "parser.h"
#include "mir_telescope.h"
#include "mir_pcc_ct.h"
#include "cap_sandbox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int ok;
    int trapped_div0;
    int trap_bb;
    int trap_inst;
    int trap_rhs_vreg;
    int64_t result_i64;
    uint32_t bb_mask;
} CausalTrace;

/* Instrumented concrete MIR evaluator recording basic-block spectrum & exact div/mod trap site */
static void TraceEvalMirFunc(const MIRFunc *fn, int64_t arg0, CausalTrace *tr) {
    memset(tr, 0, sizeof(*tr));
    tr->trap_bb = -1;
    tr->trap_inst = -1;
    tr->trap_rhs_vreg = -1;
    if (!fn || fn->block_count <= 0) return;

    int nv = fn->next_vreg > 0 ? fn->next_vreg : 16;
    if (nv > 8192) nv = 8192;
    int64_t *regs = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
    int64_t *slots = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
    if (!regs || !slots) { free(regs); free(slots); return; }

    /* Bind parameter vregs */
    for (int l = 0; l < fn->local_count && l < fn->param_count; l++) {
        if (l == 0) {
            regs[l] = arg0;
            if (fn->locals[l].alloca_val >= 0 && fn->locals[l].alloca_val < nv) {
                slots[fn->locals[l].alloca_val] = arg0;
            }
        }
    }
    if (fn->param_count > 0 && nv > 0 && regs[0] == 0) regs[0] = arg0;

    int bb_idx = 0, prev_bb = -1;
    int steps = 0;
    while (bb_idx >= 0 && bb_idx < fn->block_count && steps < 200000) {
        if (bb_idx < 32) tr->bb_mask |= (1u << bb_idx);
        const MIRBlock *bb = &fn->blocks[bb_idx];
        int jumped = 0;
        for (int i = 0; i < bb->inst_count && steps < 200000; i++, steps++) {
            const MIRInst *in = &bb->insts[i];
            int d = (in->dst >= 0 && in->dst < nv) ? in->dst : -1;
            int64_t lv = (in->lhs >= 0 && in->lhs < nv) ? regs[in->lhs] : 0;
            int64_t rv = (in->rhs >= 0 && in->rhs < nv) ? regs[in->rhs] : 0;
            switch (in->op) {
                case MIR_NOP: break;
                case MIR_PHI: {
                    if (d >= 0 && in->argc > 0 && in->args) {
                        int pi = 0;
                        for (int p = 0; p < bb->pred_count; p++) {
                            if (bb->preds[p] == prev_bb) { pi = p; break; }
                        }
                        int av = (pi < in->argc) ? in->args[pi] : in->args[0];
                        regs[d] = (av >= 0 && av < nv) ? regs[av] : 0;
                    }
                    break;
                }
                case MIR_CONST_INT:
                case MIR_CONST_BOOL:
                    if (d >= 0) regs[d] = in->ival;
                    break;
                case MIR_ALLOCA:
                    if (d >= 0) regs[d] = d;
                    break;
                case MIR_LOAD:
                    if (d >= 0 && in->lhs >= 0 && in->lhs < nv) regs[d] = slots[in->lhs];
                    break;
                case MIR_STORE:
                    if (in->lhs >= 0 && in->lhs < nv) slots[in->lhs] = rv;
                    break;
                case MIR_ADD: if (d >= 0) regs[d] = lv + rv; break;
                case MIR_SUB: if (d >= 0) regs[d] = lv - rv; break;
                case MIR_MUL: if (d >= 0) regs[d] = lv * rv; break;
                case MIR_DIV:
                    if (rv == 0) {
                        tr->trapped_div0 = 1;
                        tr->trap_bb = bb_idx;
                        tr->trap_inst = i;
                        tr->trap_rhs_vreg = in->rhs;
                        free(regs); free(slots);
                        return;
                    }
                    if (d >= 0) regs[d] = lv / rv;
                    break;
                case MIR_MOD:
                    if (rv == 0) {
                        tr->trapped_div0 = 1;
                        tr->trap_bb = bb_idx;
                        tr->trap_inst = i;
                        tr->trap_rhs_vreg = in->rhs;
                        free(regs); free(slots);
                        return;
                    }
                    if (d >= 0) regs[d] = lv % rv;
                    break;
                case MIR_NEG:    if (d >= 0) regs[d] = -lv; break;
                case MIR_NOT:    if (d >= 0) regs[d] = !lv; break;
                case MIR_BITNOT: if (d >= 0) regs[d] = ~lv; break;
                case MIR_SHL:    if (d >= 0) regs[d] = lv << (rv & 63); break;
                case MIR_SHR:    if (d >= 0) regs[d] = lv >> (rv & 63); break;
                case MIR_AND:    if (d >= 0) regs[d] = lv & rv; break;
                case MIR_OR:     if (d >= 0) regs[d] = lv | rv; break;
                case MIR_XOR:    if (d >= 0) regs[d] = lv ^ rv; break;
                case MIR_EQ:     if (d >= 0) regs[d] = (lv == rv); break;
                case MIR_NEQ:    if (d >= 0) regs[d] = (lv != rv); break;
                case MIR_LT:     if (d >= 0) regs[d] = (lv < rv); break;
                case MIR_GT:     if (d >= 0) regs[d] = (lv > rv); break;
                case MIR_LTE:    if (d >= 0) regs[d] = (lv <= rv); break;
                case MIR_GTE:    if (d >= 0) regs[d] = (lv >= rv); break;
                case MIR_CAST:   if (d >= 0) regs[d] = lv; break;
                case MIR_BR:
                    prev_bb = bb_idx;
                    bb_idx = in->target_bb;
                    jumped = 1;
                    break;
                case MIR_CONDBR: {
                    int64_t cv = (in->cond >= 0 && in->cond < nv) ? regs[in->cond] : 0;
                    prev_bb = bb_idx;
                    bb_idx = cv ? in->target_bb : in->else_bb;
                    jumped = 1;
                    break;
                }
                case MIR_RET:
                    tr->ok = 1;
                    tr->result_i64 = lv;
                    free(regs); free(slots);
                    return;
                default:
                    break;
            }
            if (jumped) break;
        }
        if (!jumped) { prev_bb = bb_idx; bb_idx++; }
    }

    free(regs);
    free(slots);
}

static void AppendMirInst(MIRBlock *bb, MIRInst inst) {
    if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (!ni) return;
        bb->insts = ni;
        bb->inst_cap = nc;
    }
    bb->insts[bb->inst_count++] = inst;
}

static int AddEmptyBlock(MIRFunc *fn, const char *label) {
    if (fn->block_count >= fn->block_cap) {
        int nc = fn->block_cap ? fn->block_cap * 2 : 8;
        MIRBlock *nb = (MIRBlock *)realloc(fn->blocks, (size_t)nc * sizeof(MIRBlock));
        if (!nb) return -1;
        memset(nb + fn->block_cap, 0, (size_t)(nc - fn->block_cap) * sizeof(MIRBlock));
        fn->blocks = nb;
        fn->block_cap = nc;
    }
    int idx = fn->block_count++;
    MIRBlock *b = &fn->blocks[idx];
    memset(b, 0, sizeof(*b));
    b->id = idx;
    snprintf(b->label, sizeof(b->label), "%s", label);
    return idx;
}

/* Splits fault_bb right at fault_inst into:
 *   fault_bb:      [0..fault_inst-1] + zero_check (div_v == 0) + condbr(guard_bb, cont_bb)
 *   guard_bb:      ret safe_fallback
 *   cont_bb:       [fault_inst..end]
 */
static int PatchMirZeroGuardAt(MIRFunc *fn, int fault_bb, int fault_inst,
                               int div_rhs_vreg, int64_t safe_fallback) {
    if (!fn || fault_bb < 0 || fault_bb >= fn->block_count) return 0;
    MIRBlock *src_b = &fn->blocks[fault_bb];
    if (fault_inst < 0 || fault_inst >= src_b->inst_count) return 0;

    /* Copy tail instructions before reallocating fn->blocks */
    int tail_cnt = src_b->inst_count - fault_inst;
    MIRInst *tail = (MIRInst *)malloc((size_t)tail_cnt * sizeof(MIRInst));
    if (!tail) return 0;
    memcpy(tail, &src_b->insts[fault_inst], (size_t)tail_cnt * sizeof(MIRInst));

    int guard_bb = AddEmptyBlock(fn, "causal_guard");
    int cont_bb = AddEmptyBlock(fn, "causal_cont");
    if (guard_bb < 0 || cont_bb < 0) { free(tail); return 0; }

    src_b = &fn->blocks[fault_bb];
    src_b->inst_count = fault_inst;

    int zero_v = fn->next_vreg++;
    int cond_v = fn->next_vreg++;
    int safe_v = fn->next_vreg++;

    MIRInst c0 = {0};
    c0.op = MIR_CONST_INT; c0.dst = zero_v; c0.ty = MIRMkTy(MIR_TY_I64); c0.ival = 0;
    AppendMirInst(src_b, c0);

    MIRInst cmp = {0};
    cmp.op = MIR_EQ; cmp.dst = cond_v; cmp.ty = MIRMkTy(MIR_TY_I1);
    cmp.lhs = div_rhs_vreg; cmp.rhs = zero_v;
    AppendMirInst(src_b, cmp);

    MIRInst cbr = {0};
    cbr.op = MIR_CONDBR; cbr.dst = -1; cbr.cond = cond_v;
    cbr.target_bb = guard_bb; cbr.else_bb = cont_bb;
    AppendMirInst(src_b, cbr);

    MIRBlock *gb = &fn->blocks[guard_bb];
    MIRInst csafe = {0};
    csafe.op = MIR_CONST_INT; csafe.dst = safe_v; csafe.ty = MIRMkTy(MIR_TY_I64); csafe.ival = safe_fallback;
    AppendMirInst(gb, csafe);
    MIRInst retg = {0};
    retg.op = MIR_RET; retg.dst = -1; retg.lhs = safe_v; retg.ty = MIRMkTy(MIR_TY_I64);
    AppendMirInst(gb, retg);

    MIRBlock *cb = &fn->blocks[cont_bb];
    for (int i = 0; i < tail_cnt; i++) AppendMirInst(cb, tail[i]);
    if (src_b->succ_count > 0 && src_b->succs) {
        int *cs = (int *)malloc((size_t)src_b->succ_count * sizeof(int));
        if (cs) {
            memcpy(cs, src_b->succs, (size_t)src_b->succ_count * sizeof(int));
            cb->succs = cs;
            cb->succ_count = src_b->succ_count;
        }
    }
    int *ss = (int *)realloc(src_b->succs, 2 * sizeof(int));
    if (ss) {
        src_b->succs = ss;
        src_b->succ_count = 2;
        src_b->succs[0] = guard_bb;
        src_b->succs[1] = cont_bb;
    } else {
        src_b->succ_count = 0;
    }
    free(tail);
    return 1;
}

int AksCausalDiagnoseAndPatch(const char *src, const char *fn_name,
                              const int64_t *pass_args, int pass_count,
                              const int64_t *fail_args, int fail_count,
                              int64_t safe_fallback,
                              AksCausalRepairReport *report_out) {
    AksCausalRepairReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.fault_bb = -1;
    rep.fault_inst = -1;
    if (!src || !fn_name || pass_count <= 0 || fail_count <= 0 || !pass_args || !fail_args) {
        snprintf(rep.root_cause, sizeof(rep.root_cause), "invalid causal repair arguments");
        if (report_out) *report_out = rep;
        return 0;
    }

    int perr = 0;
    Node *prog = Parse(src, &perr);
    MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    if (prog) NodeFree(prog);
    if (!mir) {
        snprintf(rep.root_cause, sizeof(rep.root_cause), "parse/MIR lowering failed");
        if (report_out) *report_out = rep;
        return 0;
    }
    MIRPromoteMemToReg(mir);
    MIRInsertPhis(mir);

    MIRFunc *fn = NULL;
    for (int f = 0; f < mir->func_count; f++) {
        if (mir->funcs[f].name && strcmp(mir->funcs[f].name, fn_name) == 0) {
            fn = &mir->funcs[f];
            break;
        }
    }
    if (!fn) {
        MIRFreeModule(mir);
        snprintf(rep.root_cause, sizeof(rep.root_cause), "target function not found");
        if (report_out) *report_out = rep;
        return 0;
    }

    int64_t *orig_pass_out = (int64_t *)calloc((size_t)pass_count, sizeof(int64_t));
    for (int i = 0; i < pass_count; i++) {
        CausalTrace pt;
        TraceEvalMirFunc(fn, pass_args[i], &pt);
        if (!pt.ok || pt.trapped_div0) {
            free(orig_pass_out);
            MIRFreeModule(mir);
            snprintf(rep.root_cause, sizeof(rep.root_cause), "passing baseline input unexpectedly failed");
            if (report_out) *report_out = rep;
            return 0;
        }
        orig_pass_out[i] = pt.result_i64;
    }

    int trap_bb = -1, trap_inst = -1, trap_rhs = -1;
    int all_trapped = 1;
    for (int i = 0; i < fail_count; i++) {
        CausalTrace ft;
        TraceEvalMirFunc(fn, fail_args[i], &ft);
        if (!ft.trapped_div0) { all_trapped = 0; break; }
        if (trap_bb < 0) {
            trap_bb = ft.trap_bb;
            trap_inst = ft.trap_inst;
            trap_rhs = ft.trap_rhs_vreg;
        } else if (trap_bb != ft.trap_bb || trap_inst != ft.trap_inst) {
            all_trapped = 0; break;
        }
    }

    if (!all_trapped || trap_bb < 0 || trap_inst < 0 || trap_rhs < 0) {
        free(orig_pass_out);
        MIRFreeModule(mir);
        snprintf(rep.root_cause, sizeof(rep.root_cause), "unable to isolate single deterministic trap site");
        if (report_out) *report_out = rep;
        return 0;
    }

    rep.localized = 1;
    rep.fault_bb = trap_bb;
    rep.fault_inst = trap_inst;
    snprintf(rep.root_cause, sizeof(rep.root_cause),
             "div/mod zero trap at bb%d inst#%d on vreg %%%d across %d failing trace(s)",
             trap_bb, trap_inst, trap_rhs, fail_count);

    if (!PatchMirZeroGuardAt(fn, trap_bb, trap_inst, trap_rhs, safe_fallback)) {
        free(orig_pass_out);
        MIRFreeModule(mir);
        if (report_out) *report_out = rep;
        return 0;
    }

    /* Regression check: verify ALL historical passing traces produce exact same result */
    int reg = 0;
    for (int i = 0; i < pass_count; i++) {
        CausalTrace pt;
        TraceEvalMirFunc(fn, pass_args[i], &pt);
        if (!pt.ok || pt.trapped_div0 || pt.result_i64 != orig_pass_out[i]) {
            reg++;
        } else {
            rep.passing_checked++;
        }
    }
    free(orig_pass_out);

    /* Healing check: verify ALL failing traces now return safe_fallback cleanly */
    int healed = 0;
    for (int i = 0; i < fail_count; i++) {
        CausalTrace ft;
        TraceEvalMirFunc(fn, fail_args[i], &ft);
        if (ft.ok && !ft.trapped_div0 && ft.result_i64 == safe_fallback) {
            healed++;
        }
    }
    rep.regressions = reg;
    rep.failing_healed = healed;
    rep.repaired = (reg == 0 && healed == fail_count) ? 1 : 0;

    /* Run static MIR safety verifier + Ed25519 AKSPCC01 proof certification on patched module */
    AksMirSafetyReport srep = {0};
    rep.safety_verified = AksMirVerifySafetyGate(mir, NULL, 0, &srep);

    uint8_t *cert = NULL; size_t clen = 0;
    AksPccReport pcc = {0};
    if (rep.safety_verified && AksPccCertifyModule(mir, &cert, &clen, &pcc)) {
        AksPccReport vr = {0};
        rep.pcc_certified = AksPccVerifyCertificate(mir, cert, clen, &vr);
        for (int i = 0; i < 16; i++) {
            snprintf(rep.cert_digest_hex + i * 2, 3, "%02x", pcc.mir_digest[i]);
        }
        rep.cert_digest_hex[32] = '\0';
        free(cert);
    }

    MIRFreeModule(mir);
    if (report_out) *report_out = rep;
    return rep.localized && rep.repaired && rep.safety_verified && rep.pcc_certified;
}
