// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
/* clang-format off */
#include "value.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET TelSockT;
#define TEL_INVALID_SOCK INVALID_SOCKET
#define TelCloseSock(s) closesocket(s)
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <time.h>
typedef int TelSockT;
#define TEL_INVALID_SOCK (-1)
#define TelCloseSock(s) close(s)
#endif
/* clang-format on */

#include "aks_plat.h"
#include "task_teleport.h"
#include "mir_swarm_net.h"
#include "crypto_internal.h"
#include "ast.h"
#include "parser.h"
#include "compiler.h"
#include "vm.h"
#include "vm_internal.h"
#include "opcode.h"
#include "prelude.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static CRITICAL_SECTION g_tel_cs;
static volatile long g_tel_init = 0;
static void TelLock(void) {
    if (InterlockedCompareExchange(&g_tel_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_tel_cs);
        InterlockedExchange(&g_tel_init, 2);
    }
    while (g_tel_init != 2) {}
    EnterCriticalSection(&g_tel_cs);
}
static void TelUnlock(void) { LeaveCriticalSection(&g_tel_cs); }
#else
#include <pthread.h>
static pthread_mutex_t g_tel_mtx = PTHREAD_MUTEX_INITIALIZER;
static void TelLock(void) { pthread_mutex_lock(&g_tel_mtx); }
static void TelUnlock(void) { pthread_mutex_unlock(&g_tel_mtx); }
#endif

#define TEL_MAX_TRUSTED_PKS 64
static int g_tel_id_ready = 0;
static uint8_t g_tel_id_pk[32] = {0};
static uint8_t g_tel_id_sk[64] = {0};
static uint8_t g_tel_trusted_pks[TEL_MAX_TRUSTED_PKS][32];
static int g_tel_trusted_count = 0;

static int TelCtEq32(const uint8_t a[32], const uint8_t b[32]) {
    uint8_t d = 0;
    for (int i = 0; i < 32; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

static void EnsureTelIdentityLocked(void) {
    if (g_tel_id_ready) return;
    AksCryptoSignKeypair(g_tel_id_pk, g_tel_id_sk);
    memcpy(g_tel_trusted_pks[0], g_tel_id_pk, 32);
    g_tel_trusted_count = 1;
    g_tel_id_ready = 1;
}

int AksTeleportTrustPubkeyHex(const char *hex64) {
    if (!hex64 || strlen(hex64) != 64) return 0;
    uint8_t pk[32];
    for (int i = 0; i < 32; i++) {
        unsigned int b = 0;
        if (sscanf(hex64 + i * 2, "%2x", &b) != 1) return 0;
        pk[i] = (uint8_t)b;
    }
    TelLock();
    EnsureTelIdentityLocked();
    for (int i = 0; i < g_tel_trusted_count; i++) {
        if (TelCtEq32(g_tel_trusted_pks[i], pk)) { TelUnlock(); return 1; }
    }
    if (g_tel_trusted_count >= TEL_MAX_TRUSTED_PKS) { TelUnlock(); return 0; }
    memcpy(g_tel_trusted_pks[g_tel_trusted_count++], pk, 32);
    TelUnlock();
    return 1;
}

int AksTeleportGetLocalPubkeyHex(char out_hex[65]) {
    if (!out_hex) return 0;
    TelLock();
    EnsureTelIdentityLocked();
    uint8_t pk[32];
    memcpy(pk, g_tel_id_pk, 32);
    TelUnlock();
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2] = hx[(pk[i] >> 4) & 0xF];
        out_hex[i * 2 + 1] = hx[pk[i] & 0xF];
    }
    out_hex[64] = '\0';
    return 1;
}

static int IsTelPubkeyTrusted(const uint8_t pk[32]) {
    int ok = 0;
    TelLock();
    EnsureTelIdentityLocked();
    for (int i = 0; i < g_tel_trusted_count; i++) {
        if (TelCtEq32(g_tel_trusted_pks[i], pk)) { ok = 1; break; }
    }
    TelUnlock();
    return ok;
}

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

static double TelNowMs(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER cnt;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    return freq.QuadPart > 0 ? ((double)cnt.QuadPart * 1000.0 / (double)freq.QuadPart) : 0.0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
#endif
}

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    int err;
} TelBuf;

