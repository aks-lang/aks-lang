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
} AksRemoteOffloadReport;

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

#endif
