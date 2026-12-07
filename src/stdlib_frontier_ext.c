// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
/* clang-format off */
#include "aks_plat.h"
#include "vm_stdlib.h"
/* clang-format on */
#include "fhe_compute.h"
#include "zk_pq_auth.h"
#include "linear_ledger.h"
#include "crdt_fabric.h"
#include "semantic_bridge.h"
#include "causal_repair.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *ExtCStr(AKSValue v) {
    return (ValKind(v) == VALSTR && ValToStrPtr(v)) ? ValToStrPtr(v)->data : "";
}

static void BytesToHexStr(const uint8_t *b, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[(b[i] >> 4) & 0xF];
        out[i * 2 + 1] = hx[b[i] & 0xF];
    }
    out[n * 2] = '\0';
}

/* FHE context & ciphertext handles */
#define MAX_FHE_CTX 32
#define MAX_FHE_CTS 256
typedef struct {
    int in_use;
    FheSecretKey sk;
    FheEvalKey ek;
} FheCtxSlot;
typedef struct {
    int in_use;
    FheCiphertext ct;
} FheCtSlot;
static FheCtxSlot g_fhe_ctxs[MAX_FHE_CTX];
static FheCtSlot g_fhe_cts[MAX_FHE_CTS];

/* ZK-PQ identity & challenge handles */
#define MAX_ZK_IDS 64
#define MAX_ZK_PROOFS 64
typedef struct {
    int in_use;
    char username[64];
    uint8_t pk[32];
    uint8_t sk[64];
} ZkIdSlot;
typedef struct {
    int in_use;
    uint64_t ctx_id;
    AksAuthChallenge chal;
} ZkChalSlot;
typedef struct {
    int in_use;
    uint64_t server_ctx_id;
    AksAuthProof proof;
    uint8_t client_k[32];
} ZkProofSlot;
static ZkIdSlot g_zk_ids[MAX_ZK_IDS];
static ZkChalSlot g_zk_chal_slots[MAX_ZK_IDS];
static ZkProofSlot g_zk_proofs[MAX_ZK_PROOFS];

/* CRDT replica pool */
#define MAX_CRDT_SLOTS 64
typedef struct {
    int in_use;
    AksCrdtReplica rep;
} CrdtSlot;
static CrdtSlot g_crdt_slots[MAX_CRDT_SLOTS];

