// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "choreo.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Global Choreography AST nodes */
typedef enum {
    G_SEQ = 1,
    G_COMM,
    G_CHOICE
} GlobalNodeKind;

typedef struct GlobalNode GlobalNode;
struct GlobalNode {
    GlobalNodeKind kind;
    int line;
    union {
        struct {
            GlobalNode **items;
            int count;
        } seq;
        struct {
            int from_role;
            int to_role;
            char label[48];
            char ptype[24];
        } comm;
        struct {
            int decider_role;
            int choice_id;
            char branch_labels[AKS_CHOREO_MAX_BRANCHES][48];
            GlobalNode *branches[AKS_CHOREO_MAX_BRANCHES];
            int branch_count;
        } choice;
    } u;
};

static void FreeGlobalNode(GlobalNode *n) {
    if (!n) return;
    if (n->kind == G_SEQ) {
        for (int i = 0; i < n->u.seq.count; i++) FreeGlobalNode(n->u.seq.items[i]);
        free(n->u.seq.items);
    } else if (n->kind == G_CHOICE) {
        for (int i = 0; i < n->u.choice.branch_count; i++) FreeGlobalNode(n->u.choice.branches[i]);
    }
    free(n);
}

typedef struct {
    const char *src;
    size_t pos;
    int line;
    char roles[AKS_CHOREO_MAX_ROLES][32];
    int role_count;
    char err[256];
    int has_err;
    int next_choice_id;
} ChoreoParser;

static void SkipWs(ChoreoParser *p) {
    while (p->src[p->pos]) {
        char c = p->src[p->pos];
        if (c == '\n') { p->line++; p->pos++; }
        else if (isspace((unsigned char)c)) { p->pos++; }
        else if (c == '/' && p->src[p->pos + 1] == '/') {
            while (p->src[p->pos] && p->src[p->pos] != '\n') p->pos++;
        } else break;
    }
}

static int ParseIdent(ChoreoParser *p, char *out, size_t max) {
    SkipWs(p);
    size_t n = 0;
    if (!isalpha((unsigned char)p->src[p->pos]) && p->src[p->pos] != '_') return 0;
    while ((isalnum((unsigned char)p->src[p->pos]) || p->src[p->pos] == '_') && n + 1 < max) {
        out[n++] = p->src[p->pos++];
    }
    out[n] = '\0';
    return n > 0;
}

static int ExpectStr(ChoreoParser *p, const char *s) {
    SkipWs(p);
    size_t len = strlen(s);
    if (strncmp(p->src + p->pos, s, len) == 0) {
        p->pos += len;
        return 1;
    }
    return 0;
}

static int FindRole(const ChoreoParser *p, const char *name) {
    for (int i = 0; i < p->role_count; i++) {
        if (strcmp(p->roles[i], name) == 0) return i;
    }
    return -1;
}

static GlobalNode *ParseBlock(ChoreoParser *p);

