// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SPIRVCODEGEN_H
#define SPIRVCODEGEN_H

#include "compiler.h"
#include "ast.h"

int SpirvCodeGenEmit(Compiler *c, Node *program, const char *outpath);

#endif
