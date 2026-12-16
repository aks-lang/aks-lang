// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "wcet_verify.h"
#include "ast.h"
#include "parser.h"
#include "aksmir.h"
#include "mir_telescope.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int IsAllocatingStdlibFn(const char *s) {
    if (!s) return 0;
    return strcmp(s, "Push") == 0 || strcmp(s, "Concat") == 0 ||
           strcmp(s, "ArrayFill") == 0 || strcmp(s, "MapNew") == 0 ||
           strcmp(s, "Format") == 0 || strcmp(s, "ReadFile") == 0 ||
           strcmp(s, "SecretBind") == 0 || strcmp(s, "Spawn") == 0 ||
           strcmp(s, "SocketConnect") == 0 || strcmp(s, "HttpGet") == 0 ||
           strcmp(s, "Substr") == 0 || strcmp(s, "Split") == 0;
}

static int IsSafeLeafBuiltin(const char *s) {
    if (!s) return 0;
    return strcmp(s, "abs") == 0 || strcmp(s, "min") == 0 ||
           strcmp(s, "max") == 0 || strcmp(s, "Sqrt") == 0 ||
           strcmp(s, "Clamp") == 0;
}

static int FindMirFunc(const MIRModule *m, const char *name) {
    if (!m || !name) return -1;
    for (int i = 0; i < m->func_count; i++) {
        if (m->funcs[i].name && strcmp(m->funcs[i].name, name) == 0) return i;
    }
    return -1;
}

static int AstAssignsVar(const Node *n, const char *var) {
    if (!n || !var) return 0;
    switch (n->type) {
    case NASSIGN:
        if (n->assign.target && n->assign.target->type == NIDENT &&
            n->assign.target->sval && strcmp(n->assign.target->sval, var) == 0) {
            return 1;
        }
        return AstAssignsVar(n->assign.value, var);
    case NINC:
    case NDEC:
        if (n->incdec.expr && n->incdec.expr->type == NIDENT &&
            n->incdec.expr->sval && strcmp(n->incdec.expr->sval, var) == 0) {
            return 1;
        }
        return 0;
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            if (AstAssignsVar(n->block.stmts[i], var)) return 1;
        }
        return 0;
    case NIF:
        return AstAssignsVar(n->ifn.then, var) || AstAssignsVar(n->ifn.els, var);
    case NWHILE:
        return AstAssignsVar(n->whilen.body, var);
    case NFOR:
        return AstAssignsVar(n->forn.body, var);
    case NFORIN:
        if (n->forin.var && strcmp(n->forin.var, var) == 0) return 1;
        return AstAssignsVar(n->forin.body, var);
    default:
        return 0;
    }
}

/* Verifies that every modification to `var` inside `n` strictly increases `var` by constant k >= 1. */
static int AstCountPositiveIndSteps(const Node *n, const char *var, int *invalid_mod) {
    if (!n || !var) return 0;
    int inc = 0;
    switch (n->type) {
    case NINC:
        if (n->incdec.expr && n->incdec.expr->type == NIDENT &&
            n->incdec.expr->sval && strcmp(n->incdec.expr->sval, var) == 0) {
            return 1;
        }
        return 0;
    case NDEC:
        if (n->incdec.expr && n->incdec.expr->type == NIDENT &&
            n->incdec.expr->sval && strcmp(n->incdec.expr->sval, var) == 0) {
            *invalid_mod = 1;
        }
        return 0;
    case NASSIGN:
        if (n->assign.target && n->assign.target->type == NIDENT &&
            n->assign.target->sval && strcmp(n->assign.target->sval, var) == 0) {
            const Node *v = n->assign.value;
            if (v && v->type == NBINOP && v->binop.op && strcmp(v->binop.op, "+") == 0 &&
                v->binop.left && v->binop.left->type == NIDENT && v->binop.left->sval &&
                strcmp(v->binop.left->sval, var) == 0 &&
                v->binop.right && v->binop.right->type == NINT && v->binop.right->ival >= 1) {
                return 1;
            }
            *invalid_mod = 1;
            return 0;
        }
        return AstCountPositiveIndSteps(n->assign.value, var, invalid_mod);
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            inc += AstCountPositiveIndSteps(n->block.stmts[i], var, invalid_mod);
        }
        return inc;
    case NIF:
        /* Conditional step might not execute every iteration */
        if (AstAssignsVar(n->ifn.then, var) || AstAssignsVar(n->ifn.els, var)) {
            *invalid_mod = 1;
        }
        return 0;
    case NWHILE:
        if (AstAssignsVar(n->whilen.body, var)) *invalid_mod = 1;
        return 0;
    case NFOR:
        if (AstAssignsVar(n->forn.body, var)) *invalid_mod = 1;
        return 0;
    case NEXPRSTMT:
        return AstCountPositiveIndSteps(n->single.expr, var, invalid_mod);
    default:
        return 0;
    }
}