static void TelPush(TelBuf *b, const void *p, size_t n) {
    if (!b || b->err) return;
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1024;
        while (nc < b->len + n) nc *= 2;
        uint8_t *nb = (uint8_t *)realloc(b->buf, nc);
        if (!nb) { b->err = 1; return; }
        b->buf = nb; b->cap = nc;
    }
    if (n > 0 && p) memcpy(b->buf + b->len, p, n);
    b->len += n;
}

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    int err;
} TelCursor;

static void TelRead(TelCursor *c, void *dst, size_t n) {
    if (c->err || c->pos + n > c->len) { c->err = 1; return; }
    if (n > 0 && dst) memcpy(dst, c->buf + c->pos, n);
    c->pos += n;
}

enum {
    TEL_VAL_NULL = 0,
    TEL_VAL_INT = 1,
    TEL_VAL_FLOAT = 2,
    TEL_VAL_BOOL = 3,
    TEL_VAL_STR = 4,
    TEL_VAL_ARR = 5,
    TEL_VAL_CANARY = 6
};

static void SerializeValue(TelBuf *b, AKSValue v, int depth) {
    if (depth > 16) { uint8_t t = TEL_VAL_NULL; TelPush(b, &t, 1); return; }
    int k = ValKind(v);
    if (k == VALINT) {
        uint8_t t = TEL_VAL_INT; int64_t iv = ValToInt(v);
        TelPush(b, &t, 1); TelPush(b, &iv, 8);
    } else if (k == VALFLOAT) {
        uint8_t t = TEL_VAL_FLOAT; double fv = ValToFloat(v);
        TelPush(b, &t, 1); TelPush(b, &fv, 8);
    } else if (k == VALBOOL) {
        uint8_t t = TEL_VAL_BOOL; uint8_t bv = ValToBool(v) ? 1 : 0;
        TelPush(b, &t, 1); TelPush(b, &bv, 1);
    } else if (k == VALSTR && ValToStrPtr(v)) {
        uint8_t t = TEL_VAL_STR;
        AKSString *sp = ValToStrPtr(v);
        uint32_t sl = (uint32_t)sp->len;
        TelPush(b, &t, 1); TelPush(b, &sl, 4); TelPush(b, sp->data, sl);
    } else if (k == VALARR && ValToArr(v)) {
        uint8_t t = TEL_VAL_ARR;
        AKSArray *ar = ValToArr(v);
        uint32_t cnt = (uint32_t)ar->count;
        TelPush(b, &t, 1); TelPush(b, &cnt, 4);
        for (uint32_t i = 0; i < cnt; i++) SerializeValue(b, ar->items[i], depth + 1);
    } else {
        uint8_t t = TEL_VAL_NULL;
        TelPush(b, &t, 1);
    }
}

static AKSValue DeserializeValue(TelCursor *c, uint64_t target_canary, int depth) {
    if (c->err || depth > 16) return ValNull();
    uint8_t t = 0;
    TelRead(c, &t, 1);
    if (c->err) return ValNull();
    if (t == TEL_VAL_CANARY) return ValInt((int64_t)target_canary);
    if (t == TEL_VAL_INT) { int64_t iv = 0; TelRead(c, &iv, 8); return ValInt(iv); }
    if (t == TEL_VAL_FLOAT) { double fv = 0.0; TelRead(c, &fv, 8); return ValFloat(fv); }
    if (t == TEL_VAL_BOOL) { uint8_t bv = 0; TelRead(c, &bv, 1); return ValBool(bv != 0); }
    if (t == TEL_VAL_STR) {
        uint32_t sl = 0; TelRead(c, &sl, 4);
        if (c->err || sl > (1u << 20)) { c->err = 1; return ValNull(); }
        char *tmp = (char *)malloc(sl + 1);
        if (!tmp) { c->err = 1; return ValNull(); }
        TelRead(c, tmp, sl); tmp[sl] = '\0';
        AKSValue r = ValStr(tmp);
        free(tmp);
        return r;
    }
    if (t == TEL_VAL_ARR) {
        uint32_t cnt = 0; TelRead(c, &cnt, 4);
        if (c->err || cnt > 65536) { c->err = 1; return ValNull(); }
        AKSValue av = ValArr((int)(cnt > 0 ? cnt : 1));
        AKSArray *ar = ValToArr(av);
        ar->count = 0;
        for (uint32_t i = 0; i < cnt; i++) {
            ar->items[i] = DeserializeValue(c, target_canary, depth + 1);
            ar->count++;
        }
        return av;
    }
    return ValNull();
}

