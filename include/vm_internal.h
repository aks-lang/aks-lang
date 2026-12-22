// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef VM_INTERNAL_H
#define VM_INTERNAL_H

#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "aks_plat.h"
#include "sec_workbench.h"
#ifndef _WIN32
#include <sys/mman.h>
#include <sys/stat.h>
#include <dirent.h>
#if defined(__GLIBC__) || defined(__APPLE__)
#include <execinfo.h>
#endif
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#endif

#ifdef _WIN32
#ifndef NT_SUCCESS
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#endif
#define SleepMs(ms) Sleep((DWORD)(ms))
#else
#define SleepMs(ms) usleep((ms) * 1000)
#endif

#include "ast.h"
#include "cross.h"
#include "jitx64.h"
#include "jitarm64.h"
#include "opcode.h"
#include "parser.h"
#include "value.h"
#include "pkg.h"
#include "vm.h"
#include "vm_stdlib.h"
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <emmintrin.h>
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    VM *vm;
    int workerid;
} WorkerContext;

/* Dynamic VM capacity helpers */
static inline void VMEnsureFnCountCap(VM *vm, int fnid) {
    if (!vm || fnid < 0) return;
    if (fnid < vm->fncallcounts_cap) return;
    int newcap = (vm->fncallcounts_cap > 0) ? vm->fncallcounts_cap * 2 : 4096;
    while (newcap <= fnid) newcap *= 2;
    int *p = (int *)realloc(vm->fncallcounts, (size_t)newcap * sizeof(int));
    if (p) {
        memset(p + vm->fncallcounts_cap, 0, (size_t)(newcap - vm->fncallcounts_cap) * sizeof(int));
        vm->fncallcounts = p;
        vm->fncallcounts_cap = newcap;
    }
}

static inline void VMEnsureTaskCap(VM *vm) {
    if (!vm || vm->alltaskscount < vm->alltaskscap) return;
    int newcap = (vm->alltaskscap > 0) ? vm->alltaskscap * 2 : 256;
    VMTask **p = (VMTask **)realloc(vm->alltasks, (size_t)newcap * sizeof(VMTask *));
    if (p) {
        memset(p + vm->alltaskscap, 0, (size_t)(newcap - vm->alltaskscap) * sizeof(VMTask *));
        vm->alltasks = p;
        vm->alltaskscap = newcap;
    }
}

static inline void VMEnsureJitLoopCap(VM *vm) {
    if (!vm || vm->jitloopcount < vm->jitloopcap) return;
    int newcap = (vm->jitloopcap > 0) ? vm->jitloopcap * 2 : 64;
    VMJitLoop *p = (VMJitLoop *)realloc(vm->jitloops, (size_t)newcap * sizeof(VMJitLoop));
    if (p) {
        memset(p + vm->jitloopcap, 0, (size_t)(newcap - vm->jitloopcap) * sizeof(VMJitLoop));
        vm->jitloops = p;
        vm->jitloopcap = newcap;
    }
}

static inline void VMEnsureNativeCap(VM *vm) {
    if (!vm || vm->registered_natives_count < vm->registered_natives_cap) return;
    int newcap = (vm->registered_natives_cap > 0) ? vm->registered_natives_cap * 2 : 64;
    VMRegisteredNative *p = (VMRegisteredNative *)realloc(vm->registered_natives, (size_t)newcap * sizeof(VMRegisteredNative));
    if (p) {
        memset(p + vm->registered_natives_cap, 0, (size_t)(newcap - vm->registered_natives_cap) * sizeof(VMRegisteredNative));
        vm->registered_natives = p;
        vm->registered_natives_cap = newcap;
    }
}

static inline void VMEnsureStructCap(VM *vm, int needed) {
    if (!vm || needed <= vm->structcap) return;
    int newcap = (vm->structcap > 0) ? vm->structcap * 2 : 64;
    while (newcap < needed) newcap *= 2;
    CompilerStruct *p = (CompilerStruct *)realloc(vm->structs, (size_t)newcap * sizeof(CompilerStruct));
    if (p) {
        memset(p + vm->structcap, 0, (size_t)(newcap - vm->structcap) * sizeof(CompilerStruct));
        vm->structs = p;
        vm->structcap = newcap;
    }
}

