// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "effects.h"
#include "compiler_internal.h"
#include <string.h>
#include <stdio.h>

static int EffEqNoCase(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + ('a' - 'A')) : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + ('a' - 'A')) : *b;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == *b;
}

static uint32_t EffectBitForName(const char *name) {
    if (!name || !name[0]) return EFF_NONE;
    if (EffEqNoCase(name, "io") || EffEqNoCase(name, "io::read") || EffEqNoCase(name, "io::write"))
        return EFF_IO;
    if (EffEqNoCase(name, "may_fail") || EffEqNoCase(name, "throw") || EffEqNoCase(name, "panic"))
        return EFF_MAY_FAIL;
    if (EffEqNoCase(name, "alloc") || EffEqNoCase(name, "heap"))
        return EFF_ALLOC;
    if (EffEqNoCase(name, "fs") || EffEqNoCase(name, "file"))
        return EFF_FS | EFF_IO | EFF_MAY_FAIL;
    if (EffEqNoCase(name, "net") || EffEqNoCase(name, "network"))
        return EFF_NET | EFF_IO | EFF_MAY_FAIL;
    if (EffEqNoCase(name, "unsafe"))
        return EFF_UNSAFE;
    return EFF_NONE;
}

uint32_t EffectsParseMask(const char *spec) {
    if (!spec || !spec[0]) return EFF_NONE;
    uint32_t mask = EFF_NONE;
    char copy[512];
    CompSafeCopy(copy, sizeof(copy), spec);
    char *tok = copy;
    while (tok && *tok) {
        char *comma = strchr(tok, ',');
        if (comma) *comma = '\0';
        while (*tok == ' ' || *tok == '\t') tok++;
        mask |= EffectBitForName(tok);
        tok = comma ? (comma + 1) : NULL;
    }
    return mask;
}

void EffectsFormatMask(uint32_t mask, char *buf, size_t buflen) {
    if (!buf || buflen == 0) return;
    buf[0] = '\0';
    struct { uint32_t bit; const char *name; } map[] = {
        {EFF_IO, "io"}, {EFF_MAY_FAIL, "may_fail"}, {EFF_ALLOC, "alloc"},
        {EFF_FS, "fs"}, {EFF_NET, "net"}, {EFF_UNSAFE, "unsafe"}
    };
    for (int i = 0; i < 6; i++) {
        if (mask & map[i].bit) {
            if (buf[0] != '\0' && strlen(buf) + 2 < buflen) strcat(buf, ", ");
            strncat(buf, map[i].name, buflen - strlen(buf) - 1);
        }
    }
    if (buf[0] == '\0') CompSafeCopy(buf, buflen, "pure");
}

static uint32_t BuiltinEffects(const char *fn_name) {
    if (!fn_name) return EFF_NONE;
    if (strcmp(fn_name, "print") == 0 || strcmp(fn_name, "println") == 0 ||
        strcmp(fn_name, "printf") == 0 || strcmp(fn_name, "input") == 0 ||
        strcmp(fn_name, "Print") == 0 || strcmp(fn_name, "Println") == 0 ||
        strcmp(fn_name, "Input") == 0)
        return EFF_IO;
    if (strcmp(fn_name, "panic") == 0 || strcmp(fn_name, "assert") == 0 ||
        strcmp(fn_name, "Panic") == 0)
        return EFF_MAY_FAIL;
    if (strcmp(fn_name, "read_file") == 0 || strcmp(fn_name, "write_file") == 0 ||
        strcmp(fn_name, "fopen") == 0 || strcmp(fn_name, "ReadFile") == 0 ||
        strcmp(fn_name, "WriteFile") == 0 || strcmp(fn_name, "AppendFile") == 0 ||
        strcmp(fn_name, "DeleteFile") == 0 || strcmp(fn_name, "RemoveFile") == 0)
        return EFF_FS | EFF_IO | EFF_MAY_FAIL;
    if (strcmp(fn_name, "http_get") == 0 || strcmp(fn_name, "http_post") == 0 ||
        strcmp(fn_name, "socket_connect") == 0 || strcmp(fn_name, "HttpGet") == 0 ||
        strcmp(fn_name, "HttpPost") == 0 || strcmp(fn_name, "HttpFetch") == 0 ||
        strcmp(fn_name, "SocketConnect") == 0 || strcmp(fn_name, "TcpConnect") == 0)
        return EFF_NET | EFF_IO | EFF_MAY_FAIL;
    if (strcmp(fn_name, "malloc") == 0 || strcmp(fn_name, "calloc") == 0 ||
        strcmp(fn_name, "alloc") == 0 || strcmp(fn_name, "Alloc") == 0)
        return EFF_ALLOC;
    return EFF_NONE;
}