static int CompileTeleportVM(const char *src, VM **out_vm) {
    if (!src || !out_vm) return 0;
    int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled, saved_br = gBorrowCheckerEnabled;
    gImmutableByDefault = 0; gTypeCheckingEnabled = 0; gBorrowCheckerEnabled = 0;

    Compiler *comp = CompNew();
    int err1 = 0, err2 = 0, ok = 0;
    VM *vm = NULL;
    Node *p_ast = Parse(AKSPRELUDE, &err1);
    Node *u_ast = Parse(src, &err2);
    if (comp && !err1 && !err2 && p_ast && u_ast && CompCompile(comp, p_ast)) {
        if (comp->fns[0]->chunk.count > 0 &&
            comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
            comp->fns[0]->chunk.count--;
        }
        if (CompCompile(comp, u_ast)) {
            vm = VMNew();
            if (vm) {
                vm->is_nested_subvm = 1;
                vm->sandboxenabled = 1;
                vm->permissions = PERMREAD;
                vm->disable_reg_vm = 1;
                vm->hot_loop_threshold = 0x3FFFFFFF;
                vm->hot_func_threshold = 0x3FFFFFFF;
                if (VMLoadMem(vm, comp)) ok = 1;
                else { VMFree(vm); vm = NULL; }
            }
        }
    }
    if (p_ast) NodeFree(p_ast);
    if (u_ast) NodeFree(u_ast);
    if (comp) CompFree(comp);
    gImmutableByDefault = saved_imm; gTypeCheckingEnabled = saved_ty; gBorrowCheckerEnabled = saved_br;
    *out_vm = ok ? vm : NULL;
    return ok;
}

static int SerializeTeleportBundle(const VM *vm, const VMTask *task, const char *src,
                                   uint8_t **out_blob, size_t *out_len) {
    TelBuf body = {0};
    uint32_t slen = (uint32_t)strlen(src);
    uint32_t fc = (uint32_t)task->framecount;
    uint32_t stop = (uint32_t)task->stacktop;
    TelPush(&body, &slen, 4);
    TelPush(&body, src, slen);
    TelPush(&body, &fc, 4);
    TelPush(&body, &stop, 4);

    for (int f = 0; f < task->framecount; f++) {
        const CallFrame *cf = &task->frames[f];
        const char *fn_name = (cf->fn && cf->fn->name[0]) ? cf->fn->name : "";
        uint32_t nl = (uint32_t)strlen(fn_name);
        int32_t ip_off = (cf->fn && cf->ip >= cf->fn->chunk.code)
                         ? (int32_t)(cf->ip - cf->fn->chunk.code) : 0;
        int32_t sb = (int32_t)cf->slotsbase;
        int32_t ac = (int32_t)cf->argc;
        TelPush(&body, &nl, 4);
        TelPush(&body, fn_name, nl);
        TelPush(&body, &ip_off, 4);
        TelPush(&body, &sb, 4);
        TelPush(&body, &ac, 4);
    }

    for (int s = 0; s < task->stacktop; s++) {
        int is_canary = 0;
        for (int f = 1; f < task->framecount; f++) {
            if (task->frames[f].slotsbase - 1 == s &&
                ValKind(task->stack[s]) == VALINT &&
                (uint64_t)ValToInt(task->stack[s]) == vm->stackcanary) {
                is_canary = 1;
                break;
            }
        }
        if (is_canary) {
            uint8_t t = TEL_VAL_CANARY;
            TelPush(&body, &t, 1);
        } else {
            SerializeValue(&body, task->stack[s], 0);
        }
    }

    /* Serialize scalar/string/array globals for live continuation */
    uint32_t gc = 0;
    for (int g = 0; g < vm->globalcount; g++) {
        int k = ValKind(vm->globals[g].val);
        if (vm->globals[g].name && k != VALFN) gc++;
    }
    TelPush(&body, &gc, 4);
    for (int g = 0; g < vm->globalcount; g++) {
        int k = ValKind(vm->globals[g].val);
        if (!vm->globals[g].name || k == VALFN) continue;
        uint32_t gnl = (uint32_t)strlen(vm->globals[g].name);
        TelPush(&body, &gnl, 4);
        TelPush(&body, vm->globals[g].name, gnl);
        SerializeValue(&body, vm->globals[g].val, 0);
    }

    /* Package AKSTEL01(8) + pk(32) + sig(64) + body_len(4) + body signed with node identity */
    uint8_t pk[32], sk[64];
    TelLock();
    EnsureTelIdentityLocked();
    memcpy(pk, g_tel_id_pk, 32);
    memcpy(sk, g_tel_id_sk, 64);
    TelUnlock();
    uint8_t *sm = (uint8_t *)malloc(body.len + 64);
    if (!sm) { free(body.buf); AksCryptoSecureZero(sk, sizeof(sk)); return 0; }
    uint64_t smlen = 0;
    AksCryptoSign(sm, &smlen, body.buf, (uint64_t)body.len, sk);
    AksCryptoSecureZero(sk, sizeof(sk));

    uint32_t bl32 = (uint32_t)body.len;
    size_t total = 8 + 32 + 64 + 4 + body.len;
    uint8_t *pkg = (uint8_t *)malloc(total);
    if (!pkg) { free(sm); free(body.buf); return 0; }
    memcpy(pkg, "AKSTEL01", 8);
    memcpy(pkg + 8, pk, 32);
    memcpy(pkg + 40, sm, 64);
    memcpy(pkg + 104, &bl32, 4);
    memcpy(pkg + 108, body.buf, body.len);

    free(sm);
    free(body.buf);
    *out_blob = pkg;
    *out_len = total;
    return 1;
}

