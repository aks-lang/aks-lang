// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "stdlib_os_internal.h"

#define AKS_MAX_FILE_HANDLES 256
FILE *g_aks_file_handles[AKS_MAX_FILE_HANDLES] = {0};

#ifdef _WIN32
VOID CALLBACK AksThreadPoolWorkCallback(PTP_CALLBACK_INSTANCE Instance,
                                        PVOID Context, PTP_WORK Work) {
  (void)Instance;
  (void)Context;
  (void)Work;
}
VOID CALLBACK AksThreadPoolTimerCallback(PTP_CALLBACK_INSTANCE Instance,
                                         PVOID Context, PTP_TIMER Timer) {
  (void)Instance;
  (void)Context;
  (void)Timer;
}
static CRITICAL_SECTION g_aks_file_cs;
static int g_aks_file_cs_init = 0;
void AksFileTableLock(void) {
  if (!g_aks_file_cs_init) {
    InitializeCriticalSection(&g_aks_file_cs);
    g_aks_file_cs_init = 1;
  }
  EnterCriticalSection(&g_aks_file_cs);
}
void AksFileTableUnlock(void) { LeaveCriticalSection(&g_aks_file_cs); }
#else
static pthread_mutex_t g_aks_file_mtx = PTHREAD_MUTEX_INITIALIZER;
void AksFileTableLock(void) { pthread_mutex_lock(&g_aks_file_mtx); }
void AksFileTableUnlock(void) { pthread_mutex_unlock(&g_aks_file_mtx); }
#endif

int AksFileOpen(const char *path, const char *mode) {
  if (!path || !mode)
    return -1;
  AksFileTableLock();
  int slot = -1;
  for (int i = 0; i < AKS_MAX_FILE_HANDLES; i++) {
    if (g_aks_file_handles[i] == NULL) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    AksFileTableUnlock();
    return -1;
  }
  FILE *f = fopen(path, mode);
  if (!f) {
    AksFileTableUnlock();
    return -1;
  }
  g_aks_file_handles[slot] = f;
  AksFileTableUnlock();
  return slot;
}

int AksFileClose(int handle_id) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES)
    return 0;
  AksFileTableLock();
  if (!g_aks_file_handles[handle_id]) {
    AksFileTableUnlock();
    return 0;
  }
  fclose(g_aks_file_handles[handle_id]);
  g_aks_file_handles[handle_id] = NULL;
  AksFileTableUnlock();
  return 1;
}

void AksCloseAllFileHandles(void) {
  AksFileTableLock();
  for (int i = 0; i < AKS_MAX_FILE_HANDLES; i++) {
    if (g_aks_file_handles[i]) {
      fclose(g_aks_file_handles[i]);
      g_aks_file_handles[i] = NULL;
    }
  }
  AksFileTableUnlock();
}

char *AksFileReadLine(int handle_id) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES)
    return NULL;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return NULL;
  }
  size_t cap = 256;
  size_t len = 0;
  char *buf = (char *)malloc(cap);
  if (!buf) {
    AksFileTableUnlock();
    return NULL;
  }
  buf[0] = '\0';
  while (fgets(buf + len, (int)(cap - len), f)) {
    size_t chunk_len = strlen(buf + len);
    len += chunk_len;
    if (len > 0 && buf[len - 1] == '\n') {
      break;
    }
    if (len + 1 >= cap) {
      cap *= 2;
      char *new_buf = (char *)realloc(buf, cap);
      if (!new_buf) {
        free(buf);
        AksFileTableUnlock();
        return NULL;
      }
      buf = new_buf;
    }
  }
  if (len == 0 && feof(f)) {
    free(buf);
    AksFileTableUnlock();
    return NULL;
  }
  while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
    buf[--len] = '\0';
  }
  AksFileTableUnlock();
  return buf;
}

char *AksFileReadBytes(int handle_id, size_t count, size_t *out_len) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES || count == 0) {
    if (out_len)
      *out_len = 0;
    return NULL;
  }
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    if (out_len)
      *out_len = 0;
    AksFileTableUnlock();
    return NULL;
  }
  char *buf = (char *)malloc(count + 1);
  if (!buf) {
    if (out_len)
      *out_len = 0;
    AksFileTableUnlock();
    return NULL;
  }
  size_t rb = fread(buf, 1, count, f);
  buf[rb] = '\0';
  if (out_len)
    *out_len = rb;
  if (rb == 0 && feof(f)) {
    free(buf);
    AksFileTableUnlock();
    return NULL;
  }
  AksFileTableUnlock();
  return buf;
}

int AksFileWrite(int handle_id, const char *data, size_t len) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES || !data)
    return 0;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return 0;
  }
  size_t wb = fwrite(data, 1, len, f);
  AksFileTableUnlock();
  return (wb == len) ? 1 : 0;
}

int AksFileWriteLine(int handle_id, const char *data, size_t len) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES || !data)
    return 0;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return 0;
  }
  fwrite(data, 1, len, f);
  fputc('\n', f);
  AksFileTableUnlock();
  return 1;
}

int AksFileSeek(int handle_id, long offset, int whence) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES)
    return 0;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return 0;
  }
  int c_whence = SEEK_SET;
  if (whence == 1)
    c_whence = SEEK_CUR;
  else if (whence == 2)
    c_whence = SEEK_END;
  int res = fseek(f, offset, c_whence);
  AksFileTableUnlock();
  return (res == 0) ? 1 : 0;
}

long AksFileTell(int handle_id) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES)
    return -1;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return -1;
  }
  long pos = ftell(f);
  AksFileTableUnlock();
  return pos;
}

int AksFileFlush(int handle_id) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES)
    return 0;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return 0;
  }
  int res = fflush(f);
  AksFileTableUnlock();
  return (res == 0) ? 1 : 0;
}