static uint32_t CollectNodeDirectEffects(Compiler *c, Node *n) {
    if (!n) return EFF_NONE;
    uint32_t mask = EFF_NONE;
    switch (n->type) {
    case NPRINT:
    case NINPUT:
        mask |= EFF_IO;
        if (n->single.expr) mask |= CollectNodeDirectEffects(c, n->single.expr);
        break;
    case NTHROW:
        mask |= EFF_MAY_FAIL;
        if (n->throwstmt.expr) mask |= CollectNodeDirectEffects(c, n->throwstmt.expr);
        break;
    case NUNSAFE:
        mask |= EFF_UNSAFE;
        if (n->single.expr) mask |= CollectNodeDirectEffects(c, n->single.expr);
        break;
    case NPERFORM:
        mask |= EffectBitForName(n->performn.effectname);
        for (int i = 0; i < n->performn.argcount; i++) {
            mask |= CollectNodeDirectEffects(c, n->performn.args[i]);
        }
        break;
    case NCALL:
        if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
            mask |= BuiltinEffects(n->call.callee->sval);
        }
        mask |= CollectNodeDirectEffects(c, n->call.callee);
        for (int i = 0; i < n->call.argc; i++) {
            mask |= CollectNodeDirectEffects(c, n->call.args[i]);
        }
        break;
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            mask |= CollectNodeDirectEffects(c, n->block.stmts[i]);
        }
        break;
    case NIF:
        mask |= CollectNodeDirectEffects(c, n->ifn.cond);
        mask |= CollectNodeDirectEffects(c, n->ifn.then);
        mask |= CollectNodeDirectEffects(c, n->ifn.els);
        break;
    case NWHILE:
        mask |= CollectNodeDirectEffects(c, n->whilen.cond);
        mask |= CollectNodeDirectEffects(c, n->whilen.body);
        break;
    case NFOR:
        mask |= CollectNodeDirectEffects(c, n->forn.init);
        mask |= CollectNodeDirectEffects(c, n->forn.cond);
        mask |= CollectNodeDirectEffects(c, n->forn.post);
        mask |= CollectNodeDirectEffects(c, n->forn.body);
        break;
    case NFORIN:
        mask |= CollectNodeDirectEffects(c, n->forin.iter);
        mask |= CollectNodeDirectEffects(c, n->forin.body);
        break;
    case NRETURN:
    case NEXPRSTMT:
    case NVARDECL:
    case NCONSTDECL:
        mask |= CollectNodeDirectEffects(c, (n->type == NVARDECL || n->type == NCONSTDECL) ? n->decl.init : n->single.expr);
        break;
    case NASSIGN:
        mask |= CollectNodeDirectEffects(c, n->assign.value);
        break;
    case NBINOP:
        mask |= CollectNodeDirectEffects(c, n->binop.left);
        mask |= CollectNodeDirectEffects(c, n->binop.right);
        break;
    case NUNOP:
        mask |= CollectNodeDirectEffects(c, n->unop.operand);
        break;
    case NTERNARY:
        mask |= CollectNodeDirectEffects(c, n->ternary.cond);
        mask |= CollectNodeDirectEffects(c, n->ternary.tval);
        mask |= CollectNodeDirectEffects(c, n->ternary.fval);
        break;
    case NTRYCATCH:
        /* Caught throws within try/catch do not remove explicit throws outside, propagate inner calls cleanly */
        mask |= CollectNodeDirectEffects(c, n->trycatch.tryblock);
        mask |= CollectNodeDirectEffects(c, n->trycatch.catchblock);
        mask |= CollectNodeDirectEffects(c, n->trycatch.finallyblock);
        break;
    case NMATCH:
        mask |= CollectNodeDirectEffects(c, n->match.expr);
        for (int i = 0; i < n->match.count; i++) {
            mask |= CollectNodeDirectEffects(c, n->match.guards ? n->match.guards[i] : NULL);
            mask |= CollectNodeDirectEffects(c, n->match.bodies ? n->match.bodies[i] : NULL);
        }
        break;
    case NHANDLE:
        mask |= CollectNodeDirectEffects(c, n->handlen.body);
        for (int i = 0; i < n->handlen.count; i++) {
            mask |= CollectNodeDirectEffects(c, n->handlen.handlers ? n->handlen.handlers[i] : NULL);
        }
        break;
    case NRESUME:
        mask |= CollectNodeDirectEffects(c, n->resumen.expr);
        break;
    case NDEFER:
    case NERRDEFER:
        mask |= CollectNodeDirectEffects(c, n->single.expr);
        break;
    case NARRLIT:
        for (int i = 0; i < n->arrlit.count; i++) mask |= CollectNodeDirectEffects(c, n->arrlit.elems[i]);
        break;
    case NMAPLIT:
        for (int i = 0; i < n->maplit.count; i++) mask |= CollectNodeDirectEffects(c, n->maplit.vals[i]);
        break;
    case NTUPLE:
        for (int i = 0; i < n->tuple.count; i++) mask |= CollectNodeDirectEffects(c, n->tuple.elems[i]);
        break;
    case NSTRUCTINIT:
        mask |= CollectNodeDirectEffects(c, n->structinit.spread);
        for (int i = 0; i < n->structinit.fc; i++) mask |= CollectNodeDirectEffects(c, n->structinit.fvals[i]);
        break;
    case NCAST:
        mask |= CollectNodeDirectEffects(c, n->cast.expr);
        break;
    case NREF:
    case NMUTREF:
        mask |= CollectNodeDirectEffects(c, n->refnode.expr);
        break;
    case NCOALESCE:
        mask |= CollectNodeDirectEffects(c, n->coalesce.left);
        mask |= CollectNodeDirectEffects(c, n->coalesce.right);
        break;
    case NOPTCHAIN:
        mask |= CollectNodeDirectEffects(c, n->optchain.obj);
        mask |= CollectNodeDirectEffects(c, n->optchain.idx);
        break;
    case NSELECT:
        for (int i = 0; i < n->selectn.count; i++) {
            mask |= CollectNodeDirectEffects(c, n->selectn.cases ? n->selectn.cases[i] : NULL);
            mask |= CollectNodeDirectEffects(c, n->selectn.bodies ? n->selectn.bodies[i] : NULL);
        }
        mask |= CollectNodeDirectEffects(c, n->selectn.defaultbody);
        break;
    case NREGION:
        mask |= CollectNodeDirectEffects(c, n->region.body);
        break;
    case NNURSERY:
        mask |= CollectNodeDirectEffects(c, n->nursery.body);
        break;
    case NATOMIC:
        mask |= CollectNodeDirectEffects(c, n->atomicn.body);
        break;
    case NINDEX:
        mask |= CollectNodeDirectEffects(c, n->index.arr);
        mask |= CollectNodeDirectEffects(c, n->index.idx);
        break;
    case NMEMBER:
        mask |= CollectNodeDirectEffects(c, n->member.obj);
        break;
    case NAWAIT:
        mask |= CollectNodeDirectEffects(c, n->awaitn.expr);
        break;
    case NSPAWN:
        mask |= CollectNodeDirectEffects(c, n->spawnn.expr);
        break;
    case NINC:
    case NDEC:
        mask |= CollectNodeDirectEffects(c, n->incdec.expr);
        break;
    case NYIELD:
        mask |= CollectNodeDirectEffects(c, n->yieldstmt.expr);
        break;
    case NSPREAD:
        mask |= CollectNodeDirectEffects(c, n->spread.expr);
        break;
    case NCHAINEDCMP:
        for (int i = 0; i < n->chainedcmp.count; i++) mask |= CollectNodeDirectEffects(c, n->chainedcmp.exprs[i]);
        break;
    case NMULTIRETURN:
        for (int i = 0; i < n->multiret.count; i++) mask |= CollectNodeDirectEffects(c, n->multiret.exprs[i]);
        break;
    default:
        break;
    }
    return mask;
}

