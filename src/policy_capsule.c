// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "policy_capsule.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

static int64_t PolicyNowUnixMs(void) {
#ifdef _WIN32
    FILETIME ft;
    ULARGE_INTEGER uli;
    GetSystemTimeAsFileTime(&ft);
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    const uint64_t epoch_diff = 116444736000000000ULL;
    if (uli.QuadPart <= epoch_diff) return 0;
    return (int64_t)((uli.QuadPart - epoch_diff) / 10000ULL);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
#endif
}

typedef struct {
    uint8_t capsule_id[16];
    uint8_t master_secret[32];
    uint32_t reads_used;
    uint32_t max_reads;
    int shredded;
    int in_use;
} PolicyLedgerEntry;

#define POLICY_LEDGER_INIT_CAP 1024
static PolicyLedgerEntry *g_policy_ledger = NULL;
static int g_policy_ledger_cap = 0;

#ifdef _WIN32
static CRITICAL_SECTION g_policy_cs;
static volatile long g_policy_cs_init = 0;
static void PolicyLock(void) {
    if (InterlockedCompareExchange(&g_policy_cs_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_policy_cs);
        InterlockedExchange(&g_policy_cs_init, 2);
    }
    while (g_policy_cs_init != 2) {}
    EnterCriticalSection(&g_policy_cs);
}
static void PolicyUnlock(void) { LeaveCriticalSection(&g_policy_cs); }
#else
static pthread_mutex_t g_policy_mtx = PTHREAD_MUTEX_INITIALIZER;
static void PolicyLock(void) { pthread_mutex_lock(&g_policy_mtx); }
static void PolicyUnlock(void) { pthread_mutex_unlock(&g_policy_mtx); }
#endif

