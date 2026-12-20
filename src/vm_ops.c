// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "effect_replay.h"
#include "vm_internal.h"
#include "crypto_internal.h"

int VMExecSelectOp(VM *vm, VMTask *task, uint8_t **ipptr,
                   AKSValue **stacktopptr, CallFrame **frameptr,
                   AKSValue **frameslotsptr) {
  uint8_t *ip = *ipptr;
  AKSValue *stacktop = *stacktopptr;
  CallFrame *frame = *frameptr;
  AKSValue *frameslots = *frameslotsptr;
  AKSValue *stacklimit = task->stack + task->stackcap;
#define READBYTE() (*ip++)
#define READU16() (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define POP() (*--stacktop)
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
#define SYNC_OUT()                                                             \
  do {                                                                         \
    *ipptr = ip;                                                               \
    *stacktopptr = stacktop;                                                   \
    *frameptr = frame;                                                         \
    *frameslotsptr = frameslots;                                               \
  } while (0)
  uint16_t count = READU16();
  uint8_t has_default = READBYTE();
  if (count > 32) {
    fprintf(
        stderr,
        "Runtime error: select statement exceeds maximum operations (32)\n");
    SYNC_OUT();
    return -1;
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
        SYNC_OUT();
        return -2;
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
    SYNC_OUT();
    return 1;
  }

  if (!VMGrowArray((void **)&task->select_ops, &task->select_op_cap, count,
                   sizeof(VMSelectOp), 8)) {
    fprintf(stderr, "Runtime error: out of memory for select ops\n");
    SYNC_OUT();
    return -1;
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
        SYNC_OUT();
        return -2;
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
    SYNC_OUT();
    return 1;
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
    SYNC_OUT();
    return 1;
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
  SYNC_OUT();
  return 2;
#undef SYNC_OUT
#undef PUSH
#undef POP
#undef READU16
#undef READBYTE
}

void StructSetFieldNative(AKSStruct *s, const char *fieldname, AKSValue val) {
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
    AksStructAppendField(s, fieldname, ValCopy(val));
  }
}

void TriggerPanic(VM *vm, VMTask *task, const char *msg, uint8_t **ipptr) {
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

static int VMRunOneDeferHandler(VM *vm, VMTask *task, VMDeferHandler dh,
                                AKSValue **stacktopptr, CallFrame **frameptr,
                                AKSValue **frameslotsptr) {
  if (!dh.handler_ip || task->framecount <= 0)
    return 1;
  CallFrame *df = &task->frames[task->framecount - 1];
  uint8_t *saved_ip = df->ip;
  int saved_dis_reg = vm->disable_reg_vm;
  int saved_jit = vm->jitmode;
  df->ip = dh.handler_ip;
  task->stacktop = (int)(*stacktopptr - task->stack);
  vm->disable_reg_vm = 1;
  vm->jitmode = 0;
  task->defer_unwinding++;
  int rc = RunTaskSlice(vm, task, 100000);
  task->defer_unwinding--;
  vm->disable_reg_vm = saved_dis_reg;
  vm->jitmode = saved_jit;
  if (task->framecount > 0) {
    *frameptr = &task->frames[task->framecount - 1];
    *frameslotsptr = task->stack + (*frameptr)->slotsbase;
    *stacktopptr = task->stack + task->stacktop;
    if (rc == 4) {
      (*frameptr)->ip = saved_ip;
    }
  }
  return !(task->state == 3 || task->haserror);
}

static void VMUnwindDefersForFrame(VM *vm, VMTask *task, int target_frame,
                                     int min_defer_idx, uint8_t **ipptr,
                                     AKSValue **stacktopptr,
                                     CallFrame **frameptr,
                                     AKSValue **frameslotsptr) {
  (void)ipptr;
  int start_idx = task->deferhandlercount;
  while (start_idx > min_defer_idx &&
         task->deferhandlers[start_idx - 1].frameindex == target_frame) {
    start_idx--;
  }
  int count = task->deferhandlercount - start_idx;
  if (count <= 0)
    return;
  VMDeferHandler stack_buf[32];
  VMDeferHandler *handlers = stack_buf;
  if (count > 32) {
    handlers = (VMDeferHandler *)malloc(sizeof(VMDeferHandler) * (size_t)count);
    if (!handlers)
      return;
  }
  memcpy(handlers, &task->deferhandlers[start_idx],
         sizeof(VMDeferHandler) * (size_t)count);
  task->deferhandlercount = start_idx;
  int ok = 1;
  for (int i = count - 1; i >= 0 && ok; i--) {
    if (handlers[i].is_errdefer) {
      ok = VMRunOneDeferHandler(vm, task, handlers[i], stacktopptr, frameptr,
                                frameslotsptr);
    }
  }
  for (int i = count - 1; i >= 0 && ok; i--) {
    if (!handlers[i].is_errdefer) {
      ok = VMRunOneDeferHandler(vm, task, handlers[i], stacktopptr, frameptr,
                                frameslotsptr);
    }
  }
  if (handlers != stack_buf)
    free(handlers);
}

static void VmWriteJsonEscaped(FILE *f, const char *s) {
  if (!f || !s) return;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    if (*p == '"' || *p == '\\') { fputc('\\', f); fputc(*p, f); }
    else if (*p == '\n') fputs("\\n", f);
    else if (*p == '\r') fputs("\\r", f);
    else if (*p == '\t') fputs("\\t", f);
    else if (*p < 0x20) fprintf(f, "\\u%04x", (unsigned)*p);
    else fputc(*p, f);
  }
}

