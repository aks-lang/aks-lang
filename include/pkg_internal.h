// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef AKS_PKG_INTERNAL_H
#define AKS_PKG_INTERNAL_H

#include "pkg.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t data[64];
    uint32_t datalen;
    uint64_t bitlen;
    uint32_t state[8];
} PKGSHA256CTX;

void PkgSha256Init(PKGSHA256CTX *ctx);
void PkgSha256Update(PKGSHA256CTX *ctx, const uint8_t *data, size_t len);
void PkgSha256Final(PKGSHA256CTX *ctx, uint8_t *hash);
int PkgMkDirp(const char *path);
int PkgCopyDirRecursive(const char *src, const char *dst);
void PkgRemoveDirRecursive(const char *path);

typedef enum {
    PKG_TEST_FAULT_NONE = 0,
    PKG_TEST_FAULT_DISK_FULL_AFTER_BYTES = 1,
    PKG_TEST_FAULT_SRC_DISAPPEARS = 2,
    PKG_TEST_FAULT_BUNDLE_FAIL = 3,
    PKG_TEST_FAULT_COMMIT_INTERRUPTED = 4
} PkgTestFaultKind;

void PkgSetTestFaultForTest(int kind, size_t arg);
int PkgGetTestFaultKindForTest(void);

#endif // AKS_PKG_INTERNAL_H
