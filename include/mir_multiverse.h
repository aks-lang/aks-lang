// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_MULTIVERSE_H
#define MIR_MULTIVERSE_H

#include "aksmir.h"
#include "effect_replay.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int panicked_originally;
    int healed;
    int winning_timeline_id;
    int winning_candidate_idx;
    int64_t winning_override_val;
    int capsule_events;
    int timeline_diffs;
    int64_t result_i64;
    double result_f64;
    int result_is_float;
} AksMultiverseRecoverReport;

typedef struct {
    int original_trapped;
    int antibody_synthesized;
    int verified_mir;
    int patched_survived;
    int64_t patched_result;
    size_t packet_bytes;
} AksVaccineReport;

typedef struct {
    int launched;
    int hit;
    int predicted_count;
    int matched_idx;
    int64_t result_i64;
    double worker_ms;
    int capsule_events;
} AksGhostReport;

/* Capsule Replay Recovery: runs source+fn(primary_arg) inside an effect-recorded sandboxed VM.
 * On runtime error, rewinds .akscap capsule, forks timelines across candidate_vals,
 * commits the first surviving timeline, and reports AksCapsuleCompare diffs. */
int AksMultiverseRecover(const char *src, const char *fn_name,
                         int64_t primary_arg,
                         const int64_t *candidates, int candidate_count,
                         const char *save_capsule_path,
                         AksMultiverseRecoverReport *report_out);

/* MIR Fault-Guard Synthesis (AKSVAX01): detects trapping MIR instruction on bad_arg,
 * injects MIR precondition guard into fn_name, validates MIRVerify, and signs packet. */
int AksVaccineSynthesizeAndApply(MIRModule *m, const char *fn_name,
                                 int64_t bad_arg, int64_t fallback_val,
                                 uint8_t **out_packet, size_t *out_len,
                                 AksVaccineReport *report_out);

/* Verifies Ed25519 signature of an AKSVAX01 guard packet and patches target_m live. */
int AksVaccineApplyPacket(MIRModule *target_m, const uint8_t *packet, size_t packet_len,
                          AksVaccineReport *report_out);

/* Speculative Isolated Worker Futures: spawns up to 8 isolated sandboxed worker VMs
 * running predicted inputs concurrently with .akscap isolation and zero host writes. */
int AksGhostPredictLaunch(const char *src, const char *fn_name,
                          const int64_t *predicted_args, int count);
int AksGhostResolve(int ghost_id, int64_t actual_arg, AksGhostReport *report_out);

#endif