void VMRaiseExceptionValue(VM *vm, VMTask *task, AKSValue exception_val,
                           uint8_t **ipptr, AKSValue **stacktopptr,
                           CallFrame **frameptr, AKSValue **frameslotsptr) {
  if (task->tryhandlercount > 0) {
    task->tryhandlercount--;
    int targetframeidx = task->tryhandlers[task->tryhandlercount].frameindex;
    int targetstackbase = task->tryhandlers[task->tryhandlercount].stacktopbase;
    uint8_t *catchip = task->tryhandlers[task->tryhandlercount].catchip;
    int targetdeferbase = task->tryhandlers[task->tryhandlercount].deferbase;
    while (task->framecount > targetframeidx) {
      VMUnwindDefersForFrame(vm, task, task->framecount, 0, ipptr, stacktopptr,
                             frameptr, frameslotsptr);
      CallFrame *f = &task->frames[task->framecount - 1];
      AKSValue *base = task->stack + f->slotsbase;
      while (*stacktopptr > base) {
        AKSValue val = *--(*stacktopptr);
        ValFree(&val);
      }
      VMRestoreEffectContOnFramePop(task);
      task->framecount--;
    }
    VMUnwindDefersForFrame(vm, task, targetframeidx, targetdeferbase, ipptr,
                           stacktopptr, frameptr, frameslotsptr);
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
    int exc_is_sec = 0;
    {
      AKSValue stack_chk[64];
      int sp_chk = 0;
      stack_chk[sp_chk++] = exception_val;
      int steps = 0;
      while (sp_chk > 0 && !exc_is_sec && steps++ < 512) {
        AKSValue cur = stack_chk[--sp_chk];
        ValType ck = ValKind(cur);
        if (ck == VALSTR && ValToStrPtr(cur) && ValToStrPtr(cur)->is_secret) {
          exc_is_sec = 1;
        } else if ((ck == VALARR || ck == VALTUPLE) && ValToArr(cur)) {
          AKSArray *a = ValToArr(cur);
          for (int i = 0; i < a->count && sp_chk < 64; i++) stack_chk[sp_chk++] = a->items[i];
        } else if (ck == VALSTRUCT && ValToObj(cur)) {
          AKSStruct *st = ValToObj(cur);
          for (int i = 0; i < st->fieldcount && sp_chk < 64; i++) stack_chk[sp_chk++] = st->fieldvals[i];
        }
      }
    }
    if (exc_is_sec) {
      msg = "[REDACTED:secret]";
    } else {
      AKSValue str_val = ValToStr(exception_val);
      if (ValKind(str_val) == VALSTR && ValToStrPtr(str_val)) {
        if (ValToStrPtr(str_val)->is_secret) {
          msg = "[REDACTED:secret]";
        } else {
          strncpy(temp_msg, ValToStrPtr(str_val)->data, sizeof(temp_msg) - 1);
          temp_msg[sizeof(temp_msg) - 1] = '\0';
          msg = temp_msg;
        }
      }
      ValFree(&str_val);
    }

    if (gTestMode) {
      task->haserror = 1;
      task->result = ValCopy(exception_val);
      task->state = 3;
      return;
    }
    task->haserror = 1;
    // Generate core dump with JSON escaping
    FILE *dump = fopen("akscoredump.json", "w");
    if (dump) {
      fputs("{\n  \"error\": \"", dump);
      VmWriteJsonEscaped(dump, msg);
      fprintf(dump, "\",\n  \"task\": \"%p\",\n  \"frames\": [\n", (void *)task);
      for (int i = 0; i < task->framecount; i++) {
        CallFrame *f = &task->frames[i];
        int offset = (ipptr && *ipptr && i == task->framecount - 1)
                         ? (int)(*ipptr - f->fn->chunk.code)
                         : (int)(f->ip - f->fn->chunk.code);
        int line =
            (f->fn->chunk.lines && offset >= 0 && offset < f->fn->chunk.count)
                ? f->fn->chunk.lines[offset]
                : 0;
        fputs("    { \"function\": \"", dump);
        VmWriteJsonEscaped(dump, f->fn->name);
        fprintf(dump, "\", \"line\": %d }%s\n",
                line, (i == task->framecount - 1) ? "" : ",");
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
      VMAtomicStoreInt(&vm->shouldterminate, 1);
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

void VMFormatUnhandledBuiltin(AKSValue **stacktopptr, int argc, FnProto *callee,
                              char *msg, size_t msgcap) {
  if (stacktopptr && *stacktopptr) {
    for (int i = 0; i < argc; i++) {
      AKSValue v = *--(*stacktopptr);
      ValFree(&v);
    }
  }
  if (msg && msgcap > 0) {
    const char *nm = (callee && callee->name[0]) ? callee->name : "<unknown>";
    snprintf(
        msg, msgcap,
        "Runtime error: unhandled builtin or empty function '%s' (argc=%d)", nm,
        argc);
  }
}

int VMRepl(VM *vm, int startipoffset) {
  if (vm->fncount == 0) {
    fprintf(stderr, "Runtime error: no functions loaded in VM\n");
    return 0;
  }
  VMTask *repltask = TaskNew(vm, vm->fns[0], startipoffset);
  WorkerPushTail(&vm->workers[0], repltask);
  while (!VMAtomicLoadInt(&repltask->worker_done)) {
    SleepMs(1);
  }
  int success =
      (repltask->state == 3 && !VMAtomicLoadInt(&vm->shouldterminate));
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

int VMRun(VM *vm) {
  if (vm->fncount == 0) {
    fprintf(stderr, "Runtime error: no functions loaded in VM\n");
    return 0;
  }
  if (!vm->is_nested_subvm)
    GActiveVm = vm;
  VMLoadPGOProfile(vm);
  vm->maintask = TaskNew(vm, vm->fns[0], 0);
  WorkerPushTail(&vm->workers[0], vm->maintask);
  while (!VMAtomicLoadInt(&vm->maintask->worker_done) &&
         !VMAtomicLoadInt(&vm->shouldterminate)) {
    SleepMs(1);
  }
  int success =
      (vm->maintask->state == 3 && !VMAtomicLoadInt(&vm->shouldterminate));
  if (vm->sanitize_address) {
    if (vm->san_error_count > 0) {
      fprintf(stderr,
              "[AddressSanitizer] SUMMARY: AddressSanitizer: %d error(s) "
              "detected.\n",
              vm->san_error_count);
      success = 0;
    } else if (success) {
      printf("[AddressSanitizer] Execution clean: 0 heap corruptions, 0 buffer "
             "overflows detected.\n");
    }
  }
  if (vm->sanitize_thread) {
    if (vm->san_error_count > 0) {
      fprintf(stderr,
              "[ThreadSanitizer] SUMMARY: ThreadSanitizer: %d error(s)/data "
              "race(s) detected.\n",
              vm->san_error_count);
      success = 0;
    } else if (success) {
      printf("[ThreadSanitizer] Concurrency clean: 0 data races detected "
             "across active tasks.\n");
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
    if (src->localcount > 0 && src->locals &&
        FnEnsureLocals(dest, src->localcount)) {
      memcpy(dest->locals, src->locals,
             (size_t)src->localcount * sizeof(Local));
    }
    dest->paramcount = src->paramcount;
    dest->maxregisters = src->maxregisters;
    dest->scopedepth = src->scopedepth;
    dest->isasync = src->isasync;
    dest->is_simd = src->is_simd;
    dest->is_adaptive = src->is_adaptive;
    dest->sec_flags = src->sec_flags;
    dest->cap_mask = src->cap_mask;
    dest->has_cap_spec = src->has_cap_spec;
    dest->is_zkprove = src->is_zkprove;
    dest->is_dp = src->is_dp;
    dest->is_ephemeral = src->is_ephemeral;
    dest->is_realtime = src->is_realtime;
    dest->realtime_budget = src->realtime_budget;
    memcpy(dest->rettype, src->rettype, sizeof(dest->rettype));
    memcpy(dest->paramtypes, src->paramtypes, sizeof(dest->paramtypes));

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
    if (dest->chunk.executed)
      free(dest->chunk.executed);

    int scnt = src->chunk.count > 0 ? src->chunk.count : 1;
    dest->chunk.count = src->chunk.count;
    dest->chunk.cap = src->chunk.cap > 0 ? src->chunk.cap : scnt;
    dest->chunk.code = calloc((size_t)scnt, 1);
    if (src->chunk.count > 0 && src->chunk.code)
      memcpy(dest->chunk.code, src->chunk.code, (size_t)src->chunk.count);

    dest->chunk.lines = calloc((size_t)scnt, sizeof(int));
    if (src->chunk.count > 0 && src->chunk.lines)
      memcpy(dest->chunk.lines, src->chunk.lines, (size_t)src->chunk.count * sizeof(int));

    dest->chunk.globalcache = malloc((size_t)scnt * sizeof(int));
    if (dest->chunk.globalcache)
      for (int k = 0; k < scnt; k++) dest->chunk.globalcache[k] = -1;
    dest->chunk.fieldcache = malloc((size_t)scnt * sizeof(int));
    if (dest->chunk.fieldcache)
      for (int k = 0; k < scnt; k++) dest->chunk.fieldcache[k] = -1;

    dest->chunk.loopcounters = calloc((size_t)scnt, sizeof(int));
    dest->chunk.executed = calloc((size_t)scnt, sizeof(uint8_t));
  }

  if (!VMEnsureFnCap(vm, c->fncount))
    return;
  for (int i = vm->fncount; i < c->fncount; i++) {
    FnProto *srcfn = c->fns[i];
    if (!srcfn) {
      vm->fns[i] = NULL;
      continue;
    }
    FnProto *destfn = calloc(1, sizeof(FnProto));
    snprintf(destfn->name, sizeof(destfn->name), "%s", srcfn->name);
    snprintf(destfn->file_name, sizeof(destfn->file_name), "%s",
             srcfn->file_name);
    destfn->id = srcfn->id;
    destfn->paramcount = srcfn->paramcount;
    destfn->localcount = srcfn->localcount;
    if (srcfn->localcount > 0 && srcfn->locals &&
        FnEnsureLocals(destfn, srcfn->localcount)) {
      memcpy(destfn->locals, srcfn->locals,
             (size_t)srcfn->localcount * sizeof(Local));
    }
    destfn->maxregisters = srcfn->maxregisters;
    destfn->scopedepth = srcfn->scopedepth;
    destfn->isasync = srcfn->isasync;
    destfn->is_simd = srcfn->is_simd;
    destfn->is_adaptive = srcfn->is_adaptive;
    destfn->sec_flags = srcfn->sec_flags;
    destfn->cap_mask = srcfn->cap_mask;
    destfn->has_cap_spec = srcfn->has_cap_spec;
    destfn->is_zkprove = srcfn->is_zkprove;
    destfn->is_dp = srcfn->is_dp;
    destfn->is_ephemeral = srcfn->is_ephemeral;
    destfn->is_realtime = srcfn->is_realtime;
    destfn->realtime_budget = srcfn->realtime_budget;
    memcpy(destfn->rettype, srcfn->rettype, sizeof(destfn->rettype));
    memcpy(destfn->paramtypes, srcfn->paramtypes, sizeof(destfn->paramtypes));

    int cnt = srcfn->chunk.count > 0 ? srcfn->chunk.count : 1;
    destfn->chunk.count = srcfn->chunk.count;
    destfn->chunk.cap = srcfn->chunk.cap > 0 ? srcfn->chunk.cap : cnt;
    destfn->chunk.code = calloc((size_t)cnt, 1);
    if (srcfn->chunk.count > 0 && srcfn->chunk.code)
      memcpy(destfn->chunk.code, srcfn->chunk.code, (size_t)srcfn->chunk.count);

    destfn->chunk.lines = calloc((size_t)cnt, sizeof(int));
    if (srcfn->chunk.count > 0 && srcfn->chunk.lines)
      memcpy(destfn->chunk.lines, srcfn->chunk.lines,
             (size_t)srcfn->chunk.count * sizeof(int));

    destfn->chunk.globalcache = malloc((size_t)cnt * sizeof(int));
    for (int k = 0; k < cnt; k++)
      destfn->chunk.globalcache[k] = -1;
    destfn->chunk.fieldcache = malloc((size_t)cnt * sizeof(int));
    for (int k = 0; k < cnt; k++)
      destfn->chunk.fieldcache[k] = -1;

    destfn->chunk.loopcounters = calloc((size_t)cnt, sizeof(int));
    destfn->chunk.executed = calloc((size_t)cnt, sizeof(uint8_t));

    vm->fns[i] = destfn;
  }
  vm->fncount = c->fncount;
  VMEnsureFnCountCap(vm, c->fncount + 16);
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
  case OPDEFERPUSH:
    return "OPDEFERPUSH";
  case OPERRDEFERPUSH:
    return "OPERRDEFERPUSH";
  case OPDEFERPOP:
    return "OPDEFERPOP";
  case OPDEFERRET:
    return "OPDEFERRET";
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
        int res = VMDispatchFastOrStdlib(vm, task, calleefn, calleefn->name, 2,
                                         &stacktop);
        if (res == 0) {
          if (task->framecount >= MAXFRAMES ||
              stacktop >= task->stack + MAXSTACK) {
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
          newframe->argc = 2; VMFramePushCap(task, newframe, calleefn);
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

int VMExecEffectOp(VM *vm, VMTask *task, uint8_t op, uint8_t **ipptr,
                   AKSValue **stacktopptr, CallFrame **frameptr,
                   AKSValue **frameslotsptr, char *err_out, size_t err_cap) {
  uint8_t *ip = *ipptr;
  AKSValue *stacktop = *stacktopptr;
  CallFrame *frame = *frameptr;
  AKSValue *frameslots = *frameslotsptr;
  AKSValue *stacklimit = task->stack + task->stackcap;
#define EFF_POP() (*--stacktop)
#define EFF_PUSH(val)                                                          \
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

  if (op == OP_EFFECT_PUSH) {
    AKSValue hmap = EFF_POP();
    if (TaskEnsureEffectHandlerCap(task)) {
      int idx = task->effect_handler_count++;
      task->effect_handlers[idx] = hmap;
      task->effect_handler_frames[idx] = task->framecount;
      if (idx >= 0 && idx < 32)
        task->effect_handler_mask &= ~(1u << idx);
    } else {
      ValFree(&hmap);
    }
  } else if (op == OP_EFFECT_POP) {
    if (task->effect_handler_count > 0) {
      int idx = --task->effect_handler_count;
      if (idx >= 0 && idx < 32)
        task->effect_handler_mask &= ~(1u << idx);
      ValFree(&task->effect_handlers[idx]);
    }
  } else if (op == OP_EFFECT_RESUME) {
    if (task->cont_depth > 0) {
      VMContFrame *cf = &task->cont_stack[--task->cont_depth];
      AKSValue rval = (stacktop > task->stack) ? EFF_POP() : ValNull();
      if (cf->saved_stack && cf->saved_frames && cf->saved_stack_len >= 0 &&
          cf->saved_frame_len > 0) {
        if (cf->saved_stack_len + 8 >= task->stackcap) {
          VMStackEnsure(task, cf->saved_stack_len + 8);
          stacklimit = task->stack + task->stackcap;
        }
        int cur_top = (int)(stacktop - task->stack);
        for (int s = 0; s < cur_top; s++) {
          ValFree(&task->stack[s]);
        }
        for (int s = 0; s < cf->saved_stack_len; s++) {
          task->stack[s] = cf->saved_stack[s];
        }
        free(cf->saved_stack);
        cf->saved_stack = NULL;
        memcpy(task->frames, cf->saved_frames,
               (size_t)cf->saved_frame_len * sizeof(CallFrame));
        free(cf->saved_frames);
        cf->saved_frames = NULL;
        ValFree(&cf->resume_val);

        task->stacktop = cf->saved_stack_len;
        stacktop = task->stack + task->stacktop;
        task->framecount = cf->saved_frame_len;
        task->effect_handler_mask = cf->saved_mask;
        if (task->framecount >= 0 && task->framecount < MAXFRAMES) {
          task->stackarenatop = task->arenatops[task->framecount];
        }
        frame = &task->frames[task->framecount - 1];
        ip = frame->ip;
        frameslots = task->stack + frame->slotsbase;

        if (task->active_capsule && task->capsule_mode == 2) {
          AksEffectCapsule *cap = (AksEffectCapsule *)task->active_capsule;
          if (cap->cursor < cap->count &&
              cap->events[cap->cursor].kind == AKS_EVT_EFFECT_RESUME) {
            AksCapsuleValKind vk = cap->events[cap->cursor].val_kind;
            if (vk == AKS_CAP_FLOAT) {
              double fv = 0.0;
              if (AksCapsuleReplayNextFloat(cap, &fv)) {
                ValFree(&rval);
                rval = ValFloat(fv);
              }
            } else if (vk == AKS_CAP_STR) {
              const char *sv = NULL;
              if (AksCapsuleReplayNextStr(cap, &sv) && sv) {
                ValFree(&rval);
                rval = ValStr(sv);
              }
            } else if (vk == AKS_CAP_INT) {
              int64_t iv = 0;
              if (AksCapsuleReplayNextInt(cap, &iv)) {
                ValFree(&rval);
                rval = ValInt(iv);
              }
            }
          }
        } else if (task->active_capsule && task->capsule_mode == 1) {
          AksEffectCapsule *cap = (AksEffectCapsule *)task->active_capsule;
          if (ValKind(rval) == VALFLOAT) {
            AksCapsuleRecordFloat(cap, AKS_EVT_EFFECT_RESUME, "resume", 0,
                                  ValToFloat(rval));
          } else if (ValKind(rval) == VALSTR && ValToStrPtr(rval)) {
            AksCapsuleRecordStr(cap, AKS_EVT_EFFECT_RESUME, "resume", 0,
                                ValToStrPtr(rval)->data);
          } else {
            int64_t iv = (ValKind(rval) == VALINT || ValKind(rval) == VALBOOL)
                             ? ValToInt(rval)
                             : 0;
            AksCapsuleRecordInt(cap, AKS_EVT_EFFECT_RESUME, "resume", 0, iv);
          }
        }
        cf->saved_stack_len = 0;
        cf->saved_frame_len = 0;
        cf->resumed = 1;
        EFF_PUSH(rval);
      } else {
        EFF_PUSH(rval);
      }
    }
  } else if (op == OP_EFFECT_PERFORM) {
    uint16_t strid = (uint16_t)((ip[0] << 8) | ip[1]);
    ip += 2;
    uint8_t argc = *ip++;
    const char *opname = (strid < (uint16_t)vm->strcount && vm->strpool[strid])
                             ? vm->strpool[strid]
                             : "";
    const char *bare_op = strrchr(opname, '.');
    bare_op = bare_op ? (bare_op + 1) : opname;

    AKSValue handler_fn = ValNull();
    int found_depth = -1;
    for (int h = task->effect_handler_count - 1; h >= 0; h--) {
      if (h < 32 && (task->effect_handler_mask & (1u << h)))
        continue;
      AKSValue hm = task->effect_handlers[h];
      if (ValKind(hm) == VALSTRUCT && ValToObj(hm)) {
        AKSStruct *st = ValToObj(hm);
        for (int f = 0; f < st->fieldcount; f++) {
          if (st->fieldnames[f] && (strcmp(st->fieldnames[f], opname) == 0 ||
                                    strcmp(st->fieldnames[f], bare_op) == 0)) {
            handler_fn = st->fieldvals[f];
            found_depth = h;
            break;
          }
        }
      }
      if (found_depth >= 0)
        break;
    }
    if (found_depth < 0 || ValKind(handler_fn) != VALFN) {
      *ipptr = ip;
      *stacktopptr = stacktop;
      *frameptr = frame;
      *frameslotsptr = frameslots;
      snprintf(err_out, err_cap, "Unhandled algebraic effect operation");
      return 0;
    }
    int hfnid = ValToFn(handler_fn);
    if (hfnid < 0 || hfnid >= vm->fncount || !vm->fns[hfnid]) {
      *ipptr = ip;
      *stacktopptr = stacktop;
      *frameptr = frame;
      *frameslotsptr = frameslots;
      snprintf(err_out, err_cap, "Invalid effect handler function");
      return 0;
    }
    FnProto *hproto = vm->fns[hfnid];
    if (task->framecount >= MAXFRAMES) {
      *ipptr = ip;
      *stacktopptr = stacktop;
      *frameptr = frame;
      *frameslotsptr = frameslots;
      snprintf(err_out, err_cap, "StackOverflowError: too many effect frames");
      return 0;
    }
    AKSValue *canarypos = stacktop - argc;
    for (AKSValue *p = stacktop; p > canarypos; p--) {
      *p = *(p - 1);
    }
    *canarypos = ValInt(vm->stackcanary);
    stacktop++;

    frame->ip = ip;
    if (task->framecount >= task->framecap) {
      int _fi = (int)(frame - task->frames);
      VMFrameEnsure(task, task->framecount);
      frame = task->frames + _fi;
      frameslots = task->stack + frame->slotsbase;
    }
    CallFrame *newframe = &task->frames[task->framecount++];
    if (task->framecount - 1 >= 0 && task->framecount - 1 < MAXFRAMES) {
      task->arenatops[task->framecount - 1] = task->stackarenatop;
    }
    if (TaskEnsureContCap(task)) {
      uint32_t mask_range = 0;
      for (int m = found_depth; m < task->effect_handler_count && m < 32; m++) {
        mask_range |= (1u << m);
      }
      VMContFrame *cf = &task->cont_stack[task->cont_depth++];
      int snap_st = (int)(canarypos - task->stack);
      int snap_fr = task->framecount - 1;
      cf->framecount = task->framecount;
      cf->stacktop = snap_st;
      cf->handler_depth = task->effect_handler_count;
      cf->saved_mask = task->effect_handler_mask;
      cf->resumed = 0;
      cf->resume_val = ValNull();
      cf->saved_stack_len = (snap_st > 0) ? snap_st : 0;
      cf->saved_stack =
          (snap_st > 0) ? (AKSValue *)malloc((size_t)snap_st * sizeof(AKSValue))
                        : NULL;
      if (cf->saved_stack) {
        for (int s = 0; s < snap_st; s++) {
          cf->saved_stack[s] = ValCopy(task->stack[s]);
        }
      } else {
        cf->saved_stack_len = 0;
      }
      cf->saved_frame_len = (snap_fr > 0) ? snap_fr : 0;
      cf->saved_frames =
          (snap_fr > 0)
              ? (CallFrame *)malloc((size_t)snap_fr * sizeof(CallFrame))
              : NULL;
      if (cf->saved_frames) {
        memcpy(cf->saved_frames, task->frames,
               (size_t)snap_fr * sizeof(CallFrame));
      } else {
        cf->saved_frame_len = 0;
      }
      task->effect_handler_mask |= mask_range;
    }

    newframe->fn = hproto;
    newframe->ip = hproto->chunk.code;
    newframe->slotsbase = (int)(stacktop - task->stack) - argc;
    newframe->argc = argc; VMFramePushCap(task, newframe, hproto);
    int maxreg = hproto->maxregisters > argc ? hproto->maxregisters : argc;
    if (newframe->slotsbase + maxreg + 1 >= task->stackcap) {
      ptrdiff_t _so = stacktop - task->stack;
      ptrdiff_t _fo = frameslots - task->stack;
      VMStackEnsure(task, newframe->slotsbase + maxreg + 2);
      stacktop = task->stack + _so;
      frameslots = task->stack + _fo;
    }
    for (int i = argc; i < maxreg; i++) {
      task->stack[newframe->slotsbase + i] = ValNull();
    }
    stacktop = task->stack + newframe->slotsbase + maxreg;
    frame = newframe;
    ip = frame->ip;
    frameslots = task->stack + frame->slotsbase;
  }

  *ipptr = ip;
  *stacktopptr = stacktop;
  *frameptr = frame;
  *frameslotsptr = frameslots;
  return 1;
#undef EFF_POP
#undef EFF_PUSH
}

void VMPrintReplValue(AKSValue val) {
  if (ValKind(val) == VALNULL)
    return;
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

#ifndef _WIN32
#include <termios.h>
/* Keep <termios.h> baud macros (B0, etc.) isolated at EOF after math code. */
int PosixSetConsoleRawMode(int enable) {
  struct termios tty;
  if (tcgetattr(STDIN_FILENO, &tty) != 0)
    return 0;
  if (enable)
    tty.c_lflag &= (tcflag_t) ~(ECHO | ICANON | ISIG);
  else
    tty.c_lflag |= (tcflag_t)(ECHO | ICANON | ISIG);
  return tcsetattr(STDIN_FILENO, TCSANOW, &tty) == 0 ? 1 : 0;
}
#endif
