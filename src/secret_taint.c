// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
/* clang-format off */
#include "value.h"
#include "aks_plat.h"
#include "secret_taint.h"
#include "crypto_internal.h"
/* clang-format on */
#include "ast.h"
#include "parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <limits.h>

/* 1. Static AST Taint & Side-Channel Verifier */

static int g_force_taint_alloc_fail = 0;

void AksSecretVerifySetFailAllocForTest(int enable) {
    g_force_taint_alloc_fail = enable ? 1 : 0;
}

typedef struct {
    char *name;
    const Node *fn_node;
    uint32_t param_sinks;
    uint32_t param_rets;
    int checked_epoch;
} FnTaintSummary;

typedef struct {
    char **names;
    int count;
    int capacity;
    int alloc_failed;
    FnTaintSummary *summaries;
    int sum_count;
    int sum_cap;
    int building_summaries;
    int taint_epoch;
} SecretFnSet;

typedef struct TaintScope {
    char **names;
    uint8_t *tainted;
    uint8_t *sink_alias;
    int count;
    int capacity;
    int alloc_failed;
    int is_secret_fn;
    int strict_names;
    const char *const *param_names;
    int param_count;
    const struct TaintScope *parent;
    SecretFnSet *secret_fns;
    AksSecretVerifyReport *rep;
} TaintScope;

static void RecordLeak(TaintScope *sc, int line, const char *sink, const char *var);

static void TaintScopeFree(TaintScope *sc) {
    if (!sc) return;
    if (sc->names) {
        for (int i = 0; i < sc->count; i++) {
            free(sc->names[i]);
        }
        free(sc->names);
    }
    free(sc->tainted);
    free(sc->sink_alias);
    sc->names = NULL;
    sc->tainted = NULL;
    sc->sink_alias = NULL;
    sc->count = 0;
    sc->capacity = 0;
}

static int TaintSet(TaintScope *sc, const char *name, int is_tainted, char *first_name_out, int line) {
    if (!sc || !name || !name[0]) return 1;
    if (first_name_out && is_tainted) snprintf(first_name_out, 64, "%.63s", name);
    for (int i = 0; i < sc->count; i++) {
        if (strcmp(sc->names[i], name) == 0) {
            if (is_tainted && !sc->tainted[i]) {
                if (sc->rep) sc->rep->secret_vars_tracked++;
                if (sc->secret_fns && !sc->secret_fns->building_summaries) sc->secret_fns->taint_epoch++;
            }
            sc->tainted[i] = (uint8_t)(is_tainted ? 1 : 0);
            return 1;
        }
    }
    if (g_force_taint_alloc_fail) {
        sc->alloc_failed = 1;
        RecordLeak(sc, line, "taint_tracker_oom", name);
        return 0;
    }
    if (sc->count >= sc->capacity) {
        int new_cap = (sc->capacity == 0) ? 64 : (sc->capacity <= INT_MAX / 2 ? sc->capacity * 2 : 0);
        if (new_cap <= sc->count) {
            sc->alloc_failed = 1;
            RecordLeak(sc, line, "taint_tracker_oom", name);
            return 0;
        }
        char **new_names = (char **)realloc(sc->names, (size_t)new_cap * sizeof(char *));
        if (!new_names) {
            sc->alloc_failed = 1;
            RecordLeak(sc, line, "taint_tracker_oom", name);
            return 0;
        }
        sc->names = new_names;
        uint8_t *new_tainted = (uint8_t *)realloc(sc->tainted, (size_t)new_cap * sizeof(uint8_t));
        if (!new_tainted) {
            sc->alloc_failed = 1;
            RecordLeak(sc, line, "taint_tracker_oom", name);
            return 0;
        }
        sc->tainted = new_tainted;
        uint8_t *new_sa = (uint8_t *)realloc(sc->sink_alias, (size_t)new_cap * sizeof(uint8_t));
        if (!new_sa) {
            sc->alloc_failed = 1;
            RecordLeak(sc, line, "taint_tracker_oom", name);
            return 0;
        }
        sc->sink_alias = new_sa;
        sc->capacity = new_cap;
    }
    size_t nlen = strlen(name);
    char *copy = (char *)malloc(nlen + 1);
    if (!copy) {
        sc->alloc_failed = 1;
        RecordLeak(sc, line, "taint_tracker_oom", name);
        return 0;
    }
    memcpy(copy, name, nlen + 1);
    sc->names[sc->count] = copy;
    sc->tainted[sc->count] = (uint8_t)(is_tainted ? 1 : 0);
    sc->sink_alias[sc->count] = 0;
    sc->count++;
    if (is_tainted) {
        if (sc->rep) sc->rep->secret_vars_tracked++;
        if (sc->secret_fns && !sc->secret_fns->building_summaries) sc->secret_fns->taint_epoch++;
    }
    return 1;
}

static int TaintLookup(const TaintScope *sc, const char *name) {
    if (!name) return 0;
    if (!sc) return 1; /* Fail closed */
    for (const TaintScope *cur = sc; cur; cur = cur->parent) {
        if (cur->alloc_failed) return 1; /* Fail closed on OOM */
        for (int i = cur->count - 1; i >= 0; i--) {
            if (strcmp(cur->names[i], name) == 0) return cur->tainted[i] != 0;
        }
    }
    if (sc->strict_names && (strncmp(name, "secret_", 7) == 0 || strcmp(name, "secret") == 0)) return 1;
    return 0;
}

static void TaintSetSinkAlias(TaintScope *sc, const char *name, int is_alias, int line) {
    if (!sc || !name || !name[0]) return;
    for (int i = 0; i < sc->count; i++) {
        if (strcmp(sc->names[i], name) == 0) {
            sc->sink_alias[i] = (uint8_t)(is_alias ? 1 : 0);
            return;
        }
    }
    if (!is_alias) return;
    if (TaintSet(sc, name, 0, NULL, line) && sc->count > 0) {
        sc->sink_alias[sc->count - 1] = 1;
    }
}

static int TaintIsSinkAlias(const TaintScope *sc, const char *name) {
    if (!sc || !name) return 0;
    for (const TaintScope *cur = sc; cur; cur = cur->parent) {
        for (int i = cur->count - 1; i >= 0; i--) {
            if (strcmp(cur->names[i], name) == 0)
                return cur->sink_alias && cur->sink_alias[i] != 0;
        }
    }
    return 0;
}

static int TaintIsParamName(const TaintScope *sc, const char *name) {
    if (!sc || !name) return 0;
    for (const TaintScope *cur = sc; cur; cur = cur->parent) {
        if (cur->param_names) {
            for (int i = 0; i < cur->param_count; i++) {
                if (cur->param_names[i] && strcmp(cur->param_names[i], name) == 0)
                    return 1;
            }
        }
    }
    return 0;
}

