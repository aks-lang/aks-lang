// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef SECRET_TAINT_H
#define SECRET_TAINT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int clean;
    int secret_vars_tracked;
    int flows_checked;
    int leak_count;
    int first_leak_line;
    char first_sink[64];
    char first_leak_var[64];
    char summary[192];
} AksSecretVerifyReport;

/* Static AST Information-Flow Verifier for `secret` values:
 * tracks taint propagation from SecretBind/SecretWrap/secret_* params and rejects
 * leaks into print, filesystem/network/process sinks, secret-dependent branches,
 * or non-sanitized public returns. Unkeyed SecretHash() remains tainted to avoid
 * low-entropy dictionary guessing; intentional disclosure requires explicit
 * SecretDeclassify(val, "reason") (audited via --trace-caps / AKS_CAP_TRACE). */
int AksSecretVerifyProgram(const char *src, AksSecretVerifyReport *report_out);

struct Node;
int AksAstUsesSecrets(const struct Node *ast);
int AksSecretVerifyAst(const struct Node *ast, int strict_names,
                       AksSecretVerifyReport *report_out);

/* Fault-injection hook for regression testing fail-closed behavior on OOM. */
void AksSecretVerifySetFailAllocForTest(int enable);

/* Blinded Encrypted-RAM Secret Vault:
 * stores secret bytes split across (masked ^ CSPRNG_pad) with re-blinding rotation
 * on every constant-time compare or hash, and secure zeroization on destruction. */
uint32_t AksSecretBind(const uint8_t *plaintext, size_t len);
int AksSecretVerifyEqual(uint32_t handle, const uint8_t *candidate, size_t cand_len);
int AksSecretVerifyHandlesEqual(uint32_t h1, uint32_t h2);
int AksSecretHashHex(uint32_t handle, char out_hex[65]);
int AksSecretUnblindCopy(uint32_t handle, uint8_t **out_buf, size_t *out_len);
int AksSecretDestroy(uint32_t handle);
size_t AksSecretActiveSlotCount(void);

#endif
