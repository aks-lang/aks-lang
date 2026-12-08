// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef WCET_VERIFY_H
#define WCET_VERIFY_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int verified_realtime;
    int zero_alloc;
    int acyclic_calls;
    int bounded_loops;
    int alloc_violations;
    int has_recursion;
    int unbounded_loops;
    int telescoped_loops;
    int64_t worst_case_ops;
    int64_t budget_ops;
    char fn_name[64];
    char first_violation[192];
} AksWcetReport;

struct Node;

/* Static @realtime WCET & Zero-Allocation Verifier:
 * Parses + lowers to MIR, runs loop telescoping, verifies zero heap allocations,
 * acyclic call graph (no recursion), bounded loops, and strict worst-case op budget. */
int AksWcetVerifyFunction(const char *src, const char *fn_name,
                          int64_t max_ops_budget, AksWcetReport *report_out);
int AksWcetVerifyAstNode(const struct Node *fn_decl, int64_t max_ops_budget,
                         AksWcetReport *report_out);

#endif
