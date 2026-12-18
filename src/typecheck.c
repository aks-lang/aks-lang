// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "typer.h"
#include <stdint.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

typedef struct {
    char name[128];
    SType *stype;
    char typename[128];
    int isconst;
    int ismoved;
} TypeBinding;

typedef struct SymbolEnv {
    TypeBinding *bindings;
    int count;
    int cap;
    struct SymbolEnv *parent;
} SymbolEnv;

typedef struct {
    SType **subs;
    int cap;
    int nextvar;
} TypeContext;

static SType *GetEnvSType(SymbolEnv *env, const char *name) {
    if (!name) return NULL;
    for (SymbolEnv *e = env; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                return e->bindings[i].stype;
            }
        }
    }
    return NULL;
}

static const char *GetEnvType(SymbolEnv *env, const char *name) {
    if (!name) return NULL;
    for (SymbolEnv *e = env; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                return e->bindings[i].typename;
            }
        }
    }
    return NULL;
}

static int SetEnvLocalSType(Compiler *c, SymbolEnv *env, const char *name, SType *stype, const char *raw_type) {
    if (!name || !env) return -1;
    char buf[128];
    if (!stype) stype = raw_type ? StypeResolve(c, raw_type) : StypeInternGet(c, STYPE_UNKNOWN, "any");
    const char *tstr = (raw_type && raw_type[0]) ? raw_type : StypeName(stype, buf, sizeof(buf));
    if (stype && stype->kind == STYPE_STR && (!raw_type || !raw_type[0])) tstr = "string";
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            env->bindings[i].stype = stype;
            CompSafeCopy(env->bindings[i].typename, sizeof(env->bindings[i].typename), tstr);
            return i;
        }
    }
    if (env->count >= env->cap) {
        int ncap = env->cap == 0 ? 8 : env->cap * 2;
        TypeBinding *nb = (TypeBinding *)realloc(env->bindings, (size_t)ncap * sizeof(TypeBinding));
        if (!nb) return -1;
        env->bindings = nb;
        env->cap = ncap;
    }
    int idx = env->count;
    CompSafeCopy(env->bindings[idx].name, sizeof(env->bindings[idx].name), name);
    env->bindings[idx].stype = stype;
    CompSafeCopy(env->bindings[idx].typename, sizeof(env->bindings[idx].typename), tstr);
    env->bindings[idx].isconst = 0;
    env->bindings[idx].ismoved = 0;
    env->count++;
    return idx;
}

static int SetEnvSType(Compiler *c, SymbolEnv *env, const char *name, SType *stype, const char *raw_type) {
    if (!name || !env) return -1;
    for (SymbolEnv *e = env->parent; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                if (SetEnvLocalSType(c, env, name, stype, raw_type) >= 0) {
                    env->bindings[env->count - 1].isconst = e->bindings[i].isconst;
                    env->bindings[env->count - 1].ismoved = e->bindings[i].ismoved;
                    return env->count - 1;
                }
            }
        }
    }
    return SetEnvLocalSType(c, env, name, stype, raw_type);
}

static void SetEnvType(Compiler *c, SymbolEnv *env, const char *name, const char *type) {
    if (!type) type = "any";
    SetEnvSType(c, env, name, StypeResolve(c, type), type);
}

static void SetEnvLocalType(Compiler *c, SymbolEnv *env, const char *name, const char *type) {
    if (!type) type = "any";
    SetEnvLocalSType(c, env, name, StypeResolve(c, type), type);
}

static int GetEnvConst(SymbolEnv *env, const char *name) {
    if (!name) return 0;
    for (SymbolEnv *e = env; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                return e->bindings[i].isconst;
            }
        }
    }
    return 0;
}

static void SetEnvConst(Compiler *c, SymbolEnv *env, const char *name, int isconst) {
    if (!name || !env) return;
    for (SymbolEnv *e = env; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                e->bindings[i].isconst = isconst;
                return;
            }
        }
    }
    int idx = SetEnvLocalSType(c, env, name, NULL, "any");
    if (idx >= 0) env->bindings[idx].isconst = isconst;
}

static int GetEnvMoved(SymbolEnv *env, const char *name) {
    if (!name) return 0;
    for (SymbolEnv *e = env; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                return e->bindings[i].ismoved;
            }
        }
    }
    return 0;
}

static void SetEnvMoved(Compiler *c, SymbolEnv *env, const char *name, int ismoved) {
    if (!name || !env) return;
    for (SymbolEnv *e = env; e != NULL; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) {
                e->bindings[i].ismoved = ismoved;
                return;
            }
        }
    }
    int idx = SetEnvLocalSType(c, env, name, NULL, "any");
    if (idx >= 0) env->bindings[idx].ismoved = ismoved;
}

static void CopyEnvType(SymbolEnv *dest, SymbolEnv *src) {
    dest->count = src->count;
    dest->cap = src->count > 0 ? src->count : 8;
    dest->bindings = (TypeBinding *)malloc((size_t)dest->cap * sizeof(TypeBinding));
    if (!dest->bindings) {
        dest->count = 0;
        dest->cap = 0;
        dest->parent = src->parent;
        return;
    }
    if (src->count > 0 && src->bindings) {
        memcpy(dest->bindings, src->bindings, (size_t)src->count * sizeof(TypeBinding));
    }
    dest->parent = src->parent;
}

static void FreeEnv(SymbolEnv *env) {
    if (env && env->bindings) {
        free(env->bindings);
        env->bindings = NULL;
        env->count = 0;
        env->cap = 0;
    }
}

static int FindEnvIndex(const SymbolEnv *e, const char *name) {
    if (!e || !name) return -1;
    for (int i = 0; i < e->count; i++) {
        if (e->bindings[i].name[0] && strcmp(e->bindings[i].name, name) == 0) return i;
    }
    return -1;
}

static void MergeEnvTypeInternal(Compiler *c, SymbolEnv *dest, SymbolEnv *e1, SymbolEnv *e2, int existing_only) {
    for (int i = 0; i < e1->count; i++) {
        const char *name = e1->bindings[i].name;
        if (existing_only && FindEnvIndex(dest, name) < 0) continue;
        SType *st1 = e1->bindings[i].stype;
        SType *st2 = GetEnvSType(e2, name);
        if (st2) {
            SType *joined = StypeJoin(c, st1, st2);
            int binding_idx = SetEnvLocalSType(c, dest, name, joined, NULL);
            if (binding_idx >= 0) {
                dest->bindings[binding_idx].isconst = e1->bindings[i].isconst;
                int e2_idx = FindEnvIndex(e2, name);
                dest->bindings[binding_idx].ismoved = e1->bindings[i].ismoved ||
                    (e2_idx >= 0 ? e2->bindings[e2_idx].ismoved : GetEnvMoved(e2, name));
            }
        } else {
            int binding_idx = SetEnvLocalSType(c, dest, name, st1, e1->bindings[i].typename);
            if (binding_idx >= 0) {
                dest->bindings[binding_idx].isconst = e1->bindings[i].isconst;
                dest->bindings[binding_idx].ismoved = e1->bindings[i].ismoved;
            }
        }
    }
    if (existing_only) return;
    for (int i = 0; i < e2->count; i++) {
        const char *name = e2->bindings[i].name;
        if (!GetEnvSType(e1, name)) {
            int binding_idx = SetEnvLocalSType(c, dest, name, e2->bindings[i].stype, e2->bindings[i].typename);
            if (binding_idx >= 0) {
                dest->bindings[binding_idx].isconst = e2->bindings[i].isconst;
                dest->bindings[binding_idx].ismoved = e2->bindings[i].ismoved;
            }
        }
    }
}

static void MergeEnvType(Compiler *c, SymbolEnv *dest, SymbolEnv *e1, SymbolEnv *e2) {
    MergeEnvTypeInternal(c, dest, e1, e2, 0);
}

static SType *NewTypevarSType(Compiler *c, TypeContext *ctx, char *buf, size_t size) {
    char tmp[32];
    int id = ctx->nextvar;
    if (id >= ctx->cap) {
        int ncap = ctx->cap > 0 ? ctx->cap * 2 : 64;
        SType **ns = (SType **)realloc(ctx->subs, (size_t)ncap * sizeof(SType *));
        if (!ns) {
            if (buf && size > 0) CompSafeCopy(buf, size, "any");
            return StypeInternGet(c, STYPE_UNKNOWN, "any");
        }
        memset(ns + ctx->cap, 0, (size_t)(ncap - ctx->cap) * sizeof(SType *));
        ctx->subs = ns;
        ctx->cap = ncap;
    }
    ctx->nextvar++;
    snprintf(tmp, sizeof(tmp), "$T%d", id);
    if (buf && size > 0) CompSafeCopy(buf, size, tmp);
    return StypeInternGet(c, STYPE_GENERIC, tmp);
}

