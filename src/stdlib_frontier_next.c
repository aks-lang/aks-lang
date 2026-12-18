// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
/* clang-format off */
#include "vm_stdlib.h"
#include "aks_plat.h"
/* clang-format on */
#include "zkvm_prover.h"
#include "time_travel.h"
#include "choreo.h"
#include "dbsp_zset.h"
#include "dp_privacy.h"
#include "ephemeral_epoch.h"
#include "hot_upgrade.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *NextCStr(AKSValue v) {
    return (ValKind(v) == VALSTR && ValToStrPtr(v)) ? ValToStrPtr(v)->data : "";
}

static double NextValToDouble(AKSValue v) {
    if (ValKind(v) == VALFLOAT) return ValToFloat(v);
    if (ValKind(v) == VALINT) return (double)ValToInt(v);
    if (ValKind(v) == VALBOOL) return ValToBool(v) ? 1.0 : 0.0;
    return 0.0;
}

#ifdef _WIN32
static CRITICAL_SECTION g_frontier_next_cs;
static volatile LONG g_frontier_next_init = 0;
static inline void FrontierNextLock(void) {
    if (g_frontier_next_init == 0) {
        if (InterlockedCompareExchange(&g_frontier_next_init, 1, 0) == 0) {
            InitializeCriticalSection(&g_frontier_next_cs);
            g_frontier_next_init = 2;
        } else {
            while (g_frontier_next_init != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&g_frontier_next_cs);
}
static inline void FrontierNextUnlock(void) { LeaveCriticalSection(&g_frontier_next_cs); }
#else
#include <pthread.h>
static pthread_mutex_t g_frontier_next_mtx = PTHREAD_MUTEX_INITIALIZER;
static inline void FrontierNextLock(void) { pthread_mutex_lock(&g_frontier_next_mtx); }
static inline void FrontierNextUnlock(void) { pthread_mutex_unlock(&g_frontier_next_mtx); }
#endif

/* Pool storage for ZK proofs, Time-Travel sessions, DBSP pipelines, and DP ledgers */
#define MAX_NEXT_SLOTS 32

typedef struct { int in_use; AksZkExecProof *proof; } ZkExecSlot;
typedef struct { int in_use; AksTtSession *sess; } TtSlot;
typedef struct { int in_use; AksDbspJoinState st; } DbspSlot;
typedef struct { int in_use; AksDpLedger lg; } DpSlot;

static ZkExecSlot g_zk_exec_slots[MAX_NEXT_SLOTS];
static TtSlot     g_tt_slots[MAX_NEXT_SLOTS];
static DbspSlot   g_dbsp_slots[MAX_NEXT_SLOTS];
static DpSlot     g_dp_slots[MAX_NEXT_SLOTS];

static int FillZSetFromArray(AKSValue arr_v, AksZSet *out) {
    AksZSetInit(out);
    if (ValKind(arr_v) != VALARR || !ValToArr(arr_v)) return 1;
    AKSArray *a = ValToArr(arr_v);
    for (int i = 0; i < a->count; i++) {
        if (ValKind(a->items[i]) == VALARR && ValToArr(a->items[i]) && ValToArr(a->items[i])->count >= 3) {
            AKSArray *row = ValToArr(a->items[i]);
            int64_t k = ValToInt(row->items[0]);
            int64_t v = ValToInt(row->items[1]);
            int64_t w = ValToInt(row->items[2]);
            if (!AksZSetAdd(out, k, v, w)) { AksZSetFree(out); return 0; }
        }
    }
    return 1;
}

static AKSValue ZkStoreAndMakeResult(AksZkExecProof *pf, int ok, const AksZkReport *rep) {
    int h = -1;
    if (ok && pf) {
        FrontierNextLock();
        for (int i = 0; i < MAX_NEXT_SLOTS; i++) {
            if (!g_zk_exec_slots[i].in_use) {
                g_zk_exec_slots[i].in_use = 1;
                g_zk_exec_slots[i].proof = pf;
                h = i;
                break;
            }
        }
        FrontierNextUnlock();
    }
    if (h < 0) free(pf);
    AKSValue res = ValArr(8);
    AKSArray *ra = ValToArr(res);
    ra->items[0] = ValInt(h);
    ra->items[1] = ValBool(rep->verified);
    ra->items[2] = ValInt((int64_t)rep->trace_steps);
    ra->items[3] = ValInt((int64_t)rep->padded_steps);
    ra->items[4] = ValInt((int64_t)rep->queries_verified);
    ra->items[5] = ValInt(rep->output_i64);
    ra->items[6] = ValStr(rep->trace_root_hex);
    ra->items[7] = ValStr(rep->proof_digest_hex);
    ra->count = 8;
    return res;
}

int ExecuteStdlibFrontierNext(VM *vm, VMTask *task, const char *name,
                              int argc, AKSValue **stacktopptr) {
    (void)task;

    /* 1. Native ZK-VM Execution Prover */
    if (strcmp(name, "ZkProveExec") == 0 && argc >= 1) {
        AKSValue sv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        AksZkExecProof *pf = (AksZkExecProof *)calloc(1, sizeof(AksZkExecProof));
        AksZkReport rep = {0};
        int ok = pf && AksZkProveProgram(NextCStr(sv), pf, &rep);
        ValFree(&sv);
        *(*stacktopptr)++ = ZkStoreAndMakeResult(pf, ok, &rep);
        return 1;
    }
    if (strcmp(name, "ZkProveCall") == 0 && argc >= 2) {
        AKSValue av = (*stacktopptr)[-1];
        AKSValue fv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        AksZkExecProof *pf = (AksZkExecProof *)calloc(1, sizeof(AksZkExecProof));
        AksZkReport rep = {0};
        const AKSValue *args = NULL;
        int fargc = 0;
        if (ValKind(av) == VALARR && ValToArr(av)) {
            args = ValToArr(av)->items;
            fargc = ValToArr(av)->count;
        }
        int ok = pf && AksZkProveCompiledFn(vm, fv, args, fargc, pf, &rep);
        ValFree(&fv);
        ValFree(&av);
        *(*stacktopptr)++ = ZkStoreAndMakeResult(pf, ok, &rep);
        return 1;
    }
    if (strcmp(name, "ZkVerifyExec") == 0 && argc >= 1) {
        AKSValue dv = (argc >= 2) ? (*stacktopptr)[-1] : ValNull();
        AKSValue hv = (*stacktopptr)[(argc >= 2) ? -2 : -1];
        *stacktopptr -= (argc >= 2) ? 2 : 1;
        int h = (int)ValToInt(hv);
        uint8_t exp_dig[32]; int has_exp = 0;
        if (argc >= 2 && ValKind(dv) == VALSTR && ValToStrPtr(dv) && ValToStrPtr(dv)->len == 64) {
            has_exp = HexDecodeC(ValToStrPtr(dv)->data, exp_dig);
        }
        ValFree(&hv); ValFree(&dv);
        int ok = 0;
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_zk_exec_slots[h].in_use && g_zk_exec_slots[h].proof &&
            (argc == 1 || has_exp)) {
            AksZkReport rep = {0};
            const uint8_t *dig = has_exp ? exp_dig : g_zk_exec_slots[h].proof->program_digest;
            ok = AksZkVerifyExecProof(g_zk_exec_slots[h].proof, dig, &rep);
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }
    if (strcmp(name, "ZkVerifyTamperReject") == 0 && argc >= 2) {
        AKSValue mv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv), mode = (int)ValToInt(mv);
        ValFree(&hv); ValFree(&mv);
        int caught = 0;
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_zk_exec_slots[h].in_use && g_zk_exec_slots[h].proof) {
            caught = AksZkTamperAndVerifyFail(g_zk_exec_slots[h].proof, mode, NULL);
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(caught);
        return 1;
    }
    if (strcmp(name, "ZkFreeProof") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_zk_exec_slots[h].in_use) {
            free(g_zk_exec_slots[h].proof);
            g_zk_exec_slots[h].proof = NULL;
            g_zk_exec_slots[h].in_use = 0;
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    /* 2. Reversible Time-Travel & Counterfactual VM */
    if (strcmp(name, "TimeTravelRun") == 0 && argc >= 1) {
        AKSValue sv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        AksTtSession *sess = AksTtRunSession(NextCStr(sv));
        ValFree(&sv);
        int h = -1;
        int comp = 0;
        int64_t steps = 0, out_i64 = 0;
        if (sess && sess->completed) {
            comp = 1;
            steps = (int64_t)sess->step_count;
            out_i64 = sess->final_result_i64;
            FrontierNextLock();
            for (int i = 0; i < MAX_NEXT_SLOTS; i++) {
                if (!g_tt_slots[i].in_use) {
                    g_tt_slots[i].in_use = 1;
                    g_tt_slots[i].sess = sess;
                    h = i;
                    break;
                }
            }
            FrontierNextUnlock();
        }
        if (h < 0) AksTtFreeSession(sess);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValInt(h);
        ra->items[1] = ValBool(comp);
        ra->items[2] = ValInt(steps);
        ra->items[3] = ValInt(out_i64);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "TimeTravelRewind") == 0 && argc >= 2) {
        AKSValue stv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv);
        uint32_t step = (uint32_t)ValToInt(stv);
        ValFree(&hv); ValFree(&stv);
        int ok = 0;
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_tt_slots[h].in_use && g_tt_slots[h].sess) {
            ok = AksTtRewindTo(g_tt_slots[h].sess, step);
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }
    if (strcmp(name, "TimeTravelStepBack") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        int64_t cur = -1;
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_tt_slots[h].in_use && g_tt_slots[h].sess) {
            if (AksTtStepBack(g_tt_slots[h].sess)) cur = (int64_t)g_tt_slots[h].sess->cursor;
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValInt(cur);
        return 1;
    }
    if (strcmp(name, "TimeTravelGetVar") == 0 && argc >= 2) {
        AKSValue nv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv);
        int64_t val = 0;
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_tt_slots[h].in_use && g_tt_slots[h].sess) {
            AksTtGetVarAtCursor(g_tt_slots[h].sess, NextCStr(nv), &val);
        }
        FrontierNextUnlock();
        ValFree(&hv); ValFree(&nv);
        *(*stacktopptr)++ = ValInt(val);
        return 1;
    }
    if (strcmp(name, "TimeTravelWhoChanged") == 0 && argc >= 3) {
        AKSValue sv = (*stacktopptr)[-1];
        AKSValue nv = (*stacktopptr)[-2];
        AKSValue hv = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        int h = (int)ValToInt(hv);
        AksTtWatchEvent ev = {0};
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_tt_slots[h].in_use && g_tt_slots[h].sess) {
            AksTtWhoChanged(g_tt_slots[h].sess, NextCStr(nv), (uint32_t)ValToInt(sv), &ev);
        }
        FrontierNextUnlock();
        ValFree(&hv); ValFree(&nv); ValFree(&sv);
        AKSValue res = ValArr(6);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ev.found);
        ra->items[1] = ValInt((int64_t)ev.step);
        ra->items[2] = ValInt((int64_t)ev.line);
        ra->items[3] = ValInt(ev.old_i64);
        ra->items[4] = ValInt(ev.new_i64);
        ra->items[5] = ValStr(ev.fn_name);
        ra->count = 6;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "TimeTravelFork") == 0 && argc >= 4) {
        AKSValue ov = (*stacktopptr)[-1];
        AKSValue vv = (*stacktopptr)[-2];
        AKSValue stv = (*stacktopptr)[-3];
        AKSValue hv = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        int h = (int)ValToInt(hv);
        AksTtForkReport frep = {0};
        AksTtSession *sess = NULL;
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_tt_slots[h].in_use) sess = g_tt_slots[h].sess;
        FrontierNextUnlock();
        if (sess) {
            AksTtForkCounterfactual(sess, (uint32_t)ValToInt(stv), NextCStr(vv), ValToInt(ov), &frep);
        }
        ValFree(&hv); ValFree(&stv); ValFree(&vv); ValFree(&ov);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(frep.forked);
        ra->items[1] = ValInt(frep.original_result_i64);
        ra->items[2] = ValInt(frep.counterfactual_result_i64);
        ra->items[3] = ValInt((int64_t)frep.original_steps);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "TimeTravelFree") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_tt_slots[h].in_use) {
            AksTtFreeSession(g_tt_slots[h].sess);
            g_tt_slots[h].sess = NULL;
            g_tt_slots[h].in_use = 0;
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    /* 3. Multiparty Session-Typed Choreographies */
    if (strcmp(name, "ChoreoVerifyAndRun") == 0 && argc >= 2) {
        AKSValue bv = (*stacktopptr)[-1];
        AKSValue sv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        AksChoreoReport crep = {0}, erep = {0};
        int c_ok = AksChoreoCompile(NextCStr(sv), &crep);
        int e_ok = c_ok && AksChoreoExecute(&crep, NextCStr(bv), &erep);
        int rej_ok = c_ok && AksChoreoTestTypestateReject(&crep);
        ValFree(&sv); ValFree(&bv);
        AKSValue res = ValArr(8);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(c_ok && e_ok);
        ra->items[1] = ValBool(crep.deadlock_free);
        ra->items[2] = ValInt(crep.role_count);
        ra->items[3] = ValInt(crep.states_explored);
        ra->items[4] = ValInt(erep.messages_executed);
        ra->items[5] = ValBool(rej_ok);
        ra->items[6] = ValStr(erep.chosen_branch);
        ra->items[7] = ValStr(crep.error_msg[0] ? crep.error_msg : erep.error_msg);
        ra->count = 8;
        *(*stacktopptr)++ = res;
        return 1;
    }

    /* 4. DBSP Z-Set Incremental Engine */
    if (strcmp(name, "DbspJoinNew") == 0 && argc >= 0) {
        for (int i = 0; i < argc; i++) { AKSValue v = (*stacktopptr)[-1]; *stacktopptr -= 1; ValFree(&v); }
        int h = -1;
        FrontierNextLock();
        for (int i = 0; i < MAX_NEXT_SLOTS; i++) {
            if (!g_dbsp_slots[i].in_use) {
                g_dbsp_slots[i].in_use = 1;
                AksDbspJoinInit(&g_dbsp_slots[i].st);
                h = i;
                break;
            }
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValInt(h);
        return 1;
    }
    if (strcmp(name, "DbspJoinStep") == 0 && argc >= 4) {
        AKSValue pv = (*stacktopptr)[-1];
        AKSValue bv = (*stacktopptr)[-2];
        AKSValue av = (*stacktopptr)[-3];
        AKSValue hv = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        int h = (int)ValToInt(hv);
        int verify_p = ValKind(pv) == VALBOOL ? ValToBool(pv) : (ValToInt(pv) != 0);
        AksZSet dA, dB;
        int parsed = FillZSetFromArray(av, &dA) && FillZSetFromArray(bv, &dB);
        ValFree(&hv); ValFree(&av); ValFree(&bv); ValFree(&pv);

        int ok = 0, parity = 0;
        int64_t jsum = 0, jw = 0, iops = 0, fops = 0;
        FrontierNextLock();
        if (parsed && h >= 0 && h < MAX_NEXT_SLOTS && g_dbsp_slots[h].in_use) {
            ok = AksDbspJoinStep(&g_dbsp_slots[h].st, &dA, &dB, verify_p);
            parity = g_dbsp_slots[h].st.parity_verified;
            jsum = g_dbsp_slots[h].st.join_weighted_sum;
            jw = g_dbsp_slots[h].st.join_total_weight;
            iops = (int64_t)g_dbsp_slots[h].st.incremental_ops;
            fops = (int64_t)g_dbsp_slots[h].st.full_recompute_ops;
        }
        FrontierNextUnlock();
        AksZSetFree(&dA);
        AksZSetFree(&dB);

        AKSValue res = ValArr(6);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValBool(parity);
        ra->items[2] = ValInt(jsum);
        ra->items[3] = ValInt(jw);
        ra->items[4] = ValInt(iops);
        ra->items[5] = ValInt(fops);
        ra->count = 6;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "DbspJoinFree") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_dbsp_slots[h].in_use) {
            AksDbspJoinFree(&g_dbsp_slots[h].st);
            g_dbsp_slots[h].in_use = 0;
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    /* 5. Differential Privacy Engine */
    if (strcmp(name, "DpAnalyzeCode") == 0 && argc >= 1) {
        AKSValue sv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        AksDpAnalyzeReport rep = {0};
        int ok = AksDpAnalyzeProgram(NextCStr(sv), &rep);
        ValFree(&sv);
        AKSValue res = ValArr(6);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValInt(rep.private_vars_tracked);
        ra->items[2] = ValInt(rep.clamps_verified);
        ra->items[3] = ValInt(rep.leak_count);
        ra->items[4] = ValFloat(rep.inferred_sensitivity);
        ra->items[5] = ValStr(rep.first_leak_reason);
        ra->count = 6;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "DpBudgetNew") == 0 && argc >= 2) {
        AKSValue dv = (*stacktopptr)[-1];
        AKSValue ev = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        double eps = NextValToDouble(ev), del = NextValToDouble(dv);
        ValFree(&ev); ValFree(&dv);
        int h = -1;
        FrontierNextLock();
        for (int i = 0; i < MAX_NEXT_SLOTS; i++) {
            if (!g_dp_slots[i].in_use) {
                g_dp_slots[i].in_use = 1;
                AksDpLedgerInit(&g_dp_slots[i].lg, eps, del);
                h = i;
                break;
            }
        }
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValInt(h);
        return 1;
    }
    if (strcmp(name, "DpRelease") == 0 && argc >= 4) {
        AKSValue ev = (*stacktopptr)[-1];
        AKSValue sv = (*stacktopptr)[-2];
        AKSValue rv = (*stacktopptr)[-3];
        AKSValue hv = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        int h = (int)ValToInt(hv);
        double raw = NextValToDouble(rv), sens = NextValToDouble(sv), eps = NextValToDouble(ev);
        ValFree(&hv); ValFree(&rv); ValFree(&sv); ValFree(&ev);
        AksDpReleaseReport rep = {0};
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS && g_dp_slots[h].in_use) {
            AksDpReleaseLaplace(&g_dp_slots[h].lg, raw, sens, eps, &rep);
        }
        FrontierNextUnlock();
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.allowed);
        ra->items[1] = ValBool(rep.budget_exhausted);
        ra->items[2] = ValFloat(rep.noisy_value);
        ra->items[3] = ValFloat(rep.remaining_epsilon);
        ra->items[4] = ValStr(rep.ledger_hash_hex);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "DpBudgetFree") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        FrontierNextLock();
        if (h >= 0 && h < MAX_NEXT_SLOTS) g_dp_slots[h].in_use = 0;
        FrontierNextUnlock();
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    /* 6. Cryptographic Right-to-Be-Forgotten Epochs */
    if (strcmp(name, "EpochVerifyCode") == 0 && argc >= 1) {
        AKSValue sv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        AksEpochVerifyReport rep = {0};
        int ok = AksEpochVerifyCode(NextCStr(sv), &rep);
        ValFree(&sv);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValInt(rep.ephemeral_vars_tracked);
        ra->items[2] = ValInt(rep.escape_violations);
        ra->items[3] = ValInt(rep.first_violation_line);
        ra->items[4] = ValStr(rep.first_violation);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "EpochCreate") == 0 && argc >= 0) {
        for (int i = 0; i < argc; i++) { AKSValue v = (*stacktopptr)[-1]; *stacktopptr -= 1; ValFree(&v); }
        *(*stacktopptr)++ = ValInt(AksEpochCreate());
        return 1;
    }
    if (strcmp(name, "EpochStore") == 0 && argc >= 2) {
        AKSValue pv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int id = AksEpochStoreStr((int)ValToInt(hv), NextCStr(pv));
        ValFree(&hv); ValFree(&pv);
        *(*stacktopptr)++ = ValInt(id);
        return 1;
    }
    if (strcmp(name, "EpochRead") == 0 && argc >= 2) {
        AKSValue iv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        char buf[512] = {0};
        int ok = AksEpochReadStr((int)ValToInt(hv), (int)ValToInt(iv), buf, sizeof(buf));
        ValFree(&hv); ValFree(&iv);
        *(*stacktopptr)++ = ValStr(ok ? buf : "");
        return 1;
    }
    if (strcmp(name, "EpochObliterate") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        AksEpochErasureReceipt rec = {0};
        AksEpochObliterate((int)ValToInt(hv), &rec);
        ValFree(&hv);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rec.obliterated);
        ra->items[1] = ValBool(rec.verified_signature);
        ra->items[2] = ValBool(rec.read_after_erase_blocked);
        ra->items[3] = ValInt(rec.items_shredded);
        ra->items[4] = ValStr(rec.attestation_hex);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    /* 7. Zero-Downtime Proof-Carrying Live Hot Upgrade */
    if (strcmp(name, "HotUpgradeSimulate") == 0 && argc >= 5) {
        AKSValue fv = (*stacktopptr)[-1];
        AKSValue pv = (*stacktopptr)[-2];
        AKSValue sgv = (*stacktopptr)[-3];
        AKSValue v2v = (*stacktopptr)[-4];
        AKSValue v1v = (*stacktopptr)[-5];
        *stacktopptr -= 5;
        int ffail = ValKind(fv) == VALBOOL ? ValToBool(fv) : (ValToInt(fv) != 0);
        AksHotUpgradeReport rep = {0};
        AksHotUpgradeSimulate(NextCStr(v1v), NextCStr(v2v), NextCStr(sgv), NextCStr(pv), ffail, &rep);
        ValFree(&v1v); ValFree(&v2v); ValFree(&sgv); ValFree(&pv); ValFree(&fv);
        AKSValue res = ValArr(10);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.upgraded);
        ra->items[1] = ValBool(rep.rolled_back);
        ra->items[2] = ValInt(rep.functions_swapped);
        ra->items[3] = ValInt(rep.structs_migrated);
        ra->items[4] = ValInt(rep.fields_renamed);
        ra->items[5] = ValInt(rep.fields_added);
        ra->items[6] = ValInt(rep.v1_value_i64);
        ra->items[7] = ValInt(rep.v2_value_i64);
        ra->items[8] = ValStr(rep.migrated_str);
        ra->items[9] = ValStr(rep.lens_summary);
        ra->count = 10;
        *(*stacktopptr)++ = res;
        return 1;
    }

    return 0;
}
