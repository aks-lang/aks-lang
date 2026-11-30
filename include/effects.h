// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef EFFECTS_H
#define EFFECTS_H

#include <stddef.h>
#include "compiler.h"
#include "ast.h"

#define EFF_NONE     0u
#define EFF_IO       (1u << 0)
#define EFF_MAY_FAIL (1u << 1)
#define EFF_ALLOC    (1u << 2)
#define EFF_FS       (1u << 3)
#define EFF_NET      (1u << 4)
#define EFF_UNSAFE   (1u << 5)

uint32_t EffectsParseMask(const char *spec);
void     EffectsFormatMask(uint32_t mask, char *buf, size_t buflen);
void     EffectsCheckProgram(Compiler *c, Node *program);

#endif
