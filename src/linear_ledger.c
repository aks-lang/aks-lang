// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "linear_ledger.h"
#include "ast.h"
#include "parser.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    LIN_EMPTY = 0,
    LIN_OWNED = 1,
    LIN_CONSUMED = 2
} LinVarState;

typedef struct {
    char name[64];
    LinVarState state;
    int is_linear;
    int line;
} LinVarSlot;

#define MAX_LIN_VARS 64
typedef struct {
    LinVarSlot vars[MAX_LIN_VARS];
    int count;
    int returned;
} LinEnv;

static void RecordAssetViolation(AksAssetVerifyReport *rep, int line, const char *msg) {
    rep->violations++;
    if (rep->violations == 1) {
        rep->line = line;
        snprintf(rep->reason, sizeof(rep->reason), "%s", msg ? msg : "linear asset violation");
    }
}

static LinVarSlot *EnvFind(LinEnv *env, const char *name) {
    if (!env || !name) return NULL;
    for (int i = env->count - 1; i >= 0; i--) {
        if (strcmp(env->vars[i].name, name) == 0) return &env->vars[i];
    }
    return NULL;
}

static LinVarSlot *EnvBind(LinEnv *env, const char *name, int is_linear, LinVarState st, int line) {
    LinVarSlot *ex = EnvFind(env, name);
    if (ex) {
        ex->is_linear = is_linear;
        ex->state = st;
        ex->line = line;
        return ex;
    }
    if (env->count >= MAX_LIN_VARS) return NULL;
    LinVarSlot *s = &env->vars[env->count++];
    snprintf(s->name, sizeof(s->name), "%s", name);
    s->is_linear = is_linear;
    s->state = st;
    s->line = line;
    return s;
}

static int IsCalleeName(const Node *call, const char *target) {
    if (!call || call->type != NCALL || !call->call.callee) return 0;
    const Node *fn = call->call.callee;
    if (fn->type == NIDENT && fn->sval) return strcmp(fn->sval, target) == 0;
    return 0;
}

static int ExprProducesLinearAsset(const Node *n) {
    if (!n) return 0;
    return IsCalleeName(n, "AssetMint") ||
           IsCalleeName(n, "AssetSplit") ||
           IsCalleeName(n, "AssetMerge");
}

static void WalkExprLinear(const Node *n, LinEnv *env, AksAssetVerifyReport *rep, int consume_ident);

static void ConsumeLinearArg(const Node *arg, LinEnv *env, AksAssetVerifyReport *rep) {
    if (!arg) return;
    if (arg->type == NIDENT && arg->sval) {
        LinVarSlot *s = EnvFind(env, arg->sval);
        if (!s || !s->is_linear) return;
        if (s->state == LIN_CONSUMED) {
            char msg[192];
            snprintf(msg, sizeof(msg), "Linear asset violation: double-spend / use-after-move of '%.64s'", arg->sval);
            RecordAssetViolation(rep, arg->line, msg);
        } else if (s->state == LIN_OWNED) {
            s->state = LIN_CONSUMED;
            rep->transfers_verified++;
        }
    } else {
        WalkExprLinear(arg, env, rep, 1);
    }
}

