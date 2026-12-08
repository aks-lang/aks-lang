// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "dbsp_zset.h"
#include <stdlib.h>
#include <string.h>

void AksZSetInit(AksZSet *z) {
    if (!z) return;
    z->entries = NULL;
    z->count = 0;
    z->cap = 0;
}

void AksZSetFree(AksZSet *z) {
    if (!z) return;
    free(z->entries);
    z->entries = NULL;
    z->count = 0;
    z->cap = 0;
}

int AksZSetAdd(AksZSet *z, int64_t key, int64_t val, int64_t weight) {
    if (!z || weight == 0) return 1;
    for (size_t i = 0; i < z->count; i++) {
        if (z->entries[i].key == key && z->entries[i].val == val) {
            int64_t nw = z->entries[i].weight + weight;
            if (nw == 0) {
                z->entries[i] = z->entries[z->count - 1];
                z->count--;
            } else {
                z->entries[i].weight = nw;
            }
            return 1;
        }
    }
    if (z->count >= z->cap) {
        size_t ncap = z->cap ? z->cap * 2 : 16;
        AksZEntry *ne = (AksZEntry *)realloc(z->entries, ncap * sizeof(AksZEntry));
        if (!ne) return 0;
        z->entries = ne;
        z->cap = ncap;
    }
    z->entries[z->count].key = key;
    z->entries[z->count].val = val;
    z->entries[z->count].weight = weight;
    z->count++;
    return 1;
}

int AksZSetAddZSet(AksZSet *dst, const AksZSet *delta, int64_t scale) {
    if (!dst || !delta || scale == 0) return 1;
    for (size_t i = 0; i < delta->count; i++) {
        if (!AksZSetAdd(dst, delta->entries[i].key, delta->entries[i].val,
                        delta->entries[i].weight * scale)) {
            return 0;
        }
    }
    return 1;
}

int AksZSetDistinct(const AksZSet *in, AksZSet *out) {
    if (!in || !out) return 0;
    AksZSetInit(out);
    for (size_t i = 0; i < in->count; i++) {
        if (in->entries[i].weight > 0) {
            if (!AksZSetAdd(out, in->entries[i].key, in->entries[i].val, 1)) return 0;
        }
    }
    return 1;
}

/* Open-addressed key->index table for O(1) delta equi-join lookups */
typedef struct {
    int64_t key;
    size_t *idxs;
    size_t  count;
    size_t  cap;
    int     used;
} ZKeyBucket;

static uint64_t ZHashKey(int64_t k) {
    uint64_t x = (uint64_t)k;
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}

typedef struct {
    ZKeyBucket *buckets;
    size_t mask;
} ZKeyIndex;

static int BuildZKeyIndex(const AksZSet *z, ZKeyIndex *idx_out, uint64_t *ops) {
    size_t nb = 16;
    while (nb < (z->count * 2 + 8)) nb <<= 1;
    ZKeyBucket *b = (ZKeyBucket *)calloc(nb, sizeof(ZKeyBucket));
    if (!b) return 0;
    size_t mask = nb - 1;
    for (size_t i = 0; i < z->count; i++) {
        uint64_t h = ZHashKey(z->entries[i].key);
        size_t pos = (size_t)(h & mask);
        while (b[pos].used && b[pos].key != z->entries[i].key) {
            pos = (pos + 1) & mask;
        }
        if (!b[pos].used) {
            b[pos].used = 1;
            b[pos].key = z->entries[i].key;
        }
        if (b[pos].count >= b[pos].cap) {
            size_t nc = b[pos].cap ? b[pos].cap * 2 : 4;
            size_t *ni = (size_t *)realloc(b[pos].idxs, nc * sizeof(size_t));
            if (!ni) {
                for (size_t k = 0; k < nb; k++) free(b[k].idxs);
                free(b);
                return 0;
            }
            b[pos].idxs = ni;
            b[pos].cap = nc;
        }
        b[pos].idxs[b[pos].count++] = i;
        if (ops) (*ops)++;
    }
    idx_out->buckets = b;
    idx_out->mask = mask;
    return 1;
}

static void FreeZKeyIndex(ZKeyIndex *idx) {
    if (!idx || !idx->buckets) return;
    for (size_t i = 0; i <= idx->mask; i++) free(idx->buckets[i].idxs);
    free(idx->buckets);
    idx->buckets = NULL;
}

static const ZKeyBucket *LookupZKey(const ZKeyIndex *idx, int64_t key) {
    if (!idx || !idx->buckets) return NULL;
    size_t pos = (size_t)(ZHashKey(key) & idx->mask);
    for (;;) {
        const ZKeyBucket *bk = &idx->buckets[pos];
        if (!bk->used) return NULL;
        if (bk->key == key) return bk;
        pos = (pos + 1) & idx->mask;
    }
}

