// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "typer.h"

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
    SType *subs[512];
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

static void SetEnvSType(Compiler *c, SymbolEnv *env, const char *name, SType *stype, const char *raw_type) {
    if (!name) return;
    char buf[128];
    if (!stype) stype = raw_type ? StypeResolve(c, raw_type) : StypeInternGet(c, STYPE_UNKNOWN, "any");
    const char *tstr = (raw_type && raw_type[0]) ? raw_type : StypeName(stype, buf, sizeof(buf));
    if (stype && stype->kind == STYPE_STR && (!raw_type || !raw_type[0])) tstr = "string";
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            env->bindings[i].stype = stype;
            CompSafeCopy(env->bindings[i].typename, sizeof(env->bindings[i].typename), tstr);
            return;
        }
    }
    if (env->count >= env->cap) {
        env->cap = env->cap == 0 ? 8 : env->cap * 2;
        env->bindings = realloc(env->bindings, env->cap * sizeof(TypeBinding));
    }
    CompSafeCopy(env->bindings[env->count].name, sizeof(env->bindings[env->count].name), name);
    env->bindings[env->count].stype = stype;
    CompSafeCopy(env->bindings[env->count].typename, sizeof(env->bindings[env->count].typename), tstr);
    env->bindings[env->count].isconst = 0;
    env->bindings[env->count].ismoved = 0;
    env->count++;
}

static void SetEnvType(Compiler *c, SymbolEnv *env, const char *name, const char *type) {
    if (!type) type = "any";
    SetEnvSType(c, env, name, StypeResolve(c, type), type);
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
    if (!name) return;
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            env->bindings[i].isconst = isconst;
            return;
        }
    }
    SetEnvType(c, env, name, "any");
    env->bindings[env->count - 1].isconst = isconst;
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
    if (!name) return;
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            env->bindings[i].ismoved = ismoved;
            return;
        }
    }
    SetEnvType(c, env, name, "any");
    env->bindings[env->count - 1].ismoved = ismoved;
}