static void WalkExprLinear(const Node *n, LinEnv *env, AksAssetVerifyReport *rep, int consume_ident) {
    if (!n) return;
    switch (n->type) {
        case NIDENT:
            if (n->sval) {
                LinVarSlot *s = EnvFind(env, n->sval);
                if (s && s->is_linear) {
                    if (s->state == LIN_CONSUMED) {
                        char msg[192];
                        snprintf(msg, sizeof(msg), "Linear asset violation: use-after-move of '%.64s'", n->sval);
                        RecordAssetViolation(rep, n->line, msg);
                    } else if (consume_ident && s->state == LIN_OWNED) {
                        s->state = LIN_CONSUMED;
                        rep->transfers_verified++;
                    }
                }
            }
            break;
        case NCALL:
            if (IsCalleeName(n, "AssetTransfer")) {
                if (n->call.argc >= 1) ConsumeLinearArg(n->call.args[0], env, rep);
                for (int i = 1; i < n->call.argc; i++) WalkExprLinear(n->call.args[i], env, rep, 0);
            } else if (IsCalleeName(n, "AssetBurn")) {
                if (n->call.argc >= 1) ConsumeLinearArg(n->call.args[0], env, rep);
            } else if (IsCalleeName(n, "AssetMerge")) {
                for (int i = 0; i < n->call.argc; i++) ConsumeLinearArg(n->call.args[i], env, rep);
            } else if (IsCalleeName(n, "AssetSplit")) {
                if (n->call.argc >= 1) ConsumeLinearArg(n->call.args[0], env, rep);
                for (int i = 1; i < n->call.argc; i++) WalkExprLinear(n->call.args[i], env, rep, 0);
            } else {
                for (int i = 0; i < n->call.argc; i++) WalkExprLinear(n->call.args[i], env, rep, 0);
            }
            break;
        case NBINOP:
            WalkExprLinear(n->binop.left, env, rep, 0);
            WalkExprLinear(n->binop.right, env, rep, 0);
            break;
        case NUNOP:
            WalkExprLinear(n->unop.operand, env, rep, 0);
            break;
        default:
            break;
    }
}

static void CheckNoUnconsumedAssets(const LinEnv *env, AksAssetVerifyReport *rep, int line) {
    for (int i = 0; i < env->count; i++) {
        if (env->vars[i].is_linear && env->vars[i].state == LIN_OWNED) {
            char msg[192];
            snprintf(msg, sizeof(msg), "Linear asset violation: asset '%.64s' dropped without transfer, burn, or return",
                     env->vars[i].name);
            RecordAssetViolation(rep, line > 0 ? line : env->vars[i].line, msg);
        }
    }
}

static void WalkStmtLinear(const Node *n, LinEnv *env, AksAssetVerifyReport *rep);

