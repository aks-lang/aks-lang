// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"

static Node *CompValToNodeDepth(AKSValue val, int line, int depth) {
    if (depth > 64) return NodeNew(NNULL, line);
    Node *n = NULL;
    switch (ValKind(val)) {
        case VALINT:
            n = NodeNew(NINT, line);
            if (n) n->ival = ValToInt(val);
            break;
        case VALFLOAT:
            n = NodeNew(NFLOAT, line);
            if (n) n->fval = ValToFloat(val);
            break;
        case VALBOOL:
            n = NodeNew(NBOOL, line);
            if (n) n->ival = ValToBool(val);
            break;
        case VALNULL:
            n = NodeNew(NNULL, line);
            break;
        case VALSTR:
            n = NodeNew(NSTR, line);
            if (n) n->sval = strdup((ValToStrPtr(val) && ValToStrPtr(val)->data) ? ValToStrPtr(val)->data : "");
            break;
        case VALARR: {
            AKSArray *a = ValToArr(val);
            if (!a || a->count < 0) return NodeNew(NNULL, line);
            n = NodeNew(NARRLIT, line);
            if (!n) return NULL;
            if (a->count > 0) {
                n->arrlit.elems = malloc((size_t)a->count * sizeof(Node*));
                n->arrlit.isspread = calloc((size_t)a->count, sizeof(int));
                if (!n->arrlit.elems || !n->arrlit.isspread) {
                    free(n->arrlit.elems); free(n->arrlit.isspread);
                    n->arrlit.elems = NULL; n->arrlit.isspread = NULL;
                    n->arrlit.count = 0;
                    return n;
                }
                n->arrlit.count = a->count;
                for (int i = 0; i < a->count; i++) {
                    n->arrlit.elems[i] = CompValToNodeDepth(a->items[i], line, depth + 1);
                }
            }
            break;
        }
        case VALSTRUCT: {
            AKSStruct *s = ValToObj(val);
            if (!s || s->fieldcount < 0) return NodeNew(NNULL, line);
            n = NodeNew(NMAPLIT, line);
            if (!n) return NULL;
            if (s->fieldcount > 0) {
                n->maplit.keys = calloc((size_t)s->fieldcount, sizeof(char*));
                n->maplit.vals = calloc((size_t)s->fieldcount, sizeof(Node*));
                if (!n->maplit.keys || !n->maplit.vals) {
                    free(n->maplit.keys); free(n->maplit.vals);
                    n->maplit.keys = NULL; n->maplit.vals = NULL;
                    n->maplit.count = 0;
                    return n;
                }
                n->maplit.count = s->fieldcount;
                for (int i = 0; i < s->fieldcount; i++) {
                    n->maplit.keys[i] = strdup(s->fieldnames && s->fieldnames[i] ? s->fieldnames[i] : "");
                    n->maplit.vals[i] = CompValToNodeDepth(s->fieldvals[i], line, depth + 1);
                }
            }
            break;
        }
        default:
            n = NodeNew(NNULL, line);
            break;
    }
    return n;
}

Node *CompValToNode(AKSValue val, int line) {
    return CompValToNodeDepth(val, line, 0);
}


