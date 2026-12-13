// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Bidirectional Hindley-Milner type inference for static mode.
//
// Design:
//  - Two-pass: first pre-register all top-level fn/struct/enum signatures,
//    then infer expression types bottom-up with top-down checking.
//  - Unification with occurs-check prevents infinite types.
//  - Monomorphization: each generic fn is instantiated per concrete call-site.
//    Instantiations are cached in Compiler.mono_cache to avoid duplication.
//  - Const folding: const fn with literal arguments are evaluated at compile time.
//
#include "typer.h"
#include "compiler_internal.h"
#include "compiler.h"
#include "ast.h"
#include "parser.h"
#include "diagnostic.h"
#include "pkg.h"
#include "bind.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

/* Primitive SType singletons (allocated via StypeInternGet per Compiler) */

/* SType intern table */

unsigned int TyperHashSType(STypeKind kind, const char *name) {
    unsigned int h = (unsigned int)kind * 2654435761u;
    if (name) {
        for (const char *p = name; *p; p++) h = h * 31 + (unsigned char)*p;
    }
    return h % STYPE_INTERN_BUCKETS;
}
#define StypeHash TyperHashSType

SType *TyperAllocSType(Compiler *c, STypeKind kind) {
    SType *t = (SType*)calloc(1, sizeof(SType));
    if (!t) return NULL;
    t->kind = kind;
    if (c) {
        t->next_intern = c->all_stypes;
        c->all_stypes = t;
    }
    return t;
}
#define StypeAlloc TyperAllocSType

SType *StypeInternGet(Compiler *c, STypeKind kind, const char *name) {
    if (!c) return NULL;
    const char *sname = name ? name : "";
    unsigned int idx = StypeHash(kind, sname);
    for (SType *t = c->stype_intern[idx]; t; t = t->next_bucket) {
        if (t->kind == kind && strcmp(t->name, sname) == 0) return t;
    }
    SType *t = StypeAlloc(c, kind);
    if (!t) return NULL;
    strncpy(t->name, sname, sizeof(t->name) - 1);
    if (kind == STYPE_INT || kind == STYPE_FLOAT || kind == STYPE_BOOL) t->is_copy = 1;
    t->next_bucket = c->stype_intern[idx];  /* push at bucket head */
    c->stype_intern[idx] = t;
    return t;
}

/* Incremental Signature Cache */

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

static void TyperClearSigCache(FnSigCache *sc) {
    if (!sc) return;
    for (int i = 0; i < sc->count; i++) {
        free(sc->entries[i].param_types); sc->entries[i].param_types = NULL; sc->entries[i].param_count = 0;
        free(sc->entries[i].deps); sc->entries[i].deps = NULL; sc->entries[i].dep_count = 0;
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
        if (strcmp(sc->entries[i].name, name) == 0) {
            return &sc->entries[i];
        }
    }
    return NULL;
}

void TyperStoreSig(Compiler *c, const char *name, uint64_t body_hash, SType *ret_type,
                   SType **param_types, int param_count, char (*deps)[128], int dep_count) {
    if (!c || !name) return;
    FnSigCache *sc = TyperGetSigCache(c, 1);
    if (!sc) return;
    FnSigEntry *entry = TyperLookupSig(c, name);
    if (!entry) {
        if (sc->count >= sc->cap) {
            int ncap = sc->cap > 0 ? sc->cap * 2 : 64;
            FnSigEntry *ne = (FnSigEntry *)realloc(sc->entries, (size_t)ncap * sizeof(FnSigEntry));
            if (!ne) return;
            memset(ne + sc->cap, 0, (size_t)(ncap - sc->cap) * sizeof(FnSigEntry));
            sc->entries = ne; sc->cap = ncap;
        }
        entry = &sc->entries[sc->count++];
        memset(entry, 0, sizeof(*entry));
    }
    int pc = (param_count > 0) ? param_count : 0;
    SType **np = NULL;
    if (pc > 0) {
        np = (SType **)realloc(entry->param_types, (size_t)pc * sizeof(SType *));
        if (!np) return;
        for (int i = 0; i < pc; i++) np[i] = param_types ? param_types[i] : NULL;
    } else { free(entry->param_types); }
    entry->param_types = np; entry->param_count = pc;
    int dc = (dep_count > 0 && deps) ? dep_count : 0;
    char (*nd)[128] = NULL;
    if (dc > 0) {
        nd = (char (*)[128])realloc(entry->deps, (size_t)dc * sizeof(*entry->deps));
        if (!nd) return;
        for (int i = 0; i < dc; i++) {
            strncpy(nd[i], deps[i], 127); nd[i][127] = '\0';
        }
    } else { free(entry->deps); }
    entry->deps = nd; entry->dep_count = dc;
    strncpy(entry->name, name, sizeof(entry->name) - 1);
    entry->name[sizeof(entry->name) - 1] = '\0';
    entry->body_hash = body_hash; entry->ret_type = ret_type; entry->is_valid = 1;
}

int TyperIsSigValid(Compiler *c, FnSigEntry *sig) {
    if (!sig || !sig->is_valid) return 0;
    for (int i = 0; i < sig->dep_count; i++) {
        FnSigEntry *dep = TyperLookupSig(c, sig->deps[i]);
        if (dep && !dep->is_valid) return 0;
    }
    return 1;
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
    const char magic[8] = "AKSIG1\0";
    fwrite(magic, 1, 8, f);
    uint32_t count = (uint32_t)sc->count;
    fwrite(&count, sizeof(uint32_t), 1, f);
    for (int i = 0; i < sc->count; i++) {
        FnSigEntry *e = &sc->entries[i];
        fwrite(e->name, 1, 128, f);
        fwrite(&e->body_hash, sizeof(uint64_t), 1, f);
        int32_t pcount = e->param_count;
        fwrite(&pcount, sizeof(int32_t), 1, f);
        for (int p = 0; p < e->param_count; p++) {
            char tname[64] = {0};
            if (e->param_types && e->param_types[p]) StypeName(e->param_types[p], tname, sizeof(tname));
            fwrite(tname, 1, 64, f);
        }
        char rname[64] = {0};
        if (e->ret_type) StypeName(e->ret_type, rname, sizeof(rname));
        fwrite(rname, 1, 64, f);
        int32_t dcount = e->dep_count;
        fwrite(&dcount, sizeof(int32_t), 1, f);
        for (int d = 0; d < e->dep_count; d++) fwrite(e->deps[d], 1, 128, f);
        int32_t valid = e->is_valid;
        fwrite(&valid, sizeof(int32_t), 1, f);
    }
    fclose(f);
}

void TyperLoadSigCache(Compiler *c, const char *cache_path) {
    if (!c || !cache_path) return;
    FILE *f = fopen(cache_path, "rb");
    if (!f) return;
    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "AKSIG1\0", 8) != 0) {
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
        sc->entries = ne;
        sc->cap = (int)count;
    }
    for (uint32_t i = 0; i < count; i++) {
        FnSigEntry e;
        memset(&e, 0, sizeof(e));
        if (fread(e.name, 1, 128, f) != 128) break;
        e.name[127] = '\0';
        if (fread(&e.body_hash, sizeof(uint64_t), 1, f) != 1) break;
        int32_t pcount = 0;
        if (fread(&pcount, sizeof(int32_t), 1, f) != 1 || pcount < 0 || pcount > 1024) break;
        e.param_count = pcount;
        if (pcount > 0) {
            e.param_types = (SType **)calloc((size_t)pcount, sizeof(SType *));
            if (!e.param_types) break;
            int p_ok = 1;
            for (int p = 0; p < pcount; p++) {
                char tname[64] = {0};
                if (fread(tname, 1, 64, f) != 64) { p_ok = 0; break; }
                tname[63] = '\0';
                e.param_types[p] = (tname[0] != '\0') ? TyperResolveName(c, tname) : NULL;
            }
            if (!p_ok) { free(e.param_types); break; }
        }
        char rname[64] = {0};
        if (fread(rname, 1, 64, f) != 64) { free(e.param_types); break; }
        rname[63] = '\0';
        e.ret_type = (rname[0] != '\0') ? TyperResolveName(c, rname) : NULL;
        int32_t dcount = 0;
        if (fread(&dcount, sizeof(int32_t), 1, f) != 1 || dcount < 0 || dcount > 16384) {
            free(e.param_types); break;
        }
        e.dep_count = dcount;
        if (dcount > 0) {
            e.deps = (char (*)[128])calloc((size_t)dcount, sizeof(*e.deps));
            if (!e.deps) { free(e.param_types); break; }
        }
        int d_ok = 1;
        for (int d = 0; d < dcount; d++) {
            if (fread(e.deps[d], 1, 128, f) != 128) { d_ok = 0; break; }
            e.deps[d][127] = '\0';
        }
        int32_t valid = 0;
        if (!d_ok || fread(&valid, sizeof(int32_t), 1, f) != 1) {
            free(e.deps); free(e.param_types); break;
        }
        e.is_valid = valid;
        sc->entries[sc->count++] = e;
    }
    fclose(f);
}

SType *StypeMakeArray(Compiler *c, SType *elem, int len) {
    char name[128];
    char elemname[64];
    StypeName(elem, elemname, sizeof(elemname));
    snprintf(name, sizeof(name), "[%s;%d]", elemname, len);
    SType *t = StypeAlloc(c, STYPE_ARRAY);
    t->inner = elem; t->array_len = len;
    snprintf(t->name, sizeof(t->name), "%.127s", name);
    return t;
}

SType *StypeMakeRef(Compiler *c, SType *inner, int is_mut) {
    SType *t = StypeAlloc(c, is_mut ? STYPE_MUTREF : STYPE_REF);
    t->inner = inner;
    char iname[64]; StypeName(inner, iname, sizeof(iname));
    snprintf(t->name, sizeof(t->name), is_mut ? "&mut %s" : "&%s", iname);
    return t;
}

static SType *StypeMakePtr(Compiler *c, SType *inner, int is_mut) {
    SType *t = StypeAlloc(c, STYPE_PTR);
    t->inner = inner;
    char iname[64]; StypeName(inner, iname, sizeof(iname));
    snprintf(t->name, sizeof(t->name), is_mut ? "*mut %s" : "*const %s", iname);
    return t;
}

SType *StypeMakeFn(Compiler *c, SType **params, int pc, SType *ret) {
    SType *t = StypeAlloc(c, STYPE_FN);
    if (!t) return NULL;
    t->params = (pc > 0 && params) ? (SType**)malloc((size_t)pc * sizeof(SType*)) : NULL;
    if (pc > 0 && params && t->params) memcpy(t->params, params, (size_t)pc * sizeof(SType*));
    t->param_count = (pc > 0 && params && t->params) ? pc : 0;
    t->ret = ret;
    char fnm[128] = "fn(";
    for (int i = 0; i < t->param_count; i++) {
        char pnm[32];
        StypeName(t->params[i], pnm, sizeof(pnm));
        if (i > 0) CompSafeCat(fnm, sizeof(fnm), ",");
        CompSafeCat(fnm, sizeof(fnm), pnm);
    }
    CompSafeCat(fnm, sizeof(fnm), ")->");
    char rnm[32];
    StypeName(ret, rnm, sizeof(rnm));
    CompSafeCat(fnm, sizeof(fnm), ret ? rnm : "void");
    CompSafeCopy(t->name, sizeof(t->name), fnm);
    return t;
}

SType *StypeMakeTuple(Compiler *c, SType **elems, int count) {
    SType *t = StypeAlloc(c, STYPE_TUPLE);
    if (!t) return NULL;
    t->params = (SType**)malloc((size_t)(count > 0 ? count : 1) * sizeof(SType*));
    if (!t->params) { t->param_count = 0; CompSafeCopy(t->name, sizeof(t->name), "()"); return t; }
    if (count > 0 && elems) memcpy(t->params, elems, (size_t)count * sizeof(SType*));
    t->param_count = count;
    char tname[128] = "(";
    for (int i = 0; i < count; i++) {
        char ename[48];
        StypeName(elems[i], ename, sizeof(ename));
        if (i > 0) strncat(tname, ",", sizeof(tname) - strlen(tname) - 1);
        strncat(tname, ename, sizeof(tname) - strlen(tname) - 1);
    }
    strncat(tname, ")", sizeof(tname) - strlen(tname) - 1);
    snprintf(t->name, sizeof(t->name), "%s", tname);
    return t;
}

SType *StypeMakeOption(Compiler *c, SType *inner) {
    SType *t = StypeAlloc(c, STYPE_OPTION);
    t->inner = inner;
    char iname[64]; StypeName(inner, iname, sizeof(iname));
    snprintf(t->name, sizeof(t->name), "Option<%s>", iname);
    return t;
}

SType *StypeMakeResult(Compiler *c, SType *ok, SType *err) {
    SType *t = StypeAlloc(c, STYPE_RESULT);
    t->inner = ok; t->inner2 = err;
    char ok_name[64], err_name[64];
    StypeName(ok, ok_name, sizeof(ok_name));
    StypeName(err, err_name, sizeof(err_name));
    snprintf(t->name, sizeof(t->name), "Result<%.55s,%.55s>", ok_name, err_name);
    return t;
}

int StypeIsCopy(SType *t) {
    if (!t) return 0;
    return t->is_copy;
}

int StypeEquals(SType *a, SType *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (a->kind != b->kind) return 0;
    if (a->kind == STYPE_INT || a->kind == STYPE_FLOAT || a->kind == STYPE_BOOL ||
        a->kind == STYPE_STR || a->kind == STYPE_VOID || a->kind == STYPE_NEVER) return 1;
    if (a->kind == STYPE_ARRAY) {
        if (a->array_len >= 0 && b->array_len >= 0 && a->array_len != b->array_len) return 0;
        return StypeEquals(a->inner, b->inner);
    }
    if (a->kind == STYPE_REF || a->kind == STYPE_MUTREF || a->kind == STYPE_PTR || a->kind == STYPE_OPTION) {
        return StypeEquals(a->inner, b->inner);
    }
    if (a->kind == STYPE_RESULT) {
        return StypeEquals(a->inner, b->inner) && StypeEquals(a->inner2, b->inner2);
    }
    if (a->kind == STYPE_TUPLE) {
        if (a->param_count != b->param_count) return 0;
        for (int i = 0; i < a->param_count; i++) {
            if (!StypeEquals(a->params[i], b->params[i])) return 0;
        }
        return 1;
    }
    if (a->kind == STYPE_FN) {
        if (a->param_count != b->param_count) return 0;
        for (int i = 0; i < a->param_count; i++) {
            if (!StypeEquals(a->params[i], b->params[i])) return 0;
        }
        return StypeEquals(a->ret, b->ret);
    }
    if (a->kind == STYPE_REFINEMENT) {
        return StypeEquals(a->inner, b->inner) &&
               StypePredNodeEq(a->ref_pred, a->ref_var, b->ref_pred, b->ref_var);
    }
    if (strcmp(a->name, b->name) != 0) return 0;
    return 1;
}

const char *StypeName(SType *t, char *buf, int buflen) {
    if (!t) { strncpy(buf, "?", buflen-1); return buf; }
    switch (t->kind) {
        case STYPE_INT:   strncpy(buf, "int", buflen-1); break;
        case STYPE_FLOAT: strncpy(buf, "float", buflen-1); break;
        case STYPE_BOOL:  strncpy(buf, "bool", buflen-1); break;
        case STYPE_VOID:  strncpy(buf, "void", buflen-1); break;
        case STYPE_NEVER: strncpy(buf, "!", buflen-1); break;
        case STYPE_STR:   strncpy(buf, "str", buflen-1); break;
        case STYPE_TRAIT: snprintf(buf, buflen, "dyn %s", t->name[0] ? t->name : "Trait"); return buf;
        case STYPE_REFINEMENT: {
            char bname[64];
            StypeName(t->inner, bname, sizeof(bname));
            snprintf(buf, buflen, "%s{%s: %s}", bname, t->ref_var[0] ? t->ref_var : "x",
                     t->ref_src ? t->ref_src : "true");
            return buf;
        }
        case STYPE_UNKNOWN: strncpy(buf, t->name[0] ? t->name : "unknown", buflen-1); break;
        default: strncpy(buf, t->name[0] ? t->name : "?", buflen-1); break;
    }
    buf[buflen-1] = '\0';
    return buf;
}

void StypeFreeAll(Compiler *c) {
    if (!c) return;
    SType *t = c->all_stypes, *next;
    while (t) {
        next = t->next_intern;
        if (t->params) free(t->params);
        if (t->ref_src) free(t->ref_src);
        if (t->ref_pred) NodeFree(t->ref_pred);
        free(t);
        t = next;
    }
    c->all_stypes = NULL;
    memset(c->stype_intern, 0, sizeof(c->stype_intern));
}


/* TypeEnv helpers */

static TypeEnv *EnvPush(TypeEnv *parent) {
    TypeEnv *e = (TypeEnv*)calloc(1, sizeof(TypeEnv));
    e->parent = parent;
    return e;
}

static void EnvPop(TypeEnv *e) { free(e); }

static unsigned int EnvHash(const char *name) {
    unsigned int h = 0;
    for (const char *p = name; *p; p++) h = h * 31 + (unsigned char)*p;
    return h % 64;
}

static void EnvSet(TypeEnv *e, const char *name, SType *t) {
    unsigned int idx = EnvHash(name);
    TypeEnvEntry *entry = (TypeEnvEntry*)calloc(1, sizeof(TypeEnvEntry));
    strncpy(entry->name, name, sizeof(entry->name)-1);
    entry->stype = t;
    entry->next = e->buckets[idx];
    e->buckets[idx] = entry;
}

static SType *EnvGet(TypeEnv *e, const char *name) {
    if (!name) return NULL;
    unsigned int idx = EnvHash(name);
    char first = name[0];
    for (; e; e = e->parent) {
        for (TypeEnvEntry *en = e->buckets[idx]; en; en = en->next) {
            if (en->name[0] == first && strcmp(en->name, name) == 0) return en->stype;
        }
    }
    return NULL;
}

static TypeEnvEntry *EnvGetEntry(TypeEnv *e, const char *name) {
    if (!name) return NULL;
    unsigned int idx = EnvHash(name);
    char first = name[0];
    for (; e; e = e->parent) {
        for (TypeEnvEntry *en = e->buckets[idx]; en; en = en->next) {
            if (en->name[0] == first && strcmp(en->name, name) == 0) return en;
        }
    }
    return NULL;
}