static void TaintScopeClone(TaintScope *dst, const TaintScope *src) {
    memset(dst, 0, sizeof(*dst));
    dst->parent = src->parent;
    dst->is_secret_fn = src->is_secret_fn;
    dst->strict_names = src->strict_names;
    dst->param_names = src->param_names;
    dst->param_count = src->param_count;
    dst->secret_fns = src->secret_fns;
    dst->rep = src->rep;
    for (int i = 0; i < src->count; i++) {
        TaintSet(dst, src->names[i], src->tainted[i], NULL, 0);
        if (src->sink_alias && src->sink_alias[i]) {
            TaintSetSinkAlias(dst, src->names[i], 1, 0);
        }
    }
}

static void TaintScopeMergeUnion(TaintScope *dst, const TaintScope *branch) {
    if (!dst || !branch) return;
    dst->alloc_failed |= branch->alloc_failed;
    for (int i = 0; i < branch->count; i++) {
        if (branch->tainted[i]) {
            TaintSet(dst, branch->names[i], 1, NULL, 0);
        }
    }
}

static const char *CalleeName(const Node *callee) {
    if (!callee) return NULL;
    if (callee->type == NIDENT) return callee->sval;
    if (callee->type == NMEMBER) return callee->member.field;
    return NULL;
}

static const char *RootIdentName(const Node *n) {
    while (n) {
        if (n->type == NIDENT) return n->sval;
        if (n->type == NMEMBER) n = n->member.obj;
        else if (n->type == NINDEX) n = n->index.arr;
        else break;
    }
    return NULL;
}

static int HasPrefix(const char *s, const char *p) {
    return s && p && strncmp(s, p, strlen(p)) == 0;
}

static int IsSanitizerFn(const char *fn) {
    if (!fn) return 0;
    return strcmp(fn, "SecretHash") == 0 ||
           strcmp(fn, "SecretVerifyEqual") == 0 ||
           strcmp(fn, "SecretMac") == 0 ||
           strcmp(fn, "SecretDestroy") == 0 ||
           strcmp(fn, "PolicySeal") == 0;
}

static void SecretFnAdd(SecretFnSet *set, const char *name) {
    if (!set || !name || !name[0] || set->alloc_failed) return;
    for (int i = 0; i < set->count; i++) {
        if (strcmp(set->names[i], name) == 0) return;
    }
    if (set->count >= set->capacity) {
        int ncap = set->capacity == 0 ? 16 : set->capacity * 2;
        char **nn = g_force_taint_alloc_fail ? NULL
                    : (char **)realloc(set->names, (size_t)ncap * sizeof(char *));
        if (!nn) { set->alloc_failed = 1; return; }
        set->names = nn;
        set->capacity = ncap;
    }
    size_t len = strlen(name) + 1;
    char *dup = g_force_taint_alloc_fail ? NULL : (char *)malloc(len);
    if (!dup) { set->alloc_failed = 1; return; }
    memcpy(dup, name, len);
    set->names[set->count++] = dup;
}

static int SecretFnHas(const SecretFnSet *set, const char *name) {
    if (!set || !name) return 0;
    for (int i = 0; i < set->count; i++) {
        if (strcmp(set->names[i], name) == 0) return 1;
    }
    return 0;
}

static void SecretFnFree(SecretFnSet *set) {
    if (!set) return;
    for (int i = 0; i < set->count; i++) free(set->names[i]);
    free(set->names);
    if (set->summaries) {
        for (int i = 0; i < set->sum_count; i++) free(set->summaries[i].name);
        free(set->summaries);
    }
    set->names = NULL;
    set->count = 0;
    set->capacity = 0;
    set->summaries = NULL;
    set->sum_count = 0;
    set->sum_cap = 0;
}

static FnTaintSummary *SecretFnFindSummary(SecretFnSet *set, const char *name) {
    if (!set || !name) return NULL;
    for (int i = 0; i < set->sum_count; i++) {
        if (set->summaries[i].name && strcmp(set->summaries[i].name, name) == 0)
            return &set->summaries[i];
    }
    return NULL;
}

static FnTaintSummary *SecretFnGetOrAddSummary(SecretFnSet *set, const char *name) {
    if (!set || !name || set->alloc_failed) return NULL;
    FnTaintSummary *ex = SecretFnFindSummary(set, name);
    if (ex) return ex;
    if (set->sum_count >= set->sum_cap) {
        int nc = set->sum_cap == 0 ? 16 : set->sum_cap * 2;
        FnTaintSummary *ns = g_force_taint_alloc_fail ? NULL
            : (FnTaintSummary *)realloc(set->summaries, (size_t)nc * sizeof(FnTaintSummary));
        if (!ns) { set->alloc_failed = 1; return NULL; }
        set->summaries = ns;
        set->sum_cap = nc;
    }
    size_t nlen = strlen(name) + 1;
    char *dup = g_force_taint_alloc_fail ? NULL : (char *)malloc(nlen);
    if (!dup) { set->alloc_failed = 1; return NULL; }
    memcpy(dup, name, nlen);
    FnTaintSummary *slot = &set->summaries[set->sum_count++];
    slot->name = dup;
    slot->fn_node = NULL;
    slot->param_sinks = 0;
    slot->param_rets = 0;
    slot->checked_epoch = -1;
    return slot;
}

static int IsSecretSourceFn(const TaintScope *sc, const char *fn) {
    if (!fn) return 0;
    if (strcmp(fn, "SecretBind") == 0 ||
        strcmp(fn, "SecretWrap") == 0 ||
        strcmp(fn, "SecretMint") == 0 ||
        strcmp(fn, "SecretUnseal") == 0) {
        return 1;
    }
    return sc && SecretFnHas(sc->secret_fns, fn);
}

static int IsValidDeclassifyCall(const Node *e) {
    if (!e || e->type != NCALL || e->call.argc != 2 || !e->call.args[1]) return 0;
    if (e->call.args[1]->type != NSTR || !e->call.args[1]->sval) return 0;
    for (const char *p = e->call.args[1]->sval; *p; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') return 1;
    }
    return 0;
}

static int StartsWithHttpsCI(const char *s) {
    if (!s) return 0;
    static const char p[] = "https://";
    for (size_t i = 0; i < 8; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != p[i]) return 0;
    }
    return 1;
}

static int IsValidAuthFetchCall(const Node *e, uint32_t tainted_mask) {
    if (!e || e->type != NCALL || (e->call.argc != 5 && e->call.argc != 6)) return 0;
    if ((tainted_mask & ~(1u << 2)) != 0) return 0;
    const Node *url = e->call.args[1];
    const Node *host = e->call.args[4];
    if (!host || host->type != NSTR || !host->sval || !host->sval[0]) return 0;
    for (const char *p = host->sval; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch <= 0x20 || ch == '@' || ch == '/' || ch == '?' || ch == '#' || ch == '\\') return 0;
    }
    if (url && url->type == NSTR && url->sval && !StartsWithHttpsCI(url->sval)) return 0;
    return 1;
}

static int IsSanitizedExpr(const Node *e) {
    if (!e || e->type != NCALL || !e->call.callee || e->call.callee->type != NIDENT) return 0;
    if (IsSanitizerFn(e->call.callee->sval)) return 1;
    if (strcmp(e->call.callee->sval, "SecretDeclassify") == 0)
        return IsValidDeclassifyCall(e);
    return 0;
}

