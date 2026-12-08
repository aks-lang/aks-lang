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
#include <sys/select.h>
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
#include "task_teleport.h"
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

static int g_swarm_allow_remote_exec = 0;
static int g_swarm_key_inited = 0;
static int g_swarm_key_explicit = 0;
static uint8_t g_swarm_cluster_key[32] = {0};

static void EnsureSwarmClusterKeyLocked(void) {
    if (g_swarm_key_inited) return;
    const char *envk = getenv("AKS_WORKER_KEY");
    if (envk && envk[0]) {
        const char *dom = "AKS-SWARM-KEY-V1:";
        size_t dl = strlen(dom), kl = strlen(envk);
        uint8_t *buf = (uint8_t *)malloc(dl + kl);
        if (buf) {
            memcpy(buf, dom, dl);
            memcpy(buf + dl, envk, kl);
            Blake2b(buf, dl + kl, g_swarm_cluster_key, 32);
            AksCryptoSecureZero(buf, dl + kl);
            free(buf);
            g_swarm_key_explicit = 1;
        }
    } else {
        AksCryptoRandomBytes(g_swarm_cluster_key, sizeof(g_swarm_cluster_key));
        g_swarm_key_explicit = 0;
    }
    g_swarm_key_inited = 1;
}

void AksSwarmSetAllowRemoteExec(int allow) {
    SwarmParseLock();
    g_swarm_allow_remote_exec = allow ? 1 : 0;
    SwarmParseUnlock();
}

int AksSwarmGetAllowRemoteExec(void) {
    SwarmParseLock();
    int v = g_swarm_allow_remote_exec;
    SwarmParseUnlock();
    return v;
}

int AksSwarmSetClusterKeyHex(const char *secret) {
    if (!secret || !secret[0]) return 0;
    const char *dom = "AKS-SWARM-KEY-V1:";
    size_t dl = strlen(dom), sl = strlen(secret);
    uint8_t *buf = (uint8_t *)malloc(dl + sl);
    if (!buf) return 0;
    memcpy(buf, dom, dl);
    memcpy(buf + dl, secret, sl);
    SwarmParseLock();
    Blake2b(buf, dl + sl, g_swarm_cluster_key, 32);
    g_swarm_key_inited = 1;
    g_swarm_key_explicit = 1;
    SwarmParseUnlock();
    AksCryptoSecureZero(buf, dl + sl);
    free(buf);
    return 1;
}

void AksSwarmComputePacketMac(const char *domain,
                              const void *hdr_prefix, size_t hdr_len,
                              const uint8_t *p1, size_t l1,
                              const uint8_t *p2, size_t l2,
                              uint8_t out_mac[32]) {
    if (!out_mac) return;
    memset(out_mac, 0, 32);
    SwarmParseLock();
    EnsureSwarmClusterKeyLocked();
    uint8_t kcopy[32];
    memcpy(kcopy, g_swarm_cluster_key, 32);
    SwarmParseUnlock();

    const char *dom = domain ? domain : "AKSW";
    size_t dlen = strlen(dom);
    size_t tot = 32 + dlen + (hdr_prefix ? hdr_len : 0) + (p1 ? l1 : 0) + (p2 ? l2 : 0);
    uint8_t *msg = (uint8_t *)malloc(tot);
    if (msg) {
        size_t pos = 0;
        memcpy(msg + pos, kcopy, 32); pos += 32;
        memcpy(msg + pos, dom, dlen); pos += dlen;
        if (hdr_prefix && hdr_len > 0) { memcpy(msg + pos, hdr_prefix, hdr_len); pos += hdr_len; }
        if (p1 && l1 > 0) { memcpy(msg + pos, p1, l1); pos += l1; }
        if (p2 && l2 > 0) { memcpy(msg + pos, p2, l2); pos += l2; }
        Blake2b(msg, pos, out_mac, 32);
        AksCryptoSecureZero(msg, tot);
        free(msg);
    }
    AksCryptoSecureZero(kcopy, sizeof(kcopy));
}