static GlobalNode *ParseStmt(ChoreoParser *p) {
    SkipWs(p);
    char id[48];
    if (!ParseIdent(p, id, sizeof(id))) {
        snprintf(p->err, sizeof(p->err), "Line %d: expected participant or 'choice'", p->line);
        p->has_err = 1;
        return NULL;
    }
    if (strcmp(id, "choice") == 0) {
        char dec[32];
        if (!ParseIdent(p, dec, sizeof(dec))) {
            snprintf(p->err, sizeof(p->err), "Line %d: expected decider role after 'choice'", p->line);
            p->has_err = 1;
            return NULL;
        }
        int dr = FindRole(p, dec);
        if (dr < 0) {
            snprintf(p->err, sizeof(p->err), "Line %d: unknown decider role '%s'", p->line, dec);
            p->has_err = 1;
            return NULL;
        }
        if (!ExpectStr(p, "{")) {
            snprintf(p->err, sizeof(p->err), "Line %d: expected '{' after choice %s", p->line, dec);
            p->has_err = 1;
            return NULL;
        }
        GlobalNode *gn = (GlobalNode *)calloc(1, sizeof(GlobalNode));
        if (!gn) { p->has_err = 1; return NULL; }
        gn->kind = G_CHOICE;
        gn->line = p->line;
        gn->u.choice.decider_role = dr;
        gn->u.choice.choice_id = ++p->next_choice_id;

        SkipWs(p);
        while (p->src[p->pos] && p->src[p->pos] != '}') {
            if (gn->u.choice.branch_count >= AKS_CHOREO_MAX_BRANCHES) {
                snprintf(p->err, sizeof(p->err), "Line %d: too many choice branches", p->line);
                p->has_err = 1;
                FreeGlobalNode(gn);
                return NULL;
            }
            char blbl[48];
            if (!ParseIdent(p, blbl, sizeof(blbl)) || !ExpectStr(p, "=>") || !ExpectStr(p, "{")) {
                snprintf(p->err, sizeof(p->err), "Line %d: expected 'Label => {' inside choice", p->line);
                p->has_err = 1;
                FreeGlobalNode(gn);
                return NULL;
            }
            int bi = gn->u.choice.branch_count;
            snprintf(gn->u.choice.branch_labels[bi], sizeof(gn->u.choice.branch_labels[bi]), "%s", blbl);
            gn->u.choice.branches[bi] = ParseBlock(p);
            if (p->has_err) { FreeGlobalNode(gn); return NULL; }
            gn->u.choice.branch_count++;
            SkipWs(p);
        }
        if (!ExpectStr(p, "}") || gn->u.choice.branch_count == 0) {
            snprintf(p->err, sizeof(p->err), "Line %d: unclosed or empty choice block", p->line);
            p->has_err = 1;
            FreeGlobalNode(gn);
            return NULL;
        }
        return gn;
    }

    int fr = FindRole(p, id);
    if (fr < 0) {
        snprintf(p->err, sizeof(p->err), "Line %d: unknown sender role '%s'", p->line, id);
        p->has_err = 1;
        return NULL;
    }
    if (!ExpectStr(p, "->")) {
        snprintf(p->err, sizeof(p->err), "Line %d: expected '->' after sender '%s'", p->line, id);
        p->has_err = 1;
        return NULL;
    }
    char rec[32];
    if (!ParseIdent(p, rec, sizeof(rec))) {
        snprintf(p->err, sizeof(p->err), "Line %d: expected receiver role after '->'", p->line);
        p->has_err = 1;
        return NULL;
    }
    int tr = FindRole(p, rec);
    if (tr < 0) {
        snprintf(p->err, sizeof(p->err), "Line %d: unknown receiver role '%s'", p->line, rec);
        p->has_err = 1;
        return NULL;
    }
    if (fr == tr) {
        snprintf(p->err, sizeof(p->err), "Line %d: self-communication %s -> %s is forbidden", p->line, id, rec);
        p->has_err = 1;
        return NULL;
    }
    if (!ExpectStr(p, ":")) {
        snprintf(p->err, sizeof(p->err), "Line %d: expected ':' before message label", p->line);
        p->has_err = 1;
        return NULL;
    }
    char lbl[48], ptype[24] = "any";
    if (!ParseIdent(p, lbl, sizeof(lbl))) {
        snprintf(p->err, sizeof(p->err), "Line %d: expected message label", p->line);
        p->has_err = 1;
        return NULL;
    }
    if (ExpectStr(p, "(")) {
        ParseIdent(p, ptype, sizeof(ptype));
        ExpectStr(p, ")");
    }
    ExpectStr(p, ";");

    GlobalNode *gn = (GlobalNode *)calloc(1, sizeof(GlobalNode));
    if (!gn) { p->has_err = 1; return NULL; }
    gn->kind = G_COMM;
    gn->line = p->line;
    gn->u.comm.from_role = fr;
    gn->u.comm.to_role = tr;
    snprintf(gn->u.comm.label, sizeof(gn->u.comm.label), "%s", lbl);
    snprintf(gn->u.comm.ptype, sizeof(gn->u.comm.ptype), "%s", ptype);
    return gn;
}