static SType *ResolveSTypeVar(TypeContext *ctx, SType *t) {
    int steps = 0;
    while (t && t->kind == STYPE_GENERIC && t->name[0] == '$' && t->name[1] == 'T' &&
           steps < ctx->nextvar + 4) {
        int id = atoi(t->name + 2);
        if (id >= 0 && id < ctx->nextvar && ctx->subs && ctx->subs[id] && ctx->subs[id] != t) {
            t = ctx->subs[id];
            steps++;
        } else {
            break;
        }
    }
    return t;
}

static int OccursInSType(TypeContext *ctx, int tv_id, SType *t, int depth) {
    if (!t || depth > 64) return 0;
    t = ResolveSTypeVar(ctx, t);
    if (!t) return 0;
    if (t->kind == STYPE_GENERIC && t->name[0] == '$' && t->name[1] == 'T') {
        return atoi(t->name + 2) == tv_id;
    }
    if (t->inner && OccursInSType(ctx, tv_id, t->inner, depth + 1)) return 1;
    if (t->inner2 && OccursInSType(ctx, tv_id, t->inner2, depth + 1)) return 1;
    for (int i = 0; i < t->param_count && t->params; i++) {
        if (OccursInSType(ctx, tv_id, t->params[i], depth + 1)) return 1;
    }
    if (t->ret && OccursInSType(ctx, tv_id, t->ret, depth + 1)) return 1;
    return 0;
}

static int UnifySTypesDepth(Compiler *c, TypeContext *ctx, SType *s1, SType *s2,
                            const char *raw1, const char *raw2, int depth) {
    if (depth > 64) return 0;
    s1 = ResolveSTypeVar(ctx, s1 ? s1 : StypeResolve(c, raw1));
    s2 = ResolveSTypeVar(ctx, s2 ? s2 : StypeResolve(c, raw2));
    if (StypeEquals(s1, s2)) return 1;
    if (s1 && s1->kind == STYPE_GENERIC && s1->name[0] == '$' && s1->name[1] == 'T') {
        int id = atoi(s1->name + 2);
        if (OccursInSType(ctx, id, s2, 0)) return 0;
        if (id >= 0 && id < ctx->nextvar && ctx->subs) ctx->subs[id] = s2;
        return 1;
    }
    if (s2 && s2->kind == STYPE_GENERIC && s2->name[0] == '$' && s2->name[1] == 'T') {
        int id = atoi(s2->name + 2);
        if (OccursInSType(ctx, id, s1, 0)) return 0;
        if (id >= 0 && id < ctx->nextvar && ctx->subs) ctx->subs[id] = s1;
        return 1;
    }
    if (s1 && s2 &&
        ((s1->kind == STYPE_INT && s2->kind == STYPE_FLOAT) ||
         (s1->kind == STYPE_FLOAT && s2->kind == STYPE_INT))) {
        return 1;
    }
    if ((s1 && s1->kind == STYPE_REFINEMENT) || (s2 && s2->kind == STYPE_REFINEMENT)) {
        return StypeIsCompatible(c, s1, s2);
    }
    if (s1 && s2 && s1->kind == s2->kind) {
        if (s1->kind == STYPE_ARRAY) {
            if (s1->array_len > 0 && s2->array_len >= 0 && s1->array_len != s2->array_len) return 0;
            return UnifySTypesDepth(c, ctx, s1->inner, s2->inner, NULL, NULL, depth + 1);
        }
        if (s1->kind == STYPE_OPTION || s1->kind == STYPE_REF ||
            s1->kind == STYPE_MUTREF || s1->kind == STYPE_PTR) {
            return UnifySTypesDepth(c, ctx, s1->inner, s2->inner, NULL, NULL, depth + 1);
        }
        if (s1->kind == STYPE_RESULT) {
            return UnifySTypesDepth(c, ctx, s1->inner, s2->inner, NULL, NULL, depth + 1) &&
                   UnifySTypesDepth(c, ctx, s1->inner2, s2->inner2, NULL, NULL, depth + 1);
        }
        if (s1->kind == STYPE_TUPLE && s1->param_count == s2->param_count) {
            for (int i = 0; i < s1->param_count; i++) {
                if (!UnifySTypesDepth(c, ctx, s1->params[i], s2->params[i], NULL, NULL, depth + 1)) return 0;
            }
            return 1;
        }
        if (s1->kind == STYPE_FN && s1->param_count == s2->param_count) {
            for (int i = 0; i < s1->param_count; i++) {
                if (!UnifySTypesDepth(c, ctx, s2->params[i], s1->params[i], NULL, NULL, depth + 1)) return 0;
            }
            return UnifySTypesDepth(c, ctx, s1->ret, s2->ret, NULL, NULL, depth + 1);
        }
    }
    if (StypeIsCompatible(c, s1, s2) || StypeIsCompatible(c, s2, s1)) return 1;
    if (raw1 && raw2 && (CompTypesCompatible(c, raw1, raw2) || CompTypesCompatible(c, raw2, raw1))) return 1;
    return 0;
}

static int UnifySTypes(Compiler *c, TypeContext *ctx, SType *s1, SType *s2, const char *raw1, const char *raw2) {
    return UnifySTypesDepth(c, ctx, s1, s2, raw1, raw2, 0);
}

static int Unify(Compiler *c, TypeContext *ctx, const char *t1, const char *t2) {
    return UnifySTypes(c, ctx, StypeResolve(c, t1), StypeResolve(c, t2), t1, t2);
}

static void ApplyNarrowing(Compiler *c, Node *cond, SymbolEnv *env, int istrue) {
    if (!cond) return;
    if (cond->type == NBINOP) {
        const char *op = cond->binop.op;
        Node *left = cond->binop.left;
        Node *right = cond->binop.right;
        
        if ((strcmp(op, "!=") == 0 && istrue) || (strcmp(op, "==") == 0 && !istrue)) {
            if (left->type == NIDENT && right->type == NNULL) {
                SType *curr = GetEnvSType(env, left->sval);
                if (curr && !(curr->kind == STYPE_UNKNOWN && strcmp(curr->name, "any") == 0)) {
                    SType *narrowed = StypeNarrowNotNull(c, curr);
                    SetEnvSType(c, env, left->sval, narrowed, NULL);
                }
            }
        }
        if ((strcmp(op, "==") == 0 && istrue) || (strcmp(op, "!=") == 0 && !istrue)) {
            if (left->type == NIDENT && right->type == NNULL) {
                SetEnvSType(c, env, left->sval, StypeResolve(c, "null"), "null");
            }
        }
        if (strcmp(op, "==") == 0 && istrue) {
            if (left->type == NCALL && left->call.callee->type == NIDENT &&
                strcmp(left->call.callee->sval, "type") == 0 && left->call.argc == 1 &&
                left->call.args[0]->type == NIDENT && right->type == NSTR) {
                SetEnvType(c, env, left->call.args[0]->sval, right->sval);
            }
        }
    }
}

static void NodeCheck(Compiler *c, TypeContext *ctx, Node *n, SymbolEnv *env, char *outtype, size_t outsize);

static void CollectReTurnTypes(Compiler *c, TypeContext *ctx, Node *n, SymbolEnv *env, char *outtype, size_t outsize) {
    if (!n) return;
    if (n->type == NRETURN) {
        char ValKind[128] = "void";
        if (n->single.expr) {
            NodeCheck(c, ctx, n->single.expr, env, ValKind, sizeof(ValKind));
        }
        if (outtype[0] == '\0') {
            strncpy(outtype, ValKind, outsize - 1);
            outtype[outsize - 1] = '\0';
        } else {
            SType *joined = StypeJoin(c, StypeResolve(c, outtype), StypeResolve(c, ValKind));
            StypeName(joined, outtype, (int)outsize);
        }
        return;
    }
    switch (n->type) {
        case NVARDECL:
        case NCONSTDECL: {
            char ValKind[128] = "any";
            if (n->decl.init) {
                NodeCheck(c, ctx, n->decl.init, env, ValKind, sizeof(ValKind));
            }
            const char *decltype = n->decl.tname;
            if (decltype && decltype[0] != '\0' && strcmp(decltype, "any") != 0) {
                SetEnvType(c, env, n->decl.name, decltype);
            } else {
                SetEnvType(c, env, n->decl.name, ValKind);
            }
            break;
        }
        case NPROGRAM:
        case NBLOCK:
            for (int i = 0; i < n->block.count; i++) {
                CollectReTurnTypes(c, ctx, n->block.stmts[i], env, outtype, outsize);
            }
            break;
        case NIF:
            CollectReTurnTypes(c, ctx, n->ifn.then, env, outtype, outsize);
            if (n->ifn.els) CollectReTurnTypes(c, ctx, n->ifn.els, env, outtype, outsize);
            break;
        case NWHILE:
            CollectReTurnTypes(c, ctx, n->whilen.body, env, outtype, outsize);
            break;
        case NFOR:
            CollectReTurnTypes(c, ctx, n->forn.body, env, outtype, outsize);
            break;
        case NTRYCATCH:
            CollectReTurnTypes(c, ctx, n->trycatch.tryblock, env, outtype, outsize);
            if (n->trycatch.catchblock) CollectReTurnTypes(c, ctx, n->trycatch.catchblock, env, outtype, outsize);
            if (n->trycatch.finallyblock) CollectReTurnTypes(c, ctx, n->trycatch.finallyblock, env, outtype, outsize);
            break;
        case NMATCH:
            for (int i = 0; i < n->match.count; i++) {
                if (n->match.bodies && n->match.bodies[i]) {
                    CollectReTurnTypes(c, ctx, n->match.bodies[i], env, outtype, outsize);
                }
            }
            break;
        default:
            break;
    }
}

