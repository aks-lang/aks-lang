// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "shapes.h"
#include "compiler_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    char *name;
    int64_t len;
    int has_len;
    int depth;
} ShapeVar;

typedef struct {
    ShapeVar *vars;
    int count;
    int cap;
    int scope_depth;
    int try_depth;
} ShapeEnv;

static void ShapeEnvInit(ShapeEnv *env) {
    env->vars = NULL;
    env->count = 0;
    env->cap = 0;
    env->scope_depth = 0;
    env->try_depth = 0;
}

static void ShapeEnvFree(ShapeEnv *env) {
    if (!env) return;
    for (int i = 0; i < env->count; i++) free(env->vars[i].name);
    free(env->vars);
    env->vars = NULL;
    env->count = 0;
    env->cap = 0;
}

static int ShapeEnvClone(ShapeEnv *dst, const ShapeEnv *src) {
    ShapeEnvInit(dst);
    dst->scope_depth = src->scope_depth;
    dst->try_depth = src->try_depth;
    if (src->count <= 0) return 1;
    dst->vars = (ShapeVar *)calloc((size_t)src->count, sizeof(ShapeVar));
    if (!dst->vars) return 0;
    dst->cap = src->count;
    for (int i = 0; i < src->count; i++) {
        dst->vars[i].name = src->vars[i].name ? strdup(src->vars[i].name) : strdup("");
        if (!dst->vars[i].name) {
            dst->count = i;
            ShapeEnvFree(dst);
            return 0;
        }
        dst->vars[i].len = src->vars[i].len;
        dst->vars[i].has_len = src->vars[i].has_len;
        dst->vars[i].depth = src->vars[i].depth;
    }
    dst->count = src->count;
    return 1;
}

static void ShapePushScope(ShapeEnv *env) { env->scope_depth++; }

static void ShapePopScope(ShapeEnv *env) {
    while (env->count > 0 && env->vars[env->count - 1].depth >= env->scope_depth) {
        free(env->vars[env->count - 1].name);
        env->count--;
    }
    if (env->scope_depth > 0) env->scope_depth--;
}

static void ShapeAppend(ShapeEnv *env, const char *name, int64_t len, int has_len) {
    if (env->count >= env->cap) {
        int ncap = env->cap ? env->cap * 2 : 32;
        ShapeVar *nv = (ShapeVar *)realloc(env->vars, (size_t)ncap * sizeof(ShapeVar));
        if (!nv) return;
        env->vars = nv;
        env->cap = ncap;
    }
    char *copy = strdup(name);
    if (!copy) return;
    env->vars[env->count].name = copy;
    env->vars[env->count].len = len;
    env->vars[env->count].has_len = has_len;
    env->vars[env->count].depth = env->scope_depth;
    env->count++;
}

static void ShapeDeclare(ShapeEnv *env, const char *name, int64_t len, int has_len) {
    if (!name || !name[0]) return;
    for (int i = env->count - 1; i >= 0 && env->vars[i].depth == env->scope_depth; i--) {
        if (env->vars[i].name && strcmp(env->vars[i].name, name) == 0) {
            env->vars[i].len = len;
            env->vars[i].has_len = has_len;
            return;
        }
    }
    ShapeAppend(env, name, len, has_len);
}

static void ShapeSet(ShapeEnv *env, const char *name, int64_t len, int has_len) {
    if (!name || !name[0]) return;
    for (int i = env->count - 1; i >= 0; i--) {
        if (env->vars[i].name && strcmp(env->vars[i].name, name) == 0) {
            env->vars[i].len = len;
            env->vars[i].has_len = has_len;
            return;
        }
    }
    ShapeAppend(env, name, len, has_len);
}

static int ShapeGet(const ShapeEnv *env, const char *name, int64_t *out_len) {
    if (!name) return 0;
    for (int i = env->count - 1; i >= 0; i--) {
        if (strcmp(env->vars[i].name, name) == 0 && env->vars[i].has_len) {
            *out_len = env->vars[i].len;
            return 1;
        }
    }
    return 0;
}

