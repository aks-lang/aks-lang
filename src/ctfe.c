// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"

Node *CompValToNode(AKSValue val, int line) {
    Node *n = NULL;
    switch (ValKind(val)) {
        case VALINT:
            n = NodeNew(NINT, line);
            n->ival = ValToInt(val);
            break;
        case VALFLOAT:
            n = NodeNew(NFLOAT, line);
            n->fval = ValToFloat(val);
            break;
        case VALBOOL:
            n = NodeNew(NBOOL, line);
            n->ival = ValToBool(val);
            break;
        case VALNULL:
            n = NodeNew(NNULL, line);
            break;
        case VALSTR:
            n = NodeNew(NSTR, line);
            n->sval = strdup(ValToStrPtr(val)->data ? ValToStrPtr(val)->data : "");
            break;
        case VALARR: {
            n = NodeNew(NARRLIT, line);
            n->arrlit.count = ValToArr(val)->count;
            n->arrlit.elems = malloc(ValToArr(val)->count * sizeof(Node*));
            n->arrlit.isspread = calloc(ValToArr(val)->count, sizeof(int));
            for (int i = 0; i < ValToArr(val)->count; i++) {
                n->arrlit.elems[i] = CompValToNode(ValToArr(val)->items[i], line);
            }
            break;
        }
        case VALSTRUCT: {
            n = NodeNew(NMAPLIT, line);
            n->maplit.count = ValToObj(val)->fieldcount;
            n->maplit.keys = malloc(ValToObj(val)->fieldcount * sizeof(char*));
            n->maplit.vals = malloc(ValToObj(val)->fieldcount * sizeof(Node*));
            for (int i = 0; i < ValToObj(val)->fieldcount; i++) {
                n->maplit.keys[i] = strdup(ValToObj(val)->fieldnames[i]);
                n->maplit.vals[i] = CompValToNode(ValToObj(val)->fieldvals[i], line);
            }
            break;
        }
        default:
            n = NodeNew(NNULL, line);
            break;
    }
    return n;
}


void CompRunCTFE(Compiler *c, Node *expr, int line) {
    if (!expr) {
        ChunkWrite(&c->current->chunk, OPPUSHNULL, line);
        return;
    }
    Compiler *tmpc = CompNew();
    for (int i = 0; i < c->strcount; i++) {
        AddStr(tmpc, c->strpool[i]);
    }
    for (int i = 1; i < c->fncount; i++) {
        FnProto *srcfn = c->fns[i];
        FnProto *newproto = calloc(1, sizeof(FnProto));
        CompCopyProtoMeta(newproto, srcfn);
        newproto->chunk.count = srcfn->chunk.count;
        newproto->chunk.cap = srcfn->chunk.cap;
        if (srcfn->chunk.count > 0) {
            newproto->chunk.code = malloc(srcfn->chunk.count);
            memcpy(newproto->chunk.code, srcfn->chunk.code, srcfn->chunk.count);
            newproto->chunk.lines = malloc(srcfn->chunk.count * sizeof(int));
            memcpy(newproto->chunk.lines, srcfn->chunk.lines, srcfn->chunk.count * sizeof(int));
        }
        if (i < tmpc->fncount && tmpc->fns[i]) {
            free(tmpc->fns[i]->chunk.code);
            free(tmpc->fns[i]->chunk.lines);
            if (tmpc->fns[i]->chunk.globalcache) free(tmpc->fns[i]->chunk.globalcache);
            if (tmpc->fns[i]->chunk.fieldcache) free(tmpc->fns[i]->chunk.fieldcache);
            if (tmpc->fns[i]->chunk.loopcounters) free(tmpc->fns[i]->chunk.loopcounters);
            free(tmpc->fns[i]);
        }
        tmpc->fns[i] = newproto;
    }
    tmpc->fncount = c->fncount;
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
    ChunkWrite(&tmpc->fns[0]->chunk, OPHALT, expr->line);
    VM *tmpvm = VMNew();
    VMSync(tmpvm, tmpc, 0);
    VMRun(tmpvm);
    AKSValue ctferes = ValNull();
    if (tmpvm->maintask && tmpvm->maintask->stacktop > 0) {
        ctferes = ValCopy(tmpvm->maintask->stack[tmpvm->maintask->stacktop - 1]);
    }
    Node *constnode = CompValToNode(ctferes, line);
    CompEmitExpr(c, constnode);
    NodeFree(constnode);
    ValFree(&ctferes);
    VMFree(tmpvm);
    CompFree(tmpc);
}


