// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef STDLIB_OS_INTERNAL_H
#define STDLIB_OS_INTERNAL_H
#include "vm_stdlib.h"

#define AKS_MAX_FILE_HANDLES 256
#ifndef FSCTL_SET_SPARSE
#define FSCTL_SET_SPARSE 0x000900C4
#endif

#ifndef _WIN32
typedef struct { pthread_mutex_t mtx; pthread_cond_t cv; int threshold; int count; int generation; } AksPosixBarrier;
typedef struct { pthread_mutex_t mtx; pthread_cond_t cv; int signaled; } AksPosixCond;
typedef struct { pthread_mutex_t m; pthread_cond_t c; struct { uint64_t key; uint32_t bytes; } q[256]; int head, tail, count; } AksPosixIocp;
#endif
typedef struct { volatile uint64_t head; volatile uint64_t tail; uint64_t capacity; } ShmRingHdr;

int AksFileOpen(const char *path, const char *mode);
int AksFileClose(int handle_id);
int AksFileRead(int handle_id, char *buf, int len);
int AksFileWrite(int handle_id, const char *data, size_t len);
int AksFileSeek(int handle_id, long offset, int whence);
long AksFileTell(int handle_id);
int AksFileEof(int handle_id);
char *AksFileReadLine(int handle_id);
char *AksFileReadBytes(int handle_id, size_t count, size_t *out_len);
int AksFileWriteLine(int handle_id, const char *data, size_t len);
int AksFileFlush(int handle_id);

int ExecuteStdlibOsSys(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr);
int ExecuteStdlibOsIpc(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr);
int ExecuteStdlibOsExt(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr);
int ExecuteStdlibOsExt2(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr);
#endif
