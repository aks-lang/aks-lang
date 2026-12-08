// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_EPHEMERAL_EPOCH_H
#define AKS_EPHEMERAL_EPOCH_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AKS_MAX_EPOCH_ITEMS 128

typedef struct {
    int    safe;
    int    ephemeral_vars_tracked;
    int    escape_violations;
    int    first_violation_line;
    char   first_violation[128];
} AksEpochVerifyReport;

typedef struct {
    int      obliterated;
    uint32_t epoch_id;
    uint32_t generation;
    int      items_shredded;
    int      verified_signature;
    int      read_after_erase_blocked;
    uint8_t  pk[32];
    uint8_t  sig[64];
    uint8_t  items_digest[32];
    char     attestation_hex[65];
} AksEpochErasureReceipt;

struct Node;

/* Static flow checker: forbids ephemeral / EpochBind values leaking into un-tagged globals or print */
int AksEpochVerifyCode(const char *src, AksEpochVerifyReport *report_out);
int AksEpochVerifyAstNode(const struct Node *n, AksEpochVerifyReport *report_out);

/* Runtime key-wrapped ephemeral epoch storage + O(1) cryptographic erasure */
int AksEpochCreate(void);
int AksEpochStoreStr(int epoch_handle, const char *plaintext);
int AksEpochReadStr(int epoch_handle, int item_idx, char *out_buf, size_t out_sz);
int AksEpochObliterate(int epoch_handle, AksEpochErasureReceipt *receipt_out);
int AksEpochVerifyReceipt(const AksEpochErasureReceipt *receipt);

#ifdef __cplusplus
}
#endif

#endif