void CompRunCTFE(Compiler *c, Node *expr, int line) {
    if (!expr) {
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
        return;
    }
    Compiler *tmpc = CompNew();
    if (!tmpc) {
        CompError(c, line, "CTFE: out of memory allocating compiler");
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
        return;
    }
    for (int i = 0; i < c->strcount; i++) {
        AddStr(tmpc, c->strpool[i]);
    }
    CompCloneFns(tmpc, c->fns, c->fncount);
    tmpc->iseval = 1;
    if (expr->type == NBLOCK || expr->type == NPROGRAM) {
        int sc = expr->block.count;
        for (int si = 0; si < sc - 1; si++) {
            CompEmitNode(tmpc, expr->block.stmts[si]);
        }
        if (sc > 0) {
            Node *last = expr->block.stmts[sc - 1];
            if (last && last->type == NEXPRSTMT) {
                CompEmitExpr(tmpc, last->single.expr);
            } else if (last && last->type == NRETURN) {
                if (last->single.expr) {
                    CompEmitExpr(tmpc, last->single.expr);
                } else {
                    ChunkWrite(&tmpc->fns[0]->chunk, OPPUSHNULL, expr->line);
                }
            } else {
                CompEmitNode(tmpc, last);
                ChunkWrite(&tmpc->fns[0]->chunk, OPPUSHNULL, expr->line);
            }
        } else {
            ChunkWrite(&tmpc->fns[0]->chunk, OPPUSHNULL, expr->line);
        }
    } else {
        CompEmitExpr(tmpc, expr);
    }
    if (tmpc->haderror) {
        CompError(c, line, "CTFE compile-time evaluation error");
        CompFree(tmpc);
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
        return;
    }
    ChunkWrite(&tmpc->fns[0]->chunk, OPHALT, expr->line);
    VM *tmpvm = VMNew();
    if (!tmpvm) {
        CompError(c, line, "CTFE: out of memory allocating VM");
        CompFree(tmpc);
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
        return;
    }
    VMSync(tmpvm, tmpc, 0);
    int run_ok = VMRun(tmpvm);
    if (!run_ok || (tmpvm->maintask && tmpvm->maintask->haserror)) {
        CompError(c, line, "CTFE runtime evaluation failed");
        VMFree(tmpvm);
        CompFree(tmpc);
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
        return;
    }
    AKSValue ctferes = ValNull();
    if (tmpvm->maintask && tmpvm->maintask->stacktop > 0) {
        ctferes = ValCopy(tmpvm->maintask->stack[tmpvm->maintask->stacktop - 1]);
    }
    Node *constnode = CompValToNode(ctferes, line);
    if (constnode) {
        CompEmitExpr(c, constnode);
        NodeFree(constnode);
    } else {
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
    }
    ValFree(&ctferes);
    VMFree(tmpvm);
    CompFree(tmpc);
}