static int CheckAstAllocationsAndBoundsRec(const Node *n, const char *fn_name,
                                           int64_t nest_mult,
                                           int *out_ast_allocs,
                                           int64_t *out_ast_loop_bound,
                                           int *out_ast_unbounded) {
    if (!n) return 0;
    if (fn_name) {
        if (n->type == NPROGRAM || n->type == NBLOCK) {
            for (int i = 0; i < n->block.count; i++) {
                if (CheckAstAllocationsAndBoundsRec(n->block.stmts[i], fn_name, nest_mult,
                                                    out_ast_allocs, out_ast_loop_bound, out_ast_unbounded))
                    return 1;
            }
            return 0;
        }
        if (n->type == NFNDECL && n->fn.name && strcmp(n->fn.name, fn_name) == 0) {
            (void)CheckAstAllocationsAndBoundsRec(n->fn.body, NULL, nest_mult,
                                                  out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
            return 1;
        }
        return 0;
    }

    switch (n->type) {
    case NARRLIT:
    case NMAPLIT:
    case NSTRUCTINIT:
    case NTUPLE:
    case NNEW:
    case NSPAWN:
        (*out_ast_allocs)++;
        break;
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            CheckAstAllocationsAndBoundsRec(n->block.stmts[i], NULL, nest_mult,
                                            out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        }
        break;
    case NIF:
        CheckAstAllocationsAndBoundsRec(n->ifn.cond, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        CheckAstAllocationsAndBoundsRec(n->ifn.then, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        CheckAstAllocationsAndBoundsRec(n->ifn.els, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    case NWHILE: {
        int bounded = 0;
        int64_t span = 1;
        if (n->whilen.cond && n->whilen.cond->type == NBINOP && n->whilen.cond->binop.op &&
            (strcmp(n->whilen.cond->binop.op, "<") == 0 || strcmp(n->whilen.cond->binop.op, "<=") == 0) &&
            n->whilen.cond->binop.left && n->whilen.cond->binop.left->type == NIDENT &&
            n->whilen.cond->binop.left->sval &&
            n->whilen.cond->binop.right && n->whilen.cond->binop.right->type == NINT &&
            n->whilen.cond->binop.right->ival >= 0 && n->whilen.cond->binop.right->ival <= 1000000) {
            int invalid_mod = 0;
            int steps = AstCountPositiveIndSteps(n->whilen.body, n->whilen.cond->binop.left->sval, &invalid_mod);
            if (!invalid_mod && steps >= 1) {
                span = n->whilen.cond->binop.right->ival + 1;
                if (span < 1) span = 1;
                bounded = 1;
            }
        }
        if (!bounded) (*out_ast_unbounded)++;
        int64_t child_mult = (nest_mult > 1000000000LL / (span > 0 ? span : 1))
                             ? 1000000000LL : nest_mult * span;
        if (child_mult > *out_ast_loop_bound) *out_ast_loop_bound = child_mult;
        CheckAstAllocationsAndBoundsRec(n->whilen.body, NULL, child_mult,
                                        out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    }
    case NFOR: {
        int bounded = 0;
        int64_t span = 1;
        if (n->forn.cond && n->forn.cond->type == NBINOP && n->forn.cond->binop.op &&
            (strcmp(n->forn.cond->binop.op, "<") == 0 || strcmp(n->forn.cond->binop.op, "<=") == 0) &&
            n->forn.cond->binop.left && n->forn.cond->binop.left->type == NIDENT &&
            n->forn.cond->binop.left->sval &&
            n->forn.cond->binop.right && n->forn.cond->binop.right->type == NINT &&
            n->forn.cond->binop.right->ival >= 0 && n->forn.cond->binop.right->ival <= 1000000) {
            const char *iv = n->forn.cond->binop.left->sval;
            int64_t initv = 0;
            int has_init = 0;
            if (n->forn.init && (n->forn.init->type == NVARDECL || n->forn.init->type == NCONSTDECL) &&
                n->forn.init->decl.name && strcmp(n->forn.init->decl.name, iv) == 0 &&
                n->forn.init->decl.init && n->forn.init->decl.init->type == NINT) {
                initv = n->forn.init->decl.init->ival;
                has_init = 1;
            }
            int invalid_post = 0;
            int post_inc = AstCountPositiveIndSteps(n->forn.post, iv, &invalid_post);
            if (has_init && !invalid_post && post_inc >= 1 && !AstAssignsVar(n->forn.body, iv)) {
                span = n->forn.cond->binop.right->ival - initv + 1;
                if (span < 1) span = 1;
                bounded = 1;
            }
        }
        if (!bounded) (*out_ast_unbounded)++;
        int64_t child_mult = (nest_mult > 1000000000LL / (span > 0 ? span : 1))
                             ? 1000000000LL : nest_mult * span;
        if (child_mult > *out_ast_loop_bound) *out_ast_loop_bound = child_mult;
        CheckAstAllocationsAndBoundsRec(n->forn.body, NULL, child_mult,
                                        out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    }
    case NFORIN: {
        int64_t span = 1;
        if (n->forin.iter && n->forin.iter->type == NRANGE &&
            n->forin.iter->range.start && n->forin.iter->range.start->type == NINT &&
            n->forin.iter->range.end && n->forin.iter->range.end->type == NINT &&
            n->forin.iter->range.end->ival - n->forin.iter->range.start->ival <= 1000000) {
            span = n->forin.iter->range.end->ival - n->forin.iter->range.start->ival + 1;
            if (span < 1) span = 1;
        } else {
            (*out_ast_unbounded)++;
        }
        int64_t child_mult = (nest_mult > 1000000000LL / (span > 0 ? span : 1))
                             ? 1000000000LL : nest_mult * span;
        if (child_mult > *out_ast_loop_bound) *out_ast_loop_bound = child_mult;
        CheckAstAllocationsAndBoundsRec(n->forin.body, NULL, child_mult,
                                        out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    }
    case NVARDECL:
    case NCONSTDECL:
        CheckAstAllocationsAndBoundsRec(n->decl.init, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    case NASSIGN:
        CheckAstAllocationsAndBoundsRec(n->assign.target, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        CheckAstAllocationsAndBoundsRec(n->assign.value, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    case NRETURN:
    case NPRINT:
    case NEXPRSTMT:
        CheckAstAllocationsAndBoundsRec(n->single.expr, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    case NBINOP:
        CheckAstAllocationsAndBoundsRec(n->binop.left, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        CheckAstAllocationsAndBoundsRec(n->binop.right, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    case NTERNARY:
        CheckAstAllocationsAndBoundsRec(n->ternary.cond, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        CheckAstAllocationsAndBoundsRec(n->ternary.tval, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        CheckAstAllocationsAndBoundsRec(n->ternary.fval, NULL, nest_mult, out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        break;
    case NCALL:
        for (int i = 0; i < n->call.argc; i++) {
            CheckAstAllocationsAndBoundsRec(n->call.args[i], NULL, nest_mult,
                                            out_ast_allocs, out_ast_loop_bound, out_ast_unbounded);
        }
        break;
    default:
        break;
    }
    return 0;
}

static int64_t MirOpWeight(MIROp op) {
    switch (op) {
    case MIR_MUL: case MIR_SHL: case MIR_SHR: return 3;
    case MIR_DIV: case MIR_MOD: return 12;
    case MIR_CALL: case MIR_CALL_INDIRECT: return 4;
    case MIR_NOP: return 0;
    default: return 1;
    }
}

static int64_t AnalyzeMirFuncWcet(const MIRModule *m, int fidx, uint8_t *visit_state,
                                  int64_t *memo_ops, int *reachable_backedges,
                                  int ast_unbounded_loops, int64_t ast_loop_bound,
                                  AksWcetReport *rep) {
    if (fidx < 0 || fidx >= m->func_count) return 0;
    if (visit_state[fidx] == 1) {
        rep->has_recursion = 1;
        if (!rep->first_violation[0]) {
            snprintf(rep->first_violation, sizeof(rep->first_violation),
                     "Recursive cycle detected at function '%.63s'",
                     m->funcs[fidx].name ? m->funcs[fidx].name : "<anon>");
        }
        return 0;
    }
    if (visit_state[fidx] == 2) return memo_ops[fidx];
    visit_state[fidx] = 1;

    const MIRFunc *fn = &m->funcs[fidx];
    int64_t total_ops = 0;

    int *idom = fn->block_count > 0 ? (int *)malloc(sizeof(int) * (size_t)fn->block_count) : NULL;
    if (idom) MIRComputeIdoms(fn, idom);

    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        int is_backedge = 0;
        for (int s = 0; s < bb->succ_count; s++) {
            int target = bb->succs[s];
            if (target == b || target <= b) { is_backedge = 1; break; }
            if (idom) {
                int cur = b, guard = fn->block_count;
                while (cur >= 0 && guard-- > 0) {
                    if (cur == target) { is_backedge = 1; break; }
                    if (idom[cur] == cur) break;
                    cur = idom[cur];
                }
            }
        }
        if (is_backedge) {
            if (reachable_backedges) (*reachable_backedges)++;
            if (ast_unbounded_loops > 0) {
                rep->unbounded_loops++;
                if (!rep->first_violation[0]) {
                    snprintf(rep->first_violation, sizeof(rep->first_violation),
                             "Unbounded loop remaining in @realtime function '%.63s'",
                             fn->name ? fn->name : "<anon>");
                }
            }
        }

        int64_t bb_ops = 0;
        for (int k = 0; k < bb->inst_count; k++) {
            const MIRInst *in = &bb->insts[k];
            bb_ops += MirOpWeight(in->op);
            if (in->op == MIR_ARRAY_INIT || in->op == MIR_STRUCT_INIT ||
                in->op == MIR_CLOSURE || in->op == MIR_SPAWN ||
                in->op == MIR_AWAIT || in->op == MIR_THROW) {
                rep->alloc_violations++;
                if (!rep->first_violation[0]) {
                    snprintf(rep->first_violation, sizeof(rep->first_violation),
                             "Heap/async allocation op %s forbidden in @realtime",
                             MIROpName(in->op));
                }
            } else if (in->op == MIR_CALL_INDIRECT) {
                rep->alloc_violations++;
                if (!rep->first_violation[0]) {
                    snprintf(rep->first_violation, sizeof(rep->first_violation),
                             "Indirect dynamic function call forbidden in @realtime");
                }
            } else if (in->op == MIR_CALL && in->sval) {
                if (IsAllocatingStdlibFn(in->sval)) {
                    rep->alloc_violations++;
                    if (!rep->first_violation[0]) {
                        snprintf(rep->first_violation, sizeof(rep->first_violation),
                                 "Allocating call '%.63s' forbidden in @realtime", in->sval);
                    }
                } else {
                    int callee_idx = FindMirFunc(m, in->sval);
                    if (callee_idx >= 0) {
                        bb_ops += AnalyzeMirFuncWcet(m, callee_idx, visit_state, memo_ops,
                                                     reachable_backedges, ast_unbounded_loops,
                                                     ast_loop_bound, rep);
                    } else if (!IsSafeLeafBuiltin(in->sval)) {
                        rep->alloc_violations++;
                        if (!rep->first_violation[0]) {
                            snprintf(rep->first_violation, sizeof(rep->first_violation),
                                     "External unverified call '%.63s' forbidden in @realtime", in->sval);
                        }
                    }
                }
            }
        }
        int64_t mult = ((is_backedge || bb->pred_count > 1) && ast_loop_bound > 1) ? ast_loop_bound : 1;
        total_ops += bb_ops * mult;
    }

    free(idom);
    visit_state[fidx] = 2;
    memo_ops[fidx] = total_ops;
    return total_ops;
}

static int WcetVerifyAstInternal(Node *program_ast, const char *fn_name,
                                 int64_t max_ops_budget, AksWcetReport *report_out) {
    AksWcetReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.budget_ops = max_ops_budget;
    if (fn_name) snprintf(rep.fn_name, sizeof(rep.fn_name), "%.63s", fn_name);
    if (!program_ast || !fn_name || !fn_name[0]) {
        snprintf(rep.first_violation, sizeof(rep.first_violation), "Invalid AST to WcetVerify");
        if (report_out) *report_out = rep;
        return 0;
    }

    int ast_allocs = 0, ast_unbounded = 0;
    int64_t ast_loop_bound = 1;
    CheckAstAllocationsAndBoundsRec(program_ast, fn_name, 1, &ast_allocs, &ast_loop_bound, &ast_unbounded);
    rep.alloc_violations += ast_allocs;
    if (ast_allocs > 0) {
        snprintf(rep.first_violation, sizeof(rep.first_violation),
                 "Heap literal/closure/spawn allocation inside @realtime function");
    }

    MIRModule *m = MIRLowerProgram(program_ast, NULL);
    if (!m) {
        snprintf(rep.first_violation, sizeof(rep.first_violation), "MIR lowering failed");
        if (report_out) *report_out = rep;
        return 0;
    }

    MIRRunStandardPasses(m);
    MIRTelescopeStats tstat;
    memset(&tstat, 0, sizeof(tstat));
    MIRLoopTelescope(m, &tstat);
    rep.telescoped_loops = tstat.loops_telescoped;

    int fidx = FindMirFunc(m, fn_name);
    if (fidx < 0) {
        MIRFreeModule(m);
        snprintf(rep.first_violation, sizeof(rep.first_violation),
                 "Function '%.63s' not found in MIR", fn_name);
        if (report_out) *report_out = rep;
        return 0;
    }

    int reachable_backedges = 0;
    size_t nf = (size_t)(m->func_count > 0 ? m->func_count : 1);
    uint8_t *visit = (uint8_t *)calloc(nf, 1);
    int64_t *memo_ops = (int64_t *)calloc(nf, sizeof(int64_t));
    if (visit && memo_ops) {
        rep.worst_case_ops = AnalyzeMirFuncWcet(m, fidx, visit, memo_ops, &reachable_backedges,
                                                ast_unbounded, ast_loop_bound, &rep);
    }
    free(visit);
    free(memo_ops);

    if (reachable_backedges == 0) rep.unbounded_loops = 0;

    MIRFreeModule(m);

    rep.zero_alloc = (rep.alloc_violations == 0) ? 1 : 0;
    rep.acyclic_calls = (rep.has_recursion == 0) ? 1 : 0;
    rep.bounded_loops = (rep.unbounded_loops == 0) ? 1 : 0;

    int within_budget = (max_ops_budget <= 0 || rep.worst_case_ops <= max_ops_budget);
    if (!within_budget && !rep.first_violation[0]) {
        snprintf(rep.first_violation, sizeof(rep.first_violation),
                 "WCET %lld ops exceeds budget %lld",
                 (long long)rep.worst_case_ops, (long long)max_ops_budget);
    }

    rep.verified_realtime =
        rep.zero_alloc && rep.acyclic_calls && rep.bounded_loops && within_budget;

    if (report_out) *report_out = rep;
    return rep.verified_realtime;
}

int AksWcetVerifyAstNode(const struct Node *fn_decl, int64_t max_ops_budget,
                         AksWcetReport *report_out) {
    if (!fn_decl || fn_decl->type != NFNDECL || !fn_decl->fn.name) return 0;
    Node wrap;
    memset(&wrap, 0, sizeof(wrap));
    Node *arr[1] = { (Node *)fn_decl };
    wrap.type = NPROGRAM;
    wrap.line = fn_decl->line;
    wrap.block.stmts = arr;
    wrap.block.count = 1;
    return WcetVerifyAstInternal(&wrap, fn_decl->fn.name, max_ops_budget, report_out);
}

int AksWcetVerifyFunction(const char *src, const char *fn_name,
                          int64_t max_ops_budget, AksWcetReport *report_out) {
    AksWcetReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.budget_ops = max_ops_budget;
    if (fn_name) snprintf(rep.fn_name, sizeof(rep.fn_name), "%.63s", fn_name);
    if (!src || !src[0] || !fn_name || !fn_name[0]) {
        snprintf(rep.first_violation, sizeof(rep.first_violation), "Invalid input to WcetVerifyFn");
        if (report_out) *report_out = rep;
        return 0;
    }

    int had_err = 0;
    Node *ast = Parse(src, &had_err);
    if (!ast || had_err) {
        if (ast) NodeFree(ast);
        snprintf(rep.first_violation, sizeof(rep.first_violation), "Parse error in WcetVerifyFn");
        if (report_out) *report_out = rep;
        return 0;
    }

    int ok = WcetVerifyAstInternal(ast, fn_name, max_ops_budget, report_out);
    NodeFree(ast);
    return ok;
}
