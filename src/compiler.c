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
            sig->fn.cap_mask = n->fn.cap_mask;
            sig->fn.has_cap_spec = n->fn.has_cap_spec;
            sig->fn.is_zkprove = n->fn.is_zkprove;
            sig->fn.is_dp = n->fn.is_dp;
            sig->fn.is_ephemeral = n->fn.is_ephemeral;
            sig->fn.is_realtime = n->fn.is_realtime;
            sig->fn.realtime_budget = n->fn.realtime_budget;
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
    dst->cap_mask = src->cap_mask;
    dst->has_cap_spec = src->has_cap_spec;
    dst->is_zkprove = src->is_zkprove;
    dst->is_dp = src->is_dp;
    dst->is_ephemeral = src->is_ephemeral;
    dst->is_realtime = src->is_realtime;
    dst->realtime_budget = src->realtime_budget;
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
    
    for (int i = 0; i < n->fn.pc && len < (int)sizeof(query) - 1; i++) {
        int w = snprintf(query + len, sizeof(query) - (size_t)len, "(declare-const %s Int)\n", n->fn.pnames[i]);
        len = CompClampPos(len, w, sizeof(query));
    }
    {
        int w = snprintf(query + len, sizeof(query) - (size_t)len, "(declare-const result Int)\n");
        len = CompClampPos(len, w, sizeof(query));
    }
    
    for (int i = 0; i < n->fn.req_count && len < (int)sizeof(query) - 1; i++) {
        char *smt_req = ASTToSMT(n->fn.requires[i]);
        if (smt_req) {
            int w = snprintf(query + len, sizeof(query) - (size_t)len, "(assert %s)\n", smt_req);
            len = CompClampPos(len, w, sizeof(query));
            free(smt_req);
        }
    }
    
    char *smt_body = ASTToSMT(n->fn.body);
    if (smt_body && strcmp(smt_body, "0") != 0) {
        int w = snprintf(query + len, sizeof(query) - (size_t)len, "(assert (= result %s))\n", smt_body);
        len = CompClampPos(len, w, sizeof(query));
    }
    if (smt_body) free(smt_body);
    
    if (n->fn.ens_count > 0) {
        if (n->fn.ens_count == 1) {
            char *smt_ens = ASTToSMT(n->fn.ensures[0]);
            if (smt_ens) {
                int w = snprintf(query + len, sizeof(query) - (size_t)len, "(assert (not %s))\n", smt_ens);
                len = CompClampPos(len, w, sizeof(query));
                free(smt_ens);
            }
        } else {
            int w = snprintf(query + len, sizeof(query) - (size_t)len, "(assert (not (and");
            len = CompClampPos(len, w, sizeof(query));
            for (int i = 0; i < n->fn.ens_count && len < (int)sizeof(query) - 1; i++) {
                char *smt_ens = ASTToSMT(n->fn.ensures[i]);
                if (smt_ens) {
                    int w2 = snprintf(query + len, sizeof(query) - (size_t)len, " %s", smt_ens);
                    len = CompClampPos(len, w2, sizeof(query));
                    free(smt_ens);
                }
            }
            {
                int w3 = snprintf(query + len, sizeof(query) - (size_t)len, ")))\n");
                len = CompClampPos(len, w3, sizeof(query));
            }
        }
    }
    
    {
        int w = snprintf(query + len, sizeof(query) - (size_t)len, "(check-sat)\n");
        len = CompClampPos(len, w, sizeof(query));
    }
    if (len >= (int)sizeof(query) - 1) return;

    static volatile int g_smt_seq = 0;
    int smt_id = AtomicIncrement(&g_smt_seq);
    char smt_path[64];
    snprintf(smt_path, sizeof(smt_path), "temp_query_%d.smt2", smt_id);
    FILE *tmp = fopen(smt_path, "w");
    if (tmp) {
        fputs(query, tmp);
        fclose(tmp);
        char cmd_buf[128];
#ifdef _WIN32
        snprintf(cmd_buf, sizeof(cmd_buf), "z3 %s 2>nul", smt_path);
        FILE *z3_run = _popen(cmd_buf, "r");
#else
        snprintf(cmd_buf, sizeof(cmd_buf), "z3 %s 2>/dev/null", smt_path);
        FILE *z3_run = _popen(cmd_buf, "r");
#endif
        if (!z3_run) {
            snprintf(cmd_buf, sizeof(cmd_buf), "z3 %s", smt_path);
            z3_run = _popen(cmd_buf, "r");
        }
        if (z3_run) {
            char response[128] = "";
            if (fgets(response, sizeof(response), z3_run)) {
                size_t rlen = strlen(response);
                while (rlen > 0 && (response[rlen - 1] == '\r' || response[rlen - 1] == '\n' || response[rlen - 1] == ' ')) {
                    response[--rlen] = '\0';
                }
                if (strcmp(response, "unsat") == 0) {
                    printf("[SMT Verifier] Function '%s' contract verified successfully by Z3.\n", n->fn.name);
                } else if (strcmp(response, "sat") == 0) {
                    printf("[SMT Verifier] Warning: Function '%s' contract verification failed (Z3 returned sat, counterexample found).\n", n->fn.name);
                } else {
                    printf("[SMT Verifier] Warning: Z3 returned: %s\n", response);
                }
            }
            _pclose(z3_run);
        } else {
            printf("[SMT Verifier] Warning: Z3 solver execution failed. Static contract verification skipped.\n");
        }
        remove(smt_path);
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
            ChkEffects(c, n->binop.left, eff);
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
            for (int i = 0; i < n->chainedcmp.count; i++) {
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
        if (tmpslot < 0) {
            ChunkWrite(ch, OPPOP, line);
            return;
        }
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
        if (tmpslot < 0) {
            ChunkWrite(ch, OPPOP, line);
            return;
        }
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
        int ncap = ch->cap ? ch->cap * 2 : 64;
        uint8_t *nc = (uint8_t *)realloc(ch->code, (size_t)ncap);
        int *nl = (int *)realloc(ch->lines, (size_t)ncap * sizeof(int));
        if (!nc || !nl) {
            if (nc) ch->code = nc;
            if (nl) ch->lines = nl;
            return;
        }
        ch->code = nc;
        ch->lines = nl;
        ch->cap = ncap;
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
    if (c->trydepth > 0 && !c->is_type_checking_pass) {
        if (c->current) {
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
                char *srcline = DiagReadSourceLine(c->currentfilepath, line);
                if (srcline) {
                    fprintf(stderr, "  %4d | %s\n", line, srcline);
                    fprintf(stderr, "       | ^~~~\n");
                    free(srcline);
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
        int ncap = c->strcap ? c->strcap * 2 : 16;
        char **np = (char **)realloc(c->strpool, (size_t)ncap * sizeof(char*));
        if (!np) {
            CompError(c, 0, "Out of memory growing string pool");
            return 0;
        }
        c->strpool = np;
        c->strcap = ncap;
    }
    char *sdup = strdup(s);
    StrPoolEntry *e = (StrPoolEntry *)malloc(sizeof(StrPoolEntry));
    if (!sdup || !e) {
        free(sdup);
        free(e);
        CompError(c, 0, "Out of memory interning string");
        return 0;
    }
    int idx = c->strcount++;
    c->strpool[idx] = sdup;
    e->str = sdup;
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
    l->sym_id=++c->ownership.next_sym_id;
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
    if (!src || !param || !param[0] || !arg) return src ? strdup(src) : NULL;
    size_t paramlen = strlen(param);
    size_t arglen = strlen(arg);
    size_t srclen = strlen(src);
    size_t cap = srclen * 2 + arglen + 16;
    char *dest = (char *)malloc(cap);
    if (!dest) return NULL;
    size_t d = 0;
    size_t i = 0;
    while (i < srclen) {
        if (strncmp(src + i, param, paramlen) == 0) {
            int leftboundary = (i == 0 || (!isalnum((unsigned char)src[i - 1]) && src[i - 1] != '_'));
            int rightboundary = (src[i + paramlen] == '\0' || (!isalnum((unsigned char)src[i + paramlen]) && src[i + paramlen] != '_'));
            if (leftboundary && rightboundary) {
                if (d + arglen + 1 >= cap) {
                    size_t ncap = (d + arglen + 16) * 2;
                    char *nd = (char *)realloc(dest, ncap);
                    if (!nd) { free(dest); return NULL; }
                    dest = nd;
                    cap = ncap;
                }
                memcpy(dest + d, arg, arglen);
                d += arglen;
                i += paramlen;
                continue;
            }
        }
        if (d + 2 >= cap) {
            size_t ncap = cap * 2;
            char *nd = (char *)realloc(dest, ncap);
            if (!nd) { free(dest); return NULL; }
            dest = nd;
            cap = ncap;
        }
        dest[d++] = src[i++];
    }
    dest[d] = '\0';
    return dest;
}

char *CompSubstTypeParams(const char *src, char **tparams, int tpc, char **targs, int tc) {
    if (!src) return NULL;
    int n = (tpc < tc) ? tpc : tc;
    if (n <= 0 || !tparams || !targs) return strdup(src);
    size_t srclen = strlen(src);
    size_t cap = srclen * 2 + 32;
    char *dest = (char *)malloc(cap);
    if (!dest) return NULL;
    size_t d = 0, i = 0;
    while (i < srclen) {
        unsigned char ch = (unsigned char)src[i];
        if (isalpha(ch) || ch == '_') {
            size_t start = i;
            while (i < srclen && (isalnum((unsigned char)src[i]) || src[i] == '_')) i++;
            size_t idlen = i - start;
            const char *rep = NULL;
            for (int k = 0; k < n; k++) {
                if (tparams[k] && targs[k] && strlen(tparams[k]) == idlen &&
                    strncmp(src + start, tparams[k], idlen) == 0) {
                    rep = targs[k];
                    break;
                }
            }
            const char *piece = rep ? rep : (src + start);
            size_t plen = rep ? strlen(rep) : idlen;
            if (d + plen + 1 >= cap) {
                size_t ncap = (d + plen + 16) * 2;
                char *nd = (char *)realloc(dest, ncap);
                if (!nd) { free(dest); return NULL; }
                dest = nd;
                cap = ncap;
            }
            memcpy(dest + d, piece, plen);
            d += plen;
        } else {
            if (d + 2 >= cap) {
                size_t ncap = cap * 2;
                char *nd = (char *)realloc(dest, ncap);
                if (!nd) { free(dest); return NULL; }
                dest = nd;
                cap = ncap;
            }
            dest[d++] = src[i++];
        }
    }
    dest[d] = '\0';
    return dest;
}

void SubstituteTypes(char **typeptr, char **tparams, int tpc, char **targs, int tc) {
    if (!typeptr || !*typeptr) return;
    char *replaced = CompSubstTypeParams(*typeptr, tparams, tpc, targs, tc);
    if (replaced) {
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

int CompJumpVecPush(CompJumpVec *v, int offset) {
    if (!v || v->failed) return 0;
    if (v->count >= v->cap) {
        int ncap = v->cap > 0 ? v->cap * 2 : 32;
        int *np = (int *)realloc(v->jumps, (size_t)ncap * sizeof(int));
        if (!np) {
            v->failed = 1;
            return 0;
        }
        v->jumps = np;
        v->cap = ncap;
    }
    v->jumps[v->count++] = offset;
    return 1;
}

void CompJumpVecPatchAll(Chunk *ch, CompJumpVec *v) {
    if (!ch || !v) return;
    for (int i = 0; i < v->count; i++) {
        ChunkPatchJump(ch, v->jumps[i]);
    }
}

void CompJumpVecFree(CompJumpVec *v) {
    if (!v) return;
    free(v->jumps);
    v->jumps = NULL;
    v->count = 0;
    v->cap = 0;
}

void CompEmitScopeDrops(Compiler *c, int min_depth, int max_depth, int skip_slot,
                        int mark_moved, int line) {
    if (!c || !c->current) return;
    Chunk *ch = &c->current->chunk;
    for (int d = max_depth; d >= min_depth; d--) {
        for (int i = c->current->localcount - 1; i >= 0; i--) {
            Local *l = &c->current->locals[i];
            if (l->depth == d && !l->ismoved && l->slot != skip_slot) {
                int fnid = ResolveDropFn(c, l->typename);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)l->slot, line);
                    ChunkWrite(ch, OPCALL, line);
                    ChunkWriteU16(ch, (uint16_t)fnid, line);
                    ChunkWrite(ch, 1, line);
                    ChunkWrite(ch, OPPOP, line);
                    if (mark_moved) l->ismoved = 1;
                } else if (mark_moved && c->is_static_mode) {
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)l->slot, line);
                    ChunkWrite(ch, OP_STATIC_RELEASE, line);
                    l->ismoved = 1;
                }
            }
        }
    }
}

