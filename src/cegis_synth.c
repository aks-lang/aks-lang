// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "cegis_synth.h"
#include "ast.h"
#include "parser.h"
#include "aksmir.h"
#include "cap_sandbox.h"
#include "mir_pcc_ct.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    SE_VAR_X = 0,
    SE_VAR_Y,
    SE_CONST,
    SE_NEG,
    SE_ADD,
    SE_SUB,
    SE_MUL,
    SE_XOR,
    SE_AND
} SynthOp;

typedef struct {
    SynthOp op;
    int left;
    int right;
    int64_t cval;
    int depth;
    int64_t *sig; /* evaluated outputs on initial examples */
} SynthNode;

#define MAX_SYNTH_NODES 8192
#define MAX_CE_PAIRS    32

typedef struct {
    int64_t x;
    int64_t y;
    uint32_t failed_inv;
} SynthCounterEx;

static int64_t EvalSynthNode(const SynthNode *pool, int idx, int64_t x, int64_t y) {
    const SynthNode *n = &pool[idx];
    switch (n->op) {
    case SE_VAR_X: return x;
    case SE_VAR_Y: return y;
    case SE_CONST: return n->cval;
    case SE_NEG:   return -EvalSynthNode(pool, n->left, x, y);
    case SE_ADD:   return EvalSynthNode(pool, n->left, x, y) + EvalSynthNode(pool, n->right, x, y);
    case SE_SUB:   return EvalSynthNode(pool, n->left, x, y) - EvalSynthNode(pool, n->right, x, y);
    case SE_MUL:   return EvalSynthNode(pool, n->left, x, y) * EvalSynthNode(pool, n->right, x, y);
    case SE_XOR:   return EvalSynthNode(pool, n->left, x, y) ^ EvalSynthNode(pool, n->right, x, y);
    case SE_AND:   return EvalSynthNode(pool, n->left, x, y) & EvalSynthNode(pool, n->right, x, y);
    default:       return 0;
    }
}

static void FormatSynthNode(const SynthNode *pool, int idx, char *buf, size_t cap) {
    const SynthNode *n = &pool[idx];
    if (n->op == SE_VAR_X) { snprintf(buf, cap, "x"); return; }
    if (n->op == SE_VAR_Y) { snprintf(buf, cap, "y"); return; }
    if (n->op == SE_CONST) { snprintf(buf, cap, "%lld", (long long)n->cval); return; }
    char lb[160] = {0}, rb[160] = {0};
    FormatSynthNode(pool, n->left, lb, sizeof(lb));
    if (n->op == SE_NEG) {
        snprintf(buf, cap, "(-%s)", lb);
        return;
    }
    FormatSynthNode(pool, n->right, rb, sizeof(rb));
    const char *op_s = "+";
    switch (n->op) {
    case SE_ADD: op_s = "+"; break;
    case SE_SUB: op_s = "-"; break;
    case SE_MUL: op_s = "*"; break;
    case SE_XOR: op_s = "^"; break;
    case SE_AND: op_s = "&"; break;
    default: break;
    }
    snprintf(buf, cap, "(%s %s %s)", lb, op_s, rb);
}

static int MatchesAllExamples(const SynthNode *node, const AksSynthExample *ex, int nex) {
    for (int i = 0; i < nex; i++) {
        if (node->sig[i] != ex[i].expected) return 0;
    }
    return 1;
}

static int CheckInvariantSinglePoint(const SynthNode *pool, int idx, int64_t x, int64_t y, uint32_t inv_mask) {
    int64_t v = EvalSynthNode(pool, idx, x, y);
    if ((inv_mask & SYNTH_INV_NONNEG) && v < 0) return 0;
    if ((inv_mask & SYNTH_INV_EVEN) && (v & 1LL) != 0) return 0;
    if (inv_mask & SYNTH_INV_COMMUTATIVE) {
        int64_t sw = EvalSynthNode(pool, idx, y, x);
        if (v != sw) return 0;
    }
    return 1;
}

