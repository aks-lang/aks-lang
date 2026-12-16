// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"
#include "ephemeral_epoch.h"
#include "parser.h"
#include "ast.h"
#include "crypto_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static CRITICAL_SECTION g_epoch_cs;
static volatile LONG g_epoch_cs_init = 0;
static inline void EpochLock(void) {
    if (g_epoch_cs_init == 0) {
        if (InterlockedCompareExchange(&g_epoch_cs_init, 1, 0) == 0) {
            InitializeCriticalSection(&g_epoch_cs);
            g_epoch_cs_init = 2;
        } else {
            while (g_epoch_cs_init != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&g_epoch_cs);
}
static inline void EpochUnlock(void) { LeaveCriticalSection(&g_epoch_cs); }
#else
#include <pthread.h>
static pthread_mutex_t g_epoch_mtx = PTHREAD_MUTEX_INITIALIZER;
static inline void EpochLock(void) { pthread_mutex_lock(&g_epoch_mtx); }
static inline void EpochUnlock(void) { pthread_mutex_unlock(&g_epoch_mtx); }
#endif

/* Static Ephemeral Lifetime Escape Checker */

typedef struct {
    char name[64];
    int  is_ephemeral;
    int  scope_depth;
} EphVar;

typedef struct {
    EphVar vars[128];
    int    count;
    int    scope_depth;
    int    violations;
    int    first_line;
    char   first_reason[128];
} EphCtx;

static int IsEphName(const char *s) {
    return s && (strncmp(s, "eph_", 4) == 0 || strncmp(s, "ephemeral_", 10) == 0);
}

static EphVar *FindOrAddEph(EphCtx *c, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < c->count; i++) {
        if (strcmp(c->vars[i].name, name) == 0) return &c->vars[i];
    }
    if (c->count >= 128) return NULL;
    EphVar *v = &c->vars[c->count++];
    memset(v, 0, sizeof(*v));
    snprintf(v->name, sizeof(v->name), "%s", name);
    v->scope_depth = c->scope_depth;
    return v;
}

static int ExprUsesEphemeral(const EphCtx *c, const Node *n) {
    if (!n) return 0;
    if (n->type == NIDENT) {
        if (IsEphName(n->sval)) return 1;
        for (int i = 0; i < c->count; i++) {
            if (strcmp(c->vars[i].name, n->sval) == 0 && c->vars[i].is_ephemeral) return 1;
        }
        return 0;
    }
    if (n->type == NCALL) {
        const char *fn = (n->call.callee && n->call.callee->type == NIDENT) ? n->call.callee->sval : "";
        if (strcmp(fn, "EpochStoreStr") == 0 || strcmp(fn, "EpochReadStr") == 0) return 1;
        for (int i = 0; i < n->call.argc; i++) {
            if (ExprUsesEphemeral(c, n->call.args[i])) return 1;
        }
        return 0;
    }
    if (n->type == NBINOP) {
        return ExprUsesEphemeral(c, n->binop.left) || ExprUsesEphemeral(c, n->binop.right);
    }
    return 0;
}

static void CheckEphStmt(EphCtx *c, const Node *n) {
    if (!n) return;
    switch (n->type) {
        case NPROGRAM:
        case NBLOCK: {
            c->scope_depth++;
            for (int i = 0; i < n->block.count; i++) CheckEphStmt(c, n->block.stmts[i]);
            c->scope_depth--;
            break;
        }
        case NFNDECL: {
            c->scope_depth++;
            for (int i = 0; i < n->fn.pc; i++) {
                if (IsEphName(n->fn.pnames[i])) {
                    EphVar *v = FindOrAddEph(c, n->fn.pnames[i]);
                    if (v) v->is_ephemeral = 1;
                }
            }
            CheckEphStmt(c, n->fn.body);
            c->scope_depth--;
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            int eph = ExprUsesEphemeral(c, n->decl.init) || IsEphName(n->decl.name);
            EphVar *v = FindOrAddEph(c, n->decl.name);
            if (v) v->is_ephemeral = eph;
            break;
        }
        case NASSIGN:
            if (n->assign.target && n->assign.target->type == NIDENT) {
                int rhs_eph = ExprUsesEphemeral(c, n->assign.value);
                if (rhs_eph && !IsEphName(n->assign.target->sval)) {
                    EphVar *lhs = FindOrAddEph(c, n->assign.target->sval);
                    if (lhs && lhs->scope_depth < c->scope_depth && !lhs->is_ephemeral) {
                        c->violations++;
                        if (c->first_line == 0) {
                            c->first_line = n->line;
                            snprintf(c->first_reason, sizeof(c->first_reason),
                                     "Ephemeral data escapes inner epoch into outer variable '%s'",
                                     n->assign.target->sval);
                        }
                    } else if (lhs) {
                        lhs->is_ephemeral = 1;
                    }
                }
            }
            break;
        case NRETURN:
            if (ExprUsesEphemeral(c, n->single.expr)) {
                c->violations++;
                if (c->first_line == 0) {
                    c->first_line = n->line;
                    snprintf(c->first_reason, sizeof(c->first_reason),
                             "Ephemeral epoch data returned across epoch boundary");
                }
            }
            break;
        case NIF:
            CheckEphStmt(c, n->ifn.then);
            CheckEphStmt(c, n->ifn.els);
            break;
        case NWHILE:
            CheckEphStmt(c, n->whilen.body);
            break;
        case NFOR:
            CheckEphStmt(c, n->forn.init);
            CheckEphStmt(c, n->forn.body);
            break;
        case NFORIN:
            CheckEphStmt(c, n->forin.body);
            break;
        case NMATCH:
            for (int i = 0; i < n->match.count; i++) CheckEphStmt(c, n->match.bodies[i]);
            break;
        case NTRYCATCH:
            CheckEphStmt(c, n->trycatch.tryblock);
            CheckEphStmt(c, n->trycatch.catchblock);
            CheckEphStmt(c, n->trycatch.finallyblock);
            break;
        case NEXPRSTMT:
            if (n->single.expr && n->single.expr->type == NCALL) {
                const Node *cl = n->single.expr;
                const char *fn = (cl->call.callee && cl->call.callee->type == NIDENT) ? cl->call.callee->sval : "";
                if (strcmp(fn, "print") == 0 || strcmp(fn, "println") == 0) {
                    for (int i = 0; i < cl->call.argc; i++) {
                        if (ExprUsesEphemeral(c, cl->call.args[i])) {
                            c->violations++;
                            if (c->first_line == 0) {
                                c->first_line = n->line;
                                snprintf(c->first_reason, sizeof(c->first_reason),
                                         "Ephemeral data leaked to external I/O (%s)", fn);
                            }
                        }
                    }
                }
            }
            break;
        default:
            break;
    }
}

int AksEpochVerifyAstNode(const struct Node *n, AksEpochVerifyReport *report_out) {
    AksEpochVerifyReport rep;
    memset(&rep, 0, sizeof(rep));
    EphCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    CheckEphStmt(&ctx, (const Node *)n);
    int tracked = 0;
    for (int i = 0; i < ctx.count; i++) if (ctx.vars[i].is_ephemeral) tracked++;
    rep.ephemeral_vars_tracked = tracked;
    rep.escape_violations = ctx.violations;
    rep.first_violation_line = ctx.first_line;
    snprintf(rep.first_violation, sizeof(rep.first_violation), "%s", ctx.first_reason);
    rep.safe = (ctx.violations == 0) ? 1 : 0;
    if (report_out) *report_out = rep;
    return rep.safe;
}

int AksEpochVerifyCode(const char *src, AksEpochVerifyReport *report_out) {
    AksEpochVerifyReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!src || !src[0]) return 0;
    int perr = 0;
    Node *ast = Parse(src, &perr);
    if (!ast || perr) {
        if (ast) NodeFree(ast);
        snprintf(rep.first_violation, sizeof(rep.first_violation), "Parse error");
        if (report_out) *report_out = rep;
        return 0;
    }
    int ok = AksEpochVerifyAstNode(ast, report_out);
    NodeFree(ast);
    return ok;
}

