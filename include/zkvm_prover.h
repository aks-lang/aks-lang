// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_ZKVM_PROVER_H
#define AKS_ZKVM_PROVER_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Goldilocks Prime P = 2^64 - 2^32 + 1 */
#define AKS_ZK_GOLDILOCKS_P UINT64_C(0xFFFFFFFF00000001)
#define AKS_ZK_NUM_QUERIES 16
#define AKS_ZK_MAX_DEPTH   24

typedef struct {
    uint32_t step;
    uint32_t fn_id;
    uint32_t pc;
    uint32_t pc_next;
    uint8_t  op;
    uint8_t  is_arith;   /* 1 = OPADD/OPSUB/OPMUL/OPPUSHINT/OPNEG algebraically constrained */
    uint8_t  flags;      /* bit 0 = sp_checked, bit 1 = halted */
    uint8_t  reserved;
    int32_t  sp_pre;
    int32_t  sp_post;
    uint64_t arg0;       /* F_p operand 0 */
    uint64_t arg1;       /* F_p operand 1 */
    uint64_t imm;        /* F_p immediate / local slot / constant */
    uint64_t res;        /* F_p top-of-stack result after step */
    uint64_t aux;        /* F_p secondary / pre-op hash binding */
} AksZkTraceRow;

typedef struct {
    uint32_t index;
    AksZkTraceRow row;
    AksZkTraceRow next_row;
    uint32_t depth;
    uint8_t  auth_path[AKS_ZK_MAX_DEPTH][32];
    uint8_t  next_auth_path[AKS_ZK_MAX_DEPTH][32];
    uint8_t  cons_auth_path[AKS_ZK_MAX_DEPTH][32];
    uint64_t constraint_eval;
} AksZkQuery;

/* Experimental Goldilocks F_p AIR Trace & Fiat-Shamir Merkle Commitment Prover.
 * Provides salted/program-bound succinct Merkle trace + constraint commitments
 * and deterministic verification (non-hiding trace openings, not SNARK/FRI ZK).
 *
 * Complexity & Size Bounds (unreviewed research prototype):
 *   - Verifier runtime: O(num_queries * log2(padded_steps)) Blake2b Merkle checks
 *     plus O(1) header, digest, and boundary checks (NOT constant-time O(1)).
 *   - Query budget: proof->num_queries <= AKS_ZK_NUM_QUERIES (16) + 2 boundaries.
 *   - Fixed struct footprint: sizeof(AksZkExecProof) bytes (3 depth-24 paths/query). */

typedef struct {
    char     magic[8];          /* "AKSZK01\0" */
    uint32_t version;           /* 1 */
    uint32_t raw_steps;         /* actual executed VM steps */
    uint32_t padded_steps;      /* power-of-2 Merkle tree width */
    int64_t  claimed_output;    /* integer final result */
    uint8_t  program_digest[32];/* Blake2b of all FnProto chunks + strpool */
    uint8_t  trace_root[32];    /* Merkle root of trace columns */
    uint8_t  constraint_root[32]; /* Merkle root of AIR quotient column */
    uint64_t challenge_alpha;   /* Fiat-Shamir alpha */
    uint32_t num_queries;       /* <= AKS_ZK_NUM_QUERIES */
    AksZkQuery boundary_first;  /* Authenticated row 0 */
    AksZkQuery boundary_last;   /* Authenticated row (raw_steps - 1) */
    AksZkQuery queries[AKS_ZK_NUM_QUERIES];
    uint8_t  proof_digest[32];  /* Overall Blake2b binding */
} AksZkExecProof;

typedef struct {
    int      executed;
    int      proved;
    int      verified;
    uint32_t trace_steps;
    uint32_t padded_steps;
    uint32_t queries_verified;
    uint32_t constraints_checked;
    int64_t  output_i64;
    uint64_t challenge_alpha;
    char     program_digest_hex[65];
    char     trace_root_hex[65];
    char     proof_digest_hex[65];
    char     failure_reason[256];
} AksZkReport;

/* Opaque per-VM execution trace recorder (attached to vm->zk_trace) */
typedef struct AksZkTraceRecorder {
    AksZkTraceRow *rows;
    size_t count;
    size_t cap;
    int    has_pending;
    size_t pending_idx;
    int    oom;
} AksZkTraceRecorder;

/* Goldilocks F_p field arithmetic (exposed for unit verification) */
uint64_t AksZkFpFromI64(int64_t x);
uint64_t AksZkFpAdd(uint64_t a, uint64_t b);
uint64_t AksZkFpSub(uint64_t a, uint64_t b);
uint64_t AksZkFpMul(uint64_t a, uint64_t b);
uint64_t AksZkFpInv(uint64_t a);

/* VM trace recording hooks */
void AksZkRecorderInit(AksZkTraceRecorder *rec);
void AksZkRecorderFree(AksZkTraceRecorder *rec);
void AksZkTraceOnStep(void *vm_ptr, void *task_ptr, void *frame_ptr,
                      const uint8_t *ip, const AKSValue *stacktop);
void AksZkTraceFinalize(void *vm_ptr, void *task_ptr);

struct Node;

/* Static determinacy check for @zkprove functions; end-to-end prover & live function prover */
int AksZkCheckAstNode(const struct Node *n, char *reason_out, size_t reason_cap);
int AksZkProveProgram(const char *src, AksZkExecProof *proof_out, AksZkReport *report_out);
int AksZkProveCompiledFn(void *vm_ptr, AKSValue fn_val, const AKSValue *args, int argc,
                         AksZkExecProof *proof_out, AksZkReport *report_out);

/* Constant-check verifier (never executes src!) */
int AksZkVerifyExecProof(const AksZkExecProof *proof,
                         const uint8_t expected_prog_digest[32],
                         AksZkReport *report_out);

/* Tamper self-check helper for testing */
int AksZkTamperAndVerifyFail(const AksZkExecProof *orig, int tamper_mode, AksZkReport *report_out);

#ifdef __cplusplus
}
#endif

#endif