static void WalkStmtLinear(const Node *n, LinEnv *env, AksAssetVerifyReport *rep) {
    if (!n || env->returned) return;
    switch (n->type) {
        case NPROGRAM:
        case NBLOCK:
            for (int i = 0; i < n->block.count; i++) {
                WalkStmtLinear(n->block.stmts[i], env, rep);
            }
            break;
        case NVARDECL:
        case NCONSTDECL: {
            const char *vname = n->decl.name;
            Node *init = n->decl.init;
            int init_lin = ExprProducesLinearAsset(init);
            if (!init_lin && init && init->type == NIDENT && init->sval) {
                LinVarSlot *src = EnvFind(env, init->sval);
                if (src && src->is_linear) init_lin = 1;
            }
            WalkExprLinear(init, env, rep, init_lin);
            if (vname) {
                LinVarSlot *existing = EnvFind(env, vname);
                if (existing && existing->is_linear && existing->state == LIN_OWNED) {
                    char msg[192];
                    snprintf(msg, sizeof(msg), "Linear asset violation: shadowed live asset '%.64s' before consumption", vname);
                    RecordAssetViolation(rep, n->line, msg);
                }
                if (init_lin) {
                    rep->linear_assets_tracked++;
                    EnvBind(env, vname, 1, LIN_OWNED, n->line);
                } else {
                    EnvBind(env, vname, 0, LIN_EMPTY, n->line);
                }
            }
            break;
        }
        case NASSIGN: {
            const char *vname = (n->assign.target && n->assign.target->type == NIDENT) ? n->assign.target->sval : NULL;
            Node *val = n->assign.value;
            int val_lin = ExprProducesLinearAsset(val);
            if (!val_lin && val && val->type == NIDENT && val->sval) {
                LinVarSlot *src = EnvFind(env, val->sval);
                if (src && src->is_linear) val_lin = 1;
            }
            WalkExprLinear(val, env, rep, val_lin);
            if (vname) {
                LinVarSlot *dst = EnvFind(env, vname);
                if (dst && dst->is_linear && dst->state == LIN_OWNED) {
                    char msg[192];
                    snprintf(msg, sizeof(msg), "Linear asset violation: overwriting unconsumed asset '%.64s'", vname);
                    RecordAssetViolation(rep, n->line, msg);
                }
                if (val_lin) {
                    rep->linear_assets_tracked++;
                    EnvBind(env, vname, 1, LIN_OWNED, n->line);
                } else if (dst) {
                    dst->is_linear = 0; dst->state = LIN_EMPTY;
                }
            }
            break;
        }
        case NEXPRSTMT:
            WalkExprLinear(n->single.expr, env, rep, 0);
            break;
        case NRETURN:
            if (n->single.expr) {
                WalkExprLinear(n->single.expr, env, rep, 1);
            }
            CheckNoUnconsumedAssets(env, rep, n->line);
            env->returned = 1;
            break;
        case NIF: {
            WalkExprLinear(n->ifn.cond, env, rep, 0);
            LinEnv t_env = *env;
            LinEnv e_env = *env;
            WalkStmtLinear(n->ifn.then, &t_env, rep);
            if (n->ifn.els) WalkStmtLinear(n->ifn.els, &e_env, rep);
            if (!t_env.returned && !e_env.returned) {
                for (int i = 0; i < env->count; i++) {
                    if (!env->vars[i].is_linear) continue;
                    LinVarSlot *ts = EnvFind(&t_env, env->vars[i].name);
                    LinVarSlot *es = EnvFind(&e_env, env->vars[i].name);
                    if (ts && es && ts->state != es->state) {
                        char msg[192];
                        snprintf(msg, sizeof(msg), "Linear asset violation: asymmetric branch conservation for '%.64s'", env->vars[i].name);
                        RecordAssetViolation(rep, n->line, msg);
                    }
                    if (ts) env->vars[i].state = ts->state;
                }
            } else if (t_env.returned && !e_env.returned) {
                *env = e_env;
            } else if (!t_env.returned && e_env.returned) {
                *env = t_env;
            } else {
                env->returned = 1;
            }
            break;
        }
        case NWHILE:
        case NFOR:
        case NFORIN: {
            LinEnv loop_before = *env;
            WalkStmtLinear(n->type == NWHILE ? n->whilen.body : (n->type == NFOR ? n->forn.body : n->forin.body), env, rep);
            for (int i = 0; i < loop_before.count; i++) {
                const LinVarSlot *lv = EnvFind(env, loop_before.vars[i].name);
                if (lv && loop_before.vars[i].state == LIN_OWNED && lv->state != LIN_OWNED) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "Linear asset violation: loop may double-consume '%.64s'", loop_before.vars[i].name);
                    RecordAssetViolation(rep, n->line, msg);
                }
            }
            break;
        }
        case NTRYCATCH:
            WalkStmtLinear(n->trycatch.tryblock, env, rep);
            WalkStmtLinear(n->trycatch.catchblock, env, rep);
            WalkStmtLinear(n->trycatch.finallyblock, env, rep);
            break;
        case NFNDECL: {
            LinEnv fn_env;
            memset(&fn_env, 0, sizeof(fn_env));
            WalkStmtLinear(n->fn.body, &fn_env, rep);
            if (!fn_env.returned) {
                CheckNoUnconsumedAssets(&fn_env, rep, n->line);
            }
            break;
        }
        default:
            break;
    }
}

