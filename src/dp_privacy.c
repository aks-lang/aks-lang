// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "dp_privacy.h"
#include "parser.h"
#include "ast.h"
#include "crypto_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DP_VARS 128

typedef struct {
    char   name[64];
    int    is_sensitive;
    int    is_clamped;
    int    is_noised;
    double sensitivity;
} DpVarEntry;

typedef struct {
    DpVarEntry vars[MAX_DP_VARS];
    int        var_count;
    int        clamps_verified;
    int        leak_count;
    int        first_leak_line;
    char       first_leak_reason[128];
    double     max_sensitivity;
} DpAnalyzeCtx;

static DpVarEntry *DpFindOrAdd(DpAnalyzeCtx *ctx, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < ctx->var_count; i++) {
        if (strcmp(ctx->vars[i].name, name) == 0) return &ctx->vars[i];
    }
    if (ctx->var_count >= MAX_DP_VARS) return NULL;
    DpVarEntry *e = &ctx->vars[ctx->var_count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", name);
    return e;
}

static int DpIsPrivName(const char *s) {
    if (!s) return 0;
    return (strncmp(s, "priv_", 5) == 0 || strncmp(s, "private_", 8) == 0 ||
            strcmp(s, "secret_dataset") == 0);
}

static int EvalConstNum(const Node *n, double *out) {
    if (!n) return 0;
    if (n->type == NINT) { *out = (double)n->ival; return 1; }
    if (n->type == NFLOAT) { *out = n->fval; return 1; }
    if (n->type == NUNOP && strcmp(n->unop.op, "-") == 0 && EvalConstNum(n->unop.operand, out)) {
        *out = -(*out); return 1;
    }
    return 0;
}

typedef struct {
    int    sensitive;
    int    clamped;
    int    noised;
    double sensitivity;
} DpExprInfo;

static DpExprInfo AnalyzeDpExpr(DpAnalyzeCtx *ctx, const Node *n) {
    DpExprInfo res = {0, 0, 0, 0.0};
    if (!n) return res;
    switch (n->type) {
        case NIDENT: {
            if (DpIsPrivName(n->sval)) {
                res.sensitive = 1;
                res.sensitivity = 1e12; /* Unbounded unless clamped or counted */
            } else {
                for (int i = 0; i < ctx->var_count; i++) {
                    if (strcmp(ctx->vars[i].name, n->sval) == 0) {
                        res.sensitive = ctx->vars[i].is_sensitive;
                        res.clamped = ctx->vars[i].is_clamped;
                        res.noised = ctx->vars[i].is_noised;
                        res.sensitivity = ctx->vars[i].sensitivity;
                        break;
                    }
                }
            }
            return res;
        }
        case NBINOP: {
            DpExprInfo l = AnalyzeDpExpr(ctx, n->binop.left);
            DpExprInfo r = AnalyzeDpExpr(ctx, n->binop.right);
            res.sensitive = (l.sensitive || r.sensitive) && !(l.noised || r.noised);
            if (!res.sensitive) return res;
            res.clamped = (!l.sensitive || l.clamped) && (!r.sensitive || r.clamped);
            if (strcmp(n->binop.op, "+") == 0 || strcmp(n->binop.op, "-") == 0) {
                res.sensitivity = l.sensitivity + r.sensitivity;
            } else if (strcmp(n->binop.op, "*") == 0) {
                double c = 0.0;
                if (!r.sensitive && EvalConstNum(n->binop.right, &c)) {
                    res.sensitivity = l.sensitivity * fabs(c);
                } else if (!l.sensitive && EvalConstNum(n->binop.left, &c)) {
                    res.sensitivity = r.sensitivity * fabs(c);
                } else {
                    /* Multiplying two private rows breaks finite L1 bound without clamp */
                    res.clamped = 0;
                    res.sensitivity = 1e12;
                }
            } else {
                res.sensitivity = l.sensitivity + r.sensitivity;
            }
            return res;
        }
        case NCALL: {
            const char *cname = (n->call.callee && n->call.callee->type == NIDENT)
                                ? n->call.callee->sval : "";
            if (strcmp(cname, "DpClamp") == 0 && n->call.argc >= 3) {
                DpExprInfo inner = AnalyzeDpExpr(ctx, n->call.args[0]);
                double lo = 0.0, hi = 0.0;
                if (EvalConstNum(n->call.args[1], &lo) && EvalConstNum(n->call.args[2], &hi)) {
                    ctx->clamps_verified++;
                    res.sensitive = inner.sensitive;
                    res.clamped = 1;
                    res.sensitivity = fabs(hi - lo);
                    if (res.sensitivity > ctx->max_sensitivity) ctx->max_sensitivity = res.sensitivity;
                }
                return res;
            }
            if ((strcmp(cname, "DpReleaseLaplace") == 0 || strcmp(cname, "DpPrivateMean") == 0 ||
                 strcmp(cname, "DpPrivateCount") == 0) && n->call.argc >= 1) {
                for (int i = 0; i < n->call.argc; i++) AnalyzeDpExpr(ctx, n->call.args[i]);
                res.sensitive = 0;
                res.clamped = 1;
                res.noised = 1;
                res.sensitivity = 0.0;
                return res;
            }
            if (strcmp(cname, "print") == 0 || strcmp(cname, "println") == 0) {
                for (int i = 0; i < n->call.argc; i++) {
                    DpExprInfo ai = AnalyzeDpExpr(ctx, n->call.args[i]);
                    if (ai.sensitive && !ai.noised) {
                        ctx->leak_count++;
                        if (ctx->first_leak_line == 0) {
                            ctx->first_leak_line = n->line;
                            snprintf(ctx->first_leak_reason, sizeof(ctx->first_leak_reason),
                                     "Raw un-noised private data printed via %s()", cname);
                        }
                    }
                }
                return res;
            }
            for (int i = 0; i < n->call.argc; i++) {
                DpExprInfo ai = AnalyzeDpExpr(ctx, n->call.args[i]);
                if (ai.sensitive && !ai.noised) {
                    res.sensitive = 1;
                    res.clamped = res.clamped && ai.clamped;
                    if (ai.sensitivity > res.sensitivity) res.sensitivity = ai.sensitivity;
                }
            }
            return res;
        }
        default:
            return res;
    }
}

