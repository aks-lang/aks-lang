// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "aks_plat.h"
#include "mir_multiverse.h"
#include "mir_telescope.h"
#include "crypto_internal.h"
#include "ast.h"
#include "parser.h"
#include "compiler.h"
#include "vm.h"
#include "vm_internal.h"
#include "opcode.h"
#include "prelude.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

#ifdef _MSC_VER
static CRITICAL_SECTION g_sbx_cs;
static volatile long g_sbx_init = 0;
static void SbxLock(void) {
    if (InterlockedCompareExchange(&g_sbx_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_sbx_cs);
        InterlockedExchange(&g_sbx_init, 2);
    }
    while (g_sbx_init != 2) {}
    EnterCriticalSection(&g_sbx_cs);
}
static void SbxUnlock(void) { LeaveCriticalSection(&g_sbx_cs); }
#else
static pthread_mutex_t g_sbx_mtx = PTHREAD_MUTEX_INITIALIZER;
static void SbxLock(void) { pthread_mutex_lock(&g_sbx_mtx); }
static void SbxUnlock(void) { pthread_mutex_unlock(&g_sbx_mtx); }
#endif

static double GhostNowMs(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return freq.QuadPart > 0 ? ((double)cnt.QuadPart * 1000.0 / (double)freq.QuadPart) : 0.0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
#endif
}

static int CompileSandboxedVM(const char *src, const char *fn_name, int64_t arg,
                              int read_only_sandbox, VM **out_vm) {
    if (!src || !fn_name || !out_vm) return 0;
    size_t extra = strlen(src) + strlen(fn_name) + 160;
    char *full_src = (char *)malloc(extra);
    if (!full_src) return 0;
    snprintf(full_src, extra, "%s\nlet __aks_sbx_ret = %s(%lld);\n",
             src, fn_name, (long long)arg);

    SbxLock();
    int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled, saved_br = gBorrowCheckerEnabled;
    gImmutableByDefault = 0; gTypeCheckingEnabled = 0; gBorrowCheckerEnabled = 0;

    Compiler *comp = CompNew();
    int err1 = 0, err2 = 0, ok = 0;
    Node *p_ast = Parse(AKSPRELUDE, &err1);
    if (!err1 && p_ast && CompCompile(comp, p_ast)) {
        if (comp->fns[0]->chunk.count > 0 &&
            comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
            comp->fns[0]->chunk.count--;
        }
        Node *u_ast = Parse(full_src, &err2);
        if (!err2 && u_ast && CompCompile(comp, u_ast)) {
            VM *vm = VMNew();
            if (vm) {
                vm->is_nested_subvm = 1;
                if (read_only_sandbox) {
                    vm->sandboxenabled = 1;
                    vm->permissions = PERMREAD;
                    vm->hot_loop_threshold = 0x3FFFFFFF;
                    vm->hot_func_threshold = 0x3FFFFFFF;
                    if (vm->maintask) {
                        vm->maintask->cap_enforced = 1;
                        vm->maintask->cap_mask = 0;
                    }
                }
                if (VMLoadMem(vm, comp)) {
                    *out_vm = vm;
                    ok = 1;
                } else {
                    VMFree(vm);
                }
            }
        }
        if (u_ast) NodeFree(u_ast);
    }
    if (p_ast) NodeFree(p_ast);
    if (comp) CompFree(comp);

    gImmutableByDefault = saved_imm; gTypeCheckingEnabled = saved_ty; gBorrowCheckerEnabled = saved_br;
    SbxUnlock();
    free(full_src);
    return ok;
}