static int IsForbiddenLeakSinkFn(const char *fn) {
    if (!fn) return 0;
    return strcmp(fn, "WriteFile") == 0 || strcmp(fn, "WriteFileAsync") == 0 ||
           strcmp(fn, "AppendFile") == 0 || strcmp(fn, "FsWrite") == 0 ||
           strcmp(fn, "SaveFile") == 0 || strcmp(fn, "WriteBytes") == 0 ||
           strcmp(fn, "FileSystemWriteText") == 0 ||
           strcmp(fn, "FileSystemAppendText") == 0 ||
           strcmp(fn, "FileWrite") == 0 || strcmp(fn, "FileWriteLine") == 0 ||
           strcmp(fn, "println") == 0 || strcmp(fn, "printf") == 0 ||
           strcmp(fn, "eprint") == 0 || strcmp(fn, "eprintln") == 0 ||
           strcmp(fn, "fprintf") == 0 || strcmp(fn, "DebugPrint") == 0 ||
           strcmp(fn, "NtfsAdsWriteC") == 0 || strcmp(fn, "LogInfo") == 0 ||
           strcmp(fn, "LogWarn") == 0 || strcmp(fn, "LogError") == 0 ||
           strcmp(fn, "LogFatal") == 0 ||
           strcmp(fn, "send") == 0 || strcmp(fn, "Send") == 0 ||
           strcmp(fn, "ActorSend") == 0 || strcmp(fn, "ChannelSend") == 0 ||
           strcmp(fn, "ChannelTrySend") == 0 || strcmp(fn, "NamedPipeCall") == 0 ||
           strcmp(fn, "SerialWrite") == 0 || strcmp(fn, "ShmWrite") == 0 ||
           strcmp(fn, "MMapWrite") == 0 || strcmp(fn, "DirectIoWrite") == 0 ||
           strcmp(fn, "ProcessWriteStdin") == 0 || strcmp(fn, "ProcessRunC") == 0 ||
           strcmp(fn, "SetEnv") == 0 || strcmp(fn, "ClipboardSet") == 0 ||
           strcmp(fn, "OsClipboardSetC") == 0 || strcmp(fn, "EtwEmitC") == 0 ||
           strcmp(fn, "SmtpSendC") == 0 || strcmp(fn, "HttpFetch") == 0 ||
           HasPrefix(fn, "SocketSend") || HasPrefix(fn, "TcpSend") ||
           HasPrefix(fn, "UdpSend") || HasPrefix(fn, "UdpSocketSend") ||
           HasPrefix(fn, "TlsSend") || HasPrefix(fn, "HttpPost") ||
           HasPrefix(fn, "HttpGet") || HasPrefix(fn, "HttpRequest") ||
           HasPrefix(fn, "WinHttp") || HasPrefix(fn, "ProcessSpawn") ||
           HasPrefix(fn, "ProcessExec") || HasPrefix(fn, "EnvSet") ||
           strcmp(fn, "print") == 0 ||
           HasPrefix(fn, "FFICall") || HasPrefix(fn, "FfiCall") ||
           HasPrefix(fn, "FFILoad") || HasPrefix(fn, "FfiLoad") ||
           HasPrefix(fn, "FFISym") || HasPrefix(fn, "FfiSym") ||
           HasPrefix(fn, "FFIFree") || HasPrefix(fn, "FfiFree") ||
           strcmp(fn, "RawSyscall") == 0 || strcmp(fn, "Syscall") == 0 ||
           strcmp(fn, "InlineAsm") == 0;
}

static void RecordLeak(TaintScope *sc, int line, const char *sink, const char *var) {
    if (!sc || !sc->rep) return;
    sc->rep->leak_count++;
    if (sc->rep->first_leak_line == 0) {
        sc->rep->first_leak_line = line;
        snprintf(sc->rep->first_sink, sizeof(sc->rep->first_sink), "%.63s", sink ? sink : "unknown");
        snprintf(sc->rep->first_leak_var, sizeof(sc->rep->first_leak_var), "%.63s",
                 (var && var[0]) ? var : "secret_expr");
    }
}