static GlobalNode *ParseBlock(ChoreoParser *p) {
    GlobalNode *seq = (GlobalNode *)calloc(1, sizeof(GlobalNode));
    if (!seq) { p->has_err = 1; return NULL; }
    seq->kind = G_SEQ;
    seq->line = p->line;
    int cap = 8;
    seq->u.seq.items = (GlobalNode **)calloc((size_t)cap, sizeof(GlobalNode *));
    if (!seq->u.seq.items) { free(seq); p->has_err = 1; return NULL; }

    SkipWs(p);
    while (p->src[p->pos] && p->src[p->pos] != '}') {
        GlobalNode *st = ParseStmt(p);
        if (!st || p->has_err) { FreeGlobalNode(seq); return NULL; }
        if (seq->u.seq.count >= cap) {
            cap *= 2;
            GlobalNode **ni = (GlobalNode **)realloc(seq->u.seq.items, (size_t)cap * sizeof(GlobalNode *));
            if (!ni) { FreeGlobalNode(st); FreeGlobalNode(seq); p->has_err = 1; return NULL; }
            seq->u.seq.items = ni;
        }
        seq->u.seq.items[seq->u.seq.count++] = st;
        SkipWs(p);
    }
    if (!ExpectStr(p, "}")) {
        snprintf(p->err, sizeof(p->err), "Line %d: expected '}' closing block", p->line);
        p->has_err = 1;
        FreeGlobalNode(seq);
        return NULL;
    }
    return seq;
}

/* Collect first communication action each branch introduces for role r, plus check Knowledge of Choice:
 * Every role participating inside ANY branch must be notified of the decision by an informed role before
 * acting differently, AND if multiple branches exist, an uninformed role must either stay identical or be notified
 * cleanly by receiving from an informed role as its FIRST action in each branch! */
static void CollectRolesUsed(const GlobalNode *g, int used[AKS_CHOREO_MAX_ROLES]) {
    if (!g) return;
    if (g->kind == G_COMM) {
        used[g->u.comm.from_role] = 1;
        used[g->u.comm.to_role] = 1;
    } else if (g->kind == G_SEQ) {
        for (int i = 0; i < g->u.seq.count; i++) CollectRolesUsed(g->u.seq.items[i], used);
    } else if (g->kind == G_CHOICE) {
        used[g->u.choice.decider_role] = 1;
        for (int b = 0; b < g->u.choice.branch_count; b++) CollectRolesUsed(g->u.choice.branches[b], used);
    }
}

static int FindFirstRoleSender(const GlobalNode *g, int role, int *out_from) {
    if (!g) return 0;
    if (g->kind == G_COMM) {
        if (g->u.comm.from_role == role) return -1; /* role tries to SEND first without knowing! */
        if (g->u.comm.to_role == role) { *out_from = g->u.comm.from_role; return 1; }
        return 0;
    }
    if (g->kind == G_SEQ) {
        for (int i = 0; i < g->u.seq.count; i++) {
            int r = FindFirstRoleSender(g->u.seq.items[i], role, out_from);
            if (r != 0) return r;
        }
    }
    return 0;
}

static int CheckKnowledgeNode(const GlobalNode *g, int decider, int role_count,
                              int informed[AKS_CHOREO_MAX_ROLES],
                              int line, char *err_out, size_t err_sz) {
    if (!g) return 1;
    if (g->kind == G_COMM) {
        if (!informed[g->u.comm.from_role]) {
            snprintf(err_out, err_sz,
                     "Line %d: Knowledge-of-Choice violation: role %d sends before learning choice from role %d",
                     g->line ? g->line : line, g->u.comm.from_role, decider);
            return 0;
        }
        informed[g->u.comm.to_role] = 1;
        return 1;
    }
    if (g->kind == G_SEQ) {
        for (int i = 0; i < g->u.seq.count; i++) {
            if (!CheckKnowledgeNode(g->u.seq.items[i], decider, role_count, informed, line, err_out, err_sz)) {
                return 0;
            }
        }
        return 1;
    }
    if (g->kind == G_CHOICE) {
        if (!informed[g->u.choice.decider_role]) {
            snprintf(err_out, err_sz,
                     "Line %d: Nested choice decider %d has not learned outer choice yet",
                     g->line, g->u.choice.decider_role);
            return 0;
        }
        /* Every branch must maintain knowledge of outer choice AND of nested choice's decider */
        int merged[AKS_CHOREO_MAX_ROLES];
        for (int r = 0; r < role_count; r++) merged[r] = 1;
        for (int b = 0; b < g->u.choice.branch_count; b++) {
            int br_inf[AKS_CHOREO_MAX_ROLES];
            memcpy(br_inf, informed, sizeof(br_inf));
            br_inf[g->u.choice.decider_role] = 1;
            if (!CheckKnowledgeNode(g->u.choice.branches[b], g->u.choice.decider_role,
                                    role_count, br_inf, g->line, err_out, err_sz)) {
                return 0;
            }
            for (int r = 0; r < role_count; r++) merged[r] = merged[r] && br_inf[r];
        }
        for (int r = 0; r < role_count; r++) informed[r] = informed[r] || merged[r];
        return 1;
    }
    return 1;
}