static Node *SpecializeCall(Compiler *c, Node *program, Node *callnode) {
    if (!callnode || !callnode->call.callee || callnode->call.callee->type != NIDENT) return callnode;
    const char *name = callnode->call.callee->sval;
    if (!name || !program) return callnode;
    for (int i = 0; i < callnode->call.argc; i++) {
        if (callnode->call.isspread && callnode->call.isspread[i]) return callnode;
    }
    Node *fndecl = NULL;
    if (program->type == NPROGRAM || program->type == NBLOCK) {
        for (int i = 0; i < program->block.count; i++) {
            Node *stmt = program->block.stmts[i];
            if (stmt && stmt->type == NFNDECL && stmt->fn.name && strcmp(stmt->fn.name, name) == 0) {
                fndecl = stmt;
                break;
            }
        }
    }
    if (!fndecl || !fndecl->fn.body || fndecl->fn.body->type != NBLOCK) return callnode;
    if (fndecl->fn.isvariadic || fndecl->fn.tpc > 0 ||
        fndecl->fn.req_count > 0 || fndecl->fn.ens_count > 0 ||
        callnode->call.argc > fndecl->fn.pc) return callnode;
    int hasconstant = 0;
    for (int i = 0; i < callnode->call.argc; i++) {
        if (!callnode->call.args[i]) return callnode;
        NType t = callnode->call.args[i]->type;
        if (t == NINT || t == NFLOAT || t == NBOOL || t == NSTR || t == NNULL) {
            hasconstant = 1;
            break;
        }
    }
    if (!hasconstant) return callnode;
    char mangled[512];
    int len = snprintf(mangled, sizeof(mangled), "%sspec", name);
    if (len < 0 || (size_t)len >= sizeof(mangled)) return callnode;
    for (int i = 0; i < callnode->call.argc; i++) {
        Node *arg = callnode->call.args[i];
        int w = 0;
        if (arg->type == NINT) {
            w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "int%lld", (long long)arg->ival);
        } else if (arg->type == NFLOAT) {
            uint64_t fbits = 0;
            memcpy(&fbits, &arg->fval, sizeof(fbits));
            char fltbuf[64];
            snprintf(fltbuf, sizeof(fltbuf), "%g", arg->fval);
            char *p = fltbuf;
            while (*p) {
                if (*p == '.') *p = 'p';
                if (*p == '-') *p = 'n';
                p++;
            }
            w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "flt%s_%llx", fltbuf, (unsigned long long)fbits);
        } else if (arg->type == NBOOL) {
            w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "bool%s", arg->ival ? "t" : "f");
        } else if (arg->type == NSTR) {
            char safe[128];
            char *d = safe;
            const char *s = arg->sval;
            unsigned long hash = 5381;
            while (*s) {
                hash = ((hash << 5) + hash) + (unsigned char)*s;
                if ((d - safe) < 10 && isalnum((unsigned char)*s)) {
                    *d++ = *s;
                }
                s++;
            }
            *d = '\0';
            w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "str%s%lx", safe, hash);
        } else if (arg->type == NNULL) {
            w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "null");
        } else {
            w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "any");
        }
        if (w < 0 || (size_t)(len + w) >= sizeof(mangled)) return callnode;
        len += w;
    }

    Node *specfn = NULL;
    if (program->type == NPROGRAM || program->type == NBLOCK) {
        for (int i = 0; i < program->block.count; i++) {
            Node *stmt = program->block.stmts[i];
            if (stmt && stmt->type == NFNDECL && stmt->fn.name && strcmp(stmt->fn.name, mangled) == 0) {
                specfn = stmt;
                break;
            }
        }
    }
    if (!specfn) {
        Node *NewFn = NodeCopy(fndecl);
        free(NewFn->fn.name);
        NewFn->fn.name = strdup(mangled);
        int newpc = 0;
        for (int i = 0; i < fndecl->fn.pc; i++) {
            if (i < callnode->call.argc) {
                Node *arg = callnode->call.args[i];
                NType t = arg->type;
                if (t != NINT && t != NFLOAT && t != NBOOL && t != NSTR && t != NNULL) {
                    newpc++;
                }
            } else {
                newpc++;
            }
        }
        char **newpnames = newpc > 0 ? calloc((size_t)newpc, sizeof(char*)) : NULL;
        char **newptypes = newpc > 0 ? calloc((size_t)newpc, sizeof(char*)) : NULL;
        Node **newpdefaults = newpc > 0 ? calloc((size_t)newpc, sizeof(Node*)) : NULL;
        int constcount = fndecl->fn.pc - newpc;
        Node **conststmts = constcount > 0 ? calloc((size_t)constcount, sizeof(Node*)) : NULL;
        if ((newpc > 0 && (!newpnames || !newptypes || !newpdefaults)) ||
            (constcount > 0 && !conststmts)) {
            free(newpnames); free(newptypes); free(newpdefaults); free(conststmts);
            NodeFree(NewFn);
            return callnode;
        }
        int constidx = 0;
        int pidx = 0;
        for (int i = 0; i < fndecl->fn.pc; i++) {
            Node *arg = (i < callnode->call.argc) ? callnode->call.args[i] : NULL;
            if (arg && (arg->type == NINT || arg->type == NFLOAT || arg->type == NBOOL || arg->type == NSTR || arg->type == NNULL)) {
                Node *decl = NodeNew(NVARDECL, fndecl->line);
                decl->decl.name = strdup((fndecl->fn.pnames && fndecl->fn.pnames[i]) ? fndecl->fn.pnames[i] : "");
                const char *orig_ptype = (fndecl->fn.ptypes && fndecl->fn.ptypes[i] && fndecl->fn.ptypes[i][0])
                                         ? fndecl->fn.ptypes[i] : "any";
                decl->decl.tname = strdup(orig_ptype);
                decl->decl.init = NodeCopy(arg);
                decl->decl.isconstflag = 0;
                if (conststmts && constidx < constcount) conststmts[constidx++] = decl;
            } else {
                if (i < fndecl->fn.pc && newpnames && newptypes && newpdefaults && pidx < newpc) {
                    newpnames[pidx] = (fndecl->fn.pnames && fndecl->fn.pnames[i]) ? strdup(fndecl->fn.pnames[i]) : NULL;
                    newptypes[pidx] = (fndecl->fn.ptypes && fndecl->fn.ptypes[i]) ? strdup(fndecl->fn.ptypes[i]) : NULL;
                    newpdefaults[pidx] = (fndecl->fn.pdefaults && fndecl->fn.pdefaults[i]) ? NodeCopy(fndecl->fn.pdefaults[i]) : NULL;
                    pidx++;
                }
            }
        }
        for (int i = 0; i < fndecl->fn.pc; i++) {
            if (NewFn->fn.pnames) free(NewFn->fn.pnames[i]);
            if (NewFn->fn.ptypes) free(NewFn->fn.ptypes[i]);
            if (NewFn->fn.pdefaults && NewFn->fn.pdefaults[i]) NodeFree(NewFn->fn.pdefaults[i]);
        }
        free(NewFn->fn.pnames);
        free(NewFn->fn.ptypes);
        free(NewFn->fn.pdefaults);
        NewFn->fn.pnames = newpnames;
        NewFn->fn.ptypes = newptypes;
        NewFn->fn.pdefaults = newpdefaults;
        NewFn->fn.pc = newpc;
        Node *oldbody = NewFn->fn.body;
        int nstmt_cnt = constcount + oldbody->block.count;
        Node *newbody = NodeNew(NBLOCK, oldbody->line);
        Node **nstmts = nstmt_cnt > 0 ? calloc((size_t)nstmt_cnt, sizeof(Node*)) : NULL;
        Node **newprog = realloc(program->block.stmts, (size_t)(program->block.count + 1) * sizeof(Node*));
        if (!newbody || (nstmt_cnt > 0 && !nstmts) || !newprog) {
            if (newprog) program->block.stmts = newprog;
            free(nstmts);
            if (newbody) { newbody->block.stmts = NULL; newbody->block.count = 0; NodeFree(newbody); }
            for (int i = 0; i < constidx; i++) NodeFree(conststmts[i]);
            free(conststmts);
            NodeFree(NewFn);
            return callnode;
        }
        program->block.stmts = newprog;
        newbody->block.count = nstmt_cnt;
        newbody->block.stmts = nstmts;
        for (int i = 0; i < constcount; i++) {
            newbody->block.stmts[i] = conststmts[i];
        }
        for (int i = 0; i < oldbody->block.count; i++) {
            newbody->block.stmts[constcount + i] = NodeCopy(oldbody->block.stmts[i]);
        }
        NodeFree(oldbody);
        NewFn->fn.body = newbody;
        free(conststmts);
        program->block.stmts[program->block.count++] = NewFn;
        specfn = NewFn;
    }
    int newargc = 0;
    for (int i = 0; i < callnode->call.argc; i++) {
        Node *arg = callnode->call.args[i];
        NType t = arg->type;
        if (t != NINT && t != NFLOAT && t != NBOOL && t != NSTR && t != NNULL) {
            newargc++;
        }
    }
    Node **newargs = newargc > 0 ? malloc((size_t)newargc * sizeof(Node*)) : NULL;
    int *newspread = (newargc > 0 && callnode->call.isspread) ? calloc((size_t)newargc, sizeof(int)) : NULL;
    char *new_cname = strdup(mangled);
    if ((newargc > 0 && !newargs) || !new_cname) {
        free(newargs); free(newspread); free(new_cname);
        return callnode;
    }
    free(callnode->call.callee->sval);
    callnode->call.callee->sval = new_cname;
    int aidx = 0;
    for (int i = 0; i < callnode->call.argc; i++) {
        Node *arg = callnode->call.args[i];
        NType t = arg->type;
        if (t != NINT && t != NFLOAT && t != NBOOL && t != NSTR && t != NNULL) {
            if (newspread && callnode->call.isspread) newspread[aidx] = callnode->call.isspread[i];
            newargs[aidx++] = arg;
        } else {
            NodeFree(arg);
        }
    }
    free(callnode->call.args);
    free(callnode->call.isspread);
    callnode->call.args = newargs;
    callnode->call.isspread = newspread;
    callnode->call.argc = newargc;
    return callnode;
}

