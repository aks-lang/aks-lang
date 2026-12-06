// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_liquid.h"
#include "mir_autopar.h"
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

static double LiquidNowNanos(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return freq.QuadPart > 0 ? ((double)cnt.QuadPart * 1e9 / (double)freq.QuadPart) : 0.0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
#endif
}

int AksWattScheduleKernel(const MIRModule *m, const char *fn_name, int64_t trip_estimate,
                          double power_budget_watts, int vk_available,
                          AksWattScheduleReport *report_out) {
    AksWattScheduleReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!m || !fn_name) {
        if (report_out) *report_out = rep;
        return 0;
    }

    MIROffloadReport off = {0};
    MIRAnalyzeOffloadKernel(m, fn_name, trip_estimate, &off);
    double trips = (double)(off.estimated_trips > 0 ? off.estimated_trips : 1);
    double work_ops = ((double)(off.alu_ops + 1) + (double)off.mem_ops * 3.0) * trips;
    double bytes_moved = (double)(off.mem_ops > 0 ? off.mem_ops : 1) * 8.0 * trips;

    int hw_threads = AksAutoParDetectThreads();
    if (hw_threads < 1) hw_threads = 1;
    if (hw_threads > 16) hw_threads = 16;

    double best_edp = 1e99;
    int found = 0;

    /* Candidate 0: Scalar single-core */
    {
        double pw = 12.0;
        double ts = 1e-6 + work_ops / 3.5e9;
        double edp = pw * ts * ts;
        if (power_budget_watts <= 0.0 || pw <= power_budget_watts || !found) {
            best_edp = edp; found = 1;
            rep.selected_tier = LIQUID_TIER_SCALAR;
            rep.optimal_threads = 1;
            rep.estimated_watts = pw;
            rep.estimated_time_ms = ts * 1e3;
            rep.estimated_joules = pw * ts;
            rep.energy_delay_product = edp;
        }
    }

    /* Candidates 1..k: Multi-thread AutoPar sweep */
    for (int t = 2; t <= hw_threads; t *= 2) {
        double pw = 12.0 + 4.0 * (double)t;
        if (power_budget_watts > 0.0 && pw > power_budget_watts) continue;
        double eff = (double)t * 0.85;
        double ts = 1.8e-5 + (work_ops / (3.5e9 * eff)); /* include thread fork-join latency */
        double edp = pw * ts * ts;
        if (edp < best_edp) {
            best_edp = edp; found = 1;
            rep.selected_tier = LIQUID_TIER_AUTOPAR;
            rep.optimal_threads = t;
            rep.estimated_watts = pw;
            rep.estimated_time_ms = ts * 1e3;
            rep.estimated_joules = pw * ts;
            rep.energy_delay_product = edp;
        }
    }

    /* Candidate GPU SPIR-V (when arithmetic intensity high and device available) */
    if (vk_available && off.pure_kernel && off.arithmetic_intensity >= 0.05) {
        double pw = 45.0;
        if (power_budget_watts <= 0.0 || pw <= power_budget_watts) {
            double pcie_s = 1.2e-4 + bytes_moved / 1.6e10;
            double comp_s = work_ops / 8.0e10;
            double ts = pcie_s + comp_s;
            double edp = pw * ts * ts;
            if (edp < best_edp) {
                rep.selected_tier = LIQUID_TIER_GPU_SPIRV;
                rep.optimal_threads = 64;
                rep.estimated_watts = pw;
                rep.estimated_time_ms = ts * 1e3;
                rep.estimated_joules = pw * ts;
                rep.energy_delay_product = edp;
            }
        }
    }

    rep.power_budget_watts = power_budget_watts;
    if (report_out) *report_out = rep;
    return 1;
}

int AksLiquidExecuteI64(const MIRModule *m, const char *fn_name, int64_t n,
                        double power_budget_watts, AksLiquidReport *report_out) {
    AksLiquidReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!m || !fn_name) {
        if (report_out) *report_out = rep;
        return 0;
    }

    void *plan = AksAutoParTryBuildPlan(m, fn_name);
    if (!plan) {
        if (report_out) *report_out = rep;
        return 0;
    }

    int64_t total_iters = AksAutoParPlanTripCount(plan, n);
    double t0 = LiquidNowNanos();
    rep.initial_tier = LIQUID_TIER_SCALAR;

    if (total_iters <= 2048) {
        int64_t res = 0;
        int ok = AksAutoParExecutePlanSliceI64(plan, n, 0, total_iters, 1, 1, &res);
        double t1 = LiquidNowNanos();
        rep.executed = ok;
        rep.morphed_in_flight = 0;
        rep.morph_count = 0;
        rep.final_tier = LIQUID_TIER_SCALAR;
        rep.threads_used = 1;
        rep.scalar_pilot_ns = t1 - t0;
        rep.total_ns = t1 - t0;
        rep.estimated_joules = 12.0 * (rep.total_ns * 1e-9);
        rep.result = res;
        AksAutoParFreePlan(plan);
        if (report_out) *report_out = rep;
        return ok;
    }

    /* Calibration pilot on Scalar [0, pilot_n) */
    int64_t pilot = 512;
    int64_t part0 = 0;
    int ok0 = AksAutoParExecutePlanSliceI64(plan, n, 0, pilot, 1, 1, &part0);
    double tp = LiquidNowNanos();
    rep.scalar_pilot_ns = tp - t0;

    AksWattScheduleReport watt = {0};
    AksWattScheduleKernel(m, fn_name, total_iters - pilot, power_budget_watts, 0, &watt);

    int use_threads = 1;
    if (watt.selected_tier == LIQUID_TIER_AUTOPAR && watt.optimal_threads > 1) {
        use_threads = watt.optimal_threads;
        rep.morphed_in_flight = 1;
        rep.morph_count = 1;
        rep.final_tier = LIQUID_TIER_AUTOPAR;
    } else {
        rep.morphed_in_flight = 0;
        rep.final_tier = LIQUID_TIER_SCALAR;
    }

    int64_t part1 = 0;
    int ok1 = AksAutoParExecutePlanSliceI64(plan, n, pilot, total_iters, use_threads, 0, &part1);
    double tend = LiquidNowNanos();

    rep.executed = (ok0 && ok1);
    rep.threads_used = use_threads;
    rep.total_ns = tend - t0;
    rep.estimated_joules = (12.0 * (rep.scalar_pilot_ns * 1e-9)) +
                           (watt.estimated_watts * ((tend - tp) * 1e-9));
    rep.result = (int64_t)((uint64_t)part0 + (uint64_t)part1);
    AksAutoParFreePlan(plan);
    if (report_out) *report_out = rep;
    return rep.executed;
}
