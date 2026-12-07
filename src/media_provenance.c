// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "media_provenance.h"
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
#endif

static int64_t ProvenanceNowUnixMs(void) {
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

static void Hex32(const uint8_t in[32], char out[65]) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[i * 2] = hx[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = hx[in[i] & 0xF];
    }
    out[64] = '\0';
}

static int CtEqual32(const uint8_t a[32], const uint8_t b[32]) {
    uint8_t d = 0;
    for (int i = 0; i < 32; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

static void HashLeaf(uint32_t idx, const uint8_t *chunk, uint32_t clen, uint8_t out[32]) {
    size_t tlen = 8 + 4 + 4 + (size_t)clen;
    uint8_t *buf = (uint8_t *)malloc(tlen);
    if (!buf) { memset(out, 0, 32); return; }
    memcpy(buf, "AKS-LEAF", 8);
    memcpy(buf + 8, &idx, 4);
    memcpy(buf + 12, &clen, 4);
    if (clen > 0 && chunk) memcpy(buf + 16, chunk, clen);
    Blake2b(buf, tlen, out, 32);
    free(buf);
}

static void HashNode(const uint8_t left[32], const uint8_t right[32], uint8_t out[32]) {
    uint8_t buf[8 + 32 + 32];
    memcpy(buf, "AKS-NODE", 8);
    memcpy(buf + 8, left, 32);
    memcpy(buf + 40, right, 32);
    Blake2b(buf, sizeof(buf), out, 32);
}

static int ComputeMerkleRoot(const uint8_t *leaves_flat, uint32_t num_chunks, uint8_t root_out[32]) {
    if (!leaves_flat || num_chunks == 0) return 0;
    uint8_t *cur = (uint8_t *)malloc((size_t)num_chunks * 32);
    uint8_t *nxt = (uint8_t *)malloc((size_t)num_chunks * 32);
    if (!cur || !nxt) { free(cur); free(nxt); return 0; }
    memcpy(cur, leaves_flat, (size_t)num_chunks * 32);
    uint32_t cnt = num_chunks;
    while (cnt > 1) {
        uint32_t out_cnt = 0;
        for (uint32_t i = 0; i + 1 < cnt; i += 2) {
            HashNode(cur + (size_t)i * 32, cur + (size_t)(i + 1) * 32, nxt + (size_t)out_cnt * 32);
            out_cnt++;
        }
        if (cnt & 1u) {
            memcpy(nxt + (size_t)out_cnt * 32, cur + (size_t)(cnt - 1) * 32, 32);
            out_cnt++;
        }
        memcpy(cur, nxt, (size_t)out_cnt * 32);
        cnt = out_cnt;
    }
    memcpy(root_out, cur, 32);
    free(cur);
    free(nxt);
    return 1;
}

#define PROV_CORE_BYTES 120
#define PROV_SIG_OFF    120
#define PROV_RC_OFF     184
#define PROV_HDR_BYTES  188
#define PROV_ENTRY_SIZE 36

int AksProvenanceSign(const uint8_t *data, size_t data_len,
                      uint32_t chunk_size, uint64_t capture_seq,
                      const char *media_kind,
                      uint8_t **out_seal, size_t *out_seal_len,
                      ProvenanceReport *report_out) {
    ProvenanceReport rep;
    memset(&rep, 0, sizeof(rep));
    if (out_seal) *out_seal = NULL;
    if (out_seal_len) *out_seal_len = 0;
    if (!out_seal || !out_seal_len || (!data && data_len > 0)) {
        if (report_out) *report_out = rep;
        return 0;
    }
    if (chunk_size < 16) chunk_size = 64;
    if (chunk_size > 65536) chunk_size = 65536;

    uint32_t num_chunks = data_len == 0 ? 1u : (uint32_t)((data_len + chunk_size - 1) / chunk_size);
    uint8_t *leaves = (uint8_t *)malloc((size_t)num_chunks * 32);
    if (!leaves) { if (report_out) *report_out = rep; return 0; }

    for (uint32_t i = 0; i < num_chunks; i++) {
        size_t off = (size_t)i * chunk_size;
        uint32_t clen = 0;
        if (off < data_len) {
            size_t rem = data_len - off;
            clen = (uint32_t)(rem > chunk_size ? chunk_size : rem);
        }
        HashLeaf(i, clen > 0 ? data + off : NULL, clen, leaves + (size_t)i * 32);
    }

    uint8_t root[32];
    if (!ComputeMerkleRoot(leaves, num_chunks, root)) {
        free(leaves);
        if (report_out) *report_out = rep;
        return 0;
    }
    free(leaves);

    uint8_t pk[32], sk[64];
    AksCryptoSignKeypair(pk, sk);

    uint8_t *seal = (uint8_t *)calloc(1, PROV_HDR_BYTES);
    if (!seal) {
        AksCryptoSecureZero(sk, sizeof(sk));
        if (report_out) *report_out = rep;
        return 0;
    }

    uint64_t total64 = (uint64_t)data_len;
    int64_t ts = ProvenanceNowUnixMs();
    char mk[16];
    memset(mk, 0, sizeof(mk));
    if (media_kind && media_kind[0]) strncpy(mk, media_kind, 15);
    else strcpy(mk, "raw-bytes");

    memcpy(seal, "AKSPRV01", 8);
    memcpy(seal + 8, &chunk_size, 4);
    memcpy(seal + 12, &num_chunks, 4);
    memcpy(seal + 16, &total64, 8);
    memcpy(seal + 24, &capture_seq, 8);
    memcpy(seal + 32, &ts, 8);
    memcpy(seal + 40, mk, 16);
    memcpy(seal + 56, root, 32);
    memcpy(seal + 88, pk, 32);

    uint8_t sm[PROV_CORE_BYTES + 64];
    uint64_t smlen = 0;
    AksCryptoSign(sm, &smlen, seal, PROV_CORE_BYTES, sk);
    AksCryptoSecureZero(sk, sizeof(sk));
    memcpy(seal + PROV_SIG_OFF, sm, 64);

    rep.verified = 1;
    rep.chunk_size = chunk_size;
    rep.num_chunks = num_chunks;
    rep.unredacted_chunks = num_chunks;
    rep.redacted_chunks = 0;
    rep.capture_seq = capture_seq;
    rep.timestamp_ms = ts;
    memcpy(rep.media_kind, mk, 16);
    rep.media_kind[15] = '\0';
    Hex32(root, rep.root_hex);
    Hex32(pk, rep.pubkey_hex);

    *out_seal = seal;
    *out_seal_len = PROV_HDR_BYTES;
    if (report_out) *report_out = rep;
    return 1;
}

int AksProvenanceRedact(const uint8_t *orig_data, size_t data_len,
                        const uint8_t *orig_seal, size_t orig_seal_len,
                        const uint32_t *redact_indices, size_t redact_count,
                        uint8_t **out_redacted_data,
                        uint8_t **out_redacted_seal, size_t *out_redacted_seal_len) {
    if (!orig_seal || orig_seal_len < PROV_HDR_BYTES || memcmp(orig_seal, "AKSPRV01", 8) != 0)
        return 0;
    if (!out_redacted_data || !out_redacted_seal || !out_redacted_seal_len) return 0;

    ProvenanceReport vrep = {0};
    if (!AksProvenanceVerify(orig_data, data_len, orig_seal, orig_seal_len, &vrep) || !vrep.verified)
        return 0;

    uint32_t chunk_size = vrep.chunk_size;
    uint32_t num_chunks = vrep.num_chunks;

    uint8_t *mark = (uint8_t *)calloc(num_chunks, 1);
    if (!mark) return 0;

    uint32_t existing_rc = 0;
    memcpy(&existing_rc, orig_seal + PROV_RC_OFF, 4);
    for (uint32_t i = 0; i < existing_rc; i++) {
        uint32_t ridx = 0;
        memcpy(&ridx, orig_seal + PROV_HDR_BYTES + (size_t)i * PROV_ENTRY_SIZE, 4);
        if (ridx < num_chunks) mark[ridx] = 2;
    }
    for (size_t i = 0; i < redact_count; i++) {
        if (redact_indices[i] < num_chunks && mark[redact_indices[i]] == 0) mark[redact_indices[i]] = 1;
    }

    uint32_t final_rc = 0;
    for (uint32_t i = 0; i < num_chunks; i++) if (mark[i]) final_rc++;

    uint8_t *rdata = (uint8_t *)malloc(data_len > 0 ? data_len : 1);
    size_t rseal_len = PROV_HDR_BYTES + (size_t)final_rc * PROV_ENTRY_SIZE;
    uint8_t *rseal = (uint8_t *)malloc(rseal_len);
    if (!rdata || !rseal) {
        free(mark); free(rdata); free(rseal);
        return 0;
    }
    if (data_len > 0) memcpy(rdata, orig_data, data_len);
    memcpy(rseal, orig_seal, PROV_HDR_BYTES);
    memcpy(rseal + PROV_RC_OFF, &final_rc, 4);

    uint32_t out_i = 0;
    for (uint32_t i = 0; i < num_chunks; i++) {
        if (!mark[i]) continue;
        uint8_t leaf[32];
        if (mark[i] == 2) {
            for (uint32_t k = 0; k < existing_rc; k++) {
                uint32_t ridx = 0;
                const uint8_t *ent = orig_seal + PROV_HDR_BYTES + (size_t)k * PROV_ENTRY_SIZE;
                memcpy(&ridx, ent, 4);
                if (ridx == i) { memcpy(leaf, ent + 4, 32); break; }
            }
        } else {
            size_t off = (size_t)i * chunk_size;
            uint32_t clen = 0;
            if (off < data_len) {
                size_t rem = data_len - off;
                clen = (uint32_t)(rem > chunk_size ? chunk_size : rem);
            }
            HashLeaf(i, clen > 0 ? orig_data + off : NULL, clen, leaf);
            if (clen > 0) memset(rdata + off, 0, clen);
        }
        uint8_t *dst = rseal + PROV_HDR_BYTES + (size_t)out_i * PROV_ENTRY_SIZE;
        memcpy(dst, &i, 4);
        memcpy(dst + 4, leaf, 32);
        out_i++;
    }

    free(mark);
    *out_redacted_data = rdata;
    *out_redacted_seal = rseal;
    *out_redacted_seal_len = rseal_len;
    return 1;
}

int AksProvenanceVerify(const uint8_t *data, size_t data_len,
                        const uint8_t *seal, size_t seal_len,
                        ProvenanceReport *report_out) {
    ProvenanceReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!seal || seal_len < PROV_HDR_BYTES || memcmp(seal, "AKSPRV01", 8) != 0 ||
        (!data && data_len > 0)) {
        if (report_out) *report_out = rep;
        return 0;
    }

    uint32_t chunk_size = 0, num_chunks = 0, redacted_count = 0;
    uint64_t total_len = 0, capture_seq = 0;
    int64_t ts = 0;
    uint8_t expected_root[32], pk[32];
    memcpy(&chunk_size, seal + 8, 4);
    memcpy(&num_chunks, seal + 12, 4);
    memcpy(&total_len, seal + 16, 8);
    memcpy(&capture_seq, seal + 24, 8);
    memcpy(&ts, seal + 32, 8);
    memcpy(rep.media_kind, seal + 40, 16);
    rep.media_kind[15] = '\0';
    memcpy(expected_root, seal + 56, 32);
    memcpy(pk, seal + 88, 32);
    memcpy(&redacted_count, seal + PROV_RC_OFF, 4);

    rep.chunk_size = chunk_size;
    rep.num_chunks = num_chunks;
    rep.capture_seq = capture_seq;
    rep.timestamp_ms = ts;
    Hex32(expected_root, rep.root_hex);
    Hex32(pk, rep.pubkey_hex);

    if (chunk_size < 16 || num_chunks == 0 || total_len != (uint64_t)data_len) {
        if (report_out) *report_out = rep;
        return 0;
    }
    uint32_t expected_chunks = data_len == 0 ? 1u : (uint32_t)((data_len + chunk_size - 1) / chunk_size);
    if (num_chunks != expected_chunks || redacted_count > num_chunks ||
        (size_t)redacted_count * PROV_ENTRY_SIZE + PROV_HDR_BYTES != seal_len) {
        if (report_out) *report_out = rep;
        return 0;
    }

    uint8_t sm[PROV_CORE_BYTES + 64], opened[PROV_CORE_BYTES + 64];
    uint64_t mlen = 0;
    memcpy(sm, seal + PROV_SIG_OFF, 64);
    memcpy(sm + 64, seal, PROV_CORE_BYTES);
    if (AksCryptoSignOpen(opened, &mlen, sm, sizeof(sm), pk) != 0 ||
        mlen != PROV_CORE_BYTES ||
        memcmp(opened, seal, PROV_CORE_BYTES) != 0) {
        if (report_out) *report_out = rep;
        return 0;
    }

    uint8_t *leaves = (uint8_t *)malloc((size_t)num_chunks * 32);
    uint8_t *is_red = (uint8_t *)calloc(num_chunks, 1);
    if (!leaves || !is_red) {
        free(leaves); free(is_red);
        if (report_out) *report_out = rep;
        return 0;
    }

    for (uint32_t i = 0; i < num_chunks; i++) {
        size_t off = (size_t)i * chunk_size;
        uint32_t clen = 0;
        if (off < data_len) {
            size_t rem = data_len - off;
            clen = (uint32_t)(rem > chunk_size ? chunk_size : rem);
        }
        HashLeaf(i, clen > 0 ? data + off : NULL, clen, leaves + (size_t)i * 32);
    }

    for (uint32_t i = 0; i < redacted_count; i++) {
        const uint8_t *ent = seal + PROV_HDR_BYTES + (size_t)i * PROV_ENTRY_SIZE;
        uint32_t ridx = 0;
        memcpy(&ridx, ent, 4);
        if (ridx >= num_chunks || is_red[ridx]) {
            free(leaves); free(is_red);
            if (report_out) *report_out = rep;
            return 0;
        }
        size_t off = (size_t)ridx * chunk_size;
        uint32_t clen = 0;
        if (off < data_len) {
            size_t rem = data_len - off;
            clen = (uint32_t)(rem > chunk_size ? chunk_size : rem);
        }
        for (uint32_t k = 0; k < clen; k++) {
            if (data[off + k] != 0) {
                free(leaves); free(is_red);
                if (report_out) *report_out = rep;
                return 0;
            }
        }
        is_red[ridx] = 1;
        memcpy(leaves + (size_t)ridx * 32, ent + 4, 32);
    }

    uint8_t actual_root[32];
    int root_ok = ComputeMerkleRoot(leaves, num_chunks, actual_root) &&
                  CtEqual32(actual_root, expected_root);
    free(leaves);
    free(is_red);

    rep.redacted_chunks = redacted_count;
    rep.unredacted_chunks = num_chunks - redacted_count;
    rep.verified = root_ok ? 1 : 0;
    if (report_out) *report_out = rep;
    return root_ok;
}
