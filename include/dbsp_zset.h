// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_DBSP_ZSET_H
#define AKS_DBSP_ZSET_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t key;
    int64_t val;
    int64_t weight; /* Z-set algebraic weight (+ insert, - retract, 0 absent) */
} AksZEntry;

typedef struct {
    AksZEntry *entries;
    size_t count;
    size_t cap;
} AksZSet;

typedef struct {
    AksZSet  A;
    AksZSet  B;
    AksZSet  join_AB;
    int64_t  join_weighted_sum;
    int64_t  join_total_weight;
    uint64_t incremental_ops;
    uint64_t full_recompute_ops;
    int      parity_verified;
} AksDbspJoinState;

void AksZSetInit(AksZSet *z);
void AksZSetFree(AksZSet *z);
int  AksZSetAdd(AksZSet *z, int64_t key, int64_t val, int64_t weight);
int  AksZSetAddZSet(AksZSet *dst, const AksZSet *delta, int64_t scale);
int  AksZSetDistinct(const AksZSet *in, AksZSet *out);

void AksDbspJoinInit(AksDbspJoinState *st);
void AksDbspJoinFree(AksDbspJoinState *st);

/* Applies bilinear DBSP delta join:
 *   DeltaJ = (dA |><| B_prev) + (A_prev |><| dB) + (dA |><| dB)
 *   J_next = J_prev + DeltaJ, A_next = A_prev + dA, B_next = B_prev + dB
 * and cross-checks exact equality with O(|A|*|B|) full recomputation when verify_parity != 0. */
int AksDbspJoinStep(AksDbspJoinState *st, const AksZSet *dA, const AksZSet *dB, int verify_parity);

#ifdef __cplusplus
}
#endif

#endif
