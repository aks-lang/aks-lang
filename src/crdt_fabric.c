// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "crdt_fabric.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void AksCrdtInit(AksCrdtReplica *rep, uint32_t replica_id) {
    if (!rep) return;
    memset(rep, 0, sizeof(*rep));
    rep->self_id = replica_id % CRDT_MAX_REPLICAS;
}

void AksCrdtCounterAdd(AksCrdtReplica *rep, int64_t delta) {
    if (!rep) return;
    uint32_t r = rep->self_id % CRDT_MAX_REPLICAS;
    if (delta >= 0) rep->p_vec[r] += (uint64_t)delta;
    else rep->n_vec[r] += (uint64_t)(-(delta + 1)) + 1ULL;
}

int64_t AksCrdtCounterValue(const AksCrdtReplica *rep) {
    if (!rep) return 0;
    uint64_t pos = 0, neg = 0;
    for (int i = 0; i < CRDT_MAX_REPLICAS; i++) {
        pos += rep->p_vec[i];
        neg += rep->n_vec[i];
    }
    return (int64_t)pos - (int64_t)neg;
}

int AksCrdtSetAdd(AksCrdtReplica *rep, const char *elem) {
    if (!rep || !elem || !elem[0] || rep->dot_count >= CRDT_MAX_OR_DOTS) return 0;
    /* Observe any existing active dots for elem; allocate fresh unique (self_id, ++local_seq) */
    rep->local_seq++;
    CrdtOrDot *d = &rep->dots[rep->dot_count++];
    snprintf(d->elem, sizeof(d->elem), "%s", elem);
    d->replica_id = rep->self_id;
    d->seq = rep->local_seq;
    d->removed = 0;
    return 1;
}

int AksCrdtSetRemove(AksCrdtReplica *rep, const char *elem) {
    if (!rep || !elem || !elem[0]) return 0;
    int hit = 0;
    for (int i = 0; i < rep->dot_count; i++) {
        if (strcmp(rep->dots[i].elem, elem) == 0 && !rep->dots[i].removed) {
            rep->dots[i].removed = 1;
            hit = 1;
        }
    }
    return hit;
}

int AksCrdtSetContains(const AksCrdtReplica *rep, const char *elem) {
    if (!rep || !elem || !elem[0]) return 0;
    for (int i = 0; i < rep->dot_count; i++) {
        if (!rep->dots[i].removed && strcmp(rep->dots[i].elem, elem) == 0) return 1;
    }
    return 0;
}

int AksCrdtSetCount(const AksCrdtReplica *rep) {
    if (!rep) return 0;
    const char *seen[CRDT_MAX_OR_DOTS];
    int n = 0;
    for (int i = 0; i < rep->dot_count; i++) {
        if (rep->dots[i].removed) continue;
        int dup = 0;
        for (int j = 0; j < n; j++) {
            if (strcmp(seen[j], rep->dots[i].elem) == 0) { dup = 1; break; }
        }
        if (!dup) seen[n++] = rep->dots[i].elem;
    }
    return n;
}

int AksCrdtMapPut(AksCrdtReplica *rep, const char *key, const char *val, uint64_t ts) {
    if (!rep || !key || !key[0]) return 0;
    for (int i = 0; i < rep->map_count; i++) {
        if (strcmp(rep->maps[i].key, key) == 0) {
            if (ts > rep->maps[i].ts || (ts == rep->maps[i].ts && rep->self_id > rep->maps[i].replica_id)) {
                snprintf(rep->maps[i].val, sizeof(rep->maps[i].val), "%s", val ? val : "");
                rep->maps[i].ts = ts;
                rep->maps[i].replica_id = rep->self_id;
            }
            return 1;
        }
    }
    if (rep->map_count >= CRDT_MAX_MAP_KEYS) return 0;
    CrdtLwwEntry *e = &rep->maps[rep->map_count++];
    snprintf(e->key, sizeof(e->key), "%s", key);
    snprintf(e->val, sizeof(e->val), "%s", val ? val : "");
    e->ts = ts;
    e->replica_id = rep->self_id;
    return 1;
}

const char *AksCrdtMapGet(const AksCrdtReplica *rep, const char *key) {
    if (!rep || !key) return "";
    for (int i = 0; i < rep->map_count; i++) {
        if (strcmp(rep->maps[i].key, key) == 0) return rep->maps[i].val;
    }
    return "";
}

