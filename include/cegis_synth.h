// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef CEGIS_SYNTH_H
#define CEGIS_SYNTH_H

#include <stddef.h>
#include <stdint.h>

#define SYNTH_INV_NONE        0u
#define SYNTH_INV_NONNEG      (1u << 0)
#define SYNTH_INV_EVEN        (1u << 1)
#define SYNTH_INV_COMMUTATIVE (1u << 2)

typedef struct {
    int64_t x;
    int64_t y;
    int64_t expected;
} AksSynthExample;

typedef struct {
    int synthesized;
    int verified;
    int pcc_certified;
    int candidates_explored;
    int pruned_by_obs_equiv;
    int cegis_iterations;
    int counterexamples_found;
    char formula[192];
    char aks_source[512];
    char pcc_hex[33];
} AksSynthReport;

/* Offline CEGIS Program Synthesizer:
 * Uses bottom-up observational-equivalence enumeration over {x, y, constants, +, -, *, ^, &}
 * paired with counterexample-guided invariant verification and PCC Ed25519 certification. */
int AksCegisSynthesize(const AksSynthExample *examples, int num_examples,
                       uint32_t inv_mask, int max_ast_depth,
                       AksSynthReport *report_out);

#endif