static int CheckBranchKnowledgeOfChoice(const GlobalNode *g, int decider, int role_count,
                                         int line, char *err_out, size_t err_sz) {
    /* Propagate informed roles through branch body: initially only decider knows the branch choice. */
    int informed[AKS_CHOREO_MAX_ROLES] = {0};
    informed[decider] = 1;
    return CheckKnowledgeNode(g, decider, role_count, informed, line, err_out, err_sz);
}

/* Recursive Endpoint Projection (EPP) for a single role into its local FSM table */
static int EmitOp(AksChoreoEndpoint *ep, const AksChoreoAction *act) {
    if (ep->op_count >= AKS_CHOREO_MAX_ACTIONS) return -1;
    int idx = ep->op_count++;
    ep->ops[idx] = *act;
    return idx;
}

static int ProjectRole(const GlobalNode *g, int role, AksChoreoEndpoint *ep, int next_ip) {
    if (!g) return next_ip;
    if (g->kind == G_COMM) {
        if (g->u.comm.from_role == role) {
            AksChoreoAction a;
            memset(&a, 0, sizeof(a));
            a.kind = CH_ACT_SEND;
            a.peer_role = g->u.comm.to_role;
            snprintf(a.label, sizeof(a.label), "%s", g->u.comm.label);
            snprintf(a.payload_type, sizeof(a.payload_type), "%s", g->u.comm.ptype);
            a.next_ip = next_ip;
            return EmitOp(ep, &a);
        }
        if (g->u.comm.to_role == role) {
            AksChoreoAction a;
            memset(&a, 0, sizeof(a));
            a.kind = CH_ACT_RECV;
            a.peer_role = g->u.comm.from_role;
            snprintf(a.label, sizeof(a.label), "%s", g->u.comm.label);
            snprintf(a.payload_type, sizeof(a.payload_type), "%s", g->u.comm.ptype);
            a.next_ip = next_ip;
            return EmitOp(ep, &a);
        }
        return next_ip;
    }
    if (g->kind == G_SEQ) {
        int cont = next_ip;
        for (int i = g->u.seq.count - 1; i >= 0; i--) {
            cont = ProjectRole(g->u.seq.items[i], role, ep, cont);
            if (cont < 0) return -1;
        }
        return cont;
    }
    if (g->kind == G_CHOICE) {
        int dec = g->u.choice.decider_role;
        int used[AKS_CHOREO_MAX_ROLES] = {0};
        CollectRolesUsed(g, used);
        if (!used[role] && role != dec) {
            return next_ip; /* uninvolved role skips cleanly */
        }

        AksChoreoAction br;
        memset(&br, 0, sizeof(br));
        br.branch_count = g->u.choice.branch_count;
        br.next_ip = next_ip;
        br.choice_id = g->u.choice.choice_id;
        if (role == dec) {
            br.kind = CH_ACT_SELECT;
            br.peer_role = dec;
        } else {
            /* Receiver waits for notification message inside first comm across ALL branches */
            int first_sender = -1;
            for (int b = 0; b < g->u.choice.branch_count; b++) {
                int s_b = dec;
                int rc = FindFirstRoleSender(g->u.choice.branches[b], role, &s_b);
                if (rc < 0) return -1;
                if (rc > 0) {
                    if (first_sender >= 0 && first_sender != s_b) return -1;
                    first_sender = s_b;
                }
            }
            br.kind = CH_ACT_BRANCH;
            br.peer_role = (first_sender >= 0) ? first_sender : dec;
        }
        for (int b = 0; b < g->u.choice.branch_count; b++) {
            snprintf(br.branch_labels[b], sizeof(br.branch_labels[b]), "%s", g->u.choice.branch_labels[b]);
            int tgt = ProjectRole(g->u.choice.branches[b], role, ep, next_ip);
            if (tgt < 0) return -1;
            br.branch_targets[b] = tgt;
        }
        return EmitOp(ep, &br);
    }
    return next_ip;
}