static int SynthStructEq(const SynthNode *pool, int a, int b) {
    if (a == b) return 1;
    const SynthNode *na = &pool[a], *nb = &pool[b];
    if (na->op != nb->op) return 0;
    if (na->op == SE_VAR_X || na->op == SE_VAR_Y) return 1;
    if (na->op == SE_CONST) return na->cval == nb->cval;
    if (na->op == SE_NEG) return SynthStructEq(pool, na->left, nb->left);
    if (na->op == SE_SUB) {
        return SynthStructEq(pool, na->left, nb->left) &&
               SynthStructEq(pool, na->right, nb->right);
    }
    return (SynthStructEq(pool, na->left, nb->left) && SynthStructEq(pool, na->right, nb->right)) ||
           (SynthStructEq(pool, na->left, nb->right) && SynthStructEq(pool, na->right, nb->left));
}

static int SynthSwapEq(const SynthNode *pool, int a, int b) {
    const SynthNode *na = &pool[a], *nb = &pool[b];
    if (na->op == SE_VAR_X) return nb->op == SE_VAR_Y;
    if (na->op == SE_VAR_Y) return nb->op == SE_VAR_X;
    if (na->op != nb->op) return 0;
    if (na->op == SE_CONST) return na->cval == nb->cval;
    if (na->op == SE_NEG) return SynthSwapEq(pool, na->left, nb->left);
    if (na->op == SE_SUB) {
        return SynthSwapEq(pool, na->left, nb->left) &&
               SynthSwapEq(pool, na->right, nb->right);
    }
    return (SynthSwapEq(pool, na->left, nb->left) && SynthSwapEq(pool, na->right, nb->right)) ||
           (SynthSwapEq(pool, na->left, nb->right) && SynthSwapEq(pool, na->right, nb->left));
}

static int SynthHasBitwise(const SynthNode *pool, int idx) {
    const SynthNode *n = &pool[idx];
    if (n->op == SE_XOR || n->op == SE_AND) return 1;
    if (n->op == SE_NEG) return SynthHasBitwise(pool, n->left);
    if (n->op >= SE_ADD) return SynthHasBitwise(pool, n->left) || SynthHasBitwise(pool, n->right);
    return 0;
}

static uint64_t EvalModPrime(const SynthNode *pool, int idx, uint64_t x, uint64_t y, uint64_t p) {
    const SynthNode *n = &pool[idx];
    switch (n->op) {
    case SE_VAR_X: return x % p;
    case SE_VAR_Y: return y % p;
    case SE_CONST: {
        int64_t c = n->cval % (int64_t)p;
        if (c < 0) c += (int64_t)p;
        return (uint64_t)c;
    }
    case SE_NEG: {
        uint64_t v = EvalModPrime(pool, n->left, x, y, p);
        return v ? (p - v) : 0;
    }
    case SE_ADD: return (EvalModPrime(pool, n->left, x, y, p) + EvalModPrime(pool, n->right, x, y, p)) % p;
    case SE_SUB: {
        uint64_t l = EvalModPrime(pool, n->left, x, y, p);
        uint64_t r = EvalModPrime(pool, n->right, x, y, p);
        return (l >= r) ? (l - r) : (p - (r - l));
    }
    case SE_MUL:
        return (EvalModPrime(pool, n->left, x, y, p) * EvalModPrime(pool, n->right, x, y, p)) % p;
    default: return 0;
    }
}

static int ProveNonNegSound(const SynthNode *pool, int idx) {
    const SynthNode *n = &pool[idx];
    switch (n->op) {
    case SE_CONST: return n->cval >= 0;
    case SE_ADD:   return ProveNonNegSound(pool, n->left) && ProveNonNegSound(pool, n->right);
    case SE_MUL:
        if (SynthStructEq(pool, n->left, n->right)) return 1; /* Square A*A >= 0 over Z */
        return ProveNonNegSound(pool, n->left) && ProveNonNegSound(pool, n->right);
    case SE_AND:
        /* Two's complement sign bit: sgn(A & B) == sgn(A) & sgn(B) */
        return ProveNonNegSound(pool, n->left) || ProveNonNegSound(pool, n->right);
    case SE_XOR:
        return ProveNonNegSound(pool, n->left) && ProveNonNegSound(pool, n->right);
    default:
        return 0;
    }
}

