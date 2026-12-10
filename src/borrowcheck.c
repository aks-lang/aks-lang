// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include <stdlib.h>
#include <string.h>

static int FindLastUse(Node *n, const char *varname, int startline) {
    if (!n || !varname) return 0;
    int maxline = 0;
    if (n->type == NIDENT && strcmp(n->sval, varname) == 0 && n->line >= startline) {
        maxline = n->line;
    }
    switch (n->type) {
        case NBINOP: {
            int l = FindLastUse(n->binop.left, varname, startline);
            int r = FindLastUse(n->binop.right, varname, startline);
            if (l > maxline) maxline = l;
            if (r > maxline) maxline = r;
            break;
        }
        case NUNOP: {
            int l = FindLastUse(n->unop.operand, varname, startline);
            if (l > maxline) maxline = l;
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            if (n->decl.init) {
                int l = FindLastUse(n->decl.init, varname, startline);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NFNDECL: {
            int l = FindLastUse(n->fn.body, varname, startline);
            if (l > maxline) maxline = l;
            break;
        }
        case NBLOCK:
        case NPROGRAM: {
            for (int i = 0; i < n->block.count; i++) {
                Node *st = n->block.stmts[i];
                if (st && (st->type == NVARDECL || st->type == NCONSTDECL) &&
                    st->decl.name && strcmp(st->decl.name, varname) == 0 &&
                    st->line > startline) {
                    int init_l = st->decl.init ? FindLastUse(st->decl.init, varname, startline) : 0;
                    if (init_l > maxline) maxline = init_l;
                    break; /* Inner declaration shadows varname for remainder of this block */
                }
                int l = FindLastUse(st, varname, startline);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NIF: {
            int c = FindLastUse(n->ifn.cond, varname, startline);
            int t = FindLastUse(n->ifn.then, varname, startline);
            int e = FindLastUse(n->ifn.els, varname, startline);
            if (c > maxline) maxline = c;
            if (t > maxline) maxline = t;
            if (e > maxline) maxline = e;
            break;
        }
        case NTERNARY: {
            int c = FindLastUse(n->ternary.cond, varname, startline);
            int t = FindLastUse(n->ternary.tval, varname, startline);
            int e = FindLastUse(n->ternary.fval, varname, startline);
            if (c > maxline) maxline = c;
            if (t > maxline) maxline = t;
            if (e > maxline) maxline = e;
            break;
        }
        case NWHILE: {
            int c = FindLastUse(n->whilen.cond, varname, startline);
            int b = FindLastUse(n->whilen.body, varname, startline);
            if (c > maxline) maxline = c;
            if (b > maxline) maxline = b;
            break;
        }
        case NFOR: {
            int i = FindLastUse(n->forn.init, varname, startline);
            int c = FindLastUse(n->forn.cond, varname, startline);
            int p = FindLastUse(n->forn.post, varname, startline);
            int b = FindLastUse(n->forn.body, varname, startline);
            if (i > maxline) maxline = i;
            if (c > maxline) maxline = c;
            if (p > maxline) maxline = p;
            if (b > maxline) maxline = b;
            break;
        }
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW: {
            if (n->single.expr) {
                int l = FindLastUse(n->single.expr, varname, startline);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NASSIGN: {
            int t = FindLastUse(n->assign.target, varname, startline);
            int v = FindLastUse(n->assign.value, varname, startline);
            if (t > maxline) maxline = t;
            if (v > maxline) maxline = v;
            break;
        }
        case NCALL: {
            int c = FindLastUse(n->call.callee, varname, startline);
            if (c > maxline) maxline = c;
            for (int i = 0; i < n->call.argc; i++) {
                int a = FindLastUse(n->call.args[i], varname, startline);
                if (a > maxline) maxline = a;
            }
            break;
        }
        case NINDEX: {
            int a = FindLastUse(n->index.arr, varname, startline);
            int idx = FindLastUse(n->index.idx, varname, startline);
            if (a > maxline) maxline = a;
            if (idx > maxline) maxline = idx;
            break;
        }
        case NMEMBER: {
            int o = FindLastUse(n->member.obj, varname, startline);
            if (o > maxline) maxline = o;
            break;
        }
        case NARRLIT: {
            for (int i = 0; i < n->arrlit.count; i++) {
                int e = FindLastUse(n->arrlit.elems[i], varname, startline);
                if (e > maxline) maxline = e;
            }
            break;
        }
        case NMAPLIT: {
            for (int i = 0; i < n->maplit.count; i++) {
                int v = FindLastUse(n->maplit.vals[i], varname, startline);
                if (v > maxline) maxline = v;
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

static int PushBorrowSym(Compiler *c, const char *name, const char *typename, int line) {
    if (!c || !name || !name[0]) return 0;
    if (!EnsureSymCapacity(c, c->ownership.sym_count + 1, line)) return 0;
    BorrowSym *sym = &c->ownership.syms[c->ownership.sym_count++];
    memset(sym, 0, sizeof(*sym));
    sym->sym_id = ++c->ownership.next_sym_id;
    sym->decl_line = line;
    sym->scope_depth = c->ownership.scope_depth;
    strncpy(sym->name, name, sizeof(sym->name) - 1);
    if (typename && typename[0]) {
        strncpy(sym->typename, typename, sizeof(sym->typename) - 1);
    }
    return sym->sym_id;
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

static void RemoveMoveSym(Compiler *c, int sym_id, const char *varname);

static void PopScopeSyms(Compiler *c, size_t saved_count) {
    if (!c) return;
    while (c->ownership.sym_count > saved_count) {
        BorrowSym *popped = &c->ownership.syms[c->ownership.sym_count - 1];
        RemoveMoveSym(c, popped->sym_id, popped->name);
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

int CanBorrowMutable(Compiler *c, int local_id, int depth) {
    (void)depth;
    if (!c || !c->current || local_id < 0 || local_id >= c->current->localcount) return 0;
    const char *varname = c->current->locals[local_id].name;
    for (size_t i = 0; i < c->ownership.borrow_count; i++) {
        if (strcmp(c->ownership.borrows[i].target, varname) == 0) {
            return 0;
        }
    }
    return 1;
}

int CanBorrowImmutable(Compiler *c, int local_id, int depth) {
    (void)depth;
    if (!c || !c->current || local_id < 0 || local_id >= c->current->localcount) return 0;
    const char *varname = c->current->locals[local_id].name;
    for (size_t i = 0; i < c->ownership.borrow_count; i++) {
        if (strcmp(c->ownership.borrows[i].target, varname) == 0 && c->ownership.borrows[i].is_mutable) {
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
    RecordBorrowSym(c, 0, 0, borrower, target, depth, is_mut, line);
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

static int GetDeclaredLine(Node *n, const char *varname) {
    if (!n || !varname) return 0;
    if ((n->type == NVARDECL || n->type == NCONSTDECL) && strcmp(n->decl.name, varname) == 0) {
        return n->line;
    }
    if (n->type == NFNDECL) {
        for (int i = 0; i < n->fn.pc; i++) {
            if (n->fn.pnames[i] && strcmp(n->fn.pnames[i], varname) == 0) {
                return n->line;
            }
        }
    }
    if (n->type == NBLOCK || n->type == NPROGRAM) {
        for (int i = 0; i < n->block.count; i++) {
            int line = GetDeclaredLine(n->block.stmts[i], varname);
            if (line > 0) return line;
        }
    }
    return 0;
}

static void CheckConflicts(Compiler *c, Node *n, const char *borrowedvar,
                           int startline, int endline, int ismutborrow, const char *borrowvar) {
    if (!n || !c || c->ownership.suppress_diagnostics) return;
    if (n->line >= startline && n->line <= endline) {
        if (n->type == NASSIGN) {
            Node *target = n->assign.target;
            while (target->type == NMEMBER) target = target->member.obj;
            while (target->type == NINDEX) target = target->index.arr;
            if (target->type == NIDENT && strcmp(target->sval, borrowedvar) == 0) {
                Diagnostic diag;
                char dmsg[256];
                snprintf(dmsg, sizeof(dmsg), "cannot mutate `%s` while it is immutably borrowed", borrowedvar);
                DiagnosticInit(&diag, DIAG_ERROR, "E0596", dmsg);
                const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
                if (startline > 0 && startline != n->line) {
                    DiagnosticAddSpan(&diag, srcfile, startline, 1, (int)strlen(borrowvar), "immutable borrow occurs here", 0);
                }
                DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(borrowedvar), "assignment to borrowed variable occurs here", 1);
                char dnote[256];
                snprintf(dnote, sizeof(dnote), "consider releasing borrow of `%s` before mutating it", borrowedvar);
                DiagnosticSetNote(&diag, dnote);
                DiagnosticEmit(&diag);

                char buf[512];
                snprintf(buf, sizeof(buf),
                    "error[E0596]: Cannot mutate `%s` while it is immutably borrowed\n"
                    "  --> line %d\n"
                    "   |\n"
                    " %d | let %s = &%s;\n"
                    "   | -- immutable borrow occurs here\n"
                    " %d | %s = ...;\n"
                    "   | ^^^^^^ assignment to borrowed variable occurs here\n"
                    "   |\n"
                    "note: Consider releasing borrow of `%s` before mutating it.",
                    borrowedvar, n->line, startline, borrowvar, borrowedvar, n->line, borrowedvar, borrowedvar);
                BorrowEmitError(c, n->line, buf);
            }
        }
        if (n->type == NVARDECL || n->type == NCONSTDECL) {
            Node *init = n->decl.init;
            if (init && (init->type == NREF || init->type == NMUTREF ||
                         (init->type == NUNOP && (!strcmp(init->unop.op, "&") || !strcmp(init->unop.op, "&mut"))))) {
                Node *operand = (init->type == NREF || init->type == NMUTREF) ? init->refnode.expr : init->unop.operand;
                while (operand && operand->type == NMEMBER) operand = operand->member.obj;
                while (operand && operand->type == NINDEX) operand = operand->index.arr;
                if (operand && operand->type == NIDENT && strcmp(operand->sval, borrowedvar) == 0) {
                    int otherismut = (init->type == NMUTREF) || (init->type == NUNOP && !strcmp(init->unop.op, "&mut"));
                    if ((ismutborrow || otherismut) && strcmp(n->decl.name, borrowvar) != 0) {
                        const char *code_code = otherismut ? "E0499" : "E0502";
                        Diagnostic diag;
                        char dmsg[256];
                        if (ismutborrow && otherismut) {
                            snprintf(dmsg, sizeof(dmsg), "cannot borrow `%s` as mutable more than once at a time", borrowedvar);
                        } else {
                            snprintf(dmsg, sizeof(dmsg), "cannot borrow `%s` mutably while it's immutably borrowed", borrowedvar);
                        }
                        DiagnosticInit(&diag, DIAG_ERROR, code_code, dmsg);
                        const char *srcfile = (c->currentfilepath[0]) ? c->currentfilepath : "";
                        if (startline > 0 && startline != n->line) {
                            char lbuf[128];
                            snprintf(lbuf, sizeof(lbuf), "%s borrow occurs here", ismutborrow ? "mutable" : "immutable");
                            DiagnosticAddSpan(&diag, srcfile, startline, 1, (int)strlen(borrowvar), lbuf, 0);
                        }
                        char lbuf2[128];
                        snprintf(lbuf2, sizeof(lbuf2), "%s borrow occurs here", otherismut ? "mutable" : "immutable");
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->decl.name), lbuf2, 1);
                        DiagnosticSetHelp(&diag, "restructure code to use borrows in separate scopes");
                        DiagnosticEmit(&diag);

                        char buf[1024];
                        snprintf(buf, sizeof(buf),
                            "error[%s]: %s\n"
                            "  --> line %d\n"
                            "   |\n"
                            " %d | let %s = %s%s;\n"
                            "   | -- %s borrow occurs here\n"
                            " %d | let %s = %s%s;\n"
                            "   | ^^^^^^ %s borrow occurs here\n"
                            "   |\n"
                            "note: Consider one of these solutions:\n"
                            " 1. Stop using %s before line %d: %s goes out of scope\n"
                            " 2. Change to immutable borrow: &%s instead of &mut %s\n"
                            " 3. Restructure code to use borrows in separate scopes\n"
                            "suggestion: Move the print statement inside a scope block",
                            code_code, dmsg, n->line,
                            startline, borrowvar, ismutborrow ? "&mut " : "&", borrowedvar,
                            ismutborrow ? "mutable" : "immutable",
                            n->line, n->decl.name, otherismut ? "&mut " : "&", borrowedvar,
                            otherismut ? "mutable" : "immutable",
                            borrowvar, n->line, borrowvar,
                            borrowedvar, borrowedvar);
                        BorrowEmitError(c, n->line, buf);
                    }
                }
            }
        }
    }
    switch (n->type) {
        case NBINOP:
            CheckConflicts(c, n->binop.left, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->binop.right, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NUNOP:
            CheckConflicts(c, n->unop.operand, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) CheckConflicts(c, n->decl.init, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NFNDECL:
            CheckConflicts(c, n->fn.body, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NBLOCK:
        case NPROGRAM: {
            for (int i = 0; i < n->block.count; i++) {
                Node *st = n->block.stmts[i];
                if (st && (st->type == NVARDECL || st->type == NCONSTDECL) &&
                    st->decl.name && strcmp(st->decl.name, borrowedvar) == 0 &&
                    st->line > startline) {
                    if (st->decl.init) {
                        CheckConflicts(c, st->decl.init, borrowedvar, startline, endline, ismutborrow, borrowvar);
                    }
                    break; /* Inner declaration shadows borrowedvar for remainder of this block */
                }
                CheckConflicts(c, st, borrowedvar, startline, endline, ismutborrow, borrowvar);
            }
            break;
        }
        case NIF:
            CheckConflicts(c, n->ifn.cond, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->ifn.then, borrowedvar, startline, endline, ismutborrow, borrowvar);
            if (n->ifn.els) CheckConflicts(c, n->ifn.els, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NTERNARY:
            CheckConflicts(c, n->ternary.cond, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->ternary.tval, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->ternary.fval, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NWHILE:
            CheckConflicts(c, n->whilen.cond, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->whilen.body, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NFOR:
            if (n->forn.init) CheckConflicts(c, n->forn.init, borrowedvar, startline, endline, ismutborrow, borrowvar);
            if (n->forn.cond) CheckConflicts(c, n->forn.cond, borrowedvar, startline, endline, ismutborrow, borrowvar);
            if (n->forn.post) CheckConflicts(c, n->forn.post, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->forn.body, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
            if (n->single.expr) CheckConflicts(c, n->single.expr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NASSIGN:
            CheckConflicts(c, n->assign.target, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->assign.value, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NCALL:
            CheckConflicts(c, n->call.callee, borrowedvar, startline, endline, ismutborrow, borrowvar);
            for (int i = 0; i < n->call.argc; i++) {
                CheckConflicts(c, n->call.args[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
            }
            break;
        case NINDEX:
            CheckConflicts(c, n->index.arr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            CheckConflicts(c, n->index.idx, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NMEMBER:
            CheckConflicts(c, n->member.obj, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NARRLIT:
            for (int i = 0; i < n->arrlit.count; i++) {
                CheckConflicts(c, n->arrlit.elems[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
            }
            break;
        case NMAPLIT:
            for (int i = 0; i < n->maplit.count; i++) {
                CheckConflicts(c, n->maplit.vals[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
            }
            break;
        case NMATCH:
            CheckConflicts(c, n->match.expr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            for (int i = 0; i < n->match.count; i++) {
                CheckConflicts(c, n->match.patterns[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
                CheckConflicts(c, n->match.bodies[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
                if (n->match.guards && n->match.guards[i]) {
                    CheckConflicts(c, n->match.guards[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
                }
            }
            break;
        case NAWAIT:
            CheckConflicts(c, n->awaitn.expr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NSPAWN:
            CheckConflicts(c, n->spawnn.expr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NYIELD:
            CheckConflicts(c, n->yieldstmt.expr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NTRYPROPAGATE:
            CheckConflicts(c, n->single.expr, borrowedvar, startline, endline, ismutborrow, borrowvar);
            break;
        case NTUPLE:
            for (int i = 0; i < n->tuple.count; i++) {
                CheckConflicts(c, n->tuple.elems[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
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
        BorrowSym *sym = ResolveBorrowSym(c, expr->sval);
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

static const char *GetDeclaredType(Compiler *c, Node *n, const char *varname) {
    BorrowSym *sym = ResolveBorrowSym(c, varname);
    if (sym && sym->typename[0]) return sym->typename;
    if (!n) return NULL;
    if ((n->type == NVARDECL || n->type == NCONSTDECL) && strcmp(n->decl.name, varname) == 0) {
        if (n->decl.tname && strlen(n->decl.tname) > 0) return n->decl.tname;
        return InferExprTypeName(c, n->decl.init, n);
    }
    if (n->type == NBLOCK || n->type == NPROGRAM) {
        for (int i = n->block.count - 1; i >= 0; i--) {
            const char *res = GetDeclaredType(c, n->block.stmts[i], varname);
            if (res) return res;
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

static int IsDeclaredLocal(Node *n, const char *varname) {
    if (!n) return 0;
    if (n->type == NVARDECL || n->type == NCONSTDECL) {
        if (n->decl.name && strcmp(n->decl.name, varname) == 0) return 1;
    }
    if (n->type == NBLOCK || n->type == NPROGRAM) {
        for (int i = 0; i < n->block.count; i++) {
            if (IsDeclaredLocal(n->block.stmts[i], varname)) return 1;
        }
    }
    return 0;
}

static int IsMovableTypeName(Compiler *c, const char *srctype) {
    if (!srctype || !srctype[0]) return 0;
    if (CompIsCopyTypeName(srctype)) return 0;
    return IsStructType(c, srctype) || IsPinNedType(c, srctype) || strcmp(srctype, "string") == 0;
}

static void RecordMoveSym(Compiler *c, int sym_id, const char *varname, int line, const char *target) {
    if (!c || !varname) return;
    for (size_t i = 0; i < c->ownership.move_count; i++) {
        if (sym_id > 0) {
            if (c->ownership.moves[i].sym_id == sym_id) return;
        } else {
            if (c->ownership.moves[i].sym_id == 0 && !strcmp(c->ownership.moves[i].name, varname)) return;
        }
    }
    if (!EnsureMoveCapacity(c, c->ownership.move_count + 1, line)) return;
    MovedVarEntry *mv = &c->ownership.moves[c->ownership.move_count++];
    mv->sym_id = sym_id;
    strncpy(mv->name, varname, 127);
    mv->name[127] = '\0';
    mv->move_line = line;
    strncpy(mv->target, target ? target : "", 127);
    mv->target[127] = '\0';
}

static MovedVarEntry *GetMovedEntrySym(Compiler *c, int sym_id, const char *varname) {
    if (!c || !varname) return NULL;
    for (size_t i = 0; i < c->ownership.move_count; i++) {
        if (sym_id > 0) {
            if (c->ownership.moves[i].sym_id == sym_id) return &c->ownership.moves[i];
        } else {
            if (c->ownership.moves[i].sym_id == 0 && !strcmp(c->ownership.moves[i].name, varname)) return &c->ownership.moves[i];
        }
    }
    return NULL;
}

static void RemoveMoveSym(Compiler *c, int sym_id, const char *varname) {
    if (!c || !varname) return;
    size_t write_idx = 0;
    for (size_t i = 0; i < c->ownership.move_count; i++) {
        int match = (sym_id > 0)
            ? (c->ownership.moves[i].sym_id == sym_id)
            : (c->ownership.moves[i].sym_id == 0 && strcmp(c->ownership.moves[i].name, varname) == 0);
        if (!match) {
            if (write_idx != i) c->ownership.moves[write_idx] = c->ownership.moves[i];
            write_idx++;
        }
    }
    c->ownership.move_count = write_idx;
}

static int IsMovedSym(Compiler *c, int sym_id, const char *varname) {
    return GetMovedEntrySym(c, sym_id, varname) != NULL;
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
        if (!IsMovedSym(c, extra[i].sym_id, extra[i].name)) {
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
    if (!n || !c) return;
    if (n->type == NIDENT && n->sval) {
        BorrowSym *sym = ResolveBorrowSym(c, n->sval);
        int sym_id = sym ? sym->sym_id : 0;
        if (IsMovedSym(c, sym_id, n->sval) && !c->ownership.suppress_diagnostics) {
            MovedVarEntry *entry = GetMovedEntrySym(c, sym_id, n->sval);
            int decl_line = sym ? sym->decl_line : GetDeclaredLine(root, n->sval);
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
            const char *srcname = GetDeclaredType(c, root, val->sval);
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
                const char *srcname = GetDeclaredType(c, root, arg->sval);
                if (srcname && IsPinNedType(c, srcname)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", arg->sval);
                    BorrowEmitError(c, n->line, buf);
                }
            }
        }
    }
    if (n->type == NRETURN && !c->ownership.suppress_diagnostics) {
        Node *expr = n->single.expr;
        if (expr) {
            if (expr->type == NIDENT) {
                BorrowSym *sym = ResolveBorrowSym(c, expr->sval);
                const char *typename = sym && sym->typename[0] ? sym->typename : NULL;
                int decl_line = sym ? sym->decl_line : GetDeclaredLine(root, expr->sval);
                if (!typename && c->current) {
                    int slot = CompResolveLocal(c, expr->sval);
                    if (slot >= 0) typename = c->current->locals[slot].typename;
                }
                if (typename && strchr(typename, '&') != NULL) {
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
                if (operand && operand->type == NIDENT) {
                    BorrowSym *sym = ResolveBorrowSym(c, operand->sval);
                    if (sym || IsDeclaredLocal(root, operand->sval) || CompResolveLocal(c, operand->sval) >= 0) {
                        int decl_line = sym ? sym->decl_line : GetDeclaredLine(root, operand->sval);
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
            }
        }
    }
    if (n->type == NRETURN) {
        Node *expr = n->single.expr;
        if (expr && expr->type == NIDENT) {
            const char *srcname = GetDeclaredType(c, root, expr->sval);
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
        case NVARDECL:
        case NCONSTDECL: {
            const char *decl_tname = (n->decl.tname && n->decl.tname[0])
                                         ? n->decl.tname
                                         : InferExprTypeName(c, n->decl.init, root);
            Node *init = n->decl.init;
            if (init) {
                CompCheckBorrows(c, init, root);
                if (init->type == NIDENT && init->sval) {
                    BorrowSym *src_sym = ResolveBorrowSym(c, init->sval);
                    const char *srctype = (src_sym && src_sym->typename[0])
                                              ? src_sym->typename
                                              : GetDeclaredType(c, root, init->sval);
                    if (srctype && IsPinNedType(c, srctype)) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", init->sval);
                        BorrowEmitError(c, n->line, buf);
                    }
                    int is_fn = !src_sym && (CompResolveGlobal(c, init->sval, 0) >= 0);
                    if (!is_fn && IsMovableTypeName(c, srctype)) {
                        RecordMoveSym(c, src_sym ? src_sym->sym_id : 0, init->sval, n->line, n->decl.name);
                    }
                }
            }
            int borrower_sym_id = PushBorrowSym(c, n->decl.name, decl_tname, n->line);
            if (init && (init->type == NREF || init->type == NMUTREF ||
                         (init->type == NUNOP && (!strcmp(init->unop.op, "&") || !strcmp(init->unop.op, "&mut"))))) {
                Node *operand = (init->type == NREF || init->type == NMUTREF) ? init->refnode.expr : init->unop.operand;
                while (operand && operand->type == NMEMBER) operand = operand->member.obj;
                while (operand && operand->type == NINDEX) operand = operand->index.arr;
                if (operand && operand->type == NIDENT && operand->sval) {
                    const char *borrowedvar = operand->sval;
                    const char *borrowvar = n->decl.name;
                    BorrowSym *target_sym = ResolveBorrowSym(c, borrowedvar);
                    int ismutborrow = (init->type == NMUTREF) || (init->type == NUNOP && !strcmp(init->unop.op, "&mut"));
                    RecordBorrowSym(c, borrower_sym_id, target_sym ? target_sym->sym_id : 0,
                                    borrowvar, borrowedvar, c->ownership.scope_depth, ismutborrow, n->line);
                    if (!c->ownership.suppress_diagnostics) {
                        int lastuse = FindLastUse(root, borrowvar, n->line);
                        if (lastuse < n->line) lastuse = n->line;
                        CheckConflicts(c, root, borrowedvar, n->line, lastuse, ismutborrow, borrowvar);
                    }
                }
            }
            break;
        }
        case NFNDECL: {
            FnProto *savedcurrent = c->current;
            for (int i = 0; i < c->fncount; i++) {
                if (strcmp(c->fns[i]->name, n->fn.name) == 0) {
                    c->current = c->fns[i];
                    break;
                }
            }
            size_t saved_cnt = 0;
            MovedVarEntry *saved_moves = SnapshotMoves(c, 0, &saved_cnt, n->line);
            size_t saved_syms = c->ownership.sym_count;
            size_t saved_borrows = c->ownership.borrow_count;
            int saved_depth = c->ownership.scope_depth;
            c->ownership.move_count = 0;
            c->ownership.scope_depth++;
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.pnames && n->fn.pnames[i]) {
                    const char *pt = (n->fn.ptypes && n->fn.ptypes[i]) ? n->fn.ptypes[i] : "";
                    PushBorrowSym(c, n->fn.pnames[i], pt, n->line);
                }
            }
            CompCheckBorrows(c, n->fn.body, n->fn.body);
            PopScopeSyms(c, saved_syms);
            c->ownership.borrow_count = saved_borrows;
            c->ownership.scope_depth = saved_depth;
            (void)RestoreMoves(c, saved_moves, saved_cnt, n->line);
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
            size_t then_added = 0;
            MovedVarEntry *moved_then = SnapshotMoves(c, before_cnt, &then_added, n->line);

            if (n->ifn.els) {
                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                CompCheckBorrows(c, n->ifn.els, root);
                PopScopeSyms(c, saved_syms);
                size_t els_added = 0;
                MovedVarEntry *moved_els = SnapshotMoves(c, before_cnt, &els_added, n->line);

                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                MergeUniqueMoves(c, moved_then, then_added);
                MergeUniqueMoves(c, moved_els, els_added);
                free(moved_els);
            } else {
                (void)RestoreMoves(c, before_moves, before_cnt, n->line);
                MergeUniqueMoves(c, moved_then, then_added);
            }
            free(moved_then);
            free(before_moves);
            break;
        }
        case NTERNARY:
            CompCheckBorrows(c, n->ternary.cond, root);
            CompCheckBorrows(c, n->ternary.tval, root);
            CompCheckBorrows(c, n->ternary.fval, root);
            break;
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
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
            if (n->single.expr) CompCheckBorrows(c, n->single.expr, root);
            break;
        case NASSIGN:
            CompCheckBorrows(c, n->assign.value, root);
            if (n->assign.target && n->assign.target->type == NIDENT) {
                BorrowSym *tsym = ResolveBorrowSym(c, n->assign.target->sval);
                RemoveMoveSym(c, tsym ? tsym->sym_id : 0, n->assign.target->sval);
            } else {
                CompCheckBorrows(c, n->assign.target, root);
            }
            if (n->assign.value && n->assign.value->type == NIDENT &&
                !(n->assign.target && n->assign.target->type == NIDENT &&
                  strcmp(n->assign.target->sval, n->assign.value->sval) == 0)) {
                BorrowSym *vsym = ResolveBorrowSym(c, n->assign.value->sval);
                const char *srctype = (vsym && vsym->typename[0])
                                          ? vsym->typename
                                          : GetDeclaredType(c, root, n->assign.value->sval);
                int is_fn = !vsym && (CompResolveGlobal(c, n->assign.value->sval, 0) >= 0);
                if (!is_fn && IsMovableTypeName(c, srctype)) {
                    const char *tname = (n->assign.target && n->assign.target->type == NIDENT)
                                        ? n->assign.target->sval : "target";
                    RecordMoveSym(c, vsym ? vsym->sym_id : 0, n->assign.value->sval, n->line, tname);
                }
            }
            break;
        case NCALL: {
            CompCheckBorrows(c, n->call.callee, root);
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
                        BorrowSym *asym = ResolveBorrowSym(c, arg->sval);
                        const char *srctype = (asym && asym->typename[0])
                                                  ? asym->typename
                                                  : GetDeclaredType(c, root, arg->sval);
                        int is_fn = !asym && (CompResolveGlobal(c, arg->sval, 0) >= 0);
                        if (!is_fn && IsMovableTypeName(c, srctype)) {
                            RecordMoveSym(c, asym ? asym->sym_id : 0, arg->sval, n->line, callee_fp->name);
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
        case NMATCH:
            CompCheckBorrows(c, n->match.expr, root);
            for (int i = 0; i < n->match.count; i++) {
                CompCheckBorrows(c, n->match.patterns[i], root);
                CompCheckBorrows(c, n->match.bodies[i], root);
                if (n->match.guards && n->match.guards[i]) CompCheckBorrows(c, n->match.guards[i], root);
            }
            break;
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
    c->ownership.next_sym_id = 0;
    c->ownership.suppress_diagnostics = 0;
}

void CompFreeOwnershipState(Compiler *c) {
    if (!c) return;
    free(c->ownership.borrows);
    free(c->ownership.moves);
    free(c->ownership.syms);
    memset(&c->ownership, 0, sizeof(c->ownership));
}