/* Encrypted Epoch Store & O(1) Erasure */

#define MAX_EPOCHS 32

typedef struct {
    int      allocated;
    uint8_t  nonce[16];
    uint8_t  mac[32];
    uint8_t *cipher;
    size_t   len;
} EpochItem;

typedef struct {
    int       active;
    uint32_t  epoch_id;
    uint32_t  generation;
    uint8_t   root_key[32];
    EpochItem items[AKS_MAX_EPOCH_ITEMS];
    int       item_count;
} EpochSlot;

static EpochSlot g_epochs[MAX_EPOCHS];
static uint32_t g_next_epoch_id = 1;

static void EpochXorStream(const uint8_t root_key[32], const uint8_t nonce[16],
                           uint32_t item_id, const uint8_t *in, uint8_t *out, size_t len) {
    size_t off = 0;
    uint32_t blk = 0;
    while (off < len) {
        uint8_t seed[32 + 16 + 8];
        memcpy(seed, root_key, 32);
        memcpy(seed + 32, nonce, 16);
        memcpy(seed + 48, &item_id, 4);
        memcpy(seed + 52, &blk, 4);
        uint8_t ks[32];
        Blake2b(seed, sizeof(seed), ks, 32);
        size_t take = (len - off < 32) ? (len - off) : 32;
        for (size_t i = 0; i < take; i++) out[off + i] = (uint8_t)(in[off + i] ^ ks[i]);
        AksCryptoSecureZero(ks, sizeof(ks));
        AksCryptoSecureZero(seed, sizeof(seed));
        off += take;
        blk++;
    }
}

