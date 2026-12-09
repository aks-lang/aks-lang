// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef FHE_COMPUTE_H
#define FHE_COMPUTE_H

#include <stddef.h>
#include <stdint.h>

/* EXPERIMENTAL RESEARCH PROTOTYPE — NOT INDEPENDENTLY AUDITED:
 * Parameter set N=1024, log2(q)=53, t=65537 supports additive chains and
 * depth-1 BFV multiplications for correctness testing, but falls BELOW 128-bit
 * lattice security under HomomorphicEncryption.org tables (which cap log2(q) at
 * <=27..29 bits for N=1024; 53-bit q requires N >= 2048/4096 for production use).
 * See docs/CRYPTO_SECURITY_ANALYSIS.md for parameter & noise-depth analysis. */
#define FHE_RING_N   1024
#define FHE_MOD_Q    9007199254614017ULL  /* 53-bit NTT prime: 2^53 - 126975 (q = 1 mod 2048) */
#define FHE_PLAIN_T  65537ULL             /* Fermat prime F4 */

typedef struct {
    uint64_t coeff[FHE_RING_N];
} FhePoly;

typedef struct {
    FhePoly s;
} FheSecretKey;

typedef struct {
    FhePoly pk0;
    FhePoly pk1;
    FhePoly rlk0[3]; /* 3-limb base-2^18 relinearization key for s^2 */
    FhePoly rlk1[3];
} FheEvalKey;

typedef struct {
    FhePoly c0;
    FhePoly c1;
} FheCiphertext;

/* Generates fresh RLWE secret key s (ternary), public key (pk0, pk1), and relinearization key. */
void AksFheKeygen(FheSecretKey *sk_out, FheEvalKey *ek_out);

/* Encrypts an integer plaintext m mod FHE_PLAIN_T under public key with CSPRNG RLWE noise. */
void AksFheEncrypt(const FheEvalKey *ek, int64_t msg, FheCiphertext *ct_out);

/* Decrypts ciphertext mod FHE_PLAIN_T using secret key (handles negative encoded values cleanly). */
int64_t AksFheDecrypt(const FheSecretKey *sk, const FheCiphertext *ct);

/* Homomorphic ciphertext addition, subtraction, scalar multiply, and relinearized ciphertext multiply. */
void AksFheAdd(const FheCiphertext *a, const FheCiphertext *b, FheCiphertext *out);
void AksFheSub(const FheCiphertext *a, const FheCiphertext *b, FheCiphertext *out);
void AksFheMulPlain(const FheCiphertext *a, int64_t scalar, FheCiphertext *out);
void AksFheMul(const FheEvalKey *ek, const FheCiphertext *a, const FheCiphertext *b, FheCiphertext *out);

/* Computes encrypted dot product Sum_i (a[i] * b[i]) without decrypting any element. */
void AksFheDotProduct(const FheEvalKey *ek, const FheCiphertext *a, const FheCiphertext *b,
                      int count, FheCiphertext *out);

#endif