void CompEmitBlockCleanup(Compiler *c, int depth, int line) {
    if (!c || !c->current) return;
    Chunk *ch = &c->current->chunk;
    while (c->current->defer_count > 0 &&
           c->current->defer_depths[c->current->defer_count - 1] == depth) {
        c->current->defer_count--;
        ChunkWrite(ch, OPDEFERPOP, line);
        CompEmitNode(c, c->current->defers[c->current->defer_count]);
    }
    CompEmitScopeDrops(c, depth, depth, -1, 1, line);
    while (c->current->errdefer_count > 0 &&
           c->current->errdefer_depths[c->current->errdefer_count - 1] == depth) {
        c->current->errdefer_count--;
        ChunkWrite(ch, OPDEFERPOP, line);
    }
}

int CompAddConstGlobal(Compiler *c, const char *name, Node *init) {
    if (!c || !name) return 0;
    COMP_ENSURE_CAP_OR(c->const_globals, c->const_global_count, c->const_global_cap,
                       CompConstGlobal, {
        CompError(c, init ? init->line : 0, "Out of memory registering const global");
        return 0;
    });
    int cgi = c->const_global_count++;
    CompSafeCopy(c->const_globals[cgi].name, sizeof(c->const_globals[cgi].name), name);
    c->const_globals[cgi].kind = 0;
    c->const_globals[cgi].ival = 0;
    c->const_globals[cgi].fval = 0.0;
    c->const_globals[cgi].sval[0] = '\0';
    if (init) {
        if (init->type == NINT) {
            c->const_globals[cgi].kind = 1;
            c->const_globals[cgi].ival = init->ival;
        } else if (init->type == NFLOAT) {
            c->const_globals[cgi].kind = 2;
            c->const_globals[cgi].fval = init->fval;
        } else if (init->type == NSTR && init->sval && strlen(init->sval) < 128) {
            c->const_globals[cgi].kind = 3;
            CompSafeCopy(c->const_globals[cgi].sval, sizeof(c->const_globals[cgi].sval), init->sval);
        } else if (init->type == NBOOL) {
            c->const_globals[cgi].kind = 4;
            c->const_globals[cgi].ival = init->ival ? 1 : 0;
        } else if (init->type == NNULL) {
            c->const_globals[cgi].kind = 5;
        }
    }
    return 1;
}