int AksMirVerifyAssetConservation(const char *src, AksAssetVerifyReport *report_out) {
    AksAssetVerifyReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!src || !src[0]) {
        snprintf(rep.reason, sizeof(rep.reason), "empty source");
        if (report_out) *report_out = rep;
        return 0;
    }
    int perr = 0;
    Node *prog = Parse(src, &perr);
    if (perr || !prog) {
        if (prog) NodeFree(prog);
        snprintf(rep.reason, sizeof(rep.reason), "parse error");
        if (report_out) *report_out = rep;
        return 0;
    }
    LinEnv top_env;
    memset(&top_env, 0, sizeof(top_env));
    WalkStmtLinear(prog, &top_env, &rep);
    if (!top_env.returned) CheckNoUnconsumedAssets(&top_env, &rep, 0);
    NodeFree(prog);
    rep.valid = (rep.violations == 0) ? 1 : 0;
    if (report_out) *report_out = rep;
    return rep.valid;
}

typedef struct {
    char name[64];
    int64_t balance;
} LedgerAcct;

struct AksLedger {
    LedgerAcct accts[128];
    int acct_count;
    int64_t minted_sum;
    int64_t burned_sum;
    uint64_t tx_count;
    uint8_t chain_hash[32];
};

static int SafeAddI64(int64_t a, int64_t b, int64_t *out) {
    if (b > 0 && a > INT64_MAX - b) return 0;
    if (b < 0 && a < INT64_MIN - b) return 0;
    *out = a + b;
    return 1;
}

static int FindOrCreateAcct(AksLedger *lg, const char *name, int create) {
    if (!lg || !name || !name[0]) return -1;
    for (int i = 0; i < lg->acct_count; i++) {
        if (strcmp(lg->accts[i].name, name) == 0) return i;
    }
    if (!create || lg->acct_count >= 128) return -1;
    int idx = lg->acct_count++;
    snprintf(lg->accts[idx].name, sizeof(lg->accts[idx].name), "%s", name);
    lg->accts[idx].balance = 0;
    return idx;
}

static void AdvanceChainHash(AksLedger *lg, const char *op, const char *a, const char *b, int64_t amt) {
    uint8_t msg[32 + 16 + 64 + 64 + 16];
    memset(msg, 0, sizeof(msg));
    memcpy(msg, lg->chain_hash, 32);
    snprintf((char *)(msg + 32), 16, "%s", op);
    snprintf((char *)(msg + 48), 64, "%s", a ? a : "");
    snprintf((char *)(msg + 112), 64, "%s", b ? b : "");
    memcpy(msg + 176, &amt, 8);
    memcpy(msg + 184, &lg->tx_count, 8);
    Blake2b(msg, sizeof(msg), lg->chain_hash, 32);
}

static void FillLedgerReport(const AksLedger *lg, int ok, const char *err, AksLedgerReport *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->ok = ok;
    if (lg) {
        int64_t sum = 0;
        for (int i = 0; i < lg->acct_count; i++) sum += lg->accts[i].balance;
        out->total_supply = sum;
        out->minted_sum = lg->minted_sum;
        out->burned_sum = lg->burned_sum;
        out->tx_count = lg->tx_count;
        static const char hx[] = "0123456789abcdef";
        for (int i = 0; i < 32; i++) {
            out->state_hash_hex[i * 2] = hx[(lg->chain_hash[i] >> 4) & 0xF];
            out->state_hash_hex[i * 2 + 1] = hx[lg->chain_hash[i] & 0xF];
        }
        out->state_hash_hex[64] = '\0';
    }
    if (err) snprintf(out->error_msg, sizeof(out->error_msg), "%s", err);
}

AksLedger *AksLedgerCreate(void) {
    AksLedger *lg = (AksLedger *)calloc(1, sizeof(AksLedger));
    if (lg) Blake2b("AKS-LEDGER-GENESIS", 18, lg->chain_hash, 32);
    return lg;
}

void AksLedgerFree(AksLedger *lg) {
    free(lg);
}