static uint32_t PropagateCallsInNode(Compiler *c, Node *n, const uint32_t *fn_effs, int nf) {
    if (!n) return EFF_NONE;
    uint32_t add = EFF_NONE;
    switch (n->type) {
    case NCALL:
        if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
            int fid = CompResolveGlobal(c, n->call.callee->sval, 0);
            if (fid >= 0 && fid < nf) {
                add |= fn_effs[fid];
            }
        }
        add |= PropagateCallsInNode(c, n->call.callee, fn_effs, nf);
        for (int i = 0; i < n->call.argc; i++) {
            add |= PropagateCallsInNode(c, n->call.args[i], fn_effs, nf);
        }
        break;
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) add |= PropagateCallsInNode(c, n->block.stmts[i], fn_effs, nf);
        break;
    case NIF:
        add |= PropagateCallsInNode(c, n->ifn.cond, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->ifn.then, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->ifn.els, fn_effs, nf);
        break;
    case NWHILE:
        add |= PropagateCallsInNode(c, n->whilen.cond, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->whilen.body, fn_effs, nf);
        break;
    case NFOR:
        add |= PropagateCallsInNode(c, n->forn.init, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->forn.cond, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->forn.post, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->forn.body, fn_effs, nf);
        break;
    case NFORIN:
        add |= PropagateCallsInNode(c, n->forin.iter, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->forin.body, fn_effs, nf);
        break;
    case NRETURN:
    case NEXPRSTMT:
    case NPRINT:
    case NVARDECL:
    case NCONSTDECL:
        add |= PropagateCallsInNode(c, (n->type == NVARDECL || n->type == NCONSTDECL) ? n->decl.init : n->single.expr, fn_effs, nf);
        break;
    case NASSIGN:
        add |= PropagateCallsInNode(c, n->assign.value, fn_effs, nf);
        break;
    case NBINOP:
        add |= PropagateCallsInNode(c, n->binop.left, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->binop.right, fn_effs, nf);
        break;
    case NUNOP:
        add |= PropagateCallsInNode(c, n->unop.operand, fn_effs, nf);
        break;
    case NTERNARY:
        add |= PropagateCallsInNode(c, n->ternary.cond, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->ternary.tval, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->ternary.fval, fn_effs, nf);
        break;
    case NTRYCATCH:
        add |= PropagateCallsInNode(c, n->trycatch.tryblock, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->trycatch.catchblock, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->trycatch.finallyblock, fn_effs, nf);
        break;
    case NTHROW:
        add |= PropagateCallsInNode(c, n->throwstmt.expr, fn_effs, nf);
        break;
    case NMATCH:
        add |= PropagateCallsInNode(c, n->match.expr, fn_effs, nf);
        for (int i = 0; i < n->match.count; i++) {
            add |= PropagateCallsInNode(c, n->match.guards ? n->match.guards[i] : NULL, fn_effs, nf);
            add |= PropagateCallsInNode(c, n->match.bodies ? n->match.bodies[i] : NULL, fn_effs, nf);
        }
        break;
    case NHANDLE:
        add |= PropagateCallsInNode(c, n->handlen.body, fn_effs, nf);
        for (int i = 0; i < n->handlen.count; i++) {
            add |= PropagateCallsInNode(c, n->handlen.handlers ? n->handlen.handlers[i] : NULL, fn_effs, nf);
        }
        break;
    case NPERFORM:
        for (int i = 0; i < n->performn.argcount; i++) {
            add |= PropagateCallsInNode(c, n->performn.args[i], fn_effs, nf);
        }
        break;
    case NRESUME:
        add |= PropagateCallsInNode(c, n->resumen.expr, fn_effs, nf);
        break;
    case NDEFER:
    case NERRDEFER:
    case NUNSAFE:
    case NINPUT:
        add |= PropagateCallsInNode(c, n->single.expr, fn_effs, nf);
        break;
    case NARRLIT:
        for (int i = 0; i < n->arrlit.count; i++) add |= PropagateCallsInNode(c, n->arrlit.elems[i], fn_effs, nf);
        break;
    case NMAPLIT:
        for (int i = 0; i < n->maplit.count; i++) add |= PropagateCallsInNode(c, n->maplit.vals[i], fn_effs, nf);
        break;
    case NTUPLE:
        for (int i = 0; i < n->tuple.count; i++) add |= PropagateCallsInNode(c, n->tuple.elems[i], fn_effs, nf);
        break;
    case NSTRUCTINIT:
        add |= PropagateCallsInNode(c, n->structinit.spread, fn_effs, nf);
        for (int i = 0; i < n->structinit.fc; i++) add |= PropagateCallsInNode(c, n->structinit.fvals[i], fn_effs, nf);
        break;
    case NCAST:
        add |= PropagateCallsInNode(c, n->cast.expr, fn_effs, nf);
        break;
    case NREF:
    case NMUTREF:
        add |= PropagateCallsInNode(c, n->refnode.expr, fn_effs, nf);
        break;
    case NCOALESCE:
        add |= PropagateCallsInNode(c, n->coalesce.left, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->coalesce.right, fn_effs, nf);
        break;
    case NOPTCHAIN:
        add |= PropagateCallsInNode(c, n->optchain.obj, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->optchain.idx, fn_effs, nf);
        break;
    case NSELECT:
        for (int i = 0; i < n->selectn.count; i++) {
            add |= PropagateCallsInNode(c, n->selectn.cases ? n->selectn.cases[i] : NULL, fn_effs, nf);
            add |= PropagateCallsInNode(c, n->selectn.bodies ? n->selectn.bodies[i] : NULL, fn_effs, nf);
        }
        add |= PropagateCallsInNode(c, n->selectn.defaultbody, fn_effs, nf);
        break;
    case NREGION:
        add |= PropagateCallsInNode(c, n->region.body, fn_effs, nf);
        break;
    case NNURSERY:
        add |= PropagateCallsInNode(c, n->nursery.body, fn_effs, nf);
        break;
    case NATOMIC:
        add |= PropagateCallsInNode(c, n->atomicn.body, fn_effs, nf);
        break;
    case NINDEX:
        add |= PropagateCallsInNode(c, n->index.arr, fn_effs, nf);
        add |= PropagateCallsInNode(c, n->index.idx, fn_effs, nf);
        break;
    case NMEMBER:
        add |= PropagateCallsInNode(c, n->member.obj, fn_effs, nf);
        break;
    case NAWAIT:
        add |= PropagateCallsInNode(c, n->awaitn.expr, fn_effs, nf);
        break;
    case NSPAWN:
        add |= PropagateCallsInNode(c, n->spawnn.expr, fn_effs, nf);
        break;
    case NINC:
    case NDEC:
        add |= PropagateCallsInNode(c, n->incdec.expr, fn_effs, nf);
        break;
    case NYIELD:
        add |= PropagateCallsInNode(c, n->yieldstmt.expr, fn_effs, nf);
        break;
    case NSPREAD:
        add |= PropagateCallsInNode(c, n->spread.expr, fn_effs, nf);
        break;
    case NCHAINEDCMP:
        for (int i = 0; i < n->chainedcmp.count; i++) add |= PropagateCallsInNode(c, n->chainedcmp.exprs[i], fn_effs, nf);
        break;
    case NMULTIRETURN:
        for (int i = 0; i < n->multiret.count; i++) add |= PropagateCallsInNode(c, n->multiret.exprs[i], fn_effs, nf);
        break;
    case NDESTRUCTARR:
        add |= PropagateCallsInNode(c, n->destructarr.value, fn_effs, nf);
        break;
    case NDESTRUCTOBJ:
        add |= PropagateCallsInNode(c, n->destructobj.value, fn_effs, nf);
        break;
    default:
        break;
    }
    return add;
}

