// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_EGRAPH_H
#define MIR_EGRAPH_H

#include "aksmir.h"

typedef struct {
    int blocks_optimized;
    int eclasses_created;
    int merges_performed;
    int nodes_eliminated;
} MIREGraphStats;

int MIREGraphOptimize(MIRModule *m, MIREGraphStats *stats_out);

#endif