static void CheckStmtTaint(const Node *n, TaintScope *sc);
static int CheckExprTaint(const Node *n, TaintScope *sc, char *culprit, size_t clen) {
    if (!n) return 0;
    sc->rep->flows_checked++;
    switch (n->type) {
    case NIDENT:
        if (TaintLookup(sc, n->sval)) {
            if (culprit && clen > 0) snprintf(culprit, clen, "%.63s", n->sval);
            return 1;
        }
        return 0;
    case NINT: case NFLOAT: case NBOOL: case NSTR: case NNULL:
        return 0;
    case NUNOP:
        return CheckExprTaint(n->unop.operand, sc, culprit, clen);
    case NBINOP: {
        char lc[64] = {0}, rc[64] = {0};
        int lt = CheckExprTaint(n->binop.left, sc, lc, sizeof(lc));
        int rt = CheckExprTaint(n->binop.right, sc, rc, sizeof(rc));
        if (lt && culprit && clen > 0) snprintf(culprit, clen, "%.63s", lc);
        else if (rt && culprit && clen > 0) snprintf(culprit, clen, "%.63s", rc);
        return lt || rt;
    }
    case NTERNARY: {
        char cc[64] = {0};
        if (CheckExprTaint(n->ternary.cond, sc, cc, sizeof(cc))) {
            RecordLeak(sc, n->line, "secret_branch", cc);
        }
        int tt = CheckExprTaint(n->ternary.tval, sc, culprit, clen);
        int ft = CheckExprTaint(n->ternary.fval, sc, culprit, clen);
        return tt || ft;
    }
    case NCALL: {
        const char *fname = CalleeName(n->call.callee);
        if (IsSecretSourceFn(sc, fname)) {
            if (culprit && clen > 0) snprintf(culprit, clen, "%.60s()", fname);
            return 1;
        }
        int any_arg_tainted = 0;
        uint32_t tainted_mask = 0;
        char ac[64] = {0};
        for (int i = 0; i < n->call.argc; i++) {
            char tmp[64] = {0};
            if (CheckExprTaint(n->call.args[i], sc, tmp, sizeof(tmp))) {
                any_arg_tainted = 1;
                if (i < 32) tainted_mask |= (1u << i);
                if (!ac[0]) snprintf(ac, sizeof(ac), "%.63s", tmp);
            }
        }
        if (fname && strcmp(fname, "SecretDeclassify") == 0) {
            if (!IsValidDeclassifyCall(n)) {
                RecordLeak(sc, n->line, "SecretDeclassify_invalid_reason", ac[0] ? ac : "reason");
                return 1;
            }
            return 0;
        }
        if (fname && strcmp(fname, "SecretAuthFetch") == 0) {
            if (!IsValidAuthFetchCall(n, tainted_mask)) {
                RecordLeak(sc, n->line, "SecretAuthFetch_invalid_scope", ac[0] ? ac : "scope");
                return 1;
            }
            return 0;
        }
        if (IsSanitizerFn(fname)) {
            return 0; /* Declassified via constant-time compare / hash / MAC */
        }
        if (any_arg_tainted && !fname) {
            RecordLeak(sc, n->line, "indirect_call", ac);
        } else if (any_arg_tainted && (IsForbiddenLeakSinkFn(fname) || TaintIsSinkAlias(sc, fname))) {
            RecordLeak(sc, n->line, fname, ac);
        } else if (any_arg_tainted && TaintIsParamName(sc, fname)) {
            RecordLeak(sc, n->line, "callback_sink", ac);
        }
        FnTaintSummary *sum = sc->secret_fns ? SecretFnFindSummary(sc->secret_fns, fname) : NULL;
        if (sum && (tainted_mask & sum->param_sinks) != 0) {
            RecordLeak(sc, n->line, fname ? fname : "sink_call", ac);
        }
        if (sum && sum->fn_node && !sc->secret_fns->building_summaries &&
            sum->checked_epoch < sc->secret_fns->taint_epoch) {
            sum->checked_epoch = sc->secret_fns->taint_epoch;
            CheckStmtTaint(sum->fn_node, sc);
        }
        if (any_arg_tainted && culprit && clen > 0) snprintf(culprit, clen, "%.63s", ac);
        if (sum && (sum->param_rets != 0 || sum->param_sinks != 0)) {
            return (tainted_mask & sum->param_rets) != 0;
        }
        return any_arg_tainted;
    }
    case NINDEX:
        if (CheckExprTaint(n->index.idx, sc, culprit, clen)) {
            RecordLeak(sc, n->line, "secret_index", culprit);
            return 1;
        }
        return CheckExprTaint(n->index.arr, sc, culprit, clen);
    case NMEMBER:
        return CheckExprTaint(n->member.obj, sc, culprit, clen);
    case NARRLIT: {
        int any = 0;
        for (int i = 0; i < n->arrlit.count; i++) {
            if (CheckExprTaint(n->arrlit.elems[i], sc, culprit, clen)) any = 1;
        }
        return any;
    }
    case NCOALESCE: {
        int l = CheckExprTaint(n->coalesce.left, sc, culprit, clen);
        int r = CheckExprTaint(n->coalesce.right, sc, culprit, clen);
        return l || r;
    }
    case NCAST:
        return CheckExprTaint(n->cast.expr, sc, culprit, clen);
    case NMAPLIT: {
        int any = 0;
        for (int i = 0; i < n->maplit.count; i++) {
            if (CheckExprTaint(n->maplit.vals[i], sc, culprit, clen)) any = 1;
        }
        return any;
    }
    case NSTRUCTINIT: {
        int any = 0;
        for (int i = 0; i < n->structinit.fc; i++) {
            if (CheckExprTaint(n->structinit.fvals[i], sc, culprit, clen)) any = 1;
        }
        return any;
    }
    case NTUPLE: {
        int any = 0;
        for (int i = 0; i < n->tuple.count; i++) {
            if (CheckExprTaint(n->tuple.elems[i], sc, culprit, clen)) any = 1;
        }
        return any;
    }
    case NREF:
    case NMUTREF:
        return CheckExprTaint(n->refnode.expr, sc, culprit, clen);
    case NAWAIT:
    case NSPAWN:
    case NSPREAD:
    case NTRYPROPAGATE:
        return CheckExprTaint(n->single.expr, sc, culprit, clen);
    case NRANGE: {
        int l = CheckExprTaint(n->range.start, sc, culprit, clen);
        int r = CheckExprTaint(n->range.end, sc, culprit, clen);
        return l || r;
    }
    case NOPTCHAIN:
        if (n->optchain.idx && CheckExprTaint(n->optchain.idx, sc, culprit, clen)) {
            RecordLeak(sc, n->line, "secret_index", culprit);
            return 1;
        }
        return CheckExprTaint(n->optchain.obj, sc, culprit, clen);
    case NFNDECL:
        CheckStmtTaint(n, sc);
        return 0;
    default:
        return 0;
    }
}

