// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef DST_SIM_H
#define DST_SIM_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t seed;
    uint64_t prng_state[4];
    int64_t  virtual_clock_ns;
    int      chaos_pct;
    uint64_t faults_injected;
    uint64_t drops_injected;
    uint64_t reorders_injected;
    uint64_t steps_executed;
    uint64_t trace_hash;
} AksDstContext;

typedef struct {
    int passed_all;
    int bug_found;
    uint64_t failing_seed;
    int trials_run;
    int chaos_pct;
    uint64_t total_faults_injected;
    uint64_t trace_hash;
    int64_t result_i64;
    char error_msg[192];
} AksDstReport;

/* Deterministic seeded PRNG + virtual discrete-event clock primitives */
void AksDstInit(AksDstContext *ctx, uint64_t seed, int chaos_pct);
uint64_t AksDstNextU64(AksDstContext *ctx);
double AksDstNextFloat01(AksDstContext *ctx);
int64_t AksDstAdvanceClockNs(AksDstContext *ctx, int64_t delta_ns);

/* Simulates chaos-fault packet schedule decision (returns 1 = deliver, 0 = drop) */
int AksDstShouldDeliverPacket(AksDstContext *ctx);

/* Runs AKS source deterministically under single-seed DST virtual clock & PRNG */
int AksDstRunSingleSeed(const char *src, uint64_t seed, int chaos_pct, AksDstReport *report_out);

/* Sweeps base_seed .. base_seed + trials - 1 under chaos injection until bug found or all pass */
int AksDstSweepChaos(const char *src, uint64_t base_seed, int trials, int chaos_pct,
                     AksDstReport *report_out);

#endif
