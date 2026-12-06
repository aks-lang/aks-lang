// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
/* clang-format off */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET AksSockT;
#define AKS_INVALID_SOCK INVALID_SOCKET
#define AksCloseSock(s) closesocket(s)
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
typedef int AksSockT;
#define AKS_INVALID_SOCK (-1)
#define AksCloseSock(s) close(s)
#endif
/* clang-format on */

#include "mir_swarm_net.h"
#include "mir_autopar.h"
#include "mir_telescope.h"
#include "mir_multiverse.h"
#include "crypto_internal.h"
#include "ast.h"
#include "parser.h"
#include "aksmir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double SwarmNowMs(void) {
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

static void SwarmNetInit(void) {
#ifdef _WIN32
    static volatile long wsa_done = 0;
    if (InterlockedCompareExchange(&wsa_done, 1, 0) == 0) {
        WSADATA wd;
        WSAStartup(MAKEWORD(2, 2), &wd);
        InterlockedExchange(&wsa_done, 2);
    }
    while (wsa_done != 2) {}
#endif
}

#ifdef _WIN32
static CRITICAL_SECTION g_swm_cs;
static volatile long g_swm_init = 0;
static void SwarmParseLock(void) {
    if (InterlockedCompareExchange(&g_swm_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_swm_cs);
        InterlockedExchange(&g_swm_init, 2);
    }
    while (g_swm_init != 2) {}
    EnterCriticalSection(&g_swm_cs);
}
static void SwarmParseUnlock(void) { LeaveCriticalSection(&g_swm_cs); }
#else
static pthread_mutex_t g_swm_mtx = PTHREAD_MUTEX_INITIALIZER;
static void SwarmParseLock(void) { pthread_mutex_lock(&g_swm_mtx); }
static void SwarmParseUnlock(void) { pthread_mutex_unlock(&g_swm_mtx); }
#endif

static int SendAll(AksSockT s, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int chunk = (int)((len - sent) > 65536 ? 65536 : (len - sent));
        int n = (int)send(s, (const char *)(buf + sent), chunk, 0);
        if (n <= 0) return 0;
        sent += (size_t)n;
    }
    return 1;
}

static int RecvAll(AksSockT s, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        int chunk = (int)((len - got) > 65536 ? 65536 : (len - got));
        int n = (int)recv(s, (char *)(buf + got), chunk, 0);
        if (n <= 0) return 0;
        got += (size_t)n;
    }
    return 1;
}

typedef struct {
    char magic[6];   /* "AKSW01" */
    uint16_t flags;
    int64_t arg;
    uint32_t fn_len;
    uint32_t src_len;
    uint8_t digest[64];
} AksReqHdr;

typedef struct {
    char magic[6];   /* "AKSR01" */
    uint16_t ok;
    int64_t result;
    uint64_t exec_ns;
    uint32_t cap_events;
    uint8_t receipt[64];
} AksRespHdr;

static int ExecuteRemoteKernel(const char *src, const char *fn_name, int64_t arg,
                               int64_t *out_res, uint64_t *out_ns, int *out_evts) {
    double t0 = SwarmNowMs();
    SwarmParseLock();
    int perr = 0;
    Node *prog = Parse(src, &perr);
    MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    if (prog) NodeFree(prog);
    SwarmParseUnlock();
    int64_t res = 0;
    int ok = 0;
    int evts = 1;
    if (mir) {
        MIRRunStandardPasses(mir);
        MIRLoopTelescope(mir, NULL);
        void *plan = AksAutoParTryBuildPlan(mir, fn_name);
        if (plan) {
            ok = AksAutoParExecutePlanI64(plan, arg, &res);
            AksAutoParFreePlan(plan);
            evts = 2;
        } else {
            for (int f = 0; f < mir->func_count; f++) {
                if (mir->funcs[f].name && strcmp(mir->funcs[f].name, fn_name) == 0) {
                    ok = AksMirEvalI64(&mir->funcs[f], arg, &res);
                    evts = 1;
                    break;
                }
            }
        }
        MIRFreeModule(mir);
    }

    if (!ok) {
        AksMultiverseRecoverReport mr = {0};
        if (AksMultiverseRecover(src, fn_name, arg, NULL, 0, NULL, &mr) && !mr.panicked_originally) {
            res = mr.result_i64;
            evts = mr.capsule_events > 0 ? mr.capsule_events : 1;
            ok = 1;
        }
    }

    double elapsed_ms = SwarmNowMs() - t0;
    *out_res = res;
    *out_ns = (uint64_t)(elapsed_ms > 0.0 ? elapsed_ms * 1e6 : 1.0);
    *out_evts = evts;
    return ok;
}

