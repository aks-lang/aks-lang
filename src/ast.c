// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "ast.h"
#include <stdlib.h>
#include <string.h>

// The language's 48-bit signed integer minimum; division/modulo/negation of
// this value by -1 overflows and must reach the VM's runtime checks.
#define INT48_MIN (-140737488355328LL)



Node *NodeNew(NType t, int line) {
    Node *n = calloc(1, sizeof(Node));
    n->type = t; n->line = line;
    n->isstack = 0;
    return n;
}

void NodeFree(Node *n) {
    if (!n) return;
    switch (n->type) {
        case NSTR: case NIDENT: free(n->sval); break;
        case NBOOL: case NINT: case NFLOAT: case NNULL: break;
        case NBINOP:
            free(n->binop.op);
            NodeFree(n->binop.left);
            NodeFree(n->binop.right);
            break;
        case NUNOP:
            free(n->unop.op);
            NodeFree(n->unop.operand);
            break;
        case NREF: case NMUTREF:
            NodeFree(n->refnode.expr);
            break;
        case NVARDECL: case NCONSTDECL:
            free(n->decl.name); free(n->decl.tname);
            NodeFree(n->decl.init);
            NodeFree(n->decl.isconst);
            break;
        case NFNDECL:
        case NMACRODECL:
            if (n->fn.name) free(n->fn.name);
            if (n->fn.ret) free(n->fn.ret);
            if (n->fn.effect) free(n->fn.effect);
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.pnames && n->fn.pnames[i]) free(n->fn.pnames[i]);
                if (n->fn.ptypes && n->fn.ptypes[i]) free(n->fn.ptypes[i]);
            }
            if (n->fn.pnames) free(n->fn.pnames);
            if (n->fn.ptypes) free(n->fn.ptypes);
            if (n->fn.pdefaults) {
                for (int i=0;i<n->fn.pc;i++) NodeFree(n->fn.pdefaults[i]);
                free(n->fn.pdefaults);
            }
            if (n->fn.requires) {
                for (int i=0;i<n->fn.req_count;i++) NodeFree(n->fn.requires[i]);
                free(n->fn.requires);
            }
            if (n->fn.ensures) {
                for (int i=0;i<n->fn.ens_count;i++) NodeFree(n->fn.ensures[i]);
                free(n->fn.ensures);
            }
            NodeFree(n->fn.body);
            if (n->fn.tpc > 0 && n->fn.tparams) {
                for (int i=0;i<n->fn.tpc;i++) free(n->fn.tparams[i]);
                free(n->fn.tparams);
            }
            break;
        case NBLOCK: case NPROGRAM:
            for(int i=0;i<n->block.count;i++) NodeFree(n->block.stmts[i]);
            free(n->block.stmts);
            break;
        case NIF:
            NodeFree(n->ifn.cond); NodeFree(n->ifn.then); NodeFree(n->ifn.els);
            break;
        case NTERNARY:
            NodeFree(n->ternary.cond); NodeFree(n->ternary.tval); NodeFree(n->ternary.fval);
            break;
        case NWHILE:
            NodeFree(n->whilen.cond); NodeFree(n->whilen.body);
            if (n->whilen.invariants) {
                for (int i=0;i<n->whilen.inv_count;i++) NodeFree(n->whilen.invariants[i]);
                free(n->whilen.invariants);
            }
            break;
        case NFOR:
            NodeFree(n->forn.init); NodeFree(n->forn.cond);
            NodeFree(n->forn.post); NodeFree(n->forn.body);
            if (n->forn.invariants) {
                for (int i=0;i<n->forn.inv_count;i++) NodeFree(n->forn.invariants[i]);
                free(n->forn.invariants);
            }
            break;
        case NFORIN:
            free(n->forin.var);
            NodeFree(n->forin.iter); NodeFree(n->forin.body);
            break;
        case NSELECT:
            for (int i = 0; i < n->selectn.count; i++) {
                NodeFree(n->selectn.cases[i]);
                NodeFree(n->selectn.bodies[i]);
            }
            free(n->selectn.cases);
            free(n->selectn.bodies);
            NodeFree(n->selectn.defaultbody);
            break;
        case NRETURN: case NPRINT: case NEXPRSTMT: case NIMPORT: case NINPUT: case NDEFER: case NERRDEFER: case NUNSAFE:
            NodeFree(n->single.expr); free(n->single.var);
            break;
        case NCAST:
            NodeFree(n->cast.expr); free(n->cast.targettype);
            break;
        case NMODULE:
            free(n->single.var);      /* module name */
            NodeFree(n->single.expr); /* module body block */
            break;
        case NUSE:
            free(n->decl.name);   /* alias (may be NULL) */
            free(n->decl.tname);  /* target path */
            break;
        case NTRYCATCH:
            NodeFree(n->trycatch.tryblock);
            free(n->trycatch.errvar);
            NodeFree(n->trycatch.catchblock);
            NodeFree(n->trycatch.finallyblock);
            break;
        case NTHROW:
            NodeFree(n->throwstmt.expr);
            break;
        case NCOALESCE:
            NodeFree(n->coalesce.left);
            NodeFree(n->coalesce.right);
            break;
        case NOPTCHAIN:
            NodeFree(n->optchain.obj);
            free(n->optchain.field);
            NodeFree(n->optchain.idx);
            break;
        case NSTRUCTINIT:
            if (n->structinit.typename) free(n->structinit.typename);
            if (n->structinit.spread) NodeFree(n->structinit.spread);
            for (int i = 0; i < n->structinit.fc; i++) {
                free(n->structinit.fnames[i]);
                NodeFree(n->structinit.fvals[i]);
            }
            if (n->structinit.fnames) free(n->structinit.fnames);
            if (n->structinit.fvals) free(n->structinit.fvals);
            break;
        case NCHAINEDCMP:
            for (int i = 0; i < n->chainedcmp.count; i++) {
                NodeFree(n->chainedcmp.exprs[i]);
            }
            free(n->chainedcmp.exprs);
            for (int i = 0; i < n->chainedcmp.count - 1; i++) {
                free(n->chainedcmp.ops[i]);
            }
            free(n->chainedcmp.ops);
            break;
        case NRANGE:
            NodeFree(n->range.start);
            NodeFree(n->range.end);
            break;
        case NASSIGN:
            NodeFree(n->assign.target); NodeFree(n->assign.value);
            break;
        case NCALL:
        case NMACROCALL:
        case NTEMPLATECALL:
            NodeFree(n->call.callee);
            for(int i=0;i<n->call.argc;i++) NodeFree(n->call.args[i]);
            free(n->call.args);
            free(n->call.isspread);
            if (n->call.tc > 0 && n->call.targs) {
                for (int i=0;i<n->call.tc;i++) free(n->call.targs[i]);
                free(n->call.targs);
            }
            break;
        case NINDEX:
            NodeFree(n->index.arr); NodeFree(n->index.idx);
            break;
        case NMEMBER:
            NodeFree(n->member.obj); free(n->member.field);
            break;
        case NARRLIT:
            for(int i=0;i<n->arrlit.count;i++) NodeFree(n->arrlit.elems[i]);
            free(n->arrlit.elems);
            free(n->arrlit.isspread);
            break;
        case NMAPLIT:
            for(int i=0;i<n->maplit.count;i++) {
                free(n->maplit.keys[i]);
                NodeFree(n->maplit.vals[i]);
            }
            free(n->maplit.keys);
            free(n->maplit.vals);
            break;
        case NSTRUCTDECL:
            free(n->strct.name);
            for(int i=0;i<n->strct.fc;i++){free(n->strct.fnames[i]);free(n->strct.ftypes[i]);}
            free(n->strct.fnames); free(n->strct.ftypes);
            if (n->strct.ic > 0 && n->strct.interfaces) {
                for(int i=0; i<n->strct.ic; i++) free(n->strct.interfaces[i]);
                free(n->strct.interfaces);
            }
            if (n->strct.tpc > 0 && n->strct.tparams) {
                for(int i=0; i<n->strct.tpc; i++) free(n->strct.tparams[i]);
                free(n->strct.tparams);
            }
            if (n->strct.constraintcount > 0) {
                for (int i = 0; i < n->strct.constraintcount; i++) {
                    free(n->strct.constraintparams[i]);
                    free(n->strct.constrainttypes[i]);
                }
                free(n->strct.constraintparams);
                free(n->strct.constrainttypes);
            }
            break;
        case NNEW:
            free(n->newobj.name);
            if (n->newobj.tc > 0 && n->newobj.targs) {
                for(int i=0; i<n->newobj.tc; i++) free(n->newobj.targs[i]);
                free(n->newobj.targs);
            }
            break;
        case NMATCH:
            NodeFree(n->match.expr);
            for(int i=0; i<n->match.count; i++) {
                NodeFree(n->match.patterns[i]);
                NodeFree(n->match.bodies[i]);
                if (n->match.guards && n->match.guards[i]) {
                    NodeFree(n->match.guards[i]);
                }
            }
            free(n->match.patterns);
            free(n->match.bodies);
            if (n->match.guards) free(n->match.guards);
            break;
        case NTUPLE:
            for(int i=0; i<n->tuple.count; i++) {
                NodeFree(n->tuple.elems[i]);
            }
            free(n->tuple.elems);
            break;
        case NTUPLEPAT:
            for(int i=0; i<n->tuplepat.count; i++) {
                NodeFree(n->tuplepat.patterns[i]);
            }
            free(n->tuplepat.patterns);
            break;
        case NSTRUCTPAT:
            free(n->structpat.name);
            for(int i=0; i<n->structpat.count; i++) {
                free(n->structpat.fields[i]);
                NodeFree(n->structpat.patterns[i]);
            }
            free(n->structpat.fields);
            free(n->structpat.patterns);
            break;
        case NORPAT:
            NodeFree(n->orpat.left);
            NodeFree(n->orpat.right);
            break;
        case NINTERFACEDECL:
            free(n->interfacedecl.name);
            for(int i=0; i<n->interfacedecl.count; i++) {
                free(n->interfacedecl.fnames[i]);
                free(n->interfacedecl.rettypes[i]);
                if (n->interfacedecl.paramcounts[i] > 0) {
                    for(int j=0; j<n->interfacedecl.paramcounts[i]; j++) {
                        free(n->interfacedecl.paramtypes[i][j]);
                        free(n->interfacedecl.paramnames[i][j]);
                    }
                    free(n->interfacedecl.paramtypes[i]);
                    free(n->interfacedecl.paramnames[i]);
                }
                if (n->interfacedecl.hasdefault && n->interfacedecl.hasdefault[i]) {
                    NodeFree(n->interfacedecl.defaultbodies[i]);
                }
            }
            free(n->interfacedecl.fnames);
            free(n->interfacedecl.rettypes);
            free(n->interfacedecl.paramtypes);
            free(n->interfacedecl.paramnames);
            free(n->interfacedecl.paramcounts);
            if (n->interfacedecl.hasdefault) {
                free(n->interfacedecl.hasdefault);
                free(n->interfacedecl.defaultbodies);
            }
            if (n->interfacedecl.assoccount > 0) {
                for (int i = 0; i < n->interfacedecl.assoccount; i++) {
                    free(n->interfacedecl.assoctypes[i]);
                }
                free(n->interfacedecl.assoctypes);
            }
            break;
        case NTYPEALIAS:
            free(n->typealias.name);
            free(n->typealias.target);
            for (int i = 0; i < n->typealias.tpc; i++) {
                free(n->typealias.tparams[i]);
            }
            free(n->typealias.tparams);
            break;
        case NINC: case NDEC:
            NodeFree(n->incdec.expr);
            break;
        case NASM:
            free(n->asmstmt.code);
            break;
        case NAWAIT:
            NodeFree(n->awaitn.expr);
            NodeFree(n->awaitn.timeout);
            break;
        case NSPAWN:
            NodeFree(n->spawnn.expr);
            break;
        case NTRYPROPAGATE:
            NodeFree(n->single.expr);
            break;
        case NENUMDECL:
            free(n->enumdecl.name);
            for (int i=0;i<n->enumdecl.count;i++) {
                free(n->enumdecl.members[i]);
                if (n->enumdecl.membertypes && n->enumdecl.membertypes[i]) {
                    for (int j = 0; j < n->enumdecl.membertypecounts[i]; j++) {
                        free(n->enumdecl.membertypes[i][j]);
                    }
                    free(n->enumdecl.membertypes[i]);
                }
            }
            free(n->enumdecl.members);
            free(n->enumdecl.values);
            free(n->enumdecl.membertypes);
            free(n->enumdecl.membertypecounts);
            break;
        case NYIELD:
            NodeFree(n->yieldstmt.expr);
            break;
        case NMULTIRETURN:
            for (int i=0;i<n->multiret.count;i++) NodeFree(n->multiret.exprs[i]);
            free(n->multiret.exprs);
            break;
        case NSPREAD:
            NodeFree(n->spread.expr);
            break;
        case NDESTRUCTARR:
            if (n->destructarr.names) {
                for (int i = 0; i < n->destructarr.count; i++) {
                    free(n->destructarr.names[i]);
                }
                free(n->destructarr.names);
            }
            NodeFree(n->destructarr.value);
            break;
        case NDESTRUCTOBJ:
            if (n->destructobj.keys) {
                for (int i = 0; i < n->destructobj.count; i++) {
                    free(n->destructobj.keys[i]);
                    free(n->destructobj.aliases[i]);
                }
                free(n->destructobj.keys);
                free(n->destructobj.aliases);
            }
            NodeFree(n->destructobj.value);
            break;
        case NNURSERY:
            if (n->nursery.name) free(n->nursery.name);
            NodeFree(n->nursery.body);
            break;
        case NREGION:
            if (n->region.name) free(n->region.name);
            NodeFree(n->region.body);
            break;
        case NARRPAT:
            for (int i = 0; i < n->arrpat.count; i++) {
                NodeFree(n->arrpat.patterns[i]);
            }
            free(n->arrpat.patterns);
            break;
        case NACTORDECL:
            if (n->actordecl.name) free(n->actordecl.name);
            for (int i = 0; i < n->actordecl.fc; i++) {
                if (n->actordecl.fnames && n->actordecl.fnames[i]) free(n->actordecl.fnames[i]);
                if (n->actordecl.ftypes && n->actordecl.ftypes[i]) free(n->actordecl.ftypes[i]);
                if (n->actordecl.fdefaults && n->actordecl.fdefaults[i]) NodeFree(n->actordecl.fdefaults[i]);
            }
            if (n->actordecl.fnames) free(n->actordecl.fnames);
            if (n->actordecl.ftypes) free(n->actordecl.ftypes);
            if (n->actordecl.fdefaults) free(n->actordecl.fdefaults);
            for (int i = 0; i < n->actordecl.mc; i++) {
                if (n->actordecl.methods && n->actordecl.methods[i]) NodeFree(n->actordecl.methods[i]);
            }
            if (n->actordecl.methods) free(n->actordecl.methods);
            break;
        case NEFFECTDECL:
            if (n->effectdecl.name) free(n->effectdecl.name);
            for (int i = 0; i < n->effectdecl.opcount; i++) {
                if (n->effectdecl.opnames && n->effectdecl.opnames[i]) free(n->effectdecl.opnames[i]);
                if (n->effectdecl.opparamcounts && n->effectdecl.opparamcounts[i] > 0) {
                    for (int j = 0; j < n->effectdecl.opparamcounts[i]; j++) {
                        if (n->effectdecl.opparamnames && n->effectdecl.opparamnames[i] && n->effectdecl.opparamnames[i][j]) free(n->effectdecl.opparamnames[i][j]);
                        if (n->effectdecl.opparamtypes && n->effectdecl.opparamtypes[i] && n->effectdecl.opparamtypes[i][j]) free(n->effectdecl.opparamtypes[i][j]);
                    }
                    if (n->effectdecl.opparamnames && n->effectdecl.opparamnames[i]) free(n->effectdecl.opparamnames[i]);
                    if (n->effectdecl.opparamtypes && n->effectdecl.opparamtypes[i]) free(n->effectdecl.opparamtypes[i]);
                }
            }
            if (n->effectdecl.opnames) free(n->effectdecl.opnames);
            if (n->effectdecl.opparamnames) free(n->effectdecl.opparamnames);
            if (n->effectdecl.opparamtypes) free(n->effectdecl.opparamtypes);
            if (n->effectdecl.opparamcounts) free(n->effectdecl.opparamcounts);
            break;
        case NPERFORM:
            if (n->performn.effectname) free(n->performn.effectname);
            if (n->performn.opname) free(n->performn.opname);
            for (int i = 0; i < n->performn.argcount; i++) {
                NodeFree(n->performn.args[i]);
            }
            if (n->performn.args) free(n->performn.args);
            break;
        case NHANDLE:
            NodeFree(n->handlen.body);
            for (int i = 0; i < n->handlen.count; i++) {
                if (n->handlen.opnames && n->handlen.opnames[i]) free(n->handlen.opnames[i]);
                if (n->handlen.handlers && n->handlen.handlers[i]) NodeFree(n->handlen.handlers[i]);
            }
            if (n->handlen.opnames) free(n->handlen.opnames);
            if (n->handlen.handlers) free(n->handlen.handlers);
            break;
        case NRESUME:
            if (n->resumen.expr) NodeFree(n->resumen.expr);
            break;
        case NGPUFN:
            break;
        case NATOMIC:
            if (n->atomicn.body) NodeFree(n->atomicn.body);
            break;
        case NCHOREO:
            if (n->choreodecl.name) free(n->choreodecl.name);
            if (n->choreodecl.choreo_src) free(n->choreodecl.choreo_src);
            break;
        default: break;
    }
    free(n);
}