static void CheckStmtTaint(const Node *n, TaintScope *sc) {
    if (!n) return;
    switch (n->type) {
    case NPROGRAM:
    case NBLOCK:
        for (int i = 0; i < n->block.count; i++) {
            CheckStmtTaint(n->block.stmts[i], sc);
        }
        break;
    case NVARDECL:
    case NCONSTDECL: {
        char c[64] = {0};
        int t = CheckExprTaint(n->decl.init, sc, c, sizeof(c));
        if (!t && (n->decl.is_secret || (n->decl.tname &&
            (strcmp(n->decl.tname, "secret") == 0 || strstr(n->decl.tname, "Secret") != NULL)))) {
            t = 1;
        }
        if (!t && sc->strict_names && n->decl.name &&
            (HasPrefix(n->decl.name, "secret_") || strcmp(n->decl.name, "secret") == 0) &&
            !IsSanitizedExpr(n->decl.init)) {
            t = 1;
        }
        TaintSet(sc, n->decl.name, t, NULL, n->line);
        {
            const char *rhs_fn = CalleeName(n->decl.init);
            int is_sa = rhs_fn && (IsForbiddenLeakSinkFn(rhs_fn) || TaintIsSinkAlias(sc, rhs_fn));
            TaintSetSinkAlias(sc, n->decl.name, is_sa, n->line);
        }
        break;
    }
    case NASSIGN: {
        char c[64] = {0};
        int t = CheckExprTaint(n->assign.value, sc, c, sizeof(c));
        if (n->assign.target && n->assign.target->type == NIDENT) {
            if (!t && sc->strict_names &&
                (HasPrefix(n->assign.target->sval, "secret_") || strcmp(n->assign.target->sval, "secret") == 0) &&
                !IsSanitizedExpr(n->assign.value)) {
                t = 1;
            }
            TaintSet(sc, n->assign.target->sval, t, NULL, n->line);
            {
                const char *rhs_fn = CalleeName(n->assign.value);
                int is_sa = rhs_fn && (IsForbiddenLeakSinkFn(rhs_fn) || TaintIsSinkAlias(sc, rhs_fn));
                TaintSetSinkAlias(sc, n->assign.target->sval, is_sa, n->line);
            }
        } else if (n->assign.target && n->assign.target->type == NINDEX) {
            char ic[64] = {0};
            if (CheckExprTaint(n->assign.target->index.idx, sc, ic, sizeof(ic))) {
                RecordLeak(sc, n->line, "secret_index", ic);
            }
            if (t) {
                const char *root = RootIdentName(n->assign.target);
                if (root) TaintSet(sc, root, 1, NULL, n->line);
            }
        } else if (n->assign.target && n->assign.target->type == NMEMBER && t) {
            const char *root = RootIdentName(n->assign.target);
            if (root) TaintSet(sc, root, 1, NULL, n->line);
        }
        break;
    }
    case NEXPRSTMT: {
        if (n->single.expr && n->single.expr->type == NASSIGN) {
            CheckStmtTaint(n->single.expr, sc);
        } else {
            char c[64] = {0};
            (void)CheckExprTaint(n->single.expr, sc, c, sizeof(c));
        }
        break;
    }
    case NPRINT: {
        char c[64] = {0};
        if (CheckExprTaint(n->single.expr, sc, c, sizeof(c))) {
            RecordLeak(sc, n->line, "print", c);
        }
        break;
    }
    case NRETURN: {
        char c[64] = {0};
        if (CheckExprTaint(n->single.expr, sc, c, sizeof(c)) && !sc->is_secret_fn) {
            RecordLeak(sc, n->line, "public_return", c);
        }
        break;
    }
    case NIF: {
        char c[64] = {0};
        if (CheckExprTaint(n->ifn.cond, sc, c, sizeof(c))) {
            RecordLeak(sc, n->line, "secret_branch", c);
        }
        TaintScope t_sc, e_sc;
        TaintScopeClone(&t_sc, sc);
        TaintScopeClone(&e_sc, sc);
        CheckStmtTaint(n->ifn.then, &t_sc);
        CheckStmtTaint(n->ifn.els, &e_sc);
        TaintScopeMergeUnion(sc, &t_sc);
        TaintScopeMergeUnion(sc, &e_sc);
        TaintScopeFree(&t_sc);
        TaintScopeFree(&e_sc);
        break;
    }
    case NWHILE: {
        char c[64] = {0};
        if (CheckExprTaint(n->whilen.cond, sc, c, sizeof(c))) {
            RecordLeak(sc, n->line, "secret_branch", c);
        }
        TaintScope b_sc;
        TaintScopeClone(&b_sc, sc);
        CheckStmtTaint(n->whilen.body, &b_sc);
        TaintScopeMergeUnion(sc, &b_sc);
        TaintScopeFree(&b_sc);
        break;
    }
    case NFOR: {
        CheckStmtTaint(n->forn.init, sc);
        char c[64] = {0};
        if (CheckExprTaint(n->forn.cond, sc, c, sizeof(c))) {
            RecordLeak(sc, n->line, "secret_branch", c);
        }
        TaintScope b_sc;
        TaintScopeClone(&b_sc, sc);
        CheckStmtTaint(n->forn.post, &b_sc);
        CheckStmtTaint(n->forn.body, &b_sc);
        TaintScopeMergeUnion(sc, &b_sc);
        TaintScopeFree(&b_sc);
        break;
    }
    case NFORIN: {
        char c[64] = {0};
        int col_t = CheckExprTaint(n->forin.iter, sc, c, sizeof(c));
        TaintScope b_sc;
        TaintScopeClone(&b_sc, sc);
        if (n->forin.var) {
            TaintSet(&b_sc, n->forin.var, col_t, NULL, n->line);
        }
        CheckStmtTaint(n->forin.body, &b_sc);
        TaintScopeMergeUnion(sc, &b_sc);
        TaintScopeFree(&b_sc);
        break;
    }
    case NMATCH: {
        char c[64] = {0};
        if (CheckExprTaint(n->match.expr, sc, c, sizeof(c))) {
            RecordLeak(sc, n->line, "secret_branch", c);
        }
        for (int i = 0; i < n->match.count; i++) {
            TaintScope a_sc;
            TaintScopeClone(&a_sc, sc);
            CheckStmtTaint(n->match.bodies[i], &a_sc);
            TaintScopeMergeUnion(sc, &a_sc);
            TaintScopeFree(&a_sc);
        }
        break;
    }
    case NFNDECL: {
        TaintScope fn_sc;
        memset(&fn_sc, 0, sizeof(fn_sc));
        fn_sc.parent = sc;
        fn_sc.rep = sc->rep;
        fn_sc.strict_names = sc->strict_names;
        fn_sc.secret_fns = sc->secret_fns;
        fn_sc.param_names = (const char *const *)n->fn.pnames;
        fn_sc.param_count = n->fn.pc;
        int fn_marked_secret = (n->fn.sec_flags & SEC_SECRET) != 0;
        fn_sc.is_secret_fn = fn_marked_secret ||
            (n->fn.ret && strcmp(n->fn.ret, "secret") == 0) ||
            (n->fn.name && HasPrefix(n->fn.name, "Secret"));
        if (fn_sc.is_secret_fn && n->fn.name) {
            SecretFnAdd(sc->secret_fns, n->fn.name);
        }
        for (int i = 0; i < n->fn.pc; i++) {
            int p_tainted = fn_marked_secret ? 1 : 0;
            if (n->fn.ptypes && n->fn.ptypes[i] &&
                (strcmp(n->fn.ptypes[i], "secret") == 0 || strstr(n->fn.ptypes[i], "Secret") != NULL)) {
                p_tainted = 1;
            }
            if (sc->strict_names && n->fn.pnames && n->fn.pnames[i] &&
                (HasPrefix(n->fn.pnames[i], "secret_") || strcmp(n->fn.pnames[i], "secret") == 0)) {
                p_tainted = 1;
            }
            if (n->fn.pnames && n->fn.pnames[i]) {
                TaintSet(&fn_sc, n->fn.pnames[i], p_tainted, NULL, n->line);
            }
        }
        CheckStmtTaint(n->fn.body, &fn_sc);
        sc->alloc_failed |= fn_sc.alloc_failed;
        TaintScopeFree(&fn_sc);
        break;
    }
    case NTRYCATCH:
        CheckStmtTaint(n->trycatch.tryblock, sc);
        CheckStmtTaint(n->trycatch.catchblock, sc);
        CheckStmtTaint(n->trycatch.finallyblock, sc);
        break;
    case NTHROW: {
        char c[64] = {0};
        if (CheckExprTaint(n->single.expr, sc, c, sizeof(c))) {
            RecordLeak(sc, n->line, "throw", c);
        }
        break;
    }
    case NYIELD: {
        char c[64] = {0};
        if (CheckExprTaint(n->single.expr, sc, c, sizeof(c)) && !sc->is_secret_fn) {
            RecordLeak(sc, n->line, "public_return", c);
        }
        break;
    }
    case NDEFER:
    case NERRDEFER:
    case NMODULE:
    case NUNSAFE:
        CheckStmtTaint(n->single.expr, sc);
        break;
    case NNURSERY:
        CheckStmtTaint(n->nursery.body, sc);
        break;
    case NREGION:
        CheckStmtTaint(n->region.body, sc);
        break;
    case NATOMIC:
        CheckStmtTaint(n->atomicn.body, sc);
        break;
    case NDESTRUCTARR: {
        char c[64] = {0};
        int t = CheckExprTaint(n->destructarr.value, sc, c, sizeof(c));
        for (int i = 0; i < n->destructarr.count; i++) {
            if (n->destructarr.names && n->destructarr.names[i]) {
                TaintSet(sc, n->destructarr.names[i], t, NULL, n->line);
            }
        }
        break;
    }
    case NDESTRUCTOBJ: {
        char c[64] = {0};
        int t = CheckExprTaint(n->destructobj.value, sc, c, sizeof(c));
        for (int i = 0; i < n->destructobj.count; i++) {
            const char *vname = (n->destructobj.aliases && n->destructobj.aliases[i] && n->destructobj.aliases[i][0])
                                    ? n->destructobj.aliases[i]
                                    : (n->destructobj.keys ? n->destructobj.keys[i] : NULL);
            if (vname) TaintSet(sc, vname, t, NULL, n->line);
        }
        break;
    }
    case NMULTIRETURN:
        for (int i = 0; i < n->multiret.count; i++) {
            char c[64] = {0};
            if (CheckExprTaint(n->multiret.exprs[i], sc, c, sizeof(c)) && !sc->is_secret_fn) {
                RecordLeak(sc, n->line, "public_return", c);
            }
        }
        break;
    default:
        break;
    }
}