static void HandleWorkerClient(AksSockT cs) {
    AksReqHdr hdr;
    if (!RecvAll(cs, (uint8_t *)&hdr, sizeof(hdr)) || memcmp(hdr.magic, "AKSW01", 6) != 0) {
        AksCloseSock(cs);
        return;
    }
    if (hdr.fn_len == 0 || hdr.fn_len > 256 || hdr.src_len == 0 || hdr.src_len > (1u << 20)) {
        AksCloseSock(cs);
        return;
    }
    char *fn_name = (char *)malloc(hdr.fn_len + 1);
    char *src = (char *)malloc(hdr.src_len + 1);
    if (!fn_name || !src) {
        free(fn_name); free(src); AksCloseSock(cs);
        return;
    }
    int r_ok = RecvAll(cs, (uint8_t *)fn_name, hdr.fn_len) &&
               RecvAll(cs, (uint8_t *)src, hdr.src_len);
    fn_name[hdr.fn_len] = '\0';
    src[hdr.src_len] = '\0';

    AksRespHdr resp;
    memset(&resp, 0, sizeof(resp));
    memcpy(resp.magic, "AKSR01", 6);

    if (r_ok) {
        uint8_t check_h[64];
        AksCryptoHash(check_h, (const uint8_t *)src, (uint64_t)hdr.src_len);
        if (memcmp(check_h, hdr.digest, 64) == 0) {
            int64_t res = 0; uint64_t ns = 0; int evts = 0;
            int ex_ok = ExecuteRemoteKernel(src, fn_name, hdr.arg, &res, &ns, &evts);
            resp.ok = (uint16_t)(ex_ok ? 1 : 0);
            resp.result = res;
            resp.exec_ns = ns;
            resp.cap_events = (uint32_t)evts;
            uint8_t pay[80];
            memcpy(pay, hdr.digest, 64);
            memcpy(pay + 64, &resp.result, 8);
            memcpy(pay + 72, &resp.exec_ns, 8);
            AksCryptoHash(resp.receipt, pay, sizeof(pay));
        }
    }

    SendAll(cs, (const uint8_t *)&resp, sizeof(resp));
    free(fn_name); free(src);
    AksCloseSock(cs);
}

static AksSockT BindTcpListener(const char *bind_host, uint16_t port, uint16_t *bound_port_out) {
    SwarmNetInit();
    AksSockT ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls == AKS_INVALID_SOCK) return AKS_INVALID_SOCK;
    int yes = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (bind_host && bind_host[0] && strcmp(bind_host, "0.0.0.0") != 0) {
        inet_pton(AF_INET, bind_host, &addr.sin_addr);
    } else {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }

    if (bind(ls, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(ls, 16) != 0) {
        AksCloseSock(ls);
        return AKS_INVALID_SOCK;
    }

    struct sockaddr_in bound;
    socklen_t blen = (socklen_t)sizeof(bound);
    if (getsockname(ls, (struct sockaddr *)&bound, &blen) == 0 && bound_port_out) {
        *bound_port_out = ntohs(bound.sin_port);
    }
    return ls;
}

static int ServeListenerLoop(AksSockT ls, int max_requests) {
    int handled = 0;
    while (max_requests <= 0 || handled < max_requests) {
        struct sockaddr_in caddr;
        socklen_t clen = (socklen_t)sizeof(caddr);
        AksSockT cs = accept(ls, (struct sockaddr *)&caddr, &clen);
        if (cs == AKS_INVALID_SOCK) break;
        HandleWorkerClient(cs);
        handled++;
    }
    AksCloseSock(ls);
    return handled;
}

int AksWorkerServe(const char *bind_host, uint16_t port, int max_requests,
                   uint16_t *bound_port_out) {
    uint16_t bp = 0;
    AksSockT ls = BindTcpListener(bind_host, port, &bp);
    if (ls == AKS_INVALID_SOCK) return 0;
    if (bound_port_out) *bound_port_out = bp;
    return ServeListenerLoop(ls, max_requests) > 0;
}

typedef struct {
    AksSockT ls;
    int max_requests;
} WorkerBgArgs;

