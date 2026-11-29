// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "compiler.h"
#include "ast.h"
#include "opcode.h"
#include "parser.h"
#include "vm.h"
#include "pkg.h"
#include "bind.h"
#include "diagnostic.h"
#include "compiler_internal.h"
#include "shapes.h"
#include "effects.h"
#include "verifier.h"
#include "reflect.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#ifdef _WIN32
#include <windows.h>
#endif

int gNoBoundsCheck = 0;
int gStrictOvf = 0;
int gTypeCheckingEnabled = 1;
int gBorrowCheckerEnabled = 1;
int gImmutableByDefault = 0;
int gStrictTypes = 0;
int gIncrementalTyping = 0;
int gParallelCompilation = 0;
/* static mode globals */
/* NOTE: gStaticMode and gDebugBuild are defined in src/staticcodegen.c
   (where they are first used) and declared extern here via compiler.h */




static void SubstituteTypes(char **typeptr, char **tparams, int tpc, char **targs, int tc);




void CompAppendNs(char *dst, size_t cap, const char *sub) {
    if (!dst || cap == 0 || !sub || !sub[0]) return;
    if (dst[0] == '\0') { CompSafeCopy(dst, cap, sub); return; }
    size_t cur = strlen(dst);
    size_t slen = strlen(sub);
    if (cur + 2 + slen < cap) {
        dst[cur] = ':'; dst[cur + 1] = ':';
        memcpy(dst + cur + 2, sub, slen + 1);
    }
}

void CompCopyProtoMeta(FnProto *dst, const FnProto *src) {
    CompSafeCopy(dst->name, sizeof(dst->name), src->name);
    CompSafeCopy(dst->file_name, sizeof(dst->file_name), src->file_name);
    dst->id = src->id;
    dst->paramcount = src->paramcount;
    dst->localcount = src->localcount;
    dst->scopedepth = src->scopedepth;
    dst->isasync = src->isasync;
    dst->is_simd = src->is_simd;
    dst->is_adaptive = src->is_adaptive;
    dst->sec_flags = src->sec_flags;
    CompSafeCopy(dst->rettype, sizeof(dst->rettype), src->rettype);
    for (int p = 0; p < src->paramcount && p < 32; p++) {
        CompSafeCopy(dst->paramtypes[p], sizeof(dst->paramtypes[p]), src->paramtypes[p]);
    }
}

int gContractCheck = 0;

static void CompileContractCheck(Compiler *c, Node *cond, const char *err_msg, int line) {
    Node *err_expr = NodeNew(NSTR, line);
    err_expr->sval = strdup(err_msg);
    Node *throw_node = NodeNew(NTHROW, line);
    throw_node->throwstmt.expr = err_expr;
    
    Node *not_cond = NodeNew(NUNOP, line);
    not_cond->unop.op = strdup("!");
    not_cond->unop.operand = NodeCopy(cond);
    
    Node *then_block = NodeNew(NBLOCK, line);
    then_block->block.count = 1;
    then_block->block.stmts = malloc(sizeof(Node*));
    then_block->block.stmts[0] = throw_node;
    
    Node *if_node = NodeNew(NIF, line);
    if_node->ifn.cond = not_cond;
    if_node->ifn.then = then_block;
    if_node->ifn.els = NULL;
    
    CompEmitNode(c, if_node);
    
    NodeFree(if_node);
}

static char *ASTToSMT(Node *n) {
    if (!n) return strdup("");
    char buf[1024];
    switch (n->type) {
        case NINT:
            snprintf(buf, sizeof(buf), "%lld", (long long)n->ival);
            return strdup(buf);
        case NIDENT:
            return strdup(n->sval);
        case NUNOP: {
            char *sub = ASTToSMT(n->unop.operand);
            if (strcmp(n->unop.op, "-") == 0) {
                snprintf(buf, sizeof(buf), "(- %s)", sub);
            } else if (strcmp(n->unop.op, "!") == 0) {
                snprintf(buf, sizeof(buf), "(not %s)", sub);
            } else {
                snprintf(buf, sizeof(buf), "%s", sub);
            }
            free(sub);
            return strdup(buf);
        }
        case NBINOP: {
            char *l = ASTToSMT(n->binop.left);
            char *r = ASTToSMT(n->binop.right);
            const char *op = n->binop.op;
            const char *smt_op = op;
            if (strcmp(op, "==") == 0) smt_op = "=";
            else if (strcmp(op, "!=") == 0) {
                snprintf(buf, sizeof(buf), "(not (= %s %s))", l, r);
                free(l); free(r);
                return strdup(buf);
            } else if (strcmp(op, "&&") == 0) smt_op = "and";
            else if (strcmp(op, "||") == 0) smt_op = "or";
            
            snprintf(buf, sizeof(buf), "(%s %s %s)", smt_op, l, r);
            free(l); free(r);
            return strdup(buf);
        }
        case NIF: {
            char *cond = ASTToSMT(n->ifn.cond);
            char *then = ASTToSMT(n->ifn.then);
            char *els = ASTToSMT(n->ifn.els);
            snprintf(buf, sizeof(buf), "(ite %s %s %s)", cond, then, els);
            free(cond); free(then); free(els);
            return strdup(buf);
        }
        case NBLOCK: {
            if (n->block.count == 2 && n->block.stmts[0]->type == NIF && !n->block.stmts[0]->ifn.els) {
                Node *ifnode = n->block.stmts[0];
                Node *retnode = n->block.stmts[1];
                if (ifnode->ifn.then->type == NBLOCK && ifnode->ifn.then->block.count == 1 &&
                    ifnode->ifn.then->block.stmts[0]->type == NRETURN) {
                    char *cond = ASTToSMT(ifnode->ifn.cond);
                    char *then = ASTToSMT(ifnode->ifn.then->block.stmts[0]->single.expr);
                    char *els = ASTToSMT(retnode->single.expr);
                    snprintf(buf, sizeof(buf), "(ite %s %s %s)", cond, then, els);
                    free(cond); free(then); free(els);
                    return strdup(buf);
                }
            }
            if (n->block.count > 0) {
                return ASTToSMT(n->block.stmts[n->block.count - 1]);
            }
            return strdup("0");
        }
        case NRETURN:
            if (n->single.expr) return ASTToSMT(n->single.expr);
            return strdup("0");
        default:
            return strdup("0");
    }
}

static void VerifyFnContracts(Compiler *c, Node *n) {
    if (n->fn.req_count == 0 && n->fn.ens_count == 0) return;
    
    char query[8192] = "";
    int len = 0;
    
    for (int i = 0; i < n->fn.pc; i++) {
        len += snprintf(query + len, sizeof(query) - len, "(declare-const %s Int)\n", n->fn.pnames[i]);
    }
    len += snprintf(query + len, sizeof(query) - len, "(declare-const result Int)\n");
    
    for (int i = 0; i < n->fn.req_count; i++) {
        char *smt_req = ASTToSMT(n->fn.requires[i]);
        if (smt_req) {
            len += snprintf(query + len, sizeof(query) - len, "(assert %s)\n", smt_req);
            free(smt_req);
        }
    }
    
    char *smt_body = ASTToSMT(n->fn.body);
    if (smt_body && strcmp(smt_body, "0") != 0) {
        len += snprintf(query + len, sizeof(query) - len, "(assert (= result %s))\n", smt_body);
        free(smt_body);
    }
    
    if (n->fn.ens_count > 0) {
        if (n->fn.ens_count == 1) {
            char *smt_ens = ASTToSMT(n->fn.ensures[0]);
            if (smt_ens) {
                len += snprintf(query + len, sizeof(query) - len, "(assert (not %s))\n", smt_ens);
                free(smt_ens);
            }
        } else {
            len += snprintf(query + len, sizeof(query) - len, "(assert (not (and");
            for (int i = 0; i < n->fn.ens_count; i++) {
                char *smt_ens = ASTToSMT(n->fn.ensures[i]);
                if (smt_ens) {
                    len += snprintf(query + len, sizeof(query) - len, " %s", smt_ens);
                    free(smt_ens);
                }
            }
            len += snprintf(query + len, sizeof(query) - len, ")))\n");
        }
    }
    
    len += snprintf(query + len, sizeof(query) - len, "(check-sat)\n");
    
    FILE *tmp = fopen("temp_query.smt2", "w");
    if (tmp) {
        fputs(query, tmp);
        fclose(tmp);
        
#ifdef _WIN32
        FILE *z3_run = _popen("z3 temp_query.smt2 2>nul", "r");
#else
        FILE *z3_run = _popen("z3 temp_query.smt2 2>/dev/null", "r");
#endif
        if (!z3_run) {
            z3_run = _popen("z3 temp_query.smt2", "r");
        }
        if (z3_run) {
            char response[128] = "";
            if (fgets(response, sizeof(response), z3_run)) {
                char *end = response + strlen(response) - 1;
                while (end >= response && (*end == '\r' || *end == '\n' || *end == ' ')) {
                    *end = '\0';
                    end--;
                }
                if (strcmp(response, "unsat") == 0) {
                    printf("[SMT Verifier] Function '%s' contract verified successfully by Z3.\n", n->fn.name);
                } else if (strcmp(response, "sat") == 0) {
                    printf("[SMT Verifier] Warning: Function '%s' contract verification failed (Z3 returned sat, counterexample found).\n", n->fn.name);
                } else {
                    printf("[SMT Verifier] Warning: Z3 returned: %s\n", response);
                }
            } else {
                // printf("[SMT Verifier] Warning: Z3 solver not found in PATH. Static contract verification skipped.\n");
            }
            _pclose(z3_run);
        } else {
            printf("[SMT Verifier] Warning: Z3 solver execution failed. Static contract verification skipped.\n");
        }
        remove("temp_query.smt2");
    }
}

static void ChkEffects(Compiler *c, Node *n, const char *eff) {
    if (!n) return;
    switch (n->type) {
        case NCALL: {
            if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval) {
                int fid = CompResolveGlobal(c, n->call.callee->sval, n->line);
                if (fid >= 0 && fid < c->fncount && c->fns[fid] && c->fns[fid]->ast) {
                    Node *decl = c->fns[fid]->ast;
                    if (decl && decl->type == NFNDECL && decl->fn.effect && decl->fn.effect[0] != '\0') {
                        uint32_t need = EffectsParseMask(decl->fn.effect);
                        uint32_t have = EffectsParseMask(eff);
                        int ok = (need != EFF_NONE) ? ((need & ~have) == 0) : (eff && strcmp(eff, decl->fn.effect) == 0);
                        if (!ok) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "EffectError: call to effectful function '%s' requires effect '%s'", n->call.callee->sval, decl->fn.effect);
                            CompError(c, n->line, buf);
                        }
                    }
                }
            }
            for (int i = 0; i < n->call.argc; i++) {
                ChkEffects(c, n->call.args[i], eff);
            }
            break;
        }
        case NBLOCK:
        case NPROGRAM: {
            for (int i = 0; i < n->block.count; i++) {
                ChkEffects(c, n->block.stmts[i], eff);
            }
            break;
        }
        case NIF: {
            ChkEffects(c, n->ifn.cond, eff);
            ChkEffects(c, n->ifn.then, eff);
            ChkEffects(c, n->ifn.els, eff);
            break;
        }
        case NWHILE: {
            ChkEffects(c, n->whilen.cond, eff);
            ChkEffects(c, n->whilen.body, eff);
            break;
        }
        case NFOR: {
            ChkEffects(c, n->forn.init, eff);
            ChkEffects(c, n->forn.cond, eff);
            ChkEffects(c, n->forn.post, eff);
            ChkEffects(c, n->forn.body, eff);
            break;
        }
        case NRETURN:
        case NEXPRSTMT:
        case NPRINT:
        case NTHROW:
        case NYIELD:
        case NAWAIT:
        case NSPAWN:
        case NTRYPROPAGATE: {
            ChkEffects(c, n->single.expr, eff);
            break;
        }
        case NTRYCATCH: {
            ChkEffects(c, n->trycatch.tryblock, eff);
            ChkEffects(c, n->trycatch.catchblock, eff);
            ChkEffects(c, n->trycatch.finallyblock, eff);
            break;
        }
        case NMATCH: {
            ChkEffects(c, n->match.expr, eff);
            for (int i = 0; i < n->match.count; i++) {
                ChkEffects(c, n->match.patterns[i], eff);
                ChkEffects(c, n->match.bodies[i], eff);
                if (n->match.guards) ChkEffects(c, n->match.guards[i], eff);
            }
            break;
        }
        case NTUPLE: {
            for (int i = 0; i < n->tuple.count; i++) {
                ChkEffects(c, n->tuple.elems[i], eff);
            }
            break;
        }
        case NARRLIT: {
            for (int i = 0; i < n->arrlit.count; i++) {
                ChkEffects(c, n->arrlit.elems[i], eff);
            }
            break;
        }
        case NMAPLIT: {
            for (int i = 0; i < n->maplit.count; i++) {
                ChkEffects(c, n->maplit.vals[i], eff);
            }
            break;
        }
        case NMEMBER: {
            ChkEffects(c, n->member.obj, eff);
            break;
        }
        case NINDEX: {
            ChkEffects(c, n->index.arr, eff);
            ChkEffects(c, n->index.idx, eff);
            break;
        }
        case NASSIGN: {
            ChkEffects(c, n->assign.target, eff);
            ChkEffects(c, n->assign.value, eff);
            break;
        }
        case NBINOP: {
            ChkEffects(c, n->unop.operand, eff);
            ChkEffects(c, n->binop.right, eff);
            break;
        }
        case NUNOP: {
            ChkEffects(c, n->unop.operand, eff);
            break;
        }
        case NTERNARY: {
            ChkEffects(c, n->ternary.cond, eff);
            ChkEffects(c, n->ternary.tval, eff);
            ChkEffects(c, n->ternary.fval, eff);
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            ChkEffects(c, n->decl.init, eff);
            break;
        }
        default: break;
    }
}

static Node *TransformGenBody(Node *n) {
    if (!n) return NULL;
    switch (n->type) {
        case NYIELD: {
            Node *call = NodeNew(NCALL, n->line);
            call->call.callee = NodeNew(NIDENT, n->line);
            call->call.callee->sval = strdup("ChannelSend");
            call->call.argc = 2;
            call->call.args = malloc(2 * sizeof(Node*));
            call->call.isspread = calloc(2, sizeof(int));
            call->call.tc = 0;
            call->call.targs = NULL;
            
            Node *chanident = NodeNew(NIDENT, n->line);
            chanident->sval = strdup("__chan");
            call->call.args[0] = chanident;
            call->call.args[1] = TransformGenBody(n->yieldstmt.expr);
            
            n->yieldstmt.expr = NULL;
            NodeFree(n);
            return call;
        }
        case NRETURN: {
            Node *block = NodeNew(NBLOCK, n->line);
            block->block.count = 2;
            block->block.stmts = malloc(2 * sizeof(Node*));
            
            Node *closecall = NodeNew(NCALL, n->line);
            closecall->call.callee = NodeNew(NIDENT, n->line);
            closecall->call.callee->sval = strdup("ChannelClose");
            closecall->call.argc = 1;
            closecall->call.args = malloc(sizeof(Node*));
            closecall->call.isspread = calloc(1, sizeof(int));
            closecall->call.tc = 0;
            closecall->call.targs = NULL;
            Node *chanident = NodeNew(NIDENT, n->line);
            chanident->sval = strdup("__chan");
            closecall->call.args[0] = chanident;
            
            block->block.stmts[0] = closecall;
            
            Node *ret = NodeNew(NRETURN, n->line);
            ret->single.expr = NULL;
            block->block.stmts[1] = ret;
            
            if (n->single.expr) {
                NodeFree(n->single.expr);
            }
            free(n);
            return block;
        }
        case NBLOCK:
        case NPROGRAM: {
            for (int i = 0; i < n->block.count; i++) {
                n->block.stmts[i] = TransformGenBody(n->block.stmts[i]);
            }
            break;
        }
        case NIF: {
            n->ifn.cond = TransformGenBody(n->ifn.cond);
            n->ifn.then = TransformGenBody(n->ifn.then);
            n->ifn.els = TransformGenBody(n->ifn.els);
            break;
        }
        case NTERNARY: {
            n->ternary.cond = TransformGenBody(n->ternary.cond);
            n->ternary.tval = TransformGenBody(n->ternary.tval);
            n->ternary.fval = TransformGenBody(n->ternary.fval);
            break;
        }
        case NWHILE: {
            n->whilen.cond = TransformGenBody(n->whilen.cond);
            n->whilen.body = TransformGenBody(n->whilen.body);
            break;
        }
        case NFOR: {
            n->forn.init = TransformGenBody(n->forn.init);
            n->forn.cond = TransformGenBody(n->forn.cond);
            n->forn.post = TransformGenBody(n->forn.post);
            n->forn.body = TransformGenBody(n->forn.body);
            break;
        }
        case NFORIN: {
            n->forin.iter = TransformGenBody(n->forin.iter);
            n->forin.body = TransformGenBody(n->forin.body);
            break;
        }
        case NTRYCATCH: {
            n->trycatch.tryblock = TransformGenBody(n->trycatch.tryblock);
            n->trycatch.catchblock = TransformGenBody(n->trycatch.catchblock);
            n->trycatch.finallyblock = TransformGenBody(n->trycatch.finallyblock);
            break;
        }
        case NASSIGN: {
            n->assign.target = TransformGenBody(n->assign.target);
            n->assign.value = TransformGenBody(n->assign.value);
            break;
        }
        case NCALL: {
            n->call.callee = TransformGenBody(n->call.callee);
            for (int i = 0; i < n->call.argc; i++) {
                n->call.args[i] = TransformGenBody(n->call.args[i]);
            }
            break;
        }
        case NINDEX: {
            n->index.arr = TransformGenBody(n->index.arr);
            n->index.idx = TransformGenBody(n->index.idx);
            break;
        }
        case NMEMBER: {
            n->member.obj = TransformGenBody(n->member.obj);
            break;
        }
        case NARRLIT: {
            for (int i = 0; i < n->arrlit.count; i++) {
                n->arrlit.elems[i] = TransformGenBody(n->arrlit.elems[i]);
            }
            break;
        }
        case NMAPLIT: {
            for (int i = 0; i < n->maplit.count; i++) {
                n->maplit.vals[i] = TransformGenBody(n->maplit.vals[i]);
            }
            break;
        }
        case NCOALESCE: {
            n->coalesce.left = TransformGenBody(n->coalesce.left);
            n->coalesce.right = TransformGenBody(n->coalesce.right);
            break;
        }
        case NOPTCHAIN: {
            n->optchain.obj = TransformGenBody(n->optchain.obj);
            if (n->optchain.idx) {
                n->optchain.idx = TransformGenBody(n->optchain.idx);
            }
            break;
        }
        case NSTRUCTINIT: {
            if (n->structinit.spread) {
                n->structinit.spread = TransformGenBody(n->structinit.spread);
            }
            for (int i = 0; i < n->structinit.fc; i++) {
                n->structinit.fvals[i] = TransformGenBody(n->structinit.fvals[i]);
            }
            break;
        }
        case NCHAINEDCMP: {
            for (int i = 0; i < n->chainedcmp.count + 1; i++) {
                n->chainedcmp.exprs[i] = TransformGenBody(n->chainedcmp.exprs[i]);
            }
            break;
        }
        case NRANGE: {
            n->range.start = TransformGenBody(n->range.start);
            n->range.end = TransformGenBody(n->range.end);
            break;
        }
        case NSPREAD: {
            n->spread.expr = TransformGenBody(n->spread.expr);
            break;
        }
        case NEXPRSTMT: {
            n->single.expr = TransformGenBody(n->single.expr);
            break;
        }
        default: break;
    }
    return n;
}

static void DesugArgEn(Compiler *c, Node *n) {
    char helpername[256];
    snprintf(helpername, sizeof(helpername), "__gen_helper_%s", n->fn.name);
    
    Node *helperdecl = NodeNew(NFNDECL, n->line);
    helperdecl->fn.name = strdup(helpername);
    helperdecl->fn.isgen = 0;
    helperdecl->fn.isasync = 0;
    if (n->fn.ret) helperdecl->fn.ret = strdup(n->fn.ret);
    else helperdecl->fn.ret = NULL;
    
    helperdecl->fn.pc = n->fn.pc + 1;
    helperdecl->fn.pnames = malloc((n->fn.pc + 1) * sizeof(char*));
    helperdecl->fn.ptypes = malloc((n->fn.pc + 1) * sizeof(char*));
    helperdecl->fn.pdefaults = calloc(n->fn.pc + 1, sizeof(Node*));
    
    helperdecl->fn.pnames[0] = strdup("__chan");
    helperdecl->fn.ptypes[0] = strdup("any");
    for (int i = 0; i < n->fn.pc; i++) {
        helperdecl->fn.pnames[i + 1] = strdup(n->fn.pnames[i]);
        if (n->fn.ptypes[i]) helperdecl->fn.ptypes[i + 1] = strdup(n->fn.ptypes[i]);
        else helperdecl->fn.ptypes[i + 1] = strdup("any");
    }
    
    Node *helperbody = TransformGenBody(NodeCopy(n->fn.body));
    if (helperbody && helperbody->type == NBLOCK) {
        helperbody->block.count++;
        helperbody->block.stmts = realloc(helperbody->block.stmts, helperbody->block.count * sizeof(Node*));
        
        Node *closecall = NodeNew(NCALL, n->line);
        closecall->call.callee = NodeNew(NIDENT, n->line);
        closecall->call.callee->sval = strdup("ChannelClose");
        closecall->call.argc = 1;
        closecall->call.args = malloc(sizeof(Node*));
        closecall->call.isspread = calloc(1, sizeof(int));
        closecall->call.tc = 0;
        closecall->call.targs = NULL;
        Node *chanident = NodeNew(NIDENT, n->line);
        chanident->sval = strdup("__chan");
        closecall->call.args[0] = chanident;
        
        helperbody->block.stmts[helperbody->block.count - 1] = closecall;
    }
    helperdecl->fn.body = helperbody;
    
    if (CompResolveGlobal(c, helpername, 0) < 0) {
        CompNewFn(c, helpername);
    }
    CompEmitNode(c, helperdecl);
    int helper_fid = CompResolveGlobal(c, helpername, 0);
    if (helper_fid >= 0) {
        c->fns[helper_fid]->ast = NULL;
    }
    NodeFree(helperdecl);
    
    NodeFree(n->fn.body);
    n->fn.isgen = 0;
    
    Node *wrapperbody = NodeNew(NBLOCK, n->line);
    wrapperbody->block.count = 3;
    wrapperbody->block.stmts = malloc(3 * sizeof(Node*));
    
    Node *chandecl = NodeNew(NVARDECL, n->line);
    chandecl->decl.name = strdup("__chan");
    chandecl->decl.tname = strdup("any");
    chandecl->decl.isconstflag = 0;
    Node *cccall = NodeNew(NCALL, n->line);
    cccall->call.callee = NodeNew(NIDENT, n->line);
    cccall->call.callee->sval = strdup("Channel");
    cccall->call.argc = 1;
    cccall->call.args = malloc(sizeof(Node*));
    cccall->call.args[0] = NodeNew(NINT, n->line);
    cccall->call.args[0]->ival = 1;
    cccall->call.isspread = calloc(1, sizeof(int));
    cccall->call.tc = 0;
    cccall->call.targs = NULL;
    chandecl->decl.init = cccall;
    wrapperbody->block.stmts[0] = chandecl;
    
    Node *spawncall = NodeNew(NCALL, n->line);
    spawncall->call.callee = NodeNew(NIDENT, n->line);
    spawncall->call.callee->sval = strdup(helpername);
    spawncall->call.argc = n->fn.pc + 1;
    spawncall->call.args = malloc(spawncall->call.argc * sizeof(Node*));
    spawncall->call.isspread = calloc(spawncall->call.argc, sizeof(int));
    spawncall->call.tc = 0;
    spawncall->call.targs = NULL;
    
    Node *chanident = NodeNew(NIDENT, n->line);
    chanident->sval = strdup("__chan");
    spawncall->call.args[0] = chanident;
    for (int i = 0; i < n->fn.pc; i++) {
        Node *paramident = NodeNew(NIDENT, n->line);
        paramident->sval = strdup(n->fn.pnames[i]);
        spawncall->call.args[i + 1] = paramident;
    }
    
    Node *spawnstmt = NodeNew(NSPAWN, n->line);
    spawnstmt->spawnn.expr = spawncall;
    wrapperbody->block.stmts[1] = spawnstmt;
    
    Node *retstmt = NodeNew(NRETURN, n->line);
    Node *maplit = NodeNew(NMAPLIT, n->line);
    maplit->maplit.count = 2;
    maplit->maplit.keys = malloc(2 * sizeof(char*));
    maplit->maplit.keys[0] = strdup("chan");
    maplit->maplit.keys[1] = strdup("methodmissing");
    maplit->maplit.vals = malloc(2 * sizeof(Node*));
    
    Node *chanident2 = NodeNew(NIDENT, n->line);
    chanident2->sval = strdup("__chan");
    maplit->maplit.vals[0] = chanident2;
    
    Node *nextident = NodeNew(NIDENT, n->line);
    nextident->sval = strdup("__GenNext");
    maplit->maplit.vals[1] = nextident;
    
    retstmt->single.expr = maplit;
    wrapperbody->block.stmts[2] = retstmt;
    
    n->fn.body = wrapperbody;
}

static void EmitDestructureStore(Compiler *c, Node *target, int line) {
    Chunk *ch = &c->current->chunk;
    if (target->type == NIDENT) {
        int slot = CompResolveLocal(c, target->sval);
        if (slot >= 0) {
            if (c->current->locals[slot].isconst) {
                char buf[256];
                snprintf(buf, sizeof(buf), "ConstError: cannot assign to immutable variable '%s'", target->sval);
                CompError(c, line, buf);
            }
            c->current->locals[slot].ismoved = 0;
            ChunkWrite(ch, OPDUP, line);
            ChunkWrite(ch, OPSTORE, line);
            ChunkWriteU16(ch, (uint16_t)slot, line);
            ChunkWrite(ch, OPPOP, line);
        } else {
            ChunkWrite(ch, OPDUP, line);
            ChunkWrite(ch, OPSTOREGLOBAL, line);
            int gsid = AddStr(c, target->sval);
            ChunkWriteU16(ch, (uint16_t)gsid, line);
            ChunkWrite(ch, OPPOP, line);
        }
    } else if (target->type == NINDEX) {
        CompEmitExpr(c, target->index.arr);
        CompEmitExpr(c, target->index.idx);
        ChunkWrite(ch, OPARRSET, line);
        ChunkWrite(ch, OPPOP, line);
    } else if (target->type == NMEMBER) {
        CompEmitExpr(c, target->member.obj);
        int fid = AddStr(c, target->member.field);
        ChunkWrite(ch, OPSETFIELD, line);
        ChunkWriteU16(ch, (uint16_t)fid, line);
        ChunkWrite(ch, OPPOP, line);
    } else if (target->type == NARRLIT) {
        char tmpvar[64];
        snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
        int tmpslot = CompAddLocal(c, tmpvar, 0);
        strcpy(c->current->locals[tmpslot].typename, "any");
        ChunkWrite(ch, OPSTORE, line);
        ChunkWriteU16(ch, (uint16_t)tmpslot, line);
        for (int i = 0; i < target->arrlit.count; i++) {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, line);
            ChunkWrite(ch, OPPUSHINT, line);
            ChunkWriteI64(ch, i, line);
            ChunkWrite(ch, OPARRGET, line);
            EmitDestructureStore(c, target->arrlit.elems[i], line);
        }
    } else if (target->type == NMAPLIT) {
        char tmpvar[64];
        snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
        int tmpslot = CompAddLocal(c, tmpvar, 0);
        strcpy(c->current->locals[tmpslot].typename, "any");
        ChunkWrite(ch, OPSTORE, line);
        ChunkWriteU16(ch, (uint16_t)tmpslot, line);
        for (int i = 0; i < target->maplit.count; i++) {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, line);
            int fid = AddStr(c, target->maplit.keys[i]);
            ChunkWrite(ch, OPGETFIELD, line);
            ChunkWriteU16(ch, (uint16_t)fid, line);
            EmitDestructureStore(c, target->maplit.vals[i], line);
        }
    }
}

// Aks bytecode compiler
// walk AST and spit out bytecodes

// chunk helpers
void ChunkWrite(Chunk *ch, uint8_t byte, int line) {
    if(ch->count==ch->cap){
        ch->cap=ch->cap?ch->cap*2:64;
        ch->code=realloc(ch->code,ch->cap);
        ch->lines=realloc(ch->lines,ch->cap*sizeof(int));
    }
    ch->lines[ch->count]=line;
    ch->code[ch->count++]=byte;
}

void ChunkWriteU16(Chunk *ch, uint16_t v, int line) {
    ChunkWrite(ch,(uint8_t)(v>>8),line);
    ChunkWrite(ch,(uint8_t)(v&0xFF),line);
}

void ChunkWriteI32(Chunk *ch, int32_t v, int line) {
    ChunkWrite(ch,(uint8_t)((v>>24)&0xFF),line);
    ChunkWrite(ch,(uint8_t)((v>>16)&0xFF),line);
    ChunkWrite(ch,(uint8_t)((v>>8)&0xFF),line);
    ChunkWrite(ch,(uint8_t)(v&0xFF),line);
}

void ChunkWriteI64(Chunk *ch, int64_t v, int line) {
    for(int i=56;i>=0;i-=8)
        ChunkWrite(ch,(uint8_t)((v>>i)&0xFF),line);
}

void ChunkWriteF64(Chunk *ch, double v, int line) {
    uint64_t bits; memcpy(&bits,&v,8);
    for(int i=56;i>=0;i-=8)
        ChunkWrite(ch,(uint8_t)((bits>>i)&0xFF),line);
}

int ChunkEmitJump(Chunk *ch, uint8_t op, int line) {
    ChunkWrite(ch,op,line);
    // placeholder 4-byte offset
    int offset=ch->count;
    ChunkWriteI32(ch,0,line);
    return offset;
}

void ChunkPatchJump(Chunk *ch, int offset) {
    int32_t jump=(int32_t)(ch->count - offset - 4);
    ch->code[offset  ]=(uint8_t)((jump>>24)&0xFF);
    ch->code[offset+1]=(uint8_t)((jump>>16)&0xFF);
    ch->code[offset+2]=(uint8_t)((jump>>8)&0xFF);
    ch->code[offset+3]=(uint8_t)(jump&0xFF);
}

int CompLevenshteinDistance(const char *s1, const char *s2) {
    if (!s1 || !s2) return 999;
    int len1 = (int)strlen(s1);
    int len2 = (int)strlen(s2);
    if (len1 == 0) return len2;
    if (len2 == 0) return len1;
    if (abs(len1 - len2) > 3) return 999;

    int v0[128];
    int v1[128];
    if (len2 >= 127) return 999;

    for (int i = 0; i <= len2; i++) v0[i] = i;

    for (int i = 0; i < len1; i++) {
        v1[0] = i + 1;
        for (int j = 0; j < len2; j++) {
            int cost = (s1[i] == s2[j]) ? 0 : 1;
            int del = v0[j + 1] + 1;
            int ins = v1[j] + 1;
            int sub = v0[j] + cost;
            int min = del < ins ? del : ins;
            if (sub < min) min = sub;
            v1[j + 1] = min;
        }
        for (int j = 0; j <= len2; j++) v0[j] = v1[j];
    }
    return v0[len2];
}

const char *CompSuggestFunction(Compiler *c, const char *name) {
    if (!c || !name) return NULL;
    const char *best = NULL;
    int best_dist = 999;
    for (int i = 0; i < c->fncount; i++) {
        if (!c->fns[i] || !c->fns[i]->name[0]) continue;
        if (strcmp(c->fns[i]->name, name) == 0) continue;
        int d = CompLevenshteinDistance(name, c->fns[i]->name);
        if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
            best_dist = d;
            best = c->fns[i]->name;
        }
    }
    return best;
}

const char *CompSuggestLocal(Compiler *c, const char *name) {
    if (!c || !c->current || !name) return NULL;
    const char *best = NULL;
    int best_dist = 999;
    for (int i = 0; i < c->current->localcount; i++) {
        if (!c->current->locals[i].name[0]) continue;
        if (strcmp(c->current->locals[i].name, name) == 0) continue;
        int d = CompLevenshteinDistance(name, c->current->locals[i].name);
        if (d > 0 && d < best_dist && d <= (strlen(name) > 3 ? 2 : 1)) {
            best_dist = d;
            best = c->current->locals[i].name;
        }
    }
    return best;
}

// compiler helpers
void CompError(Compiler *c, int line, const char *msg) {
    if (c->trydepth > 0) {
        if (!c->is_type_checking_pass && c->current) {
            Chunk *ch = &c->current->chunk;
            int id = AddStr(c, msg);
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)id, line);
            ChunkWrite(ch, OPTHROW, line);
        }
        return;
    }
    if (c->error_count < 50) {
        if (c->currentfilepath[0] != '\0') {
            fprintf(stderr, "Compiler error in '%s' on line %d: %s\n", c->currentfilepath, line, msg);
            if (line > 0) {
                FILE *f = fopen(c->currentfilepath, "r");
                if (f) {
                    char linebuf[512];
                    int cur_line = 1;
                    while (fgets(linebuf, sizeof(linebuf), f)) {
                        if (cur_line == line) {
                            size_t l = strlen(linebuf);
                            while (l > 0 && (linebuf[l - 1] == '\r' || linebuf[l - 1] == '\n')) {
                                linebuf[--l] = '\0';
                            }
                            fprintf(stderr, "  %4d | %s\n", line, linebuf);
                            fprintf(stderr, "       | ^~~~\n");
                            break;
                        }
                        cur_line++;
                    }
                    fclose(f);
                }
            }
        } else {
            fprintf(stderr,"Compiler error on line %d: %s\n",line,msg);
        }
    } else if (c->error_count == 50) {
        fprintf(stderr,"... (further compiler errors suppressed)\n");
    }
    c->error_count++;
    c->haderror=1;
}

static uint32_t StrPoolHash(const char *str) {
    uint32_t hash = 0x811c9dc5;
    while (*str) {
        hash ^= (uint8_t)*str++;
        hash *= 0x01000193;
    }
    return hash;
}

int AddStr(Compiler *c, const char *s) {
    if (!s) s = "";
    uint32_t h = StrPoolHash(s) % STRPOOL_BUCKETS;
    for (StrPoolEntry *e = c->str_hash[h]; e; e = e->next) {
        if (strcmp(e->str, s) == 0) {
            return e->idx;
        }
    }
    if (c->strcount == c->strcap) {
        c->strcap = c->strcap ? c->strcap * 2 : 16;
        c->strpool = realloc(c->strpool, c->strcap * sizeof(char*));
    }
    int idx = c->strcount++;
    c->strpool[idx] = strdup(s);

    StrPoolEntry *e = malloc(sizeof(StrPoolEntry));
    e->str = c->strpool[idx];
    e->idx = idx;
    e->next = c->str_hash[h];
    c->str_hash[h] = e;

    return idx;
}

int CompAddLocal(Compiler *c, const char *name, int isconst) {
    FnProto *fn=c->current;
    if(fn->localcount>=MAXLOCALS){ CompError(c,0,"Too many locals"); return -1; }
    Local *l=&fn->locals[fn->localcount];
    memset(l, 0, sizeof(Local));
    strncpy(l->name,name,127);
    l->slot=fn->localcount;
    l->depth=fn->scopedepth;
    l->isconst=isconst;
    return fn->localcount++;
}

int CompResolveLocal(Compiler *c, const char *name) {
    FnProto *fn=c->current;
    if (!fn) return -1;
    for(int i=fn->localcount-1;i>=0;i--)
        if(!strcmp(fn->locals[i].name,name)) return fn->locals[i].slot;
    return -1;
}

char *CompReplAceTypeParam(const char *src, const char *param, const char *arg) {
    size_t paramlen = strlen(param);
    size_t arglen = strlen(arg);
    size_t srclen = strlen(src);
    size_t cap = srclen * 2 + arglen + 16;
    char *dest = malloc(cap);
    size_t d = 0;
    
    size_t i = 0;
    while (i < srclen) {
        if (strncmp(src + i, param, paramlen) == 0) {
            int leftboundary = (i == 0 || (!isalnum((unsigned char)src[i-1]) && src[i-1] != '_'));
            int rightboundary = (src[i + paramlen] == '\0' || (!isalnum((unsigned char)src[i + paramlen]) && src[i + paramlen] != '_'));
            if (leftboundary && rightboundary) {
                if (d + arglen >= cap) {
                    cap = cap * 2 + arglen;
                    dest = realloc(dest, cap);
                }
                memcpy(dest + d, arg, arglen);
                d += arglen;
                i += paramlen;
                continue;
            }
        }
        if (d + 1 >= cap) {
            cap *= 2;
            dest = realloc(dest, cap);
        }
        dest[d++] = src[i++];
    }
    dest[d] = '\0';
    return dest;
}

static void SubstituteTypes(char **typeptr, char **tparams, int tpc, char **targs, int tc) {
    if (!typeptr || !*typeptr) return;
    for (int k = 0; k < tpc && k < tc; k++) {
        char *replaced = CompReplAceTypeParam(*typeptr, tparams[k], targs[k]);
        free(*typeptr);
        *typeptr = replaced;
    }
}

/* Module System Helpers */

/* Register a symbol with visibility info */
int CompResolveGlobal(Compiler *c, const char *name, int line) {
    if (!name) return -1;
    /* Follow alias chain transitively (max 16 hops to prevent cycles) */
    const char *resolved_name = name;
    for (int hop = 0; hop < 16; hop++) {
        const char *next = CompResolveAlias(c, resolved_name);
        if (!next || strcmp(next, resolved_name) == 0) break;
        resolved_name = next;
    }
    for (int i = 0; i < c->fncount; i++) {
        if (c->fns[i] && strcmp(c->fns[i]->name, resolved_name) == 0) {
            /* Lazy stub: compile the module on first reference */
            if (c->fns[i]->is_lazy_stub) {
                CompLoadLazyModule(c, c->fns[i]->file_name);
            }
            if (line > 0) CompCheckSymbolVisibility(c, resolved_name, line);
            return i;
        }
    }
    if (strstr(resolved_name, "::")) {
        char dot_name[256];
        size_t len = strlen(resolved_name);
        if (len < sizeof(dot_name)) {
            char *d = dot_name;
            for (size_t s = 0; s < len; s++) {
                if (resolved_name[s] == ':' && s + 1 < len && resolved_name[s+1] == ':') {
                    *d++ = '.';
                    s++;
                } else {
                    *d++ = resolved_name[s];
                }
            }
            *d = '\0';
            for (int i = 0; i < c->fncount; i++) {
                if (c->fns[i] && strcmp(c->fns[i]->name, dot_name) == 0) {
                    if (c->fns[i]->is_lazy_stub) {
                        CompLoadLazyModule(c, c->fns[i]->file_name);
                    }
                    if (line > 0) CompCheckSymbolVisibility(c, dot_name, line);
                    return i;
                }
            }
        }
    }
    return -1;
}

static int ResolveDropFn(Compiler *c, const char *typename) {
    if (!typename || !typename[0]) return -1;
    char dropname[256];
    snprintf(dropname, sizeof(dropname), "%s.drop", typename);
    int fnid = CompResolveGlobal(c, dropname, 0);
    if (fnid >= 0) return fnid;
    snprintf(dropname, sizeof(dropname), "%s.Drop", typename);
    return CompResolveGlobal(c, dropname, 0);
}

FnProto *CompNewFn(Compiler *c, const char *name) {
    if(c->fncount>=MAXFNS){ CompError(c,0,"Too many functions"); return NULL; }
    FnProto *fn=calloc(1,sizeof(FnProto));
    strncpy(fn->name,name,127);
    strncpy(fn->file_name, c->currentfilepath, sizeof(fn->file_name) - 1);
    fn->file_name[sizeof(fn->file_name) - 1] = '\0';
    fn->id=c->fncount;
    c->fns[c->fncount++]=fn;
    return fn;
}

const char *CompGetPayLoadType(Compiler *c, const char *type) {
    if (type && (strncmp(type, "Result<", 7) == 0 || strncmp(type, "Option<", 7) == 0)) {
        const char *start = strchr(type, '<');
        if (start) {
            start++;
            const char *comma = strchr(start, ',');
            const char *gt = strchr(start, '>');
            const char *end = (comma && comma < gt) ? comma : gt;
            if (end) {
                size_t len = end - start;
                char *buf = malloc(len + 1);
                strncpy(buf, start, len);
                buf[len] = '\0';
                int sid = AddStr(c, buf);
                free(buf);
                return c->strpool[sid];
            }
        }
    }
    return "any";
}

static void ChkStaticRecUrsion(Compiler *c, Node *node, const char *fnname, int incond) {
    if (!node) return;
    switch (node->type) {
        case NCALL:
            if (node->call.callee->type == NIDENT && strcmp(node->call.callee->sval, fnname) == 0) {
                if (!incond) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "StaticInfiniteRecursionError: unconditional recursive call to '%s' will result in stack overflow.", fnname);
                    CompError(c, node->line, buf);
                }
            }
            for (int i = 0; i < node->call.argc; i++) {
                ChkStaticRecUrsion(c, node->call.args[i], fnname, incond);
            }
            break;
        case NIF:
            ChkStaticRecUrsion(c, node->ifn.cond, fnname, incond);
            ChkStaticRecUrsion(c, node->ifn.then, fnname, 1);
            ChkStaticRecUrsion(c, node->ifn.els, fnname, 1);
            break;
        case NTERNARY:
            ChkStaticRecUrsion(c, node->ternary.cond, fnname, incond);
            ChkStaticRecUrsion(c, node->ternary.tval, fnname, 1);
            ChkStaticRecUrsion(c, node->ternary.fval, fnname, 1);
            break;
        case NWHILE:
            ChkStaticRecUrsion(c, node->whilen.cond, fnname, incond);
            ChkStaticRecUrsion(c, node->whilen.body, fnname, 1);
            break;
        case NFOR:
            if (node->forn.init) ChkStaticRecUrsion(c, node->forn.init, fnname, incond);
            if (node->forn.cond) ChkStaticRecUrsion(c, node->forn.cond, fnname, incond);
            if (node->forn.post) ChkStaticRecUrsion(c, node->forn.post, fnname, incond);
            ChkStaticRecUrsion(c, node->forn.body, fnname, 1);
            break;
        case NBLOCK:
        case NPROGRAM:
            for (int i = 0; i < node->block.count; i++) {
                ChkStaticRecUrsion(c, node->block.stmts[i], fnname, incond);
            }
            break;
        case NTRYCATCH:
            ChkStaticRecUrsion(c, node->trycatch.tryblock, fnname, 1);
            ChkStaticRecUrsion(c, node->trycatch.catchblock, fnname, 1);
            if (node->trycatch.finallyblock) ChkStaticRecUrsion(c, node->trycatch.finallyblock, fnname, 1);
            break;
        case NVARDECL:
        case NCONSTDECL:
            if (node->decl.init) ChkStaticRecUrsion(c, node->decl.init, fnname, incond);
            break;
        case NASSIGN:
            ChkStaticRecUrsion(c, node->assign.value, fnname, incond);
            break;
        case NRETURN:
            if (node->single.expr) ChkStaticRecUrsion(c, node->single.expr, fnname, incond);
            break;
        case NPRINT:
        case NEXPRSTMT:
            if (node->single.expr) ChkStaticRecUrsion(c, node->single.expr, fnname, incond);
            break;
        default:
            break;
    }
}

static void TypeSubstitute(Node *n, char **tparams, char **targs, int tc) {
    if (!n) return;
    if (n->type == NFNDECL) {
        if (n->fn.ret) {
            for (int j = 0; j < tc; j++) {
                if (strcmp(n->fn.ret, tparams[j]) == 0) {
                    free(n->fn.ret);
                    n->fn.ret = strdup(targs[j]);
                    break;
                }
            }
        }
        for (int i = 0; i < n->fn.pc; i++) {
            if (n->fn.ptypes && n->fn.ptypes[i]) {
                for (int j = 0; j < tc; j++) {
                    if (strcmp(n->fn.ptypes[i], tparams[j]) == 0) {
                        free(n->fn.ptypes[i]);
                        n->fn.ptypes[i] = strdup(targs[j]);
                        break;
                    }
                }
            }
        }
        TypeSubstitute(n->fn.body, tparams, targs, tc);
    } else if (n->type == NVARDECL || n->type == NCONSTDECL) {
        if (n->decl.tname) {
            for (int j = 0; j < tc; j++) {
                if (strcmp(n->decl.tname, tparams[j]) == 0) {
                    free(n->decl.tname);
                    n->decl.tname = strdup(targs[j]);
                    break;
                }
            }
        }
        TypeSubstitute(n->decl.init, tparams, targs, tc);
        TypeSubstitute(n->decl.isconst, tparams, targs, tc);
    } else {
        switch (n->type) {
            case NBINOP:
                TypeSubstitute(n->binop.left, tparams, targs, tc);
                TypeSubstitute(n->binop.right, tparams, targs, tc);
                break;
            case NUNOP:
                TypeSubstitute(n->unop.operand, tparams, targs, tc);
                break;
            case NBLOCK: case NPROGRAM:
                for (int i = 0; i < n->block.count; i++) {
                    TypeSubstitute(n->block.stmts[i], tparams, targs, tc);
                }
                break;
            case NIF:
                TypeSubstitute(n->ifn.cond, tparams, targs, tc);
                TypeSubstitute(n->ifn.then, tparams, targs, tc);
                TypeSubstitute(n->ifn.els, tparams, targs, tc);
                break;
            case NWHILE:
                TypeSubstitute(n->whilen.cond, tparams, targs, tc);
                TypeSubstitute(n->whilen.body, tparams, targs, tc);
                break;
            case NFOR:
                TypeSubstitute(n->forn.init, tparams, targs, tc);
                TypeSubstitute(n->forn.cond, tparams, targs, tc);
                TypeSubstitute(n->forn.post, tparams, targs, tc);
                TypeSubstitute(n->forn.body, tparams, targs, tc);
                break;
            case NFORIN:
                TypeSubstitute(n->forin.iter, tparams, targs, tc);
                TypeSubstitute(n->forin.body, tparams, targs, tc);
                break;
            case NRETURN: case NPRINT: case NEXPRSTMT: case NIMPORT:
                TypeSubstitute(n->single.expr, tparams, targs, tc);
                break;
            case NTRYCATCH:
                TypeSubstitute(n->trycatch.tryblock, tparams, targs, tc);
                TypeSubstitute(n->trycatch.catchblock, tparams, targs, tc);
                TypeSubstitute(n->trycatch.finallyblock, tparams, targs, tc);
                break;
            case NTHROW:
                TypeSubstitute(n->throwstmt.expr, tparams, targs, tc);
                break;
            case NCOALESCE:
                TypeSubstitute(n->coalesce.left, tparams, targs, tc);
                TypeSubstitute(n->coalesce.right, tparams, targs, tc);
                break;
            case NOPTCHAIN:
                TypeSubstitute(n->optchain.obj, tparams, targs, tc);
                TypeSubstitute(n->optchain.idx, tparams, targs, tc);
                break;
            case NSTRUCTINIT:
                TypeSubstitute(n->structinit.spread, tparams, targs, tc);
                for (int i = 0; i < n->structinit.fc; i++) {
                    TypeSubstitute(n->structinit.fvals[i], tparams, targs, tc);
                }
                break;
            case NCHAINEDCMP:
                for (int i = 0; i < n->chainedcmp.count + 1; i++) {
                    TypeSubstitute(n->chainedcmp.exprs[i], tparams, targs, tc);
                }
                break;
            case NRANGE:
                TypeSubstitute(n->range.start, tparams, targs, tc);
                TypeSubstitute(n->range.end, tparams, targs, tc);
                break;
            case NASSIGN:
                TypeSubstitute(n->assign.target, tparams, targs, tc);
                TypeSubstitute(n->assign.value, tparams, targs, tc);
                break;
            case NCALL:
            case NMACROCALL:
            case NTEMPLATECALL:
                TypeSubstitute(n->call.callee, tparams, targs, tc);
                for (int i = 0; i < n->call.argc; i++) {
                    TypeSubstitute(n->call.args[i], tparams, targs, tc);
                }
                break;
            case NINDEX:
                TypeSubstitute(n->index.arr, tparams, targs, tc);
                TypeSubstitute(n->index.idx, tparams, targs, tc);
                break;
            case NMEMBER:
                TypeSubstitute(n->member.obj, tparams, targs, tc);
                break;
            case NARRLIT:
                for (int i = 0; i < n->arrlit.count; i++) {
                    TypeSubstitute(n->arrlit.elems[i], tparams, targs, tc);
                }
                break;
            case NMAPLIT:
                for (int i = 0; i < n->maplit.count; i++) {
                    TypeSubstitute(n->maplit.vals[i], tparams, targs, tc);
                }
                break;
            case NINC: case NDEC:
                TypeSubstitute(n->incdec.expr, tparams, targs, tc);
                break;
            case NAWAIT:
                TypeSubstitute(n->awaitn.expr, tparams, targs, tc);
                break;
            case NSPAWN:
                TypeSubstitute(n->spawnn.expr, tparams, targs, tc);
                break;
            case NYIELD:
                TypeSubstitute(n->yieldstmt.expr, tparams, targs, tc);
                break;
            case NSPREAD:
                TypeSubstitute(n->spread.expr, tparams, targs, tc);
                break;
            case NDESTRUCTARR:
                TypeSubstitute(n->destructarr.value, tparams, targs, tc);
                break;
            case NDESTRUCTOBJ:
                TypeSubstitute(n->destructobj.value, tparams, targs, tc);
                break;
            case NMULTIRETURN:
                for (int i = 0; i < n->multiret.count; i++) {
                    TypeSubstitute(n->multiret.exprs[i], tparams, targs, tc);
                }
                break;
            default: break;
        }
    }
}

// forward decls
void CompEmitNode(Compiler *c, Node *n);
void CompEmitExpr(Compiler *c, Node *n);

static void EmitStructTraitMetadata(Compiler *c, int tmpslot, CompilerStruct *s, int line) {
    if (!c || !s || tmpslot < 0) return;
    Chunk *ch = &c->current->chunk;
    if (s->ic > 0) {
        for (int i = 0; i < s->ic; i++) {
            int sid = AddStr(c, s->interfaces[i]);
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)sid, line);
        }
        ChunkWrite(ch, OPNEWARR, line);
        ChunkWriteU16(ch, (uint16_t)s->ic, line);

        ChunkWrite(ch, OPLOAD, line);
        ChunkWriteU16(ch, (uint16_t)tmpslot, line);

        int fid = AddStr(c, "$interfaces");
        ChunkWrite(ch, OPSETFIELD, line);
        ChunkWriteU16(ch, (uint16_t)fid, line);
        ChunkWrite(ch, OPPOP, line);

        for (int i = 0; i < s->ic; i++) {
            const char *tname = s->interfaces[i];
            int intfidx = -1;
            for (int k = 0; k < c->interfacecount; k++) {
                if (strcmp(c->interfaces[k].name, tname) == 0) {
                    intfidx = k;
                    break;
                }
            }
            if (intfidx < 0) continue;
            CompilerInterface *inf = &c->interfaces[intfidx];
            char vttype[160];
            snprintf(vttype, sizeof(vttype), "$vtable_%s", tname);
            int vtid = AddStr(c, vttype);
            ChunkWrite(ch, OPNEWSTRUCT, line);
            ChunkWriteU16(ch, (uint16_t)vtid, line);
            int vtslot = CompResolveLocal(c, "__vtable_tmp");
            if (vtslot < 0) vtslot = CompAddLocal(c, "__vtable_tmp", 0);
            ChunkWrite(ch, OPSTORE, line);
            ChunkWriteU16(ch, (uint16_t)vtslot, line);

            for (int m = 0; m < inf->count; m++) {
                char fnfull[256];
                snprintf(fnfull, sizeof(fnfull), "%s.%s", s->name, inf->fnames[m]);
                int mfnid = CompResolveGlobal(c, fnfull, 0);
                if (mfnid >= 0) {
                    ChunkWrite(ch, OPPUSHFN, line);
                    ChunkWriteU16(ch, (uint16_t)mfnid, line);
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)vtslot, line);
                    int mfid = AddStr(c, inf->fnames[m]);
                    ChunkWrite(ch, OPSETFIELD, line);
                    ChunkWriteU16(ch, (uint16_t)mfid, line);
                    ChunkWrite(ch, OPPOP, line);
                }
            }
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)vtslot, line);
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, line);
            int vtfid = AddStr(c, vttype);
            ChunkWrite(ch, OPSETFIELD, line);
            ChunkWriteU16(ch, (uint16_t)vtfid, line);
            ChunkWrite(ch, OPPOP, line);
        }
    }

    for (int j = 0; j < s->fc; j++) {
        char defaultfnname[256];
        snprintf(defaultfnname, sizeof(defaultfnname), "%s.%s", s->name, s->fnames[j]);
        int fnid = CompResolveGlobal(c, defaultfnname, 0);
        if (fnid >= 0) {
            ChunkWrite(ch, OPPUSHFN, line);
            ChunkWriteU16(ch, (uint16_t)fnid, line);

            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, line);

            int fid = AddStr(c, s->fnames[j]);
            ChunkWrite(ch, OPSETFIELD, line);
            ChunkWriteU16(ch, (uint16_t)fid, line);
            ChunkWrite(ch, OPPOP, line);
        }
    }
}

void CompEmitExpr(Compiler *c, Node *n) {
    if(!n) return;
    Chunk *ch=&c->current->chunk;
    switch(n->type){
        case NINT:
            ChunkWrite(ch,OPPUSHINT,n->line);
            ChunkWriteI64(ch,n->ival,n->line);
            break;
        case NFLOAT:
            ChunkWrite(ch,OPPUSHFLOAT,n->line);
            ChunkWriteF64(ch,n->fval,n->line);
            break;
        case NSTR: {
            int sid=AddStr(c,n->sval);
            ChunkWrite(ch,OPPUSHSTR,n->line);
            ChunkWriteU16(ch,(uint16_t)sid,n->line);
            break;
        }
        case NBOOL:
            ChunkWrite(ch,OPPUSHBOOL,n->line);
            ChunkWrite(ch,strcmp(n->sval,"true")==0?1:0,n->line);
            break;
        case NNULL:
            ChunkWrite(ch,OPPUSHNULL,n->line);
            break;
        case NINPUT: {
            uint16_t flags = 0;
            if (n->single.expr) {
                CompEmitExpr(c, n->single.expr);
                flags |= 1;
            }
            ChunkWrite(ch, OPINPUTSTR, n->line);
            ChunkWriteU16(ch, flags, n->line);
            break;
        }
        case NCAST: {
            CompEmitExpr(c, n->cast.expr);
            if (!n->cast.targettype || strcmp(n->cast.targettype, "int") == 0) {
                ChunkWrite(ch, OPCASTINT, n->line);
            } else if (strcmp(n->cast.targettype, "float") == 0) {
                ChunkWrite(ch, OPCASTFLOAT, n->line);
            } else if (strcmp(n->cast.targettype, "bool") == 0) {
                ChunkWrite(ch, OPCASTBOOL, n->line);
            } else if (strcmp(n->cast.targettype, "string") == 0 || strcmp(n->cast.targettype, "str") == 0) {
                ChunkWrite(ch, OPCASTSTR, n->line);
            } else if (strncmp(n->cast.targettype, "dyn", 3) == 0 ||
                       (n->cast.targettype[0] >= 'A' && n->cast.targettype[0] <= 'Z') ||
                       strcmp(n->cast.targettype, "any") == 0) {
                // Trait object / interface / struct upcast: keep object on stack
            } else {
                ChunkWrite(ch, OPCASTINT, n->line);
            }
            break;
        }
        case NREF:
        case NMUTREF: {
            Node *operand = n->refnode.expr;
            if (operand && operand->type == NIDENT) {
                int slot = CompResolveLocal(c, operand->sval);
                if (slot >= 0) {
                    ChunkWrite(ch, OPPUSHREF, n->line);
                    ChunkWriteU16(ch, (uint16_t)slot, n->line);
                } else {
                    CompEmitExpr(c, operand);
                }
            } else {
                CompEmitExpr(c, operand);
            }
            break;
        }
        case NIDENT: {
            int slot=CompResolveLocal(c,n->sval);
            if(slot>=0){
                if (c->borrow_checker_enabled && c->current->locals[slot].ismoved) {
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->sval);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);
                    const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                    if (srcfile[0] != '\0' && n->line > 0) {
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->sval), "value used here after move", 1);
                    }
                    DiagnosticSetNote(&diag, "value was moved because it does not implement the `Copy` trait");
                    DiagnosticSetHelp(&diag, "consider cloning the value or borrowing it with `&` instead of transferring ownership");
                    DiagnosticEmit(&diag);

                    char buf[256];
                    snprintf(buf, sizeof(buf), "UseOfMovedValueError: use of moved value '%s'", n->sval);
                    CompError(c, n->line, buf);
                }
                ChunkWrite(ch,OPLOAD,n->line);
                ChunkWriteU16(ch,(uint16_t)slot,n->line);
            } else if (strcmp(n->sval, "None") == 0) {
                int none_fnid = CompResolveGlobal(c, "Option.None", n->line);
                if (none_fnid >= 0 && c->fns[none_fnid]->paramcount == 0) {
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)none_fnid, n->line);
                    ChunkWrite(ch, 0, n->line);
                } else {
                    ChunkWrite(ch,OPLOADGLOBAL,n->line);
                    int gsid=AddStr(c,n->sval);
                    ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                }
            } else {
                int fnid = CompResolveGlobal(c, n->sval, n->line);
                if (fnid >= 0) {
                    if (c->fns[fnid]->paramcount == 0 && (strstr(n->sval, "::") || strchr(n->sval, '.'))) {
                        ChunkWrite(ch, OPCALL, n->line);
                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                        ChunkWrite(ch, 0, n->line);
                    } else {
                        ChunkWrite(ch, OPPUSHFN, n->line);
                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                    }
                } else {
                    const char *sep = strstr(n->sval, "::");
                    if (!sep) sep = strchr(n->sval, '.');
                    int is_enum_val = 0;
                    if (sep) {
                        char pre[128];
                        size_t plen = (size_t)(sep - n->sval);
                        if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                        strncpy(pre, n->sval, plen);
                        pre[plen] = '\0';
                        const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                        for (int i = 0; i < c->enumcount; i++) {
                            if (strcmp(c->enums[i].name, pre) == 0 && !c->enums[i].isadt) {
                                for (int m = 0; m < c->enums[i].count; m++) {
                                    if (strcmp(c->enums[i].members[m], post) == 0) {
                                        int64_t val = c->enums[i].values[m];
                                        ChunkWrite(ch, OPPUSHINT, n->line);
                                        ChunkWriteI64(ch, val, n->line);
                                        is_enum_val = 1;
                                        break;
                                    }
                                }
                                if (is_enum_val) break;
                            }
                        }
                    }
                    if (is_enum_val) {
                        break;
                    }
                    int is_const_folded = 0;
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], n->sval) == 0 && c->const_vals[gi].kind != 0) {
                            switch (c->const_vals[gi].kind) {
                                case 1: // int
                                    ChunkWrite(ch, OPPUSHINT, n->line);
                                    ChunkWriteI64(ch, c->const_vals[gi].ival, n->line);
                                    is_const_folded = 1;
                                    break;
                                case 2: // float
                                    ChunkWrite(ch, OPPUSHFLOAT, n->line);
                                    ChunkWriteF64(ch, c->const_vals[gi].fval, n->line);
                                    is_const_folded = 1;
                                    break;
                                case 3: { // str
                                    int sid = AddStr(c, c->const_vals[gi].sval);
                                    ChunkWrite(ch, OPPUSHSTR, n->line);
                                    ChunkWriteU16(ch, (uint16_t)sid, n->line);
                                    is_const_folded = 1;
                                    break;
                                }
                                case 4: // bool
                                    ChunkWrite(ch, OPPUSHBOOL, n->line);
                                    ChunkWrite(ch, c->const_vals[gi].ival ? 1 : 0, n->line);
                                    is_const_folded = 1;
                                    break;
                                case 5: // null
                                    ChunkWrite(ch, OPPUSHNULL, n->line);
                                    is_const_folded = 1;
                                    break;
                                default:
                                    break;
                            }
                            if (is_const_folded) break;
                        }
                    }
                    if (!is_const_folded) {
                        // resolve as global variable
                        ChunkWrite(ch,OPLOADGLOBAL,n->line);
                        int gsid=AddStr(c,n->sval);
                        ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                    }
                }
            }
            break;
        }
        case NBINOP: {
            const char *op=n->binop.op;
            if (op && !strcmp(op, "as")) {
                CompEmitExpr(c, n->binop.left);
                const char *tt = "int";
                if (n->binop.right && n->binop.right->sval) {
                    tt = n->binop.right->sval;
                }
                if (!strcmp(tt, "int")) ChunkWrite(ch, OPCASTINT, n->line);
                else if (!strcmp(tt, "float")) ChunkWrite(ch, OPCASTFLOAT, n->line);
                else if (!strcmp(tt, "bool")) ChunkWrite(ch, OPCASTBOOL, n->line);
                else if (!strcmp(tt, "string") || !strcmp(tt, "str")) ChunkWrite(ch, OPCASTSTR, n->line);
                else ChunkWrite(ch, OPCASTINT, n->line);
                break;
            }
            CompEmitExpr(c,n->binop.left);
            CompEmitExpr(c,n->binop.right);
            if(!strcmp(op,"+"))  ChunkWrite(ch,OPADD,n->line);
            else if(!strcmp(op,"-"))  ChunkWrite(ch,OPSUB,n->line);
            else if(!strcmp(op,"*"))  ChunkWrite(ch,OPMUL,n->line);
            else if(!strcmp(op,"/"))  ChunkWrite(ch,OPDIV,n->line);
            else if(!strcmp(op,"%"))  ChunkWrite(ch,OPMOD,n->line);
            else if(!strcmp(op,"==")) ChunkWrite(ch,OPEQ,n->line);
            else if(!strcmp(op,"!=")) ChunkWrite(ch,OPNEQ,n->line);
            else if(!strcmp(op,"<"))  ChunkWrite(ch,OPLT,n->line);
            else if(!strcmp(op,">"))  ChunkWrite(ch,OPGT,n->line);
            else if(!strcmp(op,"<=")) ChunkWrite(ch,OPLTE,n->line);
            else if(!strcmp(op,">=")) ChunkWrite(ch,OPGTE,n->line);
            else if(!strcmp(op,"&&")) ChunkWrite(ch,OPAND,n->line);
            else if(!strcmp(op,"||")) ChunkWrite(ch,OPOR,n->line);
            else if(!strcmp(op,"<<")) ChunkWrite(ch,OPSHL,n->line);
            else if(!strcmp(op,">>")) ChunkWrite(ch,OPSHR,n->line);
            else if(!strcmp(op,"&"))  ChunkWrite(ch,OPBITAND,n->line);
            else if(!strcmp(op,"|"))  ChunkWrite(ch,OPBITOR,n->line);
            else if(!strcmp(op,"^"))  ChunkWrite(ch,OPBITXOR,n->line);
            else if(!strcmp(op,"@")) {
                int fnid = CompResolveGlobal(c, "MatMul", 0);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                    ChunkWrite(ch, 2, n->line);
                } else {
                    int gsid = AddStr(c, "MatMul");
                    ChunkWrite(ch, OPLOADGLOBAL, n->line);
                    ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                    ChunkWrite(ch, OPCALLDYNAMIC, n->line);
                    ChunkWrite(ch, 2, n->line);
                }
            }
            break;
        }
        case NTRYPROPAGATE: {
            CompEmitExpr(c, n->single.expr);
            ChunkWrite(ch, OPDUP, n->line);
            ChunkWrite(ch, OPISERR, n->line);
            ChunkWrite(ch, OPNOT, n->line);
            int errjump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);

            // Success path: unwrap field0 if Ok/Some, then jump past error return
            ChunkWrite(ch, OPUNWRAP, n->line);
            int successjump = ChunkEmitJump(ch, OPJUMP, n->line);

            // Error branch (Result.Err, Option.None, or null):
            ChunkPatchJump(ch, errjump);
            for (int i = c->current->errdefer_count - 1; i >= 0; i--) {
                CompEmitNode(c, c->current->errdefers[i]);
            }
            for (int i = c->current->defer_count - 1; i >= 0; i--) {
                CompEmitNode(c, c->current->defers[i]);
            }
            for (int d = c->current->scopedepth; d >= 0; d--) {
                for (int i = c->current->localcount - 1; i >= 0; i--) {
                    Local *l = &c->current->locals[i];
                    if (l->depth == d && !l->ismoved) {
                        int fnid = ResolveDropFn(c, l->typename);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPLOAD, n->line);
                            ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 1, n->line);
                            ChunkWrite(ch, OPPOP, n->line);
                        }
                    }
                }
            }
            ChunkWrite(ch, OPRETURNVAL, n->line);
            ChunkWrite(ch, OPPUSHNULL, n->line);

            ChunkPatchJump(ch, successjump);
            break;
        }
        case NUNSAFE: {
            int prev_unsafe = c->is_unsafe_block;
            c->is_unsafe_block = 1;
            int prev_borrow = c->borrow_checker_enabled;
            c->borrow_checker_enabled = 0;
            CompEmitExpr(c, n->single.expr);
            c->borrow_checker_enabled = prev_borrow;
            c->is_unsafe_block = prev_unsafe;
            break;
        }
        case NUNOP: {
            if (!strcmp(n->unop.op, "&") || !strcmp(n->unop.op, "&mut")) {
                CompEmitExpr(c, n->unop.operand);
            } else {
                CompEmitExpr(c, n->unop.operand);
                if(!strcmp(n->unop.op,"!")) ChunkWrite(ch,OPNOT,n->line);
                else if(!strcmp(n->unop.op,"-")) ChunkWrite(ch,OPNEG,n->line);
                else if(!strcmp(n->unop.op,"~")) ChunkWrite(ch,OPBITNOT,n->line);
            }
            break;
        }
        case NASSIGN: {
            Node *target=n->assign.target;
            if (target->type == NARRLIT || target->type == NMAPLIT) {
                if (target->type == NARRLIT) {
                    CompEmitExpr(c, n->assign.value);
                    ChunkWrite(ch, OPDUP, n->line);
                    
                    char tmpvar[64];
                    snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
                    int tmpslot = CompAddLocal(c, tmpvar, 0);
                    strcpy(c->current->locals[tmpslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    
                    for (int i = 0; i < target->arrlit.count; i++) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        ChunkWrite(ch, OPPUSHINT, n->line);
                        ChunkWriteI64(ch, i, n->line);
                        ChunkWrite(ch, OPARRGET, n->line);
                        EmitDestructureStore(c, target->arrlit.elems[i], n->line);
                    }
                } else {
                    CompEmitExpr(c, n->assign.value);
                    ChunkWrite(ch, OPDUP, n->line);
                    
                    char tmpvar[64];
                    snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
                    int tmpslot = CompAddLocal(c, tmpvar, 0);
                    strcpy(c->current->locals[tmpslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    
                    for (int i = 0; i < target->maplit.count; i++) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        int fid = AddStr(c, target->maplit.keys[i]);
                        ChunkWrite(ch, OPGETFIELD, n->line);
                        ChunkWriteU16(ch, (uint16_t)fid, n->line);
                        EmitDestructureStore(c, target->maplit.vals[i], n->line);
                    }
                }
                break;
            }
            if(target->type==NIDENT){
                int slot=CompResolveLocal(c,target->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "ConstError: cannot assign to immutable variable '%s'", target->sval);
                        CompError(c, n->line, buf);
                    }
                    const char *expectedtype = c->current->locals[slot].typename;
                    const char *actualtype = CompInferExprType(c, n->assign.value);
                    if (strcmp(expectedtype, "any") == 0 && strcmp(actualtype, "any") != 0 && strcmp(actualtype, "null") != 0) {
                        strncpy(c->current->locals[slot].typename, actualtype, 63);
                        expectedtype = c->current->locals[slot].typename;
                    }
                    if (c->type_checking_enabled) {
                        if (!CompTypesCompatible(c, expectedtype, actualtype)) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "TypeError: cannot assign type '%s' to variable of type '%s'", actualtype, expectedtype);
                            CompAppendUnionDetails(buf, sizeof(buf), expectedtype);
                            CompError(c, n->line, buf);
                        } else if (strchr(expectedtype, '{')) {
                            CompChkRefConst(c, expectedtype, n->line, n->assign.value);
                        }
                    }
                    c->current->locals[slot].ismoved = 0;
                }
            }
            CompEmitExpr(c,n->assign.value);
            if (target->type == NIDENT) {
                int slot = CompResolveLocal(c, target->sval);
                if (slot >= 0) {
                    const char *expectedtype = c->current->locals[slot].typename;
                    if (strchr(expectedtype, '{')) {
                        char basetype[128], varname[128], condstr[512];
                        if (CompParseRefParts(expectedtype, basetype, varname, condstr)) {
                            if (strncmp(varname, "_narrow_", 8) == 0) {
                                CompSafeCopy(c->current->locals[slot].typename,
                                             sizeof(c->current->locals[slot].typename),
                                             basetype);
                                expectedtype = c->current->locals[slot].typename;
                            }
                        }
                    }
                    if (strchr(expectedtype, '{')) {
                        CompEmitRefCheck(c, expectedtype, n->line, n->assign.value);
                    }
                    if (strchr(expectedtype, '&')) {
                        int tid = AddStr(c, expectedtype);
                        ChunkWrite(ch, OPPUSHSTR, n->line);
                        ChunkWriteU16(ch, (uint16_t)tid, n->line);
                        int fnid = CompResolveGlobal(c, "CheckIntersect", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                    }
                }
            }
            if (n->assign.value->type == NIDENT) {
                int rslot = CompResolveLocal(c, n->assign.value->sval);
                if (rslot >= 0) {
                    const char *type = c->current->locals[rslot].typename;
                    if (CompIsNonPrimitiveType(type)) {
                        c->current->locals[rslot].ismoved = 1;
                    }
                }
            }
            if(target->type==NIDENT){
                int slot=CompResolveLocal(c,target->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", target->sval);
                        CompError(c, n->line, buf);
                    }
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPSTORE,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                } else {
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], target->sval) == 0) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", target->sval);
                            CompError(c, n->line, buf);
                            break;
                        }
                    }
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPSTOREGLOBAL,n->line);
                    int gsid=AddStr(c,target->sval);
                    ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                }
            } else if(target->type==NINDEX){
                CompEmitExpr(c,target->index.arr);
                CompEmitExpr(c,target->index.idx);
                ChunkWrite(ch,OPARRSET,n->line);
            } else if(target->type==NMEMBER){
                CompEmitExpr(c,target->member.obj);
                int fid=AddStr(c,target->member.field);
                ChunkWrite(ch,OPSETFIELD,n->line);
                ChunkWriteU16(ch,(uint16_t)fid,n->line);
            }
            break;
        }
        case NCALL: {
            if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval &&
                n->call.callee->sval[0] == '@' && n->call.argc == 1) {
                const char *intrinsic = n->call.callee->sval;
                if (strcmp(intrinsic, "@toJson") == 0 || strcmp(intrinsic, "@toBytes") == 0 ||
                    strcmp(intrinsic, "@hash") == 0 || strcmp(intrinsic, "@debugStr") == 0) {
                    const char *rt = (strcmp(intrinsic, "@toJson") == 0) ? "ReflectToJson"
                                   : (strcmp(intrinsic, "@toBytes") == 0) ? "ReflectToBytes"
                                   : (strcmp(intrinsic, "@hash") == 0) ? "ReflectHash"
                                   : "ReflectDebugStr";
                    CompEmitExpr(c, n->call.args[0]);
                    int fid = CompResolveGlobal(c, rt, n->line);
                    if (fid < 0) fid = CompNewFn(c, rt)->id;
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)fid, n->line);
                    ChunkWrite(ch, 1, n->line);
                    break;
                }
                if (strcmp(intrinsic, "@fields") == 0 || strcmp(intrinsic, "@typeInfo") == 0) {
                    const char *sname = (n->call.args[0] && n->call.args[0]->type == NIDENT) ? n->call.args[0]->sval : "";
                    CompilerStruct *st = NULL;
                    for (int si = 0; si < c->structcount; si++) {
                        if (strcmp(c->structs[si].name, sname) == 0) { st = &c->structs[si]; break; }
                    }
                    if (strcmp(intrinsic, "@fields") == 0) {
                        int fc = st ? st->fc : 0;
                        for (int fi = 0; fi < fc; fi++) {
                            int sid = AddStr(c, st->fnames[fi]);
                            ChunkWrite(ch, OPPUSHSTR, n->line);
                            ChunkWriteU16(ch, (uint16_t)sid, n->line);
                        }
                        ChunkWrite(ch, OPNEWARR, n->line);
                        ChunkWriteU16(ch, (uint16_t)fc, n->line);
                    } else {
                        char info[512];
                        snprintf(info, sizeof(info), "struct %s (%d fields, reflect=%d)",
                                 sname, st ? st->fc : 0, st ? st->is_reflect : 0);
                        int sid = AddStr(c, info);
                        ChunkWrite(ch, OPPUSHSTR, n->line);
                        ChunkWriteU16(ch, (uint16_t)sid, n->line);
                    }
                    break;
                }
            }
            if (n->call.callee->type == NIDENT && strcmp(n->call.callee->sval, "ctfe") == 0) {
                if (n->call.argc != 1) {
                    CompError(c, n->line, "ctfe() expects exactly 1 argument");
                    break;
                }
                CompRunCTFE(c, n->call.args[0], n->line);
                break;
            }
            if (n->call.callee->type == NIDENT) {
                int fnid = CompResolveGlobal(c, n->call.callee->sval, n->line);
                if (fnid >= 0) {
                    FnProto *fn = c->fns[fnid];
                    if (c->type_checking_enabled) {
                        for (int i = 0; i < n->call.argc && i < fn->paramcount; i++) {
                            const char *expected = fn->paramtypes[i];
                            const char *actual = CompInferExprType(c, n->call.args[i]);
                            if (!CompTypesCompatible(c, expected, actual)) {
                                char buf[256];
                                snprintf(buf, sizeof(buf), "TypeError: argument %d of call to '%s' expects type '%s', got '%s'", i + 1, fn->name, expected, actual);
                                CompAppendUnionDetails(buf, sizeof(buf), expected);
                                CompError(c, n->line, buf);
                            } else if (strchr(expected, '{')) {
                                CompChkRefConst(c, expected, n->line, n->call.args[i]);
                            }
                        }
                    }
                }
            }
            int hasspread = 0;
            if (n->call.isspread) {
                for (int i = 0; i < n->call.argc; i++) {
                    if (n->call.isspread[i]) { hasspread = 1; break; }
                }
            }
            if (hasspread) {
                char tmpvar[64];
                snprintf(tmpvar, sizeof(tmpvar), "argstmp%d", c->current->localcount);
                int tmpslot = CompAddLocal(c, tmpvar, 0);
                strcpy(c->current->locals[tmpslot].typename, "any");
                
                ChunkWrite(ch, OPNEWARR, n->line);
                ChunkWriteU16(ch, 0, n->line);
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                for (int i = 0; i < n->call.argc; i++) {
                    if (n->call.isspread[i]) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->call.args[i]);
                        int fnid = CompResolveGlobal(c, "Concatenate", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "Concatenate");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPSTORE, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    } else {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->call.args[i]);
                        int fnid = CompResolveGlobal(c, "append", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "append");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPPOP, n->line);
                    }
                }
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                CompEmitExpr(c, n->call.callee);
                ChunkWrite(ch, OPAPPLY, n->line);
            } else {
                for(int i=0;i<n->call.argc;i++) CompEmitExpr(c,n->call.args[i]);
                int fnid = -1;
                if (n->call.callee->type == NIDENT) {
                    fnid = CompResolveGlobal(c, n->call.callee->sval, n->line);
                }
                for (int i = 0; i < n->call.argc; i++) {
                    if (n->call.args[i]->type == NIDENT) {
                        int rslot = CompResolveLocal(c, n->call.args[i]->sval);
                        if (rslot >= 0) {
                            const char *type = c->current->locals[rslot].typename;
                            if (CompIsNonPrimitiveType(type)) {
                                int shouldmove = 0;
                                if (fnid >= 0 && i < c->fns[fnid]->paramcount) {
                                    const char *ptype = c->fns[fnid]->paramtypes[i];
                                    if (ptype && ptype[0] != '\0' && ptype[0] != '&' && strcmp(ptype, "any") != 0) {
                                        shouldmove = 1;
                                    }
                                }
                                if (shouldmove) {
                                    c->current->locals[rslot].ismoved = 1;
                                }
                            }
                        }
                    }
                }
                int isadtcall = 0;
                if (n->call.callee->type == NMEMBER && n->call.callee->member.obj->type == NIDENT) {
                    for (int i = 0; i < c->enumcount; i++) {
                        if (strcmp(c->enums[i].name, n->call.callee->member.obj->sval) == 0) {
                            char constructorname[256];
                            snprintf(constructorname, sizeof(constructorname), "%s.%s", c->enums[i].name, n->call.callee->member.field);
                            int fnid = CompResolveGlobal(c, constructorname, n->line);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, (uint8_t)n->call.argc, n->line);
                                isadtcall = 1;
                            }
                            break;
                        }
                    }
                    if (!isadtcall) {
                        const char *objname = n->call.callee->member.obj->sval;
                        int slot = CompResolveLocal(c, objname);
                        const char *tname = (slot >= 0) ? c->current->locals[slot].typename : objname;
                        if (slot >= 0 && (strcmp(tname, "any") == 0 || strcmp(tname, "") == 0) && strcmp(objname, "self") == 0 && c->current && strchr(c->current->name, '.')) {
                            static char self_type_buf[128];
                            const char *dot = strchr(c->current->name, '.');
                            size_t tlen = (size_t)(dot - c->current->name);
                            if (tlen < sizeof(self_type_buf)) {
                                strncpy(self_type_buf, c->current->name, tlen);
                                self_type_buf[tlen] = '\0';
                                tname = self_type_buf;
                            }
                        }
                        char fullname[512];
                        snprintf(fullname, sizeof(fullname), "%s.%s", tname, n->call.callee->member.field);
                        int fnid = CompResolveGlobal(c, fullname, n->line);
                        if (fnid < 0 && strchr(tname, '.')) {
                            char basetname[128];
                            const char *dot = strchr(tname, '.');
                            size_t blen = (size_t)(dot - tname);
                            if (blen < sizeof(basetname)) {
                                strncpy(basetname, tname, blen);
                                basetname[blen] = '\0';
                                snprintf(fullname, sizeof(fullname), "%s.%s", basetname, n->call.callee->member.field);
                                fnid = CompResolveGlobal(c, fullname, n->line);
                            }
                        }
                        if (fnid >= 0) {
                            if (slot >= 0 && c->fns[fnid]->paramcount == n->call.argc + 1) {
                                CompEmitExpr(c, n->call.callee->member.obj);
                                for (int a = 0; a < n->call.argc; a++) {
                                    CompEmitExpr(c, n->call.args[a]);
                                }
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, (uint8_t)(n->call.argc + 1), n->line);
                            } else {
                                for (int a = 0; a < n->call.argc; a++) {
                                    CompEmitExpr(c, n->call.args[a]);
                                }
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, (uint8_t)n->call.argc, n->line);
                            }
                            isadtcall = 1;
                        }
                    }
                }
                if (isadtcall) {
                } else if(n->call.callee->type==NIDENT){
                    int slot=CompResolveLocal(c,n->call.callee->sval);
                    if(slot>=0){
                        ChunkWrite(ch,OPLOAD,n->line);
                        ChunkWriteU16(ch,(uint16_t)slot,n->line);
                        ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                        ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                    } else if (strcmp(n->call.callee->sval, "None") == 0) {
                        int fnid = CompResolveGlobal(c, "Option.None", n->line);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, (uint8_t)n->call.argc, n->line);
                        } else {
                            ChunkWrite(ch,OPLOADGLOBAL,n->line);
                            int gsid=AddStr(c,n->call.callee->sval);
                            ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                            ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                            ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                        }
                    } else {
                        int fnid=CompResolveGlobal(c, n->call.callee->sval, n->line);
                        if(fnid >= 0){
                            ChunkWrite(ch,OPCALL,n->line);
                            ChunkWriteU16(ch,(uint16_t)fnid,n->line);
                            ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                        } else {
                            ChunkWrite(ch,OPLOADGLOBAL,n->line);
                            int gsid=AddStr(c,n->call.callee->sval);
                            ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                            ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                            ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                        }
                    }
                } else {
                    CompEmitExpr(c,n->call.callee);
                    ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                    ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                }
            }
            break;
        }
        case NMACROCALL: {
            if (n->call.callee->type != NIDENT) {
                CompError(c, n->line, "Macro callee must be an identifier");
                break;
            }
            
            if (strcmp(n->call.callee->sval, "proc_macro") == 0) {
                if (n->call.argc != 2) {
                    CompError(c, n->line, "proc_macro() expects exactly 2 arguments");
                    break;
                }
                Node *fn_ident = n->call.args[0];
                Node *input_expr = n->call.args[1];
                if (fn_ident->type != NIDENT) {
                    CompError(c, n->line, "First argument to proc_macro() must be a function identifier");
                    break;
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
                    tmpc->fns[i] = newproto;
                }
                tmpc->fncount = c->fncount;
                CompEmitExpr(tmpc, input_expr);
                ChunkWrite(&tmpc->fns[0]->chunk, OPHALT, input_expr->line);
                VM *tmpvm = VMNew();
                VMSync(tmpvm, tmpc, 0);
                VMRun(tmpvm);
                
                AKSValue input_val = ValNull();
                if (tmpvm->maintask && tmpvm->maintask->stacktop > 0) {
                    input_val = ValCopy(tmpvm->maintask->stack[tmpvm->maintask->stacktop - 1]);
                }
                VMFree(tmpvm);
                CompFree(tmpc);
                
                if (ValKind(input_val) != VALSTR) {
                    CompError(c, n->line, "Second argument to proc_macro() must evaluate to a string");
                    ValFree(&input_val);
                    break;
                }
                
                tmpc = CompNew();
                for (int i = 0; i < c->strcount; i++) AddStr(tmpc, c->strpool[i]);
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
                    tmpc->fns[i] = newproto;
                }
                tmpc->fncount = c->fncount;
                
                Node *macro_call = NodeNew(NCALL, n->line);
                macro_call->call.callee = NodeCopy(fn_ident);
                macro_call->call.argc = 1;
                macro_call->call.args = malloc(sizeof(Node *));
                macro_call->call.args[0] = CompValToNode(input_val, n->line);
                macro_call->call.isspread = calloc(1, sizeof(int));
                macro_call->call.targs = NULL;
                macro_call->call.tc = 0;
                
                CompEmitExpr(tmpc, macro_call);
                ChunkWrite(&tmpc->fns[0]->chunk, OPHALT, n->line);
                
                tmpvm = VMNew();
                VMSync(tmpvm, tmpc, 0);
                VMRun(tmpvm);
                
                AKSValue macro_res = ValNull();
                if (tmpvm->maintask && tmpvm->maintask->stacktop > 0) {
                    macro_res = ValCopy(tmpvm->maintask->stack[tmpvm->maintask->stacktop - 1]);
                }
                
                NodeFree(macro_call);
                ValFree(&input_val);
                VMFree(tmpvm);
                CompFree(tmpc);
                
                if (ValKind(macro_res) != VALSTR) {
                    CompError(c, n->line, "Procedural macro function must return a string of code");
                    ValFree(&macro_res);
                    break;
                }
                
                const char *code_str = ValToStrPtr(macro_res)->data;
                int parser_err = 0;
                extern Node *Parse(const char *source, int *haderror);
                Node *parsed_ast = Parse(code_str, &parser_err);
                ValFree(&macro_res);
                if (parser_err || !parsed_ast) {
                    CompError(c, n->line, "Failed to parse code generated by procedural macro");
                    break;
                }
                
                CompEmitNode(c, parsed_ast);
                NodeFree(parsed_ast);
                break;
            }
            
            int found = -1;
            for (int i = 0; i < c->macrocount; i++) {
                if (strcmp(c->macros[i].name, n->call.callee->sval) == 0 && c->macros[i].pc == n->call.argc) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Macro '%s' with %d arguments not found", n->call.callee->sval, n->call.argc);
                CompError(c, n->line, buf);
                break;
            }
            MacroDecl *macro = &c->macros[found];
            Node *expanded = ASTMacroExpand(macro->body, macro->pnames, n->call.args, macro->pc);
            CompEmitExpr(c, expanded);
            NodeFree(expanded);
            break;
        }
        case NTEMPLATECALL: {
            if (n->call.callee->type != NIDENT) {
                CompError(c, n->line, "Template callee must be an identifier");
                break;
            }
            int found = -1;
            for (int i = 0; i < c->templatecount; i++) {
                if (strcmp(c->templates[i].name, n->call.callee->sval) == 0) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Template function '%s' not found", n->call.callee->sval);
                CompError(c, n->line, buf);
                break;
            }
            TemplateDecl *tmpl = &c->templates[found];
            if (n->call.tc != tmpl->ast->fn.tpc) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Template function '%s' expects %d type arguments, got %d",
                         tmpl->name, tmpl->ast->fn.tpc, n->call.tc);
                CompError(c, n->line, buf);
                break;
            }
            char mangledname[256];
            snprintf(mangledname, sizeof(mangledname), "%s", tmpl->name);
            for (int i = 0; i < n->call.tc; i++) {
                char cleantarg[64];
                snprintf(cleantarg, sizeof(cleantarg), "_%s", n->call.targs[i]);
                strncat(mangledname, cleantarg, sizeof(mangledname) - strlen(mangledname) - 1);
            }
            int fnid = CompResolveGlobal(c, mangledname, n->line);
            if (fnid < 0) {
                Node *inst = NodeCopy(tmpl->ast);
                free(inst->fn.name);
                inst->fn.name = strdup(mangledname);
                TypeSubstitute(inst, tmpl->ast->fn.tparams, n->call.targs, n->call.tc);
                if (inst->fn.tparams) {
                    for (int i = 0; i < tmpl->ast->fn.tpc; i++) free(inst->fn.tparams[i]);
                    free(inst->fn.tparams);
                    inst->fn.tparams = NULL;
                }
                inst->fn.tpc = 0;
                CompPreregisterFns(c, inst);
                CompEmitNode(c, inst);
                NodeFree(inst);
            }
            Node *oldcallee = n->call.callee;
            n->call.callee = NodeNew(NIDENT, n->line);
            n->call.callee->sval = strdup(mangledname);
            n->type = NCALL;
            CompEmitExpr(c, n);
            NodeFree(n->call.callee);
            n->call.callee = oldcallee;
            n->type = NTEMPLATECALL;
            break;
        }
        case NTUPLE: {
            for(int i=0;i<n->tuple.count;i++) CompEmitExpr(c,n->tuple.elems[i]);
            ChunkWrite(ch,OPNEWTUPLE,n->line);
            uint16_t countval = (uint16_t)n->tuple.count;
            if (n->isstack) countval |= 0x8000;
            ChunkWriteU16(ch,countval,n->line);
            break;
        }
        case NARRLIT: {
            int hasspread = 0;
            if (n->arrlit.isspread) {
                for (int i = 0; i < n->arrlit.count; i++) {
                    if (n->arrlit.isspread[i]) { hasspread = 1; break; }
                }
            }
            if (!hasspread) {
                for(int i=0;i<n->arrlit.count;i++) CompEmitExpr(c,n->arrlit.elems[i]);
                ChunkWrite(ch,OPNEWARR,n->line);
                uint16_t countval = (uint16_t)n->arrlit.count;
                if (n->isstack) countval |= 0x8000;
                ChunkWriteU16(ch,countval,n->line);
            } else {
                char tmpvar[64];
                snprintf(tmpvar, sizeof(tmpvar), "arrtmp%d", c->current->localcount);
                int tmpslot = CompAddLocal(c, tmpvar, 0);
                strcpy(c->current->locals[tmpslot].typename, "any");
                
                ChunkWrite(ch, OPNEWARR, n->line);
                uint16_t countval = 0;
                if (n->isstack) countval |= 0x8000;
                ChunkWriteU16(ch, countval, n->line);
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                for (int i = 0; i < n->arrlit.count; i++) {
                    if (n->arrlit.isspread[i]) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->arrlit.elems[i]);
                        int fnid = CompResolveGlobal(c, "Concatenate", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "Concatenate");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPSTORE, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    } else {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->arrlit.elems[i]);
                        int fnid = CompResolveGlobal(c, "append", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "append");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPPOP, n->line);
                    }
                }
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            }
            break;
        }
        case NMAPLIT: {
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "maptmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);
            strcpy(c->current->locals[tmpslot].typename, "any");
            
            int tid = AddStr(c, "Object");
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            uint16_t structval = (uint16_t)tid;
            if (n->isstack) structval |= 0x8000;
            ChunkWriteU16(ch, structval, n->line);
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            for (int i = 0; i < n->maplit.count; i++) {
                CompEmitExpr(c, n->maplit.vals[i]);
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                int fid = AddStr(c, n->maplit.keys[i]);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            ChunkWrite(ch, OPLOAD, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            break;
        }
        case NINDEX: {
            if (n->index.idx->type == NRANGE) {
                CompEmitExpr(c, n->index.arr);
                if (n->index.idx->range.start) {
                    CompEmitExpr(c, n->index.idx->range.start);
                } else {
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 0, n->line);
                }
                if (n->index.idx->range.end) {
                    CompEmitExpr(c, n->index.idx->range.end);
                } else {
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 2147483647LL, n->line);
                }
                int fnid = CompResolveGlobal(c, "slice", 0);
                if (fnid < 0) {
                    fnid = CompNewFn(c, "slice")->id;
                }
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                ChunkWrite(ch, 3, n->line);
            } else {
                CompEmitExpr(c,n->index.arr);
                CompEmitExpr(c,n->index.idx);
                ChunkWrite(ch,OPARRGET,n->line);
            }
            break;
        }
        case NMEMBER: {
            int isenum = 0;
            if (n->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, n->member.obj->sval) == 0) {
                        isenum = 1;
                        int varidx = -1;
                        for (int v = 0; v < c->enums[i].count; v++) {
                            if (strcmp(c->enums[i].members[v], n->member.field) == 0) {
                                varidx = v;
                                break;
                            }
                        }
                        if (varidx >= 0) {
                            if (c->enums[i].isadt) {
                                char variantfullname[256];
                                snprintf(variantfullname, sizeof(variantfullname), "%s.%s", c->enums[i].name, c->enums[i].members[varidx]);
                                int fnid = CompResolveGlobal(c, variantfullname, 0);
                                if (fnid >= 0) {
                                    if (c->fns[fnid]->paramcount == 0) {
                                        ChunkWrite(ch, OPCALL, n->line);
                                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                        ChunkWrite(ch, 0, n->line);
                                    } else {
                                        ChunkWrite(ch, OPPUSHFN, n->line);
                                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                    }
                                } else {
                                    CompError(c, n->line, "Could not resolve ADT variant constructor");
                                }
                            } else {
                                int64_t val = c->enums[i].values[varidx];
                                ChunkWrite(ch, OPPUSHINT, n->line);
                                ChunkWriteI64(ch, val, n->line);
                            }
                        } else {
                            CompError(c, n->line, "Enum does not contain variant");
                        }
                        break;
                    }
                }
            }
            int isglobalfn = 0;
            if (!isenum && n->member.obj->type == NIDENT) {
                char fullname[512];
                snprintf(fullname, sizeof(fullname), "%s.%s", n->member.obj->sval, n->member.field);
                int fnid = CompResolveGlobal(c, fullname, n->line);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPPUSHFN, n->line);
                    ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                    isglobalfn = 1;
                }
            }
            if (!isenum && !isglobalfn) {
                CompEmitExpr(c,n->member.obj);
                int fid=AddStr(c,n->member.field);
                ChunkWrite(ch,OPGETFIELD,n->line);
                ChunkWriteU16(ch,(uint16_t)fid,n->line);
            }
            break;
        }
        case NINC: {
            if(n->incdec.expr->type==NIDENT){
                int slot=CompResolveLocal(c,n->incdec.expr->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                        CompError(c, n->line, buf);
                    }
                    ChunkWrite(ch,OPLOAD,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPINC,n->line);
                    ChunkWrite(ch,OPSTORE,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                } else {
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], n->incdec.expr->sval) == 0) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                            CompError(c, n->line, buf);
                            break;
                        }
                    }
                }
            }
            break;
        }
        case NDEC: {
            if(n->incdec.expr->type==NIDENT){
                int slot=CompResolveLocal(c,n->incdec.expr->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                        CompError(c, n->line, buf);
                    }
                    ChunkWrite(ch,OPLOAD,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPDEC,n->line);
                    ChunkWrite(ch,OPSTORE,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                } else {
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], n->incdec.expr->sval) == 0) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                            CompError(c, n->line, buf);
                            break;
                        }
                    }
                }
            }
            break;
        }
        case NNEW: {
            char mangledname[256];
            if (n->newobj.tc > 0) {
                int len = snprintf(mangledname, sizeof(mangledname), "%s", n->newobj.name);
                for (int i = 0; i < n->newobj.tc; i++) {
                    char argmangled[128];
                    CompMangleTypeName(n->newobj.targs[i], argmangled, sizeof(argmangled));
                    len += snprintf(mangledname + len, sizeof(mangledname) - len, "_%s", argmangled);
                }
                
                int templateidx = -1;
                for (int i = 0; i < c->templatecount; i++) {
                    if (strcmp(c->templates[i].name, n->newobj.name) == 0) {
                        templateidx = i;
                        break;
                    }
                }
                
                if (templateidx >= 0) {
                    int instcount = 0;
                    size_t tmpllen = strlen(c->templates[templateidx].name);
                    for (int i = 0; i < c->structcount; i++) {
                        if (strncmp(c->structs[i].name, c->templates[templateidx].name, tmpllen) == 0 &&
                            c->structs[i].name[tmpllen] == '_') {
                            instcount++;
                        }
                    }
                    if (instcount >= 16) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "Warning: template '%s' instantiated with more than 16 different type arguments", c->templates[templateidx].name);
                        CompWarning(c, n->line, buf);
                    }

                    int alreadycompiled = 0;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, mangledname) == 0) {
                            alreadycompiled = 1;
                            break;
                        }
                    }
                    
                    if (!alreadycompiled) {
                        Node *templateast = c->templates[templateidx].ast;
                        
                        for (int i = 0; i < c->templates[templateidx].constraintcount; i++) {
                            const char *paramname = c->templates[templateidx].constraintparams[i];
                            const char *boundtype = c->templates[templateidx].constrainttypes[i];
                            
                            int targidx = -1;
                            for (int j = 0; j < templateast->strct.tpc; j++) {
                                if (strcmp(templateast->strct.tparams[j], paramname) == 0) {
                                    targidx = j;
                                    break;
                                }
                            }
                            if (targidx >= 0 && targidx < n->newobj.tc) {
                                const char *targtype = n->newobj.targs[targidx];
                                char *boundsubstituted = strdup(boundtype);
                                SubstituteTypes(&boundsubstituted, templateast->strct.tparams, templateast->strct.tpc, n->newobj.targs, n->newobj.tc);
                                
                                if (!CompTypesCompatible(c, boundsubstituted, targtype)) {
                                    char buf[512];
                                    snprintf(buf, sizeof(buf), "TypeError: type '%s' does not satisfy constraint '%s' for parameter '%s'", targtype, boundsubstituted, paramname);
                                    CompError(c, n->line, buf);
                                }
                                free(boundsubstituted);
                            }
                        }

                        Node *concrete = NodeCopy(templateast);
                        
                        free(concrete->strct.name);
                        concrete->strct.name = strdup(mangledname);
                        concrete->strct.tpc = 0;
                        if (concrete->strct.tparams) {
                            for (int i = 0; i < templateast->strct.tpc; i++) {
                                free(concrete->strct.tparams[i]);
                            }
                            free(concrete->strct.tparams);
                            concrete->strct.tparams = NULL;
                        }
                        
                        for (int j = 0; j < concrete->strct.fc; j++) {
                            SubstituteTypes(&concrete->strct.ftypes[j], templateast->strct.tparams, templateast->strct.tpc, n->newobj.targs, n->newobj.tc);
                        }
                        
                        CompEmitNode(c, concrete);
                        NodeFree(concrete);
                    }
                }
            } else {
                strncpy(mangledname, n->newobj.name, sizeof(mangledname) - 1);
                mangledname[sizeof(mangledname) - 1] = '\0';
            }
            
            int tid = AddStr(c, mangledname);
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            uint16_t structval = (uint16_t)tid;
            if (n->isstack) structval |= 0x8000;
            ChunkWriteU16(ch, structval, n->line);
            
            int structidx = -1;
            for (int i = 0; i < c->structcount; i++) {
                if (strcmp(c->structs[i].name, mangledname) == 0) {
                    structidx = i;
                    break;
                }
            }
            if (structidx >= 0) {
                CompilerStruct *s = &c->structs[structidx];
                if (s->ic > 0 || s->fc > 0) {
                    int tmpslot = CompResolveLocal(c, "newstructtmp");
                    if (tmpslot < 0) {
                        tmpslot = CompAddLocal(c, "newstructtmp", 0);
                    }
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    EmitStructTraitMetadata(c, tmpslot, s, n->line);
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                }
            }
            break;
        }
        case NCOALESCE: {
            CompEmitExpr(c, n->coalesce.left);
            int jumpoffset = ChunkEmitJump(ch, OPCOALESCE, n->line);
            CompEmitExpr(c, n->coalesce.right);
            ChunkPatchJump(ch, jumpoffset);
            break;
        }
        case NOPTCHAIN: {
            CompEmitExpr(c, n->optchain.obj);
            int nulljump = ChunkEmitJump(ch, OPJUMPIFNULL, n->line);
            if (n->optchain.field) {
                int fid = AddStr(c, n->optchain.field);
                ChunkWrite(ch, OPGETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
            } else {
                CompEmitExpr(c, n->optchain.idx);
                ChunkWrite(ch, OPARRGET, n->line);
            }
            ChunkPatchJump(ch, nulljump);
            break;
        }
        case NRANGE: {
            CompEmitExpr(c, n->range.start);
            CompEmitExpr(c, n->range.end);
            ChunkWrite(ch, OPRANGE, n->line);
            break;
        }
        case NAWAIT: {
            CompEmitExpr(c, n->awaitn.expr);
            if (n->awaitn.timeout) {
                CompEmitExpr(c, n->awaitn.timeout);
            } else {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            ChunkWrite(ch, OPAWAIT, n->line);
            break;
        }
        case NSPAWN: {
            Node *call = n->spawnn.expr;
            if (call->type == NCALL) {
                if (c->borrow_checker_enabled) {
                    for (int i = 0; i < call->call.argc; i++) {
                        Node *arg = call->call.args[i];
                        if (arg->type == NUNOP && (!strcmp(arg->unop.op, "&mut") || !strcmp(arg->unop.op, "&"))) {
                            Diagnostic diag;
                            char dmsg[256];
                            snprintf(dmsg, sizeof(dmsg), "cannot pass reference across task boundary: task boundaries require Send types");
                            DiagnosticInit(&diag, DIAG_ERROR, "E0277", dmsg);
                            const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                            if (srcfile[0] != '\0' && arg->line > 0) {
                                DiagnosticAddSpan(&diag, srcfile, arg->line, 1, 4, "reference passed across spawn", 1);
                            }
                            DiagnosticSetNote(&diag, "references cannot cross task boundaries; use clone() or pass owned data");
                            DiagnosticSetHelp(&diag, "consider cloning the value or communicating through channels");
                            DiagnosticEmit(&diag);
                            CompError(c, arg->line, "BorrowError: cannot pass reference across task boundary; task boundaries require Send types");
                        }
                    }
                }
                for (int i = 0; i < call->call.argc; i++) CompEmitExpr(c, call->call.args[i]);
                if (call->call.callee->type == NIDENT) {
                    int slot = CompResolveLocal(c, call->call.callee->sval);
                    if (slot >= 0) {
                        ChunkWrite(ch, OPLOAD, call->line);
                        ChunkWriteU16(ch, (uint16_t)slot, call->line);
                        ChunkWrite(ch, OPSPAWN, call->line);
                        ChunkWriteU16(ch, 65535, call->line);
                        ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                    } else {
                        int fnid = CompResolveGlobal(c, call->call.callee->sval, 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPSPAWN, call->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, call->line);
                            int gsid = AddStr(c, call->call.callee->sval);
                            ChunkWriteU16(ch, (uint16_t)gsid, call->line);
                            ChunkWrite(ch, OPSPAWN, call->line);
                            ChunkWriteU16(ch, 65535, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        }
                    }
                } else {
                    CompEmitExpr(c, call->call.callee);
                    ChunkWrite(ch, OPSPAWN, call->line);
                    ChunkWriteU16(ch, 65535, call->line);
                    ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                }
            } else {
                CompError(c, n->line, "spawn must be followed by a function call");
            }
            break;
        }
        case NPERFORM: {
            char full_op[256];
            if (n->performn.effectname) {
                snprintf(full_op, sizeof(full_op), "%s.%s", n->performn.effectname, n->performn.opname);
            } else {
                snprintf(full_op, sizeof(full_op), "%s", n->performn.opname);
            }
            int strid = AddStr(c, full_op);
            for (int i = 0; i < n->performn.argcount; i++) {
                CompEmitExpr(c, n->performn.args[i]);
            }
            ChunkWrite(ch, OP_EFFECT_PERFORM, n->line);
            ChunkWriteU16(ch, (uint16_t)strid, n->line);
            ChunkWrite(ch, (uint8_t)n->performn.argcount, n->line);
            break;
        }
        case NHANDLE: {
            char hmap_var[64];
            snprintf(hmap_var, sizeof(hmap_var), "__hmap_%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, hmap_var, 0);

            int map_sid = AddStr(c, "EffectHandlerMap");
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            ChunkWriteU16(ch, (uint16_t)map_sid, n->line);
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);

            for (int i = 0; i < n->handlen.count; i++) {
                int fsid = AddStr(c, n->handlen.opnames[i]);
                CompEmitExpr(c, n->handlen.handlers[i]);
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fsid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }

            ChunkWrite(ch, OPLOAD, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            ChunkWrite(ch, OP_EFFECT_PUSH, n->line);
            CompEmitExpr(c, n->handlen.body);
            ChunkWrite(ch, OP_EFFECT_POP, n->line);
            break;
        }
        case NRESUME: {
            if (n->resumen.expr) {
                CompEmitExpr(c, n->resumen.expr);
            } else {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            ChunkWrite(ch, OP_EFFECT_RESUME, n->line);
            break;
        }
        case NATOMIC: {
            int retry_label = ch->count;
            int fn_begin = CompResolveGlobal(c, "AtomicBegin", 0);
            if (fn_begin >= 0) {
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)fn_begin, n->line);
                ChunkWrite(ch, 0, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            if (n->atomicn.body && n->atomicn.body->type == NBLOCK) {
                CompEmitNode(c, n->atomicn.body);
            } else if (n->atomicn.body) {
                CompEmitExpr(c, n->atomicn.body);
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            int fn_commit = CompResolveGlobal(c, "AtomicCommit", 0);
            if (fn_commit >= 0) {
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)fn_commit, n->line);
                ChunkWrite(ch, 0, n->line);
            } else {
                ChunkWrite(ch, OPPUSHBOOL, n->line);
                ChunkWrite(ch, 1, n->line);
            }
            
            int commit_ok_jump = ChunkEmitJump(ch, OPJUMP, n->line);
            (void)ChunkEmitJump(ch, OPJUMP, n->line);
            
            // Rewrite retry logic: if commit returns false, jump back to retry_label
            ChunkPatchJump(ch, commit_ok_jump);
            // check top of stack bool
            int pass_jump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            // If commit was true: jump over backward jump
            int done_jump = ChunkEmitJump(ch, OPJUMP, n->line);
            
            // If commit was false: loop back
            ChunkPatchJump(ch, pass_jump);
            ChunkWrite(ch, OPJUMP, n->line);
            int32_t back = (int32_t)(retry_label - ch->count - 4);
            ChunkWriteI32(ch, back, n->line);
            
            ChunkPatchJump(ch, done_jump);
            ChunkWrite(ch, OPPUSHNULL, n->line);
            break;
        }
        case NMACRODECL: {
            int m_idx = -1;
            for (int i = 0; i < c->macrocount; i++) {
                if (strcmp(c->macros[i].name, n->fn.name) == 0 && c->macros[i].pc == n->fn.pc) {
                    m_idx = i;
                    break;
                }
            }
            MacroDecl *m;
            if (m_idx >= 0) {
                m = &c->macros[m_idx];
                NodeFree(m->body);
                for (int p = 0; p < m->pc; p++) free(m->pnames[p]);
                free(m->pnames);
            } else {
                if (c->macrocount >= 128) {
                    CompError(c, n->line, "Too many macros registered");
                    break;
                }
                COMP_ENSURE_CAP(c->macros, c->macrocount, c->macrocap, MacroDecl); m = &c->macros[c->macrocount++];
            }
            strncpy(m->name, n->fn.name, 127);
            m->body = NodeCopy(n->fn.body);
            m->pc = n->fn.pc;
            m->pnames = malloc(n->fn.pc * sizeof(char*));
            for (int i = 0; i < n->fn.pc; i++) {
                m->pnames[i] = strdup(n->fn.pnames[i]);
            }
            break;
        }
        case NFNDECL: {
            if (n->fn.isgen) {
                DesugArgEn(c, n);
            }
            if (n->fn.tpc > 0) {
                if (c->templatecount >= 128) {
                    CompError(c, n->line, "Too many templates registered");
                    break;
                }
                COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                strncpy(t->name, n->fn.name, 127);
                t->ast = NodeCopy(n);
                break;
            }
            VerifyFnContracts(c, n);
            if (!n->fn.name) {
                static int anonFnCount = 0;
                char anonName[64];
                snprintf(anonName, sizeof(anonName), "__anon_fn_%d", anonFnCount++);
                n->fn.name = strdup(anonName);
            }
            FnProto *parent = c->current;
            FnProto *fn = NULL;
            for (int i = 0; i < c->fncount; i++) {
                if (c->fns[i] && c->fns[i]->name[0] && strcmp(c->fns[i]->name, n->fn.name) == 0) {
                    fn = c->fns[i];
                    break;
                }
            }
            if (!fn) fn = CompNewFn(c, n->fn.name);
            if (!fn) break;
            fn->ast = n;
            fn->paramcount = n->fn.pc;
            fn->isasync = n->fn.isasync;
            fn->is_simd = n->fn.is_simd;
            fn->is_adaptive = n->fn.is_adaptive;
            fn->sec_flags = n->fn.sec_flags;
            if (n->fn.ret) strncpy(fn->rettype, n->fn.ret, 63);
            else strcpy(fn->rettype, "any");
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.ptypes[i]) strncpy(fn->paramtypes[i], n->fn.ptypes[i], 63);
                else strcpy(fn->paramtypes[i], "any");
            }
            if (c->type_checking_enabled) {
                ChkStaticRecUrsion(c, n->fn.body, n->fn.name, 0);
            }
            c->current = fn;
            fn->scopedepth = 0;
            for (int i = 0; i < n->fn.pc; i++) {
                int slot = CompAddLocal(c, n->fn.pnames[i], 0);
                if (slot >= 0) {
                    strncpy(c->current->locals[slot].typename, fn->paramtypes[i], 63);
                }
            }
            CompCheckBorrows(c, n->fn.body, n->fn.body);
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.pdefaults && n->fn.pdefaults[i]) {
                    int slot = CompResolveLocal(c, n->fn.pnames[i]);
                    if (slot >= 0) {
                        ChunkWrite(&fn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)slot, n->line);
                        ChunkWrite(&fn->chunk, OPPUSHNULL, n->line);
                        ChunkWrite(&fn->chunk, OPEQ, n->line);
                        
                        int jumpoffset = ChunkEmitJump(&fn->chunk, OPJUMPIFFALSE, n->line);
                        CompEmitExpr(c, n->fn.pdefaults[i]);
                        ChunkWrite(&fn->chunk, OPSTORE, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)slot, n->line);
                        
                        ChunkPatchJump(&fn->chunk, jumpoffset);
                    }
                }
            }
            if (n->fn.req_count > 0) {
                for (int i = 0; i < n->fn.req_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PreconditionViolated: %s failed", n->fn.name ? n->fn.name : "fn");
                    CompileContractCheck(c, n->fn.requires[i], err_msg, n->line);
                }
            }
            if (n->fn.ens_count > 0) {
                CompAddLocal(c, "result", 0);
            }
            if (n->fn.isvariadic) {
                ChunkWrite(&fn->chunk, OPRESTARGS, n->line);
                ChunkWrite(&fn->chunk, (uint8_t)(fn->paramcount - 1), n->line);
            }
            CompEmitNode(c, n->fn.body);
            if (n->fn.ens_count > 0) {
                int res_slot = CompResolveLocal(c, "result");
                if (res_slot >= 0) {
                    ChunkWrite(&fn->chunk, OPPUSHNULL, n->line);
                    ChunkWrite(&fn->chunk, OPSTORE, n->line);
                    ChunkWriteU16(&fn->chunk, (uint16_t)res_slot, n->line);
                }
                for (int i = 0; i < n->fn.ens_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PostconditionViolated: %s failed", n->fn.name ? n->fn.name : "fn");
                    CompileContractCheck(c, n->fn.ensures[i], err_msg, n->line);
                }
            }
            ChunkWrite(&fn->chunk, OPRETURN, n->line);
            c->current = parent;

            ChunkWrite(ch, OPPUSHFN, n->line);
            ChunkWriteU16(ch, (uint16_t)fn->id, n->line);
            break;
        }
        case NBLOCK: {
            c->current->scopedepth++;
            for (int i = 0; i < n->block.count; i++) {
                if (i == n->block.count - 1) {
                    if (n->block.stmts[i]->type == NRETURN) {
                        Node *retstmt = n->block.stmts[i];
                        if (retstmt->single.expr) {
                            CompEmitExpr(c, retstmt->single.expr);
                        } else {
                            ChunkWrite(ch, OPPUSHNULL, n->line);
                        }
                    } else if (n->block.stmts[i]->type == NEXPRSTMT) {
                        CompEmitExpr(c, n->block.stmts[i]->single.expr);
                    } else {
                        CompEmitNode(c, n->block.stmts[i]);
                        ChunkWrite(ch, OPPUSHNULL, n->line);
                    }
                } else {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            if (n->block.count == 0) {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            c->current->scopedepth--;
            break;
        }
        case NSTRUCTINIT: {
            /* Struct initializer / spread update.
               { ...base, field1: v1, field2: v2 }  -> clone base then set fields
               TypeName { field1: v1, ... }          -> OPNEWSTRUCT then set fields */
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "__si_tmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);

            if (n->structinit.spread) {
                /* Evaluate the spread (base) expression, clone it */
                CompEmitExpr(c, n->structinit.spread);
                ChunkWrite(ch, OPCLONESTRUCT, n->line);
            } else {
                /* Create a fresh struct */
                const char *tname = n->structinit.typename ? n->structinit.typename : "Object";
                int tid = AddStr(c, tname);
                ChunkWrite(ch, OPNEWSTRUCT, n->line);
                uint16_t structval = (uint16_t)tid;
                if (n->isstack) structval |= 0x8000;
                ChunkWriteU16(ch, structval, n->line);
            }
            /* Store clone/new struct in temp slot */
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);

            if (!n->structinit.spread && n->structinit.typename) {
                for (int si = 0; si < c->structcount; si++) {
                    if (strcmp(c->structs[si].name, n->structinit.typename) == 0) {
                        EmitStructTraitMetadata(c, tmpslot, &c->structs[si], n->line);
                        break;
                    }
                }
            }

            /* Override / add each field */
            for (int i = 0; i < n->structinit.fc; i++) {
                CompEmitExpr(c, n->structinit.fvals[i]);
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                int fid = AddStr(c, n->structinit.fnames[i]);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            /* Leave the struct on the stack */
            ChunkWrite(ch, OPLOAD, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            break;
        }
        case NCHAINEDCMP: {
            /* Chained comparison: a < b < c  =>  (a < b) && (b < c)
               To avoid double-evaluating intermediate expressions we store each
               in a fresh temp local after first use. */
            int cnt = n->chainedcmp.count; /* number of expressions (ops = cnt-1) */
            if (cnt < 2) {
                /* degenerate - emit first expr as bool */
                CompEmitExpr(c, n->chainedcmp.exprs[0]);
                break;
            }

            /* Allocate temp slots for expressions [1 .. cnt-2] (the middle ones). */
            int *slots = malloc((cnt) * sizeof(int));
            slots[0] = -1; /* left-most expr evaluated fresh each time */
            for (int i = 1; i < cnt - 1; i++) {
                char sv[64];
                snprintf(sv, sizeof(sv), "__cmp_t%d_%d", n->line, i);
                slots[i] = CompAddLocal(c, sv, 0);
            }
            slots[cnt - 1] = -1;

            /* Jump list to short-circuit on false */
            int *falsejumps = malloc((cnt - 1) * sizeof(int));
            int falsejumpcnt = 0;

            for (int i = 0; i < cnt - 1; i++) {
                /* Emit left operand */
                if (i == 0) {
                    CompEmitExpr(c, n->chainedcmp.exprs[0]);
                } else {
                    /* Already stored in temp slot i */
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)slots[i], n->line);
                }
                /* Emit right operand */
                CompEmitExpr(c, n->chainedcmp.exprs[i + 1]);
                /* If it's a middle expr, store a copy in its slot */
                if (i + 1 < cnt - 1) {
                    ChunkWrite(ch, OPDUP, n->line);
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)slots[i + 1], n->line);
                }
                /* Emit comparison binary op */
                const char *op = n->chainedcmp.ops[i];
                if      (strcmp(op, "<")  == 0) ChunkWrite(ch, OPLT,  n->line);
                else if (strcmp(op, ">")  == 0) ChunkWrite(ch, OPGT,  n->line);
                else if (strcmp(op, "<=") == 0) ChunkWrite(ch, OPLTE, n->line);
                else if (strcmp(op, ">=") == 0) ChunkWrite(ch, OPGTE, n->line);
                else ChunkWrite(ch, OPLT, n->line); /* fallback */

                /* Short-circuit: if false jump over remaining comparisons */
                if (i < cnt - 2) {
                    falsejumps[falsejumpcnt++] = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
                }
            }

            /* All comparisons true - result is already on stack */
            int endjump = ChunkEmitJump(ch, OPJUMP, n->line);

            /* Patch false jumps to here: push false */
            for (int i = 0; i < falsejumpcnt; i++) {
                ChunkPatchJump(ch, falsejumps[i]);
            }
            /* Pop the leftover comparison result from short-circuited path */
            /* (OPJUMPIFFALSE pops, so nothing to pop here) */
            ChunkWrite(ch, OPPUSHBOOL, n->line);
            ChunkWrite(ch, 0, n->line); /* false */

            ChunkPatchJump(ch, endjump);

            free(slots);
            free(falsejumps);
            break;
        }
        case NNURSERY:
        case NREGION:
        case NMATCH:
            CompEmitNode(c, n);
            break;
        case NTERNARY: {
            CompEmitExpr(c, n->ternary.cond);
            int else_jump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            CompEmitExpr(c, n->ternary.tval);
            int end_jump = ChunkEmitJump(ch, OPJUMP, n->line);
            ChunkPatchJump(ch, else_jump);
            CompEmitExpr(c, n->ternary.fval);
            ChunkPatchJump(ch, end_jump);
            break;
        }
        case NCONST_EVAL: {
            CompRunCTFE(c, n->single.expr, n->line);
            break;
        }
        case NASM: {
            int strid = AddStr(c, n->asmstmt.code ? n->asmstmt.code : "");
            ChunkWrite(ch, OPASM, n->line);
            ChunkWriteU16(ch, (uint16_t)strid, n->line);
            break;
        }
        default:
            fprintf(stderr, "[emitexpr] unknown node type: %d\n", n->type);
            CompError(c,n->line,"Unknown expression node");
    }
}

static void EmitPatternCheck(Compiler *c, Node *pat, int valslot, int *failjumps, int *failcount) {
    Chunk *ch = &c->current->chunk;
    int line = pat->line;
    
    switch (pat->type) {
        case NIDENT: {
            if (strcmp(pat->sval, "_") == 0) {
                break;
            }
            int is_zero_variant = 0;
            int is_scalar_variant = 0;
            int64_t scalar_variant_val = 0;
            char z_enumname[128] = "";
            char z_variantname[256] = "";
            const char *sep = strstr(pat->sval, "::");
            if (!sep) sep = strchr(pat->sval, '.');
            if (sep) {
                char pre[128];
                size_t plen = (size_t)(sep - pat->sval);
                if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                strncpy(pre, pat->sval, plen);
                pre[plen] = '\0';
                const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pre) == 0) {
                        for (int m = 0; m < c->enums[i].count; m++) {
                            if (strcmp(c->enums[i].members[m], post) == 0) {
                                if (c->enums[i].isadt) {
                                    char checkname[256];
                                    snprintf(checkname, sizeof(checkname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    int fnid = CompResolveGlobal(c, checkname, 0);
                                    if (fnid >= 0 && c->fns[fnid]->paramcount == 0) {
                                        is_zero_variant = 1;
                                        strncpy(z_enumname, c->enums[i].name, sizeof(z_enumname) - 1);
                                        snprintf(z_variantname, sizeof(z_variantname), "%s", checkname);
                                    }
                                } else {
                                    is_scalar_variant = 1;
                                    scalar_variant_val = c->enums[i].values[m];
                                }
                                break;
                            }
                        }
                        break;
                    }
                }
            } else if (strcmp(pat->sval, "None") == 0) {
                int fnid = CompResolveGlobal(c, "Option.None", 0);
                if (fnid >= 0 && c->fns[fnid]->paramcount == 0) {
                    is_zero_variant = 1;
                    strcpy(z_enumname, "Option");
                    strcpy(z_variantname, "Option.None");
                }
            } else {
                for (int i = 0; i < c->enumcount; i++) {
                    for (int m = 0; m < c->enums[i].count; m++) {
                        if (strcmp(c->enums[i].members[m], pat->sval) == 0) {
                            if (c->enums[i].isadt) {
                                char checkname[256];
                                snprintf(checkname, sizeof(checkname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                int fnid = CompResolveGlobal(c, checkname, 0);
                                if (fnid >= 0 && c->fns[fnid]->paramcount == 0) {
                                    is_zero_variant = 1;
                                    strncpy(z_enumname, c->enums[i].name, sizeof(z_enumname) - 1);
                                    snprintf(z_variantname, sizeof(z_variantname), "%s", checkname);
                                    break;
                                }
                            } else {
                                is_scalar_variant = 1;
                                scalar_variant_val = c->enums[i].values[m];
                                break;
                            }
                        }
                    }
                    if (is_zero_variant || is_scalar_variant) break;
                }
            }
            if (is_zero_variant) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int enumstr = AddStr(c, z_enumname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)enumstr, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int tagfid = AddStr(c, "$tag");
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)tagfid, line);
                
                int varstrid = AddStr(c, z_variantname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)varstrid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                break;
            }
            if (is_scalar_variant) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPPUSHINT, line);
                ChunkWriteI64(ch, scalar_variant_val, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                break;
            }
            int slot = CompAddLocal(c, pat->sval, 0);
            if (slot >= 0) {
                strcpy(c->current->locals[slot].typename, "any");
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPSTORE, line);
                ChunkWriteU16(ch, (uint16_t)slot, line);
            }
            break;
        }
        case NINT:
        case NFLOAT:
        case NSTR:
        case NBOOL:
        case NNULL: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            CompEmitExpr(c, pat);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            break;
        }
        case NORPAT: {
            int leftfails[256];
            int leftfailcount = 0;
            EmitPatternCheck(c, pat->orpat.left, valslot, leftfails, &leftfailcount);
            int successjump = ChunkEmitJump(ch, OPJUMP, line);
            for (int j = 0; j < leftfailcount; j++) {
                ChunkPatchJump(ch, leftfails[j]);
            }
            EmitPatternCheck(c, pat->orpat.right, valslot, failjumps, failcount);
            ChunkPatchJump(ch, successjump);
            break;
        }
        case NSTRUCTPAT: {
            if (pat->structpat.name) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int strid = AddStr(c, pat->structpat.name);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)strid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            }
            for (int i = 0; i < pat->structpat.count; i++) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int fid = AddStr(c, pat->structpat.fields[i]);
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)fid, line);
                
                char fieldtmp[64];
                snprintf(fieldtmp, sizeof(fieldtmp), "fldtmp%d", c->current->localcount);
                int fieldslot = CompAddLocal(c, fieldtmp, 0);
                if (fieldslot >= 0) {
                    strcpy(c->current->locals[fieldslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, line);
                    ChunkWriteU16(ch, (uint16_t)fieldslot, line);
                    EmitPatternCheck(c, pat->structpat.patterns[i], fieldslot, failjumps, failcount);
                }
            }
            break;
        }
        case NTUPLEPAT: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            ChunkWrite(ch, OPTYPEOF, line);
            int strid = AddStr(c, "tuple");
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)strid, line);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            int lenfn = CompResolveGlobal(c, "Length", 0);
            if (lenfn >= 0) {
                ChunkWrite(ch, OPCALL, line);
                ChunkWriteU16(ch, (uint16_t)lenfn, line);
                ChunkWrite(ch, 1, line);
            } else {
                ChunkWrite(ch, OPLOADGLOBAL, line);
                int lensid = AddStr(c, "Length");
                ChunkWriteU16(ch, (uint16_t)lensid, line);
                ChunkWrite(ch, OPCALLDYNAMIC, line);
                ChunkWrite(ch, 1, line);
            }
            ChunkWrite(ch, OPPUSHINT, line);
            ChunkWriteI64(ch, pat->tuplepat.count, line);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            for (int i = 0; i < pat->tuplepat.count; i++) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPPUSHINT, line);
                ChunkWriteI64(ch, i, line);
                ChunkWrite(ch, OPARRGET, line);
                
                char elemtmp[64];
                snprintf(elemtmp, sizeof(elemtmp), "tupletmp%d", c->current->localcount);
                int elemslot = CompAddLocal(c, elemtmp, 0);
                if (elemslot >= 0) {
                    strcpy(c->current->locals[elemslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, line);
                    ChunkWriteU16(ch, (uint16_t)elemslot, line);
                    EmitPatternCheck(c, pat->tuplepat.patterns[i], elemslot, failjumps, failcount);
                }
            }
            break;
        }
        case NARRPAT: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            ChunkWrite(ch, OPTYPEOF, line);
            int strid = AddStr(c, "array");
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)strid, line);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            int lenfn = CompResolveGlobal(c, "Length", 0);
            if (lenfn >= 0) {
                ChunkWrite(ch, OPCALL, line);
                ChunkWriteU16(ch, (uint16_t)lenfn, line);
                ChunkWrite(ch, 1, line);
            } else {
                ChunkWrite(ch, OPLOADGLOBAL, line);
                int lensid = AddStr(c, "Length");
                ChunkWriteU16(ch, (uint16_t)lensid, line);
                ChunkWrite(ch, OPCALLDYNAMIC, line);
                ChunkWrite(ch, 1, line);
            }
            int mincount = pat->arrpat.hasrest ? (pat->arrpat.count - 1) : pat->arrpat.count;
            ChunkWrite(ch, OPPUSHINT, line);
            ChunkWriteI64(ch, mincount, line);
            if (pat->arrpat.hasrest) {
                ChunkWrite(ch, OPGTE, line);
            } else {
                ChunkWrite(ch, OPEQ, line);
            }
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            int restidx = pat->arrpat.hasrest ? pat->arrpat.restidx : -1;
            for (int i = 0; i < pat->arrpat.count; i++) {
                if (i == restidx) {
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    ChunkWrite(ch, OPPUSHINT, line);
                    ChunkWriteI64(ch, restidx, line);
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    if (lenfn >= 0) {
                        ChunkWrite(ch, OPCALL, line);
                        ChunkWriteU16(ch, (uint16_t)lenfn, line);
                        ChunkWrite(ch, 1, line);
                    } else {
                        ChunkWrite(ch, OPLOADGLOBAL, line);
                        int lensid = AddStr(c, "Length");
                        ChunkWriteU16(ch, (uint16_t)lensid, line);
                        ChunkWrite(ch, OPCALLDYNAMIC, line);
                        ChunkWrite(ch, 1, line);
                    }
                    int slicefn = CompResolveGlobal(c, "slice", 0);
                    if (slicefn >= 0) {
                        ChunkWrite(ch, OPCALL, line);
                        ChunkWriteU16(ch, (uint16_t)slicefn, line);
                        ChunkWrite(ch, 3, line);
                    } else {
                        int slcid = AddStr(c, "slice");
                        ChunkWrite(ch, OPLOADGLOBAL, line);
                        ChunkWriteU16(ch, (uint16_t)slcid, line);
                        ChunkWrite(ch, OPCALLDYNAMIC, line);
                        ChunkWrite(ch, 3, line);
                    }
                    char resttmp[64];
                    snprintf(resttmp, sizeof(resttmp), "arrresttmp%d", c->current->localcount);
                    int restslot = CompAddLocal(c, resttmp, 0);
                    if (restslot >= 0) {
                        strcpy(c->current->locals[restslot].typename, "any");
                        ChunkWrite(ch, OPSTORE, line);
                        ChunkWriteU16(ch, (uint16_t)restslot, line);
                        EmitPatternCheck(c, pat->arrpat.patterns[i], restslot, failjumps, failcount);
                    }
                } else {
                    int elem_idx = (restidx >= 0 && i > restidx) ? i - 1 : i;
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    ChunkWrite(ch, OPPUSHINT, line);
                    ChunkWriteI64(ch, elem_idx, line);
                    ChunkWrite(ch, OPARRGET, line);
                    
                    char elemtmp[64];
                    snprintf(elemtmp, sizeof(elemtmp), "arrelemtmp%d", c->current->localcount);
                    int elemslot = CompAddLocal(c, elemtmp, 0);
                    if (elemslot >= 0) {
                        strcpy(c->current->locals[elemslot].typename, "any");
                        ChunkWrite(ch, OPSTORE, line);
                        ChunkWriteU16(ch, (uint16_t)elemslot, line);
                        EmitPatternCheck(c, pat->arrpat.patterns[i], elemslot, failjumps, failcount);
                    }
                }
            }
            break;
        }
        case NMEMBER: {
            int isadt = 0;
            if (pat->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pat->member.obj->sval) == 0) {
                        if (c->enums[i].isadt) {
                            isadt = 1;
                        }
                        break;
                    }
                }
            }
            if (isadt) {
                char variantname[256];
                snprintf(variantname, sizeof(variantname), "%s.%s", pat->member.obj->sval, pat->member.field);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int enumstr = AddStr(c, pat->member.obj->sval);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)enumstr, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int tagfid = AddStr(c, "$tag");
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)tagfid, line);
                
                int varstrid = AddStr(c, variantname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)varstrid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            } else {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                CompEmitExpr(c, pat);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            }
            break;
        }
        case NCALL: {
            int isadt = 0;
            char enumname[128] = "";
            char variantname[256] = "";
            if (pat->call.callee->type == NMEMBER && pat->call.callee->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pat->call.callee->member.obj->sval) == 0) {
                        if (c->enums[i].isadt) {
                            for (int m = 0; m < c->enums[i].count; m++) {
                                if (strcmp(c->enums[i].members[m], pat->call.callee->member.field) == 0) {
                                    isadt = 1;
                                    strncpy(enumname, c->enums[i].name, sizeof(enumname) - 1);
                                    snprintf(variantname, sizeof(variantname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            } else if (pat->call.callee->type == NIDENT) {
                const char *csval = pat->call.callee->sval;
                const char *sep = strstr(csval, "::");
                if (!sep) sep = strchr(csval, '.');
                if (sep) {
                    char pre[128];
                    size_t plen = (size_t)(sep - csval);
                    if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                    strncpy(pre, csval, plen);
                    pre[plen] = '\0';
                    const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                    for (int i = 0; i < c->enumcount; i++) {
                        if (strcmp(c->enums[i].name, pre) == 0 && c->enums[i].isadt) {
                            for (int m = 0; m < c->enums[i].count; m++) {
                                if (strcmp(c->enums[i].members[m], post) == 0) {
                                    isadt = 1;
                                    strncpy(enumname, c->enums[i].name, sizeof(enumname) - 1);
                                    snprintf(variantname, sizeof(variantname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    break;
                                }
                            }
                            if (isadt) break;
                        }
                    }
                } else if (strcmp(csval, "Some") == 0) {
                    isadt = 1;
                    strcpy(enumname, "Option");
                    strcpy(variantname, "Option.Some");
                } else {
                    for (int i = 0; i < c->enumcount; i++) {
                        if (c->enums[i].isadt) {
                            for (int m = 0; m < c->enums[i].count; m++) {
                                if (strcmp(c->enums[i].members[m], csval) == 0) {
                                    isadt = 1;
                                    strncpy(enumname, c->enums[i].name, sizeof(enumname) - 1);
                                    snprintf(variantname, sizeof(variantname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    break;
                                }
                            }
                            if (isadt) break;
                        }
                    }
                }
            }
            if (isadt) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int enumstr = AddStr(c, enumname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)enumstr, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int tagfid = AddStr(c, "$tag");
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)tagfid, line);
                
                int varstrid = AddStr(c, variantname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)varstrid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                for (int i = 0; i < pat->call.argc; i++) {
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    
                    char fieldname[32];
                    snprintf(fieldname, sizeof(fieldname), "field%d", i);
                    int fid = AddStr(c, fieldname);
                    ChunkWrite(ch, OPGETFIELD, line);
                    ChunkWriteU16(ch, (uint16_t)fid, line);
                    
                    char fieldtmp[64];
                    snprintf(fieldtmp, sizeof(fieldtmp), "adtfieldtmp%d", c->current->localcount);
                    int fieldslot = CompAddLocal(c, fieldtmp, 0);
                    if (fieldslot >= 0) {
                        strcpy(c->current->locals[fieldslot].typename, "any");
                        ChunkWrite(ch, OPSTORE, line);
                        ChunkWriteU16(ch, (uint16_t)fieldslot, line);
                        EmitPatternCheck(c, pat->call.args[i], fieldslot, failjumps, failcount);
                    }
                }
            } else {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                CompEmitExpr(c, pat);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            }
            break;
        }
        default: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            CompEmitExpr(c, pat);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            break;
        }
    }
}
static void EmitStructMetadata(Compiler *c, Node *n) {
    /* Safe stub: no bytecode emitted.
     * Derive macro metadata is available at runtime via the reflection
     * API (fields(), has(), get(), set()) which already works without
     * any extra bytecode here.  The previous implementation generated
     * malformed append() call sequences that corrupted the VM stack.
     * A proper implementation should be added later using array-literal
     * opcodes (OPNEWARR with inline element count) once the exact
     * operand contract of OPNEWARR is confirmed. */
    (void)c; (void)n;
}

static int MatchStrMatchesVariant(const char *name, const char *variant) {
    if (!name || !variant) return 0;
    if (strcmp(name, variant) == 0) return 1;
    size_t nlen = strlen(name);
    size_t vlen = strlen(variant);
    if (nlen > vlen + 1 && strcmp(name + (nlen - vlen), variant) == 0) {
        if (name[nlen - vlen - 1] == '.' ||
            (nlen > vlen + 2 && name[nlen - vlen - 1] == ':' && name[nlen - vlen - 2] == ':')) {
            return 1;
        }
    }
    return 0;
}

static int MatchPatternMatchesVariant(Node *pat, const char *variant) {
    if (!pat) return 0;
    if (pat->type == NCALL) {
        if (pat->call.callee->type == NMEMBER) return MatchStrMatchesVariant(pat->call.callee->member.field, variant);
        if (pat->call.callee->type == NIDENT) return MatchStrMatchesVariant(pat->call.callee->sval, variant);
    } else if (pat->type == NMEMBER) {
        return MatchStrMatchesVariant(pat->member.field, variant);
    } else if (pat->type == NIDENT) {
        return MatchStrMatchesVariant(pat->sval, variant);
    } else if (pat->type == NSTRUCTPAT) {
        if (pat->structpat.name) return MatchStrMatchesVariant(pat->structpat.name, variant);
    } else if (pat->type == NORPAT) {
        return MatchPatternMatchesVariant(pat->orpat.left, variant) || MatchPatternMatchesVariant(pat->orpat.right, variant);
    }
    return 0;
}

static int emit_depth = 0;
static void EmitNodeInternal(Compiler *c, Node *n);

void CompEmitNode(Compiler *c, Node *n) {
    if (!n) return;
    emit_depth++;
    if (emit_depth > 500) {
        fprintf(stderr, "INFINITE RECURSION in emitnode: type=%d, line=%d\n", n->type, n->line);
        exit(1);
    }
    EmitNodeInternal(c, n);
    emit_depth--;
}

static void EmitNodeInternal(Compiler *c, Node *n) {
    if(!n) return;
    Chunk *ch=&c->current->chunk;
    switch(n->type){
        case NSELECT: {
            int count = n->selectn.count;
            int has_default = n->selectn.defaultbody != NULL;
            
            for (int i = 0; i < count; i++) {
                Node *cnode = n->selectn.cases[i];
                if (cnode->type == NVARDECL) {
                    Node *init = cnode->decl.init;
                    CompEmitExpr(c, init->call.args[0]);
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 0, n->line);
                } else if (cnode->type == NCALL && cnode->call.callee->type == NIDENT && !strcmp(cnode->call.callee->sval, "Receive")) {
                    CompEmitExpr(c, cnode->call.args[0]);
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 0, n->line);
                } else if (cnode->type == NCALL && cnode->call.callee->type == NIDENT && !strcmp(cnode->call.callee->sval, "send")) {
                    CompEmitExpr(c, cnode->call.args[0]);
                    CompEmitExpr(c, cnode->call.args[1]);
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 1, n->line);
                } else {
                    CompError(c, n->line, "select case must be a channel send or recv operation");
                }
            }
            
            ChunkWrite(ch, OPSELECT, n->line);
            ChunkWriteU16(ch, (uint16_t)count, n->line);
            ChunkWrite(ch, (uint8_t)has_default, n->line);
            
            int *jump_offsets = malloc(count * sizeof(int));
            for (int i = 0; i < count; i++) {
                jump_offsets[i] = ch->count;
                ChunkWriteU16(ch, 0, n->line);
            }
            int default_jump_offset = -1;
            if (has_default) {
                default_jump_offset = ch->count;
                ChunkWriteU16(ch, 0, n->line);
            }
            
            int end_jumps_cap = 16, end_jumps_count = 0;
            int *end_jumps = malloc(end_jumps_cap * sizeof(int));
            
            for (int i = 0; i < count; i++) {
                int case_pc = ch->count;
                int rel_jump = case_pc - (jump_offsets[i] + 2);
                ch->code[jump_offsets[i]] = (rel_jump >> 8) & 0xFF;
                ch->code[jump_offsets[i] + 1] = rel_jump & 0xFF;
                
                Node *cnode = n->selectn.cases[i];
                if (cnode->type == NVARDECL) {
                    int slot = CompAddLocal(c, cnode->decl.name, 0);
                    strcpy(c->current->locals[slot].typename, "any");
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)slot, n->line);
                } else {
                    ChunkWrite(ch, OPPOP, n->line);
                }
                
                CompEmitNode(c, n->selectn.bodies[i]);
                
                if (end_jumps_count == end_jumps_cap) {
                    end_jumps_cap *= 2;
                    end_jumps = realloc(end_jumps, end_jumps_cap * sizeof(int));
                }
                end_jumps[end_jumps_count++] = ChunkEmitJump(ch, OPJUMP, n->line);
            }
            
            if (has_default) {
                int def_pc = ch->count;
                int rel_jump = def_pc - (default_jump_offset + 2);
                ch->code[default_jump_offset] = (rel_jump >> 8) & 0xFF;
                ch->code[default_jump_offset + 1] = rel_jump & 0xFF;
                
                ChunkWrite(ch, OPPOP, n->line);
                CompEmitNode(c, n->selectn.defaultbody);
                
                if (end_jumps_count == end_jumps_cap) {
                    end_jumps_cap *= 2;
                    end_jumps = realloc(end_jumps, end_jumps_cap * sizeof(int));
                }
                end_jumps[end_jumps_count++] = ChunkEmitJump(ch, OPJUMP, n->line);
            }
            
            for (int j = 0; j < end_jumps_count; j++) {
                ChunkPatchJump(ch, end_jumps[j]);
            }
            
            free(jump_offsets);
            free(end_jumps);
            break;
        }
        case NMATCH: {
            const char *exprtype = CompInferExprType(c, n->match.expr);
            int enumidx = -1;
            for (int i = 0; i < c->enumcount; i++) {
                if (strcmp(c->enums[i].name, exprtype) == 0) {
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
                            if (MatchPatternMatchesVariant(n->match.patterns[i], en->members[m])) {
                                matched = 1; break;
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
                        snprintf(warnmsg, sizeof(warnmsg), "Non-exhaustive match on '%s': missing variants: %s", en->name, missingbuf);
                        if (gStrictTypes) {
                            CompError(c, n->line, warnmsg);
                        } else {
                            CompWarning(c, n->line, warnmsg);
                        }
                    }
                }
            }

            CompEmitExpr(c, n->match.expr);
            int tmpslot = CompAddLocal(c, "matchtmp", 0);
            if (tmpslot < 0) break;
            strcpy(c->current->locals[tmpslot].typename, "any");
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            int *endjumps = malloc(n->match.count * sizeof(int));
            int endjumpcount = 0;
            
            for (int i = 0; i < n->match.count; i++) {
                c->current->scopedepth++;
                int localstart = c->current->localcount;
                
                int armfails[256];
                int armfailcount = 0;
                
                EmitPatternCheck(c, n->match.patterns[i], tmpslot, armfails, &armfailcount);
                
                if (n->match.guards[i]) {
                    CompEmitExpr(c, n->match.guards[i]);
                    armfails[armfailcount++] = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
                }
                
                Node *bnode = n->match.bodies[i];
                if (bnode->type == NEXPRSTMT) {
                    CompEmitExpr(c, bnode->single.expr);
                } else {
                    CompEmitNode(c, bnode);
                }
                
                endjumps[endjumpcount++] = ChunkEmitJump(ch, OPJUMP, n->line);
                
                for (int j = 0; j < armfailcount; j++) {
                    ChunkPatchJump(ch, armfails[j]);
                }
                
                c->current->scopedepth--;
                c->current->localcount = localstart;
            }
            
            for (int j = 0; j < endjumpcount; j++) {
                ChunkPatchJump(ch, endjumps[j]);
            }
            free(endjumps);
            
            c->current->localcount--;
            break;
        }
        case NNURSERY: {
            const char *nvar = (n->nursery.name && strlen(n->nursery.name) > 0) ? n->nursery.name : "n";
            int nslot = CompAddLocal(c, nvar, 0);
            if (nslot >= 0) strcpy(c->current->locals[nslot].typename, "Nursery");
            
            int newfn = CompResolveGlobal(c, "NurseryNew", 0);
            if (newfn >= 0) {
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)newfn, n->line);
                ChunkWrite(ch, 0, n->line);
            } else {
                int tid = AddStr(c, "Nursery");
                ChunkWrite(ch, OPNEWSTRUCT, n->line);
                ChunkWriteU16(ch, (uint16_t)tid, n->line);
            }
            if (nslot >= 0) {
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)nslot, n->line);
            } else {
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            if (n->nursery.body) {
                CompEmitNode(c, n->nursery.body);
            }
            if (nslot >= 0) {
                int waitfn = CompResolveGlobal(c, "NurseryWaitAll", 0);
                if (waitfn >= 0) {
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)nslot, n->line);
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)waitfn, n->line);
                    ChunkWrite(ch, 1, n->line);
                    ChunkWrite(ch, OPPOP, n->line);
                }
            }
            break;
        }
        case NREGION: {
            const char *rvar = (n->region.name && strlen(n->region.name) > 0) ? n->region.name : "region";
            int rslot = CompAddLocal(c, rvar, 0);
            if (rslot >= 0) strcpy(c->current->locals[rslot].typename, "RegionScope");
            
            int newfn = CompResolveGlobal(c, "RegionNew", 0);
            if (newfn >= 0) {
                int strid = AddStr(c, rvar);
                ChunkWrite(ch, OPPUSHSTR, n->line);
                ChunkWriteU16(ch, (uint16_t)strid, n->line);
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)newfn, n->line);
                ChunkWrite(ch, 1, n->line);
            } else {
                int tid = AddStr(c, "RegionScope");
                ChunkWrite(ch, OPNEWSTRUCT, n->line);
                ChunkWriteU16(ch, (uint16_t)tid, n->line);
            }
            if (rslot >= 0) {
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)rslot, n->line);
            } else {
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            if (n->region.body) {
                CompEmitNode(c, n->region.body);
            }
            if (rslot >= 0) {
                int exitfn = CompResolveGlobal(c, "RegionExit", 0);
                if (exitfn >= 0) {
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)rslot, n->line);
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)exitfn, n->line);
                    ChunkWrite(ch, 1, n->line);
                    ChunkWrite(ch, OPPOP, n->line);
                }
            }
            break;
        }
        case NUNSAFE: {
            int prev_unsafe = c->is_unsafe_block;
            c->is_unsafe_block = 1;
            int prev_borrow = c->borrow_checker_enabled;
            c->borrow_checker_enabled = 0;
            CompEmitNode(c, n->single.expr);
            c->borrow_checker_enabled = prev_borrow;
            c->is_unsafe_block = prev_unsafe;
            break;
        }
        case NEXPRSTMT:
            CompEmitExpr(c,n->single.expr);
            if (c->isrepl && c->current->scopedepth == 0) {
                ChunkWrite(ch,OPPRINTREPL,n->line);
            } else {
                if (c->is_static_mode ||
                    (n->single.expr && (n->single.expr->type == NINT || n->single.expr->type == NFLOAT ||
                                        n->single.expr->type == NBOOL))) {
                    ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
                } else {
                    ChunkWrite(ch,OPPOP,n->line);
                }
            }
            break;
        case NPRINT:
            CompEmitExpr(c,n->single.expr);
            ChunkWrite(ch,OPPRINTLN,n->line);
            break;
        case NINPUT: {
            uint16_t flags = 0;
            if (n->single.expr) {
                CompEmitExpr(c, n->single.expr);
                flags |= 1;
            }
            ChunkWrite(ch, OPINPUTSTR, n->line);
            ChunkWriteU16(ch, flags, n->line);

            if (n->single.var) {
                int slot = CompResolveLocal(c, n->single.var);
                if (slot >= 0) {
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)slot, n->line);
                } else {
                    int sid = AddStr(c, n->single.var);
                    ChunkWrite(ch, OPSTOREGLOBAL, n->line);
                    ChunkWriteU16(ch, (uint16_t)sid, n->line);
                }
            } else {
                ChunkWrite(ch, OPPOP, n->line);
            }
            break;
        }
        case NDESTRUCTARR: {
            CompEmitExpr(c, n->destructarr.value);
            
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);
            strcpy(c->current->locals[tmpslot].typename, "any");
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            for (int i = 0; i < n->destructarr.count; i++) {
                int varslot = CompAddLocal(c, n->destructarr.names[i], 0);
                strcpy(c->current->locals[varslot].typename, "any");
                
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                ChunkWrite(ch, OPPUSHINT, n->line);
                ChunkWriteI64(ch, i, n->line);
                
                ChunkWrite(ch, OPARRGET, n->line);
                
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)varslot, n->line);
            }
            break;
        }
        case NDESTRUCTOBJ: {
            CompEmitExpr(c, n->destructobj.value);
            
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);
            strcpy(c->current->locals[tmpslot].typename, "any");
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            for (int i = 0; i < n->destructobj.count; i++) {
                int varslot = CompAddLocal(c, n->destructobj.aliases[i], 0);
                strcpy(c->current->locals[varslot].typename, "any");
                
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                int fid = AddStr(c, n->destructobj.keys[i]);
                ChunkWrite(ch, OPGETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
                
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)varslot, n->line);
            }
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            int isconst = n->decl.isconstflag;
            if (n->type == NVARDECL && gImmutableByDefault) {
                isconst = 1;
            }
            if (isconst && n->decl.name && c->const_global_count < 512) {
                int cgi = c->const_global_count;
                strncpy(c->const_globals[cgi], n->decl.name, 127);
                c->const_globals[cgi][127] = '\0';
                c->const_vals[cgi].kind = 0;
                c->const_vals[cgi].ival = 0;
                c->const_vals[cgi].fval = 0.0;
                c->const_vals[cgi].sval[0] = '\0';
                if (n->decl.init) {
                    if (n->decl.init->type == NINT) {
                        c->const_vals[cgi].kind = 1;
                        c->const_vals[cgi].ival = n->decl.init->ival;
                    } else if (n->decl.init->type == NFLOAT) {
                        c->const_vals[cgi].kind = 2;
                        c->const_vals[cgi].fval = n->decl.init->fval;
                    } else if (n->decl.init->type == NSTR && n->decl.init->sval) {
                        c->const_vals[cgi].kind = 3;
                        strncpy(c->const_vals[cgi].sval, n->decl.init->sval, 127);
                        c->const_vals[cgi].sval[127] = '\0';
                    } else if (n->decl.init->type == NBOOL && n->decl.init->sval) {
                        c->const_vals[cgi].kind = 4;
                        c->const_vals[cgi].ival = (strcmp(n->decl.init->sval, "true") == 0) ? 1 : 0;
                    } else if (n->decl.init->type == NNULL) {
                        c->const_vals[cgi].kind = 5;
                    }
                }
                c->const_global_count++;
            }
            const char *expectedtype = n->decl.tname ? n->decl.tname : "any";
            const char *actualtype = "null";
            if (n->decl.init) {
                actualtype = CompInferExprType(c, n->decl.init);
            }
            if (strcmp(expectedtype, "any") == 0 && strcmp(actualtype, "any") != 0 && strcmp(actualtype, "null") != 0) {
                expectedtype = actualtype;
            }
            if (c->type_checking_enabled && !CompTypesCompatible(c, expectedtype, actualtype)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "TypeError: declared type '%s' does not match initializer type '%s'", expectedtype, actualtype);
                CompAppendUnionDetails(buf, sizeof(buf), expectedtype);
                CompError(c, n->line, buf);
            } else if (strchr(expectedtype, '{')) {
                CompChkRefConst(c, expectedtype, n->line, n->decl.init);
            }
            int slot = CompAddLocal(c, n->decl.name, isconst);
            if (slot >= 0) {
                if (n->decl.init && n->decl.init->type == NSTRUCTINIT && n->decl.init->structinit.typename) {
                    strncpy(c->current->locals[slot].typename, n->decl.init->structinit.typename, 63);
                } else {
                    strncpy(c->current->locals[slot].typename, expectedtype, 63);
                }
            }
            if(n->decl.init) CompEmitExpr(c,n->decl.init);
            else ChunkWrite(ch,OPPUSHNULL,n->line);
            if (strchr(expectedtype, '{')) {
                CompEmitRefCheck(c, expectedtype, n->line, n->decl.init);
            }
            if (strchr(expectedtype, '&')) {
                int tid = AddStr(c, expectedtype);
                ChunkWrite(ch, OPPUSHSTR, n->line);
                ChunkWriteU16(ch, (uint16_t)tid, n->line);
                int fnid = CompResolveGlobal(c, "CheckIntersect", 0);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch,(uint16_t)fnid,n->line);
                    ChunkWrite(ch, 2, n->line);
                }
            }
            if (n->decl.init && n->decl.init->type == NIDENT) {
                int rslot = CompResolveLocal(c, n->decl.init->sval);
                if (rslot >= 0) {
                    const char *type = c->current->locals[rslot].typename;
                    if (CompIsNonPrimitiveType(type)) {
                        c->current->locals[rslot].ismoved = 1;
                    }
                }
            }
            ChunkWrite(ch,OPSTORE,n->line);
            ChunkWriteU16(ch,(uint16_t)slot,n->line);
            if (c->current == c->fns[0] && c->current->scopedepth == 0 && n->decl.name) {
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)slot, n->line);
                ChunkWrite(ch, OPSTOREGLOBAL, n->line);
                int gsid = AddStr(c, n->decl.name);
                ChunkWriteU16(ch, (uint16_t)gsid, n->line);
            }
            break;
        }
        case NASSIGN:
            CompEmitExpr(c,n);     // pop result since assign is an expression
            ChunkWrite(ch,OPPOP,n->line);
            break;
        case NIF: {
            CompEmitExpr(c,n->ifn.cond);
            int elsejump=ChunkEmitJump(ch,OPJUMPIFFALSE,n->line);
            
            int narrowedslot = -1;
            char originaltype[64] = "";
            if (n->ifn.cond->type == NBINOP) {
                Node *left = n->ifn.cond->binop.left;
                Node *right = n->ifn.cond->binop.right;
                const char *op = n->ifn.cond->binop.op;
                
                if (left->type == NIDENT) {
                    int slot = CompResolveLocal(c, left->sval);
                    if (slot >= 0) {
                        char rstr[128];
                        CompGetNodeStr(right, rstr, sizeof(rstr));
                        if (strcmp(rstr, "?") != 0) {
                            narrowedslot = slot;
                            CompSafeCopy(originaltype, sizeof(originaltype), c->current->locals[slot].typename);
                            
                            char baseclean[64];
                            CompSafeCopy(baseclean, sizeof(baseclean), originaltype);
                            char *brace = strchr(baseclean, '{');
                            if (brace) *brace = '\0';
                            
                            char narrowed[512];
                            snprintf(narrowed, sizeof(narrowed),
                                     "%s{_narrow_%.63s: _narrow_%.63s %.16s %s}",
                                     baseclean, left->sval, left->sval, op, rstr);
                            CompSafeCopy(c->current->locals[slot].typename,
                                         sizeof(c->current->locals[slot].typename),
                                         narrowed);
                        }
                    }
                } else if (right->type == NIDENT) {
                    int slot = CompResolveLocal(c, right->sval);
                    if (slot >= 0) {
                        char lstr[128];
                        CompGetNodeStr(left, lstr, sizeof(lstr));
                        if (strcmp(lstr, "?") != 0) {
                            narrowedslot = slot;
                            CompSafeCopy(originaltype, sizeof(originaltype), c->current->locals[slot].typename);
                            
                            char baseclean[64];
                            CompSafeCopy(baseclean, sizeof(baseclean), originaltype);
                            char *brace = strchr(baseclean, '{');
                            if (brace) *brace = '\0';
                            
                            char narrowed[512];
                            snprintf(narrowed, sizeof(narrowed),
                                     "%s{_narrow_%.63s: %s %.16s _narrow_%.63s}",
                                     baseclean, right->sval, lstr, op, right->sval);
                            CompSafeCopy(c->current->locals[slot].typename,
                                         sizeof(c->current->locals[slot].typename),
                                         narrowed);
                        }
                    }
                }
            }
            
            CompEmitNode(c,n->ifn.then);
            
            if (narrowedslot >= 0) {
                CompSafeCopy(c->current->locals[narrowedslot].typename,
                             sizeof(c->current->locals[narrowedslot].typename),
                             originaltype);
            }
            if(n->ifn.els){
                int endjump=ChunkEmitJump(ch,OPJUMP,n->line);
                ChunkPatchJump(ch,elsejump);
                CompEmitNode(c,n->ifn.els);
                ChunkPatchJump(ch,endjump);
            } else {
                ChunkPatchJump(ch,elsejump);
            }
            break;
        }
        case NWHILE: {
            if (c->loopdepth >= 128) {
                fprintf(stderr, "Compiler error on line %d: maximum loop nesting depth (128) exceeded\n", n->line);
                c->haderror = 1;
                break;
            }
            int l_idx = c->loopdepth++;
            c->loopstarts[l_idx] = ch->count;
            c->loopbreakcounts[l_idx] = 0;
            c->loopcontinuecounts[l_idx] = 0;
            c->loopscopes[l_idx] = c->current->scopedepth;
            
            int loopstart = ch->count;
            if (n->whilen.inv_count > 0) {
                for (int i = 0; i < n->whilen.inv_count; i++) {
                    CompileContractCheck(c, n->whilen.invariants[i], "InvariantViolated", n->line);
                }
            }
            CompEmitExpr(c, n->whilen.cond);
            int exitjump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            CompEmitNode(c, n->whilen.body);
            
            ChunkWrite(ch, OPJUMP, n->line);
            int32_t back = (int32_t)(loopstart - ch->count - 4);
            ChunkWriteI32(ch, back, n->line);
            
            ChunkPatchJump(ch, exitjump);
            
            for (int i = 0; i < c->loopcontinuecounts[l_idx]; i++) {
                int offset = c->loopcontinues[l_idx][i];
                int32_t diff = (int32_t)(loopstart - offset - 4);
                ch->code[offset  ] = (uint8_t)((diff >> 24) & 0xFF);
                ch->code[offset+1] = (uint8_t)((diff >> 16) & 0xFF);
                ch->code[offset+2] = (uint8_t)((diff >> 8) & 0xFF);
                ch->code[offset+3] = (uint8_t)(diff & 0xFF);
            }
            for (int i = 0; i < c->loopbreakcounts[l_idx]; i++) {
                ChunkPatchJump(ch, c->loopbreaks[l_idx][i]);
            }
            c->loopdepth--;
            break;
        }
        case NFOR: {
            if (c->loopdepth >= 128) {
                fprintf(stderr, "Compiler error on line %d: maximum loop nesting depth (128) exceeded\n", n->line);
                c->haderror = 1;
                break;
            }
            c->current->scopedepth++;
            if (n->forn.init) CompEmitNode(c, n->forn.init);
            
            int l_idx = c->loopdepth++;
            c->loopstarts[l_idx] = ch->count;
            c->loopbreakcounts[l_idx] = 0;
            c->loopcontinuecounts[l_idx] = 0;
            c->loopscopes[l_idx] = c->current->scopedepth;
            
            int loopstart = ch->count;
            if (n->forn.inv_count > 0) {
                for (int i = 0; i < n->forn.inv_count; i++) {
                    CompileContractCheck(c, n->forn.invariants[i], "InvariantViolated", n->line);
                }
            }
            int exitjump = -1;
            if (n->forn.cond) {
                CompEmitExpr(c, n->forn.cond);
                exitjump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            }
            CompEmitNode(c, n->forn.body);
            
            int continue_target = ch->count;
            if (n->forn.post) {
                CompEmitExpr(c, n->forn.post);
                ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
            }
            
            ChunkWrite(ch, OPJUMP, n->line);
            int32_t back = (int32_t)(loopstart - ch->count - 4);
            ChunkWriteI32(ch, back, n->line);
            
            if (exitjump >= 0) ChunkPatchJump(ch, exitjump);
            
            for (int i = 0; i < c->loopcontinuecounts[l_idx]; i++) {
                int offset = c->loopcontinues[l_idx][i];
                int32_t diff = (int32_t)(continue_target - offset - 4);
                ch->code[offset  ] = (uint8_t)((diff >> 24) & 0xFF);
                ch->code[offset+1] = (uint8_t)((diff >> 16) & 0xFF);
                ch->code[offset+2] = (uint8_t)((diff >> 8) & 0xFF);
                ch->code[offset+3] = (uint8_t)(diff & 0xFF);
            }
            for (int i = 0; i < c->loopbreakcounts[l_idx]; i++) {
                ChunkPatchJump(ch, c->loopbreaks[l_idx][i]);
            }
            c->loopdepth--;
            c->current->scopedepth--;
            break;
        }
        case NBREAK: {
            if (c->loopdepth > 0) {
                int l_idx = c->loopdepth - 1;
                int loop_scope = c->loopscopes[l_idx];
                for (int d = c->current->scopedepth; d > loop_scope; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPLOAD, n->line);
                                ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, 1, n->line);
                                ChunkWrite(ch, OPPOP, n->line);
                            }
                        }
                    }
                }
                if (c->loopbreakcounts[l_idx] < 128) {
                    int offset = ChunkEmitJump(ch, OPJUMP, n->line);
                    c->loopbreaks[l_idx][c->loopbreakcounts[l_idx]++] = offset;
                } else {
                    CompError(c, n->line, "Too many breaks in loop");
                }
            } else {
                CompError(c, n->line, "break statement outside of loop");
            }
            break;
        }
        case NCONTINUE: {
            if (c->loopdepth > 0) {
                int l_idx = c->loopdepth - 1;
                int loop_scope = c->loopscopes[l_idx];
                for (int d = c->current->scopedepth; d > loop_scope; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPLOAD, n->line);
                                ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, 1, n->line);
                                ChunkWrite(ch, OPPOP, n->line);
                            }
                        }
                    }
                }
                if (c->loopcontinuecounts[l_idx] < 128) {
                    int offset = ChunkEmitJump(ch, OPJUMP, n->line);
                    c->loopcontinues[l_idx][c->loopcontinuecounts[l_idx]++] = offset;
                } else {
                    CompError(c, n->line, "Too many continues in loop");
                }
            } else {
                CompError(c, n->line, "continue statement outside of loop");
            }
            break;
        }
        case NRETURN: {
            Node *fn_ast = c->current->ast;
            if (fn_ast && fn_ast->type == NFNDECL && fn_ast->fn.ens_count > 0) {
                if (n->single.expr) {
                    CompEmitExpr(c, n->single.expr);
                } else {
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                }
                int res_slot = CompResolveLocal(c, "result");
                if (res_slot >= 0) {
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)res_slot, n->line);
                } else {
                    ChunkWrite(ch, OPPOP, n->line);
                }
                for (int i = 0; i < fn_ast->fn.ens_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PostconditionViolated: %s failed", fn_ast->fn.name);
                    CompileContractCheck(c, fn_ast->fn.ensures[i], err_msg, n->line);
                }
                if (res_slot >= 0) {
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)res_slot, n->line);
                } else {
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                }
                for (int d = c->current->scopedepth; d >= 0; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved && strcmp(l->name, "result") != 0) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPLOAD, n->line);
                                ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, 1, n->line);
                                ChunkWrite(ch, OPPOP, n->line);
                            }
                        }
                    }
                }
                ChunkWrite(ch, OPRETURNVAL, n->line);
                break;
            }


            if (c->type_checking_enabled && strcmp(c->current->name, "__main__") != 0) {
                const char *expected = c->current->rettype;
                const char *actual = "void";
                if (n->single.expr) {
                    actual = CompInferExprType(c, n->single.expr);
                }
                if (!CompTypesCompatible(c, expected, actual)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "TypeError: function '%s' expects return type '%s', got '%s'", c->current->name, expected, actual);
                    CompAppendUnionDetails(buf, sizeof(buf), expected);
                    CompError(c, n->line, buf);
                } else if (strchr(expected, '{')) {
                    CompChkRefConst(c, expected, n->line, n->single.expr);
                }
            }

            if(n->single.expr && n->single.expr->type == NCALL && !strchr(c->current->rettype, '{') && c->current->defer_count == 0 && c->current->errdefer_count == 0) {
                Node *call = n->single.expr;
                for(int i=0; i<call->call.argc; i++) CompEmitExpr(c, call->call.args[i]);
                
                for (int d = c->current->scopedepth; d >= 0; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPLOAD, n->line);
                                ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, 1, n->line);
                                ChunkWrite(ch, OPPOP, n->line);
                            }
                        }
                    }
                }

                if(call->call.callee->type == NIDENT) {
                    int slot = CompResolveLocal(c, call->call.callee->sval);
                    if(slot >= 0) {
                        ChunkWrite(ch, OPLOAD, call->line);
                        ChunkWriteU16(ch, (uint16_t)slot, call->line);
                        ChunkWrite(ch, OPTAILCALL, call->line);
                        ChunkWriteU16(ch, 65535, call->line);
                        ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                    } else {
                        int fnid = CompResolveGlobal(c, call->call.callee->sval, 0);
                        if(fnid >= 0) {
                            ChunkWrite(ch, OPTAILCALL, call->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, call->line);
                            int gsid = AddStr(c, call->call.callee->sval);
                            ChunkWriteU16(ch, (uint16_t)gsid, call->line);
                            ChunkWrite(ch, OPTAILCALL, call->line);
                            ChunkWriteU16(ch, 65535, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        }
                    }
                } else {
                    CompEmitExpr(c, call->call.callee);
                    ChunkWrite(ch, OPTAILCALL, call->line);
                    ChunkWriteU16(ch, 65535, call->line);
                    ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                }
            } else if(n->single.expr){
                CompEmitExpr(c,n->single.expr);
                if (n->single.expr && n->single.expr->type == NIDENT) {
                    int rslot = CompResolveLocal(c, n->single.expr->sval);
                    if (rslot >= 0) {
                        const char *type = c->current->locals[rslot].typename;
                        if (CompIsNonPrimitiveType(type)) {
                            c->current->locals[rslot].ismoved = 1;
                        }
                    }
                }
                if (strchr(c->current->rettype, '{')) {
                    CompEmitRefCheck(c, c->current->rettype, n->line, n->single.expr);
                }

                int has_defer = (c->current->defer_count > 0 || c->current->errdefer_count > 0);
                if (has_defer) {
                    int ret_slot = c->current->localcount;
                    c->current->locals[ret_slot].slot = ret_slot;
                    snprintf(c->current->locals[ret_slot].name, 64, "$ret_def_%d", n->line);
                    c->current->locals[ret_slot].depth = c->current->scopedepth;
                    c->current->localcount++;
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)ret_slot, n->line);

                    if (c->current->errdefer_count > 0) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)ret_slot, n->line);
                        ChunkWrite(ch, OPISERR, n->line);
                        int skip_err = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
                        for (int i = c->current->errdefer_count - 1; i >= 0; i--) {
                            CompEmitNode(c, c->current->errdefers[i]);
                        }
                        ChunkPatchJump(ch, skip_err);
                    }

                    for (int i = c->current->defer_count - 1; i >= 0; i--) {
                        CompEmitNode(c, c->current->defers[i]);
                    }

                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)ret_slot, n->line);
                }

                for (int d = c->current->scopedepth; d >= 0; d--) {
                    for (int i = c->current->localcount - 1; i >= 0; i--) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            int fnid = ResolveDropFn(c, l->typename);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPLOAD, n->line);
                                ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, 1, n->line);
                                ChunkWrite(ch, OPPOP, n->line);
                                l->ismoved = 1;
                            }
                        }
                    }
                }

                ChunkWrite(ch,OPRETURNVAL,n->line);
            } else {
                for (int i = c->current->defer_count - 1; i >= 0; i--) {
                    CompEmitNode(c, c->current->defers[i]);
                }

                for (int d = c->current->scopedepth; d >= 0; d--) {
                    for (int i = c->current->localcount - 1; i >= 0; i--) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            int fnid = ResolveDropFn(c, l->typename);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPLOAD, n->line);
                                ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, 1, n->line);
                                ChunkWrite(ch, OPPOP, n->line);
                                l->ismoved = 1;
                            }
                        }
                    }
                }

                ChunkWrite(ch,OPRETURN,n->line);
            }
            break;
        }
        case NRESUME: {
            if (n->resumen.expr) {
                CompEmitExpr(c, n->resumen.expr);
                ChunkWrite(ch, OPRETURNVAL, n->line);
            } else {
                ChunkWrite(ch, OPPUSHNULL, n->line);
                ChunkWrite(ch, OPRETURNVAL, n->line);
            }
            break;
        }
        case NBLOCK: {
            c->current->scopedepth++;
            for(int i=0;i<n->block.count;i++) CompEmitNode(c,n->block.stmts[i]);
            while (c->current->defer_count > 0 && c->current->defer_depths[c->current->defer_count - 1] == c->current->scopedepth) {
                c->current->defer_count--;
                CompEmitNode(c, c->current->defers[c->current->defer_count]);
            }
            for (int i = c->current->localcount - 1; i >= 0; i--) {
                Local *l = &c->current->locals[i];
                if (l->depth == c->current->scopedepth && !l->ismoved) {
                    int fnid = ResolveDropFn(c, l->typename);
                    if (fnid >= 0) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                        ChunkWrite(ch, OPCALL, n->line);
                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                        ChunkWrite(ch, 1, n->line);
                        ChunkWrite(ch, OPPOP, n->line);
                        l->ismoved = 1;
                    } else if (c->is_static_mode) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                        ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
                        l->ismoved = 1;
                    }
                }
            }
            while (c->current->errdefer_count > 0 && c->current->errdefer_depths[c->current->errdefer_count - 1] == c->current->scopedepth) {
                c->current->errdefer_count--;
            }
            c->current->scopedepth--;
            break;
        }
        case NDEFER: {
            if (c->current && c->current->defer_count < 64) {
                c->current->defers[c->current->defer_count] = n->single.expr;
                c->current->defer_depths[c->current->defer_count] = c->current->scopedepth;
                c->current->defer_count++;
            }
            break;
        }
        case NERRDEFER: {
            if (c->current && c->current->errdefer_count < 64) {
                c->current->errdefers[c->current->errdefer_count] = n->single.expr;
                c->current->errdefer_depths[c->current->errdefer_count] = c->current->scopedepth;
                c->current->errdefer_count++;
            }
            break;
        }
        case NMACRODECL: {
            CompEmitExpr(c, n);
            break;
        }
        case NFNDECL: {
            if (n->fn.isgen) {
                DesugArgEn(c, n);
            }
            char *dot = strchr(n->fn.name, '.');
            if (dot) {
                int structnamelen = (int)(dot - n->fn.name);
                char structname[128];
                if (structnamelen < 127) {
                    strncpy(structname, n->fn.name, structnamelen);
                    structname[structnamelen] = '\0';
                    int structidx = -1;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, structname) == 0) {
                            structidx = i;
                            break;
                        }
                    }
                    if (structidx >= 0) {
                        CompilerStruct *s = &c->structs[structidx];
                        char *methodname = dot + 1;
                        int exists = 0;
                        for (int j = 0; j < s->fc; j++) {
                            if (strcmp(s->fnames[j], methodname) == 0) {
                                exists = 1;
                                break;
                            }
                        }
                        if (!exists) {
                            s->fnames = realloc(s->fnames, (s->fc + 1) * sizeof(char*));
                            s->ftypes = realloc(s->ftypes, (s->fc + 1) * sizeof(char*));
                            s->fnames[s->fc] = strdup(methodname);
                            
                            char sig[512] = "fn(";
                            for (int p = 0; p < n->fn.pc; p++) {
                                if (n->fn.ptypes && n->fn.ptypes[p]) {
                                    strcat(sig, n->fn.ptypes[p]);
                                } else {
                                    strcat(sig, "any");
                                }
                                if (p + 1 < n->fn.pc) strcat(sig, ",");
                            }
                            strcat(sig, ")->");
                            if (n->fn.ret) {
                                strcat(sig, n->fn.ret);
                            } else {
                                strcat(sig, "any");
                            }
                            s->ftypes[s->fc] = strdup(sig);
                            s->fc++;
                        }
                    }
                }
            }
            if (n->fn.tpc > 0) {
                if (c->templatecount >= 128) {
                    CompError(c, n->line, "Too many templates registered");
                    break;
                }
                COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                strncpy(t->name, n->fn.name, 127);
                t->ast = NodeCopy(n);
                break;
            }
            VerifyFnContracts(c, n);
            FnProto *parent=c->current;
            /* Apply namespace mangling */
            char *mangled = CompMangleName(c, n->fn.name);
            const char *fn_reg_name = mangled ? mangled : n->fn.name;
            /* Determine effective visibility for registration */
            int fn_vis = n->fn.visibility;
            if (fn_vis == VIS_DEFAULT) {
                fn_vis = (c->current_namespace[0] != '\0') ? VIS_PRIVATE : VIS_PUB;
            }
            CompRegisterSymbol(c, fn_reg_name, fn_vis, c->currentfilepath, c->current_namespace);
            FnProto *fn = NULL;
            for (int i = 0; i < c->fncount; i++) {
                if (c->fns[i] && strcmp(c->fns[i]->name, fn_reg_name) == 0) {
                    fn = c->fns[i];
                    break;
                }
            }
            if(!fn) {
                fn=CompNewFn(c, fn_reg_name);
            }
            if (mangled) {
                free(mangled);
            }
            if(!fn) {
                break;
            }
            fn->ast = n;
            fn->paramcount=n->fn.pc;
            fn->isasync=n->fn.isasync;
            if (n->fn.ret) strncpy(fn->rettype, n->fn.ret, 63);
            else strcpy(fn->rettype, "any");
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.ptypes[i]) strncpy(fn->paramtypes[i], n->fn.ptypes[i], 63);
                else if (i == 0 && strcmp(n->fn.pnames[i], "self") == 0 && strchr(n->fn.name, '.')) {
                    const char *dot = strchr(n->fn.name, '.');
                    size_t tlen = (size_t)(dot - n->fn.name);
                    if (tlen < 63) {
                        strncpy(fn->paramtypes[0], n->fn.name, tlen);
                        fn->paramtypes[0][tlen] = '\0';
                    } else {
                        strcpy(fn->paramtypes[0], "any");
                    }
                }
                else strcpy(fn->paramtypes[i], "any");
            }
            if (c->type_checking_enabled) {
                ChkStaticRecUrsion(c, n->fn.body, n->fn.name, 0);
                ChkEffects(c, n->fn.body, n->fn.effect);
            }
            c->current=fn;
            fn->scopedepth=0;
            // register params as local slots
            for(int i=0;i<n->fn.pc;i++) {
                int slot = CompAddLocal(c,n->fn.pnames[i],0);
                if (slot >= 0) {
                    strncpy(c->current->locals[slot].typename, fn->paramtypes[i], 63);
                }
            }
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.pdefaults && n->fn.pdefaults[i]) {
                    int slot = CompResolveLocal(c, n->fn.pnames[i]);
                    if (slot >= 0) {
                        ChunkWrite(&fn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)slot, n->line);
                        ChunkWrite(&fn->chunk, OPPUSHNULL, n->line);
                        ChunkWrite(&fn->chunk, OPEQ, n->line);
                        
                        int jumpoffset = ChunkEmitJump(&fn->chunk, OPJUMPIFFALSE, n->line);
                        CompEmitExpr(c, n->fn.pdefaults[i]);
                        ChunkWrite(&fn->chunk, OPSTORE, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)slot, n->line);
                        
                        ChunkPatchJump(&fn->chunk, jumpoffset);
                    }
                }
            }
            if (n->fn.req_count > 0) {
                for (int i = 0; i < n->fn.req_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PreconditionViolated: %s failed", n->fn.name ? n->fn.name : "fn");
                    CompileContractCheck(c, n->fn.requires[i], err_msg, n->line);
                }
            }
            if (n->fn.ens_count > 0) {
                CompAddLocal(c, "result", 0);
            }
            if (n->fn.isvariadic) {
                ChunkWrite(&fn->chunk, OPRESTARGS, n->line);
                ChunkWrite(&fn->chunk, (uint8_t)(fn->paramcount - 1), n->line);
            }
            for (int i = 0; i < fn->paramcount; i++) {
                if (strchr(fn->paramtypes[i], '{')) {
                    ChunkWrite(&fn->chunk, OPLOAD, n->line);
                    ChunkWriteU16(&fn->chunk, (uint16_t)i, n->line);
                    CompEmitRefCheck(c, fn->paramtypes[i], n->line, NULL);
                    ChunkWrite(&fn->chunk, OPPOP, n->line);
                }
            }
            CompEmitNode(c,n->fn.body);
            if (n->fn.ens_count > 0) {
                int res_slot = CompResolveLocal(c, "result");
                if (res_slot >= 0) {
                    ChunkWrite(&fn->chunk, OPPUSHNULL, n->line);
                    ChunkWrite(&fn->chunk, OPSTORE, n->line);
                    ChunkWriteU16(&fn->chunk, (uint16_t)res_slot, n->line);
                }
                for (int i = 0; i < n->fn.ens_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PostconditionViolated: %s failed", n->fn.name ? n->fn.name : "fn");
                    CompileContractCheck(c, n->fn.ensures[i], err_msg, n->line);
                }
            }
            fn->errdefer_count = 0;
            while (fn->defer_count > 0) {
                fn->defer_count--;
                CompEmitNode(c, fn->defers[fn->defer_count]);
            }
            // make sure we always return
            ChunkWrite(&fn->chunk,OPRETURN,n->line);
            c->current=parent;
            break;
        }
        case NTYPEALIAS: {
            char *mangled = CompMangleName(c, n->typealias.name);
            const char *alias_reg_name = mangled ? mangled : n->typealias.name;
            int found = 0;
            for (int i = 0; i < c->aliascount; i++) {
                if (strcmp(c->aliases[i].name, alias_reg_name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->aliascount >= 512) {
                    CompError(c, n->line, "Too many type aliases registered");
                    if (mangled) free(mangled);
                    break;
                }
                COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                strncpy(a->name, alias_reg_name, 127);
                strncpy(a->target, n->typealias.target, 255);
                a->isopaque = n->typealias.isopaque;
                a->tpc = n->typealias.tpc;
                if (n->typealias.tpc > 0) {
                    a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                    for (int i = 0; i < n->typealias.tpc; i++) {
                        a->tparams[i] = strdup(n->typealias.tparams[i]);
                    }
                } else {
                    a->tparams = NULL;
                }
            }
            if (mangled) {
                int unfound = 0;
                for (int i = 0; i < c->aliascount; i++) {
                    if (strcmp(c->aliases[i].name, n->typealias.name) == 0) {
                        unfound = 1;
                        break;
                    }
                }
                if (!unfound && c->aliascount < 512) {
                    COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                    strncpy(a->name, n->typealias.name, 127);
                    strncpy(a->target, n->typealias.target, 255);
                    a->isopaque = n->typealias.isopaque;
                    a->tpc = n->typealias.tpc;
                    if (n->typealias.tpc > 0) {
                        a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                        for (int i = 0; i < n->typealias.tpc; i++) {
                            a->tparams[i] = strdup(n->typealias.tparams[i]);
                        }
                    } else {
                        a->tparams = NULL;
                    }
                }
                free(mangled);
            }
            break;
        }
        case NSTRUCTDECL: {
            char *mangled = CompMangleName(c, n->strct.name);
            const char *struct_reg_name = mangled ? mangled : n->strct.name;
            if (n->strct.tpc > 0) {
                int found = 0;
                for (int i = 0; i < c->templatecount; i++) {
                    if (strcmp(c->templates[i].name, struct_reg_name) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    if (c->templatecount >= 512) {
                        CompError(c, n->line, "Too many struct templates registered");
                        if (mangled) free(mangled);
                        break;
                    }
                    COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                    strncpy(t->name, struct_reg_name, 127);
                    t->ast = NodeCopy(n);
                    t->constraintcount = n->strct.constraintcount;
                    if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                        t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                        t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                        for (int j = 0; j < t->constraintcount; j++) {
                            t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                            t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                        }
                    } else {
                        t->constraintparams = NULL;
                        t->constrainttypes = NULL;
                    }
                }
                if (mangled) {
                    int unfound = 0;
                    for (int i = 0; i < c->templatecount; i++) {
                        if (strcmp(c->templates[i].name, n->strct.name) == 0) {
                            unfound = 1;
                            break;
                        }
                    }
                    if (!unfound && c->templatecount < 512) {
                        COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                        strncpy(t->name, n->strct.name, 127);
                        t->ast = NodeCopy(n);
                        t->constraintcount = n->strct.constraintcount;
                        if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                            t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                            t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                            for (int j = 0; j < t->constraintcount; j++) {
                                t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                                t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                            }
                        } else {
                            t->constraintparams = NULL;
                            t->constrainttypes = NULL;
                        }
                    }
                    free(mangled);
                }
            } else {
                int structidx = -1;
                for (int i = 0; i < c->structcount; i++) {
                    if (strcmp(c->structs[i].name, n->strct.name) == 0) {
                        structidx = i;
                        break;
                    }
                }
                CompilerStruct *s;
                if (structidx < 0) {
                    if (c->structcount >= 512) {
                        CompError(c, n->line, "Too many structs registered");
                        break;
                    }
                    COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); s = &c->structs[c->structcount++];
                    strncpy(s->name, n->strct.name, 127);
                    s->fc = n->strct.fc;
                    s->is_reflect = n->strct.is_reflect;
                    s->fnames = malloc(s->fc * sizeof(char*));
                    s->ftypes = malloc(s->fc * sizeof(char*));
                    for (int i = 0; i < s->fc; i++) {
                        s->fnames[i] = strdup(n->strct.fnames[i]);
                        s->ftypes[i] = strdup(n->strct.ftypes[i]);
                    }
                    s->ic = n->strct.ic;
                    if (s->ic > 0) {
                        s->interfaces = malloc(s->ic * sizeof(char*));
                        for (int i = 0; i < s->ic; i++) {
                            s->interfaces[i] = strdup(n->strct.interfaces[i]);
                        }
                    } else {
                        s->interfaces = NULL;
                    }
                } else {
                    s = &c->structs[structidx];
                }
                if (s->ic > 0) {
                    for (int i = 0; i < s->ic; i++) {
                        int intfidx = -1;
                        for (int k = 0; k < c->interfacecount; k++) {
                            if (strcmp(c->interfaces[k].name, s->interfaces[i]) == 0) {
                                intfidx = k; break;
                            }
                        }
                        if (intfidx >= 0) {
                            CompilerInterface *inf = &c->interfaces[intfidx];
                            for (int j = 0; j < inf->count; j++) {
                                int foundinstruct = 0;
                                for (int f = 0; f < s->fc; f++) {
                                    if (strcmp(s->fnames[f], inf->fnames[j]) == 0) {
                                        foundinstruct = 1; break;
                                    }
                                }
                                if (!foundinstruct && inf->hasdefault && inf->hasdefault[j] && inf->defaultbodies && inf->defaultbodies[j]) {
                                    char defaultfnname[256];
                                    snprintf(defaultfnname, sizeof(defaultfnname), "%s.%s", s->name, inf->fnames[j]);
                                    FnProto *fn = CompNewFn(c, defaultfnname);
                                    if (fn) {
                                        fn->paramcount = inf->paramcounts[j];
                                        fn->isasync = 0;
                                        strncpy(fn->rettype, inf->rettypes[j], 63);
                                        for (int k = 0; k < fn->paramcount; k++) {
                                            strncpy(fn->paramtypes[k], inf->paramtypes[j][k], 63);
                                        }
                                        FnProto *parent = c->current;
                                        c->current = fn;
                                        fn->scopedepth = 0;
                                        for (int k = 0; k < fn->paramcount; k++) {
                                            int slot = CompAddLocal(c, inf->paramnames[j][k], 0);
                                            if (slot >= 0) {
                                                strncpy(c->current->locals[slot].typename, fn->paramtypes[k], 63);
                                            }
                                        }
                                        CompEmitNode(c, inf->defaultbodies[j]);
                                        ChunkWrite(&fn->chunk, OPRETURN, n->line);
                                        c->current = parent;
                                    }
                                    
                                    s->fnames = realloc(s->fnames, (s->fc + 1) * sizeof(char*));
                                    s->ftypes = realloc(s->ftypes, (s->fc + 1) * sizeof(char*));
                                    s->fnames[s->fc] = strdup(inf->fnames[j]);
                                    
                                    char sig[512] = "fn(";
                                    for (int k = 0; k < inf->paramcounts[j]; k++) {
                                        strcat(sig, inf->paramtypes[j][k]);
                                        if (k + 1 < inf->paramcounts[j]) strcat(sig, ",");
                                    }
                                    strcat(sig, ")->");
                                    strcat(sig, inf->rettypes[j]);
                                    s->ftypes[s->fc] = strdup(sig);
                                    s->fc++;
                                } else if (!foundinstruct) {
                                    char implfn[256];
                                    snprintf(implfn, sizeof(implfn), "%s.%s", s->name, inf->fnames[j]);
                                    if (CompResolveGlobal(c, implfn, 0) < 0 && gStrictTypes) {
                                        char msg[512];
                                        snprintf(msg, sizeof(msg), "TypeError: struct '%s' does not implement required method '%s' of trait '%s'",
                                                 s->name, inf->fnames[j], inf->name);
                                        CompError(c, n->line, msg);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case NACTORDECL: {
            int structidx = -1;
            for (int i = 0; i < c->structcount; i++) {
                if (strcmp(c->structs[i].name, n->actordecl.name) == 0) {
                    structidx = i;
                    break;
                }
            }
            CompilerStruct *s = NULL;
            if (structidx < 0) {
                if (c->structcount < 512) {
                    COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); s = &c->structs[c->structcount++];
                    strncpy(s->name, n->actordecl.name, 127);
                    s->fc = n->actordecl.fc;
                    s->fnames = malloc(s->fc * sizeof(char*));
                    s->ftypes = malloc(s->fc * sizeof(char*));
                    for (int i = 0; i < s->fc; i++) {
                        s->fnames[i] = strdup(n->actordecl.fnames[i]);
                        s->ftypes[i] = strdup(n->actordecl.ftypes[i] ? n->actordecl.ftypes[i] : "any");
                    }
                    s->ic = 0;
                    s->interfaces = NULL;
                } else {
                    CompError(c, n->line, "Too many structs registered (limit 512)");
                    break;
                }
            }
            for (int i = 0; i < n->actordecl.mc; i++) {
                CompEmitNode(c, n->actordecl.methods[i]);
            }
            FnProto *fn = CompNewFn(c, n->actordecl.name);
            fn->paramcount = n->actordecl.fc;
            for (int i = 0; i < n->actordecl.fc; i++) {
                if (n->actordecl.ftypes && n->actordecl.ftypes[i]) strncpy(fn->paramtypes[i], n->actordecl.ftypes[i], 63);
                else strcpy(fn->paramtypes[i], "any");
            }
            FnProto *parent = c->current;
            c->current = fn;
            fn->scopedepth = 0;
            for (int i = 0; i < n->actordecl.fc; i++) {
                int slot = CompAddLocal(c, n->actordecl.fnames[i], 0);
                if (slot >= 0) {
                    strncpy(c->current->locals[slot].typename, fn->paramtypes[i], 63);
                }
            }

            ChunkWrite(&fn->chunk, OPNEWSTRUCT, n->line);
            int tid = AddStr(c, n->actordecl.name);
            ChunkWriteU16(&fn->chunk, (uint16_t)tid, n->line);
            for (int i = 0; i < n->actordecl.fc; i++) {
                ChunkWrite(&fn->chunk, OPLOAD, n->line);
                ChunkWriteU16(&fn->chunk, (uint16_t)i, n->line);
                ChunkWrite(&fn->chunk, OPSETFIELD, n->line);
                int fid = AddStr(c, n->actordecl.fnames[i]);
                ChunkWriteU16(&fn->chunk, (uint16_t)fid, n->line);
            }
            int fn_hmap_slot = CompAddLocal(c, "fn_hmap", 0);
            int obj_tid = AddStr(c, "Object");
            ChunkWrite(&fn->chunk, OPNEWSTRUCT, n->line);
            ChunkWriteU16(&fn->chunk, (uint16_t)obj_tid, n->line);
            ChunkWrite(&fn->chunk, OPSTORE, n->line);
            ChunkWriteU16(&fn->chunk, (uint16_t)fn_hmap_slot, n->line);
            for (int i = 0; i < n->actordecl.mc; i++) {
                Node *m = n->actordecl.methods[i];
                if (m && m->type == NFNDECL) {
                    char *mname = m->fn.name;
                    char *dot = strchr(mname, '.');
                    const char *shortname = dot ? (dot + 1) : mname;
                    int m_fnid = CompResolveGlobal(c, mname, 0);
                    if (m_fnid >= 0) {
                        ChunkWrite(&fn->chunk, OPPUSHFN, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)m_fnid, n->line);
                        ChunkWrite(&fn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)fn_hmap_slot, n->line);
                        int fid = AddStr(c, shortname);
                        ChunkWrite(&fn->chunk, OPSETFIELD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)fid, n->line);
                        ChunkWrite(&fn->chunk, OPPOP, n->line);
                    }
                }
            }
            ChunkWrite(&fn->chunk, OPLOAD, n->line);
            ChunkWriteU16(&fn->chunk, (uint16_t)fn_hmap_slot, n->line);

            int spawn_fn = CompResolveGlobal(c, "ActorSpawn", 0);
            if (spawn_fn >= 0) {
                ChunkWrite(&fn->chunk, OPCALL, n->line);
                ChunkWriteU16(&fn->chunk, (uint16_t)spawn_fn, n->line);
                ChunkWrite(&fn->chunk, 2, n->line);
            }
            ChunkWrite(&fn->chunk, OPRETURNVAL, n->line);

            /* Also generate Actor.Spawn(initial_state) wrapper */
            char spawn_name[256];
            snprintf(spawn_name, sizeof(spawn_name), "%s.Spawn", n->actordecl.name);
            FnProto *sfn = CompNewFn(c, spawn_name);
            sfn->paramcount = 1;
            strcpy(sfn->paramtypes[0], "any");
            c->current = sfn;
            sfn->scopedepth = 0;
            CompAddLocal(c, "state", 0);
            ChunkWrite(&sfn->chunk, OPLOAD, n->line);
            ChunkWriteU16(&sfn->chunk, 0, n->line);

            int sfn_hmap_slot = CompAddLocal(c, "sfn_hmap", 0);
            ChunkWrite(&sfn->chunk, OPNEWSTRUCT, n->line);
            ChunkWriteU16(&sfn->chunk, (uint16_t)obj_tid, n->line);
            ChunkWrite(&sfn->chunk, OPSTORE, n->line);
            ChunkWriteU16(&sfn->chunk, (uint16_t)sfn_hmap_slot, n->line);
            for (int i = 0; i < n->actordecl.mc; i++) {
                Node *m = n->actordecl.methods[i];
                if (m && m->type == NFNDECL) {
                    char *mname = m->fn.name;
                    char *dot = strchr(mname, '.');
                    const char *shortname = dot ? (dot + 1) : mname;
                    int m_fnid = CompResolveGlobal(c, mname, 0);
                    if (m_fnid >= 0) {
                        ChunkWrite(&sfn->chunk, OPPUSHFN, n->line);
                        ChunkWriteU16(&sfn->chunk, (uint16_t)m_fnid, n->line);
                        ChunkWrite(&sfn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&sfn->chunk, (uint16_t)sfn_hmap_slot, n->line);
                        int fid = AddStr(c, shortname);
                        ChunkWrite(&sfn->chunk, OPSETFIELD, n->line);
                        ChunkWriteU16(&sfn->chunk, (uint16_t)fid, n->line);
                        ChunkWrite(&sfn->chunk, OPPOP, n->line);
                    }
                }
            }
            ChunkWrite(&sfn->chunk, OPLOAD, n->line);
            ChunkWriteU16(&sfn->chunk, (uint16_t)sfn_hmap_slot, n->line);

            if (spawn_fn >= 0) {
                ChunkWrite(&sfn->chunk, OPCALL, n->line);
                ChunkWriteU16(&sfn->chunk, (uint16_t)spawn_fn, n->line);
                ChunkWrite(&sfn->chunk, 2, n->line);
            }
            ChunkWrite(&sfn->chunk, OPRETURNVAL, n->line);

            c->current = parent;
            break;
        }
        case NINTERFACEDECL: {
            int found = 0;
            for (int i = 0; i < c->interfacecount; i++) {
                if (strcmp(c->interfaces[i].name, n->interfacedecl.name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->interfacecount >= 512) {
                    CompError(c, n->line, "Too many interfaces registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->interfaces, c->interfacecount, c->interfacecap, CompilerInterface); CompilerInterface *inf = &c->interfaces[c->interfacecount++];
                strncpy(inf->name, n->interfacedecl.name, 127);
                inf->count = n->interfacedecl.count;
                inf->fnames = malloc(inf->count * sizeof(char*));
                inf->rettypes = malloc(inf->count * sizeof(char*));
                inf->paramtypes = malloc(inf->count * sizeof(char**));
                inf->paramnames = malloc(inf->count * sizeof(char**));
                inf->paramcounts = malloc(inf->count * sizeof(int));
                inf->hasdefault = malloc(inf->count * sizeof(int));
                inf->defaultbodies = malloc(inf->count * sizeof(Node*));
                for (int i = 0; i < inf->count; i++) {
                    inf->fnames[i] = strdup(n->interfacedecl.fnames[i]);
                    inf->rettypes[i] = strdup(n->interfacedecl.rettypes[i]);
                    inf->paramcounts[i] = n->interfacedecl.paramcounts[i];
                    inf->hasdefault[i] = n->interfacedecl.hasdefault ? n->interfacedecl.hasdefault[i] : 0;
                    inf->defaultbodies[i] = (n->interfacedecl.hasdefault && n->interfacedecl.hasdefault[i]) ? NodeCopy(n->interfacedecl.defaultbodies[i]) : NULL;
                    int pc = inf->paramcounts[i];
                    if (pc > 0) {
                        inf->paramtypes[i] = malloc(pc * sizeof(char*));
                        inf->paramnames[i] = malloc(pc * sizeof(char*));
                        for (int j = 0; j < pc; j++) {
                            inf->paramtypes[i][j] = strdup(n->interfacedecl.paramtypes[i][j]);
                            inf->paramnames[i][j] = strdup(n->interfacedecl.paramnames[i][j]);
                        }
                    } else {
                        inf->paramtypes[i] = NULL;
                        inf->paramnames[i] = NULL;
                    }
                }
                inf->assoccount = n->interfacedecl.assoccount;
                if (inf->assoccount > 0) {
                    inf->assoctypes = malloc(inf->assoccount * sizeof(char*));
                    for (int i = 0; i < inf->assoccount; i++) {
                        inf->assoctypes[i] = strdup(n->interfacedecl.assoctypes[i]);
                    }
                } else {
                    inf->assoctypes = NULL;
                }
            }
            break;
        }
        case NENUMDECL: {
            int enumidx = -1;
            for (int i = 0; i < c->enumcount; i++) {
                if (strcmp(c->enums[i].name, n->enumdecl.name) == 0) {
                    enumidx = i;
                    break;
                }
            }
            CompilerEnum *en;
            if (enumidx < 0) {
                if (c->enumcount >= 512) {
                    CompError(c, n->line, "Too many enums registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->enums, c->enumcount, c->enumcap, CompilerEnum); en = &c->enums[c->enumcount++];
                strncpy(en->name, n->enumdecl.name, 127);
                en->count = n->enumdecl.count;
                en->isadt = n->enumdecl.isadt;
                en->members = malloc(en->count * sizeof(char*));
                en->values = malloc(en->count * sizeof(int64_t));
                for (int i = 0; i < en->count; i++) {
                    en->members[i] = strdup(n->enumdecl.members[i]);
                    en->values[i] = n->enumdecl.values[i];
                }
            } else {
                en = &c->enums[enumidx];
            }
            
            if (en->isadt) {
                // generate ADT constructor helper
                for (int i = 0; i < en->count; i++) {
                    char constructorname[256];
                    snprintf(constructorname, sizeof(constructorname), "%s.%s", en->name, en->members[i]);
                    
                    int paramcount = n->enumdecl.membertypecounts[i];
                    FnProto *fn = CompNewFn(c, constructorname);
                    if (!fn) continue;
                    fn->paramcount = paramcount;
                    fn->localcount = paramcount + 1; // arg slots 0..N-1, slot N is struct
                    CompSafeCopy(fn->rettype, sizeof(fn->rettype), en->name);
                    for (int p = 0; p < paramcount; p++) {
                        if (n->enumdecl.membertypes[i][p]) {
                            CompSafeCopy(fn->paramtypes[p], sizeof(fn->paramtypes[p]), n->enumdecl.membertypes[i][p]);
                        } else {
                            CompSafeCopy(fn->paramtypes[p], sizeof(fn->paramtypes[p]), "any");
                        }
                    }
                    
                    Chunk *ch = &fn->chunk;
                    int line = n->line;
                    
                    // create variant struct
                    int variantnameid = AddStr(c, constructorname);
                    ChunkWrite(ch, OPNEWSTRUCT, line);
                    ChunkWriteU16(ch, (uint16_t)variantnameid, line);
                    
                    // store struct in local slot
                    ChunkWrite(ch, OPSTORE, line);
                    ChunkWriteU16(ch, (uint16_t)paramcount, line);
                    
                    // set struct tag
                    int tagid = AddStr(c, "$tag");
                    ChunkWrite(ch, OPPUSHSTR, line);
                    ChunkWriteU16(ch, (uint16_t)variantnameid, line);
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)paramcount, line);
                    ChunkWrite(ch, OPSETFIELD, line);
                    ChunkWriteU16(ch, (uint16_t)tagid, line);
                    ChunkWrite(ch, OPPOP, line); // pop setfield value
                    
                    // populate fields
                    for (int p = 0; p < paramcount; p++) {
                        char fieldname[32];
                        snprintf(fieldname, sizeof(fieldname), "field%d", p);
                        int fid = AddStr(c, fieldname);
                        
                        ChunkWrite(ch, OPLOAD, line);
                        ChunkWriteU16(ch, (uint16_t)p, line); // push parameter value
                        ChunkWrite(ch, OPLOAD, line);
                        ChunkWriteU16(ch, (uint16_t)paramcount, line); // push struct
                        ChunkWrite(ch, OPSETFIELD, line);
                        ChunkWriteU16(ch, (uint16_t)fid, line);
                        ChunkWrite(ch, OPPOP, line); // pop setfield value
                    }
                    
                    // load and return
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)paramcount, line);
                    ChunkWrite(ch, OPRETURNVAL, line);
                }
                
                // generate toString method
                char tostrname[256];
                snprintf(tostrname, sizeof(tostrname), "%s.ToString", en->name);
                FnProto *fntostr = CompNewFn(c, tostrname);
                if (fntostr) {
                    fntostr->paramcount = 1;
                    fntostr->localcount = 1;
                    strncpy(fntostr->rettype, "string", 63);
                    strcpy(fntostr->paramtypes[0], en->name);
                    
                    Chunk *chtostr = &fntostr->chunk;
                    int line = n->line;
                    int tagid = AddStr(c, "$tag");
                    int strfnid = CompResolveGlobal(c, "String", 0);
                    
                    for (int i = 0; i < en->count; i++) {
                        char constructorname[256];
                        snprintf(constructorname, sizeof(constructorname), "%s.%s", en->name, en->members[i]);
                        int variantnameid = AddStr(c, constructorname);
                        
                        ChunkWrite(chtostr, OPLOAD, line);
                        ChunkWriteU16(chtostr, 0, line);
                        ChunkWrite(chtostr, OPGETFIELD, line);
                        ChunkWriteU16(chtostr, (uint16_t)tagid, line);
                        
                        ChunkWrite(chtostr, OPPUSHSTR, line);
                        ChunkWriteU16(chtostr, (uint16_t)variantnameid, line);
                        
                        ChunkWrite(chtostr, OPEQ, line);
                        int jumpiffalse = ChunkEmitJump(chtostr, OPJUMPIFFALSE, line);
                        
                        int membernameid = AddStr(c, en->members[i]);
                        ChunkWrite(chtostr, OPPUSHSTR, line);
                        ChunkWriteU16(chtostr, (uint16_t)membernameid, line);
                        
                        int paramcount = n->enumdecl.membertypecounts[i];
                        if (paramcount > 0) {
                            int openparenid = AddStr(c, "(");
                            ChunkWrite(chtostr, OPPUSHSTR, line);
                            ChunkWriteU16(chtostr, (uint16_t)openparenid, line);
                            ChunkWrite(chtostr, OPADD, line);
                            
                            for (int p = 0; p < paramcount; p++) {
                                char fieldname[32];
                                snprintf(fieldname, sizeof(fieldname), "field%d", p);
                                int fid = AddStr(c, fieldname);
                                
                                ChunkWrite(chtostr, OPLOAD, line);
                                ChunkWriteU16(chtostr, 0, line);
                                ChunkWrite(chtostr, OPGETFIELD, line);
                                ChunkWriteU16(chtostr, (uint16_t)fid, line);
                                
                                if (strfnid >= 0) {
                                    ChunkWrite(chtostr, OPCALL, line);
                                    ChunkWriteU16(chtostr, (uint16_t)strfnid, line);
                                    ChunkWrite(chtostr, 1, line);
                                }
                                
                                ChunkWrite(chtostr, OPADD, line);
                                
                                if (p + 1 < paramcount) {
                                    int commaid = AddStr(c, ", ");
                                    ChunkWrite(chtostr, OPPUSHSTR, line);
                                    ChunkWriteU16(chtostr, (uint16_t)commaid, line);
                                    ChunkWrite(chtostr, OPADD, line);
                                }
                            }
                            
                            int closeparenid = AddStr(c, ")");
                            ChunkWrite(chtostr, OPPUSHSTR, line);
                            ChunkWriteU16(chtostr, (uint16_t)closeparenid, line);
                            ChunkWrite(chtostr, OPADD, line);
                        }
                        
                        ChunkWrite(chtostr, OPRETURNVAL, line);
                        ChunkPatchJump(chtostr, jumpiffalse);
                    }
                    
                    int unknownid = AddStr(c, "Unknown ADT");
                    ChunkWrite(chtostr, OPPUSHSTR, line);
                    ChunkWriteU16(chtostr, (uint16_t)unknownid, line);
                    ChunkWrite(chtostr, OPRETURNVAL, line);
                }
                
                // generate eq method
                char eqname[256];
                snprintf(eqname, sizeof(eqname), "%s.Eq", en->name);
                FnProto *fneq = CompNewFn(c, eqname);
                if (fneq) {
                    fneq->paramcount = 2;
                    fneq->localcount = 2;
                    strncpy(fneq->rettype, "bool", 63);
                    strcpy(fneq->paramtypes[0], en->name);
                    strcpy(fneq->paramtypes[1], en->name);
                    
                    Chunk *cheq = &fneq->chunk;
                    int line = n->line;
                    int tagid = AddStr(c, "$tag");
                    
                    ChunkWrite(cheq, OPLOAD, line);
                    ChunkWriteU16(cheq, 0, line);
                    ChunkWrite(cheq, OPGETFIELD, line);
                    ChunkWriteU16(cheq, (uint16_t)tagid, line);
                    
                    ChunkWrite(cheq, OPLOAD, line);
                    ChunkWriteU16(cheq, 1, line);
                    ChunkWrite(cheq, OPGETFIELD, line);
                    ChunkWriteU16(cheq, (uint16_t)tagid, line);
                    
                    ChunkWrite(cheq, OPEQ, line);
                    int sametagjump = ChunkEmitJump(cheq, OPJUMPIFFALSE, line);
                    
                    for (int i = 0; i < en->count; i++) {
                        char constructorname[256];
                        snprintf(constructorname, sizeof(constructorname), "%s.%s", en->name, en->members[i]);
                        int variantnameid = AddStr(c, constructorname);
                        
                        ChunkWrite(cheq, OPLOAD, line);
                        ChunkWriteU16(cheq, 0, line);
                        ChunkWrite(cheq, OPGETFIELD, line);
                        ChunkWriteU16(cheq, (uint16_t)tagid, line);
                        
                        ChunkWrite(cheq, OPPUSHSTR, line);
                        ChunkWriteU16(cheq, (uint16_t)variantnameid, line);
                        
                        ChunkWrite(cheq, OPEQ, line);
                        int variantmismatchjump = ChunkEmitJump(cheq, OPJUMPIFFALSE, line);
                        
                        int paramcount = n->enumdecl.membertypecounts[i];
                        int fieldmismatchjumps[128];
                        int mismatchcount = 0;
                        
                        for (int p = 0; p < paramcount; p++) {
                            char fieldname[32];
                            snprintf(fieldname, sizeof(fieldname), "field%d", p);
                            int fid = AddStr(c, fieldname);
                            
                            ChunkWrite(cheq, OPLOAD, line);
                            ChunkWriteU16(cheq, 0, line);
                            ChunkWrite(cheq, OPGETFIELD, line);
                            ChunkWriteU16(cheq, (uint16_t)fid, line);
                            
                            ChunkWrite(cheq, OPLOAD, line);
                            ChunkWriteU16(cheq, 1, line);
                            ChunkWrite(cheq, OPGETFIELD, line);
                            ChunkWriteU16(cheq, (uint16_t)fid, line);
                            
                            ChunkWrite(cheq, OPEQ, line);
                            fieldmismatchjumps[mismatchcount++] = ChunkEmitJump(cheq, OPJUMPIFFALSE, line);
                        }
                        
                        ChunkWrite(cheq, OPPUSHBOOL, line);
                        ChunkWrite(cheq, 1, line);
                        ChunkWrite(cheq, OPRETURNVAL, line);
                        
                        for (int m = 0; m < mismatchcount; m++) {
                            ChunkPatchJump(cheq, fieldmismatchjumps[m]);
                        }
                        
                        ChunkPatchJump(cheq, variantmismatchjump);
                    }
                    
                    ChunkWrite(cheq, OPPUSHBOOL, line);
                    ChunkWrite(cheq, 0, line);
                    ChunkWrite(cheq, OPRETURNVAL, line);
                    
                    ChunkPatchJump(cheq, sametagjump);
                    ChunkWrite(cheq, OPPUSHBOOL, line);
                    ChunkWrite(cheq, 0, line);
                    ChunkWrite(cheq, OPRETURNVAL, line);
                }
            }
            break;
        }
        case NMODULE: {
            /* Save current namespace, build new nested namespace */
            char saved_ns[512];
            CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
            CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
            /* Compile the module body with the new namespace active */
            if (n->single.expr) CompEmitNode(c, n->single.expr);
            /* Restore namespace */
            CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
            break;
        }
        case NUSE: {
            /* [pub] use path::item  OR  use path::* */
            const char *target = n->decl.tname;
            if (!target) break;
            int vis = n->decl.visibility;
            /* Wildcard: use math::*  -  import all pub symbols from that namespace */
            size_t tlen = strlen(target);
            if (tlen >= 3 && strcmp(target + tlen - 3, "::*") == 0) {
                /* Extract namespace prefix */
                char ns_prefix[256];
                size_t pcopy = (tlen - 3 < sizeof(ns_prefix) - 1) ? (tlen - 3) : (sizeof(ns_prefix) - 1);
                memcpy(ns_prefix, target, pcopy);
                ns_prefix[pcopy] = '\0';
                /* Scan all known functions and register aliases for public ones in that ns */
                size_t pfx_len = strlen(ns_prefix);
                for (int fi = 0; fi < c->fncount; fi++) {
                    const char *fname = c->fns[fi]->name;
                    if (strncmp(fname, ns_prefix, pfx_len) == 0 && fname[pfx_len] == ':' && fname[pfx_len+1] == ':') {
                        const char *basename = fname + pfx_len + 2;
                        /* Check visibility in symbol table */
                        int sym_vis = VIS_PUB;
                        for (int si = 0; si < c->mod_symbol_count; si++) {
                            if (strcmp(c->mod_symbols[si].name, fname) == 0) {
                                sym_vis = c->mod_symbols[si].visibility;
                                break;
                            }
                        }
                        if (sym_vis == VIS_PUB || sym_vis == VIS_DEFAULT) {
                            CompRegisterAliasHelper(c, basename, fname, vis, c->currentfilepath);
                        }
                    }
                }
            } else {
                /* Specific: use math::add  -> alias "add" -> "math::add" */
                const char *last_sep = strrchr(target, ':');
                if (last_sep && last_sep > target && *(last_sep-1) == ':') {
                    const char *basename = last_sep + 1;
                    CompRegisterAliasHelper(c, basename, target, vis, c->currentfilepath);
                    /* Also register full path as itself (for use math::add; then math::add(...) ) */
                    CompRegisterAliasHelper(c, target, target, vis, c->currentfilepath);
                } else {
                    /* No separator  -  plain "use foo;" just register as itself */
                    CompRegisterAliasHelper(c, target, target, vis, c->currentfilepath);
                }
            }
            break;
        }
        case NIMPORT: {
            /* Lazy imports are compiled on first use via load_lazy_module */
            if (n->decl.isconstflag) break;
            const char *path = n->single.var;
            char *resolved = PkgResolveImport(path, c->currentfilepath);
            /* Make a stable copy of the final path */
            char finalpath_buf[512];
            strncpy(finalpath_buf, resolved ? resolved : path, 511);
            finalpath_buf[511] = '\0';
            if (resolved) { free(resolved); resolved = NULL; }
            const char *finalpath = finalpath_buf;

            /* Circular import detection */
            int is_circular = 0;
            for (int ci = 0; ci < c->import_depth; ci++) {
                if (strcmp(c->active_imports[ci], finalpath) == 0) {
                    is_circular = 1;
                    char chain[2048] = "";
                    for (int ci2 = 0; ci2 < c->import_depth; ci2++) {
                        if (chain[0]) strncat(chain, " -> ", sizeof(chain)-strlen(chain)-1);
                        strncat(chain, c->active_imports[ci2], sizeof(chain)-strlen(chain)-1);
                    }
                    strncat(chain, " -> ", sizeof(chain)-strlen(chain)-1);
                    strncat(chain, finalpath, sizeof(chain)-strlen(chain)-1);
                    strncat(chain, " (cycle!)", sizeof(chain)-strlen(chain)-1);
                    char errbuf2[2200];
                    snprintf(errbuf2, sizeof(errbuf2),
                             "CircularImportError: circular import detected:\n  %s", chain);
                    CompError(c, n->line, errbuf2);
                    break;
                }
            }
            if (is_circular) break;

            /* Import deduplication: skip if already compiled */
            int already_done = 0;
            for (int di = 0; di < c->compiled_file_count; di++) {
                if (strcmp(c->compiled_files[di], finalpath) == 0) {
                    already_done = 1;
                    break;
                }
            }
            if (already_done) break;

            Module *existing_mod = CompilerFindModule(c, finalpath);
            if (!existing_mod) existing_mod = CompilerFindModule(c, path);
            Node *importedast = (existing_mod && existing_mod->ast) ? existing_mod->ast : NULL;
            if (!importedast) {
                char *src = CompLoadImportSource(n, finalpath);
                if (!src) {
                    char errbuf3[600];
                    snprintf(errbuf3, sizeof(errbuf3),
                             "Could not open imported module file: %s", finalpath);
                    CompError(c, n->line, errbuf3);
                    break;
                }
                int parseerr = 0;
                importedast = Parse(src, &parseerr);
                free(src);
                if (parseerr || !importedast) {
                    char errbuf4[600];
                    snprintf(errbuf4, sizeof(errbuf4),
                             "Failed to parse imported module: %s", finalpath);
                    CompError(c, n->line, errbuf4);
                    if (importedast) NodeFree(importedast);
                    break;
                }
            }
            /* Push active import stack */
            if (c->import_depth < 64) {
                CompSafeCopy(c->active_imports[c->import_depth],
                             sizeof(c->active_imports[c->import_depth]), finalpath);
                c->import_depth++;
            }
            char savedpath[512];
            CompSafeCopy(savedpath, sizeof(savedpath), c->currentfilepath);
            CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), finalpath);
            CompEmitNode(c, importedast);
            CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), savedpath);
            /* Pop active import stack */
            if (c->import_depth > 0) c->import_depth--;
            /* Mark file as compiled and track dependency in module table */
            if (c->compiled_file_count < 256) {
                CompSafeCopy(c->compiled_files[c->compiled_file_count],
                             sizeof(c->compiled_files[c->compiled_file_count]), finalpath);
                c->compiled_file_count++;
            }
            CompilerAddModule(c, path, finalpath, importedast);
            if (savedpath[0] != '\0') {
                Module *parent_mod = CompilerFindModule(c, savedpath);
                if (!parent_mod) parent_mod = CompilerAddModule(c, savedpath, savedpath, NULL);
                if (parent_mod && parent_mod->dep_count < 32) {
                    int exists = 0;
                    for (int di = 0; di < parent_mod->dep_count; di++) {
                        if (strcmp(parent_mod->dependencies[di], path) == 0) { exists = 1; break; }
                    }
                    if (!exists) {
                        strncpy(parent_mod->dependencies[parent_mod->dep_count++], path, 255);
                    }
                }
            }
            if (c->imported_ast_count < 1024) {
                int already_tracked = 0;
                for (int ai = 0; ai < c->imported_ast_count; ai++) {
                    if (c->imported_asts[ai] == importedast) { already_tracked = 1; break; }
                }
                if (!already_tracked) {
                    c->imported_asts[c->imported_ast_count++] = importedast;
                }
            } else {
                NodeFree(importedast);
            }
            break;
        }
        case NFORIN: {
            if (n->forin.isasync) {
                char itervar[64];
                char itemvar[64];
                snprintf(itervar, sizeof(itervar), "__iter_tmp_%d", c->current->localcount);
                snprintf(itemvar, sizeof(itemvar), "%s", n->forin.var);

                Node *iterdecl = NodeNew(NVARDECL, n->line);
                iterdecl->decl.name = strdup(itervar);
                iterdecl->decl.tname = strdup("any");
                iterdecl->decl.isconstflag = 0;
                iterdecl->decl.init = NodeCopy(n->forin.iter);

                Node *cond = NodeNew(NBOOL, n->line);
                cond->sval = strdup("true");

                Node *whilebody = NodeNew(NBLOCK, n->line);
                whilebody->block.count = 3;
                whilebody->block.stmts = malloc(3 * sizeof(Node*));

                Node *itemdecl = NodeNew(NVARDECL, n->line);
                itemdecl->decl.name = strdup(itemvar);
                itemdecl->decl.tname = strdup("any");
                itemdecl->decl.isconstflag = 0;
                itemdecl->decl.init = NodeNew(NNULL, n->line);
                
                Node *typecall = NodeNew(NCALL, n->line);
                typecall->call.callee = NodeNew(NIDENT, n->line);
                typecall->call.callee->sval = strdup("type");
                typecall->call.argc = 1;
                typecall->call.args = malloc(sizeof(Node*));
                typecall->call.args[0] = NodeNew(NIDENT, n->line);
                typecall->call.args[0]->sval = strdup(itervar);
                typecall->call.isspread = calloc(1, sizeof(int));
                
                Node *chanstr = NodeNew(NSTR, n->line);
                chanstr->sval = strdup("channel");
                
                Node *ischanop = NodeNew(NBINOP, n->line);
                ischanop->binop.op = strdup("==");
                ischanop->binop.left = typecall;
                ischanop->binop.right = chanstr;

                Node *thenblock = NodeNew(NBLOCK, n->line);
                thenblock->block.count = 1;
                thenblock->block.stmts = malloc(sizeof(Node*));
                
                Node *recvcall = NodeNew(NCALL, n->line);
                recvcall->call.callee = NodeNew(NIDENT, n->line);
                recvcall->call.callee->sval = strdup("Receive");
                recvcall->call.argc = 1;
                recvcall->call.args = malloc(sizeof(Node*));
                recvcall->call.args[0] = NodeNew(NIDENT, n->line);
                recvcall->call.args[0]->sval = strdup(itervar);
                recvcall->call.isspread = calloc(1, sizeof(int));

                Node *thenassign = NodeNew(NASSIGN, n->line);
                thenassign->assign.target = NodeNew(NIDENT, n->line);
                thenassign->assign.target->sval = strdup(itemvar);
                thenassign->assign.value = recvcall;

                Node *thenstmt = NodeNew(NEXPRSTMT, n->line);
                thenstmt->single.expr = thenassign;
                thenblock->block.stmts[0] = thenstmt;

                Node *elseblock = NodeNew(NBLOCK, n->line);
                elseblock->block.count = 1;
                elseblock->block.stmts = malloc(sizeof(Node*));

                Node *nextmember = NodeNew(NMEMBER, n->line);
                nextmember->member.obj = NodeNew(NIDENT, n->line);
                nextmember->member.obj->sval = strdup(itervar);
                nextmember->member.field = strdup("next");

                Node *nextcall = NodeNew(NCALL, n->line);
                nextcall->call.callee = nextmember;
                nextcall->call.argc = 0;
                nextcall->call.args = NULL;
                nextcall->call.isspread = NULL;

                Node *awaitexpr = NodeNew(NAWAIT, n->line);
                awaitexpr->awaitn.expr = nextcall;
                awaitexpr->awaitn.timeout = NULL;

                Node *elseassign = NodeNew(NASSIGN, n->line);
                elseassign->assign.target = NodeNew(NIDENT, n->line);
                elseassign->assign.target->sval = strdup(itemvar);
                elseassign->assign.value = awaitexpr;

                Node *elsestmt = NodeNew(NEXPRSTMT, n->line);
                elsestmt->single.expr = elseassign;
                elseblock->block.stmts[0] = elsestmt;

                Node *ifstmt = NodeNew(NIF, n->line);
                ifstmt->ifn.cond = ischanop;
                ifstmt->ifn.then = thenblock;
                ifstmt->ifn.els = elseblock;

                Node *nullval = NodeNew(NNULL, n->line);
                Node *isnullop = NodeNew(NBINOP, n->line);
                isnullop->binop.op = strdup("==");
                isnullop->binop.left = NodeNew(NIDENT, n->line);
                isnullop->binop.left->sval = strdup(itemvar);
                isnullop->binop.right = nullval;

                Node *breakthen = NodeNew(NBLOCK, n->line);
                breakthen->block.count = 1;
                breakthen->block.stmts = malloc(sizeof(Node*));
                breakthen->block.stmts[0] = NodeNew(NBREAK, n->line);

                Node *breakif = NodeNew(NIF, n->line);
                breakif->ifn.cond = isnullop;
                breakif->ifn.then = breakthen;
                breakif->ifn.els = NULL;

                Node *userbody = NodeCopy(n->forin.body);

                Node *initblock = NodeNew(NBLOCK, n->line);
                initblock->block.count = 2;
                initblock->block.stmts = malloc(2 * sizeof(Node*));
                initblock->block.stmts[0] = itemdecl;
                initblock->block.stmts[1] = ifstmt;

                whilebody->block.stmts[0] = initblock;
                whilebody->block.stmts[1] = breakif;
                whilebody->block.stmts[2] = userbody;

                Node *whilestmt = NodeNew(NWHILE, n->line);
                whilestmt->whilen.cond = cond;
                whilestmt->whilen.body = whilebody;

                Node *outerblock = NodeNew(NBLOCK, n->line);
                outerblock->block.count = 2;
                outerblock->block.stmts = malloc(2 * sizeof(Node*));
                outerblock->block.stmts[0] = iterdecl;
                outerblock->block.stmts[1] = whilestmt;

                CompEmitNode(c, outerblock);
                NodeFree(outerblock);
                break;
            }
            char itervar[64];
            char ivar[64];
            snprintf(itervar, sizeof(itervar), "__iter_tmp_%d", c->current->localcount);
            snprintf(ivar, sizeof(ivar), "__i_tmp_%d", c->current->localcount + 1);
            
            Node *iterdecl = NodeNew(NVARDECL, n->line);
            iterdecl->decl.name = strdup(itervar);
            iterdecl->decl.tname = strdup("any");
            iterdecl->decl.isconstflag = 0;
            iterdecl->decl.init = NodeCopy(n->forin.iter);
            
            // 1. Array loop
            Node *idecl = NodeNew(NVARDECL, n->line);
            idecl->decl.name = strdup(ivar);
            idecl->decl.tname = strdup("int");
            idecl->decl.isconstflag = 0;
            idecl->decl.init = NodeNew(NINT, n->line);
            idecl->decl.init->ival = 0;
            
            Node *cond = NodeNew(NBINOP, n->line);
            cond->binop.op = strdup("<");
            cond->binop.left = NodeNew(NIDENT, n->line);
            cond->binop.left->sval = strdup(ivar);
            
            Node *lencall = NodeNew(NCALL, n->line);
            lencall->call.callee = NodeNew(NIDENT, n->line);
            lencall->call.callee->sval = strdup("Length");
            lencall->call.argc = 1;
            lencall->call.args = malloc(sizeof(Node*));
            lencall->call.args[0] = NodeNew(NIDENT, n->line);
            lencall->call.args[0]->sval = strdup(itervar);
            lencall->call.isspread = calloc(1, sizeof(int));
            lencall->call.tc = 0;
            lencall->call.targs = NULL;
            cond->binop.right = lencall;
            
            Node *whilebody = NodeNew(NBLOCK, n->line);
            whilebody->block.count = 3;
            whilebody->block.stmts = malloc(3 * sizeof(Node*));
            
            Node *vardecl = NodeNew(NVARDECL, n->line);
            vardecl->decl.name = strdup(n->forin.var);
            vardecl->decl.tname = strdup("any");
            vardecl->decl.isconstflag = 0;
            Node *idxexpr = NodeNew(NINDEX, n->line);
            idxexpr->index.arr = NodeNew(NIDENT, n->line);
            idxexpr->index.arr->sval = strdup(itervar);
            idxexpr->index.idx = NodeNew(NIDENT, n->line);
            idxexpr->index.idx->sval = strdup(ivar);
            vardecl->decl.init = idxexpr;
            whilebody->block.stmts[0] = vardecl;
            
            whilebody->block.stmts[1] = NodeCopy(n->forin.body);
            
            Node *incassign = NodeNew(NASSIGN, n->line);
            incassign->assign.target = NodeNew(NIDENT, n->line);
            incassign->assign.target->sval = strdup(ivar);
            Node *addop = NodeNew(NBINOP, n->line);
            addop->binop.op = strdup("+");
            addop->binop.left = NodeNew(NIDENT, n->line);
            addop->binop.left->sval = strdup(ivar);
            addop->binop.right = NodeNew(NINT, n->line);
            addop->binop.right->ival = 1;
            incassign->assign.value = addop;
            
            Node *incstmt = NodeNew(NEXPRSTMT, n->line);
            incstmt->single.expr = incassign;
            incstmt->single.var = NULL;
            whilebody->block.stmts[2] = incstmt;
            
            Node *whilestmt = NodeNew(NWHILE, n->line);
            whilestmt->whilen.cond = cond;
            whilestmt->whilen.body = whilebody;

            Node *thenblock = NodeNew(NBLOCK, n->line);
            thenblock->block.count = 2;
            thenblock->block.stmts = malloc(2 * sizeof(Node*));
            thenblock->block.stmts[0] = idecl;
            thenblock->block.stmts[1] = whilestmt;

            // 2. Generic Iterator protocol loop
            char itobjvar[64];
            snprintf(itobjvar, sizeof(itobjvar), "__it_obj_%d", c->current->localcount + 2);
            Node *itcall = NodeNew(NCALL, n->line);
            itcall->call.callee = NodeNew(NIDENT, n->line);
            itcall->call.callee->sval = strdup("iter");
            itcall->call.argc = 1;
            itcall->call.args = malloc(sizeof(Node*));
            itcall->call.args[0] = NodeNew(NIDENT, n->line);
            itcall->call.args[0]->sval = strdup(itervar);
            itcall->call.isspread = calloc(1, sizeof(int));
            itcall->call.tc = 0;
            itcall->call.targs = NULL;

            Node *itdecl = NodeNew(NVARDECL, n->line);
            itdecl->decl.name = strdup(itobjvar);
            itdecl->decl.tname = strdup("any");
            itdecl->decl.isconstflag = 0;
            itdecl->decl.init = itcall;

            char stepvar[64];
            snprintf(stepvar, sizeof(stepvar), "__step_tmp_%d", c->current->localcount + 3);

            Node *stepcall = NodeNew(NCALL, n->line);
            stepcall->call.callee = NodeNew(NIDENT, n->line);
            stepcall->call.callee->sval = strdup("__aks_iter_step");
            stepcall->call.argc = 1;
            stepcall->call.args = malloc(sizeof(Node*));
            stepcall->call.args[0] = NodeNew(NIDENT, n->line);
            stepcall->call.args[0]->sval = strdup(itobjvar);
            stepcall->call.isspread = calloc(1, sizeof(int));
            stepcall->call.tc = 0;
            stepcall->call.targs = NULL;

            Node *stepdecl = NodeNew(NVARDECL, n->line);
            stepdecl->decl.name = strdup(stepvar);
            stepdecl->decl.tname = strdup("any");
            stepdecl->decl.isconstflag = 0;
            stepdecl->decl.init = stepcall;

            Node *doneidx = NodeNew(NINDEX, n->line);
            doneidx->index.arr = NodeNew(NIDENT, n->line);
            doneidx->index.arr->sval = strdup(stepvar);
            doneidx->index.idx = NodeNew(NINT, n->line);
            doneidx->index.idx->ival = 0;

            Node *breakbody = NodeNew(NBLOCK, n->line);
            breakbody->block.count = 1;
            breakbody->block.stmts = malloc(sizeof(Node*));
            breakbody->block.stmts[0] = NodeNew(NBREAK, n->line);

            Node *ifdone = NodeNew(NIF, n->line);
            ifdone->ifn.cond = doneidx;
            ifdone->ifn.then = breakbody;
            ifdone->ifn.els = NULL;

            Node *validx = NodeNew(NINDEX, n->line);
            validx->index.arr = NodeNew(NIDENT, n->line);
            validx->index.arr->sval = strdup(stepvar);
            validx->index.idx = NodeNew(NINT, n->line);
            validx->index.idx->ival = 1;

            Node *uservardecl = NodeNew(NVARDECL, n->line);
            uservardecl->decl.name = strdup(n->forin.var);
            uservardecl->decl.tname = strdup("any");
            uservardecl->decl.isconstflag = 0;
            uservardecl->decl.init = validx;

            Node *iterwhilebody = NodeNew(NBLOCK, n->line);
            iterwhilebody->block.count = 4;
            iterwhilebody->block.stmts = malloc(4 * sizeof(Node*));
            iterwhilebody->block.stmts[0] = stepdecl;
            iterwhilebody->block.stmts[1] = ifdone;
            iterwhilebody->block.stmts[2] = uservardecl;
            iterwhilebody->block.stmts[3] = NodeCopy(n->forin.body);

            Node *truecond = NodeNew(NBOOL, n->line);
            truecond->sval = strdup("true");

            Node *iterwhilestmt = NodeNew(NWHILE, n->line);
            iterwhilestmt->whilen.cond = truecond;
            iterwhilestmt->whilen.body = iterwhilebody;

            Node *elseblock = NodeNew(NBLOCK, n->line);
            elseblock->block.count = 2;
            elseblock->block.stmts = malloc(2 * sizeof(Node*));
            elseblock->block.stmts[0] = itdecl;
            elseblock->block.stmts[1] = iterwhilestmt;

            // 3. Condition check: type(__iter_tmp) == "array"
            Node *typecall = NodeNew(NCALL, n->line);
            typecall->call.callee = NodeNew(NIDENT, n->line);
            typecall->call.callee->sval = strdup("type");
            typecall->call.argc = 1;
            typecall->call.args = malloc(sizeof(Node*));
            typecall->call.args[0] = NodeNew(NIDENT, n->line);
            typecall->call.args[0]->sval = strdup(itervar);
            typecall->call.isspread = calloc(1, sizeof(int));
            typecall->call.tc = 0;
            typecall->call.targs = NULL;
            
            Node *arrstr = NodeNew(NSTR, n->line);
            arrstr->sval = strdup("array");
            
            Node *isarrayop = NodeNew(NBINOP, n->line);
            isarrayop->binop.op = strdup("==");
            isarrayop->binop.left = typecall;
            isarrayop->binop.right = arrstr;

            Node *dispatchif = NodeNew(NIF, n->line);
            dispatchif->ifn.cond = isarrayop;
            dispatchif->ifn.then = thenblock;
            dispatchif->ifn.els = elseblock;

            Node *outerblock = NodeNew(NBLOCK, n->line);
            outerblock->block.count = 2;
            outerblock->block.stmts = malloc(2 * sizeof(Node*));
            outerblock->block.stmts[0] = iterdecl;
            outerblock->block.stmts[1] = dispatchif;
            
            CompEmitNode(c, outerblock);
            NodeFree(outerblock);
            break;
        }
        case NTRYCATCH: {
            c->trydepth++;
            int trypushoffset = ChunkEmitJump(ch, OPTRYPUSH, n->line);
            CompEmitNode(c, n->trycatch.tryblock);
            c->trydepth--;
            ChunkWrite(ch, OPTRYPOP, n->line);
            int skipcatchjump = ChunkEmitJump(ch, OPJUMP, n->line);
            ChunkPatchJump(ch, trypushoffset);
            c->current->scopedepth++;
            int errslot = CompAddLocal(c, n->trycatch.errvar, 0);
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)errslot, n->line);
            CompEmitNode(c, n->trycatch.catchblock);
            c->current->scopedepth--;
            ChunkPatchJump(ch, skipcatchjump);
            break;
        }
        case NTHROW: {
            if (c->current) {
                for (int i = c->current->errdefer_count - 1; i >= 0; i--) {
                    CompEmitNode(c, c->current->errdefers[i]);
                }
                for (int i = c->current->defer_count - 1; i >= 0; i--) {
                    CompEmitNode(c, c->current->defers[i]);
                }
            }
            CompEmitExpr(c, n->throwstmt.expr);
            ChunkWrite(ch, OPTHROW, n->line);
            break;
        }
        case NPROGRAM: {
            /* Pass 0: Recursively register all use-aliases (including pub use
             * re-exports inside module blocks) so they are available when
             * compiling function bodies in Pass 2. */
            for (int i = 0; i < n->block.count; i++) {
                CompPreregisterAllUses(c, n->block.stmts[i]);
            }
            /* Pass 1: Emit all type, struct, actor, interface, enum, and macro declarations first. */
            for (int i = 0; i < n->block.count; i++) {
                if (!n->block.stmts[i]) continue;
                NType t = n->block.stmts[i]->type;
                if (t == NSTRUCTDECL || t == NENUMDECL || t == NTYPEALIAS || t == NMACRODECL || t == NACTORDECL || t == NINTERFACEDECL) {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            /* Pass 2: Emit all function declarations so they are fully compiled
             * and available for compile-time function execution (CTFE). */
            for (int i = 0; i < n->block.count; i++) {
                if (n->block.stmts[i] && n->block.stmts[i]->type == NFNDECL) {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            /* Pass 3: Emit all other statements (main execution code) */
            int last_non_fn_idx = -1;
            for (int i = 0; i < n->block.count; i++) {
                if (!n->block.stmts[i]) continue;
                NType t = n->block.stmts[i]->type;
                if (t != NSTRUCTDECL && t != NENUMDECL && t != NTYPEALIAS && t != NMACRODECL && t != NACTORDECL && t != NINTERFACEDECL && t != NFNDECL) {
                    last_non_fn_idx = i;
                }
            }
            for (int i = 0; i < n->block.count; i++) {
                if (!n->block.stmts[i]) continue;
                NType t = n->block.stmts[i]->type;
                if (t == NSTRUCTDECL || t == NENUMDECL || t == NTYPEALIAS || t == NMACRODECL || t == NACTORDECL || t == NINTERFACEDECL || t == NFNDECL) continue;

                if (i == last_non_fn_idx && c->iseval) {
                    if (n->block.stmts[i]->type == NEXPRSTMT) {
                        CompEmitExpr(c, n->block.stmts[i]->single.expr);
                    } else if (n->block.stmts[i]->type == NRETURN) {
                        Node *retstmt = n->block.stmts[i];
                        if (retstmt->single.expr) {
                            CompEmitExpr(c, retstmt->single.expr);
                        } else {
                            ChunkWrite(ch, OPPUSHNULL, n->line);
                        }
                    } else {
                        CompEmitNode(c, n->block.stmts[i]);
                        ChunkWrite(ch, OPPUSHNULL, n->line);
                    }
                } else {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            if (c->iseval && last_non_fn_idx == -1) {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            break;
        }
        case NASM: {
            int strid = AddStr(c, n->asmstmt.code ? n->asmstmt.code : "");
            ChunkWrite(ch, OPASM, n->line);
            ChunkWriteU16(ch, (uint16_t)strid, n->line);
            ChunkWrite(ch, OPPOP, n->line);
            break;
        }
        case NEFFECTDECL: {
            int sid = AddStr(c, n->effectdecl.name);
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            ChunkWriteU16(ch, (uint16_t)sid, n->line);
            ChunkWrite(ch, OPSTOREGLOBAL, n->line);
            ChunkWriteU16(ch, (uint16_t)sid, n->line);
            for (int i = 0; i < n->effectdecl.opcount; i++) {
                int fsid = AddStr(c, n->effectdecl.opnames[i]);
                int full_op_len = (int)strlen(n->effectdecl.name) + 1 + (int)strlen(n->effectdecl.opnames[i]) + 1;
                char *full_op = malloc(full_op_len);
                snprintf(full_op, full_op_len, "%s.%s", n->effectdecl.name, n->effectdecl.opnames[i]);
                int val_sid = AddStr(c, full_op);
                free(full_op);
                ChunkWrite(ch, OPPUSHSTR, n->line);
                ChunkWriteU16(ch, (uint16_t)val_sid, n->line);
                ChunkWrite(ch, OPLOADGLOBAL, n->line);
                ChunkWriteU16(ch, (uint16_t)sid, n->line);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fsid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            break;
        }
        case NCONST_EVAL: {
            if (n->single.expr) {
                CompRunCTFE(c, n->single.expr, n->line);
                ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
            }
            break;
        }
        case NATOMIC: {
            CompEmitExpr(c, n);
            ChunkWrite(ch, OPPOP, n->line);
            break;
        }
        default:
            // expression statement
            CompEmitExpr(c,n);
            ChunkWrite(ch,OPPOP,n->line);
            break;
    }
}

// public APIs
char g_current_file[512] = "";

Compiler *CompNew(void) {
    Compiler *c=calloc(1,sizeof(Compiler));
    strncpy(c->currentfilepath, g_current_file, sizeof(c->currentfilepath) - 1);
    c->currentfilepath[sizeof(c->currentfilepath) - 1] = '\0';
    c->strcap=16;
    c->strpool=malloc(c->strcap*sizeof(char*));
    c->isrepl=0;
    c->iseval=0;
    c->no_bounds_check = gNoBoundsCheck;
    c->strict_ovf = gStrictOvf;
    c->type_checking_enabled = gTypeCheckingEnabled;
    c->borrow_checker_enabled = gBorrowCheckerEnabled;
    c->immutable_by_default = gImmutableByDefault;
    c->strict_types = gStrictTypes;
    c->incremental_typing = gIncrementalTyping;
    c->parallel_compilation = gParallelCompilation;
    c->contract_check = gContractCheck;
    c->is_static_mode = gStaticMode;
    c->debug_build = gDebugBuild;
    // always create the top-level "main" function
    FnProto *mainfn=CompNewFn(c,"__main__");
    c->current=mainfn;

    // register built-in standard library functions
    CompNewFn(c, "Length");
    CompNewFn(c, "clock");
    CompNewFn(c, "SquareRoot");
    CompNewFn(c, "panic");
    CompNewFn(c, "ReflectToJson");
    CompNewFn(c, "ReflectToBytes");
    CompNewFn(c, "ReflectHash");
    CompNewFn(c, "ReflectDebugStr");
    CompNewFn(c, "SetPanicHook");
    CompNewFn(c, "cause");
    CompNewFn(c, "Absolute");
    CompNewFn(c, "String");
    CompNewFn(c, "str");
    CompNewFn(c, "append");
    CompNewFn(c, "Power");
    CompNewFn(c, "sin");
    CompNewFn(c, "cos");
    CompNewFn(c, "tan");
    CompNewFn(c, "log");
    CompNewFn(c, "Ceiling");
    CompNewFn(c, "floor");
    CompNewFn(c, "Minimum");
    CompNewFn(c, "Maximum");
    CompNewFn(c, "pop");
    CompNewFn(c, "insert");
    CompNewFn(c, "insert_at");
    CompNewFn(c, "remove");
    CompNewFn(c, "remove_at");
    CompNewFn(c, "slice");
    CompNewFn(c, "Ordinal");
    CompNewFn(c, "ByteAt");
    CompNewFn(c, "HashCode");
    CompNewFn(c, "Character");
    CompNewFn(c, "Substring");
    CompNewFn(c, "split");
    CompNewFn(c, "lines");
    CompNewFn(c, "chars");
    CompNewFn(c, "trim");
    CompNewFn(c, "trim_start");
    CompNewFn(c, "trim_end");
    CompNewFn(c, "repeat_str");
    CompNewFn(c, "repeat");
    CompNewFn(c, "WeakRefNew");
    CompNewFn(c, "WeakRefAlive");
    CompNewFn(c, "WeakRefUpgrade");
    CompNewFn(c, "type");
    CompNewFn(c, "clone");
    CompNewFn(c, "deep_clone");
    CompNewFn(c, "StrView");
    CompNewFn(c, "StrViewNew");
    CompNewFn(c, "str_view");
    CompNewFn(c, "TaskGroup");
    CompNewFn(c, "TaskGroupNew");
    CompNewFn(c, "SizeOf");
    CompNewFn(c, "AlignOf");
    CompNewFn(c, "OffsetOf");
    CompNewFn(c, "IsSend");
    CompNewFn(c, "IsSync");
    CompNewFn(c, "derive");
    CompNewFn(c, "repr");
    CompNewFn(c, "FormatValue");
    CompNewFn(c, "WriteFile");
    CompNewFn(c, "ReadFile");
    CompNewFn(c, "WriteFileAsync");
    CompNewFn(c, "ReadFileAsync");
    CompNewFn(c, "SocketListen");
    CompNewFn(c, "SocketAccept");
    CompNewFn(c, "SocketReceive");
    CompNewFn(c, "SocketSend");
    CompNewFn(c, "SocketClose");
    CompNewFn(c, "SocketConnect");
    CompNewFn(c, "UdpSocket");
    CompNewFn(c, "UdpSendTo");
    CompNewFn(c, "UdpReceiveFrom");
    CompNewFn(c, "Execute");
    CompNewFn(c, "exit");
    CompNewFn(c, "Random");
    CompNewFn(c, "round");

    // advanced Libraries - String
    CompNewFn(c, "split");
    CompNewFn(c, "replace");
    CompNewFn(c, "trim");
    CompNewFn(c, "lines");
    CompNewFn(c, "chars");
    CompNewFn(c, "trim_start");
    CompNewFn(c, "trim_end");
    CompNewFn(c, "trim_left");
    CompNewFn(c, "trim_right");
    CompNewFn(c, "repeat_str");
    CompNewFn(c, "lower");
    CompNewFn(c, "upper");
    CompNewFn(c, "find");
    CompNewFn(c, "starts");
    CompNewFn(c, "ends");

    // advanced Libraries - Array
    CompNewFn(c, "sort");
    CompNewFn(c, "Concatenate");
    CompNewFn(c, "contains");

    // advanced Libraries - Struct Reflection
    CompNewFn(c, "keys");
    CompNewFn(c, "values");

    // advanced Libraries - Math
    CompNewFn(c, "asin");
    CompNewFn(c, "acos");
    CompNewFn(c, "atan");
    CompNewFn(c, "atan2");
    CompNewFn(c, "sinh");
    CompNewFn(c, "cosh");
    CompNewFn(c, "tanh");
    CompNewFn(c, "Integer");
    CompNewFn(c, "float");
    CompNewFn(c, "Float");

    // comprehensive Math Library Extensions
    CompNewFn(c, "asinh");
    CompNewFn(c, "acosh");
    CompNewFn(c, "atanh");
    CompNewFn(c, "exp");
    CompNewFn(c, "log10");
    CompNewFn(c, "log2");
    CompNewFn(c, "cbrt");
    CompNewFn(c, "trunc");
    CompNewFn(c, "Hypotenuse");
    CompNewFn(c, "erf");
    CompNewFn(c, "erfc");
    CompNewFn(c, "tgamma");
    CompNewFn(c, "lgamma");
    CompNewFn(c, "GreatestCommonDivisor");
    CompNewFn(c, "LeastCommonMultiple");
    CompNewFn(c, "Factorial");
    CompNewFn(c, "nPr");
    CompNewFn(c, "nCr");
    CompNewFn(c, "IsPrime");
    CompNewFn(c, "ToRadians");
    CompNewFn(c, "ToDegrees");
    CompNewFn(c, "mean");
    CompNewFn(c, "median");
    CompNewFn(c, "StandardDeviation");
    CompNewFn(c, "variance");

    // advanced Libraries - System
    CompNewFn(c, "time");
    CompNewFn(c, "sleep");
    CompNewFn(c, "exists");
    CompNewFn(c, "RemoveFile");
    CompNewFn(c, "MakeDirectory");
    CompNewFn(c, "FileOpen");
    CompNewFn(c, "FileClose");
    CompNewFn(c, "FileReadLine");
    CompNewFn(c, "FileReadBytes");
    CompNewFn(c, "FileWrite");
    CompNewFn(c, "FileWriteLine");
    CompNewFn(c, "FileSeek");
    CompNewFn(c, "FileTell");
    CompNewFn(c, "FileFlush");
    CompNewFn(c, "FileEof");
    CompNewFn(c, "GetEnv");
    CompNewFn(c, "SetEnv");
    CompNewFn(c, "GetCap");
    CompNewFn(c, "html");
    CompNewFn(c, "shell");
    CompNewFn(c, "path");
    CompNewFn(c, "SecureString");
    CompNewFn(c, "CryptCompare");
    CompNewFn(c, "ConstantTimeCompare");
    CompNewFn(c, "ShmOpen");
    CompNewFn(c, "ShmWrite");
    CompNewFn(c, "ShmRead");
    CompNewFn(c, "ShmClose");
    CompNewFn(c, "breakpoint");
    CompNewFn(c, "ClipboardSet");
    CompNewFn(c, "ClipboardGet");
    CompNewFn(c, "notify");
    CompNewFn(c, "TrayAdd");
    CompNewFn(c, "TrayRemove");
    CompNewFn(c, "win");
    CompNewFn(c, "Button");
    CompNewFn(c, "MessageBox");
    CompNewFn(c, "loop");
    CompNewFn(c, "SdlInit");
    CompNewFn(c, "SdlWin");
    CompNewFn(c, "SdlClear");
    CompNewFn(c, "SdlRect");
    CompNewFn(c, "SdlCircle");
    CompNewFn(c, "SdlEvent");
    CompNewFn(c, "GuiDrag");
    CompNewFn(c, "GuiDrop");
    CompNewFn(c, "DomGet");
    CompNewFn(c, "DomSet");

    CompNewFn(c, "JsonParse");
    CompNewFn(c, "JsonStringify");
    CompNewFn(c, "JsonParseStream");
    CompNewFn(c, "typeof");
    CompNewFn(c, "CborEncode");
    CompNewFn(c, "CborDecode");
    CompNewFn(c, "MessagePackEncode");
    CompNewFn(c, "MessagePackDecode");
    CompNewFn(c, "CsvParse");
    CompNewFn(c, "CsvStringify");
    CompNewFn(c, "TomlParse");
    CompNewFn(c, "TomlStringify");
    CompNewFn(c, "XmlParse");
    CompNewFn(c, "XmlStringify");
    CompNewFn(c, "ProtobufEncodeObj");
    CompNewFn(c, "ProtobufDecodeObj");
    CompNewFn(c, "Utf8Len");
    CompNewFn(c, "Utf8CharAt");
    CompNewFn(c, "Utf8CodepointAt");
    CompNewFn(c, "Utf8ToChars");
    CompNewFn(c, "Utf8FromCodepoints");
    CompNewFn(c, "RegexMatch");
    CompNewFn(c, "RegexSearch");
    CompNewFn(c, "RegexReplace");
    CompNewFn(c, "UnicodeNormalize");
    CompNewFn(c, "LocaleCompare");

    // cryptography and Encodings
    CompNewFn(c, "MD5");
    CompNewFn(c, "SHA256");
    CompNewFn(c, "SHA512");
    CompNewFn(c, "SHA3256");
    CompNewFn(c, "SHA3512");
    CompNewFn(c, "AES256GCMEncrypt");
    CompNewFn(c, "AES256GCMDecrypt");
    CompNewFn(c, "Chacha20Poly1305Encrypt");
    CompNewFn(c, "Chacha20Poly1305Decrypt");
    CompNewFn(c, "HMACSHA256");
    CompNewFn(c, "HMACSHA512");
    CompNewFn(c, "PBKDF2");
    CompNewFn(c, "Scrypt");
    CompNewFn(c, "Argon2");
    CompNewFn(c, "RSAKeygen");
    CompNewFn(c, "RSASign");
    CompNewFn(c, "RSAVerify");
    CompNewFn(c, "ECDSAKeygen");
    CompNewFn(c, "ECDSASign");
    CompNewFn(c, "ECDSAVerify");
    CompNewFn(c, "Ed25519Keygen");
    CompNewFn(c, "Ed25519Sign");
    CompNewFn(c, "Ed25519Verify");
    CompNewFn(c, "X25519Keygen");
    CompNewFn(c, "X25519DH");
    CompNewFn(c, "SecureRandom");
    CompNewFn(c, "HexEncode");
    CompNewFn(c, "HexDecode");
    CompNewFn(c, "B64Enc");
    CompNewFn(c, "B64Dec");

    // Url encoding
    CompNewFn(c, "UrlEnc");
    CompNewFn(c, "UrlDec");

    // date/Time Formatting
    CompNewFn(c, "date");
    CompNewFn(c, "date_utc");
    CompNewFn(c, "DateComponentsUtc");
    CompNewFn(c, "DateComponentsLocal");

    // system Information
    CompNewFn(c, "platform");
    CompNewFn(c, "CurrentWorkingDirectory");

    // FFI support
    CompNewFn(c, "FFILoad");
    CompNewFn(c, "FFIFree");
    CompNewFn(c, "FFICall");
    CompNewFn(c, "COMCall");
    CompNewFn(c, "free");

    // SIMD support
    CompNewFn(c, "SimdAddRaw");
    CompNewFn(c, "SimdMulRaw");
    CompNewFn(c, "SimdSubRaw");
    CompNewFn(c, "SimdDivRaw");

    // concurrency Support
    CompNewFn(c, "Channel");
    CompNewFn(c, "send");
    CompNewFn(c, "Send");
    CompNewFn(c, "receive");
    CompNewFn(c, "Receive");
    CompNewFn(c, "close");
    CompNewFn(c, "Close");
    CompNewFn(c, "ChannelSend");
    CompNewFn(c, "ChannelReceive");
    CompNewFn(c, "ChannelClose");
    CompNewFn(c, "ChannelLen");
    CompNewFn(c, "ChannelCount");
    CompNewFn(c, "ChannelCap");
    CompNewFn(c, "ChannelIsClosed");
    CompNewFn(c, "mutex");
    CompNewFn(c, "lock");
    CompNewFn(c, "unlock");
    CompNewFn(c, "Semaphore");
    CompNewFn(c, "wait");
    CompNewFn(c, "post");
    CompNewFn(c, "AtomAdd");
    CompNewFn(c, "AtomSub");
    CompNewFn(c, "AtomGet");
    CompNewFn(c, "AtomSet");
    CompNewFn(c, "AtomCompareAndSwap");
    CompNewFn(c, "ParallelMapRaw");
    CompNewFn(c, "ParallelReduceRaw");
    CompNewFn(c, "actor");
    CompNewFn(c, "ActorSend");
    CompNewFn(c, "cancel");
    CompNewFn(c, "IsCancelled");
    CompNewFn(c, "TaskCancel");
    CompNewFn(c, "TaskIsCancelled");
    CompNewFn(c, "CurrentTask");

    // metaprogramming and Reflection Builtins
    CompNewFn(c, "fields");
    CompNewFn(c, "has");
    CompNewFn(c, "get");
    CompNewFn(c, "set");
    CompNewFn(c, "GetFunction");
    CompNewFn(c, "FunctionName");
    CompNewFn(c, "globals");
    CompNewFn(c, "Evaluate");
    CompNewFn(c, "CheckIntersect");
    CompNewFn(c, "pop");
    CompNewFn(c, "remove");
    CompNewFn(c, "remove_at");
    CompNewFn(c, "type");
    CompNewFn(c, "TypeOf");
    CompNewFn(c, "typeof");

    // Missing Networking and Huffman Builtins
    CompNewFn(c, "HuffmanDecode");
    CompNewFn(c, "DnsResolve");
    CompNewFn(c, "TlsHandshake");
    CompNewFn(c, "TlsSend");
    CompNewFn(c, "TlsReceive");
    CompNewFn(c, "TlsClose");

    // Math, SIMD, fft, bigint extensions
    CompNewFn(c, "SimdOp");
    CompNewFn(c, "AssertSnapshot");
    CompNewFn(c, "SimdFma");
    CompNewFn(c, "MatrixMulRaw");
    CompNewFn(c, "MatrixTransposeRaw");
    CompNewFn(c, "MatrixInverseRaw");
    CompNewFn(c, "MatrixLuRaw");
    CompNewFn(c, "MatrixCholeskyRaw");
    CompNewFn(c, "FftRaw");
    CompNewFn(c, "BigIntAdd");
    CompNewFn(c, "BigIntSub");
    CompNewFn(c, "BigIntMul");
    CompNewFn(c, "BigIntDiv");
    CompNewFn(c, "BigIntCmp");

    // Arena Allocator
    CompNewFn(c, "MakeArena");
    CompNewFn(c, "ArenaAllocArray");
    CompNewFn(c, "ArenaAllocStruct");
    CompNewFn(c, "ArenaFree");
    CompNewFn(c, "ArenaReset");
    CompNewFn(c, "ArenaAllocCount");
    CompNewFn(c, "ArenaAllocatedBytes");

    // Next-Gen Runtime Builtins
    CompNewFn(c, "ReinterpretCast");
    CompNewFn(c, "spawn_remote");
    CompNewFn(c, "MatMul");
    CompNewFn(c, "NurseryNew");
    CompNewFn(c, "NurseryWaitAll");
    CompNewFn(c, "RegionNew");
    CompNewFn(c, "RegionExit");
    CompNewFn(c, "TapeNew");
    CompNewFn(c, "TapeFree");
    CompNewFn(c, "TapeDefault");
    CompNewFn(c, "TapeVar");
    CompNewFn(c, "TapeOp");
    CompNewFn(c, "TapeGetVal");
    CompNewFn(c, "TapeGetGrad");
    CompNewFn(c, "TapeBackward");
    CompNewFn(c, "TapeReset");
    CompNewFn(c, "TapeTensorVar");
    CompNewFn(c, "TapeTensorMatMul");
    CompNewFn(c, "TapeTensorAdd");
    CompNewFn(c, "TapeTensorRelu");
    CompNewFn(c, "TapeTensorGetVal");
    CompNewFn(c, "TapeTensorGetGrad");
    CompNewFn(c, "TapeTensorBackward");

    // Systems Built-in Functions
    CompNewFn(c, "MMapOpen");
    CompNewFn(c, "MMapRead");
    CompNewFn(c, "MMapWrite");
    CompNewFn(c, "MMapReadByte");
    CompNewFn(c, "MMapWriteByte");
    CompNewFn(c, "MMapFlush");
    CompNewFn(c, "MMapClose");

    CompNewFn(c, "AtomicI64New");
    CompNewFn(c, "AtomicI64Free");
    CompNewFn(c, "AtomicI64Load");
    CompNewFn(c, "AtomicI64Store");
    CompNewFn(c, "AtomicI64Add");
    CompNewFn(c, "AtomicI64Sub");
    CompNewFn(c, "AtomicI64Cas");
    CompNewFn(c, "AtomicI64Exchange");
    CompNewFn(c, "AtomicFence");

    CompNewFn(c, "ProcessSpawn");
    CompNewFn(c, "ProcessRunC");
    CompNewFn(c, "ProcessWriteStdin");
    CompNewFn(c, "ProcessReadStdout");
    CompNewFn(c, "ProcessReadStderr");
    CompNewFn(c, "ProcessWait");
    CompNewFn(c, "ProcessKill");
    CompNewFn(c, "ProcessExitCode");
    CompNewFn(c, "ProcessClose");

    CompNewFn(c, "SystemCpuCount");
    CompNewFn(c, "SystemMemoryTotal");
    CompNewFn(c, "SystemMemoryAvailable");
    CompNewFn(c, "SystemPid");

    CompNewFn(c, "NativeLibraryLoad");
    CompNewFn(c, "NativeLibraryGet");
    CompNewFn(c, "NativeCallInt0");
    CompNewFn(c, "NativeCallInt1");
    CompNewFn(c, "NativeCallInt2");
    CompNewFn(c, "NativeLibraryFree");

    CompNewFn(c, "TimerNowNanos");
    CompNewFn(c, "TimerNowMicros");
    CompNewFn(c, "TimerNowMillis");

    CompNewFn(c, "SocketListen");
    CompNewFn(c, "SocketAccept");
    CompNewFn(c, "SocketConnect");
    CompNewFn(c, "SocketSend");
    CompNewFn(c, "SocketRecv");
    CompNewFn(c, "SocketClose");

    CompNewFn(c, "SecureRandomBytes");
    CompNewFn(c, "SecureRandomI64");
    CompNewFn(c, "SecureRandomUuid");

    CompNewFn(c, "FileWatcherNew");
    CompNewFn(c, "FileWatcherPoll");
    CompNewFn(c, "FileWatcherClose");

    CompNewFn(c, "SimdVec8fNew");
    CompNewFn(c, "SimdVec8fAdd");
    CompNewFn(c, "SimdVec8fMul");
    CompNewFn(c, "SimdVec8fFmadd");
    CompNewFn(c, "SimdVec8fSum");
    CompNewFn(c, "SimdVec8fToArray");
    CompNewFn(c, "SimdVec8fFree");

    CompNewFn(c, "UdpSocketBind");
    CompNewFn(c, "UdpSocketNew");
    CompNewFn(c, "UdpSocketSendTo");
    CompNewFn(c, "UdpSocketRecvFrom");
    CompNewFn(c, "UdpSocketClose");

    CompNewFn(c, "ArenaNew");
    CompNewFn(c, "ArenaAlloc");
    CompNewFn(c, "ArenaReset");
    CompNewFn(c, "ArenaUsed");
    CompNewFn(c, "ArenaFree");

    CompNewFn(c, "LockFreeQueueNew");
    CompNewFn(c, "LockFreeQueuePush");
    CompNewFn(c, "LockFreeQueuePop");
    CompNewFn(c, "LockFreeQueueFree");

    CompNewFn(c, "CryptoSha256");
    CompNewFn(c, "CryptoSha512");
    CompNewFn(c, "CryptoHmacSha256");

    CompNewFn(c, "CompressDeflate");
    CompNewFn(c, "CompressInflate");

    CompNewFn(c, "ThreadLocalNew");
    CompNewFn(c, "ThreadLocalSet");
    CompNewFn(c, "ThreadLocalGet");
    CompNewFn(c, "ThreadLocalFree");

    CompNewFn(c, "MemoryPoolNew");
    CompNewFn(c, "MemoryPoolAlloc");
    CompNewFn(c, "MemoryPoolFree");
    CompNewFn(c, "MemoryPoolAvailable");
    CompNewFn(c, "MemoryPoolDestroy");

    CompNewFn(c, "IpcQueueCreate");
    CompNewFn(c, "IpcQueueOpen");
    CompNewFn(c, "IpcQueuePush");
    CompNewFn(c, "IpcQueuePop");
    CompNewFn(c, "IpcQueueClose");

    CompNewFn(c, "EnvGet");
    CompNewFn(c, "EnvSet");
    CompNewFn(c, "EnvCwd");
    CompNewFn(c, "EnvSetCwd");

    CompNewFn(c, "BitPopCount");
    CompNewFn(c, "BitClz");
    CompNewFn(c, "BitCtz");
    CompNewFn(c, "BitRotl");
    CompNewFn(c, "BitRotr");
    CompNewFn(c, "BitByteSwap");

    CompNewFn(c, "FileSystemSize");
    CompNewFn(c, "FileSystemIsFile");
    CompNewFn(c, "FileSystemIsDir");
    CompNewFn(c, "FileSystemModifiedTime");
    CompNewFn(c, "FileSystemCopy");
    CompNewFn(c, "FileSystemWriteText");
    CompNewFn(c, "FileSystemReadText");
    CompNewFn(c, "FileSystemDelete");
    CompNewFn(c, "FileSystemExists");
    CompNewFn(c, "FileSystemListDir");
    CompNewFn(c, "FileSystemMakeDir");
    CompNewFn(c, "FileSystemAppendText");
    CompNewFn(c, "HttpFetch");

    CompNewFn(c, "AesGcmEncrypt");
    CompNewFn(c, "AesGcmDecrypt");

    CompNewFn(c, "MemoryProtectSet");

    CompNewFn(c, "ProcessWorkingSet");
    CompNewFn(c, "ProcessPeakWorkingSet");
    CompNewFn(c, "ProcessCpuTime");

    CompNewFn(c, "OsSignalIgnoreBreak");
    CompNewFn(c, "OsSignalGenerateInterrupt");

    CompNewFn(c, "UuidGenerate");
    CompNewFn(c, "UuidIsValid");
    CompNewFn(c, "WeakRefNew");
    CompNewFn(c, "WeakRefAlive");
    CompNewFn(c, "WeakRefUpgrade");

    CompNewFn(c, "CpuPhysicalCores");
    CompNewFn(c, "CpuLogicalCores");
    CompNewFn(c, "CpuPageSize");

    CompNewFn(c, "NamedPipeCreateServer");
    CompNewFn(c, "NamedPipeCall");
    CompNewFn(c, "NamedPipeClose");

    CompNewFn(c, "FastMathSqrtVec8f");
    CompNewFn(c, "FastMathRsqrtVec8f");
    CompNewFn(c, "FastMathMinVec8f");
    CompNewFn(c, "FastMathMaxVec8f");

    CompNewFn(c, "RegistryGetString");
    CompNewFn(c, "RegistrySetString");
    CompNewFn(c, "RegistryGetDword");
    CompNewFn(c, "RegistrySetDword");
    CompNewFn(c, "RegistryDeleteValue");

    CompNewFn(c, "ConsoleSetColor");
    CompNewFn(c, "ConsoleResetColor");
    CompNewFn(c, "ConsoleSetCursorPos");
    CompNewFn(c, "ConsoleGetSize");

    CompNewFn(c, "DiskVolumeFreeSpace");
    CompNewFn(c, "DiskVolumeTotalSpace");
    CompNewFn(c, "DiskVolumeVolumeName");
    CompNewFn(c, "DiskVolumeFileSystemName");

    CompNewFn(c, "ThreadSyncCreateMutex");
    CompNewFn(c, "ThreadSyncLock");
    CompNewFn(c, "ThreadSyncUnlock");
    CompNewFn(c, "ThreadSyncDestroy");

    CompNewFn(c, "MemoryStreamNew");
    CompNewFn(c, "MemoryStreamWriteByte");
    CompNewFn(c, "MemoryStreamWriteInt32");
    CompNewFn(c, "MemoryStreamWriteInt64");
    CompNewFn(c, "MemoryStreamWriteString");
    CompNewFn(c, "MemoryStreamReadByte");
    CompNewFn(c, "MemoryStreamReadInt32");
    CompNewFn(c, "MemoryStreamReadInt64");
    CompNewFn(c, "MemoryStreamReadString");
    CompNewFn(c, "MemoryStreamSeek");
    CompNewFn(c, "MemoryStreamPosition");
    CompNewFn(c, "MemoryStreamLength");
    CompNewFn(c, "MemoryStreamToHex");
    CompNewFn(c, "MemoryStreamDestroy");

    CompNewFn(c, "SystemPowerAcStatus");
    CompNewFn(c, "SystemPowerBatteryPercent");
    CompNewFn(c, "SystemPowerBatteryLifeTime");
    CompNewFn(c, "SystemPowerIsCharging");

    CompNewFn(c, "NetworkInterfacePrimaryIp");
    CompNewFn(c, "NetworkInterfacePrimaryMac");

    CompNewFn(c, "FastMatrixIdentity");
    CompNewFn(c, "FastMatrixMultiply");
    CompNewFn(c, "FastMatrixTransformVec4");
    CompNewFn(c, "FastMatrixTranspose");

    CompNewFn(c, "OsSemaphoreCreate");
    CompNewFn(c, "OsSemaphoreAcquire");
    CompNewFn(c, "OsSemaphoreRelease");
    CompNewFn(c, "OsSemaphoreDestroy");

    CompNewFn(c, "ProcessWorkingSetCurrent");
    CompNewFn(c, "ProcessWorkingSetPeak");
    CompNewFn(c, "ProcessWorkingSetPageFaults");
    CompNewFn(c, "ProcessWorkingSetTrim");

    CompNewFn(c, "HardwareTimestampRdtsc");
    CompNewFn(c, "HardwareTimestampRdtscp");
    CompNewFn(c, "HardwareTimestampTicksPerSecond");
    CompNewFn(c, "HardwareTimestampNanoseconds");

    CompNewFn(c, "FileLockAcquireShared");
    CompNewFn(c, "FileLockAcquireExclusive");
    CompNewFn(c, "FileLockRelease");
    CompNewFn(c, "FileLockIsLocked");

    CompNewFn(c, "FastChecksumCrc32c");
    CompNewFn(c, "FastChecksumCrc32cUpdate");
    CompNewFn(c, "FastChecksumAdler32");
    CompNewFn(c, "FastChecksumFnv1a64");

    CompNewFn(c, "OsEventCreate");
    CompNewFn(c, "OsEventSet");
    CompNewFn(c, "OsEventReset");
    CompNewFn(c, "OsEventWait");
    CompNewFn(c, "OsEventDestroy");

    CompNewFn(c, "EntropyPoolHardwareSeed");
    CompNewFn(c, "EntropyPoolHardwareRandomInt64");
    CompNewFn(c, "EntropyPoolHardwareEntropyAvailable");
    CompNewFn(c, "EntropyPoolSystemEntropyBytes");

    CompNewFn(c, "ThreadSchedulerSetAffinity");
    CompNewFn(c, "ThreadSchedulerGetProcessAffinity");
    CompNewFn(c, "ThreadSchedulerSetPriority");
    CompNewFn(c, "ThreadSchedulerGetPriority");

    CompNewFn(c, "SystemLocaleCurrentLocaleName");
    CompNewFn(c, "SystemLocaleTimezoneName");
    CompNewFn(c, "SystemLocaleTimezoneBiasMinutes");
    CompNewFn(c, "SystemLocaleIsDaylightSaving");

    CompNewFn(c, "WaitableTimerCreate");
    CompNewFn(c, "WaitableTimerSet");
    CompNewFn(c, "WaitableTimerWait");
    CompNewFn(c, "WaitableTimerCancel");
    CompNewFn(c, "WaitableTimerDestroy");

    CompNewFn(c, "FastGeometryDot3");
    CompNewFn(c, "FastGeometryCross3");
    CompNewFn(c, "FastGeometryNormalize3");
    CompNewFn(c, "FastGeometryDistance3");

    CompNewFn(c, "ProcessTelemetryCommandLine");
    CompNewFn(c, "ProcessTelemetryExecutablePath");
    CompNewFn(c, "ProcessTelemetryProcessId");
    CompNewFn(c, "ProcessTelemetryThreadId");
    CompNewFn(c, "ProcessTelemetryKernelUserCpuTimes");

    CompNewFn(c, "ReadWriteLockNew");
    CompNewFn(c, "ReadWriteLockLockShared");
    CompNewFn(c, "ReadWriteLockUnlockShared");
    CompNewFn(c, "ReadWriteLockLockExclusive");
    CompNewFn(c, "ReadWriteLockUnlockExclusive");
    CompNewFn(c, "ReadWriteLockTryLockShared");
    CompNewFn(c, "ReadWriteLockTryLockExclusive");
    CompNewFn(c, "ReadWriteLockDestroy");

    CompNewFn(c, "AlignedBufferAlloc");
    CompNewFn(c, "AlignedBufferWriteBytes");
    CompNewFn(c, "AlignedBufferReadBytes");
    CompNewFn(c, "AlignedBufferIsAligned");
    CompNewFn(c, "AlignedBufferFree");

    CompNewFn(c, "SimdVec8iAdd");
    CompNewFn(c, "SimdVec8iSub");
    CompNewFn(c, "SimdVec8iMul");
    CompNewFn(c, "SimdVec8iBitwiseAnd");
    CompNewFn(c, "SimdVec8iBitwiseOr");
    CompNewFn(c, "SimdVec8iBitwiseXor");

    CompNewFn(c, "CryptoKdfPbkdf2Sha256");
    CompNewFn(c, "CryptoKdfPbkdf2Sha512");
    CompNewFn(c, "CryptoKdfVerifyPassword");

    CompNewFn(c, "SystemDisplayPrimaryResolution");
    CompNewFn(c, "SystemDisplayVirtualScreenBounds");
    CompNewFn(c, "SystemDisplayWorkArea");
    CompNewFn(c, "SystemDisplayMonitorCount");

    CompNewFn(c, "SharedSpinlockOpenOrCreate");
    CompNewFn(c, "SharedSpinlockAcquire");
    CompNewFn(c, "SharedSpinlockTryAcquire");
    CompNewFn(c, "SharedSpinlockRelease");
    CompNewFn(c, "SharedSpinlockDestroy");

    CompNewFn(c, "ThreadBarrierNew");
    CompNewFn(c, "ThreadBarrierWait");
    CompNewFn(c, "ThreadBarrierDestroy");

    CompNewFn(c, "JobObjectCreate");
    CompNewFn(c, "JobObjectAssignProcess");
    CompNewFn(c, "JobObjectSetMemoryLimit");
    CompNewFn(c, "JobObjectTerminateAll");
    CompNewFn(c, "JobObjectDestroy");

    CompNewFn(c, "SharedRingBufferCreate");
    CompNewFn(c, "SharedRingBufferWrite");
    CompNewFn(c, "SharedRingBufferRead");
    CompNewFn(c, "SharedRingBufferAvailableRead");
    CompNewFn(c, "SharedRingBufferAvailableWrite");
    CompNewFn(c, "SharedRingBufferDestroy");

    CompNewFn(c, "CryptoHmacSha256");
    CompNewFn(c, "CryptoHmacSha512");
    CompNewFn(c, "CryptoHmacVerify");

    CompNewFn(c, "SimdVec4dAdd");
    CompNewFn(c, "SimdVec4dSub");
    CompNewFn(c, "SimdVec4dMul");
    CompNewFn(c, "SimdVec4dDiv");
    CompNewFn(c, "SimdVec4dSqrt");
    CompNewFn(c, "SimdVec4dDot");

    CompNewFn(c, "SystemIdentityUserName");
    CompNewFn(c, "SystemIdentityIsAdmin");
    CompNewFn(c, "SystemIdentityProcessIntegrityLevel");

    CompNewFn(c, "ConditionVariableNew");
    CompNewFn(c, "ConditionVariableWaitSRW");
    CompNewFn(c, "ConditionVariableNotifyOne");
    CompNewFn(c, "ConditionVariableNotifyAll");
    CompNewFn(c, "ConditionVariableDestroy");

    CompNewFn(c, "ProcessPrioritySetClass");
    CompNewFn(c, "ProcessPriorityGetClass");
    CompNewFn(c, "ProcessPrioritySetEcoMode");

    CompNewFn(c, "FastMemSearchFindByte");
    CompNewFn(c, "FastMemSearchFindSequence");
    CompNewFn(c, "FastMemSearchCountByte");

    CompNewFn(c, "CryptoChaCha20Encrypt");
    CompNewFn(c, "CryptoChaCha20Decrypt");

    CompNewFn(c, "SimdVec16sAdd");
    CompNewFn(c, "SimdVec16sSub");
    CompNewFn(c, "SimdVec16sMul");
    CompNewFn(c, "SimdVec16sAddSaturated");
    CompNewFn(c, "SimdVec16sSubSaturated");

    CompNewFn(c, "VirtualMemoryMapQueryAddress");
    CompNewFn(c, "VirtualMemoryMapPageSize");
    CompNewFn(c, "VirtualMemoryMapAllocationGranularity");

    CompNewFn(c, "ThreadPoolWorkCreate");
    CompNewFn(c, "ThreadPoolWorkSubmit");
    CompNewFn(c, "ThreadPoolWorkWait");
    CompNewFn(c, "ThreadPoolWorkClose");

    CompNewFn(c, "SymLinkCreateFile");
    CompNewFn(c, "SymLinkCreateDirectory");
    CompNewFn(c, "SymLinkResolve");
    CompNewFn(c, "SymLinkIsSymLink");

    CompNewFn(c, "StopwatchFrequency");
    CompNewFn(c, "StopwatchCounter");

    CompNewFn(c, "SimdVec32u8AddSaturated");
    CompNewFn(c, "SimdVec32u8SubSaturated");
    CompNewFn(c, "SimdVec32u8Average");
    CompNewFn(c, "SimdVec32u8Min");
    CompNewFn(c, "SimdVec32u8Max");

    CompNewFn(c, "ProcessMemInfoQuery");

    CompNewFn(c, "FilePrefetchVirtualRange");
    CompNewFn(c, "FilePrefetchSetAdvice");

    CompNewFn(c, "ThreadPoolTimerCreate");
    CompNewFn(c, "ThreadPoolTimerSet");
    CompNewFn(c, "ThreadPoolTimerWait");
    CompNewFn(c, "ThreadPoolTimerClose");

    CompNewFn(c, "DirectIoOpen");
    CompNewFn(c, "DirectIoRead");
    CompNewFn(c, "DirectIoWrite");
    CompNewFn(c, "DirectIoClose");

    CompNewFn(c, "CryptoSha3Sha256");
    CompNewFn(c, "CryptoSha3Sha512");
    CompNewFn(c, "CryptoSha3Keccak256");

    CompNewFn(c, "SimdVec8fSum");
    CompNewFn(c, "SimdVec8fMinElement");
    CompNewFn(c, "SimdVec8fMaxElement");
    CompNewFn(c, "SimdVec8fNorm");

    CompNewFn(c, "ConsoleAnsiGetSize");
    CompNewFn(c, "ConsoleAnsiGetCursorPosition");
    CompNewFn(c, "ConsoleAnsiSetCursorPosition");
    CompNewFn(c, "ConsoleAnsiClear");
    CompNewFn(c, "ConsoleAnsiEnableVirtualTerminal");

    CompNewFn(c, "WaitOnAddressWait");
    CompNewFn(c, "WaitOnAddressWakeOne");
    CompNewFn(c, "WaitOnAddressWakeAll");

    CompNewFn(c, "CryptoBlake2Blake2b");
    CompNewFn(c, "CryptoBlake2Blake2s");

    CompNewFn(c, "ProcessAffinityGet");
    CompNewFn(c, "ProcessAffinitySet");
    CompNewFn(c, "ProcessAffinitySetCurrentThread");

    CompNewFn(c, "VirtualMemoryLockLock");
    CompNewFn(c, "VirtualMemoryLockUnlock");

    CompNewFn(c, "FastBmi2Pext");
    CompNewFn(c, "FastBmi2Pdep");
    CompNewFn(c, "FastBmi2Bzhi");

    CompNewFn(c, "HardLinkCreate");
    CompNewFn(c, "HardLinkGetCount");

    CompNewFn(c, "SparseFileSetSparse");
    CompNewFn(c, "SparseFileAllocateSparse");

    CompNewFn(c, "FileMemoryCommitFlush");

    CompNewFn(c, "CryptoPoly1305Auth");

    CompNewFn(c, "SystemThreadTelemetryGetTimes");
    CompNewFn(c, "SystemThreadTelemetryGetCycles");

    CompNewFn(c, "MemoryPressureWatcherQuery");

    CompNewFn(c, "SimdStringMatchFind");

    CompNewFn(c, "FileIoRingSubmitCopy");

    CompNewFn(c, "CryptoArgon2Hash");

    CompNewFn(c, "SimdVec4qNew");
    CompNewFn(c, "SimdVec4qAdd");
    CompNewFn(c, "SimdVec4qSub");
    CompNewFn(c, "SimdVec4qBitAnd");
    CompNewFn(c, "SimdVec4qBitOr");
    CompNewFn(c, "SimdVec4qBitXor");
    CompNewFn(c, "SimdVec4qGet");

    CompNewFn(c, "ProcessMemoryProtectProtect");

    CompNewFn(c, "HardwareCacheInfoGetHierarchy");

    CompNewFn(c, "FastBitPermuteBswap64");
    CompNewFn(c, "FastBitPermuteBswap32");
    CompNewFn(c, "FastBitPermuteBswap16");
    CompNewFn(c, "FastBitPermuteRbit64");

    CompNewFn(c, "SimdDotProductFmaDot8f");
    CompNewFn(c, "SimdDotProductFmaFma");

    CompNewFn(c, "SimdVec16u8Adds");
    CompNewFn(c, "SimdVec16u8Subs");
    CompNewFn(c, "SimdVec16u8Avg");

    CompNewFn(c, "SimdMatrix4x4Mul");
    CompNewFn(c, "SimdMatrix4x4Det");

    CompNewFn(c, "OsSharedMemoryMutexCreate");
    CompNewFn(c, "OsSharedMemoryMutexAcquire");
    CompNewFn(c, "OsSharedMemoryMutexRelease");
    CompNewFn(c, "OsSharedMemoryMutexClose");

    CompNewFn(c, "OsSystemTimerResolutionGetCaps");
    CompNewFn(c, "OsSystemTimerResolutionBegin");
    CompNewFn(c, "OsSystemTimerResolutionEnd");

    CompNewFn(c, "CryptoSipHash64Hash");
    CompNewFn(c, "CryptoSipHash128Hash");

    CompNewFn(c, "CryptoXChaCha20Poly1305EncryptC");
    CompNewFn(c, "CryptoXChaCha20Poly1305DecryptC");
    CompNewFn(c, "CryptoSha512_256HashC");
    CompNewFn(c, "CryptoHkdfExtractC");
    CompNewFn(c, "CryptoHkdfExpandC");
    CompNewFn(c, "CryptoAes128CmacAuthenticateC");
    CompNewFn(c, "BitSet256NewC");
    CompNewFn(c, "BitSet256SetC");
    CompNewFn(c, "BitSet256TestC");
    CompNewFn(c, "BitSet256CountOnesC");
    CompNewFn(c, "BitSet256BitAndC");
    CompNewFn(c, "BitSet256BitOrC");
    CompNewFn(c, "BitSet256BitXorC");
    CompNewFn(c, "FastBloomFilterCreateC");
    CompNewFn(c, "FastBloomFilterAddC");
    CompNewFn(c, "FastBloomFilterContainsC");

    CompNewFn(c, "RawDnsResolveC");
    CompNewFn(c, "WebSocketFrameEncodeC");
    CompNewFn(c, "WebSocketFrameDecodeC");
    CompNewFn(c, "IcmpPingEchoC");
    CompNewFn(c, "Http11ParseRequestC");
    CompNewFn(c, "Http11ParseResponseC");
    CompNewFn(c, "CircularByteBufferNewC");
    CompNewFn(c, "CircularByteBufferWriteC");
    CompNewFn(c, "CircularByteBufferReadC");
    CompNewFn(c, "RadixTreeNewC");
    CompNewFn(c, "RadixTreeInsertC");
    CompNewFn(c, "RadixTreeLookupC");
    CompNewFn(c, "RadixTreePrefixSearchC");
    CompNewFn(c, "HAMTGetC");
    CompNewFn(c, "HAMTInsertC");
    CompNewFn(c, "HAMTNewC");
    CompNewFn(c, "HazardPointerAcquireC");
    CompNewFn(c, "HazardPointerNewC");
    CompNewFn(c, "HazardPointerReleaseC");
    CompNewFn(c, "StealingDequeNewC");
    CompNewFn(c, "StealingDequePopC");
    CompNewFn(c, "StealingDequePushC");
    CompNewFn(c, "StealingDequeStealC");
    CompNewFn(c, "TarExtractListC");
    CompNewFn(c, "WaveletNewC");
    CompNewFn(c, "WaveletRankC");
    CompNewFn(c, "WinmmAudioPlayC");

    CompNewFn(c, "AtomicNew");
    CompNewFn(c, "Base32DecodeC");
    CompNewFn(c, "Base32EncodeC");
    CompNewFn(c, "Base85DecodeC");
    CompNewFn(c, "Base85EncodeC");
    CompNewFn(c, "BmpFileParseC");
    CompNewFn(c, "CSVParseC");
    CompNewFn(c, "Complex128AbsC");
    CompNewFn(c, "Complex128AddC");
    CompNewFn(c, "Complex128ArgC");
    CompNewFn(c, "Complex128ConjC");
    CompNewFn(c, "Complex128DivC");
    CompNewFn(c, "Complex128ExpC");
    CompNewFn(c, "Complex128LogC");
    CompNewFn(c, "Complex128MulC");
    CompNewFn(c, "Complex128NewC");
    CompNewFn(c, "Complex128PowC");
    CompNewFn(c, "Complex128SqrtC");
    CompNewFn(c, "Complex128SubC");
    CompNewFn(c, "CryptoAesCbcEncryptC");
    CompNewFn(c, "CryptoAesCbcDecryptC");
    CompNewFn(c, "CryptoCrc32C");
    CompNewFn(c, "CryptoPbkdf2C");
    CompNewFn(c, "CryptoTotpC");
    CompNewFn(c, "CryptoX25519C");
    CompNewFn(c, "CryptoXxHashC");
    CompNewFn(c, "CuckooFilterContainsC");
    CompNewFn(c, "CuckooFilterInsertC");
    CompNewFn(c, "CuckooFilterNewC");
    CompNewFn(c, "DSUFindC");
    CompNewFn(c, "DSUNewC");
    CompNewFn(c, "DSUSameC");
    CompNewFn(c, "DSUUnionC");
    CompNewFn(c, "EtwEmitC");
    CompNewFn(c, "FenwickTreeAddC");
    CompNewFn(c, "FenwickTreeNewC");
    CompNewFn(c, "FenwickTreeQueryC");
    CompNewFn(c, "GaussQuadC");
    CompNewFn(c, "GdiBitmapCreateC");
    CompNewFn(c, "GdiBitmapSaveC");
    CompNewFn(c, "GdiBitmapSetPixelC");
    CompNewFn(c, "IniParseC");
    CompNewFn(c, "JSONParseC");
    CompNewFn(c, "JSONStringifyC");
    CompNewFn(c, "LagrangeInterpC");
    CompNewFn(c, "LinearSolveC");
    CompNewFn(c, "LockFreeStackNewC");
    CompNewFn(c, "LockFreeStackPopC");
    CompNewFn(c, "LockFreeStackPushC");
    CompNewFn(c, "MTNewC");
    CompNewFn(c, "MTNextFloatC");
    CompNewFn(c, "MTNextU64C");
    CompNewFn(c, "MillerRabinC");
    CompNewFn(c, "MillerRabinNextPrimeC");
    CompNewFn(c, "MinMaxHeapMaxC");
    CompNewFn(c, "MinMaxHeapMinC");
    CompNewFn(c, "MinMaxHeapNewC");
    CompNewFn(c, "MinMaxHeapPushC");
    CompNewFn(c, "MinMaxHeapSizeC");
    CompNewFn(c, "MpscQueueNewC");
    CompNewFn(c, "MpscQueuePopC");
    CompNewFn(c, "MpscQueuePushC");
    CompNewFn(c, "MsgPackEncodeC");
    CompNewFn(c, "NtfsAdsReadC");
    CompNewFn(c, "NtfsAdsWriteC");
    CompNewFn(c, "NtpQueryC");
    CompNewFn(c, "OsClipboardClearC");
    CompNewFn(c, "OsClipboardGetC");
    CompNewFn(c, "OsClipboardSetC");
    CompNewFn(c, "OsConsoleRawModeC");
    CompNewFn(c, "OsFiberCreateC");
    CompNewFn(c, "OsHeapWalkC");
    CompNewFn(c, "OsIocpCreateC");
    CompNewFn(c, "OsIocpGetC");
    CompNewFn(c, "OsIocpPostC");
    CompNewFn(c, "OsModuleEnumC");
    CompNewFn(c, "OsNamedEventCloseC");
    CompNewFn(c, "OsNamedEventCreateC");
    CompNewFn(c, "OsNamedEventResetC");
    CompNewFn(c, "OsNamedEventSetC");
    CompNewFn(c, "OsNamedEventWaitC");
    CompNewFn(c, "OsProcessSnapshotC");
    CompNewFn(c, "OsSymlinkCreateC");
    CompNewFn(c, "OsSymlinkReadC");
    CompNewFn(c, "OsTokenPrivilegesC");
    CompNewFn(c, "OsVirtualProtectC");
    CompNewFn(c, "OsVirtualQueryC");
    CompNewFn(c, "OsWindowEnumC");
    CompNewFn(c, "OsWow64QueryC");
    CompNewFn(c, "ParallelMap");
    CompNewFn(c, "PdbSymbolResolveC");
    CompNewFn(c, "PdhQueryC");
    CompNewFn(c, "RationalAddC");
    CompNewFn(c, "RationalDivC");
    CompNewFn(c, "RationalEqC");
    CompNewFn(c, "RationalMulC");
    CompNewFn(c, "RationalNewC");
    CompNewFn(c, "RationalSubC");
    CompNewFn(c, "RationalToFloatC");
    CompNewFn(c, "RegexMatchC");
    CompNewFn(c, "RegexReplaceC");
    CompNewFn(c, "RegexSplitC");
    CompNewFn(c, "RunningStatsAddC");
    CompNewFn(c, "RunningStatsMeanC");
    CompNewFn(c, "RunningStatsNewC");
    CompNewFn(c, "RunningStatsStdC");
    CompNewFn(c, "RunningStatsVarC");
    CompNewFn(c, "SegTreeNewC");
    CompNewFn(c, "SegTreeQueryC");
    CompNewFn(c, "SegTreeUpdateC");
    CompNewFn(c, "SimdBroadcastC");
    CompNewFn(c, "SimdConvertIntToFloatC");
    CompNewFn(c, "SimdCrc32cC");
    CompNewFn(c, "SimdDot");
    CompNewFn(c, "SimdSum");
    CompNewFn(c, "SkipListContainsC");
    CompNewFn(c, "SkipListInsertC");
    CompNewFn(c, "SkipListLenC");
    CompNewFn(c, "SkipListNewC");
    CompNewFn(c, "SmtpSendC");
    CompNewFn(c, "SocketAcceptSync");
    CompNewFn(c, "SocketConnectSync");
    CompNewFn(c, "SocketListenSync");
    CompNewFn(c, "SocketReceiveSync");
    CompNewFn(c, "SocketRecvSync");
    CompNewFn(c, "SocketSendSync");
    CompNewFn(c, "Socks5ConnectC");
    CompNewFn(c, "StackUnwinderC");
    CompNewFn(c, "StatKurtosisC");
    CompNewFn(c, "StatMaxC");
    CompNewFn(c, "StatMeanC");
    CompNewFn(c, "StatMinC");
    CompNewFn(c, "StatPercentileC");
    CompNewFn(c, "StatSkewnessC");
    CompNewFn(c, "StatStddevC");
    CompNewFn(c, "StatVarianceC");
    CompNewFn(c, "SuffixArrayBuildC");
    CompNewFn(c, "SuffixArraySearchC");
    CompNewFn(c, "TOMLParseC");
    CompNewFn(c, "TreapContainsC");
    CompNewFn(c, "TreapInsertC");
    CompNewFn(c, "TreapMaxC");
    CompNewFn(c, "TreapMinC");
    CompNewFn(c, "TreapNewC");
    CompNewFn(c, "UdpMulticastJoinC");
    CompNewFn(c, "WavFileParseC");
    CompNewFn(c, "WinHttpGetC");
    CompNewFn(c, "WinHttpPostC");
    CompNewFn(c, "ShmRingNewC");
    CompNewFn(c, "ShmRingPushC");
    CompNewFn(c, "ShmRingPopC");
    CompNewFn(c, "ShmRingAvailableC");
    CompNewFn(c, "ShmRingCloseC");
    CompNewFn(c, "ZipArchiveCreateC");
    CompNewFn(c, "ZipArchiveExtractC");
    CompNewFn(c, "ZipArchiveListC");

    /* Neural network operations */
    CompNewFn(c, "NnLinear");
    CompNewFn(c, "NnForward");
    CompNewFn(c, "NnRelu");
    CompNewFn(c, "NnSoftmax");
    CompNewFn(c, "NnMseLoss");
    CompNewFn(c, "NnCrossEntropy");
    CompNewFn(c, "NnLossVal");
    CompNewFn(c, "NnGetVal");
    CompNewFn(c, "NnSGD");
    CompNewFn(c, "NnAdam");
    CompNewFn(c, "NnRMSProp");
    CompNewFn(c, "NnZeroGrad");

    /* Static mode optimization diagnostics */
    CompNewFn(c, "GetStaticRcEliminated");

    /* Work-stealing scheduler interface */
    CompNewFn(c, "GreenSchedStats");
    CompNewFn(c, "GreenSchedSubmit");
    CompNewFn(c, "GreenSchedYield");
    CompNewFn(c, "GreenSchedWorkers");
    CompNewFn(c, "GreenSchedParallelFor");

    /* Physical units and tensor operations */
    CompNewFn(c, "PhysUnit");
    CompNewFn(c, "Meter");
    CompNewFn(c, "Kilogram");
    CompNewFn(c, "Second");
    CompNewFn(c, "Newton");
    CompNewFn(c, "Joule");
    CompNewFn(c, "Watt");
    CompNewFn(c, "PhysMul");
    CompNewFn(c, "PhysDiv");
    CompNewFn(c, "PhysAdd");
    CompNewFn(c, "PhysSub");
    CompNewFn(c, "PhysVal");
    CompNewFn(c, "EinsteinSum");
    CompNewFn(c, "EinsumC");

    /* High performance compute operations */
    CompNewFn(c, "FastDotProduct");
    CompNewFn(c, "FastMatMul2D");
    CompNewFn(c, "FastArraySort");
    CompNewFn(c, "FastParallelReduce");
    CompNewFn(c, "FastCalculatePi");
    CompNewFn(c, "FastComputePi");
    CompNewFn(c, "FastPi");
    CompNewFn(c, "FastSpectralNorm");
    CompNewFn(c, "FastNBody");
    CompNewFn(c, "FastMandelbrot");
    CompNewFn(c, "FastFFT");
    CompNewFn(c, "FastBinaryTrees");

    /* Freestanding bare metal and memory mapped io operations */
    CompNewFn(c, "MmioRead8");
    CompNewFn(c, "MmioWrite8");
    CompNewFn(c, "MmioRead16");
    CompNewFn(c, "MmioWrite16");
    CompNewFn(c, "MmioRead32");
    CompNewFn(c, "MmioWrite32");
    CompNewFn(c, "MmioRead64");
    CompNewFn(c, "MmioWrite64");
    CompNewFn(c, "VolatileRead");
    CompNewFn(c, "VolatileWrite");
    CompNewFn(c, "FreestandingMemSet");
    CompNewFn(c, "FreestandingMemCopy");
    CompNewFn(c, "FreestandingAlloc");
    CompNewFn(c, "FreestandingFree");
    CompNewFn(c, "CpuNop");
    CompNewFn(c, "CpuPause");
    CompNewFn(c, "CpuHalt");
    CompNewFn(c, "InPort8");
    CompNewFn(c, "InPortByte");
    CompNewFn(c, "InPort16");
    CompNewFn(c, "InPort32");
    CompNewFn(c, "OutPort8");
    CompNewFn(c, "OutPortByte");
    CompNewFn(c, "OutPort16");
    CompNewFn(c, "OutPort32");
    CompNewFn(c, "CpuCli");
    CompNewFn(c, "CpuSti");
    CompNewFn(c, "CpuLidt");
    CompNewFn(c, "CpuLgdt");
    CompNewFn(c, "CpuReadCr3");
    CompNewFn(c, "CpuWriteCr3");
    CompNewFn(c, "VgaPrintChar");
    CompNewFn(c, "SerialWrite");
    CompNewFn(c, "CImportParseHeaderC");

    /* Type reflection, non-blocking channels, bitcasting, and byte swapping */
    CompNewFn(c, "TypeInfo");
    CompNewFn(c, "ChannelTryReceive");
    CompNewFn(c, "ChannelTrySend");
    CompNewFn(c, "FloatToBits");
    CompNewFn(c, "FloatFromBits");
    CompNewFn(c, "ByteSwap16");
    CompNewFn(c, "ByteSwap32");
    CompNewFn(c, "ByteSwap64");

    /* Memory block operations and Gaussian random distribution */
    CompNewFn(c, "MemCompare");
    CompNewFn(c, "MemCopy");
    CompNewFn(c, "MemSet");
    CompNewFn(c, "RandomGaussian");
    CompNewFn(c, "sqrt");
    CompNewFn(c, "Sqrt");

    /* Comptime dynamic type synthesis and struct reflection */
    CompNewFn(c, "SynthesizeStruct");
    CompNewFn(c, "StructGetField");
    CompNewFn(c, "StructSetField");

    return c;
}

void CompFree(Compiler *c) {
    for(int i=0;i<c->fncount;i++){
        free(c->fns[i]->chunk.code);
        free(c->fns[i]->chunk.lines);
        if (c->fns[i]->chunk.globalcache) free(c->fns[i]->chunk.globalcache);
        if (c->fns[i]->chunk.fieldcache) free(c->fns[i]->chunk.fieldcache);
        if (c->fns[i]->chunk.loopcounters) free(c->fns[i]->chunk.loopcounters);
        if (c->fns[i]->chunk.executed) free(c->fns[i]->chunk.executed);
        if (c->fns[i]->regcode) {
            RegInst *rinsts = (RegInst*)c->fns[i]->regcode;
            for (int r = 0; r < c->fns[i]->regcount; r++) {
                ValFree(&rinsts[r].constval);
                if (rinsts[r].fieldname) free(rinsts[r].fieldname);
                if (rinsts[r].cachedtypename) free(rinsts[r].cachedtypename);
            }
            free(c->fns[i]->regcode);
        }
        if (c->fns[i]->offsettomap) free(c->fns[i]->offsettomap);
        free(c->fns[i]);
    }
    for(int i=0;i<c->strcount;i++) free(c->strpool[i]);
    free(c->strpool);
    for (int i = 0; i < STRPOOL_BUCKETS; i++) {
        StrPoolEntry *e = c->str_hash[i];
        while (e) {
            StrPoolEntry *next = e->next;
            free(e);
            e = next;
        }
        c->str_hash[i] = NULL;
    }
    
    // free macros
    for (int i = 0; i < c->macrocount; i++) {
        NodeFree(c->macros[i].body);
        for (int p = 0; p < c->macros[i].pc; p++) {
            free(c->macros[i].pnames[p]);
        }
        free(c->macros[i].pnames);
    }
    // free templates
    for (int i = 0; i < c->templatecount; i++) {
        NodeFree(c->templates[i].ast);
        if (c->templates[i].constraintcount > 0) {
            for (int j = 0; j < c->templates[i].constraintcount; j++) {
                if (c->templates[i].constraintparams && c->templates[i].constraintparams[j]) free(c->templates[i].constraintparams[j]);
                if (c->templates[i].constrainttypes && c->templates[i].constrainttypes[j]) free(c->templates[i].constrainttypes[j]);
            }
            if (c->templates[i].constraintparams) free(c->templates[i].constraintparams);
            if (c->templates[i].constrainttypes) free(c->templates[i].constrainttypes);
        }
    }
    
    // free structs
    for (int i = 0; i < c->structcount; i++) {
        for (int j = 0; j < c->structs[i].fc; j++) {
            free(c->structs[i].fnames[j]);
            free(c->structs[i].ftypes[j]);
        }
        free(c->structs[i].fnames);
        free(c->structs[i].ftypes);
        for (int j = 0; j < c->structs[i].ic; j++) {
            free(c->structs[i].interfaces[j]);
        }
        if (c->structs[i].ic > 0 && c->structs[i].interfaces) free(c->structs[i].interfaces);
    }
    
    // free interfaces
    for (int i = 0; i < c->interfacecount; i++) {
        for (int j = 0; j < c->interfaces[i].count; j++) {
            free(c->interfaces[i].fnames[j]);
            free(c->interfaces[i].rettypes[j]);
            for (int k = 0; k < c->interfaces[i].paramcounts[j]; k++) {
                free(c->interfaces[i].paramtypes[j][k]);
                free(c->interfaces[i].paramnames[j][k]);
            }
            if (c->interfaces[i].paramcounts[j] > 0) {
                free(c->interfaces[i].paramtypes[j]);
                free(c->interfaces[i].paramnames[j]);
            }
        }
        free(c->interfaces[i].fnames);
        free(c->interfaces[i].rettypes);
        free(c->interfaces[i].paramtypes);
        free(c->interfaces[i].paramnames);
        free(c->interfaces[i].paramcounts);
    }
    
    // free enums
    for (int i = 0; i < c->enumcount; i++) {
        for (int j = 0; j < c->enums[i].count; j++) {
            free(c->enums[i].members[j]);
        }
        free(c->enums[i].members);
        free(c->enums[i].values);
    }
    
    // free aliases
    for (int i = 0; i < c->aliascount; i++) {
        if (c->aliases[i].tpc > 0 && c->aliases[i].tparams) {
            for (int j = 0; j < c->aliases[i].tpc; j++) {
                free(c->aliases[i].tparams[j]);
            }
            free(c->aliases[i].tparams);
        }
    }
    
    // IMPORTANT: modules[i].ast pointers are child nodes of the AST trees
    // in imported_asts[]. They will be freed recursively when we free the
    // parent imported AST tree below. Null them out first to prevent
    // double-free (which was causing the exit-139 crash in ModuleHelper tests).
    for (int i = 0; i < c->module_count; i++) {
        c->modules[i].ast = NULL;
    }
    // Similarly, lazy_mods that have their AST registered in imported_asts[]
    // will have it freed below. Null them out to prevent double-free.
    for (int i = 0; i < c->lazy_mod_count; i++) {
        if (c->lazy_mods[i].ast) {
            // Check if this AST was also stored in imported_asts (it would be
            // if the lazy mod fell back to eager at the limit). If not found
            // in imported_asts, free it here (it's standalone).
            int found_in_imported = 0;
            for (int j = 0; j < c->imported_ast_count; j++) {
                if (c->imported_asts[j] == c->lazy_mods[i].ast) {
                    found_in_imported = 1;
                    break;
                }
            }
            if (!found_in_imported) {
                NodeFree(c->lazy_mods[i].ast);
            }
            c->lazy_mods[i].ast = NULL;
        }
    }
    // free imported ASTs (this recursively frees all child nodes including
    // the module body nodes that modules[].ast was pointing to)
    for (int i = 0; i < c->imported_ast_count; i++) {
        if (c->imported_asts[i]) {
            NodeFree(c->imported_asts[i]);
        }
    }

    StypeFreeAll(c);
    if (c->modules) free(c->modules);
    free(c);
}

void CompPreregisterFns(Compiler *c, Node *n) {
    if (!n) return;
    if (n->type == NPROGRAM || n->type == NBLOCK) {
        for (int i = 0; i < n->block.count; i++) {
            CompPreregisterFns(c, n->block.stmts[i]);
        }
    } else if (n->type == NMODULE) {
        CompilerAddModule(c, n->single.var, c->currentfilepath, n->single.expr);
        char saved_ns[512];
        CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
        CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
        if (n->single.expr) CompPreregisterFns(c, n->single.expr);
        CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
    } else if (n->type == NFNDECL) {
        int found = -1;
        char *mangled = CompMangleName(c, n->fn.name);
        const char *fn_reg_name = mangled ? mangled : n->fn.name;
        for (int i = 0; i < c->fncount; i++) {
            if (strcmp(c->fns[i]->name, fn_reg_name) == 0) {
                found = i;
                break;
            }
        }
        FnProto *fn = NULL;
        if (found < 0) {
            fn = CompNewFn(c, fn_reg_name);
        } else {
            fn = c->fns[found];
        }
        if (mangled) free(mangled);
        if (fn) {
            fn->ast = n;
            fn->paramcount = n->fn.pc;
            fn->isasync = n->fn.isasync;
            fn->is_simd = n->fn.is_simd;
            fn->is_adaptive = n->fn.is_adaptive;
            fn->sec_flags = n->fn.sec_flags;
            if (n->fn.ret) strncpy(fn->rettype, n->fn.ret, 63);
            else strcpy(fn->rettype, "any");
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.ptypes[i]) strncpy(fn->paramtypes[i], n->fn.ptypes[i], 63);
                else strcpy(fn->paramtypes[i], "any");
            }
            char *dot = strchr(n->fn.name, '.');
            if (dot) {
                int structnamelen = (int)(dot - n->fn.name);
                char structname[128];
                if (structnamelen < 127) {
                    strncpy(structname, n->fn.name, structnamelen);
                    structname[structnamelen] = '\0';
                    int structidx = -1;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, structname) == 0) {
                            structidx = i;
                            break;
                        }
                    }
                    if (structidx >= 0) {
                        CompilerStruct *s = &c->structs[structidx];
                        char *methodname = dot + 1;
                        int exists = 0;
                        for (int j = 0; j < s->fc; j++) {
                            if (strcmp(s->fnames[j], methodname) == 0) {
                                exists = 1;
                                break;
                            }
                        }
                        if (!exists) {
                            s->fnames = realloc(s->fnames, (s->fc + 1) * sizeof(char*));
                            s->ftypes = realloc(s->ftypes, (s->fc + 1) * sizeof(char*));
                            s->fnames[s->fc] = strdup(methodname);
                            char sig[512] = "fn(";
                            for (int p = 0; p < n->fn.pc; p++) {
                                if (n->fn.ptypes && n->fn.ptypes[p]) {
                                    strcat(sig, n->fn.ptypes[p]);
                                } else {
                                    strcat(sig, "any");
                                }
                                if (p + 1 < n->fn.pc) strcat(sig, ",");
                            }
                            strcat(sig, ")->");
                            if (n->fn.ret) {
                                strcat(sig, n->fn.ret);
                            } else {
                                strcat(sig, "any");
                            }
                            s->ftypes[s->fc] = strdup(sig);
                            s->fc++;
                        }
                    }
                }
            }
        }
    } else if (n->type == NIMPORT) {
        int islazy = n->decl.isconstflag;  /* set by 'lazy import' parser */
        char finalpath_buf[512];
        char *src = CompResolveImportSource(c, n, finalpath_buf, sizeof(finalpath_buf));
        const char *finalpath = finalpath_buf;
        if (src) {
            int parseerr = 0;
            Node *importedast = Parse(src, &parseerr);
            free(src);
            if (!parseerr && importedast) {
                char savedpath[512];
                CompSafeCopy(savedpath, sizeof(savedpath), c->currentfilepath);
                CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), finalpath);
                CompPreregisterFns(c, importedast);
                CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), savedpath);
                if (islazy) {
                    /* Lazy: store AST for on-demand compilation later */
                    if (c->lazy_mod_count < 64) {
                        int li = c->lazy_mod_count++;
                        CompSafeCopy(c->lazy_mods[li].path, sizeof(c->lazy_mods[li].path), finalpath);
                        CompSafeCopy(c->lazy_mods[li].savedpath, sizeof(c->lazy_mods[li].savedpath), savedpath);
                        c->lazy_mods[li].ast = importedast;
                        c->lazy_mods[li].loaded = 0;
                        /* Mark all stubs from this file as lazy */
                        for (int fi = 0; fi < c->fncount; fi++) {
                            if (strcmp(c->fns[fi]->file_name, finalpath) == 0) {
                                c->fns[fi]->is_lazy_stub = 1;
                            }
                        }
                    } else {
                        /* Too many lazy mods: fall back to eager */
                        if (c->imported_ast_count < 1024)
                            c->imported_asts[c->imported_ast_count++] = importedast;
                        else NodeFree(importedast);
                    }
                } else {
                    /* Eager: keep AST alive */
                    if (c->imported_ast_count < 1024) {
                        c->imported_asts[c->imported_ast_count++] = importedast;
                    } else {
                        NodeFree(importedast);
                    }
                }
            }
        }
    }
}

void CompPreregisterTypes(Compiler *c, Node *n) {
    if (!n) return;
    switch (n->type) {
        case NPROGRAM:
        case NBLOCK: {
            for (int i = 0; i < n->block.count; i++) {
                CompPreregisterTypes(c, n->block.stmts[i]);
            }
            break;
        }
        case NTYPEALIAS: {
            char *mangled = CompMangleName(c, n->typealias.name);
            const char *alias_reg_name = mangled ? mangled : n->typealias.name;
            int found = 0;
            for (int i = 0; i < c->aliascount; i++) {
                if (strcmp(c->aliases[i].name, alias_reg_name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found && c->aliascount < 512) {
                COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                strncpy(a->name, alias_reg_name, 127);
                strncpy(a->target, n->typealias.target, 255);
                a->isopaque = n->typealias.isopaque;
                a->tpc = n->typealias.tpc;
                if (n->typealias.tpc > 0) {
                    a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                    for (int i = 0; i < n->typealias.tpc; i++) {
                        a->tparams[i] = strdup(n->typealias.tparams[i]);
                    }
                } else {
                    a->tparams = NULL;
                }
            }
            if (mangled) {
                int unfound = 0;
                for (int i = 0; i < c->aliascount; i++) {
                    if (strcmp(c->aliases[i].name, n->typealias.name) == 0) {
                        unfound = 1;
                        break;
                    }
                }
                if (!unfound && c->aliascount < 512) {
                    COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                    strncpy(a->name, n->typealias.name, 127);
                    strncpy(a->target, n->typealias.target, 255);
                    a->isopaque = n->typealias.isopaque;
                    a->tpc = n->typealias.tpc;
                    if (n->typealias.tpc > 0) {
                        a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                        for (int i = 0; i < n->typealias.tpc; i++) {
                            a->tparams[i] = strdup(n->typealias.tparams[i]);
                        }
                    } else {
                        a->tparams = NULL;
                    }
                }
                free(mangled);
            }
            break;
        }
        case NSTRUCTDECL: {
            char *mangled = CompMangleName(c, n->strct.name);
            const char *struct_reg_name = mangled ? mangled : n->strct.name;
            if (n->strct.tpc > 0) {
                int found = 0;
                for (int i = 0; i < c->templatecount; i++) {
                    if (strcmp(c->templates[i].name, struct_reg_name) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!found && c->templatecount < 512) {
                    COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                    strncpy(t->name, struct_reg_name, 127);
                    t->ast = NodeCopy(n);
                    t->constraintcount = n->strct.constraintcount;
                    if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                        t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                        t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                        for (int j = 0; j < t->constraintcount; j++) {
                            t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                            t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                        }
                    } else {
                        t->constraintparams = NULL;
                        t->constrainttypes = NULL;
                    }
                }
                if (mangled) {
                    int unfound = 0;
                    for (int i = 0; i < c->templatecount; i++) {
                        if (strcmp(c->templates[i].name, n->strct.name) == 0) {
                            unfound = 1;
                            break;
                        }
                    }
                    if (!unfound && c->templatecount < 512) {
                        COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                        strncpy(t->name, n->strct.name, 127);
                        t->ast = NodeCopy(n);
                        t->constraintcount = n->strct.constraintcount;
                        if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                            t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                            t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                            for (int j = 0; j < t->constraintcount; j++) {
                                t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                                t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                            }
                        } else {
                            t->constraintparams = NULL;
                            t->constrainttypes = NULL;
                        }
                    }
                }
            } else {
                int found = 0;
                for (int i = 0; i < c->structcount; i++) {
                    if (strcmp(c->structs[i].name, struct_reg_name) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    if (c->structcount >= 512) {
                        CompError(c, n->line, "Too many structs registered (limit 512)");
                        if (mangled) free(mangled);
                        break;
                    }
                    COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); CompilerStruct *s = &c->structs[c->structcount++];
                    strncpy(s->name, struct_reg_name, 127);
                    s->fc = n->strct.fc;
                    s->is_reflect = n->strct.is_reflect;
                    s->fnames = malloc(s->fc * sizeof(char*));
                    s->ftypes = malloc(s->fc * sizeof(char*));
                    for (int i = 0; i < s->fc; i++) {
                        s->fnames[i] = strdup(n->strct.fnames[i]);
                        s->ftypes[i] = strdup(n->strct.ftypes[i]);
                    }
                    s->ic = n->strct.ic;
                    if (s->ic > 0) {
                        s->interfaces = malloc(s->ic * sizeof(char*));
                        for (int i = 0; i < s->ic; i++) {
                            s->interfaces[i] = strdup(n->strct.interfaces[i]);
                        }
                    } else {
                        s->interfaces = NULL;
                    }
                }
                if (mangled) {
                    int unfound = 0;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, n->strct.name) == 0) {
                            unfound = 1;
                            break;
                        }
                    }
                    if (!unfound && c->structcount < 512) {
                        COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); CompilerStruct *s = &c->structs[c->structcount++];
                        strncpy(s->name, n->strct.name, 127);
                        s->fc = n->strct.fc;
                    s->is_reflect = n->strct.is_reflect;
                        s->fnames = malloc(s->fc * sizeof(char*));
                        s->ftypes = malloc(s->fc * sizeof(char*));
                        for (int i = 0; i < s->fc; i++) {
                            s->fnames[i] = strdup(n->strct.fnames[i]);
                            s->ftypes[i] = strdup(n->strct.ftypes[i]);
                        }
                        s->ic = n->strct.ic;
                        if (s->ic > 0) {
                            s->interfaces = malloc(s->ic * sizeof(char*));
                            for (int i = 0; i < s->ic; i++) {
                                s->interfaces[i] = strdup(n->strct.interfaces[i]);
                            }
                        } else {
                            s->interfaces = NULL;
                        }
                    }
                }
            }
            if (mangled) free(mangled);
            break;
        }
        case NENUMDECL: {
            int found = 0;
            for (int i = 0; i < c->enumcount; i++) {
                if (strcmp(c->enums[i].name, n->enumdecl.name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->enumcount >= 512) {
                    CompError(c, n->line, "Too many enums registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->enums, c->enumcount, c->enumcap, CompilerEnum); CompilerEnum *en = &c->enums[c->enumcount++];
                strncpy(en->name, n->enumdecl.name, 127);
                en->count = n->enumdecl.count;
                en->isadt = n->enumdecl.isadt;
                en->members = malloc(en->count * sizeof(char*));
                en->values = malloc(en->count * sizeof(int64_t));
                for (int i = 0; i < en->count; i++) {
                    en->members[i] = strdup(n->enumdecl.members[i]);
                    en->values[i] = n->enumdecl.values[i];
                }
            }
            break;
        }
        case NINTERFACEDECL: {
            int found = 0;
            for (int i = 0; i < c->interfacecount; i++) {
                if (strcmp(c->interfaces[i].name, n->interfacedecl.name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->interfacecount >= 512) {
                    CompError(c, n->line, "Too many interfaces registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->interfaces, c->interfacecount, c->interfacecap, CompilerInterface); CompilerInterface *inf = &c->interfaces[c->interfacecount++];
                strncpy(inf->name, n->interfacedecl.name, 127);
                inf->count = n->interfacedecl.count;
                inf->fnames = malloc(inf->count * sizeof(char*));
                inf->rettypes = malloc(inf->count * sizeof(char*));
                inf->paramtypes = malloc(inf->count * sizeof(char**));
                inf->paramnames = malloc(inf->count * sizeof(char**));
                inf->paramcounts = malloc(inf->count * sizeof(int));
                inf->hasdefault = malloc(inf->count * sizeof(int));
                inf->defaultbodies = malloc(inf->count * sizeof(Node*));
                for (int i = 0; i < inf->count; i++) {
                    inf->fnames[i] = strdup(n->interfacedecl.fnames[i]);
                    inf->rettypes[i] = strdup(n->interfacedecl.rettypes[i]);
                    inf->paramcounts[i] = n->interfacedecl.paramcounts[i];
                    inf->hasdefault[i] = n->interfacedecl.hasdefault ? n->interfacedecl.hasdefault[i] : 0;
                    inf->defaultbodies[i] = (n->interfacedecl.hasdefault && n->interfacedecl.hasdefault[i]) ? NodeCopy(n->interfacedecl.defaultbodies[i]) : NULL;
                    int pc = inf->paramcounts[i];
                    if (pc > 0) {
                        inf->paramtypes[i] = malloc(pc * sizeof(char*));
                        inf->paramnames[i] = malloc(pc * sizeof(char*));
                        for (int j = 0; j < pc; j++) {
                            inf->paramtypes[i][j] = strdup(n->interfacedecl.paramtypes[i][j]);
                            inf->paramnames[i][j] = strdup(n->interfacedecl.paramnames[i][j]);
                        }
                    } else {
                        inf->paramtypes[i] = NULL;
                        inf->paramnames[i] = NULL;
                    }
                }
                inf->assoccount = n->interfacedecl.assoccount;
                if (inf->assoccount > 0) {
                    inf->assoctypes = malloc(inf->assoccount * sizeof(char*));
                    for (int i = 0; i < inf->assoccount; i++) {
                        inf->assoctypes[i] = strdup(n->interfacedecl.assoctypes[i]);
                    }
                } else {
                    inf->assoctypes = NULL;
                }
            }
            break;
        }
        case NIMPORT: {
            if (n->decl.isconstflag) break;  /* Skip lazy imports  -  pre-registered when loaded */
            char finalpath_buf[512];
            char *src = CompResolveImportSource(c, n, finalpath_buf, sizeof(finalpath_buf));
            const char *finalpath = finalpath_buf;
            if (src) {
                int parseerr = 0;
                Node *importedast = Parse(src, &parseerr);
                free(src);
                if (!parseerr && importedast) {
                    char savedpath[512];
                    CompSafeCopy(savedpath, sizeof(savedpath), c->currentfilepath);
                    CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), finalpath);
                    CompPreregisterTypes(c, importedast);
                    CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), savedpath);
                    if (c->imported_ast_count < 1024) {
                        c->imported_asts[c->imported_ast_count++] = importedast;
                    } else {
                        NodeFree(importedast);
                    }
                }
            }
            break;
        }
        case NMODULE: {
            char saved_ns[512];
            CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
            CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
            if (n->single.expr) CompPreregisterTypes(c, n->single.expr);
            CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
            break;
        }
        case NUSE:
            /* Pre-pass: use aliases don't need special pre-registration */
            break;
        default: break;
    }
}
static void RunStaticChecksHelper(Compiler *c, Node *n) {
    if (!n) return;
    if (n->type == NPROGRAM || n->type == NBLOCK) {
        for (int i = 0; i < n->block.count; i++) {
            RunStaticChecksHelper(c, n->block.stmts[i]);
        }
    } else if (n->type == NFNDECL) {
        ChkStaticRecUrsion(c, n->fn.body, n->fn.name, 0);
        ChkEffects(c, n->fn.body, n->fn.effect);
        RunStaticChecksHelper(c, n->fn.body);
    } else if (n->type == NIF) {
        RunStaticChecksHelper(c, n->ifn.then);
        if (n->ifn.els) RunStaticChecksHelper(c, n->ifn.els);
    } else if (n->type == NWHILE) {
        RunStaticChecksHelper(c, n->whilen.body);
    } else if (n->type == NFOR) {
        if (n->forn.init) RunStaticChecksHelper(c, n->forn.init);
        if (n->forn.body) RunStaticChecksHelper(c, n->forn.body);
    } else if (n->type == NTRYCATCH) {
        RunStaticChecksHelper(c, n->trycatch.tryblock);
        RunStaticChecksHelper(c, n->trycatch.catchblock);
        if (n->trycatch.finallyblock) RunStaticChecksHelper(c, n->trycatch.finallyblock);
    }
}

static void RunStaticChecks(Compiler *c, Node *program) {
    RunStaticChecksHelper(c, program);
}

static void MarkStaticSafeNodes(Node *n) {
    if (!n) return;
    n->is_static_safe = 1;
    switch (n->type) {
        case NBINOP:
            MarkStaticSafeNodes(n->unop.operand);
            MarkStaticSafeNodes(n->binop.right);
            break;
        case NUNOP:
            MarkStaticSafeNodes(n->unop.operand);
            break;
        case NVARDECL:
        case NCONSTDECL:
            if (n->decl.init) MarkStaticSafeNodes(n->decl.init);
            break;
        case NFNDECL:
            MarkStaticSafeNodes(n->fn.body);
            break;
        case NBLOCK:
        case NPROGRAM:
            for (int i = 0; i < n->block.count; i++) {
                MarkStaticSafeNodes(n->block.stmts[i]);
            }
            break;
        case NIF:
            MarkStaticSafeNodes(n->ifn.cond);
            MarkStaticSafeNodes(n->ifn.then);
            if (n->ifn.els) MarkStaticSafeNodes(n->ifn.els);
            break;
        case NWHILE:
            MarkStaticSafeNodes(n->whilen.cond);
            MarkStaticSafeNodes(n->whilen.body);
            break;
        case NFOR:
            if (n->forn.init) MarkStaticSafeNodes(n->forn.init);
            if (n->forn.cond) MarkStaticSafeNodes(n->forn.cond);
            if (n->forn.post) MarkStaticSafeNodes(n->forn.post);
            MarkStaticSafeNodes(n->forn.body);
            break;
        case NEXPRSTMT:
        case NRETURN:
        case NPRINT:
            if (n->single.expr) MarkStaticSafeNodes(n->single.expr);
            break;
        case NASSIGN:
            MarkStaticSafeNodes(n->assign.target);
            MarkStaticSafeNodes(n->assign.value);
            break;
        case NCALL:
            MarkStaticSafeNodes(n->call.callee);
            for (int i = 0; i < n->call.argc; i++) MarkStaticSafeNodes(n->call.args[i]);
            break;
        default:
            break;
    }
}

int CompCompile(Compiler *c, Node *program) {
    c->type_checking_enabled = gTypeCheckingEnabled;
    c->borrow_checker_enabled = gBorrowCheckerEnabled;
    c->immutable_by_default = gImmutableByDefault;
    c->strict_types = gStrictTypes;
    c->incremental_typing = gIncrementalTyping;
    c->contract_check = gContractCheck;
    c->is_static_mode = gStaticMode;
    c->debug_build = gDebugBuild;
    if (gParallelCompilation <= 0) {
        const char *env_par = getenv("AKSPARALLEL");
        if (!env_par) env_par = getenv("AKS_JOBS");
        if (env_par) {
            gParallelCompilation = atoi(env_par);
            if (gParallelCompilation <= 0) gParallelCompilation = 1;
        }
    }
    if (program && program->type == NPROGRAM) {
        char mod_paths_buf[64][512];
        const char *mod_paths[64];
        int mod_count = 0;
        for (int i = 0; i < program->block.count; i++) {
            Node *stmt = program->block.stmts[i];
            if (stmt && stmt->type == NIMPORT && stmt->single.var && !stmt->decl.isconstflag) {
                const char *path = stmt->single.var;
                char *resolved = PkgResolveImport(path, c->currentfilepath);
                const char *use_path = resolved ? resolved : path;
                int already = 0;
                for (int m = 0; m < c->module_count; m++) {
                    if (strcmp(c->modules[m].name, path) == 0 ||
                        strcmp(c->modules[m].path, use_path) == 0) {
                        already = 1; break;
                    }
                }
                for (int m = 0; m < c->compiled_file_count; m++) {
                    if (strcmp(c->compiled_files[m], use_path) == 0) {
                        already = 1; break;
                    }
                }
                if (!already && mod_count < 64) {
                    strncpy(mod_paths_buf[mod_count], use_path, 511);
                    mod_paths_buf[mod_count][511] = '\0';
                    mod_paths[mod_count] = mod_paths_buf[mod_count];
                    mod_count++;
                }
                if (resolved) free(resolved);
            }
        }
        if (mod_count > 1 || (gParallelCompilation && mod_count > 0)) {
            CompilerParallelCompileModules(c, mod_paths, mod_count);
            int topo_order[256];
            int topo_count = 0;
            if (!CompilerSortModulesTopological(c, topo_order, &topo_count)) {
                CompError(c, 1, "CircularImportError: circular dependency detected among imported modules");
            }
        }
    }
    CompASTSpecialize(c, program, program);
    CompPreregisterTypes(c, program);
    CompPreregisterFns(c, program);
    if (c->type_checking_enabled) {
        NodeFlowTypeCheck(c, program);
        RunStaticChecks(c, program);
        ShapesCheckProgram(c, program);
        EffectsCheckProgram(c, program);
        VerifierCheckProgram(c, program);
        if (gIncrementalTyping || gStrictTypes || c->is_static_mode) {
            if (!TyperRun(c, program)) {
                c->haderror = 1;
            }
        }
    }
    if (gBorrowCheckerEnabled || c->is_static_mode) {
        CompResetBorrowState();
        if (gBorrowCheckerEnabled) CompCheckBorrows(c, program, program);
        if (!c->haderror) {
            MarkStaticSafeNodes(program);
        }
    }
    program = NodeCseOpt(program);
    program = NodeOpt(program);
    program = NodeInlineOpt(program);
    program = NodeCseOpt(program);
    program = NodeOpt(program);
    program = NodeDceOpt(program);
    NodeEscapeAnalysis(program);
    CompEmitNode(c,program);
    while (c->fns[0]->defer_count > 0) {
        c->fns[0]->defer_count--;
        CompEmitNode(c, c->fns[0]->defers[c->fns[0]->defer_count]);
    }
    CompilerParallelOptimizeBytecode(c);
    ChunkWrite(&c->fns[0]->chunk, OPHALT, 0);
    return !c->haderror;
}

int CompWrt(Compiler *c, const char *path) {
    FILE *f=fopen(path,"wb");
    if(!f){ perror(path); return 0; }

    // header
    uint32_t magic=AKSMAGIC;
    uint16_t version=AKSVERSION;
    uint16_t flags=0;
    uint32_t fncount=(uint32_t)c->fncount;
    uint32_t strcount=(uint32_t)c->strcount;

    fwrite(&magic,4,1,f);
    fwrite(&version,2,1,f);
    fwrite(&flags,2,1,f);
    fwrite(&fncount,4,1,f);
    fwrite(&strcount,4,1,f);

    // string pool
    for(int i=0;i<c->strcount;i++){
        uint32_t len=(uint32_t)strlen(c->strpool[i]);
        fwrite(&len,4,1,f);
        fwrite(c->strpool[i],1,len,f);
    }

    // functions
    for(int i=0;i<c->fncount;i++){
        FnProto *fn=c->fns[i];
        uint32_t nlen=(uint32_t)strlen(fn->name);
        fwrite(&nlen,4,1,f);
        fwrite(fn->name,1,nlen,f);
        uint32_t pc=(uint32_t)fn->paramcount;
        fwrite(&pc,4,1,f);
        uint32_t Lc=(uint32_t)fn->localcount;
        fwrite(&Lc,4,1,f);
        uint32_t codesize=(uint32_t)fn->chunk.count;
        fwrite(&codesize,4,1,f);
        fwrite(fn->chunk.code,1,fn->chunk.count,f);

        uint8_t isasync = (uint8_t)fn->isasync;
        fwrite(&isasync, 1, 1, f);

        for (int p = 0; p < fn->paramcount; p++) {
            const char *locname = (p < fn->localcount && fn->locals[p].name[0]) ? fn->locals[p].name : "";
            uint32_t plen = (uint32_t)strlen(locname);
            fwrite(&plen, 4, 1, f);
            if (plen > 0) fwrite(locname, 1, plen, f);
        }

        // Write file_name
        const char *fname = fn->file_name[0] ? fn->file_name : "";
        uint32_t flen = (uint32_t)strlen(fname);
        fwrite(&flen, 4, 1, f);
        if (flen > 0) {
            fwrite(fname, 1, flen, f);
        }

        // Write lines array
        if (fn->chunk.lines && codesize > 0) {
            fwrite(fn->chunk.lines, sizeof(int), codesize, f);
        } else {
            int *zeros = calloc(codesize > 0 ? codesize : 1, sizeof(int));
            fwrite(zeros, sizeof(int), codesize, f);
            free(zeros);
        }
    }

    // Write struct count
    uint32_t structcount = (uint32_t)c->structcount;
    fwrite(&structcount, 4, 1, f);
    
    // Write structs
    for (int i = 0; i < c->structcount; i++) {
        CompilerStruct *s = &c->structs[i];
        
        // Write struct name
        const char *sname = s->name[0] ? s->name : "";
        uint32_t nlen = (uint32_t)strlen(sname);
        fwrite(&nlen, 4, 1, f);
        if (nlen > 0) fwrite(sname, 1, nlen, f);
        
        // Write field count
        uint32_t fc = (uint32_t)s->fc;
        fwrite(&fc, 4, 1, f);
        
        // Write fields
        for (int j = 0; j < s->fc; j++) {
            // Field name
            const char *fldname = (s->fnames && s->fnames[j]) ? s->fnames[j] : "";
            uint32_t fnlen = (uint32_t)strlen(fldname);
            fwrite(&fnlen, 4, 1, f);
            if (fnlen > 0) fwrite(fldname, 1, fnlen, f);
            
            // Field type
            const char *fldtype = (s->ftypes && s->ftypes[j]) ? s->ftypes[j] : "any";
            uint32_t ftlen = (uint32_t)strlen(fldtype);
            fwrite(&ftlen, 4, 1, f);
            if (ftlen > 0) fwrite(fldtype, 1, ftlen, f);
        }
        
        // Write interface count
        uint32_t ic = (uint32_t)s->ic;
        fwrite(&ic, 4, 1, f);
        
        // Write interfaces
        for (int j = 0; j < s->ic; j++) {
            const char *intfname = (s->interfaces && s->interfaces[j]) ? s->interfaces[j] : "";
            uint32_t inlen = (uint32_t)strlen(intfname);
            fwrite(&inlen, 4, 1, f);
            if (inlen > 0) fwrite(intfname, 1, inlen, f);
        }
    }

    fclose(f);
    return 1;
}