static void EnvFreeLocal(TypeEnv *e) {
    for (int i = 0; i < 64; i++) {
        TypeEnvEntry *en = e->buckets[i], *next;
        while (en) { next = en->next; free(en); en = next; }
    }
}

static const char *TyperSuggestEnvVar(TypeEnv *env, const char *name) {
    if (!env || !name) return NULL;
    const char *best = NULL;
    int best_dist = 999;
    for (TypeEnv *cur = env; cur; cur = cur->parent) {
        for (int b = 0; b < 64; b++) {
            for (TypeEnvEntry *e = cur->buckets[b]; e; e = e->next) {
                if (!e->name[0]) continue;
                if (strcmp(e->name, name) == 0) continue;
                int d = CompLevenshteinDistance(name, e->name);
                if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
                    best_dist = d;
                    best = e->name;
                }
            }
        }
    }
    return best;
}

static const char *TyperSuggestType(Compiler *c, const char *name) {
    static const char *prims[] = {
        "int", "float", "str", "bool", "void", "any", "never",
        "Option", "Result", "Array", "Tuple"
    };
    const char *best = NULL;
    int best_dist = 999;
    for (int i = 0; i < (int)(sizeof(prims)/sizeof(prims[0])); i++) {
        if (strcmp(name, prims[i]) == 0) continue;
        int d = CompLevenshteinDistance(name, prims[i]);
        if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
            best_dist = d;
            best = prims[i];
        }
    }
    if (c) {
        for (int i = 0; i < c->structcount; i++) {
            if (!c->structs[i].name[0]) continue;
            if (strcmp(name, c->structs[i].name) == 0) continue;
            int d = CompLevenshteinDistance(name, c->structs[i].name);
            if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
                best_dist = d;
                best = c->structs[i].name;
            }
        }
        for (int i = 0; i < c->enumcount; i++) {
            if (!c->enums[i].name[0]) continue;
            if (strcmp(name, c->enums[i].name) == 0) continue;
            int d = CompLevenshteinDistance(name, c->enums[i].name);
            if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
                best_dist = d;
                best = c->enums[i].name;
            }
        }
        for (int i = 0; i < c->aliascount; i++) {
            if (!c->aliases[i].name[0]) continue;
            if (strcmp(name, c->aliases[i].name) == 0) continue;
            int d = CompLevenshteinDistance(name, c->aliases[i].name);
            if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
                best_dist = d;
                best = c->aliases[i].name;
            }
        }
    }
    return best;
}

/* Error reporting */

static void TyperError(TyperCtx *ctx, int line, const char *msg) {
    if (ctx->error_count < 50) {
        const char *file = (ctx->comp && ctx->comp->currentfilepath[0])
                           ? ctx->comp->currentfilepath : NULL;
        if (file) {
            fprintf(stderr, "Type error in '%s' on line %d: %s\n", file, line, msg);
            if (line > 0) {
                char *srcline = DiagReadSourceLine(file, line);
                if (srcline) {
                    fprintf(stderr, "  %4d | %s\n", line, srcline);
                    fprintf(stderr, "       | ^~~~\n");
                    free(srcline);
                }
            }
        } else {
            fprintf(stderr, "Type error on line %d: %s\n", line, msg);
        }
    } else if (ctx->error_count == 50) {
        fprintf(stderr, "... (further type errors suppressed)\n");
    }
    ctx->error_count++;
    ctx->had_error = 1;
    ctx->comp->haderror = 1;
}

/* Convenience: report a type error using line info from a Node* */
static void TyperErrorNode(TyperCtx *ctx, Node *n, const char *msg) {
    TyperError(ctx, n ? n->line : 0, msg);
}

static void TyperWarn(TyperCtx *ctx, int line, const char *msg) {
    const char *file = (ctx->comp && ctx->comp->currentfilepath[0])
                       ? ctx->comp->currentfilepath : NULL;
    if (file) {
        fprintf(stderr, "Type warning in '%s' on line %d: %s\n", file, line, msg);
    } else {
        fprintf(stderr, "Type warning on line %d: %s\n", line, msg);
    }
}


/* Type name resolution */

static SType *TyperResolveNameDepth(Compiler *c, const char *tname, int depth);
static SType *TyperResolveNameCore(Compiler *c, const char *tp, int depth);

static SType **TyperResolveDelimTypeList(Compiler *c, char *buf, int depth, int *out_count, int *out_oom) {
    *out_count = 0;
    *out_oom = 0;
    if (!buf || !buf[0]) return NULL;
    SType **items = NULL;
    int count = 0, cap = 0, pd = 0, ad = 0, bd = 0;
    char *seg = buf;
    for (char *q = buf; ; q++) {
        if ((*q == ',' && pd == 0 && ad == 0 && bd == 0) || *q == '\0') {
            char ch = *q;
            *q = '\0';
            if (*seg) {
                if (count >= cap) {
                    int ncap = cap > 0 ? cap * 2 : 16;
                    SType **ni = (SType **)realloc(items, (size_t)ncap * sizeof(SType *));
                    if (!ni) { free(items); *out_oom = 1; return NULL; }
                    items = ni;
                    cap = ncap;
                }
                items[count++] = TyperResolveNameDepth(c, seg, depth + 1);
            }
            if (ch == '\0') break;
            seg = q + 1;
        } else if (*q == '(') pd++;
        else if (*q == ')' && pd > 0) pd--;
        else if (*q == '<') ad++;
        else if (*q == '>' && ad > 0) ad--;
        else if (*q == '[') bd++;
        else if (*q == ']' && bd > 0) bd--;
    }
    *out_count = count;
    return items;
}

SType *TyperResolveName(Compiler *c, const char *tname) {
    return TyperResolveNameDepth(c, tname, 0);
}

static SType *TyperResolveNameDepth(Compiler *c, const char *tname, int depth) {
    if (!tname || tname[0] == '\0' || depth > 32) return StypeInternGet(c, STYPE_UNKNOWN, "");
    const char *tp = tname;
    while (*tp == ' ' || *tp == '\t' || *tp == '\r' || *tp == '\n') tp++;
    size_t raw_len = strlen(tp);
    char tp_stack[512];
    char *tp_heap = (raw_len >= sizeof(tp_stack)) ? (char *)malloc(raw_len + 1) : NULL;
    if (raw_len >= sizeof(tp_stack) && !tp_heap) return StypeInternGet(c, STYPE_UNKNOWN, "");
    char *tp_buf = tp_heap ? tp_heap : tp_stack;
    memcpy(tp_buf, tp, raw_len + 1);
    int bdepth = 0;
    for (size_t i = 0; tp_buf[i]; i++) {
        char ch = tp_buf[i];
        if (ch == '{' || ch == '<' || ch == '(' || ch == '[') bdepth++;
        else if ((ch == '}' || ch == '>' || ch == ')' || ch == ']') && bdepth > 0) bdepth--;
        else if (ch == '!' && bdepth == 0 && i > 0) { tp_buf[i] = '\0'; break; }
    }
    size_t tlen = strlen(tp_buf);
    while (tlen > 0 && (tp_buf[tlen - 1] == ' ' || tp_buf[tlen - 1] == '\t' ||
                        tp_buf[tlen - 1] == '\r' || tp_buf[tlen - 1] == '\n')) {
        tp_buf[--tlen] = '\0';
    }
    SType *res = TyperResolveNameCore(c, tp_buf, depth);
    free(tp_heap);
    return res;
}

static SType *TyperResolveNameCore(Compiler *c, const char *tp, int depth) {

    /* First-class refinement parsing into canonical AST inside SType */
    if (strchr(tp, '{')) {
        int bdepth = 0;
        const char *top_brace = NULL;
        for (const char *q = tp; *q; q++) {
            if (*q == '<' || *q == '(' || *q == '[') bdepth++;
            else if ((*q == '>' || *q == ')' || *q == ']') && bdepth > 0) bdepth--;
            else if (*q == '{' && bdepth == 0) { top_brace = q; break; }
        }
        if (top_brace && top_brace > tp) {
            char basetype[128], varname[128], condstr[512];
            if (CompParseRefParts(tp, basetype, varname, condstr)) {
                int bl = (int)strlen(basetype);
                while (bl > 0 && (basetype[bl-1] == ' ' || basetype[bl-1] == '\t')) basetype[--bl] = '\0';
                char *vp = varname;
                while (*vp == ' ' || *vp == '\t') vp++;
                int vl = (int)strlen(vp);
                while (vl > 0 && (vp[vl-1] == ' ' || vp[vl-1] == '\t')) vp[--vl] = '\0';
                char *cp = condstr;
                while (*cp == ' ' || *cp == '\t') cp++;
                int cl = (int)strlen(cp);
                while (cl > 0 && (cp[cl-1] == ' ' || cp[cl-1] == '\t')) cp[--cl] = '\0';
                SType *base_st = TyperResolveName(c, basetype);
                return StypeMakeRefinement(c, base_st, vp, cp, NULL);
            }
        }
    }

    int is_dyn_kw = (strncmp(tp, "dyn", 3) == 0 && (tp[3] == ' ' || tp[3] == '\t'));
    size_t tp_len = strlen(tp);
    char *clean = (char *)malloc(tp_len + 1);
    if (!clean) return StypeInternGet(c, STYPE_UNKNOWN, "");
    size_t cidx = 0;
    for (size_t i = 0; tp[i]; i++) {
        if (tp[i] != ' ' && tp[i] != '\t' && tp[i] != '\r' && tp[i] != '\n') {
            clean[cidx++] = tp[i];
        }
    }
    clean[cidx] = '\0';
    if (clean[0] == '\0') { free(clean); return StypeInternGet(c, STYPE_UNKNOWN, ""); }

    if (is_dyn_kw && clean[3] != '\0') {
        SType *r = StypeInternGet(c, STYPE_TRAIT, clean + 3); free(clean); return r;
    }
    if (strncmp(clean, "dyn", 3) == 0 && clean[3] >= 'A' && clean[3] <= 'Z') {
        SType *r = StypeInternGet(c, STYPE_TRAIT, clean + 3); free(clean); return r;
    }
    if (strcmp(clean, "any") == 0 || strcmp(clean, "unknown") == 0 || strcmp(clean, "?") == 0) {
        free(clean); return StypeInternGet(c, STYPE_UNKNOWN, "any");
    }
    if (strcmp(clean, "null") == 0) {
        free(clean); return StypeInternGet(c, STYPE_UNKNOWN, "null");
    }
    if (strcmp(clean, "int") == 0 || strcmp(clean, "i64") == 0 || strcmp(clean, "i32") == 0 ||
        strcmp(clean, "i16") == 0 || strcmp(clean, "i8") == 0 || strcmp(clean, "isize") == 0 ||
        strcmp(clean, "u64") == 0 || strcmp(clean, "u32") == 0 || strcmp(clean, "u16") == 0 ||
        strcmp(clean, "u8") == 0 || strcmp(clean, "usize") == 0 ||
        strcmp(clean, "long") == 0 || strcmp(clean, "uint") == 0 || strcmp(clean, "ulong") == 0) {
        SType *r = StypeInternGet(c, STYPE_INT, clean); free(clean); return r;
    }
    if (strcmp(clean, "float") == 0 || strcmp(clean, "double") == 0 || strcmp(clean, "f64") == 0 || strcmp(clean, "f32") == 0) {
        SType *r = StypeInternGet(c, STYPE_FLOAT, clean); free(clean); return r;
    }
    if (strcmp(clean, "bool") == 0) { free(clean); return StypeInternGet(c, STYPE_BOOL, "bool"); }
    if (strcmp(clean, "str") == 0 || strcmp(clean, "string") == 0) { free(clean); return StypeInternGet(c, STYPE_STR, "str"); }
    if (strcmp(clean, "void") == 0) { free(clean); return StypeInternGet(c, STYPE_VOID, "void"); }
    if (strcmp(clean, "array") == 0) { free(clean); return StypeMakeArray(c, StypeInternGet(c, STYPE_UNKNOWN, "any"), -1); }
    if (strcmp(clean, "Option") == 0) { free(clean); return StypeMakeOption(c, StypeInternGet(c, STYPE_UNKNOWN, "any")); }
    if (strcmp(clean, "Result") == 0) { free(clean); return StypeMakeResult(c, StypeInternGet(c, STYPE_UNKNOWN, "any"), StypeInternGet(c, STYPE_UNKNOWN, "any")); }
    if (strcmp(clean, "fn") == 0) { free(clean); return StypeMakeFn(c, NULL, 0, StypeInternGet(c, STYPE_UNKNOWN, "any")); }
    if (clean[0] == '!' && clean[1] == '\0') { free(clean); return StypeInternGet(c, STYPE_NEVER, "!"); }

    /* Pointer types *T, *mut T, *const T and reference types &T, &mut T (use tp to preserve spaces before type name) */
    if (tp[0] == '*') {
        free(clean);
        const char *rest = tp + 1;
        while (*rest == ' ' || *rest == '\t') rest++;
        int is_mut = 0;
        if (strncmp(rest, "mut", 3) == 0 && (rest[3] == ' ' || rest[3] == '\t')) { is_mut = 1; rest += 3; }
        else if (strncmp(rest, "const", 5) == 0 && (rest[5] == ' ' || rest[5] == '\t')) { rest += 5; }
        return StypeMakePtr(c, TyperResolveName(c, rest), is_mut);
    }
    if (tp[0] == '&') {
        free(clean);
        const char *rest = tp + 1;
        while (*rest == ' ' || *rest == '\t') rest++;
        int is_mut = 0;
        if (strncmp(rest, "mut", 3) == 0 && (rest[3] == ' ' || rest[3] == '\t')) { is_mut = 1; rest += 3; }
        return StypeMakeRef(c, TyperResolveName(c, rest), is_mut);
    }

    /* Function type fn(T1, T2) -> R */
    if (strncmp(clean, "fn(", 3) == 0) {
        /* Find matching ')' for fn( */
        int pdepth = 0, adepth = 0;
        char *close_p = NULL;
        for (char *q = clean + 2; *q; q++) {
            if (*q == '(') pdepth++;
            else if (*q == ')') { pdepth--; if (pdepth == 0) { close_p = q; break; } }
            else if (*q == '<') adepth++;
            else if (*q == '>' && adepth > 0) adepth--;
        }
        if (close_p) {
            size_t plen = (size_t)(close_p - (clean + 3));
            char *pbuf = (char *)malloc(plen + 1);
            if (!pbuf) { free(clean); return StypeInternGet(c, STYPE_UNKNOWN, "any"); }
            memcpy(pbuf, clean + 3, plen);
            pbuf[plen] = '\0';
            int pc = 0, oom = 0;
            SType **ptypes = TyperResolveDelimTypeList(c, pbuf, depth, &pc, &oom);
            free(pbuf);
            if (oom) { free(clean); return StypeInternGet(c, STYPE_UNKNOWN, "any"); }
            const char *rstr = close_p + 1;
            if (strncmp(rstr, "->", 2) == 0) rstr += 2;
            SType *rt = (*rstr) ? TyperResolveNameDepth(c, rstr, depth + 1) : StypeInternGet(c, STYPE_VOID, "void");
            SType *fn_t = StypeMakeFn(c, ptypes, pc, rt);
            free(ptypes);
            free(clean);
            return fn_t;
        }
    }

    if (strncmp(clean, "Option<", 7) == 0 && CompMatchClosingDelim(clean, 6, '<', '>') == (int)strlen(clean) - 1) {
        size_t nlen = strlen(clean + 7);
        char *inner_name = (char *)malloc(nlen + 1);
        if (!inner_name) { free(clean); return StypeMakeOption(c, StypeInternGet(c, STYPE_UNKNOWN, "any")); }
        memcpy(inner_name, clean + 7, nlen + 1);
        if (nlen > 0 && inner_name[nlen - 1] == '>') inner_name[nlen - 1] = '\0';
        SType *inner = TyperResolveNameDepth(c, inner_name, depth + 1);
        free(inner_name);
        free(clean);
        return StypeMakeOption(c, inner);
    }
    if (strncmp(clean, "Result<", 7) == 0 && CompMatchClosingDelim(clean, 6, '<', '>') == (int)strlen(clean) - 1) {
        size_t rlen = strlen(clean + 7);
        char *rest = (char *)malloc(rlen + 1);
        if (rest) {
            memcpy(rest, clean + 7, rlen + 1);
            if (rlen > 0 && rest[rlen - 1] == '>') rest[rlen - 1] = '\0';
            int pd = 0, ad = 0, bd = 0;
            char *comma = NULL;
            for (char *q = rest; *q; q++) {
                if (*q == '<') ad++; else if (*q == '>' && ad > 0) ad--;
                else if (*q == '(') pd++; else if (*q == ')' && pd > 0) pd--;
                else if (*q == '[') bd++; else if (*q == ']' && bd > 0) bd--;
                else if (*q == ',' && pd == 0 && ad == 0 && bd == 0) { comma = q; break; }
            }
            if (comma) {
                *comma = '\0';
                SType *res_t = StypeMakeResult(c, TyperResolveNameDepth(c, rest, depth + 1),
                                               TyperResolveNameDepth(c, comma + 1, depth + 1));
                free(rest); free(clean);
                return res_t;
            }
            free(rest);
        }
    }
    if (strncmp(clean, "Array<", 6) == 0 && CompMatchClosingDelim(clean, 5, '<', '>') == (int)strlen(clean) - 1) {
        size_t rlen = strlen(clean + 6);
        char *rest = (char *)malloc(rlen + 1);
        if (rest) {
            memcpy(rest, clean + 6, rlen + 1);
            if (rlen > 0 && rest[rlen - 1] == '>') rest[rlen - 1] = '\0';
            int pd = 0, ad = 0, bd = 0;
            char *comma = NULL;
            for (char *q = rest; *q; q++) {
                if (*q == '<') ad++; else if (*q == '>' && ad > 0) ad--;
                else if (*q == '(') pd++; else if (*q == ')' && pd > 0) pd--;
                else if (*q == '[') bd++; else if (*q == ']' && bd > 0) bd--;
                else if (*q == ',' && pd == 0 && ad == 0 && bd == 0) { comma = q; break; }
            }
            if (comma) {
                *comma = '\0';
                int n = atoi(comma + 1);
                SType *arr_t = StypeMakeArray(c, TyperResolveNameDepth(c, rest, depth + 1), n);
                free(rest); free(clean);
                return arr_t;
            }
            free(rest);
        }
    }
    if (clean[0] == '[' && CompMatchClosingDelim(clean, 0, '[', ']') == (int)strlen(clean) - 1) {
        size_t rlen = strlen(clean + 1);
        char *rest = (char *)malloc(rlen + 1);
        if (rest) {
            memcpy(rest, clean + 1, rlen + 1);
            if (rlen > 0 && rest[rlen - 1] == ']') rest[rlen - 1] = '\0';
            char *semi = NULL;
            int bd = 0, pd = 0, ad = 0;
            for (char *q = rest; *q; q++) {
                if (*q == '[') bd++; else if (*q == ']' && bd > 0) bd--;
                else if (*q == '(') pd++; else if (*q == ')' && pd > 0) pd--;
                else if (*q == '<') ad++; else if (*q == '>' && ad > 0) ad--;
                else if (*q == ';' && bd == 0 && pd == 0 && ad == 0) { semi = q; break; }
            }
            if (semi) {
                *semi = '\0';
                int n = atoi(semi + 1);
                SType *arr_t = StypeMakeArray(c, TyperResolveNameDepth(c, rest, depth + 1), n);
                free(rest); free(clean);
                return arr_t;
            }
            SType *arr_t = StypeMakeArray(c, TyperResolveNameDepth(c, rest, depth + 1), -1);
            free(rest); free(clean);
            return arr_t;
        }
    }
    if (clean[0] == '(' && CompMatchClosingDelim(clean, 0, '(', ')') == (int)strlen(clean) - 1) {
        size_t rlen = strlen(clean + 1);
        char *rest = (char *)malloc(rlen + 1);
        if (rest) {
            memcpy(rest, clean + 1, rlen + 1);
            if (rlen > 0 && rest[rlen - 1] == ')') rest[rlen - 1] = '\0';
            int elem_count = 0, oom = 0;
            SType **elems = TyperResolveDelimTypeList(c, rest, depth, &elem_count, &oom);
            free(rest); free(clean);
            if (oom) return StypeInternGet(c, STYPE_UNKNOWN, "any");
            SType *tup_t = StypeMakeTuple(c, elems, elem_count);
            free(elems);
            return tup_t;
        }
    }
    /* Look up type aliases */
    if (c) {
        for (int i = 0; i < c->aliascount; i++) {
            if (strcmp(c->aliases[i].name, clean) == 0) {
                if (c->aliases[i].isopaque) {
                    SType *st = StypeInternGet(c, STYPE_STRUCT, clean);
                    free(clean);
                    return st;
                }
                size_t tlen = strlen(c->aliases[i].target);
                char *target_buf = (char *)malloc(tlen + 1);
                if (!target_buf) { free(clean); return StypeInternGet(c, STYPE_UNKNOWN, ""); }
                memcpy(target_buf, c->aliases[i].target, tlen + 1);
                char *where_kw = strstr(target_buf, "where");
                if (where_kw) {
                    *where_kw = '\0';
                    const char *clause = where_kw + 5;
                    while (*clause == ' ' || *clause == '\t') clause++;
                    const char *vp = clause;
                    while (*clause && *clause != ' ' && *clause != '\t') clause++;
                    char vname[64] = "x";
                    if (clause > vp) {
                        int vl = (int)(clause - vp);
                        if (vl >= (int)sizeof(vname)) vl = (int)sizeof(vname) - 1;
                        memcpy(vname, vp, (size_t)vl);
                        vname[vl] = '\0';
                    }
                    size_t rcap = strlen(target_buf) + strlen(vname) * 2 + strlen(clause) + 16;
                    char *resolved_ref = (char *)malloc(rcap);
                    if (resolved_ref) {
                        snprintf(resolved_ref, rcap, "%s{%s: %s %s}", target_buf, vname, vname, clause);
                        SType *st = TyperResolveName(c, resolved_ref);
                        free(resolved_ref); free(target_buf); free(clean);
                        return st;
                    }
                }
                SType *st = TyperResolveNameDepth(c, target_buf, depth + 1);
                free(target_buf); free(clean);
                return st;
            }
            int aname_len = (int)strlen(c->aliases[i].name);
            if (strncmp(clean, c->aliases[i].name, (size_t)aname_len) == 0 && clean[aname_len] == '<' &&
                CompMatchClosingDelim(clean, (size_t)aname_len, '<', '>') == (int)strlen(clean) - 1) {
                size_t targ_len = strlen(clean + aname_len + 1);
                char *targ = (char *)malloc(targ_len + 1);
                if (targ) {
                    memcpy(targ, clean + aname_len + 1, targ_len + 1);
                    if (targ_len > 0 && targ[targ_len - 1] == '>') targ[targ_len - 1] = '\0';
                    if (c->aliases[i].tpc > 0 && c->aliases[i].tparams) {
                        char *targs[16] = {0};
                        int tc = 0, pd = 0, ad = 0, bd = 0;
                        char *seg = targ;
                        for (char *q = targ; ; q++) {
                            if ((*q == ',' && pd == 0 && ad == 0 && bd == 0) || *q == '\0') {
                                char ch = *q;
                                *q = '\0';
                                if (tc < 16 && *seg) targs[tc++] = seg;
                                if (ch == '\0') break;
                                seg = q + 1;
                            } else if (*q == '(') pd++; else if (*q == ')' && pd > 0) pd--;
                            else if (*q == '<') ad++; else if (*q == '>' && ad > 0) ad--;
                            else if (*q == '[') bd++; else if (*q == ']' && bd > 0) bd--;
                        }
                        char *replaced = CompSubstTypeParams(c->aliases[i].target, c->aliases[i].tparams,
                                                             c->aliases[i].tpc, targs, tc);
                        if (replaced) {
                            SType *st = TyperResolveNameDepth(c, replaced, depth + 1);
                            free(replaced); free(targ); free(clean);
                            return st;
                        }
                    }
                    free(targ);
                }
            }
        }
        for (int i = 0; i < c->structcount; i++) {
            if (strcmp(c->structs[i].name, clean) == 0) {
                SType *st = StypeInternGet(c, STYPE_STRUCT, clean);
                free(clean);
                return st;
            }
        }
        for (int i = 0; i < c->enumcount; i++) {
            if (strcmp(c->enums[i].name, clean) == 0) {
                SType *st = StypeInternGet(c, STYPE_ENUM, clean);
                free(clean);
                return st;
            }
        }
        for (int i = 0; i < c->interfacecount; i++) {
            if (strcmp(c->interfaces[i].name, clean) == 0) {
                SType *st = StypeInternGet(c, STYPE_TRAIT, clean);
                free(clean);
                return st;
            }
        }
    }
    /* SIMD types */
    if (strncmp(clean, "f32x", 4) == 0 || strncmp(clean, "i32x", 4) == 0 ||
        strncmp(clean, "f64x", 4) == 0 || strncmp(clean, "i64x", 4) == 0) {
        SType *st = StypeInternGet(c, STYPE_SIMD, clean);
        free(clean);
        return st;
    }
    SType *res_sym = (clean[0] != '$' && (strchr(clean, '|') || strchr(clean, '&')))
        ? StypeInternGet(c, STYPE_UNKNOWN, clean)
        : StypeInternGet(c, STYPE_GENERIC, clean);
    free(clean);
    return res_sym;
}

