// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef CAUSAL_REPAIR_H
#define CAUSAL_REPAIR_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int localized;
    int repaired;
    int pcc_certified;
    int safety_verified;
    int regressions;
    int passing_checked;
    int failing_healed;
    int fault_bb;
    int fault_inst;
    char root_cause[160];
    char cert_digest_hex[33];
} AksCausalRepairReport;

/* Runs counterfactual execution trace differencing across passing and failing inputs
 * on fn_name, localizes the exact diverging MIR trap instruction (e.g. unproven zero
 * divisor), synthesizes a minimal guard patch in MIR, verifies 0 regressions across
 * all passing inputs and clean recovery across all failing inputs, and certifies the
 * repaired MIR with AksMirVerifySafetyGate + Ed25519 AKSPCC01. */
int AksCausalDiagnoseAndPatch(const char *src, const char *fn_name,
                              const int64_t *pass_args, int pass_count,
                              const int64_t *fail_args, int fail_count,
                              int64_t safe_fallback,
                              AksCausalRepairReport *report_out);

#endif
