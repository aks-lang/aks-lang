// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include <stdlib.h>
#include <string.h>
#include "prelude.h"

extern const char *AKS_PRELUDE_CORE;
extern const char *AKS_PRELUDE_COLLECTIONS;
extern const char *AKS_PRELUDE_MATH;
extern const char *AKS_PRELUDE_OS;

static char *g_aks_prelude_buf = NULL;

const char *GetAKSPrelude(void) {
    if (g_aks_prelude_buf) return g_aks_prelude_buf;
    size_t l1 = strlen(AKS_PRELUDE_CORE);
    size_t l2 = strlen(AKS_PRELUDE_COLLECTIONS);
    size_t l3 = strlen(AKS_PRELUDE_MATH);
    size_t l4 = strlen(AKS_PRELUDE_OS);
    char *buf = (char *)malloc(l1 + l2 + l3 + l4 + 1);
    if (!buf) return AKS_PRELUDE_CORE;
    memcpy(buf, AKS_PRELUDE_CORE, l1);
    memcpy(buf + l1, AKS_PRELUDE_COLLECTIONS, l2);
    memcpy(buf + l1 + l2, AKS_PRELUDE_MATH, l3);
    memcpy(buf + l1 + l2 + l3, AKS_PRELUDE_OS, l4);
    buf[l1 + l2 + l3 + l4] = '\0';
    g_aks_prelude_buf = buf;
    return g_aks_prelude_buf;
}