static int StypeHasTopChar(const SType *t, char sep) {
    if (!t || !t->name[0]) return 0;
    if (t->kind == STYPE_REFINEMENT || t->kind == STYPE_FN) return 0;
    int depth = 0, brace_depth = 0;
    for (const char *p = t->name; *p; p++) {
        if (*p == '{') brace_depth++;
        else if (*p == '}' && brace_depth > 0) brace_depth--;
        else if (brace_depth == 0) {
            if (*p == '<' || *p == '(') depth++;
            else if ((*p == '>' || *p == ')') && depth > 0) depth--;
            else if (*p == sep && depth == 0) return 1;
        }
    }
    return 0;
}

static int StypeSplitTopChar(const char *s, char sep, char out[16][128]) {
    if (!s || !*s) return 0;
    int depth = 0, brace_depth = 0, count = 0;
    const char *start = s;
    for (const char *p = s; *p; p++) {
        if (*p == '{') brace_depth++;
        else if (*p == '}' && brace_depth > 0) brace_depth--;
        else if (brace_depth == 0) {
            if (*p == '<' || *p == '(') depth++;
            else if ((*p == '>' || *p == ')') && depth > 0) depth--;
            else if (*p == sep && depth == 0) {
                int len = (int)(p - start);
                if (len > 127) len = 127;
                if (count < 16 && len > 0) {
                    memcpy(out[count], start, (size_t)len);
                    out[count][len] = '\0';
                    count++;
                }
                start = p + 1;
            }
        }
    }
    int len = (int)strlen(start);
    if (len > 127) len = 127;
    if (count < 16 && len > 0) {
        memcpy(out[count], start, (size_t)len);
        out[count][len] = '\0';
        count++;
    }
    return count;
}

SType *StypeResolve(Compiler *c, const char *tname) {
    return TyperResolveName(c, tname);
}

static int TyperCheckTraitImpl(Compiler *c, const char *struct_name, const char *trait_name);

int StypeIsCompatible(Compiler *c, SType *expected, SType *actual) {
    if (!expected || !actual) return 1;
    if (expected->kind == STYPE_NEVER || actual->kind == STYPE_NEVER) return 1;
    if (expected->kind == STYPE_UNKNOWN && !StypeHasTopChar(expected, '|') && !StypeHasTopChar(expected, '&')) {
        if (strcmp(expected->name, "null") == 0) {
            return (actual->kind == STYPE_UNKNOWN && (strcmp(actual->name, "null") == 0 || strcmp(actual->name, "any") == 0 || actual->name[0] == '\0'));
        }
        return 1; /* any / unknown */
    }
    if (actual->kind == STYPE_UNKNOWN && !StypeHasTopChar(actual, '|') && !StypeHasTopChar(actual, '&')) {
        return 1; /* any / null literal assignable in gradual mode */
    }
    if ((expected->kind == STYPE_GENERIC && expected->name[0] == '$') ||
        (actual->kind == STYPE_GENERIC && actual->name[0] == '$')) {
        return 1;
    }

    /* Union/intersection represented via compound SType name */
    if (StypeHasTopChar(expected, '|')) {
        char parts[16][128];
        int pc = StypeSplitTopChar(expected->name, '|', parts);
        for (int i = 0; i < pc; i++) {
            SType *pt = TyperResolveName(c, parts[i]);
            if (StypeIsCompatible(c, pt, actual)) return 1;
        }
        return 0;
    }
    if (StypeHasTopChar(actual, '|')) {
        char parts[16][128];
        int pc = StypeSplitTopChar(actual->name, '|', parts);
        if (pc == 0) return 0;
        for (int i = 0; i < pc; i++) {
            SType *pt = TyperResolveName(c, parts[i]);
            if (!StypeIsCompatible(c, expected, pt)) return 0;
        }
        return 1;
    }
    if (StypeHasTopChar(expected, '&')) {
        char parts[16][128];
        int pc = StypeSplitTopChar(expected->name, '&', parts);
        for (int i = 0; i < pc; i++) {
            SType *pt = TyperResolveName(c, parts[i]);
            if (!StypeIsCompatible(c, pt, actual)) return 0;
        }
        return pc > 0;
    }
    if (StypeHasTopChar(actual, '&')) {
        char parts[16][128];
        int pc = StypeSplitTopChar(actual->name, '&', parts);
        for (int i = 0; i < pc; i++) {
            SType *pt = TyperResolveName(c, parts[i]);
            if (StypeIsCompatible(c, expected, pt)) return 1;
        }
        return 0;
    }

    if (StypeEquals(expected, actual)) return 1;

    if (expected->kind == STYPE_REFINEMENT && actual->kind == STYPE_REFINEMENT) {
        if (!StypeIsCompatible(c, expected->inner, actual->inner)) return 0;
        return StypeCheckRefSubsumption(expected, actual);
    }
    if (expected->kind == STYPE_REFINEMENT) {
        return StypeIsCompatible(c, expected->inner, actual);
    }
    if (actual->kind == STYPE_REFINEMENT) {
        SType *ab = actual->inner;
        if (strncmp(actual->ref_var, "_narrow_", 8) == 0 && actual->ref_pred &&
            actual->ref_pred->type == NBINOP && actual->ref_pred->binop.op &&
            strcmp(actual->ref_pred->binop.op, "!=") == 0 &&
            actual->ref_pred->binop.right && actual->ref_pred->binop.right->type == NNULL) {
            ab = StypeNarrowNotNull(c, ab);
        }
        return StypeIsCompatible(c, expected, ab);
    }

    if (expected->kind == STYPE_ARRAY && actual->kind == STYPE_ARRAY) {
        if (expected->array_len > 0 && actual->array_len >= 0 && expected->array_len != actual->array_len) return 0;
        return StypeIsCompatible(c, expected->inner, actual->inner);
    }
    if ((expected->kind == STYPE_SIMD && actual->kind == STYPE_ARRAY) ||
        (expected->kind == STYPE_ARRAY && actual->kind == STYPE_SIMD)) {
        return 1;
    }
    if (expected->kind == STYPE_TUPLE && actual->kind == STYPE_TUPLE) {
        if (expected->param_count != actual->param_count) return 0;
        for (int i = 0; i < expected->param_count; i++) {
            if (!StypeIsCompatible(c, expected->params[i], actual->params[i])) return 0;
        }
        return 1;
    }
    if (expected->kind == STYPE_FN && actual->kind == STYPE_FN) {
        if (expected->param_count == 0 && expected->params == NULL && expected->ret && expected->ret->kind == STYPE_UNKNOWN) return 1;
        if (actual->param_count == 0 && actual->params == NULL && actual->ret && actual->ret->kind == STYPE_UNKNOWN) return 1;
        if (expected->param_count != actual->param_count) return 0;
        for (int i = 0; i < expected->param_count; i++) {
            if (!StypeIsCompatible(c, actual->params[i], expected->params[i])) return 0;
        }
        return StypeIsCompatible(c, expected->ret, actual->ret);
    }
    if (expected->kind == STYPE_OPTION && actual->kind == STYPE_OPTION) {
        return StypeIsCompatible(c, expected->inner, actual->inner);
    }
    if (expected->kind == STYPE_RESULT && actual->kind == STYPE_RESULT) {
        return StypeIsCompatible(c, expected->inner, actual->inner) &&
               StypeIsCompatible(c, expected->inner2, actual->inner2);
    }
    if ((expected->kind == STYPE_REF || expected->kind == STYPE_MUTREF || expected->kind == STYPE_PTR) &&
        expected->kind == actual->kind) {
        return StypeIsCompatible(c, expected->inner, actual->inner);
    }
    if (expected->kind == STYPE_TRAIT && actual->kind == STYPE_STRUCT) {
        if (TyperCheckTraitImpl(c, actual->name, expected->name)) return 1;
    }
    if (expected->kind == STYPE_STRUCT && actual->kind == STYPE_TRAIT) {
        if (TyperCheckTraitImpl(c, expected->name, actual->name)) return 1;
    }
    if (expected->kind == STYPE_ENUM || actual->kind == STYPE_ENUM) {
        if (expected->name[0] && actual->name[0]) {
            size_t el = strlen(expected->name);
            size_t al = strlen(actual->name);
            if (strncmp(actual->name, expected->name, el) == 0 &&
                (actual->name[el] == '_' || actual->name[el] == '<' || actual->name[el] == '\0')) return 1;
            if (strncmp(expected->name, actual->name, al) == 0 &&
                (expected->name[al] == '_' || expected->name[al] == '<' || expected->name[al] == '\0')) return 1;
        }
    }
    /* Match namespace-qualified names or generic templates like Box<T> vs Box */
    const char *en = expected->name;
    const char *an = actual->name;
    const char *esep = strrchr(en, ':'); if (esep) en = esep + 1;
    const char *asep = strrchr(an, ':'); if (asep) an = asep + 1;
    if (en[0] && an[0] && strcmp(en, an) == 0 && expected->kind == actual->kind) return 1;
    return 0;
}

SType *StypeJoin(Compiler *c, SType *a, SType *b) {
    if (!a) return b ? b : StypeInternGet(c, STYPE_UNKNOWN, "any");
    if (!b) return a;
    if (StypeEquals(a, b)) return a;
    char na[128], nb[128];
    StypeName(a, na, sizeof(na));
    StypeName(b, nb, sizeof(nb));
    if (strcmp(na, nb) == 0) return a;
    if ((a->kind == STYPE_UNKNOWN && (strcmp(a->name, "any") == 0 || a->name[0] == '\0')) ||
        (b->kind == STYPE_UNKNOWN && (strcmp(b->name, "any") == 0 || b->name[0] == '\0'))) {
        return StypeInternGet(c, STYPE_UNKNOWN, "any");
    }
    char u[128];
    if (a->kind == STYPE_UNKNOWN && strcmp(a->name, "null") == 0) {
        snprintf(u, sizeof(u), "%.60s|null", nb);
    } else if (b->kind == STYPE_UNKNOWN && strcmp(b->name, "null") == 0) {
        snprintf(u, sizeof(u), "%.60s|null", na);
    } else {
        snprintf(u, sizeof(u), "%.60s|%.60s", na, nb);
    }
    return StypeInternGet(c, STYPE_UNKNOWN, u);
}

SType *StypeNarrowNotNull(Compiler *c, SType *t) {
    if (!t) return StypeInternGet(c, STYPE_UNKNOWN, "any");
    if (t->kind == STYPE_OPTION && t->inner) return t->inner;
    if (!t->name[0]) return t;
    const char *p = strstr(t->name, "|null");
    if (p) {
        char buf[128];
        size_t len = (size_t)(p - t->name);
        if (len >= sizeof(buf)) len = sizeof(buf) - 1;
        memcpy(buf, t->name, len);
        buf[len] = '\0';
        return TyperResolveName(c, buf);
    }
    const char *q = strstr(t->name, "null|");
    if (q == t->name) {
        return TyperResolveName(c, t->name + 5);
    }
    return t;
}

