// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_VERIFY_OPT_H
#define MIR_VERIFY_OPT_H

#include "aksmir.h"

typedef struct {
    int assumptions_consumed;
    int branches_folded;
    int checks_elided;
    int constants_proven;
    int dead_blocks_pruned;
} MIRProofStats;

int MIRPropagateProofsAndElide(MIRModule *m, MIRProofStats *stats_out);

#endif