static int ProbeJoinPair(const AksZSet *left, const AksZSet *right,
                         const ZKeyIndex *right_idx, AksZSet *out, uint64_t *ops) {
    for (size_t i = 0; i < left->count; i++) {
        const AksZEntry *le = &left->entries[i];
        const ZKeyBucket *bk = LookupZKey(right_idx, le->key);
        if (ops) (*ops)++;
        if (!bk) continue;
        for (size_t m = 0; m < bk->count; m++) {
            const AksZEntry *re = &right->entries[bk->idxs[m]];
            if (ops) (*ops)++;
            if (!AksZSetAdd(out, le->key, le->val + re->val, le->weight * re->weight)) {
                return 0;
            }
        }
    }
    return 1;
}

void AksDbspJoinInit(AksDbspJoinState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    AksZSetInit(&st->A);
    AksZSetInit(&st->B);
    AksZSetInit(&st->join_AB);
}

void AksDbspJoinFree(AksDbspJoinState *st) {
    if (!st) return;
    AksZSetFree(&st->A);
    AksZSetFree(&st->B);
    AksZSetFree(&st->join_AB);
}

static int NaiveFullJoin(const AksZSet *A, const AksZSet *B, AksZSet *out, uint64_t *ops) {
    AksZSetInit(out);
    for (size_t i = 0; i < A->count; i++) {
        for (size_t j = 0; j < B->count; j++) {
            if (ops) (*ops)++;
            if (A->entries[i].key == B->entries[j].key) {
                if (!AksZSetAdd(out, A->entries[i].key,
                                A->entries[i].val + B->entries[j].val,
                                A->entries[i].weight * B->entries[j].weight)) {
                    AksZSetFree(out);
                    return 0;
                }
            }
        }
    }
    return 1;
}

static int ZSetsEqual(const AksZSet *x, const AksZSet *y) {
    if (x->count != y->count) return 0;
    for (size_t i = 0; i < x->count; i++) {
        int found = 0;
        for (size_t j = 0; j < y->count; j++) {
            if (x->entries[i].key == y->entries[j].key &&
                x->entries[i].val == y->entries[j].val &&
                x->entries[i].weight == y->entries[j].weight) {
                found = 1; break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

int AksDbspJoinStep(AksDbspJoinState *st, const AksZSet *dA, const AksZSet *dB, int verify_parity) {
    if (!st) return 0;
    AksZSet empty;
    AksZSetInit(&empty);
    const AksZSet *da = dA ? dA : &empty;
    const AksZSet *db = dB ? dB : &empty;

    uint64_t inc_ops = 0;
    ZKeyIndex idxA = {0}, idxB = {0}, idxDb = {0};
    if (!BuildZKeyIndex(&st->A, &idxA, NULL) ||
        !BuildZKeyIndex(&st->B, &idxB, NULL) ||
        !BuildZKeyIndex(db, &idxDb, NULL)) {
        FreeZKeyIndex(&idxA); FreeZKeyIndex(&idxB); FreeZKeyIndex(&idxDb);
        return 0;
    }

    AksZSet delta_join;
    AksZSetInit(&delta_join);

    /* Delta(A |><| B) = (dA |><| B_prev) + (A_prev |><| dB) + (dA |><| dB) */
    int ok = 1;
    if (da->count > 0 && st->B.count > 0) ok = ok && ProbeJoinPair(da, &st->B, &idxB, &delta_join, &inc_ops);
    if (ok && db->count > 0 && st->A.count > 0) ok = ok && ProbeJoinPair(db, &st->A, &idxA, &delta_join, &inc_ops);
    if (ok && da->count > 0 && db->count > 0) ok = ok && ProbeJoinPair(da, db, &idxDb, &delta_join, &inc_ops);

    FreeZKeyIndex(&idxA);
    FreeZKeyIndex(&idxB);
    FreeZKeyIndex(&idxDb);

    if (ok) {
        for (size_t i = 0; i < delta_join.count; i++) {
            st->join_weighted_sum += delta_join.entries[i].val * delta_join.entries[i].weight;
            st->join_total_weight += delta_join.entries[i].weight;
        }
        ok = AksZSetAddZSet(&st->join_AB, &delta_join, 1) &&
             AksZSetAddZSet(&st->A, da, 1) &&
             AksZSetAddZSet(&st->B, db, 1);
    }
    AksZSetFree(&delta_join);
    if (!ok) return 0;

    st->incremental_ops += inc_ops;
    /* Baseline full scan cost would inspect |A| * |B| tuples at this tick */
    uint64_t full_ops = (uint64_t)st->A.count * (uint64_t)st->B.count;
    if (full_ops == 0) full_ops = inc_ops;
    st->full_recompute_ops += full_ops;

    if (verify_parity) {
        AksZSet naive;
        uint64_t nops = 0;
        if (!NaiveFullJoin(&st->A, &st->B, &naive, &nops)) return 0;
        int match = ZSetsEqual(&st->join_AB, &naive);
        int64_t nsum = 0, nw = 0;
        for (size_t i = 0; i < naive.count; i++) {
            nsum += naive.entries[i].val * naive.entries[i].weight;
            nw += naive.entries[i].weight;
        }
        AksZSetFree(&naive);
        st->parity_verified = (match && nsum == st->join_weighted_sum && nw == st->join_total_weight) ? 1 : 0;
        if (!st->parity_verified) return 0;
    }
    return 1;
}
