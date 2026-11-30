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
#include "aksmir.h"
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




void SubstituteTypes(char **typeptr, char **tparams, int tpc, char **targs, int tc);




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

void CompSetFnAst(FnProto *fn, Node *n) {
    if (!fn) return;
    if (fn->owns_ast && fn->ast) {
        NodeFree(fn->ast);
    }
    fn->ast = NULL;
    fn->owns_ast = 0;
    if (!n) return;
    if (n->type == NFNDECL) {
        Node *saved_body = n->fn.body;
        n->fn.body = NULL;
        Node *sig = NodeCopy(n);
        n->fn.body = saved_body;
        if (sig) {
            sig->fn.visibility = n->fn.visibility;
            sig->fn.has_effects_spec = n->fn.has_effects_spec;
            sig->fn.is_simd = n->fn.is_simd;
            sig->fn.is_adaptive = n->fn.is_adaptive;
            sig->fn.is_verified = n->fn.is_verified;
            sig->fn.sec_flags = n->fn.sec_flags;
            fn->ast = sig;
            fn->owns_ast = 1;
            return;
        }
    }
    fn->ast = n;
}

void CompCopyProtoMeta(FnProto *dst, const FnProto *src) {
    CompSafeCopy(dst->name, sizeof(dst->name), src->name);
    CompSafeCopy(dst->file_name, sizeof(dst->file_name), src->file_name);
    dst->id = src->id;
    dst->paramcount = src->paramcount;
    dst->localcount = src->localcount;
    if (src->localcount > 0 && src->locals && FnEnsureLocals(dst, src->localcount)) {
        memcpy(dst->locals, src->locals, (size_t)src->localcount * sizeof(Local));
    }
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

void CompileContractCheck(Compiler *c, Node *cond, const char *err_msg, int line) {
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

void VerifyFnContracts(Compiler *c, Node *n) {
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

void ChkEffects(Compiler *c, Node *n, const char *eff) {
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

void DesugArgEn(Compiler *c, Node *n) {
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
        CompSetFnAst(c->fns[helper_fid], NULL);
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

void EmitDestructureStore(Compiler *c, Node *target, int line) {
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
    if(fn->localcount>=MAXLOCALS || !FnEnsureLocals(fn, fn->localcount + 1)){ CompError(c,0,"Too many locals"); return -1; }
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
    if (!fn || !fn->locals) return -1;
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

void SubstituteTypes(char **typeptr, char **tparams, int tpc, char **targs, int tc) {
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

int ResolveDropFn(Compiler *c, const char *typename) {
    if (!typename || !typename[0]) return -1;
    char dropname[256];
    snprintf(dropname, sizeof(dropname), "%s.drop", typename);
    int fnid = CompResolveGlobal(c, dropname, 0);
    if (fnid >= 0) return fnid;
    snprintf(dropname, sizeof(dropname), "%s.Drop", typename);
    return CompResolveGlobal(c, dropname, 0);
}

FnProto *CompNewFn(Compiler *c, const char *name) {
    COMP_ENSURE_CAP(c->fns, c->fncount, c->fncap, FnProto *);
    FnProto *fn=calloc(1,sizeof(FnProto));
    strncpy(fn->name,name,127);
    strncpy(fn->file_name, c->currentfilepath, sizeof(fn->file_name) - 1);
    fn->file_name[sizeof(fn->file_name) - 1] = '\0';
    fn->id=c->fncount;
    c->fns[c->fncount++]=fn;
    return fn;
}

int CompCloneFns(Compiler *dst, FnProto **src_fns, int src_fncount) {
    if (!dst || !src_fns || src_fncount <= 1) return 1;
    if (src_fncount > dst->fncap) {
        int newcap = dst->fncap > 0 ? dst->fncap : 64;
        while (newcap < src_fncount) newcap *= 2;
        FnProto **nfns = realloc(dst->fns, (size_t)newcap * sizeof(FnProto *));
        if (!nfns) return 0;
        for (int i = dst->fncap; i < newcap; i++) nfns[i] = NULL;
        dst->fns = nfns;
        dst->fncap = newcap;
    }
    for (int i = 1; i < src_fncount; i++) {
        FnProto *srcfn = src_fns[i];
        if (!srcfn) { dst->fns[i] = NULL; continue; }
        FnProto *newproto = calloc(1, sizeof(FnProto));
        if (!newproto) return 0;
        CompCopyProtoMeta(newproto, srcfn);
        newproto->chunk.count = srcfn->chunk.count;
        newproto->chunk.cap = srcfn->chunk.cap;
        if (srcfn->chunk.count > 0 && srcfn->chunk.code) {
            newproto->chunk.code = malloc((size_t)srcfn->chunk.count);
            memcpy(newproto->chunk.code, srcfn->chunk.code, (size_t)srcfn->chunk.count);
            if (srcfn->chunk.lines) {
                newproto->chunk.lines = malloc((size_t)srcfn->chunk.count * sizeof(int));
                memcpy(newproto->chunk.lines, srcfn->chunk.lines, (size_t)srcfn->chunk.count * sizeof(int));
            }
        }
        if (i < dst->fncount && dst->fns[i]) {
            free(dst->fns[i]->chunk.code);
            free(dst->fns[i]->chunk.lines);
            if (dst->fns[i]->chunk.globalcache) free(dst->fns[i]->chunk.globalcache);
            if (dst->fns[i]->chunk.fieldcache) free(dst->fns[i]->chunk.fieldcache);
            if (dst->fns[i]->chunk.loopcounters) free(dst->fns[i]->chunk.loopcounters);
            free(dst->fns[i]->locals);
            free(dst->fns[i]);
        }
        dst->fns[i] = newproto;
    }
    if (src_fncount > dst->fncount) dst->fncount = src_fncount;
    return 1;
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

void ChkStaticRecUrsion(Compiler *c, Node *node, const char *fnname, int incond) {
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

void TypeSubstitute(Node *n, char **tparams, char **targs, int tc) {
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
            COMP_ENSURE_CAP(c->loops, c->loopdepth, c->loopcap, CompLoopFrame);
            int l_idx = c->loopdepth++;
            c->loops[l_idx].start = ch->count;
            c->loops[l_idx].breakcount = 0;
            c->loops[l_idx].continuecount = 0;
            c->loops[l_idx].scope = c->current->scopedepth;
            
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
            
            for (int i = 0; i < c->loops[l_idx].continuecount; i++) {
                int offset = c->loops[l_idx].continues[i];
                int32_t diff = (int32_t)(loopstart - offset - 4);
                ch->code[offset  ] = (uint8_t)((diff >> 24) & 0xFF);
                ch->code[offset+1] = (uint8_t)((diff >> 16) & 0xFF);
                ch->code[offset+2] = (uint8_t)((diff >> 8) & 0xFF);
                ch->code[offset+3] = (uint8_t)(diff & 0xFF);
            }
            for (int i = 0; i < c->loops[l_idx].breakcount; i++) {
                ChunkPatchJump(ch, c->loops[l_idx].breaks[i]);
            }
            c->loopdepth--;
            break;
        }
        case NFOR: {
            c->current->scopedepth++;
            if (n->forn.init) CompEmitNode(c, n->forn.init);
            
            COMP_ENSURE_CAP(c->loops, c->loopdepth, c->loopcap, CompLoopFrame);
            int l_idx = c->loopdepth++;
            c->loops[l_idx].start = ch->count;
            c->loops[l_idx].breakcount = 0;
            c->loops[l_idx].continuecount = 0;
            c->loops[l_idx].scope = c->current->scopedepth;
            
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
            
            for (int i = 0; i < c->loops[l_idx].continuecount; i++) {
                int offset = c->loops[l_idx].continues[i];
                int32_t diff = (int32_t)(continue_target - offset - 4);
                ch->code[offset  ] = (uint8_t)((diff >> 24) & 0xFF);
                ch->code[offset+1] = (uint8_t)((diff >> 16) & 0xFF);
                ch->code[offset+2] = (uint8_t)((diff >> 8) & 0xFF);
                ch->code[offset+3] = (uint8_t)(diff & 0xFF);
            }
            for (int i = 0; i < c->loops[l_idx].breakcount; i++) {
                ChunkPatchJump(ch, c->loops[l_idx].breaks[i]);
            }
            c->loopdepth--;
            c->current->scopedepth--;
            break;
        }
        case NBREAK: {
            if (c->loopdepth > 0) {
                int l_idx = c->loopdepth - 1;
                CompLoopFrame *lf = &c->loops[l_idx];
                int loop_scope = lf->scope;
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
                int offset = ChunkEmitJump(ch, OPJUMP, n->line);
                COMP_ENSURE_CAP(lf->breaks, lf->breakcount, lf->breakcap, int);
                lf->breaks[lf->breakcount++] = offset;
            } else {
                CompError(c, n->line, "break statement outside of loop");
            }
            break;
        }
        case NCONTINUE: {
            if (c->loopdepth > 0) {
                int l_idx = c->loopdepth - 1;
                CompLoopFrame *lf = &c->loops[l_idx];
                int loop_scope = lf->scope;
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
                int offset = ChunkEmitJump(ch, OPJUMP, n->line);
                COMP_ENSURE_CAP(lf->continues, lf->continuecount, lf->continuecap, int);
                lf->continues[lf->continuecount++] = offset;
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
                    if (FnEnsureLocals(c->current, ret_slot + 1)) {
                        c->current->locals[ret_slot].slot = ret_slot;
                        snprintf(c->current->locals[ret_slot].name, 64, "$ret_def_%d", n->line);
                        c->current->locals[ret_slot].depth = c->current->scopedepth;
                        c->current->localcount++;
                    }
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
            CompSetFnAst(fn, n);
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
                    FnEnsureLocals(fn, fn->localcount);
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
        if (c->fns[i]->owns_ast && c->fns[i]->ast) NodeFree(c->fns[i]->ast);
        free(c->fns[i]->locals);
        free(c->fns[i]);
    }
    free(c->fns);
    for (int i = 0; i < c->loopcap; i++) {
        free(c->loops[i].breaks);
        free(c->loops[i].continues);
    }
    free(c->loops);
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
    if (c->mir_mod) {
        MIRFreeModule((MIRModule *)c->mir_mod);
        c->mir_mod = NULL;
    }
    if (c->modules) free(c->modules);
    free(c);
}

