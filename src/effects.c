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

static void CheckNodeEffects(Compiler *c, Node *n, int has_spec, uint32_t allowed_mask,
                             const char *allowed_custom, const char *fn_name) {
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
        if (n->single.expr) CheckNodeEffects(c, n->single.expr, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NTHROW:
        if (has_spec && !(allowed_mask & EFF_MAY_FAIL)) {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "EffectError: function '%s' cannot throw without `may_fail` effect", fn_name);
            CompError(c, n->line, msg);
        }
        if (n->throwstmt.expr) CheckNodeEffects(c, n->throwstmt.expr, has_spec, allowed_mask, allowed_custom, fn_name);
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
        for (int i = 0; i < n->call.argc; i++) {
            CheckNodeEffects(c, n->call.args[i], has_spec, allowed_mask, allowed_custom, fn_name);
        }
        break;
    }
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            CheckNodeEffects(c, n->block.stmts[i], has_spec, allowed_mask, allowed_custom, fn_name);
        }
        break;
    case NFNDECL:
        if (n->fn.has_effects_spec) {
            uint32_t mask = EffectsParseMask(n->fn.effect);
            CheckNodeEffects(c, n->fn.body, 1, mask, n->fn.effect ? n->fn.effect : "", n->fn.name);
        } else {
            CheckNodeEffects(c, n->fn.body, 0, 0xFFFFFFFFu, "", n->fn.name);
        }
        break;
    case NIF:
        CheckNodeEffects(c, n->ifn.cond, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->ifn.then, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->ifn.els, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NWHILE:
        CheckNodeEffects(c, n->whilen.cond, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->whilen.body, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NFOR:
        CheckNodeEffects(c, n->forn.init, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->forn.cond, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->forn.post, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->forn.body, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NRETURN:
    case NEXPRSTMT:
    case NVARDECL:
    case NCONSTDECL:
        CheckNodeEffects(c, (n->type == NVARDECL || n->type == NCONSTDECL) ? n->decl.init : n->single.expr,
                         has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NASSIGN:
        CheckNodeEffects(c, n->assign.value, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NBINOP:
        CheckNodeEffects(c, n->binop.left, has_spec, allowed_mask, allowed_custom, fn_name);
        CheckNodeEffects(c, n->binop.right, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    case NUNOP:
        CheckNodeEffects(c, n->unop.operand, has_spec, allowed_mask, allowed_custom, fn_name);
        break;
    default:
        break;
    }
}

void EffectsCheckProgram(Compiler *c, Node *program) {
    if (!c || !program) return;
    CheckNodeEffects(c, program, 0, 0xFFFFFFFFu, "", "<module>");
}
