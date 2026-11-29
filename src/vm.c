// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_internal.h"

int VMChkopOverload(VM *vm, VMTask *task, uint8_t **ipptr,
                         AKSValue **stacktopptr, CallFrame **frameptr,
                         AKSValue **frameslotsptr, const char *opname) {
  AKSValue *stacktop = *stacktopptr;
  if (stacktop - task->stack < 2)
    return 0;
  AKSValue a = stacktop[-2];
  if (ValKind(a) == VALSTRUCT && ValToObj(a)) {
    int ovidx = -1;
    for (int i = 0; i < ValToObj(a)->fieldcount; i++) {
      if (strcmp(ValToObj(a)->fieldnames[i], opname) == 0) {
        ovidx = i;
        break;
      }
    }
    if (ovidx >= 0 &&
        (ValKind(ValToObj(a)->fieldvals[ovidx]) == VALFN ||
         ValKind(ValToObj(a)->fieldvals[ovidx]) == VALBOUNDMETHOD)) {
      AKSValue valb = *--stacktop;
      AKSValue vala = *--stacktop;
      *stacktop++ = vala;
      *stacktop++ = valb;
      AKSValue callee = ValCopy(ValToObj(a)->fieldvals[ovidx]);
      if (ValKind(callee) == VALFN) {
        FnProto *calleefn = vm->fns[ValToFn(callee)];
        task->stacktop = (int)(stacktop - task->stack);
        int res = VMDispatchFastOrStdlib(vm, task, calleefn, calleefn->name, 2, &stacktop);
        if (res == 0) {
          if (task->framecount >= MAXFRAMES) {
            ValFree(&callee);
            VMRaiseEx(vm, task, "stack overflow", ipptr, &stacktop, frameptr,
                    frameslotsptr);
            *stacktopptr = stacktop;
            return 1;
          }
          if (stacktop >= task->stack + MAXSTACK) {
            ValFree(&callee);
            VMRaiseEx(vm, task, "stack overflow", ipptr, &stacktop, frameptr,
                    frameslotsptr);
            *stacktopptr = stacktop;
            return 1;
          }
          AKSValue *canarypos = stacktop - 2;
          for (AKSValue *p = stacktop; p > canarypos; p--) {
            *p = *(p - 1);
          }
          *canarypos = ValInt(vm->stackcanary);
          stacktop++;

          (*frameptr)->ip = *ipptr;
          /* Inline FrameEnsure: ChkopOverload cannot use the RunTaskSlice macro */
          if (task->framecount >= task->framecap) {
            int _fi = (int)(*frameptr - task->frames);
            VMFrameEnsure(task, task->framecount);
            *frameptr = task->frames + _fi;
            *frameslotsptr = task->stack + (*frameptr)->slotsbase;
          }
          CallFrame *newframe = &task->frames[task->framecount++];
          newframe->fn = calleefn;
          newframe->ip = calleefn->chunk.code;
          newframe->slotsbase = (int)(stacktop - task->stack) - 2;
          newframe->argc = 2;
          *frameptr = newframe;
          *ipptr = newframe->ip;
          *frameslotsptr = task->stack + newframe->slotsbase;
        }
      }
      ValFree(&callee);
      *stacktopptr = stacktop;
      return 1;
    }
  }
  return 0;
}

static inline void VMRestoreEffectContOnFramePop(VMTask *task) {
  while (task->cont_depth > 0 &&
         task->cont_stack[task->cont_depth - 1].framecount >= task->framecount) {
    task->effect_handler_mask = task->cont_stack[--task->cont_depth].saved_mask;
  }
  while (task->effect_handler_count > 0 &&
         task->effect_handler_frames[task->effect_handler_count - 1] >= task->framecount) {
    int idx = --task->effect_handler_count;
    task->effect_handler_mask &= ~(1u << idx);
    ValFree(&task->effect_handlers[idx]);
  }
}

#if defined(_MSC_VER)
#pragma optimize("", off)
#elif defined(__clang__)
#pragma clang optimize off
#elif defined(__GNUC__)
#pragma GCC optimize("O0")
#endif
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4065)
#endif
int RunTaskSlice(VM *vm, VMTask *task, int maxinstructions) {
  CallFrame *frame = &task->frames[task->framecount - 1];
  uint8_t *ip = frame->ip;
  AKSValue *stacktop = task->stack + task->stacktop;
  AKSValue *frameslots = task->stack + frame->slotsbase;
  AKSValue *stacklimit = task->stack + task->stackcap; /* tracks actual capacity, not MAXSTACK */
  int instructionsrun = 0;
  int lastframecount = task->framecount;
  /* Cache frequently-read VM flags as locals so the compiler can keep them
   * in registers throughout the dispatch loop rather than reloading from
   * the VM struct pointer on every instruction. */
  const int strict_ovf = vm->strict_ovf;

  /* Growable frame-array: save/restore frame ptr around FrameEnsure. */
#define FRAME_GROW() do { \
    if (task->framecount >= task->framecap) { \
        int _fi = (int)(frame - task->frames); \
        VMFrameEnsure(task, task->framecount); \
        frame = task->frames + _fi; \
        frameslots = task->stack + frame->slotsbase; \
    } \
  } while(0)
#define VM_ENTER_FRAME() do { \
    if (task->framecount - 1 >= 0 && task->framecount - 1 < MAXFRAMES) { \
        task->arenatops[task->framecount - 1] = task->stackarenatop; \
    } \
    lastframecount = task->framecount; \
} while(0)
#define VM_EXIT_FRAME() do { \
    if (task->framecount >= 0 && task->framecount < MAXFRAMES) { \
        task->stackarenatop = task->arenatops[task->framecount]; \
    } \
    lastframecount = task->framecount; \
} while(0)
  /* Growable stack-array: save/restore stacktop+frameslots around StackEnsure. */
#define STACK_GROW(needed) do { \
    if ((int)(needed) >= task->stackcap) { \
        ptrdiff_t _so = stacktop - task->stack; \
        ptrdiff_t _fo = frameslots - task->stack; \
        VMStackEnsure(task, (int)(needed) + 1); \
        stacktop  = task->stack + _so; \
        frameslots = task->stack + _fo; \
        stacklimit = task->stack + task->stackcap; \
    } \
  } while(0)

  // shorthands used all over the dispatch loop below
#define RaiseX(vmptr, msg, ipptr, stptr, frptr, fsptr)                         \
  do {                                                                         \
    const char *actual_msg = msg;                                              \
    if (strcmp(actual_msg, "Standard library call error") == 0 &&              \
        gStdlibErrorMessage[0]) {                                           \
      actual_msg = gStdlibErrorMessage;                                     \
    }                                                                          \
    VMRaiseEx(vmptr, task, actual_msg, ipptr, stptr, frptr, fsptr);              \
    if (gStdlibErrorMessage[0])                                             \
      gStdlibErrorMessage[0] = '\0';                                        \
    if (task->state != 3) {                                                    \
      if (frame->fn->regcode) {                                                \
        int offset = (int)(ip - frame->fn->chunk.code);                        \
        int mapidx = (offset >= 0 && offset < frame->fn->chunk.count &&        \
                      frame->fn->offsettomap)                                  \
                         ? frame->fn->offsettomap[offset]                      \
                         : -1;                                                 \
        if (mapidx < 0 && frame->fn->offsettomap) {                            \
          for (int scan = offset; scan < frame->fn->chunk.count; scan++) {     \
            if (frame->fn->offsettomap[scan] >= 0) {                           \
              mapidx = frame->fn->offsettomap[scan];                           \
              break;                                                           \
            }                                                                  \
          }                                                                    \
        }                                                                      \
        if (mapidx < 0)                                                        \
          mapidx = 0;                                                          \
        RegInst *target_inst = (RegInst *)frame->fn->regcode + mapidx;         \
        if (target_inst &&                                                     \
            (target_inst->op == regopcopy || target_inst->op == regopstore)) { \
          AKSValue exval = *--stacktop;                                        \
          ValFree(&frameslots[target_inst->dst]);                              \
          frameslots[target_inst->dst] = exval;                                \
          regip = target_inst + 1;                                             \
        } else {                                                               \
          regip = target_inst;                                                 \
        }                                                                      \
        goto enter_register_interpreter_loop;                                  \
      } else {                                                                 \
        goto enter_stack_interpreter;                                          \
      }                                                                        \
    }                                                                          \
  } while (0)
#define VMExecuteStdlib(vmptr, name, argc, stptr)                                \
  VMDispatchFastOrStdlib(vmptr, task, NULL, name, argc, stptr)
#define DispatchStdlib(vmptr, callee, name, argc, stptr)                      \
  VMDispatchFastOrStdlib(vmptr, task, callee, name, argc, stptr)
#define READBYTE() (*ip++)
#define READU16() (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define READI32()                                                              \
  (ip += 4, (int32_t)((ip[-4] << 24) | (ip[-3] << 16) | (ip[-2] << 8) | ip[-1]))
#define PUSH(val)                                                              \
  do {                                                                         \
    if (stacktop >= stacklimit) {                                              \
      ptrdiff_t _so = stacktop - task->stack;                                  \
      ptrdiff_t _fo = frameslots - task->stack;                                \
      VMStackEnsure(task, (int)_so + 1);                                         \
      stacktop  = task->stack + _so;                                           \
      frameslots = task->stack + _fo;                                          \
      stacklimit = task->stack + task->stackcap;                               \
    }                                                                          \
    *stacktop++ = (val);                                                       \
  } while (0)
#define POP() (*--stacktop)
#define PEEK() (*(stacktop - 1))

  RegInst *regip = NULL;
  RegInst *curr_inst = NULL;
  if (frame->fn->regcode && vm->jitmode == 0) {
    goto enter_register_interpreter;
  }

  goto enter_stack_interpreter;