static void AnalyzeDpStmt(DpAnalyzeCtx *ctx, const Node *n) {
    if (!n) return;
    switch (n->type) {
        case NPROGRAM:
        case NBLOCK:
            for (int i = 0; i < n->block.count; i++) AnalyzeDpStmt(ctx, n->block.stmts[i]);
            break;
        case NFNDECL:
            for (int i = 0; i < n->fn.pc; i++) {
                if (DpIsPrivName(n->fn.pnames[i])) {
                    DpVarEntry *e = DpFindOrAdd(ctx, n->fn.pnames[i]);
                    if (e) { e->is_sensitive = 1; e->is_clamped = 0; e->sensitivity = 1e12; }
                }
            }
            AnalyzeDpStmt(ctx, n->fn.body);
            break;
        case NVARDECL:
        case NCONSTDECL: {
            DpExprInfo rhs = AnalyzeDpExpr(ctx, n->decl.init);
            DpVarEntry *e = DpFindOrAdd(ctx, n->decl.name);
            if (e) {
                e->is_sensitive = rhs.sensitive || DpIsPrivName(n->decl.name);
                e->is_clamped = rhs.clamped;
                e->is_noised = rhs.noised;
                e->sensitivity = rhs.sensitivity;
                if (e->is_sensitive && !e->is_clamped && !e->is_noised && e->sensitivity <= 0.0) {
                    e->sensitivity = 1e12;
                }
            }
            break;
        }
        case NASSIGN:
            if (n->assign.target && n->assign.target->type == NIDENT) {
                DpExprInfo rhs = AnalyzeDpExpr(ctx, n->assign.value);
                DpVarEntry *e = DpFindOrAdd(ctx, n->assign.target->sval);
                if (e) {
                    e->is_sensitive = rhs.sensitive || e->is_sensitive;
                    e->is_clamped = rhs.clamped;
                    e->is_noised = rhs.noised;
                    e->sensitivity = rhs.sensitivity;
                }
            }
            break;
        case NRETURN:
            if (n->single.expr) {
                DpExprInfo ri = AnalyzeDpExpr(ctx, n->single.expr);
                if (ri.sensitive && !ri.noised) {
                    ctx->leak_count++;
                    if (ctx->first_leak_line == 0) {
                        ctx->first_leak_line = n->line;
                        snprintf(ctx->first_leak_reason, sizeof(ctx->first_leak_reason),
                                 "Un-noised sensitive value returned directly from function (violates epsilon-DP)");
                    }
                }
            }
            break;
        case NIF:
            AnalyzeDpExpr(ctx, n->ifn.cond);
            AnalyzeDpStmt(ctx, n->ifn.then);
            AnalyzeDpStmt(ctx, n->ifn.els);
            break;
        case NWHILE:
            AnalyzeDpExpr(ctx, n->whilen.cond);
            AnalyzeDpStmt(ctx, n->whilen.body);
            break;
        case NEXPRSTMT:
            AnalyzeDpExpr(ctx, n->single.expr);
            break;
        default:
            break;
    }
}

static int DpFinalizeReport(const DpAnalyzeCtx *ctx, AksDpAnalyzeReport *report_out) {
    AksDpAnalyzeReport rep;
    memset(&rep, 0, sizeof(rep));
    int priv_count = 0;
    for (int i = 0; i < ctx->var_count; i++) if (ctx->vars[i].is_sensitive) priv_count++;
    rep.private_vars_tracked = priv_count;
    rep.clamps_verified = ctx->clamps_verified;
    rep.leak_count = ctx->leak_count;
    rep.first_leak_line = ctx->first_leak_line;
    rep.inferred_sensitivity = ctx->max_sensitivity;
    snprintf(rep.first_leak_reason, sizeof(rep.first_leak_reason), "%s", ctx->first_leak_reason);
    rep.safe = (ctx->leak_count == 0) ? 1 : 0;
    snprintf(rep.summary, sizeof(rep.summary),
             "DP-Analyze: %s (priv_vars=%d, clamps=%d, max_L1=%.3f, leaks=%d)",
             rep.safe ? "VERIFIED" : "REJECTED", priv_count,
             ctx->clamps_verified, ctx->max_sensitivity, ctx->leak_count);
    if (report_out) *report_out = rep;
    return rep.safe;
}

