// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"

static int FindLastUse(Node *n, const char *varname) {
    if (!n) return 0;
    int maxline = 0;
    if (n->type == NIDENT && strcmp(n->sval, varname) == 0) {
        maxline = n->line;
    }
    switch (n->type) {
        case NBINOP: {
            int l = FindLastUse(n->unop.operand, varname);
            int r = FindLastUse(n->binop.right, varname);
            if (l > maxline) maxline = l;
            if (r > maxline) maxline = r;
            break;
        }
        case NUNOP: {
            int l = FindLastUse(n->unop.operand, varname);
            if (l > maxline) maxline = l;
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            if (n->decl.init) {
                int l = FindLastUse(n->decl.init, varname);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NFNDECL: {
            int l = FindLastUse(n->fn.body, varname);
            if (l > maxline) maxline = l;
            break;
        }
        case NBLOCK:
        case NPROGRAM: {
            for (int i = 0; i < n->block.count; i++) {
                int l = FindLastUse(n->block.stmts[i], varname);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NIF: {
            int c = FindLastUse(n->ifn.cond, varname);
            int t = FindLastUse(n->ifn.then, varname);
            int e = FindLastUse(n->ifn.els, varname);
            if (c > maxline) maxline = c;
            if (t > maxline) maxline = t;
            if (e > maxline) maxline = e;
            break;
        }
        case NTERNARY: {
            int c = FindLastUse(n->ternary.cond, varname);
            int t = FindLastUse(n->ternary.tval, varname);
            int e = FindLastUse(n->ternary.fval, varname);
            if (c > maxline) maxline = c;
            if (t > maxline) maxline = t;
            if (e > maxline) maxline = e;
            break;
        }
        case NWHILE: {
            int c = FindLastUse(n->whilen.cond, varname);
            int b = FindLastUse(n->whilen.body, varname);
            if (c > maxline) maxline = c;
            if (b > maxline) maxline = b;
            break;
        }
        case NFOR: {
            int i = FindLastUse(n->forn.init, varname);
            int c = FindLastUse(n->forn.cond, varname);
            int p = FindLastUse(n->forn.post, varname);
            int b = FindLastUse(n->forn.body, varname);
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
                int l = FindLastUse(n->single.expr, varname);
                if (l > maxline) maxline = l;
            }
            break;
        }
        case NASSIGN: {
            int t = FindLastUse(n->assign.target, varname);
            int v = FindLastUse(n->assign.value, varname);
            if (t > maxline) maxline = t;
            if (v > maxline) maxline = v;
            break;
        }
        case NCALL: {
            int c = FindLastUse(n->call.callee, varname);
            if (c > maxline) maxline = c;
            for (int i = 0; i < n->call.argc; i++) {
                int a = FindLastUse(n->call.args[i], varname);
                if (a > maxline) maxline = a;
            }
            break;
        }
        case NINDEX: {
            int a = FindLastUse(n->index.arr, varname);
            int idx = FindLastUse(n->index.idx, varname);
            if (a > maxline) maxline = a;
            if (idx > maxline) maxline = idx;
            break;
        }
        case NMEMBER: {
            int o = FindLastUse(n->member.obj, varname);
            if (o > maxline) maxline = o;
            break;
        }
        case NARRLIT: {
            for (int i = 0; i < n->arrlit.count; i++) {
                int e = FindLastUse(n->arrlit.elems[i], varname);
                if (e > maxline) maxline = e;
            }
            break;
        }
        case NMAPLIT: {
            for (int i = 0; i < n->maplit.count; i++) {
                int v = FindLastUse(n->maplit.vals[i], varname);
                if (v > maxline) maxline = v;
            }
            break;
        }
        default: break;
    }
    return maxline;
}

static BorrowTracker g_borrows[256];
static int g_borrow_count = 0;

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
    if (local_id < 0 || local_id >= c->current->localcount) return 0;
    const char *varname = c->current->locals[local_id].name;
    for (int i = 0; i < g_borrow_count; i++) {
        if (strcmp(g_borrows[i].target, varname) == 0) {
            return 0;
        }
    }
    return 1;
}

int CanBorrowImmutable(Compiler *c, int local_id, int depth) {
    if (local_id < 0 || local_id >= c->current->localcount) return 0;
    const char *varname = c->current->locals[local_id].name;
    for (int i = 0; i < g_borrow_count; i++) {
        if (strcmp(g_borrows[i].target, varname) == 0 && g_borrows[i].is_mutable) {
            return 0;
        }
    }
    return 1;
}

void RecordBorrow(Compiler *c, const char *borrower, const char *target, int depth, int is_mut, int line) {
    if (g_borrow_count >= 256) return;
    strncpy(g_borrows[g_borrow_count].borrower, borrower ? borrower : "", 127);
    strncpy(g_borrows[g_borrow_count].target, target ? target : "", 127);
    g_borrows[g_borrow_count].scope_depth = depth;
    g_borrows[g_borrow_count].is_mutable = is_mut;
    g_borrows[g_borrow_count].line = line;
    g_borrow_count++;
}

void ExitScopeBorrows(Compiler *c, int depth) {
    int write = 0;
    for (int read = 0; read < g_borrow_count; read++) {
        if (g_borrows[read].scope_depth < depth) {
            g_borrows[write++] = g_borrows[read];
        }
    }
    g_borrow_count = write;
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

static void CheckConflicts(Compiler *c, Node *n, const char *borrowedvar, int startline, int endline, int ismutborrow, const char *borrowvar) {
    if (!n) return;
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
                const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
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
                CompError(c, n->line, buf);
            }
        }
        if (n->type == NVARDECL || n->type == NCONSTDECL) {
            Node *init = n->decl.init;
            if (init && (init->type == NREF || init->type == NMUTREF || (init->type == NUNOP && (!strcmp(init->unop.op, "&") || !strcmp(init->unop.op, "&mut"))))) {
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
                        const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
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
                            "error[%s]: Cannot borrow `%s` mutably while it's immutably borrowed\n"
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
                            code_code, borrowedvar, n->line,
                            startline, borrowvar, ismutborrow ? "&mut " : "&", borrowedvar,
                            ismutborrow ? "mutable" : "immutable",
                            n->line, n->decl.name, otherismut ? "&mut " : "&", borrowedvar,
                            otherismut ? "mutable" : "immutable",
                            borrowvar, n->line, borrowvar,
                            borrowedvar, borrowedvar);
                        CompError(c, n->line, buf);
                    }
                }
            }
        }
    }
    switch (n->type) {
        case NBINOP:
            CheckConflicts(c, n->unop.operand, borrowedvar, startline, endline, ismutborrow, borrowvar);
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
        case NPROGRAM:
            for (int i = 0; i < n->block.count; i++) {
                CheckConflicts(c, n->block.stmts[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
            }
            break;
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
                if (n->match.guards && n->match.guards[i]) CheckConflicts(c, n->match.guards[i], borrowedvar, startline, endline, ismutborrow, borrowvar);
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

        default: break;
    }
}

static const char *GetDeclaredType(Node *n, const char *varname) {
    if (!n) return NULL;
    if ((n->type == NVARDECL || n->type == NCONSTDECL) && strcmp(n->decl.name, varname) == 0) {
        if (n->decl.tname && strlen(n->decl.tname) > 0) return n->decl.tname;
        if (n->decl.init) {
            if (n->decl.init->type == NINT) return "int";
            if (n->decl.init->type == NFLOAT) return "float";
            if (n->decl.init->type == NBOOL) return "bool";
            if (n->decl.init->type == NSTR) return "string";
            if (n->decl.init->type == NNEW && n->decl.init->newobj.name) return n->decl.init->newobj.name;
            if (n->decl.init->type == NSTRUCTINIT && n->decl.init->structinit.typename) return n->decl.init->structinit.typename;
        }
    }
    if (n->type == NBLOCK || n->type == NPROGRAM) {
        for (int i = 0; i < n->block.count; i++) {
            const char *res = GetDeclaredType(n->block.stmts[i], varname);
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
    if (!typename) return 0;
    for (int i = 0; i < c->structcount; i++) {
        if (strcmp(c->structs[i].name, typename) == 0) return 1;
    }
    return 0;
}

static int IsPinNedType(Compiler *c, const char *typename) {
    if (!typename) return 0;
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

typedef struct {
    char name[128];
    int move_line;
    char target[128];
} MovedVarEntry;

static MovedVarEntry g_moved_vars[128];
static int g_moved_count = 0;

static void RecordMove(const char *varname, int line, const char *target) {
    if (!varname) return;
    for (int i = 0; i < g_moved_count; i++) {
        if (!strcmp(g_moved_vars[i].name, varname)) return;
    }
    if (g_moved_count < 128) {
        strncpy(g_moved_vars[g_moved_count].name, varname, 127);
        g_moved_vars[g_moved_count].name[127] = '\0';
        g_moved_vars[g_moved_count].move_line = line;
        strncpy(g_moved_vars[g_moved_count].target, target ? target : "", 127);
        g_moved_vars[g_moved_count].target[127] = '\0';
        g_moved_count++;
    }
}

static MovedVarEntry *GetMovedEntry(const char *varname) {
    if (!varname) return NULL;
    for (int i = 0; i < g_moved_count; i++) {
        if (!strcmp(g_moved_vars[i].name, varname)) return &g_moved_vars[i];
    }
    return NULL;
}

static void RemoveMove(const char *varname) {
    if (!varname) return;
    int write_idx = 0;
    for (int i = 0; i < g_moved_count; i++) {
        if (strcmp(g_moved_vars[i].name, varname) != 0) {
            if (write_idx != i) {
                g_moved_vars[write_idx] = g_moved_vars[i];
            }
            write_idx++;
        }
    }
    g_moved_count = write_idx;
}

static int IsMoved(const char *varname) {
    return GetMovedEntry(varname) != NULL;
}

void CompCheckBorrows(Compiler *c, Node *n, Node *root) {
    if (!n) return;
    if (n->type == NIDENT) {
        if (IsMoved(n->sval)) {
            MovedVarEntry *entry = GetMovedEntry(n->sval);
            int decl_line = GetDeclaredLine(root, n->sval);
            int move_line = (entry && entry->move_line > 0) ? entry->move_line : (n->line > 1 ? n->line - 1 : 1);
            const char *target = (entry && entry->target[0]) ? entry->target : "y";

            Diagnostic diag;
            char dmsg[256];
            snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->sval);
            DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);

            const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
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
            CompError(c, n->line, buf);
        }
    }
    if (n->type == NVARDECL || n->type == NCONSTDECL) {
        Node *init = n->decl.init;
        if (init && (init->type == NREF || init->type == NMUTREF || (init->type == NUNOP && (!strcmp(init->unop.op, "&") || !strcmp(init->unop.op, "&mut"))))) {
            Node *operand = (init->type == NREF || init->type == NMUTREF) ? init->refnode.expr : init->unop.operand;
            while (operand && operand->type == NMEMBER) operand = operand->member.obj;
            while (operand && operand->type == NINDEX) operand = operand->index.arr;
            if (operand && operand->type == NIDENT) {
                const char *borrowedvar = operand->sval;
                const char *borrowvar = n->decl.name;
                int ismutborrow = (init->type == NMUTREF) || (init->type == NUNOP && !strcmp(init->unop.op, "&mut"));
                RecordBorrow(c, borrowvar, borrowedvar, c->current ? c->current->scopedepth : 0, ismutborrow, n->line);
                int lastuse = FindLastUse(root, borrowvar);
                if (lastuse < n->line) lastuse = n->line;
                CheckConflicts(c, root, borrowedvar, n->line, lastuse, ismutborrow, borrowvar);
            }
        }
    }
    if (n->type == NVARDECL || n->type == NCONSTDECL) {
        Node *init = n->decl.init;
        if (init && init->type == NIDENT) {
            const char *srcname = GetDeclaredType(root, init->sval);
            if (!srcname && c->current) {
                int slot = CompResolveLocal(c, init->sval);
                if (slot >= 0) srcname = c->current->locals[slot].typename;
            }
            if (srcname && IsPinNedType(c, srcname)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", init->sval);
                CompError(c, n->line, buf);
            }
        }
    }
    if (n->type == NASSIGN) {
        Node *val = n->assign.value;
        if (val && val->type == NIDENT) {
            const char *srcname = GetDeclaredType(root, val->sval);
            if (!srcname && c->current) {
                int slot = CompResolveLocal(c, val->sval);
                if (slot >= 0) srcname = c->current->locals[slot].typename;
            }
            if (srcname && IsPinNedType(c, srcname)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", val->sval);
                CompError(c, n->line, buf);
            }
            /* AKS assignment is copy semantics - do NOT record as moved */
        }
    }
    if (n->type == NCALL) {
        for (int i = 0; i < n->call.argc; i++) {
            Node *arg = n->call.args[i];
            if (arg->type == NIDENT) {
                const char *srcname = GetDeclaredType(root, arg->sval);
                if (!srcname && c->current) {
                    int slot = CompResolveLocal(c, arg->sval);
                    if (slot >= 0) srcname = c->current->locals[slot].typename;
                }
                if (srcname && IsPinNedType(c, srcname)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", arg->sval);
                    CompError(c, n->line, buf);
                }
            }
        }
    }

    if (n->type == NRETURN) {
        Node *expr = n->single.expr;
        if (expr) {
            if (expr->type == NIDENT) {
                int slot = CompResolveLocal(c, expr->sval);
                if (slot >= 0) {
                    const char *typename = c->current->locals[slot].typename;
                    if (strchr(typename, '&') != NULL) {
                        int decl_line = GetDeclaredLine(root, expr->sval);
                        Diagnostic diag;
                        char dmsg[256];
                        snprintf(dmsg, sizeof(dmsg), "cannot return reference to local variable `%s`", expr->sval);
                        DiagnosticInit(&diag, DIAG_ERROR, "E0515", dmsg);
                        const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                        if (decl_line > 0 && decl_line != n->line) {
                            DiagnosticAddSpan(&diag, srcfile, decl_line, 1, (int)strlen(expr->sval), "local variable declared here", 0);
                        }
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, 6, "returns a reference to data owned by the current function", 1);
                        DiagnosticSetHelp(&diag, "functions cannot return references to data created within them; return an owned value instead");
                        DiagnosticEmit(&diag);

                        char buf[256];
                        snprintf(buf, sizeof(buf), "LifetimeError: cannot return reference to local variable '%s'", expr->sval);
                        CompError(c, n->line, buf);
                    }
                }
            } else if (expr->type == NREF || expr->type == NMUTREF || (expr->type == NUNOP && (!strcmp(expr->unop.op, "&") || !strcmp(expr->unop.op, "&mut")))) {
                Node *operand = (expr->type == NREF || expr->type == NMUTREF) ? expr->refnode.expr : expr->unop.operand;
                if (operand && operand->type == NIDENT) {
                    if (IsDeclaredLocal(root, operand->sval) || CompResolveLocal(c, operand->sval) >= 0) {
                        int decl_line = GetDeclaredLine(root, operand->sval);
                        Diagnostic diag;
                        char dmsg[256];
                        snprintf(dmsg, sizeof(dmsg), "cannot return reference to local variable `%s`", operand->sval);
                        DiagnosticInit(&diag, DIAG_ERROR, "E0515", dmsg);
                        const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                        if (decl_line > 0 && decl_line != n->line) {
                            DiagnosticAddSpan(&diag, srcfile, decl_line, 1, (int)strlen(operand->sval), "local variable declared here", 0);
                        }
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, 6, "returns a reference to data owned by the current function", 1);
                        DiagnosticSetHelp(&diag, "functions cannot return references to data created within them; return an owned value instead");
                        DiagnosticEmit(&diag);

                        char buf[256];
                        snprintf(buf, sizeof(buf), "LifetimeError: cannot return reference to local variable '%s'", operand->sval);
                        CompError(c, n->line, buf);
                    }
                }
            }
        }
    }
    if (n->type == NRETURN) {
        Node *expr = n->single.expr;
        if (expr && expr->type == NIDENT) {
            int slot = CompResolveLocal(c, expr->sval);
            if (slot >= 0) {
                const char *srcname = c->current->locals[slot].typename;
                if (IsPinNedType(c, srcname)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "PinError: cannot move pinned value or self-referential structure '%s'", expr->sval);
                    CompError(c, n->line, buf);
                }
            }
        }
    }
    switch (n->type) {
        case NBINOP:
            CompCheckBorrows(c, n->unop.operand, root);
            CompCheckBorrows(c, n->binop.right, root);
            break;
        case NUNOP:
            CompCheckBorrows(c, n->unop.operand, root);
            break;

        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) {
                CompCheckBorrows(c, n->decl.init, root);
                if (n->decl.init->type == NIDENT) {
                    const char *srctype = GetDeclaredType(root, n->decl.init->sval);
                    int is_fn = CompResolveGlobal(c, n->decl.init->sval, 0) >= 0;
                    int is_movable = !is_fn && srctype && (
                        IsStructType(c, srctype) ||
                        IsPinNedType(c, srctype) ||
                        !strcmp(srctype, "string")
                    );
                    if (is_movable) {
                        RecordMove(n->decl.init->sval, n->line, n->decl.name);
                    }
                }
            }
            break;
        case NFNDECL:
            {
                FnProto *savedcurrent = c->current;
                for (int i = 0; i < c->fncount; i++) {
                    if (strcmp(c->fns[i]->name, n->fn.name) == 0) {
                        c->current = c->fns[i];
                        break;
                    }
                }
                int saved_moved = g_moved_count;
                g_moved_count = 0;
                CompCheckBorrows(c, n->fn.body, n->fn.body);
                g_moved_count = saved_moved;
                c->current = savedcurrent;
            }
            break;
        case NBLOCK:
        case NPROGRAM:
            {
                int curdepth = c->current ? c->current->scopedepth : 0;
                if (c->current) c->current->scopedepth++;
                for (int i = 0; i < n->block.count; i++) {
                    CompCheckBorrows(c, n->block.stmts[i], root);
                }
                if (c->current) {
                    ExitScopeBorrows(c, c->current->scopedepth);
                    c->current->scopedepth = curdepth;
                }
            }
            break;
        case NIF:
            {
                CompCheckBorrows(c, n->ifn.cond, root);
                int count_before = g_moved_count;
                MovedVarEntry moved_then[128];
                int count_then = 0;
                MovedVarEntry moved_els[128];
                int count_els = 0;

                CompCheckBorrows(c, n->ifn.then, root);
                count_then = g_moved_count - count_before;
                for (int i = 0; i < count_then && i < 128; i++) {
                    moved_then[i] = g_moved_vars[count_before + i];
                }

                if (n->ifn.els) {
                    g_moved_count = count_before;
                    CompCheckBorrows(c, n->ifn.els, root);
                    count_els = g_moved_count - count_before;
                    for (int i = 0; i < count_els && i < 128; i++) {
                        moved_els[i] = g_moved_vars[count_before + i];
                    }
                    g_moved_count = count_before;
                    for (int i = 0; i < count_then; i++) RecordMove(moved_then[i].name, moved_then[i].move_line, moved_then[i].target);
                    for (int i = 0; i < count_els; i++) RecordMove(moved_els[i].name, moved_els[i].move_line, moved_els[i].target);
                } else {
                    g_moved_count = count_before;
                    for (int i = 0; i < count_then; i++) RecordMove(moved_then[i].name, moved_then[i].move_line, moved_then[i].target);
                }
            }
            break;
        case NTERNARY:
            CompCheckBorrows(c, n->ternary.cond, root);
            CompCheckBorrows(c, n->ternary.tval, root);
            CompCheckBorrows(c, n->ternary.fval, root);
            break;
        case NWHILE:
            {
                CompCheckBorrows(c, n->whilen.cond, root);
                CompCheckBorrows(c, n->whilen.body, root);
                CompCheckBorrows(c, n->whilen.body, root);
            }
            break;
        case NFOR:
            {
                if (n->forn.init) CompCheckBorrows(c, n->forn.init, root);
                if (n->forn.cond) CompCheckBorrows(c, n->forn.cond, root);
                CompCheckBorrows(c, n->forn.body, root);
                if (n->forn.post) CompCheckBorrows(c, n->forn.post, root);
                CompCheckBorrows(c, n->forn.body, root);
            }
            break;
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
            if (n->single.expr) CompCheckBorrows(c, n->single.expr, root);
            break;
        case NASSIGN:
            CompCheckBorrows(c, n->assign.value, root);
            if (n->assign.target && n->assign.target->type == NIDENT) {
                RemoveMove(n->assign.target->sval);
            } else {
                CompCheckBorrows(c, n->assign.target, root);
            }
            break;
        case NCALL:
            CompCheckBorrows(c, n->call.callee, root);
            for (int i = 0; i < n->call.argc; i++) {
                CompCheckBorrows(c, n->call.args[i], root);
            }
            break;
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

        default: break;
    }
}


void CompResetBorrowState(void) {
    g_moved_count = 0;
}