int AksAstUsesSecrets(const Node *ast) {
    if (!ast) return 0;
    switch (ast->type) {
    case NPROGRAM: case NBLOCK:
        for (int i = 0; i < ast->block.count; i++)
            if (AksAstUsesSecrets(ast->block.stmts[i])) return 1;
        return 0;
    case NVARDECL: case NCONSTDECL:
        if (ast->decl.is_secret || (ast->decl.tname &&
            (strcmp(ast->decl.tname, "secret") == 0 || strstr(ast->decl.tname, "Secret") != NULL)))
            return 1;
        return AksAstUsesSecrets(ast->decl.init);
    case NFNDECL:
        if ((ast->fn.sec_flags & SEC_SECRET) ||
            (ast->fn.ret && strcmp(ast->fn.ret, "secret") == 0))
            return 1;
        for (int i = 0; i < ast->fn.pc; i++) {
            if (ast->fn.ptypes && ast->fn.ptypes[i] &&
                (strcmp(ast->fn.ptypes[i], "secret") == 0 || strstr(ast->fn.ptypes[i], "Secret") != NULL))
                return 1;
        }
        return AksAstUsesSecrets(ast->fn.body);
    case NCALL: {
        const char *fn = CalleeName(ast->call.callee);
        if (IsSecretSourceFn(NULL, fn) || (fn && (strcmp(fn, "SecretDeclassify") == 0 || strcmp(fn, "SecretAuthFetch") == 0))) return 1;
        if (AksAstUsesSecrets(ast->call.callee)) return 1;
        for (int i = 0; i < ast->call.argc; i++)
            if (AksAstUsesSecrets(ast->call.args[i])) return 1;
        return 0;
    }
    case NIF:
        return AksAstUsesSecrets(ast->ifn.cond) || AksAstUsesSecrets(ast->ifn.then) || AksAstUsesSecrets(ast->ifn.els);
    case NWHILE:
        return AksAstUsesSecrets(ast->whilen.cond) || AksAstUsesSecrets(ast->whilen.body);
    case NFOR:
        return AksAstUsesSecrets(ast->forn.init) || AksAstUsesSecrets(ast->forn.cond) ||
               AksAstUsesSecrets(ast->forn.post) || AksAstUsesSecrets(ast->forn.body);
    case NRETURN: case NEXPRSTMT: case NPRINT: case NTHROW:
    case NYIELD: case NDEFER: case NERRDEFER:
    case NMODULE: case NUNSAFE:
    case NAWAIT: case NSPAWN: case NSPREAD: case NTRYPROPAGATE:
        return AksAstUsesSecrets(ast->single.expr);
    case NNURSERY:
        return AksAstUsesSecrets(ast->nursery.body);
    case NREGION:
        return AksAstUsesSecrets(ast->region.body);
    case NATOMIC:
        return AksAstUsesSecrets(ast->atomicn.body);
    case NDESTRUCTARR:
        return AksAstUsesSecrets(ast->destructarr.value);
    case NDESTRUCTOBJ:
        return AksAstUsesSecrets(ast->destructobj.value);
    case NMULTIRETURN:
        for (int i = 0; i < ast->multiret.count; i++)
            if (AksAstUsesSecrets(ast->multiret.exprs[i])) return 1;
        return 0;
    case NTUPLE:
        for (int i = 0; i < ast->tuple.count; i++)
            if (AksAstUsesSecrets(ast->tuple.elems[i])) return 1;
        return 0;
    case NREF: case NMUTREF:
        return AksAstUsesSecrets(ast->refnode.expr);
    case NRANGE:
        return AksAstUsesSecrets(ast->range.start) || AksAstUsesSecrets(ast->range.end);
    case NOPTCHAIN:
        return AksAstUsesSecrets(ast->optchain.obj) || AksAstUsesSecrets(ast->optchain.idx);
    case NASSIGN:
        return AksAstUsesSecrets(ast->assign.target) || AksAstUsesSecrets(ast->assign.value);
    case NTRYCATCH:
        return AksAstUsesSecrets(ast->trycatch.tryblock) ||
               AksAstUsesSecrets(ast->trycatch.catchblock) ||
               AksAstUsesSecrets(ast->trycatch.finallyblock);
    case NMATCH:
        if (AksAstUsesSecrets(ast->match.expr)) return 1;
        for (int i = 0; i < ast->match.count; i++)
            if (AksAstUsesSecrets(ast->match.bodies[i])) return 1;
        return 0;
    case NFORIN:
        return AksAstUsesSecrets(ast->forin.iter) || AksAstUsesSecrets(ast->forin.body);
    case NBINOP:
        return AksAstUsesSecrets(ast->binop.left) || AksAstUsesSecrets(ast->binop.right);
    case NUNOP:
        return AksAstUsesSecrets(ast->unop.operand);
    case NTERNARY:
        return AksAstUsesSecrets(ast->ternary.cond) ||
               AksAstUsesSecrets(ast->ternary.tval) ||
               AksAstUsesSecrets(ast->ternary.fval);
    case NARRLIT:
        for (int i = 0; i < ast->arrlit.count; i++)
            if (AksAstUsesSecrets(ast->arrlit.elems[i])) return 1;
        return 0;
    case NMAPLIT:
        for (int i = 0; i < ast->maplit.count; i++)
            if (AksAstUsesSecrets(ast->maplit.vals[i])) return 1;
        return 0;
    case NSTRUCTINIT:
        for (int i = 0; i < ast->structinit.fc; i++)
            if (AksAstUsesSecrets(ast->structinit.fvals[i])) return 1;
        return 0;
    case NCAST:
        return AksAstUsesSecrets(ast->cast.expr);
    case NINDEX:
        return AksAstUsesSecrets(ast->index.arr) || AksAstUsesSecrets(ast->index.idx);
    case NMEMBER:
        return AksAstUsesSecrets(ast->member.obj);
    default:
        return 0;
    }
}