void CompASTSpecialize(Compiler *c, Node *program, Node *n) {
    if (!n) return;
    switch (n->type) {
        case NPROGRAM:
        case NBLOCK:
            for (int i = 0; i < n->block.count; i++) {
                CompASTSpecialize(c, program, n->block.stmts[i]);
            }
            break;
        case NFNDECL:
            CompASTSpecialize(c, program, n->fn.body);
            break;
        case NVARDECL:
        case NCONSTDECL:
            CompASTSpecialize(c, program, n->decl.init);
            break;
        case NIF:
            CompASTSpecialize(c, program, n->ifn.cond);
            CompASTSpecialize(c, program, n->ifn.then);
            if (n->ifn.els) CompASTSpecialize(c, program, n->ifn.els);
            break;
        case NTERNARY:
            CompASTSpecialize(c, program, n->ternary.cond);
            CompASTSpecialize(c, program, n->ternary.tval);
            CompASTSpecialize(c, program, n->ternary.fval);
            break;
        case NWHILE:
            CompASTSpecialize(c, program, n->whilen.cond);
            CompASTSpecialize(c, program, n->whilen.body);
            break;
        case NFOR:
            if (n->forn.init) CompASTSpecialize(c, program, n->forn.init);
            if (n->forn.cond) CompASTSpecialize(c, program, n->forn.cond);
            if (n->forn.post) CompASTSpecialize(c, program, n->forn.post);
            CompASTSpecialize(c, program, n->forn.body);
            break;
        case NFORIN:
            CompASTSpecialize(c, program, n->forin.iter);
            CompASTSpecialize(c, program, n->forin.body);
            break;
        case NRETURN:
        case NPRINT:
        case NEXPRSTMT:
        case NTHROW:
        case NYIELD:
        case NAWAIT:
        case NSPAWN:
            if (n->single.expr) CompASTSpecialize(c, program, n->single.expr);
            break;
        case NASSIGN:
            CompASTSpecialize(c, program, n->assign.target);
            CompASTSpecialize(c, program, n->assign.value);
            break;
        case NCALL:
            CompASTSpecialize(c, program, n->call.callee);
            for (int i = 0; i < n->call.argc; i++) {
                CompASTSpecialize(c, program, n->call.args[i]);
            }
            SpecializeCall(c, program, n);
            break;
        case NINDEX:
            CompASTSpecialize(c, program, n->index.arr);
            CompASTSpecialize(c, program, n->index.idx);
            break;
        case NMEMBER:
            CompASTSpecialize(c, program, n->member.obj);
            break;
        case NARRLIT:
            for (int i = 0; i < n->arrlit.count; i++) {
                CompASTSpecialize(c, program, n->arrlit.elems[i]);
            }
            break;
        case NMAPLIT:
            for (int i = 0; i < n->maplit.count; i++) {
                CompASTSpecialize(c, program, n->maplit.vals[i]);
            }
            break;
        case NBINOP:
            CompASTSpecialize(c, program, n->binop.left);
            CompASTSpecialize(c, program, n->binop.right);
            break;
        case NUNOP:
            CompASTSpecialize(c, program, n->unop.operand);
            break;
        case NINC:
        case NDEC:
            CompASTSpecialize(c, program, n->incdec.expr);
            break;
        case NTRYCATCH:
            CompASTSpecialize(c, program, n->trycatch.tryblock);
            if (n->trycatch.catchblock) CompASTSpecialize(c, program, n->trycatch.catchblock);
            if (n->trycatch.finallyblock) CompASTSpecialize(c, program, n->trycatch.finallyblock);
            break;
        case NCOALESCE:
            CompASTSpecialize(c, program, n->coalesce.left);
            CompASTSpecialize(c, program, n->coalesce.right);
            break;
        case NOPTCHAIN:
            if (n->optchain.obj) CompASTSpecialize(c, program, n->optchain.obj);
            if (n->optchain.idx) CompASTSpecialize(c, program, n->optchain.idx);
            break;
        case NRANGE:
            CompASTSpecialize(c, program, n->range.start);
            CompASTSpecialize(c, program, n->range.end);
            break;
        case NSPREAD:
            CompASTSpecialize(c, program, n->spread.expr);
            break;
        default:
            break;
    }
}

