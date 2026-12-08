// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "semantic_bridge.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void CanonToken(const char *in, char *out, size_t out_sz) {
    if (!in || !out || out_sz == 0) return;
    /* If nested prefix like "user.customer_id", strip container dots only after checking */
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < out_sz; i++) {
        unsigned char ch = (unsigned char)in[i];
        if (ch == '_' || ch == '-' || ch == '.' || ch == ' ') continue;
        out[j++] = (char)tolower(ch);
    }
    out[j] = '\0';

    /* Apply standard canonical synonym expansions */
    struct { const char *abbr; const char *full; } syn[] = {
        { "custid", "customerid" },
        { "cust", "customer" },
        { "amt", "amount" },
        { "pricecents", "amount" },
        { "amountcents", "amount" },
        { "amountusd", "amount" },
        { "priceusd", "amount" },
        { "durms", "duration" },
        { "durationms", "duration" },
        { "durations", "duration" },
        { "dursec", "duration" },
        { "distm", "distance" },
        { "distkm", "distance" },
        { "distancem", "distance" },
        { "distancekm", "distance" },
        { "ts", "timestamp" }
    };
    for (size_t k = 0; k < sizeof(syn) / sizeof(syn[0]); k++) {
        if (strcmp(out, syn[k].abbr) == 0) {
            snprintf(out, out_sz, "%s", syn[k].full);
            break;
        }
    }
}

static int FieldsMatch(const SemFieldDef *sf, const SemFieldDef *df) {
    char s1[64], s2[64], d1[64], d2[64];
    CanonToken(sf->name, s1, sizeof(s1));
    CanonToken(sf->alias, s2, sizeof(s2));
    CanonToken(df->name, d1, sizeof(d1));
    CanonToken(df->alias, d2, sizeof(d2));
    if (s1[0] && d1[0] && strcmp(s1, d1) == 0) return 1;
    if (s1[0] && d2[0] && strcmp(s1, d2) == 0) return 1;
    if (s2[0] && d1[0] && strcmp(s2, d1) == 0) return 1;
    if (s2[0] && d2[0] && strcmp(s2, d2) == 0) return 1;
    /* Also strip dot prefix if matching flat vs nested (e.g. "customer.id" <-> "id") */
    const char *sdot = strrchr(sf->name, '.');
    const char *ddot = strrchr(df->name, '.');
    if (sdot) {
        CanonToken(sdot + 1, s1, sizeof(s1));
        if (strcmp(s1, d1) == 0) return 1;
    }
    if (ddot) {
        CanonToken(ddot + 1, d1, sizeof(d1));
        if (strcmp(s1, d1) == 0) return 1;
    }
    return 0;
}

static const char *UnitName(SemUnit u) {
    switch (u) {
        case UNIT_USD: return "usd";
        case UNIT_CENTS: return "cents";
        case UNIT_SEC: return "sec";
        case UNIT_MS: return "ms";
        case UNIT_METERS: return "meters";
        case UNIT_KM: return "km";
        default: return "none";
    }
}

static int ComputeUnitScale(SemUnit src_u, SemUnit dst_u, double *scale_out) {
    if (src_u == dst_u || src_u == UNIT_NONE || dst_u == UNIT_NONE) {
        *scale_out = 1.0;
        return 1;
    }
    if (src_u == UNIT_CENTS && dst_u == UNIT_USD) { *scale_out = 0.01; return 1; }
    if (src_u == UNIT_USD && dst_u == UNIT_CENTS) { *scale_out = 100.0; return 1; }
    if (src_u == UNIT_MS && dst_u == UNIT_SEC)   { *scale_out = 0.001; return 1; }
    if (src_u == UNIT_SEC && dst_u == UNIT_MS)   { *scale_out = 1000.0; return 1; }
    if (src_u == UNIT_METERS && dst_u == UNIT_KM){ *scale_out = 0.001; return 1; }
    if (src_u == UNIT_KM && dst_u == UNIT_METERS){ *scale_out = 1000.0; return 1; }
    return 0;
}

static int TypesCompatible(SemFieldType src_t, SemFieldType dst_t) {
    if (src_t == dst_t) return 1;
    if ((src_t == SEM_TY_INT && dst_t == SEM_TY_FLOAT) ||
        (src_t == SEM_TY_FLOAT && dst_t == SEM_TY_INT)) return 1;
    if (dst_t == SEM_TY_STR) return 1;
    return 0;
}