static int GetTupleElementTypes(const char *tstr, char elements[32][128]) {
    if (tstr[0] != '(') return 0;
    int len = (int)strlen(tstr);
    if (tstr[len - 1] != ')') return 0;
    
    int count = 0;
    int depth = 0;
    int start = 1;
    for (int i = 1; i < len - 1; i++) {
        if (tstr[i] == '(' || tstr[i] == '{' || tstr[i] == '<') {
            depth++;
        } else if (tstr[i] == ')' || tstr[i] == '}' || tstr[i] == '>') {
            depth--;
        }
        
        if (depth == 0 && tstr[i] == ',') {
            int elen = i - start;
            if (elen > 127) elen = 127;
            if (elen > 0 && count < 32) {
                memcpy(elements[count], tstr + start, elen);
                elements[count][elen] = '\0';
                count++;
            }
            start = i + 1;
        }
    }
    int elen = (len - 1) - start;
    if (elen > 127) elen = 127;
    if (elen > 0 && count < 32) {
        memcpy(elements[count], tstr + start, elen);
        elements[count][elen] = '\0';
        count++;
    }
    return count;
}

static void TypeCheckStmt(Compiler *c, TypeContext *ctx, Node *n, SymbolEnv *env) {
    if (!n) return;
    switch (n->type) {
        case NPROGRAM: {
            for (int i = 0; i < n->block.count; i++) {
                TypeCheckStmt(c, ctx, n->block.stmts[i], env);
            }
            break;
        }
        case NBLOCK: {
            SymbolEnv blockenv;
            memset(&blockenv, 0, sizeof(blockenv));
            blockenv.parent = env;
            for (int i = 0; i < n->block.count; i++) {
                TypeCheckStmt(c, ctx, n->block.stmts[i], &blockenv);
            }
            FreeEnv(&blockenv);
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            char ValKind[128] = "any";
            if (n->decl.init) {
                if (c->borrow_checker_enabled && n->decl.init->type == NIDENT) {
                    if (GetEnvMoved(env, n->decl.init->sval)) {
                        Diagnostic diag;
                        char dmsg[256];
                        snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->decl.init->sval);
                        DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);
                        const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                        if (srcfile[0] != '\0' && n->line > 0) {
                            DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->decl.init->sval), "value used here after move", 1);
                        }
                        DiagnosticSetNote(&diag, "value was moved because it does not implement the `Copy` trait");
                        DiagnosticSetHelp(&diag, "consider cloning the value or borrowing it with `&` instead of transferring ownership");
                        DiagnosticEmit(&diag);

                        char buf[256];
                        snprintf(buf, sizeof(buf), "UseOfMovedValueError: use of moved value '%s'", n->decl.init->sval);
                        CompError(c, n->line, buf);
                    }
                }
                NodeCheck(c, ctx, n->decl.init, env, ValKind, sizeof(ValKind));
                if (c->borrow_checker_enabled && n->decl.init->type == NIDENT) {
                    if (CompIsNonPrimitiveType(ValKind) && !CompIsCopyTypeName(ValKind)) {
                        SetEnvMoved(c, env, n->decl.init->sval, 1);
                    }
                }
            }
            int isconst = n->decl.isconstflag;
            if (n->type == NVARDECL && c->immutable_by_default) {
                isconst = 1;
            }
            const char *decltype = n->decl.tname;
            if (decltype && decltype[0] != '\0' && strcmp(decltype, "any") != 0) {
                SType *dst = StypeResolve(c, decltype);
                SType *vst = (n->decl.init && n->decl.init->stype) ? n->decl.init->stype : StypeResolve(c, ValKind);
                if (!UnifySTypes(c, ctx, dst, vst, decltype, ValKind)) {
                    char msg[512];
                    snprintf(msg, sizeof(msg), "TypeError: declared type '%s' not compatible with value type '%s'", decltype, ValKind);
                    CompError(c, n->line, msg);
                }
                SetEnvLocalSType(c, env, n->decl.name, dst, decltype);
                n->stype = dst;
            } else {
                SType *vst = (n->decl.init && n->decl.init->stype) ? n->decl.init->stype : StypeResolve(c, ValKind);
                SetEnvLocalSType(c, env, n->decl.name, vst, ValKind);
                n->stype = vst;
            }
            SetEnvConst(c, env, n->decl.name, isconst);
            {
                const char *chkname = (decltype && *decltype) ? decltype : (n->stype && n->stype->name[0] ? n->stype->name : NULL);
                if (CompIsRefType(c, chkname)) {
                    CompChkRefConst(c, chkname, n->line, n->decl.init);
                }
            }
            break;
        }
        case NEXPRSTMT: {
            TypeCheckStmt(c, ctx, n->single.expr, env);
            break;
        }
        case NDESTRUCTARR: {
            char ValKind[128] = "any";
            NodeCheck(c, ctx, n->destructarr.value, env, ValKind, sizeof(ValKind));
            char elements[32][128];
            int elemcount = GetTupleElementTypes(ValKind, elements);
            for (int i = 0; i < n->destructarr.count; i++) {
                char etype[128] = "any";
                if (i < elemcount) {
                    strcpy(etype, elements[i]);
                }
                SetEnvLocalType(c, env, n->destructarr.names[i], etype);
            }
            break;
        }
        case NDESTRUCTOBJ: {
            char ValKind[128] = "any";
            NodeCheck(c, ctx, n->destructobj.value, env, ValKind, sizeof(ValKind));
            char cleantype[128];
            CompRefBaseType(c, ValKind, cleantype, sizeof(cleantype));
            
            for (int i = 0; i < n->destructobj.count; i++) {
                char etype[128] = "any";
                for (int s = 0; s < c->structcount; s++) {
                    if (strcmp(c->structs[s].name, cleantype) == 0) {
                        for (int f = 0; f < c->structs[s].fc; f++) {
                            if (strcmp(c->structs[s].fnames[f], n->destructobj.keys[i]) == 0) {
                                strcpy(etype, c->structs[s].ftypes[f]);
                                break;
                            }
                        }
                        break;
                    }
                }
                SetEnvLocalType(c, env, n->destructobj.aliases[i], etype);
            }
            break;
        }
        case NFNDECL: {
            SymbolEnv fnenv;
            memset(&fnenv, 0, sizeof(fnenv));
            SType *p_stypes[32];
            for (int i = 0; i < n->fn.pc; i++) {
                const char *ptype = n->fn.ptypes[i];
                if (!ptype || ptype[0] == '\0') ptype = "any";
                SetEnvType(c, &fnenv, n->fn.pnames[i], ptype);
                if (i < 32) p_stypes[i] = StypeResolve(c, ptype);
            }
            
            FnProto *parent = c->current;
            int fnid = CompResolveGlobal(c, n->fn.name, 0);
            if (fnid >= 0 && fnid < c->fncount && c->fns[fnid]) {
                c->current = c->fns[fnid];
            }
            
            char inferredret[128] = "";
            CollectReTurnTypes(c, ctx, n->fn.body, &fnenv, inferredret, sizeof(inferredret));
            if (inferredret[0] == '\0') {
                strcpy(inferredret, "void");
            }
            
            if (fnid >= 0 && fnid < c->fncount && c->fns[fnid]) {
                if (c->fns[fnid]->rettype[0] == '\0' || strcmp(c->fns[fnid]->rettype, "any") == 0) {
                    CompSafeCopy(c->fns[fnid]->rettype, sizeof(c->fns[fnid]->rettype), inferredret);
                }
            }
            SType *ret_st = (n->fn.ret && n->fn.ret[0] && strcmp(n->fn.ret, "any") != 0)
                            ? StypeResolve(c, n->fn.ret) : StypeResolve(c, inferredret);
            if (n->fn.pc <= 32) n->stype = StypeMakeFn(c, p_stypes, n->fn.pc, ret_st);
            
            TypeCheckStmt(c, ctx, n->fn.body, &fnenv);
            FreeEnv(&fnenv);
            c->current = parent;
            break;
        }
        case NIF: {
            SymbolEnv thenenv, elseenv;
            CopyEnvType(&thenenv, env);
            CopyEnvType(&elseenv, env);
            
            ApplyNarrowing(c, n->ifn.cond, &thenenv, 1);
            ApplyNarrowing(c, n->ifn.cond, &elseenv, 0);
            
            TypeCheckStmt(c, ctx, n->ifn.then, &thenenv);
            if (n->ifn.els) {
                TypeCheckStmt(c, ctx, n->ifn.els, &elseenv);
                MergeEnvType(c, env, &thenenv, &elseenv);
            } else {
                MergeEnvType(c, env, &thenenv, env);
            }
            FreeEnv(&thenenv);
            FreeEnv(&elseenv);
            break;
        }
        case NWHILE: {
            if (n->whilen.cond) {
                char ct[128] = "bool";
                NodeCheck(c, ctx, n->whilen.cond, env, ct, sizeof(ct));
            }
            SymbolEnv loopenv;
            CopyEnvType(&loopenv, env);
            ApplyNarrowing(c, n->whilen.cond, &loopenv, 1);
            TypeCheckStmt(c, ctx, n->whilen.body, &loopenv);
            MergeEnvType(c, env, &loopenv, env);
            FreeEnv(&loopenv);
            break;
        }
        case NFOR: {
            SymbolEnv forenv;
            CopyEnvType(&forenv, env);
            if (n->forn.init) TypeCheckStmt(c, ctx, n->forn.init, &forenv);
            if (n->forn.cond) {
                char ct[128] = "bool";
                NodeCheck(c, ctx, n->forn.cond, &forenv, ct, sizeof(ct));
                ApplyNarrowing(c, n->forn.cond, &forenv, 1);
            }
            TypeCheckStmt(c, ctx, n->forn.body, &forenv);
            if (n->forn.post) TypeCheckStmt(c, ctx, n->forn.post, &forenv);
            MergeEnvTypeInternal(c, env, &forenv, env, 1);
            FreeEnv(&forenv);
            break;
        }
        case NFORIN: {
            char itype[128] = "any";
            if (n->forin.iter) NodeCheck(c, ctx, n->forin.iter, env, itype, sizeof(itype));
            SymbolEnv loopenv;
            memset(&loopenv, 0, sizeof(loopenv));
            loopenv.parent = env;
            SType *est = StypeInternGet(c, STYPE_UNKNOWN, "any");
            if (n->forin.iter && n->forin.iter->stype && n->forin.iter->stype->kind == STYPE_ARRAY &&
                n->forin.iter->stype->inner) {
                est = n->forin.iter->stype->inner;
            }
            if (n->forin.var) SetEnvLocalSType(c, &loopenv, n->forin.var, est, NULL);
            TypeCheckStmt(c, ctx, n->forin.body, &loopenv);
            FreeEnv(&loopenv);
            break;
        }
        case NMATCH: {
            char subj_t[128] = "any";
            if (n->match.expr) NodeCheck(c, ctx, n->match.expr, env, subj_t, sizeof(subj_t));
            SType *sst = (n->match.expr && n->match.expr->stype) ? n->match.expr->stype : StypeInternGet(c, STYPE_UNKNOWN, "any");
            for (int i = 0; i < n->match.count; i++) {
                SymbolEnv argenv;
                memset(&argenv, 0, sizeof(argenv));
                argenv.parent = env;
                Node *pat = n->match.patterns ? n->match.patterns[i] : NULL;
                if (pat && pat->type == NCALL && pat->call.callee && pat->call.callee->type == NMEMBER &&
                    pat->call.argc > 0 && pat->call.args[0] && pat->call.args[0]->type == NIDENT) {
                    SType *bt = (sst && sst->inner) ? sst->inner : StypeInternGet(c, STYPE_UNKNOWN, "any");
                    if (pat->call.callee->member.field && strcmp(pat->call.callee->member.field, "Err") == 0 && sst && sst->inner2) {
                        bt = sst->inner2;
                    }
                    SetEnvLocalSType(c, &argenv, pat->call.args[0]->sval, bt, NULL);
                }
                if (n->match.guards && n->match.guards[i]) {
                    char gt[128] = "bool";
                    NodeCheck(c, ctx, n->match.guards[i], &argenv, gt, sizeof(gt));
                }
                if (n->match.bodies && n->match.bodies[i]) {
                    TypeCheckStmt(c, ctx, n->match.bodies[i], &argenv);
                }
                FreeEnv(&argenv);
            }
            break;
        }
        case NTRYCATCH: {
            c->trydepth++;
            TypeCheckStmt(c, ctx, n->trycatch.tryblock, env);
            c->trydepth--;
            if (n->trycatch.catchblock) {
                SymbolEnv catchenv;
                CopyEnvType(&catchenv, env);
                SetEnvType(c, &catchenv, n->trycatch.errvar, "string");
                TypeCheckStmt(c, ctx, n->trycatch.catchblock, &catchenv);
                FreeEnv(&catchenv);
            }
            if (n->trycatch.finallyblock) {
                TypeCheckStmt(c, ctx, n->trycatch.finallyblock, env);
            }
            break;
        }
        case NASSIGN: {
            char ValKind[128] = "any";
            if (c->borrow_checker_enabled && n->assign.value->type == NIDENT) {
                if (GetEnvMoved(env, n->assign.value->sval)) {
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->assign.value->sval);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);
                    const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                    if (srcfile[0] != '\0' && n->line > 0) {
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->assign.value->sval), "value used here after move", 1);
                    }
                    DiagnosticSetNote(&diag, "value was moved because it does not implement the `Copy` trait");
                    DiagnosticSetHelp(&diag, "consider cloning the value or borrowing it with `&` instead of transferring ownership");
                    DiagnosticEmit(&diag);

                    char buf[256];
                    snprintf(buf, sizeof(buf), "UseOfMovedValueError: use of moved value '%s'", n->assign.value->sval);
                    CompError(c, n->line, buf);
                }
            }
            NodeCheck(c, ctx, n->assign.value, env, ValKind, sizeof(ValKind));
            if (n->assign.target->type == NIDENT) {
                if (GetEnvConst(env, n->assign.target->sval)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "ConstError: cannot assign to immutable variable '%s'", n->assign.target->sval);
                    CompError(c, n->line, buf);
                }
                if (c->borrow_checker_enabled && n->assign.value->type == NIDENT) {
                    if (CompIsNonPrimitiveType(ValKind) && !CompIsCopyTypeName(ValKind)) {
                        SetEnvMoved(c, env, n->assign.value->sval, 1);
                    }
                }
                SetEnvMoved(c, env, n->assign.target->sval, 0);
                const char *expectedtype = GetEnvType(env, n->assign.target->sval);
                if (CompIsRefType(c, expectedtype)) {
                    CompChkRefConst(c, expectedtype, n->line, n->assign.value);
                }
                SetEnvSType(c, env, n->assign.target->sval, n->assign.value ? n->assign.value->stype : StypeResolve(c, ValKind), ValKind);
            } else if (n->assign.target->type == NMEMBER) {
                char objtype[128] = "any";
                NodeCheck(c, ctx, n->assign.target->member.obj, env, objtype, sizeof(objtype));
                char cleantype[128];
                CompRefBaseType(c, objtype, cleantype, sizeof(cleantype));
                
                const char *fieldname = n->assign.target->member.field;
                for (int i = 0; i < c->structcount; i++) {
                    if (strcmp(c->structs[i].name, cleantype) == 0) {
                        for (int j = 0; j < c->structs[i].fc; j++) {
                            if (strcmp(c->structs[i].fnames[j], fieldname) == 0) {
                                if (strcmp(c->structs[i].ftypes[j], "any") == 0 || c->structs[i].ftypes[j][0] == '\0') {
                                    free(c->structs[i].ftypes[j]);
                                    c->structs[i].ftypes[j] = strdup(ValKind);
                                } else {
                                    if (!Unify(c, ctx, c->structs[i].ftypes[j], ValKind)) {
                                        if (c->strict_types) {
                                            char msg[512];
                                            snprintf(msg, sizeof(msg), "TypeError: field '%s' expects type '%s', got '%s'", fieldname, c->structs[i].ftypes[j], ValKind);
                                            CompError(c, n->line, msg);
                                        } else {
                                            fprintf(stderr, "Warning: field '%s' expects type '%s', got '%s'\n", fieldname, c->structs[i].ftypes[j], ValKind);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case NRETURN: {
            char ValKind[128] = "void";
            if (n->single.expr) {
                NodeCheck(c, ctx, n->single.expr, env, ValKind, sizeof(ValKind));
            }
            if (c->current) {
                if (c->current->rettype[0] != '\0' && strcmp(c->current->rettype, "any") != 0 && strcmp(c->current->rettype, "void") != 0) {
                    if (!Unify(c, ctx, c->current->rettype, ValKind)) {
                        if (c->strict_types) {
                            char msg[512];
                            snprintf(msg, sizeof(msg), "TypeError: function return type expects '%s', got '%s'", c->current->rettype, ValKind);
                            CompError(c, n->line, msg);
                        } else {
                            fprintf(stderr, "Warning: function return type expects '%s', got '%s'\n", c->current->rettype, ValKind);
                        }
                    }
                }
            }
            break;
        }
        default: {
            char dummy[128];
            NodeCheck(c, ctx, n, env, dummy, sizeof(dummy));
            break;
        }
    }
}

static void NodeCheck(Compiler *c, TypeContext *ctx, Node *n, SymbolEnv *env, char *outtype, size_t outsize) {
    if (!n) {
        CompSafeCopy(outtype, outsize, "void");
        return;
    }
    switch (n->type) {
        case NINT:   n->stype = StypeInternGet(c, STYPE_INT, "int");      CompSafeCopy(outtype, outsize, "int"); break;
        case NFLOAT: n->stype = StypeInternGet(c, STYPE_FLOAT, "float");  CompSafeCopy(outtype, outsize, "float"); break;
        case NSTR:   n->stype = StypeInternGet(c, STYPE_STR, "str");      CompSafeCopy(outtype, outsize, "string"); break;
        case NBOOL:  n->stype = StypeInternGet(c, STYPE_BOOL, "bool");    CompSafeCopy(outtype, outsize, "bool"); break;
        case NNULL:  n->stype = StypeInternGet(c, STYPE_UNKNOWN, "null"); CompSafeCopy(outtype, outsize, "null"); break;
        case NARRLIT: {
            char elemtype[128] = "any";
            SType *est = StypeInternGet(c, STYPE_UNKNOWN, "any");
            for (int i = 0; i < n->arrlit.count; i++) {
                char et[128] = "any";
                NodeCheck(c, ctx, n->arrlit.elems[i], env, et, sizeof(et));
                SType *cur = n->arrlit.elems[i]->stype ? n->arrlit.elems[i]->stype : StypeResolve(c, et);
                if (i == 0) {
                    est = cur;
                    CompSafeCopy(elemtype, sizeof(elemtype), et);
                } else {
                    est = StypeJoin(c, est, cur);
                    if (strcmp(elemtype, et) != 0) StypeName(est, elemtype, sizeof(elemtype));
                }
            }
            n->stype = StypeMakeArray(c, est, n->arrlit.count);
            snprintf(outtype, outsize, "Array<%s,%d>", elemtype, n->arrlit.count);
            break;
        }
        case NTUPLE: {
            char buf[512] = "(";
            int len = 1;
            SType *elems[32];
            for (int i = 0; i < n->tuple.count; i++) {
                if (i > 0) {
                    if (len + 1 < (int)sizeof(buf)) {
                        strcat(buf, ",");
                        len++;
                    }
                }
                char etype[128] = "";
                NodeCheck(c, ctx, n->tuple.elems[i], env, etype, sizeof(etype));
                if (i < 32) elems[i] = n->tuple.elems[i]->stype ? n->tuple.elems[i]->stype : StypeResolve(c, etype);
                if (len < (int)sizeof(buf) - 1) {
                    strncat(buf, etype, sizeof(buf) - len - 1);
                    len = (int)strlen(buf);
                }
            }
            if (len + 1 < (int)sizeof(buf)) {
                strcat(buf, ")");
            }
            if (n->tuple.count <= 32) n->stype = StypeMakeTuple(c, elems, n->tuple.count);
            CompSafeCopy(outtype, outsize, buf);
            break;
        }
        case NMAPLIT: n->stype = StypeResolve(c, "Object"); CompSafeCopy(outtype, outsize, "Object"); break;
        case NIDENT: {
            if (!n->sval) {
                n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
                CompSafeCopy(outtype, outsize, "any");
                break;
            }
            if (c->borrow_checker_enabled) {
                if (GetEnvMoved(env, n->sval)) {
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->sval);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);
                    const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                    if (srcfile[0] != '\0' && n->line > 0) {
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->sval), "value used here after move", 1);
                    }
                    DiagnosticSetNote(&diag, "value was moved because it does not implement the `Copy` trait");
                    DiagnosticSetHelp(&diag, "consider cloning the value or borrowing it with `&` instead of transferring ownership");
                    DiagnosticEmit(&diag);

                    char buf[256];
                    snprintf(buf, sizeof(buf), "UseOfMovedValueError: use of moved value '%s'", n->sval);
                    CompError(c, n->line, buf);
                }
            }
            SType *st = GetEnvSType(env, n->sval);
            const char *t = GetEnvType(env, n->sval);
            if (t) {
                n->stype = st ? st : StypeResolve(c, t);
                CompSafeCopy(outtype, outsize, t);
            } else {
                int slot = CompResolveLocal(c, n->sval);
                if (slot >= 0 && c->current && slot < c->current->localcount) {
                    const char *tname = c->current->locals[slot].typename;
                    n->stype = StypeResolve(c, tname ? tname : "any");
                    CompSafeCopy(outtype, outsize, tname ? tname : "any");
                } else {
                    int fnid = CompResolveGlobal(c, n->sval, n->line);
                    if (fnid >= 0) {
                        n->stype = StypeResolve(c, "fn");
                        CompSafeCopy(outtype, outsize, "fn");
                    } else {
                        SType *tv = NewTypevarSType(c, ctx, outtype, outsize);
                        SetEnvLocalSType(c, env, n->sval, tv, outtype);
                        n->stype = tv;
                    }
                }
            }
            break;
        }
        case NBINOP: {
            char lt[128] = "", rt[128] = "";
            NodeCheck(c, ctx, n->binop.left, env, lt, sizeof(lt));
            NodeCheck(c, ctx, n->binop.right, env, rt, sizeof(rt));
            SType *lst = n->binop.left ? n->binop.left->stype : StypeResolve(c, lt);
            SType *rst = n->binop.right ? n->binop.right->stype : StypeResolve(c, rt);
            
            const char *op = n->binop.op ? n->binop.op : "+";
            if (strcmp(op, "as") == 0) {
                const char *astarget = (n->binop.right && n->binop.right->sval) ? n->binop.right->sval : "any";
                n->stype = StypeResolve(c, astarget);
                CompSafeCopy(outtype, outsize, astarget);
            } else if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "<") == 0 ||
                strcmp(op, ">") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0 ||
                strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                n->stype = StypeInternGet(c, STYPE_BOOL, "bool");
                CompSafeCopy(outtype, outsize, "bool");
            } else {
                int is_str_concat = (strcmp(op, "+") == 0 &&
                    ((lst && lst->kind == STYPE_STR) || (rst && rst->kind == STYPE_STR)));
                if (!is_str_concat && !UnifySTypes(c, ctx, lst, rst, lt, rt)) {
                    if ((c->strict_types || c->is_static_mode) && lst && rst &&
                        lst->kind != STYPE_UNKNOWN && rst->kind != STYPE_UNKNOWN &&
                        lst->kind != STYPE_GENERIC && rst->kind != STYPE_GENERIC) {
                        char msg[320];
                        snprintf(msg, sizeof(msg),
                                 "TypeError: incompatible operand types '%s' and '%s' for '%s'",
                                 lt[0] ? lt : "unknown", rt[0] ? rt : "unknown", op);
                        CompError(c, n->line, msg);
                    }
                }
                if (is_str_concat) {
                    n->stype = StypeInternGet(c, STYPE_STR, "str");
                    CompSafeCopy(outtype, outsize, "string");
                } else if ((lst && lst->kind == STYPE_FLOAT) || (rst && rst->kind == STYPE_FLOAT)) {
                    n->stype = StypeInternGet(c, STYPE_FLOAT, "float");
                    CompSafeCopy(outtype, outsize, "float");
                } else {
                    n->stype = StypeInternGet(c, STYPE_INT, "int");
                    CompSafeCopy(outtype, outsize, "int");
                }
            }
            break;
        }
        case NUNOP: {
            NodeCheck(c, ctx, n->unop.operand, env, outtype, outsize);
            n->stype = n->unop.operand ? n->unop.operand->stype : StypeResolve(c, outtype);
            break;
        }
        case NCALL: {
            char calleetype[128] = "";
            NodeCheck(c, ctx, n->call.callee, env, calleetype, sizeof(calleetype));
            for (int i = 0; i < n->call.argc; i++) {
                char argtype[128] = "";
                NodeCheck(c, ctx, n->call.args[i], env, argtype, sizeof(argtype));
            }
            if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
                int fnid = CompResolveGlobal(c, n->call.callee->sval, n->line);
                if (fnid >= 0 && fnid < c->fncount && c->fns[fnid]) {
                    FnProto *fn = c->fns[fnid];
                    for (int i = 0; i < n->call.argc && i < fn->paramcount; i++) {
                        const char *ptype = fn->paramtypes[i];
                        SType *pst = ptype ? StypeResolve(c, ptype) : NULL;
                        if ((pst && pst->kind == STYPE_REFINEMENT) || (ptype && strchr(ptype, '{'))) {
                            CompChkRefConst(c, ptype, n->line, n->call.args[i]);
                        }
                    }
                    if (fn->rettype[0] != '\0') {
                        n->stype = StypeResolve(c, fn->rettype);
                        CompSafeCopy(outtype, outsize, fn->rettype);
                    } else {
                        n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
                        CompSafeCopy(outtype, outsize, "any");
                    }
                    break;
                }
            }
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            CompSafeCopy(outtype, outsize, "any");
            break;
        }
        case NMEMBER: {
            char objtype[128] = "";
            NodeCheck(c, ctx, n->member.obj, env, objtype, sizeof(objtype));
            char cleantype[128];
            CompRefBaseType(c, objtype, cleantype, sizeof(cleantype));
            const char *field = n->member.field ? n->member.field : "";
            
            for (int i = 0; i < c->structcount; i++) {
                if (c->structs[i].name[0] && strcmp(c->structs[i].name, cleantype) == 0) {
                    for (int j = 0; j < c->structs[i].fc; j++) {
                        if (c->structs[i].fnames && c->structs[i].fnames[j] && strcmp(c->structs[i].fnames[j], field) == 0) {
                            const char *ft = (c->structs[i].ftypes && c->structs[i].ftypes[j]) ? c->structs[i].ftypes[j] : "any";
                            n->stype = StypeResolve(c, ft);
                            CompSafeCopy(outtype, outsize, ft);
                            return;
                        }
                    }
                }
            }
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            CompSafeCopy(outtype, outsize, "any");
            break;
        }
        case NNEW: {
            const char *objname = n->newobj.name ? n->newobj.name : "Object";
            n->stype = StypeResolve(c, objname);
            CompSafeCopy(outtype, outsize, objname);
            break;
        }
        case NCAST: {
            char srct[128] = "any";
            if (n->cast.expr) NodeCheck(c, ctx, n->cast.expr, env, srct, sizeof(srct));
            const char *target = n->cast.targettype ? n->cast.targettype : "any";
            n->stype = StypeResolve(c, target);
            CompSafeCopy(outtype, outsize, target);
            break;
        }
        case NREF:
        case NMUTREF: {
            char sub[128] = "any";
            if (n->refnode.expr) NodeCheck(c, ctx, n->refnode.expr, env, sub, sizeof(sub));
            SType *ist = (n->refnode.expr && n->refnode.expr->stype) ? n->refnode.expr->stype : StypeResolve(c, sub);
            n->stype = StypeMakeRef(c, ist, n->type == NMUTREF);
            StypeName(n->stype, outtype, (int)outsize);
            break;
        }
        case NPRINT: {
            char dummy[128];
            NodeCheck(c, ctx, n->single.expr, env, dummy, sizeof(dummy));
            n->stype = StypeInternGet(c, STYPE_VOID, "void");
            CompSafeCopy(outtype, outsize, "void");
            break;
        }
        case NINDEX: {
            char arrtype[128] = "";
            char idxtype[128] = "";
            NodeCheck(c, ctx, n->index.arr, env, arrtype, sizeof(arrtype));
            NodeCheck(c, ctx, n->index.idx, env, idxtype, sizeof(idxtype));
            SType *ast = n->index.arr ? n->index.arr->stype : NULL;
            if (ast && ast->kind == STYPE_ARRAY && ast->inner) {
                n->stype = ast->inner;
                StypeName(n->stype, outtype, (int)outsize);
            } else {
                n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
                CompSafeCopy(outtype, outsize, "any");
            }
            break;
        }
        case NTERNARY: {
            char condt[128], tt[128], ft[128];
            NodeCheck(c, ctx, n->ternary.cond, env, condt, sizeof(condt));
            NodeCheck(c, ctx, n->ternary.tval, env, tt, sizeof(tt));
            NodeCheck(c, ctx, n->ternary.fval, env, ft, sizeof(ft));
            Unify(c, ctx, tt, ft);
            n->stype = StypeJoin(c, n->ternary.tval->stype, n->ternary.fval->stype);
            StypeName(n->stype, outtype, (int)outsize);
            break;
        }
        case NCOALESCE: {
            char lt[128] = "any", rt[128] = "any";
            NodeCheck(c, ctx, n->coalesce.left, env, lt, sizeof(lt));
            NodeCheck(c, ctx, n->coalesce.right, env, rt, sizeof(rt));
            SType *lst = n->coalesce.left ? n->coalesce.left->stype : NULL;
            SType *rst = n->coalesce.right ? n->coalesce.right->stype : NULL;
            n->stype = StypeJoin(c, lst, rst);
            CompSafeCopy(outtype, outsize, (strcmp(lt, "null") == 0 || strcmp(lt, "any") == 0) ? rt : lt);
            break;
        }
        case NOPTCHAIN:
            if (n->optchain.obj) NodeCheck(c, ctx, n->optchain.obj, env, outtype, outsize);
            if (n->optchain.idx) { char it[64] = ""; NodeCheck(c, ctx, n->optchain.idx, env, it, sizeof(it)); }
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            CompSafeCopy(outtype, outsize, "any");
            break;
        case NRANGE:
            if (n->range.start) { char st[64] = ""; NodeCheck(c, ctx, n->range.start, env, st, sizeof(st)); }
            if (n->range.end) { char et[64] = ""; NodeCheck(c, ctx, n->range.end, env, et, sizeof(et)); }
            n->stype = StypeMakeArray(c, StypeInternGet(c, STYPE_INT, "int"), -1);
            CompSafeCopy(outtype, outsize, "Array<int>");
            break;
        case NTRYPROPAGATE: {
            char sub[128] = "any";
            SType *sst = NULL;
            if (n->single.expr) {
                NodeCheck(c, ctx, n->single.expr, env, sub, sizeof(sub));
                sst = n->single.expr->stype ? n->single.expr->stype : StypeResolve(c, sub);
            }
            if (sst && (sst->kind == STYPE_OPTION || sst->kind == STYPE_RESULT) && sst->inner) {
                n->stype = sst->inner;
                StypeName(sst->inner, outtype, (int)outsize);
            } else {
                const char *pt = CompGetPayLoadType(c, sub);
                CompSafeCopy(outtype, outsize, pt);
                n->stype = StypeResolve(c, pt);
            }
            break;
        }
        case NAWAIT:
        case NSPAWN:
            if (n->type == NAWAIT && n->awaitn.expr) NodeCheck(c, ctx, n->awaitn.expr, env, outtype, outsize);
            else if (n->type == NSPAWN && n->spawnn.expr) NodeCheck(c, ctx, n->spawnn.expr, env, outtype, outsize);
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            CompSafeCopy(outtype, outsize, "any");
            break;
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                char et[128] = "";
                if (n->chainedcmp.exprs[i]) NodeCheck(c, ctx, n->chainedcmp.exprs[i], env, et, sizeof(et));
            }
            n->stype = StypeInternGet(c, STYPE_BOOL, "bool");
            CompSafeCopy(outtype, outsize, "bool");
            break;
        default:
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            CompSafeCopy(outtype, outsize, "any");
            break;
    }
}

