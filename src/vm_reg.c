// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_internal.h"

#if defined(_MSC_VER)
#pragma auto_inline(off)
#pragma warning(push)
#pragma warning(disable : 4065)
#endif

int VMRunRegSlice(VM *vm, VMTask *task, int maxinstructions,
                  int *io_instructionsrun, RegInst *init_regip) {
  CallFrame *frame = &task->frames[task->framecount - 1];
  uint8_t *ip = frame->ip;
  AKSValue *stacktop = task->stack + task->stacktop;
  AKSValue *frameslots = task->stack + frame->slotsbase;
  AKSValue *stacklimit = task->stack + task->stackcap;
  int instructionsrun = *io_instructionsrun;
  int lastframecount = task->framecount;
  const int strict_ovf = vm->strict_ovf;
  RegInst *regip = init_regip;
  RegInst *curr_inst = NULL;

#define FRAME_GROW()                                                           \
  do {                                                                         \
    if (task->framecount >= task->framecap) {                                  \
      int _fi = (int)(frame - task->frames);                                   \
      VMFrameEnsure(task, task->framecount);                                   \
      frame = task->frames + _fi;                                              \
      frameslots = task->stack + frame->slotsbase;                             \
    }                                                                          \
  } while (0)
#define VM_ENTER_FRAME()                                                       \
  do {                                                                         \
    if (task->framecount - 1 >= 0 && task->framecount - 1 < MAXFRAMES) {       \
      task->arenatops[task->framecount - 1] = task->stackarenatop;             \
    }                                                                          \
    lastframecount = task->framecount;                                         \
  } while (0)
#define VM_EXIT_FRAME()                                                        \
  do {                                                                         \
    if (task->framecount >= 0 && task->framecount < MAXFRAMES) {               \
      task->stackarenatop = task->arenatops[task->framecount];                 \
    }                                                                          \
    lastframecount = task->framecount;                                         \
  } while (0)
#define STACK_GROW(needed)                                                     \
  do {                                                                         \
    if ((int)(needed) >= task->stackcap) {                                     \
      ptrdiff_t _so = stacktop - task->stack;                                  \
      ptrdiff_t _fo = frameslots - task->stack;                                \
      VMStackEnsure(task, (int)(needed) + 1);                                  \
      stacktop = task->stack + _so;                                            \
      frameslots = task->stack + _fo;                                          \
      stacklimit = task->stack + task->stackcap;                               \
    }                                                                          \
  } while (0)
#define RaiseX(vmptr, msg, ipptr, stptr, frptr, fsptr)                         \
  do {                                                                         \
    int _rrc = VMRegRaiseHelper((vmptr), task, (msg), (ipptr), (stptr),        \
                                (frptr), (fsptr), &regip, io_instructionsrun,  \
                                instructionsrun);                              \
    if (_rrc == 1)                                                             \
      goto enter_register_interpreter_loop;                                    \
    if (_rrc == 3)                                                             \
      return 3;                                                                \
  } while (0)
#define RAISE_UNHANDLED_BUILTIN(callee_fn, call_argc)                          \
  do {                                                                         \
    char _ub_msg[192];                                                         \
    VMFormatUnhandledBuiltin(&stacktop, (call_argc), (callee_fn), _ub_msg,     \
                             sizeof(_ub_msg));                                 \
    RaiseX(vm, _ub_msg, &ip, &stacktop, &frame, &frameslots);                  \
  } while (0)
#define VMExecuteStdlib(vmptr, name, argc, stptr)                              \
  VMDispatchFastOrStdlib(vmptr, task, NULL, name, argc, stptr)
#define DispatchStdlib(vmptr, callee, name, argc, stptr)                       \
  VMDispatchFastOrStdlib(vmptr, task, callee, name, argc, stptr)
#define PUSH(val)                                                              \
  do {                                                                         \
    if (stacktop >= stacklimit) {                                              \
      ptrdiff_t _so = stacktop - task->stack;                                  \
      ptrdiff_t _fo = frameslots - task->stack;                                \
      VMStackEnsure(task, (int)_so + 1);                                       \
      stacktop = task->stack + _so;                                            \
      frameslots = task->stack + _fo;                                          \
      stacklimit = task->stack + task->stackcap;                               \
    }                                                                          \
    *stacktop++ = (val);                                                       \
  } while (0)
#define POP() (*--stacktop)

  if (regip)
    goto enter_register_interpreter_loop;

  if (task->blockedonstdlib) {
    stacktop = task->stack + task->stacktop;
  } else {
    stacktop = task->stack + frame->slotsbase + frame->fn->maxregisters;
  }
  int offset = (int)(ip - frame->fn->chunk.code);
  int regoffset = frame->fn->offsettomap[offset];
  regip = (RegInst *)frame->fn->regcode + regoffset;

#if defined(__GNUC__) || defined(__clang__)
  static void *reg_dispatch_table[] = {
      &&do_regophalt,      &&do_regoppushconst,   &&do_regopload,
      &&do_regopstore,     &&do_regoploadglobal,  &&do_regopstoreglobal,
      &&do_regopadd,       &&do_regopsub,         &&do_regopmul,
      &&do_regopdiv,       &&do_regopmod,         &&do_regopneg,
      &&do_regoplt,        &&do_regopgt,          &&do_regoplte,
      &&do_regopgte,       &&do_regopeq,          &&do_regopneq,
      &&do_regopand,       &&do_regopor,          &&do_regopnot,
      &&do_regopjmp,       &&do_regopjmpiffalse,  &&do_regopjmpifnull,
      &&do_regopcall,      &&do_regopcalldynamic, &&do_regopret,
      &&do_regopretval,    &&do_regopnewarr,      &&do_regopnewtuple,
      &&do_regoparrget,    &&do_regoparrset,      &&do_regopnewstruct,
      &&do_regopgetfield,  &&do_regopsetfield,    &&do_regopinc,
      &&do_regopdec,       &&do_regoppushfn,      &&do_regoptrypush,
      &&do_regoptrypop,    &&do_regopthrow,       &&do_regopcoalesce,
      &&do_regoprange,     &&do_regoptailcall,    &&do_regopspawn,
      &&do_regopawait,     &&do_regopshl,         &&do_regopshr,
      &&do_regopbitand,    &&do_regopbitor,       &&do_regopbitxor,
      &&do_regopbitnot,    &&do_regopapply,       &&do_regoprestargs,
      &&do_regopaddreg,    &&do_regopaddint,      &&do_regopcopy,
      &&do_regopwriteln,   &&do_regopinputstr,    &&do_regopprintrepl,
      &&do_regoptypeof,    &&do_regopclonestruct, &&do_regopcastint,
      &&do_regopcastfloat, &&do_regopcastbool,    &&do_regopcaststr};
#define REG_DISPATCH()                                                         \
  do {                                                                         \
    curr_inst = regip++;                                                       \
    goto *reg_dispatch_table[curr_inst->op];                                   \
  } while (0)
#else
#define REG_DISPATCH() goto reg_dispatch_switch;
#endif

#if defined(__GNUC__) || defined(__clang__)
#define REG_DISPATCH_OR_BREAK() goto enter_register_interpreter_loop
#else
#define REG_DISPATCH_OR_BREAK() break
#endif

/* Fast dispatch: bypass the outer for(;;) preamble for pure computation ops
 * that cannot raise exceptions, modify task state, or change frame count.
 * Skips all loop preamble checks for maximum throughput. */
#if defined(__GNUC__) || defined(__clang__)
#define REG_DISPATCH_FAST()                                                    \
  do {                                                                         \
    instructionsrun++;                                                         \
    curr_inst = regip++;                                                       \
    goto *reg_dispatch_table[curr_inst->op];                                   \
  } while (0)
#else
#define REG_DISPATCH_FAST() break
#endif

enter_register_interpreter_loop:
  for (;;) {
    while (task->framecount > lastframecount) {
      if (lastframecount >= 0 && lastframecount < MAXFRAMES) {
        task->arenatops[lastframecount] = task->stackarenatop;
      }
      lastframecount++;
    }
    while (task->framecount < lastframecount) {
      lastframecount--;
      if (lastframecount >= 0 && lastframecount < MAXFRAMES) {
        task->stackarenatop = task->arenatops[lastframecount];
      }
    }
    if (task->state == 3) {
      ip = frame->fn->chunk.code +
           VMGetBytecodeOffset(frame->fn,
                               (int)(regip - (RegInst *)frame->fn->regcode));
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      {
        *io_instructionsrun = instructionsrun;
        return -1;
      }
    }
    if (task->cancelled) {
      task->cancelled = 0;
      ip = frame->fn->chunk.code +
           VMGetBytecodeOffset(frame->fn,
                               (int)(regip - (RegInst *)frame->fn->regcode));
      RaiseX(vm, "CancelledError: task was cancelled", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    if (instructionsrun >= maxinstructions) {
      ip = frame->fn->chunk.code +
           VMGetBytecodeOffset(frame->fn,
                               (int)(regip - (RegInst *)frame->fn->regcode));
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      {
        *io_instructionsrun = instructionsrun;
        return 0;
      }
    }
    instructionsrun++;
    vm->instructioncount++;
    gVMProfiling.total_instructions++;

    if (vm->sandboxenabled) {
      task->totalinstructionsrun++;
      if (task->totalinstructionsrun > 5000000) {
        ip = frame->fn->chunk.code +
             VMGetBytecodeOffset(frame->fn,
                                 (int)(regip - (RegInst *)frame->fn->regcode));
        RaiseX(vm, "SandboxError: execution instruction limit exceeded", &ip,
               &stacktop, &frame, &frameslots);
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        {
          *io_instructionsrun = instructionsrun;
          return -1;
        }
      }
    }

    if (gCoverageEnabled && frame->fn->chunk.executed) {
      int currentoffset = (int)(ip - frame->fn->chunk.code);
      if (regip) {
        currentoffset = regip->bytecodeoffset;
      }
      frame->fn->chunk.executed[currentoffset] = 1;
    }

    if (GDapActive) {
      int currentoffset = (int)(ip - frame->fn->chunk.code);
      if (regip) {
        currentoffset = regip->bytecodeoffset;
      }
      frame->ip = frame->fn->chunk.code + currentoffset;
      task->stacktop = (int)(stacktop - task->stack);
      DAPCheckDebugger(vm, task, frame, currentoffset);
      ip = frame->ip;
      int newoffset = (int)(ip - frame->fn->chunk.code);
      int newregoffset = -1;
      if (frame->fn->offsettomap) {
        for (int scan = newoffset; scan < frame->fn->chunk.count; scan++) {
          if (frame->fn->offsettomap[scan] >= 0) {
            newregoffset = frame->fn->offsettomap[scan];
            break;
          }
        }
      }
      if (newregoffset >= 0 && frame->fn->regcode) {
        regip = (RegInst *)frame->fn->regcode + newregoffset;
      }
      stacktop = task->stack + task->stacktop;
      frameslots = task->stack + frame->slotsbase;
    }

    if (!frame->fn->regcode) {
      ip = frame->ip;
      {
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        *io_instructionsrun = instructionsrun;
        return 3;
      }
    }

    if (vm->profilingmode) {
      RegInst temp_inst = *regip;
      uint8_t orig_op = frame->fn->chunk.code[temp_inst.bytecodeoffset];
      vm->instructioncounters[orig_op]++;
    }

    REG_DISPATCH();

#if !defined(__GNUC__) && !defined(__clang__)
  reg_dispatch_switch:
    curr_inst = regip++;
    switch (curr_inst->op) {
#endif

#if defined(__GNUC__) || defined(__clang__)
    do_regophalt: {
#else
  case regophalt: {
#endif
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (task->framecount > 1) {
        int canaryidx = frame->slotsbase - 1;
        if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
            ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
          fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
          exit(1);
        }
        for (int i = 0; i < frame->fn->maxregisters; i++) {
          ValFree(&frameslots[i]);
        }
        ValFree(&task->stack[canaryidx]);
        VMRestoreEffectContOnFramePop(task);
        task->framecount--;
        CallFrame *prevframe = &task->frames[task->framecount - 1];
        stacktop = task->stack + frame->slotsbase - 1;
        frame = prevframe;
        frameslots = task->stack + frame->slotsbase;
        if (frame->fn->regcode) {
          int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
          int regoffset = frame->fn->offsettomap[bytecodeoffset];
          regip = (RegInst *)frame->fn->regcode + regoffset + 1;
          RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
          ValFree(&frameslots[callinst->dst]);
          frameslots[callinst->dst] = ValNull();
        } else {
          ip = frame->ip;
          PUSH(ValNull());
        }
      } else {
        for (int i = 0; i < frame->fn->maxregisters; i++) {
          ValFree(&frameslots[i]);
        }
        task->stacktop = frame->slotsbase;
        task->result = ValNull();
        {
          *io_instructionsrun = instructionsrun;
          return 1;
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoppushconst: {
#else
  case regoppushconst: {
#endif
      AKSValue cval = curr_inst->constval;
      if (ValIsPrimitive(cval)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = cval;
      } else {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValCopy(cval);
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopload: {
#else
  case regopload: {
#endif
      if (curr_inst->dst == curr_inst->src1) {
        REG_DISPATCH_FAST();
      }
      AKSValue src = frameslots[curr_inst->src1];
      if (ValIsPrimitive(frameslots[curr_inst->dst]) & ValIsPrimitive(src)) {
        frameslots[curr_inst->dst] = src;
      } else {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValCopy(src);
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopstore: {
#else
  case regopstore: {
#endif
      if (curr_inst->dst == curr_inst->src1) {
        REG_DISPATCH_FAST();
      }
      AKSValue src = frameslots[curr_inst->src1];
      if (ValIsPrimitive(frameslots[curr_inst->dst]) & ValIsPrimitive(src)) {
        frameslots[curr_inst->dst] = src;
      } else {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValCopy(src);
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoploadglobal: {
#else
  case regoploadglobal: {
#endif
      const char *name = vm->strpool[curr_inst->src1];
      int found = -1;
      int ipoffset = curr_inst->bytecodeoffset;
      if (frame->fn->chunk.globalcache) {
        int cachedidx = frame->fn->chunk.globalcache[ipoffset];
        if (cachedidx >= 0 && cachedidx < vm->globalcount &&
            (vm->globals[cachedidx].name == name ||
             strcmp(vm->globals[cachedidx].name, name) == 0)) {
          found = cachedidx;
        }
      }
      if (found < 0) {
        for (int i = 0; i < vm->globalcount; i++) {
          if (vm->globals[i].name == name ||
              strcmp(vm->globals[i].name, name) == 0) {
            found = i;
            break;
          }
        }
        if (found >= 0 && frame->fn->chunk.globalcache) {
          frame->fn->chunk.globalcache[ipoffset] = found;
        }
      }
      ValFree(&frameslots[curr_inst->dst]);
      if (found >= 0) {
        if (vm->sanitize_thread) {
          int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 &&
                    ipoffset < frame->fn->chunk.count)
                       ? frame->fn->chunk.lines[ipoffset]
                       : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[found],
                             vm->globals[found].name, 0, ln);
        }
        frameslots[curr_inst->dst] = ValCopy(vm->globals[found].val);
      } else {
        frameslots[curr_inst->dst] = ValNull();
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopstoreglobal: {
#else
  case regopstoreglobal: {
#endif
      const char *name = vm->strpool[curr_inst->src2];
      AKSValue val = ValCopy(frameslots[curr_inst->src1]);
      int found = -1;
      int ipoffset = curr_inst->bytecodeoffset;
      if (frame->fn->chunk.globalcache) {
        int cachedidx = frame->fn->chunk.globalcache[ipoffset];
        if (cachedidx >= 0 && cachedidx < vm->globalcount &&
            (vm->globals[cachedidx].name == name ||
             strcmp(vm->globals[cachedidx].name, name) == 0)) {
          found = cachedidx;
        }
      }
      if (found < 0) {
        for (int i = 0; i < vm->globalcount; i++) {
          if (vm->globals[i].name == name ||
              strcmp(vm->globals[i].name, name) == 0) {
            found = i;
            break;
          }
        }
        if (found >= 0 && frame->fn->chunk.globalcache) {
          frame->fn->chunk.globalcache[ipoffset] = found;
        }
      }
      if (found >= 0) {
        if (vm->sanitize_thread) {
          int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 &&
                    ipoffset < frame->fn->chunk.count)
                       ? frame->fn->chunk.lines[ipoffset]
                       : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[found],
                             vm->globals[found].name, 1, ln);
        }
        ValFree(&vm->globals[found].val);
        vm->globals[found].val = val;
      } else {
        if (vm->globalcount < MAXGLOBALS) {
          int new_idx = vm->globalcount;
          vm->globals[new_idx].name = strdup(name);
          vm->globals[new_idx].val = val;
          vm->globalcount++;
          if (vm->sanitize_thread) {
            int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 &&
                      ipoffset < frame->fn->chunk.count)
                         ? frame->fn->chunk.lines[ipoffset]
                         : 0;
            AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[new_idx],
                               vm->globals[new_idx].name, 1, ln);
          }
        } else {
          fprintf(stderr,
                  "Runtime error: global variable capacity exceeded (%d)\n",
                  MAXGLOBALS);
          ValFree(&val);
          {
            *io_instructionsrun = instructionsrun;
            return 0;
          }
        }
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopadd: {
#else
  case regopadd: {
#endif
      /* Fast path: int+int without overflow — no ip saves, no preamble */
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        int64_t r;
        if (!ChkAddOvf(ValToIntUnchecked(a), ValToIntUnchecked(b), &r)) {
          AKSValue res = ValInt(r);
          if (!ValIsPrimitive(frameslots[curr_inst->dst]))
            ValFreeFunc(&frameslots[curr_inst->dst]);
          else
            vm->static_rc_eliminated++;
          frameslots[curr_inst->dst] = res;
          REG_DISPATCH_FAST();
        }
      }
      /* Slow path: struct overloads, float ops, string concat, or overflow */
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opadd", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots)) {
        continue;
      }
      AKSValue res;
      if (ValIsInt(a) && ValIsInt(b)) {
        /* Overflow confirmed by fast-path check */
        if (strict_ovf) {
          RaiseX(vm, "IntegerOverflowException: addition overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        }
        res = ValFloat((double)ValToIntUnchecked(a) +
                       (double)ValToIntUnchecked(b));
      } else if (ValIsFloat(a) && ValIsFloat(b)) {
        res = ValFloat(ValToFloat(a) + ValToFloat(b));
      } else if (ValIsFloat(a) && ValIsInt(b)) {
        res = ValFloat(ValToFloat(a) + (double)ValToIntUnchecked(b));
      } else if (ValIsInt(a) && ValIsFloat(b)) {
        res = ValFloat((double)ValToIntUnchecked(a) + ValToFloat(b));
      } else {
        res = ValAdd(a, b);
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopsub: {
#else
  case regopsub: {
#endif
      /* Fast path: int-int without overflow */
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        int64_t r;
        if (!ChkSubOvf(ValToIntUnchecked(a), ValToIntUnchecked(b), &r)) {
          AKSValue res = ValInt(r);
          if (!ValIsPrimitive(frameslots[curr_inst->dst]))
            ValFreeFunc(&frameslots[curr_inst->dst]);
          else
            vm->static_rc_eliminated++;
          frameslots[curr_inst->dst] = res;
          REG_DISPATCH_FAST();
        }
      }
      /* Slow path */
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opsub", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res;
      if (ValIsInt(a) && ValIsInt(b)) {
        if (strict_ovf) {
          RaiseX(vm, "IntegerOverflowException: subtraction overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        }
        res = ValFloat((double)ValToIntUnchecked(a) -
                       (double)ValToIntUnchecked(b));
      } else if (ValIsFloat(a) && ValIsFloat(b)) {
        res = ValFloat(ValToFloat(a) - ValToFloat(b));
      } else if (ValIsFloat(a) && ValIsInt(b)) {
        res = ValFloat(ValToFloat(a) - (double)ValToIntUnchecked(b));
      } else if (ValIsInt(a) && ValIsFloat(b)) {
        res = ValFloat((double)ValToIntUnchecked(a) - ValToFloat(b));
      } else {
        res = ValSub(a, b);
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopmul: {
#else
  case regopmul: {
#endif
      /* Fast path: int*int without overflow */
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        int64_t r;
        if (!ChkMulOvf(ValToIntUnchecked(a), ValToIntUnchecked(b), &r)) {
          AKSValue res = ValInt(r);
          if (!ValIsPrimitive(frameslots[curr_inst->dst]))
            ValFreeFunc(&frameslots[curr_inst->dst]);
          else
            vm->static_rc_eliminated++;
          frameslots[curr_inst->dst] = res;
          REG_DISPATCH_FAST();
        }
      }
      /* Slow path */
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opmul", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res;
      if (ValIsInt(a) && ValIsInt(b)) {
        if (strict_ovf) {
          RaiseX(vm, "IntegerOverflowException: multiplication overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        }
        res = ValFloat((double)ValToIntUnchecked(a) *
                       (double)ValToIntUnchecked(b));
      } else if (ValIsFloat(a) && ValIsFloat(b)) {
        res = ValFloat(ValToFloat(a) * ValToFloat(b));
      } else if (ValIsFloat(a) && ValIsInt(b)) {
        res = ValFloat(ValToFloat(a) * (double)ValToIntUnchecked(b));
      } else if (ValIsInt(a) && ValIsFloat(b)) {
        res = ValFloat((double)ValToIntUnchecked(a) * ValToFloat(b));
      } else {
        res = ValMul(a, b);
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopdiv: {
#else
  case regopdiv: {
#endif
      /* Fast path: int / int without div-by-zero or overflow */
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        int64_t va = ValToIntUnchecked(a);
        int64_t vb = ValToIntUnchecked(b);
        if (vb != 0 && !(va == -140737488355328LL && vb == -1)) {
          AKSValue res = ValInt(va / vb);
          if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
            ValFreeFunc(&frameslots[curr_inst->dst]);
          } else {
            vm->static_rc_eliminated++;
          }
          frameslots[curr_inst->dst] = res;
          REG_DISPATCH_FAST();
        }
      }
      /* Slow path */
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(frameslots[curr_inst->src1]) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opdiv", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      if ((ValKind(b) == VALINT && ValToInt(b) == 0) ||
          (ValKind(b) == VALFLOAT && ValToFloat(b) == 0.0)) {
        RaiseX(vm, "division by zero", &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      AKSValue res;
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t va = ValToInt(a);
        int64_t vb = ValToInt(b);
        if (va == -140737488355328LL && vb == -1) {
          if (strict_ovf) {
            RaiseX(vm, "IntegerOverflowException: division overflow", &ip,
                   &stacktop, &frame, &frameslots);
            continue;
          } else {
            res = ValFloat((double)va / -1.0);
          }
        } else {
          res = ValInt(va / vb);
        }
      } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
        res = ValFloat(ValToFloat(a) / ValToFloat(b));
      } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
        res = ValFloat(ValToFloat(a) / (double)ValToInt(b));
      } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
        res = ValFloat((double)ValToInt(a) / ValToFloat(b));
      } else {
        res = ValDiv(a, b);
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopmod: {
#else
  case regopmod: {
#endif
      /* Fast path: int % int without mod-by-zero or overflow */
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        int64_t va = ValToIntUnchecked(a);
        int64_t vb = ValToIntUnchecked(b);
        if (vb != 0 && !(va == -140737488355328LL && vb == -1)) {
          AKSValue res = ValInt(va % vb);
          if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
            ValFreeFunc(&frameslots[curr_inst->dst]);
          } else {
            vm->static_rc_eliminated++;
          }
          frameslots[curr_inst->dst] = res;
          REG_DISPATCH_FAST();
        }
      }
      /* Slow path */
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(frameslots[curr_inst->src1]) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opmod", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      if ((ValKind(b) == VALINT && ValToInt(b) == 0) ||
          (ValKind(b) == VALFLOAT && ValToFloat(b) == 0.0)) {
        RaiseX(vm, "modulo by zero", &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      AKSValue res;
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t va = ValToInt(a);
        int64_t vb = ValToInt(b);
        if (va == -140737488355328LL && vb == -1) {
          if (strict_ovf) {
            RaiseX(vm, "IntegerOverflowException: modulo overflow", &ip,
                   &stacktop, &frame, &frameslots);
            continue;
          } else {
            res = ValInt(0);
          }
        } else {
          res = ValInt(va % vb);
        }
      } else {
        res = ValMod(a, b);
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopneg: {
#else
  case regopneg: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue res;
      if (ValKind(a) == VALINT) {
        int64_t val = ValToInt(a);
        if (val == -140737488355328LL) {
          if (strict_ovf) {
            ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            RaiseX(vm, "IntegerOverflowException: negation overflow", &ip,
                   &stacktop, &frame, &frameslots);
            continue;
          } else {
            res = ValFloat(-(double)-140737488355328LL);
          }
        } else {
          res = ValInt(-val);
        }
      } else {
        res = ValNeg(a);
      }
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoplt: {
#else
  case regoplt: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] =
            ValBool(ValToIntUnchecked(a) < ValToIntUnchecked(b));
        REG_DISPATCH_FAST();
      }
      if (ValIsFloat(a) & ValIsFloat(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = ValBool(ValToFloat(a) < ValToFloat(b));
        REG_DISPATCH_FAST();
      }
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "oplt", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res = ValLt(a, b);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopgt: {
#else
  case regopgt: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] =
            ValBool(ValToIntUnchecked(a) > ValToIntUnchecked(b));
        REG_DISPATCH_FAST();
      }
      if (ValIsFloat(a) & ValIsFloat(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = ValBool(ValToFloat(a) > ValToFloat(b));
        REG_DISPATCH_FAST();
      }
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opgt", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res = ValGt(a, b);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoplte: {
#else
  case regoplte: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] =
            ValBool(ValToIntUnchecked(a) <= ValToIntUnchecked(b));
        REG_DISPATCH_FAST();
      }
      if (ValIsFloat(a) & ValIsFloat(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = ValBool(ValToFloat(a) <= ValToFloat(b));
        REG_DISPATCH_FAST();
      }
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "oplte", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res = ValLte(a, b);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopgte: {
#else
  case regopgte: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] =
            ValBool(ValToIntUnchecked(a) >= ValToIntUnchecked(b));
        REG_DISPATCH_FAST();
      }
      if (ValIsFloat(a) & ValIsFloat(b)) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = ValBool(ValToFloat(a) >= ValToFloat(b));
        REG_DISPATCH_FAST();
      }
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opgte", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res = ValGte(a, b);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopeq: {
#else
  case regopeq: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsPrimitive(a) && ValIsPrimitive(b) &&
          (ValIsInt(a) == ValIsInt(b))) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = ValBool(a == b);
        REG_DISPATCH_FAST();
      }
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opeq", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res = ValEq(a, b);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopneq: {
#else
  case regopneq: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsPrimitive(a) && ValIsPrimitive(b) &&
          (ValIsInt(a) == ValIsInt(b))) {
        if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        }
        frameslots[curr_inst->dst] = ValBool(a != b);
        REG_DISPATCH_FAST();
      }
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(a) == VALSTRUCT &&
          VMRegCheckOverload(vm, task, "opneq", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res = ValNeq(a, b);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopand: {
#else
  case regopand: {
#endif
      AKSValue res =
          ValAnd(frameslots[curr_inst->src1], frameslots[curr_inst->src2]);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopor: {
#else
  case regopor: {
#endif
      AKSValue res =
          ValOr(frameslots[curr_inst->src1], frameslots[curr_inst->src2]);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopnot: {
#else
  case regopnot: {
#endif
      AKSValue res = ValNot(frameslots[curr_inst->src1]);
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoptypeof: {
#else
  case regoptypeof: {
#endif
      AKSValue val = frameslots[curr_inst->src1];
      AKSValue res = ValTypeof(val);
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcastint: {
#else
  case regopcastint: {
#endif
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      AKSValue val = frameslots[curr_inst->src1];
      int cast_ok = 1;
      AKSValue res = ValCastInt(val, &cast_ok);
      if (!cast_ok) {
        char cast_errbuf[256];
        AKSValue vs = ValToStr(val);
        snprintf(
            cast_errbuf, sizeof(cast_errbuf),
            "CastError: cannot cast value '%s' to int  -  expected a valid "
            "integer string",
            ValToStrPtr(vs)->data);
        ValFree(&vs);
        RaiseX(vm, cast_errbuf, &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcastfloat: {
#else
  case regopcastfloat: {
#endif
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      AKSValue val = frameslots[curr_inst->src1];
      int cast_ok = 1;
      AKSValue res = ValCastFloat(val, &cast_ok);
      if (!cast_ok) {
        char cast_errbuf[256];
        AKSValue vs = ValToStr(val);
        snprintf(cast_errbuf, sizeof(cast_errbuf),
                 "CastError: cannot cast value '%s' to float  -  expected a "
                 "valid number string",
                 ValToStrPtr(vs)->data);
        ValFree(&vs);
        RaiseX(vm, cast_errbuf, &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcastbool: {
#else
  case regopcastbool: {
#endif
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      AKSValue val = frameslots[curr_inst->src1];
      int cast_ok = 1;
      AKSValue res = ValCastBool(val, &cast_ok);
      if (!cast_ok) {
        char cast_errbuf[256];
        AKSValue vs = ValToStr(val);
        snprintf(cast_errbuf, sizeof(cast_errbuf),
                 "CastError: cannot cast value '%s' to bool  -  expected '1', "
                 "'0', 'true', or 'false'",
                 ValToStrPtr(vs)->data);
        ValFree(&vs);
        RaiseX(vm, cast_errbuf, &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcaststr: {
#else
  case regopcaststr: {
#endif
      AKSValue val = frameslots[curr_inst->src1];
      AKSValue res = ValCastStr(val);
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopclonestruct: {
#else
  case regopclonestruct: {
#endif
      AKSValue srcval = frameslots[curr_inst->src1];
      int dst = curr_inst->dst;
      if (ValKind(srcval) != VALSTRUCT) {
        ValFree(&frameslots[dst]);
        frameslots[dst] = ValCopy(srcval);
      } else {
        AKSStruct *src = ValToObj(srcval);
        AKSValue cloneval = ValStruct(src->typename);
        AKSStruct *dststruct = ValToObj(cloneval);
        dststruct->fieldcount = src->fieldcount;
        if (src->fieldcount > 0) {
          dststruct->fieldnames = malloc(src->fieldcount * sizeof(char *));
          dststruct->fieldvals = malloc(src->fieldcount * sizeof(AKSValue));
          for (int i = 0; i < src->fieldcount; i++) {
            dststruct->fieldnames[i] = strdup(src->fieldnames[i]);
            dststruct->fieldvals[i] = ValCopy(src->fieldvals[i]);
          }
        } else {
          dststruct->fieldnames = NULL;
          dststruct->fieldvals = NULL;
        }
        ValFree(&frameslots[dst]);
        frameslots[dst] = cloneval;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopjmp: {
#else
  case regopjmp: {
#endif
      int curr_idx = (int)(regip - (RegInst *)frame->fn->regcode);
      if (curr_inst->targetip <= curr_idx && frame->fn->chunk.loopcounters) {
        RegInst *target_inst =
            (RegInst *)frame->fn->regcode + curr_inst->targetip;
        int targetoffset = target_inst->bytecodeoffset;
        int endoffset = curr_inst->bytecodeoffset;
        if (targetoffset >= 0 && targetoffset < frame->fn->chunk.count) {
          AksGcCollectIfReady();
          frame->fn->chunk.loopcounters[targetoffset]++;
          if (DetectHotLoop(vm, frame->fn, targetoffset) &&
              !VMHasJITCompiled(frame->fn, targetoffset, vm)) {
            VMTriggerJIT(vm, frame->fn, targetoffset, endoffset);
          }
          if (VMHasJITCompiled(frame->fn, targetoffset, vm)) {
            task->tracingmode = 0;
            task->tracestepcount = 0;
            task->stacktop = (int)(stacktop - task->stack);
            VMExecuteJITCompiled(vm, task, frame->fn, targetoffset, &stacktop,
                                 &frame, &frameslots, &ip);
            regip = (RegInst *)frame->fn->regcode + curr_inst->targetip;
            REG_DISPATCH_OR_BREAK();
          }
        }
      }
      regip = (RegInst *)frame->fn->regcode + curr_inst->targetip;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopjmpiffalse: {
#else
  case regopjmpiffalse: {
#endif
      if (!ValIsTruthy(frameslots[curr_inst->src1])) {
        int curr_idx = (int)(regip - (RegInst *)frame->fn->regcode);
        if (curr_inst->targetip <= curr_idx && frame->fn->chunk.loopcounters) {
          RegInst *target_inst =
              (RegInst *)frame->fn->regcode + curr_inst->targetip;
          int targetoffset = target_inst->bytecodeoffset;
          int endoffset = curr_inst->bytecodeoffset;
          if (targetoffset >= 0 && targetoffset < frame->fn->chunk.count) {
            frame->fn->chunk.loopcounters[targetoffset]++;
            if (DetectHotLoop(vm, frame->fn, targetoffset) &&
                !VMHasJITCompiled(frame->fn, targetoffset, vm)) {
              VMTriggerJIT(vm, frame->fn, targetoffset, endoffset);
            }
            if (VMHasJITCompiled(frame->fn, targetoffset, vm)) {
              task->tracingmode = 0;
              task->tracestepcount = 0;
              task->stacktop = (int)(stacktop - task->stack);
              VMExecuteJITCompiled(vm, task, frame->fn, targetoffset, &stacktop,
                                   &frame, &frameslots, &ip);
              regip = (RegInst *)frame->fn->regcode + curr_inst->targetip;
              REG_DISPATCH_OR_BREAK();
            }
          }
        }
        regip = (RegInst *)frame->fn->regcode + curr_inst->targetip;
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopjmpifnull: {
#else
  case regopjmpifnull: {
#endif
      if (ValKind(frameslots[curr_inst->src1]) == VALNULL) {
        regip = (RegInst *)frame->fn->regcode + curr_inst->targetip;
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcall: {
#else
  case regopcall: {
#endif
      int dst = curr_inst->dst;
      uint16_t fnid = curr_inst->src1;
      uint8_t argc = (uint8_t)curr_inst->src2;
      FnProto *callee = vm->fns[fnid];

      if (callee->isasync) {
        AKSValue async_res = VMRegSpawnTask(vm, task, callee, &frameslots[dst], argc);
        ValFree(&frameslots[dst]);
        frameslots[dst] = async_res;
        REG_DISPATCH_OR_BREAK();
      }

      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      int res;
      int was_blocked = task->blockedonstdlib;
      if (was_blocked) {
        task->blockedonstdlib = 0;
        res =
            VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      } else {
        for (int i = 0; i < argc; i++) {
          *stacktop++ = ValCopy(frameslots[dst + i]);
        }
        res = (callee && callee->chunk.count == 0)
                  ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop)
                  : 0;
      }

      if (res == -2) {
        VMRegBlockOnStdlib(task, was_blocked, callee ? callee->name : NULL, argc,
                           &regip, stacktop, io_instructionsrun, instructionsrun);
        return 2;
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else if (res == 1) {
        AKSValue ret = POP();
        ValFree(&frameslots[dst]);
        frameslots[dst] = ret;
      } else {
        frame->ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        ip = frame->ip;
        if (!callee || callee->chunk.count == 0 || !callee->chunk.code) {
          RAISE_UNHANDLED_BUILTIN(callee, argc);
          continue;
        }
        VMEnsureFnCountCap(vm, fnid);
        if (fnid < vm->fncallcounts_cap) {
          vm->fncallcounts[fnid]++;
          if (DetectHotFunction(vm, callee) &&
              !VMHasJITCompiled(callee, -1, vm)) {
            VMTriggerMethodJIT(vm, task, callee);
          }
        }
        if (VMHasJITCompiled(callee, -1, vm)) {
          AKSValue *canarypos = stacktop - argc;
          for (AKSValue *p = stacktop; p > canarypos; p--) {
            *p = *(p - 1);
          }
          *canarypos = ValInt(vm->stackcanary);
          stacktop++;

          FRAME_GROW();
          CallFrame *newframe = &task->frames[task->framecount++];
          newframe->fn = callee;
          newframe->slotsbase = (int)(canarypos + 1 - task->stack);
          newframe->argc = argc;

          int maxreg = callee->maxregisters;
          if (maxreg == 0)
            maxreg = callee->localcount;
          STACK_GROW(newframe->slotsbase + maxreg + 1);
          for (int i = argc; i < maxreg; i++) {
            task->stack[newframe->slotsbase + i] = ValNull();
          }
          stacktop = task->stack + newframe->slotsbase + argc;

          VMExecuteJITCompiled(vm, task, callee, -1, &stacktop, &newframe,
                               &frameslots, &ip);
          AKSValue ret = POP();
          task->framecount--;
          frame = &task->frames[task->framecount - 1];
          frameslots = task->stack + frame->slotsbase;
          ValFree(&frameslots[dst]);
          frameslots[dst] = ret;
          REG_DISPATCH_OR_BREAK();
        }

        if (task->framecount >= MAXFRAMES) {
          RaiseX(vm, "stack overflow (too many call frames)", &ip, &stacktop,
                 &frame, &frameslots);
          continue;
        }
        AKSValue *canarypos = stacktop - argc;
        for (AKSValue *p = stacktop; p > canarypos; p--) {
          *p = *(p - 1);
        }
        *canarypos = ValInt(vm->stackcanary);
        stacktop++;

        FRAME_GROW();
        CallFrame *newframe = &task->frames[task->framecount++];
        VM_ENTER_FRAME();
        newframe->fn = callee;
        newframe->ip = callee->chunk.code;
        newframe->slotsbase = (int)(canarypos + 1 - task->stack);
        newframe->argc = argc;

        int maxreg = callee->maxregisters;
        if (maxreg == 0)
          maxreg = callee->localcount;
        STACK_GROW(newframe->slotsbase + maxreg + 1);
        for (int i = argc; i < maxreg; i++) {
          task->stack[newframe->slotsbase + i] = ValNull();
        }
        stacktop = task->stack + newframe->slotsbase + maxreg;

        frame = newframe;
        frameslots = task->stack + frame->slotsbase;
        if (frame->fn->regcode) {
          regip = (RegInst *)frame->fn->regcode;
        } else {
          ip = frame->ip;
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcalldynamic: {
#else
  case regopcalldynamic: {
#endif
      int dst = curr_inst->dst;
      int fnreg = curr_inst->src1;
      uint8_t argc = (uint8_t)curr_inst->src2;

      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      int res;
      FnProto *callee = NULL;
      int was_blocked = task->blockedonstdlib;
      if (was_blocked) {
        task->blockedonstdlib = 0;
        res =
            VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      } else {
        AKSValue calleeval = ValCopy(frameslots[fnreg]);
        int stack_pushed = 0;
        if (ValKind(calleeval) == VALBOUNDMETHOD) {
          AKSValue receiver = ValCopy(*ValToBoundMethod(calleeval)->receiver);
          char *methodname = strdup(ValToBoundMethod(calleeval)->name);
          ValFree(&calleeval);
          AKSStruct *s = ValToObj(receiver);
          int found = -1;
          for (int i = 0; i < s->fieldcount; i++) {
            if (strcmp(s->fieldnames[i], methodname) == 0) {
              found = i;
              break;
            }
          }
          uint16_t global_fnid = 65535;
          if (found < 0 && s->typename) {
            global_fnid = VMFindTypeMethod(vm, s->typename, methodname);
          }
          if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) ||
              global_fnid != 65535) {
            *stacktop++ = ValCopy(receiver);
            for (int i = 0; i < argc; i++) {
              *stacktop++ = ValCopy(frameslots[dst + i]);
            }
            argc++;
            if (found >= 0) {
              calleeval = ValCopy(s->fieldvals[found]);
            } else {
              calleeval = ValFn(global_fnid);
            }
            ValFree(&receiver);
            free(methodname);
            stack_pushed = 1;
          } else {
            AKSValue arr = ValArr(argc);
            ValToArr(arr)->count = argc;
            for (int i = 0; i < argc; i++) {
              ValToArr(arr)->items[i] = ValCopy(frameslots[dst + i]);
            }
            int mmfound = -1;
            for (int i = 0; i < s->fieldcount; i++) {
              if (strcmp(s->fieldnames[i], "methodmissing") == 0) {
                mmfound = i;
                break;
              }
            }
            if (mmfound < 0 || ValKind(s->fieldvals[mmfound]) != VALFN) {
              ValFree(&receiver);
              free(methodname);
              ValFree(&arr);
              RaiseX(vm, "methodmissing is not a function", &ip, &stacktop,
                     &frame, &frameslots);
              continue;
            }
            *stacktop++ = receiver;
            *stacktop++ = ValStr(methodname);
            free(methodname);
            *stacktop++ = arr;
            calleeval = ValCopy(s->fieldvals[mmfound]);
            argc = 3;
            stack_pushed = 1;
          }
        }
        if (ValKind(calleeval) != VALFN) {
          ValFree(&calleeval);
          RaiseX(vm, "expression is not a function", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        uint16_t fnid = ValToFn(calleeval);
        ValFree(&calleeval);

        if (fnid >= vm->fncount) {
          RaiseX(vm, "invalid function ID", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        callee = vm->fns[fnid];

        if (callee->isasync) {
          VMTask *spawned = TaskNew(vm, callee, 0);
          for (int i = 0; i < argc && i < callee->paramcount; i++) {
            ValFree(&spawned->stack[i]);
            spawned->stack[i] = ValCopy(stack_pushed ? *(stacktop - argc + i)
                                                     : frameslots[dst + i]);
          }
          if (stack_pushed) {
            for (int i = 0; i < argc; i++) {
              ValFree(--stacktop);
            }
          }
          int targetworker = rand() % vm->workercount;
          WorkerPushTail(&vm->workers[targetworker], spawned);
          ValFree(&frameslots[dst]);
          frameslots[dst] = ValTask(spawned);
          REG_DISPATCH_OR_BREAK();
        }

        if (!stack_pushed) {
          for (int i = 0; i < argc; i++) {
            *stacktop++ = ValCopy(frameslots[dst + i]);
          }
        }
        res = (callee && callee->chunk.count == 0)
                  ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop)
                  : 0;
      }

      if (res == -2) {
        VMRegBlockOnStdlib(task, was_blocked, callee ? callee->name : NULL, argc,
                           &regip, stacktop, io_instructionsrun, instructionsrun);
        return 2;
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else if (res == 1) {
        AKSValue ret = POP();
        ValFree(&frameslots[dst]);
        frameslots[dst] = ret;
      } else {
        frame->ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        ip = frame->ip;
        if (!callee || callee->chunk.count == 0 || !callee->chunk.code) {
          RAISE_UNHANDLED_BUILTIN(callee, argc);
          continue;
        }
        if (callee && callee->id < 4096) {
          vm->fncallcounts[callee->id]++;
          if (DetectHotFunction(vm, callee) &&
              !VMHasJITCompiled(callee, -1, vm)) {
            VMTriggerMethodJIT(vm, task, callee);
          }
        }
        if (VMHasJITCompiled(callee, -1, vm)) {
          AKSValue *canarypos = stacktop - argc;
          for (AKSValue *p = stacktop; p > canarypos; p--) {
            *p = *(p - 1);
          }
          *canarypos = ValInt(vm->stackcanary);
          stacktop++;

          FRAME_GROW();
          CallFrame *newframe = &task->frames[task->framecount++];
          newframe->fn = callee;
          newframe->slotsbase = (int)(canarypos + 1 - task->stack);
          newframe->argc = argc;

          int maxreg = callee->maxregisters;
          if (maxreg == 0)
            maxreg = callee->localcount;
          STACK_GROW(newframe->slotsbase + maxreg + 1);
          for (int i = argc; i < maxreg; i++) {
            task->stack[newframe->slotsbase + i] = ValNull();
          }
          stacktop = task->stack + newframe->slotsbase + argc;

          VMExecuteJITCompiled(vm, task, callee, -1, &stacktop, &newframe,
                               &frameslots, &ip);
          AKSValue ret = POP();
          task->framecount--;
          frame = &task->frames[task->framecount - 1];
          frameslots = task->stack + frame->slotsbase;
          ValFree(&frameslots[dst]);
          frameslots[dst] = ret;
          REG_DISPATCH_OR_BREAK();
        }

        if (task->framecount >= MAXFRAMES) {
          RaiseX(vm, "stack overflow (too many call frames)", &ip, &stacktop,
                 &frame, &frameslots);
          continue;
        }
        AKSValue *canarypos = stacktop - argc;
        for (AKSValue *p = stacktop; p > canarypos; p--) {
          *p = *(p - 1);
        }
        *canarypos = ValInt(vm->stackcanary);
        stacktop++;

        FRAME_GROW();
        CallFrame *newframe = &task->frames[task->framecount++];
        VM_ENTER_FRAME();
        newframe->fn = callee;
        newframe->ip = callee->chunk.code;
        newframe->slotsbase = (int)(canarypos + 1 - task->stack);
        newframe->argc = argc;

        int maxreg = callee->maxregisters;
        if (maxreg == 0)
          maxreg = callee->localcount;
        STACK_GROW(newframe->slotsbase + maxreg + 1);
        for (int i = argc; i < maxreg; i++) {
          task->stack[newframe->slotsbase + i] = ValNull();
        }
        stacktop = task->stack + newframe->slotsbase + maxreg;

        frame = newframe;
        frameslots = task->stack + frame->slotsbase;
        if (frame->fn->regcode) {
          regip = (RegInst *)frame->fn->regcode;
        } else {
          ip = frame->ip;
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopret: {
#else
  case regopret: {
#endif
      if (task->framecount > 1) {
        int canaryidx = frame->slotsbase - 1;
        if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
            ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
          fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
          exit(1);
        }
        int maxreg = frame->fn->maxregisters;
        if (maxreg == 0)
          maxreg = frame->fn->localcount;
        if (frame->argc > maxreg)
          maxreg = frame->argc;
        for (int i = 0; i < maxreg; i++) {
          ValFree(&frameslots[i]);
        }
        ValFree(&task->stack[canaryidx]);
        VMRestoreEffectContOnFramePop(task);
        task->framecount--;
        VM_EXIT_FRAME();
        CallFrame *prevframe = &task->frames[task->framecount - 1];
        stacktop = task->stack + frame->slotsbase - 1;
        frame = prevframe;
        frameslots = task->stack + frame->slotsbase;
        if (frame->fn->regcode) {
          uint8_t *call_ip = NULL;
          uint8_t *ip_val = frame->ip;
          if (ip_val >= frame->fn->chunk.code &&
              ip_val < frame->fn->chunk.code + frame->fn->chunk.count) {
            if (*ip_val == OPCALL || *ip_val == OPCALLDYNAMIC) {
              call_ip = ip_val;
            }
          }
          if (!call_ip) {
            if (ip_val - 4 >= frame->fn->chunk.code &&
                *(ip_val - 4) == OPCALL) {
              call_ip = ip_val - 4;
            } else if (ip_val - 2 >= frame->fn->chunk.code &&
                       *(ip_val - 2) == OPCALLDYNAMIC) {
              call_ip = ip_val - 2;
            }
          }
          if (call_ip) {
            int call_bytecode_offset = (int)(call_ip - frame->fn->chunk.code);
            int regoffset = frame->fn->offsettomap[call_bytecode_offset];
            regip = (RegInst *)frame->fn->regcode + regoffset + 1;
            RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
            ValFree(&frameslots[callinst->dst]);
            frameslots[callinst->dst] = ValNull();
          } else {
            int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
            int regoffset = frame->fn->offsettomap[bytecodeoffset];
            regip = (RegInst *)frame->fn->regcode + regoffset + 1;
            RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
            ValFree(&frameslots[callinst->dst]);
            frameslots[callinst->dst] = ValNull();
          }
        } else {
          ip = frame->ip;
          PUSH(ValNull());
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      } else {
        int maxreg = frame->fn->maxregisters;
        if (maxreg == 0)
          maxreg = frame->fn->localcount;
        for (int i = 0; i < maxreg; i++) {
          ValFree(&frameslots[i]);
        }
        task->stacktop = frame->slotsbase;
        task->result = ValNull();
        task->state = 3;
        {
          *io_instructionsrun = instructionsrun;
          return 1;
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopretval: {
#else
  case regopretval: {
#endif
      AKSValue ret = ValCopy(frameslots[curr_inst->src1]);
      if (task->framecount > 1) {
        int canaryidx = frame->slotsbase - 1;
        if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
            ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
          fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
          exit(1);
        }
        int maxreg = frame->fn->maxregisters;
        if (maxreg == 0)
          maxreg = frame->fn->localcount;
        if (frame->argc > maxreg)
          maxreg = frame->argc;
        for (int i = 0; i < maxreg; i++) {
          ValFree(&frameslots[i]);
        }
        ValFree(&task->stack[canaryidx]);
        VMRestoreEffectContOnFramePop(task);
        task->framecount--;
        VM_EXIT_FRAME();
        CallFrame *prevframe = &task->frames[task->framecount - 1];
        stacktop = task->stack + frame->slotsbase - 1;
        frame = prevframe;
        frameslots = task->stack + frame->slotsbase;
        if (frame->fn->regcode) {
          uint8_t *call_ip = NULL;
          uint8_t *ip_val = frame->ip;
          if (ip_val >= frame->fn->chunk.code &&
              ip_val < frame->fn->chunk.code + frame->fn->chunk.count) {
            if (*ip_val == OPCALL || *ip_val == OPCALLDYNAMIC) {
              call_ip = ip_val;
            }
          }
          if (!call_ip) {
            if (ip_val - 4 >= frame->fn->chunk.code &&
                *(ip_val - 4) == OPCALL) {
              call_ip = ip_val - 4;
            } else if (ip_val - 2 >= frame->fn->chunk.code &&
                       *(ip_val - 2) == OPCALLDYNAMIC) {
              call_ip = ip_val - 2;
            }
          }
          if (call_ip) {
            int call_bytecode_offset = (int)(call_ip - frame->fn->chunk.code);
            int regoffset = frame->fn->offsettomap[call_bytecode_offset];
            regip = (RegInst *)frame->fn->regcode + regoffset + 1;
            RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
            ValFree(&frameslots[callinst->dst]);
            frameslots[callinst->dst] = ret;
          } else {
            int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
            int regoffset = frame->fn->offsettomap[bytecodeoffset];
            regip = (RegInst *)frame->fn->regcode + regoffset + 1;
            RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
            ValFree(&frameslots[callinst->dst]);
            frameslots[callinst->dst] = ret;
          }
        } else {
          ip = frame->ip;
          PUSH(ret);
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      } else {
        int maxreg = frame->fn->maxregisters;
        if (maxreg == 0)
          maxreg = frame->fn->localcount;
        for (int i = 0; i < maxreg; i++) {
          ValFree(&frameslots[i]);
        }
        task->stacktop = frame->slotsbase;
        task->result = ret;
        task->state = 3;
        {
          *io_instructionsrun = instructionsrun;
          return 1;
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopnewarr: {
#else
  case regopnewarr: {
#endif
      int elcount = curr_inst->src1;
      int isstack = (elcount & 0x8000) != 0;
      elcount &= 0x7FFF;
      int dst = curr_inst->dst;
      AKSValue arrval = isstack ? ValArrStack(task, elcount) : ValArr(elcount);
      ValToArr(arrval)->count = elcount;
      for (int i = 0; i < elcount; i++) {
        ValToArr(arrval)->items[i] = ValCopy(frameslots[dst + i]);
      }
      ValFree(&frameslots[dst]);
      frameslots[dst] = arrval;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopnewtuple: {
#else
  case regopnewtuple: {
#endif
      int elcount = curr_inst->src1;
      int isstack = (elcount & 0x8000) != 0;
      elcount &= 0x7FFF;
      int dst = curr_inst->dst;
      AKSValue tupval =
          isstack ? ValTupleStack(task, elcount) : ValTuple(elcount);
      ValToTuple(tupval)->count = elcount;
      for (int i = 0; i < elcount; i++) {
        ValToTuple(tupval)->items[i] = ValCopy(frameslots[dst + i]);
      }
      ValFree(&frameslots[dst]);
      frameslots[dst] = tupval;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoparrget: {
#else
  case regoparrget: {
#endif
      AKSValue arrval = frameslots[curr_inst->src1];
      AKSValue idxval = frameslots[curr_inst->src2];
      /* Fast path: array[int] read */
      if (!vm->sanitize_address && !vm->sanitize_thread &&
          (ValIsArr(arrval) & ValIsInt(idxval))) {
        AKSArray *arr = ValToArr(arrval);
        int64_t idx = ValToIntUnchecked(idxval);
        if ((uint64_t)idx < (uint64_t)arr->count) {
          AKSValue item = arr->items[idx];
          if (ValIsPrimitive(item)) {
            if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
              ValFreeFunc(&frameslots[curr_inst->dst]);
            } else {
              vm->static_rc_eliminated++;
            }
            frameslots[curr_inst->dst] = item;
            REG_DISPATCH_FAST();
          } else {
            AKSValue res = ValCopy(item);
            if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
              ValFreeFunc(&frameslots[curr_inst->dst]);
            } else {
              vm->static_rc_eliminated++;
            }
            frameslots[curr_inst->dst] = res;
            REG_DISPATCH_FAST();
          }
        }
      }
      AKSValue res;
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      if (ValKind(arrval) == VALNULL) {
        RaiseX(vm,
               "NullPointerException: attempt to access element on null value",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (vm->sanitize_address &&
          !AksSanCheckObjAsan(
              vm, arrval, "array read",
              (frame->fn && frame->fn->chunk.lines &&
               curr_inst->bytecodeoffset >= 0 &&
               curr_inst->bytecodeoffset < frame->fn->chunk.count)
                  ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                  : 0)) {
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to use "
               "freed/quarantined object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValIsInvalidated(arrval)) {
        RaiseX(vm,
               "UseAfterFreeError: attempt to use an explicitly "
               "freed/invalidated object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }

      if ((ValKind(arrval) == VALARR || ValKind(arrval) == VALTUPLE) &&
          ValKind(idxval) == VALINT) {
        int64_t idx = ValToInt(idxval);
        int64_t orig_idx = idx;
        if (idx < 0)
          idx += ValToArr(arrval)->count;
        if (!vm->no_bounds_check || vm->sanitize_address) {
          if (idx < 0 || idx >= ValToArr(arrval)->count) {
            char buf[128];
            snprintf(buf, sizeof(buf),
                     "Array index out of bounds: index %lld, size %d",
                     (long long)orig_idx, ValToArr(arrval)->count);
            if (vm->sanitize_address) {
              int ln = (frame->fn && frame->fn->chunk.lines &&
                        curr_inst->bytecodeoffset >= 0 &&
                        curr_inst->bytecodeoffset < frame->fn->chunk.count)
                           ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                           : 0;
              AksSanReportAsanError(vm, "heap-buffer-overflow", buf, ln);
            }
            RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
            continue;
          }
        }
        if (vm->sanitize_thread) {
          int ln = (frame->fn && frame->fn->chunk.lines &&
                    curr_inst->bytecodeoffset >= 0 &&
                    curr_inst->bytecodeoffset < frame->fn->chunk.count)
                       ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                       : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(arrval), "array", 0,
                             ln);
        }
        if (idx < 0)
          idx = 0;
        if (idx >= ValToArr(arrval)->count)
          idx = ValToArr(arrval)->count - 1;
        if (ValToArr(arrval)->count > 0) {
          res = ValCopy(ValToArr(arrval)->items[idx]);
        } else {
          res = ValNull();
        }
      } else if (ValKind(arrval) == VALSTRUCT && ValKind(idxval) == VALSTR) {
        AKSStruct *s = ValToObj(arrval);
        const char *fieldname = ValToStrPtr(idxval)->data;
        int found = -1;
        for (int i = 0; i < s->fieldcount; i++) {
          if (s->fieldnames[i] == fieldname ||
              strcmp(s->fieldnames[i], fieldname) == 0) {
            found = i;
            break;
          }
        }
        if (found >= 0) {
          res = ValCopy(s->fieldvals[found]);
        } else {
          res = ValNull();
        }
      } else if (ValKind(arrval) == VALSTR && ValKind(idxval) == VALINT) {
        int64_t idx = ValToInt(idxval);
        int64_t count = ValToStrPtr(arrval)->len;
        int64_t orig_idx = idx;
        if (idx < 0)
          idx += count;
        if (idx < 0 || idx >= count) {
          char buf[128];
          snprintf(buf, sizeof(buf),
                   "String index out of bounds: index %lld, size %lld",
                   (long long)orig_idx, (long long)count);
          RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
          continue;
        }
        char charstr[2] = {ValToStrPtr(arrval)->data[idx], '\0'};
        res = ValStrLen(charstr, 1);
      } else {
        RaiseX(vm, "Index target not array/struct or index not integer/string",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoparrset: {
#else
  case regoparrset: {
#endif
      AKSValue arrval = frameslots[curr_inst->dst];
      AKSValue idxval = frameslots[curr_inst->src1];
      AKSValue val_src = frameslots[curr_inst->src2];
      /* Fast path: array[int] = primitive write */
      if (!vm->sanitize_address && !vm->sanitize_thread &&
          (ValIsArr(arrval) & ValIsInt(idxval) & ValIsPrimitive(val_src))) {
        AKSArray *arr = ValToArr(arrval);
        int64_t idx = ValToIntUnchecked(idxval);
        if ((uint64_t)idx < (uint64_t)arr->count) {
          if (!ValIsPrimitive(arr->items[idx])) {
            ValFreeFunc(&arr->items[idx]);
          } else {
            vm->static_rc_eliminated++;
          }
          arr->items[idx] = val_src;
          REG_DISPATCH_FAST();
        }
      }
      AKSValue val = ValCopy(val_src);
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      if (ValKind(arrval) == VALNULL) {
        ValFree(&val);
        RaiseX(vm,
               "NullPointerException: attempt to access element on null value",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (vm->sanitize_address &&
          !AksSanCheckObjAsan(
              vm, arrval, "array write",
              (frame->fn && frame->fn->chunk.lines &&
               curr_inst->bytecodeoffset >= 0 &&
               curr_inst->bytecodeoffset < frame->fn->chunk.count)
                  ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                  : 0)) {
        ValFree(&val);
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to write "
               "freed/quarantined object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValIsInvalidated(arrval)) {
        ValFree(&val);
        RaiseX(vm,
               "UseAfterFreeError: attempt to use an explicitly "
               "freed/invalidated object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValKind(arrval) == VALTUPLE) {
        ValFree(&val);
        RaiseX(vm, "TypeError: cannot mutate tuple elements", &ip, &stacktop,
               &frame, &frameslots);
        continue;
      }

      if (ValKind(arrval) == VALARR && ValKind(idxval) == VALINT) {
        int64_t idx = ValToInt(idxval);
        if (!vm->no_bounds_check || vm->sanitize_address) {
          if (idx < 0 || idx >= ValToArr(arrval)->count) {
            char buf[128];
            snprintf(buf, sizeof(buf),
                     "Array index out of bounds: index %lld, size %d",
                     (long long)idx, ValToArr(arrval)->count);
            if (vm->sanitize_address) {
              int ln = (frame->fn && frame->fn->chunk.lines &&
                        curr_inst->bytecodeoffset >= 0 &&
                        curr_inst->bytecodeoffset < frame->fn->chunk.count)
                           ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                           : 0;
              AksSanReportAsanError(vm, "heap-buffer-overflow", buf, ln);
            }
            ValFree(&val);
            RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
            continue;
          }
        }
        if (vm->sanitize_thread) {
          int ln = (frame->fn && frame->fn->chunk.lines &&
                    curr_inst->bytecodeoffset >= 0 &&
                    curr_inst->bytecodeoffset < frame->fn->chunk.count)
                       ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                       : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(arrval), "array", 1,
                             ln);
        }
        if (idx >= 0 && idx < ValToArr(arrval)->count) {
          if (!ValIsPrimitive(ValToArr(arrval)->items[idx])) {
            ValFreeFunc(&ValToArr(arrval)->items[idx]);
          } else {
            vm->static_rc_eliminated++;
          }
          ValToArr(arrval)->items[idx] = val;
        } else {
          ValFree(&val);
        }
      } else if (ValKind(arrval) == VALSTRUCT && ValKind(idxval) == VALSTR) {
        AKSStruct *s = ValToObj(arrval);
        const char *fieldname = ValToStrPtr(idxval)->data;
        int found = -1;
        for (int i = 0; i < s->fieldcount; i++) {
          if (s->fieldnames[i] == fieldname ||
              strcmp(s->fieldnames[i], fieldname) == 0) {
            found = i;
            break;
          }
        }
        if (found >= 0) {
          ValFree(&s->fieldvals[found]);
          s->fieldvals[found] = val;
        } else {
          s->fieldcount++;
          s->fieldnames =
              realloc(s->fieldnames, s->fieldcount * sizeof(char *));
          s->fieldvals =
              realloc(s->fieldvals, s->fieldcount * sizeof(AKSValue));
          s->fieldnames[s->fieldcount - 1] = strdup(fieldname);
          s->fieldvals[s->fieldcount - 1] = val;
        }
      } else {
        ValFree(&val);
        RaiseX(vm, "Index target not array/struct or index not integer/string",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopnewstruct: {
#else
  case regopnewstruct: {
#endif
      uint16_t sid = curr_inst->src1;
      int isstack = (sid & 0x8000) != 0;
      sid &= 0x7FFF;
      const char *typename = vm->strpool[sid];
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] =
          isstack ? ValStructStack(task, typename) : ValStruct(typename);
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopgetfield: {
#else
  case regopgetfield: {
#endif
      AKSValue objval = frameslots[curr_inst->src1];
      int dst = curr_inst->dst;
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      if (ValKind(objval) == VALNULL) {
        RaiseX(vm,
               "NullPointerException: attempt to access member on null value",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (vm->sanitize_address &&
          !AksSanCheckObjAsan(
              vm, objval, "field read",
              (frame->fn && frame->fn->chunk.lines &&
               curr_inst->bytecodeoffset >= 0 &&
               curr_inst->bytecodeoffset < frame->fn->chunk.count)
                  ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                  : 0)) {
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to read field on "
               "freed/quarantined object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValIsInvalidated(objval)) {
        RaiseX(vm,
               "UseAfterFreeError: attempt to use an explicitly "
               "freed/invalidated object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValKind(objval) == VALARR) {
        const char *mname = curr_inst->fieldname;
        if (strcmp(mname, "len") == 0) {
          if (vm->sanitize_thread) {
            int ln = (frame->fn && frame->fn->chunk.lines &&
                      curr_inst->bytecodeoffset >= 0 &&
                      curr_inst->bytecodeoffset < frame->fn->chunk.count)
                         ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                         : 0;
            AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(objval), "array",
                               0, ln);
          }
          ValFree(&frameslots[dst]);
          frameslots[dst] = ValInt(ValToArr(objval)->count);
          REG_DISPATCH_OR_BREAK();
        }
      }
      if (ValKind(objval) != VALSTRUCT) {
        RaiseX(vm, "Field target is not a struct", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }

      AKSStruct *s = ValToObj(objval);
      if (vm->sanitize_thread) {
        int ln = (frame->fn && frame->fn->chunk.lines &&
                  curr_inst->bytecodeoffset >= 0 &&
                  curr_inst->bytecodeoffset < frame->fn->chunk.count)
                     ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                     : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)s, "struct", 0, ln);
      }
      int found = -1;
      RegInst *actual_inst = (RegInst *)frame->fn->regcode +
                             (regip - 1 - (RegInst *)frame->fn->regcode);
      if (actual_inst->cachedindex >= 0 &&
          actual_inst->cachedindex < s->fieldcount &&
          (s->fieldnames[actual_inst->cachedindex] == curr_inst->fieldname ||
           strcmp(s->fieldnames[actual_inst->cachedindex],
                  curr_inst->fieldname) == 0)) {
        found = actual_inst->cachedindex;
      }
      if (found < 0) {
        for (int i = 0; i < s->fieldcount; i++) {
          if (s->fieldnames[i] == curr_inst->fieldname ||
              strcmp(s->fieldnames[i], curr_inst->fieldname) == 0) {
            found = i;
            break;
          }
        }
        if (found >= 0) {
          actual_inst->cachedindex = found;
        }
      }

      AKSValue res;
      if (found >= 0) {
        AKSValue fieldval = s->fieldvals[found];
        if (ValKind(fieldval) == VALFN) {
          uint16_t fnid = ValToFn(fieldval);
          if (fnid < vm->fncount) {
            FnProto *fn = vm->fns[fnid];
            if (fn->paramcount > 0 && fn->locals &&
                strcmp(fn->locals[0].name, "self") == 0) {
              res = ValBoundmethod(objval, curr_inst->fieldname);
            } else {
              res = ValCopy(fieldval);
            }
          } else {
            res = ValCopy(fieldval);
          }
        } else {
          res = ValCopy(fieldval);
        }
      } else {
        AKSValue swiz_val;
        if (VMTryResolveVtableField(vm, objval, s, curr_inst->fieldname,
                                    &res)) {
          /* resolved via $vtable_<Trait> */
        } else if (VMTryExtractSwizzle(s, curr_inst->fieldname, &swiz_val)) {
          res = swiz_val;
        } else {
          int has_type_method = 0;
          if (s->typename) {
            has_type_method = (VMFindTypeMethod(vm, s->typename,
                                                curr_inst->fieldname) != 65535);
          }
          if (has_type_method) {
            res = ValBoundmethod(objval, curr_inst->fieldname);
          } else {
            int mmfound = -1;
            for (int i = 0; i < s->fieldcount; i++) {
              if (strcmp(s->fieldnames[i], "methodmissing") == 0) {
                mmfound = i;
                break;
              }
            }
            if (mmfound >= 0) {
              res = ValBoundmethod(objval, curr_inst->fieldname);
            } else {
              res = ValNull();
            }
          }
        }
      }
      ValFree(&frameslots[dst]);
      frameslots[dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopsetfield: {
#else
  case regopsetfield: {
#endif
      AKSValue objval = frameslots[curr_inst->dst];
      AKSValue val = ValCopy(frameslots[curr_inst->src1]);
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      if (ValKind(objval) == VALNULL) {
        ValFree(&val);
        RaiseX(vm,
               "NullPointerException: attempt to access member on null value",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (vm->sanitize_address &&
          !AksSanCheckObjAsan(
              vm, objval, "field write",
              (frame->fn && frame->fn->chunk.lines &&
               curr_inst->bytecodeoffset >= 0 &&
               curr_inst->bytecodeoffset < frame->fn->chunk.count)
                  ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                  : 0)) {
        ValFree(&val);
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to write field "
               "on freed/quarantined object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValIsInvalidated(objval)) {
        ValFree(&val);
        RaiseX(vm,
               "UseAfterFreeError: attempt to use an explicitly "
               "freed/invalidated object",
               &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ValKind(objval) != VALSTRUCT) {
        ValFree(&val);
        RaiseX(vm, "Field target is not a struct", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }

      AKSStruct *s = ValToObj(objval);
      if (vm->sanitize_thread) {
        int ln = (frame->fn && frame->fn->chunk.lines &&
                  curr_inst->bytecodeoffset >= 0 &&
                  curr_inst->bytecodeoffset < frame->fn->chunk.count)
                     ? frame->fn->chunk.lines[curr_inst->bytecodeoffset]
                     : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)s, "struct", 1, ln);
      }
      int found = -1;
      RegInst *actual_inst = (RegInst *)frame->fn->regcode +
                             (regip - 1 - (RegInst *)frame->fn->regcode);
      if (actual_inst->cachedindex >= 0 &&
          actual_inst->cachedindex < s->fieldcount &&
          (s->fieldnames[actual_inst->cachedindex] == curr_inst->fieldname ||
           strcmp(s->fieldnames[actual_inst->cachedindex],
                  curr_inst->fieldname) == 0)) {
        found = actual_inst->cachedindex;
      }
      if (found < 0) {
        for (int i = 0; i < s->fieldcount; i++) {
          if (s->fieldnames[i] == curr_inst->fieldname ||
              strcmp(s->fieldnames[i], curr_inst->fieldname) == 0) {
            found = i;
            break;
          }
        }
        if (found >= 0) {
          actual_inst->cachedindex = found;
        }
      }

      if (found >= 0) {
        ValFree(&s->fieldvals[found]);
        s->fieldvals[found] = val;
      } else {
        AksStructAppendField(s, curr_inst->fieldname, val);
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopinc: {
#else
  case regopinc: {
#endif
      AKSValue val = frameslots[curr_inst->src1];
      if (ValIsInt(val)) {
        int64_t iv = ValToIntUnchecked(val);
        int64_t r;
        if (!ChkAddOvf(iv, 1, &r)) {
          if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
            ValFreeFunc(&frameslots[curr_inst->dst]);
          } else {
            vm->static_rc_eliminated++;
          }
          frameslots[curr_inst->dst] = ValInt(r);
          REG_DISPATCH_FAST();
        }
      }
      AKSValue res;
      if (ValKind(val) == VALINT) {
        int64_t r;
        if (ChkAddOvf(ValToInt(val), 1, &r)) {
          if (strict_ovf) {
            ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            RaiseX(vm, "IntegerOverflowException: increment overflow", &ip,
                   &stacktop, &frame, &frameslots);
            continue;
          } else {
            res = ValFloat((double)ValToInt(val) + 1.0);
          }
        } else {
          res = ValInt(r);
        }
      } else if (ValKind(val) == VALFLOAT) {
        res = ValFloat(ValToFloat(val) + 1.0);
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "cannot increment non-numeric value", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopdec: {
#else
  case regopdec: {
#endif
      AKSValue val = frameslots[curr_inst->src1];
      if (ValIsInt(val)) {
        int64_t iv = ValToIntUnchecked(val);
        int64_t r;
        if (!ChkSubOvf(iv, 1, &r)) {
          if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
            ValFreeFunc(&frameslots[curr_inst->dst]);
          } else {
            vm->static_rc_eliminated++;
          }
          frameslots[curr_inst->dst] = ValInt(r);
          REG_DISPATCH_FAST();
        }
      }
      AKSValue res;
      if (ValKind(val) == VALINT) {
        int64_t r;
        if (ChkSubOvf(ValToInt(val), 1, &r)) {
          if (strict_ovf) {
            ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            RaiseX(vm, "IntegerOverflowException: decrement overflow", &ip,
                   &stacktop, &frame, &frameslots);
            continue;
          } else {
            res = ValFloat((double)ValToInt(val) - 1.0);
          }
        } else {
          res = ValInt(r);
        }
      } else if (ValKind(val) == VALFLOAT) {
        res = ValFloat(ValToFloat(val) - 1.0);
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "cannot decrement non-numeric value", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoppushfn: {
#else
  case regoppushfn: {
#endif
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = ValFn(curr_inst->src1);
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoptrypush: {
#else
  case regoptrypush: {
#endif
      if (!TaskEnsureTryHandlerCap(task)) {
        fprintf(stderr, "Runtime error: out of memory for try-catch handler\n");
        {
          *io_instructionsrun = instructionsrun;
          return 0;
        }
      }
      uint8_t *catch_bytecode =
          frame->fn->chunk.code +
          VMGetBytecodeOffset(frame->fn, curr_inst->targetip);
      task->tryhandlers[task->tryhandlercount].frameindex = task->framecount;
      task->tryhandlers[task->tryhandlercount].stacktopbase =
          (int)(stacktop - task->stack);
      task->tryhandlers[task->tryhandlercount].catchip = catch_bytecode;
      task->tryhandlercount++;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoptrypop: {
#else
  case regoptrypop: {
#endif
      if (task->tryhandlercount > 0) {
        task->tryhandlercount--;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopthrow: {
#else
  case regopthrow: {
#endif
      AKSValue err = ValCopy(frameslots[curr_inst->src1]);
      char msgbuf[512];
      if (ValKind(err) == VALSTR && ValToStrPtr(err)) {
        snprintf(msgbuf, sizeof(msgbuf), "%s", ValToStrPtr(err)->data);
      } else {
        AKSValue strval = ValToStr(err);
        snprintf(msgbuf, sizeof(msgbuf), "%s",
                 ValToStrPtr(strval) ? ValToStrPtr(strval)->data : "Error");
        ValFree(&strval);
      }
      ValFree(&err);
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      RaiseX(vm, msgbuf, &ip, &stacktop, &frame, &frameslots);
      continue;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcoalesce: {
#else
  case regopcoalesce: {
#endif
      if (ValKind(frameslots[curr_inst->src1]) != VALNULL) {
        regip = (RegInst *)frame->fn->regcode + curr_inst->targetip;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoprange: {
#else
  case regoprange: {
#endif
      AKSValue startval = frameslots[curr_inst->src1];
      AKSValue stopval = frameslots[curr_inst->src2];
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (ValKind(startval) != VALINT || ValKind(stopval) != VALINT) {
        RaiseX(vm, "Range bounds must be integers", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      int64_t start = ValToInt(startval);
      int64_t end = ValToInt(stopval);

      AKSValue rangeval = ValStruct("Range");
      AKSStruct *s = ValToObj(rangeval);
      s->fieldcount = 2;
      s->fieldnames = malloc(2 * sizeof(char *));
      s->fieldvals = malloc(2 * sizeof(AKSValue));
      s->fieldnames[0] = strdup("start");
      s->fieldvals[0] = ValInt(start);
      s->fieldnames[1] = strdup("end");
      s->fieldvals[1] = ValInt(end);

      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = rangeval;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoptailcall: {
#else
  case regoptailcall: {
#endif
      int dst = curr_inst->dst;
      uint16_t targetfnid = curr_inst->src1;
      uint8_t argc = (uint8_t)curr_inst->src2;
      int isdynamic = (curr_inst->targetip == 65535);
      int calling_slotsbase = frame->slotsbase;

      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      int res;
      FnProto *callee = NULL;
      int was_blocked = task->blockedonstdlib;
      if (was_blocked) {
        task->blockedonstdlib = 0;
        res =
            VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      } else {
        if (isdynamic) {
          AKSValue calleeval = ValCopy(frameslots[targetfnid]);
          if (ValKind(calleeval) == VALBOUNDMETHOD) {
            AKSValue receiver = ValCopy(*ValToBoundMethod(calleeval)->receiver);
            char *methodname = strdup(ValToBoundMethod(calleeval)->name);
            ValFree(&calleeval);
            AKSStruct *s = ValToObj(receiver);
            int found = -1;
            for (int i = 0; i < s->fieldcount; i++) {
              if (strcmp(s->fieldnames[i], methodname) == 0) {
                found = i;
                break;
              }
            }
            uint16_t global_fnid = 65535;
            if (found < 0 && s->typename) {
              global_fnid = VMFindTypeMethod(vm, s->typename, methodname);
            }
            if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) ||
                global_fnid != 65535) {
              for (int i = argc - 1; i >= 0; i--) {
                ValFree(&frameslots[dst + i + 1]);
                frameslots[dst + i + 1] = ValCopy(frameslots[dst + i]);
              }
              ValFree(&frameslots[dst]);
              frameslots[dst] = ValCopy(receiver);
              argc++;
              if (found >= 0) {
                calleeval = ValCopy(s->fieldvals[found]);
              } else {
                calleeval = ValFn(global_fnid);
              }
              ValFree(&receiver);
              free(methodname);
            } else {
              AKSValue arr = ValArr(argc);
              ValToArr(arr)->count = argc;
              for (int i = 0; i < argc; i++) {
                ValToArr(arr)->items[i] = ValCopy(frameslots[dst + i]);
              }
              int mmfound = -1;
              for (int i = 0; i < s->fieldcount; i++) {
                if (strcmp(s->fieldnames[i], "methodmissing") == 0) {
                  mmfound = i;
                  break;
                }
              }
              if (mmfound < 0 || ValKind(s->fieldvals[mmfound]) != VALFN) {
                ValFree(&receiver);
                free(methodname);
                ValFree(&arr);
                RaiseX(vm, "methodmissing is not a function", &ip, &stacktop,
                       &frame, &frameslots);
                continue;
              }
              ValFree(&frameslots[dst]);
              frameslots[dst] = receiver;
              ValFree(&frameslots[dst + 1]);
              frameslots[dst + 1] = ValStr(methodname);
              free(methodname);
              ValFree(&frameslots[dst + 2]);
              frameslots[dst + 2] = arr;
              calleeval = ValCopy(s->fieldvals[mmfound]);
              argc = 3;
            }
          }
          if (ValKind(calleeval) != VALFN) {
            ValFree(&calleeval);
            RaiseX(vm, "expression is not a function", &ip, &stacktop, &frame,
                   &frameslots);
            continue;
          }
          uint16_t dynfn = ValToFn(calleeval);
          ValFree(&calleeval);
          if (dynfn >= vm->fncount) {
            RaiseX(vm, "invalid dynamic function ID", &ip, &stacktop, &frame,
                   &frameslots);
            continue;
          }
          callee = vm->fns[dynfn];
        } else {
          if (targetfnid >= vm->fncount) {
            RaiseX(vm, "invalid function ID", &ip, &stacktop, &frame,
                   &frameslots);
            continue;
          }
          callee = vm->fns[targetfnid];
        }

        for (int i = 0; i < argc; i++) {
          *stacktop++ = ValCopy(frameslots[dst + i]);
        }
        res = (callee && callee->chunk.count == 0)
                  ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop)
                  : 0;
      }

      if (res == -2) {
        VMRegBlockOnStdlib(task, was_blocked, callee ? callee->name : NULL, argc,
                           &regip, stacktop, io_instructionsrun, instructionsrun);
        return 2;
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else if (res == 1) {
        AKSValue retval = POP();
        int canaryidx = calling_slotsbase - 1;
        if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
            ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
          fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
          exit(1);
        }
        for (int i = 0; i < frame->fn->maxregisters; i++) {
          ValFree(&frameslots[i]);
        }
        ValFree(&task->stack[canaryidx]);
        VMRestoreEffectContOnFramePop(task);
        task->framecount--;
        if (task->framecount == 0) {
          task->stacktop = calling_slotsbase - 1;
          task->result = retval;
          {
            *io_instructionsrun = instructionsrun;
            return 1;
          }
        }
        frame = &task->frames[task->framecount - 1];
        frameslots = task->stack + frame->slotsbase;
        stacktop = task->stack + calling_slotsbase - 1;

        if (frame->fn->regcode) {
          int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
          int regoffset = frame->fn->offsettomap[bytecodeoffset];
          regip = (RegInst *)frame->fn->regcode + regoffset + 1;
          RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
          ValFree(&frameslots[callinst->dst]);
          frameslots[callinst->dst] = retval;
        } else {
          ip = frame->ip;
          PUSH(retval);
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      } else {
        frame->ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        ip = frame->ip;
        if (!callee || callee->chunk.count == 0 || !callee->chunk.code) {
          RAISE_UNHANDLED_BUILTIN(callee, argc);
          continue;
        }
        while (task->tryhandlercount > 0 &&
               task->tryhandlers[task->tryhandlercount - 1].frameindex ==
                   task->framecount - 1) {
          task->tryhandlercount--;
        }
        AKSValue *dest = frameslots;
        AKSValue *src = stacktop - argc;

        int prevmaxreg = frame->fn->maxregisters;
        if (prevmaxreg == 0)
          prevmaxreg = frame->fn->localcount;
        for (int i = 0; i < prevmaxreg; i++) {
          ValFree(&dest[i]);
        }
        for (int i = 0; i < argc; i++) {
          dest[i] = src[i];
        }
        int callemxreg = callee->maxregisters;
        if (callemxreg == 0)
          callemxreg = callee->localcount;
        for (int i = argc; i < callemxreg; i++) {
          dest[i] = ValNull();
        }
        stacktop = dest + callemxreg;
        frame->fn = callee;
        frame->ip = callee->chunk.code;
        frame->argc = argc;

        if (frame->fn->regcode) {
          regip = (RegInst *)frame->fn->regcode;
        } else {
          ip = frame->ip;
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopspawn: {
#else
  case regopspawn: {
#endif
      int isdynamic = (curr_inst->targetip == 65535);
      int argc = curr_inst->src2;
      int dst = curr_inst->dst;
      FnProto *callee = NULL;
      int argbase;
      if (isdynamic) {
        int fnreg = curr_inst->src1;
        AKSValue calleeval = ValCopy(frameslots[fnreg]);
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        if (ValKind(calleeval) != VALFN) {
          ValFree(&calleeval);
          RaiseX(vm, "Callee is not a function", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        callee = vm->fns[ValToFn(calleeval)];
        ValFree(&calleeval);
        argbase = dst - argc;
      } else {
        uint16_t fnid = (uint16_t)curr_inst->targetip;
        callee = vm->fns[fnid];
        argbase = curr_inst->src1;
      }

      AKSValue spawn_res = VMRegSpawnTask(vm, task, callee, &frameslots[argbase],
                                          argc < 32 ? argc : 32);
      ValFree(&frameslots[dst]);
      frameslots[dst] = spawn_res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopawait: {
#else
  case regopawait: {
#endif
      AKSValue taskval = ValCopy(frameslots[curr_inst->src1]);
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      if (ValKind(taskval) != VALTASK) {
        ValFree(&taskval);
        RaiseX(vm, "await operand is not a task", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      const char *await_err = NULL;
      int ares = VMRegAwaitTask(vm, task, &frameslots[curr_inst->dst], &taskval,
                                &await_err);
      if (ares < 0) {
        RaiseX(vm, await_err, &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      if (ares == 2) {
        regip--;
        *io_instructionsrun = instructionsrun;
        return 2;
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopshl: {
#else
  case regopshl: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t sa = ValToIntUnchecked(a);
        int64_t sb = ValToIntUnchecked(b);
        if (sb < 0 || sb >= 64) {
          ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
          frame->ip = ip;
          task->stacktop = (int)(stacktop - task->stack);
          RaiseX(vm, "RangeError: bitwise shift count must be between 0 and 63",
                 &ip, &stacktop, &frame, &frameslots);
          continue;
        }
        if (ValKind(frameslots[curr_inst->dst]) >= VALSTR) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        } else {
          vm->static_rc_eliminated++;
        }
        frameslots[curr_inst->dst] = ValInt((int64_t)((uint64_t)sa << sb));
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "TypeError: bitwise shift operands must be integers", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopshr: {
#else
  case regopshr: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t sa = ValToIntUnchecked(a);
        int64_t sb = ValToIntUnchecked(b);
        if (sb < 0 || sb >= 64) {
          ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
          frame->ip = ip;
          task->stacktop = (int)(stacktop - task->stack);
          RaiseX(vm, "RangeError: bitwise shift count must be between 0 and 63",
                 &ip, &stacktop, &frame, &frameslots);
          continue;
        }
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValInt(sa >> sb);
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "TypeError: bitwise shift operands must be integers", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopbitand: {
#else
  case regopbitand: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValInt(ValToInt(a) & ValToInt(b));
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "TypeError: bitwise AND operands must be integers", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopbitor: {
#else
  case regopbitor: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValInt(ValToInt(a) | ValToInt(b));
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "TypeError: bitwise OR operands must be integers", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopbitxor: {
#else
  case regopbitxor: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValInt(ValToInt(a) ^ ValToInt(b));
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "TypeError: bitwise XOR operands must be integers", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopbitnot: {
#else
  case regopbitnot: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      if (ValKind(a) == VALINT) {
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValInt(~ValToInt(a));
      } else {
        ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
        frame->ip = ip;
        task->stacktop = (int)(stacktop - task->stack);
        RaiseX(vm, "TypeError: bitwise NOT operand must be an integer", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopapply: {
#else
  case regopapply: {
#endif
      int dst = curr_inst->dst;
      int calleereg = curr_inst->src1;
      int argsreg = curr_inst->src2;

      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      int res;
      FnProto *callee = NULL;
      int argc = 0;
      int was_blocked = task->blockedonstdlib;

      if (was_blocked) {
        task->blockedonstdlib = 0;
        res =
            VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
        argc = task->stdlibargc;
      } else {
        AKSValue calleeval = ValCopy(frameslots[calleereg]);
        AKSValue argsval = ValCopy(frameslots[argsreg]);
        if (ValKind(argsval) != VALARR) {
          ValFree(&calleeval);
          ValFree(&argsval);
          RaiseX(vm, "TypeError: apply argument must be an array", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        }
        AKSArray *arr = ValToArr(argsval);
        argc = arr->count;
        for (int i = 0; i < argc; i++) {
          *stacktop++ = ValCopy(arr->items[i]);
        }
        ValFree(&argsval);

        if (ValKind(calleeval) == VALBOUNDMETHOD) {
          AKSValue receiver = ValCopy(*ValToBoundMethod(calleeval)->receiver);
          char *methodname = strdup(ValToBoundMethod(calleeval)->name);
          ValFree(&calleeval);
          AKSStruct *s = ValToObj(receiver);
          int found = -1;
          for (int i = 0; i < s->fieldcount; i++) {
            if (strcmp(s->fieldnames[i], methodname) == 0) {
              found = i;
              break;
            }
          }
          uint16_t global_fnid = 65535;
          if (found < 0 && s->typename) {
            global_fnid = VMFindTypeMethod(vm, s->typename, methodname);
          }
          if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) ||
              global_fnid != 65535) {
            if (stacktop >= stacklimit) {
              ValFree(&receiver);
              free(methodname);
              RaiseX(vm, "StackOverflowError: stack overflow on dynamic call",
                     &ip, &stacktop, &frame, &frameslots);
              continue;
            }
            for (int i = 1; i <= argc; i++) {
              stacktop[-i + 1] = stacktop[-i];
            }
            stacktop[-argc] = ValCopy(receiver);
            stacktop++;
            argc++;
            if (found >= 0) {
              calleeval = ValCopy(s->fieldvals[found]);
            } else {
              calleeval = ValFn(global_fnid);
            }
            ValFree(&receiver);
            free(methodname);
          } else {
            AKSValue arrmethod = ValArr(argc);
            ValToArr(arrmethod)->count = argc;
            for (int i = 0; i < argc; i++) {
              ValToArr(arrmethod)->items[i] = stacktop[-argc + i];
            }
            stacktop -= argc;
            int mmfound = -1;
            for (int i = 0; i < s->fieldcount; i++) {
              if (strcmp(s->fieldnames[i], "methodmissing") == 0) {
                mmfound = i;
                break;
              }
            }
            if (mmfound < 0 || ValKind(s->fieldvals[mmfound]) != VALFN) {
              ValFree(&receiver);
              free(methodname);
              ValFree(&arrmethod);
              RaiseX(vm, "methodmissing is not a function", &ip, &stacktop,
                     &frame, &frameslots);
              continue;
            }
            *stacktop++ = receiver;
            *stacktop++ = ValStr(methodname);
            free(methodname);
            *stacktop++ = arrmethod;
            calleeval = ValCopy(s->fieldvals[mmfound]);
            argc = 3;
          }
        }

        if (ValKind(calleeval) != VALFN) {
          ValFree(&calleeval);
          RaiseX(vm, "expression is not a function", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        uint16_t fnid = ValToFn(calleeval);
        ValFree(&calleeval);

        if (fnid >= vm->fncount) {
          RaiseX(vm, "invalid function ID", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        callee = vm->fns[fnid];
        if (callee->isasync) {
          AKSValue args[32];
          for (int i = argc - 1; i >= 0; i--) {
            args[i] = POP();
          }
          VMTask *spawned = TaskNew(vm, callee, 0);
          for (int i = 0; i < argc && i < callee->paramcount; i++) {
            ValFree(&spawned->stack[i]);
            spawned->stack[i] = args[i];
          }
          int targetworker = rand() % vm->workercount;
          WorkerPushTail(&vm->workers[targetworker], spawned);
          ValFree(&frameslots[dst]);
          frameslots[dst] = ValTask(spawned);
          REG_DISPATCH_OR_BREAK();
        }
        res = (callee && callee->chunk.count == 0)
                  ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop)
                  : 0;
      }

      if (res == -2) {
        VMRegBlockOnStdlib(task, was_blocked, callee ? callee->name : NULL, argc,
                           &regip, stacktop, io_instructionsrun, instructionsrun);
        return 2;
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else if (res == 1) {
        AKSValue ret = POP();
        ValFree(&frameslots[dst]);
        frameslots[dst] = ret;
      } else {
        if (!callee || callee->chunk.count == 0 || !callee->chunk.code) {
          RAISE_UNHANDLED_BUILTIN(callee, argc);
          continue;
        }
        if (task->framecount >= MAXFRAMES) {
          RaiseX(vm, "stack overflow (too many call frames)", &ip, &stacktop,
                 &frame, &frameslots);
          continue;
        }
        AKSValue *canarypos = stacktop - argc;
        for (AKSValue *p = stacktop; p > canarypos; p--) {
          *p = *(p - 1);
        }
        *canarypos = ValInt(vm->stackcanary);
        stacktop++;

        FRAME_GROW();
        CallFrame *newframe = &task->frames[task->framecount++];
        newframe->fn = callee;
        newframe->ip = callee->chunk.code;
        newframe->slotsbase = (int)(canarypos + 1 - task->stack);
        newframe->argc = argc;

        STACK_GROW(newframe->slotsbase + callee->maxregisters + 1);
        for (int i = argc; i < callee->maxregisters; i++) {
          task->stack[newframe->slotsbase + i] = ValNull();
        }
        stacktop = task->stack + newframe->slotsbase + callee->maxregisters;

        frame = newframe;
        frameslots = task->stack + frame->slotsbase;
        if (frame->fn->regcode) {
          regip = (RegInst *)frame->fn->regcode;
        } else {
          ip = frame->ip;
          {
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            *io_instructionsrun = instructionsrun;
            return 3;
          }
        }
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regoprestargs: {
#else
  case regoprestargs: {
#endif
      uint8_t paramidx = (uint8_t)curr_inst->dst;
      int currentargc = frame->argc;
      if (currentargc < paramidx + 1) {
        for (int i = currentargc; i < paramidx + 1; i++) {
          frameslots[i] = ValNull();
        }
        frame->argc = paramidx + 1;
      }
      int count = currentargc - paramidx;
      if (count < 0)
        count = 0;
      AKSValue arrval = ValArr(count);
      ValToArr(arrval)->count = count;
      for (int i = 0; i < count; i++) {
        ValToArr(arrval)->items[i] = frameslots[paramidx + i];
      }
      frameslots[paramidx] = arrval;
      for (int i = paramidx + 1; i < currentargc; i++) {
        frameslots[i] = ValNull();
      }
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopaddreg: {
#else
  case regopaddreg: {
#endif
      /* Fast path: int+int without overflow (no struct overloads possible here)
       */
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = frameslots[curr_inst->src2];
      if (ValIsInt(a) & ValIsInt(b)) {
        int64_t r;
        if (!ChkAddOvf(ValToInt(a), ValToInt(b), &r)) {
          if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
            ValFreeFunc(&frameslots[curr_inst->dst]);
          } else {
            vm->static_rc_eliminated++;
          }
          frameslots[curr_inst->dst] = ValInt(r);
          REG_DISPATCH_FAST();
        }
      }
      /* Slow path */
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      if (VMRegCheckOverload(vm, task, "opadd", curr_inst->dst, curr_inst->src1,
                             curr_inst->src2, &regip, &stacktop, &frame,
                             &frameslots))
        continue;
      AKSValue res;
      if (ValIsInt(a) && ValIsInt(b)) {
        if (strict_ovf) {
          RaiseX(vm, "IntegerOverflowException: addition overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        }
        res = ValFloat((double)ValToInt(a) + (double)ValToInt(b));
      } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
        res = ValFloat(ValToFloat(a) + ValToFloat(b));
      } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
        res = ValFloat(ValToFloat(a) + (double)ValToInt(b));
      } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
        res = ValFloat((double)ValToInt(a) + ValToFloat(b));
      } else {
        res = ValAdd(a, b);
      }
      if (!ValIsPrimitive(frameslots[curr_inst->dst])) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_OR_BREAK();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopaddint: {
#else
  case regopaddint: {
#endif
      AKSValue a = frameslots[curr_inst->src1];
      AKSValue b = curr_inst->constval;
      AKSValue res;
      if (ValKind(a) == VALINT) {
        int64_t r;
        if (ChkAddOvf(ValToInt(a), ValToInt(b), &r)) {
          if (strict_ovf) {
            ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
            frame->ip = ip;
            task->stacktop = (int)(stacktop - task->stack);
            RaiseX(vm, "IntegerOverflowException: addition overflow", &ip,
                   &stacktop, &frame, &frameslots);
            continue;
          } else {
            res = ValFloat((double)ValToInt(a) + (double)ValToInt(b));
          }
        } else {
          res = ValInt(r);
        }
      } else {
        res = ValAdd(a, b);
      }
      if (ValKind(frameslots[curr_inst->dst]) >= VALSTR) {
        ValFreeFunc(&frameslots[curr_inst->dst]);
      } else {
        vm->static_rc_eliminated++;
      }
      frameslots[curr_inst->dst] = res;
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopcopy: {
#else
  case regopcopy: {
#endif
      if (curr_inst->dst == curr_inst->src1) {
        REG_DISPATCH_FAST();
      }
      AKSValue srcval = frameslots[curr_inst->src1];
      if (ValIsPrimitive(srcval) &&
          ValIsPrimitive(frameslots[curr_inst->dst])) {
        frameslots[curr_inst->dst] = srcval;
        vm->static_rc_eliminated++;
        REG_DISPATCH_FAST();
      }
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = ValCopy(srcval);
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopwriteln: {
#else
  case regopwriteln: {
#endif
      ValPrintln(frameslots[curr_inst->src1]);
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopinputstr: {
#else
  case regopinputstr: {
#endif
      if (curr_inst->src1 >= 0) {
        ValPrint(frameslots[curr_inst->src1]);
        fflush(stdout);
      } else {
        fflush(stdout);
      }
      char buf[1024];
      VMReadStdinLine(buf, (int)sizeof(buf));
      ValFree(&frameslots[curr_inst->dst]);
      frameslots[curr_inst->dst] = ValStr(buf);
      REG_DISPATCH_FAST();
    }

#if defined(__GNUC__) || defined(__clang__)
    do_regopprintrepl: {
#else
  case regopprintrepl: {
#endif
      AKSValue val = frameslots[curr_inst->src1];
      VMPrintReplValue(val);
      REG_DISPATCH_FAST();
    }

#if !defined(__GNUC__) && !defined(__clang__)
    }
#endif
  }

  *io_instructionsrun = instructionsrun;
  return 1;
}
#undef RAISE_UNHANDLED_BUILTIN
#ifdef _MSC_VER
#pragma warning(pop)
#pragma auto_inline(on)
#endif