int AksSecretVerifyAst(const Node *ast, int strict_names, AksSecretVerifyReport *report_out) {
    AksSecretVerifyReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!ast) {
        if (report_out) *report_out = rep;
        return 1;
    }
    SecretFnSet sfns;
    memset(&sfns, 0, sizeof(sfns));
    if (ast->type == NPROGRAM || ast->type == NBLOCK) {
        for (int i = 0; i < ast->block.count; i++) {
            const Node *st = ast->block.stmts[i];
            if (st && st->type == NFNDECL && st->fn.name &&
                ((st->fn.sec_flags & SEC_SECRET) ||
                 (st->fn.ret && strcmp(st->fn.ret, "secret") == 0) ||
                 HasPrefix(st->fn.name, "Secret"))) {
                SecretFnAdd(&sfns, st->fn.name);
            }
        }
        sfns.building_summaries = 1;
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < ast->block.count; i++) {
                const Node *st = ast->block.stmts[i];
                if (!st || st->type != NFNDECL || !st->fn.name || !st->fn.body)
                    continue;
                FnTaintSummary *sum = SecretFnGetOrAddSummary(&sfns, st->fn.name);
                if (!sum) break;
                sum->fn_node = st;
                sum->checked_epoch = 0;
                int pc = (st->fn.pnames && st->fn.pc > 0) ? (st->fn.pc < 32 ? st->fn.pc : 32) : 0;
                for (int p = 0; p < pc; p++) {
                    if (!st->fn.pnames[p]) continue;
                    AksSecretVerifyReport trep;
                    memset(&trep, 0, sizeof(trep));
                    TaintScope tsc;
                    memset(&tsc, 0, sizeof(tsc));
                    tsc.rep = &trep;
                    tsc.secret_fns = &sfns;
                    tsc.is_secret_fn = 0;
                    tsc.strict_names = 0;
                    tsc.param_names = (const char *const *)st->fn.pnames;
                    tsc.param_count = st->fn.pc;
                    TaintSet(&tsc, st->fn.pnames[p], 1, NULL, st->line);
                    CheckStmtTaint(st->fn.body, &tsc);
                    if (trep.leak_count > 0) {
                        if (strcmp(trep.first_sink, "public_return") == 0) {
                            sum->param_rets |= (1u << p);
                            if (trep.leak_count > 1) sum->param_sinks |= (1u << p);
                        } else {
                            sum->param_sinks |= (1u << p);
                        }
                    }
                    sfns.alloc_failed |= tsc.alloc_failed;
                    TaintScopeFree(&tsc);
                }
            }
        }
        sfns.building_summaries = 0;
        sfns.taint_epoch = 0;
        for (int i = 0; i < sfns.sum_count; i++) sfns.summaries[i].checked_epoch = 0;
    }
    TaintScope root;
    memset(&root, 0, sizeof(root));
    root.rep = &rep;
    root.strict_names = strict_names ? 1 : 0;
    root.secret_fns = &sfns;
    CheckStmtTaint(ast, &root);
    int alloc_failed = root.alloc_failed || sfns.alloc_failed;
    TaintScopeFree(&root);
    SecretFnFree(&sfns);

    if (alloc_failed && rep.leak_count == 0) rep.leak_count = 1;
    rep.clean = (!alloc_failed && rep.leak_count == 0) ? 1 : 0;
    if (alloc_failed) {
        snprintf(rep.summary, sizeof(rep.summary),
                 "Aborted: taint tracker allocation failure (fail-closed; blocked %d check(s))",
                 rep.leak_count);
    } else if (rep.clean) {
        snprintf(rep.summary, sizeof(rep.summary),
                 "Verified: %d secret slot(s), %d flow checks, 0 leaks",
                 rep.secret_vars_tracked, rep.flows_checked);
    } else {
        snprintf(rep.summary, sizeof(rep.summary),
                 "Blocked %d secret leak(s): first at line %d via %.31s (%.31s)",
                 rep.leak_count, rep.first_leak_line, rep.first_sink, rep.first_leak_var);
    }
    if (report_out) *report_out = rep;
    return rep.clean;
}

int AksSecretVerifyProgram(const char *src, AksSecretVerifyReport *report_out) {
    AksSecretVerifyReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!src || !src[0]) {
        snprintf(rep.summary, sizeof(rep.summary), "Empty source passed to SecretVerifyProgram");
        if (report_out) *report_out = rep;
        return 0;
    }
    int had_err = 0;
    Node *ast = Parse(src, &had_err);
    if (!ast || had_err) {
        if (ast) NodeFree(ast);
        snprintf(rep.summary, sizeof(rep.summary), "Syntax error while parsing secret policy AST");
        if (report_out) *report_out = rep;
        return 0;
    }
    int clean = AksSecretVerifyAst(ast, 1, &rep);
    NodeFree(ast);
    if (report_out) *report_out = rep;
    return clean;
}

/* 2. Blinded Encrypted-RAM Secret Vault */

typedef struct {
    uint32_t handle;
    uint8_t *masked;
    uint8_t *pad;
    size_t len;
    int active;
} BlindedSecretSlot;

static BlindedSecretSlot *g_vault = NULL;
static int g_vault_cap = 0;
static uint32_t g_next_secret_handle = 1;
#ifdef _WIN32
static CRITICAL_SECTION g_vault_lock;
static LONG g_vault_lock_once = 0;
static void VaultEnsureInit(void) {
    while (InterlockedCompareExchange(&g_vault_lock_once, 1, 0) != 2) {
        if (InterlockedCompareExchange(&g_vault_lock_once, 1, 0) == 1) {
            InitializeCriticalSection(&g_vault_lock);
            InterlockedExchange(&g_vault_lock_once, 2);
            break;
        }
        Sleep(0);
    }
}
#else
static pthread_mutex_t g_vault_lock = PTHREAD_MUTEX_INITIALIZER;
static void VaultEnsureInit(void) {}
#endif

#define MutexLockNative(p) EnterCriticalSection(p)
#define MutexUnlockNative(p) LeaveCriticalSection(p)

static void ReblindSlotLocked(BlindedSecretSlot *sl) {
    if (!sl || !sl->active || sl->len == 0) return;
    uint8_t *delta = (uint8_t *)malloc(sl->len);
    if (!delta) return;
    AksCryptoRandomBytes(delta, (uint64_t)sl->len);
    for (size_t i = 0; i < sl->len; i++) {
        sl->masked[i] ^= delta[i];
        sl->pad[i] ^= delta[i];
    }
    AksCryptoSecureZero(delta, sl->len);
    free(delta);
}

static BlindedSecretSlot *FindSlotLocked(uint32_t h) {
    for (int i = 0; i < g_vault_cap; i++) {
        if (g_vault[i].active && g_vault[i].handle == h) return &g_vault[i];
    }
    return NULL;
}

