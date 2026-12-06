// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_HYBRID_INV_H
#define MIR_HYBRID_INV_H

#include "aksmir.h"
#include "mir_autodiff.h"
#include "effect_replay.h"

typedef struct {
    int solved;
    int symbolic_closed_form;
    int degree;
    int iterations;
    double final_val;
    double abs_error;
} MIRHybridInvReport;

typedef struct {
    int slot_or_event_idx;
    int is_capsule_event;
    char label[64];
    double value;
    double sensitivity;
    double causal_share;
    double suggested_delta;
} AksBlameEntry;

typedef struct {
    double actual_val;
    double expected_val;
    double total_error;
    int entry_count;
    AksBlameEntry entries[16];
} AksReverseBlameReport;

/* Symbolic + Adjoint Hybrid Inversion: analytically solves linear/quadratic MIR DAGs
 * in 0 iterations, falling back to dynamic-tape MIR adjoint optimization. */
int MIRHybridSolveInverse(MIRModule *m, const char *fn_name, double target_val,
                          const double *init_params, int param_count,
                          int max_iters, double tol,
                          double *out_params, MIRHybridInvReport *report_out);

/* CFG Sensitivity Reverse Blame: uses MIR dynamic-tape reverse-mode sensitivity
 * d(Output)/d(Param_k) + recorded capsule impact to rank root causes and deltas. */
int MIRReverseBlame(const MIRModule *m, const char *fn_name,
                    const double *args, int argc, double expected_target,
                    const AksEffectCapsule *cap, AksReverseBlameReport *report_out);

#endif