static int EffectsListHasToken(const char *list, const char *tok_start, size_t tok_len) {
    if (!list || !tok_start || tok_len == 0) return 0;
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != ',') p++;
        const char *e = p;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
        if ((size_t)(e - s) == tok_len) {
            int eq = 1;
            for (size_t i = 0; i < tok_len; i++) {
                char ca = (s[i] >= 'A' && s[i] <= 'Z') ? (char)(s[i] + ('a' - 'A')) : s[i];
                char cb = (tok_start[i] >= 'A' && tok_start[i] <= 'Z') ? (char)(tok_start[i] + ('a' - 'A')) : tok_start[i];
                if (ca != cb) { eq = 0; break; }
            }
            if (eq) return 1;
        }
    }
    return 0;
}

static int EffectsAllowsAllCustom(const char *allowed_custom, const char *needed_custom) {
    if (!needed_custom || !needed_custom[0]) return 1;
    const char *p = needed_custom;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        const char *s = p;
        while (*p && *p != ',') p++;
        const char *e = p;
        while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
        size_t len = (size_t)(e - s);
        if (len > 0 && len < 128) {
            char buf[128];
            memcpy(buf, s, len);
            buf[len] = '\0';
            if (EffectBitForName(buf) == EFF_NONE &&
                !EffectsListHasToken(allowed_custom, s, len)) {
                return 0;
            }
        }
    }
    return 1;
}