void NodeFlowTypeCheck(Compiler *c, Node *program) {
    c->is_type_checking_pass = 1;
    TypeContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    SymbolEnv env;
    memset(&env, 0, sizeof(env));
    TypeCheckStmt(c, &ctx, program, &env);
    FreeEnv(&env);
    free(ctx.subs);
    c->is_type_checking_pass = 0;
}

/* Incremental Signature Cache & Dependency Tracking */

uint64_t TyperComputeNodeHash(Node *n) {
    if (!n) return 0xcbf29ce484222325ULL;
    uint64_t h = 0xcbf29ce484222325ULL;
    #define HASH_BYTE(b) do { h ^= (uint8_t)(b); h *= 0x100000001b3ULL; } while (0)
    #define HASH_INT(i) do { uint64_t v = (uint64_t)(i); for (int k=0; k<8; k++) HASH_BYTE((v >> (k*8)) & 0xFF); } while (0)
    #define HASH_STR(s) do { if (s) { for (const char *p = (s); *p; p++) HASH_BYTE(*p); } } while (0)

    HASH_INT(n->type);
    HASH_INT(n->line);
    if (n->type == NINT) {
        HASH_INT(n->ival);
    } else if (n->type == NFLOAT) {
        uint64_t bits; memcpy(&bits, &n->fval, 8); HASH_INT(bits);
    } else if (n->type == NSTR || n->type == NIDENT) {
        HASH_STR(n->sval);
    } else if (n->type == NBINOP) {
        HASH_STR(n->binop.op);
        h ^= TyperComputeNodeHash(n->binop.left);
        h *= 0x100000001b3ULL;
        h ^= TyperComputeNodeHash(n->binop.right);
        h *= 0x100000001b3ULL;
    } else if (n->type == NUNOP) {
        HASH_STR(n->unop.op);
        h ^= TyperComputeNodeHash(n->unop.operand);
        h *= 0x100000001b3ULL;
    } else if (n->type == NVARDECL || n->type == NCONSTDECL) {
        HASH_STR(n->decl.name);
        HASH_STR(n->decl.tname);
        h ^= TyperComputeNodeHash(n->decl.init);
        h *= 0x100000001b3ULL;
    } else if (n->type == NBLOCK || n->type == NPROGRAM) {
        HASH_INT(n->block.count);
        for (int i = 0; i < n->block.count; i++) {
            h ^= TyperComputeNodeHash(n->block.stmts[i]);
            h *= 0x100000001b3ULL;
        }
    } else if (n->type == NIF) {
        h ^= TyperComputeNodeHash(n->ifn.cond);
        h *= 0x100000001b3ULL;
        h ^= TyperComputeNodeHash(n->ifn.then);
        h *= 0x100000001b3ULL;
        h ^= TyperComputeNodeHash(n->ifn.els);
        h *= 0x100000001b3ULL;
    } else if (n->type == NWHILE) {
        h ^= TyperComputeNodeHash(n->whilen.cond);
        h *= 0x100000001b3ULL;
        h ^= TyperComputeNodeHash(n->whilen.body);
        h *= 0x100000001b3ULL;
    } else if (n->type == NCALL) {
        h ^= TyperComputeNodeHash(n->call.callee);
        h *= 0x100000001b3ULL;
        HASH_INT(n->call.argc);
        for (int i = 0; i < n->call.argc; i++) {
            h ^= TyperComputeNodeHash(n->call.args[i]);
            h *= 0x100000001b3ULL;
        }
    } else if (n->type == NASSIGN) {
        h ^= TyperComputeNodeHash(n->assign.target);
        h *= 0x100000001b3ULL;
        h ^= TyperComputeNodeHash(n->assign.value);
        h *= 0x100000001b3ULL;
    } else if (n->type == NMEMBER) {
        h ^= TyperComputeNodeHash(n->member.obj);
        h *= 0x100000001b3ULL;
        HASH_STR(n->member.field);
    } else if (n->type == NINDEX) {
        h ^= TyperComputeNodeHash(n->index.arr);
        h *= 0x100000001b3ULL;
        h ^= TyperComputeNodeHash(n->index.idx);
        h *= 0x100000001b3ULL;
    } else if (n->type == NBOOL) {
        HASH_INT(n->ival);
    } else if (n->type == NFOR) {
        h ^= TyperComputeNodeHash(n->forn.init) ^ TyperComputeNodeHash(n->forn.cond) ^
             TyperComputeNodeHash(n->forn.post) ^ TyperComputeNodeHash(n->forn.body);
        h *= 0x100000001b3ULL;
    } else if (n->type == NFORIN) {
        HASH_STR(n->forin.var);
        h ^= TyperComputeNodeHash(n->forin.iter) ^ TyperComputeNodeHash(n->forin.body);
    } else if (n->type == NTUPLE) {
        for (int i = 0; i < n->tuple.count; i++) { h ^= TyperComputeNodeHash(n->tuple.elems[i]); h *= 0x100000001b3ULL; }
    } else if (n->type == NARRLIT) {
        for (int i = 0; i < n->arrlit.count; i++) { h ^= TyperComputeNodeHash(n->arrlit.elems[i]); h *= 0x100000001b3ULL; }
    } else if (n->type == NCAST) {
        HASH_STR(n->cast.targettype); h ^= TyperComputeNodeHash(n->cast.expr);
    } else if (n->type == NREF || n->type == NMUTREF) {
        h ^= TyperComputeNodeHash(n->refnode.expr);
    } else if (n->type == NTERNARY) {
        h ^= TyperComputeNodeHash(n->ternary.cond) ^ TyperComputeNodeHash(n->ternary.tval) ^ TyperComputeNodeHash(n->ternary.fval);
    } else if (n->type == NMATCH) {
        h ^= TyperComputeNodeHash(n->match.expr);
        for (int i = 0; i < n->match.count; i++) {
            h ^= TyperComputeNodeHash(n->match.bodies ? n->match.bodies[i] : NULL);
        }
    } else if (n->type == NTRYCATCH) {
        h ^= TyperComputeNodeHash(n->trycatch.tryblock) ^ TyperComputeNodeHash(n->trycatch.catchblock);
    } else if (n->type == NRETURN || n->type == NEXPRSTMT) {
        h ^= TyperComputeNodeHash(n->single.expr);
        h *= 0x100000001b3ULL;
    }
    #undef HASH_BYTE
    #undef HASH_INT
    #undef HASH_STR
    return h;
}

