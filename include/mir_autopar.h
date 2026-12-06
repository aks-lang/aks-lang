// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_AUTOPAR_H
#define MIR_AUTOPAR_H

#include "aksmir.h"
#include <stdint.h>

typedef struct {
    int loops_analyzed;
    int parallelizable_loops;
    int reduction_loops;
    int disjoint_store_loops;
    int is_parallel_safe;
} MIRAutoParReport;

typedef double (*AksAutoParSliceFn)(int64_t start, int64_t end, void *userdata);

int MIRAnalyzeLoopParallelism(const MIRModule *m, const char *fn_name, MIRAutoParReport *rep_out);
int AksAutoParDetectThreads(void);
int AksAutoParExecute(int64_t total_iters, AksAutoParSliceFn slice_fn, void *userdata,
                      int requested_threads, double *out_total_reduce);

/* Automatic runtime parallelization plan for single-induction integer reduction loops */
void *AksAutoParTryBuildPlan(const MIRModule *m, const char *fn_name);
void *AksAutoParClonePlan(const void *plan);
void  AksAutoParFreePlan(void *plan);
int64_t AksAutoParPlanTripCount(const void *plan, int64_t n);
int   AksAutoParExecutePlanSliceI64(const void *plan, int64_t n,
                                    int64_t start_it, int64_t end_it,
                                    int requested_threads, int include_init_acc,
                                    int64_t *out_total);
int   AksAutoParExecutePlanI64(const void *plan, int64_t n, int64_t *out_total);

#endif
