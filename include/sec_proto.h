// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SEC_PROTO_H
#define SEC_PROTO_H

#include "value.h"
#include "vm.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint8_t *data;
  size_t len;
} AksFuzzSeed;

void AksFuzzSeedAdd(AksFuzzSeed **arr, int *count, int *cap,
                    const uint8_t *data, size_t len);
void AksFuzzExtractConstants(VM *vm, int start_fn, AksFuzzSeed **dict,
                             int *dcount, int *dcap);
size_t AksFuzzMutateWithMode(const char *mode, const AksFuzzSeed *corpus,
                             int ccount, const AksFuzzSeed *dict, int dcount,
                             uint8_t *out, size_t max_len);

int ExecuteStdlibSecProto(VM *vm, VMTask *task, const char *name, int argc,
                          AKSValue **stacktopptr);

#endif
