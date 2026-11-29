// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"

typedef struct {
    char name[128];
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
    char *subs[512];
    int nextvar;
} TypeContext;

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

static void SetEnvType(SymbolEnv *env, const char *name, const char *type) {
    if (!name) return;
    if (!type) type = "any";
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            CompSafeCopy(env->bindings[i].typename, sizeof(env->bindings[i].typename), type);
            return;
        }
    }
    if (env->count >= env->cap) {
        env->cap = env->cap == 0 ? 8 : env->cap * 2;
        env->bindings = realloc(env->bindings, env->cap * sizeof(TypeBinding));
    }
    CompSafeCopy(env->bindings[env->count].name, sizeof(env->bindings[env->count].name), name);
    CompSafeCopy(env->bindings[env->count].typename, sizeof(env->bindings[env->count].typename), type);
    env->bindings[env->count].isconst = 0;
    env->bindings[env->count].ismoved = 0;
    env->count++;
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

static void SetEnvConst(SymbolEnv *env, const char *name, int isconst) {
    if (!name) return;
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            env->bindings[i].isconst = isconst;
            return;
        }
    }
    SetEnvType(env, name, "any");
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

static void SetEnvMoved(SymbolEnv *env, const char *name, int ismoved) {
    if (!name) return;
    for (int i = 0; i < env->count; i++) {
        if (env->bindings[i].name[0] && strcmp(env->bindings[i].name, name) == 0) {
            env->bindings[i].ismoved = ismoved;
            return;
        }
    }
    SetEnvType(env, name, "any");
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

static void MakeUnion(char *dest, const char *t1, const char *t2, size_t destsize) {
    if (!t1) t1 = "any";
    if (!t2) t2 = "any";
    if (strcmp(t1, t2) == 0) {
        snprintf(dest, destsize, "%s", t1);
    } else if (strcmp(t1, "any") == 0 || strcmp(t2, "any") == 0) {
        snprintf(dest, destsize, "any");
    } else {
        snprintf(dest, destsize, "%s|%s", t1, t2);
    }
}

static void MergeEnvType(SymbolEnv *dest, SymbolEnv *e1, SymbolEnv *e2) {
    for (int i = 0; i < e1->count; i++) {
        const char *name = e1->bindings[i].name;
        const char *t1 = e1->bindings[i].typename;
        const char *t2 = GetEnvType(e2, name);
        if (t2) {
            char u[128];
            MakeUnion(u, t1, t2, sizeof(u));
            SetEnvType(dest, name, u);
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
            SetEnvType(dest, name, t1);
            int binding_idx = dest->count - 1;
            dest->bindings[binding_idx].isconst = e1->bindings[i].isconst;
            dest->bindings[binding_idx].ismoved = e1->bindings[i].ismoved;
        }
    }
    for (int i = 0; i < e2->count; i++) {
        const char *name = e2->bindings[i].name;
        if (!GetEnvType(e1, name)) {
            SetEnvType(dest, name, e2->bindings[i].typename);
            int binding_idx = dest->count - 1;
            dest->bindings[binding_idx].isconst = e2->bindings[i].isconst;
            dest->bindings[binding_idx].ismoved = e2->bindings[i].ismoved;
        }
    }
}

static void NewTypevar(TypeContext *ctx, char *buf, size_t size) {
    snprintf(buf, size, "$T%d", ctx->nextvar++);
}

static const char *Resolve(TypeContext *ctx, const char *type) {
    while (type && type[0] == '$') {
        int id = atoi(type + 2);
        if (id >= 0 && id < ctx->nextvar && ctx->subs[id]) {
            type = ctx->subs[id];
        } else {
            break;
        }
    }
    return type;
}

static int Unify(Compiler *c, TypeContext *ctx, const char *t1, const char *t2) {
    t1 = Resolve(ctx, t1);
    t2 = Resolve(ctx, t2);
    if (strcmp(t1, t2) == 0) return 1;
    
    if (t1[0] == '$') {
        int id = atoi(t1 + 2);
        ctx->subs[id] = strdup(t2);
        return 1;
    }
    if (t2[0] == '$') {
        int id = atoi(t2 + 2);
        ctx->subs[id] = strdup(t1);
        return 1;
    }
    
    if (strcmp(t1, "any") == 0 || strcmp(t2, "any") == 0) return 1;
    if (strcmp(t1, "null") == 0 || strcmp(t2, "null") == 0) return 1;
    /* Sized integer/float aliases are compatible with each other */
    if (strcmp(CompCanonicalPrimitiveType(t1), CompCanonicalPrimitiveType(t2)) == 0) return 1;

    if ((!strcmp(t1, "f32x4") || !strcmp(t1, "f64x2") || !strcmp(t1, "i32x8") || !strcmp(t1, "i64x4") || !strcmp(t1, "v128")) &&
        (!strcmp(t2, "array") || t2[0] == '[' || !strncmp(t2, "Array", 5))) return 1;
    if ((!strcmp(t2, "f32x4") || !strcmp(t2, "f64x2") || !strcmp(t2, "i32x8") || !strcmp(t2, "i64x4") || !strcmp(t2, "v128")) &&
        (!strcmp(t1, "array") || t1[0] == '[' || !strncmp(t1, "Array", 5))) return 1;

    if ((t1[0] == '[' || !strncmp(t1, "Array<", 6) || !strncmp(t1, "Array <", 7) || !strcmp(t1, "array")) &&
        (t2[0] == '[' || !strncmp(t2, "Array<", 6) || !strncmp(t2, "Array <", 7) || !strcmp(t2, "array"))) {
        int s1 = -1, s2 = -1;
        const char *c1 = strchr(t1, ','); if (!c1) c1 = strchr(t1, ';');
        if (c1) s1 = atoi(c1 + 1);
        const char *c2 = strchr(t2, ','); if (!c2) c2 = strchr(t2, ';');
        if (c2) s2 = atoi(c2 + 1);
        if (s1 > 0 && s2 > 0 && s1 != s2) return 0;
        return 1;
    }
    
    if (CompTypesCompatible(c, t1, t2) || CompTypesCompatible(c, t2, t1)) return 1;
    
    return 0;
}

static void ApplyNarrowing(Compiler *c, Node *cond, SymbolEnv *env, int istrue) {
    if (!cond) return;
    if (cond->type == NBINOP) {
        const char *op = cond->binop.op;
        Node *left = cond->binop.left;
        Node *right = cond->binop.right;
        
        if ((strcmp(op, "!=") == 0 && istrue) || (strcmp(op, "==") == 0 && !istrue)) {
            if (left->type == NIDENT && right->type == NNULL) {
                const char *curr = GetEnvType(env, left->sval);
                if (curr) {
                    char narrow[128];
                    if (strcmp(curr, "any") == 0) {
                        // keep any
                    } else {
                        const char *p = strstr(curr, "|null");
                        if (p) {
                            int len = (int)(p - curr);
                            strncpy(narrow, curr, len);
                            narrow[len] = '\0';
                            SetEnvType(env, left->sval, narrow);
                        }
                    }
                }
            }
        }
        if ((strcmp(op, "==") == 0 && istrue) || (strcmp(op, "!=") == 0 && !istrue)) {
            if (left->type == NIDENT && right->type == NNULL) {
                SetEnvType(env, left->sval, "null");
            }
        }
        if (strcmp(op, "==") == 0 && istrue) {
            if (left->type == NCALL && left->call.callee->type == NIDENT &&
                strcmp(left->call.callee->sval, "type") == 0 && left->call.argc == 1 &&
                left->call.args[0]->type == NIDENT && right->type == NSTR) {
                SetEnvType(env, left->call.args[0]->sval, right->sval);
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
            char merged[256];
            MakeUnion(merged, outtype, ValKind, sizeof(merged));
            strncpy(outtype, merged, outsize - 1);
            outtype[outsize - 1] = '\0';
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
                SetEnvType(env, n->decl.name, decltype);
            } else {
                SetEnvType(env, n->decl.name, ValKind);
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
                        SetEnvMoved(env, n->decl.init->sval, 1);
                    }
                }
            }
            int isconst = n->decl.isconstflag;
            if (n->type == NVARDECL && gImmutableByDefault) {
                isconst = 1;
            }
            const char *decltype = n->decl.tname;
            if (decltype && decltype[0] != '\0' && strcmp(decltype, "any") != 0) {
                if (!Unify(c, ctx, decltype, ValKind)) {
                    char msg[512];
                    snprintf(msg, sizeof(msg), "TypeError: declared type '%s' not compatible with value type '%s'", decltype, ValKind);
                    CompError(c, n->line, msg);
                }
                SetEnvType(env, n->decl.name, decltype);
            } else {
                SetEnvType(env, n->decl.name, ValKind);
            }
            SetEnvConst(env, n->decl.name, isconst);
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
                SetEnvType(env, n->destructarr.names[i], etype);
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
                SetEnvType(env, n->destructobj.aliases[i], etype);
            }
            break;
        }
        case NFNDECL: {
            SymbolEnv fnenv;
            memset(&fnenv, 0, sizeof(fnenv));
            for (int i = 0; i < n->fn.pc; i++) {
                const char *ptype = n->fn.ptypes[i];
                if (!ptype || ptype[0] == '\0') ptype = "any";
                SetEnvType(&fnenv, n->fn.pnames[i], ptype);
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
                MergeEnvType(env, &thenenv, &elseenv);
            } else {
                MergeEnvType(env, &thenenv, env);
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
            MergeEnvType(env, &loopenv, env);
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
            MergeEnvType(env, &forenv, env);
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
                SetEnvType(&catchenv, n->trycatch.errvar, "string");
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
                        SetEnvMoved(env, n->assign.value->sval, 1);
                    }
                }
                SetEnvMoved(env, n->assign.target->sval, 0);
                const char *expectedtype = GetEnvType(env, n->assign.target->sval);
                if (expectedtype && strchr(expectedtype, '{')) {
                    CompChkRefConst(c, expectedtype, n->line, n->assign.value);
                }
                SetEnvType(env, n->assign.target->sval, ValKind);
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
        case NINT: strncpy(outtype, "int", outsize); break;
        case NFLOAT: strncpy(outtype, "float", outsize); break;
        case NSTR: strncpy(outtype, "string", outsize); break;
        case NBOOL: strncpy(outtype, "bool", outsize); break;
        case NNULL: strncpy(outtype, "null", outsize); break;
        case NARRLIT: {
            char elemtype[128] = "any";
            if (n->arrlit.count > 0) {
                NodeCheck(c, ctx, n->arrlit.elems[0], env, elemtype, sizeof(elemtype));
            }
            snprintf(outtype, outsize, "Array<%s,%d>", elemtype, n->arrlit.count);
            break;
        }
        case NTUPLE: {
            char buf[512] = "(";
            int len = 1;
            for (int i = 0; i < n->tuple.count; i++) {
                if (i > 0) {
                    if (len + 1 < (int)sizeof(buf)) {
                        strcat(buf, ",");
                        len++;
                    }
                }
                char etype[128] = "";
                NodeCheck(c, ctx, n->tuple.elems[i], env, etype, sizeof(etype));
                if (len < (int)sizeof(buf) - 1) {
                    strncat(buf, etype, sizeof(buf) - len - 1);
                    len = (int)strlen(buf);
                }
            }
            if (len + 1 < (int)sizeof(buf)) {
                strcat(buf, ")");
            }
            CompSafeCopy(outtype, outsize, buf);
            break;
        }
        case NMAPLIT: strncpy(outtype, "Object", outsize); break;
        case NIDENT: {
            if (!n->sval) {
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
            const char *t = GetEnvType(env, n->sval);
            if (t) {
                strncpy(outtype, t, outsize);
            } else {
                int slot = CompResolveLocal(c, n->sval);
                if (slot >= 0 && c->current && slot < c->current->localcount) {
                    const char *tname = c->current->locals[slot].typename;
                    strncpy(outtype, tname ? tname : "any", outsize);
                } else {
                    int fnid = CompResolveGlobal(c, n->sval, n->line);
                    if (fnid >= 0) {
                        strncpy(outtype, "fn", outsize);
                    } else {
                        NewTypevar(ctx, outtype, outsize);
                        SetEnvType(env, n->sval, outtype);
                    }
                }
            }
            break;
        }
        case NBINOP: {
            char lt[128] = "", rt[128] = "";
            NodeCheck(c, ctx, n->binop.left, env, lt, sizeof(lt));
            NodeCheck(c, ctx, n->binop.right, env, rt, sizeof(rt));
            
            const char *op = n->binop.op ? n->binop.op : "+";
            if (strcmp(op, "as") == 0) {
                const char *astarget = (n->binop.right && n->binop.right->sval) ? n->binop.right->sval : "any";
                strncpy(outtype, astarget, outsize);
            } else if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 || strcmp(op, "<") == 0 ||
                strcmp(op, ">") == 0 || strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0 ||
                strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                strncpy(outtype, "bool", outsize);
            } else {
                Unify(c, ctx, lt, rt);
                if (strcmp(op, "+") == 0 && (strcmp(lt, "string") == 0 || strcmp(rt, "string") == 0)) {
                    strncpy(outtype, "string", outsize);
                } else if (strcmp(lt, "float") == 0 || strcmp(rt, "float") == 0) {
                    strncpy(outtype, "float", outsize);
                } else {
                    strncpy(outtype, "int", outsize);
                }
            }
            break;
        }
        case NUNOP: {
            NodeCheck(c, ctx, n->unop.operand, env, outtype, outsize);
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
                        strncpy(outtype, fn->rettype, outsize);
                    } else {
                        strncpy(outtype, "any", outsize);
                    }
                    break;
                }
            }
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
                            CompSafeCopy(outtype, outsize, ft);
                            return;
                        }
                    }
                }
            }
            strncpy(outtype, "any", outsize);
            break;
        }
        case NNEW: {
            const char *objname = n->newobj.name ? n->newobj.name : "Object";
            strncpy(outtype, objname, outsize);
            break;
        }
        case NPRINT: {
            char dummy[128];
            NodeCheck(c, ctx, n->single.expr, env, dummy, sizeof(dummy));
            strncpy(outtype, "void", outsize);
            break;
        }
        case NINDEX: {
            char arrtype[128] = "";
            char idxtype[128] = "";
            NodeCheck(c, ctx, n->index.arr, env, arrtype, sizeof(arrtype));
            NodeCheck(c, ctx, n->index.idx, env, idxtype, sizeof(idxtype));
            strncpy(outtype, "any", outsize);
            break;
        }
        case NTERNARY: {
            char condt[128], tt[128], ft[128];
            NodeCheck(c, ctx, n->ternary.cond, env, condt, sizeof(condt));
            NodeCheck(c, ctx, n->ternary.tval, env, tt, sizeof(tt));
            NodeCheck(c, ctx, n->ternary.fval, env, ft, sizeof(ft));
            Unify(c, ctx, tt, ft);
            strncpy(outtype, tt, outsize);
            break;
        }
        default:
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
    for (int i = 0; i < ctx.nextvar; i++) {
        if (ctx.subs[i]) free(ctx.subs[i]);
    }
    FreeEnv(&env);
    c->is_type_checking_pass = 0;
}