FnProto *CompNewFn(Compiler *c, const char *name) {
    COMP_ENSURE_CAP_OR(c->fns, c->fncount, c->fncap, FnProto *, {
        CompError(c, 0, "Out of memory registering function");
        return NULL;
    });
    FnProto *fn=calloc(1,sizeof(FnProto));
    if (!fn) {
        CompError(c, 0, "Out of memory allocating FnProto");
        return NULL;
    }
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
            free(dst->fns[i]->defers);
            free(dst->fns[i]->defer_depths);
            free(dst->fns[i]->errdefers);
            free(dst->fns[i]->errdefer_depths);
            free(dst->fns[i]);
        }
        dst->fns[i] = newproto;
    }
    if (src_fncount > dst->fncount) dst->fncount = src_fncount;
    return 1;
}

const char *CompGetPayLoadType(Compiler *c, const char *type) {
    if (c && type && (strncmp(type, "Result<", 7) == 0 || strncmp(type, "Option<", 7) == 0)) {
        const char *start = strchr(type, '<');
        if (start) {
            start++;
            while (*start == ' ' || *start == '\t') start++;
            int angle = 0, paren = 0, bracket = 0;
            const char *p = start;
            const char *end = NULL;
            while (*p) {
                if (*p == '<') angle++;
                else if (*p == '>') {
                    if (angle == 0 && paren == 0 && bracket == 0) { end = p; break; }
                    if (angle > 0) angle--;
                } else if (*p == '(') paren++;
                else if (*p == ')') { if (paren > 0) paren--; }
                else if (*p == '[') bracket++;
                else if (*p == ']') { if (bracket > 0) bracket--; }
                else if (*p == ',' && angle == 0 && paren == 0 && bracket == 0) {
                    end = p;
                    break;
                }
                p++;
            }
            if (end) {
                while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
                size_t len = (size_t)(end - start);
                char *buf = (char *)malloc(len + 1);
                if (!buf) return "any";
                memcpy(buf, start, len);
                buf[len] = '\0';
                int sid = AddStr(c, buf);
                free(buf);
                if (c->strpool && sid >= 0 && sid < c->strcount) return c->strpool[sid];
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

static void TypeSubstituteDepth(Node *n, char **tparams, char **targs, int tc, int depth) {
    if (!n || depth > 512) return;
    if (n->type == NFNDECL) {
        if (n->fn.ret) SubstituteTypes(&n->fn.ret, tparams, tc, targs, tc);
        for (int i = 0; i < n->fn.pc; i++) {
            if (n->fn.ptypes && n->fn.ptypes[i]) SubstituteTypes(&n->fn.ptypes[i], tparams, tc, targs, tc);
            if (n->fn.pdefaults && n->fn.pdefaults[i]) TypeSubstituteDepth(n->fn.pdefaults[i], tparams, targs, tc, depth + 1);
        }
        for (int i = 0; i < n->fn.req_count; i++) {
            if (n->fn.requires && n->fn.requires[i]) TypeSubstituteDepth(n->fn.requires[i], tparams, targs, tc, depth + 1);
        }
        for (int i = 0; i < n->fn.ens_count; i++) {
            if (n->fn.ensures && n->fn.ensures[i]) TypeSubstituteDepth(n->fn.ensures[i], tparams, targs, tc, depth + 1);
        }
        TypeSubstituteDepth(n->fn.body, tparams, targs, tc, depth + 1);
    } else if (n->type == NVARDECL || n->type == NCONSTDECL) {
        if (n->decl.tname) SubstituteTypes(&n->decl.tname, tparams, tc, targs, tc);
        TypeSubstituteDepth(n->decl.init, tparams, targs, tc, depth + 1);
        TypeSubstituteDepth(n->decl.isconst, tparams, targs, tc, depth + 1);
    } else {
        switch (n->type) {
            case NBINOP:
                TypeSubstituteDepth(n->binop.left, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->binop.right, tparams, targs, tc, depth + 1);
                break;
            case NUNOP:
                TypeSubstituteDepth(n->unop.operand, tparams, targs, tc, depth + 1);
                break;
            case NBLOCK: case NPROGRAM:
                for (int i = 0; i < n->block.count; i++) {
                    TypeSubstituteDepth(n->block.stmts[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NIF:
                TypeSubstituteDepth(n->ifn.cond, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->ifn.then, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->ifn.els, tparams, targs, tc, depth + 1);
                break;
            case NTERNARY:
                TypeSubstituteDepth(n->ternary.cond, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->ternary.tval, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->ternary.fval, tparams, targs, tc, depth + 1);
                break;
            case NWHILE:
                TypeSubstituteDepth(n->whilen.cond, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->whilen.body, tparams, targs, tc, depth + 1);
                break;
            case NFOR:
                TypeSubstituteDepth(n->forn.init, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->forn.cond, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->forn.post, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->forn.body, tparams, targs, tc, depth + 1);
                break;
            case NFORIN:
                TypeSubstituteDepth(n->forin.iter, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->forin.body, tparams, targs, tc, depth + 1);
                break;
            case NRETURN: case NPRINT: case NEXPRSTMT: case NIMPORT:
            case NDEFER: case NERRDEFER: case NUNSAFE: case NCONST_EVAL:
                TypeSubstituteDepth(n->single.expr, tparams, targs, tc, depth + 1);
                break;
            case NREF: case NMUTREF:
                TypeSubstituteDepth(n->refnode.expr, tparams, targs, tc, depth + 1);
                break;
            case NCAST:
                if (n->cast.targettype) SubstituteTypes(&n->cast.targettype, tparams, tc, targs, tc);
                TypeSubstituteDepth(n->cast.expr, tparams, targs, tc, depth + 1);
                break;
            case NNEW:
                if (n->newobj.name) SubstituteTypes(&n->newobj.name, tparams, tc, targs, tc);
                for (int i = 0; i < n->newobj.tc; i++) {
                    if (n->newobj.targs && n->newobj.targs[i]) {
                        SubstituteTypes(&n->newobj.targs[i], tparams, tc, targs, tc);
                    }
                }
                break;
            case NTRYCATCH:
                TypeSubstituteDepth(n->trycatch.tryblock, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->trycatch.catchblock, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->trycatch.finallyblock, tparams, targs, tc, depth + 1);
                break;
            case NMATCH:
                TypeSubstituteDepth(n->match.expr, tparams, targs, tc, depth + 1);
                for (int i = 0; i < n->match.count; i++) {
                    if (n->match.patterns) TypeSubstituteDepth(n->match.patterns[i], tparams, targs, tc, depth + 1);
                    if (n->match.guards) TypeSubstituteDepth(n->match.guards[i], tparams, targs, tc, depth + 1);
                    if (n->match.bodies) TypeSubstituteDepth(n->match.bodies[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NTHROW:
                TypeSubstituteDepth(n->throwstmt.expr, tparams, targs, tc, depth + 1);
                break;
            case NCOALESCE:
                TypeSubstituteDepth(n->coalesce.left, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->coalesce.right, tparams, targs, tc, depth + 1);
                break;
            case NOPTCHAIN:
                TypeSubstituteDepth(n->optchain.obj, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->optchain.idx, tparams, targs, tc, depth + 1);
                break;
            case NSTRUCTINIT:
                if (n->structinit.typename) SubstituteTypes(&n->structinit.typename, tparams, tc, targs, tc);
                TypeSubstituteDepth(n->structinit.spread, tparams, targs, tc, depth + 1);
                for (int i = 0; i < n->structinit.fc; i++) {
                    TypeSubstituteDepth(n->structinit.fvals[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NCHAINEDCMP:
                for (int i = 0; i < n->chainedcmp.count; i++) {
                    TypeSubstituteDepth(n->chainedcmp.exprs[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NRANGE:
                TypeSubstituteDepth(n->range.start, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->range.end, tparams, targs, tc, depth + 1);
                break;
            case NASSIGN:
                TypeSubstituteDepth(n->assign.target, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->assign.value, tparams, targs, tc, depth + 1);
                break;
            case NCALL:
            case NMACROCALL:
            case NTEMPLATECALL:
                TypeSubstituteDepth(n->call.callee, tparams, targs, tc, depth + 1);
                for (int i = 0; i < n->call.tc; i++) {
                    if (n->call.targs && n->call.targs[i]) {
                        SubstituteTypes(&n->call.targs[i], tparams, tc, targs, tc);
                    }
                }
                for (int i = 0; i < n->call.argc; i++) {
                    TypeSubstituteDepth(n->call.args[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NINDEX:
                TypeSubstituteDepth(n->index.arr, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->index.idx, tparams, targs, tc, depth + 1);
                break;
            case NMEMBER:
                TypeSubstituteDepth(n->member.obj, tparams, targs, tc, depth + 1);
                break;
            case NARRLIT:
                for (int i = 0; i < n->arrlit.count; i++) {
                    TypeSubstituteDepth(n->arrlit.elems[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NMAPLIT:
                for (int i = 0; i < n->maplit.count; i++) {
                    TypeSubstituteDepth(n->maplit.vals[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NTUPLE:
                for (int i = 0; i < n->tuple.count; i++) {
                    TypeSubstituteDepth(n->tuple.elems[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NREGION:
                TypeSubstituteDepth(n->region.body, tparams, targs, tc, depth + 1);
                break;
            case NNURSERY:
                TypeSubstituteDepth(n->nursery.body, tparams, targs, tc, depth + 1);
                break;
            case NHANDLE:
                TypeSubstituteDepth(n->handlen.body, tparams, targs, tc, depth + 1);
                for (int i = 0; i < n->handlen.count; i++) {
                    if (n->handlen.handlers) TypeSubstituteDepth(n->handlen.handlers[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NPERFORM:
                for (int i = 0; i < n->performn.argcount; i++) {
                    TypeSubstituteDepth(n->performn.args[i], tparams, targs, tc, depth + 1);
                }
                break;
            case NRESUME:
                TypeSubstituteDepth(n->resumen.expr, tparams, targs, tc, depth + 1);
                break;
            case NATOMIC:
                TypeSubstituteDepth(n->atomicn.body, tparams, targs, tc, depth + 1);
                break;
            case NSELECT:
                for (int i = 0; i < n->selectn.count; i++) {
                    if (n->selectn.cases) TypeSubstituteDepth(n->selectn.cases[i], tparams, targs, tc, depth + 1);
                    if (n->selectn.bodies) TypeSubstituteDepth(n->selectn.bodies[i], tparams, targs, tc, depth + 1);
                }
                TypeSubstituteDepth(n->selectn.defaultbody, tparams, targs, tc, depth + 1);
                break;
            case NINC: case NDEC:
                TypeSubstituteDepth(n->incdec.expr, tparams, targs, tc, depth + 1);
                break;
            case NAWAIT:
                TypeSubstituteDepth(n->awaitn.expr, tparams, targs, tc, depth + 1);
                TypeSubstituteDepth(n->awaitn.timeout, tparams, targs, tc, depth + 1);
                break;
            case NSPAWN:
                TypeSubstituteDepth(n->spawnn.expr, tparams, targs, tc, depth + 1);
                break;
            case NYIELD:
                TypeSubstituteDepth(n->yieldstmt.expr, tparams, targs, tc, depth + 1);
                break;
            case NSPREAD:
                TypeSubstituteDepth(n->spread.expr, tparams, targs, tc, depth + 1);
                break;
            case NDESTRUCTARR:
                TypeSubstituteDepth(n->destructarr.value, tparams, targs, tc, depth + 1);
                break;
            case NDESTRUCTOBJ:
                TypeSubstituteDepth(n->destructobj.value, tparams, targs, tc, depth + 1);
                break;
            case NMULTIRETURN:
                for (int i = 0; i < n->multiret.count; i++) {
                    TypeSubstituteDepth(n->multiret.exprs[i], tparams, targs, tc, depth + 1);
                }
                break;
            default: break;
        }
    }
}

void TypeSubstitute(Node *n, char **tparams, char **targs, int tc) {
    TypeSubstituteDepth(n, tparams, targs, tc, 0);
}

// forward decls
void CompEmitNode(Compiler *c, Node *n);
void CompEmitExpr(Compiler *c, Node *n);

void CompEmitNode(Compiler *c, Node *n) {
    if (!c || !n) return;
    if (c->emit_depth >= 500) {
        CompError(c, n->line, "Maximum AST emission recursion depth exceeded (500)");
        return;
    }
    c->emit_depth++;
    CompEmitNodeInternal(c, n);
    c->emit_depth--;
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
    c->snap_no_bounds_check = c->no_bounds_check;
    c->snap_strict_ovf = c->strict_ovf;
    c->snap_type_checking_enabled = c->type_checking_enabled;
    c->snap_borrow_checker_enabled = c->borrow_checker_enabled;
    c->snap_immutable_by_default = c->immutable_by_default;
    c->snap_strict_types = c->strict_types;
    c->snap_incremental_typing = c->incremental_typing;
    c->snap_parallel_compilation = c->parallel_compilation;
    c->snap_contract_check = c->contract_check;
    c->snap_is_static_mode = c->is_static_mode;
    c->snap_debug_build = c->debug_build;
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
    CompNewFn(c, "_NativeHashMapNew");
    CompNewFn(c, "_NativeHashMapLen");
    CompNewFn(c, "_NativeHashMapPut");
    CompNewFn(c, "_NativeHashMapGet");
    CompNewFn(c, "_NativeHashMapHas");
    CompNewFn(c, "_NativeHashMapRemove");
    CompNewFn(c, "_NativeHashMapResize");
    CompNewFn(c, "_NativeHashMapKeys");
    CompNewFn(c, "_NativeHashMapValues");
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
    CompNewFn(c, "SecretProtectVal");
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
    CompNewFn(c, "MirInverseSolve");
    CompNewFn(c, "AutoParBench");
    CompNewFn(c, "CapsuleForkCompare");
    CompNewFn(c, "CapsuleAttachRecord");
    CompNewFn(c, "CapsuleAttachReplay");
    CompNewFn(c, "CapsuleDetach");
    CompNewFn(c, "GpuDispatch");
    CompNewFn(c, "AutoParDispatch");
    CompNewFn(c, "MultiverseRecover");
    CompNewFn(c, "HybridInverseSolve");
    CompNewFn(c, "LiquidDispatch");
    CompNewFn(c, "PccCertify");
    CompNewFn(c, "PccVerifyFile");
    CompNewFn(c, "SemanticMemoEval");
    CompNewFn(c, "WattSchedule");
    CompNewFn(c, "VaccineHealAndPatch");
    CompNewFn(c, "ReverseBlame");
    CompNewFn(c, "TelescopeRun");
    CompNewFn(c, "GhostPredict");
    CompNewFn(c, "GhostResolve");
    CompNewFn(c, "WorkerLoopbackStart");
    CompNewFn(c, "WorkerLoopbackJoin");
    CompNewFn(c, "RemoteOffload");
    CompNewFn(c, "CtVerify");
    CompNewFn(c, "CtHarden");
    CompNewFn(c, "PolicySeal");
    CompNewFn(c, "PolicyOpen");
    CompNewFn(c, "PolicyShred");
    CompNewFn(c, "ProvenanceSign");
    CompNewFn(c, "ProvenanceRedact");
    CompNewFn(c, "ProvenanceVerify");
    CompNewFn(c, "MirSafetyVerify");
    CompNewFn(c, "CapDrop");
    CompNewFn(c, "CapGetMask");
    CompNewFn(c, "CapHas");
    CompNewFn(c, "CapMintLease");
    CompNewFn(c, "CapVerifyLease");
    CompNewFn(c, "CapEvalIsolated");
    CompNewFn(c, "MeshNodeStart");
    CompNewFn(c, "MeshDiscoverPeers");
    CompNewFn(c, "MeshAutoOffload");
    CompNewFn(c, "MeshNodeStop");
    CompNewFn(c, "ClusterSemanticEval");
    CompNewFn(c, "FheKeygen");
    CompNewFn(c, "FheEncrypt");
    CompNewFn(c, "FheAdd");
    CompNewFn(c, "FheMul");
    CompNewFn(c, "FheDecrypt");
    CompNewFn(c, "FheFree");
    CompNewFn(c, "ZkPqRegister");
    CompNewFn(c, "ZkPqChallenge");
    CompNewFn(c, "ZkPqCreateProof");
    CompNewFn(c, "ZkPqVerifyProof");
    CompNewFn(c, "AssetConservationVerify");
    CompNewFn(c, "LedgerVerifyTxFlow");
    CompNewFn(c, "CrdtNew");
    CompNewFn(c, "CrdtCounterAdd");
    CompNewFn(c, "CrdtSetAdd");
    CompNewFn(c, "CrdtSetRemove");
    CompNewFn(c, "CrdtMapPut");
    CompNewFn(c, "CrdtMerge");
    CompNewFn(c, "CrdtStateHash");
    CompNewFn(c, "CrdtInspect");
    CompNewFn(c, "CrdtFree");
    CompNewFn(c, "BridgeTransform");
    CompNewFn(c, "CausalDiagnosePatch");
    CompNewFn(c, "TeleportCheckpoint");
    CompNewFn(c, "TeleportRunAndMigrate");
    CompNewFn(c, "DstSweepChaos");
    CompNewFn(c, "DstReplaySeed");
    CompNewFn(c, "DstRandFloat");
    CompNewFn(c, "DstClockNs");
    CompNewFn(c, "DstPacketDeliver");
    CompNewFn(c, "SecretVerifyProgram");
    CompNewFn(c, "SecretBind");
    CompNewFn(c, "SecretVerifyEqual");
    CompNewFn(c, "SecretHash");
    CompNewFn(c, "SecretDestroy");
    CompNewFn(c, "SecretDeclassify");
    CompNewFn(c, "SecretAuthFetch");
    CompNewFn(c, "SynthCegisFn");
    CompNewFn(c, "WcetVerifyFn");
    CompNewFn(c, "ZkProveExec");
    CompNewFn(c, "ZkProveCall");
    CompNewFn(c, "ZkVerifyExec");
    CompNewFn(c, "ZkVerifyTamperReject");
    CompNewFn(c, "ZkFreeProof");
    CompNewFn(c, "TimeTravelRun");
    CompNewFn(c, "TimeTravelRewind");
    CompNewFn(c, "TimeTravelStepBack");
    CompNewFn(c, "TimeTravelGetVar");
    CompNewFn(c, "TimeTravelWhoChanged");
    CompNewFn(c, "TimeTravelFork");
    CompNewFn(c, "TimeTravelFree");
    CompNewFn(c, "ChoreoVerifyAndRun");
    CompNewFn(c, "DbspJoinNew");
    CompNewFn(c, "DbspJoinStep");
    CompNewFn(c, "DbspJoinFree");
    CompNewFn(c, "DpAnalyzeCode");
    CompNewFn(c, "DpBudgetNew");
    CompNewFn(c, "DpRelease");
    CompNewFn(c, "DpBudgetFree");
    CompNewFn(c, "EpochVerifyCode");
    CompNewFn(c, "EpochCreate");
    CompNewFn(c, "EpochStore");
    CompNewFn(c, "EpochRead");
    CompNewFn(c, "EpochObliterate");
    CompNewFn(c, "HotUpgradeSimulate");
    CompNewFn(c, "PackU16LE");
    CompNewFn(c, "PackU16BE");
    CompNewFn(c, "PackU32LE");
    CompNewFn(c, "PackU32BE");
    CompNewFn(c, "PackU64LE");
    CompNewFn(c, "PackU64BE");
    CompNewFn(c, "UnpackU16LE");
    CompNewFn(c, "UnpackU16BE");
    CompNewFn(c, "UnpackU32LE");
    CompNewFn(c, "UnpackU32BE");
    CompNewFn(c, "UnpackU64LE");
    CompNewFn(c, "UnpackU64BE");
    CompNewFn(c, "HexEncodeBytes");
    CompNewFn(c, "HexDecodeBytes");
    CompNewFn(c, "XorBytes");
    CompNewFn(c, "HexdumpBytes");
    CompNewFn(c, "EntropyBytes");
    CompNewFn(c, "CyclicPattern");
    CompNewFn(c, "CyclicFind");
    CompNewFn(c, "ConstTimeEq");
    CompNewFn(c, "BinInspect");
    CompNewFn(c, "BinInspectFile");
    CompNewFn(c, "PcapParse");
    CompNewFn(c, "PcapRead");
    CompNewFn(c, "PcapWrite");
    CompNewFn(c, "ReadBytes");
    CompNewFn(c, "X509ParseFile");
    CompNewFn(c, "X509ParseInfo");
    CompNewFn(c, "TlsInspect");
    CompNewFn(c, "JwtDecode");
    CompNewFn(c, "JwtVerifyHs256");
    CompNewFn(c, "JwtVerifyEd25519");
    CompNewFn(c, "BinSections");
    CompNewFn(c, "BinImports");
    CompNewFn(c, "BinExports");
    CompNewFn(c, "BinStrings");
    CompNewFn(c, "BinYaraScan");
    CompNewFn(c, "BinDisasm");
    CompNewFn(c, "BinFindGadgets");
    CompNewFn(c, "BytesToStr");
    CompNewFn(c, "StrToBytes");
    CompNewFn(c, "ByteSlice");
    CompNewFn(c, "HttpSendRaw");
    CompNewFn(c, "NetCidrHosts");
    CompNewFn(c, "NetBannerScan");
    CompNewFn(c, "TlsAuditHost");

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
        free(c->fns[i]->autopar_plan);
        free(c->fns[i]->locals);
        free(c->fns[i]->defers);
        free(c->fns[i]->defer_depths);
        free(c->fns[i]->errdefers);
        free(c->fns[i]->errdefer_depths);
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
    free(c->macros);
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
    free(c->templates);
    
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
    free(c->structs);
    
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
            if (c->interfaces[i].defaultbodies && c->interfaces[i].defaultbodies[j]) {
                NodeFree(c->interfaces[i].defaultbodies[j]);
            }
        }
        free(c->interfaces[i].fnames);
        free(c->interfaces[i].rettypes);
        free(c->interfaces[i].paramtypes);
        free(c->interfaces[i].paramnames);
        free(c->interfaces[i].paramcounts);
        free(c->interfaces[i].hasdefault);
        free(c->interfaces[i].defaultbodies);
        if (c->interfaces[i].assoctypes) {
            for (int a = 0; a < c->interfaces[i].assoccount; a++) {
                free(c->interfaces[i].assoctypes[a]);
            }
            free(c->interfaces[i].assoctypes);
        }
    }
    free(c->interfaces);
    
    // free enums
    for (int i = 0; i < c->enumcount; i++) {
        for (int j = 0; j < c->enums[i].count; j++) {
            free(c->enums[i].members[j]);
        }
        free(c->enums[i].members);
        free(c->enums[i].values);
    }
    free(c->enums);
    
    // free aliases
    for (int i = 0; i < c->aliascount; i++) {
        if (c->aliases[i].tpc > 0 && c->aliases[i].tparams) {
            for (int j = 0; j < c->aliases[i].tpc; j++) {
                free(c->aliases[i].tparams[j]);
            }
            free(c->aliases[i].tparams);
        }
    }
    free(c->aliases);
    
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

    TyperFreeSigCache(c);
    StypeFreeAll(c);
    CompFreeOwnershipState(c);
    if (c->mir_mod) {
        MIRFreeModule((MIRModule *)c->mir_mod);
        c->mir_mod = NULL;
    }
    free(c->const_globals);
    if (c->modules) free(c->modules);
    free(c);
}

