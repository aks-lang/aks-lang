// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef ZK_PQ_AUTH_H
#define ZK_PQ_AUTH_H

#include <stddef.h>
#include <stdint.h>

#define PQ_RING_N 512
#define PQ_MOD_Q  12289U

typedef struct {
    uint16_t coeff[PQ_RING_N];
} PqPoly;

typedef struct {
    PqPoly a;
    PqPoly b;
} PqKemPublicKey;

typedef struct {
    PqPoly s;
} PqKemSecretKey;

typedef struct {
    PqPoly u;
    PqPoly v;
} PqKemCiphertext;

typedef struct {
    char origin[128];
    uint8_t challenge[32];
    int64_t expiry_ms;
    PqKemPublicKey pq_pk;
} AksAuthChallenge;

typedef struct {
    char username[64];
    char origin[128];
    uint8_t challenge[32];
    PqKemCiphertext pq_ct;
    uint8_t zk_proof[64];     /* Ed25519 Fiat-Shamir proof over transcript */
    uint8_t key_confirm[32];  /* Blake2b("CONFIRM" || K_pq) */
} AksAuthProof;

typedef struct {
    int authenticated;
    int origin_bound;
    int replay_blocked;
    int pq_session_matched;
    char session_key_hex[65];
    char failure_reason[128];
} AksAuthVerifyReport;

/* Standalone RLWE-512 Post-Quantum KEM primitives */
void AksPqKemKeygen(PqKemPublicKey *pk_out, PqKemSecretKey *sk_out);
void AksPqKemEncaps(const PqKemPublicKey *pk, PqKemCiphertext *ct_out, uint8_t shared_secret_out[32]);
void AksPqKemDecaps(const PqKemSecretKey *sk, const PqKemPublicKey *pk,
                    const PqKemCiphertext *ct, uint8_t shared_secret_out[32]);

/* Origin-bound, passwordless Ed25519 Fiat-Shamir (proof of key knowledge) + RLWE-512 PQ authentication */
int AksZkPqGenerateIdentity(uint8_t pk_id[32], uint8_t sk_id[64]);
int AksZkPqRegisterUser(const char *username, const uint8_t pk_id[32]);
int AksZkPqIssueChallenge(const char *origin, int64_t ttl_ms,
                          AksAuthChallenge *chal_out, uint64_t *server_ctx_id_out);
int AksZkPqCreateProof(const char *username, const uint8_t sk_id[64],
                       const AksAuthChallenge *chal, const char *actual_origin,
                       AksAuthProof *proof_out, uint8_t client_session_key_out[32]);
int AksZkPqVerifyProof(uint64_t server_ctx_id, const AksAuthProof *proof,
                       AksAuthVerifyReport *report_out);

#endif
