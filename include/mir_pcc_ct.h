// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_PCC_CT_H
#define MIR_PCC_CT_H

#include "aksmir.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
  PCC_WITNESS_CONST_BRANCH = 1,
  PCC_WITNESS_NONZERO_DIV = 2,
  PCC_WITNESS_ASSUME_ELIDE = 3
} AksPccWitnessKind;

typedef struct {
  uint32_t kind;
  uint32_t fn_idx;
  uint32_t bb_idx;
  uint32_t inst_idx;
  int64_t min_v;
  int64_t max_v;
} AksPccWitness;

typedef struct {
  int certified;
  int verified;
  int checks_elided;
  int branches_folded;
  int witness_count;
  size_t cert_bytes_len;
  uint8_t mir_digest[64];
  uint8_t pubkey[32];
} AksPccReport;

typedef struct {
  int ct_safe;
  int branch_leaks;
  int mem_leaks;
  int div_leaks;
  int branches_hardened;
} AksCtReport;

/* Ed25519-Signed Proof-Carrying Code: runs proof propagation, extracts
 * witnesses, hashes canonical MIR (SHA-512), and Ed25519-signs an AKSPCC01
 * certificate. */
int AksPccCertifyModule(MIRModule *m, uint8_t **out_cert, size_t *out_len,
                        AksPccReport *report_out);

/* Obtain the persistent compiler Ed25519 verification public key for AKSPCC01 certificates. */
void AksPccGetCompilerPubkey(uint8_t out_pk[32]);

/* Independent O(N) certificate verifier against an explicit trusted public key (or compiler key if NULL):
 * checks Ed25519 sig, MIR digest, trusted issuer pubkey, and every safety witness against the candidate MIRModule. */
int AksPccVerifyCertificateWithKey(const MIRModule *m, const uint8_t *cert, size_t cert_len,
                                   const uint8_t *expected_pk, AksPccReport *report_out);

/* Independent O(N) certificate verifier using the local compiler identity key. */
int AksPccVerifyCertificate(const MIRModule *m, const uint8_t *cert,
                            size_t cert_len, AksPccReport *report_out);

/* Constant-Time Taint Verifier: checks absence of secret-dependent
 * branches/table-indices/divs. */
int AksCtVerifyModule(const MIRModule *m, uint64_t secret_param_mask,
                      AksCtReport *report_out);

/* Automatically converts secret-dependent if/else diamond stores into
 * branchless bitwise masking ((a & mask) | (b & ~mask)) and verifies zero
 * remaining branch leaks. */
int MIRConstantTimeHarden(MIRModule *m, uint64_t secret_param_mask,
                          AksCtReport *report_out);

#endif