static void ComputeItemMac(const uint8_t root_key[32], const uint8_t nonce[16],
                           uint32_t item_id, const uint8_t *cipher, size_t len, uint8_t out_mac[32]) {
    size_t buf_sz = 32 + 16 + 4 + len;
    uint8_t *buf = (uint8_t *)malloc(buf_sz);
    if (!buf) { memset(out_mac, 0, 32); return; }
    memcpy(buf, root_key, 32);
    memcpy(buf + 32, nonce, 16);
    memcpy(buf + 48, &item_id, 4);
    if (len > 0 && cipher) memcpy(buf + 52, cipher, len);
    Blake2b(buf, buf_sz, out_mac, 32);
    AksCryptoSecureZero(buf, buf_sz);
    free(buf);
}

int AksEpochCreate(void) {
    EpochLock();
    int h = -1;
    for (int i = 0; i < MAX_EPOCHS; i++) {
        if (!g_epochs[i].active) { h = i; break; }
    }
    if (h >= 0) {
        EpochSlot *es = &g_epochs[h];
        uint32_t prev_gen = es->generation;
        memset(es, 0, sizeof(*es));
        es->active = 1;
        es->epoch_id = g_next_epoch_id++;
        es->generation = prev_gen + 1;
        AksCryptoRandomBytes(es->root_key, 32);
    }
    EpochUnlock();
    return h;
}

int AksEpochStoreStr(int epoch_handle, const char *plaintext) {
    if (!plaintext) return -1;
    size_t len = strlen(plaintext);
    EpochLock();
    if (epoch_handle < 0 || epoch_handle >= MAX_EPOCHS || !g_epochs[epoch_handle].active) {
        EpochUnlock();
        return -1;
    }
    EpochSlot *es = &g_epochs[epoch_handle];
    if (es->item_count >= AKS_MAX_EPOCH_ITEMS) {
        EpochUnlock();
        return -1;
    }
    int idx = es->item_count;
    EpochItem *it = &es->items[idx];
    uint8_t *ct = (uint8_t *)malloc(len > 0 ? len : 1);
    if (!ct) { EpochUnlock(); return -1; }
    AksCryptoRandomBytes(it->nonce, 16);
    EpochXorStream(es->root_key, it->nonce, (uint32_t)idx, (const uint8_t *)plaintext, ct, len);
    ComputeItemMac(es->root_key, it->nonce, (uint32_t)idx, ct, len, it->mac);
    it->cipher = ct;
    it->len = len;
    it->allocated = 1;
    es->item_count++;
    EpochUnlock();
    return idx;
}

int AksEpochReadStr(int epoch_handle, int item_idx, char *out_buf, size_t out_sz) {
    if (!out_buf || out_sz == 0) return 0;
    out_buf[0] = '\0';
    EpochLock();
    if (epoch_handle < 0 || epoch_handle >= MAX_EPOCHS || !g_epochs[epoch_handle].active) {
        EpochUnlock();
        return 0;
    }
    EpochSlot *es = &g_epochs[epoch_handle];
    if (item_idx < 0 || item_idx >= es->item_count || !es->items[item_idx].allocated) {
        EpochUnlock();
        return 0;
    }
    EpochItem *it = &es->items[item_idx];
    uint8_t mac[32];
    ComputeItemMac(es->root_key, it->nonce, (uint32_t)item_idx, it->cipher, it->len, mac);
    if (!AksCryptoConstTimeMemEq(mac, it->mac, 32)) {
        AksCryptoSecureZero(mac, sizeof(mac));
        EpochUnlock();
        return 0;
    }
    uint8_t *pt = (uint8_t *)malloc(it->len + 1);
    if (!pt) { EpochUnlock(); return 0; }
    EpochXorStream(es->root_key, it->nonce, (uint32_t)item_idx, it->cipher, pt, it->len);
    size_t copy = it->len < out_sz - 1 ? it->len : out_sz - 1;
    if (copy > 0) memcpy(out_buf, pt, copy);
    out_buf[copy] = '\0';
    AksCryptoSecureZero(pt, it->len + 1);
    free(pt);
    EpochUnlock();
    return 1;
}