static Node *SpecializeCall(Compiler *c, Node *program, Node *callnode) {
    if (callnode->call.callee->type != NIDENT) return callnode;
    const char *name = callnode->call.callee->sval;
    Node *fndecl = NULL;
    if (program->type == NPROGRAM || program->type == NBLOCK) {
        for (int i = 0; i < program->block.count; i++) {
            Node *stmt = program->block.stmts[i];
            if (stmt && stmt->type == NFNDECL && strcmp(stmt->fn.name, name) == 0) {
                fndecl = stmt;
                break;
            }
        }
    }
    if (!fndecl) return callnode;
    if (fndecl->fn.isvariadic || fndecl->fn.req_count > 0 || fndecl->fn.ens_count > 0) return callnode;
    int hasconstant = 0;
    for (int i = 0; i < callnode->call.argc; i++) {
        NType t = callnode->call.args[i]->type;
        if (t == NINT || t == NFLOAT || t == NBOOL || t == NSTR || t == NNULL) {
            hasconstant = 1;
            break;
        }
    }
    if (!hasconstant) return callnode;
    char mangled[512];
    int len = snprintf(mangled, sizeof(mangled), "%sspec", name);
    for (int i = 0; i < callnode->call.argc; i++) {
        Node *arg = callnode->call.args[i];
        if (arg->type == NINT) {
            len += snprintf(mangled + len, sizeof(mangled) - len, "int%lld", (long long)arg->ival);
        } else if (arg->type == NFLOAT) {
            char fltbuf[64];
            snprintf(fltbuf, sizeof(fltbuf), "%g", arg->fval);
            char *p = fltbuf;
            while (*p) {
                if (*p == '.') *p = 'p';
                if (*p == '-') *p = 'n';
                p++;
            }
            len += snprintf(mangled + len, sizeof(mangled) - len, "flt%s", fltbuf);
        } else if (arg->type == NBOOL) {
            len += snprintf(mangled + len, sizeof(mangled) - len, "bool%s", arg->ival ? "t" : "f");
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
            len += snprintf(mangled + len, sizeof(mangled) - len, "str%s%lx", safe, hash);
        } else if (arg->type == NNULL) {
            len += snprintf(mangled + len, sizeof(mangled) - len, "null");
        } else {
            len += snprintf(mangled + len, sizeof(mangled) - len, "any");
        }
    }

    Node *specfn = NULL;
    if (program->type == NPROGRAM || program->type == NBLOCK) {
        for (int i = 0; i < program->block.count; i++) {
            Node *stmt = program->block.stmts[i];
            if (stmt && stmt->type == NFNDECL && strcmp(stmt->fn.name, mangled) == 0) {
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
        char **newpnames = newpc > 0 ? malloc(newpc * sizeof(char*)) : NULL;
        char **newptypes = newpc > 0 ? malloc(newpc * sizeof(char*)) : NULL;
        Node **newpdefaults = newpc > 0 ? malloc(newpc * sizeof(Node*)) : NULL;
        int constcount = fndecl->fn.pc - newpc;
        Node **conststmts = constcount > 0 ? malloc((size_t)constcount * sizeof(Node*)) : NULL;
        int constidx = 0;
        int pidx = 0;
        for (int i = 0; i < fndecl->fn.pc; i++) {
            Node *arg = (i < callnode->call.argc) ? callnode->call.args[i] : NULL;
            if (arg && (arg->type == NINT || arg->type == NFLOAT || arg->type == NBOOL || arg->type == NSTR || arg->type == NNULL)) {
                Node *decl = NodeNew(NCONSTDECL, fndecl->line);
                decl->decl.name = strdup((fndecl->fn.pnames && fndecl->fn.pnames[i]) ? fndecl->fn.pnames[i] : "");
                decl->decl.tname = strdup("");
                decl->decl.init = NodeCopy(arg);
                decl->decl.isconstflag = 1;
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
            free(NewFn->fn.pnames[i]);
            free(NewFn->fn.ptypes[i]);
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
        Node *newbody = NodeNew(NBLOCK, oldbody->line);
        newbody->block.count = constcount + oldbody->block.count;
        newbody->block.stmts = malloc(newbody->block.count * sizeof(Node*));
        for (int i = 0; i < constcount; i++) {
            newbody->block.stmts[i] = conststmts[i];
        }
        for (int i = 0; i < oldbody->block.count; i++) {
            newbody->block.stmts[constcount + i] = NodeCopy(oldbody->block.stmts[i]);
        }
        NodeFree(oldbody);
        NewFn->fn.body = newbody;
        free(conststmts);
        int oldcount = program->block.count;
        program->block.stmts = realloc(program->block.stmts, (oldcount + 1) * sizeof(Node*));
        program->block.stmts[oldcount] = NewFn;
        program->block.count = oldcount + 1;
        specfn = NewFn;
    }
    free(callnode->call.callee->sval);
    callnode->call.callee->sval = strdup(mangled);
    int newargc = 0;
    for (int i = 0; i < callnode->call.argc; i++) {
        Node *arg = callnode->call.args[i];
        NType t = arg->type;
        if (t != NINT && t != NFLOAT && t != NBOOL && t != NSTR && t != NNULL) {
            newargc++;
        }
    }
    Node **newargs = newargc > 0 ? malloc(newargc * sizeof(Node*)) : NULL;
    int aidx = 0;
    for (int i = 0; i < callnode->call.argc; i++) {
        Node *arg = callnode->call.args[i];
        NType t = arg->type;
        if (t != NINT && t != NFLOAT && t != NBOOL && t != NSTR && t != NNULL) {
            newargs[aidx++] = arg;
        } else {
            NodeFree(arg);
        }
    }
    free(callnode->call.args);
    callnode->call.args = newargs;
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

