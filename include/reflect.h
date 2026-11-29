// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef REFLECT_H
#define REFLECT_H

#include "value.h"
#include "vm.h"

AKSValue ReflectToJson(AKSValue val);
AKSValue ReflectToBytes(AKSValue val);
AKSValue ReflectHash(AKSValue val);
AKSValue ReflectDebugStr(AKSValue val);

#endif
