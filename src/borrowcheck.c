// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[128];
    int sym_id;
} LexBindEntry;

typedef struct {
    LexBindEntry *entries;
    size_t count;
    size_t cap;
    int failed;
} LexBindStack;

static int LexPush(Compiler *c, LexBindStack *st, const char *name, Node *decl_node, int line) {
    if (!c || !st || st->failed || !name || !name[0]) return 0;
    if (st->count >= st->cap) {
        if (st->cap > SIZE_MAX / 2 || (st->cap ? (st->cap * 2) : 64) > SIZE_MAX / sizeof(LexBindEntry)) {
            st->failed = 1;
            c->ownership.binding_failed = 1;
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: symbol binding stack overflow in ownership analysis");
            return 0;
        }
        size_t ncap = st->cap ? (st->cap * 2) : 64;
        LexBindEntry *ne = (LexBindEntry *)realloc(st->entries, ncap * sizeof(LexBindEntry));
        if (!ne) {
            st->failed = 1;
            c->ownership.binding_failed = 1;
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: out of memory allocating borrow symbol binding");
            return 0;
        }
        st->entries = ne;
        st->cap = ncap;
    }
    int id = (decl_node && decl_node->borrow_sym_id > 0)
                 ? decl_node->borrow_sym_id
                 : ++c->ownership.next_sym_id;
    if (decl_node) decl_node->borrow_sym_id = id;
    LexBindEntry *e = &st->entries[st->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", name);
    e->sym_id = id;
    return id;
}

static int LexPushFixed(Compiler *c, LexBindStack *st, const char *name, int sym_id, int line) {
    if (!c || !st || st->failed || !name || !name[0] || sym_id <= 0) return 0;
    if (st->count >= st->cap) {
        if (st->cap > SIZE_MAX / 2 || (st->cap ? (st->cap * 2) : 64) > SIZE_MAX / sizeof(LexBindEntry)) {
            st->failed = 1;
            c->ownership.binding_failed = 1;
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: symbol binding stack overflow in ownership analysis");
            return 0;
        }
        size_t ncap = st->cap ? (st->cap * 2) : 64;
        LexBindEntry *ne = (LexBindEntry *)realloc(st->entries, ncap * sizeof(LexBindEntry));
        if (!ne) {
            st->failed = 1;
            c->ownership.binding_failed = 1;
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: out of memory allocating borrow symbol binding");
            return 0;
        }
        st->entries = ne;
        st->cap = ncap;
    }
    LexBindEntry *e = &st->entries[st->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", name);
    e->sym_id = sym_id;
    return 1;
}

static int LexResolve(const LexBindStack *st, const char *name) {
    if (!st || !name || !name[0]) return 0;
    for (size_t i = st->count; i > 0; i--) {
        if (strcmp(st->entries[i - 1].name, name) == 0) {
            return st->entries[i - 1].sym_id;
        }
    }
    return 0;
}

static void BindAstBorrowSyms(Compiler *c, LexBindStack *st, Node *n) {
    if (!c || !st || st->failed || !n) return;
    switch (n->type) {
        case NIDENT:
            if (n->sval) {
                int resolved = LexResolve(st, n->sval);
                if (resolved > 0) n->borrow_sym_id = resolved;
            }
            break;
        case NBINOP:
            BindAstBorrowSyms(c, st, n->binop.left);
            BindAstBorrowSyms(c, st, n->binop.right);
            break;
        case NUNOP:
            BindAstBorrowSyms(c, st, n->unop.operand);
            break;
        case NREF:
        case NMUTREF:
            BindAstBorrowSyms(c, st, n->refnode.expr);
            break;
        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) BindAstBorrowSyms(c, st, n->decl.init);
            if (!st->failed && n->decl.name) {
                (void)LexPush(c, st, n->decl.name, n, n->line);
            }
            break;
        case NFNDECL: {
            size_t saved = st->count;
            for (int i = 0; i < n->fn.pc && !st->failed; i++) {
                if (n->fn.pdefaults && n->fn.pdefaults[i]) {
                    BindAstBorrowSyms(c, st, n->fn.pdefaults[i]);
                }
            }
            for (int i = 0; i < n->fn.pc && !st->failed; i++) {
                if (n->fn.pnames && n->fn.pnames[i]) {
                    (void)LexPush(c, st, n->fn.pnames[i], NULL, n->line);
                }
            }
            for (int i = 0; i < n->fn.req_count && !st->failed; i++) {
                if (n->fn.requires && n->fn.requires[i]) BindAstBorrowSyms(c, st, n->fn.requires[i]);
            }
            for (int i = 0; i < n->fn.ens_count && !st->failed; i++) {
                if (n->fn.ensures && n->fn.ensures[i]) BindAstBorrowSyms(c, st, n->fn.ensures[i]);
            }
            if (!st->failed && n->fn.body) BindAstBorrowSyms(c, st, n->fn.body);
            st->count = saved;
            break;
        }
        case NBLOCK:
        case NPROGRAM: {
            size_t saved = st->count;
            for (int i = 0; i < n->block.count && !st->failed; i++) {
                BindAstBorrowSyms(c, st, n->block.stmts[i]);
            }
            st->count = saved;
            break;
        }
        case NIF:
            BindAstBorrowSyms(c, st, n->ifn.cond);
            BindAstBorrowSyms(c, st, n->ifn.then);
            if (n->ifn.els) BindAstBorrowSyms(c, st, n->ifn.els);
            break;
        case NTERNARY:
            BindAstBorrowSyms(c, st, n->ternary.cond);
            BindAstBorrowSyms(c, st, n->ternary.tval);
            BindAstBorrowSyms(c, st, n->ternary.fval);
            break;
        case NWHILE:
            BindAstBorrowSyms(c, st, n->whilen.cond);
            BindAstBorrowSyms(c, st, n->whilen.body);
            break;
        case NFOR: {
            size_t saved = st->count;
            if (n->forn.init) BindAstBorrowSyms(c, st, n->forn.init);
            if (n->forn.cond) BindAstBorrowSyms(c, st, n->forn.cond);
            if (n->forn.post) BindAstBorrowSyms(c, st, n->forn.post);
            if (n->forn.body) BindAstBorrowSyms(c, st, n->forn.body);
            st->count = saved;
            break;
        }
        case NFORIN: {
            BindAstBorrowSyms(c, st, n->forin.iter);
            size_t saved = st->count;
            if (!st->failed && n->forin.var) (void)LexPush(c, st, n->forin.var, n, n->line);
            if (!st->failed) BindAstBorrowSyms(c, st, n->forin.body);
            st->count = saved;
            break;
        }
        case NTRYCATCH: {
            BindAstBorrowSyms(c, st, n->trycatch.tryblock);
            size_t saved = st->count;
            if (!st->failed && n->trycatch.errvar) (void)LexPush(c, st, n->trycatch.errvar, n, n->line);
            if (!st->failed) BindAstBorrowSyms(c, st, n->trycatch.catchblock);
            st->count = saved;
            if (!st->failed) BindAstBorrowSyms(c, st, n->trycatch.finallyblock);
            break;
        }
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
        case NTRYPROPAGATE:
        case NUNSAFE:
        case NDEFER:
        case NERRDEFER:
        case NSPREAD:
            if (n->single.expr) BindAstBorrowSyms(c, st, n->single.expr);
            break;
        case NASSIGN:
            BindAstBorrowSyms(c, st, n->assign.value);
            BindAstBorrowSyms(c, st, n->assign.target);
            break;
        case NCALL:
            BindAstBorrowSyms(c, st, n->call.callee);
            for (int i = 0; i < n->call.argc; i++) BindAstBorrowSyms(c, st, n->call.args[i]);
            break;
        case NINDEX:
            BindAstBorrowSyms(c, st, n->index.arr);
            BindAstBorrowSyms(c, st, n->index.idx);
            break;
        case NMEMBER:
            BindAstBorrowSyms(c, st, n->member.obj);
            break;
        case NARRLIT:
            for (int i = 0; i < n->arrlit.count; i++) BindAstBorrowSyms(c, st, n->arrlit.elems[i]);
            break;
        case NMAPLIT:
            for (int i = 0; i < n->maplit.count; i++) BindAstBorrowSyms(c, st, n->maplit.vals[i]);
            break;
        case NTUPLE:
            for (int i = 0; i < n->tuple.count; i++) BindAstBorrowSyms(c, st, n->tuple.elems[i]);
            break;
        case NMATCH:
            BindAstBorrowSyms(c, st, n->match.expr);
            for (int i = 0; i < n->match.count; i++) {
                size_t saved = st->count;
                if (n->match.patterns && n->match.patterns[i]) BindAstBorrowSyms(c, st, n->match.patterns[i]);
                if (n->match.guards && n->match.guards[i]) BindAstBorrowSyms(c, st, n->match.guards[i]);
                if (n->match.bodies && n->match.bodies[i]) BindAstBorrowSyms(c, st, n->match.bodies[i]);
                st->count = saved;
            }
            break;
        case NAWAIT:
            BindAstBorrowSyms(c, st, n->awaitn.expr);
            if (n->awaitn.timeout) BindAstBorrowSyms(c, st, n->awaitn.timeout);
            break;
        case NSPAWN:
            BindAstBorrowSyms(c, st, n->spawnn.expr);
            break;
        case NYIELD:
            BindAstBorrowSyms(c, st, n->yieldstmt.expr);
            break;
        case NINC:
        case NDEC:
            BindAstBorrowSyms(c, st, n->incdec.expr);
            break;
        case NCOALESCE:
            BindAstBorrowSyms(c, st, n->coalesce.left);
            BindAstBorrowSyms(c, st, n->coalesce.right);
            break;
        case NOPTCHAIN:
            BindAstBorrowSyms(c, st, n->optchain.obj);
            if (n->optchain.idx) BindAstBorrowSyms(c, st, n->optchain.idx);
            break;
        case NRANGE:
            BindAstBorrowSyms(c, st, n->range.start);
            BindAstBorrowSyms(c, st, n->range.end);
            break;
        case NCAST:
            BindAstBorrowSyms(c, st, n->cast.expr);
            break;
        case NNURSERY: {
            size_t saved = st->count;
            BindAstBorrowSyms(c, st, n->nursery.body);
            st->count = saved;
            break;
        }
        case NREGION: {
            size_t saved = st->count;
            BindAstBorrowSyms(c, st, n->region.body);
            st->count = saved;
            break;
        }
        case NATOMIC:
            BindAstBorrowSyms(c, st, n->atomicn.body);
            break;
        case NDESTRUCTARR:
            BindAstBorrowSyms(c, st, n->destructarr.value);
            for (int i = 0; i < n->destructarr.count && !st->failed; i++) {
                if (n->destructarr.names && n->destructarr.names[i]) {
                    (void)LexPush(c, st, n->destructarr.names[i], NULL, n->line);
                }
            }
            break;
        case NDESTRUCTOBJ:
            BindAstBorrowSyms(c, st, n->destructobj.value);
            for (int i = 0; i < n->destructobj.count && !st->failed; i++) {
                const char *bn = (n->destructobj.aliases && n->destructobj.aliases[i])
                                     ? n->destructobj.aliases[i]
                                     : (n->destructobj.keys ? n->destructobj.keys[i] : NULL);
                if (bn) (void)LexPush(c, st, bn, NULL, n->line);
            }
            break;
        case NSTRUCTINIT:
            if (n->structinit.spread) BindAstBorrowSyms(c, st, n->structinit.spread);
            for (int i = 0; i < n->structinit.fc; i++) {
                BindAstBorrowSyms(c, st, n->structinit.fvals[i]);
            }
            break;
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                BindAstBorrowSyms(c, st, n->chainedcmp.exprs[i]);
            }
            break;
        case NPERFORM:
            for (int i = 0; i < n->performn.argcount; i++) {
                BindAstBorrowSyms(c, st, n->performn.args[i]);
            }
            break;
        case NHANDLE:
            BindAstBorrowSyms(c, st, n->handlen.body);
            for (int i = 0; i < n->handlen.count; i++) {
                BindAstBorrowSyms(c, st, n->handlen.handlers[i]);
            }
            break;
        case NRESUME:
            BindAstBorrowSyms(c, st, n->resumen.expr);
            break;
        default:
            break;
    }
}

