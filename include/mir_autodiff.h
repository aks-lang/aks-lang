// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_AUTODIFF_H
#define MIR_AUTODIFF_H

#include "aksmir.h"

typedef struct {
    int converged;
    int iterations;
    double initial_val;
    double final_val;
    double target_val;
    double abs_error;
    int grad_fn_generated;
} MIRInverseReport;

MIRFunc *MIRBuildAdjointFunc(MIRModule *m, const char *fn_name, const char *grad_fn_name);
MIRFunc *MIRBuildAdjointPartial(MIRModule *m, const char *fn_name, int param_idx, const char *partial_name);
int MIREvalFuncF64(const MIRModule *m, const char *fn_name,
                   const double *args, int argc,
                   double *out_arr, int out_arr_len,
                   double *out_val);
int MIREvalFuncWithGradCFG(const MIRModule *m, const char *fn_name,
                           const double *args, int argc,
                           double *grads_out, int grad_cap,
                           double *out_val);
int MIRSolveInverse(MIRModule *m, const char *fn_name, double target_val,
                    const double *init_params, int param_count,
                    int max_iters, double tol,
                    double *out_params, MIRInverseReport *report);

#endif