int AksSwarmVerifyPacketMac(const char *domain,
                            const void *hdr_prefix, size_t hdr_len,
                            const uint8_t *p1, size_t l1,
                            const uint8_t *p2, size_t l2,
                            const uint8_t mac[32]) {
    if (!mac) return 0;
    uint8_t expected[32];
    AksSwarmComputePacketMac(domain, hdr_prefix, hdr_len, p1, l1, p2, l2, expected);
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= (uint8_t)(expected[i] ^ mac[i]);
    AksCryptoSecureZero(expected, sizeof(expected));
    return diff == 0;
}

static int SwarmIsLoopbackHost(const char *host) {
    if (!host || !host[0]) return 1;
    return strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0 ||
           strcmp(host, "::1") == 0;
}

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
    uint8_t auth_mac[32];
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
    char magic[6];
    if (!RecvAll(cs, (uint8_t *)magic, 6)) {
        AksCloseSock(cs);
        return;
    }

    if (memcmp(magic, "AKSM01", 6) == 0) {
        typedef struct {
            char magic[6];
            uint16_t flags;
            int64_t arg;
            uint8_t sem_hash[32];
            uint32_t fn_len;
            uint32_t src_len;
            uint8_t auth_mac[32];
        } SemReqFull;
        typedef struct {
            char magic[6];
            uint16_t ok;
            uint16_t cache_hit;
            int64_t result;
            uint64_t exec_ns;
        } SemRespHdr;

        SemReqFull bh;
        memcpy(bh.magic, magic, 6);
        if (!RecvAll(cs, ((uint8_t *)&bh) + 6, sizeof(bh) - 6) ||
            bh.fn_len > 256 || bh.src_len > (1u << 20)) {
            AksCloseSock(cs);
            return;
        }
        char *fn_name = bh.fn_len > 0 ? (char *)malloc(bh.fn_len + 1) : NULL;
        char *src = bh.src_len > 0 ? (char *)malloc(bh.src_len + 1) : NULL;
        int rx_ok = 1;
        if (bh.fn_len > 0) {
            rx_ok = rx_ok && fn_name && RecvAll(cs, (uint8_t *)fn_name, bh.fn_len);
            if (fn_name) fn_name[bh.fn_len] = '\0';
        }
        if (bh.src_len > 0) {
            rx_ok = rx_ok && src && RecvAll(cs, (uint8_t *)src, bh.src_len);
            if (src) src[bh.src_len] = '\0';
        }

        int mac_ok = rx_ok && AksSwarmVerifyPacketMac(
            "AKSM01", &bh, offsetof(SemReqFull, auth_mac),
            (const uint8_t *)fn_name, bh.fn_len,
            (const uint8_t *)src, bh.src_len, bh.auth_mac);

        double t0 = SwarmNowMs();
        SemRespHdr sresp;
        memset(&sresp, 0, sizeof(sresp));
        memcpy(sresp.magic, "AKSM02", 6);
        int64_t cval = 0;
        if (mac_ok && AksSemanticMemoLookup(bh.sem_hash, bh.arg, &cval)) {
            double dt = SwarmNowMs() - t0;
            sresp.ok = 1;
            sresp.cache_hit = 1;
            sresp.result = cval;
            sresp.exec_ns = (uint64_t)(dt > 0.0 ? dt * 1e6 : 1.0);
        } else if (mac_ok && (bh.flags & 1u) && fn_name && src) {
            /* Compute authoritative semantic hash server-side before trusting cache key */
            uint8_t server_hash[32] = {0};
            uint64_t d64 = 0;
            SwarmParseLock();
            int perr = 0;
            Node *sp = Parse(src, &perr);
            MIRModule *sm = (!perr && sp) ? MIRLowerProgram(sp, NULL) : NULL;
            if (sp) NodeFree(sp);
            SwarmParseUnlock();
            int h_match = 0;
            if (sm) {
                if (AksMirSemanticHash(sm, fn_name, server_hash, &d64)) {
                    uint8_t hdiff = 0;
                    for (int i = 0; i < 32; i++) hdiff |= (uint8_t)(server_hash[i] ^ bh.sem_hash[i]);
                    h_match = (hdiff == 0);
                }
                MIRFreeModule(sm);
            }
            int64_t res = 0; uint64_t ns = 0; int evts = 0;
            if (h_match && ExecuteRemoteKernel(src, fn_name, bh.arg, &res, &ns, &evts)) {
                AksSemanticMemoStore(server_hash, bh.arg, res);
                sresp.ok = 1;
                sresp.cache_hit = 0;
                sresp.result = res;
                sresp.exec_ns = ns;
            }
        }
        SendAll(cs, (const uint8_t *)&sresp, sizeof(sresp));
        free(fn_name); free(src);
        AksCloseSock(cs);
        return;
    }

    if (memcmp(magic, "AKST01", 6) == 0) {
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

        TelReqHdr thdr;
        memcpy(thdr.magic, magic, 6);
        TelRespHdr tresp;
        memset(&tresp, 0, sizeof(tresp));
        memcpy(tresp.magic, "AKST02", 6);

        if (RecvAll(cs, ((uint8_t *)&thdr) + 6, sizeof(thdr) - 6) &&
            thdr.blob_len > 0 && thdr.blob_len <= (16u << 20)) {
            uint8_t *blob = (uint8_t *)malloc(thdr.blob_len);
            if (blob && RecvAll(cs, blob, thdr.blob_len) &&
                AksSwarmVerifyPacketMac("AKST01", &thdr, offsetof(TelReqHdr, auth_mac),
                                        blob, thdr.blob_len, NULL, 0, thdr.auth_mac)) {
                int ok = 0, fc = 0, pc = 0;
                int64_t fres = 0;
                uint8_t dig[32] = {0};
                if (AksTeleportExecuteBlob(blob, thdr.blob_len, &ok, &fc, &pc, &fres, dig)) {
                    tresp.ok = (uint16_t)(ok ? 1 : 0);
                    tresp.frames = (uint32_t)fc;
                    tresp.pc = (int32_t)pc;
                    tresp.final_result = fres;
                    memcpy(tresp.digest, dig, 32);
                }
            }
            free(blob);
            SendAll(cs, (const uint8_t *)&tresp, sizeof(tresp));
        }
        AksCloseSock(cs);
        return;
    }

    if (memcmp(magic, "AKSW01", 6) != 0) {
        AksCloseSock(cs);
        return;
    }
    AksReqHdr hdr;
    memcpy(hdr.magic, magic, 6);
    if (!RecvAll(cs, ((uint8_t *)&hdr) + 6, sizeof(hdr) - 6)) {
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

    if (r_ok && AksSwarmVerifyPacketMac("AKSW01", &hdr, offsetof(AksReqHdr, auth_mac),
                                        (const uint8_t *)fn_name, hdr.fn_len,
                                        (const uint8_t *)src, hdr.src_len, hdr.auth_mac)) {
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
    SwarmParseLock();
    EnsureSwarmClusterKeyLocked();
    int allow_remote = g_swarm_allow_remote_exec && g_swarm_key_explicit;
    SwarmParseUnlock();

    if (!SwarmIsLoopbackHost(bind_host) && !allow_remote) {
        fprintf(stderr, "Security error: non-loopback worker bind '%s' requires --allow-remote-exec with an explicit --worker-key or AKS_WORKER_KEY.\n",
                bind_host ? bind_host : "");
        return AKS_INVALID_SOCK;
    }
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
    } else if (bind_host && strcmp(bind_host, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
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
    g_worker_th = CreateThread(NULL, 16 * 1024 * 1024, BgWorkerProc, &g_worker_bg, 0, NULL);
    return g_worker_th != NULL;
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 16 * 1024 * 1024);
    g_worker_th_ok = (pthread_create(&g_worker_th, &attr, BgWorkerProc, &g_worker_bg) == 0);
    pthread_attr_destroy(&attr);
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
    AksSwarmComputePacketMac("AKSW01", &req, offsetof(AksReqHdr, auth_mac),
                             (const uint8_t *)fn_name, fn_len,
                             (const uint8_t *)src, src_len, req.auth_mac);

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
            snprintf(rep.peer_ip, sizeof(rep.peer_ip), "%s", host);
            rep.peer_port = port;
            for (int i = 0; i < 16; i++) {
                snprintf(rep.receipt_hex + i * 2, 3, "%02x", resp.receipt[i]);
            }
        }
    }
    if (report_out) *report_out = rep;
    return rep.executed_remotely && rep.verified_receipt;
}