int AksDpAnalyzeAstNode(const struct Node *n, AksDpAnalyzeReport *report_out) {
    DpAnalyzeCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    AnalyzeDpStmt(&ctx, (const Node *)n);
    return DpFinalizeReport(&ctx, report_out);
}

int AksDpAnalyzeProgram(const char *src, AksDpAnalyzeReport *report_out) {
    AksDpAnalyzeReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!src || !src[0]) {
        snprintf(rep.first_leak_reason, sizeof(rep.first_leak_reason), "Empty program");
        if (report_out) *report_out = rep;
        return 0;
    }
    int parse_err = 0;
    Node *ast = Parse(src, &parse_err);
    if (!ast || parse_err) {
        if (ast) NodeFree(ast);
        snprintf(rep.first_leak_reason, sizeof(rep.first_leak_reason), "Parse error");
        if (report_out) *report_out = rep;
        return 0;
    }

    int ok = AksDpAnalyzeAstNode(ast, report_out);
    NodeFree(ast);
    return ok;
}

static void BytesToHexDp(const uint8_t *b, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[(b[i] >> 4) & 0xF];
        out[i * 2 + 1] = hx[b[i] & 0xF];
    }
    out[n * 2] = '\0';
}

void AksDpLedgerInit(AksDpLedger *lg, double epsilon_max, double delta_max) {
    if (!lg) return;
    memset(lg, 0, sizeof(*lg));
    lg->epsilon_max = epsilon_max > 0.0 ? epsilon_max : 1.0;
    lg->delta_max = delta_max >= 0.0 ? delta_max : 1e-6;
    Blake2b((const uint8_t *)"AKSDP01", 7, lg->ledger_hash, 32);
}

static double SampleLaplaceNoise(double b_scale) {
    if (b_scale <= 0.0) return 0.0;
    uint64_t r64 = 0;
    AksCryptoRandomBytes((uint8_t *)&r64, sizeof(r64));
    /* Uniform U in (-0.5, 0.5) strictly away from +-0.5 */
    double u01 = ((double)(r64 >> 11) + 0.5) / 9007199254740992.0; /* (0, 1) */
    double u = u01 - 0.5;
    double abs_2u = 2.0 * fabs(u);
    if (abs_2u >= 1.0 - 1e-15) abs_2u = 1.0 - 1e-15;
    double sgn = (u < 0.0) ? -1.0 : 1.0;
    return -b_scale * sgn * log(1.0 - abs_2u);
}

int AksDpReleaseLaplace(AksDpLedger *lg, double raw_value, double l1_sensitivity,
                        double epsilon_cost, AksDpReleaseReport *report_out) {
    AksDpReleaseReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.raw_value = raw_value;
    rep.epsilon_cost = epsilon_cost;
    if (!lg || epsilon_cost <= 0.0 || l1_sensitivity < 0.0) {
        if (report_out) *report_out = rep;
        return 0;
    }

    if (lg->epsilon_spent + epsilon_cost > lg->epsilon_max + 1e-12) {
        lg->queries_blocked++;
        rep.allowed = 0;
        rep.budget_exhausted = 1;
        rep.remaining_epsilon = lg->epsilon_max - lg->epsilon_spent;
        if (rep.remaining_epsilon < 0.0) rep.remaining_epsilon = 0.0;
        BytesToHexDp(lg->ledger_hash, 32, rep.ledger_hash_hex);
        if (report_out) *report_out = rep;
        return 0;
    }

    double b = l1_sensitivity / epsilon_cost;
    double noise = SampleLaplaceNoise(b);
    lg->epsilon_spent += epsilon_cost;
    lg->queries_executed++;

    uint8_t entry[32 + 24];
    memcpy(entry, lg->ledger_hash, 32);
    memcpy(entry + 32, &epsilon_cost, 8);
    memcpy(entry + 40, &l1_sensitivity, 8);
    memcpy(entry + 48, &lg->queries_executed, sizeof(int));
    Blake2b(entry, 48 + sizeof(int), lg->ledger_hash, 32);

    rep.allowed = 1;
    rep.budget_exhausted = 0;
    rep.noise_scale_b = b;
    rep.noisy_value = raw_value + noise;
    rep.remaining_epsilon = lg->epsilon_max - lg->epsilon_spent;
    if (rep.remaining_epsilon < 0.0) rep.remaining_epsilon = 0.0;
    BytesToHexDp(lg->ledger_hash, 32, rep.ledger_hash_hex);

    if (report_out) *report_out = rep;
    return 1;
}