static int ValidateGlobalNode(const GlobalNode *g, int role_count, char *err_out, size_t err_sz) {
    if (!g) return 1;
    if (g->kind == G_SEQ) {
        for (int i = 0; i < g->u.seq.count; i++) {
            if (!ValidateGlobalNode(g->u.seq.items[i], role_count, err_out, err_sz)) return 0;
        }
    } else if (g->kind == G_CHOICE) {
        for (int b = 0; b < g->u.choice.branch_count; b++) {
            if (!CheckBranchKnowledgeOfChoice(g->u.choice.branches[b], g->u.choice.decider_role,
                                              role_count, g->line, err_out, err_sz)) {
                return 0;
            }
            if (!ValidateGlobalNode(g->u.choice.branches[b], role_count, err_out, err_sz)) return 0;
        }
    }
    return 1;
}

/* Symbolic global product-state progress check across all projected endpoints */
typedef struct {
    int ips[AKS_CHOREO_MAX_ROLES];
} GlobalSymState;

static int ExploreProgress(const AksChoreoReport *rep, const GlobalSymState *st,
                           int depth, int *states_visited) {
    if (depth > 128) return 0; /* cyclic non-terminating wait */
    (*states_visited)++;
    int all_end = 1;
    for (int r = 0; r < rep->role_count; r++) {
        int ip = st->ips[r];
        if (rep->endpoints[r].ops[ip].kind != CH_ACT_END) { all_end = 0; break; }
    }
    if (all_end) return 1;

    /* Prioritize resolving any SELECT/BRANCH synchronization first */
    for (int r = 0; r < rep->role_count; r++) {
        const AksChoreoAction *act = &rep->endpoints[r].ops[st->ips[r]];
        if (act->kind == CH_ACT_SELECT) {
            for (int b = 0; b < act->branch_count; b++) {
                GlobalSymState nxt = *st;
                nxt.ips[r] = act->branch_targets[b];
                /* Advance all roles waiting at matching CH_ACT_BRANCH for this exact choice_id */
                for (int o = 0; o < rep->role_count; o++) {
                    if (o == r) continue;
                    const AksChoreoAction *oa = &rep->endpoints[o].ops[nxt.ips[o]];
                    if (oa->kind == CH_ACT_BRANCH && oa->choice_id == act->choice_id &&
                        b < oa->branch_count) {
                        nxt.ips[o] = oa->branch_targets[b];
                    }
                }
                if (!ExploreProgress(rep, &nxt, depth + 1, states_visited)) return 0;
            }
            return 1;
        }
    }

    /* Match synchronous/FIFO SEND <-> RECV pairs between two ready roles */
    for (int r = 0; r < rep->role_count; r++) {
        const AksChoreoAction *sa = &rep->endpoints[r].ops[st->ips[r]];
        if (sa->kind == CH_ACT_SEND) {
            int peer = sa->peer_role;
            const AksChoreoAction *ra = &rep->endpoints[peer].ops[st->ips[peer]];
            if (ra->kind == CH_ACT_RECV && ra->peer_role == r &&
                strcmp(sa->label, ra->label) == 0) {
                GlobalSymState nxt = *st;
                nxt.ips[r] = sa->next_ip;
                nxt.ips[peer] = ra->next_ip;
                return ExploreProgress(rep, &nxt, depth + 1, states_visited);
            }
        }
    }

    return 0; /* Deadlock: non-end roles exist, yet no matching transition is enabled */
}