/* ============================================================================
 * Distributed UDP Peer Discovery + Cluster Algebraic Execution Memory
 * ============================================================================ */
typedef struct {
    char magic[7];      /* "AKSD01!" */
    uint16_t tcp_port;
    uint16_t cpu_cores;
    uint64_t node_id;
} AksBeaconReply;

static AksSockT g_beacon_sock = AKS_INVALID_SOCK;
static uint16_t g_beacon_tcp_port = 0;
static volatile long g_beacon_stop = 0;
static uint64_t g_beacon_node_id = 0;
#ifdef _WIN32
static HANDLE g_beacon_th = NULL;
static DWORD WINAPI BeaconProc(LPVOID arg)
#else
static pthread_t g_beacon_th;
static int g_beacon_th_ok = 0;
static void *BeaconProc(void *arg)
#endif
{
    (void)arg;
    uint16_t cores = 1;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    if (si.dwNumberOfProcessors > 0) cores = (uint16_t)si.dwNumberOfProcessors;
#else
    long nc = sysconf(_SC_NPROCESSORS_ONLN);
    if (nc > 0) cores = (uint16_t)nc;
#endif
    while (!g_beacon_stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_beacon_sock, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 50000; /* 50ms clean wakeup */
        int n = select((int)g_beacon_sock + 1, &rfds, NULL, NULL, &tv);
        if (n <= 0 || !FD_ISSET(g_beacon_sock, &rfds)) continue;
        char probe[32];
        struct sockaddr_in from;
        socklen_t flen = (socklen_t)sizeof(from);
        int got = (int)recvfrom(g_beacon_sock, probe, sizeof(probe), 0, (struct sockaddr *)&from, &flen);
        if (got >= 7 && memcmp(probe, "AKSD01?", 7) == 0) {
            AksBeaconReply rep;
            memset(&rep, 0, sizeof(rep));
            memcpy(rep.magic, "AKSD01!", 7);
            rep.tcp_port = g_beacon_tcp_port;
            rep.cpu_cores = cores;
            rep.node_id = g_beacon_node_id;
            sendto(g_beacon_sock, (const char *)&rep, sizeof(rep), 0,
                   (const struct sockaddr *)&from, flen);
        }
    }
    AksCloseSock(g_beacon_sock);
    g_beacon_sock = AKS_INVALID_SOCK;
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int AksMeshBeaconStart(const char *bind_host, uint16_t udp_port,
                       uint16_t tcp_worker_port, uint16_t *bound_udp_port_out) {
    AksMeshBeaconStop();
    SwarmNetInit();
    AksSockT s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == AKS_INVALID_SOCK) return 0;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(udp_port);
    if (bind_host && bind_host[0] && strcmp(bind_host, "0.0.0.0") != 0) {
        inet_pton(AF_INET, bind_host, &addr.sin_addr);
    } else {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        AksCloseSock(s);
        return 0;
    }
    struct sockaddr_in bound;
    socklen_t blen = (socklen_t)sizeof(bound);
    if (getsockname(s, (struct sockaddr *)&bound, &blen) == 0 && bound_udp_port_out) {
        *bound_udp_port_out = ntohs(bound.sin_port);
    }
    AksCryptoRandomBytes((uint8_t *)&g_beacon_node_id, sizeof(g_beacon_node_id));
    g_beacon_sock = s;
    g_beacon_tcp_port = tcp_worker_port;
    g_beacon_stop = 0;
#ifdef _WIN32
    g_beacon_th = CreateThread(NULL, 0, BeaconProc, NULL, 0, NULL);
    return g_beacon_th != NULL;
#else
    g_beacon_th_ok = (pthread_create(&g_beacon_th, NULL, BeaconProc, NULL) == 0);
    return g_beacon_th_ok;
#endif
}

