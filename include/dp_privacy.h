// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_DP_PRIVACY_H
#define AKS_DP_PRIVACY_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int    safe;
    int    private_vars_tracked;
    int    clamps_verified;
    int    leak_count;
    int    first_leak_line;
    double inferred_sensitivity;
    char   first_leak_reason[128];
    char   summary[256];
} AksDpAnalyzeReport;

typedef struct {
    double   epsilon_max;
    double   epsilon_spent;
    double   delta_max;
    int      queries_executed;
    int      queries_blocked;
    uint8_t  ledger_hash[32];
} AksDpLedger;

typedef struct {
    int     allowed;
    int     budget_exhausted;
    double  raw_value;
    double  noisy_value;
    double  noise_scale_b;
    double  epsilon_cost;
    double  remaining_epsilon;
    char    ledger_hash_hex[65];
} AksDpReleaseReport;

struct Node;

/* Parse AKS source AST (or inspect parsed AST node) and statically prove finite sensitivity + no raw private leak */
int AksDpAnalyzeProgram(const char *src, AksDpAnalyzeReport *report_out);
int AksDpAnalyzeAstNode(const struct Node *n, AksDpAnalyzeReport *report_out);

/* Cryptographic privacy budget ledger + calibrated CSPRNG Laplace release */
void AksDpLedgerInit(AksDpLedger *lg, double epsilon_max, double delta_max);
int  AksDpReleaseLaplace(AksDpLedger *lg, double raw_value, double l1_sensitivity,
                         double epsilon_cost, AksDpReleaseReport *report_out);

#ifdef __cplusplus
}
#endif

#endif