static int TyperCheckTraitImpl(Compiler *c, const char *struct_name, const char *trait_name) {
    if (!c || !struct_name || !trait_name) return 0;
    const CompilerStruct *s = NULL;
    for (int i = 0; i < c->structcount; i++) {
        if (strcmp(c->structs[i].name, struct_name) == 0) {
            s = &c->structs[i];
            break;
        }
    }
    if (!s) return 0;
    int declared = 0;
    for (int i = 0; i < s->ic; i++) {
        if (s->interfaces && s->interfaces[i] && strcmp(s->interfaces[i], trait_name) == 0) {
            declared = 1;
            break;
        }
    }
    if (!declared) return 0;
    const CompilerInterface *inf = NULL;
    for (int i = 0; i < c->interfacecount; i++) {
        if (strcmp(c->interfaces[i].name, trait_name) == 0) {
            inf = &c->interfaces[i];
            break;
        }
    }
    if (!inf) return 1;
    for (int j = 0; j < inf->count; j++) {
        if (inf->hasdefault && inf->hasdefault[j]) continue;
        const char *req = inf->fnames[j];
        int ok = 0;
        for (int f = 0; f < s->fc; f++) {
            if (s->fnames && s->fnames[f] && strcmp(s->fnames[f], req) == 0) {
                ok = 1;
                break;
            }
        }
        if (!ok) {
            char mname[256];
            snprintf(mname, sizeof(mname), "%s.%s", s->name, req);
            for (int k = 0; k < c->fncount; k++) {
                if (c->fns[k] && c->fns[k]->name[0] && strcmp(c->fns[k]->name, mname) == 0) {
                    ok = 1;
                    break;
                }
            }
        }
        if (!ok) return 0;
    }
    return 1;
}

/* Unification */

static int StypeIsCompoundUnknown(const SType *t) {
    return t && t->kind == STYPE_UNKNOWN && (StypeHasTopChar(t, '|') || StypeHasTopChar(t, '&'));
}

SType *TyperUnify(Compiler *c, SType *a, SType *b, int line) {
    if (!a || (a->kind == STYPE_UNKNOWN && !StypeIsCompoundUnknown(a))) return b;
    if (!b || (b->kind == STYPE_UNKNOWN && !StypeIsCompoundUnknown(b))) return a;
    if (a->kind == STYPE_GENERIC) return b;
    if (b->kind == STYPE_GENERIC) return a;
    if (a->kind == STYPE_NEVER) return b;
    if (b->kind == STYPE_NEVER) return a;
    if (StypeEquals(a, b)) return a;
    if (StypeIsCompoundUnknown(a) || StypeIsCompoundUnknown(b)) {
        if (StypeIsCompoundUnknown(a) && StypeIsCompatible(c, a, b)) return a;
        if (StypeIsCompoundUnknown(b) && StypeIsCompatible(c, b, a)) return b;
    }
    if (a->kind == STYPE_REFINEMENT && b->kind == STYPE_REFINEMENT) {
        SType *base = TyperUnify(c, a->inner, b->inner, line);
        if (!base) return NULL;
        if (StypeCheckRefSubsumption(a, b)) return a;
        if (StypeCheckRefSubsumption(b, a)) return b;
        return NULL;
    }
    if (a->kind == STYPE_REFINEMENT) return TyperUnify(c, a->inner, b, line);
    if (b->kind == STYPE_REFINEMENT) return TyperUnify(c, a, b->inner, line);
    /* Trait object (dyn Trait) conformance check */
    if (a->kind == STYPE_TRAIT && b->kind == STYPE_STRUCT) {
        if (TyperCheckTraitImpl(c, b->name, a->name)) return a;
    }
    if (b->kind == STYPE_TRAIT && a->kind == STYPE_STRUCT) {
        if (TyperCheckTraitImpl(c, a->name, b->name)) return b;
    }
    /* Numeric coercion: int literal may unify with float */
    if (a->kind == STYPE_INT && b->kind == STYPE_FLOAT) return b;
    if (a->kind == STYPE_FLOAT && b->kind == STYPE_INT) return a;
    /* Structural unification for arrays */
    if (a->kind == STYPE_ARRAY && b->kind == STYPE_ARRAY) {
        SType *inner = TyperUnify(c, a->inner, b->inner, line);
        if (!inner) return NULL;
        int len = (a->array_len == b->array_len) ? a->array_len :
                  (a->array_len == -1) ? b->array_len :
                  (b->array_len == -1) ? a->array_len : -2;
        if (len == -2) {
            const char *file = (c && c->currentfilepath[0]) ? c->currentfilepath : NULL;
            if (c) {
                if (c->error_count < 50) {
                    if (file)
                        fprintf(stderr, "Type error in '%s' on line %d: array length mismatch: [_;%d] vs [_;%d]\n",
                                file, line, a->array_len, b->array_len);
                    else
                        fprintf(stderr, "Type error on line %d: array length mismatch: [_;%d] vs [_;%d]\n",
                                line, a->array_len, b->array_len);
                } else if (c->error_count == 50) {
                    fprintf(stderr, "... (further type errors suppressed)\n");
                }
                c->error_count++;
                c->haderror = 1;
            } else {
                fprintf(stderr, "Type error on line %d: array length mismatch: [_;%d] vs [_;%d]\n",
                        line, a->array_len, b->array_len);
            }
            return NULL;
        }
        return StypeMakeArray(c, inner, len);
    }
    if (a->kind == b->kind && (a->kind == STYPE_REF || a->kind == STYPE_MUTREF || a->kind == STYPE_PTR)) {
        SType *inner = TyperUnify(c, a->inner, b->inner, line);
        if (!inner) return NULL;
        return (a->kind == STYPE_PTR) ? StypeMakePtr(c, inner, 0) : StypeMakeRef(c, inner, a->kind == STYPE_MUTREF);
    }
    if (a->kind == STYPE_FN && b->kind == STYPE_FN && a->param_count == b->param_count) {
        int pc = a->param_count;
        SType **ps = pc > 0 ? (SType **)malloc((size_t)pc * sizeof(SType *)) : NULL;
        for (int i = 0; i < pc; i++) {
            SType *p = TyperUnify(c, a->params[i], b->params[i], line);
            if (!p) { free(ps); return NULL; }
            if (ps) ps[i] = p;
        }
        SType *rt = TyperUnify(c, a->ret, b->ret, line);
        SType *res = rt ? StypeMakeFn(c, ps, pc, rt) : NULL;
        free(ps);
        if (res) return res;
    }
    if (a->kind == STYPE_OPTION && b->kind == STYPE_OPTION) {
        SType *inner = TyperUnify(c, a->inner, b->inner, line);
        return inner ? StypeMakeOption(c, inner) : NULL;
    }
    if (a->kind == STYPE_RESULT && b->kind == STYPE_RESULT) {
        SType *ok = TyperUnify(c, a->inner, b->inner, line);
        SType *err = TyperUnify(c, a->inner2, b->inner2, line);
        return (ok && err) ? StypeMakeResult(c, ok, err) : NULL;
    }
    if (a->kind == STYPE_TUPLE && b->kind == STYPE_TUPLE && a->param_count == b->param_count) {
        int pc = a->param_count;
        SType **elems = pc > 0 ? (SType **)malloc((size_t)pc * sizeof(SType *)) : NULL;
        for (int i = 0; i < pc; i++) {
            SType *et = TyperUnify(c, a->params[i], b->params[i], line);
            if (!et) { free(elems); return NULL; }
            if (elems) elems[i] = et;
        }
        SType *res = StypeMakeTuple(c, elems, pc);
        free(elems);
        return res;
    }
    /* Mismatch */
    char na[64], nb[64];
    StypeName(a, na, sizeof(na)); StypeName(b, nb, sizeof(nb));
    const char *file = (c && c->currentfilepath[0]) ? c->currentfilepath : NULL;
    if (c) {
        if (c->error_count < 50) {
            Diagnostic diag;
            char dmsg[256];
            snprintf(dmsg, sizeof(dmsg), "mismatched types: expected `%s`, found `%s`", na, nb);
            DiagnosticInit(&diag, DIAG_ERROR, "E0308", dmsg);
            if (file && line > 0) {
                char lbl[256];
                snprintf(lbl, sizeof(lbl), "expected `%s`, found `%s`", na, nb);
                DiagnosticAddSpan(&diag, file, line, 1, 4, lbl, 1);
            }
            char dnote[256];
            snprintf(dnote, sizeof(dnote), "expected type `%s`\n              found type `%s`", na, nb);
            DiagnosticSetNote(&diag, dnote);
            DiagnosticEmit(&diag);

            if (file)
                fprintf(stderr, "Type error in '%s' on line %d: type mismatch: expected '%s', found '%s'\n",
                        file, line, na, nb);
            else
                fprintf(stderr, "Type error on line %d: type mismatch: expected '%s', found '%s'\n",
                        line, na, nb);
        } else if (c->error_count == 50) {
            fprintf(stderr, "... (further type errors suppressed)\n");
        }
        c->error_count++;
        c->haderror = 1;
    } else {
        fprintf(stderr, "Type error on line %d: type mismatch: expected '%s', found '%s'\n",
                line, na, nb);
    }
    return NULL;
}


/* Const folding */

int TyperConstFold(Compiler *c, Node *n) {
    if (!n) return 0;
    if (n->type == NBINOP && n->binop.left && n->binop.right) {
        Node *L = n->binop.left, *R = n->binop.right;
        const char *op = n->binop.op;
        if (!op) return 0;

        /* Integer × Integer constant folding */
        if (L->type == NINT && R->type == NINT) {
            int64_t a = L->ival, b = R->ival, res = 0;
            int folded = 1;
            if      (strcmp(op, "+") == 0)             res = a + b;
            else if (strcmp(op, "-") == 0)             res = a - b;
            else if (strcmp(op, "*") == 0)             res = a * b;
            else if (strcmp(op, "/") == 0 && b != 0)  res = a / b;
            else if (strcmp(op, "%") == 0 && b != 0)  res = a % b;
            else if (strcmp(op, "&") == 0)             res = a & b;
            else if (strcmp(op, "|") == 0)             res = a | b;
            else if (strcmp(op, "^") == 0)             res = a ^ b;
            else if (strcmp(op, "<<") == 0 && b >= 0 && b < 64) res = a << b;
            else if (strcmp(op, ">>") == 0 && b >= 0 && b < 64) res = a >> b;
            else {
                /* Comparison folds to bool */
                int bres = 0;
                if      (strcmp(op, "==") == 0) bres = (a == b);
                else if (strcmp(op, "!=") == 0) bres = (a != b);
                else if (strcmp(op, "<")  == 0) bres = (a <  b);
                else if (strcmp(op, ">")  == 0) bres = (a >  b);
                else if (strcmp(op, "<=") == 0) bres = (a <= b);
                else if (strcmp(op, ">=") == 0) bres = (a >= b);
                else { folded = 0; }
                if (folded) {
                    free(n->binop.op);
                    NodeFree(L);
                    NodeFree(R);
                    n->binop.op = NULL; n->binop.left = NULL; n->binop.right = NULL;
                    n->type = NBOOL; n->ival = bres;
                    n->stype = StypeInternGet(c, STYPE_BOOL, "bool");
                    return 1;
                }
            }
            if (folded) {
                free(n->binop.op);
                NodeFree(L);
                NodeFree(R);
                n->binop.op = NULL; n->binop.left = NULL; n->binop.right = NULL;
                n->type = NINT; n->ival = res;
                n->stype = StypeInternGet(c, STYPE_INT, "int");
                return 1;
            }
        }

        /* Float x Float constant folding */
        if (L->type == NFLOAT && R->type == NFLOAT) {
            double a = L->fval, b = R->fval, res = 0.0;
            int folded = 1;
            if      (strcmp(op, "+") == 0)                   res = a + b;
            else if (strcmp(op, "-") == 0)                   res = a - b;
            else if (strcmp(op, "*") == 0)                   res = a * b;
            else if (strcmp(op, "/") == 0 && b != 0.0)      res = a / b;
            else {
                int bres = 0;
                if      (strcmp(op, "==") == 0) bres = (a == b);
                else if (strcmp(op, "!=") == 0) bres = (a != b);
                else if (strcmp(op, "<")  == 0) bres = (a <  b);
                else if (strcmp(op, ">")  == 0) bres = (a >  b);
                else if (strcmp(op, "<=") == 0) bres = (a <= b);
                else if (strcmp(op, ">=") == 0) bres = (a >= b);
                else { folded = 0; }
                if (folded) {
                    free(n->binop.op);
                    NodeFree(L);
                    NodeFree(R);
                    n->binop.op = NULL; n->binop.left = NULL; n->binop.right = NULL;
                    n->type = NBOOL; n->ival = bres;
                    n->stype = StypeInternGet(c, STYPE_BOOL, "bool");
                    return 1;
                }
            }
            if (folded) {
                free(n->binop.op);
                NodeFree(L);
                NodeFree(R);
                n->binop.op = NULL; n->binop.left = NULL; n->binop.right = NULL;
                n->type = NFLOAT; n->fval = res;
                n->stype = StypeInternGet(c, STYPE_FLOAT, "float");
                return 1;
            }
        }

        /* Identity element elimination (algebraic simplifications) */
        /* x + 0 -> x */
        if (strcmp(op, "+") == 0 && R->type == NINT && R->ival == 0) {
            Node *old_L = L;
            free(n->binop.op);
            NodeFree(R);
            *n = *old_L;
            free(old_L);
            return 1;
        }
        /* 0 + x -> x */
        if (strcmp(op, "+") == 0 && L->type == NINT && L->ival == 0) {
            Node *old_R = R;
            free(n->binop.op);
            NodeFree(L);
            *n = *old_R;
            free(old_R);
            return 1;
        }
        /* x - 0 -> x */
        if (strcmp(op, "-") == 0 && R->type == NINT && R->ival == 0) {
            Node *old_L = L;
            free(n->binop.op);
            NodeFree(R);
            *n = *old_L;
            free(old_L);
            return 1;
        }
        /* x * 1 -> x */
        if (strcmp(op, "*") == 0 && R->type == NINT && R->ival == 1) {
            Node *old_L = L;
            free(n->binop.op);
            NodeFree(R);
            *n = *old_L;
            free(old_L);
            return 1;
        }
        /* 1 * x -> x */
        if (strcmp(op, "*") == 0 && L->type == NINT && L->ival == 1) {
            Node *old_R = R;
            free(n->binop.op);
            NodeFree(L);
            *n = *old_R;
            free(old_R);
            return 1;
        }
        /* x * 0 or 0 * x -> 0 (only if pure operand) */
        if (strcmp(op, "*") == 0) {
            if (R->type == NINT && R->ival == 0 && (L->type == NINT || L->type == NFLOAT || L->type == NIDENT || L->type == NSTR)) {
                int saved_line = n->line;
                free(n->binop.op);
                NodeFree(L);
                NodeFree(R);
                memset(n, 0, sizeof(Node));
                n->type = NINT; n->line = saved_line; n->ival = 0;
                n->stype = StypeInternGet(c, STYPE_INT, "int");
                return 1;
            }
            if (L->type == NINT && L->ival == 0 && (R->type == NINT || R->type == NFLOAT || R->type == NIDENT || R->type == NSTR)) {
                int saved_line = n->line;
                free(n->binop.op);
                NodeFree(L);
                NodeFree(R);
                memset(n, 0, sizeof(Node));
                n->type = NINT; n->line = saved_line; n->ival = 0;
                n->stype = StypeInternGet(c, STYPE_INT, "int");
                return 1;
            }
        }
        /* x / 1 -> x */
        if (strcmp(op, "/") == 0 && R->type == NINT && R->ival == 1) {
            Node *old_L = L;
            free(n->binop.op);
            NodeFree(R);
            *n = *old_L;
            free(old_L);
            return 1;
        }
        /* Strength reduction: x * 2^k -> x << k (release only) */
        if (strcmp(op, "*") == 0 && R->type == NINT && R->ival > 0) {
            int64_t v = R->ival;
            if ((v & (v - 1)) == 0) { /* power of two */
                int shift = 0;
                while (v > 1) { v >>= 1; shift++; }
                R->ival = shift;
                free(n->binop.op);
                n->binop.op = strdup("<<");
                return 1;
            }
        }
        /* x / 2^k -> x >> k */
        if (strcmp(op, "/") == 0 && R->type == NINT && R->ival > 0) {
            int64_t v = R->ival;
            if ((v & (v - 1)) == 0) {
                int shift = 0;
                while (v > 1) { v >>= 1; shift++; }
                R->ival = shift;
                free(n->binop.op);
                n->binop.op = strdup(">>");
                return 1;
            }
        }

        /* Recursive descent into operands */
        TyperConstFold(c, L);
        TyperConstFold(c, R);
    }

    /* Unary const fold */
    if (n->type == NUNOP && n->unop.operand) {
        Node *operand = n->unop.operand;
        const char *op = n->unop.op;
        if (op && strcmp(op, "-") == 0) {
            if (operand->type == NINT) {
                int64_t val = -operand->ival;
                free(n->unop.op);
                NodeFree(operand);
                n->unop.op = NULL; n->unop.operand = NULL;
                n->type = NINT; n->ival = val;
                n->stype = StypeInternGet(c, STYPE_INT, "int"); return 1;
            }
            if (operand->type == NFLOAT) {
                double val = -operand->fval;
                free(n->unop.op);
                NodeFree(operand);
                n->unop.op = NULL; n->unop.operand = NULL;
                n->type = NFLOAT; n->fval = val;
                n->stype = StypeInternGet(c, STYPE_FLOAT, "float"); return 1;
            }
        }
        if (op && strcmp(op, "!") == 0 && operand->type == NBOOL) {
            int val = !operand->ival;
            free(n->unop.op);
            NodeFree(operand);
            n->unop.op = NULL; n->unop.operand = NULL;
            n->type = NBOOL; n->ival = val;
            n->stype = StypeInternGet(c, STYPE_BOOL, "bool"); return 1;
        }
    }
    return 0;
}

/* Core type inference */

static int AstAllPathsReturn(const Node *n) {
    if (!n) return 0;
    switch (n->type) {
    case NRETURN:
    case NTHROW:
        return 1;
    case NBLOCK:
    case NPROGRAM:
        for (int i = 0; i < n->block.count; i++) {
            if (AstAllPathsReturn(n->block.stmts[i])) return 1;
        }
        return 0;
    case NIF:
        return n->ifn.then && n->ifn.els &&
               AstAllPathsReturn(n->ifn.then) && AstAllPathsReturn(n->ifn.els);
    case NMATCH:
        if (n->match.count <= 0) return 0;
        for (int i = 0; i < n->match.count; i++) {
            if (!n->match.bodies || !AstAllPathsReturn(n->match.bodies[i])) return 0;
        }
        return 1;
    case NTRYCATCH:
        if (n->trycatch.finallyblock && AstAllPathsReturn(n->trycatch.finallyblock)) return 1;
        return n->trycatch.tryblock && n->trycatch.catchblock &&
               AstAllPathsReturn(n->trycatch.tryblock) && AstAllPathsReturn(n->trycatch.catchblock);
    default:
        return 0;
    }
}