int ExecuteStdlibFrontierExt(VM *vm, VMTask *task, const char *name,
                             int argc, AKSValue **stacktopptr) {
    (void)vm;
    (void)task;

    /* 1. FHE Builtins */
    if (strcmp(name, "FheKeygen") == 0 && argc >= 0) {
        for (int i = 0; i < argc; i++) { AKSValue v = (*stacktopptr)[-1]; *stacktopptr -= 1; ValFree(&v); }
        int h = -1;
        for (int i = 0; i < MAX_FHE_CTX; i++) if (!g_fhe_ctxs[i].in_use) { h = i; break; }
        if (h >= 0) {
            g_fhe_ctxs[h].in_use = 1;
            AksFheKeygen(&g_fhe_ctxs[h].sk, &g_fhe_ctxs[h].ek);
        }
        *(*stacktopptr)++ = ValInt(h);
        return 1;
    }
    if (strcmp(name, "FheEncrypt") == 0 && argc >= 2) {
        AKSValue mv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv);
        int64_t m = ValToInt(mv);
        ValFree(&hv); ValFree(&mv);
        int ch = -1;
        if (h >= 0 && h < MAX_FHE_CTX && g_fhe_ctxs[h].in_use) {
            for (int i = 0; i < MAX_FHE_CTS; i++) if (!g_fhe_cts[i].in_use) { ch = i; break; }
            if (ch >= 0) {
                g_fhe_cts[ch].in_use = 1;
                AksFheEncrypt(&g_fhe_ctxs[h].ek, m, &g_fhe_cts[ch].ct);
            }
        }
        *(*stacktopptr)++ = ValInt(ch);
        return 1;
    }
    if (strcmp(name, "FheAdd") == 0 && argc >= 2) {
        AKSValue bv = (*stacktopptr)[-1];
        AKSValue av = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int a = (int)ValToInt(av), b = (int)ValToInt(bv);
        ValFree(&av); ValFree(&bv);
        int out = -1;
        if (a >= 0 && a < MAX_FHE_CTS && g_fhe_cts[a].in_use &&
            b >= 0 && b < MAX_FHE_CTS && g_fhe_cts[b].in_use) {
            for (int i = 0; i < MAX_FHE_CTS; i++) if (!g_fhe_cts[i].in_use) { out = i; break; }
            if (out >= 0) {
                g_fhe_cts[out].in_use = 1;
                AksFheAdd(&g_fhe_cts[a].ct, &g_fhe_cts[b].ct, &g_fhe_cts[out].ct);
            }
        }
        *(*stacktopptr)++ = ValInt(out);
        return 1;
    }
    if (strcmp(name, "FheMul") == 0 && argc >= 3) {
        AKSValue bv = (*stacktopptr)[-1];
        AKSValue av = (*stacktopptr)[-2];
        AKSValue hv = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        int h = (int)ValToInt(hv), a = (int)ValToInt(av), b = (int)ValToInt(bv);
        ValFree(&hv); ValFree(&av); ValFree(&bv);
        int out = -1;
        if (h >= 0 && h < MAX_FHE_CTX && g_fhe_ctxs[h].in_use &&
            a >= 0 && a < MAX_FHE_CTS && g_fhe_cts[a].in_use &&
            b >= 0 && b < MAX_FHE_CTS && g_fhe_cts[b].in_use) {
            for (int i = 0; i < MAX_FHE_CTS; i++) if (!g_fhe_cts[i].in_use) { out = i; break; }
            if (out >= 0) {
                g_fhe_cts[out].in_use = 1;
                AksFheMul(&g_fhe_ctxs[h].ek, &g_fhe_cts[a].ct, &g_fhe_cts[b].ct, &g_fhe_cts[out].ct);
            }
        }
        *(*stacktopptr)++ = ValInt(out);
        return 1;
    }
    if (strcmp(name, "FheDecrypt") == 0 && argc >= 2) {
        AKSValue cv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv), c = (int)ValToInt(cv);
        ValFree(&hv); ValFree(&cv);
        int64_t val = 0;
        if (h >= 0 && h < MAX_FHE_CTX && g_fhe_ctxs[h].in_use &&
            c >= 0 && c < MAX_FHE_CTS && g_fhe_cts[c].in_use) {
            val = AksFheDecrypt(&g_fhe_ctxs[h].sk, &g_fhe_cts[c].ct);
        }
        *(*stacktopptr)++ = ValInt(val);
        return 1;
    }
    if (strcmp(name, "FheFree") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        if (h >= 0 && h < MAX_FHE_CTX) {
            AksCryptoSecureZero(&g_fhe_ctxs[h], sizeof(g_fhe_ctxs[h]));
        }
        for (int i = 0; i < MAX_FHE_CTS; i++) g_fhe_cts[i].in_use = 0;
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    /* 2. Zero-Knowledge Post-Quantum Auth Builtins */
    if (strcmp(name, "ZkPqRegister") == 0 && argc >= 1) {
        AKSValue uv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        const char *u = ExtCStr(uv);
        int h = -1;
        for (int i = 0; i < MAX_ZK_IDS; i++) if (!g_zk_ids[i].in_use) { h = i; break; }
        if (h >= 0 && AksZkPqGenerateIdentity(g_zk_ids[h].pk, g_zk_ids[h].sk) && AksZkPqRegisterUser(u, g_zk_ids[h].pk)) {
            g_zk_ids[h].in_use = 1;
            snprintf(g_zk_ids[h].username, sizeof(g_zk_ids[h].username), "%s", u);
        } else {
            h = -1;
        }
        ValFree(&uv);
        *(*stacktopptr)++ = ValInt(h);
        return 1;
    }
    if (strcmp(name, "ZkPqChallenge") == 0 && argc >= 2) {
        AKSValue ttl_v = (*stacktopptr)[-1];
        AKSValue orig_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = -1;
        for (int i = 0; i < MAX_ZK_IDS; i++) if (!g_zk_chal_slots[i].in_use) { h = i; break; }
        if (h >= 0 && AksZkPqIssueChallenge(ExtCStr(orig_v), ValToInt(ttl_v), &g_zk_chal_slots[h].chal, &g_zk_chal_slots[h].ctx_id)) {
            g_zk_chal_slots[h].in_use = 1;
        } else {
            h = -1;
        }
        ValFree(&orig_v); ValFree(&ttl_v);
        *(*stacktopptr)++ = ValInt(h);
        return 1;
    }
    if (strcmp(name, "ZkPqCreateProof") == 0 && argc >= 3) {
        AKSValue orig_v = (*stacktopptr)[-1];
        AKSValue ch_v = (*stacktopptr)[-2];
        AKSValue id_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        int idh = (int)ValToInt(id_v), chh = (int)ValToInt(ch_v);
        int ph = -1;
        if (idh >= 0 && idh < MAX_ZK_IDS && g_zk_ids[idh].in_use &&
            chh >= 0 && chh < MAX_ZK_IDS && g_zk_chal_slots[chh].in_use) {
            for (int i = 0; i < MAX_ZK_PROOFS; i++) if (!g_zk_proofs[i].in_use) { ph = i; break; }
            if (ph >= 0 && AksZkPqCreateProof(g_zk_ids[idh].username, g_zk_ids[idh].sk,
                                              &g_zk_chal_slots[chh].chal, ExtCStr(orig_v),
                                              &g_zk_proofs[ph].proof, g_zk_proofs[ph].client_k)) {
                g_zk_proofs[ph].in_use = 1;
                g_zk_proofs[ph].server_ctx_id = g_zk_chal_slots[chh].ctx_id;
            } else {
                ph = -1;
            }
        }
        ValFree(&id_v); ValFree(&ch_v); ValFree(&orig_v);
        *(*stacktopptr)++ = ValInt(ph);
        return 1;
    }
    if (strcmp(name, "ZkPqVerifyProof") == 0 && argc >= 1) {
        AKSValue pv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int ph = (int)ValToInt(pv);
        ValFree(&pv);
        AksAuthVerifyReport rep = {0};
        char ck_hex[65] = {0};
        if (ph >= 0 && ph < MAX_ZK_PROOFS && g_zk_proofs[ph].in_use) {
            AksZkPqVerifyProof(g_zk_proofs[ph].server_ctx_id, &g_zk_proofs[ph].proof, &rep);
            BytesToHexStr(g_zk_proofs[ph].client_k, 32, ck_hex);
        }
        AKSValue res = ValArr(6);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.authenticated);
        ra->items[1] = ValBool(rep.origin_bound);
        ra->items[2] = ValBool(rep.pq_session_matched && strcmp(ck_hex, rep.session_key_hex) == 0);
        ra->items[3] = ValBool(rep.replay_blocked);
        ra->items[4] = ValStr(rep.session_key_hex);
        ra->items[5] = ValStr(rep.failure_reason);
        ra->count = 6;
        *(*stacktopptr)++ = res;
        return 1;
    }

    /* 3. Linear Asset Conservation & Ledger Audit */
    if (strcmp(name, "AssetConservationVerify") == 0 && argc >= 1) {
        AKSValue src_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        AksAssetVerifyReport rep = {0};
        AksMirVerifyAssetConservation(ExtCStr(src_v), &rep);
        ValFree(&src_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.valid);
        ra->items[1] = ValInt(rep.violations);
        ra->items[2] = ValInt(rep.linear_assets_tracked);
        ra->items[3] = ValInt(rep.transfers_verified);
        ra->items[4] = ValStr(rep.reason);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "LedgerVerifyTxFlow") == 0 && argc >= 3) {
        AKSValue burn_v = (*stacktopptr)[-1];
        AKSValue xfer_v = (*stacktopptr)[-2];
        AKSValue mint_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        int64_t m = ValToInt(mint_v), x = ValToInt(xfer_v), b = ValToInt(burn_v);
        ValFree(&mint_v); ValFree(&xfer_v); ValFree(&burn_v);
        AksLedger *lg = AksLedgerCreate();
        AksLedgerReport rep = {0};
        int ok = lg != NULL;
        ok = ok && AksLedgerMint(lg, "alice", m, &rep);
        ok = ok && AksLedgerTransfer(lg, "alice", "bob", x, &rep);
        ok = ok && AksLedgerBurn(lg, "bob", b, &rep);
        ok = ok && AksLedgerAudit(lg, &rep);
        int64_t abal = lg ? AksLedgerBalance(lg, "alice") : 0;
        int64_t bbal = lg ? AksLedgerBalance(lg, "bob") : 0;
        if (lg) AksLedgerFree(lg);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValInt(rep.total_supply);
        ra->items[2] = ValInt(abal);
        ra->items[3] = ValInt(bbal);
        ra->items[4] = ValStr(rep.state_hash_hex);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    /* 4. Language-Native CRDT Fabric */
    if (strcmp(name, "CrdtNew") == 0 && argc >= 1) {
        AKSValue rv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        uint32_t rid = (uint32_t)ValToInt(rv);
        ValFree(&rv);
        int h = -1;
        for (int i = 0; i < MAX_CRDT_SLOTS; i++) if (!g_crdt_slots[i].in_use) { h = i; break; }
        if (h >= 0) {
            g_crdt_slots[h].in_use = 1;
            AksCrdtInit(&g_crdt_slots[h].rep, rid);
        }
        *(*stacktopptr)++ = ValInt(h);
        return 1;
    }
    if (strcmp(name, "CrdtCounterAdd") == 0 && argc >= 2) {
        AKSValue dv = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv); int64_t d = ValToInt(dv);
        ValFree(&hv); ValFree(&dv);
        int ok = (h >= 0 && h < MAX_CRDT_SLOTS && g_crdt_slots[h].in_use);
        if (ok) AksCrdtCounterAdd(&g_crdt_slots[h].rep, d);
        *(*stacktopptr)++ = ValInt(ok ? AksCrdtCounterValue(&g_crdt_slots[h].rep) : 0);
        return 1;
    }
    if (strcmp(name, "CrdtSetAdd") == 0 && argc >= 2) {
        AKSValue ev = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv);
        int ok = (h >= 0 && h < MAX_CRDT_SLOTS && g_crdt_slots[h].in_use) &&
                 AksCrdtSetAdd(&g_crdt_slots[h].rep, ExtCStr(ev));
        ValFree(&hv); ValFree(&ev);
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }
    if (strcmp(name, "CrdtSetRemove") == 0 && argc >= 2) {
        AKSValue ev = (*stacktopptr)[-1];
        AKSValue hv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int h = (int)ValToInt(hv);
        int ok = (h >= 0 && h < MAX_CRDT_SLOTS && g_crdt_slots[h].in_use) &&
                 AksCrdtSetRemove(&g_crdt_slots[h].rep, ExtCStr(ev));
        ValFree(&hv); ValFree(&ev);
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }
    if (strcmp(name, "CrdtMapPut") == 0 && argc >= 4) {
        AKSValue tsv = (*stacktopptr)[-1];
        AKSValue vv = (*stacktopptr)[-2];
        AKSValue kv = (*stacktopptr)[-3];
        AKSValue hv = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        int h = (int)ValToInt(hv);
        int ok = (h >= 0 && h < MAX_CRDT_SLOTS && g_crdt_slots[h].in_use) &&
                 AksCrdtMapPut(&g_crdt_slots[h].rep, ExtCStr(kv), ExtCStr(vv), (uint64_t)ValToInt(tsv));
        ValFree(&hv); ValFree(&kv); ValFree(&vv); ValFree(&tsv);
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }
    if (strcmp(name, "CrdtMerge") == 0 && argc >= 2) {
        AKSValue sv = (*stacktopptr)[-1];
        AKSValue dv = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int d = (int)ValToInt(dv), s = (int)ValToInt(sv);
        ValFree(&dv); ValFree(&sv);
        int ok = (d >= 0 && d < MAX_CRDT_SLOTS && g_crdt_slots[d].in_use &&
                  s >= 0 && s < MAX_CRDT_SLOTS && g_crdt_slots[s].in_use) &&
                 AksCrdtMerge(&g_crdt_slots[d].rep, &g_crdt_slots[s].rep);
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }
    if (strcmp(name, "CrdtStateHash") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        char hex[65] = {0};
        if (h >= 0 && h < MAX_CRDT_SLOTS && g_crdt_slots[h].in_use) {
            AksCrdtStateHash(&g_crdt_slots[h].rep, hex);
        }
        *(*stacktopptr)++ = ValStr(hex);
        return 1;
    }
    if (strcmp(name, "CrdtInspect") == 0 && argc >= 3) {
        AKSValue key_v = (*stacktopptr)[-1];
        AKSValue elem_v = (*stacktopptr)[-2];
        AKSValue hv = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        int h = (int)ValToInt(hv);
        int64_t cnt = 0; int has_e = 0, scnt = 0;
        const char *mval = "";
        if (h >= 0 && h < MAX_CRDT_SLOTS && g_crdt_slots[h].in_use) {
            cnt = AksCrdtCounterValue(&g_crdt_slots[h].rep);
            has_e = AksCrdtSetContains(&g_crdt_slots[h].rep, ExtCStr(elem_v));
            scnt = AksCrdtSetCount(&g_crdt_slots[h].rep);
            mval = AksCrdtMapGet(&g_crdt_slots[h].rep, ExtCStr(key_v));
        }
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValInt(cnt);
        ra->items[1] = ValBool(has_e);
        ra->items[2] = ValInt(scnt);
        ra->items[3] = ValStr(mval);
        ra->count = 4;
        ValFree(&hv); ValFree(&elem_v); ValFree(&key_v);
        *(*stacktopptr)++ = res;
        return 1;
    }
    if (strcmp(name, "CrdtFree") == 0 && argc >= 1) {
        AKSValue hv = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int h = (int)ValToInt(hv);
        ValFree(&hv);
        if (h >= 0 && h < MAX_CRDT_SLOTS) g_crdt_slots[h].in_use = 0;
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    /* 5. Self-Synthesizing Semantic Schema Bridge */
    if (strcmp(name, "BridgeTransform") == 0 && argc >= 3) {
        AKSValue svals_v = (*stacktopptr)[-1];
        AKSValue dspecs_v = (*stacktopptr)[-2];
        AKSValue sspecs_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;

        SemSchema ss = {0}, ds = {0};
        if (ValKind(sspecs_v) == VALARR && ValToArr(sspecs_v)) {
            AKSArray *a = ValToArr(sspecs_v);
            for (int i = 0; i < a->count && ss.field_count < SEM_MAX_FIELDS; i++) {
                if (ValKind(a->items[i]) == VALARR && ValToArr(a->items[i]) && ValToArr(a->items[i])->count >= 5) {
                    AKSArray *f = ValToArr(a->items[i]);
                    SemFieldDef *fd = &ss.fields[ss.field_count++];
                    snprintf(fd->name, sizeof(fd->name), "%s", ExtCStr(f->items[0]));
                    snprintf(fd->alias, sizeof(fd->alias), "%s", ExtCStr(f->items[1]));
                    fd->type = (SemFieldType)ValToInt(f->items[2]);
                    fd->unit = (SemUnit)ValToInt(f->items[3]);
                    fd->required = ValToBool(f->items[4]);
                }
            }
        }
        if (ValKind(dspecs_v) == VALARR && ValToArr(dspecs_v)) {
            AKSArray *a = ValToArr(dspecs_v);
            for (int i = 0; i < a->count && ds.field_count < SEM_MAX_FIELDS; i++) {
                if (ValKind(a->items[i]) == VALARR && ValToArr(a->items[i]) && ValToArr(a->items[i])->count >= 5) {
                    AKSArray *f = ValToArr(a->items[i]);
                    SemFieldDef *fd = &ds.fields[ds.field_count++];
                    snprintf(fd->name, sizeof(fd->name), "%s", ExtCStr(f->items[0]));
                    snprintf(fd->alias, sizeof(fd->alias), "%s", ExtCStr(f->items[1]));
                    fd->type = (SemFieldType)ValToInt(f->items[2]);
                    fd->unit = (SemUnit)ValToInt(f->items[3]);
                    fd->required = ValToBool(f->items[4]);
                }
            }
        }

        BridgePlan plan = {0};
        BridgeValue svals[SEM_MAX_FIELDS] = {0}, dvals[SEM_MAX_FIELDS] = {0};
        int sv_cnt = 0;
        if (ValKind(svals_v) == VALARR && ValToArr(svals_v)) {
            AKSArray *a = ValToArr(svals_v);
            sv_cnt = a->count < SEM_MAX_FIELDS ? a->count : SEM_MAX_FIELDS;
            for (int i = 0; i < sv_cnt; i++) {
                if (ValKind(a->items[i]) == VALFLOAT) {
                    svals[i].type = SEM_TY_FLOAT; svals[i].fval = ValToFloat(a->items[i]);
                } else if (ValKind(a->items[i]) == VALSTR) {
                    svals[i].type = SEM_TY_STR;
                    snprintf(svals[i].sval, sizeof(svals[i].sval), "%s", ExtCStr(a->items[i]));
                } else if (ValKind(a->items[i]) == VALBOOL) {
                    svals[i].type = SEM_TY_BOOL; svals[i].ival = ValToBool(a->items[i]);
                } else {
                    svals[i].type = SEM_TY_INT; svals[i].ival = ValToInt(a->items[i]);
                }
            }
        }

        int compiled = AksBridgeCompilePlan(&ss, &ds, &plan);
        int exec_ok = compiled ? AksBridgeExecute(&plan, svals, sv_cnt, dvals, SEM_MAX_FIELDS) : 0;

        ValFree(&sspecs_v); ValFree(&dspecs_v); ValFree(&svals_v);
        AKSValue out_arr = ValArr(ds.field_count > 0 ? ds.field_count : 1);
        AKSArray *oa = ValToArr(out_arr);
        if (exec_ok) {
            for (int i = 0; i < plan.dst_count; i++) {
                if (dvals[i].type == SEM_TY_FLOAT) oa->items[i] = ValFloat(dvals[i].fval);
                else if (dvals[i].type == SEM_TY_STR) oa->items[i] = ValStr(dvals[i].sval);
                else if (dvals[i].type == SEM_TY_BOOL) oa->items[i] = ValBool(dvals[i].ival != 0);
                else oa->items[i] = ValInt(dvals[i].ival);
            }
            oa->count = plan.dst_count;
        }

        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(compiled && exec_ok);
        ra->items[1] = ValInt(plan.conversions_applied);
        ra->items[2] = out_arr;
        ra->items[3] = ValStr(plan.error_msg);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    /* 6. Causal Root-Cause Diagnosis & Verified Hot-Patch Synthesis */
    if (strcmp(name, "CausalDiagnosePatch") == 0 && argc >= 5) {
        AKSValue safe_v = (*stacktopptr)[-1];
        AKSValue fails_v = (*stacktopptr)[-2];
        AKSValue pass_v = (*stacktopptr)[-3];
        AKSValue fn_v = (*stacktopptr)[-4];
        AKSValue src_v = (*stacktopptr)[-5];
        *stacktopptr -= 5;

        int64_t pargs[32] = {0}, fargs[32] = {0};
        int pcnt = 0, fcnt = 0;
        if (ValKind(pass_v) == VALARR && ValToArr(pass_v)) {
            AKSArray *a = ValToArr(pass_v);
            pcnt = a->count < 32 ? a->count : 32;
            for (int i = 0; i < pcnt; i++) pargs[i] = ValToInt(a->items[i]);
        }
        if (ValKind(fails_v) == VALARR && ValToArr(fails_v)) {
            AKSArray *a = ValToArr(fails_v);
            fcnt = a->count < 32 ? a->count : 32;
            for (int i = 0; i < fcnt; i++) fargs[i] = ValToInt(a->items[i]);
        }

        AksCausalRepairReport rep = {0};
        int ok = AksCausalDiagnoseAndPatch(ExtCStr(src_v), ExtCStr(fn_v),
                                           pargs, pcnt, fargs, fcnt, ValToInt(safe_v), &rep);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&pass_v); ValFree(&fails_v); ValFree(&safe_v);

        AKSValue res = ValArr(8);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValBool(rep.localized);
        ra->items[2] = ValBool(rep.repaired);
        ra->items[3] = ValBool(rep.pcc_certified);
        ra->items[4] = ValInt(rep.regressions);
        ra->items[5] = ValInt(rep.failing_healed);
        ra->items[6] = ValStr(rep.root_cause);
        ra->items[7] = ValStr(rep.cert_digest_hex);
        ra->count = 8;
        *(*stacktopptr)++ = res;
        return 1;
    }

    return 0;
}
