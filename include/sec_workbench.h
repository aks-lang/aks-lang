// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SEC_WORKBENCH_H
#define SEC_WORKBENCH_H

#include "value.h"
#include "vm.h"
#include <stdint.h>

#define AKS_FUZZ_COV_SIZE 65536u

extern uint8_t g_aks_fuzz_cov_global[AKS_FUZZ_COV_SIZE];
extern uint8_t g_aks_fuzz_cov_run[AKS_FUZZ_COV_SIZE];
extern volatile int g_aks_fuzz_cov_active;

static inline void AksFuzzCovHit(uint32_t fn_id, uint32_t off) {
  if (g_aks_fuzz_cov_active) {
    uint32_t h = ((fn_id * 2654435761u) ^ off) & (AKS_FUZZ_COV_SIZE - 1u);
    g_aks_fuzz_cov_run[h] = 1;
  }
}

void AksFuzzCovResetAll(void);
void AksFuzzCovResetRun(void);
int AksFuzzCovMergeNew(uint32_t *out_total_edges);

AKSValue AksSecParseX509Buffer(const uint8_t *buf, size_t len);

int ExecuteStdlibSecWorkbench(VM *vm, VMTask *task, const char *name, int argc,
                              AKSValue **stacktopptr);

#endif
