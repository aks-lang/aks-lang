// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MLIRCODEGEN_H
#define MLIRCODEGEN_H

#include "compiler.h"
#include "ast.h"

int EmitMlirModule(Compiler *c, Node *ast, const char *outpath, const char *preferred_dialect);

#endif
