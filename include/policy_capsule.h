// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef POLICY_CAPSULE_H
#define POLICY_CAPSULE_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    POLICY_OK               = 0,
    POLICY_ERR_BAD_ARG      = -1,
    POLICY_ERR_FORMAT       = -2,
    POLICY_ERR_TAMPERED     = -3,
    POLICY_ERR_EXPIRED      = -4,
    POLICY_ERR_UNAUTHORIZED = -5,
    POLICY_ERR_SHREDDED     = -6
} PolicyCapsuleStatus;

typedef struct {
    uint32_t max_reads;        /* 0 = unlimited until expiry/shred */
    int64_t  ttl_ms;           /* <= 0 = no expiry */
    int      allow_export;     /* 1 = allow re-seal/export, 0 = locked */
    const char *principal_token;
} PolicyCapsuleSpec;

typedef struct {
    int status;
    uint32_t reads_used;
    uint32_t max_reads;
    uint32_t reads_remaining;
    int shredded;
    int64_t expiry_unix_ms;
    char capsule_id_hex[33];
} PolicyOpenReport;

/* Seals payload into an authenticated, Ed25519-signed policy-bound AKSPOL01 capsule
 * with monotonic read-budget ledger tracking and secure key zeroization. */
int AksPolicySeal(const uint8_t *plaintext, size_t plaintext_len,
                  const PolicyCapsuleSpec *policy,
                  uint8_t **out_blob, size_t *out_len,
                  char out_capsule_id_hex[33]);

/* Opens a sealed capsule under expiry, caller identity, Ed25519 + MAC integrity,
 * and monotonic read-limit checks. Tampering auto-shreds keys and payload. */
int AksPolicyOpen(uint8_t *blob, size_t blob_len,
                  const char *principal_token,
                  uint8_t **out_plain, size_t *out_plain_len,
                  PolicyOpenReport *report_out);

/* Permanently revokes a capsule: destroys ledger key material, overwrites payload with
 * CSPRNG bytes followed by AksCryptoSecureZero, and tombstones the capsule header. */
int AksPolicyShred(uint8_t *blob, size_t blob_len, const char *capsule_id_hex);

/* Inspects non-secret policy metadata without consuming a read. */
int AksPolicyInspect(const uint8_t *blob, size_t blob_len, PolicyOpenReport *report_out);

#endif