static int copy_depth = 0;
Node *NodeCopyInternal(Node *n);

Node *NodeCopy(Node *n) {
    if (!n) return NULL;
    copy_depth++;
    if (copy_depth > 500) {
        fprintf(stderr, "INFINITE RECURSION in nodecopy: type=%d, line=%d\n", n->type, n->line);
        exit(1);
    }
    Node *res = NodeCopyInternal(n);
    copy_depth--;
    return res;
}

Node *NodeCopyInternal(Node *n) {
    if (!n) return NULL;
    Node *copy = NodeNew(n->type, n->line);
    copy->isstack = n->isstack;
    copy->is_static_safe = n->is_static_safe;
    switch (n->type) {
        case NSTR: case NIDENT:
            copy->sval = n->sval ? strdup(n->sval) : NULL;
            break;
        case NINT: case NBOOL:
            copy->ival = n->ival;
            break;
        case NFLOAT:
            copy->fval = n->fval;
            break;
        case NNULL:
            break;
        case NNEW:
            copy->newobj.name = n->newobj.name ? strdup(n->newobj.name) : NULL;
            copy->newobj.tc = n->newobj.tc;
            if (n->newobj.tc > 0 && n->newobj.targs) {
                copy->newobj.targs = malloc(sizeof(char*) * n->newobj.tc);
                for(int i=0; i<n->newobj.tc; i++) copy->newobj.targs[i] = strdup(n->newobj.targs[i]);
            } else {
                copy->newobj.targs = NULL;
            }
            break;
        case NBINOP:
            copy->binop.op = n->binop.op ? strdup(n->binop.op) : NULL;
            copy->binop.left = NodeCopy(n->binop.left);
            copy->binop.right = NodeCopy(n->binop.right);
            break;
        case NUNOP:
            copy->unop.op = n->unop.op ? strdup(n->unop.op) : NULL;
            copy->unop.operand = NodeCopy(n->unop.operand);
            break;
        case NREF: case NMUTREF:
            copy->refnode.expr = NodeCopy(n->refnode.expr);
            copy->refnode.is_mutable = n->refnode.is_mutable;
            break;
        case NVARDECL: case NCONSTDECL:
            copy->decl.name = n->decl.name ? strdup(n->decl.name) : NULL;
            copy->decl.tname = n->decl.tname ? strdup(n->decl.tname) : NULL;
            copy->decl.init = NodeCopy(n->decl.init);
            copy->decl.isconst = NodeCopy(n->decl.isconst);
            copy->decl.isconstflag = n->decl.isconstflag;
            break;
        case NFNDECL:
        case NMACRODECL:
            copy->fn.name = n->fn.name ? strdup(n->fn.name) : NULL;
            copy->fn.ret = n->fn.ret ? strdup(n->fn.ret) : NULL;
            copy->fn.effect = n->fn.effect ? strdup(n->fn.effect) : NULL;
            copy->fn.pc = n->fn.pc;
            copy->fn.isvariadic = n->fn.isvariadic;
            copy->fn.isasync = n->fn.isasync;
            copy->fn.isgen = n->fn.isgen;
            copy->fn.visibility = n->fn.visibility;
            copy->fn.has_effects_spec = n->fn.has_effects_spec;
            copy->fn.is_simd = n->fn.is_simd;
            copy->fn.is_adaptive = n->fn.is_adaptive;
            copy->fn.is_verified = n->fn.is_verified;
            copy->fn.sec_flags = n->fn.sec_flags;
            copy->fn.is_zkprove = n->fn.is_zkprove;
            copy->fn.is_dp = n->fn.is_dp;
            copy->fn.is_ephemeral = n->fn.is_ephemeral;
            copy->fn.is_realtime = n->fn.is_realtime;
            copy->fn.realtime_budget = n->fn.realtime_budget;
            if (n->fn.pc > 0) {
                copy->fn.pnames = malloc(sizeof(char*) * n->fn.pc);
                copy->fn.ptypes = malloc(sizeof(char*) * n->fn.pc);
                for(int i=0; i<n->fn.pc; i++){
                    copy->fn.pnames[i] = n->fn.pnames[i] ? strdup(n->fn.pnames[i]) : NULL;
                    copy->fn.ptypes[i] = n->fn.ptypes[i] ? strdup(n->fn.ptypes[i]) : NULL;
                }
            } else {
                copy->fn.pnames = NULL;
                copy->fn.ptypes = NULL;
            }
            if (n->fn.pdefaults) {
                copy->fn.pdefaults = malloc(sizeof(Node*) * n->fn.pc);
                for (int i=0; i<n->fn.pc; i++) copy->fn.pdefaults[i] = NodeCopy(n->fn.pdefaults[i]);
            } else {
                copy->fn.pdefaults = NULL;
            }
            copy->fn.req_count = n->fn.req_count;
            if (n->fn.req_count > 0 && n->fn.requires) {
                copy->fn.requires = malloc(sizeof(Node*) * n->fn.req_count);
                for (int i=0; i<n->fn.req_count; i++) copy->fn.requires[i] = NodeCopy(n->fn.requires[i]);
            } else {
                copy->fn.requires = NULL;
            }
            copy->fn.ens_count = n->fn.ens_count;
            if (n->fn.ens_count > 0 && n->fn.ensures) {
                copy->fn.ensures = malloc(sizeof(Node*) * n->fn.ens_count);
                for (int i=0; i<n->fn.ens_count; i++) copy->fn.ensures[i] = NodeCopy(n->fn.ensures[i]);
            } else {
                copy->fn.ensures = NULL;
            }
            copy->fn.body = NodeCopy(n->fn.body);
            copy->fn.tparams = NULL;
            copy->fn.tpc = n->fn.tpc;
            if (n->fn.tpc > 0 && n->fn.tparams) {
                copy->fn.tparams = malloc(sizeof(char*) * n->fn.tpc);
                for (int i=0; i<n->fn.tpc; i++) {
                    copy->fn.tparams[i] = strdup(n->fn.tparams[i]);
                }
            }
            break;
        case NBLOCK: case NPROGRAM:
            copy->block.count = n->block.count;
            if (n->block.count > 0) {
                copy->block.stmts = malloc(sizeof(Node*) * n->block.count);
                for(int i=0; i<n->block.count; i++) copy->block.stmts[i] = NodeCopy(n->block.stmts[i]);
            } else {
                copy->block.stmts = NULL;
            }
            break;
        case NIF:
            copy->ifn.cond = NodeCopy(n->ifn.cond);
            copy->ifn.then = NodeCopy(n->ifn.then);
            copy->ifn.els = NodeCopy(n->ifn.els);
            break;
        case NTERNARY:
            copy->ternary.cond = NodeCopy(n->ternary.cond);
            copy->ternary.tval = NodeCopy(n->ternary.tval);
            copy->ternary.fval = NodeCopy(n->ternary.fval);
            break;
        case NWHILE:
            copy->whilen.cond = NodeCopy(n->whilen.cond);
            copy->whilen.body = NodeCopy(n->whilen.body);
            copy->whilen.inv_count = n->whilen.inv_count;
            if (n->whilen.inv_count > 0 && n->whilen.invariants) {
                copy->whilen.invariants = malloc(sizeof(Node*) * n->whilen.inv_count);
                for (int i=0; i<n->whilen.inv_count; i++) copy->whilen.invariants[i] = NodeCopy(n->whilen.invariants[i]);
            } else {
                copy->whilen.invariants = NULL;
            }
            break;
        case NFOR:
            copy->forn.init = NodeCopy(n->forn.init);
            copy->forn.cond = NodeCopy(n->forn.cond);
            copy->forn.post = NodeCopy(n->forn.post);
            copy->forn.body = NodeCopy(n->forn.body);
            copy->forn.inv_count = n->forn.inv_count;
            if (n->forn.inv_count > 0 && n->forn.invariants) {
                copy->forn.invariants = malloc(sizeof(Node*) * n->forn.inv_count);
                for (int i=0; i<n->forn.inv_count; i++) copy->forn.invariants[i] = NodeCopy(n->forn.invariants[i]);
            } else {
                copy->forn.invariants = NULL;
            }
            break;
        case NFORIN:
            copy->forin.var = n->forin.var ? strdup(n->forin.var) : NULL;
            copy->forin.iter = NodeCopy(n->forin.iter);
            copy->forin.body = NodeCopy(n->forin.body);
            copy->forin.isasync = n->forin.isasync;
            break;
        case NSELECT:
            copy->selectn.count = n->selectn.count;
            if (n->selectn.count > 0) {
                copy->selectn.cases = malloc(sizeof(Node*) * n->selectn.count);
                copy->selectn.bodies = malloc(sizeof(Node*) * n->selectn.count);
                for (int i = 0; i < n->selectn.count; i++) {
                    copy->selectn.cases[i] = NodeCopy(n->selectn.cases[i]);
                    copy->selectn.bodies[i] = NodeCopy(n->selectn.bodies[i]);
                }
            } else {
                copy->selectn.cases = NULL;
                copy->selectn.bodies = NULL;
            }
            copy->selectn.defaultbody = NodeCopy(n->selectn.defaultbody);
            break;
        case NRETURN: case NPRINT: case NEXPRSTMT: case NIMPORT: case NINPUT: case NDEFER: case NERRDEFER: case NUNSAFE:
            copy->single.expr = NodeCopy(n->single.expr);
            copy->single.var = n->single.var ? strdup(n->single.var) : NULL;
            break;
        case NCAST:
            copy->cast.expr = NodeCopy(n->cast.expr);
            copy->cast.targettype = n->cast.targettype ? strdup(n->cast.targettype) : NULL;
            break;
        case NMODULE:
            copy->single.var = n->single.var ? strdup(n->single.var) : NULL;
            copy->single.expr = NodeCopy(n->single.expr);
            break;
        case NUSE:
            copy->decl.name = n->decl.name ? strdup(n->decl.name) : NULL;
            copy->decl.tname = n->decl.tname ? strdup(n->decl.tname) : NULL;
            copy->decl.isconstflag = n->decl.isconstflag;
            copy->decl.visibility = n->decl.visibility;
            break;
        case NTRYCATCH:
            copy->trycatch.tryblock = NodeCopy(n->trycatch.tryblock);
            copy->trycatch.errvar = n->trycatch.errvar ? strdup(n->trycatch.errvar) : NULL;
            copy->trycatch.catchblock = NodeCopy(n->trycatch.catchblock);
            copy->trycatch.finallyblock = NodeCopy(n->trycatch.finallyblock);
            break;
        case NTHROW:
            copy->throwstmt.expr = NodeCopy(n->throwstmt.expr);
            break;
        case NCOALESCE:
            copy->coalesce.left = NodeCopy(n->coalesce.left);
            copy->coalesce.right = NodeCopy(n->coalesce.right);
            break;
        case NOPTCHAIN:
            copy->optchain.obj = NodeCopy(n->optchain.obj);
            copy->optchain.field = n->optchain.field ? strdup(n->optchain.field) : NULL;
            copy->optchain.idx = NodeCopy(n->optchain.idx);
            break;
        case NSTRUCTINIT:
            copy->structinit.typename = n->structinit.typename ? strdup(n->structinit.typename) : NULL;
            copy->structinit.spread = n->structinit.spread ? NodeCopy(n->structinit.spread) : NULL;
            copy->structinit.fc = n->structinit.fc;
            if (n->structinit.fc > 0) {
                copy->structinit.fnames = malloc(n->structinit.fc * sizeof(char *));
                copy->structinit.fvals = malloc(n->structinit.fc * sizeof(Node *));
                for (int i = 0; i < n->structinit.fc; i++) {
                    copy->structinit.fnames[i] = strdup(n->structinit.fnames[i]);
                    copy->structinit.fvals[i] = NodeCopy(n->structinit.fvals[i]);
                }
            } else {
                copy->structinit.fnames = NULL;
                copy->structinit.fvals = NULL;
            }
            break;
        case NCHAINEDCMP:
            copy->chainedcmp.count = n->chainedcmp.count;
            copy->chainedcmp.exprs = malloc(n->chainedcmp.count * sizeof(Node *));
            for (int i = 0; i < n->chainedcmp.count; i++) {
                copy->chainedcmp.exprs[i] = NodeCopy(n->chainedcmp.exprs[i]);
            }
            copy->chainedcmp.ops = malloc((n->chainedcmp.count - 1) * sizeof(char *));
            for (int i = 0; i < n->chainedcmp.count - 1; i++) {
                copy->chainedcmp.ops[i] = strdup(n->chainedcmp.ops[i]);
            }
            break;
        case NRANGE:
            copy->range.start = NodeCopy(n->range.start);
            copy->range.end = NodeCopy(n->range.end);
            break;
        case NASSIGN:
            copy->assign.target = NodeCopy(n->assign.target);
            copy->assign.value = NodeCopy(n->assign.value);
            break;
        case NCALL:
        case NMACROCALL:
        case NTEMPLATECALL:
            copy->call.callee = NodeCopy(n->call.callee);
            copy->call.argc = n->call.argc;
            if (n->call.argc > 0) {
                copy->call.args = malloc(sizeof(Node*) * n->call.argc);
                copy->call.isspread = malloc(sizeof(int) * n->call.argc);
                for(int i=0; i<n->call.argc; i++) {
                    copy->call.args[i] = NodeCopy(n->call.args[i]);
                    copy->call.isspread[i] = n->call.isspread ? n->call.isspread[i] : 0;
                }
            } else {
                copy->call.args = NULL;
                copy->call.isspread = NULL;
            }
            copy->call.tc = n->call.tc;
            if (n->call.tc > 0 && n->call.targs) {
                copy->call.targs = malloc(sizeof(char*) * n->call.tc);
                for (int i=0; i<n->call.tc; i++) {
                    copy->call.targs[i] = strdup(n->call.targs[i]);
                }
            } else {
                copy->call.targs = NULL;
            }
            break;
        case NINDEX:
            copy->index.arr = NodeCopy(n->index.arr);
            copy->index.idx = NodeCopy(n->index.idx);
            break;
        case NMEMBER:
            copy->member.obj = NodeCopy(n->member.obj);
            copy->member.field = n->member.field ? strdup(n->member.field) : NULL;
            break;
        case NARRLIT:
            copy->arrlit.count = n->arrlit.count;
            if (n->arrlit.count > 0) {
                copy->arrlit.elems = malloc(sizeof(Node*) * n->arrlit.count);
                copy->arrlit.isspread = malloc(sizeof(int) * n->arrlit.count);
                for(int i=0; i<n->arrlit.count; i++) {
                    copy->arrlit.elems[i] = NodeCopy(n->arrlit.elems[i]);
                    copy->arrlit.isspread[i] = n->arrlit.isspread ? n->arrlit.isspread[i] : 0;
                }
            } else {
                copy->arrlit.elems = NULL;
                copy->arrlit.isspread = NULL;
            }
            break;
        case NMAPLIT:
            copy->maplit.count = n->maplit.count;
            if (n->maplit.count > 0) {
                copy->maplit.keys = malloc(sizeof(char*) * n->maplit.count);
                copy->maplit.vals = malloc(sizeof(Node*) * n->maplit.count);
                for(int i=0; i<n->maplit.count; i++) {
                    copy->maplit.keys[i] = n->maplit.keys[i] ? strdup(n->maplit.keys[i]) : NULL;
                    copy->maplit.vals[i] = NodeCopy(n->maplit.vals[i]);
                }
            } else {
                copy->maplit.keys = NULL;
                copy->maplit.vals = NULL;
            }
            break;
        case NSTRUCTDECL:
            copy->strct.name = n->strct.name ? strdup(n->strct.name) : NULL;
            copy->strct.fc = n->strct.fc;
            if (n->strct.fc > 0) {
                copy->strct.fnames = malloc(sizeof(char*) * n->strct.fc);
                copy->strct.ftypes = malloc(sizeof(char*) * n->strct.fc);
                for(int i=0; i<n->strct.fc; i++){
                    copy->strct.fnames[i] = n->strct.fnames[i] ? strdup(n->strct.fnames[i]) : NULL;
                    copy->strct.ftypes[i] = n->strct.ftypes[i] ? strdup(n->strct.ftypes[i]) : NULL;
                }
            } else {
                copy->strct.fnames = NULL;
                copy->strct.ftypes = NULL;
            }
            copy->strct.ic = n->strct.ic;
            if (n->strct.ic > 0 && n->strct.interfaces) {
                copy->strct.interfaces = malloc(sizeof(char*) * n->strct.ic);
                for(int i=0; i<n->strct.ic; i++) copy->strct.interfaces[i] = strdup(n->strct.interfaces[i]);
            } else {
                copy->strct.interfaces = NULL;
            }
            copy->strct.tpc = n->strct.tpc;
            if (n->strct.tpc > 0 && n->strct.tparams) {
                copy->strct.tparams = malloc(sizeof(char*) * n->strct.tpc);
                for(int i=0; i<n->strct.tpc; i++) copy->strct.tparams[i] = strdup(n->strct.tparams[i]);
            } else {
                copy->strct.tparams = NULL;
            }
            copy->strct.constraintcount = n->strct.constraintcount;
            if (n->strct.constraintcount > 0) {
                copy->strct.constraintparams = malloc(sizeof(char*) * n->strct.constraintcount);
                copy->strct.constrainttypes = malloc(sizeof(char*) * n->strct.constraintcount);
                for (int i = 0; i < n->strct.constraintcount; i++) {
                    copy->strct.constraintparams[i] = strdup(n->strct.constraintparams[i]);
                    copy->strct.constrainttypes[i] = strdup(n->strct.constrainttypes[i]);
                }
            } else {
                copy->strct.constraintparams = NULL;
                copy->strct.constrainttypes = NULL;
            }
            break;
        case NMATCH:
            copy->match.expr = NodeCopy(n->match.expr);
            copy->match.count = n->match.count;
            if (n->match.count > 0) {
                copy->match.patterns = malloc(sizeof(Node*) * n->match.count);
                copy->match.bodies = malloc(sizeof(Node*) * n->match.count);
                copy->match.guards = malloc(sizeof(Node*) * n->match.count);
                for(int i=0; i<n->match.count; i++) {
                    copy->match.patterns[i] = NodeCopy(n->match.patterns[i]);
                    copy->match.bodies[i] = NodeCopy(n->match.bodies[i]);
                    copy->match.guards[i] = n->match.guards[i] ? NodeCopy(n->match.guards[i]) : NULL;
                }
            } else {
                copy->match.patterns = NULL;
                copy->match.bodies = NULL;
                copy->match.guards = NULL;
            }
            break;
        case NTUPLE:
            copy->tuple.count = n->tuple.count;
            if (n->tuple.count > 0) {
                copy->tuple.elems = malloc(sizeof(Node*) * n->tuple.count);
                for (int i = 0; i < n->tuple.count; i++) {
                    copy->tuple.elems[i] = NodeCopy(n->tuple.elems[i]);
                }
            } else {
                copy->tuple.elems = NULL;
            }
            break;
        case NTUPLEPAT:
            copy->tuplepat.count = n->tuplepat.count;
            if (n->tuplepat.count > 0) {
                copy->tuplepat.patterns = malloc(sizeof(Node*) * n->tuplepat.count);
                for (int i = 0; i < n->tuplepat.count; i++) {
                    copy->tuplepat.patterns[i] = NodeCopy(n->tuplepat.patterns[i]);
                }
            } else {
                copy->tuplepat.patterns = NULL;
            }
            break;
        case NSTRUCTPAT:
            copy->structpat.name = n->structpat.name ? strdup(n->structpat.name) : NULL;
            copy->structpat.count = n->structpat.count;
            if (n->structpat.count > 0) {
                copy->structpat.fields = malloc(sizeof(char*) * n->structpat.count);
                copy->structpat.patterns = malloc(sizeof(Node*) * n->structpat.count);
                for (int i = 0; i < n->structpat.count; i++) {
                    copy->structpat.fields[i] = strdup(n->structpat.fields[i]);
                    copy->structpat.patterns[i] = NodeCopy(n->structpat.patterns[i]);
                }
            } else {
                copy->structpat.fields = NULL;
                copy->structpat.patterns = NULL;
            }
            break;
        case NORPAT:
            copy->orpat.left = NodeCopy(n->orpat.left);
            copy->orpat.right = NodeCopy(n->orpat.right);
            break;
        case NINTERFACEDECL:
            copy->interfacedecl.name = n->interfacedecl.name ? strdup(n->interfacedecl.name) : NULL;
            copy->interfacedecl.count = n->interfacedecl.count;
            if (n->interfacedecl.count > 0) {
                copy->interfacedecl.fnames = malloc(sizeof(char*) * n->interfacedecl.count);
                copy->interfacedecl.rettypes = malloc(sizeof(char*) * n->interfacedecl.count);
                copy->interfacedecl.paramtypes = malloc(sizeof(char**) * n->interfacedecl.count);
                copy->interfacedecl.paramnames = malloc(sizeof(char**) * n->interfacedecl.count);
                copy->interfacedecl.paramcounts = malloc(sizeof(int) * n->interfacedecl.count);
                if (n->interfacedecl.hasdefault) {
                    copy->interfacedecl.hasdefault = malloc(sizeof(int) * n->interfacedecl.count);
                    copy->interfacedecl.defaultbodies = malloc(sizeof(Node*) * n->interfacedecl.count);
                } else {
                    copy->interfacedecl.hasdefault = NULL;
                    copy->interfacedecl.defaultbodies = NULL;
                }
                for(int i=0; i<n->interfacedecl.count; i++) {
                    copy->interfacedecl.fnames[i] = n->interfacedecl.fnames[i] ? strdup(n->interfacedecl.fnames[i]) : NULL;
                    copy->interfacedecl.rettypes[i] = n->interfacedecl.rettypes[i] ? strdup(n->interfacedecl.rettypes[i]) : NULL;
                    copy->interfacedecl.paramcounts[i] = n->interfacedecl.paramcounts[i];
                    if (n->interfacedecl.hasdefault) {
                        copy->interfacedecl.hasdefault[i] = n->interfacedecl.hasdefault[i];
                        copy->interfacedecl.defaultbodies[i] = NodeCopy(n->interfacedecl.defaultbodies[i]);
                    }
                    int pc = n->interfacedecl.paramcounts[i];
                    if (pc > 0) {
                        copy->interfacedecl.paramtypes[i] = malloc(sizeof(char*) * pc);
                        copy->interfacedecl.paramnames[i] = malloc(sizeof(char*) * pc);
                        for(int j=0; j<pc; j++) {
                            copy->interfacedecl.paramtypes[i][j] = strdup(n->interfacedecl.paramtypes[i][j]);
                            copy->interfacedecl.paramnames[i][j] = strdup(n->interfacedecl.paramnames[i][j]);
                        }
                    } else {
                        copy->interfacedecl.paramtypes[i] = NULL;
                        copy->interfacedecl.paramnames[i] = NULL;
                    }
                }
            } else {
                copy->interfacedecl.fnames = NULL;
                copy->interfacedecl.rettypes = NULL;
                copy->interfacedecl.paramtypes = NULL;
                copy->interfacedecl.paramnames = NULL;
                copy->interfacedecl.paramcounts = NULL;
                copy->interfacedecl.hasdefault = NULL;
                copy->interfacedecl.defaultbodies = NULL;
            }
            copy->interfacedecl.assoccount = n->interfacedecl.assoccount;
            if (n->interfacedecl.assoccount > 0) {
                copy->interfacedecl.assoctypes = malloc(sizeof(char*) * n->interfacedecl.assoccount);
                for (int i = 0; i < n->interfacedecl.assoccount; i++) {
                    copy->interfacedecl.assoctypes[i] = strdup(n->interfacedecl.assoctypes[i]);
                }
            } else {
                copy->interfacedecl.assoctypes = NULL;
            }
            break;
        case NTYPEALIAS:
            copy->typealias.name = n->typealias.name ? strdup(n->typealias.name) : NULL;
            copy->typealias.target = n->typealias.target ? strdup(n->typealias.target) : NULL;
            copy->typealias.isopaque = n->typealias.isopaque;
            copy->typealias.tpc = n->typealias.tpc;
            if (n->typealias.tpc > 0) {
                copy->typealias.tparams = malloc(n->typealias.tpc * sizeof(char *));
                for (int i = 0; i < n->typealias.tpc; i++) {
                    copy->typealias.tparams[i] = strdup(n->typealias.tparams[i]);
                }
            } else {
                copy->typealias.tparams = NULL;
            }
            break;
        case NINC: case NDEC:
            copy->incdec.expr = NodeCopy(n->incdec.expr);
            break;
        case NAWAIT:
            copy->awaitn.expr = NodeCopy(n->awaitn.expr);
            copy->awaitn.timeout = NodeCopy(n->awaitn.timeout);
            break;
        case NSPAWN:
            copy->spawnn.expr = NodeCopy(n->spawnn.expr);
            break;
        case NTRYPROPAGATE:
            copy->single.expr = NodeCopy(n->single.expr);
            break;
        case NENUMDECL:
            copy->enumdecl.name = n->enumdecl.name ? strdup(n->enumdecl.name) : NULL;
            copy->enumdecl.count = n->enumdecl.count;
            copy->enumdecl.isadt = n->enumdecl.isadt;
            if (n->enumdecl.count > 0) {
                copy->enumdecl.members = malloc(sizeof(char*) * n->enumdecl.count);
                copy->enumdecl.values = n->enumdecl.values ? malloc(sizeof(int64_t) * n->enumdecl.count) : NULL;
                copy->enumdecl.membertypes = calloc(n->enumdecl.count, sizeof(char**));
                copy->enumdecl.membertypecounts = calloc(n->enumdecl.count, sizeof(int));
                for(int i=0; i<n->enumdecl.count; i++) {
                    copy->enumdecl.members[i] = n->enumdecl.members[i] ? strdup(n->enumdecl.members[i]) : NULL;
                    if (copy->enumdecl.values) copy->enumdecl.values[i] = n->enumdecl.values[i];
                    copy->enumdecl.membertypecounts[i] = n->enumdecl.membertypecounts[i];
                    if (n->enumdecl.membertypecounts[i] > 0 && n->enumdecl.membertypes[i]) {
                        copy->enumdecl.membertypes[i] = malloc(sizeof(char*) * n->enumdecl.membertypecounts[i]);
                        for (int j = 0; j < n->enumdecl.membertypecounts[i]; j++) {
                            copy->enumdecl.membertypes[i][j] = strdup(n->enumdecl.membertypes[i][j]);
                        }
                    }
                }
            } else {
                copy->enumdecl.members = NULL;
                copy->enumdecl.values = NULL;
                copy->enumdecl.membertypes = NULL;
                copy->enumdecl.membertypecounts = NULL;
            }
            break;
        case NYIELD:
            copy->yieldstmt.expr = NodeCopy(n->yieldstmt.expr);
            break;
        case NMULTIRETURN:
            copy->multiret.count = n->multiret.count;
            if (n->multiret.count > 0) {
                copy->multiret.exprs = malloc(sizeof(Node*) * n->multiret.count);
                for (int i=0; i<n->multiret.count; i++) copy->multiret.exprs[i] = NodeCopy(n->multiret.exprs[i]);
            } else {
                copy->multiret.exprs = NULL;
            }
            break;
        case NSPREAD:
            copy->spread.expr = NodeCopy(n->spread.expr);
            break;
        case NDESTRUCTARR:
            copy->destructarr.count = n->destructarr.count;
            if (n->destructarr.count > 0 && n->destructarr.names) {
                copy->destructarr.names = malloc(sizeof(char*) * n->destructarr.count);
                for (int i = 0; i < n->destructarr.count; i++) {
                    copy->destructarr.names[i] = n->destructarr.names[i] ? strdup(n->destructarr.names[i]) : NULL;
                }
            } else {
                copy->destructarr.names = NULL;
            }
            copy->destructarr.value = NodeCopy(n->destructarr.value);
            break;
        case NDESTRUCTOBJ:
            copy->destructobj.count = n->destructobj.count;
            if (n->destructobj.count > 0 && n->destructobj.keys) {
                copy->destructobj.keys = malloc(sizeof(char*) * n->destructobj.count);
                copy->destructobj.aliases = malloc(sizeof(char*) * n->destructobj.count);
                for (int i = 0; i < n->destructobj.count; i++) {
                    copy->destructobj.keys[i] = n->destructobj.keys[i] ? strdup(n->destructobj.keys[i]) : NULL;
                    copy->destructobj.aliases[i] = n->destructobj.aliases[i] ? strdup(n->destructobj.aliases[i]) : NULL;
                }
            } else {
                copy->destructobj.keys = NULL;
                copy->destructobj.aliases = NULL;
            }
            copy->destructobj.value = NodeCopy(n->destructobj.value);
            break;
        case NNURSERY:
            copy->nursery.name = n->nursery.name ? strdup(n->nursery.name) : NULL;
            copy->nursery.body = NodeCopy(n->nursery.body);
            break;
        case NREGION:
            copy->region.name = n->region.name ? strdup(n->region.name) : NULL;
            copy->region.body = NodeCopy(n->region.body);
            break;
        case NARRPAT:
            copy->arrpat.count = n->arrpat.count;
            copy->arrpat.hasrest = n->arrpat.hasrest;
            copy->arrpat.restidx = n->arrpat.restidx;
            if (n->arrpat.count > 0) {
                copy->arrpat.patterns = malloc(sizeof(Node*) * n->arrpat.count);
                for (int i = 0; i < n->arrpat.count; i++) {
                    copy->arrpat.patterns[i] = NodeCopy(n->arrpat.patterns[i]);
                }
            } else {
                copy->arrpat.patterns = NULL;
            }
            break;
        case NACTORDECL:
            copy->actordecl.name = n->actordecl.name ? strdup(n->actordecl.name) : NULL;
            copy->actordecl.fc = n->actordecl.fc;
            if (n->actordecl.fc > 0) {
                copy->actordecl.fnames = malloc(sizeof(char*) * n->actordecl.fc);
                copy->actordecl.ftypes = malloc(sizeof(char*) * n->actordecl.fc);
                copy->actordecl.fdefaults = malloc(sizeof(Node*) * n->actordecl.fc);
                for (int i = 0; i < n->actordecl.fc; i++) {
                    copy->actordecl.fnames[i] = n->actordecl.fnames[i] ? strdup(n->actordecl.fnames[i]) : NULL;
                    copy->actordecl.ftypes[i] = n->actordecl.ftypes[i] ? strdup(n->actordecl.ftypes[i]) : NULL;
                    copy->actordecl.fdefaults[i] = n->actordecl.fdefaults[i] ? NodeCopy(n->actordecl.fdefaults[i]) : NULL;
                }
            } else {
                copy->actordecl.fnames = NULL;
                copy->actordecl.ftypes = NULL;
                copy->actordecl.fdefaults = NULL;
            }
            copy->actordecl.mc = n->actordecl.mc;
            if (n->actordecl.mc > 0) {
                copy->actordecl.methods = malloc(sizeof(Node*) * n->actordecl.mc);
                for (int i = 0; i < n->actordecl.mc; i++) {
                    copy->actordecl.methods[i] = NodeCopy(n->actordecl.methods[i]);
                }
            } else {
                copy->actordecl.methods = NULL;
            }
            copy->actordecl.visibility = n->actordecl.visibility;
            break;
        case NEFFECTDECL:
            copy->effectdecl.name = n->effectdecl.name ? strdup(n->effectdecl.name) : NULL;
            copy->effectdecl.opcount = n->effectdecl.opcount;
            if (n->effectdecl.opcount > 0) {
                copy->effectdecl.opnames = malloc(sizeof(char*) * n->effectdecl.opcount);
                copy->effectdecl.opparamnames = calloc(n->effectdecl.opcount, sizeof(char**));
                copy->effectdecl.opparamtypes = calloc(n->effectdecl.opcount, sizeof(char**));
                copy->effectdecl.opparamcounts = calloc(n->effectdecl.opcount, sizeof(int));
                for (int i = 0; i < n->effectdecl.opcount; i++) {
                    copy->effectdecl.opnames[i] = (n->effectdecl.opnames && n->effectdecl.opnames[i]) ? strdup(n->effectdecl.opnames[i]) : NULL;
                    int pc = n->effectdecl.opparamcounts ? n->effectdecl.opparamcounts[i] : 0;
                    copy->effectdecl.opparamcounts[i] = pc;
                    if (pc > 0) {
                        copy->effectdecl.opparamnames[i] = malloc(sizeof(char*) * pc);
                        copy->effectdecl.opparamtypes[i] = malloc(sizeof(char*) * pc);
                        for (int j = 0; j < pc; j++) {
                            copy->effectdecl.opparamnames[i][j] = (n->effectdecl.opparamnames && n->effectdecl.opparamnames[i] && n->effectdecl.opparamnames[i][j]) ? strdup(n->effectdecl.opparamnames[i][j]) : NULL;
                            copy->effectdecl.opparamtypes[i][j] = (n->effectdecl.opparamtypes && n->effectdecl.opparamtypes[i] && n->effectdecl.opparamtypes[i][j]) ? strdup(n->effectdecl.opparamtypes[i][j]) : NULL;
                        }
                    }
                }
            }
            break;
        case NPERFORM:
            copy->performn.effectname = n->performn.effectname ? strdup(n->performn.effectname) : NULL;
            copy->performn.opname = n->performn.opname ? strdup(n->performn.opname) : NULL;
            copy->performn.argcount = n->performn.argcount;
            if (n->performn.argcount > 0 && n->performn.args) {
                copy->performn.args = malloc(sizeof(Node*) * n->performn.argcount);
                for (int i = 0; i < n->performn.argcount; i++) {
                    copy->performn.args[i] = NodeCopy(n->performn.args[i]);
                }
            }
            break;
        case NHANDLE:
            copy->handlen.body = NodeCopy(n->handlen.body);
            copy->handlen.count = n->handlen.count;
            if (n->handlen.count > 0) {
                copy->handlen.opnames = malloc(sizeof(char*) * n->handlen.count);
                copy->handlen.handlers = malloc(sizeof(Node*) * n->handlen.count);
                for (int i = 0; i < n->handlen.count; i++) {
                    copy->handlen.opnames[i] = (n->handlen.opnames && n->handlen.opnames[i]) ? strdup(n->handlen.opnames[i]) : NULL;
                    copy->handlen.handlers[i] = (n->handlen.handlers && n->handlen.handlers[i]) ? NodeCopy(n->handlen.handlers[i]) : NULL;
                }
            }
            break;
        case NRESUME:
            copy->resumen.expr = NodeCopy(n->resumen.expr);
            break;
        case NATOMIC:
            copy->atomicn.body = NodeCopy(n->atomicn.body);
            break;
        case NCHOREO:
            copy->choreodecl.name = n->choreodecl.name ? strdup(n->choreodecl.name) : NULL;
            copy->choreodecl.choreo_src = n->choreodecl.choreo_src ? strdup(n->choreodecl.choreo_src) : NULL;
            break;
        default:
            break;
    }
    return copy;
}

