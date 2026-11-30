// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "shapes.h"
#include "compiler_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    char name[128];
    int64_t len;
    int has_len;
} ShapeVar;

typedef struct {
    ShapeVar vars[512];
    int count;
} ShapeEnv;

static void ShapeSet(ShapeEnv *env, const char *name, int64_t len, int has_len) {
    if (!name || !name[0]) return;
    for (int i = 0; i < env->count; i++) {
        if (strcmp(env->vars[i].name, name) == 0) {
            env->vars[i].len = len;
            env->vars[i].has_len = has_len;
            return;
        }
    }
    if (env->count < 512) {
        CompSafeCopy(env->vars[env->count].name, sizeof(env->vars[env->count].name), name);
        env->vars[env->count].len = len;
        env->vars[env->count].has_len = has_len;
        env->count++;
    }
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
        if (EvalShapeExpr(env, n->unop.operand, &v)) { *out = -v; return 1; }
        return 0;
    }
    if (n->type == NBINOP && n->binop.op) {
        int64_t l = 0, r = 0;
        if (!EvalShapeExpr(env, n->binop.left, &l) || !EvalShapeExpr(env, n->binop.right, &r))
            return 0;
        if (strcmp(n->binop.op, "+") == 0) { *out = l + r; return 1; }
        if (strcmp(n->binop.op, "-") == 0) { *out = l - r; return 1; }
        if (strcmp(n->binop.op, "*") == 0) { *out = l * r; return 1; }
        if (strcmp(n->binop.op, "/") == 0 && r != 0) { *out = l / r; return 1; }
        if (strcmp(n->binop.op, "%") == 0 && r != 0) { *out = l % r; return 1; }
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

static void CheckNodeShapes(Compiler *c, ShapeEnv *env, Node *n) {
    if (!n) return;
    switch (n->type) {
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            CheckNodeShapes(c, env, n->block.stmts[i]);
        }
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
            ShapeSet(env, n->decl.name, len, 1);
        } else if (n->decl.init && n->decl.init->type == NARRLIT && n->decl.init->arrlit.count > 0) {
            ShapeSet(env, n->decl.name, (int64_t)n->decl.init->arrlit.count, 1);
        } else if (n->decl.init && n->decl.init->type == NARRLIT) {
            ShapeSet(env, n->decl.name, 0, 0);
        } else if (n->decl.init && n->decl.init->type == NINT) {
            ShapeSet(env, n->decl.name, n->decl.init->ival, 1);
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
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "ShapeError: array index %lld out of bounds for shape length %lld",
                         (long long)idx_val, (long long)arr_len);
                CompError(c, n->line, msg);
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
                    call_env.count = 0;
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
                }
            }
        }
        break;
    }
    case NFNDECL: {
        ShapeEnv fn_env;
        fn_env.count = 0;
        for (int p = 0; p < n->fn.pc; p++) {
            int64_t len = 0;
            if (n->fn.ptypes[p] && ParseArrayTypeLen(n->fn.ptypes[p], &len)) {
                ShapeSet(&fn_env, n->fn.pnames[p], len, 1);
            }
        }
        CheckNodeShapes(c, &fn_env, n->fn.body);
        break;
    }
    case NIF:
        CheckNodeShapes(c, env, n->ifn.cond);
        CheckNodeShapes(c, env, n->ifn.then);
        CheckNodeShapes(c, env, n->ifn.els);
        break;
    case NWHILE:
        CheckNodeShapes(c, env, n->whilen.cond);
        CheckNodeShapes(c, env, n->whilen.body);
        break;
    case NFOR:
        CheckNodeShapes(c, env, n->forn.init);
        CheckNodeShapes(c, env, n->forn.cond);
        CheckNodeShapes(c, env, n->forn.post);
        CheckNodeShapes(c, env, n->forn.body);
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
    default:
        break;
    }
}

void ShapesCheckProgram(Compiler *c, Node *program) {
    if (!c || !program) return;
    ShapeEnv root;
    root.count = 0;
    CheckNodeShapes(c, &root, program);
}
