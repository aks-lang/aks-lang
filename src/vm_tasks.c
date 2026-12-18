// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "effect_replay.h"
#include "vm_internal.h"

void FreeStackArenaWithGuard(void *ptr, size_t size) {
  if (!ptr)
    return;
#ifdef _WIN32
  VirtualFree(ptr, 0, MEM_RELEASE);
#else
  size_t page_size = sysconf(_SC_PAGESIZE);
  size = (size + page_size - 1) & ~(page_size - 1);
  munmap(ptr, size + page_size);
#endif
}

static inline void VMStackEnsure_unused(VMTask *t, int needed) {
  if (needed >= t->stackcap) {
    int newcap = t->stackcap ? t->stackcap * 2 : MINSTACK;
    while (newcap <= needed)
      newcap *= 2;
    if (newcap > MAXSTACK)
      newcap = MAXSTACK;
    AKSValue *newstack = realloc(t->stack, newcap * sizeof(AKSValue));
    if (newstack) {
      for (int i = t->stackcap; i < newcap; i++)
        newstack[i] = ValNull();
      t->stack = newstack;
      t->stackcap = newcap;
      if (newcap > t->stack_peak)
        t->stack_peak = newcap; /* watermark */
    }
  }
}

static inline void VMFrameEnsure_unused(VMTask *t, int needed) {
  if (needed >= t->framecap) {
    int newcap = t->framecap ? t->framecap * 2 : MINFRAMES;
    while (newcap <= needed)
      newcap *= 2;
    if (newcap > MAXFRAMES)
      newcap = MAXFRAMES;
    CallFrame *newframes = realloc(t->frames, newcap * sizeof(CallFrame));
    if (newframes) {
      memset(newframes + t->framecap, 0,
             (newcap - t->framecap) * sizeof(CallFrame));
      t->frames = newframes;
      t->framecap = newcap;
    }
  }
}

// vMTask lifecycle
VMTask *TaskNew(VM *vm, FnProto *fn, int startipoffset) {
  VMTask *t = calloc(1, sizeof(VMTask));
  if (!t)
    return NULL;
  t->refcount = 1;
  t->select_woken_index = -1;
  t->state = 0; // Ready
  t->tracingmode = 0;
  t->tracestartoffset = 0;
  t->recordedtrace = NULL;
  t->tracestepcount = 0;
  t->cap_enforced = vm ? vm->default_cap_enforced : 0;
  t->cap_mask = (vm && vm->default_cap_enforced) ? vm->default_cap_mask : 0x7Fu;
  t->teleport_paused = 0;
  t->dst_ctx = vm ? vm->dst_ctx : NULL;
  if (vm && vm->maintask && vm->maintask->cap_enforced) {
    t->cap_enforced = 1;
    t->cap_mask &= vm->maintask->cap_mask;
  }

  // Start with minimal stack and let StackEnsure/FrameEnsure grow on demand.
  // This reduces initial per-task memory from 512KB to ~8KB (97% reduction),
  // dramatically improving cache locality and memory efficiency for workloads
  // with many concurrent tasks.
  size_t allocated_size = 0;
  t->stackarena = AllocStackArenaWithGuard(65536, &allocated_size);
  t->stackarena_size = allocated_size;
  t->stackarenatop = 0;

  int need_stack = (fn->maxregisters > fn->localcount) ? fn->maxregisters : fn->localcount;
  if (fn->paramcount > need_stack) need_stack = fn->paramcount;
  t->stackcap = (need_stack + 32 > MINSTACK) ? (need_stack + 32) : MINSTACK;
  t->stack = calloc(t->stackcap, sizeof(AKSValue));
  t->framecap = MINFRAMES;
  t->frames = calloc(t->framecap, sizeof(CallFrame));
  if (!t->stack || !t->frames) {
    if (t->stack)
      free(t->stack);
    if (t->frames)
      free(t->frames);
    if (t->stackarena)
      FreeStackArenaWithGuard(t->stackarena,
                              t->stackarena_size ? t->stackarena_size : 65536);
    free(t);
    return NULL;
  }

  t->stacktop = fn->maxregisters > 0 ? fn->maxregisters : fn->localcount;
  for (int i = 0; i < t->stacktop; i++)
    t->stack[i] = ValNull();
  t->frames[0].fn = fn;
  t->frames[0].ip = fn->chunk.code + startipoffset;
  t->frames[0].slotsbase = 0;
  t->framecount = 1;

  MutexLockNative(vm->globallock);
  t->id = vm->nexttaskid++;
  VMEnsureTaskCap(vm);
  if (vm->alltaskscount < vm->alltaskscap) {
    vm->alltasks[vm->alltaskscount++] = t;
    t->refcount++;
  }
  MutexUnlockNative(vm->globallock);
  return t;
}

void TaskFree(VMTask *t) {
  if (!t)
    return;
  for (int i = 0; i < t->stacktop; i++) {
    ValFree(&t->stack[i]);
  }
  while (t->cont_depth > 0) {
    VMContFrame *cf = &t->cont_stack[--t->cont_depth];
    for (int s = 0; s < cf->saved_stack_len; s++) {
      ValFree(&cf->saved_stack[s]);
    }
    ValFree(&cf->resume_val);
    free(cf->saved_stack);
    free(cf->saved_frames);
    int hd = cf->handler_depth;
    if (hd > t->effect_handler_count) {
      t->effect_handler_count = hd;
    }
  }
  for (int i = 0; i < t->effect_handler_count; i++) {
    ValFree(&t->effect_handlers[i]);
  }
  t->effect_handler_count = 0;
  t->effect_handler_mask = 0;
  ValFree(&t->result);
  free(t->awaiters);
  free(t->tryhandlers);
  free(t->deferhandlers);
  free(t->select_ops);
  free(t->effect_handlers);
  free(t->effect_handler_frames);
  free(t->cont_stack);
  if (t->owns_capsule && t->active_capsule) {
    AksCapsuleFree((AksEffectCapsule *)t->active_capsule);
    t->active_capsule = NULL;
  }
  if (t->recordedtrace)
    free(t->recordedtrace);
  FreeStackArenaWithGuard(t->stackarena,
                          t->stackarena_size ? t->stackarena_size : 65536);
  if (t->stack)
    free(t->stack);
  if (t->frames)
    free(t->frames);
  free(t);
}

void TaskReLease(VM *vm, VMTask *t) {
  if (!t)
    return;
  MutexLockNative(vm->globallock);
  for (int i = 0; i < vm->alltaskscount; i++) {
    if (vm->alltasks[i] == t) {
      for (int j = i; j < vm->alltaskscount - 1; j++) {
        vm->alltasks[j] = vm->alltasks[j + 1];
      }
      vm->alltaskscount--;
      break;
    }
  }
  MutexUnlockNative(vm->globallock);
  TaskFree(t);
}

// types defined in vm.h

void ChanFree(VMChannel *c) {
  if (!c)
    return;
  for (int i = 0; i < c->count; i++) {
    ValFree(&c->buffer[(c->head + i) % c->capacity]);
  }
  free(c->buffer);
  free(c->blockedreaders);
  free(c->blockedwriters);
  MutexFreeNative(c->lock);
  free(c);
}
void MutexFree(VMMutex *m) {
  if (!m)
    return;
  free(m->blockedtasks);
  MutexFreeNative(m->lock);
  free(m);
}
void SemFree(VMSemaphore *s) {
  if (!s)
    return;
  free(s->blockedtasks);
  MutexFreeNative(s->lock);
  free(s);
}

