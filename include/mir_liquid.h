// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_LIQUID_H
#define MIR_LIQUID_H

#include "aksmir.h"
#include "mir_offload.h"
#include <stdint.h>

typedef enum {
    LIQUID_TIER_SCALAR = 0,
    LIQUID_TIER_AUTOPAR = 1,
    LIQUID_TIER_GPU_SPIRV = 2
} AksLiquidTier;

typedef struct {
    AksLiquidTier selected_tier;
    int optimal_threads;
    double power_budget_watts;
    double estimated_watts;
    double estimated_time_ms;
    double estimated_joules;
    double energy_delay_product;
} AksWattScheduleReport;

typedef struct {
    int executed;
    int morphed_in_flight;
    int morph_count;
    AksLiquidTier initial_tier;
    AksLiquidTier final_tier;
    int threads_used;
    double scalar_pilot_ns;
    double total_ns;
    double estimated_joules;
    int64_t result;
} AksLiquidReport;

/* Energy-Delay Scheduler: selects target + thread count minimizing
 * Energy-Delay Product (Watts * Time^2) subject to power_budget_watts (<=0: unconstrained). */
int AksWattScheduleKernel(const MIRModule *m, const char *fn_name, int64_t trip_estimate,
                          double power_budget_watts, int vk_available,
                          AksWattScheduleReport *report_out);

/* Adaptive Tier Dispatcher: runs live calibration pilot on Scalar, compares live ns/iter
 * & Energy-Delay Product against remaining workload, and switches onto AutoPar threads. */
int AksLiquidExecuteI64(const MIRModule *m, const char *fn_name, int64_t n,
                        double power_budget_watts, AksLiquidReport *report_out);

#endif