static int ParseArrayTypeLen(const char *tname, int64_t *out_len) {
    if (!tname) return 0;
    if (strncmp(tname, "Array", 5) == 0) {
        const char *lt = tname + 5;
        while (*lt == ' ' || *lt == '\t') lt++;
        if (*lt == '<') {
            const char *comma = strchr(lt, ',');
            const char *gt = strrchr(lt, '>');
            if (comma && gt && comma < gt) {
                const char *p = comma + 1;
                while (*p == ' ' || *p == '\t') p++;
                if (*p >= '0' && *p <= '9') {
                    *out_len = (int64_t)strtoll(p, NULL, 10);
                    return 1;
                }
            }
        }
        return 0;
    }
    if (tname[0] != '[') return 0;
    /* Supports [N]T or [T; N] */
    const char *semi = strchr(tname, ';');
    const char *rb = strchr(tname, ']');
    if (semi && rb && semi < rb) {
        const char *p = semi + 1;
        while (*p == ' ' || *p == '\t') p++;
        if (*p >= '0' && *p <= '9') {
            *out_len = (int64_t)strtoll(p, NULL, 10);
            return 1;
        }
    } else if (rb && rb > tname + 1) {
        const char *p = tname + 1;
        while (*p == ' ' || *p == '\t') p++;
        if (*p >= '0' && *p <= '9') {
            *out_len = (int64_t)strtoll(p, NULL, 10);
            return 1;
        }
    }
    return 0;
}

static int EvalShapeExpr(const ShapeEnv *env, Node *n, int64_t *out) {
    if (!n) return 0;
    if (n->type == NINT) { *out = n->ival; return 1; }
    if (n->type == NIDENT && n->sval) return ShapeGet(env, n->sval, out);
    if (n->type == NUNOP && n->unop.op && strcmp(n->unop.op, "-") == 0) {
        int64_t v = 0;
        if (EvalShapeExpr(env, n->unop.operand, &v) && v != INT64_MIN) { *out = -v; return 1; }
        return 0;
    }
    if (n->type == NBINOP && n->binop.op) {
        int64_t l = 0, r = 0;
        if (!EvalShapeExpr(env, n->binop.left, &l) || !EvalShapeExpr(env, n->binop.right, &r))
            return 0;
        if (strcmp(n->binop.op, "+") == 0) { *out = (int64_t)((uint64_t)l + (uint64_t)r); return 1; }
        if (strcmp(n->binop.op, "-") == 0) { *out = (int64_t)((uint64_t)l - (uint64_t)r); return 1; }
        if (strcmp(n->binop.op, "*") == 0) { *out = (int64_t)((uint64_t)l * (uint64_t)r); return 1; }
        if (strcmp(n->binop.op, "/") == 0 && r != 0 && !(l == INT64_MIN && r == -1)) { *out = l / r; return 1; }
        if (strcmp(n->binop.op, "%") == 0 && r != 0 && !(l == INT64_MIN && r == -1)) { *out = l % r; return 1; }
        if (strcmp(n->binop.op, "<") == 0) { *out = (l < r); return 1; }
        if (strcmp(n->binop.op, "<=") == 0) { *out = (l <= r); return 1; }
        if (strcmp(n->binop.op, ">") == 0) { *out = (l > r); return 1; }
        if (strcmp(n->binop.op, ">=") == 0) { *out = (l >= r); return 1; }
        if (strcmp(n->binop.op, "==") == 0) { *out = (l == r); return 1; }
        if (strcmp(n->binop.op, "!=") == 0) { *out = (l != r); return 1; }
        if (strcmp(n->binop.op, "&&") == 0) { *out = (l && r); return 1; }
        if (strcmp(n->binop.op, "||") == 0) { *out = (l || r); return 1; }
    }
    return 0;
}

static void ShapeMergeBranches(ShapeEnv *base, const ShapeEnv *a, const ShapeEnv *b, int has_b) {
    for (int i = 0; i < base->count; i++) {
        int a_has = (i < a->count) ? a->vars[i].has_len : 0;
        int64_t a_len = (i < a->count) ? a->vars[i].len : 0;
        int b_has = has_b ? ((i < b->count) ? b->vars[i].has_len : 0) : base->vars[i].has_len;
        int64_t b_len = has_b ? ((i < b->count) ? b->vars[i].len : 0) : base->vars[i].len;
        if (a_has && b_has && a_len == b_len) {
            base->vars[i].has_len = 1;
            base->vars[i].len = a_len;
        } else {
            base->vars[i].has_len = 0;
        }
    }
}