void AksMeshBeaconStop(void) {
    g_beacon_stop = 1;
#ifdef _WIN32
    if (g_beacon_th) {
        WaitForSingleObject(g_beacon_th, INFINITE);
        CloseHandle(g_beacon_th);
        g_beacon_th = NULL;
    }
#else
    if (g_beacon_th_ok) {
        pthread_join(g_beacon_th, NULL);
        g_beacon_th_ok = 0;
    }
#endif
    if (g_beacon_sock != AKS_INVALID_SOCK) {
        AksCloseSock(g_beacon_sock);
        g_beacon_sock = AKS_INVALID_SOCK;
    }
}

int AksMeshDiscoverPeers(const char *probe_host, uint16_t udp_port, int timeout_ms,
                         AksSwarmPeerInfo *out_peers, int max_peers) {
    if (udp_port == 0 || !out_peers || max_peers <= 0) return 0;
    if (timeout_ms <= 0) timeout_ms = 200;
    SwarmNetInit();
    AksSockT s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == AKS_INVALID_SOCK) return 0;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof(yes));

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(udp_port);
    const char *target = (probe_host && probe_host[0]) ? probe_host : "255.255.255.255";
    inet_pton(AF_INET, target, &dst.sin_addr);

    double t0 = SwarmNowMs();
    const char probe[7] = { 'A','K','S','D','0','1','?' };
    sendto(s, probe, sizeof(probe), 0, (const struct sockaddr *)&dst, sizeof(dst));

    int count = 0;
    double deadline = t0 + (double)timeout_ms;
    while (count < max_peers) {
        double rem = deadline - SwarmNowMs();
        if (rem <= 0.0) break;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        struct timeval tv;
        tv.tv_sec = (long)(rem / 1000.0);
        tv.tv_usec = (long)((rem - (double)tv.tv_sec * 1000.0) * 1000.0);
        int n = select((int)s + 1, &rfds, NULL, NULL, &tv);
        if (n <= 0 || !FD_ISSET(s, &rfds)) break;

        AksBeaconReply rep;
        struct sockaddr_in from;
        socklen_t flen = (socklen_t)sizeof(from);
        int got = (int)recvfrom(s, (char *)&rep, sizeof(rep), 0, (struct sockaddr *)&from, &flen);
        if (got >= (int)sizeof(AksBeaconReply) && memcmp(rep.magic, "AKSD01!", 7) == 0 && rep.tcp_port > 0) {
            char ip[48] = {0};
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
            int dup = 0;
            for (int i = 0; i < count; i++) {
                if (out_peers[i].node_id == rep.node_id && out_peers[i].tcp_port == rep.tcp_port) {
                    dup = 1; break;
                }
            }
            if (!dup) {
                snprintf(out_peers[count].ip, sizeof(out_peers[count].ip), "%s", ip);
                out_peers[count].tcp_port = rep.tcp_port;
                out_peers[count].cpu_cores = rep.cpu_cores;
                out_peers[count].node_id = rep.node_id;
                out_peers[count].rtt_ms = SwarmNowMs() - t0;
                count++;
                /* For unicast loopback discovery, return promptly once peer answered */
                if (strcmp(target, "127.0.0.1") == 0) break;
            }
        }
    }
    AksCloseSock(s);
    return count;
}