static SType *TyperCheckAssignable(Compiler *c, SType *expected, SType *actual, int line) {
    if (expected && actual && expected->kind == STYPE_INT && actual->kind == STYPE_FLOAT) {
        extern int gStrictTypes;
        if (gStrictTypes || (c && c->is_static_mode)) {
            if (c) {
                fprintf(stderr, "Type error on line %d: cannot implicitly narrow 'float' to 'int'\n", line);
                c->error_count++;
                c->haderror = 1;
            }
            return NULL;
        }
    }
    return TyperUnify(c, expected, actual, line);
}

static int ExprRegionDepth(TypeEnv *env, const Node *n, int depth) {
    if (!n || depth > 64) return 0;
    switch (n->type) {
    case NIDENT: {
        TypeEnvEntry *en = n->sval ? EnvGetEntry(env, n->sval) : NULL;
        return en ? en->is_region_scoped : 0;
    }
    case NREF:
    case NMUTREF:
        return ExprRegionDepth(env, n->refnode.expr, depth + 1);
    case NUNOP:
        return ExprRegionDepth(env, n->unop.operand, depth + 1);
    case NCAST:
        return ExprRegionDepth(env, n->cast.expr, depth + 1);
    case NTUPLE: {
        int m = 0;
        for (int i = 0; i < n->tuple.count; i++) {
            int d = ExprRegionDepth(env, n->tuple.elems[i], depth + 1);
            if (d > m) m = d;
        }
        return m;
    }
    case NSTRUCTINIT: {
        int m = ExprRegionDepth(env, n->structinit.spread, depth + 1);
        for (int i = 0; i < n->structinit.fc; i++) {
            int d = ExprRegionDepth(env, n->structinit.fvals[i], depth + 1);
            if (d > m) m = d;
        }
        return m;
    }
    case NTERNARY: {
        int d1 = ExprRegionDepth(env, n->ternary.tval, depth + 1);
        int d2 = ExprRegionDepth(env, n->ternary.fval, depth + 1);
        return d1 > d2 ? d1 : d2;
    }
    default:
        return 0;
    }
}

static SType *InferNode(TyperCtx *ctx, TypeEnv *env, Node *n);
static void CheckNode(TyperCtx *ctx, TypeEnv *env, Node *n, SType *expected);
static void TyperPreregister(TyperCtx *ctx, TypeEnv *env, Node *program);

static char *TyperReadFile(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nr = fread(buf, 1, (size_t)sz, f);
    buf[nr] = '\0';
    fclose(f);
    return buf;
}

static int TyperMarkVisitedImport(TyperCtx *ctx, const char *path) {
    for (int i = 0; i < ctx->visited_import_count; i++) {
        if (strcmp(ctx->visited_imports[i], path) == 0) return 0;
    }
    char **na = (char **)realloc(ctx->visited_imports,
                                  (size_t)(ctx->visited_import_count + 1) * sizeof(char *));
    if (!na) return 0;
    ctx->visited_imports = na;
    ctx->visited_imports[ctx->visited_import_count++] = strdup(path);
    return 1;
}

static void TyperProcessImport(TyperCtx *ctx, TypeEnv *env, Node *n) {
    if (!n || !n->single.var || n->decl.isconstflag) return;
    Compiler *c = ctx->comp;
    char *resolved = PkgResolveImport(n->single.var, c ? c->currentfilepath : "");
    char finalpath[512];
    snprintf(finalpath, sizeof(finalpath), "%s", resolved ? resolved : n->single.var);
    if (resolved) free(resolved);
    if (!TyperMarkVisitedImport(ctx, finalpath)) return;
    size_t plen = strlen(finalpath);
    int is_c = n->single.is_c || (plen >= 2 && strcmp(finalpath + plen - 2, ".h") == 0);
    char *src = is_c ? AKSBindHeadersToStr(finalpath, 0, NULL) : TyperReadFile(finalpath);
    if (!src) return;
    int perr = 0;
    Node *imp_ast = Parse(src, &perr);
    free(src);
    if (perr || !imp_ast) {
        if (imp_ast) NodeFree(imp_ast);
        return;
    }
    char saved_path[512] = "";
    if (c) {
        snprintf(saved_path, sizeof(saved_path), "%s", c->currentfilepath);
        snprintf(c->currentfilepath, sizeof(c->currentfilepath), "%s", finalpath);
    }
    TyperPreregister(ctx, env, imp_ast);
    if (imp_ast->type == NPROGRAM) {
        for (int i = 0; i < imp_ast->block.count; i++) {
            InferNode(ctx, env, imp_ast->block.stmts[i]);
        }
    } else {
        InferNode(ctx, env, imp_ast);
    }
    if (c) snprintf(c->currentfilepath, sizeof(c->currentfilepath), "%s", saved_path);
    NodeFree(imp_ast);
}

static SType *TyperBuiltinRetType(Compiler *c, const char *fname) {
    if (!fname) return NULL;
    if (strcmp(fname, "assert") == 0 || strcmp(fname, "print") == 0 ||
        strcmp(fname, "println") == 0 || strcmp(fname, "panic") == 0 ||
        strcmp(fname, "push") == 0 || strcmp(fname, "sleep") == 0 ||
        strcmp(fname, "SleepMs") == 0 || strcmp(fname, "Exit") == 0 ||
        strcmp(fname, "FFIFree") == 0)
        return StypeInternGet(c, STYPE_VOID, "void");
    if (strcmp(fname, "len") == 0 || strcmp(fname, "Int") == 0 ||
        strcmp(fname, "FFILoad") == 0 || strcmp(fname, "exec") == 0)
        return StypeInternGet(c, STYPE_INT, "int");
    if (strcmp(fname, "Float") == 0)
        return StypeInternGet(c, STYPE_FLOAT, "float");
    if (strcmp(fname, "Bool") == 0 || strcmp(fname, "writefile") == 0)
        return StypeInternGet(c, STYPE_BOOL, "bool");
    if (strcmp(fname, "str") == 0 || strcmp(fname, "String") == 0 ||
        strcmp(fname, "type") == 0 || strcmp(fname, "platform") == 0 ||
        strcmp(fname, "readfile") == 0 || strcmp(fname, "format") == 0)
        return StypeInternGet(c, STYPE_STR, "str");
    if (strcmp(fname, "pop") == 0 || strcmp(fname, "FFICall") == 0)
        return StypeInternGet(c, STYPE_UNKNOWN, "");
    return NULL;
}