static int ExecSandboxedRun(const char *src, const char *fn_name, int64_t arg,
                            int read_only_sandbox, AksEffectCapsule **out_cap,
                            int64_t *out_i64, double *out_f64, int *out_is_float) {
    VM *vm = NULL;
    if (!CompileSandboxedVM(src, fn_name, arg, read_only_sandbox, &vm)) return 0;

    AksEffectCapsule *cap = AksCapsuleCreate(1);
    if (vm->maintask && cap) {
        vm->maintask->active_capsule = cap;
        vm->maintask->capsule_mode = 1;
        vm->maintask->owns_capsule = 0;
        if (read_only_sandbox) {
            vm->maintask->cap_enforced = 1;
            vm->maintask->cap_mask = 0;
        }
        AksCapsuleRecordInt(cap, AKS_EVT_EFFECT_RESUME, "arg0", 1, arg);
    }

    int run_ok = VMRun(vm);
    int has_err = (vm->maintask && vm->maintask->haserror);
    int ok = (run_ok && !has_err);

    if (ok) {
        for (int g = vm->globalcount - 1; g >= 0; g--) {
            if (vm->globals[g].name && strcmp(vm->globals[g].name, "__aks_sbx_ret") == 0) {
                AKSValue v = vm->globals[g].val;
                if (ValKind(v) == VALFLOAT) {
                    if (out_f64) *out_f64 = ValToFloat(v);
                    if (out_i64) *out_i64 = (int64_t)ValToFloat(v);
                    if (out_is_float) *out_is_float = 1;
                } else {
                    if (out_i64) *out_i64 = ValToInt(v);
                    if (out_f64) *out_f64 = (double)ValToInt(v);
                    if (out_is_float) *out_is_float = 0;
                }
                break;
            }
        }
    }

    if (vm->maintask) {
        vm->maintask->active_capsule = NULL;
        vm->maintask->capsule_mode = 0;
    }
    VMFree(vm);
    if (out_cap) *out_cap = cap;
    else if (cap) AksCapsuleFree(cap);
    return ok;
}

int AksMultiverseRecover(const char *src, const char *fn_name,
                         int64_t primary_arg,
                         const int64_t *candidates, int candidate_count,
                         const char *save_capsule_path,
                         AksMultiverseRecoverReport *report_out) {
    AksMultiverseRecoverReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.winning_candidate_idx = -1;
    if (!src || !fn_name) {
        if (report_out) *report_out = rep;
        return 0;
    }

    AksEffectCapsule *orig_cap = NULL;
    int64_t iv = 0;
    double fv = 0.0;
    int isf = 0;
    int ok = ExecSandboxedRun(src, fn_name, primary_arg, 1, &orig_cap, &iv, &fv, &isf);
    rep.capsule_events = orig_cap ? orig_cap->count : 0;

    if (ok) {
        rep.panicked_originally = 0;
        rep.healed = 1;
        rep.winning_timeline_id = 1;
        rep.winning_override_val = primary_arg;
        rep.result_i64 = iv;
        rep.result_f64 = fv;
        rep.result_is_float = isf;
        if (save_capsule_path && save_capsule_path[0] && orig_cap) AksCapsuleSave(orig_cap, save_capsule_path);
        if (orig_cap) AksCapsuleFree(orig_cap);
        if (report_out) *report_out = rep;
        return 1;
    }

    rep.panicked_originally = 1;

    /* Default fallback perturbations when caller gives none */
    int64_t def_cands[4] = { primary_arg + 1, (primary_arg <= 0 ? 1 : primary_arg - 1), 1, 2 };
    const int64_t *clist = (candidates && candidate_count > 0) ? candidates : def_cands;
    int ccnt = (candidates && candidate_count > 0) ? candidate_count : 4;

    if (orig_cap) AksCapsuleRewind(orig_cap, 0);
    for (int k = 0; k < ccnt; k++) {
        AksEffectCapsule *fork = orig_cap ? AksCapsuleForkAt(orig_cap, 0, 2 + k, clist[k]) : NULL;
        AksEffectCapsule *run_cap = NULL;
        int64_t riv = 0;
        double rfv = 0.0;
        int risf = 0;
        if (ExecSandboxedRun(src, fn_name, clist[k], 1, &run_cap, &riv, &rfv, &risf)) {
            rep.healed = 1;
            rep.winning_timeline_id = 2 + k;
            rep.winning_candidate_idx = k;
            rep.winning_override_val = clist[k];
            rep.result_i64 = riv;
            rep.result_f64 = rfv;
            rep.result_is_float = risf;
            if (orig_cap && fork) {
                AksTimelineDiff diff = AksCapsuleCompare(orig_cap, fork);
                rep.timeline_diffs = diff.diff_count;
            }
            if (save_capsule_path && save_capsule_path[0] && fork) {
                AksCapsuleSave(fork, save_capsule_path);
            }
            if (run_cap) AksCapsuleFree(run_cap);
            if (fork) AksCapsuleFree(fork);
            break;
        }
        if (run_cap) AksCapsuleFree(run_cap);
        if (fork) AksCapsuleFree(fork);
    }

    if (orig_cap) AksCapsuleFree(orig_cap);
    if (report_out) *report_out = rep;
    return rep.healed;
}