VMChannel *ChanNew(int capacity) {
  VMChannel *c = calloc(1, sizeof(VMChannel));
  c->refcount = 1;
  c->capacity = capacity >= 0 ? capacity : 1;
  c->buffer = c->capacity > 0 ? calloc(c->capacity, sizeof(AKSValue)) : NULL;
  c->lock = MutexNewNative();
  return c;
}
VMMutex *MutexNew(void) {
  VMMutex *m = calloc(1, sizeof(VMMutex));
  m->refcount = 1;
  m->lock = MutexNewNative();
  return m;
}
VMSemaphore *SemNew(int initialcount) {
  VMSemaphore *s = calloc(1, sizeof(VMSemaphore));
  s->refcount = 1;
  s->count = initialcount;
  s->lock = MutexNewNative();
  return s;
}

// deque operations
void WorkerPushTail(VMWorker *w, VMTask *t) {
  VMAtomicStoreInt(&t->worker_done, 0);
  MutexLockNative(w->lock);
  while ((uint32_t)(w->tail - w->head) >= 1024) {
    MutexUnlockNative(w->lock);
    SleepMs(1);
    MutexLockNative(w->lock);
  }
  w->deque[w->tail & 1023] = t;
  w->tail++;
  MutexUnlockNative(w->lock);
}

void VMPushTask(VM *vm, VMTask *t) {
  if (vm && t) {
    WorkerPushTail(&vm->workers[0], t);
  }
}

static VMTask *WorkerPopTail(VMWorker *w) {
  VMTask *t = NULL;
  MutexLockNative(w->lock);
  if (w->tail != w->head) {
    w->tail--;
    t = w->deque[w->tail & 1023];
  }
  MutexUnlockNative(w->lock);
  return t;
}
static VMTask *WorkerSteal(VMWorker *w) {
  VMTask *t = NULL;
  MutexLockNative(w->lock);
  if (w->tail != w->head) {
    t = w->deque[w->head & 1023];
    w->head++;
  }
  MutexUnlockNative(w->lock);
  return t;
}

// forward decl for runtaskslice
int RunTaskSlice(VM *vm, VMTask *task, int maxinstructions);
void TriggerPanic(VM *vm, VMTask *task, const char *msg, uint8_t **ipptr);
int VMGetBytecodeOffset(FnProto *fn, int regidx) {
  if (!fn->offsettomap)
    return 0;
  for (int i = 0; i < fn->chunk.count; i++) {
    if (fn->offsettomap[i] == regidx)
      return i;
  }
  for (int i = fn->chunk.count - 1; i >= 0; i--) {
    if (fn->offsettomap[i] >= 0 && fn->offsettomap[i] <= regidx)
      return i;
  }
  return 0;
}

int VMRegCheckOverload(VM *vm, VMTask *task, const char *opname, int dst,
                       int src1, int src2, RegInst **ipptr,
                       AKSValue **stacktopptr, CallFrame **frameptr,
                       AKSValue **frameslotsptr) {
  AKSValue a = (*frameslotsptr)[src1];
  if (ValKind(a) != VALSTRUCT || !ValToObj(a))
    return 0;
  AKSStruct *s = ValToObj(a);
  int ovidx = -1;
  for (int i = 0; i < s->fieldcount; i++) {
    if (strcmp(s->fieldnames[i], opname) == 0) {
      ovidx = i;
      break;
    }
  }
  if (ovidx < 0)
    return 0;
  AKSValue method = s->fieldvals[ovidx];
  if (ValKind(method) != VALFN && ValKind(method) != VALBOUNDMETHOD)
    return 0;

  int caller_maxreg = (*frameptr)->fn->maxregisters;
  if (caller_maxreg == 0)
    caller_maxreg = (*frameptr)->fn->localcount;

  /* Ensure stack has space above the caller's register window */
  int needed = (*frameptr)->slotsbase + caller_maxreg + 4;
  if (needed >= task->stackcap) {
    ptrdiff_t _so = *stacktopptr - task->stack;
    ptrdiff_t _fo = *frameslotsptr - task->stack;
    VMStackEnsure(task, needed + 16);
    *stacktopptr = task->stack + _so;
    *frameslotsptr = task->stack + _fo;
  }

  AKSValue *st = task->stack + (*frameptr)->slotsbase + caller_maxreg;
  *st++ = ValCopy((*frameslotsptr)[src1]);
  *st++ = (src2 >= 0) ? ValCopy((*frameslotsptr)[src2]) : ValNull();

  FnProto *fn = (*frameptr)->fn;
  int regidx = (int)(*ipptr - 1 - (RegInst *)fn->regcode);
  uint8_t *bytecodeip = fn->chunk.code + VMGetBytecodeOffset(fn, regidx);
  (*frameptr)->ip = bytecodeip;

  int origframes = task->framecount;
  if (VMChkopOverload(vm, task, &bytecodeip, &st, frameptr, frameslotsptr,
                      opname)) {
    if (task->framecount > origframes) {
      /* Overloaded function frame was pushed */
      CallFrame *newframe = *frameptr;
      int newmaxreg = newframe->fn->maxregisters;
      if (newmaxreg == 0)
        newmaxreg = newframe->fn->localcount;
      int newneeded = newframe->slotsbase + newmaxreg + 1;
      if (newneeded >= task->stackcap) {
        ptrdiff_t _fo = *frameslotsptr - task->stack;
        VMStackEnsure(task, newneeded + 16);
        *frameptr = &task->frames[task->framecount - 1];
        newframe = *frameptr;
        *frameslotsptr = task->stack + _fo;
      }
      for (int i = 2; i < newmaxreg; i++) {
        task->stack[newframe->slotsbase + i] = ValNull();
      }
      *stacktopptr = task->stack + newframe->slotsbase + newmaxreg;
      if (newframe->fn->regcode) {
        *ipptr = (RegInst *)newframe->fn->regcode;
      } else {
        *ipptr = NULL;
      }
    } else {
      /* Handled synchronously by ExecuteStdlib, return value left at st[-1] */
      AKSValue exval = *--st;
      ValFree(&((*frameslotsptr)[dst]));
      (*frameslotsptr)[dst] = exval;
      *stacktopptr = task->stack + (*frameptr)->slotsbase + caller_maxreg;
    }
    return 1;
  }

  /* Overload failed or not handled: clean up the 2 pushed arguments */
  ValFree(&st[-1]);
  ValFree(&st[-2]);
  *stacktopptr = task->stack + (*frameptr)->slotsbase + caller_maxreg;
  return 0;
}

void VMFreeRegIfNotNull(FnProto *fn) {
  if (!fn)
    return;
  if (fn->regcode) {
    RegInst *insts = (RegInst *)fn->regcode;
    for (int i = 0; i < fn->regcount; i++) {
      if (insts[i].fieldname)
        free(insts[i].fieldname);
      if (insts[i].cachedtypename)
        free(insts[i].cachedtypename);
      ValFree(&insts[i].constval);
    }
    free(fn->regcode);
    fn->regcode = NULL;
  }
  if (fn->offsettomap) {
    free(fn->offsettomap);
    fn->offsettomap = NULL;
  }
}