int AksTeleportExecuteBlob(const uint8_t *blob, size_t blob_len,
                           int *out_ok, int *out_frames, int *out_pc,
                           int64_t *out_final_result, uint8_t out_sig_digest[32]) {
    if (out_ok) *out_ok = 0;
    if (out_frames) *out_frames = 0;
    if (out_pc) *out_pc = 0;
    if (out_final_result) *out_final_result = 0;
    if (!blob || blob_len < 108 || memcmp(blob, "AKSTEL01", 8) != 0) return 0;

    const uint8_t *pk = blob + 8;
    const uint8_t *sig = blob + 40;
    uint32_t blen = 0;
    memcpy(&blen, blob + 104, 4);
    if ((size_t)blen + 108 != blob_len || blen < 16) return 0;
    const uint8_t *body = blob + 108;

    /* Enforce pinned/trusted Ed25519 identity before verifying signature */
    if (!IsTelPubkeyTrusted(pk)) return 0;

    /* Ed25519 verify bundle */
    uint8_t *sm = (uint8_t *)malloc((size_t)blen + 64);
    uint8_t *opened = (uint8_t *)malloc((size_t)blen + 64);
    if (!sm || !opened) { free(sm); free(opened); return 0; }
    memcpy(sm, sig, 64);
    memcpy(sm + 64, body, blen);
    uint64_t mlen = 0;
    int sig_ok = (AksCryptoSignOpen(opened, &mlen, sm, (uint64_t)blen + 64ULL, pk) == 0 &&
                  mlen == (uint64_t)blen);
    free(sm); free(opened);
    if (!sig_ok) return 0;

    if (out_sig_digest) Blake2b(blob, blob_len, out_sig_digest, 32);

    TelCursor c = { body, blen, 0, 0 };
    uint32_t slen = 0;
    TelRead(&c, &slen, 4);
    if (c.err || slen == 0 || slen > (1u << 20)) return 0;
    char *src = (char *)malloc(slen + 1);
    if (!src) return 0;
    TelRead(&c, src, slen);
    src[slen] = '\0';

    uint32_t fc = 0, stop = 0;
    TelRead(&c, &fc, 4);
    TelRead(&c, &stop, 4);
    if (c.err || fc == 0 || fc > MAXFRAMES || stop == 0 || stop > MAXSTACK) { free(src); return 0; }

    VM *vm = NULL;
    if (!CompileTeleportVM(src, &vm)) { free(src); return 0; }
    free(src);

    VMTask *t = TaskNew(vm, vm->fns[0], 0);
    if (!t) { VMFree(vm); return 0; }
    vm->maintask = t;
    t->cap_enforced = 1;
    t->cap_mask = 0;

    VMFrameEnsure(t, (int)fc + 1);
    VMStackEnsure(t, (int)stop + 64);
    t->framecount = (int)fc;
    t->stacktop = (int)stop;

    int last_pc = 0;
    int32_t prev_sb = 0;
    int max_needed_stack = (int)stop;
    for (uint32_t f = 0; f < fc; f++) {
        uint32_t nl = 0;
        int32_t ip_off = 0, sb = 0, ac = 0;
        TelRead(&c, &nl, 4);
        if (c.err || nl > 127) { c.err = 1; break; }
        char fname[128] = {0};
        TelRead(&c, fname, nl);
        fname[nl] = '\0';
        TelRead(&c, &ip_off, 4);
        TelRead(&c, &sb, 4);
        TelRead(&c, &ac, 4);
        if (c.err) break;

        FnProto *target_fn = NULL;
        for (int i = 0; i < vm->fncount; i++) {
            if (vm->fns[i] && strcmp(vm->fns[i]->name, fname) == 0) {
                target_fn = vm->fns[i]; break;
            }
        }
        int fn_locals = target_fn ? target_fn->localcount : 0;
        if (!target_fn || ip_off < 0 || ip_off > target_fn->chunk.count ||
            sb < 0 || sb > (int32_t)stop ||
            ac < 0 || ac > fn_locals || (int64_t)sb + ac > (int64_t)stop ||
            (int64_t)sb + fn_locals + 64 > MAXSTACK ||
            (f == 0 ? (sb != 0) : (sb < prev_sb))) {
            c.err = 1; break;
        }
        prev_sb = sb;
        if (sb + fn_locals + 64 > max_needed_stack) max_needed_stack = sb + fn_locals + 64;
        t->frames[f].fn = target_fn;
        t->frames[f].ip = target_fn->chunk.code + ip_off;
        t->frames[f].slotsbase = sb;
        t->frames[f].argc = ac;
        last_pc = ip_off;
    }
    if (!c.err) VMStackEnsure(t, max_needed_stack);

    for (uint32_t s = 0; s < stop && !c.err; s++) {
        AKSValue v = DeserializeValue(&c, vm->stackcanary, 0);
        ValFree(&t->stack[s]);
        t->stack[s] = v;
    }

    uint32_t gc = 0;
    TelRead(&c, &gc, 4);
    for (uint32_t i = 0; i < gc && !c.err; i++) {
        uint32_t gnl = 0;
        TelRead(&c, &gnl, 4);
        if (c.err || gnl > 127) { c.err = 1; break; }
        char gname[128] = {0};
        TelRead(&c, gname, gnl);
        gname[gnl] = '\0';
        AKSValue gv = DeserializeValue(&c, vm->stackcanary, 0);
        int found = 0;
        for (int g = 0; g < vm->globalcount; g++) {
            if (vm->globals[g].name && strcmp(vm->globals[g].name, gname) == 0) {
                ValFree(&vm->globals[g].val);
                vm->globals[g].val = gv;
                found = 1;
                break;
            }
        }
        if (!found) ValFree(&gv);
    }

    if (c.err) { VMFree(vm); return 0; }

    t->state = 0;
    t->worker_done = 0;
    t->teleport_paused = 0;
    WorkerPushTail(&vm->workers[0], t);
    while (!VMAtomicLoadInt(&t->worker_done) && !VMAtomicLoadInt(&vm->shouldterminate)) {
        SleepMs(1);
    }

    int ok = (t->state == 3 && !t->haserror && !VMAtomicLoadInt(&vm->shouldterminate));
    int64_t final_res = 0;
    for (int g = vm->globalcount - 1; g >= 0; g--) {
        if (vm->globals[g].name && strcmp(vm->globals[g].name, "__aks_tel_ret") == 0) {
            AKSValue v = vm->globals[g].val;
            if (ValKind(v) == VALINT || ValKind(v) == VALBOOL) final_res = ValToInt(v);
            else if (ValKind(v) == VALFLOAT) final_res = (int64_t)ValToFloat(v);
            break;
        }
    }

    if (out_ok) *out_ok = ok;
    if (out_frames) *out_frames = (int)fc;
    if (out_pc) *out_pc = last_pc;
    if (out_final_result) *out_final_result = final_res;
    VMFree(vm);
    return ok;
}