static int AppendMirBlock(MIRFunc *fn, const char *label) {
    if (fn->block_count >= fn->block_cap) {
        int nc = fn->block_cap ? fn->block_cap * 2 : 8;
        MIRBlock *nb = (MIRBlock *)realloc(fn->blocks, (size_t)nc * sizeof(MIRBlock));
        if (!nb) return -1;
        memset(nb + fn->block_cap, 0, (size_t)(nc - fn->block_cap) * sizeof(MIRBlock));
        fn->blocks = nb;
        fn->block_cap = nc;
    }
    int idx = fn->block_count++;
    MIRBlock *bb = &fn->blocks[idx];
    memset(bb, 0, sizeof(*bb));
    snprintf(bb->label, sizeof(bb->label), "%s", label);
    return idx;
}

static int AppendVaccineInst(MIRFunc *fn, int bb_idx, MIROp op, MIRTypeKind tk,
                             int dst, int lhs, int rhs, int64_t ival) {
    MIRBlock *bb = &fn->blocks[bb_idx];
    if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
        MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (!ni) return -1;
        memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
        bb->insts = ni;
        bb->inst_cap = nc;
    }
    int d = (op == MIR_BR || op == MIR_CONDBR || op == MIR_RET || op == MIR_STORE)
                ? -1
                : ((dst >= 0) ? dst : fn->next_vreg++);
    MIRInst *in = &bb->insts[bb->inst_count++];
    memset(in, 0, sizeof(*in));
    in->op = op; in->dst = d; in->ty = MIRMkTy(tk);
    in->lhs = lhs; in->rhs = rhs; in->val = -1; in->cond = -1;
    in->ival = ival; in->target_bb = -1; in->else_bb = -1;
    return d;
}