static WorkerBgArgs g_worker_bg;
#ifdef _WIN32
static HANDLE g_worker_th = NULL;
static DWORD WINAPI BgWorkerProc(LPVOID arg) {
    WorkerBgArgs *wa = (WorkerBgArgs *)arg;
    ServeListenerLoop(wa->ls, wa->max_requests);
    return 0;
}
#else
static pthread_t g_worker_th;
static int g_worker_th_ok = 0;
static void *BgWorkerProc(void *arg) {
    WorkerBgArgs *wa = (WorkerBgArgs *)arg;
    ServeListenerLoop(wa->ls, wa->max_requests);
    return NULL;
}
#endif

int AksWorkerStartThread(const char *bind_host, uint16_t port, int max_requests,
                         uint16_t *bound_port_out) {
    uint16_t bp = 0;
    AksSockT ls = BindTcpListener(bind_host, port, &bp);
    if (ls == AKS_INVALID_SOCK) return 0;
    if (bound_port_out) *bound_port_out = bp;
    g_worker_bg.ls = ls;
    g_worker_bg.max_requests = max_requests > 0 ? max_requests : 1;
#ifdef _WIN32
    g_worker_th = CreateThread(NULL, 0, BgWorkerProc, &g_worker_bg, 0, NULL);
    return g_worker_th != NULL;
#else
    g_worker_th_ok = (pthread_create(&g_worker_th, NULL, BgWorkerProc, &g_worker_bg) == 0);
    return g_worker_th_ok;
#endif
}

void AksWorkerJoinThread(void) {
#ifdef _WIN32
    if (g_worker_th) {
        WaitForSingleObject(g_worker_th, INFINITE);
        CloseHandle(g_worker_th);
        g_worker_th = NULL;
    }
#else
    if (g_worker_th_ok) {
        pthread_join(g_worker_th, NULL);
        g_worker_th_ok = 0;
    }
#endif
}

int AksRemoteOffloadExec(const char *host, uint16_t port,
                         const char *src, const char *fn_name, int64_t arg,
                         AksRemoteOffloadReport *report_out) {
    AksRemoteOffloadReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!host || !host[0] || port == 0 || !src || !fn_name) {
        if (report_out) *report_out = rep;
        return 0;
    }
    SwarmNetInit();

    double t0 = SwarmNowMs();
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        if (report_out) *report_out = rep;
        return 0;
    }
    AksSockT s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == AKS_INVALID_SOCK || connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        if (s != AKS_INVALID_SOCK) AksCloseSock(s);
        freeaddrinfo(res);
        if (report_out) *report_out = rep;
        return 0;
    }
    freeaddrinfo(res);

    size_t fn_len = strlen(fn_name);
    size_t src_len = strlen(src);
    AksReqHdr req;
    memset(&req, 0, sizeof(req));
    memcpy(req.magic, "AKSW01", 6);
    req.flags = 1;
    req.arg = arg;
    req.fn_len = (uint32_t)fn_len;
    req.src_len = (uint32_t)src_len;
    AksCryptoHash(req.digest, (const uint8_t *)src, (uint64_t)src_len);

    AksRespHdr resp;
    memset(&resp, 0, sizeof(resp));
    int io_ok = SendAll(s, (const uint8_t *)&req, sizeof(req)) &&
                SendAll(s, (const uint8_t *)fn_name, fn_len) &&
                SendAll(s, (const uint8_t *)src, src_len) &&
                RecvAll(s, (uint8_t *)&resp, sizeof(resp));
    AksCloseSock(s);
    double rtt = SwarmNowMs() - t0;

    if (io_ok && memcmp(resp.magic, "AKSR01", 6) == 0 && resp.ok == 1) {
        uint8_t pay[80], exp_rec[64];
        memcpy(pay, req.digest, 64);
        memcpy(pay + 64, &resp.result, 8);
        memcpy(pay + 72, &resp.exec_ns, 8);
        AksCryptoHash(exp_rec, pay, sizeof(pay));
        if (memcmp(exp_rec, resp.receipt, 64) == 0) {
            rep.executed_remotely = 1;
            rep.verified_receipt = 1;
            rep.worker_capsule_events = (int)resp.cap_events;
            rep.result_i64 = resp.result;
            rep.rtt_ms = rtt;
            rep.worker_exec_ms = (double)resp.exec_ns * 1e-6;
            for (int i = 0; i < 16; i++) {
                snprintf(rep.receipt_hex + i * 2, 3, "%02x", resp.receipt[i]);
            }
        }
    }
    if (report_out) *report_out = rep;
    return rep.executed_remotely && rep.verified_receipt;
}