int AksCrdtMerge(AksCrdtReplica *dst, const AksCrdtReplica *src) {
    if (!dst || !src) return 0;
    for (int i = 0; i < CRDT_MAX_REPLICAS; i++) {
        if (src->p_vec[i] > dst->p_vec[i]) dst->p_vec[i] = src->p_vec[i];
        if (src->n_vec[i] > dst->n_vec[i]) dst->n_vec[i] = src->n_vec[i];
    }
    /* OR-Set join: per unique dot (replica_id, seq, elem), removed = r_dst | r_src */
    for (int i = 0; i < src->dot_count; i++) {
        const CrdtOrDot *sd = &src->dots[i];
        int found = 0;
        for (int j = 0; j < dst->dot_count; j++) {
            CrdtOrDot *dd = &dst->dots[j];
            if (dd->replica_id == sd->replica_id && dd->seq == sd->seq &&
                strcmp(dd->elem, sd->elem) == 0) {
                dd->removed |= sd->removed;
                found = 1;
                break;
            }
        }
        if (!found && dst->dot_count < CRDT_MAX_OR_DOTS) {
            dst->dots[dst->dot_count++] = *sd;
        }
    }
    /* LWW-Map join: pick greater (ts, replica_id), and tie-break value string deterministically */
    for (int i = 0; i < src->map_count; i++) {
        const CrdtLwwEntry *se = &src->maps[i];
        int found = 0;
        for (int j = 0; j < dst->map_count; j++) {
            CrdtLwwEntry *de = &dst->maps[j];
            if (strcmp(de->key, se->key) == 0) {
                int take = (se->ts > de->ts) ||
                           (se->ts == de->ts && se->replica_id > de->replica_id) ||
                           (se->ts == de->ts && se->replica_id == de->replica_id && strcmp(se->val, de->val) > 0);
                if (take) *de = *se;
                found = 1;
                break;
            }
        }
        if (!found && dst->map_count < CRDT_MAX_MAP_KEYS) {
            dst->maps[dst->map_count++] = *se;
        }
    }
    return 1;
}

int AksCrdtSerialize(const AksCrdtReplica *rep, uint8_t **out_bytes, size_t *out_len) {
    if (!rep || !out_bytes || !out_len) return 0;
    size_t sz = 8 + sizeof(AksCrdtReplica);
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) return 0;
    memcpy(buf, "AKSCRT01", 8);
    memcpy(buf + 8, rep, sizeof(AksCrdtReplica));
    *out_bytes = buf;
    *out_len = sz;
    return 1;
}

int AksCrdtMergeBytes(AksCrdtReplica *dst, const uint8_t *bytes, size_t len) {
    if (!dst || !bytes || len != 8 + sizeof(AksCrdtReplica) || memcmp(bytes, "AKSCRT01", 8) != 0)
        return 0;
    AksCrdtReplica remote;
    memcpy(&remote, bytes + 8, sizeof(AksCrdtReplica));
    if (remote.dot_count < 0 || remote.dot_count > CRDT_MAX_OR_DOTS ||
        remote.map_count < 0 || remote.map_count > CRDT_MAX_MAP_KEYS) {
        return 0;
    }
    return AksCrdtMerge(dst, &remote);
}

static int CmpDots(const void *a, const void *b) {
    const CrdtOrDot *da = (const CrdtOrDot *)a;
    const CrdtOrDot *db = (const CrdtOrDot *)b;
    if (da->replica_id != db->replica_id) return (da->replica_id < db->replica_id) ? -1 : 1;
    if (da->seq != db->seq) return (da->seq < db->seq) ? -1 : 1;
    return strcmp(da->elem, db->elem);
}

static int CmpMaps(const void *a, const void *b) {
    const CrdtLwwEntry *ma = (const CrdtLwwEntry *)a;
    const CrdtLwwEntry *mb = (const CrdtLwwEntry *)b;
    return strcmp(ma->key, mb->key);
}

void AksCrdtStateHash(const AksCrdtReplica *rep, char out_hex[65]) {
    if (!rep || !out_hex) return;
    /* Canonicalize copy with zeroed padding/unused slots for order-independent hash */
    AksCrdtReplica canon;
    memset(&canon, 0, sizeof(canon));
    memcpy(canon.p_vec, rep->p_vec, sizeof(canon.p_vec));
    memcpy(canon.n_vec, rep->n_vec, sizeof(canon.n_vec));
    int dc = (rep->dot_count > 0 && rep->dot_count <= CRDT_MAX_OR_DOTS) ? rep->dot_count : 0;
    int mc = (rep->map_count > 0 && rep->map_count <= CRDT_MAX_MAP_KEYS) ? rep->map_count : 0;
    canon.dot_count = dc;
    canon.map_count = mc;
    for (int i = 0; i < dc; i++) {
        canon.dots[i].replica_id = rep->dots[i].replica_id;
        canon.dots[i].seq = rep->dots[i].seq;
        canon.dots[i].removed = rep->dots[i].removed;
        snprintf(canon.dots[i].elem, sizeof(canon.dots[i].elem), "%.47s", rep->dots[i].elem);
    }
    for (int i = 0; i < mc; i++) {
        canon.maps[i].ts = rep->maps[i].ts;
        canon.maps[i].replica_id = rep->maps[i].replica_id;
        snprintf(canon.maps[i].key, sizeof(canon.maps[i].key), "%.47s", rep->maps[i].key);
        snprintf(canon.maps[i].val, sizeof(canon.maps[i].val), "%.63s", rep->maps[i].val);
    }
    if (canon.dot_count > 1) qsort(canon.dots, (size_t)canon.dot_count, sizeof(CrdtOrDot), CmpDots);
    if (canon.map_count > 1) qsort(canon.maps, (size_t)canon.map_count, sizeof(CrdtLwwEntry), CmpMaps);

    uint8_t digest[32];
    Blake2b(&canon, sizeof(canon), digest, 32);
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2] = hx[(digest[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hx[digest[i] & 0xF];
    }
    out_hex[64] = '\0';
}