static FnSigCache *TyperGetSigCache(Compiler *c, int create) {
    if (!c) return NULL;
    if (!c->sig_cache && create) {
        c->sig_cache = calloc(1, sizeof(FnSigCache));
    }
    return (FnSigCache *)c->sig_cache;
}

static void *TyperSigRealloc(Compiler *c, void *ptr, size_t sz) {
    FnSigCache *sc = c ? (FnSigCache *)c->sig_cache : NULL;
    if (sc && sc->alloc_fail_countdown > 0) {
        if (--sc->alloc_fail_countdown == 0) return NULL;
    }
    return realloc(ptr, sz);
}

static char *TyperSigStrDup(Compiler *c, const char *s) {
    if (!s) return NULL;
    FnSigCache *sc = c ? (FnSigCache *)c->sig_cache : NULL;
    if (sc && sc->alloc_fail_countdown > 0) {
        if (--sc->alloc_fail_countdown == 0) return NULL;
    }
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, s, len + 1);
    return copy;
}

void TyperSetSigAllocFailForTest(Compiler *c, int countdown) {
    FnSigCache *sc = TyperGetSigCache(c, countdown > 0);
    if (sc) sc->alloc_fail_countdown = countdown > 0 ? countdown : 0;
}

void TyperFreeDeps(char **deps, int count) {
    if (!deps) return;
    for (int i = 0; i < count; i++) free(deps[i]);
    free(deps);
}