static SType *InferNode(TyperCtx *ctx, TypeEnv *env, Node *n) {
    if (!n) return StypeInternGet(ctx->comp, STYPE_VOID, "void");
    if (n->stype) return n->stype; /* already annotated */

    if (ctx->recursion_depth >= TYPER_MAX_RECURSION_DEPTH) {
        TyperError(ctx, n->line, "Maximum type inference recursion depth exceeded");
        return StypeInternGet(ctx->comp, STYPE_UNKNOWN, "");
    }
    ctx->recursion_depth++;

    Compiler *c = ctx->comp;
    SType *result = StypeInternGet(c, STYPE_UNKNOWN, "");

    switch (n->type) {
        case NINT:
            result = StypeInternGet(c, STYPE_INT, "int");
            break;
        case NFLOAT:
            result = StypeInternGet(c, STYPE_FLOAT, "float");
            break;
        case NBOOL:
            result = StypeInternGet(c, STYPE_BOOL, "bool");
            break;
        case NSTR:
            result = StypeInternGet(c, STYPE_STR, "str");
            break;
        case NNULL:
            result = StypeInternGet(c, STYPE_UNKNOWN, "null");
            break;

        case NIDENT: {
            SType *t = EnvGet(env, n->sval);
            if (!t) {
                if (strcmp(n->sval, "Option") == 0 || strcmp(n->sval, "Result") == 0) {
                    t = StypeInternGet(c, STYPE_UNKNOWN, n->sval);
                } else if (c) {
                    for (int i = 0; i < c->enumcount; i++) {
                        if (c->enums[i].name[0] && strcmp(c->enums[i].name, n->sval) == 0) {
                            t = StypeInternGet(c, STYPE_ENUM, n->sval);
                            break;
                        }
                    }
                    if (!t) {
                        for (int i = 0; i < c->structcount; i++) {
                            if (c->structs[i].name[0] && strcmp(c->structs[i].name, n->sval) == 0) {
                                t = StypeInternGet(c, STYPE_STRUCT, n->sval);
                                break;
                            }
                        }
                    }
                    if (!t) {
                        for (int i = 0; i < c->fncount; i++) {
                            if (c->fns[i] && c->fns[i]->name[0] && strcmp(c->fns[i]->name, n->sval) == 0) {
                                t = StypeMakeFn(c, NULL, c->fns[i]->paramcount,
                                                TyperResolveName(c, c->fns[i]->rettype));
                                break;
                            }
                        }
                    }
                }
            }
            if (!t) {
                const char *sugg = TyperSuggestEnvVar(env, n->sval);
                char msg[256];
                if (sugg) {
                    snprintf(msg, sizeof(msg), "undefined variable '%s'. Did you mean '%s'?", n->sval, sugg);
                } else {
                    snprintf(msg, sizeof(msg), "undefined variable '%s'", n->sval);
                }
                extern int gStrictTypes;
                if (gStrictTypes || (c && c->is_static_mode)) {
                    TyperError(ctx, n->line, msg);
                }
                t = StypeInternGet(c, STYPE_UNKNOWN, "");
            }
            result = t;
            break;
        }

        case NVARDECL:
        case NCONSTDECL: {
            /* let x: T = expr  or  const x: T = expr */
            SType *decl_type = NULL;
            if (n->decl.tname && n->decl.tname[0]) {
                decl_type = TyperResolveName(c, n->decl.tname);
                if (decl_type && decl_type->kind == STYPE_GENERIC) {
                    const char *sugg = TyperSuggestType(c, n->decl.tname);
                    if (sugg && strcmp(sugg, n->decl.tname) != 0) {
                        char msg[256];
                        snprintf(msg, sizeof(msg), "unknown type '%s'. Did you mean '%s'?", n->decl.tname, sugg);
                        extern int gStrictTypes;
                        if (gStrictTypes || (c && c->is_static_mode)) {
                            TyperError(ctx, n->line, msg);
                        }
                    }
                }
            }
            if (n->decl.init) {
                SType *init_type = InferNode(ctx, env, n->decl.init);
                if (decl_type) {
                    result = TyperCheckAssignable(c, decl_type, init_type, n->line);
                    if (!result) {
                        ctx->had_error = 1;
                        ctx->error_count++;
                        result = decl_type;
                    }
                } else {
                    result = init_type;
                }
            } else {
                result = decl_type ? decl_type : StypeInternGet(c, STYPE_UNKNOWN, "");
            }
            if (n->decl.name) {
                EnvSet(env, n->decl.name, result);
                if (ctx->region_depth > 0) {
                    TypeEnvEntry *en = EnvGetEntry(env, n->decl.name);
                    if (en) en->is_region_scoped = ctx->region_depth;
                }
            }
            /* Always try const folding on the init expr  -  eliminates
               dead computations before IR emission regardless of const_fn */
            if (n->decl.init) TyperConstFold(c, n->decl.init);
            break;
        }

        case NBINOP: {
            SType *lt = InferNode(ctx, env, n->binop.left);
            SType *rt = InferNode(ctx, env, n->binop.right);
            const char *op = n->binop.op;
            if (!op) { result = lt; break; }

            /* Bidirectional type propagation for untyped identifiers */
            if (lt && lt->kind == STYPE_UNKNOWN && rt && rt->kind != STYPE_UNKNOWN) {
                if (n->binop.left && n->binop.left->type == NIDENT && n->binop.left->sval) {
                    EnvSet(env, n->binop.left->sval, rt);
                    n->binop.left->stype = rt;
                    lt = rt;
                }
            } else if (rt && rt->kind == STYPE_UNKNOWN && lt && lt->kind != STYPE_UNKNOWN) {
                if (n->binop.right && n->binop.right->type == NIDENT && n->binop.right->sval) {
                    EnvSet(env, n->binop.right->sval, lt);
                    n->binop.right->stype = lt;
                    rt = lt;
                }
            }

            /* Comparison operators always return bool */
            if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
                strcmp(op, "<") == 0  || strcmp(op, ">") == 0  ||
                strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0) {
                result = StypeInternGet(c, STYPE_BOOL, "bool");
            } else if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                result = StypeInternGet(c, STYPE_BOOL, "bool");
            } else {
                /* Arithmetic / string concatenation: unify operand types */
                if (op && strcmp(op, "+") == 0 && (lt->kind == STYPE_STR || rt->kind == STYPE_STR)) {
                    result = StypeInternGet(c, STYPE_STR, "str");
                } else {
                    result = TyperUnify(c, lt, rt, n->line);
                    if (!result) {
                        ctx->had_error = 1;
                        ctx->error_count++;
                        result = lt;
                    }
                }
            }
            /* Always attempt const folding  -  regardless of const_fn.
               This propagates literals through all arithmetic chains,
               enabling strength reduction and identity elimination
               before any IR is emitted. */
            TyperConstFold(c, n);
            break;
        }

        case NCHAINEDCMP: {
            for (int i = 0; i < n->chainedcmp.count; i++) {
                if (n->chainedcmp.exprs[i]) InferNode(ctx, env, n->chainedcmp.exprs[i]);
            }
            result = StypeInternGet(c, STYPE_BOOL, "bool");
            break;
        }

        case NINC:
        case NDEC: {
            SType *sub_t = InferNode(ctx, env, n->incdec.expr);
            if (sub_t && sub_t->kind == STYPE_UNKNOWN && n->incdec.expr && n->incdec.expr->type == NIDENT && n->incdec.expr->sval) {
                sub_t = StypeInternGet(c, STYPE_INT, "int");
                EnvSet(env, n->incdec.expr->sval, sub_t);
                n->incdec.expr->stype = sub_t;
            }
            result = sub_t ? sub_t : StypeInternGet(c, STYPE_INT, "int");
            break;
        }

        case NUNOP: {
            SType *it = InferNode(ctx, env, n->unop.operand);
            const char *op = n->unop.op;
            if (op && strcmp(op, "!") == 0)
                result = StypeInternGet(c, STYPE_BOOL, "bool");
            else if (op && strcmp(op, "*") == 0 && it && (it->kind == STYPE_PTR || it->kind == STYPE_REF || it->kind == STYPE_MUTREF) && it->inner)
                result = it->inner;
            else
                result = it;
            break;
        }
        case NTERNARY: {
            InferNode(ctx, env, n->ternary.cond);
            SType *tt = InferNode(ctx, env, n->ternary.tval);
            SType *ft = InferNode(ctx, env, n->ternary.fval);
            result = TyperUnify(c, tt, ft, n->line);
            if (!result) result = tt ? tt : StypeInternGet(c, STYPE_INT, "int");
            break;
        }

        case NRETURN: {
            if (ctx->region_depth > 0 && n->single.expr &&
                ExprRegionDepth(env, n->single.expr, 0) > 0) {
                TyperError(ctx, n->line, "Affine lifetime error: region-scoped value cannot escape via return statement");
            }
            SType *ret_t = n->single.expr
                ? InferNode(ctx, env, n->single.expr)
                : StypeInternGet(c, STYPE_VOID, "void");
            if (n->single.expr) ctx->has_value_return = 1;
            if (ctx->current_fn_ret && ctx->current_fn_ret->kind != STYPE_UNKNOWN) {
                if (!TyperCheckAssignable(c, ctx->current_fn_ret, ret_t, n->line)) {
                    ctx->had_error = 1;
                    ctx->error_count++;
                }
            } else if (ctx->current_fn_ret && ctx->current_fn_ret->kind == STYPE_UNKNOWN) {
                ctx->current_fn_ret = ret_t;
            }
            result = StypeInternGet(c, STYPE_NEVER, "!");
            break;
        }

        case NPROGRAM: {
            result = StypeInternGet(c, STYPE_VOID, "void");
            for (int i = 0; i < n->block.count; i++) {
                result = InferNode(ctx, env, n->block.stmts[i]);
            }
            break;
        }

        case NIMPORT: {
            TyperProcessImport(ctx, env, n);
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NBLOCK: {
            TypeEnv *inner = EnvPush(env);
            result = StypeInternGet(c, STYPE_VOID, "void");
            for (int i = 0; i < n->block.count; i++) {
                result = InferNode(ctx, inner, n->block.stmts[i]);
            }
            EnvFreeLocal(inner);
            EnvPop(inner);
            break;
        }

        case NIF: {
            InferNode(ctx, env, n->ifn.cond);
            SType *then_t = InferNode(ctx, env, n->ifn.then);
            if (n->ifn.els) {
                SType *else_t = InferNode(ctx, env, n->ifn.els);
                result = TyperUnify(c, then_t, else_t, n->line);
                if (!result) result = then_t;
            } else {
                result = StypeInternGet(c, STYPE_VOID, "void");
            }
            break;
        }

        case NWHILE: {
            CheckNode(ctx, env, n->whilen.cond, StypeInternGet(c, STYPE_BOOL, "bool"));
            InferNode(ctx, env, n->whilen.body);
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NFOR: {
            TypeEnv *inner = EnvPush(env);
            if (n->forn.init) InferNode(ctx, inner, n->forn.init);
            if (n->forn.cond) CheckNode(ctx, inner, n->forn.cond, StypeInternGet(c, STYPE_BOOL, "bool"));
            if (n->forn.post) InferNode(ctx, inner, n->forn.post);
            if (n->forn.body) InferNode(ctx, inner, n->forn.body);
            EnvFreeLocal(inner); EnvPop(inner);
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NFORIN: {
            SType *iter_t = InferNode(ctx, env, n->forin.iter);
            SType *elem_t = StypeInternGet(c, STYPE_UNKNOWN, "");
            if (iter_t && iter_t->kind == STYPE_ARRAY) elem_t = iter_t->inner;
            TypeEnv *inner = EnvPush(env);
            if (n->forin.var) EnvSet(inner, n->forin.var, elem_t);
            InferNode(ctx, inner, n->forin.body);
            EnvFreeLocal(inner); EnvPop(inner);
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NARRLIT: {
            SType *elem_t = StypeInternGet(c, STYPE_UNKNOWN, "");
            for (int i = 0; i < n->arrlit.count; i++) {
                SType *et = InferNode(ctx, env, n->arrlit.elems[i]);
                elem_t = TyperUnify(c, elem_t, et, n->line);
            }
            if (!elem_t) elem_t = StypeInternGet(c, STYPE_UNKNOWN, "");
            result = StypeMakeArray(c, elem_t, n->arrlit.count);
            break;
        }

        case NTUPLE: {
            SType **elems = (SType**)malloc(n->tuple.count * sizeof(SType*));
            for (int i = 0; i < n->tuple.count; i++) {
                elems[i] = InferNode(ctx, env, n->tuple.elems[i]);
            }
            result = StypeMakeTuple(c, elems, n->tuple.count);
            free(elems);
            break;
        }

        case NREF: {
            SType *inner = InferNode(ctx, env, n->refnode.expr);
            result = StypeMakeRef(c, inner, 0);
            break;
        }
        case NMUTREF: {
            SType *inner = InferNode(ctx, env, n->refnode.expr);
            result = StypeMakeRef(c, inner, 1);
            break;
        }

        case NASSIGN: {
            SType *rhs = InferNode(ctx, env, n->assign.value);
            if (n->assign.target) {
                n->assign.target->stype = rhs;
                if (ctx->region_depth > 0 && n->assign.target->type == NIDENT && n->assign.value) {
                    TypeEnvEntry *target_en = EnvGetEntry(env, n->assign.target->sval);
                    int dst_reg = target_en ? target_en->is_region_scoped : 0;
                    int src_reg = ExprRegionDepth(env, n->assign.value, 0);
                    if (src_reg > dst_reg) {
                        TyperError(ctx, n->line, "Affine lifetime error: region-scoped value cannot be assigned to an outer scope variable");
                    }
                }
            }
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NCALL: {
            /* If collecting dependencies for incremental typing, track callee */
            if (ctx->collecting_deps && n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
                int found = 0;
                for (int d = 0; d < ctx->dep_count; d++) {
                    if (strcmp(ctx->current_deps[d], n->call.callee->sval) == 0) { found = 1; break; }
                }
                if (!found) {
                    if (ctx->dep_count >= ctx->dep_cap) {
                        int ncap = ctx->dep_cap > 0 ? ctx->dep_cap * 2 : 32;
                        char (*nd)[128] = (char (*)[128])realloc(ctx->current_deps, (size_t)ncap * sizeof(*ctx->current_deps));
                        if (nd) { ctx->current_deps = nd; ctx->dep_cap = ncap; }
                    }
                    if (ctx->dep_count < ctx->dep_cap) {
                        snprintf(ctx->current_deps[ctx->dep_count++], 128, "%s", n->call.callee->sval);
                    }
                }
            }
            /* Look up function return type */
            SType *callee_fn_t = NULL;
            if (n->call.callee && n->call.callee->type == NIDENT) {
                const char *fname = n->call.callee->sval;
                int found = 0;
                if (fname && fname[0] == '@') {
                    if (strcmp(fname, "@toJson") == 0 || strcmp(fname, "@debugStr") == 0 || strcmp(fname, "@typeInfo") == 0) {
                        result = StypeInternGet(c, STYPE_STR, "str");
                        found = 1;
                    } else if (strcmp(fname, "@hash") == 0) {
                        result = StypeInternGet(c, STYPE_INT, "int");
                        found = 1;
                    } else if (strcmp(fname, "@fields") == 0) {
                        result = StypeMakeArray(c, StypeInternGet(c, STYPE_STR, "str"), -1);
                        found = 1;
                    } else if (strcmp(fname, "@toBytes") == 0) {
                        result = StypeMakeArray(c, StypeInternGet(c, STYPE_INT, "int"), -1);
                        found = 1;
                    }
                }
                FnProto *found_fp = NULL;
                for (int i = 0; i < c->fncount; i++) {
                    if (c->fns[i] && strcmp(c->fns[i]->name, fname) == 0) {
                        found_fp = c->fns[i];
                        break;
                    }
                }
                TypeEnvEntry *fn_en = !found ? EnvGetEntry(env, fname) : NULL;
                if (fn_en && fn_en->stype) {
                    if (fn_en->stype->kind == STYPE_FN) {
                        callee_fn_t = fn_en->stype;
                        result = fn_en->stype->ret ? fn_en->stype->ret : StypeInternGet(c, STYPE_UNKNOWN, "");
                    } else {
                        result = fn_en->stype;
                    }
                    found = 1;
                }
                /* Look for FnProto and build callee_fn_t when not in local env */
                if (!found && found_fp) {
                    int pc = (found_fp->paramcount > 0) ? found_fp->paramcount : 0;
                    SType **pt_arr = pc > 0 ? (SType **)calloc((size_t)pc, sizeof(SType *)) : NULL;
                    if (pc == 0 || pt_arr) {
                        for (int p = 0; p < pc; p++) {
                            const char *pt = (p < 32 && found_fp->paramtypes[p][0]) ? found_fp->paramtypes[p]
                                           : (found_fp->ast && found_fp->ast->type == NFNDECL &&
                                              found_fp->ast->fn.ptypes && p < found_fp->ast->fn.pc)
                                             ? found_fp->ast->fn.ptypes[p] : NULL;
                            pt_arr[p] = (pt && pt[0]) ? TyperResolveName(c, pt)
                                                      : StypeInternGet(c, STYPE_UNKNOWN, "");
                        }
                        result = TyperResolveName(c, found_fp->rettype);
                        callee_fn_t = StypeMakeFn(c, pt_arr, pc, result);
                        free(pt_arr);
                        found = 1;
                    }
                }
                if (found && callee_fn_t && callee_fn_t->kind == STYPE_FN) {
                    extern int gStrictTypes;
                    if (gStrictTypes || (c && c->is_static_mode)) {
                        if (found_fp && found_fp->ast && found_fp->ast->type == NFNDECL) {
                            if (!found_fp->ast->fn.isvariadic) {
                                int min_pc = found_fp->paramcount;
                                while (min_pc > 0 && found_fp->ast->fn.pdefaults &&
                                       found_fp->ast->fn.pdefaults[min_pc - 1]) {
                                    min_pc--;
                                }
                                if (n->call.argc < min_pc || n->call.argc > found_fp->paramcount) {
                                    char msg[256];
                                    snprintf(msg, sizeof(msg),
                                             "function '%s' expects %d argument(s), got %d",
                                             fname, found_fp->paramcount, n->call.argc);
                                    TyperError(ctx, n->line, msg);
                                }
                            }
                        } else if (!found_fp && n->call.argc != callee_fn_t->param_count) {
                            char msg[256];
                            snprintf(msg, sizeof(msg),
                                     "function '%s' expects %d argument(s), got %d",
                                     fname, callee_fn_t->param_count, n->call.argc);
                            TyperError(ctx, n->line, msg);
                        }
                    }
                }
                if (!found) {
                    SType *bt = TyperBuiltinRetType(c, fname);
                    if (bt) {
                        result = bt;
                        found = 1;
                    }
                }
                if (!found) {
                    const char *sugg = CompSuggestFunction(c, fname);
                    if (sugg && strcmp(sugg, fname) != 0) {
                        char msg[256];
                        snprintf(msg, sizeof(msg), "undefined function '%s'. Did you mean '%s'?", fname, sugg);
                        extern int gStrictTypes;
                        if (gStrictTypes || (c && c->is_static_mode)) {
                            TyperError(ctx, n->line, msg);
                        }
                    }
                }
            } else if (n->call.callee && n->call.callee->type == NMEMBER) {
                Node *m = n->call.callee;
                if (m->member.obj && m->member.obj->type == NIDENT && m->member.field) {
                    if (strcmp(m->member.obj->sval, "Option") == 0) {
                        SType *arg_t = (n->call.argc > 0) ? InferNode(ctx, env, n->call.args[0]) : StypeInternGet(c, STYPE_UNKNOWN, "");
                        result = StypeMakeOption(c, arg_t);
                    } else if (strcmp(m->member.obj->sval, "Result") == 0) {
                        if (strcmp(m->member.field, "Ok") == 0) {
                            SType *arg_t = (n->call.argc > 0) ? InferNode(ctx, env, n->call.args[0]) : StypeInternGet(c, STYPE_UNKNOWN, "");
                            result = StypeMakeResult(c, arg_t, StypeInternGet(c, STYPE_UNKNOWN, ""));
                        } else {
                            SType *arg_t = (n->call.argc > 0) ? InferNode(ctx, env, n->call.args[0]) : StypeInternGet(c, STYPE_UNKNOWN, "");
                            result = StypeMakeResult(c, StypeInternGet(c, STYPE_UNKNOWN, ""), arg_t);
                        }
                    }
                }
                if (result->kind == STYPE_UNKNOWN) {
                    SType *mt = InferNode(ctx, env, m);
                    if (mt && mt->kind == STYPE_FN) {
                        callee_fn_t = mt;
                        result = mt->ret ? mt->ret : StypeInternGet(c, STYPE_UNKNOWN, "");
                    }
                }
            }
            /* Infer arg types and check against parameter types in strict/static mode */
            for (int i = 0; i < n->call.argc; i++) {
                SType *arg_t = InferNode(ctx, env, n->call.args[i]);
                if (callee_fn_t && callee_fn_t->kind == STYPE_FN && callee_fn_t->params && i < callee_fn_t->param_count) {
                    extern int gStrictTypes;
                    if (gStrictTypes || (c && c->is_static_mode)) {
                        SType *pt = callee_fn_t->params[i];
                        if (pt && pt->kind != STYPE_UNKNOWN) {
                            if (!TyperCheckAssignable(c, pt, arg_t, n->line)) {
                                ctx->had_error = 1;
                                ctx->error_count++;
                            }
                        }
                    }
                }
            }
            if (result->kind == STYPE_UNKNOWN) result = StypeInternGet(c, STYPE_UNKNOWN, "");
            break;
        }

        case NMEMBER: {
            SType *obj_t = InferNode(ctx, env, n->member.obj);
            if (n->member.obj && n->member.obj->type == NIDENT && n->member.field) {
                if (strcmp(n->member.obj->sval, "Option") == 0) {
                    result = StypeMakeOption(c, StypeInternGet(c, STYPE_UNKNOWN, ""));
                    break;
                }
            }
            /* Trait method lookup for dyn Trait */
            if (obj_t && obj_t->kind == STYPE_TRAIT && n->member.field) {
                int found_m = 0;
                for (int i = 0; i < c->interfacecount; i++) {
                    if (strcmp(c->interfaces[i].name, obj_t->name) == 0) {
                        CompilerInterface *inf = &c->interfaces[i];
                        for (int j = 0; j < inf->count; j++) {
                            if (inf->fnames[j] && strcmp(inf->fnames[j], n->member.field) == 0) {
                                int pc = (inf->paramcounts && inf->paramcounts[j] > 0) ? inf->paramcounts[j] : 0;
                                SType **ptypes = pc > 0 ? (SType **)calloc((size_t)pc, sizeof(SType *)) : NULL;
                                if (pc == 0 || ptypes) {
                                    for (int k = 0; k < pc; k++) {
                                        ptypes[k] = (inf->paramtypes && inf->paramtypes[j] && inf->paramtypes[j][k])
                                            ? TyperResolveName(c, inf->paramtypes[j][k])
                                            : StypeInternGet(c, STYPE_UNKNOWN, "");
                                    }
                                    SType *rt = (inf->rettypes && inf->rettypes[j])
                                        ? TyperResolveName(c, inf->rettypes[j])
                                        : StypeInternGet(c, STYPE_VOID, "void");
                                    result = StypeMakeFn(c, ptypes, pc, rt);
                                    free(ptypes);
                                    found_m = 1;
                                }
                                break;
                            }
                        }
                        if (!found_m) {
                            extern int gStrictTypes;
                            if (gStrictTypes || (c && c->is_static_mode)) {
                                char msg[256];
                                snprintf(msg, sizeof(msg), "trait '%s' has no method '%s'", obj_t->name, n->member.field);
                                TyperError(ctx, n->line, msg);
                            }
                        }
                        break;
                    }
                }
                break;
            }
            /* Unwrap reference/pointer/refinement wrappers for field lookup */
            while (obj_t && (obj_t->kind == STYPE_REF || obj_t->kind == STYPE_MUTREF ||
                             obj_t->kind == STYPE_PTR || obj_t->kind == STYPE_REFINEMENT) &&
                   obj_t->inner) {
                obj_t = obj_t->inner;
            }
            /* Field type lookup for known structs */
            if (obj_t && obj_t->kind == STYPE_STRUCT) {
                int found_f = 0;
                for (int i = 0; i < c->structcount; i++) {
                    if (strcmp(c->structs[i].name, obj_t->name) == 0) {
                        for (int j = 0; j < c->structs[i].fc; j++) {
                            if (c->structs[i].fnames && n->member.field &&
                                strcmp(c->structs[i].fnames[j], n->member.field) == 0) {
                                result = TyperResolveName(c, c->structs[i].ftypes ? c->structs[i].ftypes[j] : "");
                                found_f = 1;
                                break;
                            }
                        }
                        if (!found_f && n->member.field) {
                            const char *best_sugg = NULL;
                            int best_d = 999;
                            for (int j = 0; j < c->structs[i].fc; j++) {
                                if (!c->structs[i].fnames || !c->structs[i].fnames[j]) continue;
                                if (strcmp(c->structs[i].fnames[j], n->member.field) == 0) continue;
                                int d = CompLevenshteinDistance(n->member.field, c->structs[i].fnames[j]);
                                if (d > 0 && d < best_d && d <= (strlen(n->member.field) > 3 ? 2 : 1)) {
                                    best_d = d;
                                    best_sugg = c->structs[i].fnames[j];
                                }
                            }
                            if (best_sugg) {
                                char msg[256];
                                snprintf(msg, sizeof(msg), "struct '%s' has no field '%s'. Did you mean '%s'?",
                                         obj_t->name, n->member.field, best_sugg);
                                extern int gStrictTypes;
                                if (gStrictTypes || (c && c->is_static_mode)) {
                                    TyperError(ctx, n->line, msg);
                                }
                            }
                        }
                        break;
                    }
                }
            }
            break;
        }

        case NINDEX: {
            SType *arr_t = InferNode(ctx, env, n->index.arr);
            InferNode(ctx, env, n->index.idx);
            if (arr_t && arr_t->kind == STYPE_ARRAY && arr_t->inner)
                result = arr_t->inner;
            else if (arr_t && arr_t->kind == STYPE_TUPLE && n->index.idx && n->index.idx->type == NINT) {
                int idx = (int)n->index.idx->ival;
                if (idx >= 0 && idx < arr_t->param_count) {
                    result = arr_t->params[idx];
                }
            }
            break;
        }

        case NNEW: {
            const char *struct_name = n->newobj.name ? n->newobj.name : "Object";
            result = TyperResolveName(c, struct_name);
            break;
        }

        case NFNDECL: {
            TypeEnv *inner = EnvPush(env);
            SType *ret_t = n->fn.ret ? TyperResolveName(c, n->fn.ret)
                                     : StypeInternGet(c, STYPE_UNKNOWN, "");
            int pc_safe = n->fn.pc > 0 ? n->fn.pc : 0;
            SType **param_stypes = pc_safe > 0 ? (SType **)calloc((size_t)pc_safe, sizeof(SType *)) : NULL;
            for (int i = 0; i < pc_safe; i++) {
                const char *pname = (n->fn.pnames) ? n->fn.pnames[i] : NULL;
                const char *ptype = (n->fn.ptypes) ? n->fn.ptypes[i] : NULL;
                SType *pt = (ptype && ptype[0]) ? TyperResolveName(c, ptype)
                                                : StypeInternGet(c, STYPE_UNKNOWN, "");
                if (param_stypes) param_stypes[i] = pt;
                if (pname) EnvSet(inner, pname, pt);
            }
            uint64_t body_hash = TyperComputeNodeHash(n->fn.body);
            for (int i = 0; i < pc_safe; i++) {
                const char *pt = (n->fn.ptypes && n->fn.ptypes[i]) ? n->fn.ptypes[i] : "";
                for (const char *p = pt; *p; p++) body_hash = (body_hash ^ (uint8_t)*p) * 0x100000001b3ULL;
            }
            for (const char *p = (n->fn.ret ? n->fn.ret : ""); *p; p++) body_hash = (body_hash ^ (uint8_t)*p) * 0x100000001b3ULL;
            if (c && c->currentfilepath[0]) {
                for (const char *p = c->currentfilepath; *p; p++) body_hash = (body_hash ^ (uint8_t)*p) * 0x100000001b3ULL;
            }
            FnSigEntry *cached = n->fn.name ? TyperLookupSig(c, n->fn.name) : NULL;
            if (!c->is_static_mode && !n->fn.body && cached && cached->is_valid &&
                cached->body_hash == body_hash && TyperIsSigValid(c, cached)) {
                if (cached->ret_type) ret_t = cached->ret_type;
                result = StypeMakeFn(c, cached->param_types, cached->param_count, ret_t);
                n->stype = result;
                free(param_stypes);
                EnvFreeLocal(inner); EnvPop(inner);
                if (n->fn.name) EnvSet(env, n->fn.name, result);
                break;
            }
            SType *saved_ret = ctx->current_fn_ret;
            int saved_has_val_ret = ctx->has_value_return;
            ctx->current_fn_ret = ret_t;
            ctx->has_value_return = 0;
            int saved_const = ctx->in_const_fn;
            if (n->fn.name && strncmp(n->fn.name, "const_", 6) == 0) ctx->in_const_fn = 1;
            int saved_collecting = ctx->collecting_deps;
            int saved_dep_count = ctx->dep_count, saved_dep_cap = ctx->dep_cap;
            char (*saved_deps)[128] = ctx->current_deps;
            ctx->collecting_deps = 1; ctx->current_deps = NULL; ctx->dep_count = 0; ctx->dep_cap = 0;
            if (n->fn.body) InferNode(ctx, inner, n->fn.body);
            if (ret_t->kind == STYPE_UNKNOWN && ctx->current_fn_ret && ctx->current_fn_ret->kind != STYPE_UNKNOWN) {
                ret_t = ctx->current_fn_ret;
            }
            if (ret_t->kind == STYPE_UNKNOWN && !ctx->has_value_return) {
                ret_t = StypeInternGet(c, STYPE_VOID, "void");
            }
            {
                extern int gStrictTypes;
                if ((gStrictTypes || (c && c->is_static_mode)) && n->fn.body &&
                    n->fn.ret && n->fn.ret[0] &&
                    ret_t->kind != STYPE_VOID && ret_t->kind != STYPE_UNKNOWN &&
                    !AstAllPathsReturn(n->fn.body)) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             "function '%s' does not return a value on all control-flow paths",
                             n->fn.name ? n->fn.name : "<anon>");
                    TyperError(ctx, n->line, msg);
                }
            }
            for (int i = 0; i < pc_safe; i++) {
                const char *pname = (n->fn.pnames) ? n->fn.pnames[i] : NULL;
                if (pname && param_stypes) {
                    SType *inferred_pt = EnvGet(inner, pname);
                    if (inferred_pt && inferred_pt->kind != STYPE_UNKNOWN) param_stypes[i] = inferred_pt;
                }
            }
            if (n->fn.name) {
                TyperStoreSig(c, n->fn.name, body_hash, ret_t, param_stypes,
                              pc_safe, ctx->current_deps, ctx->dep_count);
            }
            free(ctx->current_deps);
            ctx->collecting_deps = saved_collecting; ctx->current_deps = saved_deps;
            ctx->dep_count = saved_dep_count; ctx->dep_cap = saved_dep_cap;
            ctx->current_fn_ret = saved_ret;
            ctx->has_value_return = saved_has_val_ret;
            ctx->in_const_fn = saved_const;
            result = StypeMakeFn(c, param_stypes, param_stypes ? pc_safe : 0, ret_t);
            free(param_stypes);
            n->stype = result;
            EnvFreeLocal(inner); EnvPop(inner);
            if (n->fn.name) EnvSet(env, n->fn.name, result);
            break;
        }

        case NUNSAFE: {
            /* unsafe { block }  -  type of block, borrow checker suspended */
            int saved = ctx->in_unsafe;
            ctx->in_unsafe = 1;
            if (n->single.expr) result = InferNode(ctx, env, n->single.expr);
            ctx->in_unsafe = saved;
            break;
        }

        case NCONST_EVAL: {
            if (n->single.expr) {
                int saved = ctx->in_const_fn;
                ctx->in_const_fn = 1;
                result = InferNode(ctx, env, n->single.expr);
                TyperConstFold(c, n->single.expr);
                ctx->in_const_fn = saved;
            }
            break;
        }

        case NMATCH: {
            /* Infer subject, then check exhaustiveness */
            SType *subj_t = InferNode(ctx, env, n->match.expr);
            if (subj_t && subj_t->kind == STYPE_ENUM && c) {
                int enumidx = -1;
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, subj_t->name) == 0) {
                        enumidx = i; break;
                    }
                }
                if (enumidx >= 0) {
                    CompilerEnum *en = &c->enums[enumidx];
                    int haswildcard = 0;
                    for (int i = 0; i < n->match.count; i++) {
                        Node *pat = n->match.patterns[i];
                        if (pat && pat->type == NIDENT &&
                            (strcmp(pat->sval, "_") == 0 || strcmp(pat->sval, "default") == 0 || strcmp(pat->sval, "else") == 0)) {
                            haswildcard = 1; break;
                        }
                    }
                    if (!haswildcard) {
                        char missingbuf[512] = "";
                        int missingcount = 0;
                        for (int m = 0; m < en->count; m++) {
                            int matched = 0;
                            for (int i = 0; i < n->match.count; i++) {
                                Node *pat = n->match.patterns[i];
                                if (!pat) continue;
                                if (n->match.guards && n->match.guards[i] != NULL) continue;
                                if (pat->type == NCALL) {
                                    if (pat->call.callee->type == NMEMBER && strcmp(pat->call.callee->member.field, en->members[m]) == 0) {
                                        matched = 1; break;
                                    }
                                    if (pat->call.callee->type == NIDENT && strcmp(pat->call.callee->sval, en->members[m]) == 0) {
                                        matched = 1; break;
                                    }
                                } else if (pat->type == NMEMBER) {
                                    if (strcmp(pat->member.field, en->members[m]) == 0) {
                                        matched = 1; break;
                                    }
                                } else if (pat->type == NIDENT) {
                                    if (strcmp(pat->sval, en->members[m]) == 0) {
                                        matched = 1; break;
                                    }
                                }
                            }
                            if (!matched) {
                                if (missingcount > 0 && strlen(missingbuf) + 2 < sizeof(missingbuf)) {
                                    strcat(missingbuf, ", ");
                                }
                                strncat(missingbuf, en->members[m], sizeof(missingbuf) - strlen(missingbuf) - 1);
                                missingcount++;
                            }
                        }
                        if (missingcount > 0) {
                            char warnmsg[1024];
                            snprintf(warnmsg, sizeof(warnmsg), "Non-exhaustive match on enum '%s': missing variant(s): %s", en->name, missingbuf);
                            extern int gStrictTypes;
                            if (gStrictTypes) {
                                TyperError(ctx, n->line, warnmsg);
                            } else {
                                TyperWarn(ctx, n->line, warnmsg);
                            }
                        }
                    }
                }
            }
            SType *arm_t = StypeInternGet(c, STYPE_UNKNOWN, "");
            for (int i = 0; i < n->match.count; i++) {
                TypeEnv *inner = EnvPush(env);
                Node *pat = n->match.patterns[i];
                if (pat && pat->type == NCALL && pat->call.callee && pat->call.callee->type == NMEMBER) {
                    if (pat->call.argc > 0 && pat->call.args[0]->type == NIDENT) {
                        SType *bind_t = (subj_t && subj_t->inner) ? subj_t->inner : StypeInternGet(c, STYPE_UNKNOWN, "");
                        if (pat->call.callee->member.field && strcmp(pat->call.callee->member.field, "Err") == 0 && subj_t && subj_t->inner2) {
                            bind_t = subj_t->inner2;
                        }
                        EnvSet(inner, pat->call.args[0]->sval, bind_t);
                    }
                }
                if (n->match.bodies[i]) {
                    SType *bt = InferNode(ctx, inner, n->match.bodies[i]);
                    arm_t = TyperUnify(c, arm_t, bt, n->line);
                }
                EnvFreeLocal(inner); EnvPop(inner);
            }
            result = arm_t ? arm_t : StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NPRINT: {
            if (n->single.expr) InferNode(ctx, env, n->single.expr);
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NEXPRSTMT: {
            result = InferNode(ctx, env, n->single.expr);
            break;
        }

        case NAWAIT: {
            /* await task: type of the task result */
            SType *t = InferNode(ctx, env, n->awaitn.expr);
            /* Unwrap future/task wrapper  -  for now, pass through */
            result = t;
            break;
        }

        case NSPAWN: {
            result = StypeInternGet(c, STYPE_UNKNOWN, "task");
            if (n->spawnn.expr) InferNode(ctx, env, n->spawnn.expr);
            break;
        }

        case NTRYPROPAGATE: {
            SType *t = InferNode(ctx, env, n->single.expr);
            if (t && (t->kind == STYPE_OPTION || t->kind == STYPE_RESULT)) {
                result = t->inner ? t->inner : StypeInternGet(c, STYPE_UNKNOWN, "");
            } else {
                result = StypeInternGet(c, STYPE_UNKNOWN, "");
            }
            break;
        }

        case NCAST: {
            SType *src_t = n->cast.expr ? InferNode(ctx, env, n->cast.expr) : StypeInternGet(c, STYPE_UNKNOWN, "");
            result = TyperResolveName(c, n->cast.targettype);
            if (result && result->kind == STYPE_TRAIT && src_t &&
                src_t->kind != STYPE_UNKNOWN && src_t->kind != STYPE_GENERIC) {
                int ok = (src_t->kind == STYPE_TRAIT && strcmp(src_t->name, result->name) == 0) ||
                         (src_t->kind == STYPE_STRUCT && TyperCheckTraitImpl(c, src_t->name, result->name));
                if (!ok) {
                    extern int gStrictTypes;
                    if (gStrictTypes || (c && c->is_static_mode)) {
                        char sa[64], msg[512];
                        StypeName(src_t, sa, sizeof(sa));
                        snprintf(msg, sizeof(msg), "cannot cast '%.63s' to 'dyn %.127s': struct does not implement trait '%.127s'",
                                 sa, result->name, result->name);
                        TyperError(ctx, n->line, msg);
                    }
                }
            }
            break;
        }

        case NSTRUCTINIT: {
            const char *tname = n->structinit.typename ? n->structinit.typename : "Object";
            if (n->structinit.spread) InferNode(ctx, env, n->structinit.spread);
            const CompilerStruct *cs = NULL;
            if (c) {
                for (int si = 0; si < c->structcount; si++) {
                    if (strcmp(c->structs[si].name, tname) == 0) { cs = &c->structs[si]; break; }
                }
            }
            for (int i = 0; i < n->structinit.fc; i++) {
                SType *ft = InferNode(ctx, env, n->structinit.fvals[i]);
                if (cs && n->structinit.fnames[i]) {
                    for (int f = 0; f < cs->fc; f++) {
                        if (cs->fnames[f] && strcmp(cs->fnames[f], n->structinit.fnames[i]) == 0) {
                            SType *decl_ft = TyperResolveName(c, cs->ftypes[f]);
                            if (!TyperUnify(c, decl_ft, ft, n->line)) {
                                ctx->had_error = 1;
                                ctx->error_count++;
                            }
                            break;
                        }
                    }
                }
            }
            result = TyperResolveName(c, tname);
            break;
        }

        case NDESTRUCTARR: {
            SType *vt = n->destructarr.value ? InferNode(ctx, env, n->destructarr.value) : StypeInternGet(c, STYPE_UNKNOWN, "");
            for (int i = 0; i < n->destructarr.count; i++) {
                SType *et = StypeInternGet(c, STYPE_UNKNOWN, "");
                if (vt && vt->kind == STYPE_TUPLE && vt->params && i < vt->param_count) et = vt->params[i];
                else if (vt && vt->kind == STYPE_ARRAY && vt->inner) et = vt->inner;
                if (n->destructarr.names && n->destructarr.names[i]) EnvSet(env, n->destructarr.names[i], et);
            }
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NDESTRUCTOBJ: {
            SType *vt = n->destructobj.value ? InferNode(ctx, env, n->destructobj.value) : StypeInternGet(c, STYPE_UNKNOWN, "");
            const CompilerStruct *cs = NULL;
            if (c && vt && vt->kind == STYPE_STRUCT) {
                for (int si = 0; si < c->structcount; si++) {
                    if (strcmp(c->structs[si].name, vt->name) == 0) { cs = &c->structs[si]; break; }
                }
            }
            for (int i = 0; i < n->destructobj.count; i++) {
                SType *ft = StypeInternGet(c, STYPE_UNKNOWN, "");
                if (cs && n->destructobj.keys && n->destructobj.keys[i]) {
                    for (int f = 0; f < cs->fc; f++) {
                        if (cs->fnames[f] && strcmp(cs->fnames[f], n->destructobj.keys[i]) == 0) {
                            ft = TyperResolveName(c, cs->ftypes[f]);
                            break;
                        }
                    }
                }
                if (n->destructobj.aliases && n->destructobj.aliases[i]) {
                    EnvSet(env, n->destructobj.aliases[i], ft);
                }
            }
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NSTRUCTDECL:
        case NINTERFACEDECL:
        case NENUMDECL:
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;

        case NREGION: {
            TypeEnv *inner = EnvPush(env);
            ctx->region_depth++;
            if (n->region.name) {
                SType *reg_t = StypeInternGet(c, STYPE_STRUCT, "RegionScope");
                EnvSet(inner, n->region.name, reg_t);
                TypeEnvEntry *en = EnvGetEntry(inner, n->region.name);
                if (en) en->is_region_scoped = 1;
            }
            if (n->region.body) {
                InferNode(ctx, inner, n->region.body);
            }
            ctx->region_depth--;
            EnvFreeLocal(inner);
            EnvPop(inner);
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
        }

        case NPERFORM:
            for (int i = 0; i < n->performn.argcount; i++) {
                InferNode(ctx, env, n->performn.args[i]);
            }
            result = StypeInternGet(c, STYPE_UNKNOWN, "");
            break;

        case NHANDLE:
            result = n->handlen.body ? InferNode(ctx, env, n->handlen.body) : StypeInternGet(c, STYPE_UNKNOWN, "");
            for (int i = 0; i < n->handlen.count; i++) {
                if (n->handlen.handlers[i]) InferNode(ctx, env, n->handlen.handlers[i]);
            }
            break;

        case NRESUME:
            result = n->resumen.expr ? InferNode(ctx, env, n->resumen.expr) : StypeInternGet(c, STYPE_VOID, "void");
            break;

        default:
            /* For all other node types, recursively infer children */
            result = StypeInternGet(c, STYPE_VOID, "void");
            break;
    }

    n->stype = result;
    ctx->recursion_depth--;
    return result;
}

static void CheckNode(TyperCtx *ctx, TypeEnv *env, Node *n, SType *expected) {
    SType *actual = InferNode(ctx, env, n);
    SType *unified = TyperUnify(ctx->comp, expected, actual, n->line);
    if (!unified && expected->kind != STYPE_UNKNOWN && actual->kind != STYPE_UNKNOWN) {
        char ea[64], aa[64];
        StypeName(expected, ea, sizeof(ea));
        StypeName(actual, aa, sizeof(aa));
        char msg[256];
        snprintf(msg, sizeof(msg), "expected type '%s', found '%s'", ea, aa);
        TyperErrorNode(ctx, n, msg);
    }
    if (unified) n->stype = unified;
}


/* AST Optimization Pass (DCE, Constant Branch Pruning) */

static void TyperOptimizeAST(Node *n) {
    if (!n) return;
    switch (n->type) {
        case NBLOCK: case NPROGRAM: {
            int write_idx = 0;
            for (int i = 0; i < n->block.count; i++) {
                Node *s = n->block.stmts[i];
                TyperOptimizeAST(s);
                n->block.stmts[write_idx++] = s;
                /* Dead code elimination: prune remaining statements after a return/throw */
                if (s && (s->type == NRETURN || s->type == NTHROW)) {
                    break;
                }
            }
            n->block.count = write_idx;
            break;
        }
        case NIF: {
            TyperOptimizeAST(n->ifn.cond);
            TyperOptimizeAST(n->ifn.then);
            TyperOptimizeAST(n->ifn.els);
            /* Simplify constant boolean branch */
            if (n->ifn.cond && n->ifn.cond->type == NBOOL) {
                if (n->ifn.cond->ival) {
                    /* Replace if(true) with then-branch */
                    if (n->ifn.then) *n = *n->ifn.then;
                } else {
                    /* Replace if(false) with else-branch (or empty block if no else) */
                    if (n->ifn.els) *n = *n->ifn.els;
                }
            }
            break;
        }
        case NFNDECL:
            if (n->fn.body) TyperOptimizeAST(n->fn.body);
            break;
        case NWHILE:
            if (n->whilen.cond) TyperOptimizeAST(n->whilen.cond);
            if (n->whilen.body) TyperOptimizeAST(n->whilen.body);
            break;
        case NFOR:
            if (n->forn.init) TyperOptimizeAST(n->forn.init);
            if (n->forn.cond) TyperOptimizeAST(n->forn.cond);
            if (n->forn.post) TyperOptimizeAST(n->forn.post);
            if (n->forn.body) TyperOptimizeAST(n->forn.body);
            break;
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                if (n->chainedcmp.exprs[i]) TyperOptimizeAST(n->chainedcmp.exprs[i]);
            }
            break;
        case NINC:
        case NDEC:
            if (n->incdec.expr) TyperOptimizeAST(n->incdec.expr);
            break;
        default:
            break;
    }
}

/* Pass 1: Pre-register top-level interfaces, structs, enums, functions, and imports */
static void TyperPreregister(TyperCtx *ctx, TypeEnv *env, Node *program) {
    if (!program || !ctx || !ctx->comp) return;
    Compiler *c = ctx->comp;
    if (program->type != NPROGRAM && program->type != NBLOCK) return;
    for (int i = 0; i < program->block.count; i++) {
        Node *n = program->block.stmts[i];
        if (!n) continue;
        if (n->type == NIMPORT && n->single.var && !n->decl.isconstflag) {
            TyperProcessImport(ctx, env, n);
        } else if (n->type == NINTERFACEDECL && n->interfacedecl.name) {
            int found = 0;
            for (int k = 0; k < c->interfacecount; k++) {
                if (strcmp(c->interfaces[k].name, n->interfacedecl.name) == 0) { found = 1; break; }
            }
            if (!found) {
                COMP_ENSURE_CAP(c->interfaces, c->interfacecount, c->interfacecap, CompilerInterface);
                CompilerInterface *inf = &c->interfaces[c->interfacecount++];
                memset(inf, 0, sizeof(*inf));
                snprintf(inf->name, sizeof(inf->name), "%s", n->interfacedecl.name);
                inf->count = n->interfacedecl.count;
                if (inf->count > 0) {
                    inf->fnames = calloc((size_t)inf->count, sizeof(char *));
                    inf->rettypes = calloc((size_t)inf->count, sizeof(char *));
                    inf->paramtypes = calloc((size_t)inf->count, sizeof(char **));
                    inf->paramnames = calloc((size_t)inf->count, sizeof(char **));
                    inf->paramcounts = calloc((size_t)inf->count, sizeof(int));
                    inf->hasdefault = calloc((size_t)inf->count, sizeof(int));
                    inf->defaultbodies = calloc((size_t)inf->count, sizeof(Node *));
                    for (int m = 0; m < inf->count; m++) {
                        inf->fnames[m] = n->interfacedecl.fnames[m] ? strdup(n->interfacedecl.fnames[m]) : strdup("");
                        inf->rettypes[m] = n->interfacedecl.rettypes[m] ? strdup(n->interfacedecl.rettypes[m]) : strdup("void");
                        int pc = n->interfacedecl.paramcounts ? n->interfacedecl.paramcounts[m] : 0;
                        inf->paramcounts[m] = pc;
                        inf->hasdefault[m] = n->interfacedecl.hasdefault ? n->interfacedecl.hasdefault[m] : 0;
                        if (pc > 0) {
                            inf->paramtypes[m] = calloc((size_t)pc, sizeof(char *));
                            inf->paramnames[m] = calloc((size_t)pc, sizeof(char *));
                            for (int p = 0; p < pc; p++) {
                                inf->paramtypes[m][p] = n->interfacedecl.paramtypes[m][p] ? strdup(n->interfacedecl.paramtypes[m][p]) : strdup("any");
                                inf->paramnames[m][p] = n->interfacedecl.paramnames[m][p] ? strdup(n->interfacedecl.paramnames[m][p]) : strdup("arg");
                            }
                        }
                    }
                }
            }
        } else if (n->type == NSTRUCTDECL && n->strct.name && n->strct.tpc == 0) {
            int found = 0;
            for (int k = 0; k < c->structcount; k++) {
                if (strcmp(c->structs[k].name, n->strct.name) == 0) { found = 1; break; }
            }
            if (!found) {
                COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct);
                CompilerStruct *s = &c->structs[c->structcount++];
                memset(s, 0, sizeof(*s));
                snprintf(s->name, sizeof(s->name), "%s", n->strct.name);
                s->fc = n->strct.fc;
                if (s->fc > 0) {
                    s->fnames = calloc((size_t)s->fc, sizeof(char *));
                    s->ftypes = calloc((size_t)s->fc, sizeof(char *));
                    for (int f = 0; f < s->fc; f++) {
                        s->fnames[f] = n->strct.fnames[f] ? strdup(n->strct.fnames[f]) : strdup("");
                        s->ftypes[f] = n->strct.ftypes[f] ? strdup(n->strct.ftypes[f]) : strdup("any");
                    }
                }
                s->ic = n->strct.ic;
                if (s->ic > 0) {
                    s->interfaces = calloc((size_t)s->ic, sizeof(char *));
                    for (int k = 0; k < s->ic; k++) {
                        s->interfaces[k] = n->strct.interfaces[k] ? strdup(n->strct.interfaces[k]) : strdup("");
                    }
                }
            }
        } else if (n->type == NENUMDECL && n->enumdecl.name) {
            int found = 0;
            for (int k = 0; k < c->enumcount; k++) {
                if (strcmp(c->enums[k].name, n->enumdecl.name) == 0) { found = 1; break; }
            }
            if (!found) {
                COMP_ENSURE_CAP(c->enums, c->enumcount, c->enumcap, CompilerEnum);
                CompilerEnum *en = &c->enums[c->enumcount++];
                memset(en, 0, sizeof(*en));
                snprintf(en->name, sizeof(en->name), "%s", n->enumdecl.name);
                en->count = n->enumdecl.count;
                en->isadt = n->enumdecl.isadt;
                if (en->count > 0) {
                    en->members = calloc((size_t)en->count, sizeof(char *));
                    en->values = calloc((size_t)en->count, sizeof(int64_t));
                    for (int m = 0; m < en->count; m++) {
                        en->members[m] = n->enumdecl.members[m] ? strdup(n->enumdecl.members[m]) : strdup("");
                        en->values[m] = n->enumdecl.values ? n->enumdecl.values[m] : 0;
                    }
                }
            }
        } else if (n->type == NFNDECL && n->fn.name) {
            int pc = (n->fn.pc > 0) ? n->fn.pc : 0;
            SType **ptypes = pc > 0 ? (SType **)calloc((size_t)pc, sizeof(SType *)) : NULL;
            if (pc > 0 && !ptypes) {
                TyperError(ctx, n->line, "Out of memory registering function signature");
            } else {
                for (int p = 0; p < pc; p++) {
                    const char *pt = (n->fn.ptypes && n->fn.ptypes[p]) ? n->fn.ptypes[p] : NULL;
                    ptypes[p] = (pt && pt[0]) ? TyperResolveName(c, pt) : StypeInternGet(c, STYPE_UNKNOWN, "");
                }
                SType *rt = n->fn.ret ? TyperResolveName(c, n->fn.ret) : StypeInternGet(c, STYPE_UNKNOWN, "");
                EnvSet(env, n->fn.name, StypeMakeFn(c, ptypes, pc, rt));
                free(ptypes);
            }
        }
    }
    /* Verify implemented traits once interfaces & structs are all registered */
    extern int gStrictTypes;
    if (gStrictTypes || c->is_static_mode) {
        for (int i = 0; i < program->block.count; i++) {
            Node *n = program->block.stmts[i];
            if (n && n->type == NSTRUCTDECL && n->strct.name && n->strct.tpc == 0 && n->strct.ic > 0) {
                for (int k = 0; k < n->strct.ic; k++) {
                    if (n->strct.interfaces[k] &&
                        !TyperCheckTraitImpl(c, n->strct.name, n->strct.interfaces[k])) {
                        char msg[256];
                        snprintf(msg, sizeof(msg),
                                 "struct '%s' does not implement required members of trait '%s'",
                                 n->strct.name, n->strct.interfaces[k]);
                        TyperError(ctx, n->line, msg);
                    }
                }
            }
        }
    }
}