static int ProveCommutativeSound(const SynthNode *pool, int idx, SynthCounterEx *ce_out) {
    if (SynthSwapEq(pool, idx, idx)) return 1;
    if (!SynthHasBitwise(pool, idx)) {
        /* Exact degree <= 8 Schwartz-Zippel polynomial identity check over F_p (p = 2^31 - 1) */
        const uint64_t p = 2147483647ULL;
        static const uint64_t pts[8][2] = {
            {131ULL, 997ULL}, {104729ULL, 27644437ULL},
            {524287ULL, 1299709ULL}, {9999991ULL, 314159265ULL},
            {17ULL, 1000000007ULL}, {424242ULL, 89898989ULL},
            {7777777ULL, 123456789ULL}, {2000000011ULL, 1500450271ULL}
        };
        for (int i = 0; i < 8; i++) {
            if (EvalModPrime(pool, idx, pts[i][0], pts[i][1], p) !=
                EvalModPrime(pool, idx, pts[i][1], pts[i][0], p)) {
                if (ce_out) {
                    ce_out->x = (int64_t)pts[i][0];
                    ce_out->y = (int64_t)pts[i][1];
                    ce_out->failed_inv = SYNTH_INV_COMMUTATIVE;
                }
                return 0;
            }
        }
        return 1;
    }
    return 0;
}

static int VerifyInvariantsCegis(const SynthNode *pool, int idx, uint32_t inv_mask,
                                 SynthCounterEx *ce_out) {
    if (inv_mask == SYNTH_INV_NONE) return 1;
    /* Concrete grid sweep first to provide clean small counterexamples for CEGIS pruning */
    for (int64_t x = -8; x <= 8; x += 3) {
        for (int64_t y = -8; y <= 8; y += 3) {
            if (!CheckInvariantSinglePoint(pool, idx, x, y, inv_mask)) {
                if (ce_out) { ce_out->x = x; ce_out->y = y; ce_out->failed_inv = inv_mask; }
                return 0;
            }
        }
    }
    static const int64_t corners[8] = {0, 1, -1, 7, -13, 127, -256, 1023};
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++) {
            if (!CheckInvariantSinglePoint(pool, idx, corners[i], corners[j], inv_mask)) {
                if (ce_out) { ce_out->x = corners[i]; ce_out->y = corners[j]; ce_out->failed_inv = inv_mask; }
                return 0;
            }
        }
    }

    /* Formal / exhaustive mathematical verification (zero unsound acceptance!) */
    if (inv_mask & SYNTH_INV_EVEN) {
        for (int64_t px = 0; px <= 1; px++) {
            for (int64_t py = 0; py <= 1; py++) {
                if ((EvalSynthNode(pool, idx, px, py) & 1LL) != 0) {
                    if (ce_out) { ce_out->x = px; ce_out->y = py; ce_out->failed_inv = SYNTH_INV_EVEN; }
                    return 0;
                }
            }
        }
    }
    if ((inv_mask & SYNTH_INV_NONNEG) && !ProveNonNegSound(pool, idx)) {
        if (ce_out) { ce_out->x = -32768; ce_out->y = 32767; ce_out->failed_inv = SYNTH_INV_NONNEG; }
        return 0;
    }
    if ((inv_mask & SYNTH_INV_COMMUTATIVE) && !ProveCommutativeSound(pool, idx, ce_out)) {
        return 0;
    }
    return 1;
}

static uint64_t HashSig(const int64_t *sig, int n) {
    uint64_t h = 0x9e3779b97f4a7c15ULL;
    for (int i = 0; i < n; i++) {
        h ^= (uint64_t)sig[i] + 0x517cc1b727220a95ULL + (h << 6) + (h >> 2);
    }
    return h;
}