static int EnsureAstBorrowSyms(Compiler *c, Node *root) {
    if (!c || !root) return 1;
    if (c->ownership.binding_failed) return 0;
    LexBindStack st;
    memset(&st, 0, sizeof(st));
    for (size_t i = 0; i < c->ownership.sym_count && !st.failed; i++) {
        (void)LexPushFixed(c, &st, c->ownership.syms[i].name, c->ownership.syms[i].sym_id, root->line);
    }
    if (!st.failed && c->ownership.sym_count == 0 && c->current && c->current->locals &&
        root->type != NPROGRAM) {
        for (int i = 0; i < c->current->localcount && !st.failed; i++) {
            Local *loc = &c->current->locals[i];
            if (loc->sym_id <= 0) loc->sym_id = ++c->ownership.next_sym_id;
            (void)LexPushFixed(c, &st, loc->name, loc->sym_id, root->line);
        }
    }
    if (!st.failed) {
        BindAstBorrowSyms(c, &st, root);
    }
    free(st.entries);
    return !st.failed;
}

static int FindLastUse(Node *n, int borrow_sym_id, int startline,
                       const Node *decl_node, int *seen_decl,
                       Node **out_last_node) {
    if (!n || borrow_sym_id <= 0) return 0;
    int maxline = 0;
    if (n == decl_node) {
        *seen_decl = 1;
        return 0;
    }
    if (*seen_decl && n->type == NIDENT && n->borrow_sym_id == borrow_sym_id && n->line >= startline) {
        maxline = n->line;
        if (out_last_node) *out_last_node = n;
    }
    switch (n->type) {
        case NBINOP: {
            int l = FindLastUse(n->binop.left, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int r = FindLastUse(n->binop.right, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            if (r > maxline) maxline = r;
            break;
        }
        case NUNOP: {
            int l = FindLastUse(n->unop.operand, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NREF:
        case NMUTREF: {
            int l = FindLastUse(n->refnode.expr, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) {
                int l = FindLastUse(n->decl.init, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (l > maxline) maxline = l;
            }
            break;
        case NFNDECL: {
            int l = FindLastUse(n->fn.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NBLOCK:
        case NPROGRAM:
            for (int i = 0; i < n->block.count; i++) {
                int l = FindLastUse(n->block.stmts[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (l > maxline) maxline = l;
            }
            break;
        case NIF: {
            int c = FindLastUse(n->ifn.cond, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int t = FindLastUse(n->ifn.then, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int e = FindLastUse(n->ifn.els, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (c > maxline) maxline = c;
            if (t > maxline) maxline = t;
            if (e > maxline) maxline = e;
            break;
        }
        case NTERNARY: {
            int c = FindLastUse(n->ternary.cond, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int t = FindLastUse(n->ternary.tval, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int e = FindLastUse(n->ternary.fval, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (c > maxline) maxline = c;
            if (t > maxline) maxline = t;
            if (e > maxline) maxline = e;
            break;
        }
        case NWHILE: {
            int c = FindLastUse(n->whilen.cond, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int b = FindLastUse(n->whilen.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (c > maxline) maxline = c;
            if (b > maxline) maxline = b;
            break;
        }
        case NFOR: {
            int iv = FindLastUse(n->forn.init, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int c = FindLastUse(n->forn.cond, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int pv = FindLastUse(n->forn.post, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int b = FindLastUse(n->forn.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (iv > maxline) maxline = iv;
            if (c > maxline) maxline = c;
            if (pv > maxline) maxline = pv;
            if (b > maxline) maxline = b;
            break;
        }
        case NFORIN: {
            int it = FindLastUse(n->forin.iter, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int b = FindLastUse(n->forin.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (it > maxline) maxline = it;
            if (b > maxline) maxline = b;
            break;
        }
        case NTRYCATCH: {
            int t = FindLastUse(n->trycatch.tryblock, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int cb = FindLastUse(n->trycatch.catchblock, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int fb = FindLastUse(n->trycatch.finallyblock, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (t > maxline) maxline = t;
            if (cb > maxline) maxline = cb;
            if (fb > maxline) maxline = fb;
            break;
        }
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
        case NTRYPROPAGATE:
        case NDEFER:
        case NERRDEFER:
        case NUNSAFE:
        case NSPREAD:
        case NYIELD:
        case NSPAWN:
        case NAWAIT: {
            Node *sub = (n->type == NYIELD) ? n->yieldstmt.expr :
                        (n->type == NSPAWN) ? n->spawnn.expr :
                        (n->type == NAWAIT) ? n->awaitn.expr : n->single.expr;
            if (sub) {
                int l = FindLastUse(sub, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NCAST: {
            int l = FindLastUse(n->cast.expr, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NREGION: {
            int l = FindLastUse(n->region.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NNURSERY: {
            int l = FindLastUse(n->nursery.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NATOMIC: {
            int l = FindLastUse(n->atomicn.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NASSIGN: {
            int t = FindLastUse(n->assign.target, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int v = FindLastUse(n->assign.value, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (t > maxline) maxline = t;
            if (v > maxline) maxline = v;
            break;
        }
        case NCALL: {
            int cal = FindLastUse(n->call.callee, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (cal > maxline) maxline = cal;
            for (int i = 0; i < n->call.argc; i++) {
                int a = FindLastUse(n->call.args[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (a > maxline) maxline = a;
            }
            break;
        }
        case NINDEX: {
            int a = FindLastUse(n->index.arr, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int idx = FindLastUse(n->index.idx, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (a > maxline) maxline = a;
            if (idx > maxline) maxline = idx;
            break;
        }
        case NMEMBER: {
            int o = FindLastUse(n->member.obj, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (o > maxline) maxline = o;
            break;
        }
        case NARRLIT:
            for (int i = 0; i < n->arrlit.count; i++) {
                int e = FindLastUse(n->arrlit.elems[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (e > maxline) maxline = e;
            }
            break;
        case NMAPLIT:
            for (int i = 0; i < n->maplit.count; i++) {
                int v = FindLastUse(n->maplit.vals[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (v > maxline) maxline = v;
            }
            break;
        case NTUPLE:
            for (int i = 0; i < n->tuple.count; i++) {
                int v = FindLastUse(n->tuple.elems[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (v > maxline) maxline = v;
            }
            break;
        case NSTRUCTINIT: {
            int sp = FindLastUse(n->structinit.spread, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (sp > maxline) maxline = sp;
            for (int i = 0; i < n->structinit.fc; i++) {
                int v = FindLastUse(n->structinit.fvals[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (v > maxline) maxline = v;
            }
            break;
        }
        case NHANDLE: {
            int b = FindLastUse(n->handlen.body, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (b > maxline) maxline = b;
            for (int i = 0; i < n->handlen.count; i++) {
                int h = FindLastUse(n->handlen.handlers[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (h > maxline) maxline = h;
            }
            break;
        }
        case NPERFORM:
            for (int i = 0; i < n->performn.argcount; i++) {
                int a = FindLastUse(n->performn.args[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (a > maxline) maxline = a;
            }
            break;
        case NRESUME: {
            int l = FindLastUse(n->resumen.expr, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NINC:
        case NDEC: {
            int l = FindLastUse(n->incdec.expr, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NCOALESCE: {
            int l = FindLastUse(n->coalesce.left, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int r = FindLastUse(n->coalesce.right, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            if (r > maxline) maxline = r;
            break;
        }
        case NOPTCHAIN: {
            int o = FindLastUse(n->optchain.obj, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int idx = FindLastUse(n->optchain.idx, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (o > maxline) maxline = o;
            if (idx > maxline) maxline = idx;
            break;
        }
        case NRANGE: {
            int s = FindLastUse(n->range.start, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            int e = FindLastUse(n->range.end, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (s > maxline) maxline = s;
            if (e > maxline) maxline = e;
            break;
        }
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                int v = FindLastUse(n->chainedcmp.exprs[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (v > maxline) maxline = v;
            }
            break;
        case NDESTRUCTARR: {
            int l = FindLastUse(n->destructarr.value, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NDESTRUCTOBJ: {
            int l = FindLastUse(n->destructobj.value, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (l > maxline) maxline = l;
            break;
        }
        case NMATCH: {
            int m = FindLastUse(n->match.expr, borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
            if (m > maxline) maxline = m;
            for (int i = 0; i < n->match.count; i++) {
                int g = (n->match.guards && n->match.guards[i])
                            ? FindLastUse(n->match.guards[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node) : 0;
                int b = FindLastUse(n->match.bodies[i], borrow_sym_id, startline, decl_node, seen_decl, out_last_node);
                if (g > maxline) maxline = g;
                if (b > maxline) maxline = b;
            }
            break;
        }
        default:
            break;
    }
    return maxline;
}

static void BorrowEmitError(Compiler *c, int line, const char *msg) {
    if (!c || c->ownership.suppress_diagnostics) return;
    CompError(c, line, msg);
}

static int EnsureBorrowCapacity(Compiler *c, size_t needed, int line) {
    if (!c) return 0;
    if (needed <= c->ownership.borrow_capacity && c->ownership.borrows) return 1;
    size_t newcap = c->ownership.borrow_capacity ? c->ownership.borrow_capacity : 64;
    while (newcap < needed) {
        if (newcap > ((size_t)-1) / 2) {
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: borrow tracking table size overflow");
            return 0;
        }
        newcap *= 2;
    }
    if (newcap > ((size_t)-1) / sizeof(BorrowTracker)) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: borrow tracking allocation size overflow");
        return 0;
    }
    BorrowTracker *nb = (BorrowTracker *)realloc(c->ownership.borrows, newcap * sizeof(BorrowTracker));
    if (!nb) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: out of memory extending borrow tracking state");
        return 0;
    }
    c->ownership.borrows = nb;
    c->ownership.borrow_capacity = newcap;
    return 1;
}

static int EnsureMoveCapacity(Compiler *c, size_t needed, int line) {
    if (!c) return 0;
    if (needed <= c->ownership.move_capacity && c->ownership.moves) return 1;
    size_t newcap = c->ownership.move_capacity ? c->ownership.move_capacity : 64;
    while (newcap < needed) {
        if (newcap > ((size_t)-1) / 2) {
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: move tracking table size overflow");
            return 0;
        }
        newcap *= 2;
    }
    if (newcap > ((size_t)-1) / sizeof(MovedVarEntry)) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: move tracking allocation size overflow");
        return 0;
    }
    MovedVarEntry *nm = (MovedVarEntry *)realloc(c->ownership.moves, newcap * sizeof(MovedVarEntry));
    if (!nm) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: out of memory extending move tracking state");
        return 0;
    }
    c->ownership.moves = nm;
    c->ownership.move_capacity = newcap;
    return 1;
}

static int EnsureSymCapacity(Compiler *c, size_t needed, int line) {
    if (!c) return 0;
    if (needed <= c->ownership.sym_capacity && c->ownership.syms) return 1;
    size_t newcap = c->ownership.sym_capacity ? c->ownership.sym_capacity : 64;
    while (newcap < needed) {
        if (newcap > ((size_t)-1) / 2) {
            c->ownership.suppress_diagnostics = 0;
            CompError(c, line, "CompilerError: symbol tracking table size overflow");
            return 0;
        }
        newcap *= 2;
    }
    if (newcap > ((size_t)-1) / sizeof(BorrowSym)) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: symbol tracking allocation size overflow");
        return 0;
    }
    BorrowSym *ns = (BorrowSym *)realloc(c->ownership.syms, newcap * sizeof(BorrowSym));
    if (!ns) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: out of memory extending symbol tracking state");
        return 0;
    }
    c->ownership.syms = ns;
    c->ownership.sym_capacity = newcap;
    return 1;
}

static BorrowSym *ResolveBorrowSymById(Compiler *c, int sym_id) {
    if (!c || sym_id <= 0) return NULL;
    for (size_t i = c->ownership.sym_count; i > 0; i--) {
        if (c->ownership.syms[i - 1].sym_id == sym_id) {
            return &c->ownership.syms[i - 1];
        }
    }
    return NULL;
}

static BorrowSym *ResolveBorrowSym(Compiler *c, const char *name) {
    if (!c || !name || !name[0]) return NULL;
    for (size_t i = c->ownership.sym_count; i > 0; i--) {
        BorrowSym *sym = &c->ownership.syms[i - 1];
        if (strcmp(sym->name, name) == 0) {
            return sym;
        }
    }
    return NULL;
}

static int PushBorrowSymWithIdEx(Compiler *c, int sym_id, const char *name, const char *typename, int line, int is_param) {
    if (!c || !name || !name[0]) return 0;
    if (!EnsureSymCapacity(c, c->ownership.sym_count + 1, line)) return 0;
    BorrowSym *sym = &c->ownership.syms[c->ownership.sym_count++];
    memset(sym, 0, sizeof(*sym));
    sym->sym_id = (sym_id > 0) ? sym_id : ++c->ownership.next_sym_id;
    if (sym->sym_id > c->ownership.next_sym_id) c->ownership.next_sym_id = sym->sym_id;
    sym->decl_line = line;
    sym->scope_depth = c->ownership.scope_depth;
    sym->is_param = is_param;
    strncpy(sym->name, name, sizeof(sym->name) - 1);
    if (typename && typename[0]) {
        strncpy(sym->typename, typename, sizeof(sym->typename) - 1);
    }
    return sym->sym_id;
}

static int PushBorrowSymWithId(Compiler *c, int sym_id, const char *name, const char *typename, int line) {
    return PushBorrowSymWithIdEx(c, sym_id, name, typename, line, 0);
}

static void RemoveMoveSym(Compiler *c, int sym_id);

static void PopScopeSyms(Compiler *c, size_t saved_count) {
    if (!c) return;
    while (c->ownership.sym_count > saved_count) {
        BorrowSym *popped = &c->ownership.syms[c->ownership.sym_count - 1];
        RemoveMoveSym(c, popped->sym_id);
        c->ownership.sym_count--;
    }
}

TypeInfo InferReferenceType(const char *type_name) {
    TypeInfo ti;
    memset(&ti, 0, sizeof(ti));
    if (type_name) strncpy(ti.name, type_name, 127);
    if (type_name && type_name[0] == '&') {
        ti.is_reference = 1;
        if (strncmp(type_name, "&mut", 4) == 0) {
            ti.is_mutable_ref = 1;
            strncpy(ti.element_type, type_name + 4, 127);
        } else {
            ti.is_mutable_ref = 0;
            strncpy(ti.element_type, type_name + 1, 127);
        }
    }
    return ti;
}

static int ResolveLocalSymId(Compiler *c, int local_id) {
    if (!c || !c->current || local_id < 0 || local_id >= c->current->localcount) return 0;
    Local *loc = &c->current->locals[local_id];
    if (loc->sym_id <= 0) {
        BorrowSym *sym = ResolveBorrowSym(c, loc->name);
        loc->sym_id = (sym && sym->sym_id > 0) ? sym->sym_id : ++c->ownership.next_sym_id;
    }
    return loc->sym_id;
}

int CanBorrowMutable(Compiler *c, int local_id, int depth) {
    (void)depth;
    int target_sym_id = ResolveLocalSymId(c, local_id);
    if (target_sym_id <= 0) return 0;
    for (size_t i = 0; i < c->ownership.borrow_count; i++) {
        if (c->ownership.borrows[i].target_sym_id == target_sym_id) {
            return 0;
        }
    }
    return 1;
}

int CanBorrowImmutable(Compiler *c, int local_id, int depth) {
    (void)depth;
    int target_sym_id = ResolveLocalSymId(c, local_id);
    if (target_sym_id <= 0) return 0;
    for (size_t i = 0; i < c->ownership.borrow_count; i++) {
        if (c->ownership.borrows[i].target_sym_id == target_sym_id &&
            c->ownership.borrows[i].is_mutable) {
            return 0;
        }
    }
    return 1;
}

static void RecordBorrowSym(Compiler *c, int borrower_sym_id, int target_sym_id,
                            const char *borrower, const char *target,
                            int depth, int is_mut, int line) {
    if (!c) return;
    if (!EnsureBorrowCapacity(c, c->ownership.borrow_count + 1, line)) return;
    BorrowTracker *bt = &c->ownership.borrows[c->ownership.borrow_count++];
    bt->borrower_sym_id = borrower_sym_id;
    bt->target_sym_id = target_sym_id;
    strncpy(bt->borrower, borrower ? borrower : "", 127);
    bt->borrower[127] = '\0';
    strncpy(bt->target, target ? target : "", 127);
    bt->target[127] = '\0';
    bt->scope_depth = depth;
    bt->is_mutable = is_mut;
    bt->line = line;
}

void RecordBorrow(Compiler *c, const char *borrower, const char *target, int depth, int is_mut, int line) {
    if (!c) return;
    BorrowSym *bsym = ResolveBorrowSym(c, borrower);
    BorrowSym *tsym = ResolveBorrowSym(c, target);
    int b_id = bsym ? bsym->sym_id : 0;
    int t_id = tsym ? tsym->sym_id : 0;
    if (t_id == 0 && target && c->current) {
        int slot = CompResolveLocal(c, target);
        if (slot >= 0) t_id = ResolveLocalSymId(c, slot);
    }
    if (b_id == 0 && borrower && c->current) {
        int slot = CompResolveLocal(c, borrower);
        if (slot >= 0) b_id = ResolveLocalSymId(c, slot);
    }
    if (t_id == 0 && target) t_id = PushBorrowSymWithId(c, 0, target, "", line);
    if (b_id == 0 && borrower) b_id = PushBorrowSymWithId(c, 0, borrower, "", line);
    RecordBorrowSym(c, b_id, t_id, borrower, target, depth, is_mut, line);
}

void ExitScopeBorrows(Compiler *c, int depth) {
    if (!c) return;
    size_t write = 0;
    for (size_t read = 0; read < c->ownership.borrow_count; read++) {
        if (c->ownership.borrows[read].scope_depth < depth) {
            if (write != read) c->ownership.borrows[write] = c->ownership.borrows[read];
            write++;
        }
    }
    c->ownership.borrow_count = write;
}

static int IsMovableTypeName(Compiler *c, const char *srctype);
static const char *GetIdentTypeSym(Compiler *c, Node *ident);

static int ExtractRefTargetSym(const Node *expr, int *out_is_mut, int *out_sym_id) {
    if (!expr) return 0;
    int is_mut = -1;
    const Node *op = NULL;
    if (expr->type == NREF || expr->type == NMUTREF) {
        is_mut = (expr->type == NMUTREF);
        op = expr->refnode.expr;
    } else if (expr->type == NUNOP && expr->unop.op &&
               (strcmp(expr->unop.op, "&") == 0 || strcmp(expr->unop.op, "&mut") == 0)) {
        is_mut = (strcmp(expr->unop.op, "&mut") == 0);
        op = expr->unop.operand;
    } else {
        return 0;
    }
    while (op && op->type == NMEMBER) op = op->member.obj;
    while (op && op->type == NINDEX) op = op->index.arr;
    if (op && op->type == NIDENT && op->borrow_sym_id > 0) {
        if (out_is_mut) *out_is_mut = is_mut;
        if (out_sym_id) *out_sym_id = op->borrow_sym_id;
        return 1;
    }
    return 0;
}

static int ExtractRefTargetSymEx(const Compiler *c, const Node *expr,
                                 int *out_is_mut, int *out_sym_id) {
    if (ExtractRefTargetSym(expr, out_is_mut, out_sym_id)) return 1;
    if (c && expr && expr->type == NIDENT && expr->sval) {
        for (size_t i = c->ownership.borrow_count; i > 0; i--) {
            const BorrowTracker *b = &c->ownership.borrows[i - 1];
            if ((expr->borrow_sym_id > 0 && b->borrower_sym_id == expr->borrow_sym_id) ||
                (b->borrower_sym_id <= 0 && b->borrower[0] &&
                 strcmp(b->borrower, expr->sval) == 0)) {
                if (b->target_sym_id > 0) {
                    if (out_is_mut) *out_is_mut = b->is_mutable;
                    if (out_sym_id) *out_sym_id = b->target_sym_id;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static void CheckConflicts(Compiler *c, Node *n, int target_sym_id, const char *borrowedvar,
                           int startline, int ismutborrow,
                           int borrower_sym_id, const char *borrowvar,
                           const Node *decl_node, const Node *last_node, int *phase) {
    if (!n || !c || target_sym_id <= 0 || c->ownership.suppress_diagnostics || *phase >= 2) return;
    const char *diag_target = (borrowedvar && borrowedvar[0]) ? borrowedvar : "value";
    const char *diag_borrow = (borrowvar && borrowvar[0]) ? borrowvar : "ref";

    if (n == decl_node) {
        *phase = last_node ? 1 : 2;
        return;
    }
    if (n == last_node) {
        *phase = 2;
        return;
    }

    if (*phase == 1) {
        if (n->type == NASSIGN) {
            Node *target = n->assign.target;
            while (target && target->type == NMEMBER) target = target->member.obj;
            while (target && target->type == NINDEX) target = target->index.arr;
            if (target && target->type == NIDENT && target->borrow_sym_id == target_sym_id) {
                Diagnostic diag;
                char dmsg[256];
                snprintf(dmsg, sizeof(dmsg), "cannot mutate `%s` while it is %s borrowed",
                         diag_target, ismutborrow ? "mutably" : "immutably");
                DiagnosticInit(&diag, DIAG_ERROR, "E0596", dmsg);
                const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
                if (startline > 0 && startline != n->line) {
                    DiagnosticAddSpan(&diag, srcfile, startline, 1, (int)strlen(diag_borrow),
                                      ismutborrow ? "mutable borrow occurs here" : "immutable borrow occurs here", 0);
                }
                DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(diag_target), "assignment to borrowed variable occurs here", 1);
                DiagnosticEmit(&diag);
                char buf[320];
                snprintf(buf, sizeof(buf), "error[E0596]: %s", dmsg);
                BorrowEmitError(c, n->line, buf);
            }
            int otherismut = 0, ref_tid = 0;
            if (n->assign.value && ExtractRefTargetSym(n->assign.value, &otherismut, &ref_tid) &&
                ref_tid == target_sym_id && (ismutborrow || otherismut)) {
                const char *code_code = (ismutborrow && otherismut) ? "E0499" : "E0502";
                char dmsg[256];
                snprintf(dmsg, sizeof(dmsg),
                         (ismutborrow && otherismut)
                             ? "cannot borrow `%s` as mutable more than once at a time"
                             : "cannot borrow `%s` mutably while it's immutably borrowed",
                         diag_target);
                Diagnostic diag;
                DiagnosticInit(&diag, DIAG_ERROR, code_code, dmsg);
                DiagnosticEmit(&diag);
                char buf[320];
                snprintf(buf, sizeof(buf), "error[%s]: %s", code_code, dmsg);
                BorrowEmitError(c, n->line, buf);
            }
            if (n->assign.value && n->assign.value->type == NIDENT &&
                n->assign.value->borrow_sym_id == target_sym_id) {
                const char *st = GetIdentTypeSym(c, n->assign.value);
                if (IsMovableTypeName(c, st)) {
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "cannot move out of `%s` because it is borrowed", diag_target);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0505", dmsg);
                    DiagnosticEmit(&diag);
                    char buf[320];
                    snprintf(buf, sizeof(buf), "error[E0505]: %s", dmsg);
                    BorrowEmitError(c, n->line, buf);
                }
            }
        } else if (n->type == NVARDECL || n->type == NCONSTDECL) {
            Node *init = n->decl.init;
            int otherismut = 0, ref_tid = 0;
            if (init && ExtractRefTargetSym(init, &otherismut, &ref_tid) && ref_tid == target_sym_id) {
                if ((ismutborrow || otherismut) && n->borrow_sym_id != borrower_sym_id) {
                    const char *code_code = (ismutborrow && otherismut) ? "E0499" : "E0502";
                    const char *decl_name = (n->decl.name && n->decl.name[0]) ? n->decl.name : "ref";
                    Diagnostic diag;
                    char dmsg[256];
                    if (ismutborrow && otherismut) {
                        snprintf(dmsg, sizeof(dmsg), "cannot borrow `%s` as mutable more than once at a time", diag_target);
                    } else {
                        snprintf(dmsg, sizeof(dmsg), "cannot borrow `%s` mutably while it's immutably borrowed", diag_target);
                    }
                    DiagnosticInit(&diag, DIAG_ERROR, code_code, dmsg);
                    const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
                    if (startline > 0 && startline != n->line) {
                        char lbuf[128];
                        snprintf(lbuf, sizeof(lbuf), "%s borrow occurs here", ismutborrow ? "mutable" : "immutable");
                        DiagnosticAddSpan(&diag, srcfile, startline, 1, (int)strlen(diag_borrow), lbuf, 0);
                    }
                    char lbuf2[128];
                    snprintf(lbuf2, sizeof(lbuf2), "%s borrow occurs here", otherismut ? "mutable" : "immutable");
                    DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(decl_name), lbuf2, 1);
                    DiagnosticEmit(&diag);
                    char buf[320];
                    snprintf(buf, sizeof(buf), "error[%s]: %s", code_code, dmsg);
                    BorrowEmitError(c, n->line, buf);
                }
            } else if (init && init->type == NIDENT && init->borrow_sym_id == target_sym_id) {
                const char *st = GetIdentTypeSym(c, init);
                if (IsMovableTypeName(c, st)) {
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "cannot move out of `%s` because it is borrowed", diag_target);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0505", dmsg);
                    DiagnosticEmit(&diag);
                    char buf[320];
                    snprintf(buf, sizeof(buf), "error[E0505]: %s", dmsg);
                    BorrowEmitError(c, n->line, buf);
                }
            }
        } else if (ismutborrow && n->type == NIDENT && n->borrow_sym_id == target_sym_id) {
            Diagnostic diag;
            char dmsg[256];
            snprintf(dmsg, sizeof(dmsg), "cannot use `%s` because it was mutably borrowed", diag_target);
            DiagnosticInit(&diag, DIAG_ERROR, "E0503", dmsg);
            const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
            if (srcfile[0] && n->line > 0) {
                DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(diag_target), "use of borrowed value here", 1);
            }
            DiagnosticEmit(&diag);
            char buf[320];
            snprintf(buf, sizeof(buf), "error[E0503]: %s", dmsg);
            BorrowEmitError(c, n->line, buf);
        }
    }

    switch (n->type) {
        case NBINOP:
            CheckConflicts(c, n->binop.left, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->binop.right, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NUNOP:
            if (n->unop.op && (!strcmp(n->unop.op, "&") || !strcmp(n->unop.op, "&mut"))) break;
            CheckConflicts(c, n->unop.operand, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NREF:
        case NMUTREF:
            if (*phase == 1) {
                int rmut = (n->type == NMUTREF), rtid = 0;
                if (ExtractRefTargetSym(n, &rmut, &rtid) && rtid == target_sym_id && (ismutborrow || rmut)) {
                    const char *cc = (ismutborrow && rmut) ? "E0499" : "E0502";
                    char buf[256];
                    snprintf(buf, sizeof(buf), "error[%s]: cannot borrow `%s` while already borrowed", cc, diag_target);
                    Diagnostic diag;
                    DiagnosticInit(&diag, DIAG_ERROR, cc, buf);
                    DiagnosticEmit(&diag);
                    BorrowEmitError(c, n->line, buf);
                }
            }
            break;
        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) CheckConflicts(c, n->decl.init, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NFNDECL:
            CheckConflicts(c, n->fn.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NBLOCK:
        case NPROGRAM:
            for (int i = 0; i < n->block.count && *phase < 2; i++) {
                CheckConflicts(c, n->block.stmts[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NIF:
            CheckConflicts(c, n->ifn.cond, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->ifn.then, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            if (n->ifn.els) CheckConflicts(c, n->ifn.els, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NTERNARY:
            CheckConflicts(c, n->ternary.cond, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->ternary.tval, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->ternary.fval, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NWHILE:
            CheckConflicts(c, n->whilen.cond, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->whilen.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NFOR:
            if (n->forn.init) CheckConflicts(c, n->forn.init, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            if (n->forn.cond) CheckConflicts(c, n->forn.cond, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            if (n->forn.post) CheckConflicts(c, n->forn.post, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->forn.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NFORIN:
            CheckConflicts(c, n->forin.iter, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->forin.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NTRYCATCH:
            CheckConflicts(c, n->trycatch.tryblock, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->trycatch.catchblock, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->trycatch.finallyblock, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
        case NTRYPROPAGATE:
        case NDEFER:
        case NERRDEFER:
        case NSPREAD:
            if (n->single.expr) CheckConflicts(c, n->single.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NREGION:
            CheckConflicts(c, n->region.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NNURSERY:
            CheckConflicts(c, n->nursery.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NATOMIC:
            CheckConflicts(c, n->atomicn.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NCAST:
            CheckConflicts(c, n->cast.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NASSIGN:
            CheckConflicts(c, n->assign.value, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            if (n->assign.target && n->assign.target->type != NIDENT) {
                CheckConflicts(c, n->assign.target, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NCALL:
            CheckConflicts(c, n->call.callee, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            for (int i = 0; i < n->call.argc && *phase < 2; i++) {
                CheckConflicts(c, n->call.args[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NINDEX:
            CheckConflicts(c, n->index.arr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            CheckConflicts(c, n->index.idx, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NMEMBER:
            CheckConflicts(c, n->member.obj, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NARRLIT:
            for (int i = 0; i < n->arrlit.count; i++) {
                CheckConflicts(c, n->arrlit.elems[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NMAPLIT:
            for (int i = 0; i < n->maplit.count; i++) {
                CheckConflicts(c, n->maplit.vals[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NSTRUCTINIT:
            CheckConflicts(c, n->structinit.spread, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            for (int i = 0; i < n->structinit.fc; i++) {
                CheckConflicts(c, n->structinit.fvals[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NHANDLE:
            CheckConflicts(c, n->handlen.body, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            for (int i = 0; i < n->handlen.count; i++) {
                CheckConflicts(c, n->handlen.handlers[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NPERFORM:
            for (int i = 0; i < n->performn.argcount; i++) {
                CheckConflicts(c, n->performn.args[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NRESUME:
            CheckConflicts(c, n->resumen.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NINC:
        case NDEC:
            CheckConflicts(c, n->incdec.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                CheckConflicts(c, n->chainedcmp.exprs[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NMATCH:
            CheckConflicts(c, n->match.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            for (int i = 0; i < n->match.count; i++) {
                CheckConflicts(c, n->match.patterns[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
                CheckConflicts(c, n->match.bodies[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
                if (n->match.guards && n->match.guards[i]) {
                    CheckConflicts(c, n->match.guards[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
                }
            }
            break;
        case NAWAIT:
            CheckConflicts(c, n->awaitn.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NSPAWN:
            CheckConflicts(c, n->spawnn.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NYIELD:
            CheckConflicts(c, n->yieldstmt.expr, target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            break;
        case NTUPLE:
            for (int i = 0; i < n->tuple.count; i++) {
                CheckConflicts(c, n->tuple.elems[i], target_sym_id, diag_target, startline, ismutborrow, borrower_sym_id, diag_borrow, decl_node, last_node, phase);
            }
            break;
        case NUNSAFE:
            break;
        default:
            break;
    }
}

static const char *InferExprTypeName(Compiler *c, Node *expr, Node *root) {
    if (!expr) return NULL;
    if (expr->type == NINT) return "int";
    if (expr->type == NFLOAT) return "float";
    if (expr->type == NBOOL) return "bool";
    if (expr->type == NSTR) return "string";
    if (expr->type == NNEW && expr->newobj.name) return expr->newobj.name;
    if (expr->type == NSTRUCTINIT && expr->structinit.typename) return expr->structinit.typename;
    if (expr->type == NREF) return "&";
    if (expr->type == NMUTREF) return "&mut";
    if (expr->type == NUNOP && expr->unop.op &&
        (strcmp(expr->unop.op, "&") == 0 || strcmp(expr->unop.op, "&mut") == 0)) {
        return expr->unop.op;
    }
    if (expr->type == NIDENT && expr->sval) {
        BorrowSym *sym = (expr->borrow_sym_id > 0)
                             ? ResolveBorrowSymById(c, expr->borrow_sym_id)
                             : ResolveBorrowSym(c, expr->sval);
        if (sym && sym->typename[0]) return sym->typename;
        if (c && c->current) {
            int slot = CompResolveLocal(c, expr->sval);
            if (slot >= 0 && c->current->locals[slot].typename[0]) {
                return c->current->locals[slot].typename;
            }
        }
        return NULL;
    }
    if (expr->type == NBINOP && expr->binop.op && strcmp(expr->binop.op, "+") == 0) {
        const char *lt = InferExprTypeName(c, expr->binop.left, root);
        const char *rt = InferExprTypeName(c, expr->binop.right, root);
        if ((lt && strcmp(lt, "string") == 0) || (rt && strcmp(rt, "string") == 0)) {
            return "string";
        }
    }
    (void)root;
    return NULL;
}

static const char *GetIdentTypeSym(Compiler *c, Node *ident) {
    if (!c || !ident || ident->type != NIDENT) return NULL;
    BorrowSym *sym = (ident->borrow_sym_id > 0)
                         ? ResolveBorrowSymById(c, ident->borrow_sym_id)
                         : ResolveBorrowSym(c, ident->sval);
    if (sym && sym->typename[0]) return sym->typename;
    if (c->current && ident->sval) {
        int slot = CompResolveLocal(c, ident->sval);
        if (slot >= 0 && c->current->locals[slot].typename[0]) {
            return c->current->locals[slot].typename;
        }
    }
    return NULL;
}

int CompIsCopyTypeName(const char *typename) {
    if (!typename) return 0;
    const char *canon = CompCanonicalPrimitiveType(typename);
    if (!strcmp(canon, "int") || !strcmp(canon, "float") || !strcmp(canon, "bool")) return 1;
    if (typename[0] == '*') return 1;
    return 0;
}

static int IsStructType(Compiler *c, const char *typename) {
    if (!c || !typename) return 0;
    for (int i = 0; i < c->structcount; i++) {
        if (strcmp(c->structs[i].name, typename) == 0) return 1;
    }
    return 0;
}

static int IsPinNedType(Compiler *c, const char *typename) {
    if (!c || !typename) return 0;
    if (strstr(typename, "Pin") != NULL) return 1;
    for (int i = 0; i < c->structcount; i++) {
        if (strcmp(c->structs[i].name, typename) == 0) {
            CompilerStruct *s = &c->structs[i];
            for (int j = 0; j < s->fc; j++) {
                if (s->ftypes[j] && strstr(s->ftypes[j], typename) != NULL) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int IsMovableTypeName(Compiler *c, const char *srctype) {
    if (!srctype || !srctype[0]) return 0;
    if (CompIsCopyTypeName(srctype)) return 0;
    return IsStructType(c, srctype) || IsPinNedType(c, srctype) ||
           strcmp(srctype, "string") == 0 || strcmp(srctype, "str") == 0;
}

static void RecordMoveSym(Compiler *c, int sym_id, const char *varname, int line, const char *target) {
    if (!c || sym_id <= 0) return;
    for (size_t i = 0; i < c->ownership.move_count; i++) {
        if (c->ownership.moves[i].sym_id == sym_id) return;
    }
    if (!EnsureMoveCapacity(c, c->ownership.move_count + 1, line)) return;
    MovedVarEntry *mv = &c->ownership.moves[c->ownership.move_count++];
    mv->sym_id = sym_id;
    strncpy(mv->name, varname ? varname : "", 127);
    mv->name[127] = '\0';
    mv->move_line = line;
    strncpy(mv->target, target ? target : "", 127);
    mv->target[127] = '\0';
}

static MovedVarEntry *GetMovedEntrySym(Compiler *c, int sym_id) {
    if (!c || sym_id <= 0) return NULL;
    for (size_t i = 0; i < c->ownership.move_count; i++) {
        if (c->ownership.moves[i].sym_id == sym_id) return &c->ownership.moves[i];
    }
    return NULL;
}

static void RemoveMoveSym(Compiler *c, int sym_id) {
    if (!c || sym_id <= 0) return;
    size_t write_idx = 0;
    for (size_t i = 0; i < c->ownership.move_count; i++) {
        if (c->ownership.moves[i].sym_id != sym_id) {
            if (write_idx != i) c->ownership.moves[write_idx] = c->ownership.moves[i];
            write_idx++;
        }
    }
    c->ownership.move_count = write_idx;
}

static int IsMovedSym(Compiler *c, int sym_id) {
    return GetMovedEntrySym(c, sym_id) != NULL;
}

static MovedVarEntry *SnapshotMoves(Compiler *c, size_t start_idx, size_t *out_count, int line) {
    size_t cnt = (c && c->ownership.move_count > start_idx)
                     ? (c->ownership.move_count - start_idx) : 0;
    *out_count = cnt;
    if (cnt == 0) return NULL;
    MovedVarEntry *snap = (MovedVarEntry *)malloc(cnt * sizeof(MovedVarEntry));
    if (!snap) {
        c->ownership.suppress_diagnostics = 0;
        CompError(c, line, "CompilerError: out of memory snapshotting ownership state");
        *out_count = 0;
        return NULL;
    }
    memcpy(snap, c->ownership.moves + start_idx, cnt * sizeof(MovedVarEntry));
    return snap;
}

static int RestoreMoves(Compiler *c, const MovedVarEntry *snap, size_t cnt, int line) {
    if (!c) return 0;
    if (cnt == 0) {
        c->ownership.move_count = 0;
        return 1;
    }
    if (!EnsureMoveCapacity(c, cnt, line)) return 0;
    memcpy(c->ownership.moves, snap, cnt * sizeof(MovedVarEntry));
    c->ownership.move_count = cnt;
    return 1;
}

static int MergeUniqueMoves(Compiler *c, const MovedVarEntry *extra, size_t extra_cnt) {
    int added = 0;
    for (size_t i = 0; i < extra_cnt; i++) {
        if (!IsMovedSym(c, extra[i].sym_id)) {
            RecordMoveSym(c, extra[i].sym_id, extra[i].name, extra[i].move_line, extra[i].target);
            added++;
        }
    }
    return added;
}

/* Fixed-point dataflow analysis over loop control-flow edges (cond -> body -> post).
 * Computes the converged loop-header move set M*, then runs a single diagnostic pass. */
static void RunLoopFixedPoint(Compiler *c, Node *cond, Node *body, Node *post, Node *root, int line) {
    if (!c) return;
    int saved_suppress = c->ownership.suppress_diagnostics;
    size_t entry_borrow_count = c->ownership.borrow_count;
    size_t entry_sym_count = c->ownership.sym_count;
    size_t hdr_cnt = 0;
    MovedVarEntry *hdr_moves = SnapshotMoves(c, 0, &hdr_cnt, line);
    if (c->ownership.move_count > 0 && !hdr_moves) return;

    c->ownership.suppress_diagnostics = 1;
    for (int round = 0; round < 64; round++) {
        PopScopeSyms(c, entry_sym_count);
        if (!RestoreMoves(c, hdr_moves, hdr_cnt, line)) break;
        c->ownership.borrow_count = entry_borrow_count;

        if (cond) CompCheckBorrows(c, cond, root);
        if (body) CompCheckBorrows(c, body, root);
        if (post) CompCheckBorrows(c, post, root);
        PopScopeSyms(c, entry_sym_count);

        size_t out_cnt = 0;
        MovedVarEntry *out_moves = SnapshotMoves(c, 0, &out_cnt, line);
        if (!RestoreMoves(c, hdr_moves, hdr_cnt, line)) {
            free(out_moves);
            break;
        }
        int changed = MergeUniqueMoves(c, out_moves, out_cnt);
        free(out_moves);
        if (!changed) break;

        free(hdr_moves);
        hdr_moves = SnapshotMoves(c, 0, &hdr_cnt, line);
    }

    PopScopeSyms(c, entry_sym_count);
    c->ownership.suppress_diagnostics = saved_suppress;
    c->ownership.borrow_count = entry_borrow_count;
    (void)RestoreMoves(c, hdr_moves, hdr_cnt, line);
    free(hdr_moves);

    if (cond) CompCheckBorrows(c, cond, root);
    if (body) CompCheckBorrows(c, body, root);
    if (post) CompCheckBorrows(c, post, root);
    PopScopeSyms(c, entry_sym_count);
}

void CompCheckBorrows(Compiler *c, Node *n, Node *root) {
    if (!n || !c || c->ownership.binding_failed) return;
    if (n == root && c->ownership.scope_depth == 0) {
        if (!EnsureAstBorrowSyms(c, root)) return;
    }
    if (n->type == NIDENT && n->sval) {
        BorrowSym *sym = (n->borrow_sym_id > 0)
                             ? ResolveBorrowSymById(c, n->borrow_sym_id)
                             : ResolveBorrowSym(c, n->sval);
        int sym_id = (n->borrow_sym_id > 0) ? n->borrow_sym_id : (sym ? sym->sym_id : 0);
        if (sym_id > 0 && IsMovedSym(c, sym_id) && !c->ownership.suppress_diagnostics) {
            MovedVarEntry *entry = GetMovedEntrySym(c, sym_id);
            int decl_line = sym ? sym->decl_line : 0;
            int move_line = (entry && entry->move_line > 0) ? entry->move_line : (n->line > 1 ? n->line - 1 : 1);
            const char *target = (entry && entry->target[0]) ? entry->target : "y";

            Diagnostic diag;
            char dmsg[256];
            snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->sval);
            DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);

            const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
            if (decl_line > 0 && decl_line != move_line && decl_line != n->line) {
                DiagnosticAddSpan(&diag, srcfile, decl_line, 1, (int)strlen(n->sval), "move occurs because variable does not implement `Copy`", 0);
            }
            if (move_line > 0 && move_line != n->line) {
                DiagnosticAddSpan(&diag, srcfile, move_line, 1, 4, "value moved here", 0);
            }
            DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->sval), "value used here after move", 1);

            char dnote[256];
            snprintf(dnote, sizeof(dnote), "`%s` was moved because it does not implement the `Copy` trait", n->sval);
            DiagnosticSetNote(&diag, dnote);
            DiagnosticSetHelp(&diag, "consider cloning the value or borrowing it with `&` instead of transferring ownership");
            DiagnosticEmit(&diag);

            char buf[512];
            snprintf(buf, sizeof(buf),
                "error[E0382]: Use of moved value `%s`\n"
                "  --> line %d\n"
                "   |\n"
                " %d | let %s = %s;\n"
                "   | - value moved here\n"
                " %d | %s;\n"
                "   | ^^^^^^ value used here after move\n"
                "   |\n"
                "note: `%s` was moved because it does not implement the `Copy` trait.",
                n->sval, n->line, move_line, target, n->sval, n->line, n->sval, n->sval);
            BorrowEmitError(c, n->line, buf);
        }
    }
    if (n->type == NASSIGN) {
        Node *val = n->assign.value;
        if (val && val->type == NIDENT) {
            const char *srcname = GetIdentTypeSym(c, val);
            if (srcname && IsPinNedType(c, srcname)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", val->sval);
                BorrowEmitError(c, n->line, buf);
            }
        }
    }
    if (n->type == NCALL) {
        for (int i = 0; i < n->call.argc; i++) {
            Node *arg = n->call.args[i];
            if (arg->type == NIDENT) {
                const char *srcname = GetIdentTypeSym(c, arg);
                if (srcname && IsPinNedType(c, srcname)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", arg->sval);
                    BorrowEmitError(c, n->line, buf);
                }
            }
        }
    }
    if (n->type == NRETURN && !c->ownership.suppress_diagnostics && n->single.expr) {
        Node *queue[64];
        int qh = 0, qt = 0;
        queue[qt++] = n->single.expr;
        while (qh < qt) {
            Node *expr = queue[qh++];
            if (!expr) continue;
            if (expr->type == NIDENT) {
                BorrowSym *sym = (expr->borrow_sym_id > 0)
                                     ? ResolveBorrowSymById(c, expr->borrow_sym_id)
                                     : ResolveBorrowSym(c, expr->sval);
                const char *typename = GetIdentTypeSym(c, expr);
                int is_param = sym ? sym->is_param : 0;
                if (!is_param && typename && strchr(typename, '&') != NULL) {
                    int decl_line = sym ? sym->decl_line : 0;
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "cannot return reference to local variable `%s`", expr->sval);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0515", dmsg);
                    const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
                    if (decl_line > 0 && decl_line != n->line) {
                        DiagnosticAddSpan(&diag, srcfile, decl_line, 1, (int)strlen(expr->sval), "local variable declared here", 0);
                    }
                    DiagnosticAddSpan(&diag, srcfile, n->line, 1, 6, "returns a reference to data owned by the current function", 1);
                    DiagnosticSetHelp(&diag, "functions cannot return references to data created within them; return an owned value instead");
                    DiagnosticEmit(&diag);
                    char buf[256];
                    snprintf(buf, sizeof(buf), "LifetimeError: cannot return reference to local variable '%s'", expr->sval);
                    BorrowEmitError(c, n->line, buf);
                }
            } else if (expr->type == NREF || expr->type == NMUTREF ||
                       (expr->type == NUNOP && (!strcmp(expr->unop.op, "&") || !strcmp(expr->unop.op, "&mut")))) {
                Node *operand = (expr->type == NREF || expr->type == NMUTREF) ? expr->refnode.expr : expr->unop.operand;
                while (operand && operand->type == NMEMBER) operand = operand->member.obj;
                while (operand && operand->type == NINDEX) operand = operand->index.arr;
                if (operand && operand->type == NIDENT) {
                    BorrowSym *sym = (operand->borrow_sym_id > 0)
                                         ? ResolveBorrowSymById(c, operand->borrow_sym_id)
                                         : ResolveBorrowSym(c, operand->sval);
                    if (sym || CompResolveLocal(c, operand->sval) >= 0) {
                        int decl_line = sym ? sym->decl_line : 0;
                        Diagnostic diag;
                        char dmsg[256];
                        snprintf(dmsg, sizeof(dmsg), "cannot return reference to local variable `%s`", operand->sval);
                        DiagnosticInit(&diag, DIAG_ERROR, "E0515", dmsg);
                        const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
                        if (decl_line > 0 && decl_line != n->line) {
                            DiagnosticAddSpan(&diag, srcfile, decl_line, 1, (int)strlen(operand->sval), "local variable declared here", 0);
                        }
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, 6, "returns a reference to data owned by the current function", 1);
                        DiagnosticSetHelp(&diag, "functions cannot return references to data created within them; return an owned value instead");
                        DiagnosticEmit(&diag);
                        char buf[256];
                        snprintf(buf, sizeof(buf), "LifetimeError: cannot return reference to local variable '%s'", operand->sval);
                        BorrowEmitError(c, n->line, buf);
                    }
                }
            } else if (expr->type == NTUPLE) {
                for (int i = 0; i < expr->tuple.count && qt < 64; i++) queue[qt++] = expr->tuple.elems[i];
            } else if (expr->type == NARRLIT) {
                for (int i = 0; i < expr->arrlit.count && qt < 64; i++) queue[qt++] = expr->arrlit.elems[i];
            } else if (expr->type == NMAPLIT) {
                for (int i = 0; i < expr->maplit.count && qt < 64; i++) queue[qt++] = expr->maplit.vals[i];
            } else if (expr->type == NSTRUCTINIT) {
                for (int i = 0; i < expr->structinit.fc && qt < 64; i++) queue[qt++] = expr->structinit.fvals[i];
            } else if (expr->type == NTERNARY) {
                if (qt < 64) queue[qt++] = expr->ternary.tval;
                if (qt < 64) queue[qt++] = expr->ternary.fval;
            } else if (expr->type == NCAST) {
                if (qt < 64) queue[qt++] = expr->cast.expr;
            }
        }
    }
    if (n->type == NRETURN) {
        Node *expr = n->single.expr;
        if (expr && expr->type == NIDENT) {
            const char *srcname = GetIdentTypeSym(c, expr);
            if (srcname && IsPinNedType(c, srcname)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", expr->sval);
                BorrowEmitError(c, n->line, buf);
            }
        }
    }
    switch (n->type) {
        case NBINOP:
            CompCheckBorrows(c, n->binop.left, root);
            CompCheckBorrows(c, n->binop.right, root);
            break;
        case NUNSAFE: {
            int saved_sup = c->ownership.suppress_diagnostics;
            c->ownership.suppress_diagnostics = 1;
            if (n->single.expr) CompCheckBorrows(c, n->single.expr, root);
            c->ownership.suppress_diagnostics = saved_sup;
            break;
        }
        case NUNOP:
            CompCheckBorrows(c, n->unop.operand, root);
            break;
        case NREF:
        case NMUTREF:
            if (n->refnode.expr) CompCheckBorrows(c, n->refnode.expr, root);
            break;
        case NVARDECL:
        case NCONSTDECL: {
            const char *decl_tname = (n->decl.tname && n->decl.tname[0])
                                         ? n->decl.tname
                                         : InferExprTypeName(c, n->decl.init, root);
            Node *init = n->decl.init;
            if (init) {
                CompCheckBorrows(c, init, root);
                Node *mv_nodes[2] = { NULL, NULL };
                int mv_n = 0;
                if (init->type == NIDENT && init->sval) mv_nodes[mv_n++] = init;
                else if (init->type == NTERNARY) {
                    if (init->ternary.tval && init->ternary.tval->type == NIDENT && init->ternary.tval->sval)
                        mv_nodes[mv_n++] = init->ternary.tval;
                    if (init->ternary.fval && init->ternary.fval->type == NIDENT && init->ternary.fval->sval)
                        mv_nodes[mv_n++] = init->ternary.fval;
                }
                for (int mi = 0; mi < mv_n; mi++) {
                    Node *mn = mv_nodes[mi];
                    int src_id = mn->borrow_sym_id;
                    BorrowSym *src_sym = (src_id > 0) ? ResolveBorrowSymById(c, src_id) : ResolveBorrowSym(c, mn->sval);
                    if (src_id <= 0 && src_sym) src_id = src_sym->sym_id;
                    const char *srctype = GetIdentTypeSym(c, mn);
                    if (srctype && IsPinNedType(c, srctype)) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", mn->sval);
                        BorrowEmitError(c, n->line, buf);
                    }
                    int is_fn = (src_id <= 0) && (CompResolveGlobal(c, mn->sval, 0) >= 0);
                    if (!is_fn && src_id > 0 && IsMovableTypeName(c, srctype)) {
                        RecordMoveSym(c, src_id, mn->sval, n->line, n->decl.name);
                    }
                }
            }
            int borrower_sym_id = PushBorrowSymWithId(c, n->borrow_sym_id, n->decl.name, decl_tname, n->line);
            if (n->borrow_sym_id <= 0 && borrower_sym_id > 0) n->borrow_sym_id = borrower_sym_id;
            if (init && (init->type == NREF || init->type == NMUTREF ||
                         (init->type == NUNOP && (!strcmp(init->unop.op, "&") || !strcmp(init->unop.op, "&mut"))))) {
                Node *operand = (init->type == NREF || init->type == NMUTREF) ? init->refnode.expr : init->unop.operand;
                while (operand && operand->type == NMEMBER) operand = operand->member.obj;
                while (operand && operand->type == NINDEX) operand = operand->index.arr;
                if (operand && operand->type == NIDENT && operand->sval) {
                    const char *borrowedvar = operand->sval;
                    const char *borrowvar = n->decl.name;
                    int target_id = operand->borrow_sym_id;
                    BorrowSym *target_sym = (target_id > 0) ? ResolveBorrowSymById(c, target_id) : ResolveBorrowSym(c, borrowedvar);
                    if (target_id <= 0 && target_sym) target_id = target_sym->sym_id;
                    int ismutborrow = (init->type == NMUTREF) || (init->type == NUNOP && !strcmp(init->unop.op, "&mut"));
                    RecordBorrowSym(c, borrower_sym_id, target_id,
                                    borrowvar, borrowedvar, c->ownership.scope_depth, ismutborrow, n->line);
                    if (!c->ownership.suppress_diagnostics && target_id > 0 && borrower_sym_id > 0) {
                        int seen_decl = 0;
                        Node *last_node = NULL;
                        (void)FindLastUse(root, borrower_sym_id, n->line, n, &seen_decl, &last_node);
                        int phase = 0;
                        CheckConflicts(c, root, target_id, borrowedvar, n->line,
                                       ismutborrow, borrower_sym_id, borrowvar,
                                       n, last_node, &phase);
                    }
                }
            }
            break;
        }
        case NFNDECL: {
            FnProto *savedcurrent = c->current;
            char *mangled = CompMangleName(c, n->fn.name);
            for (int i = 0; i < c->fncount; i++) {
                if ((mangled && strcmp(c->fns[i]->name, mangled) == 0) ||
                    strcmp(c->fns[i]->name, n->fn.name) == 0) {
                    c->current = c->fns[i];
                    break;
                }
            }
            if (mangled) free(mangled);
            size_t saved_cnt = 0;
            MovedVarEntry *saved_moves = SnapshotMoves(c, 0, &saved_cnt, n->line);
            size_t saved_syms = c->ownership.sym_count;
            size_t saved_borrows = c->ownership.borrow_count;
            int saved_depth = c->ownership.scope_depth;
            c->ownership.scope_depth++;
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.pnames && n->fn.pnames[i]) {
                    const char *pt = (n->fn.ptypes && n->fn.ptypes[i]) ? n->fn.ptypes[i] : "";
                    PushBorrowSymWithIdEx(c, 0, n->fn.pnames[i], pt, n->line, 1);
                }
            }
            if (EnsureAstBorrowSyms(c, n->fn.body)) {
                CompCheckBorrows(c, n->fn.body, n->fn.body);
            }
            PopScopeSyms(c, saved_syms);
            c->ownership.borrow_count = saved_borrows;
            c->ownership.scope_depth = saved_depth;
            MergeUniqueMoves(c, saved_moves, saved_cnt);
            free(saved_moves);
            c->current = savedcurrent;
            break;
        }
        case NBLOCK:
        case NPROGRAM: {
            size_t saved_syms = c->ownership.sym_count;
            int curdepth = c->current ? c->current->scopedepth : 0;
            c->ownership.scope_depth++;
            if (c->current) c->current->scopedepth++;
            for (int i = 0; i < n->block.count; i++) {
                CompCheckBorrows(c, n->block.stmts[i], n);
            }
            ExitScopeBorrows(c, c->ownership.scope_depth);
            PopScopeSyms(c, saved_syms);
            c->ownership.scope_depth--;
            if (c->current) c->current->scopedepth = curdepth;
            break;
        }
        case NIF: {
            CompCheckBorrows(c, n->ifn.cond, root);
            size_t saved_syms = c->ownership.sym_count;
            size_t before_cnt = 0;
            MovedVarEntry *before_moves = SnapshotMoves(c, 0, &before_cnt, n->line);
            if (c->ownership.move_count > 0 && !before_moves) break;

            CompCheckBorrows(c, n->ifn.then, root);
            PopScopeSyms(c, saved_syms);
            size_t then_cnt = 0;
            MovedVarEntry *moved_then = SnapshotMoves(c, 0, &then_cnt, n->line);
            if (c->ownership.move_count > 0 && !moved_then) {
                free(before_moves);
                break;
            }

            if (n->ifn.els) {
                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                CompCheckBorrows(c, n->ifn.els, root);
                PopScopeSyms(c, saved_syms);
                size_t els_cnt = 0;
                MovedVarEntry *moved_els = SnapshotMoves(c, 0, &els_cnt, n->line);
                if (moved_then) (void)RestoreMoves(c, moved_then, then_cnt, n->line);
                if (moved_els) MergeUniqueMoves(c, moved_els, els_cnt);
                free(moved_els);
            } else {
                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                if (moved_then) MergeUniqueMoves(c, moved_then, then_cnt);
            }
            free(moved_then);
            free(before_moves);
            break;
        }
        case NTERNARY: {
            CompCheckBorrows(c, n->ternary.cond, root);
            size_t before_cnt = 0;
            MovedVarEntry *before_moves = SnapshotMoves(c, 0, &before_cnt, n->line);
            if (c->ownership.move_count > 0 && !before_moves) break;
            CompCheckBorrows(c, n->ternary.tval, root);
            size_t t_cnt = 0;
            MovedVarEntry *t_moves = SnapshotMoves(c, 0, &t_cnt, n->line);
            (void)RestoreMoves(c, before_moves, before_cnt, n->line);
            CompCheckBorrows(c, n->ternary.fval, root);
            size_t f_cnt = 0;
            MovedVarEntry *f_moves = SnapshotMoves(c, 0, &f_cnt, n->line);
            if (t_moves) (void)RestoreMoves(c, t_moves, t_cnt, n->line);
            if (f_moves) MergeUniqueMoves(c, f_moves, f_cnt);
            free(t_moves);
            free(f_moves);
            free(before_moves);
            break;
        }
        case NWHILE:
            RunLoopFixedPoint(c, n->whilen.cond, n->whilen.body, NULL, root, n->line);
            break;
        case NFOR: {
            size_t saved_syms = c->ownership.sym_count;
            c->ownership.scope_depth++;
            if (n->forn.init) CompCheckBorrows(c, n->forn.init, root);
            RunLoopFixedPoint(c, n->forn.cond, n->forn.body, n->forn.post, root, n->line);
            ExitScopeBorrows(c, c->ownership.scope_depth);
            PopScopeSyms(c, saved_syms);
            c->ownership.scope_depth--;
            break;
        }
        case NFORIN: {
            CompCheckBorrows(c, n->forin.iter, root);
            size_t saved_syms = c->ownership.sym_count;
            c->ownership.scope_depth++;
            if (n->forin.var) {
                int vid = PushBorrowSymWithId(c, n->borrow_sym_id, n->forin.var, "", n->line);
                if (n->borrow_sym_id <= 0 && vid > 0) n->borrow_sym_id = vid;
            }
            if (n->forin.body) RunLoopFixedPoint(c, NULL, n->forin.body, NULL, root, n->line);
            ExitScopeBorrows(c, c->ownership.scope_depth);
            PopScopeSyms(c, saved_syms);
            c->ownership.scope_depth--;
            break;
        }
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
            if (n->single.expr) CompCheckBorrows(c, n->single.expr, root);
            break;
        case NASSIGN:
            CompCheckBorrows(c, n->assign.value, root);
            if (n->assign.target && n->assign.target->type == NIDENT) {
                int tid = n->assign.target->borrow_sym_id;
                if (tid <= 0) {
                    BorrowSym *tsym = ResolveBorrowSym(c, n->assign.target->sval);
                    if (tsym) tid = tsym->sym_id;
                }
                RemoveMoveSym(c, tid);
            } else {
                CompCheckBorrows(c, n->assign.target, root);
            }
            if (n->assign.value && n->assign.value->type == NIDENT) {
                int vid = n->assign.value->borrow_sym_id;
                int tid = (n->assign.target && n->assign.target->type == NIDENT) ? n->assign.target->borrow_sym_id : 0;
                int self_assign = (n->assign.target && n->assign.target->type == NIDENT &&
                                   ((vid > 0 && tid > 0) ? (vid == tid)
                                                         : (strcmp(n->assign.target->sval, n->assign.value->sval) == 0)));
                if (!self_assign) {
                    BorrowSym *vsym = (vid > 0) ? ResolveBorrowSymById(c, vid) : ResolveBorrowSym(c, n->assign.value->sval);
                    if (vid <= 0 && vsym) vid = vsym->sym_id;
                    const char *srctype = GetIdentTypeSym(c, n->assign.value);
                    int is_fn = (vid <= 0) && (CompResolveGlobal(c, n->assign.value->sval, 0) >= 0);
                    if (!is_fn && vid > 0 && IsMovableTypeName(c, srctype)) {
                        const char *tname = (n->assign.target && n->assign.target->type == NIDENT)
                                            ? n->assign.target->sval : "target";
                        RecordMoveSym(c, vid, n->assign.value->sval, n->line, tname);
                    }
                }
            }
            if (n->assign.target && n->assign.target->type == NIDENT && n->assign.value &&
                (n->assign.value->type == NREF || n->assign.value->type == NMUTREF ||
                 (n->assign.value->type == NUNOP && n->assign.value->unop.op &&
                  (!strcmp(n->assign.value->unop.op, "&") ||
                   !strcmp(n->assign.value->unop.op, "&mut"))))) {
                int ismutborrow = 0, target_id = 0;
                if (ExtractRefTargetSym(n->assign.value, &ismutborrow, &target_id)) {
                    int bid = n->assign.target->borrow_sym_id;
                    if (bid <= 0) {
                        BorrowSym *bs = ResolveBorrowSym(c, n->assign.target->sval);
                        if (bs) bid = bs->sym_id;
                    }
                    BorrowSym *ts = ResolveBorrowSymById(c, target_id);
                    const char *borrowedvar = ts ? ts->name : "value";
                    const char *borrowvar = n->assign.target->sval ? n->assign.target->sval : "ref";
                    RecordBorrowSym(c, bid, target_id, borrowvar, borrowedvar,
                                    c->ownership.scope_depth, ismutborrow, n->line);
                    if (!c->ownership.suppress_diagnostics && bid > 0) {
                        int seen_decl = 0;
                        Node *last_node = NULL;
                        (void)FindLastUse(root, bid, n->line, n, &seen_decl, &last_node);
                        int phase = 0;
                        CheckConflicts(c, root, target_id, borrowedvar, n->line,
                                       ismutborrow, bid, borrowvar, n, last_node, &phase);
                    }
                }
            }
            break;
        case NCALL: {
            CompCheckBorrows(c, n->call.callee, root);
            for (int i = 0; i < n->call.argc && !c->ownership.suppress_diagnostics; i++) {
                int m1 = 0, s1 = 0;
                if (ExtractRefTargetSymEx(c, n->call.args[i], &m1, &s1)) {
                    for (int j = i + 1; j < n->call.argc; j++) {
                        int m2 = 0, s2 = 0;
                        if (ExtractRefTargetSymEx(c, n->call.args[j], &m2, &s2) && s1 == s2 && (m1 || m2)) {
                            const char *cc = (m1 && m2) ? "E0499" : "E0502";
                            BorrowSym *bs = ResolveBorrowSymById(c, s1);
                            const char *nm = (bs && bs->name[0]) ? bs->name : "value";
                            char dmsg[256];
                            snprintf(dmsg, sizeof(dmsg), "cannot alias `%s` across mutable call arguments", nm);
                            Diagnostic diag;
                            DiagnosticInit(&diag, DIAG_ERROR, cc, dmsg);
                            DiagnosticEmit(&diag);
                            char buf[300];
                            snprintf(buf, sizeof(buf), "error[%s]: %s", cc, dmsg);
                            BorrowEmitError(c, n->line, buf);
                        }
                    }
                }
            }
            FnProto *callee_fp = NULL;
            if (c->is_static_mode && n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
                int fid = CompResolveGlobal(c, n->call.callee->sval, 0);
                if (fid >= 0 && fid < c->fncount) callee_fp = c->fns[fid];
            }
            for (int i = 0; i < n->call.argc; i++) {
                Node *arg = n->call.args[i];
                CompCheckBorrows(c, arg, root);
                if (c->is_static_mode && callee_fp && arg && arg->type == NIDENT) {
                    int is_ref_param = (callee_fp->ast && callee_fp->ast->type == NFNDECL &&
                                        i < callee_fp->ast->fn.pc && callee_fp->ast->fn.ptypes &&
                                        callee_fp->ast->fn.ptypes[i] &&
                                        callee_fp->ast->fn.ptypes[i][0] == '&');
                    if (!is_ref_param) {
                        int aid = arg->borrow_sym_id;
                        BorrowSym *asym = (aid > 0) ? ResolveBorrowSymById(c, aid) : ResolveBorrowSym(c, arg->sval);
                        if (aid <= 0 && asym) aid = asym->sym_id;
                        const char *srctype = GetIdentTypeSym(c, arg);
                        int is_fn = (aid <= 0) && (CompResolveGlobal(c, arg->sval, 0) >= 0);
                        if (!is_fn && aid > 0 && IsMovableTypeName(c, srctype)) {
                            RecordMoveSym(c, aid, arg->sval, n->line, callee_fp->name);
                        }
                    }
                }
            }
            break;
        }
        case NINDEX:
            CompCheckBorrows(c, n->index.arr, root);
            CompCheckBorrows(c, n->index.idx, root);
            break;
        case NMEMBER:
            CompCheckBorrows(c, n->member.obj, root);
            break;
        case NARRLIT:
            for (int i = 0; i < n->arrlit.count; i++) {
                CompCheckBorrows(c, n->arrlit.elems[i], root);
            }
            break;
        case NMAPLIT:
            for (int i = 0; i < n->maplit.count; i++) {
                CompCheckBorrows(c, n->maplit.vals[i], root);
            }
            break;
        case NMATCH: {
            CompCheckBorrows(c, n->match.expr, root);
            size_t before_cnt = 0;
            MovedVarEntry *before_moves = SnapshotMoves(c, 0, &before_cnt, n->line);
            if (c->ownership.move_count > 0 && !before_moves) break;
            size_t merged_cnt = before_cnt;
            MovedVarEntry *merged_moves = SnapshotMoves(c, 0, &merged_cnt, n->line);
            size_t saved_syms = c->ownership.sym_count;
            for (int i = 0; i < n->match.count; i++) {
                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                if (n->match.patterns) CompCheckBorrows(c, n->match.patterns[i], root);
                if (n->match.guards && n->match.guards[i]) CompCheckBorrows(c, n->match.guards[i], root);
                if (n->match.bodies) CompCheckBorrows(c, n->match.bodies[i], root);
                PopScopeSyms(c, saved_syms);
                size_t arm_cnt = 0;
                MovedVarEntry *arm_moves = SnapshotMoves(c, 0, &arm_cnt, n->line);
                if (merged_moves) (void)RestoreMoves(c, merged_moves, merged_cnt, n->line);
                if (arm_moves) MergeUniqueMoves(c, arm_moves, arm_cnt);
                free(arm_moves);
                free(merged_moves);
                merged_moves = SnapshotMoves(c, 0, &merged_cnt, n->line);
            }
            if (merged_moves) (void)RestoreMoves(c, merged_moves, merged_cnt, n->line);
            free(merged_moves);
            free(before_moves);
            break;
        }
        case NAWAIT:
            CompCheckBorrows(c, n->awaitn.expr, root);
            break;
        case NSPAWN:
            CompCheckBorrows(c, n->spawnn.expr, root);
            break;
        case NYIELD:
            CompCheckBorrows(c, n->yieldstmt.expr, root);
            break;
        case NTRYPROPAGATE:
            CompCheckBorrows(c, n->single.expr, root);
            break;
        case NTUPLE:
            for (int i = 0; i < n->tuple.count; i++) {
                CompCheckBorrows(c, n->tuple.elems[i], root);
            }
            break;
        case NDEFER:
        case NERRDEFER:
        case NSPREAD:
        case NCONST_EVAL:
            if (n->single.expr) CompCheckBorrows(c, n->single.expr, root);
            break;
        case NREGION: {
            size_t saved_syms = c->ownership.sym_count;
            c->ownership.scope_depth++;
            if (n->region.body) CompCheckBorrows(c, n->region.body, root);
            ExitScopeBorrows(c, c->ownership.scope_depth);
            PopScopeSyms(c, saved_syms);
            c->ownership.scope_depth--;
            break;
        }
        case NNURSERY: {
            size_t saved_syms = c->ownership.sym_count;
            c->ownership.scope_depth++;
            if (n->nursery.body) CompCheckBorrows(c, n->nursery.body, root);
            ExitScopeBorrows(c, c->ownership.scope_depth);
            PopScopeSyms(c, saved_syms);
            c->ownership.scope_depth--;
            break;
        }
        case NTRYCATCH: {
            size_t before_cnt = 0;
            MovedVarEntry *before_moves = SnapshotMoves(c, 0, &before_cnt, n->line);
            CompCheckBorrows(c, n->trycatch.tryblock, root);
            size_t try_cnt = 0;
            MovedVarEntry *try_moves = SnapshotMoves(c, 0, &try_cnt, n->line);
            if (n->trycatch.catchblock) {
                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                size_t saved_syms = c->ownership.sym_count;
                c->ownership.scope_depth++;
                if (n->trycatch.errvar && n->trycatch.errvar[0]) {
                    PushBorrowSymWithId(c, 0, n->trycatch.errvar, "string", n->line);
                }
                CompCheckBorrows(c, n->trycatch.catchblock, root);
                ExitScopeBorrows(c, c->ownership.scope_depth);
                PopScopeSyms(c, saved_syms);
                c->ownership.scope_depth--;
            }
            if (try_moves) MergeUniqueMoves(c, try_moves, try_cnt);
            free(try_moves);
            free(before_moves);
            if (n->trycatch.finallyblock) CompCheckBorrows(c, n->trycatch.finallyblock, root);
            break;
        }
        case NHANDLE:
            CompCheckBorrows(c, n->handlen.body, root);
            for (int i = 0; i < n->handlen.count; i++) {
                CompCheckBorrows(c, n->handlen.handlers[i], root);
            }
            break;
        case NPERFORM:
            for (int i = 0; i < n->performn.argcount; i++) {
                CompCheckBorrows(c, n->performn.args[i], root);
            }
            break;
        case NRESUME:
            CompCheckBorrows(c, n->resumen.expr, root);
            break;
        case NATOMIC:
            CompCheckBorrows(c, n->atomicn.body, root);
            break;
        case NDESTRUCTARR:
            CompCheckBorrows(c, n->destructarr.value, root);
            for (int i = 0; i < n->destructarr.count; i++) {
                if (n->destructarr.names && n->destructarr.names[i]) {
                    PushBorrowSymWithId(c, 0, n->destructarr.names[i], "", n->line);
                }
            }
            break;
        case NDESTRUCTOBJ:
            CompCheckBorrows(c, n->destructobj.value, root);
            for (int i = 0; i < n->destructobj.count; i++) {
                const char *bn = (n->destructobj.aliases && n->destructobj.aliases[i])
                                     ? n->destructobj.aliases[i]
                                     : (n->destructobj.keys ? n->destructobj.keys[i] : NULL);
                if (bn) PushBorrowSymWithId(c, 0, bn, "", n->line);
            }
            break;
        case NSTRUCTINIT:
            if (n->structinit.spread) CompCheckBorrows(c, n->structinit.spread, root);
            for (int i = 0; i < n->structinit.fc; i++) {
                CompCheckBorrows(c, n->structinit.fvals[i], root);
            }
            break;
        case NCAST:
            CompCheckBorrows(c, n->cast.expr, root);
            break;
        case NCOALESCE:
            CompCheckBorrows(c, n->coalesce.left, root);
            CompCheckBorrows(c, n->coalesce.right, root);
            break;
        case NOPTCHAIN:
            CompCheckBorrows(c, n->optchain.obj, root);
            if (n->optchain.idx) CompCheckBorrows(c, n->optchain.idx, root);
            break;
        case NRANGE:
            CompCheckBorrows(c, n->range.start, root);
            CompCheckBorrows(c, n->range.end, root);
            break;
        case NINC:
        case NDEC:
            CompCheckBorrows(c, n->incdec.expr, root);
            break;
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                CompCheckBorrows(c, n->chainedcmp.exprs[i], root);
            }
            break;
        default:
            break;
    }
}

void CompResetBorrowState(Compiler *c) {
    if (!c) return;
    c->ownership.borrow_count = 0;
    c->ownership.move_count = 0;
    c->ownership.sym_count = 0;
    c->ownership.scope_depth = 0;
    c->ownership.suppress_diagnostics = 0;
    c->ownership.binding_failed = 0;
}

void CompFreeOwnershipState(Compiler *c) {
    if (!c) return;
    free(c->ownership.borrows);
    free(c->ownership.moves);
    free(c->ownership.syms);
    memset(&c->ownership, 0, sizeof(c->ownership));
}