static void BytesToHexEph(const uint8_t *b, size_t n, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hx[(b[i] >> 4) & 0xF];
        out[i * 2 + 1] = hx[b[i] & 0xF];
    }
    out[n * 2] = '\0';
}

static void BuildReceiptMsg(const AksEpochErasureReceipt *r, uint8_t msg[8 + 4 + 4 + 4 + 32]) {
    memcpy(msg, "AKSEPH01", 8);
    memcpy(msg + 8, &r->epoch_id, 4);
    memcpy(msg + 12, &r->generation, 4);
    memcpy(msg + 16, &r->items_shredded, 4);
    memcpy(msg + 20, r->items_digest, 32);
}

int AksEpochObliterate(int epoch_handle, AksEpochErasureReceipt *receipt_out) {
    AksEpochErasureReceipt rec;
    memset(&rec, 0, sizeof(rec));
    EpochLock();
    if (epoch_handle < 0 || epoch_handle >= MAX_EPOCHS || !g_epochs[epoch_handle].active) {
        EpochUnlock();
        if (receipt_out) *receipt_out = rec;
        return 0;
    }
    EpochSlot *es = &g_epochs[epoch_handle];
    rec.epoch_id = es->epoch_id;
    rec.generation = es->generation;
    rec.items_shredded = es->item_count;

    /* Commitment to erased ciphertext slots prior to zeroization */
    uint8_t acc[32] = {0};
    for (int i = 0; i < es->item_count; i++) {
        uint8_t comb[64];
        memcpy(comb, acc, 32);
        memcpy(comb + 32, es->items[i].mac, 32);
        Blake2b(comb, 64, acc, 32);
        if (es->items[i].cipher) {
            AksCryptoSecureZero(es->items[i].cipher, es->items[i].len > 0 ? es->items[i].len : 1);
            free(es->items[i].cipher);
        }
        AksCryptoSecureZero(&es->items[i], sizeof(EpochItem));
    }
    memcpy(rec.items_digest, acc, 32);

    /* O(1) root key destruction: makes any offline copy unrecoverable + marks epoch dead */
    AksCryptoSecureZero(es->root_key, sizeof(es->root_key));
    es->item_count = 0;
    es->active = 0;
    es->generation++;
    EpochUnlock();

    uint8_t sk[64];
    AksCryptoSignKeypair(rec.pk, sk);
    uint8_t msg[52], sm[52 + 64];
    BuildReceiptMsg(&rec, msg);
    uint64_t smlen = 0;
    AksCryptoSign(sm, &smlen, msg, sizeof(msg), sk);
    AksCryptoSecureZero(sk, sizeof(sk));
    memcpy(rec.sig, sm, 64);

    /* Verify read-after-erase fails */
    char tmp[64];
    rec.read_after_erase_blocked = !AksEpochReadStr(epoch_handle, 0, tmp, sizeof(tmp));
    rec.obliterated = 1;
    rec.verified_signature = AksEpochVerifyReceipt(&rec);
    uint8_t dig[32];
    Blake2b(rec.sig, 64, dig, 32);
    BytesToHexEph(dig, 32, rec.attestation_hex);

    if (receipt_out) *receipt_out = rec;
    return rec.obliterated && rec.verified_signature && rec.read_after_erase_blocked;
}

int AksEpochVerifyReceipt(const AksEpochErasureReceipt *receipt) {
    if (!receipt || !receipt->obliterated) return 0;
    uint8_t msg[52], sm[52 + 64], opened[52 + 64];
    BuildReceiptMsg(receipt, msg);
    memcpy(sm, receipt->sig, 64);
    memcpy(sm + 64, msg, sizeof(msg));
    uint64_t mlen = 0;
    if (AksCryptoSignOpen(opened, &mlen, sm, sizeof(msg) + 64ULL, receipt->pk) != 0) return 0;
    return mlen == sizeof(msg) && AksCryptoConstTimeMemEq(opened, msg, sizeof(msg));
}