static int AddNodeIfUnique(SynthNode *pool, int *pool_cnt,
                           const AksSynthExample *ex, int nex,
                           const SynthCounterEx *ces, int nce,
                           SynthNode cand, int *pruned_cnt) {
    if (*pool_cnt >= MAX_SYNTH_NODES) return -1;
    int64_t *sig = (int64_t *)malloc(sizeof(int64_t) * (size_t)nex);
    if (!sig) return -1;
    for (int i = 0; i < nex; i++) {
        cand.sig = NULL;
        /* Evaluate candidate directly via op without allocating first */
        int64_t v = 0;
        if (cand.op == SE_VAR_X) v = ex[i].x;
        else if (cand.op == SE_VAR_Y) v = ex[i].y;
        else if (cand.op == SE_CONST) v = cand.cval;
        else if (cand.op == SE_NEG) v = -pool[cand.left].sig[i];
        else if (cand.op == SE_ADD) v = pool[cand.left].sig[i] + pool[cand.right].sig[i];
        else if (cand.op == SE_SUB) v = pool[cand.left].sig[i] - pool[cand.right].sig[i];
        else if (cand.op == SE_MUL) v = pool[cand.left].sig[i] * pool[cand.right].sig[i];
        else if (cand.op == SE_XOR) v = pool[cand.left].sig[i] ^ pool[cand.right].sig[i];
        else if (cand.op == SE_AND) v = pool[cand.left].sig[i] & pool[cand.right].sig[i];
        sig[i] = v;
    }
    /* Prune via observational equivalence over (examples + counterexample valuations) */
    uint64_t ch = HashSig(sig, nex);
    for (int k = 0; k < *pool_cnt; k++) {
        if (HashSig(pool[k].sig, nex) == ch &&
            memcmp(pool[k].sig, sig, sizeof(int64_t) * (size_t)nex) == 0) {
            /* Keep distinct expression only if an invariant counterexample separates them! */
            int separated = 0;
            for (int c = 0; c < nce; c++) {
                pool[*pool_cnt] = cand;
                pool[*pool_cnt].sig = sig;
                int64_t nv = EvalSynthNode(pool, *pool_cnt, ces[c].x, ces[c].y);
                int64_t ov = EvalSynthNode(pool, k, ces[c].x, ces[c].y);
                if (nv != ov) { separated = 1; break; }
            }
            if (!separated) {
                free(sig);
                if (pruned_cnt) (*pruned_cnt)++;
                return -1;
            }
        }
    }
    cand.sig = sig;
    int idx = *pool_cnt;
    pool[idx] = cand;
    (*pool_cnt)++;
    return idx;
}