static int TelSendAll(TelSockT s, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int chunk = (int)((len - sent) > 65536 ? 65536 : (len - sent));
        int n = (int)send(s, (const char *)(buf + sent), chunk, 0);
        if (n <= 0) return 0;
        sent += (size_t)n;
    }
    return 1;
}

static int TelRecvAll(TelSockT s, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        int chunk = (int)((len - got) > 65536 ? 65536 : (len - got));
        int n = (int)recv(s, (char *)(buf + got), chunk, 0);
        if (n <= 0) return 0;
        got += (size_t)n;
    }
    return 1;
}

int AksTeleportRunAndMigrate(const char *host, uint16_t port,
                             const char *src, AksTeleportReport *report_out) {
    AksTeleportReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!host || !host[0] || port == 0 || !src || !src[0]) {
        if (report_out) *report_out = rep;
        return 0;
    }

#ifdef _WIN32
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
#endif
    double t0 = TelNowMs();
    VM *vmA = NULL;
    if (!CompileTeleportVM(src, &vmA)) {
        if (report_out) *report_out = rep;
        return 0;
    }

    int run_ok = VMRun(vmA);
    rep.executed_local = run_ok ? 1 : 0;
    if (!vmA->maintask || !vmA->maintask->teleport_paused) {
        VMFree(vmA);
        if (report_out) *report_out = rep;
        return 0;
    }
    rep.checkpoint_hit = 1;
    for (int g = vmA->globalcount - 1; g >= 0; g--) {
        if (vmA->globals[g].name && strcmp(vmA->globals[g].name, "__aks_tel_steps") == 0) {
            rep.local_steps_before_pause = ValToInt(vmA->globals[g].val);
            break;
        }
    }

    uint8_t *blob = NULL; size_t blen = 0;
    int ser_ok = SerializeTeleportBundle(vmA, vmA->maintask, src, &blob, &blen);
    VMFree(vmA);
    if (!ser_ok || !blob) {
        if (report_out) *report_out = rep;
        return 0;
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%u", (unsigned)port);
    if (getaddrinfo(host, pstr, &hints, &res) != 0 || !res) {
        free(blob);
        if (report_out) *report_out = rep;
        return 0;
    }
    TelSockT s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == TEL_INVALID_SOCK || connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        if (s != TEL_INVALID_SOCK) TelCloseSock(s);
        freeaddrinfo(res); free(blob);
        if (report_out) *report_out = rep;
        return 0;
    }
    freeaddrinfo(res);

    typedef struct {
        char magic[6];     /* "AKST01" */
        uint16_t flags;
        uint32_t blob_len;
        uint8_t auth_mac[32];
    } TelReqHdr;

    typedef struct {
        char magic[6];     /* "AKST02" */
        uint16_t ok;
        uint32_t frames;
        int32_t pc;
        int64_t final_result;
        uint8_t digest[32];
    } TelRespHdr;

    TelReqHdr req;
    memset(&req, 0, sizeof(req));
    memcpy(req.magic, "AKST01", 6);
    req.flags = 1;
    req.blob_len = (uint32_t)blen;
    AksSwarmComputePacketMac("AKST01", &req, offsetof(TelReqHdr, auth_mac),
                             blob, blen, NULL, 0, req.auth_mac);

    TelRespHdr resp;
    memset(&resp, 0, sizeof(resp));
    int io_ok = TelSendAll(s, (const uint8_t *)&req, sizeof(req)) &&
                TelSendAll(s, blob, blen) &&
                TelRecvAll(s, (uint8_t *)&resp, sizeof(resp));
    TelCloseSock(s);
    free(blob);

    rep.migration_ms = TelNowMs() - t0;
    if (io_ok && memcmp(resp.magic, "AKST02", 6) == 0 && resp.ok == 1) {
        int nonzero_digest = 0;
        for (int i = 0; i < 32; i++) { if (resp.digest[i] != 0) { nonzero_digest = 1; break; } }
        rep.migrated_remotely = 1;
        rep.verified_signature = nonzero_digest;
        rep.resumed_frame_count = (int)resp.frames;
        rep.resumed_pc = (int)resp.pc;
        rep.final_result_i64 = resp.final_result;
        for (int i = 0; i < 16; i++) {
            snprintf(rep.receipt_hex + i * 2, 3, "%02x", resp.digest[i]);
        }
        rep.receipt_hex[32] = '\0';
    }

    if (report_out) *report_out = rep;
    return rep.migrated_remotely && rep.verified_signature;
}
