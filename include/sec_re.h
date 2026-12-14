// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SEC_RE_H
#define SEC_RE_H

#include "value.h"
#include "vm.h"
#include <stddef.h>
#include <stdint.h>

int ExecuteStdlibSecRe(VM *vm, VMTask *task, const char *name, int argc,
                       AKSValue **stacktopptr);

#endif