static void ShapeInvalidateLoopVars(ShapeEnv *env, Node *n) {
    if (!n) return;
    switch (n->type) {
    case NASSIGN:
        if (n->assign.target && n->assign.target->type == NIDENT && n->assign.target->sval) {
            ShapeSet(env, n->assign.target->sval, 0, 0);
        }
        ShapeInvalidateLoopVars(env, n->assign.value);
        break;
    case NINC:
    case NDEC:
        if (n->incdec.expr && n->incdec.expr->type == NIDENT && n->incdec.expr->sval) {
            ShapeSet(env, n->incdec.expr->sval, 0, 0);
        }
        break;
    case NCALL:
        if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
            const char *cname = n->call.callee->sval;
            if ((strcmp(cname, "Append") == 0 || strcmp(cname, "append") == 0 ||
                 strcmp(cname, "push") == 0 || strcmp(cname, "pop") == 0 ||
                 strcmp(cname, "arr_push") == 0 || strcmp(cname, "ArrPush") == 0) &&
                n->call.argc >= 1 && n->call.args[0] && n->call.args[0]->type == NIDENT) {
                ShapeSet(env, n->call.args[0]->sval, 0, 0);
            }
        }
        for (int i = 0; i < n->call.argc; i++) ShapeInvalidateLoopVars(env, n->call.args[i]);
        break;
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) ShapeInvalidateLoopVars(env, n->block.stmts[i]);
        break;
    case NIF:
        ShapeInvalidateLoopVars(env, n->ifn.cond);
        ShapeInvalidateLoopVars(env, n->ifn.then);
        ShapeInvalidateLoopVars(env, n->ifn.els);
        break;
    case NWHILE:
        ShapeInvalidateLoopVars(env, n->whilen.cond);
        ShapeInvalidateLoopVars(env, n->whilen.body);
        break;
    case NFOR:
        ShapeInvalidateLoopVars(env, n->forn.init);
        ShapeInvalidateLoopVars(env, n->forn.cond);
        ShapeInvalidateLoopVars(env, n->forn.post);
        ShapeInvalidateLoopVars(env, n->forn.body);
        break;
    case NFORIN:
        ShapeInvalidateLoopVars(env, n->forin.iter);
        ShapeInvalidateLoopVars(env, n->forin.body);
        break;
    case NRETURN:
    case NEXPRSTMT:
    case NPRINT:
    case NDEFER:
    case NERRDEFER:
    case NUNSAFE:
        ShapeInvalidateLoopVars(env, n->single.expr);
        break;
    case NVARDECL:
    case NCONSTDECL:
        ShapeInvalidateLoopVars(env, n->decl.init);
        break;
    case NTRYCATCH:
        ShapeInvalidateLoopVars(env, n->trycatch.tryblock);
        ShapeInvalidateLoopVars(env, n->trycatch.catchblock);
        ShapeInvalidateLoopVars(env, n->trycatch.finallyblock);
        break;
    case NTERNARY:
        ShapeInvalidateLoopVars(env, n->ternary.cond);
        ShapeInvalidateLoopVars(env, n->ternary.tval);
        ShapeInvalidateLoopVars(env, n->ternary.fval);
        break;
    case NMATCH:
        ShapeInvalidateLoopVars(env, n->match.expr);
        for (int i = 0; i < n->match.count; i++) {
            if (n->match.guards) ShapeInvalidateLoopVars(env, n->match.guards[i]);
            if (n->match.bodies) ShapeInvalidateLoopVars(env, n->match.bodies[i]);
        }
        break;
    default:
        break;
    }
}

