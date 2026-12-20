// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef CAP_SANDBOX_H
#define CAP_SANDBOX_H

#include "aksmir.h"
#include <stddef.h>
#include <stdint.h>

#define AKS_CAP_EMPTY     0u
#define AKS_CAP_FS_READ   (1u << 0)
#define AKS_CAP_FS_WRITE  (1u << 1)
#define AKS_CAP_NET       (1u << 2)
#define AKS_CAP_ENV       (1u << 3)
#define AKS_CAP_PROCESS   (1u << 4)
#define AKS_CAP_FFI       (1u << 5)
#define AKS_CAP_POLICY    (1u << 6)
#define AKS_CAP_ALL       0x7Fu

typedef struct {
    int safe;
    int violations;
    int assumptions_verified;
    int pcc_verified;
    int bb_idx;
    int inst_idx;
    char fn_name[64];
    char first_reason[192];
} AksMirSafetyReport;

typedef struct {
    int executed;
    int rejected_by_proof;
    int blocked_by_cap;
    int has_error;
    int64_t result_i64;
    char error_msg[256];
} AksSandboxedEvalReport;

/* Zero-Trust MIR Verification Gate: checks CFG structural validity, propagates
 * branch guards + MIR_ASSUME bounds/non-zero proofs, rejects unproven integer
 * div/mod or invalid shifts, and optionally verifies an AKSPCC01 Ed25519 cert. */
int AksMirVerifySafetyGate(MIRModule *m,
                           const uint8_t *optional_pcc, size_t optional_pcc_len,
                           AksMirSafetyReport *report_out);

/* Maps sensitive stdlib/OS/Net/Process/Env/FFI function names to required capability bits. */
uint32_t AksCapRequiredForStdlib(const char *name);
const char *AksCapMaskToString(uint32_t mask, char *buf, size_t buf_len);
int AksCapFromMaskName(const char *name, uint32_t *out_bit);
int AksCapParseMaskList(const char *csv, uint32_t *out_mask);

/* Ed25519 Signed Bytecode ("AKSBSEC1") envelope helpers */
int AksParseHexBytes(const char *hex, uint8_t *out, size_t expected_len);
int AksLoadHexKeyOrArg(const char *arg, uint8_t *out, size_t expected_len);
int AksBytecodeSignFile(const char *raw_aksb_path, const char *out_path,
                        const uint8_t sk[64], uint32_t cap_mask, int enforce_cap);
int AksBytecodeVerifyBuffer(const uint8_t *buf, size_t len,
                            const uint8_t *expected_pk32, int require_signed,
                            int *out_is_signed, uint32_t *out_cap_mask,
                            int *out_cap_enforced, size_t *out_payload_off,
                            size_t *out_payload_len);

/* Checks task->cap_enforced & task->cap_mask against name; sets task->stdlib_error_message
 * on denial and returns 0. Returns 1 if allowed. */
int AksCapCheckAndReport(void *task_ptr, const char *name);
int AksCapCheckCallAndAudit(void *task_ptr, const char *name,
                            int argc, const void *args_ptr);
void AksCapResetRules(void);
int AksCapAddFsScope(uint32_t cap_bit, const char *path_prefix);
int AksCapAddNetScope(const char *spec);
int AksCapParseUrlHostPort(const char *url, char *host, size_t hcap, int *port_out);
int AksCapExportNetAllowList(char *out, size_t cap, int *out_restricted);
int AksCapSetTraceFile(const char *path);
void AksCapCloseTraceFile(void);
int AksCapTraceEnabled(void);
const char *AksCapGetTracePath(void);
void AksCapTraceEvent(VMTask *task, const char *fn_name, const char *decision,
                      const char *target, const char *reason);
int AksBytecodeSignFileWithRoe(const char *raw_aksb_path, const char *out_path,
                               const uint8_t sk[64], uint32_t cap_mask,
                               int enforce_cap, const char *roe_text);
int AksBytecodeWrapRoeFile(const char *raw_aksb_path, const char *out_path,
                           uint32_t cap_mask, int enforce_cap, const char *roe_text);
int AksBytecodeVerifyBufferEx(const uint8_t *buf, size_t len,
                              const uint8_t *expected_pk32, int require_signed,
                              int *out_is_signed, uint32_t *out_cap_mask,
                              int *out_cap_enforced, size_t *out_payload_off,
                              size_t *out_payload_len, char *out_roe, size_t roe_cap);
int AksCapBuildRoeString(char *out, size_t cap);
int AksCapApplyRoeString(const char *roe_text);
void AksCapSetRoeLock(int locked);
int AksCapIsRoeLocked(void);

/* Cryptographic capability lease minting & verification (Blake2b-MAC over ephemeral root key). */
int AksCapMintLease(uint32_t cap_mask, int64_t ttl_ms,
                    uint8_t **out_lease, size_t *out_len);
int AksCapVerifyLease(const uint8_t *lease, size_t lease_len, uint32_t *out_mask);

/* Evaluates AKS source inside an isolated sub-VM locked to allowed_caps, optionally
 * requiring full AksMirVerifySafetyGate pass prior to bytecode compilation. */
int AksEvalSandboxedSource(const char *src, uint32_t allowed_caps,
                           int require_mir_proof,
                           AksSandboxedEvalReport *report_out);

extern int gLockdownMode;
extern uint32_t gCapAllowMask;
extern int gStrictSecrets;
extern int gRequireSignedBytecode;
extern uint8_t gVerifyPubkey[32];
extern int gVerifyPubkeySet;

#endif