int TyperDepAdd(TyperCtx *ctx, const char *dep_name) {
    if (!ctx || !ctx->collecting_deps || !dep_name) return 1;
    if (ctx->dep_failed) return 0;
    for (int d = 0; d < ctx->dep_count; d++) {
        if (ctx->current_deps[d] && strcmp(ctx->current_deps[d], dep_name) == 0) return 1;
    }
    if (ctx->dep_count >= ctx->dep_cap) {
        int ncap = ctx->dep_cap > 0 ? ctx->dep_cap * 2 : 32;
        char **nd = (char **)TyperSigRealloc(ctx->comp, ctx->current_deps,
                                              (size_t)ncap * sizeof(char *));
        if (!nd) {
            ctx->dep_failed = 1;
            return 0;
        }
        ctx->current_deps = nd;
        ctx->dep_cap = ncap;
    }
    char *copy = TyperSigStrDup(ctx->comp, dep_name);
    if (!copy) {
        ctx->dep_failed = 1;
        return 0;
    }
    ctx->current_deps[ctx->dep_count++] = copy;
    return 1;
}

static void TyperClearSigCache(FnSigCache *sc) {
    if (!sc) return;
    for (int i = 0; i < sc->count; i++) {
        free(sc->entries[i].name); sc->entries[i].name = NULL;
        free(sc->entries[i].param_types); sc->entries[i].param_types = NULL; sc->entries[i].param_count = 0;
        TyperFreeDeps(sc->entries[i].deps, sc->entries[i].dep_count);
        sc->entries[i].deps = NULL; sc->entries[i].dep_count = 0;
    }
    sc->count = 0;
}