int AksFileEof(int handle_id) {
  if (handle_id < 0 || handle_id >= AKS_MAX_FILE_HANDLES)
    return 1;
  AksFileTableLock();
  FILE *f = g_aks_file_handles[handle_id];
  if (!f) {
    AksFileTableUnlock();
    return 1;
  }
  int is_eof = feof(f);
  AksFileTableUnlock();
  return is_eof ? 1 : 0;
}

static int CheckRawMemoryAllowed(VM *vm, const char *name) {
  if (!vm)
    return 0;
  if (vm->sandboxenabled) {
    fprintf(stderr, "Security error: '%s' disabled in sandbox mode\n", name);
    return 0;
  }
  if (vm->inrestrictedeval) {
    fprintf(stderr, "Security error: '%s' disabled in restricted eval mode\n",
            name);
    return 0;
  }
  if (!(vm->permissions & PERMFFI)) {
    fprintf(stderr, "Security error: raw memory/FFI permission denied for '%s'\n",
            name);
    return 0;
  }
  return 1;
}

int ExecuteStdlibOs(VM *vm, VMTask *task, const char *name, int argc,
                    AKSValue **stacktopptr) {
  int r = ExecuteStdlibOsSys(vm, task, name, argc, stacktopptr);
  if (r != 0)
    return r;
  r = ExecuteStdlibOsExt(vm, task, name, argc, stacktopptr);
  if (r != 0)
    return r;
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit =
      task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "FileSystemAppendText") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FileSystemAppendText() expects 2 "
                      "arguments (path, content)\n");
      return -1;
    }
    AKSValue cval = POP();
    AKSValue pval = POP();
    int ok = 0;
    if (ValKind(pval) == VALSTR && ValToStrPtr(pval) &&
        ValKind(cval) == VALSTR && ValToStrPtr(cval)) {
      FILE *f = fopen(ValToStrPtr(pval)->data, "ab");
      if (f) {
        fwrite(ValToStrPtr(cval)->data, 1, ValToStrPtr(cval)->len, f);
        fclose(f);
        ok = 1;
      }
    }
    ValFree(&cval);
    ValFree(&pval);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "time") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: time() expects 0 arguments, got %d\n",
              argc);
      return -1;
    }
    time_t t = time(NULL);
    PUSH(ValFloat((double)t));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "sleep") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: sleep() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    int ms = (int)(ValKind(arg) == VALINT ? ValToInt(arg)
                                          : (int64_t)ValToFloat(arg));
    ValFree(&arg);
    SleepMs(ms);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "exists") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(stderr,
              "Runtime error: exists() expects 1 or 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: exists() argument must be a string\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMREAD)) {
      fprintf(stderr, "Security error: read permission denied\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(arg)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "fs", "read", ValToStrPtr(arg)->data)) {
      fprintf(stderr, "Security error: invalid read capability for path\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    int ex = FileExists(ValToStrPtr(arg)->data);
    PUSH(ValBool(ex));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RemoveFile") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(stderr,
              "Runtime error: RemoveFile() expects 1 or 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr,
              "Runtime error: RemoveFile() argument must be a string\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (vm->inrestrictedeval) {
      fprintf(stderr,
              "Security error: rmfile() disabled in restricted eval mode\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMWRITE)) {
      fprintf(stderr, "Security error: write permission denied\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(arg)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "fs", "write", ValToStrPtr(arg)->data)) {
      fprintf(stderr, "Security error: invalid write capability for path\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    int status = remove(ValToStrPtr(arg)->data) == 0;
    PUSH(ValBool(status));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MakeDirectory") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: MakeDirectory() expects 1 or 2 arguments, got %d\n",
          argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr,
              "Runtime error: MakeDirectory() argument must be a string\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (vm->inrestrictedeval) {
      fprintf(stderr,
              "Security error: mkdir() disabled in restricted eval mode\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMWRITE)) {
      fprintf(stderr, "Security error: write permission denied\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!IsPathSafe(vm, ValToStrPtr(arg)->data)) {
      fprintf(stderr, "Security error: sandbox path traversal blocked\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "fs", "write", ValToStrPtr(arg)->data)) {
      fprintf(stderr, "Security error: invalid write capability for path\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    int status = NewDir(ValToStrPtr(arg)->data);
    PUSH(ValBool(status));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "GetEnv") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(stderr,
              "Runtime error: GetEnv() expects 1 or 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: GetEnv() argument must be a string\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMENV)) {
      fprintf(stderr, "Security error: env permission denied\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "env", "env", NULL)) {
      fprintf(stderr, "Security error: invalid env capability\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    const char *val = getenv(ValToStrPtr(arg)->data);
    if (val) {
      PUSH(ValStr(val));
    } else {
      PUSH(ValNull());
    }
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SetEnv") == 0) {
    AKSValue cap = ValNull();
    if (argc == 3) {
      cap = POP();
    } else if (argc != 2) {
      fprintf(stderr,
              "Runtime error: SetEnv() expects 2 or 3 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue val = POP();
    AKSValue nameval = POP();
    if (ValKind(nameval) != VALSTR || ValKind(val) != VALSTR) {
      fprintf(stderr, "Runtime error: SetEnv() arguments must be strings\n");
      ValFree(&val);
      ValFree(&nameval);
      ValFree(&cap);
      return -1;
    }
    if (vm->sandboxenabled) {
      fprintf(stderr, "Security error: modifying environment variables "
                      "disabled in sandbox mode\n");
      ValFree(&val);
      ValFree(&nameval);
      ValFree(&cap);
      return -1;
    }
    if (vm->inrestrictedeval) {
      fprintf(stderr,
              "Security error: setenv() disabled in restricted eval mode\n");
      ValFree(&val);
      ValFree(&nameval);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMENV)) {
      fprintf(stderr, "Security error: env permission denied\n");
      ValFree(&val);
      ValFree(&nameval);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "env", "env", NULL)) {
      fprintf(stderr, "Security error: invalid env capability\n");
      ValFree(&val);
      ValFree(&nameval);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);

    int status =
        SetEnvironmentVar(ValToStrPtr(nameval)->data, ValToStrPtr(val)->data);
    PUSH(ValBool(status));
    ValFree(&val);
    ValFree(&nameval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "date") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: date() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue fmtval = POP();
    AKSValue tsval = POP();
    if (ValKind(fmtval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: date() format argument must be a string\n");
      ValFree(&fmtval);
      ValFree(&tsval);
      return -1;
    }
    double tsdouble = ValKind(tsval) == VALFLOAT ? ValToFloat(tsval)
                                                 : (double)ValToInt(tsval);
    time_t t = (time_t)tsdouble;
    struct tm *timeinfo = localtime(&t);
    char buf[256];
    if (timeinfo &&
        strftime(buf, sizeof(buf), ValToStrPtr(fmtval)->data, timeinfo)) {
      PUSH(ValStr(buf));
    } else {
      PUSH(ValStr(""));
    }
    ValFree(&fmtval);
    ValFree(&tsval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "date_utc") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: date_utc() expects 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue fmtval = POP();
    AKSValue tsval = POP();
    if (ValKind(fmtval) != VALSTR) {
      fprintf(stderr,
              "Runtime error: date_utc() format argument must be a string\n");
      ValFree(&fmtval);
      ValFree(&tsval);
      return -1;
    }
    double tsdouble = ValKind(tsval) == VALFLOAT ? ValToFloat(tsval)
                                                 : (double)ValToInt(tsval);
    time_t t = (time_t)tsdouble;
    struct tm *timeinfo = gmtime(&t);
    char buf[256];
    if (timeinfo &&
        strftime(buf, sizeof(buf), ValToStrPtr(fmtval)->data, timeinfo)) {
      PUSH(ValStr(buf));
    } else {
      PUSH(ValStr(""));
    }
    ValFree(&fmtval);
    ValFree(&tsval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DateComponentsUtc") == 0 ||
      strcmp(name, "DateComponentsLocal") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: %s() expects 1 argument (timestamp)\n",
              name);
      return -1;
    }
    AKSValue tsval = POP();
    double tsdouble = ValKind(tsval) == VALFLOAT ? ValToFloat(tsval)
                                                 : (double)ValToInt(tsval);
    time_t t = (time_t)tsdouble;
    struct tm *ti =
        (strcmp(name, "DateComponentsUtc") == 0) ? gmtime(&t) : localtime(&t);
    AKSValue struct_val = ValStruct("DateParts");
    AKSStruct *s = ValToObj(struct_val);
    s->fieldcount = 7;
    s->fieldnames = malloc(7 * sizeof(char *));
    s->fieldvals = malloc(7 * sizeof(AKSValue));
    s->fieldnames[0] = strdup("year");
    s->fieldvals[0] = ValInt(ti ? ti->tm_year + 1900 : 1970);
    s->fieldnames[1] = strdup("month");
    s->fieldvals[1] = ValInt(ti ? ti->tm_mon + 1 : 1);
    s->fieldnames[2] = strdup("day");
    s->fieldvals[2] = ValInt(ti ? ti->tm_mday : 1);
    s->fieldnames[3] = strdup("hour");
    s->fieldvals[3] = ValInt(ti ? ti->tm_hour : 0);
    s->fieldnames[4] = strdup("minute");
    s->fieldvals[4] = ValInt(ti ? ti->tm_min : 0);
    s->fieldnames[5] = strdup("second");
    s->fieldvals[5] = ValInt(ti ? ti->tm_sec : 0);
    s->fieldnames[6] = strdup("weekday");
    s->fieldvals[6] = ValInt(ti ? ti->tm_wday : 0);
    ValFree(&tsval);
    PUSH(struct_val);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "platform") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: platform() expects 0 arguments, got %d\n",
              argc);
      return -1;
    }
#ifdef _WIN32
    PUSH(ValStr("windows"));
#elif __APPLE__
    PUSH(ValStr("macos"));
#elif __linux__
    PUSH(ValStr("linux"));
#else
    PUSH(ValStr("unknown"));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CurrentWorkingDirectory") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: CurrentWorkingDirectory() expects 0 arguments, "
              "got %d\n",
              argc);
      return -1;
    }
    char *dir = GetCwdStr();
    PUSH(ValStr(dir));
    free(dir);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FFILoad") == 0) {
    AKSValue cap = ValNull();
    if (argc == 2) {
      cap = POP();
    } else if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FFILoad() expects 1 or 2 arguments, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALSTR) {
      fprintf(stderr, "Runtime error: FFILoad() argument must be a string\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (vm->sandboxenabled) {
      fprintf(stderr, "Security error: FFI disabled in sandbox mode\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (vm->inrestrictedeval) {
      fprintf(stderr, "Security error: FFI disabled in restricted eval mode\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!(vm->permissions & PERMFFI)) {
      fprintf(stderr, "Security error: FFI permission denied\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    if (!ValidateCap(vm, cap, "ffi", "ffi", NULL)) {
      fprintf(stderr, "Security error: invalid FFI capability\n");
      ValFree(&arg);
      ValFree(&cap);
      return -1;
    }
    ValFree(&cap);
    int64_t libhandle = 0;
#ifdef _WIN32
    libhandle = (int64_t)LoadLibraryA(ValToStrPtr(arg)->data);
#else
    libhandle = (int64_t)dlopen(ValToStrPtr(arg)->data, RTLD_LAZY);
#endif
    PUSH(ValInt(libhandle));
    ValFree(&arg);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FFIFree") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FFIFree() expects 1 argument, got %d\n",
              argc);
      return -1;
    }
    AKSValue arg = POP();
    if (ValKind(arg) != VALINT) {
      fprintf(stderr, "Runtime error: FFIFree() handle must be an integer\n");
      return -1;
    }
    int64_t libhandle = ValToInt(arg);
    if (libhandle != 0) {
#ifdef _WIN32
      FreeLibrary((HMODULE)libhandle);
#else
      dlclose((void *)libhandle);
#endif
    }
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FFICall") == 0) {
    if (argc != 4) {
      fprintf(stderr,
              "Runtime error: FFICall() expects 4 arguments (handle, "
              "symbolname, signature, argsarr), got %d\n",
              argc);
      return -1;
    }
    AKSValue argsarrval = POP();
    AKSValue sigval = POP();
    AKSValue symval = POP();
    AKSValue handleval = POP();

    if (ValKind(handleval) != VALINT || ValKind(symval) != VALSTR ||
        ValKind(sigval) != VALSTR || ValKind(argsarrval) != VALARR) {
      fprintf(stderr, "Runtime error: FFICall() invalid argument types\n");
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&symval);
      ValFree(&handleval);
      return -1;
    }

    int64_t handle = ValToInt(handleval);
    const char *symbolname = ValToStrPtr(symval)->data;
    const char *sig = ValToStrPtr(sigval)->data;
    AKSArray *argsarr = ValToArr(argsarrval);

    if (handle == 0) {
      fprintf(stderr, "Runtime error: FFICall() library handle is null\n");
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&symval);
      ValFree(&handleval);
      return -1;
    }

    void *proc = NULL;
#ifdef _WIN32
    proc = (void *)GetProcAddress((HMODULE)handle, symbolname);
#else
    proc = dlsym((void *)handle, symbolname);
#endif
    if (!proc) {
      fprintf(stderr, "Runtime error: FFICall() symbol '%s' not found\n",
              symbolname);
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&symval);
      ValFree(&handleval);
      return -1;
    }

    char paramtypes[16];
    int paramcount = 0;
    char rettype = sig[0];
    const char *psig = strchr(sig, '(');
    if (psig) {
      psig++;
      while (*psig && *psig != ')') {
        char t = *psig++;
        if (t == 'i' || t == 's' || t == 'p') {
          paramtypes[paramcount++] = 'i';
        } else if (t == 'd' || t == 'f') {
          paramtypes[paramcount++] = 'd';
        }
      }
    }

    if (paramcount != argsarr->count) {
      fprintf(stderr,
              "Runtime error: FFICall() signature expects %d arguments, but "
              "arguments array has %d elements\n",
              paramcount, argsarr->count);
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&symval);
      ValFree(&handleval);
      return -1;
    }

    union FFIVal {
      int64_t i;
      double d;
    } ffiargs[6];
    int mask = 0;

    for (int i = 0; i < paramcount && i < 6; i++) {
      AKSValue v = argsarr->items[i];
      if (paramtypes[i] == 'i') {
        if (ValKind(v) == VALSTR) {
          ffiargs[i].i = (int64_t)ValToStrPtr(v)->data;
        } else if (ValKind(v) == VALINT) {
          ffiargs[i].i = ValToInt(v);
        } else if (ValKind(v) == VALNULL) {
          ffiargs[i].i = 0;
        } else if (ValKind(v) == VALBOOL) {
          ffiargs[i].i = ValToBool(v);
        } else {
          ffiargs[i].i = 0;
        }
      } else {
        if (ValKind(v) == VALFLOAT) {
          ffiargs[i].d = ValToFloat(v);
          mask |= (1 << i);
        } else if (ValKind(v) == VALINT) {
          ffiargs[i].d = (double)ValToInt(v);
          mask |= (1 << i);
        } else {
          ffiargs[i].d = 0.0;
          mask |= (1 << i);
        }
      }
    }

    union FFIVal retval;
    retval.i = 0;

    if (paramcount == 0) {
      if (rettype == 'd' || rettype == 'f') {
        retval.d = ((double (*)(void))proc)();
      } else {
        retval.i = ((int64_t (*)(void))proc)();
      }
    } else if (paramcount == 1) {
      if (mask == 0) {
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(int64_t))proc)(ffiargs[0].i);
        else
          retval.i = ((int64_t (*)(int64_t))proc)(ffiargs[0].i);
      } else {
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(double))proc)(ffiargs[0].d);
        else
          retval.i = ((int64_t (*)(double))proc)(ffiargs[0].d);
      }
    } else if (paramcount == 2) {
      switch (mask) {
      case 0:
        if (rettype == 'd' || rettype == 'f')
          retval.d =
              ((double (*)(int64_t, int64_t))proc)(ffiargs[0].i, ffiargs[1].i);
        else
          retval.i =
              ((int64_t (*)(int64_t, int64_t))proc)(ffiargs[0].i, ffiargs[1].i);
        break;
      case 1:
        if (rettype == 'd' || rettype == 'f')
          retval.d =
              ((double (*)(double, int64_t))proc)(ffiargs[0].d, ffiargs[1].i);
        else
          retval.i =
              ((int64_t (*)(double, int64_t))proc)(ffiargs[0].d, ffiargs[1].i);
        break;
      case 2:
        if (rettype == 'd' || rettype == 'f')
          retval.d =
              ((double (*)(int64_t, double))proc)(ffiargs[0].i, ffiargs[1].d);
        else
          retval.i =
              ((int64_t (*)(int64_t, double))proc)(ffiargs[0].i, ffiargs[1].d);
        break;
      case 3:
        if (rettype == 'd' || rettype == 'f')
          retval.d =
              ((double (*)(double, double))proc)(ffiargs[0].d, ffiargs[1].d);
        else
          retval.i =
              ((int64_t (*)(double, double))proc)(ffiargs[0].d, ffiargs[1].d);
        break;
      }
    } else if (paramcount == 3) {
      switch (mask) {
      case 0:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(int64_t, int64_t, int64_t))proc)(
              ffiargs[0].i, ffiargs[1].i, ffiargs[2].i);
        else
          retval.i = ((int64_t (*)(int64_t, int64_t, int64_t))proc)(
              ffiargs[0].i, ffiargs[1].i, ffiargs[2].i);
        break;
      case 7:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(double, double, double))proc)(
              ffiargs[0].d, ffiargs[1].d, ffiargs[2].d);
        else
          retval.i = ((int64_t (*)(double, double, double))proc)(
              ffiargs[0].d, ffiargs[1].d, ffiargs[2].d);
        break;
      default:
        if (rettype == 'd' || rettype == 'f') {
          retval.d = ((double (*)(double, double, double))proc)(
              (mask & 1) ? ffiargs[0].d : (double)ffiargs[0].i,
              (mask & 2) ? ffiargs[1].d : (double)ffiargs[1].i,
              (mask & 4) ? ffiargs[2].d : (double)ffiargs[2].i);
        } else {
          retval.i = ((int64_t (*)(int64_t, int64_t, int64_t))proc)(
              (mask & 1) ? (int64_t)ffiargs[0].d : ffiargs[0].i,
              (mask & 2) ? (int64_t)ffiargs[1].d : ffiargs[1].i,
              (mask & 4) ? (int64_t)ffiargs[2].d : ffiargs[2].i);
        }
        break;
      }
    } else {
      if (rettype == 'd' || rettype == 'f') {
        retval.d = ((double (*)(double, double, double, double))proc)(
            (mask & 1) ? ffiargs[0].d : (double)ffiargs[0].i,
            (mask & 2) ? ffiargs[1].d : (double)ffiargs[1].i,
            (mask & 4) ? ffiargs[2].d : (double)ffiargs[2].i,
            (mask & 8) ? ffiargs[3].d : (double)ffiargs[3].i);
      } else {
        retval.i = ((int64_t (*)(int64_t, int64_t, int64_t, int64_t))proc)(
            (mask & 1) ? (int64_t)ffiargs[0].d : ffiargs[0].i,
            (mask & 2) ? (int64_t)ffiargs[1].d : ffiargs[1].i,
            (mask & 4) ? (int64_t)ffiargs[2].d : ffiargs[2].i,
            (mask & 8) ? (int64_t)ffiargs[3].d : ffiargs[3].i);
      }
    }

    if (rettype == 'v') {
      PUSH(ValNull());
    } else if (rettype == 'd' || rettype == 'f') {
      PUSH(ValFloat(retval.d));
    } else if (rettype == 's') {
      PUSH(ValStr((const char *)retval.i));
    } else {
      PUSH(ValInt(retval.i));
    }

    ValFree(&argsarrval);
    ValFree(&sigval);
    ValFree(&symval);
    ValFree(&handleval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "COMCall") == 0) {
    if (argc != 4) {
      fprintf(stderr,
              "Runtime error: COMCall() expects 4 arguments (interface_ptr, "
              "method_index, signature, argsarr), got %d\n",
              argc);
      return -1;
    }
    AKSValue argsarrval = POP();
    AKSValue sigval = POP();
    AKSValue idxval = POP();
    AKSValue ptrval = POP();

    if ((ValKind(ptrval) != VALINT && ValKind(ptrval) != VALNULL) ||
        ValKind(idxval) != VALINT || ValKind(sigval) != VALSTR ||
        ValKind(argsarrval) != VALARR) {
      fprintf(stderr, "Runtime error: COMCall() invalid argument types\n");
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&idxval);
      ValFree(&ptrval);
      return -1;
    }

    void *interface_ptr = (void *)ValToInt(ptrval);
    int method_index = (int)ValToInt(idxval);
    const char *sig = ValToStrPtr(sigval)->data;
    AKSArray *argsarr = ValToArr(argsarrval);

    if (!interface_ptr) {
      fprintf(stderr, "Runtime error: COMCall() interface pointer is null\n");
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&idxval);
      ValFree(&ptrval);
      return -1;
    }

    void **vtable = *(void ***)interface_ptr;
    void *proc = vtable[method_index];
    if (!proc) {
      fprintf(
          stderr,
          "Runtime error: COMCall() method at index %d not found in vtable\n",
          method_index);
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&idxval);
      ValFree(&ptrval);
      return -1;
    }

    char paramtypes[16];
    int paramcount = 0;
    char rettype = sig[0];
    const char *psig = strchr(sig, '(');
    if (psig) {
      psig++;
      while (*psig && *psig != ')') {
        char t = *psig++;
        if (t == 'i' || t == 's' || t == 'p') {
          paramtypes[paramcount++] = 'i';
        } else if (t == 'd' || t == 'f') {
          paramtypes[paramcount++] = 'd';
        }
      }
    }

    if (paramcount != argsarr->count) {
      fprintf(stderr,
              "Runtime error: COMCall() signature expects %d arguments, but "
              "arguments array has %d elements\n",
              paramcount, argsarr->count);
      ValFree(&argsarrval);
      ValFree(&sigval);
      ValFree(&idxval);
      ValFree(&ptrval);
      return -1;
    }

    union FFIVal {
      int64_t i;
      double d;
    } ffiargs[6];
    int mask = 0;

    for (int i = 0; i < paramcount && i < 6; i++) {
      AKSValue v = argsarr->items[i];
      if (paramtypes[i] == 'i') {
        if (ValKind(v) == VALSTR) {
          ffiargs[i].i = (int64_t)ValToStrPtr(v)->data;
        } else if (ValKind(v) == VALINT) {
          ffiargs[i].i = ValToInt(v);
        } else if (ValKind(v) == VALNULL) {
          ffiargs[i].i = 0;
        } else if (ValKind(v) == VALBOOL) {
          ffiargs[i].i = ValToBool(v);
        } else {
          ffiargs[i].i = 0;
        }
      } else {
        if (ValKind(v) == VALFLOAT) {
          ffiargs[i].d = ValToFloat(v);
          mask |= (1 << i);
        } else if (ValKind(v) == VALINT) {
          ffiargs[i].d = (double)ValToInt(v);
          mask |= (1 << i);
        } else {
          ffiargs[i].d = 0.0;
          mask |= (1 << i);
        }
      }
    }

    union FFIVal retval;
    retval.i = 0;

    if (paramcount == 0) {
      if (rettype == 'd' || rettype == 'f') {
        retval.d = ((double (*)(void *))proc)(interface_ptr);
      } else {
        retval.i = ((int64_t (*)(void *))proc)(interface_ptr);
      }
    } else if (paramcount == 1) {
      if (mask == 0) {
        if (rettype == 'd' || rettype == 'f')
          retval.d =
              ((double (*)(void *, int64_t))proc)(interface_ptr, ffiargs[0].i);
        else
          retval.i =
              ((int64_t (*)(void *, int64_t))proc)(interface_ptr, ffiargs[0].i);
      } else {
        if (rettype == 'd' || rettype == 'f')
          retval.d =
              ((double (*)(void *, double))proc)(interface_ptr, ffiargs[0].d);
        else
          retval.i =
              ((int64_t (*)(void *, double))proc)(interface_ptr, ffiargs[0].d);
      }
    } else if (paramcount == 2) {
      switch (mask) {
      case 0:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(void *, int64_t, int64_t))proc)(
              interface_ptr, ffiargs[0].i, ffiargs[1].i);
        else
          retval.i = ((int64_t (*)(void *, int64_t, int64_t))proc)(
              interface_ptr, ffiargs[0].i, ffiargs[1].i);
        break;
      case 1:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(void *, double, int64_t))proc)(
              interface_ptr, ffiargs[0].d, ffiargs[1].i);
        else
          retval.i = ((int64_t (*)(void *, double, int64_t))proc)(
              interface_ptr, ffiargs[0].d, ffiargs[1].i);
        break;
      case 2:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(void *, int64_t, double))proc)(
              interface_ptr, ffiargs[0].i, ffiargs[1].d);
        else
          retval.i = ((int64_t (*)(void *, int64_t, double))proc)(
              interface_ptr, ffiargs[0].i, ffiargs[1].d);
        break;
      case 3:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(void *, double, double))proc)(
              interface_ptr, ffiargs[0].d, ffiargs[1].d);
        else
          retval.i = ((int64_t (*)(void *, double, double))proc)(
              interface_ptr, ffiargs[0].d, ffiargs[1].d);
        break;
      }
    } else if (paramcount == 3) {
      switch (mask) {
      case 0:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(void *, int64_t, int64_t, int64_t))proc)(
              interface_ptr, ffiargs[0].i, ffiargs[1].i, ffiargs[2].i);
        else
          retval.i = ((int64_t (*)(void *, int64_t, int64_t, int64_t))proc)(
              interface_ptr, ffiargs[0].i, ffiargs[1].i, ffiargs[2].i);
        break;
      case 7:
        if (rettype == 'd' || rettype == 'f')
          retval.d = ((double (*)(void *, double, double, double))proc)(
              interface_ptr, ffiargs[0].d, ffiargs[1].d, ffiargs[2].d);
        else
          retval.i = ((int64_t (*)(void *, double, double, double))proc)(
              interface_ptr, ffiargs[0].d, ffiargs[1].d, ffiargs[2].d);
        break;
      default:
        if (rettype == 'd' || rettype == 'f') {
          retval.d = ((double (*)(void *, double, double, double))proc)(
              interface_ptr, (mask & 1) ? ffiargs[0].d : (double)ffiargs[0].i,
              (mask & 2) ? ffiargs[1].d : (double)ffiargs[1].i,
              (mask & 4) ? ffiargs[2].d : (double)ffiargs[2].i);
        } else {
          retval.i = ((int64_t (*)(void *, int64_t, int64_t, int64_t))proc)(
              interface_ptr, (mask & 1) ? (int64_t)ffiargs[0].d : ffiargs[0].i,
              (mask & 2) ? (int64_t)ffiargs[1].d : ffiargs[1].i,
              (mask & 4) ? (int64_t)ffiargs[2].d : ffiargs[2].i);
        }
        break;
      }
    } else {
      if (rettype == 'd' || rettype == 'f') {
        retval.d = ((double (*)(void *, double, double, double, double))proc)(
            interface_ptr, (mask & 1) ? ffiargs[0].d : (double)ffiargs[0].i,
            (mask & 2) ? ffiargs[1].d : (double)ffiargs[1].i,
            (mask & 4) ? ffiargs[2].d : (double)ffiargs[2].i,
            (mask & 8) ? ffiargs[3].d : (double)ffiargs[3].i);
      } else {
        retval.i =
            ((int64_t (*)(void *, int64_t, int64_t, int64_t, int64_t))proc)(
                interface_ptr,
                (mask & 1) ? (int64_t)ffiargs[0].d : ffiargs[0].i,
                (mask & 2) ? (int64_t)ffiargs[1].d : ffiargs[1].i,
                (mask & 4) ? (int64_t)ffiargs[2].d : ffiargs[2].i,
                (mask & 8) ? (int64_t)ffiargs[3].d : ffiargs[3].i);
      }
    }

    if (rettype == 'v') {
      PUSH(ValNull());
    } else if (rettype == 'd' || rettype == 'f') {
      PUSH(ValFloat(retval.d));
    } else if (rettype == 's') {
      PUSH(ValStr((const char *)retval.i));
    } else {
      PUSH(ValInt(retval.i));
    }

    ValFree(&argsarrval);
    ValFree(&sigval);
    ValFree(&idxval);
    ValFree(&ptrval);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioWrite8") == 0) {
    if (argc < 2)
      return -1;
    uint8_t val = (uint8_t)ValToInt(POP());
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    *(volatile uint8_t *)addr = val;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioRead8") == 0) {
    if (argc < 1)
      return -1;
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    uint8_t val = *(volatile uint8_t *)addr;
    PUSH(ValInt(val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioWrite16") == 0) {
    if (argc < 2)
      return -1;
    uint16_t val = (uint16_t)ValToInt(POP());
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    *(volatile uint16_t *)addr = val;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioRead16") == 0) {
    if (argc < 1)
      return -1;
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    uint16_t val = *(volatile uint16_t *)addr;
    PUSH(ValInt(val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioWrite32") == 0) {
    if (argc < 2)
      return -1;
    uint32_t val = (uint32_t)ValToInt(POP());
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    *(volatile uint32_t *)addr = val;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioRead32") == 0) {
    if (argc < 1)
      return -1;
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    uint32_t val = *(volatile uint32_t *)addr;
    PUSH(ValInt((int64_t)val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioWrite64") == 0 || strcmp(name, "VolatileWrite") == 0) {
    if (argc < 2)
      return -1;
    uint64_t val = (uint64_t)ValToInt(POP());
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    *(volatile uint64_t *)addr = val;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MmioRead64") == 0 || strcmp(name, "VolatileRead") == 0) {
    if (argc < 1)
      return -1;
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0)
      return -1;
    uint64_t val = *(volatile uint64_t *)addr;
    PUSH(ValInt((int64_t)val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FreestandingMemSet") == 0) {
    if (argc < 3)
      return -1;
    int count = (int)ValToInt(POP());
    uint8_t byte_val = (uint8_t)ValToInt(POP());
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || addr == 0 || count < 0)
      return -1;
    volatile uint8_t *p = (volatile uint8_t *)addr;
    for (int i = 0; i < count; i++) {
      p[i] = byte_val;
    }
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FreestandingMemCopy") == 0) {
    if (argc < 3)
      return -1;
    int count = (int)ValToInt(POP());
    uintptr_t src_addr = (uintptr_t)ValToInt(POP());
    uintptr_t dst_addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || src_addr == 0 || dst_addr == 0 ||
        count < 0)
      return -1;
    volatile uint8_t *dst = (volatile uint8_t *)dst_addr;
    const volatile uint8_t *src = (const volatile uint8_t *)src_addr;
    for (int i = 0; i < count; i++) {
      dst[i] = src[i];
    }
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FreestandingAlloc") == 0) {
    if (argc < 1)
      return -1;
    int64_t raw_sz = ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name) || raw_sz < 0)
      return -1;
    size_t size = (size_t)raw_sz;
    void *ptr = calloc(1, size > 0 ? size : 1);
    PUSH(ValInt((int64_t)(uintptr_t)ptr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FreestandingFree") == 0) {
    if (argc < 1)
      return -1;
    uintptr_t addr = (uintptr_t)ValToInt(POP());
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
    if (addr)
      free((void *)addr);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuNop") == 0) {
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
    __nop();
#elif defined(__GNUC__)
    __asm__ __volatile__("nop");
#endif
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuPause") == 0) {
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
    _mm_pause();
#elif defined(_MSC_VER) && (defined(_M_ARM64) || defined(_M_ARM))
    __yield();
#elif defined(__GNUC__) || defined(__clang__)
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("pause");
#elif defined(__aarch64__) || defined(__arm64__) || defined(__arm__)
    __asm__ __volatile__("yield");
#else
    /* spin-loop hint fallback */
#endif
#endif
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuHalt") == 0) {
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
#if defined(_WIN32)
    Sleep(1);
#else
    usleep(1000);
#endif
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "InPort8") == 0 || strcmp(name, "InPortByte") == 0 ||
      strcmp(name, "InPort16") == 0 || strcmp(name, "InPort32") == 0) {
    if (argc < 1)
      return -1;
    (void)POP();
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
    PUSH(ValInt(0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OutPort8") == 0 || strcmp(name, "OutPortByte") == 0 ||
      strcmp(name, "OutPort16") == 0 || strcmp(name, "OutPort32") == 0) {
    if (argc < 2)
      return -1;
    (void)POP();
    (void)POP();
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuCli") == 0 || strcmp(name, "CpuSti") == 0) {
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuLidt") == 0 || strcmp(name, "CpuLgdt") == 0 ||
      strcmp(name, "CpuWriteCr3") == 0) {
    if (argc < 1)
      return -1;
    (void)POP();
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuReadCr3") == 0) {
    if (!CheckRawMemoryAllowed(vm, name))
      return -1;
    PUSH(ValInt(0x1000));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "VgaPrintChar") == 0) {
    if (argc < 4)
      return -1;
    (void)POP();
    (void)POP();
    (void)POP();
    (void)POP();
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SerialWrite") == 0) {
    if (argc < 2)
      return -1;
    (void)POP();
    (void)POP();
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CImportParseHeaderC") == 0) {
    if (argc < 1)
      return -1;
    AKSValue path_or_src = POP();
    if (ValKind(path_or_src) != VALSTR) {
      ValFree(&path_or_src);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    const char *raw_input = ValToStrPtr(path_or_src)->data;
    char *header_text = NULL;
    FILE *f = fopen(raw_input, "rb");
    if (f) {
      fseek(f, 0, SEEK_END);
      long sz = ftell(f);
      if (sz < 0)
        sz = 0;
      fseek(f, 0, SEEK_SET);
      header_text = (char *)malloc((size_t)sz + 1);
      if (header_text) {
        size_t nr = fread(header_text, 1, (size_t)sz, f);
        header_text[nr] = '\0';
      }
      fclose(f);
    } else {
      header_text = strdup(raw_input);
    }
    ValFree(&path_or_src);

    if (!header_text) {
      PUSH(ValStruct("CHeader"));
      *stacktopptr = stacktop;
      return 1;
    }

    size_t len = strlen(header_text);
    char *clean = (char *)malloc(len + 1);
    size_t c_idx = 0;
    int in_scomment = 0, in_bcomment = 0;
    for (size_t i = 0; i < len; i++) {
      if (in_scomment) {
        if (header_text[i] == '\n')
          in_scomment = 0;
        continue;
      }
      if (in_bcomment) {
        if (header_text[i] == '*' && i + 1 < len && header_text[i + 1] == '/') {
          in_bcomment = 0;
          i++;
        }
        continue;
      }
      if (header_text[i] == '/' && i + 1 < len && header_text[i + 1] == '/') {
        in_scomment = 1;
        i++;
        continue;
      }
      if (header_text[i] == '/' && i + 1 < len && header_text[i + 1] == '*') {
        in_bcomment = 1;
        i++;
        continue;
      }
      if (header_text[i] == '#') {
        while (i < len && header_text[i] != '\n')
          i++;
        continue;
      }
      clean[c_idx++] = (header_text[i] == '\n' || header_text[i] == '\r' ||
                        header_text[i] == '\t')
                           ? ' '
                           : header_text[i];
    }
    clean[c_idx] = '\0';
    free(header_text);

    AKSValue res_struct = ValStruct("CHeader");
    AKSStruct *st = ValToObj(res_struct);
    st->fieldcount = 0;
    st->fieldnames = NULL;
    st->fieldvals = NULL;

    char *p = clean;
    while (*p) {
      char *semi = strchr(p, ';');
      if (!semi)
        break;
      *semi = '\0';
      char *decl = p;
      p = semi + 1;

      while (*decl && isspace((unsigned char)*decl))
        decl++;
      char *dend = decl + strlen(decl);
      while (dend > decl && isspace((unsigned char)*(dend - 1))) {
        *(--dend) = '\0';
      }

      char *lparen = strchr(decl, '(');
      char *rparen = strrchr(decl, ')');
      if (lparen && rparen && lparen < rparen) {
        *lparen = '\0';
        *rparen = '\0';
        char *params_str = lparen + 1;

        char *name_end = decl + strlen(decl);
        while (name_end > decl && isspace((unsigned char)*(name_end - 1))) {
          *(--name_end) = '\0';
        }
        char *name_start = name_end;
        while (name_start > decl &&
               (isalnum((unsigned char)*(name_start - 1)) ||
                *(name_start - 1) == '_')) {
          name_start--;
        }

        if (name_start < name_end &&
            (isalpha((unsigned char)*name_start) || *name_start == '_')) {
          char fn_name[128];
          size_t fn_len = name_end - name_start;
          if (fn_len >= sizeof(fn_name))
            fn_len = sizeof(fn_name) - 1;
          memcpy(fn_name, name_start, fn_len);
          fn_name[fn_len] = '\0';

          char ret_type[128] = "int";
          size_t ret_len = name_start - decl;
          if (ret_len > 0) {
            if (ret_len >= sizeof(ret_type))
              ret_len = sizeof(ret_type) - 1;
            memcpy(ret_type, decl, ret_len);
            ret_type[ret_len] = '\0';
          }

          char ret_sig = 'i';
          if (strstr(ret_type, "double") || strstr(ret_type, "float"))
            ret_sig = 'd';
          else if (strstr(ret_type, "void"))
            ret_sig = 'v';
          else if (strstr(ret_type, "char*") || strstr(ret_type, "char *"))
            ret_sig = 's';
          else if (strchr(ret_type, '*'))
            ret_sig = 'p';

          char param_sigs[32];
          int param_count = 0;
          char *tok = strtok(params_str, ",");
          while (tok && param_count < 16) {
            while (*tok && isspace((unsigned char)*tok))
              tok++;
            if (strcmp(tok, "void") == 0) {
              tok = strtok(NULL, ",");
              continue;
            }
            if (strstr(tok, "double") || strstr(tok, "float")) {
              param_sigs[param_count++] = 'd';
            } else if (strstr(tok, "char*") || strstr(tok, "char *")) {
              param_sigs[param_count++] = 's';
            } else if (strchr(tok, '*')) {
              param_sigs[param_count++] = 'p';
            } else {
              param_sigs[param_count++] = 'i';
            }
            tok = strtok(NULL, ",");
          }
          param_sigs[param_count] = '\0';

          char sig_buf[64];
          snprintf(sig_buf, sizeof(sig_buf), "%c(%s)", ret_sig, param_sigs);

          st->fieldcount++;
          st->fieldnames =
              (char **)realloc(st->fieldnames, st->fieldcount * sizeof(char *));
          st->fieldvals = (AKSValue *)realloc(
              st->fieldvals, st->fieldcount * sizeof(AKSValue));
          st->fieldnames[st->fieldcount - 1] = strdup(fn_name);
          st->fieldvals[st->fieldcount - 1] = ValStr(sig_buf);
        }
      }
    }
    free(clean);

    PUSH(res_struct);
    *stacktopptr = stacktop;
    return 1;
  }

#undef PUSH
#undef POP
  return 0;
}