/* Public entry point */

int TyperRun(Compiler *c, Node *program) {
    TyperCtx ctx = {0};
    ctx.comp = c;
    TypeEnv root = {0};
    ctx.env = &root;
    ctx.current_fn_ret = StypeInternGet(c, STYPE_VOID, "void");

    /* Load incremental signature cache if present (disabled in static mode) */
    if (!c || !c->is_static_mode) {
        TyperLoadSigCache(c, ".akscache/signatures.bin");
    }

    /* Pre-intern primitive types */
    StypeInternGet(c, STYPE_INT, "int");
    StypeInternGet(c, STYPE_FLOAT, "float");
    StypeInternGet(c, STYPE_BOOL, "bool");
    StypeInternGet(c, STYPE_STR, "str");
    StypeInternGet(c, STYPE_VOID, "void");
    StypeInternGet(c, STYPE_NEVER, "!");

    /* Pass 1: Pre-register declarations and resolve imports */
    if (program) TyperPreregister(&ctx, &root, program);

    /* Infer all top-level nodes */
    if (program && program->type == NPROGRAM) {
        for (int i = 0; i < program->block.count; i++) {
            InferNode(&ctx, &root, program->block.stmts[i]);
        }
    } else if (program) {
        InferNode(&ctx, &root, program);
    }

    /* Run AST-level optimization pass */
    if (program) {
        TyperOptimizeAST(program);
    }

    /* Flush local root env and visited import cache */
    EnvFreeLocal(&root);
    for (int i = 0; i < ctx.visited_import_count; i++) {
        free(ctx.visited_imports[i]);
    }
    free(ctx.visited_imports);
    free(ctx.current_deps);

    int total_errs = ctx.error_count + (c ? c->error_count : 0);
    if (total_errs > 0) {
        fprintf(stderr, "Type checking failed: %d error(s) found.\n", total_errs);
    } else if (!c || !c->is_static_mode) {
        TyperSaveSigCache(c, ".akscache/signatures.bin");
    }
    return (ctx.had_error || (c && c->haderror)) ? 0 : 1;
}