uint32_t AksSecretBind(const uint8_t *plaintext, size_t len) {
    if (!plaintext) return 0;
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    int idx = -1;
    for (int i = 0; i < g_vault_cap; i++) {
        if (!g_vault[i].active) { idx = i; break; }
    }
    if (idx < 0) {
        int new_cap = (g_vault_cap == 0) ? 16 : (g_vault_cap <= INT_MAX / 2 ? g_vault_cap * 2 : 0);
        if (new_cap <= g_vault_cap) {
            MutexUnlockNative(&g_vault_lock);
            return 0;
        }
        BlindedSecretSlot *grown = (BlindedSecretSlot *)realloc(
            g_vault, (size_t)new_cap * sizeof(BlindedSecretSlot));
        if (!grown) {
            MutexUnlockNative(&g_vault_lock);
            return 0;
        }
        memset(grown + g_vault_cap, 0, (size_t)(new_cap - g_vault_cap) * sizeof(BlindedSecretSlot));
        idx = g_vault_cap;
        g_vault = grown;
        g_vault_cap = new_cap;
    }
    size_t alloc_len = len > 0 ? len : 1;
    uint8_t *masked = (uint8_t *)malloc(alloc_len);
    uint8_t *pad = (uint8_t *)malloc(alloc_len);
    if (!masked || !pad) {
        free(masked); free(pad);
        MutexUnlockNative(&g_vault_lock);
        return 0;
    }
    AksCryptoRandomBytes(pad, (uint64_t)alloc_len);
    for (size_t i = 0; i < len; i++) {
        masked[i] = (uint8_t)(plaintext[i] ^ pad[i]);
    }
    if (len == 0) masked[0] = pad[0];

    uint32_t h = g_next_secret_handle++;
    if (g_next_secret_handle == 0) g_next_secret_handle = 1;
    g_vault[idx].handle = h;
    g_vault[idx].masked = masked;
    g_vault[idx].pad = pad;
    g_vault[idx].len = len;
    g_vault[idx].active = 1;
    MutexUnlockNative(&g_vault_lock);
    return h;
}

int AksSecretVerifyEqual(uint32_t handle, const uint8_t *candidate, size_t cand_len) {
    if (!candidate) return 0;
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    BlindedSecretSlot *sl = FindSlotLocked(handle);
    if (!sl) {
        MutexUnlockNative(&g_vault_lock);
        return 0;
    }
    /* Constant-time bytewise XOR fold without early exit */
    volatile uint8_t diff = (uint8_t)(sl->len != cand_len ? 1 : 0);
    size_t n = sl->len < cand_len ? sl->len : cand_len;
    for (size_t i = 0; i < n; i++) {
        uint8_t plain_b = (uint8_t)(sl->masked[i] ^ sl->pad[i]);
        diff |= (uint8_t)(plain_b ^ candidate[i]);
    }
    ReblindSlotLocked(sl);
    MutexUnlockNative(&g_vault_lock);
    return diff == 0;
}

int AksSecretVerifyHandlesEqual(uint32_t h1, uint32_t h2) {
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    BlindedSecretSlot *s1 = FindSlotLocked(h1);
    BlindedSecretSlot *s2 = FindSlotLocked(h2);
    if (!s1 || !s2) {
        MutexUnlockNative(&g_vault_lock);
        return 0;
    }
    volatile uint8_t diff = (uint8_t)(s1->len != s2->len ? 1 : 0);
    size_t n = s1->len < s2->len ? s1->len : s2->len;
    for (size_t i = 0; i < n; i++) {
        uint8_t b1 = (uint8_t)(s1->masked[i] ^ s1->pad[i]);
        uint8_t b2 = (uint8_t)(s2->masked[i] ^ s2->pad[i]);
        diff |= (uint8_t)(b1 ^ b2);
    }
    ReblindSlotLocked(s1);
    if (s2 != s1) ReblindSlotLocked(s2);
    MutexUnlockNative(&g_vault_lock);
    return diff == 0;
}

int AksSecretHashHex(uint32_t handle, char out_hex[65]) {
    if (!out_hex) return 0;
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    BlindedSecretSlot *sl = FindSlotLocked(handle);
    if (!sl) {
        MutexUnlockNative(&g_vault_lock);
        out_hex[0] = '\0';
        return 0;
    }
    size_t alloc_len = sl->len > 0 ? sl->len : 1;
    uint8_t *tmp = (uint8_t *)malloc(alloc_len);
    if (!tmp) {
        MutexUnlockNative(&g_vault_lock);
        out_hex[0] = '\0';
        return 0;
    }
    for (size_t i = 0; i < sl->len; i++) {
        tmp[i] = (uint8_t)(sl->masked[i] ^ sl->pad[i]);
    }
    uint8_t digest[32];
    Blake2b(tmp, sl->len, digest, 32);
    AksCryptoSecureZero(tmp, alloc_len);
    free(tmp);
    ReblindSlotLocked(sl);
    MutexUnlockNative(&g_vault_lock);
    HexEncodeC(digest, 32, out_hex);
    out_hex[64] = '\0';
    return 1;
}

int AksSecretUnblindCopy(uint32_t handle, uint8_t **out_buf, size_t *out_len) {
    if (!out_buf || !out_len) return 0;
    *out_buf = NULL;
    *out_len = 0;
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    BlindedSecretSlot *sl = FindSlotLocked(handle);
    if (!sl) {
        MutexUnlockNative(&g_vault_lock);
        return 0;
    }
    uint8_t *plain = (uint8_t *)malloc(sl->len + 1);
    if (!plain) {
        MutexUnlockNative(&g_vault_lock);
        return 0;
    }
    for (size_t i = 0; i < sl->len; i++) {
        plain[i] = (uint8_t)(sl->masked[i] ^ sl->pad[i]);
    }
    plain[sl->len] = '\0';
    size_t len = sl->len;
    ReblindSlotLocked(sl);
    MutexUnlockNative(&g_vault_lock);
    *out_buf = plain;
    *out_len = len;
    return 1;
}

int AksSecretDestroy(uint32_t handle) {
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    BlindedSecretSlot *sl = FindSlotLocked(handle);
    if (!sl) {
        MutexUnlockNative(&g_vault_lock);
        return 0;
    }
    size_t alloc_len = sl->len > 0 ? sl->len : 1;
    if (sl->masked) {
        AksCryptoSecureZero(sl->masked, alloc_len);
        free(sl->masked);
    }
    if (sl->pad) {
        AksCryptoSecureZero(sl->pad, alloc_len);
        free(sl->pad);
    }
    memset(sl, 0, sizeof(*sl));
    int remaining = 0;
    for (int i = 0; i < g_vault_cap; i++) {
        if (g_vault[i].active) { remaining = 1; break; }
    }
    if (!remaining && g_vault) {
        free(g_vault);
        g_vault = NULL;
        g_vault_cap = 0;
    }
    MutexUnlockNative(&g_vault_lock);
    return 1;
}

size_t AksSecretActiveSlotCount(void) {
    VaultEnsureInit();
    MutexLockNative(&g_vault_lock);
    size_t c = 0;
    for (int i = 0; i < g_vault_cap; i++) {
        if (g_vault[i].active) c++;
    }
    MutexUnlockNative(&g_vault_lock);
    return c;
}