static int InjectDivZeroAntibody(MIRModule *m, const char *fn_name, int64_t fallback_val) {
    if (!m || !fn_name) return 0;
    MIRFunc *fn = NULL;
    for (int f = 0; f < m->func_count; f++) {
        if (m->funcs[f].name && strcmp(m->funcs[f].name, fn_name) == 0) {
            fn = &m->funcs[f]; break;
        }
    }
    if (!fn || fn->block_count <= 0) return 0;

    /* Locate MIR_DIV / MIR_MOD inside fn */
    int target_bb = -1, target_i = -1, div_rhs = -1;
    for (int b = 0; b < fn->block_count && target_bb < 0; b++) {
        for (int i = 0; i < fn->blocks[b].inst_count; i++) {
            MIROp op = fn->blocks[b].insts[i].op;
            if (op == MIR_DIV || op == MIR_MOD) {
                target_bb = b;
                target_i = i;
                div_rhs = fn->blocks[b].insts[i].rhs;
                break;
            }
        }
    }
    if (target_bb < 0 || div_rhs < 0) return 0;

    int safe_bb = AppendMirBlock(fn, "vax_safe");
    int cont_bb = AppendMirBlock(fn, "vax_cont");
    if (safe_bb < 0 || cont_bb < 0) return 0;

    /* Safe block: return fallback_val */
    int fc = AppendVaccineInst(fn, safe_bb, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, fallback_val);
    AppendVaccineInst(fn, safe_bb, MIR_RET, MIR_TY_VOID, -1, fc, -1, 0);

    /* Move instructions from target_i..end into cont_bb */
    MIRBlock *tb = &fn->blocks[target_bb];
    for (int i = target_i; i < tb->inst_count; i++) {
        MIRInst mv = tb->insts[i];
        MIRBlock *cb = &fn->blocks[cont_bb];
        if (cb->inst_count >= cb->inst_cap) {
            int nc = cb->inst_cap ? cb->inst_cap * 2 : 16;
            MIRInst *ni = (MIRInst *)realloc(cb->insts, (size_t)nc * sizeof(MIRInst));
            if (ni) { cb->insts = ni; cb->inst_cap = nc; }
        }
        if (cb->inst_count < cb->inst_cap) cb->insts[cb->inst_count++] = mv;
    }
    tb->inst_count = target_i;

    /* Emit antibody guard in target_bb: if (div_rhs == 0) goto safe_bb else goto cont_bb */
    int zc = AppendVaccineInst(fn, target_bb, MIR_CONST_INT, MIR_TY_I64, -1, -1, -1, 0);
    int eqz = AppendVaccineInst(fn, target_bb, MIR_EQ, MIR_TY_I1, -1, div_rhs, zc, 0);
    int cbr_idx = fn->blocks[target_bb].inst_count;
    AppendVaccineInst(fn, target_bb, MIR_CONDBR, MIR_TY_VOID, -1, -1, -1, 0);
    MIRInst *cbr = &fn->blocks[target_bb].insts[cbr_idx];
    cbr->cond = eqz;
    cbr->target_bb = safe_bb;
    cbr->else_bb = cont_bb;

    fn->blocks[cont_bb].succs = fn->blocks[target_bb].succs;
    fn->blocks[cont_bb].succ_count = fn->blocks[target_bb].succ_count;
    fn->blocks[target_bb].succs = (int *)malloc(2 * sizeof(int));
    if (fn->blocks[target_bb].succs) {
        fn->blocks[target_bb].succs[0] = safe_bb;
        fn->blocks[target_bb].succs[1] = cont_bb;
        fn->blocks[target_bb].succ_count = 2;
    } else {
        fn->blocks[target_bb].succ_count = 0;
    }
    return 1;
}

typedef struct {
    char magic[8]; /* AKSVAX01 */
    char fn_name[64];
    int64_t fallback_val;
    uint8_t pk[32];
    uint8_t sig[64];
} AksVaccinePacket;

