// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_TIME_TRAVEL_H
#define AKS_TIME_TRAVEL_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TT_VAL_NULL = 0,
    TT_VAL_INT  = 1,
    TT_VAL_FLOAT = 2,
    TT_VAL_BOOL = 3,
    TT_VAL_STR  = 4,
    TT_VAL_CANARY = 5
} AksTtValKind;

typedef struct {
    uint8_t kind;
    int64_t ival;
    double  fval;
    char    str[128];
} AksTtScalar;

typedef enum {
    TT_DELTA_LOCAL  = 1,
    TT_DELTA_GLOBAL = 2
} AksTtDeltaKind;

typedef struct {
    uint32_t    step;
    int32_t     line;
    uint8_t     delta_kind;
    uint16_t    frame_idx;
    uint16_t    slot_idx;
    char        fn_name[128];
    char        var_name[128];
    AksTtScalar old_val;
    AksTtScalar new_val;
} AksTtDelta;

typedef struct {
    char    fn_name[128];
    int32_t ip_off;
    int32_t slotsbase;
    int32_t argc;
} AksTtFrameState;

typedef struct {
    char        name[128];
    AksTtScalar val;
} AksTtGlobalState;

typedef struct {
    uint32_t        step;
    int32_t         line;
    uint32_t        framecount;
    uint32_t        stacktop;
    uint32_t        globalcount;
    AksTtFrameState *frames;
    AksTtScalar     *stack;
    AksTtGlobalState *globals;
} AksTtSnapshot;

typedef struct {
    uint32_t step;
    int32_t  line;
    uint32_t fn_id;
    char     fn_name[128];
    uint32_t pc;
    uint8_t  op;
    int32_t  stacktop;
    int32_t  framecount;
    int32_t  snap_idx;
} AksTtStepInfo;

typedef struct AksTtSession {
    char          *source;
    uint32_t       user_start_pc;
    int            armed;
    int            pause_only_mode;
    uint32_t       target_pause_step;
    AksTtStepInfo *steps;
    uint32_t       step_count;
    uint32_t       step_cap;

    AksTtDelta    *deltas;
    uint32_t       delta_count;
    uint32_t       delta_cap;

    AksTtSnapshot *snaps;
    uint32_t       snap_count;
    uint32_t       snap_cap;

    uint32_t       cursor;
    int64_t        final_result_i64;
    int            completed;
    int            truncated;
    int            oom;
    char           failure_reason[256];
} AksTtSession;

typedef struct {
    int      found;
    uint32_t step;
    int32_t  line;
    char     fn_name[128];
    char     var_name[128];
    int64_t  old_i64;
    int64_t  new_i64;
} AksTtWatchEvent;

typedef struct {
    int      forked;
    uint32_t fork_step;
    uint32_t original_steps;
    int64_t  original_result_i64;
    int64_t  counterfactual_result_i64;
    char     var_overridden[128];
    int64_t  override_i64;
    char     failure_reason[256];
} AksTtForkReport;

/* VM recording hook invoked on each stack-interpreter step */
void AksTtRecordStep(void *vm_ptr, void *task_ptr, void *frame_ptr,
                     const uint8_t *ip, const AKSValue *stacktop);

/* Session lifecycle & reversible execution API */
AksTtSession *AksTtRunSession(const char *src);
void AksTtFreeSession(AksTtSession *sess);

int AksTtRewindTo(AksTtSession *sess, uint32_t target_step);
int AksTtStepBack(AksTtSession *sess);
int AksTtStepForward(AksTtSession *sess);
int AksTtGetGlobalAtCursor(const AksTtSession *sess, const char *name, int64_t *out_i64);
int AksTtGetLocalAtCursor(const AksTtSession *sess, const char *name, int64_t *out_i64);
int AksTtGetVarAtCursor(const AksTtSession *sess, const char *name, int64_t *out_i64);
int AksTtGetVarScalarAtCursor(const AksTtSession *sess, const char *name, AksTtScalar *out_val);
int AksTtWhoChanged(const AksTtSession *sess, const char *var_name,
                    uint32_t at_or_before_step, AksTtWatchEvent *out_ev);

/* Rewinds to fork_step, overrides var_name = override_i64, and resumes live VM forward */
int AksTtForkCounterfactual(const AksTtSession *sess, uint32_t fork_step,
                            const char *var_name, int64_t override_i64,
                            AksTtForkReport *report_out);

#ifdef __cplusplus
}
#endif

#endif
