// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef TASK_TELEPORT_H
#define TASK_TELEPORT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int executed_local;
    int checkpoint_hit;
    int migrated_remotely;
    int verified_signature;
    int resumed_frame_count;
    int resumed_pc;
    int64_t local_steps_before_pause;
    int64_t final_result_i64;
    double migration_ms;
    char receipt_hex[33];
} AksTeleportReport;

/* Executes src on local VM until TeleportCheckpoint() pauses execution mid-function,
 * serializes live CallFrames + PC offsets + stack values + globals into an Ed25519-signed
 * AKSTEL01 bundle, ships over TCP to remote host:port worker, resumes at the exact paused
 * instruction on the remote VM, and returns the completed execution report. */
int AksTeleportRunAndMigrate(const char *host, uint16_t port,
                             const char *src, AksTeleportReport *report_out);

/* Called by TCP worker (AKST01): verifies AKSTEL01 trusted key + Ed25519 signature,
 * recompiles source, bounds-checks CallFrames/PC/stack, restores into sandboxed VM,
 * resumes remaining bytecode instructions to completion, and writes exact final outputs. */
int AksTeleportExecuteBlob(const uint8_t *blob, size_t blob_len,
                           int *out_ok, int *out_frames, int *out_pc,
                           int64_t *out_final_result, uint8_t out_sig_digest[32]);

int AksTeleportTrustPubkeyHex(const char *hex64);
int AksTeleportGetLocalPubkeyHex(char out_hex[65]);

#endif