static void CheckNodeEffects(Compiler *c, Node *n, int has_spec, uint32_t allowed_mask,
                             const char *allowed_custom, const char *fn_name,
                             const uint32_t *fn_effs, int nf) {
    if (!n) return;
    switch (n->type) {
    case NPRINT:
    case NINPUT:
        if (has_spec && !(allowed_mask & EFF_IO)) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "EffectError: function '%s' cannot perform I/O without `io` effect", fn_name);
            CompError(c, n->line, msg);
        }
        if (n->single.expr) CheckNodeEffects(c, n->single.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NTHROW:
        if (has_spec && !(allowed_mask & EFF_MAY_FAIL)) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "EffectError: function '%s' cannot throw without `may_fail` effect", fn_name);
            CompError(c, n->line, msg);
        }
        if (n->throwstmt.expr) CheckNodeEffects(c, n->throwstmt.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NUNSAFE:
        if (has_spec && !(allowed_mask & EFF_UNSAFE)) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "EffectError: function '%s' uses `unsafe` block without `unsafe` effect", fn_name);
            CompError(c, n->line, msg);
        }
        if (n->single.expr) {
            CheckNodeEffects(c, n->single.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    case NCALL: {
        if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
            const char *callee = n->call.callee->sval;
            uint32_t needed = BuiltinEffects(callee);
            const char *callee_custom = NULL;
            int fid = CompResolveGlobal(c, callee, 0);
            if (fid >= 0 && fid < c->fncount && c->fns[fid] && c->fns[fid]->ast) {
                Node *decl = c->fns[fid]->ast;
                if (decl->type == NFNDECL && decl->fn.has_effects_spec) {
                    needed |= EffectsParseMask(decl->fn.effect);
                    callee_custom = decl->fn.effect;
                } else if (fid < nf) {
                    needed |= fn_effs[fid];
                }
            }
            if (has_spec) {
                uint32_t missing = needed & ~allowed_mask;
                if (missing != EFF_NONE) {
                    char mbuf[128];
                    EffectsFormatMask(missing, mbuf, sizeof(mbuf));
                    char msg[320];
                    snprintf(msg, sizeof(msg),
                             "EffectError: '%s' calls '%s' which requires effect(s) { %s }",
                             fn_name, callee, mbuf);
                    CompError(c, n->line, msg);
                } else if (callee_custom && callee_custom[0] &&
                           !EffectsAllowsAllCustom(allowed_custom, callee_custom)) {
                    char msg[320];
                    snprintf(msg, sizeof(msg),
                             "EffectError: '%s' calls '%s' which requires effect '%s'",
                             fn_name, callee, callee_custom);
                    CompError(c, n->line, msg);
                }
            }
        }
        CheckNodeEffects(c, n->call.callee, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        for (int i = 0; i < n->call.argc; i++) {
            CheckNodeEffects(c, n->call.args[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    }
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            CheckNodeEffects(c, n->block.stmts[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    case NMODULE:
        if (n->single.expr) {
            CheckNodeEffects(c, n->single.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    case NFNDECL:
        if (n->fn.has_effects_spec) {
            uint32_t mask = EffectsParseMask(n->fn.effect);
            CheckNodeEffects(c, n->fn.body, 1, mask, n->fn.effect ? n->fn.effect : "", n->fn.name, fn_effs, nf);
        } else {
            CheckNodeEffects(c, n->fn.body, 0, 0xFFFFFFFFu, "", n->fn.name, fn_effs, nf);
        }
        break;
    case NIF:
        CheckNodeEffects(c, n->ifn.cond, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->ifn.then, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->ifn.els, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NWHILE:
        CheckNodeEffects(c, n->whilen.cond, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->whilen.body, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NFOR:
        CheckNodeEffects(c, n->forn.init, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->forn.cond, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->forn.post, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->forn.body, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NFORIN:
        CheckNodeEffects(c, n->forin.iter, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->forin.body, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NRETURN:
    case NEXPRSTMT:
    case NVARDECL:
    case NCONSTDECL:
        CheckNodeEffects(c, (n->type == NVARDECL || n->type == NCONSTDECL) ? n->decl.init : n->single.expr,
                         has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NASSIGN:
        CheckNodeEffects(c, n->assign.value, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NBINOP:
        CheckNodeEffects(c, n->binop.left, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->binop.right, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NUNOP:
        CheckNodeEffects(c, n->unop.operand, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NTERNARY:
        CheckNodeEffects(c, n->ternary.cond, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->ternary.tval, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->ternary.fval, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NTRYCATCH:
        CheckNodeEffects(c, n->trycatch.tryblock, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->trycatch.catchblock, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->trycatch.finallyblock, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NMATCH:
        CheckNodeEffects(c, n->match.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        for (int i = 0; i < n->match.count; i++) {
            if (n->match.guards) CheckNodeEffects(c, n->match.guards[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
            if (n->match.bodies) CheckNodeEffects(c, n->match.bodies[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    case NHANDLE: {
        uint32_t body_mask = allowed_mask;
        char extra_custom[512];
        snprintf(extra_custom, sizeof(extra_custom), "%s", allowed_custom ? allowed_custom : "");
        for (int i = 0; i < n->handlen.count; i++) {
            const char *opn = (n->handlen.opnames && n->handlen.opnames[i]) ? n->handlen.opnames[i] : NULL;
            if (opn && opn[0]) {
                char eff[128];
                const char *dot = strchr(opn, '.');
                size_t len = dot ? (size_t)(dot - opn) : strlen(opn);
                if (len >= sizeof(eff)) len = sizeof(eff) - 1;
                memcpy(eff, opn, len);
                eff[len] = '\0';
                body_mask |= EffectBitForName(eff);
                size_t cur = strlen(extra_custom);
                if (cur + len + 2 < sizeof(extra_custom)) {
                    if (cur > 0) extra_custom[cur++] = ',';
                    memcpy(extra_custom + cur, eff, len + 1);
                }
            }
        }
        CheckNodeEffects(c, n->handlen.body, has_spec, body_mask, extra_custom, fn_name, fn_effs, nf);
        for (int i = 0; i < n->handlen.count; i++) {
            if (n->handlen.handlers) CheckNodeEffects(c, n->handlen.handlers[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    }
    case NPERFORM:
        for (int i = 0; i < n->performn.argcount; i++) {
            CheckNodeEffects(c, n->performn.args[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        break;
    case NRESUME:
        CheckNodeEffects(c, n->resumen.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NDEFER:
    case NERRDEFER:
        CheckNodeEffects(c, n->single.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NARRLIT:
        for (int i = 0; i < n->arrlit.count; i++) CheckNodeEffects(c, n->arrlit.elems[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NMAPLIT:
        for (int i = 0; i < n->maplit.count; i++) CheckNodeEffects(c, n->maplit.vals[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NTUPLE:
        for (int i = 0; i < n->tuple.count; i++) CheckNodeEffects(c, n->tuple.elems[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NSTRUCTINIT:
        CheckNodeEffects(c, n->structinit.spread, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        for (int i = 0; i < n->structinit.fc; i++) CheckNodeEffects(c, n->structinit.fvals[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NCAST:
        CheckNodeEffects(c, n->cast.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NREF:
    case NMUTREF:
        CheckNodeEffects(c, n->refnode.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NCOALESCE:
        CheckNodeEffects(c, n->coalesce.left, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->coalesce.right, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NOPTCHAIN:
        CheckNodeEffects(c, n->optchain.obj, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->optchain.idx, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NSELECT:
        for (int i = 0; i < n->selectn.count; i++) {
            if (n->selectn.cases) CheckNodeEffects(c, n->selectn.cases[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
            if (n->selectn.bodies) CheckNodeEffects(c, n->selectn.bodies[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        }
        CheckNodeEffects(c, n->selectn.defaultbody, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NREGION:
        CheckNodeEffects(c, n->region.body, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NNURSERY:
        CheckNodeEffects(c, n->nursery.body, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NATOMIC:
        CheckNodeEffects(c, n->atomicn.body, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NINDEX:
        CheckNodeEffects(c, n->index.arr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        CheckNodeEffects(c, n->index.idx, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NMEMBER:
        CheckNodeEffects(c, n->member.obj, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NAWAIT:
        CheckNodeEffects(c, n->awaitn.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NSPAWN:
        CheckNodeEffects(c, n->spawnn.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NINC:
    case NDEC:
        CheckNodeEffects(c, n->incdec.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NYIELD:
        CheckNodeEffects(c, n->yieldstmt.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NSPREAD:
        CheckNodeEffects(c, n->spread.expr, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NCHAINEDCMP:
        for (int i = 0; i < n->chainedcmp.count; i++) CheckNodeEffects(c, n->chainedcmp.exprs[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NMULTIRETURN:
        for (int i = 0; i < n->multiret.count; i++) CheckNodeEffects(c, n->multiret.exprs[i], has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NDESTRUCTARR:
        CheckNodeEffects(c, n->destructarr.value, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    case NDESTRUCTOBJ:
        CheckNodeEffects(c, n->destructobj.value, has_spec, allowed_mask, allowed_custom, fn_name, fn_effs, nf);
        break;
    default:
        break;
    }
}

void EffectsCheckProgram(Compiler *c, Node *program) {
    if (!c || !program) return;
    int nf = c->fncount;
    uint32_t *fn_effs = NULL;
    if (nf > 0) {
        fn_effs = (uint32_t *)calloc((size_t)nf, sizeof(uint32_t));
        Node **fn_asts = (Node **)calloc((size_t)nf, sizeof(Node *));
        if (!fn_effs || !fn_asts) {
            free(fn_effs);
            free(fn_asts);
            CompError(c, 0, "Out of memory during effect checking");
            return;
        }
        {
            if (program->type == NPROGRAM || program->type == NBLOCK) {
                for (int i = 0; i < program->block.count; i++) {
                    Node *st = program->block.stmts[i];
                    if (st && st->type == NFNDECL && st->fn.name) {
                        int fid = CompResolveGlobal(c, st->fn.name, 0);
                        if (fid >= 0 && fid < nf) fn_asts[fid] = st;
                    }
                }
            }
            for (int f = 0; f < nf; f++) {
                Node *decl = fn_asts[f] ? fn_asts[f] : (c->fns[f] ? c->fns[f]->ast : NULL);
                if (decl && decl->type == NFNDECL) {
                    if (decl->fn.has_effects_spec) fn_effs[f] |= EffectsParseMask(decl->fn.effect);
                    if (decl->fn.body) fn_effs[f] |= CollectNodeDirectEffects(c, decl->fn.body);
                }
            }
            for (int iter = 0; iter < nf; iter++) {
                int changed = 0;
                for (int f = 0; f < nf; f++) {
                    Node *decl = fn_asts[f] ? fn_asts[f] : (c->fns[f] ? c->fns[f]->ast : NULL);
                    if (decl && decl->type == NFNDECL && decl->fn.body) {
                        uint32_t add = PropagateCallsInNode(c, decl->fn.body, fn_effs, nf);
                        if ((fn_effs[f] | add) != fn_effs[f]) {
                            fn_effs[f] |= add;
                            changed = 1;
                        }
                    }
                }
                if (!changed) break;
            }
        free(fn_asts);
        }
    }
    CheckNodeEffects(c, program, 0, 0xFFFFFFFFu, "", "<module>", fn_effs, nf);
    free(fn_effs);
}