enter_register_interpreter:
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
#define REG_DISPATCH() do { \
    curr_inst = regip++; \
    goto *reg_dispatch_table[curr_inst->op]; \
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
#define REG_DISPATCH_FAST() do { \
    instructionsrun++; \
    curr_inst = regip++; \
    goto *reg_dispatch_table[curr_inst->op]; \
} while(0)
#else
#define REG_DISPATCH_FAST() do { \
    instructionsrun++; \
    goto reg_dispatch_switch; \
} while(0)
#endif

  enter_register_interpreter_loop: for (;;) {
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
      return -1;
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
      return 0;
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
        return -1;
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
      goto enter_stack_interpreter;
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
        return 1;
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
            (vm->globals[cachedidx].name == name || strcmp(vm->globals[cachedidx].name, name) == 0)) {
          found = cachedidx;
        }
      }
      if (found < 0) {
        for (int i = 0; i < vm->globalcount; i++) {
          if (vm->globals[i].name == name || strcmp(vm->globals[i].name, name) == 0) {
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
          int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[found], vm->globals[found].name, 0, ln);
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
            (vm->globals[cachedidx].name == name || strcmp(vm->globals[cachedidx].name, name) == 0)) {
          found = cachedidx;
        }
      }
      if (found < 0) {
        for (int i = 0; i < vm->globalcount; i++) {
          if (vm->globals[i].name == name || strcmp(vm->globals[i].name, name) == 0) {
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
          int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[found], vm->globals[found].name, 1, ln);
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
            int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
            AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[new_idx], vm->globals[new_idx].name, 1, ln);
          }
        } else {
          fprintf(stderr, "Runtime error: global variable capacity exceeded (%d)\n", MAXGLOBALS);
          ValFree(&val);
          return 0;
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
        res = ValFloat((double)ValToIntUnchecked(a) + (double)ValToIntUnchecked(b));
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
        res = ValFloat((double)ValToIntUnchecked(a) - (double)ValToIntUnchecked(b));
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
        res = ValFloat((double)ValToIntUnchecked(a) * (double)ValToIntUnchecked(b));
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
            res = ValFloat(0.0);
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
        frameslots[curr_inst->dst] = ValBool(ValToIntUnchecked(a) < ValToIntUnchecked(b));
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
        frameslots[curr_inst->dst] = ValBool(ValToIntUnchecked(a) > ValToIntUnchecked(b));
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
        frameslots[curr_inst->dst] = ValBool(ValToIntUnchecked(a) <= ValToIntUnchecked(b));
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
        frameslots[curr_inst->dst] = ValBool(ValToIntUnchecked(a) >= ValToIntUnchecked(b));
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
      if (ValIsPrimitive(a) && ValIsPrimitive(b) && (ValIsInt(a) == ValIsInt(b))) {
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
      if (ValIsPrimitive(a) && ValIsPrimitive(b) && (ValIsInt(a) == ValIsInt(b))) {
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
        snprintf(cast_errbuf, sizeof(cast_errbuf),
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
        RegInst *target_inst = (RegInst *)frame->fn->regcode + curr_inst->targetip;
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
            VMExecuteJITCompiled(vm, task, frame->fn, targetoffset, &stacktop, &frame,
                               &frameslots, &ip);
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
          RegInst *target_inst = (RegInst *)frame->fn->regcode + curr_inst->targetip;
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
              VMExecuteJITCompiled(vm, task, frame->fn, targetoffset, &stacktop, &frame,
                                 &frameslots, &ip);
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
        VMTask *spawned = TaskNew(vm, callee, 0);
        for (int i = 0; i < argc && i < callee->paramcount; i++) {
          ValFree(&spawned->stack[i]);
          spawned->stack[i] = ValCopy(frameslots[dst + i]);
        }
        int targetworker = rand() % vm->workercount;
        WorkerPushTail(&vm->workers[targetworker], spawned);
        ValFree(&frameslots[dst]);
        frameslots[dst] = ValTask(spawned);
        REG_DISPATCH_OR_BREAK();
      }

      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);

      int res;
      if (task->blockedonstdlib) {
        task->blockedonstdlib = 0;
        res = VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      } else {
        for (int i = 0; i < argc; i++) {
          *stacktop++ = ValCopy(frameslots[dst + i]);
        }
        res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
      }

      if (res == -2) {
        task->blockedonstdlib = 1;
        strncpy(task->stdlibname, callee->name, 63);
        task->stdlibargc = argc;
        regip--;
        task->stacktop = (int)(stacktop - task->stack);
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
        VMEnsureFnCountCap(vm, fnid); if (fnid < vm->fncallcounts_cap) {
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
          goto enter_stack_interpreter;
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
      if (task->blockedonstdlib) {
        task->blockedonstdlib = 0;
        res = VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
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
          if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) || global_fnid != 65535) {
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
        res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
      }

      if (res == -2) {
        task->blockedonstdlib = 1;
        if (callee)
          strncpy(task->stdlibname, callee->name, 63);
        task->stdlibargc = argc;
        regip--;
        task->stacktop = (int)(stacktop - task->stack);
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
        if (callee && callee->id < 4096) {
          vm->fncallcounts[callee->id]++;
          if (DetectHotFunction(vm, callee) && !VMHasJITCompiled(callee, -1, vm)) {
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
          goto enter_stack_interpreter;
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
          goto enter_stack_interpreter;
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
        return 1;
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
          goto enter_stack_interpreter;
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
        return 1;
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
      if (vm->sanitize_address && !AksSanCheckObjAsan(vm, arrval, "array read",
          (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0)) {
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to use freed/quarantined object",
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
        if (idx < 0) idx += ValToArr(arrval)->count;
        if (!vm->no_bounds_check || vm->sanitize_address) {
          if (idx < 0 || idx >= ValToArr(arrval)->count) {
            char buf[128];
            snprintf(buf, sizeof(buf),
                     "Array index out of bounds: index %lld, size %d",
                     (long long)orig_idx, ValToArr(arrval)->count);
            if (vm->sanitize_address) {
              int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
              AksSanReportAsanError(vm, "heap-buffer-overflow", buf, ln);
            }
            RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
            continue;
          }
        }
        if (vm->sanitize_thread) {
          int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(arrval), "array", 0, ln);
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
          if (s->fieldnames[i] == fieldname || strcmp(s->fieldnames[i], fieldname) == 0) {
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
        if (idx < 0) idx += count;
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
      if (vm->sanitize_address && !AksSanCheckObjAsan(vm, arrval, "array write",
          (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0)) {
        ValFree(&val);
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to write freed/quarantined object",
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
              int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
              AksSanReportAsanError(vm, "heap-buffer-overflow", buf, ln);
            }
            ValFree(&val);
            RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
            continue;
          }
        }
        if (vm->sanitize_thread) {
          int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
          AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(arrval), "array", 1, ln);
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
          if (s->fieldnames[i] == fieldname || strcmp(s->fieldnames[i], fieldname) == 0) {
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
      if (vm->sanitize_address && !AksSanCheckObjAsan(vm, objval, "field read",
          (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0)) {
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to read field on freed/quarantined object",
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
            int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
            AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(objval), "array", 0, ln);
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
        int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)s, "struct", 0, ln);
      }
      int found = -1;
      RegInst *actual_inst = (RegInst *)frame->fn->regcode +
                             (regip - 1 - (RegInst *)frame->fn->regcode);
      if (actual_inst->cachedindex >= 0 &&
          actual_inst->cachedindex < s->fieldcount &&
          (s->fieldnames[actual_inst->cachedindex] == curr_inst->fieldname ||
           strcmp(s->fieldnames[actual_inst->cachedindex], curr_inst->fieldname) == 0)) {
        found = actual_inst->cachedindex;
      }
      if (found < 0) {
        for (int i = 0; i < s->fieldcount; i++) {
          if (s->fieldnames[i] == curr_inst->fieldname || strcmp(s->fieldnames[i], curr_inst->fieldname) == 0) {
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
            if (fn->paramcount > 0 && strcmp(fn->locals[0].name, "self") == 0) {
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
        if (VMTryResolveVtableField(vm, objval, s, curr_inst->fieldname, &res)) {
          /* resolved via $vtable_<Trait> */
        } else if (VMTryExtractSwizzle(s, curr_inst->fieldname, &swiz_val)) {
          res = swiz_val;
        } else {
          int has_type_method = 0;
          if (s->typename) {
            has_type_method = (VMFindTypeMethod(vm, s->typename, curr_inst->fieldname) != 65535);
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
      if (vm->sanitize_address && !AksSanCheckObjAsan(vm, objval, "field write",
          (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0)) {
        ValFree(&val);
        RaiseX(vm,
               "UseAfterFreeError: [AddressSanitizer] attempt to write field on freed/quarantined object",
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
        int ln = (frame->fn && frame->fn->chunk.lines && curr_inst->bytecodeoffset >= 0 && curr_inst->bytecodeoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[curr_inst->bytecodeoffset] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)s, "struct", 1, ln);
      }
      int found = -1;
      RegInst *actual_inst = (RegInst *)frame->fn->regcode +
                             (regip - 1 - (RegInst *)frame->fn->regcode);
      if (actual_inst->cachedindex >= 0 &&
          actual_inst->cachedindex < s->fieldcount &&
          (s->fieldnames[actual_inst->cachedindex] == curr_inst->fieldname ||
           strcmp(s->fieldnames[actual_inst->cachedindex], curr_inst->fieldname) == 0)) {
        found = actual_inst->cachedindex;
      }
      if (found < 0) {
        for (int i = 0; i < s->fieldcount; i++) {
          if (s->fieldnames[i] == curr_inst->fieldname || strcmp(s->fieldnames[i], curr_inst->fieldname) == 0) {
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
        s->fieldcount++;
        s->fieldnames = realloc(s->fieldnames, s->fieldcount * sizeof(char *));
        s->fieldvals = realloc(s->fieldvals, s->fieldcount * sizeof(AKSValue));
        s->fieldnames[s->fieldcount - 1] = strdup(curr_inst->fieldname);
        s->fieldvals[s->fieldcount - 1] = val;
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
      if (task->tryhandlercount >= 256) {
        fprintf(stderr, "Runtime error: too many nested try-catch blocks\n");
        return 0;
      }
      uint8_t *catch_bytecode =
          frame->fn->chunk.code +
          VMGetBytecodeOffset(frame->fn, curr_inst->targetip);
      if (task->tryhandlercount >= 256) {
        fprintf(stderr, "Runtime error: too many nested try-catch blocks\n");
        return 0;
      }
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
      char *msgstr = NULL;
      if (ValKind(err) == VALSTR) {
        msgstr = strdup(ValToStrPtr(err)->data);
      } else {
        AKSValue strval = ValToStr(err);
        msgstr = strdup(ValToStrPtr(strval)->data);
        ValFree(&strval);
      }
      ValFree(&err);
      ip = frame->fn->chunk.code + curr_inst->bytecodeoffset;
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      RaiseX(vm, msgstr, &ip, &stacktop, &frame, &frameslots);
      free(msgstr);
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
      if (task->blockedonstdlib) {
        task->blockedonstdlib = 0;
        res = VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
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
            if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) || global_fnid != 65535) {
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
        res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
      }

      if (res == -2) {
        task->blockedonstdlib = 1;
        if (callee)
          strncpy(task->stdlibname, callee->name, 63);
        task->stdlibargc = argc;
        regip--;
        task->stacktop = (int)(stacktop - task->stack);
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
          return 1;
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
          goto enter_stack_interpreter;
        }
      } else {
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
          goto enter_stack_interpreter;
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

      AKSValue args[32];
      for (int i = 0; i < argc && i < 32; i++) {
        args[i] = ValCopy(frameslots[argbase + i]);
      }

      VMTask *spawned = TaskNew(vm, callee, 0);
      for (int i = 0; i < argc && i < callee->paramcount; i++) {
        ValFree(&spawned->stack[i]);
        spawned->stack[i] = args[i];
      }

      if (vm->sanitize_thread) AksSanOnSpawn(vm, task, spawned);
      int targetworker = rand() % vm->workercount;
      WorkerPushTail(&vm->workers[targetworker], spawned);

      ValFree(&frameslots[dst]);
      frameslots[dst] = ValTask(spawned);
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
      VMTask *target = ValToTask(taskval);
      MutexLockNative(vm->globallock);
      if (target->state == 3) {
        if (target->haserror) {
          const char *errmsg = "Unknown task error";
          if (ValKind(target->result) == VALSTR) {
            errmsg = ValToStrPtr(target->result)->data;
          }
          MutexUnlockNative(vm->globallock);
          ValFree(&taskval);
          RaiseX(vm, errmsg, &ip, &stacktop, &frame, &frameslots);
          continue;
        }
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValCopy(target->result);
        if (vm->sanitize_thread) AksSanOnAwait(vm, task, target);
        MutexUnlockNative(vm->globallock);
        ValFree(&taskval);
      } else {
        if (target->awaitercount >= target->awaitercap) {
          target->awaitercap =
              target->awaitercap == 0 ? 4 : target->awaitercap * 2;
          target->awaiters =
              realloc(target->awaiters, target->awaitercap * sizeof(VMTask *));
        }
        target->awaiters[target->awaitercount++] = task;
        MutexUnlockNative(vm->globallock);

        regip--;
        task->state = 2;
        task->blockedon = target;
        task->blockedontype = 4;
        ValFree(&taskval);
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
        if (ValKind(frameslots[curr_inst->dst]) >= VALSTR) {
          ValFreeFunc(&frameslots[curr_inst->dst]);
        } else {
          vm->static_rc_eliminated++;
        }
        frameslots[curr_inst->dst] = ValInt(ValToInt(a) << ValToInt(b));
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
        ValFree(&frameslots[curr_inst->dst]);
        frameslots[curr_inst->dst] = ValInt(ValToInt(a) >> ValToInt(b));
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

      if (task->blockedonstdlib) {
        task->blockedonstdlib = 0;
        res = VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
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
          if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) || global_fnid != 65535) {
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
        res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
      }

      if (res == -2) {
        task->blockedonstdlib = 1;
        if (callee)
          strncpy(task->stdlibname, callee->name, 63);
        task->stdlibargc = argc;
        regip--;
        task->stacktop = (int)(stacktop - task->stack);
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
          goto enter_stack_interpreter;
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
      /* Fast path: int+int without overflow (no struct overloads possible here) */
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
      if (ValIsPrimitive(srcval) && ValIsPrimitive(frameslots[curr_inst->dst])) {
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
      if (ValKind(val) != VALNULL) {
        if (ValKind(val) == VALSTR) {
          printf("\033[32m\"%s\"\033[0m\n", ValToStrPtr(val)->data);
        } else if (ValKind(val) == VALINT) {
          printf("\033[36m%lld\033[0m\n", (long long)ValToInt(val));
        } else if (ValKind(val) == VALFLOAT) {
          printf("\033[36m%g\033[0m\n", ValToFloat(val));
        } else if (ValKind(val) == VALBOOL) {
          printf("\033[33m%s\033[0m\n", ValToBool(val) ? "true" : "false");
        } else if (ValKind(val) == VALARR) {
          printf("\033[35m");
          ValPrint(val);
          printf("\033[0m\n");
        } else if (ValKind(val) == VALSTRUCT) {
          printf("\033[34m");
          ValPrint(val);
          printf("\033[0m\n");
        } else {
          ValPrintln(val);
        }
      }
      REG_DISPATCH_FAST();
    }

#if !defined(__GNUC__) && !defined(__clang__)
    }
#endif
  }

enter_stack_interpreter: for (;;) {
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
  if (frame->fn->regcode && vm->jitmode == 0) {
    goto enter_register_interpreter;
  }
  if (task->state == 3) {
    frame->ip = ip;
    task->stacktop = (int)(stacktop - task->stack);
    return -1;
  }
  if (task->cancelled) {
    task->cancelled = 0;
    RaiseX(vm, "CancelledError: task was cancelled", &ip, &stacktop, &frame,
           &frameslots);
    continue;
  }
  if (instructionsrun >= maxinstructions) {
    frame->ip = ip;
    task->stacktop = (int)(stacktop - task->stack);
    return 0; // gave up the time slice
  }
  instructionsrun++;
  vm->instructioncount++;
  gVMProfiling.total_instructions++;

  if (vm->sandboxenabled) {
    task->totalinstructionsrun++;
    if (task->totalinstructionsrun > 5000000) {
      RaiseX(vm, "SandboxError: execution instruction limit exceeded", &ip,
             &stacktop, &frame, &frameslots);
      frame->ip = ip;
      task->stacktop = (int)(stacktop - task->stack);
      return -1;
    }
  }
  if (gCoverageEnabled && frame->fn->chunk.executed) {
    frame->fn->chunk.executed[(int)(ip - frame->fn->chunk.code)] = 1;
  }
  if (GDapActive) {
    frame->ip = ip;
    task->stacktop = (int)(stacktop - task->stack);
    DAPCheckDebugger(vm, task, frame, (int)(ip - frame->fn->chunk.code));
    ip = frame->ip;
    stacktop = task->stack + task->stacktop;
    frameslots = task->stack + frame->slotsbase;
  }

  int currentoffset = (int)(ip - frame->fn->chunk.code);
  // record this step if we're mid-trace
  if (task->tracingmode == 1) {
    if (currentoffset == task->tracestartoffset && task->tracestepcount > 0) {
      task->tracingmode = 0;
      VMTriggerTracingJIT(vm, task, frame->fn, task->tracestartoffset,
                        task->tracestartoffset,
                        (TraceStep *)task->recordedtrace, task->tracestepcount);
    } else {
      VMRecordTraceStep(task, *ip, ip, stacktop, frame->fn);
    }
  }

  if (VMHasJITCompiled(frame->fn, currentoffset, vm)) {
    task->tracingmode = 0;
    task->tracestepcount = 0;
    task->stacktop = (int)(stacktop - task->stack);
    VMExecuteJITCompiled(vm, task, frame->fn, currentoffset, &stacktop, &frame,
                       &frameslots, &ip);
    continue;
  }

  uint8_t op = READBYTE();
  if (vm->profilingmode)
    vm->instructioncounters[op]++;
#ifdef _MSC_VER
  // op is always a byte - __assume lets MSVC drop the range guard on the switch
  // table
  __assume(op < 256);
#endif

  switch (op) {
  case OPHALT:
    frame->ip = ip;
    task->stacktop = (int)(stacktop - task->stack);
    if (task->framecount > 1) {
      if (frame->slotsbase < 0 ||
          frame->slotsbase > (int)(stacktop - task->stack)) {
        fprintf(stderr, "SecurityError: Frame slotsbase corruption detected\n");
        exit(1);
      }
      int canaryidx = frame->slotsbase - 1;
      if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
          ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
        fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
        exit(1);
      }

      int base = frame->slotsbase;
      int topidx = (int)(stacktop - task->stack);
      for (int i = base; i < topidx; i++) {
        ValFree(&task->stack[i]);
      }
      VMRestoreEffectContOnFramePop(task);
      task->framecount--;
      VM_EXIT_FRAME();
      frame = &task->frames[task->framecount - 1];
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
      stacktop = task->stack + base - 1; // remove canary!

      uint8_t *codestart = frame->fn->chunk.code;
      uint8_t *codeend = codestart + frame->fn->chunk.count;
      if (ip < codestart || ip > codeend) {
        fprintf(stderr, "SecurityError: Return IP corruption detected\n");
        exit(1);
      }

      PUSH(ValNull());
    } else {
      task->result = ValNull();
      return 1;
    }
    break;

  case OPPUSHINT: {
    int64_t val = 0;
    for (int i = 0; i < 8; i++) {
      val = (val << 8) | READBYTE();
    }
    PUSH(ValInt(val));
    break;
  }

  case OPPUSHFLOAT: {
    uint64_t bits = 0;
    for (int i = 0; i < 8; i++) {
      bits = (bits << 8) | READBYTE();
    }
    double val;
    memcpy(&val, &bits, 8);
    PUSH(ValFloat(val));
    break;
  }

  case OPPUSHSTR: {
    uint16_t sid = READU16();
    char *unesc = strdup(vm->strpool[sid]);
    VMUnEscapeStrInplace(unesc);
    AKSValue sv = ValStr(unesc);
    free(unesc);
    PUSH(sv);
    break;
  }

  case OPPUSHBOOL: {
    uint8_t val = READBYTE();
    PUSH(ValBool(val));
    break;
  }

  case OPPUSHNULL:
    PUSH(ValNull());
    break;

  case OPLOAD: {
    uint16_t slot = READU16();
    AKSValue *target = frameslots + slot;
    if (target < stacktop) {
      PUSH(ValCopy(*target));
    } else {
      PUSH(ValNull());
    }
    break;
  }

  case OPPUSHREF: {
    uint16_t slot = READU16();
    AKSValue *target = frameslots + slot;
    PUSH(ValCopy(*target));
    break;
  }

  case OPDEREF: {
    AKSValue ref = POP();
    PUSH(ValCopy(ref));
    ValFree(&ref);
    break;
  }

  case OPINVALIDATE: {
    uint16_t slot = READU16();
    AKSValue *target = frameslots + slot;
    ValFree(target);
    *target = ValNull();
    break;
  }

  case OPLOADGLOBAL: {
    uint16_t gsid = READU16();
    const char *name = vm->strpool[gsid];
    int found = -1;

    int ipoffset = (int)(ip - 3 - frame->fn->chunk.code);
    if (frame->fn->chunk.globalcache) {
      int cachedidx = frame->fn->chunk.globalcache[ipoffset];
      if (cachedidx >= 0 && cachedidx < vm->globalcount &&
          strcmp(vm->globals[cachedidx].name, name) == 0) {
        found = cachedidx;
      }
    }

    if (found < 0) {
      for (int i = 0; i < vm->globalcount; i++) {
        if (strcmp(vm->globals[i].name, name) == 0) {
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
        int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[found], vm->globals[found].name, 0, ln);
      }
      PUSH(ValCopy(vm->globals[found].val));
    } else {
      int fn_found = -1;
      for (uint16_t k = 0; k < vm->fncount; k++) {
        if (vm->fns[k] && vm->fns[k]->name[0] && strcmp(vm->fns[k]->name, name) == 0) {
          PUSH(ValFn(k));
          fn_found = 1;
          break;
        }
      }
      if (fn_found < 0) {
        PUSH(ValStr(name));
      }
    }
    break;
  }

  case OPSTORE: {
    uint16_t slot = READU16();
    AKSValue val = POP();
    AKSValue *target = frameslots + slot;
    if (target >= stacktop) {
      while (stacktop < target) {
        *stacktop++ = ValNull();
      }
      stacktop = target + 1;
    } else {
      ValFree(target);
    }
    *target = val;
    break;
  }

  case OPSTOREGLOBAL: {
    uint16_t gsid = READU16();
    const char *name = vm->strpool[gsid];
    AKSValue val = POP();
    int found = -1;

    int ipoffset = (int)(ip - 3 - frame->fn->chunk.code);
    if (frame->fn->chunk.globalcache) {
      int cachedidx = frame->fn->chunk.globalcache[ipoffset];
      if (cachedidx >= 0 && cachedidx < vm->globalcount &&
          strcmp(vm->globals[cachedidx].name, name) == 0) {
        found = cachedidx;
      }
    }

    if (found < 0) {
      for (int i = 0; i < vm->globalcount; i++) {
        if (strcmp(vm->globals[i].name, name) == 0) {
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
        int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[found], vm->globals[found].name, 1, ln);
      }
      ValFree(&vm->globals[found].val);
      vm->globals[found].val = val;
    } else {
      if (vm->globalcount >= MAXGLOBALS) {
        fprintf(stderr, "Runtime error: too many global variables\n");
        ValFree(&val);
        return 0;
      }
      int new_idx = vm->globalcount;
      vm->globals[new_idx].name = strdup(name);
      vm->globals[new_idx].val = val;
      if (frame->fn->chunk.globalcache) {
        frame->fn->chunk.globalcache[ipoffset] = new_idx;
      }
      vm->globalcount++;
      if (vm->sanitize_thread) {
        int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)&vm->globals[new_idx], vm->globals[new_idx].name, 1, ln);
      }
    }
    break;
  }

  case OPDUP: {
    AKSValue top = *(stacktop - 1);
    PUSH(ValCopy(top));
    break;
  }

  case OPPOP: {
    AKSValue val = POP();
    ValFree(&val);
    break;
  }

  case OPPRINTLN: {
    AKSValue val = POP();
    ValPrintln(val);
    ValFree(&val);
    break;
  }

  case OPINPUTSTR: {
    uint16_t flags = READU16();
    int has_prompt = (flags & 1);
    if (has_prompt) {
      if (stacktop > task->stack) {
        AKSValue promptval = POP();
        ValPrint(promptval);
        fflush(stdout);
        ValFree(&promptval);
      }
    } else {
      fflush(stdout);
    }
    char buf[1024];
    VMReadStdinLine(buf, (int)sizeof(buf));
    PUSH(ValStr(buf));
    break;
  }

  case OPSHL: {
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValInt(ValToIntUnchecked(a) << ValToIntUnchecked(b)));
    } else {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "TypeError: shift left operands must be integers", &ip,
             &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }
  case OPSHR: {
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValInt(ValToIntUnchecked(a) >> ValToIntUnchecked(b)));
    } else {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "TypeError: shift right operands must be integers", &ip,
             &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }
  case OPBITAND: {
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValInt(ValToIntUnchecked(a) & ValToIntUnchecked(b)));
    } else {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "TypeError: bitwise AND operands must be integers", &ip,
             &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }
  case OPBITOR: {
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValInt(ValToIntUnchecked(a) | ValToIntUnchecked(b)));
    } else {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "TypeError: bitwise OR operands must be integers", &ip,
             &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }
  case OPBITXOR: {
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValInt(ValToIntUnchecked(a) ^ ValToIntUnchecked(b)));
    } else {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "TypeError: bitwise XOR operands must be integers", &ip,
             &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }
  case OPBITNOT: {
    AKSValue a = POP();
    if (ValKind(a) == VALINT) {
      PUSH(ValInt(~ValToIntUnchecked(a)));
    } else {
      ValFree(&a);
      RaiseX(vm, "TypeError: bitwise NOT operand must be an integer", &ip,
             &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    break;
  }

  case OPADD: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        int64_t res;
        if (!ChkAddOvf(ValToIntUnchecked(stacktop[-2]), ValToIntUnchecked(stacktop[-1]), &res)) {
          stacktop[-2] = ValInt(res);
          stacktop--;
          break;
        }
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValFloat(ValToFloat(stacktop[-2]) + ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opadd"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      int64_t res;
      if (ChkAddOvf(ValToIntUnchecked(a), ValToIntUnchecked(b), &res)) {
        if (gStrictOvf) {
          ValFree(&a);
          ValFree(&b);
          RaiseX(vm, "IntegerOverflowException: addition overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat((double)ValToIntUnchecked(a) + (double)ValToIntUnchecked(b)));
        }
      } else {
        PUSH(ValInt(res));
      }
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat(ValToFloat(a) + ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValFloat(ValToFloat(a) + (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat((double)ValToIntUnchecked(a) + ValToFloat(b)));
    } else {
      PUSH(ValAdd(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPSUB: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        int64_t res;
        if (!ChkSubOvf(ValToIntUnchecked(stacktop[-2]), ValToIntUnchecked(stacktop[-1]), &res)) {
          stacktop[-2] = ValInt(res);
          stacktop--;
          break;
        }
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValFloat(ValToFloat(stacktop[-2]) - ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opsub"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      int64_t res;
      if (ChkSubOvf(ValToIntUnchecked(a), ValToIntUnchecked(b), &res)) {
        if (gStrictOvf) {
          ValFree(&a);
          ValFree(&b);
          RaiseX(vm, "IntegerOverflowException: subtraction overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat((double)ValToIntUnchecked(a) - (double)ValToIntUnchecked(b)));
        }
      } else {
        PUSH(ValInt(res));
      }
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat(ValToFloat(a) - ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValFloat(ValToFloat(a) - (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat((double)ValToIntUnchecked(a) - ValToFloat(b)));
    } else {
      PUSH(ValSub(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPMUL: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        int64_t res;
        if (!ChkMulOvf(ValToIntUnchecked(stacktop[-2]), ValToIntUnchecked(stacktop[-1]), &res)) {
          stacktop[-2] = ValInt(res);
          stacktop--;
          break;
        }
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValFloat(ValToFloat(stacktop[-2]) * ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opmul"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      int64_t res;
      if (ChkMulOvf(ValToIntUnchecked(a), ValToIntUnchecked(b), &res)) {
        if (gStrictOvf) {
          ValFree(&a);
          ValFree(&b);
          RaiseX(vm, "IntegerOverflowException: multiplication overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat((double)ValToIntUnchecked(a) * (double)ValToIntUnchecked(b)));
        }
      } else {
        PUSH(ValInt(res));
      }
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat(ValToFloat(a) * ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValFloat(ValToFloat(a) * (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat((double)ValToIntUnchecked(a) * ValToFloat(b)));
    } else {
      PUSH(ValMul(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPDIV: {
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opdiv"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if ((ValKind(b) == VALINT && ValToIntUnchecked(b) == 0) ||
        (ValKind(b) == VALFLOAT && ValToFloat(b) == 0.0)) {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "division by zero", &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      int64_t va = ValToIntUnchecked(a);
      int64_t vb = ValToIntUnchecked(b);
      if (va == -140737488355328LL && vb == -1) {
        if (gStrictOvf) {
          ValFree(&a);
          ValFree(&b);
          RaiseX(vm, "IntegerOverflowException: division overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat((double)va / -1.0));
        }
      } else {
        PUSH(ValInt(va / vb));
      }
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat(ValToFloat(a) / ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValFloat(ValToFloat(a) / (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValFloat((double)ValToIntUnchecked(a) / ValToFloat(b)));
    } else {
      PUSH(ValDiv(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPMOD: {
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opmod"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if ((ValKind(b) == VALINT && ValToIntUnchecked(b) == 0) ||
        (ValKind(b) == VALFLOAT && ValToFloat(b) == 0.0)) {
      ValFree(&a);
      ValFree(&b);
      RaiseX(vm, "modulo by zero", &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      int64_t va = ValToIntUnchecked(a);
      int64_t vb = ValToIntUnchecked(b);
      if (va == -140737488355328LL && vb == -1) {
        if (gStrictOvf) {
          ValFree(&a);
          ValFree(&b);
          RaiseX(vm, "IntegerOverflowException: modulo overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValInt(0));
        }
      } else {
        PUSH(ValInt(va % vb));
      }
    } else {
      PUSH(ValMod(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPEQ: {
    if (stacktop - task->stack >= 2 && ValIsPrimitive(stacktop[-2]) && ValIsPrimitive(stacktop[-1]) && (ValIsInt(stacktop[-2]) == ValIsInt(stacktop[-1]))) {
      stacktop[-2] = ValBool(stacktop[-2] == stacktop[-1]);
      stacktop--;
      break;
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opeq"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    PUSH(ValEq(a, b));
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPNEQ: {
    if (stacktop - task->stack >= 2 && ValIsPrimitive(stacktop[-2]) && ValIsPrimitive(stacktop[-1]) && (ValIsInt(stacktop[-2]) == ValIsInt(stacktop[-1]))) {
      stacktop[-2] = ValBool(stacktop[-2] != stacktop[-1]);
      stacktop--;
      break;
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opneq"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    PUSH(ValNeq(a, b));
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPLT: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToIntUnchecked(stacktop[-2]) < ValToIntUnchecked(stacktop[-1]));
        stacktop--;
        break;
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToFloat(stacktop[-2]) < ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "oplt"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToIntUnchecked(a) < ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool(ValToFloat(a) < ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToFloat(a) < (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool((double)ValToIntUnchecked(a) < ValToFloat(b)));
    } else {
      PUSH(ValLt(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPGT: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToIntUnchecked(stacktop[-2]) > ValToIntUnchecked(stacktop[-1]));
        stacktop--;
        break;
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToFloat(stacktop[-2]) > ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opgt"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToIntUnchecked(a) > ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool(ValToFloat(a) > ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToFloat(a) > (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool((double)ValToIntUnchecked(a) > ValToFloat(b)));
    } else {
      PUSH(ValGt(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPLTE: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToIntUnchecked(stacktop[-2]) <= ValToIntUnchecked(stacktop[-1]));
        stacktop--;
        break;
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToFloat(stacktop[-2]) <= ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "oplte"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToIntUnchecked(a) <= ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool(ValToFloat(a) <= ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToFloat(a) <= (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool((double)ValToIntUnchecked(a) <= ValToFloat(b)));
    } else {
      PUSH(ValLte(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPGTE: {
    if (stacktop - task->stack >= 2) {
      if (ValIsInt(stacktop[-2]) && ValIsInt(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToIntUnchecked(stacktop[-2]) >= ValToIntUnchecked(stacktop[-1]));
        stacktop--;
        break;
      } else if (ValIsFloat(stacktop[-2]) && ValIsFloat(stacktop[-1])) {
        stacktop[-2] = ValBool(ValToFloat(stacktop[-2]) >= ValToFloat(stacktop[-1]));
        stacktop--;
        break;
      }
    }
    if (stacktop - task->stack >= 2 && ValKind(stacktop[-2]) == VALSTRUCT &&
        VMChkopOverload(vm, task, &ip, &stacktop, &frame, &frameslots, "opgte"))
      continue;
    AKSValue b = POP();
    AKSValue a = POP();
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToIntUnchecked(a) >= ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool(ValToFloat(a) >= ValToFloat(b)));
    } else if (ValKind(a) == VALFLOAT && ValKind(b) == VALINT) {
      PUSH(ValBool(ValToFloat(a) >= (double)ValToIntUnchecked(b)));
    } else if (ValKind(a) == VALINT && ValKind(b) == VALFLOAT) {
      PUSH(ValBool((double)ValToIntUnchecked(a) >= ValToFloat(b)));
    } else {
      PUSH(ValGte(a, b));
    }
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPAND: {
    AKSValue b = POP();
    AKSValue a = POP();
    PUSH(ValAnd(a, b));
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPOR: {
    AKSValue b = POP();
    AKSValue a = POP();
    PUSH(ValOr(a, b));
    ValFree(&a);
    ValFree(&b);
    break;
  }

  case OPNOT: {
    AKSValue a = POP();
    PUSH(ValNot(a));
    ValFree(&a);
    break;
  }

  case OPNEG: {
    AKSValue a = POP();
    if (ValKind(a) == VALINT) {
      int64_t val = ValToInt(a);
      if (val == -140737488355328LL) {
        if (gStrictOvf) {
          ValFree(&a);
          RaiseX(vm, "IntegerOverflowException: negation overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat(-(double)-140737488355328LL));
        }
      } else {
        PUSH(ValInt(-val));
      }
    } else if (ValKind(a) == VALFLOAT) {
      PUSH(ValFloat(-ValToFloat(a)));
    } else {
      PUSH(ValNeg(a));
    }
    ValFree(&a);
    break;
  }

  case OPJUMP: {
    int32_t offset = READI32();
    uint8_t *targetip = ip + offset;
    uint8_t *codestart = frame->fn->chunk.code;
    uint8_t *codeend = codestart + frame->fn->chunk.count;
    if (targetip < codestart || targetip >= codeend) {
      RaiseX(vm, "CFIError: Jump target out of function bounds", &ip, &stacktop,
             &frame, &frameslots);
      continue;
    }
    if (offset < 0 && frame->fn->chunk.loopcounters) {
      int targetoffset = (int)(ip + offset - frame->fn->chunk.code);
      frame->fn->chunk.loopcounters[targetoffset]++;

      int hot_thresh = vm->hot_loop_threshold > 0 ? vm->hot_loop_threshold : 50;
      if (frame->fn->chunk.loopcounters[targetoffset] >= hot_thresh &&
          !VMHasJITCompiled(frame->fn, targetoffset, vm)) {
        if (task->tracingmode == 0) {
          task->tracingmode = 1;
          task->tracestartoffset = targetoffset;
          task->tracestepcount = 0;
        }
      }

      if (frame->fn->chunk.loopcounters[targetoffset] >= hot_thresh &&
          !VMHasJITCompiled(frame->fn, targetoffset, vm)) {
        VMTriggerJIT(vm, frame->fn, targetoffset,
                   (int)(ip - frame->fn->chunk.code));
      }
      if (VMHasJITCompiled(frame->fn, targetoffset, vm)) {
        task->tracingmode = 0;
        task->tracestepcount = 0;
        task->stacktop = (int)(stacktop - task->stack);
        VMExecuteJITCompiled(vm, task, frame->fn, targetoffset, &stacktop, &frame,
                           &frameslots, &ip);
        continue;
      }
    }
    ip += offset;
    break;
  }

  case OPJUMPIFFALSE: {
    int32_t offset = READI32();
    AKSValue cond = POP();
    int truthy = ValIsTruthy(cond);
    ValFree(&cond);
    if (!truthy) {
      uint8_t *targetip = ip + offset;
      uint8_t *codestart = frame->fn->chunk.code;
      uint8_t *codeend = codestart + frame->fn->chunk.count;
      if (targetip < codestart || targetip >= codeend) {
        RaiseX(vm, "CFIError: Jump target out of function bounds", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      ip += offset;
    }
    break;
  }

  case OPCALL: {
    if (task->blockedonstdlib) {
      task->blockedonstdlib = 0;
      int res =
          VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      if (res == -2) {
        task->blockedonstdlib = 1;
        frame->ip = ip - 1; // Keep ip at opcall
        task->stacktop = (int)(stacktop - task->stack);
        return 2; // blocked
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else {
        ip += 3; // advance IP past operands (fnid (2) + argc (1))
        break;
      }
    }
    uint16_t fnid = READU16();
    uint8_t argc = READBYTE();
    int hasuaf = 0;
    for (int i = 0; i < argc; i++) {
      if (ValIsInvalidated(stacktop[-argc + i])) {
        hasuaf = 1;
        break;
      }
    }
    if (hasuaf) {
      RaiseX(vm,
             "UseAfterFreeError: attempt to use an explicitly "
             "freed/invalidated object",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (fnid >= vm->fncount) {
      char buf[64];
      snprintf(buf, sizeof(buf), "function ID %d invalid", fnid);
      RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    FnProto *callee = vm->fns[fnid];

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
      PUSH(ValTask(spawned));
      break;
    }

    task->stacktop = (int)(stacktop - task->stack);
    int res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
    if (res == -2) {
      task->blockedonstdlib = 1;
      strncpy(task->stdlibname, callee->name, 63);
      int resumeargc = argc;
      if (strcmp(callee->name, "ParallelMapRaw") == 0)
        resumeargc = 4;
      else if (strcmp(callee->name, "ParallelReduceRaw") == 0)
        resumeargc = 6;
      task->stdlibargc = resumeargc;
      frame->ip = ip - 4; // Keep ip at opcall
      task->stacktop = (int)(stacktop - task->stack);
      return 2; // blocked
    } else if (res < 0) {
      RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    } else if (res == 1) {
      // stdlib call completed
    } else {
      VMEnsureFnCountCap(vm, fnid); if (fnid < vm->fncallcounts_cap) {
        vm->fncallcounts[fnid]++;
        if ((DetectHotFunction(vm, callee) || (callee->is_adaptive && vm->fncallcounts[fnid] >= 2)) &&
            !VMHasJITCompiled(callee, -1, vm)) {
          VMTriggerMethodJIT(vm, task, callee);
        }
      }
      if (VMHasJITCompiled(callee, -1, vm)) {
        frame->ip = ip;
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

        int maxreg = callee->maxregisters > argc ? callee->maxregisters : (callee->localcount > argc ? callee->localcount : argc);
        STACK_GROW(newframe->slotsbase + maxreg + 1);
        for (int i = argc; i < maxreg; i++) {
          task->stack[newframe->slotsbase + i] = ValNull();
        }
        stacktop = task->stack + newframe->slotsbase + argc;

        VMExecuteJITCompiled(vm, task, callee, -1, &stacktop, &newframe,
                           &frameslots, &ip);
        task->framecount--;
        frame = &task->frames[task->framecount - 1];
        frameslots = task->stack + frame->slotsbase;
        break;
      }
      if (task->framecount >= MAXFRAMES) {
        RaiseX(vm, "stack overflow (too many call frames)", &ip, &stacktop,
               &frame, &frameslots);
        continue;
      }
      if (stacktop >= stacklimit) {
        RaiseX(vm, "StackOverflowError: stack overflow on call", &ip, &stacktop,
               &frame, &frameslots);
        continue;
      }
      AKSValue *canarypos = stacktop - argc;
      for (AKSValue *p = stacktop; p > canarypos; p--) {
        *p = *(p - 1);
      }
      *canarypos = ValInt(vm->stackcanary);
      stacktop++;

      frame->ip = ip;

      FRAME_GROW();
      CallFrame *newframe = &task->frames[task->framecount++];
      VM_ENTER_FRAME();
      newframe->fn = callee;
      newframe->ip = callee->chunk.code;
      newframe->slotsbase = (int)(stacktop - task->stack) - argc;
      newframe->argc = argc;

      int maxreg = callee->maxregisters > argc ? callee->maxregisters : argc;
      STACK_GROW(newframe->slotsbase + maxreg + 1);
      for (int i = argc; i < maxreg; i++) {
        task->stack[newframe->slotsbase + i] = ValNull();
      }
      stacktop = task->stack + newframe->slotsbase + maxreg;

      frame = newframe;
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
    }
    break;
  }

  case OPPUSHFN: {
    uint16_t fnid = READU16();
    PUSH(ValFn(fnid));
    break;
  }

  case OPAPPLY: {
    if (task->blockedonstdlib) {
      task->blockedonstdlib = 0;
      int res =
          VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      if (res == -2) {
        task->blockedonstdlib = 1;
        frame->ip = ip - 1;
        task->stacktop = (int)(stacktop - task->stack);
        return 2;
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else {
        break;
      }
    }
    AKSValue calleeval = POP();
    AKSValue argsval = POP();
    if (ValKind(argsval) != VALARR) {
      ValFree(&calleeval);
      ValFree(&argsval);
      RaiseX(vm, "TypeError: apply argument must be an array", &ip, &stacktop,
             &frame, &frameslots);
      continue;
    }
    AKSArray *arr = ValToArr(argsval);
    int argc = arr->count;
    if (stacktop + argc >= stacklimit) {
      ValFree(&calleeval);
      ValFree(&argsval);
      RaiseX(vm, "StackOverflowError: stack overflow on apply", &ip, &stacktop,
             &frame, &frameslots);
      continue;
    }
    for (int i = 0; i < argc; i++) {
      PUSH(ValCopy(arr->items[i]));
    }
    ValFree(&argsval);

    int hasuaf = 0;
    for (int i = 0; i < argc; i++) {
      if (ValIsInvalidated(stacktop[-argc + i])) {
        hasuaf = 1;
        break;
      }
    }
    if (hasuaf) {
      ValFree(&calleeval);
      RaiseX(vm,
             "UseAfterFreeError: attempt to use an explicitly "
             "freed/invalidated object",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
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
      if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) || global_fnid != 65535) {
        if (stacktop >= stacklimit) {
          ValFree(&receiver);
          free(methodname);
          RaiseX(vm, "StackOverflowError: stack overflow on dynamic call", &ip,
                 &stacktop, &frame, &frameslots);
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
          RaiseX(vm, "methodmissing is not a function", &ip, &stacktop, &frame,
                 &frameslots);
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
      char buf[64];
      snprintf(buf, sizeof(buf), "function ID %d invalid", fnid);
      RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    FnProto *callee = vm->fns[fnid];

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
      PUSH(ValTask(spawned));
      break;
    }

    task->stacktop = (int)(stacktop - task->stack);
    int res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
    if (res == -2) {
      task->blockedonstdlib = 1;
      strncpy(task->stdlibname, callee->name, 63);
      int resumeargc = argc;
      if (strcmp(callee->name, "ParallelMapRaw") == 0)
        resumeargc = 4;
      else if (strcmp(callee->name, "ParallelReduceRaw") == 0)
        resumeargc = 6;
      task->stdlibargc = resumeargc;
      frame->ip = ip - 1;
      task->stacktop = (int)(stacktop - task->stack);
      return 2;
    } else if (res < 0) {
      RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    } else if (res == 1) {
      // stdlib call completed
    } else {
      VMEnsureFnCountCap(vm, fnid); if (fnid < vm->fncallcounts_cap) {
        vm->fncallcounts[fnid]++;
        if ((DetectHotFunction(vm, callee) || (callee->is_adaptive && vm->fncallcounts[fnid] >= 2)) &&
            !VMHasJITCompiled(callee, -1, vm)) {
          VMTriggerMethodJIT(vm, task, callee);
        }
      }
      if (VMHasJITCompiled(callee, -1, vm)) {
        frame->ip = ip;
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

        int maxreg = callee->maxregisters > argc ? callee->maxregisters : (callee->localcount > argc ? callee->localcount : argc);
        STACK_GROW(newframe->slotsbase + maxreg + 1);
        for (int i = argc; i < maxreg; i++) {
          task->stack[newframe->slotsbase + i] = ValNull();
        }
        stacktop = task->stack + newframe->slotsbase + argc;

        VMExecuteJITCompiled(vm, task, callee, -1, &stacktop, &newframe,
                           &frameslots, &ip);
        task->framecount--;
        frame = &task->frames[task->framecount - 1];
        frameslots = task->stack + frame->slotsbase;
        break;
      }
      if (task->framecount >= MAXFRAMES) {
        RaiseX(vm, "stack overflow (too many call frames)", &ip, &stacktop,
               &frame, &frameslots);
        continue;
      }
      if (stacktop >= stacklimit) {
        RaiseX(vm, "StackOverflowError: stack overflow on apply", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      AKSValue *canarypos = stacktop - argc;
      for (AKSValue *p = stacktop; p > canarypos; p--) {
        *p = *(p - 1);
      }
      *canarypos = ValInt(vm->stackcanary);
      stacktop++;

      frame->ip = ip;
      FRAME_GROW();
      CallFrame *newframe = &task->frames[task->framecount++];
      newframe->fn = callee;
      newframe->ip = callee->chunk.code;
      newframe->slotsbase = (int)(stacktop - task->stack) - argc;
      newframe->argc = argc;
      frame = newframe;
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
    }
    break;
  }

  case OPRESTARGS: {
    uint8_t paramidx = READBYTE();
    int currentargc = frame->argc;
    if (currentargc < paramidx + 1) {
      for (int i = currentargc; i < paramidx + 1; i++) {
        frameslots[i] = ValNull();
      }
      stacktop = frameslots + paramidx + 1;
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
    break;
  }

  case OPTYPEOF: {
    AKSValue a = POP();
    AKSValue res = ValTypeof(a);
    PUSH(res);
    ValFree(&a);
    break;
  }

  case OPCASTINT: {
    AKSValue a = POP();
    int cast_ok = 1;
    AKSValue res = ValCastInt(a, &cast_ok);
    if (!cast_ok) {
      char cast_errbuf[256];
      AKSValue vs = ValToStr(a);
      snprintf(cast_errbuf, sizeof(cast_errbuf),
               "CastError: cannot cast value '%s' to int  -  expected a valid "
               "integer string",
               ValToStrPtr(vs)->data);
      ValFree(&vs);
      ValFree(&a);
      RaiseX(vm, cast_errbuf, &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    PUSH(res);
    break;
  }
  case OPCASTFLOAT: {
    AKSValue a = POP();
    int cast_ok = 1;
    AKSValue res = ValCastFloat(a, &cast_ok);
    if (!cast_ok) {
      char cast_errbuf[256];
      AKSValue vs = ValToStr(a);
      snprintf(cast_errbuf, sizeof(cast_errbuf),
               "CastError: cannot cast value '%s' to float  -  expected a valid "
               "number string",
               ValToStrPtr(vs)->data);
      ValFree(&vs);
      ValFree(&a);
      RaiseX(vm, cast_errbuf, &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    PUSH(res);
    break;
  }
  case OPCASTBOOL: {
    AKSValue a = POP();
    int cast_ok = 1;
    AKSValue res = ValCastBool(a, &cast_ok);
    if (!cast_ok) {
      char cast_errbuf[256];
      AKSValue vs = ValToStr(a);
      snprintf(cast_errbuf, sizeof(cast_errbuf),
               "CastError: cannot cast value '%s' to bool  -  expected '1', '0', "
               "'true', or 'false'",
               ValToStrPtr(vs)->data);
      ValFree(&vs);
      ValFree(&a);
      RaiseX(vm, cast_errbuf, &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&a);
    PUSH(res);
    break;
  }
  case OPCASTSTR: {
    AKSValue a = POP();
    PUSH(ValCastStr(a));
    ValFree(&a);
    break;
  }

  case OPCALLDYNAMIC: {
    if (task->blockedonstdlib) {
      task->blockedonstdlib = 0;
      int res =
          VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      if (res == -2) {
        task->blockedonstdlib = 1;
        frame->ip = ip - 1; // Keep ip at opcalldynamic
        task->stacktop = (int)(stacktop - task->stack);
        return 2; // blocked
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else {
        ip += 1; // advance IP past operand (argc (1))
        break;
      }
    }
    uint8_t argc = READBYTE();
    int hasuaf = 0;
    for (int i = 0; i < argc; i++) {
      if (ValIsInvalidated(stacktop[-argc + i])) {
        hasuaf = 1;
        break;
      }
    }
    if (hasuaf) {
      RaiseX(vm,
             "UseAfterFreeError: attempt to use an explicitly "
             "freed/invalidated object",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    AKSValue calleeval = POP();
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
      if ((found >= 0 && ValKind(s->fieldvals[found]) == VALFN) || global_fnid != 65535) {
        if (stacktop >= stacklimit) {
          ValFree(&receiver);
          free(methodname);
          RaiseX(vm, "StackOverflowError: stack overflow on dynamic call", &ip,
                 &stacktop, &frame, &frameslots);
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
        AKSValue arr = ValArr(argc);
        ValToArr(arr)->count = argc;
        for (int i = 0; i < argc; i++) {
          ValToArr(arr)->items[i] = stacktop[-argc + i];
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
          ValFree(&arr);
          RaiseX(vm, "methodmissing is not a function", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        *stacktop++ = receiver;
        *stacktop++ = ValStr(methodname);
        free(methodname);
        *stacktop++ = arr;
        calleeval = ValCopy(s->fieldvals[mmfound]);
        argc = 3;
      }
    }
    if (ValKind(calleeval) != VALFN) {
      if (ValKind(calleeval) == VALSTR) {
        char *stdname = strdup(ValToStrPtr(calleeval)->data);
        ValFree(&calleeval);
        int sres = VMExecuteStdlib(vm, stdname, argc, &stacktop);
        free(stdname);
        if (sres >= 0) {
          break;
        }
      } else {
        ValFree(&calleeval);
      }
      RaiseX(vm, "expression is not a function", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    uint16_t fnid = ValToFn(calleeval);
    ValFree(&calleeval);

    if (fnid >= vm->fncount) {
      char buf[64];
      snprintf(buf, sizeof(buf), "function ID %d invalid", fnid);
      RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    FnProto *callee = vm->fns[fnid];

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
      PUSH(ValTask(spawned));
      break;
    }

    task->stacktop = (int)(stacktop - task->stack);
    int res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
    if (res == -2) {
      task->blockedonstdlib = 1;
      strncpy(task->stdlibname, callee->name, 63);
      int resumeargc = argc;
      if (strcmp(callee->name, "ParallelMapRaw") == 0)
        resumeargc = 4;
      else if (strcmp(callee->name, "ParallelReduceRaw") == 0)
        resumeargc = 6;
      task->stdlibargc = resumeargc;
      frame->ip = ip - 2; // Keep ip at opcalldynamic
      task->stacktop = (int)(stacktop - task->stack);
      return 2; // blocked
    } else if (res < 0) {
      RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    } else if (res == 1) {
      // stdlib call completed
    } else {
      if (task->framecount >= MAXFRAMES) {
        RaiseX(vm, "stack overflow (too many call frames)", &ip, &stacktop,
               &frame, &frameslots);
        continue;
      }
      if (stacktop >= stacklimit) {
        RaiseX(vm, "StackOverflowError: stack overflow on dynamic call", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      AKSValue *canarypos = stacktop - argc;
      for (AKSValue *p = stacktop; p > canarypos; p--) {
        *p = *(p - 1);
      }
      *canarypos = ValInt(vm->stackcanary);
      stacktop++;

      frame->ip = ip;

      FRAME_GROW();
      CallFrame *newframe = &task->frames[task->framecount++];
      newframe->fn = callee;
      newframe->ip = callee->chunk.code;
      newframe->slotsbase = (int)(stacktop - task->stack) - argc;
      newframe->argc = argc;

      int maxreg = callee->maxregisters > argc ? callee->maxregisters : argc;
      STACK_GROW(newframe->slotsbase + maxreg + 1);
      for (int i = argc; i < maxreg; i++) {
        task->stack[newframe->slotsbase + i] = ValNull();
      }
      stacktop = task->stack + newframe->slotsbase + maxreg;

      frame = newframe;
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
    }
    break;
  }

  case OPTAILCALL: {
    if (task->blockedonstdlib) {
      task->blockedonstdlib = 0;
      int res =
          VMExecuteStdlib(vm, task->stdlibname, task->stdlibargc, &stacktop);
      if (res == -2) {
        task->blockedonstdlib = 1;
        frame->ip = ip - 1; // Keep ip at optailcall
        task->stacktop = (int)(stacktop - task->stack);
        return 2; // blocked
      } else if (res < 0) {
        RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      } else {
        ip += 3; // advance IP past operands (fnid (2) + argc (1))
        break;
      }
    }
    uint16_t fnid = READU16();
    uint8_t argc = READBYTE();
    FnProto *callee = NULL;
    if (fnid == 65535) {
      AKSValue calleeval = POP();
      if (ValKind(calleeval) != VALFN) {
        ValFree(&calleeval);
        RaiseX(vm, "expression is not a function", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      uint16_t dynamicfnid = ValToFn(calleeval);
      ValFree(&calleeval);
      if (dynamicfnid >= vm->fncount) {
        RaiseX(vm, "invalid dynamic function ID", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      callee = vm->fns[dynamicfnid];
    } else {
      if (fnid >= vm->fncount) {
        RaiseX(vm, "invalid function ID", &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      callee = vm->fns[fnid];
    }

    task->stacktop = (int)(stacktop - task->stack);
    int res = (callee && callee->chunk.count == 0) ? DispatchStdlib(vm, callee, callee->name, argc, &stacktop) : 0;
    if (res == -2) {
      task->blockedonstdlib = 1;
      strncpy(task->stdlibname, callee->name, 63);
      int resumeargc = argc;
      if (strcmp(callee->name, "ParallelMapRaw") == 0)
        resumeargc = 4;
      else if (strcmp(callee->name, "ParallelReduceRaw") == 0)
        resumeargc = 6;
      task->stdlibargc = resumeargc;
      frame->ip = ip - 4; // Keep ip at optailcall
      task->stacktop = (int)(stacktop - task->stack);
      return 2; // blocked
    } else if (res < 0) {
      RaiseX(vm, "Standard library call error", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    } else if (res == 1) {
      AKSValue retval = POP();
      AKSValue *base = task->stack + frame->slotsbase;
      while (stacktop > base) {
        AKSValue val = POP();
        ValFree(&val);
      }
      PUSH(retval);
      VMRestoreEffectContOnFramePop(task);
      task->framecount--;
      if (task->framecount == 0) {
        task->stacktop = (int)(stacktop - task->stack);
        return 1;
      }
      frame = &task->frames[task->framecount - 1];
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
    } else {
      while (task->tryhandlercount > 0 &&
             task->tryhandlers[task->tryhandlercount - 1].frameindex ==
                 task->framecount - 1) {
        task->tryhandlercount--;
      }

      AKSValue *dest = task->stack + frame->slotsbase;
      AKSValue *src = stacktop - argc;

      AKSValue temp_args[32];
      AKSValue *args_buf = temp_args;
      if (argc > 32) {
        args_buf = (AKSValue *)malloc(sizeof(AKSValue) * argc);
      }
      for (int i = 0; i < argc; i++) {
        args_buf[i] = src[i];
      }

      for (int i = 0; i < frame->fn->localcount; i++) {
        ValFree(&dest[i]);
      }

      for (int i = 0; i < argc; i++) {
        dest[i] = args_buf[i];
      }
      if (argc > 32) {
        free(args_buf);
      }

      stacktop = dest + argc;
      frame->fn = callee;
      frame->ip = callee->chunk.code;

      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
    }
    break;
  }

  case OPRETURN: {
    if (frame->slotsbase < 0 ||
        frame->slotsbase > (int)(stacktop - task->stack)) {
      fprintf(stderr, "SecurityError: Frame slotsbase corruption detected\n");
      exit(1);
    }
    if (task->framecount > 1) {
      int canaryidx = frame->slotsbase - 1;
      if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
          ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
        fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
        exit(1);
      }
    }

    int base = frame->slotsbase;
    int topidx = (int)(stacktop - task->stack);
    for (int i = base; i < topidx; i++) {
      ValFree(&task->stack[i]);
    }
    if (task->framecount > 1) {
      VMRestoreEffectContOnFramePop(task);
      task->framecount--;
      VM_EXIT_FRAME();
      frame = &task->frames[task->framecount - 1];
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
      stacktop = task->stack + base - 1; // remove canary!

      uint8_t *codestart = frame->fn->chunk.code;
      uint8_t *codeend = codestart + frame->fn->chunk.count;
      if (ip < codestart || ip > codeend) {
        fprintf(stderr, "SecurityError: Return IP corruption detected\n");
        exit(1);
      }

      if (frame->fn->regcode && vm->jitmode == 0) {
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
          frame->ip = call_ip + (*call_ip == OPCALL ? 4 : 2);
          ip = frame->ip;
        } else {
          int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
          int regoffset = frame->fn->offsettomap[bytecodeoffset];
          regip = (RegInst *)frame->fn->regcode + regoffset + 1;
          RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
          ValFree(&frameslots[callinst->dst]);
          frameslots[callinst->dst] = ValNull();
        }
        if (vm->jitmode == 0) {
          int maxreg = frame->fn->maxregisters;
          if (maxreg == 0) maxreg = frame->fn->localcount;
          stacktop = task->stack + frame->slotsbase + maxreg;
          goto enter_register_interpreter_loop;
        }
      } else {
        PUSH(ValNull());
      }
    } else {
      task->stacktop = base;
      task->result = ValNull();
      task->state = 3;
      return 1;
    }
    break;
  }

  case OPRETURNVAL: {
    AKSValue ret = POP();
    if (frame->slotsbase < 0 ||
        frame->slotsbase > (int)(stacktop - task->stack)) {
      fprintf(stderr, "SecurityError: Frame slotsbase corruption detected\n");
      exit(1);
    }
    if (task->framecount > 1) {
      int canaryidx = frame->slotsbase - 1;
      if (canaryidx < 0 || ValKind(task->stack[canaryidx]) != VALINT ||
          ValToInt(task->stack[canaryidx]) != (int64_t)vm->stackcanary) {
        fprintf(stderr, "SecurityError: Stack canary corruption detected\n");
        exit(1);
      }
    }

    int base = frame->slotsbase;
    int topidx = (int)(stacktop - task->stack);
    for (int i = base; i < topidx; i++) {
      ValFree(&task->stack[i]);
    }
    if (task->framecount > 1) {
      VMRestoreEffectContOnFramePop(task);
      task->framecount--;
      VM_EXIT_FRAME();
      frame = &task->frames[task->framecount - 1];
      ip = frame->ip;
      frameslots = task->stack + frame->slotsbase;
      stacktop = task->stack + base - 1; // remove canary!

      uint8_t *codestart = frame->fn->chunk.code;
      uint8_t *codeend = codestart + frame->fn->chunk.count;
      if (ip < codestart || ip > codeend) {
        fprintf(stderr, "SecurityError: Return IP corruption detected\n");
        exit(1);
      }

      if (frame->fn->regcode && vm->jitmode == 0) {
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
          frame->ip = call_ip + (*call_ip == OPCALL ? 4 : 2);
          ip = frame->ip;
        } else {
          int bytecodeoffset = (int)(frame->ip - frame->fn->chunk.code);
          int regoffset = frame->fn->offsettomap[bytecodeoffset];
          regip = (RegInst *)frame->fn->regcode + regoffset + 1;
          RegInst *callinst = (RegInst *)frame->fn->regcode + regoffset;
          ValFree(&frameslots[callinst->dst]);
          frameslots[callinst->dst] = ret;
        }
        if (vm->jitmode == 0) {
          int maxreg = frame->fn->maxregisters;
          if (maxreg == 0) maxreg = frame->fn->localcount;
          stacktop = task->stack + frame->slotsbase + maxreg;
          goto enter_register_interpreter_loop;
        }
      } else {
        PUSH(ret);
      }
    } else {
      task->stacktop = base;
      task->result = ret;
      task->state = 3;
      return 1;
    }
    break;
  }

  case OPNEWARR: {
    uint16_t count = READU16();
    int isstack = (count & 0x8000) != 0;
    count &= 0x7FFF;
    AKSValue arrval = isstack ? ValArrStack(task, count) : ValArr(count);
    ValToArr(arrval)->count = count;
    for (int i = count - 1; i >= 0; i--) {
      ValToArr(arrval)->items[i] = POP();
    }
    PUSH(arrval);
    break;
  }

  case OPNEWTUPLE: {
    uint16_t count = READU16();
    int isstack = (count & 0x8000) != 0;
    count &= 0x7FFF;
    AKSValue arrval = isstack ? ValTupleStack(task, count) : ValTuple(count);
    ValToTuple(arrval)->count = count;
    for (int i = count - 1; i >= 0; i--) {
      ValToTuple(arrval)->items[i] = POP();
    }
    PUSH(arrval);
    break;
  }

  case OPCLONESTRUCT: {
    AKSValue srcval = POP();
    if (ValKind(srcval) != VALSTRUCT) {
      PUSH(srcval); /* not a struct - push back unchanged */
      break;
    }
    AKSStruct *src = ValToObj(srcval);
    AKSValue cloneval = ValStruct(src->typename);
    AKSStruct *dst = ValToObj(cloneval);
    dst->fieldcount = src->fieldcount;
    if (src->fieldcount > 0) {
      dst->fieldnames = malloc(src->fieldcount * sizeof(char *));
      dst->fieldvals = malloc(src->fieldcount * sizeof(AKSValue));
      for (int i = 0; i < src->fieldcount; i++) {
        dst->fieldnames[i] = strdup(src->fieldnames[i]);
        dst->fieldvals[i] = ValCopy(src->fieldvals[i]);
      }
    } else {
      dst->fieldnames = NULL;
      dst->fieldvals = NULL;
    }
    ValFree(&srcval);
    PUSH(cloneval);
    break;
  }

  case OPARRGET: {
    if (!vm->sanitize_address && !vm->sanitize_thread &&
        stacktop - task->stack >= 2) {
      AKSValue arrval = stacktop[-2];
      AKSValue idxval = stacktop[-1];
      if ((ValKind(arrval) == VALARR || ValKind(arrval) == VALTUPLE) && ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
        int64_t idx = ValToIntUnchecked(idxval);
        AKSArray *a = ValToArr(arrval);
        if (idx >= 0 && idx < a->count) {
          AKSValue item = ValCopy(a->items[idx]);
          ValFree(&arrval);
          stacktop[-2] = item;
          stacktop--;
          break;
        }
      }
    }
    AKSValue idxval = POP();
    AKSValue arrval = POP();
    if (ValKind(arrval) == VALNULL) {
      ValFree(&idxval);
      ValFree(&arrval);
      RaiseX(vm,
             "NullPointerException: attempt to access element on null value",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (vm->sanitize_address && !AksSanCheckObjAsan(vm, arrval, "array read",
        (frame->fn && frame->fn->chunk.lines) ? frame->fn->chunk.lines[(int)(ip - 1 - frame->fn->chunk.code)] : 0)) {
      ValFree(&idxval);
      ValFree(&arrval);
      RaiseX(vm,
             "UseAfterFreeError: [AddressSanitizer] attempt to read freed/quarantined array",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValIsInvalidated(arrval)) {
      ValFree(&idxval);
      ValFree(&arrval);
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
      if (idx < 0) idx += ValToArr(arrval)->count;
      if (!vm->no_bounds_check || vm->sanitize_address) {
        if (idx < 0 || idx >= ValToArr(arrval)->count) {
          char buf[128];
          snprintf(buf, sizeof(buf),
                   "Array index out of bounds: index %lld, size %d",
                   (long long)orig_idx, ValToArr(arrval)->count);
          if (vm->sanitize_address) {
            int off = (int)(ip - 1 - frame->fn->chunk.code);
            int ln = (frame->fn && frame->fn->chunk.lines && off >= 0 && off < frame->fn->chunk.count) ? frame->fn->chunk.lines[off] : 0;
            AksSanReportAsanError(vm, "heap-buffer-overflow", buf, ln);
          }
          ValFree(&idxval);
          ValFree(&arrval);
          RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
          continue;
        }
      }
      if (vm->sanitize_thread) {
        int off = (int)(ip - 1 - frame->fn->chunk.code);
        int ln = (frame->fn && frame->fn->chunk.lines && off >= 0 && off < frame->fn->chunk.count) ? frame->fn->chunk.lines[off] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(arrval), "array", 0, ln);
      }
      if (idx < 0)
        idx = 0;
      if (idx >= ValToArr(arrval)->count)
        idx = ValToArr(arrval)->count - 1;
      if (ValToArr(arrval)->count > 0) {
        PUSH(ValCopy(ValToArr(arrval)->items[idx]));
      } else {
        PUSH(ValNull());
      }
    } else if ((ValKind(arrval) == VALARR || ValKind(arrval) == VALTUPLE) &&
               ValKind(idxval) == VALSTRUCT &&
               strcmp(ValToObj(idxval)->typename, "Range") == 0) {
      AKSStruct *r = ValToObj(idxval);
      int64_t start = 0, end = 0;
      for (int i = 0; i < r->fieldcount; i++) {
        if (strcmp(r->fieldnames[i], "start") == 0)
          start = ValToInt(r->fieldvals[i]);
        else if (strcmp(r->fieldnames[i], "end") == 0)
          end = ValToInt(r->fieldvals[i]);
      }
      int64_t count = ValToArr(arrval)->count;
      if (start < 0)
        start = 0;
      if (end < 0)
        end = 0;
      if (start > count)
        start = count;
      if (end > count)
        end = count;
      if (start > end)
        start = end;
      int length = (int)(end - start);
      AKSArray *slicearr = malloc(sizeof(AKSArray));
      slicearr->refcount = 1;
      slicearr->invalidated = 0;
      slicearr->isstack = 0;
      slicearr->isslice = 1;
      slicearr->has_slices = 0;
      slicearr->detached = NULL;
      slicearr->parent = ValCopy(arrval);
      slicearr->items = ValToArr(arrval)->items + start;
      slicearr->count = length;
      slicearr->capacity = length;
      slicearr->arena = NULL;
      ValToArr(arrval)->has_slices = 1;
      AtomicIncrement(&gactivearrs);
      AKSValue sliceval = ((uint64_t)0xFFF5 << 48) |
                          ((uintptr_t)slicearr & 0x0000FFFFFFFFFFFFULL);
      PUSH(sliceval);
    } else if (ValKind(arrval) == VALSTR && ValKind(idxval) == VALSTRUCT &&
               strcmp(ValToObj(idxval)->typename, "Range") == 0) {
      AKSStruct *r = ValToObj(idxval);
      int64_t start = 0, end = 0;
      for (int i = 0; i < r->fieldcount; i++) {
        if (strcmp(r->fieldnames[i], "start") == 0)
          start = ValToInt(r->fieldvals[i]);
        else if (strcmp(r->fieldnames[i], "end") == 0)
          end = ValToInt(r->fieldvals[i]);
      }
      int64_t count = ValToStrPtr(arrval)->len;
      if (start < 0)
        start = 0;
      if (end < 0)
        end = 0;
      if (start > count)
        start = count;
      if (end > count)
        end = count;
      if (start > end)
        start = end;
      int length = (int)(end - start);
      char *sub = malloc(length + 1);
      memcpy(sub, ValToStrPtr(arrval)->data + start, length);
      sub[length] = '\0';
      AKSValue sliceval = ValStrLen(sub, length);
      free(sub);
      PUSH(sliceval);
    } else if (ValKind(arrval) == VALSTR && ValKind(idxval) == VALINT) {
      int64_t idx = ValToInt(idxval);
      int64_t count = ValToStrPtr(arrval)->len;
      int64_t orig_idx = idx;
      if (idx < 0) idx += count;
      if (idx < 0 || idx >= count) {
        char buf[128];
        snprintf(buf, sizeof(buf),
                 "String index out of bounds: index %lld, size %lld",
                 (long long)orig_idx, (long long)count);
        ValFree(&idxval);
        ValFree(&arrval);
        RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      char charstr[2] = {ValToStrPtr(arrval)->data[idx], '\0'};
      PUSH(ValStrLen(charstr, 1));
    } else if (ValKind(arrval) == VALSTRUCT &&
               strcmp(ValToObj(arrval)->typename, "Range") == 0 &&
               ValKind(idxval) == VALINT) {
      AKSStruct *r = ValToObj(arrval);
      int64_t start = 0, end = 0;
      for (int i = 0; i < r->fieldcount; i++) {
        if (strcmp(r->fieldnames[i], "start") == 0)
          start = ValToInt(r->fieldvals[i]);
        else if (strcmp(r->fieldnames[i], "end") == 0)
          end = ValToInt(r->fieldvals[i]);
      }
      int64_t i = ValToInt(idxval);
      int64_t count = end - start;
      if (!vm->no_bounds_check) {
        if (i < 0 || i >= count) {
          char buf[128];
          snprintf(buf, sizeof(buf),
                   "Range index out of bounds: index %lld, size %lld",
                   (long long)i, (long long)count);
          ValFree(&idxval);
          ValFree(&arrval);
          RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
          continue;
        }
      }
      PUSH(ValInt(start + i));
    } else if (ValKind(arrval) == VALSTRUCT && ValKind(idxval) == VALSTR) {
      AKSStruct *s = ValToObj(arrval);
      const char *fieldname = ValToStrPtr(idxval)->data;
      int found = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (s->fieldnames[i] == fieldname || strcmp(s->fieldnames[i], fieldname) == 0) {
          found = i;
          break;
        }
      }
      if (found >= 0) {
        PUSH(ValCopy(s->fieldvals[found]));
      } else {
        PUSH(ValNull());
      }
    } else {
      ValFree(&idxval);
      ValFree(&arrval);
      RaiseX(vm,
             "Index target not array/struct or index not integer/string/range",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&idxval);
    ValFree(&arrval);
    break;
  }

  case OPARRSET: {
    if (!vm->sanitize_address && !vm->sanitize_thread &&
        stacktop - task->stack >= 3) {
      AKSValue val = stacktop[-3];
      AKSValue arrval = stacktop[-2];
      AKSValue idxval = stacktop[-1];
      if (ValKind(arrval) == VALARR && ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
        int64_t idx = ValToIntUnchecked(idxval);
        AKSArray *a = ValToArr(arrval);
        if (idx >= 0 && idx < a->count) {
          ValFree(&a->items[idx]);
          a->items[idx] = val;
          stacktop -= 2;
          stacktop[-1] = ValCopy(val);
          break;
        }
      }
    }
    AKSValue idxval = POP();
    AKSValue arrval = POP();
    AKSValue val = POP();
    if (ValKind(arrval) == VALNULL) {
      ValFree(&idxval);
      ValFree(&arrval);
      ValFree(&val);
      RaiseX(vm,
             "NullPointerException: attempt to access element on null value",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (vm->sanitize_address && !AksSanCheckObjAsan(vm, arrval, "array write",
        (frame->fn && frame->fn->chunk.lines) ? frame->fn->chunk.lines[(int)(ip - 1 - frame->fn->chunk.code)] : 0)) {
      ValFree(&idxval);
      ValFree(&arrval);
      ValFree(&val);
      RaiseX(vm,
             "UseAfterFreeError: [AddressSanitizer] attempt to write freed/quarantined array",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValIsInvalidated(arrval)) {
      ValFree(&idxval);
      ValFree(&arrval);
      ValFree(&val);
      RaiseX(vm,
             "UseAfterFreeError: attempt to use an explicitly "
             "freed/invalidated object",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValKind(arrval) == VALTUPLE) {
      ValFree(&idxval);
      ValFree(&arrval);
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
            int off = (int)(ip - 1 - frame->fn->chunk.code);
            int ln = (frame->fn && frame->fn->chunk.lines && off >= 0 && off < frame->fn->chunk.count) ? frame->fn->chunk.lines[off] : 0;
            AksSanReportAsanError(vm, "heap-buffer-overflow", buf, ln);
          }
          ValFree(&idxval);
          ValFree(&arrval);
          ValFree(&val);
          RaiseX(vm, buf, &ip, &stacktop, &frame, &frameslots);
          continue;
        }
      }
      if (vm->sanitize_thread) {
        int off = (int)(ip - 1 - frame->fn->chunk.code);
        int ln = (frame->fn && frame->fn->chunk.lines && off >= 0 && off < frame->fn->chunk.count) ? frame->fn->chunk.lines[off] : 0;
        AksSanRecordAccess(vm, task, (uintptr_t)ValToArr(arrval), "array", 1, ln);
      }
      if (idx >= 0 && idx < ValToArr(arrval)->count) {
        ValFree(&ValToArr(arrval)->items[idx]);
        ValToArr(arrval)->items[idx] = val;
        PUSH(ValCopy(val));
      } else {
        PUSH(ValCopy(val));
        ValFree(&val);
      }
    } else if (ValKind(arrval) == VALSTRUCT && ValKind(idxval) == VALSTR) {
      AKSStruct *s = ValToObj(arrval);
      const char *fieldname = ValToStrPtr(idxval)->data;
      int found = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (s->fieldnames[i] == fieldname || strcmp(s->fieldnames[i], fieldname) == 0) {
          found = i;
          break;
        }
      }
      if (found >= 0) {
        ValFree(&s->fieldvals[found]);
        s->fieldvals[found] = val;
      } else {
        s->fieldcount++;
        s->fieldnames = realloc(s->fieldnames, s->fieldcount * sizeof(char *));
        s->fieldvals = realloc(s->fieldvals, s->fieldcount * sizeof(AKSValue));
        s->fieldnames[s->fieldcount - 1] = strdup(fieldname);
        s->fieldvals[s->fieldcount - 1] = val;
      }
      PUSH(ValCopy(val));
    } else {
      ValFree(&idxval);
      ValFree(&arrval);
      ValFree(&val);
      RaiseX(vm, "Index target not array/struct or index not integer/string",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    ValFree(&idxval);
    ValFree(&arrval);
    break;
  }

  case OPNEWSTRUCT: {
    uint16_t tid = READU16();
    int isstack = (tid & 0x8000) != 0;
    tid &= 0x7FFF;
    const char *typename = vm->strpool[tid];
    PUSH(isstack ? ValStructStack(task, typename) : ValStruct(typename));
    break;
  }

  case OPGETFIELD: {
    int ipoffset =
        (int)(ip - frame->fn->chunk.code) - 2; // points to start of operand
    uint16_t fid = READU16();
    const char *fieldname = vm->strpool[fid];
    AKSValue objval = POP();
    if (ValKind(objval) == VALNULL) {
      ValFree(&objval);
      RaiseX(vm, "NullPointerException: attempt to access member on null value",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (vm->sanitize_address && !AksSanCheckObjAsan(vm, objval, "field read",
        (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0)) {
      ValFree(&objval);
      RaiseX(vm,
             "UseAfterFreeError: [AddressSanitizer] attempt to read field on freed/quarantined struct",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValIsInvalidated(objval)) {
      ValFree(&objval);
      RaiseX(vm,
             "UseAfterFreeError: attempt to use an explicitly "
             "freed/invalidated object",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValKind(objval) != VALSTRUCT) {
      ValFree(&objval);
      RaiseX(vm, "Field target is not a struct", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    AKSStruct *s = ValToObj(objval);
    if (vm->sanitize_thread) {
      int ln = (frame->fn && frame->fn->chunk.lines && ipoffset >= 0 && ipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[ipoffset] : 0;
      AksSanRecordAccess(vm, task, (uintptr_t)s, "struct", 0, ln);
    }
    int found = -1;
    // inline field cache: try cached index first
    if (frame->fn->chunk.fieldcache && ipoffset >= 0) {
      int cached = frame->fn->chunk.fieldcache[ipoffset];
      if (cached >= 0 && cached < s->fieldcount &&
          (s->fieldnames[cached] == fieldname || strcmp(s->fieldnames[cached], fieldname) == 0)) {
        found = cached;
      }
    }
    if (found < 0) {
      for (int i = 0; i < s->fieldcount; i++) {
        if (s->fieldnames[i] == fieldname || strcmp(s->fieldnames[i], fieldname) == 0) {
          found = i;
          break;
        }
      }
      // update cache on hit
      if (found >= 0 && frame->fn->chunk.fieldcache && ipoffset >= 0) {
        frame->fn->chunk.fieldcache[ipoffset] = found;
      }
    }
    if (found >= 0) {
      AKSValue fieldval = s->fieldvals[found];
      if (ValKind(fieldval) == VALFN) {
        uint16_t fnid = ValToFn(fieldval);
        if (fnid < vm->fncount) {
          FnProto *fn = vm->fns[fnid];
          if (fn->paramcount > 0 && strcmp(fn->locals[0].name, "self") == 0) {
            PUSH(ValBoundmethod(objval, fieldname));
          } else {
            PUSH(ValCopy(fieldval));
          }
        } else {
          PUSH(ValCopy(fieldval));
        }
      } else {
        PUSH(ValCopy(fieldval));
      }
    } else {
      int is_swizzle = 0;
      int flen = (int)strlen(fieldname);
      if (flen >= 2 && flen <= 4) {
        AKSValue extracted[4];
        int all_ok = 1;
        for (int i = 0; i < flen; i++) {
          char ch = fieldname[i];
          const char *c1 = NULL;
          const char *c2 = NULL;
          const char *c3 = NULL;
          if (ch == 'x' || ch == 'r' || ch == 's') { c1 = "x"; c2 = "r"; c3 = "s"; }
          else if (ch == 'y' || ch == 'g' || ch == 't') { c1 = "y"; c2 = "g"; c3 = "t"; }
          else if (ch == 'z' || ch == 'b' || ch == 'p') { c1 = "z"; c2 = "b"; c3 = "p"; }
          else if (ch == 'w' || ch == 'a' || ch == 'q') { c1 = "w"; c2 = "a"; c3 = "q"; }
          else {
            for (int k = 0; k < i; k++) ValFree(&extracted[k]);
            all_ok = 0;
            break;
          }
          int found_coord = 0;
          for (int f = 0; f < s->fieldcount; f++) {
            if ((c1 && strcmp(s->fieldnames[f], c1) == 0) ||
                (c2 && strcmp(s->fieldnames[f], c2) == 0) ||
                (c3 && strcmp(s->fieldnames[f], c3) == 0)) {
              extracted[i] = ValCopy(s->fieldvals[f]);
              found_coord = 1;
              break;
            }
          }
          if (!found_coord) {
            for (int k = 0; k < i; k++) ValFree(&extracted[k]);
            all_ok = 0;
            break;
          }
        }
        if (all_ok) {
          const char *tname = (flen == 2) ? "Vec2" : ((flen == 3) ? "Vec3" : "Vec4");
          AKSValue swiz_val = ValStruct(tname);
          AKSStruct *swiz_s = ValToObj(swiz_val);
          const char *out_f[4] = {"x", "y", "z", "w"};
          swiz_s->fieldcount = flen;
          swiz_s->fieldnames = malloc(flen * sizeof(char *));
          swiz_s->fieldvals = malloc(flen * sizeof(AKSValue));
          for (int i = 0; i < flen; i++) {
            swiz_s->fieldnames[i] = strdup(out_f[i]);
            swiz_s->fieldvals[i] = extracted[i];
          }
          PUSH(swiz_val);
          is_swizzle = 1;
        }
      }
      if (!is_swizzle) {
        AKSValue vt_val;
        if (VMTryResolveVtableField(vm, objval, s, fieldname, &vt_val)) {
          PUSH(vt_val);
        } else {
          int has_type_method = 0;
          if (s->typename) {
            has_type_method = (VMFindTypeMethod(vm, s->typename, fieldname) != 65535);
          }
          if (has_type_method) {
            PUSH(ValBoundmethod(objval, fieldname));
          } else {
            int mmfound = -1;
            for (int i = 0; i < s->fieldcount; i++) {
              if (strcmp(s->fieldnames[i], "methodmissing") == 0) {
                mmfound = i;
                break;
              }
            }
            if (mmfound >= 0) {
              PUSH(ValBoundmethod(objval, fieldname));
            } else {
              PUSH(ValNull());
            }
          }
        }
      }
    }
    ValFree(&objval);
    break;
  }

  case OPSETFIELD: {
    int sfipoffset = (int)(ip - frame->fn->chunk.code) - 2;
    uint16_t fid = READU16();
    const char *fieldname = vm->strpool[fid];
    AKSValue objval = POP();
    AKSValue val = POP();
    if (ValKind(objval) == VALNULL) {
      ValFree(&objval);
      ValFree(&val);
      RaiseX(vm, "NullPointerException: attempt to access member on null value",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (vm->sanitize_address && !AksSanCheckObjAsan(vm, objval, "field write",
        (frame->fn && frame->fn->chunk.lines && sfipoffset >= 0 && sfipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[sfipoffset] : 0)) {
      ValFree(&objval);
      ValFree(&val);
      RaiseX(vm,
             "UseAfterFreeError: [AddressSanitizer] attempt to write field on freed/quarantined struct",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValIsInvalidated(objval)) {
      ValFree(&objval);
      ValFree(&val);
      RaiseX(vm,
             "UseAfterFreeError: attempt to use an explicitly "
             "freed/invalidated object",
             &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    if (ValKind(objval) != VALSTRUCT) {
      ValFree(&objval);
      ValFree(&val);
      RaiseX(vm, "Field target is not a struct", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    AKSStruct *s = ValToObj(objval);
    if (vm->sanitize_thread) {
      int ln = (frame->fn && frame->fn->chunk.lines && sfipoffset >= 0 && sfipoffset < frame->fn->chunk.count) ? frame->fn->chunk.lines[sfipoffset] : 0;
      AksSanRecordAccess(vm, task, (uintptr_t)s, "struct", 1, ln);
    }
    int found = -1;
    // inline field cache: try cached index first
    if (frame->fn->chunk.fieldcache && sfipoffset >= 0) {
      int cached = frame->fn->chunk.fieldcache[sfipoffset];
      if (cached >= 0 && cached < s->fieldcount &&
          (s->fieldnames[cached] == fieldname || strcmp(s->fieldnames[cached], fieldname) == 0)) {
        found = cached;
      }
    }
    if (found < 0) {
      for (int i = 0; i < s->fieldcount; i++) {
        if (s->fieldnames[i] == fieldname || strcmp(s->fieldnames[i], fieldname) == 0) {
          found = i;
          break;
        }
      }
      if (found >= 0 && frame->fn->chunk.fieldcache && sfipoffset >= 0) {
        frame->fn->chunk.fieldcache[sfipoffset] = found;
      }
    }
    if (found >= 0) {
      ValFree(&s->fieldvals[found]);
      s->fieldvals[found] = val;
    } else {
      s->fieldcount++;
      s->fieldnames = realloc(s->fieldnames, s->fieldcount * sizeof(char *));
      s->fieldvals = realloc(s->fieldvals, s->fieldcount * sizeof(AKSValue));
      s->fieldnames[s->fieldcount - 1] = strdup(fieldname);
      s->fieldvals[s->fieldcount - 1] = val;
    }
    PUSH(ValCopy(val));
    ValFree(&objval);
    break;
  }

  case OPINC: {
    if (stacktop > frameslots && ValKind(*(stacktop - 1)) == VALINT) {
      int64_t v = ValToIntUnchecked(*(stacktop - 1));
      if (v < INT64_MAX) {
        *(stacktop - 1) = ValInt(v + 1);
        break;
      }
    }
    AKSValue val = POP();
    if (ValKind(val) == VALINT) {
      int64_t res;
      if (ChkAddOvf(ValToInt(val), 1, &res)) {
        if (gStrictOvf) {
          ValFree(&val);
          RaiseX(vm, "IntegerOverflowException: increment overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat((double)ValToInt(val) + 1.0));
        }
      } else {
        PUSH(ValInt(res));
      }
    } else if (ValKind(val) == VALFLOAT) {
      PUSH(ValFloat(ValToFloat(val) + 1.0));
    } else {
      ValFree(&val);
      RaiseX(vm, "cannot increment non-numeric value", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    ValFree(&val);
    break;
  }

  case OPDEC: {
    if (stacktop > frameslots && ValKind(*(stacktop - 1)) == VALINT) {
      int64_t v = ValToIntUnchecked(*(stacktop - 1));
      if (v > INT64_MIN) {
        *(stacktop - 1) = ValInt(v - 1);
        break;
      }
    }
    AKSValue val = POP();
    if (ValKind(val) == VALINT) {
      int64_t res;
      if (ChkSubOvf(ValToInt(val), 1, &res)) {
        if (gStrictOvf) {
          ValFree(&val);
          RaiseX(vm, "IntegerOverflowException: decrement overflow", &ip,
                 &stacktop, &frame, &frameslots);
          continue;
        } else {
          PUSH(ValFloat((double)ValToInt(val) - 1.0));
        }
      } else {
        PUSH(ValInt(res));
      }
    } else if (ValKind(val) == VALFLOAT) {
      PUSH(ValFloat(ValToFloat(val) - 1.0));
    } else {
      ValFree(&val);
      RaiseX(vm, "cannot decrement non-numeric value", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    ValFree(&val);
    break;
  }

  case OPTRYPUSH: {
    int32_t offset = READI32();
    if (task->tryhandlercount >= 256) {
      fprintf(stderr, "Runtime error: too many nested try-catch blocks\n");
      return 0;
    }
    task->tryhandlers[task->tryhandlercount].frameindex = task->framecount;
    task->tryhandlers[task->tryhandlercount].stacktopbase =
        (int)(stacktop - task->stack);
    task->tryhandlers[task->tryhandlercount].catchip = ip + offset;
    task->tryhandlercount++;
    break;
  }

  case OPTRYPOP: {
    if (task->tryhandlercount > 0) {
      task->tryhandlercount--;
    }
    break;
  }

  case OPTHROW: {
    AKSValue err = POP();
    VMRaiseExceptionValue(vm, task, err, &ip, &stacktop, &frame, &frameslots);
    ValFree(&err);
    continue;
  }

  case OPCOALESCE: {
    int32_t offset = READI32();
    AKSValue val = PEEK();
    if (ValKind(val) != VALNULL) {
      uint8_t *targetip = ip + offset;
      uint8_t *codestart = frame->fn->chunk.code;
      uint8_t *codeend = codestart + frame->fn->chunk.count;
      if (targetip < codestart || targetip >= codeend) {
        RaiseX(vm, "CFIError: Jump target out of function bounds", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      ip += offset;
    } else {
      --stacktop;
    }
    break;
  }

  case OPJUMPIFNULL: {
    int32_t offset = READI32();
    AKSValue val = PEEK();
    if (ValKind(val) == VALNULL) {
      uint8_t *targetip = ip + offset;
      uint8_t *codestart = frame->fn->chunk.code;
      uint8_t *codeend = codestart + frame->fn->chunk.count;
      if (targetip < codestart || targetip >= codeend) {
        RaiseX(vm, "CFIError: Jump target out of function bounds", &ip,
               &stacktop, &frame, &frameslots);
        continue;
      }
      ip += offset;
    }
    break;
  }

  case OPRANGE: {
    AKSValue endval = POP();
    AKSValue startval = POP();
    if (ValKind(startval) != VALINT || ValKind(endval) != VALINT) {
      ValFree(&startval);
      ValFree(&endval);
      RaiseX(vm, "Range bounds must be integers", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    int64_t start = ValToInt(startval);
    int64_t end = ValToInt(endval);

    AKSValue rangeval = ValStruct("Range");
    AKSStruct *s = ValToObj(rangeval);
    s->fieldcount = 2;
    s->fieldnames = malloc(2 * sizeof(char *));
    s->fieldvals = malloc(2 * sizeof(AKSValue));
    s->fieldnames[0] = strdup("start");
    s->fieldvals[0] = ValInt(start);
    s->fieldnames[1] = strdup("end");
    s->fieldvals[1] = ValInt(end);

    ValFree(&startval);
    ValFree(&endval);
    PUSH(rangeval);
    break;
  }

  case OPPRINTREPL: {
    AKSValue val = PEEK();
    if (ValKind(val) != VALNULL) {
      if (ValKind(val) == VALSTR) {
        printf("\033[32m\"%s\"\033[0m\n", ValToStrPtr(val)->data);
      } else if (ValKind(val) == VALINT) {
        printf("\033[36m%lld\033[0m\n", (long long)ValToInt(val));
      } else if (ValKind(val) == VALFLOAT) {
        printf("\033[36m%g\033[0m\n", ValToFloat(val));
      } else if (ValKind(val) == VALBOOL) {
        printf("\033[33m%s\033[0m\n", ValToBool(val) ? "true" : "false");
      } else if (ValKind(val) == VALARR) {
        printf("\033[35m");
        ValPrint(val);
        printf("\033[0m\n");
      } else if (ValKind(val) == VALSTRUCT) {
        printf("\033[34m");
        ValPrint(val);
        printf("\033[0m\n");
      } else {
        ValPrintln(val);
      }
    }
    AKSValue popped = POP();
    ValFree(&popped);
    break;
  }

  case OPSPAWN: {
    uint16_t fnid = READU16();
    uint8_t argc = READBYTE();
    FnProto *callee = NULL;
    if (fnid == 65535) {
      AKSValue calleeval = POP();
      if (ValKind(calleeval) != VALFN) {
        ValFree(&calleeval);
        RaiseX(vm, "Callee is not a function", &ip, &stacktop, &frame,
               &frameslots);
        continue;
      }
      callee = vm->fns[ValToFn(calleeval)];
    } else {
      callee = vm->fns[fnid];
    }
    AKSValue args[32];
    for (int i = argc - 1; i >= 0; i--) {
      args[i] = POP();
    }
    VMTask *spawned = TaskNew(vm, callee, 0);
    for (int i = 0; i < argc && i < callee->paramcount; i++) {
      ValFree(&spawned->stack[i]);
      spawned->stack[i] = args[i];
    }
    if (vm->sanitize_thread) AksSanOnSpawn(vm, task, spawned);
    int targetworker = rand() % vm->workercount;
    WorkerPushTail(&vm->workers[targetworker], spawned);
    PUSH(ValTask(spawned));
    break;
  }
  case OPSELECT: {
    uint16_t count = READU16();
    uint8_t has_default = READBYTE();
    if (count > 32) {
      fprintf(stderr, "Runtime error: select statement exceeds maximum operations (32)\n");
      return 0;
    }
    uint8_t *jumps_base = ip;
    if (task->select_woken_index >= 0) {
      int chosen = task->select_woken_index;
      task->select_woken_index = -1;
      task->select_woken_index = -1;
      task->is_in_select = 0;

      // Clean up registration on all channels
      VMLockSelectChannels(task);
      for (int i = 0; i < count; i++) {
        VMChannel *c = task->select_ops[i].chan;
        if (task->select_ops[i].is_send) {
          for (int k = 0; k < c->writercount; k++) {
            if (c->blockedwriters[k] == task) {
              for (int m = k; m < c->writercount - 1; m++) {
                c->blockedwriters[m] = c->blockedwriters[m + 1];
              }
              c->writercount--;
              break;
            }
          }
        } else {
          for (int k = 0; k < c->readercount; k++) {
            if (c->blockedreaders[k] == task) {
              for (int m = k; m < c->readercount - 1; m++) {
                c->blockedreaders[m] = c->blockedreaders[m + 1];
              }
              c->readercount--;
              break;
            }
          }
        }
      }
      VMUnlockSelectChannels(task);

      int base_stack_idx = (int)(stacktop - task->stack) - 3 * count;
      AKSValue chosen_chanval = task->stack[base_stack_idx + chosen * 3];
      AKSValue chosen_sendval = task->stack[base_stack_idx + chosen * 3 + 1];
      AKSValue chosen_is_sendval = task->stack[base_stack_idx + chosen * 3 + 2];

      VMChannel *c = ValToChan(chosen_chanval);
      int is_send = (int)ValToInt(chosen_is_sendval);

      AKSValue result_val = ValNull();
      if (is_send) {
        MutexLockNative(c->lock);
        if (c->isclosed) {
          MutexUnlockNative(c->lock);
          RaiseX(vm, "send on closed channel", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        c->buffer[(c->head + c->count) % c->capacity] = ValCopy(chosen_sendval);
        c->count++;
        if (c->readercount > 0) {
          VMTask *reader = c->blockedreaders[0];
          for (int k = 0; k < c->readercount - 1; k++) {
            c->blockedreaders[k] = c->blockedreaders[k + 1];
          }
          c->readercount--;
          WakeBlockedTaskOnChannel(vm, reader, c);
        }
        MutexUnlockNative(c->lock);
        result_val = ValNull();
      } else {
        MutexLockNative(c->lock);
        if (c->count > 0) {
          result_val = c->buffer[c->head];
          c->head = (c->head + 1) % c->capacity;
          c->count--;
          if (c->writercount > 0) {
            VMTask *writer = c->blockedwriters[0];
            for (int k = 0; k < c->writercount - 1; k++) {
              c->blockedwriters[k] = c->blockedwriters[k + 1];
            }
            c->writercount--;
            WakeBlockedTaskOnChannel(vm, writer, c);
          }
        } else if (c->isclosed) {
          result_val = ValNull();
        }
        MutexUnlockNative(c->lock);
      }

      for (int k = 0; k < count * 3; k++) {
        AKSValue val = POP();
        ValFree(&val);
      }

      PUSH(result_val);

      uint8_t *jump_base = jumps_base + chosen * 2;
      int16_t offset = (int16_t)((jump_base[0] << 8) | jump_base[1]);
      ip = jump_base + 2 + offset;
      break;
    }

    task->select_op_count = count;
    int base_stack_idx = (int)(stacktop - task->stack) - 3 * count;
    for (int i = 0; i < count; i++) {
      task->select_ops[i].chan = ValToChan(task->stack[base_stack_idx + i * 3]);
      task->select_ops[i].send_val = task->stack[base_stack_idx + i * 3 + 1];
      task->select_ops[i].is_send =
          (int)ValToInt(task->stack[base_stack_idx + i * 3 + 2]);
    }

    VMLockSelectChannels(task);

    int chosen_ready = -1;
    for (int i = 0; i < count; i++) {
      VMChannel *c = task->select_ops[i].chan;
      if (task->select_ops[i].is_send) {
        if (c->isclosed || c->count < c->capacity) {
          chosen_ready = i;
          break;
        }
      } else {
        if (c->count > 0 || c->isclosed) {
          chosen_ready = i;
          break;
        }
      }
    }

    if (chosen_ready >= 0) {
      VMChannel *c = task->select_ops[chosen_ready].chan;
      int is_send = task->select_ops[chosen_ready].is_send;
      AKSValue sendval = task->select_ops[chosen_ready].send_val;

      AKSValue result_val = ValNull();
      if (is_send) {
        if (c->isclosed) {
          VMUnlockSelectChannels(task);
          RaiseX(vm, "send on closed channel", &ip, &stacktop, &frame,
                 &frameslots);
          continue;
        }
        c->buffer[(c->head + c->count) % c->capacity] = ValCopy(sendval);
        c->count++;
        if (c->readercount > 0) {
          VMTask *reader = c->blockedreaders[0];
          for (int k = 0; k < c->readercount - 1; k++) {
            c->blockedreaders[k] = c->blockedreaders[k + 1];
          }
          c->readercount--;
          WakeBlockedTaskOnChannel(vm, reader, c);
        }
        result_val = ValNull();
      } else {
        if (c->count > 0) {
          result_val = c->buffer[c->head];
          c->head = (c->head + 1) % c->capacity;
          c->count--;
          if (c->writercount > 0) {
            VMTask *writer = c->blockedwriters[0];
            for (int k = 0; k < c->writercount - 1; k++) {
              c->blockedwriters[k] = c->blockedwriters[k + 1];
            }
            c->writercount--;
            WakeBlockedTaskOnChannel(vm, writer, c);
          }
        } else if (c->isclosed) {
          result_val = ValNull();
        }
      }

      VMUnlockSelectChannels(task);

      for (int k = 0; k < count * 3; k++) {
        AKSValue val = POP();
        ValFree(&val);
      }

      PUSH(result_val);

      uint8_t *jump_base = jumps_base + chosen_ready * 2;
      int16_t offset = (int16_t)((jump_base[0] << 8) | jump_base[1]);
      ip = jump_base + 2 + offset;
      break;
    }

    if (has_default) {
      VMUnlockSelectChannels(task);

      for (int k = 0; k < count * 3; k++) {
        AKSValue val = POP();
        ValFree(&val);
      }

      PUSH(ValNull());

      uint8_t *jump_base = jumps_base + count * 2;
      int16_t offset = (int16_t)((jump_base[0] << 8) | jump_base[1]);
      ip = jump_base + 2 + offset;
      break;
    }

    task->is_in_select = 1;
    task->select_woken_index = -1;
    for (int i = 0; i < count; i++) {
      VMChannel *c = task->select_ops[i].chan;
      if (task->select_ops[i].is_send) {
        if (c->writercount < 256) {
          c->blockedwriters[c->writercount++] = task;
        }
      } else {
        if (c->readercount < 256) {
          c->blockedreaders[c->readercount++] = task;
        }
      }
    }

    VMUnlockSelectChannels(task);

    frame->ip = ip - 4;
    task->stacktop = (int)(stacktop - task->stack);
    task->state = 2; // Blocked
    task->blockedon = task->select_ops[0].chan;
    task->blockedontype = 5;
    return 2;
  }
  case OPAWAIT: {
    AKSValue timeoutval = POP();
    AKSValue taskval = POP();
    if (ValKind(taskval) != VALTASK) {
      ValFree(&timeoutval);
      ValFree(&taskval);
      RaiseX(vm, "await operand is not a task", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }
    VMTask *target = ValToTask(taskval);

    if (task->timedout) {
      task->timedout = 0;
      MutexLockNative(vm->globallock);
      for (int i = 0; i < target->awaitercount; i++) {
        if (target->awaiters[i] == task) {
          for (int j = i; j < target->awaitercount - 1; j++) {
            target->awaiters[j] = target->awaiters[j + 1];
          }
          target->awaitercount--;
          break;
        }
      }
      MutexUnlockNative(vm->globallock);
      VMRemoveTimer(vm, task);
      ValFree(&taskval);
      ValFree(&timeoutval);
      RaiseX(vm, "TimeoutError: await timed out", &ip, &stacktop, &frame,
             &frameslots);
      continue;
    }

    MutexLockNative(vm->globallock);
    if (target->state == 3) {
      if (target->haserror) {
        const char *errmsg = "Unknown task error";
        if (ValKind(target->result) == VALSTR) {
          errmsg = ValToStrPtr(target->result)->data;
        }
        MutexUnlockNative(vm->globallock);
        VMRemoveTimer(vm, task);
        ValFree(&taskval);
        ValFree(&timeoutval);
        RaiseX(vm, errmsg, &ip, &stacktop, &frame, &frameslots);
        continue;
      }
      PUSH(ValCopy(target->result));
      if (vm->sanitize_thread) AksSanOnAwait(vm, task, target);
      MutexUnlockNative(vm->globallock);
      VMRemoveTimer(vm, task);
      ValFree(&taskval);
      ValFree(&timeoutval);
      break;
    } else {
      if (target->awaitercount >= target->awaitercap) {
        target->awaitercap =
            target->awaitercap == 0 ? 4 : target->awaitercap * 2;
        target->awaiters =
            realloc(target->awaiters, target->awaitercap * sizeof(VMTask *));
      }
      int found = 0;
      for (int i = 0; i < target->awaitercount; i++) {
        if (target->awaiters[i] == task) {
          found = 1;
          break;
        }
      }
      if (!found) {
        target->awaiters[target->awaitercount++] = task;
      }
      MutexUnlockNative(vm->globallock);

      uint64_t t_ms = 0;
      int has_timeout = 0;
      if (ValKind(timeoutval) == VALINT) {
        t_ms = (uint64_t)ValToInt(timeoutval);
        has_timeout = 1;
      } else if (ValKind(timeoutval) == VALFLOAT) {
        t_ms = (uint64_t)ValToFloat(timeoutval);
        has_timeout = 1;
      }
      if (has_timeout) {
        VMAddTimer(vm, task, t_ms);
      }

      PUSH(taskval);
      PUSH(timeoutval);
      frame->ip = ip - 1; // Keep ip at opawait
      task->stacktop = (int)(stacktop - task->stack);
      task->state = 2; // Blocked
      task->blockedon = target;
      task->blockedontype = 4;
      return 2; // blocked
    }
  }
  case OPASM: {
    uint16_t strid = READU16();
    const char *asm_code = (strid < (uint16_t)vm->strcount && vm->strpool[strid]) ? vm->strpool[strid] : "";
    (void)asm_code;
    PUSH(ValInt(0));
    break;
  }
  case OP_STATIC_RELEASE: {
    if (stacktop > frameslots) {
      stacktop--;
      if (ValKind(*stacktop) >= VALSTR) {
        ValFree(stacktop);
      }
    }
    vm->static_rc_eliminated++;
    break;
  }
  case OPISERR: {
    AKSValue v = POP();
    int is_err = 0;
    if (ValKind(v) == VALNULL) {
      is_err = 1;
    } else if (ValKind(v) == VALSTRUCT) {
      AKSStruct *st = ValToObj(v);
      for (int i = 0; i < st->fieldcount; i++) {
        if (strcmp(st->fieldnames[i], "$tag") == 0) {
          if (ValKind(st->fieldvals[i]) == VALSTR) {
            AKSString *str = ValToStrPtr(st->fieldvals[i]);
            if (str && str->data &&
                (strcmp(str->data, "Result.Err") == 0 ||
                 strcmp(str->data, "Option.None") == 0)) {
              is_err = 1;
            }
          }
          break;
        }
      }
    }
    ValFree(&v);
    PUSH(ValBool(is_err));
    break;
  }
  case OPUNWRAP: {
    AKSValue v = POP();
    if (ValKind(v) == VALSTRUCT) {
      AKSStruct *st = ValToObj(v);
      int is_wrapped = 0;
      for (int i = 0; i < st->fieldcount; i++) {
        if (strcmp(st->fieldnames[i], "$tag") == 0) {
          if (ValKind(st->fieldvals[i]) == VALSTR) {
            AKSString *str = ValToStrPtr(st->fieldvals[i]);
            if (str && str->data &&
                (strcmp(str->data, "Result.Ok") == 0 ||
                 strcmp(str->data, "Option.Some") == 0)) {
              is_wrapped = 1;
            }
          }
          break;
        }
      }
      if (is_wrapped) {
        for (int i = 0; i < st->fieldcount; i++) {
          if (strcmp(st->fieldnames[i], "field0") == 0) {
            AKSValue inner = ValCopy(st->fieldvals[i]);
            ValFree(&v);
            PUSH(inner);
            is_wrapped = 2;
            break;
          }
        }
      }
      if (is_wrapped != 2) {
        PUSH(v);
      }
    } else {
      PUSH(v);
    }
    break;
  }
  case OP_EFFECT_PUSH: {
    AKSValue hmap = POP();
    if (task->effect_handler_count < 32) {
      int idx = task->effect_handler_count++;
      task->effect_handlers[idx] = hmap;
      task->effect_handler_frames[idx] = task->framecount;
      task->effect_handler_mask &= ~(1u << idx);
    } else {
      ValFree(&hmap);
    }
    break;
  }
  case OP_EFFECT_POP: {
    if (task->effect_handler_count > 0) {
      int idx = --task->effect_handler_count;
      task->effect_handler_mask &= ~(1u << idx);
      ValFree(&task->effect_handlers[idx]);
    }
    break;
  }
  case OP_EFFECT_RESUME: {
    if (task->cont_depth > 0) {
      task->cont_stack[task->cont_depth - 1].resumed = 1;
    }
    break;
  }
  case OP_EFFECT_PERFORM: {
    uint16_t strid = READU16();
    uint8_t argc = READBYTE();
    const char *opname = (strid < (uint16_t)vm->strcount && vm->strpool[strid]) ? vm->strpool[strid] : "";
    const char *bare_op = strrchr(opname, '.');
    bare_op = bare_op ? (bare_op + 1) : opname;

    AKSValue handler_fn = ValNull();
    int found_depth = -1;
    for (int h = task->effect_handler_count - 1; h >= 0; h--) {
      if (task->effect_handler_mask & (1u << h)) continue;
      AKSValue hm = task->effect_handlers[h];
      if (ValKind(hm) == VALSTRUCT && ValToObj(hm)) {
        AKSStruct *st = ValToObj(hm);
        for (int f = 0; f < st->fieldcount; f++) {
          if (st->fieldnames[f] &&
              (strcmp(st->fieldnames[f], opname) == 0 || strcmp(st->fieldnames[f], bare_op) == 0)) {
            handler_fn = st->fieldvals[f];
            found_depth = h;
            break;
          }
        }
      }
      if (found_depth >= 0) break;
    }
    if (found_depth < 0 || ValKind(handler_fn) != VALFN) {
      RaiseX(vm, "Unhandled algebraic effect operation", &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    int hfnid = ValToFn(handler_fn);
    if (hfnid < 0 || hfnid >= vm->fncount || !vm->fns[hfnid]) {
      RaiseX(vm, "Invalid effect handler function", &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    FnProto *hproto = vm->fns[hfnid];
    if (task->framecount >= MAXFRAMES) {
      RaiseX(vm, "StackOverflowError: too many effect frames", &ip, &stacktop, &frame, &frameslots);
      continue;
    }
    AKSValue *canarypos = stacktop - argc;
    for (AKSValue *p = stacktop; p > canarypos; p--) {
      *p = *(p - 1);
    }
    *canarypos = ValInt(vm->stackcanary);
    stacktop++;

    frame->ip = ip;
    FRAME_GROW();
    CallFrame *newframe = &task->frames[task->framecount++];
    VM_ENTER_FRAME();
    if (task->cont_depth < 32) {
      uint32_t mask_range = 0;
      for (int m = found_depth; m < task->effect_handler_count && m < 32; m++) {
        mask_range |= (1u << m);
      }
      task->cont_stack[task->cont_depth].framecount = task->framecount;
      task->cont_stack[task->cont_depth].stacktop = (int)(canarypos - task->stack);
      task->cont_stack[task->cont_depth].handler_depth = task->effect_handler_count;
      task->cont_stack[task->cont_depth].saved_mask = task->effect_handler_mask;
      task->cont_stack[task->cont_depth].resumed = 0;
      task->cont_stack[task->cont_depth].resume_val = ValNull();
      task->cont_depth++;
      task->effect_handler_mask |= mask_range;
    }

    newframe->fn = hproto;
    newframe->ip = hproto->chunk.code;
    newframe->slotsbase = (int)(stacktop - task->stack) - argc;
    newframe->argc = argc;
    int maxreg = hproto->maxregisters > argc ? hproto->maxregisters : argc;
    STACK_GROW(newframe->slotsbase + maxreg + 1);
    for (int i = argc; i < maxreg; i++) {
      task->stack[newframe->slotsbase + i] = ValNull();
    }
    stacktop = task->stack + newframe->slotsbase + maxreg;
    frame = newframe;
    ip = frame->ip;
    frameslots = task->stack + frame->slotsbase;
    break;
  }
  default:
    fprintf(stderr,
            "Runtime error: unknown opcode: %d at PC: %d inside function: %s\n",
            op, (int)(ip - 1 - frame->fn->chunk.code), frame->fn->name);
    task->state = 3; // terminated/Completed (with error)
    task->result = ValNull();
    task->stacktop = (int)(stacktop - task->stack);
    frame->ip = ip;
    return 1;
  }
}
return 0;
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#if defined(_MSC_VER)
#pragma optimize("", on)
#elif defined(__clang__)
#pragma clang optimize on
#elif defined(__GNUC__)
#pragma GCC optimize("O2")
#endif
#undef RaiseX
#undef ExecuteStdlib
#undef DispatchStdlib
#undef FRAME_GROW
#undef STACK_GROW
void StructSetFieldNative(AKSStruct *s, const char *fieldname,
                                 AKSValue val) {
  int found = -1;
  for (int i = 0; i < s->fieldcount; i++) {
    if (strcmp(s->fieldnames[i], fieldname) == 0) {
      found = i;
      break;
    }
  }
  if (found >= 0) {
    ValFree(&s->fieldvals[found]);
    s->fieldvals[found] = ValCopy(val);
  } else {
    s->fieldcount++;
    s->fieldnames = realloc(s->fieldnames, s->fieldcount * sizeof(char *));
    s->fieldvals = realloc(s->fieldvals, s->fieldcount * sizeof(AKSValue));
    s->fieldnames[s->fieldcount - 1] = strdup(fieldname);
    s->fieldvals[s->fieldcount - 1] = ValCopy(val);
  }
}

void TriggerPanic(VM *vm, VMTask *task, const char *msg,
                         uint8_t **ipptr) {
  if (vm->panic_hook != 0 && vm->panic_hook != ValNull()) {
    AKSValue backtrace_arr = ValArr(task->framecount);
    ValToArr(backtrace_arr)->count = task->framecount;
    for (int i = 0; i < task->framecount; i++) {
      CallFrame *f = &task->frames[i];
      AKSValue frame_info = ValStruct("CallFrame");
      StructSetFieldNative(ValToObj(frame_info), "function",
                           ValStr(f->fn->name));
      StructSetFieldNative(ValToObj(frame_info), "file",
                           ValStr(f->fn->file_name));
      int offset = (ipptr && *ipptr && i == task->framecount - 1)
                       ? (int)(*ipptr - f->fn->chunk.code)
                       : (int)(f->ip - f->fn->chunk.code);
      int line =
          (f->fn->chunk.lines && offset >= 0 && offset < f->fn->chunk.count)
              ? f->fn->chunk.lines[offset]
              : 0;
      StructSetFieldNative(ValToObj(frame_info), "line", ValInt(line));
      ValToArr(backtrace_arr)->items[i] = frame_info;
    }

    AKSValue panic_info = ValStruct("Panic");
    StructSetFieldNative(ValToObj(panic_info), "message", ValStr(msg));
    StructSetFieldNative(ValToObj(panic_info), "backtrace", backtrace_arr);

    if (ValKind(vm->panic_hook) == VALFN) {
      int fnid = ValToFn(vm->panic_hook);
      if (fnid < vm->fncount) {
        FnProto *hook_fn = vm->fns[fnid];
        VMTask *hook_task = TaskNew(vm, hook_fn, 0);
        hook_task->stack[0] = ValCopy(panic_info);
        hook_task->frames[0].argc = 1;
        hook_task->stacktop =
            hook_fn->maxregisters > 1 ? hook_fn->maxregisters : 1;

        while (hook_task->state != 3 && !vm->shouldterminate) {
          int res = RunTaskSlice(vm, hook_task, 100);
          if (res == 2) {
            SleepMs(1);
          }
        }
        TaskReLease(vm, hook_task);
      }
    }
    ValFree(&panic_info);
  }

  fprintf(stderr, "Panic: %s\n", msg);
  fprintf(stderr, "--- PANIC BACKTRACE ---\n");
  for (int i = task->framecount - 1; i >= 0; i--) {
    CallFrame *f = &task->frames[i];
    int offset = (ipptr && *ipptr && i == task->framecount - 1)
                     ? (int)(*ipptr - f->fn->chunk.code)
                     : (int)(f->ip - f->fn->chunk.code);
    int line =
        (f->fn->chunk.lines && offset >= 0 && offset < f->fn->chunk.count)
            ? f->fn->chunk.lines[offset]
            : 0;
    fprintf(stderr, "  at %s (%s:%d)\n", f->fn->name,
            f->fn->file_name[0] ? f->fn->file_name : "<unknown>", line);
  }
  fflush(stderr);
  exit(101);
}

void VMRaiseExceptionValue(VM *vm, VMTask *task, AKSValue exception_val,
                                uint8_t **ipptr, AKSValue **stacktopptr,
                                CallFrame **frameptr,
                                AKSValue **frameslotsptr) {
  if (task->tryhandlercount > 0) {
    task->tryhandlercount--;
    int targetframeidx = task->tryhandlers[task->tryhandlercount].frameindex;
    int targetstackbase = task->tryhandlers[task->tryhandlercount].stacktopbase;
    uint8_t *catchip = task->tryhandlers[task->tryhandlercount].catchip;
    while (task->framecount > targetframeidx) {
      CallFrame *f = &task->frames[task->framecount - 1];
      AKSValue *base = task->stack + f->slotsbase;
      while (*stacktopptr > base) {
        AKSValue val = *--(*stacktopptr);
        ValFree(&val);
      }
      VMRestoreEffectContOnFramePop(task);
      task->framecount--;
    }
    AKSValue *targettop = task->stack + targetstackbase;
    while (*stacktopptr > targettop) {
      AKSValue val = *--(*stacktopptr);
      ValFree(&val);
    }
    *frameptr = &task->frames[task->framecount - 1];
    *ipptr = catchip;
    *frameslotsptr = task->stack + (*frameptr)->slotsbase;
    *(*stacktopptr)++ = ValCopy(exception_val);
  } else {
    const char *msg = "Uncaught exception";
    char temp_msg[512];
    AKSValue str_val = ValToStr(exception_val);
    if (ValKind(str_val) == VALSTR) {
      strncpy(temp_msg, ValToStrPtr(str_val)->data, sizeof(temp_msg) - 1);
      temp_msg[sizeof(temp_msg) - 1] = '\0';
      msg = temp_msg;
    }
    ValFree(&str_val);

    if (gTestMode) {
      task->haserror = 1;
      task->result = ValCopy(exception_val);
      task->state = 3;
      return;
    }
    task->haserror = 1;
    // Generate core dump
    FILE *dump = fopen("akscoredump.json", "w");
    if (dump) {
      fprintf(dump,
              "{\n  \"error\": \"%s\",\n  \"task\": \"%p\",\n  \"frames\": [\n",
              msg, (void *)task);
      for (int i = 0; i < task->framecount; i++) {
        CallFrame *f = &task->frames[i];
        int offset = (ipptr && *ipptr && i == task->framecount - 1)
                         ? (int)(*ipptr - f->fn->chunk.code)
                         : (int)(f->ip - f->fn->chunk.code);
        int line =
            (f->fn->chunk.lines && offset >= 0 && offset < f->fn->chunk.count)
                ? f->fn->chunk.lines[offset]
                : 0;
        fprintf(dump, "    { \"function\": \"%s\", \"line\": %d }%s\n",
                f->fn->name, line, (i == task->framecount - 1) ? "" : ",");
      }
      fprintf(dump, "  ]\n}\n");
      fclose(dump);
    }
    fprintf(stderr, "Unhandled exception in %s(): %s\n",
            task->frames[task->framecount - 1].fn->name, msg);
    for (int i = task->framecount - 1; i >= 0; i--) {
      CallFrame *f = &task->frames[i];
      int offset = (ipptr && *ipptr && i == task->framecount - 1)
                       ? (int)(*ipptr - f->fn->chunk.code)
                       : (int)(f->ip - f->fn->chunk.code);
      int line = 0;
      if (f->fn->chunk.lines && offset >= 0 && offset < f->fn->chunk.count) {
        line = f->fn->chunk.lines[offset];
      }
      fprintf(stderr, "  at %s() (line %d)\n", f->fn->name, line);
    }
    if (task == vm->maintask &&
        strncmp(task->frames[0].fn->name, "axseval", 7) != 0) {
      vm->shouldterminate = 1;
    } else {
      task->result = ValCopy(exception_val);
    }
    task->stacktop = (int)(*stacktopptr - task->stack);
    task->state = 3;
  }
}

void VMRaiseEx(VM *vm, VMTask *task, const char *msg, uint8_t **ipptr,
                    AKSValue **stacktopptr, CallFrame **frameptr,
                    AKSValue **frameslotsptr) {
  AKSValue exception_val = ValStr(msg);
  VMRaiseExceptionValue(vm, task, exception_val, ipptr, stacktopptr, frameptr,
                      frameslotsptr);
  ValFree(&exception_val);
}

int VMRepl(VM *vm, int startipoffset) {
  if (vm->fncount == 0) {
    fprintf(stderr, "Runtime error: no functions loaded in VM\n");
    return 0;
  }
  VMTask *repltask = TaskNew(vm, vm->fns[0], startipoffset);
  WorkerPushTail(&vm->workers[0], repltask);
  while (repltask->state != 3 && !vm->shouldterminate) {
    SleepMs(1);
  }
  int success = (repltask->state == 3 && !vm->shouldterminate);
  MutexLockNative(vm->globallock);
  for (int i = 0; i < vm->alltaskscount; i++) {
    if (vm->alltasks[i] == repltask) {
      for (int j = i; j < vm->alltaskscount - 1; j++) {
        vm->alltasks[j] = vm->alltasks[j + 1];
      }
      vm->alltaskscount--;
      break;
    }
  }
  MutexUnlockNative(vm->globallock);
  TaskFree(repltask);
  return success;
}

static void VMLoadPGOProfile(VM *vm) {
  if (!vm->pgouse)
    return;
  FILE *pf = fopen(vm->pgouse, "r");
  if (!pf)
    return;
  char line[128];
  while (fgets(line, sizeof(line), pf)) {
    char type[16];
    int fnid = 0;
    int offset = 0;
    int count = 0;
    if (sscanf(line, "%s %d %d %d", type, &fnid, &offset, &count) == 4) {
      if (strcmp(type, "loop") == 0) {
        if (fnid >= 0 && fnid < vm->fncount && vm->fns[fnid]) {
          FnProto *fn = vm->fns[fnid];
          if (fn->chunk.loopcounters && offset >= 0 &&
              offset < fn->chunk.count) {
            fn->chunk.loopcounters[offset] = count;
          }
        }
      } else if (strcmp(type, "call") == 0) {
        if (fnid >= 0 && fnid < 4096) {
          vm->fncallcounts[fnid] = count;
          if (count >= 50 && fnid < vm->fncount && vm->fns[fnid] &&
              vm->jitmode > 0) {
            VMTriggerMethodJIT(vm, NULL, vm->fns[fnid]);
          }
        }
      }
    }
  }
  fclose(pf);
}

VM *GActiveVm = NULL;
int gTestMode = 0;
int gCoverageEnabled = 0;
int gSanitizeAddress = 0;
int gSanitizeThread = 0;
char gStdlibErrorMessage[2048] = {0};

int VMRun(VM *vm) {
  if (vm->fncount == 0) {
    fprintf(stderr, "Runtime error: no functions loaded in VM\n");
    return 0;
  }
  GActiveVm = vm;
  VMLoadPGOProfile(vm);
  vm->maintask = TaskNew(vm, vm->fns[0], 0);
  WorkerPushTail(&vm->workers[0], vm->maintask);
  while (vm->maintask->state != 3 && !vm->shouldterminate) {
    SleepMs(1);
  }
  int success = (vm->maintask->state == 3 && !vm->shouldterminate);
  if (vm->sanitize_address) {
    if (vm->san_error_count > 0) {
      fprintf(stderr, "[AddressSanitizer] SUMMARY: AddressSanitizer: %d error(s) detected.\n", vm->san_error_count);
      success = 0;
    } else if (success) {
      printf("[AddressSanitizer] Execution clean: 0 heap corruptions, 0 buffer overflows detected.\n");
    }
  }
  if (vm->sanitize_thread) {
    if (vm->san_error_count > 0) {
      fprintf(stderr, "[ThreadSanitizer] SUMMARY: ThreadSanitizer: %d error(s)/data race(s) detected.\n", vm->san_error_count);
      success = 0;
    } else if (success) {
      printf("[ThreadSanitizer] Concurrency clean: 0 data races detected across active tasks.\n");
    }
  }
  return success;
}
void VMSync(VM *vm, Compiler *c, int syncmain) {
  int old_fncount = vm->fncount;
  // Sync string pool
  if (vm->strpool) {
    for (int i = 0; i < vm->strcount; i++) {
      free(vm->strpool[i]);
    }
    free(vm->strpool);
  }
  vm->strcount = c->strcount;
  vm->strpool = calloc(vm->strcount, sizeof(char *));
  for (int i = 0; i < vm->strcount; i++) {
    vm->strpool[i] = strdup(c->strpool[i]);
  }

  // Sync functions list
  for (int i = 0; i < vm->fncount && i < c->fncount; i++) {
    if (i == 0 && !syncmain)
      continue;
    FnProto *dest = vm->fns[i];
    FnProto *src = c->fns[i];

    dest->localcount = src->localcount;
    dest->scopedepth = src->scopedepth;

    if (dest->chunk.code)
      free(dest->chunk.code);
    if (dest->chunk.lines)
      free(dest->chunk.lines);
    if (dest->chunk.globalcache)
      free(dest->chunk.globalcache);
    if (dest->chunk.fieldcache)
      free(dest->chunk.fieldcache);
    if (dest->chunk.loopcounters)
      free(dest->chunk.loopcounters);

    dest->chunk.count = src->chunk.count;
    dest->chunk.cap = src->chunk.cap;
    dest->chunk.code = malloc(src->chunk.count);
    memcpy(dest->chunk.code, src->chunk.code, src->chunk.count);

    dest->chunk.lines = malloc(src->chunk.count * sizeof(int));
    memcpy(dest->chunk.lines, src->chunk.lines, src->chunk.count * sizeof(int));

    dest->chunk.globalcache = malloc(src->chunk.count * sizeof(int));
    for (int k = 0; k < src->chunk.count; k++)
      dest->chunk.globalcache[k] = -1;
    dest->chunk.fieldcache = malloc(src->chunk.count * sizeof(int));
    for (int k = 0; k < src->chunk.count; k++)
      dest->chunk.fieldcache[k] = -1;

    dest->chunk.loopcounters = calloc(src->chunk.count, sizeof(int));
  }

  for (int i = vm->fncount; i < c->fncount; i++) {
    FnProto *srcfn = c->fns[i];
    FnProto *destfn = calloc(1, sizeof(FnProto));
    snprintf(destfn->name, sizeof(destfn->name), "%s", srcfn->name);
    snprintf(destfn->file_name, sizeof(destfn->file_name), "%s", srcfn->file_name);
    destfn->id = srcfn->id;
    destfn->paramcount = srcfn->paramcount;
    destfn->localcount = srcfn->localcount;
    destfn->scopedepth = srcfn->scopedepth;

    destfn->chunk.count = srcfn->chunk.count;
    destfn->chunk.cap = srcfn->chunk.cap;
    destfn->chunk.code = malloc(srcfn->chunk.count);
    memcpy(destfn->chunk.code, srcfn->chunk.code, srcfn->chunk.count);

    destfn->chunk.lines = malloc(srcfn->chunk.count * sizeof(int));
    memcpy(destfn->chunk.lines, srcfn->chunk.lines,
           srcfn->chunk.count * sizeof(int));

    destfn->chunk.globalcache = malloc(srcfn->chunk.count * sizeof(int));
    for (int k = 0; k < srcfn->chunk.count; k++)
      destfn->chunk.globalcache[k] = -1;
    destfn->chunk.fieldcache = malloc(srcfn->chunk.count * sizeof(int));
    for (int k = 0; k < srcfn->chunk.count; k++)
      destfn->chunk.fieldcache[k] = -1;

    destfn->chunk.loopcounters = calloc(srcfn->chunk.count, sizeof(int));

    vm->fns[i] = destfn;
  }
  vm->fncount = c->fncount;
  if (syncmain) {
    for (int i = 0; i < vm->fncount; i++) {
      TranslateToRegister(vm, vm->fns[i]);
    }
  } else {
    for (int i = (old_fncount == 0 ? 1 : old_fncount); i < vm->fncount; i++) {
      TranslateToRegister(vm, vm->fns[i]);
    }
  }
  VMInjectNatives(vm);
}

const char *StackOpName(int op) {
  switch ((OpCode)op) {
  case OPHALT:
    return "OPHALT";
  case OPPUSHINT:
    return "OPPUSHINT";
  case OPPUSHFLOAT:
    return "OPPUSHFLOAT";
  case OPPUSHSTR:
    return "OPPUSHSTR";
  case OPPUSHBOOL:
    return "OPPUSHBOOL";
  case OPPUSHNULL:
    return "OPPUSHNULL";
  case OPLOAD:
    return "OPLOAD";
  case OPLOADGLOBAL:
    return "OPLOADGLOBAL";
  case OPSTORE:
    return "OPSTORE";
  case OPSTOREGLOBAL:
    return "OPSTOREGLOBAL";
  case OPDUP:
    return "OPDUP";
  case OPPOP:
    return "OPPOP";
  case OPPRINTLN:
    return "OPPRINTLN";
  case OPINPUTSTR:
    return "OPINPUTSTR";
  case OPADD:
    return "OPADD";
  case OPSUB:
    return "OPSUB";
  case OPMUL:
    return "OPMUL";
  case OPDIV:
    return "OPDIV";
  case OPMOD:
    return "OPMOD";
  case OPEQ:
    return "OPEQ";
  case OPNEQ:
    return "OPNEQ";
  case OPLT:
    return "OPLT";
  case OPGT:
    return "OPGT";
  case OPLTE:
    return "OPLTE";
  case OPGTE:
    return "OPGTE";
  case OPAND:
    return "OPAND";
  case OPOR:
    return "OPOR";
  case OPNOT:
    return "OPNOT";
  case OPNEG:
    return "OPNEG";
  case OPJUMP:
    return "OPJUMP";
  case OPJUMPIFFALSE:
    return "OPJUMPIFFALSE";
  case OPCALL:
    return "OPCALL";
  case OPRETURN:
    return "OPRETURN";
  case OPRETURNVAL:
    return "OPRETURNVAL";
  case OPNEWARR:
    return "OPNEWARR";
  case OPARRGET:
    return "OPARRGET";
  case OPARRSET:
    return "OPARRSET";
  case OPNEWSTRUCT:
    return "OPNEWSTRUCT";
  case OPGETFIELD:
    return "OPGETFIELD";
  case OPSETFIELD:
    return "OPSETFIELD";
  case OPINC:
    return "OPINC";
  case OPDEC:
    return "OPDEC";
  case OPPUSHFN:
    return "OPPUSHFN";
  case OPCALLDYNAMIC:
    return "OPCALLDYNAMIC";
  case OPTRYPUSH:
    return "OPTRYPUSH";
  case OPTRYPOP:
    return "OPTRYPOP";
  case OPTHROW:
    return "OPTHROW";
  case OPCOALESCE:
    return "OPCOALESCE";
  case OPRANGE:
    return "OPRANGE";
  case OPJUMPIFNULL:
    return "OPJUMPIFNULL";
  case OPTAILCALL:
    return "OPTAILCALL";
  case OPPRINTREPL:
    return "OPPRINTREPL";
  case OPSPAWN:
    return "OPSPAWN";
  case OPAWAIT:
    return "OPAWAIT";
  case OPSHL:
    return "OPSHL";
  case OPSHR:
    return "OPSHR";
  case OPBITAND:
    return "OPBITAND";
  case OPBITOR:
    return "OPBITOR";
  case OPBITXOR:
    return "OPBITXOR";
  case OPBITNOT:
    return "OPBITNOT";
  case OPAPPLY:
    return "OPAPPLY";
  case OPRESTARGS:
    return "OPRESTARGS";
  case OPTYPEOF:
    return "OPTYPEOF";
  case OPCLONESTRUCT:
    return "OPCLONESTRUCT";
  case OPCASTINT:
    return "OPCASTINT";
  case OPCASTFLOAT:
    return "OPCASTFLOAT";
  case OPCASTBOOL:
    return "OPCASTBOOL";
  case OPCASTSTR:
    return "OPCASTSTR";
  case OP_STATIC_RELEASE:
    return "OP_STATIC_RELEASE";
  case OPISERR:
    return "OPISERR";
  case OPUNWRAP:
    return "OPUNWRAP";
  case OP_EFFECT_PUSH:
    return "OP_EFFECT_PUSH";
  case OP_EFFECT_POP:
    return "OP_EFFECT_POP";
  case OP_EFFECT_PERFORM:
    return "OP_EFFECT_PERFORM";
  case OP_EFFECT_RESUME:
    return "OP_EFFECT_RESUME";
  default:
    return "UNKNOWN";
  }
}

#ifndef _WIN32
#include <termios.h>
/* Keep <termios.h> baud macros (B0, etc.) isolated at EOF after math code. */
int PosixSetConsoleRawMode(int enable) {
  struct termios tty;
  if (tcgetattr(STDIN_FILENO, &tty) != 0)
    return 0;
  if (enable)
    tty.c_lflag &= (tcflag_t)~(ECHO | ICANON | ISIG);
  else
    tty.c_lflag |= (tcflag_t)(ECHO | ICANON | ISIG);
  return tcsetattr(STDIN_FILENO, TCSANOW, &tty) == 0 ? 1 : 0;
}
#endif