static int CtEqualBytes(const uint8_t *a, const uint8_t *b, size_t n) {
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static PolicyLedgerEntry *LedgerFindLocked(const uint8_t id[16]) {
    if (!g_policy_ledger) return NULL;
    for (int i = 0; i < g_policy_ledger_cap; i++) {
        if (g_policy_ledger[i].in_use && memcmp(g_policy_ledger[i].capsule_id, id, 16) == 0) {
            return &g_policy_ledger[i];
        }
    }
    return NULL;
}

static PolicyLedgerEntry *LedgerAllocLocked(const uint8_t id[16], const uint8_t master[32], uint32_t max_reads) {
    if (!g_policy_ledger) {
        g_policy_ledger = (PolicyLedgerEntry *)calloc(POLICY_LEDGER_INIT_CAP, sizeof(PolicyLedgerEntry));
        if (!g_policy_ledger) return NULL;
        g_policy_ledger_cap = POLICY_LEDGER_INIT_CAP;
    }
    PolicyLedgerEntry *e = LedgerFindLocked(id);
    if (!e) {
        for (int i = 0; i < g_policy_ledger_cap; i++) {
            if (!g_policy_ledger[i].in_use) {
                e = &g_policy_ledger[i];
                break;
            }
        }
    }
    if (!e) {
        for (int i = 0; i < g_policy_ledger_cap; i++) {
            if (g_policy_ledger[i].in_use && g_policy_ledger[i].shredded) {
                e = &g_policy_ledger[i];
                AksCryptoSecureZero(e, sizeof(*e));
                break;
            }
        }
    }
    if (!e) {
        int new_cap = g_policy_ledger_cap * 2;
        PolicyLedgerEntry *nb = (PolicyLedgerEntry *)realloc(
            g_policy_ledger, (size_t)new_cap * sizeof(PolicyLedgerEntry));
        if (!nb) return NULL;
        memset(nb + g_policy_ledger_cap, 0,
               (size_t)(new_cap - g_policy_ledger_cap) * sizeof(PolicyLedgerEntry));
        e = &nb[g_policy_ledger_cap];
        g_policy_ledger = nb;
        g_policy_ledger_cap = new_cap;
    }
    memcpy(e->capsule_id, id, 16);
    memcpy(e->master_secret, master, 32);
    e->reads_used = 0;
    e->max_reads = max_reads;
    e->shredded = 0;
    e->in_use = 1;
    return e;
}

static void DerivePrincipalHash(const char *token, uint8_t out[32]) {
    uint8_t h64[64];
    const char *t = token ? token : "";
    const char *dom = "AKS-POLICY-PRINCIPAL-V1:";
    size_t dlen = strlen(dom);
    size_t tlen = strlen(t);
    uint8_t stack_buf[512];
    if (dlen + tlen <= sizeof(stack_buf)) {
        memcpy(stack_buf, dom, dlen);
        memcpy(stack_buf + dlen, t, tlen);
        AksCryptoHash(h64, stack_buf, (uint64_t)(dlen + tlen));
        AksCryptoSecureZero(stack_buf, dlen + tlen);
    } else {
        uint8_t *dyn = (uint8_t *)malloc(dlen + tlen);
        if (dyn) {
            memcpy(dyn, dom, dlen);
            memcpy(dyn + dlen, t, tlen);
            AksCryptoHash(h64, dyn, (uint64_t)(dlen + tlen));
            AksCryptoSecureZero(dyn, dlen + tlen);
            free(dyn);
        } else {
            memset(h64, 0, sizeof(h64));
        }
    }
    memcpy(out, h64, 32);
    AksCryptoSecureZero(h64, sizeof(h64));
}

#define POLICY_HDR_CORE_BYTES 132
#define POLICY_MAC_OFF        132
#define POLICY_SIG_OFF        164
#define POLICY_CIPHER_OFF     228

static void DeriveKeysAndStream(const uint8_t master[32],
                                const uint8_t hdr_core[POLICY_HDR_CORE_BYTES],
                                uint8_t enc_key[32], uint8_t mac_key[32]) {
    uint8_t inp[32 + POLICY_HDR_CORE_BYTES];
    uint8_t digest[64];
    memcpy(inp, master, 32);
    memcpy(inp + 32, hdr_core, POLICY_HDR_CORE_BYTES);
    AksCryptoHash(digest, inp, sizeof(inp));
    memcpy(enc_key, digest, 32);
    memcpy(mac_key, digest + 32, 32);
    AksCryptoSecureZero(inp, sizeof(inp));
    AksCryptoSecureZero(digest, sizeof(digest));
}

static void XorStreamCrypt(const uint8_t enc_key[32], const uint8_t nonce[16],
                           const uint8_t *in, uint8_t *out, size_t len) {
    uint8_t block_in[32 + 16 + 8];
    uint8_t keystream[64];
    memcpy(block_in, enc_key, 32);
    memcpy(block_in + 32, nonce, 16);
    uint64_t ctr = 0;
    size_t pos = 0;
    while (pos < len) {
        memcpy(block_in + 48, &ctr, 8);
        AksCryptoHash(keystream, block_in, sizeof(block_in));
        size_t take = len - pos;
        if (take > 64) take = 64;
        for (size_t i = 0; i < take; i++) {
            out[pos + i] = (uint8_t)(in[pos + i] ^ keystream[i]);
        }
        pos += take;
        ctr++;
    }
    AksCryptoSecureZero(block_in, sizeof(block_in));
    AksCryptoSecureZero(keystream, sizeof(keystream));
}

static void ComputeCapsuleMac(const uint8_t mac_key[32],
                              const uint8_t hdr_core[POLICY_HDR_CORE_BYTES],
                              const uint8_t *cipher, size_t cipher_len,
                              uint8_t out_mac[32]) {
    size_t mlen = 32 + POLICY_HDR_CORE_BYTES + cipher_len;
    uint8_t *mbuf = (uint8_t *)malloc(mlen);
    if (!mbuf) { memset(out_mac, 0, 32); return; }
    memcpy(mbuf, mac_key, 32);
    memcpy(mbuf + 32, hdr_core, POLICY_HDR_CORE_BYTES);
    if (cipher_len > 0 && cipher) memcpy(mbuf + 32 + POLICY_HDR_CORE_BYTES, cipher, cipher_len);
    uint8_t full[64];
    AksCryptoHash(full, mbuf, (uint64_t)mlen);
    memcpy(out_mac, full, 32);
    AksCryptoSecureZero(mbuf, mlen);
    AksCryptoSecureZero(full, sizeof(full));
    free(mbuf);
}

static void IdToHex(const uint8_t id[16], char out_hex[33]) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out_hex[i * 2] = hx[(id[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hx[id[i] & 0xF];
    }
    out_hex[32] = '\0';
}

static int HexToId(const char *hex, uint8_t out[16]) {
    if (!hex || strlen(hex) != 32) return 0;
    for (int i = 0; i < 16; i++) {
        unsigned int v = 0;
        if (sscanf(hex + i * 2, "%2x", &v) != 1) return 0;
        out[i] = (uint8_t)v;
    }
    return 1;
}

static void ShredBlobInPlace(uint8_t *blob, size_t blob_len) {
    if (!blob || blob_len == 0) return;
    if (blob_len > 24) {
        AksCryptoRandomBytes(blob + 24, (uint64_t)(blob_len - 24));
        AksCryptoSecureZero(blob + 24, blob_len - 24);
        memcpy(blob, "AKSSHRED", 8);
    } else {
        AksCryptoSecureZero(blob, blob_len);
    }
}

int AksPolicySeal(const uint8_t *plaintext, size_t plaintext_len,
                  const PolicyCapsuleSpec *policy,
                  uint8_t **out_blob, size_t *out_len,
                  char out_capsule_id_hex[33]) {
    if (!out_blob || !out_len || (!plaintext && plaintext_len > 0)) return POLICY_ERR_BAD_ARG;
    *out_blob = NULL;
    *out_len = 0;
    if (plaintext_len > (size_t)0x3FFFFFFFu) return POLICY_ERR_BAD_ARG;

    uint8_t capsule_id[16], master_secret[32], nonce[16], pk[32], sk[64], principal_hash[32];
    AksCryptoRandomBytes(capsule_id, 16);
    AksCryptoRandomBytes(master_secret, 32);
    AksCryptoRandomBytes(nonce, 16);
    AksCryptoSignKeypair(pk, sk);
    DerivePrincipalHash(policy ? policy->principal_token : "", principal_hash);

    int64_t now_ms = PolicyNowUnixMs();
    int64_t exp_ms = (policy && policy->ttl_ms > 0) ? (now_ms + policy->ttl_ms) : 0;
    uint32_t max_reads = policy ? policy->max_reads : 0;
    uint32_t flags = (policy && policy->allow_export) ? 1u : 0u;
    uint32_t plen32 = (uint32_t)plaintext_len;

    size_t total = POLICY_CIPHER_OFF + plaintext_len;
    uint8_t *blob = (uint8_t *)calloc(1, total);
    if (!blob) {
        AksCryptoSecureZero(master_secret, sizeof(master_secret));
        AksCryptoSecureZero(sk, sizeof(sk));
        return POLICY_ERR_BAD_ARG;
    }

    memcpy(blob, "AKSPOL01", 8);
    memcpy(blob + 8, capsule_id, 16);
    memcpy(blob + 24, pk, 32);
    memcpy(blob + 56, nonce, 16);
    memcpy(blob + 72, &now_ms, 8);
    memcpy(blob + 80, &exp_ms, 8);
    memcpy(blob + 88, &max_reads, 4);
    memcpy(blob + 92, &flags, 4);
    memcpy(blob + 96, principal_hash, 32);
    memcpy(blob + 128, &plen32, 4);

    uint8_t enc_key[32], mac_key[32];
    DeriveKeysAndStream(master_secret, blob, enc_key, mac_key);
    if (plaintext_len > 0) {
        XorStreamCrypt(enc_key, nonce, plaintext, blob + POLICY_CIPHER_OFF, plaintext_len);
    }
    ComputeCapsuleMac(mac_key, blob, blob + POLICY_CIPHER_OFF, plaintext_len, blob + POLICY_MAC_OFF);

    size_t msg_len = POLICY_HDR_CORE_BYTES + plaintext_len;
    uint8_t *msg = (uint8_t *)malloc(msg_len);
    uint8_t *sm = (uint8_t *)malloc(msg_len + 64);
    if (!msg || !sm) {
        free(msg); free(sm);
        AksCryptoSecureZero(blob, total);
        free(blob);
        AksCryptoSecureZero(master_secret, sizeof(master_secret));
        AksCryptoSecureZero(enc_key, sizeof(enc_key));
        AksCryptoSecureZero(mac_key, sizeof(mac_key));
        AksCryptoSecureZero(sk, sizeof(sk));
        return POLICY_ERR_BAD_ARG;
    }
    memcpy(msg, blob, POLICY_HDR_CORE_BYTES);
    if (plaintext_len > 0) memcpy(msg + POLICY_HDR_CORE_BYTES, blob + POLICY_CIPHER_OFF, plaintext_len);
    uint64_t smlen = 0;
    AksCryptoSign(sm, &smlen, msg, (uint64_t)msg_len, sk);
    memcpy(blob + POLICY_SIG_OFF, sm, 64);

    PolicyLock();
    LedgerAllocLocked(capsule_id, master_secret, max_reads);
    PolicyUnlock();

    if (out_capsule_id_hex) IdToHex(capsule_id, out_capsule_id_hex);

    AksCryptoSecureZero(msg, msg_len);
    AksCryptoSecureZero(sm, msg_len + 64);
    free(msg); free(sm);
    AksCryptoSecureZero(master_secret, sizeof(master_secret));
    AksCryptoSecureZero(enc_key, sizeof(enc_key));
    AksCryptoSecureZero(mac_key, sizeof(mac_key));
    AksCryptoSecureZero(sk, sizeof(sk));

    *out_blob = blob;
    *out_len = total;
    return POLICY_OK;
}

int AksPolicyOpen(uint8_t *blob, size_t blob_len,
                  const char *principal_token,
                  uint8_t **out_plain, size_t *out_plain_len,
                  PolicyOpenReport *report_out) {
    PolicyOpenReport rep;
    memset(&rep, 0, sizeof(rep));
    if (out_plain) *out_plain = NULL;
    if (out_plain_len) *out_plain_len = 0;
    if (!blob || blob_len < POLICY_CIPHER_OFF) {
        rep.status = POLICY_ERR_FORMAT;
        if (report_out) *report_out = rep;
        return POLICY_ERR_FORMAT;
    }
    if (memcmp(blob, "AKSSHRED", 8) == 0) {
        IdToHex(blob + 8, rep.capsule_id_hex);
        rep.shredded = 1;
        rep.status = POLICY_ERR_SHREDDED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_SHREDDED;
    }
    if (memcmp(blob, "AKSPOL01", 8) != 0) {
        rep.status = POLICY_ERR_FORMAT;
        if (report_out) *report_out = rep;
        return POLICY_ERR_FORMAT;
    }

    uint8_t capsule_id[16], pk[32], nonce[16], cap_principal[32], tok_principal[32];
    int64_t created_ms = 0, expiry_ms = 0;
    uint32_t max_reads = 0, plen32 = 0;
    memcpy(capsule_id, blob + 8, 16);
    memcpy(pk, blob + 24, 32);
    memcpy(nonce, blob + 56, 16);
    memcpy(&created_ms, blob + 72, 8);
    memcpy(&expiry_ms, blob + 80, 8);
    memcpy(&max_reads, blob + 88, 4);
    memcpy(cap_principal, blob + 96, 32);
    memcpy(&plen32, blob + 128, 4);
    IdToHex(capsule_id, rep.capsule_id_hex);
    rep.max_reads = max_reads;
    rep.expiry_unix_ms = expiry_ms;

    if ((size_t)plen32 + POLICY_CIPHER_OFF != blob_len) {
        ShredBlobInPlace(blob, blob_len);
        rep.shredded = 1;
        rep.status = POLICY_ERR_TAMPERED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_TAMPERED;
    }

    size_t msg_len = POLICY_HDR_CORE_BYTES + plen32;
    uint8_t *sm = (uint8_t *)malloc(msg_len + 64);
    uint8_t *opened = (uint8_t *)malloc(msg_len + 64);
    if (!sm || !opened) {
        free(sm); free(opened);
        rep.status = POLICY_ERR_BAD_ARG;
        if (report_out) *report_out = rep;
        return POLICY_ERR_BAD_ARG;
    }
    memcpy(sm, blob + POLICY_SIG_OFF, 64);
    memcpy(sm + 64, blob, POLICY_HDR_CORE_BYTES);
    if (plen32 > 0) memcpy(sm + 64 + POLICY_HDR_CORE_BYTES, blob + POLICY_CIPHER_OFF, plen32);
    uint64_t mlen = 0;
    int sig_ok = (AksCryptoSignOpen(opened, &mlen, sm, (uint64_t)(msg_len + 64), pk) == 0 &&
                  mlen == (uint64_t)msg_len);
    AksCryptoSecureZero(sm, msg_len + 64);
    AksCryptoSecureZero(opened, msg_len + 64);
    free(sm); free(opened);

    if (!sig_ok) {
        PolicyLock();
        PolicyLedgerEntry *le = LedgerFindLocked(capsule_id);
        if (le) { le->shredded = 1; AksCryptoSecureZero(le->master_secret, 32); }
        PolicyUnlock();
        ShredBlobInPlace(blob, blob_len);
        rep.shredded = 1;
        rep.status = POLICY_ERR_TAMPERED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_TAMPERED;
    }

    int64_t now_ms = PolicyNowUnixMs();
    if (expiry_ms > 0 && now_ms > expiry_ms) {
        PolicyLock();
        PolicyLedgerEntry *le = LedgerFindLocked(capsule_id);
        if (le) { le->shredded = 1; AksCryptoSecureZero(le->master_secret, 32); }
        PolicyUnlock();
        ShredBlobInPlace(blob, blob_len);
        rep.shredded = 1;
        rep.status = POLICY_ERR_EXPIRED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_EXPIRED;
    }

    DerivePrincipalHash(principal_token ? principal_token : "", tok_principal);
    int auth_ok = CtEqualBytes(cap_principal, tok_principal, 32);
    AksCryptoSecureZero(tok_principal, sizeof(tok_principal));
    if (!auth_ok) {
        rep.status = POLICY_ERR_UNAUTHORIZED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_UNAUTHORIZED;
    }

    uint8_t master_copy[32];
    PolicyLock();
    PolicyLedgerEntry *le = LedgerFindLocked(capsule_id);
    if (!le || le->shredded || (le->max_reads > 0 && le->reads_used >= le->max_reads)) {
        if (le) { le->shredded = 1; AksCryptoSecureZero(le->master_secret, 32); }
        PolicyUnlock();
        ShredBlobInPlace(blob, blob_len);
        rep.shredded = 1;
        rep.status = POLICY_ERR_SHREDDED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_SHREDDED;
    }
    memcpy(master_copy, le->master_secret, 32);
    PolicyUnlock();

    uint8_t enc_key[32], mac_key[32], expected_mac[32];
    DeriveKeysAndStream(master_copy, blob, enc_key, mac_key);
    ComputeCapsuleMac(mac_key, blob, blob + POLICY_CIPHER_OFF, plen32, expected_mac);
    int mac_ok = CtEqualBytes(expected_mac, blob + POLICY_MAC_OFF, 32);
    AksCryptoSecureZero(master_copy, sizeof(master_copy));
    AksCryptoSecureZero(expected_mac, sizeof(expected_mac));

    if (!mac_ok) {
        AksCryptoSecureZero(enc_key, sizeof(enc_key));
        AksCryptoSecureZero(mac_key, sizeof(mac_key));
        PolicyLock();
        le = LedgerFindLocked(capsule_id);
        if (le) { le->shredded = 1; AksCryptoSecureZero(le->master_secret, 32); }
        PolicyUnlock();
        ShredBlobInPlace(blob, blob_len);
        rep.shredded = 1;
        rep.status = POLICY_ERR_TAMPERED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_TAMPERED;
    }

    uint8_t *plain = (uint8_t *)malloc((size_t)plen32 + 1);
    if (!plain) {
        AksCryptoSecureZero(enc_key, sizeof(enc_key));
        AksCryptoSecureZero(mac_key, sizeof(mac_key));
        rep.status = POLICY_ERR_BAD_ARG;
        if (report_out) *report_out = rep;
        return POLICY_ERR_BAD_ARG;
    }
    if (plen32 > 0) {
        XorStreamCrypt(enc_key, nonce, blob + POLICY_CIPHER_OFF, plain, plen32);
    }
    plain[plen32] = '\0';
    AksCryptoSecureZero(enc_key, sizeof(enc_key));
    AksCryptoSecureZero(mac_key, sizeof(mac_key));

    PolicyLock();
    le = LedgerFindLocked(capsule_id);
    if (!le || le->shredded || (le->max_reads > 0 && le->reads_used >= le->max_reads)) {
        PolicyUnlock();
        AksCryptoSecureZero(plain, plen32 + 1);
        free(plain);
        ShredBlobInPlace(blob, blob_len);
        rep.shredded = 1;
        rep.status = POLICY_ERR_SHREDDED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_SHREDDED;
    }
    le->reads_used++;
    rep.reads_used = le->reads_used;
    rep.max_reads = le->max_reads;
    rep.reads_remaining = (le->max_reads > 0 && le->max_reads >= le->reads_used)
                          ? (le->max_reads - le->reads_used) : 0;
    if (le->max_reads > 0 && le->reads_used >= le->max_reads) {
        le->shredded = 1;
        AksCryptoSecureZero(le->master_secret, 32);
        rep.shredded = 1;
    }
    PolicyUnlock();

    if (rep.shredded) ShredBlobInPlace(blob, blob_len);
    if (out_plain) *out_plain = plain;
    else { AksCryptoSecureZero(plain, plen32 + 1); free(plain); }
    if (out_plain_len) *out_plain_len = plen32;
    rep.status = POLICY_OK;
    if (report_out) *report_out = rep;
    return POLICY_OK;
}

int AksPolicyShred(uint8_t *blob, size_t blob_len, const char *capsule_id_hex) {
    uint8_t cid[16];
    int has_id = 0;
    if (capsule_id_hex && HexToId(capsule_id_hex, cid)) {
        has_id = 1;
    } else if (blob && blob_len >= 24 &&
               (memcmp(blob, "AKSPOL01", 8) == 0 || memcmp(blob, "AKSSHRED", 8) == 0)) {
        memcpy(cid, blob + 8, 16);
        has_id = 1;
    }
    if (has_id) {
        PolicyLock();
        PolicyLedgerEntry *le = LedgerFindLocked(cid);
        if (le) {
            le->shredded = 1;
            AksCryptoSecureZero(le->master_secret, 32);
        }
        PolicyUnlock();
    }
    if (blob && blob_len > 0) ShredBlobInPlace(blob, blob_len);
    return has_id ? POLICY_OK : POLICY_ERR_BAD_ARG;
}

int AksPolicyInspect(const uint8_t *blob, size_t blob_len, PolicyOpenReport *report_out) {
    PolicyOpenReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!blob || blob_len < POLICY_CIPHER_OFF) {
        rep.status = POLICY_ERR_FORMAT;
        if (report_out) *report_out = rep;
        return POLICY_ERR_FORMAT;
    }
    if (memcmp(blob, "AKSSHRED", 8) == 0) {
        IdToHex(blob + 8, rep.capsule_id_hex);
        rep.shredded = 1;
        rep.status = POLICY_ERR_SHREDDED;
        if (report_out) *report_out = rep;
        return POLICY_ERR_SHREDDED;
    }
    if (memcmp(blob, "AKSPOL01", 8) != 0) {
        rep.status = POLICY_ERR_FORMAT;
        if (report_out) *report_out = rep;
        return POLICY_ERR_FORMAT;
    }
    uint8_t cid[16];
    memcpy(cid, blob + 8, 16);
    memcpy(&rep.expiry_unix_ms, blob + 80, 8);
    memcpy(&rep.max_reads, blob + 88, 4);
    IdToHex(cid, rep.capsule_id_hex);
    PolicyLock();
    PolicyLedgerEntry *le = LedgerFindLocked(cid);
    if (le) {
        rep.reads_used = le->reads_used;
        rep.shredded = le->shredded;
        rep.reads_remaining = (le->max_reads > 0 && le->max_reads >= le->reads_used)
                              ? (le->max_reads - le->reads_used) : 0;
    } else {
        rep.shredded = 1;
    }
    PolicyUnlock();
    rep.status = rep.shredded ? POLICY_ERR_SHREDDED : POLICY_OK;
    if (report_out) *report_out = rep;
    return rep.status;
}