/* Shared inline helpers */
static inline uint16_t VMFindTypeMethod(VM *vm, const char *typename, const char *methodname) {
    if (!vm || !typename || !methodname) return 65535;
    uint32_t h = 2166136261u;
    for (const char *p = typename; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
    h ^= (uint8_t)'.'; h *= 16777619u;
    for (const char *p = methodname; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
    int idx = (int)(h & (VM_METHOD_CACHE_SIZE - 1));
    VMMethodCacheEntry *entry = &vm->method_cache[idx];
    if (entry->valid && strcmp(entry->typename, typename) == 0 && strcmp(entry->methodname, methodname) == 0) {
        return entry->fnid;
    }
    char fullmethod[256];
    snprintf(fullmethod, sizeof(fullmethod), "%s.%s", typename, methodname);
    uint16_t found = 65535;
    for (int i = 0; i < vm->fncount; i++) {
        if (vm->fns[i] && vm->fns[i]->name[0] != '\0' && strcmp(vm->fns[i]->name, fullmethod) == 0) {
            found = (uint16_t)i;
            break;
        }
    }
    if (found == 65535) {
        const char *seps[] = { ".", "<", "::", "_" };
        for (int si = 0; si < 4 && found == 65535; si++) {
            const char *sep = strstr(typename, seps[si]);
            if (sep && sep > typename) {
                char basetype[128];
                size_t baselen = (size_t)(sep - typename);
                if (baselen < sizeof(basetype)) {
                    memcpy(basetype, typename, baselen);
                    basetype[baselen] = '\0';
                    snprintf(fullmethod, sizeof(fullmethod), "%s.%s", basetype, methodname);
                    for (int i = 0; i < vm->fncount; i++) {
                        if (vm->fns[i] && vm->fns[i]->name[0] != '\0' && strcmp(vm->fns[i]->name, fullmethod) == 0) {
                            found = (uint16_t)i;
                            break;
                        }
                    }
                }
            }
        }
    }
    snprintf(entry->typename, sizeof(entry->typename), "%s", typename);
    snprintf(entry->methodname, sizeof(entry->methodname), "%s", methodname);
    entry->fnid = found;
    entry->valid = 1;
    return found;
}

static inline void VMStackEnsure(VMTask *t, int needed) {
    if (needed >= t->stackcap) {
        int newcap = t->stackcap ? t->stackcap * 2 : MINSTACK;
        while (newcap <= needed) newcap *= 2;
        if (newcap > MAXSTACK) newcap = MAXSTACK;
        AKSValue *newstack = (AKSValue *)realloc(t->stack, (size_t)newcap * sizeof(AKSValue));
        if (newstack) {
            for (int i = t->stackcap; i < newcap; i++) newstack[i] = ValNull();
            t->stack = newstack;
            t->stackcap = newcap;
            if (newcap > t->stack_peak) t->stack_peak = newcap;
        }
    }
}

static inline void VMFrameEnsure(VMTask *t, int needed) {
    if (needed >= t->framecap) {
        int newcap = t->framecap ? t->framecap * 2 : MINFRAMES;
        while (newcap <= needed) newcap *= 2;
        if (newcap > MAXFRAMES) newcap = MAXFRAMES;
        CallFrame *newframes = (CallFrame *)realloc(t->frames, (size_t)newcap * sizeof(CallFrame));
        if (newframes) {
            memset(newframes + t->framecap, 0, (size_t)(newcap - t->framecap) * sizeof(CallFrame));
            t->frames = newframes;
            t->framecap = newcap;
        }
    }
}

/* Cross-module VM runtime exports (src/vm_runtime.c) */
extern int gSandboxEnabled;
extern int gCapMode;
extern uint32_t gPermissions;
extern int gCustomPermissions;
extern int gNoBoundsCheck;
extern int gStrictOvf;

void *MutexNewNative(void);
void  MutexFreeNative(void *m);
void  MutexLockNative(void *m);
void  MutexUnlockNative(void *m);
void  VMUnEscapeStrInplace(char *s);
int   VMTryResolveVtableField(VM *vm, AKSValue objval, AKSStruct *s, const char *fieldname, AKSValue *outval);
int   VMTryExtractSwizzle(AKSStruct *s, const char *fieldname, AKSValue *outval);
void  VMRemoveTimer(VM *vm, VMTask *task);
void  VMAddTimer(VM *vm, VMTask *task, uint64_t timeout_ms);
int   VMPollIoCompletions(VM *vm, int timeout_ms);
void  VMLockSelectChannels(VMTask *task);
void  VMUnlockSelectChannels(VMTask *task);
void  VMRecordTraceStep(VMTask *task, uint8_t op, uint8_t *ip, AKSValue *stacktop, FnProto *fn);
void  VMInjectNatives(VM *vm);
void  VMReadStdinLine(char *buf, int cap);
int   VMDispatchFastOrStdlib(VM *vm, VMTask *task, FnProto *callee, const char *name, int argc, AKSValue **stacktopptr);
int   VMExecuteStdlib(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr);
int   AksExecuteStdlibHashed(VM *vm, VMTask *task, FnProto *callee, const char *name, int argc, AKSValue **stacktopptr);

/* Cross-module VM task & IR helpers (src/vm_tasks.c) */
void  VMFreeRegIfNotNull(FnProto *fn);
int   VMGetInstrLen(uint8_t op, uint8_t *ip);
int   VMGetBytecodeOffset(FnProto *fn, int regidx);
int   VMRegCheckOverload(VM *vm, VMTask *task, const char *opname, int dst, int src1, int src2,
                         RegInst **ipptr, AKSValue **stacktopptr, CallFrame **frameptr, AKSValue **frameslotsptr);
#ifdef _WIN32
DWORD WINAPI WorkerThreadFunc(LPVOID lpParam);
#else
void *WorkerThreadFunc(void *lpParam);
#endif

/* Cross-module VM interpreter exceptions & overload dispatch (src/vm.c) */
int   VMChkopOverload(VM *vm, VMTask *task, uint8_t **ipptr, AKSValue **stacktopptr,
                      CallFrame **frameptr, AKSValue **frameslotsptr, const char *opname);
void  VMRaiseEx(VM *vm, VMTask *task, const char *msg, uint8_t **ipptr,
                AKSValue **stacktopptr, CallFrame **frameptr, AKSValue **frameslotsptr);
void  VMRaiseExceptionValue(VM *vm, VMTask *task, AKSValue exception_val, uint8_t **ipptr,
                            AKSValue **stacktopptr, CallFrame **frameptr, AKSValue **frameslotsptr);
void  VMFormatUnhandledBuiltin(AKSValue **stacktopptr, int argc, FnProto *callee,
                               char *msg, size_t msgcap);
int   VMExecSelectOp(VM *vm, VMTask *task, uint8_t **ipptr, AKSValue **stacktopptr,
                     CallFrame **frameptr, AKSValue **frameslotsptr);
int   VMExecEffectOp(VM *vm, VMTask *task, uint8_t op, uint8_t **ipptr, AKSValue **stacktopptr,
                     CallFrame **frameptr, AKSValue **frameslotsptr, char *err_out, size_t err_cap);

/* Cross-module VM JIT subsystem (src/vm_jit.c) */
void  VMTriggerJIT(VM *vm, FnProto *fn, int startoffset, int endoffset);
void  VMTriggerTracingJIT(VM *vm, VMTask *task, FnProto *fn, int startoffset, int targetoffset, TraceStep *trace, int stepcount);
void  VMTriggerMethodJIT(VM *vm, VMTask *task, FnProto *fn);
int   VMJitTryEvolveMethod(VM *vm, FnProto *fn, const AKSValue *sample_args, int argc,
                           double *base_ns_out, double *evolved_ns_out);
int   VMHasJITCompiled(FnProto *fn, int targetoffset, VM *vm);
void  VMExecuteJITCompiled(VM *vm, VMTask *task, FnProto *fn, int targetoffset,
                           AKSValue **stacktopptr, CallFrame **frameptr, AKSValue **frameslotsptr, uint8_t **ipptr);

/* Register-VM execution slice (src/vm_reg.c) */
int   VMRunRegSlice(VM *vm, VMTask *task, int maxinstructions, int *io_instructionsrun, RegInst *init_regip);

static inline void VMFramePushCap(VMTask *task, CallFrame *cf, const FnProto *callee) {
  if (!cf) return;
  cf->cap_scoped = 0;
  cf->saved_cap_enforced = 0;
  cf->saved_cap_mask = 0x7Fu;
  if (task && callee && callee->has_cap_spec) {
    cf->cap_scoped = 1;
    cf->saved_cap_enforced = (uint8_t)(task->cap_enforced ? 1 : 0);
    cf->saved_cap_mask = task->cap_mask;
    uint32_t base_mask = task->cap_enforced ? task->cap_mask : 0x7Fu;
    task->cap_mask = base_mask & callee->cap_mask;
    task->cap_enforced = 1;
  }
}

static inline void VMFrameTailCap(VMTask *task, CallFrame *cf, const FnProto *callee) {
  if (task && cf && callee && callee->has_cap_spec) {
    if (!cf->cap_scoped) {
      cf->cap_scoped = 1;
      cf->saved_cap_enforced = (uint8_t)(task->cap_enforced ? 1 : 0);
      cf->saved_cap_mask = task->cap_mask;
    }
    uint32_t base_mask = task->cap_enforced ? task->cap_mask : 0x7Fu;
    task->cap_mask = base_mask & callee->cap_mask;
    task->cap_enforced = 1;
  }
}

static inline void VMFramePopCap(VMTask *task) {
  if (!task || task->framecount <= 0) return;
  CallFrame *cf = &task->frames[task->framecount - 1];
  if (cf->cap_scoped) {
    task->cap_enforced = cf->saved_cap_enforced;
    task->cap_mask = cf->saved_cap_mask;
    cf->cap_scoped = 0;
  }
}

static inline void VMRestoreEffectContOnFramePop(VMTask *task) {
  VMFramePopCap(task);
  while (task->cont_depth > 0 &&
         task->cont_stack[task->cont_depth - 1].framecount >= task->framecount) {
    VMContFrame *cf = &task->cont_stack[--task->cont_depth];
    for (int s = 0; s < cf->saved_stack_len; s++) {
      ValFree(&cf->saved_stack[s]);
    }
    ValFree(&cf->resume_val);
    free(cf->saved_stack);
    free(cf->saved_frames);
    cf->saved_stack = NULL;
    cf->saved_frames = NULL;
    cf->saved_stack_len = 0;
    cf->saved_frame_len = 0;
    task->effect_handler_mask = cf->saved_mask;
  }
  while (task->effect_handler_count > 0 &&
         task->effect_handler_frames[task->effect_handler_count - 1] >= task->framecount) {
    int idx = --task->effect_handler_count;
    if (idx < 32) task->effect_handler_mask &= ~(1u << idx);
    ValFree(&task->effect_handlers[idx]);
  }
}

static inline int TaskEnsureDeferHandlerCap(VMTask *t) {
  if (!t) return 0;
  if (t->deferhandlercount < t->deferhandlercap) return 1;
  int nc = t->deferhandlercap > 0 ? t->deferhandlercap * 2 : 32;
  VMDeferHandler *np = (VMDeferHandler *)realloc(
      t->deferhandlers, (size_t)nc * sizeof(VMDeferHandler));
  if (!np) return 0;
  t->deferhandlers = np;
  t->deferhandlercap = nc;
  return 1;
}

static inline void VMPopDefersAboveFrame(VMTask *task, int frame_threshold) {
  if (!task) return;
  while (task->deferhandlercount > 0 &&
         task->deferhandlers[task->deferhandlercount - 1].frameindex >= frame_threshold) {
    task->deferhandlercount--;
  }
}

static inline int VMTryPushHandler(VMTask *task, AKSValue *stacktop, uint8_t *catch_ip) {
  if (!TaskEnsureTryHandlerCap(task)) return 0;
  task->tryhandlers[task->tryhandlercount].frameindex = task->framecount;
  task->tryhandlers[task->tryhandlercount].stacktopbase = (int)(stacktop - task->stack);
  task->tryhandlers[task->tryhandlercount].catchip = catch_ip;
  task->tryhandlers[task->tryhandlercount].deferbase = task->deferhandlercount;
  task->tryhandlercount++;
  return 1;
}

static inline int VMDeferPushHandler(VMTask *task, const FnProto *fn, uint8_t *targetip, uint8_t is_err) {
  if (!TaskEnsureDeferHandlerCap(task)) return -1;
  const uint8_t *cs = fn->chunk.code;
  const uint8_t *ce = cs + fn->chunk.count;
  if (targetip < cs || targetip >= ce) return -2;
  task->deferhandlers[task->deferhandlercount].frameindex = task->framecount;
  task->deferhandlers[task->deferhandlercount].is_errdefer = is_err;
  task->deferhandlers[task->deferhandlercount].handler_ip = targetip;
  task->deferhandlercount++;
  return 1;
}

static inline void VMDeferPopHandler(VMTask *task) {
  if (task->deferhandlercount > 0 &&
      task->deferhandlers[task->deferhandlercount - 1].frameindex == task->framecount) {
    task->deferhandlercount--;
  }
}

static inline void VMRegHotLoopStep(VM *vm, VMTask *task, RegInst **regip_ptr,
                                    AKSValue **stacktopptr, CallFrame **frameptr,
                                    AKSValue **frameslotsptr, uint8_t **ipptr,
                                    const RegInst *target_inst, const RegInst *curr_inst) {
  int targetoffset = target_inst->bytecodeoffset;
  int endoffset = curr_inst->bytecodeoffset;
  FnProto *fn = (*frameptr)->fn;
  if (targetoffset >= 0 && targetoffset < fn->chunk.count &&
      fn->chunk.loopcounters && fn->chunk.loopcounters[targetoffset] >= 0) {
    fn->chunk.loopcounters[targetoffset]++;
    if (DetectHotLoop(vm, fn, targetoffset) &&
        !VMHasJITCompiled(fn, targetoffset, vm)) {
      VMTriggerJIT(vm, fn, targetoffset, endoffset);
    }
    if (VMHasJITCompiled(fn, targetoffset, vm)) {
      int slotsbase = (*frameptr)->slotsbase;
      int need = slotsbase + fn->maxregisters + 64;
      if (need > task->stackcap) {
        ptrdiff_t so = *stacktopptr - task->stack;
        VMStackEnsure(task, need);
        *stacktopptr = task->stack + so;
        *frameslotsptr = task->stack + slotsbase;
      }
      task->tracingmode = 0;
      task->tracestepcount = 0;
      task->stacktop = (int)(*stacktopptr - task->stack);
      *ipptr = fn->chunk.code + targetoffset;
      VMExecuteJITCompiled(vm, task, fn, targetoffset, stacktopptr,
                           frameptr, frameslotsptr, ipptr);
      int resumeoffset = (int)(*ipptr - fn->chunk.code);
      if (resumeoffset > targetoffset && resumeoffset < fn->chunk.count &&
          fn->offsettomap && fn->offsettomap[resumeoffset] >= 0 &&
          fn->offsettomap[resumeoffset] < fn->regcount) {
        *regip_ptr = (RegInst *)fn->regcode + fn->offsettomap[resumeoffset];
        return;
      }
    }
  }
  *regip_ptr = (RegInst *)fn->regcode + curr_inst->targetip;
}

int VMVerifyBytecode(const VM *vm);
int VMLoadBuffer(VM *vm, const uint8_t *buffer, size_t size);

void VMPrintReplValue(AKSValue val);
int VMExecRaiseHelper(VM *vmptr, VMTask *task, const char *msg, uint8_t **ipptr,
                      AKSValue **stptr, CallFrame **frptr, AKSValue **fsptr,
                      RegInst **regipptr);
int VMRegRaiseHelper(VM *vmptr, VMTask *task, const char *msg, uint8_t **ipptr,
                     AKSValue **stptr, CallFrame **frptr, AKSValue **fsptr,
                     RegInst **regipptr, int *io_instructionsrun,
                     int instructionsrun);
int VMRegRaiseValueHelper(VM *vmptr, VMTask *task, AKSValue err, uint8_t **ipptr,
                          AKSValue **stptr, CallFrame **frptr, AKSValue **fsptr,
                          RegInst **regipptr, int *io_instructionsrun,
                          int instructionsrun);
RegInst *VMPrepareRegReturn(VM *vm, CallFrame *frame, AKSValue *frameslots,
                            AKSValue retval, uint8_t **ipp);
void VMRegBumpHotCall(VM *vm, VMTask *task, FnProto *callee);
void VMRegBlockOnStdlib(VMTask *task, int was_blocked, const char *callee_name,
                        int argc, RegInst **regip_ptr, AKSValue *stacktop,
                        int *io_instructionsrun, int instructionsrun);
int VMRegAwaitTask(VM *vm, VMTask *task, AKSValue *dstslot,
                   AKSValue *taskval_ptr, const char **err_out);
AKSValue VMRegSpawnTask(VM *vm, VMTask *parent, FnProto *callee,
                        const AKSValue *args, int argc);
VMTask *VMSpawnPopArgs(VM *vm, VMTask *parent, FnProto *callee, int argc,
                       AKSValue **stacktopptr);
static inline AKSValue VMResolveGlobalFallback(VM *vm, const char *name) {
  if (vm && name) {
    for (uint16_t k = 0; k < vm->fncount; k++) {
      if (vm->fns[k] && vm->fns[k]->name[0] &&
          strcmp(vm->fns[k]->name, name) == 0) {
        return ValFn(k);
      }
    }
  }
  return ValNull();
}

static inline void VMSetBlockedStdlib(VMTask *task, const char *callee_name,
                                      int argc) {
  task->blockedonstdlib = 1;
  int resumeargc = argc;
  if (callee_name) {
    snprintf(task->stdlibname, sizeof(task->stdlibname), "%s", callee_name);
    if (strcmp(callee_name, "ParallelMapRaw") == 0)
      resumeargc = 4;
    else if (strcmp(callee_name, "ParallelReduceRaw") == 0)
      resumeargc = 6;
  } else {
    task->stdlibname[0] = '\0';
  }
  task->stdlibargc = resumeargc;
}

#endif