int AksChoreoCompile(const char *src, AksChoreoReport *report_out) {
    AksChoreoReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!src || !src[0]) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "Empty choreography source");
        if (report_out) *report_out = rep;
        return 0;
    }

    ChoreoParser p;
    memset(&p, 0, sizeof(p));
    p.src = src;
    p.line = 1;

    char kw[32], cname[48];
    if (!ParseIdent(&p, kw, sizeof(kw)) || strcmp(kw, "choreo") != 0 ||
        !ParseIdent(&p, cname, sizeof(cname)) || !ExpectStr(&p, "(")) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "Expected 'choreo Name(Role1, Role2, ...)'");
        if (report_out) *report_out = rep;
        return 0;
    }
    snprintf(rep.choreo_name, sizeof(rep.choreo_name), "%s", cname);

    while (p.src[p.pos] && p.src[p.pos] != ')') {
        if (p.role_count >= AKS_CHOREO_MAX_ROLES) {
            snprintf(rep.error_msg, sizeof(rep.error_msg), "Too many roles (max %d)", AKS_CHOREO_MAX_ROLES);
            if (report_out) *report_out = rep;
            return 0;
        }
        char rname[32];
        if (!ParseIdent(&p, rname, sizeof(rname))) {
            snprintf(rep.error_msg, sizeof(rep.error_msg), "Expected role identifier in header");
            if (report_out) *report_out = rep;
            return 0;
        }
        snprintf(p.roles[p.role_count], sizeof(p.roles[p.role_count]), "%s", rname);
        snprintf(rep.roles[rep.role_count], sizeof(rep.roles[rep.role_count]), "%s", rname);
        snprintf(rep.endpoints[rep.role_count].role_name, sizeof(rep.endpoints[rep.role_count].role_name), "%s", rname);
        p.role_count++;
        rep.role_count++;
        SkipWs(&p);
        if (p.src[p.pos] == ',') p.pos++;
    }
    if (!ExpectStr(&p, ")") || !ExpectStr(&p, "{") || p.role_count < 2) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "Expected '>=2 roles' and '{' choreography body");
        if (report_out) *report_out = rep;
        return 0;
    }

    GlobalNode *root = ParseBlock(&p);
    if (!root || p.has_err) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "%s", p.err[0] ? p.err : "Syntax error");
        FreeGlobalNode(root);
        if (report_out) *report_out = rep;
        return 0;
    }

    if (!ValidateGlobalNode(root, rep.role_count, rep.error_msg, sizeof(rep.error_msg))) {
        FreeGlobalNode(root);
        if (report_out) *report_out = rep;
        return 0;
    }
    rep.knowledge_of_choice_ok = 1;

    /* Endpoint Projection (EPP) for every role */
    GlobalSymState init_st;
    memset(&init_st, 0, sizeof(init_st));
    for (int r = 0; r < rep.role_count; r++) {
        AksChoreoAction end_op;
        memset(&end_op, 0, sizeof(end_op));
        end_op.kind = CH_ACT_END;
        end_op.next_ip = -1;
        int end_idx = EmitOp(&rep.endpoints[r], &end_op); /* index 0 == END */
        int entry = ProjectRole(root, r, &rep.endpoints[r], end_idx);
        if (entry < 0) {
            snprintf(rep.error_msg, sizeof(rep.error_msg), "EPP projection capacity exceeded for role %s", rep.roles[r]);
            FreeGlobalNode(root);
            if (report_out) *report_out = rep;
            return 0;
        }
        init_st.ips[r] = entry;
    }
    FreeGlobalNode(root);

    int visited = 0;
    int prog_ok = ExploreProgress(&rep, &init_st, 0, &visited);
    rep.states_explored = visited;
    rep.progress_verified = prog_ok;
    rep.deadlock_free = prog_ok;
    rep.valid = prog_ok;
    if (!prog_ok && !rep.error_msg[0]) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "Protocol failed deadlock-freedom / progress proof");
    }

    if (report_out) *report_out = rep;
    return rep.valid;
}

typedef struct {
    int  pending;
    int  from_role;
    int  to_role;
    char label[48];
} ChoreoMsgBox;

