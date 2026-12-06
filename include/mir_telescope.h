// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_TELESCOPE_H
#define MIR_TELESCOPE_H

#include "aksmir.h"
#include <stdint.h>

typedef struct {
    int loops_analyzed;
    int loops_telescoped;
    int poly_degree_max;
} MIRTelescopeStats;

/* Closed-Form Loop Telescoping: detects arithmetic/quadratic/XOR recurrences over MIR
 * while/for loops and replaces O(N) iterations with O(1) straight-line closed-form IR. */
int MIRLoopTelescope(MIRModule *m, MIRTelescopeStats *stats_out);

/* Executes a pure/straight-line 1-arg i64 MIR function cleanly in C (post-telescoping). */
int AksMirEvalI64(const MIRFunc *fn, int64_t arg0, int64_t *out_val);

/* Canonical E-Graph Semantic Hashing: normalizes function via Superblock E-Graph + Telescoping,
 * alpha-renames parameters/vregs, and hashes canonical semantics to SHA-512 + u64. */
int AksMirSemanticHash(MIRModule *m, const char *fn_name,
                       uint8_t hash_out[32], uint64_t *digest64_out);

/* Thread-safe global semantic memo cache keyed by (semantic_sha256, arg_i64). */
int AksSemanticMemoLookup(const uint8_t sem_hash[32], int64_t arg0, int64_t *out_val);
void AksSemanticMemoStore(const uint8_t sem_hash[32], int64_t arg0, int64_t val);

#endif