SType *TyperInfer(Compiler *c, Node *n) {
    TyperCtx ctx = {0};
    ctx.comp = c;
    TypeEnv root = {0};
    ctx.env = &root;
    ctx.current_fn_ret = StypeInternGet(c, STYPE_VOID, "void");
    SType *t = InferNode(&ctx, &root, n);
    if (c && ctx.had_error) {
        c->haderror = 1;
        c->error_count += ctx.error_count;
    }
    EnvFreeLocal(&root);
    free(ctx.current_deps);
    return t;
}

SType *TyperLookupVar(Compiler *c, const char *name) {
    if (!c || !name) return NULL;
    for (int i = c->static_local_count - 1; i >= 0; i--) {
        if (strcmp(c->static_locals[i].name, name) == 0) {
            return c->static_locals[i].stype;
        }
    }
    return StypeInternGet(c, STYPE_UNKNOWN, "");
}

static void MonoSanitizeIdent(const char *src, char *dst, size_t cap) {
    size_t out = 0;
    if (!src || !src[0]) {
        snprintf(dst, cap, "any");
        return;
    }
    for (size_t i = 0; src[i] && out + 1 < cap; i++) {
        unsigned char ch = (unsigned char)src[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_') {
            dst[out++] = (char)ch;
        } else {
            if (out == 0 || dst[out - 1] != '_') dst[out++] = '_';
        }
    }
    while (out > 1 && dst[out - 1] == '_') out--;
    dst[out] = '\0';
    if (out == 0) snprintf(dst, cap, "any");
}

/* Instantiate a specialized copy of a generic function AST with concrete
   type arguments, substitute type parameters across signature and body, and
   compile the specialized FnProto (cached in Compiler.mono_cache). */
int TyperMono(Compiler *c, Node *fn_node, SType **arg_types, int argc, int call_line) {
    if (!c || !fn_node || fn_node->type != NFNDECL) return -1;
    const char *base_name = (fn_node->fn.name && fn_node->fn.name[0]) ? fn_node->fn.name : "__anon";

    int use_argc = (argc > 0) ? argc : 0;
    char (*arg_tstrs)[64] = NULL;
    if (use_argc > 0) {
        arg_tstrs = (char (*)[64])calloc((size_t)use_argc, sizeof(*arg_tstrs));
        if (!arg_tstrs) {
            CompError(c, call_line, "Out of memory during generic monomorphization");
            return -1;
        }
    }

    uint64_t full_hash = 0xcbf29ce484222325ULL;
    for (const char *p = base_name; *p; p++) full_hash = (full_hash ^ (uint8_t)*p) * 0x100000001b3ULL;
    for (int i = 0; i < use_argc; i++) {
        if (arg_types && arg_types[i]) StypeName(arg_types[i], arg_tstrs[i], sizeof(arg_tstrs[i]));
        else snprintf(arg_tstrs[i], sizeof(arg_tstrs[i]), "any");
        for (const char *p = arg_tstrs[i]; *p; p++) full_hash = (full_hash ^ (uint8_t)*p) * 0x100000001b3ULL;
        full_hash = (full_hash ^ ',') * 0x100000001b3ULL;
    }

    char key[256];
    char mangled[112];
    int mangled_trunc = (strlen(base_name) > 64 || use_argc > 16);
    size_t klen = (size_t)snprintf(key, sizeof(key), "%.96s<", base_name);
    if (klen >= sizeof(key)) klen = sizeof(key) - 1;
    size_t mlen = (size_t)snprintf(mangled, sizeof(mangled) - 10, "%.64s", base_name);
    if (mlen >= sizeof(mangled) - 10) {
        mlen = sizeof(mangled) - 11;
        mangled_trunc = 1;
    }

    for (int i = 0; i < use_argc; i++) {
        if (klen + 1 < sizeof(key)) {
            int n = snprintf(key + klen, sizeof(key) - klen, "%s%.63s",
                             (i > 0) ? "," : "", arg_tstrs[i]);
            if (n > 0) {
                klen += (size_t)n;
                if (klen >= sizeof(key)) klen = sizeof(key) - 1;
            }
        }
        char clean[64];
        MonoSanitizeIdent(arg_tstrs[i], clean, sizeof(clean));
        size_t clen = strlen(clean);
        if (!mangled_trunc && mlen + 1 + clen < sizeof(mangled) - 10) {
            mangled[mlen++] = '_';
            memcpy(mangled + mlen, clean, clen);
            mlen += clen;
            mangled[mlen] = '\0';
        } else {
            mangled_trunc = 1;
            if (mlen + 1 < sizeof(mangled) - 10) {
                size_t rem = (sizeof(mangled) - 10) - mlen;
                int n = snprintf(mangled + mlen, rem, "_%.63s", clean);
                if (n > 0) {
                    mlen += (size_t)n;
                    if (mlen >= sizeof(mangled) - 10) mlen = sizeof(mangled) - 11;
                }
            }
        }
    }
    if (klen + 20 < sizeof(key)) {
        snprintf(key + klen, sizeof(key) - klen, ">#%08llx", (unsigned long long)(full_hash & 0xFFFFFFFFULL));
    } else {
        snprintf(key + sizeof(key) - 11, 11, ">#%08llx", (unsigned long long)(full_hash & 0xFFFFFFFFULL));
    }
    if (mangled_trunc) {
        if (mlen + 10 <= sizeof(mangled)) {
            snprintf(mangled + mlen, sizeof(mangled) - mlen, "_%08llx", (unsigned long long)(full_hash & 0xFFFFFFFFULL));
        } else {
            snprintf(mangled + sizeof(mangled) - 10, 10, "_%08llx", (unsigned long long)(full_hash & 0xFFFFFFFFULL));
        }
    }

    for (int i = 0; i < c->mono_cache_count; i++) {
        if (strcmp(c->mono_cache[i].key, key) == 0) {
            free(arg_tstrs);
            return c->mono_cache[i].fnid;
        }
    }
    for (int d = 0; d < c->mono_depth; d++) {
        if (strcmp(c->mono_active[d], key) == 0) {
            free(arg_tstrs);
            CompError(c, call_line, "Cyclic or infinite generic monomorphization detected");
            return -1;
        }
    }
    if (c->mono_depth >= 32) {
        free(arg_tstrs);
        CompError(c, call_line, "Maximum generic monomorphization depth exceeded");
        return -1;
    }
    snprintf(c->mono_active[c->mono_depth++], 256, "%s", key);

    char *scoped = CompMangleName(c, mangled);
    const char *lookup_name = (scoped && scoped[0]) ? scoped : mangled;
    int fnid = -1;
    for (int i = c->fncount - 1; i >= 0; i--) {
        if (c->fns[i] && c->fns[i]->name[0] &&
            (strcmp(c->fns[i]->name, lookup_name) == 0 ||
             strcmp(c->fns[i]->name, mangled) == 0)) {
            fnid = i;
            break;
        }
    }

    if (fnid < 0) {
        int cap_tc = (fn_node->fn.tpc > use_argc) ? fn_node->fn.tpc : use_argc;
        if (cap_tc < 1) cap_tc = 1;
        char (*tp_buf)[64] = (char (*)[64])calloc((size_t)cap_tc, sizeof(*tp_buf));
        char (*ta_buf)[64] = (char (*)[64])calloc((size_t)cap_tc, sizeof(*ta_buf));
        char **tp_ptrs = (char **)calloc((size_t)cap_tc, sizeof(char *));
        char **ta_ptrs = (char **)calloc((size_t)cap_tc, sizeof(char *));
        if (!tp_buf || !ta_buf || !tp_ptrs || !ta_ptrs) {
            free(tp_buf); free(ta_buf); free(tp_ptrs); free(ta_ptrs);
            free(scoped); free(arg_tstrs);
            if (c->mono_depth > 0) c->mono_depth--;
            CompError(c, call_line, "Out of memory during generic monomorphization");
            return -1;
        }
        int tc = 0;

        if (fn_node->fn.tpc > 0 && fn_node->fn.tparams) {
            for (int j = 0; j < fn_node->fn.tpc; j++) {
                if (!fn_node->fn.tparams[j]) continue;
                snprintf(tp_buf[tc], sizeof(tp_buf[tc]), "%.63s", fn_node->fn.tparams[j]);
                ta_buf[tc][0] = '\0';
                for (int p = 0; p < fn_node->fn.pc && p < use_argc; p++) {
                    if (fn_node->fn.ptypes && fn_node->fn.ptypes[p] &&
                        CompExtractTypeParamBinding(fn_node->fn.ptypes[p], arg_tstrs[p],
                                                    tp_buf[tc], ta_buf[tc], sizeof(ta_buf[tc]))) {
                        break;
                    }
                }
                if (!ta_buf[tc][0]) {
                    snprintf(ta_buf[tc], sizeof(ta_buf[tc]), "%.63s",
                             (j < use_argc) ? arg_tstrs[j] : "any");
                }
                tp_ptrs[tc] = tp_buf[tc];
                ta_ptrs[tc] = ta_buf[tc];
                tc++;
            }
        } else {
            for (int p = 0; p < fn_node->fn.pc && p < use_argc && tc < cap_tc; p++) {
                if (fn_node->fn.ptypes && fn_node->fn.ptypes[p] && fn_node->fn.ptypes[p][0]) {
                    const char *pt = fn_node->fn.ptypes[p];
                    int dup = 0;
                    for (int k = 0; k < tc; k++) {
                        if (strcmp(tp_buf[k], pt) == 0) { dup = 1; break; }
                    }
                    if (!dup && (pt[0] == '$' || (strlen(pt) == 1 && pt[0] >= 'A' && pt[0] <= 'Z'))) {
                        snprintf(tp_buf[tc], sizeof(tp_buf[tc]), "%.63s", pt);
                        snprintf(ta_buf[tc], sizeof(ta_buf[tc]), "%.63s", arg_tstrs[p]);
                        tp_ptrs[tc] = tp_buf[tc];
                        ta_ptrs[tc] = ta_buf[tc];
                        tc++;
                    }
                }
            }
        }

        Node *inst = NodeCopy(fn_node);
        if (inst) {
            free(inst->fn.name);
            inst->fn.name = strdup(mangled);
            if (tc > 0) {
                TypeSubstitute(inst, tp_ptrs, ta_ptrs, tc);
                if (inst->fn.ret) SubstituteTypes(&inst->fn.ret, tp_ptrs, tc, ta_ptrs, tc);
                for (int p = 0; p < inst->fn.pc; p++) {
                    if (inst->fn.ptypes && inst->fn.ptypes[p]) {
                        SubstituteTypes(&inst->fn.ptypes[p], tp_ptrs, tc, ta_ptrs, tc);
                    }
                }
            }
            for (int p = 0; p < inst->fn.pc && p < use_argc; p++) {
                if (inst->fn.ptypes && (!inst->fn.ptypes[p] || !inst->fn.ptypes[p][0])) {
                    free(inst->fn.ptypes[p]);
                    inst->fn.ptypes[p] = strdup(arg_tstrs[p]);
                }
            }
            if (inst->fn.tparams) {
                for (int i = 0; i < inst->fn.tpc; i++) free(inst->fn.tparams[i]);
                free(inst->fn.tparams);
                inst->fn.tparams = NULL;
            }
            inst->fn.tpc = 0;

            CompPreregisterFns(c, inst);
            CompEmitNode(c, inst);

            for (int i = c->fncount - 1; i >= 0; i--) {
                if (c->fns[i] && c->fns[i]->name[0] &&
                    (strcmp(c->fns[i]->name, lookup_name) == 0 ||
                     strcmp(c->fns[i]->name, mangled) == 0)) {
                    fnid = i;
                    break;
                }
            }
            NodeFree(inst);
        }
        free(tp_buf);
        free(ta_buf);
        free(tp_ptrs);
        free(ta_ptrs);
    }
    free(scoped);
    free(arg_tstrs);

    if (c->mono_depth > 0) c->mono_depth--;
    if (fnid >= 0 && c->mono_cache_count < 1024) {
        snprintf(c->mono_cache[c->mono_cache_count].key,
                 sizeof(c->mono_cache[c->mono_cache_count].key), "%s", key);
        c->mono_cache[c->mono_cache_count].fnid = fnid;
        c->mono_cache_count++;
    }
    return fnid;
}