int AksChoreoExecute(const AksChoreoReport *compiled, const char *branch_choice,
                     AksChoreoReport *exec_report_out) {
    if (!compiled || !compiled->valid) return 0;
    AksChoreoReport rep = *compiled;
    rep.messages_executed = 0;
    if (branch_choice) snprintf(rep.chosen_branch, sizeof(rep.chosen_branch), "%s", branch_choice);

    /* Find entry ips (highest emitted ip or simulate starting at entry: wait - ProjectRole built backwards from end_idx=0,
     * so each endpoint's entry ip is (op_count - 1) ONLY if role had ops, else 0!) */
    /* Wait: note if a choice had multiple branches, highest op index in an endpoint isn't guaranteed to be entry if a role skipped the choice!
     * Actually ProjectRole emits children BEFORE parent node, so for any role, its root call returns its LAST emitted op index (op_count - 1) OR 0 if it emitted nothing! */
    int ips[AKS_CHOREO_MAX_ROLES];
    for (int r = 0; r < rep.role_count; r++) {
        ips[r] = rep.endpoints[r].op_count > 1 ? (rep.endpoints[r].op_count - 1) : 0;
    }

    ChoreoMsgBox boxes[AKS_CHOREO_MAX_ROLES][AKS_CHOREO_MAX_ROLES];
    memset(boxes, 0, sizeof(boxes));

    int safety = 512;
    while (safety-- > 0) {
        int all_done = 1;
        for (int r = 0; r < rep.role_count; r++) {
            if (rep.endpoints[r].ops[ips[r]].kind != CH_ACT_END) { all_done = 0; break; }
        }
        if (all_done) {
            if (exec_report_out) *exec_report_out = rep;
            return 1;
        }

        int progressed = 0;
        for (int r = 0; r < rep.role_count; r++) {
            const AksChoreoAction *act = &rep.endpoints[r].ops[ips[r]];
            if (act->kind == CH_ACT_SELECT) {
                int bsel = 0;
                if (branch_choice && branch_choice[0]) {
                    for (int b = 0; b < act->branch_count; b++) {
                        if (strcmp(act->branch_labels[b], branch_choice) == 0) { bsel = b; break; }
                    }
                }
                snprintf(rep.chosen_branch, sizeof(rep.chosen_branch), "%s", act->branch_labels[bsel]);
                ips[r] = act->branch_targets[bsel];
                for (int o = 0; o < rep.role_count; o++) {
                    if (o == r) continue;
                    const AksChoreoAction *oa = &rep.endpoints[o].ops[ips[o]];
                    if (oa->kind == CH_ACT_BRANCH && oa->choice_id == act->choice_id &&
                        bsel < oa->branch_count) {
                        ips[o] = oa->branch_targets[bsel];
                    }
                }
                progressed = 1;
                break;
            } else if (act->kind == CH_ACT_SEND) {
                int to = act->peer_role;
                if (!boxes[r][to].pending) {
                    boxes[r][to].pending = 1;
                    boxes[r][to].from_role = r;
                    boxes[r][to].to_role = to;
                    snprintf(boxes[r][to].label, sizeof(boxes[r][to].label), "%s", act->label);
                    ips[r] = act->next_ip;
                    rep.messages_executed++;
                    progressed = 1;
                }
            } else if (act->kind == CH_ACT_RECV) {
                int from = act->peer_role;
                if (boxes[from][r].pending) {
                    if (strcmp(boxes[from][r].label, act->label) != 0) {
                        snprintf(rep.error_msg, sizeof(rep.error_msg),
                                 "Typestate error on %s: expected '%s', received '%s'",
                                 rep.roles[r], act->label, boxes[from][r].label);
                        if (exec_report_out) *exec_report_out = rep;
                        return 0;
                    }
                    boxes[from][r].pending = 0;
                    ips[r] = act->next_ip;
                    progressed = 1;
                }
            }
        }
        if (!progressed) {
            snprintf(rep.error_msg, sizeof(rep.error_msg), "Runtime session stalled before END");
            if (exec_report_out) *exec_report_out = rep;
            return 0;
        }
    }

    snprintf(rep.error_msg, sizeof(rep.error_msg), "Session step bound exceeded");
    if (exec_report_out) *exec_report_out = rep;
    return 0;
}

int AksChoreoTestTypestateReject(const AksChoreoReport *compiled) {
    if (!compiled || !compiled->valid) return 0;
    /* Clone and inject wrong message label into first SEND to verify runtime typestate catches protocol violation */
    AksChoreoReport mut = *compiled;
    int injected = 0;
    for (int r = 0; r < mut.role_count && !injected; r++) {
        for (int i = 0; i < mut.endpoints[r].op_count; i++) {
            if (mut.endpoints[r].ops[i].kind == CH_ACT_SEND) {
                snprintf(mut.endpoints[r].ops[i].label,
                         sizeof(mut.endpoints[r].ops[i].label), "__CORRUPT_MSG");
                injected = 1;
                break;
            }
        }
    }
    if (!injected) return 0;
    AksChoreoReport out = {0};
    int exec_ok = AksChoreoExecute(&mut, NULL, &out);
    return !exec_ok; /* returns 1 if typestate verifier properly rejected corrupted message */
}