int AksBridgeCompilePlan(const SemSchema *src_schema, const SemSchema *dst_schema, BridgePlan *plan_out) {
    BridgePlan plan;
    memset(&plan, 0, sizeof(plan));
    if (!src_schema || !dst_schema || dst_schema->field_count <= 0 ||
        src_schema->field_count > SEM_MAX_FIELDS || dst_schema->field_count > SEM_MAX_FIELDS) {
        snprintf(plan.error_msg, sizeof(plan.error_msg), "invalid schema arguments");
        if (plan_out) *plan_out = plan;
        return 0;
    }

    plan.dst_count = dst_schema->field_count;
    for (int di = 0; di < dst_schema->field_count; di++) {
        const SemFieldDef *df = &dst_schema->fields[di];
        int matched = -1;
        for (int si = 0; si < src_schema->field_count; si++) {
            if (FieldsMatch(&src_schema->fields[si], df)) {
                matched = si;
                break;
            }
        }
        if (matched < 0) {
            if (df->required) {
                snprintf(plan.error_msg, sizeof(plan.error_msg),
                         "missing required target field '%.48s'", df->name);
                if (plan_out) *plan_out = plan;
                return 0;
            }
            plan.src_indices[di] = -1;
            plan.dst_types[di] = df->type;
            plan.scale[di] = 1.0;
            plan.has_default[di] = 1;
            plan.defaults[di].type = df->type;
            plan.defaults[di].ival = df->def_i;
            plan.defaults[di].fval = df->def_f;
            snprintf(plan.defaults[di].sval, sizeof(plan.defaults[di].sval), "%s", df->def_s);
            continue;
        }

        const SemFieldDef *sf = &src_schema->fields[matched];
        if (!TypesCompatible(sf->type, df->type)) {
            snprintf(plan.error_msg, sizeof(plan.error_msg),
                     "incompatible field types for '%.48s' -> '%.48s'", sf->name, df->name);
            if (plan_out) *plan_out = plan;
            return 0;
        }
        double sc = 1.0;
        if (!ComputeUnitScale(sf->unit, df->unit, &sc)) {
            snprintf(plan.error_msg, sizeof(plan.error_msg),
                     "incompatible physical units: %s cannot convert to %s for '%.48s'",
                     UnitName(sf->unit), UnitName(df->unit), df->name);
            if (plan_out) *plan_out = plan;
            return 0;
        }
        plan.src_indices[di] = matched;
        plan.src_types[di] = sf->type;
        plan.dst_types[di] = df->type;
        plan.scale[di] = sc;
        if (sf->unit != df->unit || sf->type != df->type || matched != di) {
            plan.conversions_applied++;
        }
    }

    plan.valid = 1;
    if (plan_out) *plan_out = plan;
    return 1;
}

int AksBridgeExecute(const BridgePlan *plan, const BridgeValue *src_vals, int src_count,
                     BridgeValue *dst_vals_out, int dst_cap) {
    if (!plan || !plan->valid || !src_vals || !dst_vals_out || dst_cap < plan->dst_count)
        return 0;

    for (int di = 0; di < plan->dst_count; di++) {
        int si = plan->src_indices[di];
        if (si < 0) {
            dst_vals_out[di] = plan->defaults[di];
            continue;
        }
        if (si >= src_count) return 0;
        const BridgeValue *sv = &src_vals[si];
        BridgeValue *dv = &dst_vals_out[di];
        memset(dv, 0, sizeof(*dv));
        dv->type = plan->dst_types[di];

        double sc = plan->scale[di];
        double num = (sv->type == SEM_TY_FLOAT) ? sv->fval : (double)sv->ival;
        if (plan->dst_types[di] == SEM_TY_INT) {
            if (sv->type == SEM_TY_BOOL) dv->ival = sv->ival ? 1 : 0;
            else dv->ival = (int64_t)llround(num * sc);
        } else if (plan->dst_types[di] == SEM_TY_FLOAT) {
            dv->fval = num * sc;
        } else if (plan->dst_types[di] == SEM_TY_BOOL) {
            dv->ival = sv->ival ? 1 : 0;
        } else {
            if (sv->type == SEM_TY_STR) snprintf(dv->sval, sizeof(dv->sval), "%s", sv->sval);
            else if (sv->type == SEM_TY_FLOAT) snprintf(dv->sval, sizeof(dv->sval), "%.6g", sv->fval);
            else snprintf(dv->sval, sizeof(dv->sval), "%lld", (long long)sv->ival);
        }
    }
    return 1;
}