int AksVaccineSynthesizeAndApply(MIRModule *m, const char *fn_name,
                                 int64_t bad_arg, int64_t fallback_val,
                                 uint8_t **out_packet, size_t *out_len,
                                 AksVaccineReport *report_out) {
    AksVaccineReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!m || !fn_name) {
        if (report_out) *report_out = rep;
        return 0;
    }
    MIRFunc *fn = NULL;
    for (int f = 0; f < m->func_count; f++) {
        if (m->funcs[f].name && strcmp(m->funcs[f].name, fn_name) == 0) {
            fn = &m->funcs[f]; break;
        }
    }
    if (!fn) {
        if (report_out) *report_out = rep;
        return 0;
    }

    int64_t dummy = 0;
    rep.original_trapped = !AksMirEvalI64(fn, bad_arg, &dummy);
    if (!InjectDivZeroAntibody(m, fn_name, fallback_val)) {
        if (report_out) *report_out = rep;
        return 0;
    }
    rep.antibody_synthesized = 1;
    rep.verified_mir = MIRVerify(m, NULL);
    int64_t pv = 0;
    rep.patched_survived = AksMirEvalI64(fn, bad_arg, &pv);
    rep.patched_result = pv;

    if (out_packet && out_len) {
        AksVaccinePacket *pkt = (AksVaccinePacket *)calloc(1, sizeof(AksVaccinePacket));
        if (pkt) {
            memcpy(pkt->magic, "AKSVAX01", 8);
            snprintf(pkt->fn_name, sizeof(pkt->fn_name), "%s", fn_name);
            pkt->fallback_val = fallback_val;
            uint8_t pk[32], sk[64];
            AksCryptoSignKeypair(pk, sk);
            memcpy(pkt->pk, pk, 32);

            size_t body_sz = 64 + 8;
            uint8_t body[72];
            memcpy(body, pkt->fn_name, 64);
            memcpy(body + 64, &pkt->fallback_val, 8);
            uint8_t sm[72 + 64];
            uint64_t smlen = 0;
            AksCryptoSign(sm, &smlen, body, (uint64_t)body_sz, sk);
            memcpy(pkt->sig, sm, 64);
            AksCryptoSecureZero(sk, sizeof(sk));

            *out_packet = (uint8_t *)pkt;
            *out_len = sizeof(AksVaccinePacket);
            rep.packet_bytes = sizeof(AksVaccinePacket);
        }
    }

    if (report_out) *report_out = rep;
    return rep.antibody_synthesized && rep.verified_mir && rep.patched_survived;
}

int AksVaccineApplyPacket(MIRModule *target_m, const uint8_t *packet, size_t packet_len,
                          AksVaccineReport *report_out) {
    AksVaccineReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!target_m || !packet || packet_len != sizeof(AksVaccinePacket)) {
        if (report_out) *report_out = rep;
        return 0;
    }
    const AksVaccinePacket *pkt = (const AksVaccinePacket *)packet;
    if (memcmp(pkt->magic, "AKSVAX01", 8) != 0) {
        if (report_out) *report_out = rep;
        return 0;
    }
    uint8_t sm[72 + 64], opened[72 + 64];
    memcpy(sm, pkt->sig, 64);
    memcpy(sm + 64, pkt->fn_name, 64);
    memcpy(sm + 128, &pkt->fallback_val, 8);
    uint64_t mlen = 0;
    if (AksCryptoSignOpen(opened, &mlen, sm, sizeof(sm), pkt->pk) != 0) {
        if (report_out) *report_out = rep;
        return 0;
    }
    if (InjectDivZeroAntibody(target_m, pkt->fn_name, pkt->fallback_val)) {
        rep.antibody_synthesized = 1;
        rep.verified_mir = MIRVerify(target_m, NULL);
        rep.patched_survived = 1;
        rep.patched_result = pkt->fallback_val;
        rep.packet_bytes = packet_len;
    }
    if (report_out) *report_out = rep;
    return rep.antibody_synthesized && rep.verified_mir;
}

#define MAX_GHOST_FUTURES 8
#define MAX_GHOST_HANDLES 16

typedef struct {
    char *src;
    char fn_name[64];
    int64_t arg;
    int done;
    int ok;
    int64_t result_i64;
    double elapsed_ms;
    int cap_events;
} GhostBranch;

typedef struct {
    int in_use;
    int count;
    GhostBranch branches[MAX_GHOST_FUTURES];
#ifdef _WIN32
    HANDLE threads[MAX_GHOST_FUTURES];
#else
    pthread_t threads[MAX_GHOST_FUTURES];
    int thread_ok[MAX_GHOST_FUTURES];
#endif
} GhostSession;

static GhostSession g_ghosts[MAX_GHOST_HANDLES];

