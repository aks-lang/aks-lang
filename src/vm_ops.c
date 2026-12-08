// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_internal.h"

int VMExecSelectOp(VM *vm, VMTask *task, uint8_t **ipptr, AKSValue **stacktopptr,
                   CallFrame **frameptr, AKSValue **frameslotsptr) {
  uint8_t *ip = *ipptr;
  AKSValue *stacktop = *stacktopptr;
  CallFrame *frame = *frameptr;
  AKSValue *frameslots = *frameslotsptr;
  AKSValue *stacklimit = task->stack + task->stackcap;
#define READBYTE() (*ip++)
#define READU16() (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define POP() (*--stacktop)
#define PUSH(val) do { \
    if (stacktop >= stacklimit) { \
      ptrdiff_t _so = stacktop - task->stack; \
      ptrdiff_t _fo = frameslots - task->stack; \
      VMStackEnsure(task, (int)_so + 1); \
      stacktop = task->stack + _so; \
      frameslots = task->stack + _fo; \
      stacklimit = task->stack + task->stackcap; \
    } \
    *stacktop++ = (val); \
  } while (0)
#define SYNC_OUT() do { \
    *ipptr = ip; *stacktopptr = stacktop; *frameptr = frame; *frameslotsptr = frameslots; \
  } while (0)
    uint16_t count = READU16();
    uint8_t has_default = READBYTE();
    if (count > 32) {
      fprintf(stderr, "Runtime error: select statement exceeds maximum operations (32)\n");
      SYNC_OUT(); return -1;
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
      SYNC_OUT(); return 1;
            }
          }
        } else {
          for (int k = 0; k < c->readercount; k++) {
            if (c->blockedreaders[k] == task) {
              for (int m = k; m < c->readercount - 1; m++) {
                c->blockedreaders[m] = c->blockedreaders[m + 1];
              }
              c->readercount--;
      SYNC_OUT(); return 1;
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
      SYNC_OUT(); return 1;
    }

    if (!VMGrowArray((void **)&task->select_ops, &task->select_op_cap, count, sizeof(VMSelectOp), 8)) {
      fprintf(stderr, "Runtime error: out of memory for select ops\n");
      SYNC_OUT(); return -1;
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
      SYNC_OUT(); return 1;
        }
      } else {
        if (c->count > 0 || c->isclosed) {
          chosen_ready = i;
      SYNC_OUT(); return 1;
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
      SYNC_OUT(); return 1;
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
      SYNC_OUT(); return 1;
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
      SYNC_OUT(); return 2;
  SYNC_OUT();
  return 1;
#undef SYNC_OUT
#undef PUSH
#undef POP
#undef READU16
#undef READBYTE
}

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
    AksStructAppendField(s, fieldname, ValCopy(val));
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
    snprintf(msg, msgcap,
             "Runtime error: unhandled builtin or empty function '%s' (argc=%d)",
             nm, argc);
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
  int success = (repltask->state == 3 && !VMAtomicLoadInt(&vm->shouldterminate));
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
  if (!vm->is_nested_subvm) GActiveVm = vm;
  VMLoadPGOProfile(vm);
  vm->maintask = TaskNew(vm, vm->fns[0], 0);
  WorkerPushTail(&vm->workers[0], vm->maintask);
  while (!VMAtomicLoadInt(&vm->maintask->worker_done) && !VMAtomicLoadInt(&vm->shouldterminate)) {
    SleepMs(1);
  }
  int success = (vm->maintask->state == 3 && !VMAtomicLoadInt(&vm->shouldterminate));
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
    if (src->localcount > 0 && src->locals && FnEnsureLocals(dest, src->localcount)) {
      memcpy(dest->locals, src->locals, (size_t)src->localcount * sizeof(Local));
    }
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

  if (!VMEnsureFnCap(vm, c->fncount)) return;
  for (int i = vm->fncount; i < c->fncount; i++) {
    FnProto *srcfn = c->fns[i];
    if (!srcfn) {
      vm->fns[i] = NULL;
      continue;
    }
    FnProto *destfn = calloc(1, sizeof(FnProto));
    snprintf(destfn->name, sizeof(destfn->name), "%s", srcfn->name);
    snprintf(destfn->file_name, sizeof(destfn->file_name), "%s", srcfn->file_name);
    destfn->id = srcfn->id;
    destfn->paramcount = srcfn->paramcount;
    destfn->localcount = srcfn->localcount;
    if (srcfn->localcount > 0 && srcfn->locals && FnEnsureLocals(destfn, srcfn->localcount)) {
      memcpy(destfn->locals, srcfn->locals, (size_t)srcfn->localcount * sizeof(Local));
    }
    destfn->maxregisters = srcfn->maxregisters;
    destfn->scopedepth = srcfn->scopedepth;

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
