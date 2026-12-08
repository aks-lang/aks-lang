// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_HOT_UPGRADE_H
#define AKS_HOT_UPGRADE_H

#include "value.h"
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int     upgraded;
    int     rolled_back;
    int     functions_swapped;
    int     structs_migrated;
    int     fields_preserved;
    int     fields_added;
    int     fields_renamed;
    int64_t v1_value_i64;
    int64_t v2_value_i64;
    int64_t migrated_field_i64;
    char    migrated_str[128];
    char    lens_summary[256];
    char    error_msg[256];
} AksHotUpgradeReport;

/* Runs v1_src on a live VM, synthesizes and safety-checks a bidirectional schema lens
 * for v2_src, hot-swaps live bytecode + heap structs without VM restart, and invokes
 * post_call_expr/fn_name under health verification (rolling back cleanly on invariant failure). */
int AksHotUpgradeSimulate(const char *v1_src, const char *v2_src,
                          const char *v1_struct_global,
                          const char *probe_fn_name, int force_probe_fail,
                          AksHotUpgradeReport *report_out);

#ifdef __cplusplus
}
#endif

#endif