int VMGetInstrLen(uint8_t op, uint8_t *ip) {
  switch (op) {
  case OPHALT:
    return 1;
  case OPPUSHINT:
    return 9;
  case OPPUSHFLOAT:
    return 9;
  case OPPUSHSTR:
    return 3;
  case OPPUSHBOOL:
    return 2;
  case OPPUSHNULL:
    return 1;
  case OPLOAD:
    return 3;
  case OPLOADGLOBAL:
    return 3;
  case OPSTORE:
    return 3;
  case OPSTOREGLOBAL:
    return 3;
  case OPDUP:
    return 1;
  case OPPOP:
  case OP_STATIC_RELEASE:
    return 1;
  case OPPRINTLN:
    return 1;
  case OPINPUTSTR:
    return 3;
  case OPCASTINT:
    return 1;
  case OPCASTFLOAT:
    return 1;
  case OPCASTBOOL:
    return 1;
  case OPCASTSTR:
    return 1;
  case OPADD:
    return 1;
  case OPSUB:
    return 1;
  case OPMUL:
    return 1;
  case OPDIV:
    return 1;
  case OPMOD:
    return 1;
  case OPEQ:
    return 1;
  case OPNEQ:
    return 1;
  case OPLT:
    return 1;
  case OPGT:
    return 1;
  case OPLTE:
    return 1;
  case OPGTE:
    return 1;
  case OPAND:
    return 1;
  case OPOR:
    return 1;
  case OPNOT:
    return 1;
  case OPNEG:
    return 1;
  case OPJUMP:
    return 5;
  case OPJUMPIFFALSE:
    return 5;
  case OPCALL:
    return 4;
  case OPRETURN:
    return 1;
  case OPRETURNVAL:
    return 1;
  case OPNEWARR:
    return 3;
  case OPARRGET:
    return 1;
  case OPARRSET:
    return 1;
  case OPNEWSTRUCT:
    return 3;
  case OPGETFIELD:
    return 3;
  case OPSETFIELD:
    return 3;
  case OPINC:
    return 1;
  case OPDEC:
    return 1;
  case OPPUSHFN:
    return 3;
  case OPCALLDYNAMIC:
    return 2;
  case OPTRYPUSH:
    return 5;
  case OPTRYPOP:
    return 1;
  case OPDEFERPUSH:
  case OPERRDEFERPUSH:
    return 5;
  case OPDEFERPOP:
  case OPDEFERRET:
    return 1;
  case OPTHROW:
    return 1;
  case OPCOALESCE:
    return 5;
  case OPRANGE:
    return 1;
  case OPJUMPIFNULL:
    return 5;
  case OPTAILCALL:
    return 4;
  case OPPRINTREPL:
    return 1;
  case OPSPAWN:
    return 4;
  case OPAWAIT:
    return 1;
  case OPSELECT: {
    if (!ip)
      return 1;
    uint16_t count = (uint16_t)((ip[1] << 8) | ip[2]);
    uint8_t has_default = ip[3];
    return 4 + count * 2 + (has_default ? 2 : 0);
  }
  case OPNEWTUPLE:
  case OPPUSHREF:
  case OPINVALIDATE:
  case OPASM:
    return 3;
  case OPCLONESTRUCT:
  case OPDEREF:
  case OPISERR:
  case OPUNWRAP:
    return 1;
  case OPSHL:
    return 1;
  case OPSHR:
    return 1;
  case OPBITAND:
    return 1;
  case OPBITOR:
    return 1;
  case OPBITXOR:
    return 1;
  case OPBITNOT:
    return 1;
  case OPAPPLY:
    return 1;
  case OPRESTARGS:
    return 2;
  case OP_EFFECT_PUSH:
  case OP_EFFECT_POP:
  case OP_EFFECT_RESUME:
    return 1;
  case OP_EFFECT_PERFORM:
    return 4;
  default:
    return 1;
  }
}