void TyperFreeSigCache(Compiler *c) {
    if (!c || !c->sig_cache) return;
    FnSigCache *sc = (FnSigCache *)c->sig_cache;
    TyperClearSigCache(sc);
    free(sc->entries);
    free(sc);
    c->sig_cache = NULL;
}

FnSigEntry *TyperLookupSig(Compiler *c, const char *name) {
    FnSigCache *sc = TyperGetSigCache(c, 0);
    if (!sc || !name) return NULL;
    for (int i = 0; i < sc->count; i++) {
        if (sc->entries[i].name && strcmp(sc->entries[i].name, name) == 0) {
            return &sc->entries[i];
        }
    }
    return NULL;
}

void TyperInvalidateSig(Compiler *c, const char *name) {
    FnSigEntry *entry = TyperLookupSig(c, name);
    if (entry) entry->is_valid = 0;
}

int TyperStoreSig(Compiler *c, const char *name, uint64_t body_hash, SType *ret_type,
                  SType **param_types, int param_count, char **deps, int dep_count) {
    if (!c || !name) return 0;
    FnSigCache *sc = TyperGetSigCache(c, 1);
    if (!sc) return 0;
    FnSigEntry *entry = TyperLookupSig(c, name);
    int is_new = 0;
    if (!entry) {
        if (sc->count >= sc->cap) {
            int ncap = sc->cap > 0 ? sc->cap * 2 : 64;
            FnSigEntry *ne = (FnSigEntry *)TyperSigRealloc(c, sc->entries, (size_t)ncap * sizeof(FnSigEntry));
            if (!ne) return 0;
            memset(ne + sc->cap, 0, (size_t)(ncap - sc->cap) * sizeof(FnSigEntry));
            sc->entries = ne; sc->cap = ncap;
        }
        entry = &sc->entries[sc->count];
        memset(entry, 0, sizeof(*entry));
        is_new = 1;
    }
    entry->is_valid = 0;
    char *new_name = entry->name ? NULL : TyperSigStrDup(c, name);
    if (!entry->name && !new_name) return 0;
    int pc = (param_count > 0) ? param_count : 0;
    SType **np = NULL;
    if (pc > 0) {
        np = (SType **)TyperSigRealloc(c, NULL, (size_t)pc * sizeof(SType *));
        if (!np) { free(new_name); return 0; }
        for (int i = 0; i < pc; i++) np[i] = param_types ? param_types[i] : NULL;
    }
    int dc = (dep_count > 0 && deps) ? dep_count : 0;
    char **nd = NULL;
    if (dc > 0) {
        nd = (char **)TyperSigRealloc(c, NULL, (size_t)dc * sizeof(char *));
        if (!nd) { free(np); free(new_name); return 0; }
        memset(nd, 0, (size_t)dc * sizeof(char *));
        for (int i = 0; i < dc; i++) {
            if (!deps[i]) continue;
            nd[i] = TyperSigStrDup(c, deps[i]);
            if (!nd[i]) {
                TyperFreeDeps(nd, i);
                free(np); free(new_name);
                return 0;
            }
        }
    }
    if (is_new) sc->count++;
    if (new_name) { free(entry->name); entry->name = new_name; }
    free(entry->param_types);
    entry->param_types = np; entry->param_count = pc;
    TyperFreeDeps(entry->deps, entry->dep_count);
    entry->deps = nd; entry->dep_count = dc;
    entry->body_hash = body_hash; entry->ret_type = ret_type; entry->is_valid = 1;
    return 1;
}

