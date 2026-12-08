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
        strcmp(fn_name, "printf") == 0 || strcmp(fn_name, "input") == 0)
        return EFF_IO;
    if (strcmp(fn_name, "panic") == 0 || strcmp(fn_name, "assert") == 0)
        return EFF_MAY_FAIL;
    if (strcmp(fn_name, "read_file") == 0 || strcmp(fn_name, "write_file") == 0 ||
        strcmp(fn_name, "fopen") == 0)
        return EFF_FS | EFF_IO | EFF_MAY_FAIL;
    if (strcmp(fn_name, "http_get") == 0 || strcmp(fn_name, "http_post") == 0 ||
        strcmp(fn_name, "socket_connect") == 0)
        return EFF_NET | EFF_IO | EFF_MAY_FAIL;
    if (strcmp(fn_name, "malloc") == 0 || strcmp(fn_name, "calloc") == 0 ||
        strcmp(fn_name, "alloc") == 0)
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
    default:
        break;
    }
    return add;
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
                } else if (callee_custom && callee_custom[0] && EffectBitForName(callee_custom) == EFF_NONE) {
                    if (!allowed_custom || strstr(allowed_custom, callee_custom) == NULL) {
                        char msg[320];
                        snprintf(msg, sizeof(msg),
                                 "EffectError: '%s' calls '%s' which requires effect '%s'",
                                 fn_name, callee, callee_custom);
                        CompError(c, n->line, msg);
                    }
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
    default:
        break;
    }
}

void EffectsCheckProgram(Compiler *c, Node *program) {
    if (!c || !program) return;
    int nf = c->fncount;
    uint32_t *fn_effs = (nf > 0) ? (uint32_t *)calloc((size_t)nf, sizeof(uint32_t)) : NULL;
    if (fn_effs) {
        Node **fn_asts = (Node **)calloc((size_t)nf, sizeof(Node *));
        if (fn_asts) {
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