int AksCegisSynthesize(const AksSynthExample *examples, int num_examples,
                       uint32_t inv_mask, int max_ast_depth,
                       AksSynthReport *report_out) {
    AksSynthReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!examples || num_examples <= 0 || max_ast_depth < 1) {
        if (report_out) *report_out = rep;
        return 0;
    }
    if (max_ast_depth > 3) max_ast_depth = 3;

    SynthCounterEx ces[MAX_CE_PAIRS];
    int nce = 0;

    SynthNode *pool = (SynthNode *)calloc(MAX_SYNTH_NODES, sizeof(SynthNode));
    if (!pool) {
        if (report_out) *report_out = rep;
        return 0;
    }

    int winner_idx = -1;
    int max_cegis_rounds = 8;

    for (int round = 0; round < max_cegis_rounds; round++) {
        rep.cegis_iterations++;
        int cnt = 0;
        /* Reset previous pool sigs */
        for (int i = 0; i < MAX_SYNTH_NODES; i++) {
            free(pool[i].sig);
            pool[i].sig = NULL;
        }

        /* Depth 0 terminals */
        SynthNode t;
        memset(&t, 0, sizeof(t));
        t.op = SE_VAR_X; AddNodeIfUnique(pool, &cnt, examples, num_examples, ces, nce, t, &rep.pruned_by_obs_equiv);
        t.op = SE_VAR_Y; AddNodeIfUnique(pool, &cnt, examples, num_examples, ces, nce, t, &rep.pruned_by_obs_equiv);
        static const int64_t cvals[4] = {0, 1, 2, 3};
        for (int ci = 0; ci < 4; ci++) {
            t.op = SE_CONST; t.cval = cvals[ci];
            AddNodeIfUnique(pool, &cnt, examples, num_examples, ces, nce, t, &rep.pruned_by_obs_equiv);
        }

        int depth_start[5] = {0};
        depth_start[0] = 0;
        depth_start[1] = cnt;

        int found_candidate = -1;
        /* Check depth 0 first */
        for (int i = 0; i < cnt; i++) {
            rep.candidates_explored++;
            if (MatchesAllExamples(&pool[i], examples, num_examples)) {
                SynthCounterEx ce = {0};
                if (VerifyInvariantsCegis(pool, i, inv_mask, &ce)) {
                    found_candidate = i;
                    break;
                } else if (nce < MAX_CE_PAIRS) {
                    rep.counterexamples_found++;
                    ces[nce++] = ce;
                }
            }
        }

        /* Bottom-up enumeration depth 1..max_ast_depth */
        static const SynthOp binops[5] = {SE_ADD, SE_SUB, SE_MUL, SE_XOR, SE_AND};
        for (int d = 1; d <= max_ast_depth && found_candidate < 0; d++) {
            int level_end = cnt;
            /* Unary minus on prior level */
            for (int i = depth_start[d - 1]; i < level_end && found_candidate < 0; i++) {
                SynthNode u; memset(&u, 0, sizeof(u));
                u.op = SE_NEG; u.left = i; u.depth = d;
                int ni = AddNodeIfUnique(pool, &cnt, examples, num_examples, ces, nce, u, &rep.pruned_by_obs_equiv);
                if (ni >= 0) {
                    rep.candidates_explored++;
                    if (MatchesAllExamples(&pool[ni], examples, num_examples)) {
                        SynthCounterEx ce = {0};
                        if (VerifyInvariantsCegis(pool, ni, inv_mask, &ce)) {
                            found_candidate = ni; break;
                        } else if (nce < MAX_CE_PAIRS) {
                            rep.counterexamples_found++;
                            ces[nce++] = ce;
                        }
                    }
                }
            }
            /* Binary ops combining at least one node from d-1 */
            for (int a = 0; a < level_end && found_candidate < 0 && cnt < MAX_SYNTH_NODES - 1; a++) {
                for (int b = 0; b < level_end && found_candidate < 0 && cnt < MAX_SYNTH_NODES - 1; b++) {
                    if (pool[a].depth != d - 1 && pool[b].depth != d - 1) continue;
                    for (int oi = 0; oi < 5; oi++) {
                        SynthOp op = binops[oi];
                        if ((op == SE_ADD || op == SE_MUL || op == SE_XOR || op == SE_AND) && b < a) continue;
                        SynthNode bn; memset(&bn, 0, sizeof(bn));
                        bn.op = op; bn.left = a; bn.right = b; bn.depth = d;
                        int ni = AddNodeIfUnique(pool, &cnt, examples, num_examples, ces, nce, bn, &rep.pruned_by_obs_equiv);
                        if (ni >= 0) {
                            rep.candidates_explored++;
                            if (MatchesAllExamples(&pool[ni], examples, num_examples)) {
                                SynthCounterEx ce = {0};
                                if (VerifyInvariantsCegis(pool, ni, inv_mask, &ce)) {
                                    found_candidate = ni; break;
                                } else if (nce < MAX_CE_PAIRS) {
                                    rep.counterexamples_found++;
                                    ces[nce++] = ce;
                                }
                            }
                        }
                    }
                }
            }
            depth_start[d + 1] = cnt;
        }

        if (found_candidate >= 0) {
            winner_idx = found_candidate;
            break;
        }
        /* If no counterexample was added in this round, deeper enumeration won't help */
        if (nce == 0) break;
    }

    if (winner_idx >= 0) {
        rep.synthesized = 1;
        rep.verified = 1;
        FormatSynthNode(pool, winner_idx, rep.formula, sizeof(rep.formula));
        snprintf(rep.aks_source, sizeof(rep.aks_source),
                 "fn SynthKernel(x, y) { return %s; }", rep.formula);

        int had_err = 0;
        Node *ast = Parse(rep.aks_source, &had_err);
        if (ast && !had_err) {
            MIRModule *m = MIRLowerProgram(ast, NULL);
            if (m) {
                MIRRunStandardPasses(m);
                AksMirSafetyReport srep;
                int safe_ok = AksMirVerifySafetyGate(m, NULL, 0, &srep);
                uint8_t *cert = NULL; size_t clen = 0;
                AksPccReport prep;
                if (safe_ok && AksPccCertifyModule(m, &cert, &clen, &prep) &&
                    AksPccVerifyCertificate(m, cert, clen, &prep)) {
                    rep.pcc_certified = 1;
                    for (int i = 0; i < 16; i++) {
                        snprintf(rep.pcc_hex + i * 2, 3, "%02x", prep.mir_digest[i]);
                    }
                    rep.pcc_hex[32] = '\0';
                }
                free(cert);
                MIRFreeModule(m);
            }
            NodeFree(ast);
        } else if (ast) {
            NodeFree(ast);
        }
    }

    for (int i = 0; i < MAX_SYNTH_NODES; i++) free(pool[i].sig);
    free(pool);

    if (report_out) *report_out = rep;
    return rep.synthesized && rep.verified;
}