#ifdef _WIN32
static DWORD WINAPI GhostWorker(LPVOID arg) {
#else
static void *GhostWorker(void *arg) {
#endif
    GhostBranch *gb = (GhostBranch *)arg;
    double t0 = GhostNowMs();
    AksEffectCapsule *cap = NULL;
    int64_t res = 0;
    double fv = 0.0;
    int isf = 0;
    gb->ok = ExecSandboxedRun(gb->src, gb->fn_name, gb->arg, 1, &cap, &res, &fv, &isf);
    gb->result_i64 = res;
    gb->cap_events = cap ? cap->count : 0;
    if (cap) AksCapsuleFree(cap);
    gb->elapsed_ms = GhostNowMs() - t0;
    gb->done = 1;
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int AksGhostPredictLaunch(const char *src, const char *fn_name,
                          const int64_t *predicted_args, int count) {
    if (!src || !fn_name || !predicted_args || count <= 0) return -1;
    if (count > MAX_GHOST_FUTURES) count = MAX_GHOST_FUTURES;

    SbxLock();
    int hid = -1;
    for (int i = 0; i < MAX_GHOST_HANDLES; i++) {
        if (!g_ghosts[i].in_use) { hid = i; g_ghosts[i].in_use = 1; break; }
    }
    SbxUnlock();
    if (hid < 0) return -1;

    GhostSession *gs = &g_ghosts[hid];
    memset(gs, 0, sizeof(*gs));
    gs->in_use = 1;
    gs->count = count;
    size_t slen = strlen(src);
    for (int i = 0; i < count; i++) {
        GhostBranch *gb = &gs->branches[i];
        gb->src = (char *)malloc(slen + 1);
        if (gb->src) memcpy(gb->src, src, slen + 1);
        snprintf(gb->fn_name, sizeof(gb->fn_name), "%s", fn_name);
        gb->arg = predicted_args[i];
#ifdef _WIN32
        gs->threads[i] = CreateThread(NULL, 0, GhostWorker, gb, 0, NULL);
        if (!gs->threads[i]) GhostWorker(gb);
#else
        if (pthread_create(&gs->threads[i], NULL, GhostWorker, gb) == 0) gs->thread_ok[i] = 1;
        else GhostWorker(gb);
#endif
    }
    return hid;
}

int AksGhostResolve(int ghost_id, int64_t actual_arg, AksGhostReport *report_out) {
    AksGhostReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.matched_idx = -1;
    if (ghost_id < 0 || ghost_id >= MAX_GHOST_HANDLES || !g_ghosts[ghost_id].in_use) {
        if (report_out) *report_out = rep;
        return 0;
    }

    GhostSession *gs = &g_ghosts[ghost_id];
    rep.launched = 1;
    rep.predicted_count = gs->count;

    for (int i = 0; i < gs->count; i++) {
#ifdef _WIN32
        if (gs->threads[i]) {
            WaitForSingleObject(gs->threads[i], INFINITE);
            CloseHandle(gs->threads[i]);
        }
#else
        if (gs->thread_ok[i]) pthread_join(gs->threads[i], NULL);
#endif
    }

    for (int i = 0; i < gs->count; i++) {
        if (gs->branches[i].arg == actual_arg && gs->branches[i].ok) {
            rep.hit = 1;
            rep.matched_idx = i;
            rep.result_i64 = gs->branches[i].result_i64;
            rep.worker_ms = gs->branches[i].elapsed_ms;
            rep.capsule_events = gs->branches[i].cap_events;
            break;
        }
    }

    if (!rep.hit && gs->count > 0 && gs->branches[0].src) {
        AksEffectCapsule *cap = NULL;
        int64_t res = 0; double fv = 0.0; int isf = 0;
        double t0 = GhostNowMs();
        int ok = ExecSandboxedRun(gs->branches[0].src, gs->branches[0].fn_name,
                                  actual_arg, 1, &cap, &res, &fv, &isf);
        rep.worker_ms = GhostNowMs() - t0;
        rep.result_i64 = ok ? res : 0;
        rep.capsule_events = cap ? cap->count : 0;
        if (cap) AksCapsuleFree(cap);
    }

    for (int i = 0; i < gs->count; i++) free(gs->branches[i].src);
    memset(gs, 0, sizeof(*gs));
    if (report_out) *report_out = rep;
    return 1;
}