int AksMeshAutoOffload(const char *probe_host, uint16_t udp_port, int timeout_ms,
                       const char *src, const char *fn_name, int64_t arg,
                       AksRemoteOffloadReport *report_out) {
    AksSwarmPeerInfo peers[8];
    int found = AksMeshDiscoverPeers(probe_host, udp_port, timeout_ms, peers, 8);
    if (found <= 0) {
        if (report_out) memset(report_out, 0, sizeof(*report_out));
        return 0;
    }
    int best = 0;
    for (int i = 1; i < found; i++) {
        if (peers[i].rtt_ms < peers[best].rtt_ms) best = i;
    }
    return AksRemoteOffloadExec(peers[best].ip, peers[best].tcp_port,
                                src, fn_name, arg, report_out);
}

int AksClusterSemanticEval(const char *host, uint16_t tcp_port,
                           const char *src, const char *fn_name, int64_t arg,
                           int allow_remote_compute, AksClusterSemReport *report_out) {
    AksClusterSemReport rep;
    memset(&rep, 0, sizeof(rep));
    if (!host || !host[0] || tcp_port == 0 || !src || !fn_name) {
        if (report_out) *report_out = rep;
        return 0;
    }

    SwarmParseLock();
    int perr = 0;
    Node *prog = Parse(src, &perr);
    MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
    if (prog) NodeFree(prog);
    SwarmParseUnlock();
    if (!mir) {
        if (report_out) *report_out = rep;
        return 0;
    }

    uint8_t sem_hash[32] = {0};
    uint64_t digest64 = 0;
    int h_ok = AksMirSemanticHash(mir, fn_name, sem_hash, &digest64);
    MIRFreeModule(mir);
    if (!h_ok) {
        if (report_out) *report_out = rep;
        return 0;
    }
    for (int i = 0; i < 16; i++) snprintf(rep.sem_hash_hex + i * 2, 3, "%02x", sem_hash[i]);

    SwarmNetInit();
    double t0 = SwarmNowMs();
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)tcp_port);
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

    typedef struct {
        char magic[6];
        uint16_t flags;
        int64_t arg;
        uint8_t sem_hash[32];
        uint32_t fn_len;
        uint32_t src_len;
        uint8_t auth_mac[32];
    } SemReqFull;
    typedef struct {
        char magic[6];
        uint16_t ok;
        uint16_t cache_hit;
        int64_t result;
        uint64_t exec_ns;
    } SemRespFull;

    SemReqFull req;
    memset(&req, 0, sizeof(req));
    memcpy(req.magic, "AKSM01", 6);
    req.flags = allow_remote_compute ? 1u : 0u;
    req.arg = arg;
    memcpy(req.sem_hash, sem_hash, 32);
    size_t flen = allow_remote_compute ? strlen(fn_name) : 0;
    size_t slen = allow_remote_compute ? strlen(src) : 0;
    req.fn_len = (uint32_t)flen;
    req.src_len = (uint32_t)slen;
    AksSwarmComputePacketMac("AKSM01", &req, offsetof(SemReqFull, auth_mac),
                             flen > 0 ? (const uint8_t *)fn_name : NULL, flen,
                             slen > 0 ? (const uint8_t *)src : NULL, slen, req.auth_mac);

    SemRespFull resp;
    memset(&resp, 0, sizeof(resp));
    int io_ok = SendAll(s, (const uint8_t *)&req, sizeof(req));
    if (io_ok && flen > 0) io_ok = SendAll(s, (const uint8_t *)fn_name, flen);
    if (io_ok && slen > 0) io_ok = SendAll(s, (const uint8_t *)src, slen);
    if (io_ok) io_ok = RecvAll(s, (uint8_t *)&resp, sizeof(resp));
    AksCloseSock(s);
    rep.rtt_ms = SwarmNowMs() - t0;

    if (io_ok && memcmp(resp.magic, "AKSM02", 6) == 0 && resp.ok == 1) {
        rep.ok = 1;
        rep.cluster_cache_hit = resp.cache_hit ? 1 : 0;
        rep.result_i64 = resp.result;
    }
    if (report_out) *report_out = rep;
    return rep.ok;
}