int TyperIsSigValid(Compiler *c, FnSigEntry *sig) {
    if (!sig || !sig->is_valid) return 0;
    for (int i = 0; i < sig->dep_count; i++) {
        if (!sig->deps || !sig->deps[i]) return 0;
        FnSigEntry *dep = TyperLookupSig(c, sig->deps[i]);
        if (dep && !dep->is_valid) return 0;
    }
    return 1;
}

static int TyperWriteLenStr(FILE *f, const char *s) {
    uint32_t len = s ? (uint32_t)strlen(s) : 0;
    if (fwrite(&len, sizeof(uint32_t), 1, f) != 1) return 0;
    if (len > 0 && fwrite(s, 1, len, f) != len) return 0;
    return 1;
}

static char *TyperReadLenStr(FILE *f, uint32_t max_len) {
    uint32_t len = 0;
    if (fread(&len, sizeof(uint32_t), 1, f) != 1 || len > max_len) return NULL;
    char *s = (char *)malloc((size_t)len + 1);
    if (!s) return NULL;
    if (len > 0 && fread(s, 1, len, f) != len) { free(s); return NULL; }
    s[len] = '\0';
    return s;
}

void TyperSaveSigCache(Compiler *c, const char *cache_path) {
    FnSigCache *sc = TyperGetSigCache(c, 0);
    if (!cache_path || !sc || sc->count == 0) return;
    char dirbuf[512];
    strncpy(dirbuf, cache_path, sizeof(dirbuf) - 1);
    dirbuf[sizeof(dirbuf) - 1] = '\0';
    char *slash = strrchr(dirbuf, '/');
    if (!slash) slash = strrchr(dirbuf, '\\');
    if (slash) {
        *slash = '\0';
#ifdef _WIN32
        _mkdir(dirbuf);
#else
        mkdir(dirbuf, 0755);
#endif
    }
    FILE *f = fopen(cache_path, "wb");
    if (!f) return;
    const char magic[8] = "AKSIG2\0";
    int ok = (fwrite(magic, 1, 8, f) == 8);
    uint32_t count = (uint32_t)sc->count;
    ok = ok && (fwrite(&count, sizeof(uint32_t), 1, f) == 1);
    for (int i = 0; i < sc->count && ok; i++) {
        FnSigEntry *e = &sc->entries[i];
        ok = TyperWriteLenStr(f, e->name);
        ok = ok && (fwrite(&e->body_hash, sizeof(uint64_t), 1, f) == 1);
        int32_t pcount = e->param_count;
        ok = ok && (fwrite(&pcount, sizeof(int32_t), 1, f) == 1);
        for (int p = 0; p < e->param_count && ok; p++) {
            char tname[256] = {0};
            if (e->param_types && e->param_types[p]) StypeName(e->param_types[p], tname, sizeof(tname));
            ok = TyperWriteLenStr(f, tname);
        }
        char rname[256] = {0};
        if (e->ret_type) StypeName(e->ret_type, rname, sizeof(rname));
        ok = ok && TyperWriteLenStr(f, rname);
        int32_t dcount = e->dep_count;
        ok = ok && (fwrite(&dcount, sizeof(int32_t), 1, f) == 1);
        for (int d = 0; d < e->dep_count && ok; d++) {
            ok = TyperWriteLenStr(f, e->deps ? e->deps[d] : "");
        }
        int32_t valid = e->is_valid;
        ok = ok && (fwrite(&valid, sizeof(int32_t), 1, f) == 1);
    }
    fclose(f);
    if (!ok) remove(cache_path);
}

void TyperLoadSigCache(Compiler *c, const char *cache_path) {
    if (!c || !cache_path) return;
    FILE *f = fopen(cache_path, "rb");
    if (!f) return;
    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "AKSIG2\0", 8) != 0) {
        fclose(f); return;
    }
    uint32_t count = 0;
    if (fread(&count, sizeof(uint32_t), 1, f) != 1 || count > 16384) {
        fclose(f); return;
    }
    FnSigCache *sc = TyperGetSigCache(c, 1);
    if (!sc) { fclose(f); return; }
    TyperClearSigCache(sc);
    if (count > (uint32_t)sc->cap) {
        FnSigEntry *ne = (FnSigEntry *)realloc(sc->entries, (size_t)count * sizeof(FnSigEntry));
        if (!ne) { fclose(f); return; }
        memset(ne + sc->cap, 0, (size_t)((int)count - sc->cap) * sizeof(FnSigEntry));
        sc->entries = ne; sc->cap = (int)count;
    }
    for (uint32_t i = 0; i < count; i++) {
        FnSigEntry e;
        memset(&e, 0, sizeof(e));
        e.name = TyperReadLenStr(f, 1048576U);
        if (!e.name) break;
        if (fread(&e.body_hash, sizeof(uint64_t), 1, f) != 1) { free(e.name); break; }
        int32_t pcount = 0;
        if (fread(&pcount, sizeof(int32_t), 1, f) != 1 || pcount < 0 || pcount > 4096) {
            free(e.name); break;
        }
        e.param_count = pcount;
        if (pcount > 0) {
            e.param_types = (SType **)calloc((size_t)pcount, sizeof(SType *));
            if (!e.param_types) { free(e.name); break; }
            int p_ok = 1;
            for (int p = 0; p < pcount; p++) {
                char *tname = TyperReadLenStr(f, 65536U);
                if (!tname) { p_ok = 0; break; }
                e.param_types[p] = (tname[0] != '\0') ? TyperResolveName(c, tname) : NULL;
                free(tname);
            }
            if (!p_ok) { free(e.param_types); free(e.name); break; }
        }
        char *rname = TyperReadLenStr(f, 65536U);
        if (!rname) { free(e.param_types); free(e.name); break; }
        e.ret_type = (rname[0] != '\0') ? TyperResolveName(c, rname) : NULL;
        free(rname);
        int32_t dcount = 0;
        if (fread(&dcount, sizeof(int32_t), 1, f) != 1 || dcount < 0 || dcount > 65536) {
            free(e.param_types); free(e.name); break;
        }
        e.dep_count = dcount;
        int d_loaded = 0, d_ok = 1;
        if (dcount > 0) {
            e.deps = (char **)calloc((size_t)dcount, sizeof(char *));
            if (!e.deps) { free(e.param_types); free(e.name); break; }
            for (int d = 0; d < dcount; d++) {
                e.deps[d] = TyperReadLenStr(f, 1048576U);
                if (!e.deps[d]) { d_ok = 0; break; }
                d_loaded++;
            }
        }
        int32_t valid = 0;
        if (!d_ok || fread(&valid, sizeof(int32_t), 1, f) != 1) {
            TyperFreeDeps(e.deps, d_loaded); free(e.param_types); free(e.name); break;
        }
        e.is_valid = valid;
        sc->entries[sc->count++] = e;
    }
    fclose(f);
}
