// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef EFFECT_REPLAY_H
#define EFFECT_REPLAY_H

#include <stdint.h>

typedef enum {
    AKS_EVT_EFFECT_RESUME = 1,
    AKS_EVT_RANDOM = 2,
    AKS_EVT_CLOCK = 3,
    AKS_EVT_IO = 4,
    AKS_EVT_CHECKPOINT = 5
} AksEffectEvtKind;

typedef enum {
    AKS_CAP_NONE = 0,
    AKS_CAP_INT = 1,
    AKS_CAP_FLOAT = 2,
    AKS_CAP_STR = 3
} AksCapsuleValKind;

typedef struct {
    uint64_t seq;
    AksEffectEvtKind kind;
    AksCapsuleValKind val_kind;
    int line;
    int64_t ival;
    double fval;
    char op_name[64];
    char *sval;
} AksEffectEvent;

typedef struct {
    int timeline_id;
    int parent_timeline_id;
    int fork_split_idx;
    int recording;
    int replaying;
    int cursor;
    AksEffectEvent *events;
    int count;
    int cap;
} AksEffectCapsule;

typedef struct {
    int first_diff_idx;
    int diff_count;
    int len_a;
    int len_b;
} AksTimelineDiff;

AksEffectCapsule *AksCapsuleCreate(int timeline_id);
void AksCapsuleFree(AksEffectCapsule *cap);
int AksCapsuleRecordInt(AksEffectCapsule *cap, AksEffectEvtKind kind, const char *op, int line, int64_t v);
int AksCapsuleRecordFloat(AksEffectCapsule *cap, AksEffectEvtKind kind, const char *op, int line, double v);
int AksCapsuleRecordStr(AksEffectCapsule *cap, AksEffectEvtKind kind, const char *op, int line, const char *v);
void AksCapsuleRewind(AksEffectCapsule *cap, int index);
int AksCapsuleReplayNextInt(AksEffectCapsule *cap, int64_t *out_v);
int AksCapsuleReplayNextFloat(AksEffectCapsule *cap, double *out_v);
int AksCapsuleReplayNextStr(AksEffectCapsule *cap, const char **out_s);
AksEffectCapsule *AksCapsuleForkAt(const AksEffectCapsule *src, int split_idx,
                                   int new_timeline_id, int64_t override_ival);
int AksCapsuleSave(const AksEffectCapsule *cap, const char *path);
AksEffectCapsule *AksCapsuleLoad(const char *path);
AksTimelineDiff AksCapsuleCompare(const AksEffectCapsule *a, const AksEffectCapsule *b);

/* Task-scoped deterministic record/replay helpers (capsule_mode: 1=record, 2=replay) */
int AksTaskReplayInt(void *active_cap, int cap_mode, AksEffectEvtKind kind, int64_t *out_v);
void AksTaskRecordInt(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char *op, int64_t v);
int AksTaskReplayFloat(void *active_cap, int cap_mode, AksEffectEvtKind kind, double *out_v);
void AksTaskRecordFloat(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char *op, double v);
int AksTaskReplayStr(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char **out_s);
void AksTaskRecordStr(void *active_cap, int cap_mode, AksEffectEvtKind kind, const char *op, const char *s);

#endif