int AksLedgerMint(AksLedger *lg, const char *account, int64_t amount, AksLedgerReport *rep_out) {
    if (!lg || amount <= 0) {
        FillLedgerReport(lg, 0, "invalid mint amount", rep_out);
        return 0;
    }
    int idx = FindOrCreateAcct(lg, account, 1);
    int64_t nb = 0, nm = 0;
    if (idx < 0 || !SafeAddI64(lg->accts[idx].balance, amount, &nb) || !SafeAddI64(lg->minted_sum, amount, &nm)) {
        FillLedgerReport(lg, 0, "account limit or integer overflow", rep_out);
        return 0;
    }
    lg->accts[idx].balance = nb;
    lg->minted_sum = nm;
    lg->tx_count++;
    AdvanceChainHash(lg, "MINT", account, "", amount);
    FillLedgerReport(lg, 1, NULL, rep_out);
    return 1;
}

int AksLedgerTransfer(AksLedger *lg, const char *from_acct, const char *to_acct,
                      int64_t amount, AksLedgerReport *rep_out) {
    if (!lg || amount <= 0 || !from_acct || !to_acct || strcmp(from_acct, to_acct) == 0) {
        FillLedgerReport(lg, 0, "invalid transfer parameters", rep_out);
        return 0;
    }
    int fi = FindOrCreateAcct(lg, from_acct, 0);
    if (fi < 0 || lg->accts[fi].balance < amount) {
        FillLedgerReport(lg, 0, "insufficient funds", rep_out);
        return 0;
    }
    int ti = FindOrCreateAcct(lg, to_acct, 1);
    int64_t tb = 0;
    if (ti < 0 || !SafeAddI64(lg->accts[ti].balance, amount, &tb)) {
        FillLedgerReport(lg, 0, "destination overflow or table full", rep_out);
        return 0;
    }
    lg->accts[fi].balance -= amount;
    lg->accts[ti].balance = tb;
    lg->tx_count++;
    AdvanceChainHash(lg, "XFER", from_acct, to_acct, amount);
    FillLedgerReport(lg, 1, NULL, rep_out);
    return 1;
}

int AksLedgerBurn(AksLedger *lg, const char *account, int64_t amount, AksLedgerReport *rep_out) {
    if (!lg || amount <= 0) {
        FillLedgerReport(lg, 0, "invalid burn amount", rep_out);
        return 0;
    }
    int fi = FindOrCreateAcct(lg, account, 0);
    int64_t nb = 0;
    if (fi < 0 || lg->accts[fi].balance < amount || !SafeAddI64(lg->burned_sum, amount, &nb)) {
        FillLedgerReport(lg, 0, "insufficient funds or overflow", rep_out);
        return 0;
    }
    lg->accts[fi].balance -= amount;
    lg->burned_sum = nb;
    lg->tx_count++;
    AdvanceChainHash(lg, "BURN", account, "", amount);
    FillLedgerReport(lg, 1, NULL, rep_out);
    return 1;
}

int64_t AksLedgerBalance(const AksLedger *lg, const char *account) {
    if (!lg || !account) return 0;
    for (int i = 0; i < lg->acct_count; i++) {
        if (strcmp(lg->accts[i].name, account) == 0) return lg->accts[i].balance;
    }
    return 0;
}

int AksLedgerAudit(const AksLedger *lg, AksLedgerReport *rep_out) {
    if (!lg) {
        FillLedgerReport(NULL, 0, "null ledger", rep_out);
        return 0;
    }
    int64_t sum = 0;
    for (int i = 0; i < lg->acct_count; i++) {
        if (lg->accts[i].balance < 0 || !SafeAddI64(sum, lg->accts[i].balance, &sum)) {
            FillLedgerReport(lg, 0, "balance invariant broken", rep_out);
            return 0;
        }
    }
    int conserved = (sum == (lg->minted_sum - lg->burned_sum));
    FillLedgerReport(lg, conserved, conserved ? NULL : "conservation mismatch", rep_out);
    return conserved;
}
