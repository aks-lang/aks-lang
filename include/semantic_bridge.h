// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SEMANTIC_BRIDGE_H
#define SEMANTIC_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    SEM_TY_INT = 0,
    SEM_TY_FLOAT = 1,
    SEM_TY_STR = 2,
    SEM_TY_BOOL = 3
} SemFieldType;

typedef enum {
    UNIT_NONE = 0,
    UNIT_USD = 1,
    UNIT_CENTS = 2,
    UNIT_SEC = 3,
    UNIT_MS = 4,
    UNIT_METERS = 5,
    UNIT_KM = 6
} SemUnit;

typedef struct {
    char name[48];
    char alias[48];
    SemFieldType type;
    SemUnit unit;
    int required;
    int64_t def_i;
    double def_f;
    char def_s[64];
} SemFieldDef;

#define SEM_MAX_FIELDS 32

typedef struct {
    SemFieldDef fields[SEM_MAX_FIELDS];
    int field_count;
} SemSchema;

typedef struct {
    SemFieldType type;
    int64_t ival;
    double fval;
    char sval[64];
} BridgeValue;

typedef struct {
    int valid;
    int dst_count;
    int src_indices[SEM_MAX_FIELDS];   /* -1 = use target default */
    SemFieldType src_types[SEM_MAX_FIELDS];
    SemFieldType dst_types[SEM_MAX_FIELDS];
    double scale[SEM_MAX_FIELDS];
    BridgeValue defaults[SEM_MAX_FIELDS];
    int has_default[SEM_MAX_FIELDS];
    int conversions_applied;
    char error_msg[160];
} BridgePlan;

/* Synthesizes a type- and dimension-verified zero-glue adapter mapping src_schema -> dst_schema */
int AksBridgeCompilePlan(const SemSchema *src_schema, const SemSchema *dst_schema, BridgePlan *plan_out);

/* Executes compiled bridge plan over a source payload array into target payload order/units */
int AksBridgeExecute(const BridgePlan *plan, const BridgeValue *src_vals, int src_count,
                     BridgeValue *dst_vals_out, int dst_cap);

#endif
