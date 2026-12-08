// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef MIR_SWARM_NET_H
#define MIR_SWARM_NET_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    int executed_remotely;
    int verified_receipt;
    int worker_capsule_events;
    int64_t result_i64;
    double rtt_ms;
    double worker_exec_ms;
    char receipt_hex[33];
    char peer_ip[48];
    uint16_t peer_port;
} AksRemoteOffloadReport;

typedef struct {
    char ip[48];
    uint16_t tcp_port;
    uint16_t cpu_cores;
    uint64_t node_id;
    double rtt_ms;
} AksSwarmPeerInfo;

typedef struct {
    int ok;
    int cluster_cache_hit;
    int64_t result_i64;
    double rtt_ms;
    char sem_hash_hex[33];
} AksClusterSemReport;

/* Blocking server loop: listens on host:port (port=0 picks OS ephemeral port).
 * If bound_port_out != NULL, writes actual bound port before accepting clients.
 * Serves up to max_requests (<=0 serves forever until process exits). */
int AksWorkerServe(const char *bind_host, uint16_t port, int max_requests,
                   uint16_t *bound_port_out);

/* Launches a loopback/LAN worker thread for test/embedded workloads and waits
 * until the listening socket is bound and ready (returns bound port > 0). */
int AksWorkerStartThread(const char *bind_host, uint16_t port, int max_requests,
                         uint16_t *bound_port_out);
void AksWorkerJoinThread(void);

/* TCP Remote Offload Client: serializes AKS kernel + MIR integrity SHA-512
 * into AKSW01 TCP frame, sends to worker host:port, verifies AKSR01 receipt,
 * and returns exact remote execution result + latency telemetry. */
int AksRemoteOffloadExec(const char *host, uint16_t port,
                         const char *src, const char *fn_name, int64_t arg,
                         AksRemoteOffloadReport *report_out);

/* Real UDP LAN/loopback Peer Discovery Beacon ("AKSD01") + Discovery Probe + AutoOffload */
int AksMeshBeaconStart(const char *bind_host, uint16_t udp_port,
                       uint16_t tcp_worker_port, uint16_t *bound_udp_port_out);
void AksMeshBeaconStop(void);
int AksMeshDiscoverPeers(const char *probe_host, uint16_t udp_port, int timeout_ms,
                         AksSwarmPeerInfo *out_peers, int max_peers);
int AksMeshAutoOffload(const char *probe_host, uint16_t udp_port, int timeout_ms,
                       const char *src, const char *fn_name, int64_t arg,
                       AksRemoteOffloadReport *report_out);

/* Cluster-Wide Algebraic Execution Memory (AKSM01/AKSM02 over TCP):
 * Normalizes src/fn_name via canonical E-Graph + Telescoping SHA-512 hash, queries peer's
 * semantic memo cache first, and optionally computes+populates cluster memo on miss. */
int AksClusterSemanticEval(const char *host, uint16_t tcp_port,
                           const char *src, const char *fn_name, int64_t arg,
                           int allow_remote_compute, AksClusterSemReport *report_out);

/* Worker authentication and remote-exec access control helpers */
void AksSwarmSetAllowRemoteExec(int allow);
int AksSwarmGetAllowRemoteExec(void);
int AksSwarmSetClusterKeyHex(const char *secret);
void AksSwarmComputePacketMac(const char *domain,
                              const void *hdr_prefix, size_t hdr_len,
                              const uint8_t *p1, size_t l1,
                              const uint8_t *p2, size_t l2,
                              uint8_t out_mac[32]);
int AksSwarmVerifyPacketMac(const char *domain,
                            const void *hdr_prefix, size_t hdr_len,
                            const uint8_t *p1, size_t l1,
                            const uint8_t *p2, size_t l2,
                            const uint8_t mac[32]);

#endif