void TranslateToRegister(VM *vm, FnProto *fn) {
  // Compute actual local slots count from OPLOAD/OPSTORE instructions
  int computedlocals = fn->paramcount;
  if (fn->chunk.code && fn->chunk.count > 0) {
    int ip = 0;
    uint8_t *bytecode = fn->chunk.code;
    while (ip < fn->chunk.count) {
      uint8_t op = bytecode[ip];
      if (op == OPSELECT || op == OPAWAIT || op == OPISERR || op == OPUNWRAP ||
          op == OPPUSHREF || op == OPDEREF || op == OPINVALIDATE || op == OPASM ||
          op == OP_EFFECT_PUSH || op == OP_EFFECT_POP ||
          op == OP_EFFECT_PERFORM || op == OP_EFFECT_RESUME) {
        fn->regcode = NULL;
        fn->regcount = 0;
        fn->maxregisters = fn->localcount;
        return;
      }
      int len = VMGetInstrLen(op, &bytecode[ip]);
      if (ip + len > fn->chunk.count)
        break;
      if (op == OPLOAD || op == OPSTORE) {
        uint16_t slot = (uint16_t)((bytecode[ip + 1] << 8) | bytecode[ip + 2]);
        if (slot + 1 > computedlocals) {
          computedlocals = slot + 1;
        }
      }
      ip += len;
    }
  }
  if (computedlocals > fn->localcap) {
    if (!FnEnsureLocals(fn, computedlocals)) {
      computedlocals = fn->localcap;
    }
  }
  fn->localcount = computedlocals;
  VMFreeRegIfNotNull(fn);
  if (!fn->chunk.code || fn->chunk.count == 0) {
    fn->regcode = NULL;
    fn->regcount = 0;
    fn->maxregisters = fn->localcount;
    return;
  }

  int cap = fn->chunk.count;
  if (cap < 16)
    cap = 16;
  RegInst *insts = calloc(cap, sizeof(RegInst));
  int count = 0;

  int localcount = 128;
  if (fn->localcount > localcount)
    localcount = fn->localcount;
  // simstack with extra padding to avoid overflow
  int simstackcap = fn->chunk.count + 512;
  int *simstack = malloc(simstackcap * sizeof(int));
  int simstacktop = 0;
  int maxregisters = localcount;

  int *saved_simstacktops = calloc(fn->chunk.count, sizeof(int));
  int **saved_simstacks = calloc(fn->chunk.count, sizeof(int *));

  fn->offsettomap = malloc(fn->chunk.count * sizeof(int));
  for (int i = 0; i < fn->chunk.count; i++) {
    fn->offsettomap[i] = -1;
  }

  uint8_t *bytecode = fn->chunk.code;
  int ipoffset = 0;

#define RDBYTE() (bytecode[ipoffset++])
#define RDU16()                                                                \
  (ipoffset += 2,                                                              \
   (uint16_t)((bytecode[ipoffset - 2] << 8) | bytecode[ipoffset - 1]))
#define RDI32()                                                                \
  (ipoffset += 4, (int32_t)(((uint32_t)bytecode[ipoffset - 4] << 24) |         \
                            ((uint32_t)bytecode[ipoffset - 3] << 16) |         \
                            ((uint32_t)bytecode[ipoffset - 2] << 8) |          \
                            (uint32_t)bytecode[ipoffset - 1]))
#define RDI64()                                                                \
  (ipoffset += 8, (int64_t)(((uint64_t)bytecode[ipoffset - 8] << 56) |         \
                            ((uint64_t)bytecode[ipoffset - 7] << 48) |         \
                            ((uint64_t)bytecode[ipoffset - 6] << 40) |         \
                            ((uint64_t)bytecode[ipoffset - 5] << 32) |         \
                            ((uint64_t)bytecode[ipoffset - 4] << 24) |         \
                            ((uint64_t)bytecode[ipoffset - 3] << 16) |         \
                            ((uint64_t)bytecode[ipoffset - 2] << 8) |          \
                            (uint64_t)bytecode[ipoffset - 1]))
/* prevent underflow */
#define SIMSPOP() (simstacktop > 0 ? simstack[--simstacktop] : 0)
/* prevent overflow */
#define SIMSPUSH(reg)                                                          \
  do {                                                                         \
    if (simstacktop < simstackcap) {                                           \
      simstack[simstacktop] = (reg);                                           \
      simstacktop++;                                                           \
    }                                                                          \
  } while (0)

  while (ipoffset < fn->chunk.count) {
    if (count >= cap) {
      cap *= 2;
      insts = realloc(insts, cap * sizeof(RegInst));
      memset(insts + count, 0, (cap - count) * sizeof(RegInst));
    }

    int start_ipoffset = ipoffset;
    insts[count].bytecodeoffset = start_ipoffset;
    fn->offsettomap[ipoffset] = count;
    if (saved_simstacks[ipoffset] != NULL) {
      simstacktop = saved_simstacktops[ipoffset];
      for (int k = 0; k < simstacktop; k++) {
        simstack[k] = saved_simstacks[ipoffset][k];
      }
      if (localcount + simstacktop > maxregisters)
        maxregisters = localcount + simstacktop;
    }
    uint8_t op = RDBYTE();

    switch (op) {
    case OPHALT: {
      insts[count].op = regophalt;
      count++;
      break;
    }
    case OPPUSHINT: {
      int64_t val = RDI64();
      int reg = localcount + simstacktop;
      insts[count].op = regoppushconst;
      insts[count].dst = reg;
      insts[count].constval = ValInt(val);
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPPUSHFLOAT: {
      int64_t rawbits = RDI64();
      double val;
      memcpy(&val, &rawbits, 8);
      int reg = localcount + simstacktop;
      insts[count].op = regoppushconst;
      insts[count].dst = reg;
      insts[count].constval = ValFloat(val);
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPPUSHSTR: {
      uint16_t sid = RDU16();
      int reg = localcount + simstacktop;
      insts[count].op = regoppushconst;
      insts[count].dst = reg;
      char *unesc = strdup(vm->strpool[sid]);
      VMUnEscapeStrInplace(unesc);
      insts[count].constval = ValStr(unesc);
      free(unesc);
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPPUSHBOOL: {
      uint8_t b = RDBYTE();
      int reg = localcount + simstacktop;
      insts[count].op = regoppushconst;
      insts[count].dst = reg;
      insts[count].constval = ValBool(b);
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPPUSHNULL: {
      int reg = localcount + simstacktop;
      insts[count].op = regoppushconst;
      insts[count].dst = reg;
      insts[count].constval = ValNull();
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPLOAD: {
      uint16_t slot = RDU16();
      if (ipoffset < fn->chunk.count && bytecode[ipoffset] == OPADD &&
          simstacktop > 0) {
        int left = simstack[simstacktop - 1];
        insts[count].op = regopaddreg;
        insts[count].dst = left;
        insts[count].src1 = left;
        insts[count].src2 = slot;
        insts[count].bytecodeoffset = start_ipoffset;
        count++;
        ipoffset++;
      } else {
        int reg = localcount + simstacktop;
        insts[count].op = regopload;
        insts[count].dst = reg;
        insts[count].src1 = slot;
        SIMSPUSH(reg);
        if (reg + 1 > maxregisters)
          maxregisters = reg + 1;
        count++;
      }
      break;
    }
    case OPSTORE: {
      uint16_t slot = RDU16();
      int valreg = SIMSPOP();
      insts[count].op = regopstore;
      insts[count].dst = slot;
      insts[count].src1 = valreg;
      insts[count].bytecodeoffset = start_ipoffset;
      if (slot + 1 > maxregisters)
        maxregisters = slot + 1;
      count++;
      break;
    }
    case OPLOADGLOBAL: {
      uint16_t sid = RDU16();
      int reg = localcount + simstacktop;
      insts[count].op = regoploadglobal;
      insts[count].dst = reg;
      insts[count].src1 = sid;
      insts[count].bytecodeoffset = start_ipoffset;
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPSTOREGLOBAL: {
      uint16_t sid = RDU16();
      int valreg = SIMSPOP();
      insts[count].op = regopstoreglobal;
      insts[count].src1 = valreg;
      insts[count].src2 = sid;
      insts[count].bytecodeoffset = start_ipoffset;
      count++;
      break;
    }
    case OPDUP: {
      int top = (simstacktop > 0) ? simstack[simstacktop - 1] : 0;
      int reg = localcount + simstacktop;
      insts[count].op = regopload;
      insts[count].dst = reg;
      insts[count].src1 = top;
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPPOP:
    case OP_STATIC_RELEASE: {
      if (simstacktop > 0)
        simstacktop--;
      break;
    }
    case OPPRINTLN: {
      int reg = SIMSPOP();
      insts[count].op = regopwriteln;
      insts[count].src1 = reg;
      count++;
      break;
    }
    case OPINPUTSTR: {
      uint16_t flags = RDU16();
      int promptreg = -1;
      if (flags & 1) {
        promptreg = SIMSPOP();
      }
      int reg = localcount + simstacktop;
      insts[count].op = regopinputstr;
      insts[count].dst = reg;
      insts[count].src1 = promptreg;
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPADD:
    case OPSUB:
    case OPMUL:
    case OPDIV:
    case OPMOD:
    case OPEQ:
    case OPNEQ:
    case OPLT:
    case OPGT:
    case OPLTE:
    case OPGTE:
    case OPAND:
    case OPOR:
    case OPSHL:
    case OPSHR:
    case OPBITAND:
    case OPBITOR:
    case OPBITXOR: {
      int regop = regophalt;
      switch (op) {
      case OPADD:
        regop = regopadd;
        break;
      case OPSUB:
        regop = regopsub;
        break;
      case OPMUL:
        regop = regopmul;
        break;
      case OPDIV:
        regop = regopdiv;
        break;
      case OPMOD:
        regop = regopmod;
        break;
      case OPEQ:
        regop = regopeq;
        break;
      case OPNEQ:
        regop = regopneq;
        break;
      case OPLT:
        regop = regoplt;
        break;
      case OPGT:
        regop = regopgt;
        break;
      case OPLTE:
        regop = regoplte;
        break;
      case OPGTE:
        regop = regopgte;
        break;
      case OPAND:
        regop = regopand;
        break;
      case OPOR:
        regop = regopor;
        break;
      case OPSHL:
        regop = regopshl;
        break;
      case OPSHR:
        regop = regopshr;
        break;
      case OPBITAND:
        regop = regopbitand;
        break;
      case OPBITOR:
        regop = regopbitor;
        break;
      case OPBITXOR:
        regop = regopbitxor;
        break;
      }
      int regb = SIMSPOP();
      int rega = SIMSPOP();
      int regdst = rega;
      insts[count].op = regop;
      insts[count].dst = regdst;
      insts[count].src1 = rega;
      insts[count].src2 = regb;
      SIMSPUSH(regdst);
      count++;
      break;
    }
    case OPCASTINT:
    case OPCASTFLOAT:
    case OPCASTBOOL:
    case OPCASTSTR:
    case OPNOT:
    case OPNEG:
    case OPBITNOT:
    case OPINC:
    case OPDEC:
    case OPTYPEOF: {
      int regop = regophalt;
      switch (op) {
      case OPCASTINT:
        regop = regopcastint;
        break;
      case OPCASTFLOAT:
        regop = regopcastfloat;
        break;
      case OPCASTBOOL:
        regop = regopcastbool;
        break;
      case OPCASTSTR:
        regop = regopcaststr;
        break;
      case OPNOT:
        regop = regopnot;
        break;
      case OPNEG:
        regop = regopneg;
        break;
      case OPBITNOT:
        regop = regopbitnot;
        break;
      case OPINC:
        regop = regopinc;
        break;
      case OPDEC:
        regop = regopdec;
        break;
      case OPTYPEOF:
        regop = regoptypeof;
        break;
      }
      int reg = (simstacktop > 0) ? simstack[simstacktop - 1] : localcount;
      insts[count].op = regop;
      insts[count].dst = reg;
      insts[count].src1 = reg;
      insts[count].bytecodeoffset = start_ipoffset;
      count++;
      break;
    }
    case OPJUMP: {
      int offset = RDI32();
      int target_offset = ipoffset + offset;
      if (target_offset >= 0 && target_offset < fn->chunk.count &&
          saved_simstacks[target_offset] == NULL) {
        saved_simstacktops[target_offset] = simstacktop;
        saved_simstacks[target_offset] = malloc(simstacktop * sizeof(int));
        for (int k = 0; k < simstacktop; k++)
          saved_simstacks[target_offset][k] = simstack[k];
      }
      insts[count].op = regopjmp;
      insts[count].targetip = target_offset;
      count++;
      break;
    }
    case OPJUMPIFFALSE: {
      int offset = RDI32();
      int reg = SIMSPOP();
      int target_offset = ipoffset + offset;
      if (target_offset >= 0 && target_offset < fn->chunk.count &&
          saved_simstacks[target_offset] == NULL) {
        saved_simstacktops[target_offset] = simstacktop;
        saved_simstacks[target_offset] = malloc(simstacktop * sizeof(int));
        for (int k = 0; k < simstacktop; k++)
          saved_simstacks[target_offset][k] = simstack[k];
      }
      insts[count].op = regopjmpiffalse;
      insts[count].src1 = reg;
      insts[count].targetip = target_offset;
      count++;
      break;
    }
    case OPJUMPIFNULL: {
      int offset = RDI32();
      int reg = (simstacktop > 0) ? simstack[simstacktop - 1] : 0;
      int target_offset = ipoffset + offset;
      if (target_offset >= 0 && target_offset < fn->chunk.count &&
          saved_simstacks[target_offset] == NULL) {
        saved_simstacktops[target_offset] = simstacktop;
        saved_simstacks[target_offset] = malloc(simstacktop * sizeof(int));
        for (int k = 0; k < simstacktop; k++)
          saved_simstacks[target_offset][k] = simstack[k];
      }
      insts[count].op = regopjmpifnull;
      insts[count].src1 = reg;
      insts[count].targetip = target_offset;
      count++;
      break;
    }
    case OPCALL: {
      uint16_t fnid = RDU16();
      uint8_t argc = RDBYTE();
      if (simstacktop < argc)
        simstacktop = argc;
      int dstreg = (argc > 0) ? (localcount + simstacktop - argc)
                              : (localcount + simstacktop);
      insts[count].op = regopcall;
      insts[count].dst = dstreg;
      insts[count].src1 = fnid;
      insts[count].src2 = argc;
      simstacktop -= argc;
      SIMSPUSH(dstreg);
      if (dstreg + 1 > maxregisters)
        maxregisters = dstreg + 1;
      count++;
      break;
    }
    case OPCALLDYNAMIC: {
      uint8_t argc = RDBYTE();
      int fnreg = SIMSPOP();
      if (simstacktop < argc)
        simstacktop = argc;
      int dstreg = (argc > 0) ? (localcount + simstacktop - argc)
                              : (localcount + simstacktop);
      insts[count].op = regopcalldynamic;
      insts[count].dst = dstreg;
      insts[count].src1 = fnreg;
      insts[count].src2 = argc;
      simstacktop -= argc;
      SIMSPUSH(dstreg);
      if (dstreg + 1 > maxregisters)
        maxregisters = dstreg + 1;
      count++;
      break;
    }
    case OPRETURN: {
      insts[count].op = regopret;
      count++;
      break;
    }
    case OPRETURNVAL: {
      int reg = SIMSPOP();
      insts[count].op = regopretval;
      insts[count].src1 = reg;
      count++;
      break;
    }
    case OPNEWARR: {
      uint16_t elcount = RDU16();
      uint16_t countval = elcount & 0x7FFF;
      if (simstacktop < countval)
        simstacktop = countval;
      int dstreg = (countval > 0) ? (localcount + simstacktop - countval)
                                  : (localcount + simstacktop);
      insts[count].op = regopnewarr;
      insts[count].dst = dstreg;
      insts[count].src1 = elcount;
      simstacktop -= countval;
      SIMSPUSH(dstreg);
      if (dstreg + 1 > maxregisters)
        maxregisters = dstreg + 1;
      count++;
      break;
    }
    case OPNEWTUPLE: {
      uint16_t elcount = RDU16();
      uint16_t countval = elcount & 0x7FFF;
      if (simstacktop < countval)
        simstacktop = countval;
      int dstreg = (countval > 0) ? (localcount + simstacktop - countval)
                                  : (localcount + simstacktop);
      insts[count].op = regopnewtuple;
      insts[count].dst = dstreg;
      insts[count].src1 = elcount;
      simstacktop -= countval;
      SIMSPUSH(dstreg);
      if (dstreg + 1 > maxregisters)
        maxregisters = dstreg + 1;
      count++;
      break;
    }
    case OPARRGET: {
      int idxreg = SIMSPOP();
      int arrreg = SIMSPOP();
      int dstreg = localcount + simstacktop;
      insts[count].op = regoparrget;
      insts[count].dst = dstreg;
      insts[count].src1 = arrreg;
      insts[count].src2 = idxreg;
      insts[count].bytecodeoffset = start_ipoffset;
      SIMSPUSH(dstreg);
      if (dstreg + 1 > maxregisters)
        maxregisters = dstreg + 1;
      count++;
      break;
    }
    case OPARRSET: {
      int idxreg = SIMSPOP();
      int arrreg = SIMSPOP();
      int valreg = SIMSPOP();
      insts[count].op = regoparrset;
      insts[count].dst = arrreg;
      insts[count].src1 = idxreg;
      insts[count].src2 = valreg;
      insts[count].bytecodeoffset = start_ipoffset;
      SIMSPUSH(valreg);
      count++;
      break;
    }
    case OPNEWSTRUCT: {
      uint16_t sid = RDU16();
      int reg = localcount + simstacktop;
      insts[count].op = regopnewstruct;
      insts[count].dst = reg;
      insts[count].src1 = sid;
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPCLONESTRUCT: {
      int objreg = SIMSPOP();
      int reg = localcount + simstacktop;
      insts[count].op = regopclonestruct;
      insts[count].dst = reg;
      insts[count].src1 = objreg;
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPGETFIELD: {
      uint16_t sid = RDU16();
      int objreg = SIMSPOP();
      int dstreg = objreg;
      insts[count].op = regopgetfield;
      insts[count].dst = dstreg;
      insts[count].src1 = objreg;
      insts[count].fieldname = strdup(vm->strpool[sid]);
      insts[count].cachedtypename = NULL;
      insts[count].cachedindex = -1;
      SIMSPUSH(dstreg);
      count++;
      break;
    }
    case OPSETFIELD: {
      uint16_t sid = RDU16();
      int objreg = SIMSPOP();
      int valreg = SIMSPOP();
      insts[count].op = regopsetfield;
      insts[count].dst = objreg;
      insts[count].src1 = valreg;
      insts[count].fieldname = strdup(vm->strpool[sid]);
      insts[count].cachedtypename = NULL;
      insts[count].cachedindex = -1;
      SIMSPUSH(valreg);
      count++;
      break;
    }
    case OPPUSHFN: {
      uint16_t fnid = RDU16();
      int reg = localcount + simstacktop;
      insts[count].op = regoppushfn;
      insts[count].dst = reg;
      insts[count].src1 = fnid;
      SIMSPUSH(reg);
      if (reg + 1 > maxregisters)
        maxregisters = reg + 1;
      count++;
      break;
    }
    case OPTRYPUSH: {
      int offset = RDI32();
      int catch_offset = ipoffset + offset;
      if (catch_offset >= 0 && catch_offset < fn->chunk.count) {
        saved_simstacktops[catch_offset] = simstacktop + 1;
        saved_simstacks[catch_offset] = malloc((simstacktop + 1) * sizeof(int));
        for (int k = 0; k < simstacktop; k++) {
          saved_simstacks[catch_offset][k] = simstack[k];
        }
        saved_simstacks[catch_offset][simstacktop] = localcount + simstacktop;
      }
      insts[count].op = regoptrypush;
      insts[count].targetip = catch_offset;
      count++;
      break;
    }
    case OPTRYPOP: {
      insts[count].op = regoptrypop;
      count++;
      break;
    }
    case OPDEFERPUSH:
    case OPERRDEFERPUSH: {
      int offset = RDI32();
      int handler_pc = ipoffset + offset;
      insts[count].op = (op == OPDEFERPUSH) ? regopdeferpush : regoperrdeferpush;
      insts[count].cachedindex = handler_pc;
      count++;
      break;
    }
    case OPDEFERPOP: {
      insts[count].op = regopdeferpop;
      count++;
      break;
    }
    case OPDEFERRET: {
      insts[count].op = regopdeferret;
      simstacktop = 0;
      count++;
      break;
    }
    case OPTHROW: {
      int reg = SIMSPOP();
      insts[count].op = regopthrow;
      insts[count].src1 = reg;
      count++;
      break;
    }
    case OPCOALESCE: {
      int offset = RDI32();
      int target_offset = ipoffset + offset;
      if (target_offset >= 0 && target_offset < fn->chunk.count &&
          saved_simstacks[target_offset] == NULL) {
        saved_simstacktops[target_offset] = simstacktop;
        saved_simstacks[target_offset] = malloc(simstacktop * sizeof(int));
        for (int k = 0; k < simstacktop; k++)
          saved_simstacks[target_offset][k] = simstack[k];
      }
      int reg = (simstacktop > 0) ? simstack[simstacktop - 1] : 0;
      insts[count].op = regopcoalesce;
      insts[count].src1 = reg;
      insts[count].targetip = target_offset;
      count++;
      SIMSPOP();
      break;
    }
    case OPRANGE: {
      int stopreg = SIMSPOP();
      int startreg = SIMSPOP();
      int dstreg = startreg;
      insts[count].op = regoprange;
      insts[count].dst = dstreg;
      insts[count].src1 = startreg;
      insts[count].src2 = stopreg;
      SIMSPUSH(dstreg);
      count++;
      break;
    }
    case OPTAILCALL: {
      uint16_t fnid = RDU16();
      uint8_t argc = RDBYTE();
      if (fnid == 65535) {
        int fnreg = SIMSPOP();
        if (simstacktop < argc)
          simstacktop = argc;
        int dstreg = (argc > 0) ? (localcount + simstacktop - argc)
                                : (localcount + simstacktop);
        insts[count].op = regoptailcall;
        insts[count].dst = dstreg;
        insts[count].src1 = fnreg;
        insts[count].src2 = argc;
        insts[count].targetip = 65535;
        simstacktop -= argc;
        SIMSPUSH(dstreg);
      } else {
        if (simstacktop < argc)
          simstacktop = argc;
        int dstreg = (argc > 0) ? (localcount + simstacktop - argc)
                                : (localcount + simstacktop);
        insts[count].op = regoptailcall;
        insts[count].dst = dstreg;
        insts[count].src1 = fnid;
        insts[count].src2 = argc;
        insts[count].targetip = 0;
        simstacktop -= argc;
        SIMSPUSH(dstreg);
      }
      count++;
      break;
    }
    case OPPRINTREPL: {
      int reg = (simstacktop > 0) ? simstack[simstacktop - 1] : 0;
      insts[count].op = regopprintrepl;
      insts[count].src1 = reg;
      count++;
      break;
    }
    case OPSPAWN: {
      uint16_t fnid = RDU16();
      uint8_t argc = RDBYTE();
      int dstreg = localcount + simstacktop;
      if (fnid == 65535) {
        int fnreg = SIMSPOP();
        insts[count].op = regopspawn;
        insts[count].dst = dstreg;
        insts[count].src1 = fnreg;
        insts[count].src2 = argc;
        insts[count].targetip = fnid;
        simstacktop -= argc;
      } else {
        int argbase = localcount + simstacktop - argc;
        insts[count].op = regopspawn;
        insts[count].dst = dstreg;
        insts[count].src1 = argbase;
        insts[count].src2 = argc;
        insts[count].targetip = fnid;
        simstacktop -= argc;
      }
      SIMSPUSH(dstreg);
      if (dstreg + 1 > maxregisters)
        maxregisters = dstreg + 1;
      count++;
      break;
    }
    case OPAWAIT: {
      int reg = SIMSPOP();
      int dstreg = reg;
      insts[count].op = regopawait;
      insts[count].dst = dstreg;
      insts[count].src1 = reg;
      SIMSPUSH(dstreg);
      count++;
      break;
    }
    case OPAPPLY: {
      int calleereg = SIMSPOP();
      int argsreg = SIMSPOP();
      int dstreg = argsreg;
      insts[count].op = regopapply;
      insts[count].dst = dstreg;
      insts[count].src1 = calleereg;
      insts[count].src2 = argsreg;
      SIMSPUSH(dstreg);
      count++;
      break;
    }
    case OPRESTARGS: {
      uint8_t paramidx = RDBYTE();
      insts[count].op = regoprestargs;
      insts[count].dst = paramidx;
      if (paramidx + 1 > maxregisters)
        maxregisters = paramidx + 1;
      count++;
      break;
    }
    default:
      break;
    }
  }

#undef RDBYTE
#undef RDU16
#undef RDI32
#undef RDI64
#undef SIMSPOP
#undef SIMSPUSH

  for (int i = 0; i < count; i++) {
    if (insts[i].op == regopjmp || insts[i].op == regopjmpiffalse ||
        insts[i].op == regopjmpifnull || insts[i].op == regoptrypush ||
        insts[i].op == regopcoalesce) {
      int bytecodetarget = insts[i].targetip;
      // Guard against OOB access: bytecodetarget must be within [0,
      // chunk.count)
      if (bytecodetarget < 0 || bytecodetarget >= fn->chunk.count) {
        insts[i].targetip = count; // point to end (no-op / halt)
        continue;
      }
      int regtarget = fn->offsettomap[bytecodetarget];
      if (regtarget < 0) {
        for (int b = bytecodetarget; b < fn->chunk.count; b++) {
          if (fn->offsettomap[b] >= 0) {
            regtarget = fn->offsettomap[b];
            break;
          }
        }
        if (regtarget < 0)
          regtarget = count;
      }
      insts[i].targetip = regtarget;
    }
  }
  fn->regcode = insts;
  fn->regcount = count;
  fn->maxregisters = maxregisters;
  for (int i = 0; i < fn->chunk.count; i++) {
    if (saved_simstacks[i])
      free(saved_simstacks[i]);
  }
  free(saved_simstacks);
  free(saved_simstacktops);
  free(simstack);
}

// Worker context defined in vm_internal.h

#ifdef _WIN32
DWORD WINAPI WorkerThreadFunc(LPVOID lpParam) {
#else
void *WorkerThreadFunc(void *lpParam) {
#endif
  WorkerContext *ctx = (WorkerContext *)lpParam;
  VM *vm = ctx->vm;
  int id = ctx->workerid;
  VMWorker *myworker = &vm->workers[id];
  free(ctx);
  AksGcWorkerThreadInit();
  srand((unsigned int)time(NULL) ^ id);
  while (!VMAtomicLoadInt(&vm->shouldterminate)) {
    VMTask *task = WorkerPopTail(myworker);
    if (!task) {
      int startidx = rand() % vm->workercount;
      for (int i = 0; i < vm->workercount; i++) {
        int victimid = (startidx + i) % vm->workercount;
        if (victimid == id)
          continue;
        task = WorkerSteal(&vm->workers[victimid]);
        if (task) {
          break;
        }
      }
    }
    if (task) {
      int res = 0;
      AksGcWorkerEnterSlice();
#if defined(_WIN32) && defined(_MSC_VER)
      __try {
        res = RunTaskSlice(vm, task, 100);
      } __except (EXCEPTION_EXECUTE_HANDLER) {
        AksGcWorkerLeaveSlice();
        fprintf(stderr,
                "CRASH: Structured Exception in worker thread (0x%08X)\n",
                GetExceptionCode());
        fprintf(stderr, "Task ID: %d, Framecount: %d\n", task->id,
                task->framecount);
        for (int f = 0; f < task->framecount; f++) {
          CallFrame *cf = &task->frames[f];
          if (cf->fn) {
            int ipoffset = -1;
            if (cf->ip && cf->fn->chunk.code) {
              ipoffset = (int)(cf->ip - cf->fn->chunk.code);
            }
            fprintf(stderr, "  Frame %d: %s at offset %d\n", f, cf->fn->name,
                    ipoffset);
          } else {
            fprintf(stderr, "  Frame %d: <unknown>\n", f);
          }
        }
        exit(1);
      }
#else
      res = RunTaskSlice(vm, task, 100);
#endif
      AksGcWorkerLeaveSlice();
      if (res == 1 || res == -1) {
        MutexLockNative(vm->globallock);
        task->state = 3; // Completed
        for (int i = 0; i < task->awaitercount; i++) {
          VMTask *awaiter = task->awaiters[i];
          awaiter->state = 0; // Ready
          WorkerPushTail(myworker, awaiter);
        }
        VMAtomicStoreInt(&task->worker_done, 1);
        MutexUnlockNative(vm->globallock);
      } else if (res == 0) {
        WorkerPushTail(myworker, task);
      }
    } else {
      int events = VMPollIoCompletions(vm, 1);
      if (events == 0) {
        SleepMs(0);
      }
    }
  }
#ifdef _WIN32
  return 0;
#else
  return NULL;
#endif
}

static int VMRegSyncAfterRaise(VMTask *task, uint8_t **ipptr, AKSValue **stptr,
                               CallFrame **frptr, AKSValue **fsptr,
                               RegInst **regipptr, int *io_instructionsrun,
                               int instructionsrun) {
  if (task->state != 3) {
    CallFrame *frame = *frptr;
    if (frame->fn->regcode) {
      int offset = (int)(*ipptr - frame->fn->chunk.code);
      int mapidx = (offset >= 0 && offset < frame->fn->chunk.count &&
                    frame->fn->offsettomap)
                       ? frame->fn->offsettomap[offset]
                       : -1;
      if (mapidx < 0 && frame->fn->offsettomap) {
        for (int scan = offset; scan < frame->fn->chunk.count; scan++) {
          if (frame->fn->offsettomap[scan] >= 0) {
            mapidx = frame->fn->offsettomap[scan];
            break;
          }
        }
      }
      if (mapidx < 0)
        mapidx = 0;
      RegInst *target_inst = (RegInst *)frame->fn->regcode + mapidx;
      if (target_inst &&
          (target_inst->op == regopcopy || target_inst->op == regopstore)) {
        AKSValue exval = *--(*stptr);
        ValFree(&(*fsptr)[target_inst->dst]);
        (*fsptr)[target_inst->dst] = exval;
        *regipptr = target_inst + 1;
      } else {
        *regipptr = target_inst;
      }
      return 1;
    } else {
      (*frptr)->ip = *ipptr;
      task->stacktop = (int)(*stptr - task->stack);
      *io_instructionsrun = instructionsrun;
      return 3;
    }
  }
  return 0;
}

int VMRegRaiseHelper(VM *vmptr, VMTask *task, const char *msg,
                     uint8_t **ipptr, AKSValue **stptr,
                     CallFrame **frptr, AKSValue **fsptr,
                     RegInst **regipptr, int *io_instructionsrun,
                     int instructionsrun) {
  const char *actual_msg = msg;
  if (strcmp(actual_msg, "Standard library call error") == 0 &&
      task->stdlib_error_message[0]) {
    actual_msg = task->stdlib_error_message;
  }
  VMRaiseEx(vmptr, task, actual_msg, ipptr, stptr, frptr, fsptr);
  if (task->stdlib_error_message[0])
    task->stdlib_error_message[0] = '\0';
  return VMRegSyncAfterRaise(task, ipptr, stptr, frptr, fsptr, regipptr,
                             io_instructionsrun, instructionsrun);
}

int VMRegRaiseValueHelper(VM *vmptr, VMTask *task, AKSValue err,
                          uint8_t **ipptr, AKSValue **stptr,
                          CallFrame **frptr, AKSValue **fsptr,
                          RegInst **regipptr, int *io_instructionsrun,
                          int instructionsrun) {
  VMRaiseExceptionValue(vmptr, task, err, ipptr, stptr, frptr, fsptr);
  return VMRegSyncAfterRaise(task, ipptr, stptr, frptr, fsptr, regipptr,
                             io_instructionsrun, instructionsrun);
}

void VMRegBumpHotCall(VM *vm, VMTask *task, FnProto *callee) {
  if (!vm || !callee || callee->id < 0)
    return;
  VMEnsureFnCountCap(vm, callee->id + 1);
  if (callee->id < vm->fncallcounts_cap) {
    vm->fncallcounts[callee->id]++;
    if (DetectHotFunction(vm, callee) && !VMHasJITCompiled(callee, -1, vm)) {
      VMTriggerMethodJIT(vm, task, callee);
    }
  }
}

RegInst *VMPrepareRegReturn(VM *vm, CallFrame *frame, AKSValue *frameslots,
                            AKSValue retval, uint8_t **ipp) {
  (void)vm;
  uint8_t *call_ip = NULL;
  uint8_t *ip_val = frame->ip;
  if (ip_val >= frame->fn->chunk.code &&
      ip_val < frame->fn->chunk.code + frame->fn->chunk.count) {
    if (*ip_val == OPCALL || *ip_val == OPCALLDYNAMIC)
      call_ip = ip_val;
  }
  if (!call_ip) {
    if (ip_val - 4 >= frame->fn->chunk.code && *(ip_val - 4) == OPCALL)
      call_ip = ip_val - 4;
    else if (ip_val - 2 >= frame->fn->chunk.code && *(ip_val - 2) == OPCALLDYNAMIC)
      call_ip = ip_val - 2;
  }
  if (call_ip) {
    int call_bytecode_offset = (int)(call_ip - frame->fn->chunk.code);
    int regoffset = frame->fn->offsettomap[call_bytecode_offset];
    RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
    ValFree(&frameslots[callinst->dst]);
    frameslots[callinst->dst] = retval;
    frame->ip = call_ip + (*call_ip == OPCALL ? 4 : 2);
    *ipp = frame->ip;
    return callinst + 1;
  }
  int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
  int regoffset = frame->fn->offsettomap[bytecodeoffset];
  RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
  ValFree(&frameslots[callinst->dst]);
  frameslots[callinst->dst] = retval;
  return callinst + 1;
}

void VMRegBlockOnStdlib(VMTask *task, int was_blocked, const char *callee_name,
                        int argc, RegInst **regip_ptr, AKSValue *stacktop,
                        int *io_instructionsrun, int instructionsrun) {
  if (was_blocked) {
    task->blockedonstdlib = 1;
  } else {
    VMSetBlockedStdlib(task, callee_name, argc);
  }
  (*regip_ptr)--;
  task->stacktop = (int)(stacktop - task->stack);
  *io_instructionsrun = instructionsrun;
}

int VMRegAwaitTask(VM *vm, VMTask *task, AKSValue *dstslot,
                   AKSValue *taskval_ptr, const char **err_out) {
  VMTask *target = ValToTask(*taskval_ptr);
  MutexLockNative(vm->globallock);
  if (target->state == 3) {
    if (target->haserror) {
      const char *errmsg = "Unknown task error";
      if (ValKind(target->result) == VALSTR) {
        errmsg = ValToStrPtr(target->result)->data;
      }
      MutexUnlockNative(vm->globallock);
      ValFree(taskval_ptr);
      *err_out = errmsg;
      return -1;
    }
    ValFree(dstslot);
    *dstslot = ValCopy(target->result);
    if (vm->sanitize_thread)
      AksSanOnAwait(vm, task, target);
    MutexUnlockNative(vm->globallock);
    ValFree(taskval_ptr);
    return 0;
  }
  if (target->awaitercount >= target->awaitercap) {
    target->awaitercap =
        target->awaitercap == 0 ? 4 : target->awaitercap * 2;
    target->awaiters =
        realloc(target->awaiters, target->awaitercap * sizeof(VMTask *));
  }
  target->awaiters[target->awaitercount++] = task;
  MutexUnlockNative(vm->globallock);
  task->state = 2;
  task->blockedon = target;
  task->blockedontype = 4;
  ValFree(taskval_ptr);
  return 2;
}

static void VMEnsureSpawnStack(VMTask *spawned, int needed) {
  if (!spawned || needed <= spawned->stackcap) return;
  int ncap = spawned->stackcap ? spawned->stackcap : MINSTACK;
  while (ncap < needed) ncap *= 2;
  AKSValue *ns = (AKSValue *)realloc(spawned->stack, (size_t)ncap * sizeof(AKSValue));
  if (!ns) return;
  for (int i = spawned->stackcap; i < ncap; i++) ns[i] = ValNull();
  spawned->stack = ns;
  spawned->stackcap = ncap;
}

static int VMFnHasRestArgs(const FnProto *fn) {
  if (!fn || !fn->chunk.code || fn->chunk.count <= 0) return 0;
  for (int ip = 0; ip < fn->chunk.count;) {
    if (fn->chunk.code[ip] == OPRESTARGS) return 1;
    int sz = VMGetInstrLen(fn->chunk.code[ip], &fn->chunk.code[ip]);
    ip += (sz > 0) ? sz : 1;
  }
  return 0;
}

VMTask *VMSpawnPopArgs(VM *vm, VMTask *parent, FnProto *callee, int argc,
                       AKSValue **stacktopptr) {
  AKSValue *base = *stacktopptr - argc;
  *stacktopptr = base;
  VMTask *spawned = TaskNew(vm, callee, 0);
  if (!spawned) {
    for (int i = 0; i < argc; i++) ValFree(&base[i]);
    return NULL;
  }
  int keep = VMFnHasRestArgs(callee) ? argc : (argc < callee->paramcount ? argc : callee->paramcount);
  int need = keep + 4;
  if (callee->maxregisters > need) need = callee->maxregisters + 4;
  VMEnsureSpawnStack(spawned, need);
  int copy_n = (keep < spawned->stackcap) ? keep : spawned->stackcap;
  for (int i = 0; i < copy_n; i++) {
    ValFree(&spawned->stack[i]);
    spawned->stack[i] = base[i];
  }
  for (int i = copy_n; i < argc; i++) {
    ValFree(&base[i]);
  }
  spawned->frames[0].argc = copy_n;
  if (copy_n > spawned->stacktop) spawned->stacktop = copy_n;
  if (vm->sanitize_thread)
    AksSanOnSpawn(vm, parent, spawned);
  int targetworker = (vm->workercount > 0) ? (rand() % vm->workercount) : 0;
  WorkerPushTail(&vm->workers[targetworker], spawned);
  return spawned;
}

AKSValue VMRegSpawnTask(VM *vm, VMTask *parent, FnProto *callee,
                        const AKSValue *args, int argc) {
  VMTask *spawned = TaskNew(vm, callee, 0);
  if (!spawned) return ValNull();
  int keep = VMFnHasRestArgs(callee) ? argc : (argc < callee->paramcount ? argc : callee->paramcount);
  int need = keep + 4;
  if (callee->maxregisters > need) need = callee->maxregisters + 4;
  VMEnsureSpawnStack(spawned, need);
  int copy_n = (keep < spawned->stackcap) ? keep : spawned->stackcap;
  for (int i = 0; i < copy_n; i++) {
    ValFree(&spawned->stack[i]);
    spawned->stack[i] = ValCopy(args[i]);
  }
  spawned->frames[0].argc = copy_n;
  if (copy_n > spawned->stacktop) spawned->stacktop = copy_n;
  if (vm->sanitize_thread)
    AksSanOnSpawn(vm, parent, spawned);
  int targetworker = (vm->workercount > 0) ? (rand() % vm->workercount) : 0;
  WorkerPushTail(&vm->workers[targetworker], spawned);
  return ValTask(spawned);
}