static void CheckNodeShapes(Compiler *c, ShapeEnv *env, Node *n) {
    if (!n) return;
    switch (n->type) {
    case NPROGRAM:
        for (int i = 0; i < n->block.count; i++) {
            CheckNodeShapes(c, env, n->block.stmts[i]);
        }
        break;
    case NBLOCK:
        ShapePushScope(env);
        for (int i = 0; i < n->block.count; i++) {
            CheckNodeShapes(c, env, n->block.stmts[i]);
        }
        ShapePopScope(env);
        break;
    case NVARDECL:
    case NCONSTDECL: {
        CheckNodeShapes(c, env, n->decl.init);
        int64_t len = 0;
        if (n->decl.tname && ParseArrayTypeLen(n->decl.tname, &len)) {
            if (n->decl.init && n->decl.init->type == NARRLIT && n->decl.init->arrlit.count != len) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "ShapeError: array literal length %d does not match declared shape [%lld]",
                         n->decl.init->arrlit.count, (long long)len);
                CompError(c, n->line, msg);
            }
            ShapeDeclare(env, n->decl.name, len, 1);
        } else if (n->decl.init && n->decl.init->type == NARRLIT && n->decl.init->arrlit.count > 0) {
            ShapeDeclare(env, n->decl.name, (int64_t)n->decl.init->arrlit.count, 1);
        } else if (n->decl.init && n->decl.init->type == NARRLIT) {
            ShapeDeclare(env, n->decl.name, 0, 0);
        } else if (n->decl.init && n->decl.init->type == NINT) {
            ShapeDeclare(env, n->decl.name, n->decl.init->ival, 1);
        } else {
            ShapeDeclare(env, n->decl.name, 0, 0);
        }
        break;
    }
    case NINDEX: {
        CheckNodeShapes(c, env, n->index.arr);
        CheckNodeShapes(c, env, n->index.idx);
        int64_t arr_len = 0, idx_val = 0;
        int has_arr_len = 0;
        if (n->index.arr && n->index.arr->type == NIDENT) {
            has_arr_len = ShapeGet(env, n->index.arr->sval, &arr_len);
        } else if (n->index.arr && n->index.arr->type == NARRLIT) {
            arr_len = n->index.arr->arrlit.count;
            has_arr_len = 1;
        }
        if (has_arr_len && EvalShapeExpr(env, n->index.idx, &idx_val)) {
            int64_t norm_idx = (idx_val < 0) ? (arr_len + idx_val) : idx_val;
            if (norm_idx < 0 || norm_idx >= arr_len) {
                if (env->try_depth == 0) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "ShapeError: array index %lld out of bounds for shape length %lld",
                             (long long)idx_val, (long long)arr_len);
                    CompError(c, n->line, msg);
                }
            } else if (idx_val >= 0) {
                /* Proven non-negative and in-bounds at compile time: elide runtime bounds check */
                n->is_static_safe = 1;
            }
        }
        break;
    }
    case NCALL: {
        for (int i = 0; i < n->call.argc; i++) {
            CheckNodeShapes(c, env, n->call.args[i]);
        }
        if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
            const char *cname = n->call.callee->sval;
            if ((strcmp(cname, "Append") == 0 || strcmp(cname, "append") == 0 ||
                 strcmp(cname, "push") == 0 || strcmp(cname, "pop") == 0 ||
                 strcmp(cname, "arr_push") == 0 || strcmp(cname, "ArrPush") == 0) &&
                n->call.argc >= 1 && n->call.args[0] && n->call.args[0]->type == NIDENT) {
                ShapeSet(env, n->call.args[0]->sval, 0, 0);
            }
            int fid = CompResolveGlobal(c, cname, 0);
            if (fid >= 0 && fid < c->fncount && c->fns[fid] && c->fns[fid]->ast) {
                Node *fdecl = c->fns[fid]->ast;
                if (fdecl->type == NFNDECL && fdecl->fn.is_verified && fdecl->fn.req_count > 0) {
                    ShapeEnv call_env;
                    ShapeEnvInit(&call_env);
                    for (int p = 0; p < fdecl->fn.pc && p < n->call.argc; p++) {
                        int64_t val = 0;
                        if (EvalShapeExpr(env, n->call.args[p], &val)) {
                            ShapeSet(&call_env, fdecl->fn.pnames[p], val, 1);
                        } else if (n->call.args[p] && n->call.args[p]->type == NIDENT) {
                            int64_t alen = 0;
                            if (ShapeGet(env, n->call.args[p]->sval, &alen)) {
                                ShapeSet(&call_env, fdecl->fn.pnames[p], alen, 1);
                            }
                        }
                        if (fdecl->fn.ptypes[p]) {
                            int64_t plen = 0;
                            if (ParseArrayTypeLen(fdecl->fn.ptypes[p], &plen) &&
                                n->call.args[p] && n->call.args[p]->type == NIDENT) {
                                int64_t actual_len = 0;
                                if (ShapeGet(env, n->call.args[p]->sval, &actual_len) && actual_len != plen) {
                                    char msg[256];
                                    snprintf(msg, sizeof(msg),
                                             "ShapeError: argument '%s' has length %lld, expected [%lld]",
                                             fdecl->fn.pnames[p], (long long)actual_len, (long long)plen);
                                    CompError(c, n->line, msg);
                                }
                            }
                        }
                    }
                    for (int r = 0; r < fdecl->fn.req_count; r++) {
                        int64_t cond_val = 0;
                        if (EvalShapeExpr(&call_env, fdecl->fn.requires[r], &cond_val) && cond_val == 0) {
                            char msg[256];
                            snprintf(msg, sizeof(msg),
                                     "ShapeError: shape constraint violated at call to '%s'",
                                     n->call.callee->sval);
                            CompError(c, n->line, msg);
                        }
                    }
                    ShapeEnvFree(&call_env);
                }
            }
        }
        break;
    }
    case NFNDECL: {
        ShapeEnv fn_env;
        ShapeEnvInit(&fn_env);
        for (int p = 0; p < n->fn.pc; p++) {
            int64_t len = 0;
            if (n->fn.ptypes[p] && ParseArrayTypeLen(n->fn.ptypes[p], &len)) {
                ShapeDeclare(&fn_env, n->fn.pnames[p], len, 1);
            }
        }
        CheckNodeShapes(c, &fn_env, n->fn.body);
        ShapeEnvFree(&fn_env);
        break;
    }
    case NIF: {
        CheckNodeShapes(c, env, n->ifn.cond);
        ShapeEnv then_env, else_env;
        ShapeEnvInit(&then_env);
        ShapeEnvInit(&else_env);
        if (ShapeEnvClone(&then_env, env) && ShapeEnvClone(&else_env, env)) {
            CheckNodeShapes(c, &then_env, n->ifn.then);
            if (n->ifn.els) CheckNodeShapes(c, &else_env, n->ifn.els);
            ShapeMergeBranches(env, &then_env, &else_env, n->ifn.els != NULL);
            ShapeEnvFree(&then_env);
            ShapeEnvFree(&else_env);
        } else {
            ShapeEnvFree(&then_env);
            ShapeEnvFree(&else_env);
            CheckNodeShapes(c, env, n->ifn.then);
            CheckNodeShapes(c, env, n->ifn.els);
        }
        break;
    }
    case NWHILE:
        ShapeInvalidateLoopVars(env, n->whilen.cond);
        ShapeInvalidateLoopVars(env, n->whilen.body);
        CheckNodeShapes(c, env, n->whilen.cond);
        CheckNodeShapes(c, env, n->whilen.body);
        break;
    case NFOR:
        ShapePushScope(env);
        CheckNodeShapes(c, env, n->forn.init);
        ShapeInvalidateLoopVars(env, n->forn.cond);
        ShapeInvalidateLoopVars(env, n->forn.post);
        ShapeInvalidateLoopVars(env, n->forn.body);
        CheckNodeShapes(c, env, n->forn.cond);
        CheckNodeShapes(c, env, n->forn.post);
        CheckNodeShapes(c, env, n->forn.body);
        ShapePopScope(env);
        break;
    case NFORIN:
        CheckNodeShapes(c, env, n->forin.iter);
        ShapePushScope(env);
        ShapeDeclare(env, n->forin.var, 0, 0);
        ShapeInvalidateLoopVars(env, n->forin.body);
        CheckNodeShapes(c, env, n->forin.body);
        ShapePopScope(env);
        break;
    case NRETURN:
    case NEXPRSTMT:
    case NPRINT:
        CheckNodeShapes(c, env, n->single.expr);
        break;
    case NASSIGN:
        CheckNodeShapes(c, env, n->assign.target);
        CheckNodeShapes(c, env, n->assign.value);
        if (n->assign.target && n->assign.target->type == NIDENT && n->assign.target->sval) {
            if (n->assign.value && n->assign.value->type == NARRLIT && n->assign.value->arrlit.count > 0) {
                ShapeSet(env, n->assign.target->sval, (int64_t)n->assign.value->arrlit.count, 1);
            } else if (n->assign.value && n->assign.value->type == NINT) {
                ShapeSet(env, n->assign.target->sval, n->assign.value->ival, 1);
            } else {
                ShapeSet(env, n->assign.target->sval, 0, 0);
            }
        }
        break;
    case NHANDLE:
        CheckNodeShapes(c, env, n->handlen.body);
        for (int i = 0; i < n->handlen.count; i++) {
            CheckNodeShapes(c, env, n->handlen.handlers[i]);
        }
        break;
    case NPERFORM:
        for (int i = 0; i < n->performn.argcount; i++) {
            CheckNodeShapes(c, env, n->performn.args[i]);
        }
        break;
    case NRESUME:
        CheckNodeShapes(c, env, n->resumen.expr);
        break;
    case NATOMIC:
        CheckNodeShapes(c, env, n->atomicn.body);
        break;
    case NBINOP:
        CheckNodeShapes(c, env, n->binop.left);
        CheckNodeShapes(c, env, n->binop.right);
        break;
    case NUNOP:
        CheckNodeShapes(c, env, n->unop.operand);
        break;
    case NTERNARY:
        CheckNodeShapes(c, env, n->ternary.cond);
        CheckNodeShapes(c, env, n->ternary.tval);
        CheckNodeShapes(c, env, n->ternary.fval);
        break;
    case NTRYCATCH:
        env->try_depth++;
        CheckNodeShapes(c, env, n->trycatch.tryblock);
        env->try_depth--;
        ShapeInvalidateLoopVars(env, n->trycatch.tryblock);
        CheckNodeShapes(c, env, n->trycatch.catchblock);
        CheckNodeShapes(c, env, n->trycatch.finallyblock);
        break;
    case NMATCH:
        CheckNodeShapes(c, env, n->match.expr);
        for (int i = 0; i < n->match.count; i++) {
            if (n->match.guards) CheckNodeShapes(c, env, n->match.guards[i]);
            if (n->match.bodies) CheckNodeShapes(c, env, n->match.bodies[i]);
        }
        break;
    case NARRLIT:
        for (int i = 0; i < n->arrlit.count; i++) CheckNodeShapes(c, env, n->arrlit.elems[i]);
        break;
    case NMAPLIT:
        for (int i = 0; i < n->maplit.count; i++) CheckNodeShapes(c, env, n->maplit.vals[i]);
        break;
    case NTUPLE:
        for (int i = 0; i < n->tuple.count; i++) CheckNodeShapes(c, env, n->tuple.elems[i]);
        break;
    case NSTRUCTINIT:
        CheckNodeShapes(c, env, n->structinit.spread);
        for (int i = 0; i < n->structinit.fc; i++) CheckNodeShapes(c, env, n->structinit.fvals[i]);
        break;
    case NDEFER:
    case NERRDEFER:
    case NUNSAFE:
        CheckNodeShapes(c, env, n->single.expr);
        break;
    case NREGION:
        CheckNodeShapes(c, env, n->region.body);
        break;
    case NNURSERY:
        CheckNodeShapes(c, env, n->nursery.body);
        break;
    case NCOALESCE:
        CheckNodeShapes(c, env, n->coalesce.left);
        CheckNodeShapes(c, env, n->coalesce.right);
        break;
    case NOPTCHAIN:
        CheckNodeShapes(c, env, n->optchain.obj);
        CheckNodeShapes(c, env, n->optchain.idx);
        break;
    case NRANGE:
        CheckNodeShapes(c, env, n->range.start);
        CheckNodeShapes(c, env, n->range.end);
        break;
    case NCHAINEDCMP:
        for (int i = 0; i < n->chainedcmp.count; i++) CheckNodeShapes(c, env, n->chainedcmp.exprs[i]);
        break;
    case NCAST:
        CheckNodeShapes(c, env, n->cast.expr);
        break;
    case NREF:
    case NMUTREF:
        CheckNodeShapes(c, env, n->refnode.expr);
        break;
    case NINC:
    case NDEC:
        CheckNodeShapes(c, env, n->incdec.expr);
        break;
    case NAWAIT:
        CheckNodeShapes(c, env, n->awaitn.expr);
        break;
    case NSPAWN:
        CheckNodeShapes(c, env, n->spawnn.expr);
        break;
    case NTHROW:
        CheckNodeShapes(c, env, n->throwstmt.expr);
        break;
    case NTRYPROPAGATE:
        CheckNodeShapes(c, env, n->single.expr);
        break;
    default:
        break;
    }
}

void ShapesCheckProgram(Compiler *c, Node *program) {
    if (!c || !program) return;
    ShapeEnv root;
    ShapeEnvInit(&root);
    CheckNodeShapes(c, &root, program);
    ShapeEnvFree(&root);
}
