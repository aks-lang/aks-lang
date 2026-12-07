// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef LINEAR_LEDGER_H
#define LINEAR_LEDGER_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int valid;
    int violations;
    int linear_assets_tracked;
    int transfers_verified;
    int line;
    char reason[192];
} AksAssetVerifyReport;

typedef struct {
    int ok;
    int64_t total_supply;
    int64_t minted_sum;
    int64_t burned_sum;
    uint64_t tx_count;
    char state_hash_hex[65];
    char error_msg[128];
} AksLedgerReport;

typedef struct AksLedger AksLedger;

/* Static Linear Conservation Verifier: checks AST/control flow for double-spends
 * (use-after-move), dropped/leaked unconsumed linear assets, asymmetric if/else
 * consumption, and missing transfer/burn accounting before execution. */
int AksMirVerifyAssetConservation(const char *src, AksAssetVerifyReport *report_out);

/* Overflow-checked double-entry linear asset ledger with Blake2b audit chain */
AksLedger *AksLedgerCreate(void);
void AksLedgerFree(AksLedger *lg);
int AksLedgerMint(AksLedger *lg, const char *account, int64_t amount, AksLedgerReport *rep_out);
int AksLedgerTransfer(AksLedger *lg, const char *from_acct, const char *to_acct,
                      int64_t amount, AksLedgerReport *rep_out);
int AksLedgerBurn(AksLedger *lg, const char *account, int64_t amount, AksLedgerReport *rep_out);
int64_t AksLedgerBalance(const AksLedger *lg, const char *account);
int AksLedgerAudit(const AksLedger *lg, AksLedgerReport *rep_out);

#endif