static void CopyEnvType(SymbolEnv *dest, SymbolEnv *src) {
    dest->count = src->count;
    dest->cap = src->count > 0 ? src->count : 8;
    dest->bindings = malloc(dest->cap * sizeof(TypeBinding));
    if (src->count > 0 && src->bindings) {
        memcpy(dest->bindings, src->bindings, src->count * sizeof(TypeBinding));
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

static void MergeEnvType(Compiler *c, SymbolEnv *dest, SymbolEnv *e1, SymbolEnv *e2) {
    for (int i = 0; i < e1->count; i++) {
        const char *name = e1->bindings[i].name;
        SType *st1 = e1->bindings[i].stype;
        SType *st2 = GetEnvSType(e2, name);
        if (st2) {
            SType *joined = StypeJoin(c, st1, st2);
            SetEnvSType(c, dest, name, joined, NULL);
            int binding_idx = dest->count - 1;
            dest->bindings[binding_idx].isconst = e1->bindings[i].isconst;
            int e2_idx = -1;
            for (int j = 0; j < e2->count; j++) {
                if (strcmp(e2->bindings[j].name, name) == 0) { e2_idx = j; break; }
            }
            if (e2_idx >= 0) {
                dest->bindings[binding_idx].ismoved = e1->bindings[i].ismoved || e2->bindings[e2_idx].ismoved;
            } else {
                dest->bindings[binding_idx].ismoved = e1->bindings[i].ismoved;
            }
        } else {
            SetEnvSType(c, dest, name, st1, e1->bindings[i].typename);
            int binding_idx = dest->count - 1;
            dest->bindings[binding_idx].isconst = e1->bindings[i].isconst;
            dest->bindings[binding_idx].ismoved = e1->bindings[i].ismoved;
        }
    }
    for (int i = 0; i < e2->count; i++) {
        const char *name = e2->bindings[i].name;
        if (!GetEnvSType(e1, name)) {
            SetEnvSType(c, dest, name, e2->bindings[i].stype, e2->bindings[i].typename);
            int binding_idx = dest->count - 1;
            dest->bindings[binding_idx].isconst = e2->bindings[i].isconst;
            dest->bindings[binding_idx].ismoved = e2->bindings[i].ismoved;
        }
    }
}

static SType *NewTypevarSType(Compiler *c, TypeContext *ctx, char *buf, size_t size) {
    char tmp[32];
    int id = (ctx->nextvar < 512) ? ctx->nextvar++ : 511;
    snprintf(tmp, sizeof(tmp), "$T%d", id);
    if (buf && size > 0) CompSafeCopy(buf, size, tmp);
    return StypeInternGet(c, STYPE_GENERIC, tmp);
}

static SType *ResolveSTypeVar(TypeContext *ctx, SType *t) {
    while (t && t->kind == STYPE_GENERIC && t->name[0] == '$' && t->name[1] == 'T') {
        int id = atoi(t->name + 2);
        if (id >= 0 && id < ctx->nextvar && ctx->subs[id] && ctx->subs[id] != t) {
            t = ctx->subs[id];
        } else {
            break;
        }
    }
    return t;
}

static int UnifySTypes(Compiler *c, TypeContext *ctx, SType *s1, SType *s2, const char *raw1, const char *raw2) {
    if (c && raw1 && raw2) {
        const char *r1 = CompResolveType(c, raw1);
        const char *r2 = CompResolveType(c, raw2);
        if ((r1 && strchr(r1, '{')) || (r2 && strchr(r2, '{'))) {
            return CompTypesCompatible(c, raw1, raw2);
        }
    }
    s1 = ResolveSTypeVar(ctx, s1 ? s1 : StypeResolve(c, raw1));
    s2 = ResolveSTypeVar(ctx, s2 ? s2 : StypeResolve(c, raw2));
    if (s1 && s2 && s1->kind == STYPE_ARRAY && s2->kind == STYPE_ARRAY) {
        return StypeIsCompatible(c, s1, s2);
    }
    if (StypeEquals(s1, s2)) return 1;
    if (s1 && s1->kind == STYPE_GENERIC && s1->name[0] == '$' && s1->name[1] == 'T') {
        int id = atoi(s1->name + 2);
        if (id >= 0 && id < 512) ctx->subs[id] = s2;
        return 1;
    }
    if (s2 && s2->kind == STYPE_GENERIC && s2->name[0] == '$' && s2->name[1] == 'T') {
        int id = atoi(s2->name + 2);
        if (id >= 0 && id < 512) ctx->subs[id] = s1;
        return 1;
    }
    if (StypeIsCompatible(c, s1, s2) || StypeIsCompatible(c, s2, s1)) return 1;
    if (raw1 && raw2 && (CompTypesCompatible(c, raw1, raw2) || CompTypesCompatible(c, raw2, raw1))) return 1;
    return 0;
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
        case NPROGRAM:
        case NBLOCK: {
            for (int i = 0; i < n->block.count; i++) {
                TypeCheckStmt(c, ctx, n->block.stmts[i], env);
            }
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            char ValKind[128] = "any";
            if (n->decl.init) {
                if (gBorrowCheckerEnabled && n->decl.init->type == NIDENT) {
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
                if (gBorrowCheckerEnabled && n->decl.init->type == NIDENT) {
                    if (CompIsNonPrimitiveType(ValKind) && !CompIsCopyTypeName(ValKind)) {
                        SetEnvMoved(c, env, n->decl.init->sval, 1);
                    }
                }
            }
            int isconst = n->decl.isconstflag;
            if (n->type == NVARDECL && gImmutableByDefault) {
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
                SetEnvSType(c, env, n->decl.name, dst, decltype);
                n->stype = dst;
            } else {
                SType *vst = (n->decl.init && n->decl.init->stype) ? n->decl.init->stype : StypeResolve(c, ValKind);
                SetEnvSType(c, env, n->decl.name, vst, ValKind);
                n->stype = vst;
            }
            SetEnvConst(c, env, n->decl.name, isconst);
            if (decltype && strchr(decltype, '{')) {
                CompChkRefConst(c, decltype, n->line, n->decl.init);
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
                SetEnvType(c, env, n->destructarr.names[i], etype);
            }
            break;
        }
        case NDESTRUCTOBJ: {
            char ValKind[128] = "any";
            NodeCheck(c, ctx, n->destructobj.value, env, ValKind, sizeof(ValKind));
            char cleantype[128];
            strncpy(cleantype, ValKind, sizeof(cleantype) - 1);
            cleantype[sizeof(cleantype) - 1] = '\0';
            char *brace = strchr(cleantype, '{');
            if (brace) *brace = '\0';
            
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
                SetEnvType(c, env, n->destructobj.aliases[i], etype);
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
            if (n->forn.cond) ApplyNarrowing(c, n->forn.cond, &forenv, 1);
            TypeCheckStmt(c, ctx, n->forn.body, &forenv);
            if (n->forn.post) TypeCheckStmt(c, ctx, n->forn.post, &forenv);
            MergeEnvType(c, env, &forenv, env);
            FreeEnv(&forenv);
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
            if (gBorrowCheckerEnabled && n->assign.value->type == NIDENT) {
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
                if (gBorrowCheckerEnabled && n->assign.value->type == NIDENT) {
                    if (CompIsNonPrimitiveType(ValKind) && !CompIsCopyTypeName(ValKind)) {
                        SetEnvMoved(c, env, n->assign.value->sval, 1);
                    }
                }
                SetEnvMoved(c, env, n->assign.target->sval, 0);
                const char *expectedtype = GetEnvType(env, n->assign.target->sval);
                if (expectedtype && strchr(expectedtype, '{')) {
                    CompChkRefConst(c, expectedtype, n->line, n->assign.value);
                }
                SetEnvSType(c, env, n->assign.target->sval, n->assign.value ? n->assign.value->stype : StypeResolve(c, ValKind), ValKind);
            } else if (n->assign.target->type == NMEMBER) {
                char objtype[128] = "any";
                NodeCheck(c, ctx, n->assign.target->member.obj, env, objtype, sizeof(objtype));
                char cleantype[128];
                strncpy(cleantype, objtype, sizeof(cleantype) - 1);
                cleantype[sizeof(cleantype) - 1] = '\0';
                char *brace = strchr(cleantype, '{');
                if (brace) *brace = '\0';
                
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
                                        if (gStrictTypes) {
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
                        if (gStrictTypes) {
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
        strncpy(outtype, "void", outsize);
        return;
    }
    switch (n->type) {
        case NINT:   n->stype = StypeInternGet(c, STYPE_INT, "int");     strncpy(outtype, "int", outsize); break;
        case NFLOAT: n->stype = StypeInternGet(c, STYPE_FLOAT, "float"); strncpy(outtype, "float", outsize); break;
        case NSTR:   n->stype = StypeInternGet(c, STYPE_STR, "str");     strncpy(outtype, "string", outsize); break;
        case NBOOL:  n->stype = StypeInternGet(c, STYPE_BOOL, "bool");   strncpy(outtype, "bool", outsize); break;
        case NNULL:  n->stype = StypeInternGet(c, STYPE_UNKNOWN, "null"); strncpy(outtype, "null", outsize); break;
        case NARRLIT: {
            char elemtype[128] = "any";
            SType *est = StypeInternGet(c, STYPE_UNKNOWN, "any");
            if (n->arrlit.count > 0) {
                NodeCheck(c, ctx, n->arrlit.elems[0], env, elemtype, sizeof(elemtype));
                if (n->arrlit.elems[0]->stype) est = n->arrlit.elems[0]->stype;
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
        case NMAPLIT: n->stype = StypeResolve(c, "Object"); strncpy(outtype, "Object", outsize); break;
        case NIDENT: {
            if (!n->sval) {
                n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
                strncpy(outtype, "any", outsize);
                break;
            }
            if (gBorrowCheckerEnabled) {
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
                strncpy(outtype, t, outsize);
            } else {
                int slot = CompResolveLocal(c, n->sval);
                if (slot >= 0 && c->current && slot < c->current->localcount) {
                    const char *tname = c->current->locals[slot].typename;
                    n->stype = StypeResolve(c, tname ? tname : "any");
                    strncpy(outtype, tname ? tname : "any", outsize);
                } else {
                    int fnid = CompResolveGlobal(c, n->sval, n->line);
                    if (fnid >= 0) {
                        n->stype = StypeResolve(c, "fn");
                        strncpy(outtype, "fn", outsize);
                    } else {
                        SType *tv = NewTypevarSType(c, ctx, outtype, outsize);
                        SetEnvSType(c, env, n->sval, tv, outtype);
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
                strncpy(outtype, astarget, outsize);
            } else if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "<") == 0 ||
                strcmp(op, ">") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0 ||
                strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                n->stype = StypeInternGet(c, STYPE_BOOL, "bool");
                strncpy(outtype, "bool", outsize);
            } else {
                UnifySTypes(c, ctx, lst, rst, lt, rt);
                if (strcmp(op, "+") == 0 && ((lst && lst->kind == STYPE_STR) || (rst && rst->kind == STYPE_STR))) {
                    n->stype = StypeInternGet(c, STYPE_STR, "str");
                    strncpy(outtype, "string", outsize);
                } else if ((lst && lst->kind == STYPE_FLOAT) || (rst && rst->kind == STYPE_FLOAT)) {
                    n->stype = StypeInternGet(c, STYPE_FLOAT, "float");
                    strncpy(outtype, "float", outsize);
                } else {
                    n->stype = StypeInternGet(c, STYPE_INT, "int");
                    strncpy(outtype, "int", outsize);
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
                        if (ptype && strchr(ptype, '{')) {
                            CompChkRefConst(c, ptype, n->line, n->call.args[i]);
                        }
                    }
                    if (fn->rettype[0] != '\0') {
                        n->stype = StypeResolve(c, fn->rettype);
                        strncpy(outtype, fn->rettype, outsize);
                    } else {
                        n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
                        strncpy(outtype, "any", outsize);
                    }
                    break;
                }
            }
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            strncpy(outtype, "any", outsize);
            break;
        }
        case NMEMBER: {
            char objtype[128] = "";
            NodeCheck(c, ctx, n->member.obj, env, objtype, sizeof(objtype));
            char cleantype[128];
            strncpy(cleantype, objtype, sizeof(cleantype) - 1);
            cleantype[sizeof(cleantype) - 1] = '\0';
            char *brace = strchr(cleantype, '{');
            if (brace) *brace = '\0';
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
            strncpy(outtype, "any", outsize);
            break;
        }
        case NNEW: {
            const char *objname = n->newobj.name ? n->newobj.name : "Object";
            n->stype = StypeResolve(c, objname);
            strncpy(outtype, objname, outsize);
            break;
        }
        case NPRINT: {
            char dummy[128];
            NodeCheck(c, ctx, n->single.expr, env, dummy, sizeof(dummy));
            n->stype = StypeInternGet(c, STYPE_VOID, "void");
            strncpy(outtype, "void", outsize);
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
                strncpy(outtype, "any", outsize);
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
        default:
            n->stype = StypeInternGet(c, STYPE_UNKNOWN, "any");
            strncpy(outtype, "any", outsize);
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
    c->is_type_checking_pass = 0;
}
