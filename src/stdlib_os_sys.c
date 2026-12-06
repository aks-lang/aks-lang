// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "stdlib_os_internal.h"
#include "effect_replay.h"

int ExecuteStdlibOsSys(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "MMapOpen") == 0) {
    if (argc != 3) {
      fprintf(
          stderr,
          "Runtime error: MMapOpen() expects 3 arguments (path, mode, size)\n");
      return -1;
    }
    AKSValue size_val = POP();
    AKSValue mode_val = POP();
    AKSValue path_val = POP();

    int64_t size = ValToInt(size_val);
    if (size <= 0)
      size = 4096;

    void *pBuf = NULL;
    int is_anon = 1;
#ifdef _WIN32
    HANDLE hFile = INVALID_HANDLE_VALUE;
    HANDLE hMap = NULL;
    if (ValKind(path_val) == VALSTR && ValToStrPtr(path_val)->len > 0) {
      const char *path = ValToStrPtr(path_val)->data;
      is_anon = 0;
      hFile = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL, NULL);
      if (hFile != INVALID_HANDLE_VALUE) {
        hMap =
            CreateFileMappingA(hFile, NULL, PAGE_READWRITE, (DWORD)(size >> 32),
                               (DWORD)(size & 0xFFFFFFFF), NULL);
        if (hMap) {
          pBuf = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, (SIZE_T)size);
        }
      }
    } else {
      hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                (DWORD)(size >> 32), (DWORD)(size & 0xFFFFFFFF),
                                NULL);
      if (hMap) {
        pBuf = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, (SIZE_T)size);
      }
    }
#else
    int fd = -1;
    if (ValKind(path_val) == VALSTR && ValToStrPtr(path_val)->len > 0) {
      const char *path = ValToStrPtr(path_val)->data;
      is_anon = 0;
      fd = AksPosixOpen(path, O_RDWR | O_CREAT, 0666);
      if (fd >= 0 && ftruncate(fd, size) != 0) {
        /* best-effort sizing */
      }
    }
    pBuf = mmap(NULL, size, PROT_READ | PROT_WRITE,
                (fd == -1 ? (MAP_ANONYMOUS | MAP_SHARED) : MAP_SHARED), fd, 0);
    if (pBuf == MAP_FAILED)
      pBuf = NULL;
#endif
    ValFree(&path_val);
    ValFree(&mode_val);
    ValFree(&size_val);

    if (!pBuf) {
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }

    AKSValue handle = ValStruct("MMapHandle");
    AKSStruct *s = ValToObj(handle);
    s->fieldcount = 5;
    s->fieldnames = malloc(5 * sizeof(char *));
    s->fieldvals = malloc(5 * sizeof(AKSValue));
    s->fieldnames[0] = strdup("ptr");
    s->fieldvals[0] = ValInt((int64_t)(uintptr_t)pBuf);
    s->fieldnames[1] = strdup("handle");
#ifdef _WIN32
    s->fieldvals[1] = ValInt((int64_t)(uintptr_t)hMap);
#else
    s->fieldvals[1] = ValInt((int64_t)fd);
#endif
    s->fieldnames[2] = strdup("file_handle");
#ifdef _WIN32
    s->fieldvals[2] = ValInt((int64_t)(uintptr_t)hFile);
#else
    s->fieldvals[2] = ValInt((int64_t)fd);
#endif
    s->fieldnames[3] = strdup("size");
    s->fieldvals[3] = ValInt(size);
    s->fieldnames[4] = strdup("is_anon");
    s->fieldvals[4] = ValBool(is_anon);

    PUSH(handle);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MMapRead") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: MMapRead() expects 3 arguments (handle, "
                      "offset, length)\n");
      return -1;
    }
    AKSValue len_val = POP();
    AKSValue off_val = POP();
    AKSValue h_val = POP();
    int64_t offset = ValToInt(off_val);
    int64_t length = ValToInt(len_val);

    void *pBuf = NULL;
    int64_t max_size = 0;
    if (ValKind(h_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(h_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0)
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
        if (strcmp(s->fieldnames[i], "size") == 0)
          max_size = ValToInt(s->fieldvals[i]);
      }
    }

    if (!pBuf || offset < 0 || offset >= max_size || length <= 0) {
      ValFree(&h_val);
      ValFree(&off_val);
      ValFree(&len_val);
      PUSH(ValStr(""));
      *stacktopptr = stacktop;
      return 1;
    }

    if (offset + length > max_size)
      length = max_size - offset;
    char *data_ptr = (char *)pBuf + offset;
    AKSValue str_res = ValStrLen(data_ptr, (int)length);

    ValFree(&h_val);
    ValFree(&off_val);
    ValFree(&len_val);
    PUSH(str_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MMapWrite") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: MMapWrite() expects 3 arguments (handle, "
                      "offset, data)\n");
      return -1;
    }
    AKSValue data_val = POP();
    AKSValue off_val = POP();
    AKSValue h_val = POP();
    int64_t offset = ValToInt(off_val);

    void *pBuf = NULL;
    int64_t max_size = 0;
    if (ValKind(h_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(h_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0)
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
        if (strcmp(s->fieldnames[i], "size") == 0)
          max_size = ValToInt(s->fieldvals[i]);
      }
    }

    int written = 0;
    if (pBuf && ValKind(data_val) == VALSTR && offset >= 0 &&
        offset < max_size) {
      const char *data = ValToStrPtr(data_val)->data;
      int data_len = ValToStrPtr(data_val)->len;
      if (offset + data_len > max_size)
        data_len = (int)(max_size - offset);
      memcpy((char *)pBuf + offset, data, data_len);
      written = data_len;
    }

    ValFree(&h_val);
    ValFree(&off_val);
    ValFree(&data_val);
    PUSH(ValInt(written));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MMapReadByte") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MMapReadByte() expects 2 arguments "
                      "(handle, offset)\n");
      return -1;
    }
    AKSValue off_val = POP();
    AKSValue h_val = POP();
    int64_t offset = ValToInt(off_val);
    void *pBuf = NULL;
    int64_t max_size = 0;
    if (ValKind(h_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(h_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0)
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
        if (strcmp(s->fieldnames[i], "size") == 0)
          max_size = ValToInt(s->fieldvals[i]);
      }
    }
    int byte_val = 0;
    if (pBuf && offset >= 0 && offset < max_size) {
      byte_val = (int)((unsigned char *)pBuf)[offset];
    }
    ValFree(&h_val);
    ValFree(&off_val);
    PUSH(ValInt(byte_val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MMapWriteByte") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: MMapWriteByte() expects 3 arguments "
                      "(handle, offset, byte_val)\n");
      return -1;
    }
    AKSValue b_val = POP();
    AKSValue off_val = POP();
    AKSValue h_val = POP();
    int64_t offset = ValToInt(off_val);
    int64_t byte_val = ValToInt(b_val);
    void *pBuf = NULL;
    int64_t max_size = 0;
    if (ValKind(h_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(h_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0)
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
        if (strcmp(s->fieldnames[i], "size") == 0)
          max_size = ValToInt(s->fieldvals[i]);
      }
    }
    if (pBuf && offset >= 0 && offset < max_size) {
      ((unsigned char *)pBuf)[offset] = (unsigned char)byte_val;
    }
    ValFree(&h_val);
    ValFree(&off_val);
    ValFree(&b_val);
    PUSH(ValInt(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MMapFlush") == 0) {
    if (argc != 1 && argc != 3) {
      fprintf(stderr, "Runtime error: MMapFlush() expects 1 or 3 arguments\n");
      return -1;
    }
    int64_t length = 0;
    int64_t offset = 0;
    if (argc == 3) {
      AKSValue len_v = POP();
      AKSValue off_v = POP();
      length = ValToInt(len_v);
      offset = ValToInt(off_v);
      ValFree(&len_v);
      ValFree(&off_v);
    }
    AKSValue h_val = POP();
    void *pBuf = NULL;
    int64_t size = 0;
    if (ValKind(h_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(h_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0)
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
        if (strcmp(s->fieldnames[i], "size") == 0)
          size = ValToInt(s->fieldvals[i]);
      }
    }
    if (length == 0)
      length = size;
#ifdef _WIN32
    if (pBuf)
      FlushViewOfFile((char *)pBuf + offset, (SIZE_T)length);
#else
    if (pBuf)
      msync((char *)pBuf + offset, (size_t)length, MS_SYNC);
#endif
    ValFree(&h_val);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MMapClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MMapClose() expects 1 argument\n");
      return -1;
    }
    AKSValue h_val = POP();
    if (ValKind(h_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(h_val);
      void *pBuf = NULL;
      int64_t size = 0;
#ifdef _WIN32
      HANDLE hMap = NULL, hFile = INVALID_HANDLE_VALUE;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0) {
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
          s->fieldvals[i] = ValInt(0);
        }
        if (strcmp(s->fieldnames[i], "handle") == 0) {
          hMap = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          s->fieldvals[i] = ValInt(0);
        }
        if (strcmp(s->fieldnames[i], "file_handle") == 0) {
          hFile = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          s->fieldvals[i] = ValInt(0);
        }
      }
      if (pBuf)
        UnmapViewOfFile(pBuf);
      if (hMap)
        CloseHandle(hMap);
      if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
#else
      int fd = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "ptr") == 0) {
          pBuf = (void *)(uintptr_t)ValToInt(s->fieldvals[i]);
          s->fieldvals[i] = ValInt(0);
        }
        if (strcmp(s->fieldnames[i], "size") == 0)
          size = ValToInt(s->fieldvals[i]);
        if (strcmp(s->fieldnames[i], "handle") == 0)
          fd = (int)ValToInt(s->fieldvals[i]);
      }
      if (pBuf)
        munmap(pBuf, size);
      if (fd >= 0)
        close(fd);
#endif
    }
    ValFree(&h_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicNew") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: AtomicI64New() expects 1 argument\n");
      return -1;
    }
    AKSValue init_val = POP();
    int64_t *ptr = malloc(sizeof(int64_t));
    *ptr = ValToInt(init_val);
    ValFree(&init_val);
    PUSH(ValInt((int64_t)(uintptr_t)ptr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Free") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: AtomicI64Free() expects 1 argument\n");
      return -1;
    }
    AKSValue ptr_val = POP();
    void *ptr = (void *)(uintptr_t)ValToInt(ptr_val);
    if (ptr)
      free(ptr);
    ValFree(&ptr_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Load") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: AtomicI64Load() expects 1 argument\n");
      return -1;
    }
    AKSValue ptr_val = POP();
    volatile int64_t *ptr = (volatile int64_t *)(uintptr_t)ValToInt(ptr_val);
    int64_t val = 0;
#ifdef _WIN32
    val = _InterlockedCompareExchange64((volatile LONG64 *)ptr, 0, 0);
#else
    val = __sync_add_and_fetch(ptr, 0);
#endif
    ValFree(&ptr_val);
    PUSH(ValInt(val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Store") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: AtomicI64Store() expects 2 arguments\n");
      return -1;
    }
    AKSValue val_to_store = POP();
    AKSValue ptr_val = POP();
    volatile int64_t *ptr = (volatile int64_t *)(uintptr_t)ValToInt(ptr_val);
    int64_t val = ValToInt(val_to_store);
#ifdef _WIN32
    _InterlockedExchange64((volatile LONG64 *)ptr, val);
#else
    __sync_lock_test_and_set(ptr, val);
#endif
    ValFree(&val_to_store);
    ValFree(&ptr_val);
    PUSH(ValInt(val));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Add") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: AtomicI64Add() expects 2 arguments\n");
      return -1;
    }
    AKSValue delta_val = POP();
    AKSValue ptr_val = POP();
    volatile int64_t *ptr = (volatile int64_t *)(uintptr_t)ValToInt(ptr_val);
    int64_t delta = ValToInt(delta_val);
    int64_t old_v = 0;
#ifdef _WIN32
    old_v = _InterlockedExchangeAdd64((volatile LONG64 *)ptr, delta);
#else
    old_v = __sync_fetch_and_add(ptr, delta);
#endif
    ValFree(&delta_val);
    ValFree(&ptr_val);
    PUSH(ValInt(old_v + delta));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Sub") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: AtomicI64Sub() expects 2 arguments\n");
      return -1;
    }
    AKSValue delta_val = POP();
    AKSValue ptr_val = POP();
    volatile int64_t *ptr = (volatile int64_t *)(uintptr_t)ValToInt(ptr_val);
    int64_t delta = ValToInt(delta_val);
    int64_t old_v = 0;
#ifdef _WIN32
    old_v = _InterlockedExchangeAdd64((volatile LONG64 *)ptr, -delta);
#else
    old_v = __sync_fetch_and_sub(ptr, delta);
#endif
    ValFree(&delta_val);
    ValFree(&ptr_val);
    PUSH(ValInt(old_v - delta));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Cas") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: AtomicI64Cas() expects 3 arguments (ptr, "
                      "expected, desired)\n");
      return -1;
    }
    AKSValue des_val = POP();
    AKSValue exp_val = POP();
    AKSValue ptr_val = POP();
    volatile int64_t *ptr = (volatile int64_t *)(uintptr_t)ValToInt(ptr_val);
    int64_t expected = ValToInt(exp_val);
    int64_t desired = ValToInt(des_val);
    int success = 0;
#ifdef _WIN32
    int64_t prev = _InterlockedCompareExchange64((volatile LONG64 *)ptr,
                                                 desired, expected);
    success = (prev == expected);
#else
    success = __sync_bool_compare_and_swap(ptr, expected, desired);
#endif
    ValFree(&des_val);
    ValFree(&exp_val);
    ValFree(&ptr_val);
    PUSH(ValBool(success));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicI64Exchange") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: AtomicI64Exchange() expects 2 arguments\n");
      return -1;
    }
    AKSValue new_val = POP();
    AKSValue ptr_val = POP();
    volatile int64_t *ptr = (volatile int64_t *)(uintptr_t)ValToInt(ptr_val);
    int64_t val = ValToInt(new_val);
    int64_t old_v = 0;
#ifdef _WIN32
    old_v = _InterlockedExchange64((volatile LONG64 *)ptr, val);
#else
    old_v = __sync_lock_test_and_set(ptr, val);
#endif
    ValFree(&new_val);
    ValFree(&ptr_val);
    PUSH(ValInt(old_v));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AtomicFence") == 0) {
#ifdef _WIN32
    MemoryBarrier();
#else
    __sync_synchronize();
#endif
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessSpawn") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessSpawn() expects 1 argument\n");
      return -1;
    }
    AKSValue cmd_val = POP();
    if (ValKind(cmd_val) != VALSTR) {
      fprintf(stderr, "Runtime error: ProcessSpawn() expects string command\n");
      ValFree(&cmd_val);
      return -1;
    }
    const char *cmd = ValToStrPtr(cmd_val)->data;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    HANDLE hStdinRead = NULL, hStdinWrite = NULL;
    HANDLE hStdoutRead = NULL, hStdoutWrite = NULL;
    HANDLE hStderrRead = NULL, hStderrWrite = NULL;

    CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0);
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);

    CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0);
    SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0);

    CreatePipe(&hStderrRead, &hStderrWrite, &sa, 0);
    SetHandleInformation(hStderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(STARTUPINFOA));
    si.cb = sizeof(STARTUPINFOA);
    si.hStdInput = hStdinRead;
    si.hStdOutput = hStdoutWrite;
    si.hStdError = hStderrWrite;
    si.dwFlags |= STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(PROCESS_INFORMATION));

    char *cmd_buf = strdup(cmd);
    BOOL success = CreateProcessA(NULL, cmd_buf, NULL, NULL, TRUE, 0, NULL,
                                  NULL, &si, &pi);
    free(cmd_buf);

    CloseHandle(hStdinRead);
    CloseHandle(hStdoutWrite);
    CloseHandle(hStderrWrite);

    if (!success) {
      CloseHandle(hStdinWrite);
      CloseHandle(hStdoutRead);
      CloseHandle(hStderrRead);
      ValFree(&cmd_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }

    AKSValue proc_val = ValStruct("ProcessHandle");
    AKSStruct *s = ValToObj(proc_val);
    s->fieldcount = 7;
    s->fieldnames = malloc(7 * sizeof(char *));
    s->fieldvals = malloc(7 * sizeof(AKSValue));
    s->fieldnames[0] = strdup("pid");
    s->fieldvals[0] = ValInt((int64_t)pi.dwProcessId);
    s->fieldnames[1] = strdup("h_proc");
    s->fieldvals[1] = ValInt((int64_t)(uintptr_t)pi.hProcess);
    s->fieldnames[2] = strdup("h_thread");
    s->fieldvals[2] = ValInt((int64_t)(uintptr_t)pi.hThread);
    s->fieldnames[3] = strdup("stdin_write");
    s->fieldvals[3] = ValInt((int64_t)(uintptr_t)hStdinWrite);
    s->fieldnames[4] = strdup("stdout_read");
    s->fieldvals[4] = ValInt((int64_t)(uintptr_t)hStdoutRead);
    s->fieldnames[5] = strdup("stderr_read");
    s->fieldvals[5] = ValInt((int64_t)(uintptr_t)hStderrRead);
    s->fieldnames[6] = strdup("is_alive");
    s->fieldvals[6] = ValBool(1);

    ValFree(&cmd_val);
    PUSH(proc_val);
    *stacktopptr = stacktop;
    return 1;
#else
    int in_pipe[2];
    int out_pipe[2];
    int err_pipe[2];
    if (pipe(in_pipe) < 0 || pipe(out_pipe) < 0 || pipe(err_pipe) < 0) {
      ValFree(&cmd_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    pid_t pid = fork();
    if (pid < 0) {
      close(in_pipe[0]);
      close(in_pipe[1]);
      close(out_pipe[0]);
      close(out_pipe[1]);
      close(err_pipe[0]);
      close(err_pipe[1]);
      ValFree(&cmd_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    if (pid == 0) {
      dup2(in_pipe[0], STDIN_FILENO);
      dup2(out_pipe[1], STDOUT_FILENO);
      dup2(err_pipe[1], STDERR_FILENO);

      close(in_pipe[0]);
      close(in_pipe[1]);
      close(out_pipe[0]);
      close(out_pipe[1]);
      close(err_pipe[0]);
      close(err_pipe[1]);

      execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
      _exit(127);
    }
    close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);

    fcntl(out_pipe[0], F_SETFL, fcntl(out_pipe[0], F_GETFL, 0) | O_NONBLOCK);
    fcntl(err_pipe[0], F_SETFL, fcntl(err_pipe[0], F_GETFL, 0) | O_NONBLOCK);

    AKSValue proc_val = ValStruct("ProcessHandle");
    AKSStruct *s = ValToObj(proc_val);
    s->fieldcount = 7;
    s->fieldnames = malloc(7 * sizeof(char *));
    s->fieldvals = malloc(7 * sizeof(AKSValue));
    s->fieldnames[0] = strdup("pid");
    s->fieldvals[0] = ValInt((int64_t)pid);
    s->fieldnames[1] = strdup("h_proc");
    s->fieldvals[1] = ValInt((int64_t)pid);
    s->fieldnames[2] = strdup("h_thread");
    s->fieldvals[2] = ValInt(0);
    s->fieldnames[3] = strdup("stdin_write");
    s->fieldvals[3] = ValInt((int64_t)in_pipe[1]);
    s->fieldnames[4] = strdup("stdout_read");
    s->fieldvals[4] = ValInt((int64_t)out_pipe[0]);
    s->fieldnames[5] = strdup("stderr_read");
    s->fieldvals[5] = ValInt((int64_t)err_pipe[0]);
    s->fieldnames[6] = strdup("is_alive");
    s->fieldvals[6] = ValBool(1);

    ValFree(&cmd_val);
    PUSH(proc_val);
    *stacktopptr = stacktop;
    return 1;
#endif
  }
  if (strcmp(name, "ProcessRunC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessRunC() expects 1 argument\n");
      return -1;
    }
    AKSValue cmd_val = POP();
    if (ValKind(cmd_val) != VALSTR) {
      ValFree(&cmd_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    const char *cmd = ValToStrPtr(cmd_val)->data;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    HANDLE hStdoutRead = NULL, hStdoutWrite = NULL;
    HANDLE hStderrRead = NULL, hStderrWrite = NULL;
    CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0);
    SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0);
    CreatePipe(&hStderrRead, &hStderrWrite, &sa, 0);
    SetHandleInformation(hStderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(STARTUPINFOA));
    si.cb = sizeof(STARTUPINFOA);
    si.hStdOutput = hStdoutWrite;
    si.hStdError = hStderrWrite;
    si.dwFlags |= STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(PROCESS_INFORMATION));

    char *cmd_buf = strdup(cmd);
    BOOL success = CreateProcessA(NULL, cmd_buf, NULL, NULL, TRUE, 0, NULL,
                                  NULL, &si, &pi);
    free(cmd_buf);

    CloseHandle(hStdoutWrite);
    CloseHandle(hStderrWrite);

    char *out_buf = (char *)malloc(1024);
    int out_len = 0, out_cap = 1024;
    out_buf[0] = '\0';

    char *err_buf = (char *)malloc(1024);
    int err_len = 0, err_cap = 1024;
    err_buf[0] = '\0';

    DWORD exit_code = 1;
    int is_ok = 0;

    if (success) {
      char temp[4096];
      DWORD bytesRead = 0;
      while (1) {
        int had_data = 0;
        DWORD avail = 0;
        if (PeekNamedPipe(hStdoutRead, NULL, 0, NULL, &avail, NULL) &&
            avail > 0) {
          DWORD to_read =
              (DWORD)(avail < sizeof(temp) - 1 ? avail : sizeof(temp) - 1);
          if (ReadFile(hStdoutRead, temp, to_read, &bytesRead, NULL) &&
              bytesRead > 0) {
            if (out_len + (int)bytesRead + 1 >= out_cap) {
              out_cap = (out_cap * 2) + bytesRead + 128;
              out_buf = (char *)realloc(out_buf, out_cap);
            }
            memcpy(out_buf + out_len, temp, bytesRead);
            out_len += (int)bytesRead;
            out_buf[out_len] = '\0';
            had_data = 1;
          }
        }
        if (PeekNamedPipe(hStderrRead, NULL, 0, NULL, &avail, NULL) &&
            avail > 0) {
          DWORD to_read =
              (DWORD)(avail < sizeof(temp) - 1 ? avail : sizeof(temp) - 1);
          if (ReadFile(hStderrRead, temp, to_read, &bytesRead, NULL) &&
              bytesRead > 0) {
            if (err_len + (int)bytesRead + 1 >= err_cap) {
              err_cap = (err_cap * 2) + bytesRead + 128;
              err_buf = (char *)realloc(err_buf, err_cap);
            }
            memcpy(err_buf + err_len, temp, bytesRead);
            err_len += (int)bytesRead;
            err_buf[err_len] = '\0';
            had_data = 1;
          }
        }
        if (!had_data) {
          DWORD wait_res = WaitForSingleObject(pi.hProcess, 10);
          if (wait_res == WAIT_OBJECT_0) {
            while (PeekNamedPipe(hStdoutRead, NULL, 0, NULL, &avail, NULL) &&
                   avail > 0) {
              DWORD to_read =
                  (DWORD)(avail < sizeof(temp) - 1 ? avail : sizeof(temp) - 1);
              if (ReadFile(hStdoutRead, temp, to_read, &bytesRead, NULL) &&
                  bytesRead > 0) {
                if (out_len + (int)bytesRead + 1 >= out_cap) {
                  out_cap = (out_cap * 2) + bytesRead + 128;
                  out_buf = (char *)realloc(out_buf, out_cap);
                }
                memcpy(out_buf + out_len, temp, bytesRead);
                out_len += (int)bytesRead;
                out_buf[out_len] = '\0';
              } else
                break;
            }
            while (PeekNamedPipe(hStderrRead, NULL, 0, NULL, &avail, NULL) &&
                   avail > 0) {
              DWORD to_read =
                  (DWORD)(avail < sizeof(temp) - 1 ? avail : sizeof(temp) - 1);
              if (ReadFile(hStderrRead, temp, to_read, &bytesRead, NULL) &&
                  bytesRead > 0) {
                if (err_len + (int)bytesRead + 1 >= err_cap) {
                  err_cap = (err_cap * 2) + bytesRead + 128;
                  err_buf = (char *)realloc(err_buf, err_cap);
                }
                memcpy(err_buf + err_len, temp, bytesRead);
                err_len += (int)bytesRead;
                err_buf[err_len] = '\0';
              } else
                break;
            }
            break;
          }
        }
      }
      WaitForSingleObject(pi.hProcess, INFINITE);
      GetExitCodeProcess(pi.hProcess, &exit_code);
      is_ok = (exit_code == 0) ? 1 : 0;
      CloseHandle(pi.hProcess);
      CloseHandle(pi.hThread);
    } else {
      exit_code = 1;
      is_ok = 0;
      const char *fail_msg = "Failed to launch process";
      size_t fmlen = strlen(fail_msg);
      if (err_len + (int)fmlen + 1 >= err_cap) {
        err_cap = (int)fmlen + 64;
        err_buf = (char *)realloc(err_buf, err_cap);
      }
      memcpy(err_buf, fail_msg, fmlen + 1);
      err_len = (int)fmlen;
    }
    CloseHandle(hStdoutRead);
    CloseHandle(hStderrRead);
#else
    int out_pipe[2];
    int err_pipe[2];
    if (pipe(out_pipe) < 0 || pipe(err_pipe) < 0) {
      ValFree(&cmd_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    pid_t pid = fork();
    char *out_buf = (char *)malloc(1024);
    int out_len = 0, out_cap = 1024;
    out_buf[0] = '\0';
    char *err_buf = (char *)malloc(1024);
    int err_len = 0, err_cap = 1024;
    err_buf[0] = '\0';
    int exit_code = 1;
    int is_ok = 0;

    if (pid == 0) {
      dup2(out_pipe[1], STDOUT_FILENO);
      dup2(err_pipe[1], STDERR_FILENO);
      close(out_pipe[0]);
      close(out_pipe[1]);
      close(err_pipe[0]);
      close(err_pipe[1]);
      execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
      _exit(127);
    } else if (pid > 0) {
      close(out_pipe[1]);
      close(err_pipe[1]);
      char temp[4096];
      ssize_t n;
      while ((n = read(out_pipe[0], temp, sizeof(temp) - 1)) > 0) {
        if (out_len + (int)n + 1 >= out_cap) {
          out_cap = (out_cap * 2) + (int)n + 128;
          out_buf = (char *)realloc(out_buf, out_cap);
        }
        memcpy(out_buf + out_len, temp, n);
        out_len += (int)n;
        out_buf[out_len] = '\0';
      }
      while ((n = read(err_pipe[0], temp, sizeof(temp) - 1)) > 0) {
        if (err_len + (int)n + 1 >= err_cap) {
          err_cap = (err_cap * 2) + (int)n + 128;
          err_buf = (char *)realloc(err_buf, err_cap);
        }
        memcpy(err_buf + err_len, temp, n);
        err_len += (int)n;
        err_buf[err_len] = '\0';
      }
      close(out_pipe[0]);
      close(err_pipe[0]);
      int status = 0;
      waitpid(pid, &status, 0);
      if (WIFEXITED(status)) {
        exit_code = WEXITSTATUS(status);
        is_ok = (exit_code == 0) ? 1 : 0;
      }
    }
#endif
    AKSValue res = ValStruct("ProcessResult");
    AKSStruct *rs = ValToObj(res);
    rs->fieldcount = 4;
    rs->fieldnames = malloc(4 * sizeof(char *));
    rs->fieldvals = malloc(4 * sizeof(AKSValue));
    rs->fieldnames[0] = strdup("stdout");
    rs->fieldvals[0] = ValStrLen(out_buf, out_len);
    rs->fieldnames[1] = strdup("stderr");
    rs->fieldvals[1] = ValStrLen(err_buf, err_len);
    rs->fieldnames[2] = strdup("exit_code");
    rs->fieldvals[2] = ValInt((int64_t)exit_code);
    rs->fieldnames[3] = strdup("ok");
    rs->fieldvals[3] = ValBool(is_ok);

    free(out_buf);
    free(err_buf);
    ValFree(&cmd_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWriteStdin") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: ProcessWriteStdin() expects 2 arguments\n");
      return -1;
    }
    AKSValue data_val = POP();
    AKSValue proc_val = POP();
    DWORD written = 0;
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT && ValKind(data_val) == VALSTR) {
      AKSStruct *s = ValToObj(proc_val);
      HANDLE hWrite = NULL;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stdin_write") == 0) {
          hWrite = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (hWrite) {
        const char *data = ValToStrPtr(data_val)->data;
        DWORD len = (DWORD)ValToStrPtr(data_val)->len;
        WriteFile(hWrite, data, len, &written, NULL);
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT && ValKind(data_val) == VALSTR) {
      AKSStruct *s = ValToObj(proc_val);
      int fd = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stdin_write") == 0) {
          fd = (int)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (fd >= 0) {
        const char *data = ValToStrPtr(data_val)->data;
        int len = ValToStrPtr(data_val)->len;
        ssize_t n = write(fd, data, len);
        if (n > 0)
          written = (int64_t)n;
      }
    }
#endif
    ValFree(&data_val);
    ValFree(&proc_val);
    PUSH(ValInt((int64_t)written));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessReadStdout") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: ProcessReadStdout() expects 2 arguments\n");
      return -1;
    }
    AKSValue max_val = POP();
    AKSValue proc_val = POP();
    int64_t max_bytes = ValToInt(max_val);
    if (max_bytes <= 0)
      max_bytes = 4096;
    if (max_bytes > 1048576)
      max_bytes = 1048576;

    char *buf = malloc((size_t)max_bytes + 1);
    DWORD bytes_read = 0;
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      HANDLE hRead = NULL;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stdout_read") == 0) {
          hRead = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (hRead) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0) {
          DWORD to_read = (DWORD)max_bytes;
          if (to_read > avail)
            to_read = avail;
          ReadFile(hRead, buf, to_read, &bytes_read, NULL);
        }
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      int fd = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stdout_read") == 0) {
          fd = (int)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (fd >= 0) {
        ssize_t n = read(fd, buf, (size_t)max_bytes);
        if (n > 0)
          bytes_read = (int)n;
      }
    }
#endif
    buf[bytes_read] = '\0';
    AKSValue str_res = ValStrLen(buf, (int)bytes_read);
    free(buf);
    ValFree(&max_val);
    ValFree(&proc_val);
    PUSH(str_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessReadStderr") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: ProcessReadStderr() expects 2 arguments\n");
      return -1;
    }
    AKSValue max_val = POP();
    AKSValue proc_val = POP();
    int64_t max_bytes = ValToInt(max_val);
    if (max_bytes <= 0)
      max_bytes = 4096;
    if (max_bytes > 1048576)
      max_bytes = 1048576;

    char *buf = malloc((size_t)max_bytes + 1);
    DWORD bytes_read = 0;
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      HANDLE hRead = NULL;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stderr_read") == 0) {
          hRead = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (hRead) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0) {
          DWORD to_read = (DWORD)max_bytes;
          if (to_read > avail)
            to_read = avail;
          ReadFile(hRead, buf, to_read, &bytes_read, NULL);
        }
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      int fd = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stderr_read") == 0) {
          fd = (int)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (fd >= 0) {
        ssize_t n = read(fd, buf, (size_t)max_bytes);
        if (n > 0)
          bytes_read = (int)n;
      }
    }
#endif
    buf[bytes_read] = '\0';
    AKSValue str_res = ValStrLen(buf, (int)bytes_read);
    free(buf);
    ValFree(&max_val);
    ValFree(&proc_val);
    PUSH(str_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWait") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ProcessWait() expects 2 arguments\n");
      return -1;
    }
    AKSValue timeout_val = POP();
    AKSValue proc_val = POP();
    int64_t timeout_ms = ValToInt(timeout_val);
    int ok = 0;
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      HANDLE hProc = NULL;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "h_proc") == 0) {
          hProc = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (hProc) {
        DWORD res = WaitForSingleObject(
            hProc, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
        ok = (res == WAIT_OBJECT_0);
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      pid_t pid = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "pid") == 0) {
          pid = (pid_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (pid > 0) {
        int status;
        if (timeout_ms < 0) {
          ok = (waitpid(pid, &status, 0) == pid);
        } else {
          int elapsed = 0;
          while (elapsed <= timeout_ms) {
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid) {
              ok = 1;
              break;
            }
            if (r < 0)
              break;
            usleep(10000);
            elapsed += 10;
          }
        }
      }
    }
#endif
    ValFree(&timeout_val);
    ValFree(&proc_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessKill") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessKill() expects 1 argument\n");
      return -1;
    }
    AKSValue proc_val = POP();
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      HANDLE hProc = NULL;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "h_proc") == 0) {
          hProc = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (hProc) {
        TerminateProcess(hProc, 1);
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      pid_t pid = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "pid") == 0) {
          pid = (pid_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (pid > 0) {
        kill(pid, SIGTERM);
      }
    }
#endif
    ValFree(&proc_val);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessExitCode") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessExitCode() expects 1 argument\n");
      return -1;
    }
    AKSValue proc_val = POP();
    int64_t code = -1;
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      HANDLE hProc = NULL;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "h_proc") == 0) {
          hProc = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (hProc) {
        DWORD dwCode = 0;
        if (GetExitCodeProcess(hProc, &dwCode)) {
          code = (int64_t)dwCode;
        }
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      pid_t pid = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "pid") == 0) {
          pid = (pid_t)ValToInt(s->fieldvals[i]);
          break;
        }
      }
      if (pid > 0) {
        int status;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid && WIFEXITED(status)) {
          code = (int64_t)WEXITSTATUS(status);
        }
      }
    }
#endif
    ValFree(&proc_val);
    PUSH(ValInt(code));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessClose() expects 1 argument\n");
      return -1;
    }
    AKSValue proc_val = POP();
#ifdef _WIN32
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "h_proc") == 0 ||
            strcmp(s->fieldnames[i], "h_thread") == 0 ||
            strcmp(s->fieldnames[i], "stdin_write") == 0 ||
            strcmp(s->fieldnames[i], "stdout_read") == 0 ||
            strcmp(s->fieldnames[i], "stderr_read") == 0) {
          HANDLE h = (HANDLE)(uintptr_t)ValToInt(s->fieldvals[i]);
          if (h && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            s->fieldvals[i] = ValInt(0);
          }
        }
      }
    }
#else
    if (ValKind(proc_val) == VALSTRUCT) {
      AKSStruct *s = ValToObj(proc_val);
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], "stdin_write") == 0 ||
            strcmp(s->fieldnames[i], "stdout_read") == 0 ||
            strcmp(s->fieldnames[i], "stderr_read") == 0) {
          int fd = (int)ValToInt(s->fieldvals[i]);
          if (fd >= 0) {
            close(fd);
            s->fieldvals[i] = ValInt(-1);
          }
        }
      }
    }
#endif
    ValFree(&proc_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemCpuCount") == 0) {
    int count = 1;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    count = (int)si.dwNumberOfProcessors;
#else
    count = (int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
    if (count <= 0)
      count = 1;
    PUSH(ValInt(count));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemMemoryTotal") == 0) {
    int64_t total = 0;
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
      total = (int64_t)ms.ullTotalPhys;
    }
#endif
    PUSH(ValInt(total));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemMemoryAvailable") == 0) {
    int64_t avail = 0;
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
      avail = (int64_t)ms.ullAvailPhys;
    }
#endif
    PUSH(ValInt(avail));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemPid") == 0) {
    int64_t pid = 0;
#ifdef _WIN32
    pid = (int64_t)GetCurrentProcessId();
#else
    pid = (int64_t)getpid();
#endif
    PUSH(ValInt(pid));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NativeLibraryLoad") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: NativeLibraryLoad() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int64_t handle = 0;
    if (ValKind(path_val) == VALSTR) {
      const char *path = ValToStrPtr(path_val)->data;
#ifdef _WIN32
      HMODULE h = LoadLibraryA(path);
      handle = (int64_t)(uintptr_t)h;
#else
      void *h = dlopen(path, RTLD_LAZY);
      handle = (int64_t)(uintptr_t)h;
#endif
    }
    ValFree(&path_val);
    PUSH(ValInt(handle));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NativeLibraryGet") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: NativeLibraryGet() expects 2 arguments "
                      "(lib_handle, symbol)\n");
      return -1;
    }
    AKSValue sym_val = POP();
    AKSValue lib_val = POP();
    int64_t proc = 0;
    if (ValKind(sym_val) == VALSTR) {
      const char *sym = ValToStrPtr(sym_val)->data;
      intptr_t lib = (intptr_t)ValToInt(lib_val);
#ifdef _WIN32
      FARPROC p = GetProcAddress((HMODULE)lib, sym);
      proc = (int64_t)(uintptr_t)p;
#else
      void *p = dlsym((void *)lib, sym);
      proc = (int64_t)(uintptr_t)p;
#endif
    }
    ValFree(&sym_val);
    ValFree(&lib_val);
    PUSH(ValInt(proc));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NativeCallInt0") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: NativeCallInt0() expects 1 argument (fn_ptr)\n");
      return -1;
    }
    AKSValue fn_val = POP();
    typedef int64_t (*Fn0)();
    Fn0 fn = (Fn0)(uintptr_t)ValToInt(fn_val);
    int64_t res = 0;
    if (fn) {
      res = fn();
    }
    ValFree(&fn_val);
    PUSH(ValInt(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NativeCallInt1") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: NativeCallInt1() expects 2 arguments "
                      "(fn_ptr, arg1)\n");
      return -1;
    }
    AKSValue a1_val = POP();
    AKSValue fn_val = POP();
    typedef int64_t (*Fn1)(int64_t);
    Fn1 fn = (Fn1)(uintptr_t)ValToInt(fn_val);
    int64_t res = 0;
    if (fn) {
      res = fn(ValToInt(a1_val));
    }
    ValFree(&a1_val);
    ValFree(&fn_val);
    PUSH(ValInt(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NativeCallInt2") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: NativeCallInt2() expects 3 arguments "
                      "(fn_ptr, arg1, arg2)\n");
      return -1;
    }
    AKSValue a2_val = POP();
    AKSValue a1_val = POP();
    AKSValue fn_val = POP();
    typedef int64_t (*Fn2)(int64_t, int64_t);
    Fn2 fn = (Fn2)(uintptr_t)ValToInt(fn_val);
    int64_t res = 0;
    if (fn) {
      res = fn(ValToInt(a1_val), ValToInt(a2_val));
    }
    ValFree(&a2_val);
    ValFree(&a1_val);
    ValFree(&fn_val);
    PUSH(ValInt(res));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NativeLibraryFree") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: NativeLibraryFree() expects 1 argument "
                      "(lib_handle)\n");
      return -1;
    }
    AKSValue lib_val = POP();
    intptr_t lib = (intptr_t)ValToInt(lib_val);
#ifdef _WIN32
    if (lib)
      FreeLibrary((HMODULE)lib);
#else
    if (lib)
      dlclose((void *)lib);
#endif
    ValFree(&lib_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TimerNowNanos") == 0) {
    int64_t nanos = 0;
#ifdef _WIN32
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    if (freq.QuadPart > 0) {
      nanos = (int64_t)(((double)cnt.QuadPart / (double)freq.QuadPart) *
                        1000000000.0);
    }
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    nanos = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
#endif
    PUSH(ValInt(nanos));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TimerNowMicros") == 0) {
    int64_t micros = 0;
#ifdef _WIN32
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    if (freq.QuadPart > 0) {
      micros =
          (int64_t)(((double)cnt.QuadPart / (double)freq.QuadPart) * 1000000.0);
    }
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    micros = (int64_t)ts.tv_sec * 1000000LL + (ts.tv_nsec / 1000);
#endif
    PUSH(ValInt(micros));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "TimerNowMillis") == 0) {
    int64_t millis = 0;
#ifdef _WIN32
    LARGE_INTEGER freq, cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&cnt);
    if (freq.QuadPart > 0) {
      millis =
          (int64_t)(((double)cnt.QuadPart / (double)freq.QuadPart) * 1000.0);
    }
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    millis = (int64_t)ts.tv_sec * 1000LL + (ts.tv_nsec / 1000000);
#endif
    PUSH(ValInt(millis));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WinmmAudioPlayC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: WinmmAudioPlayC() expects 2 args "
                      "(pcm_bytes, sample_rate)\n");
      return -1;
    }
    AKSValue rate_v = POP(), pcm_v = POP();
    int play_ok = 1;
#ifdef _WIN32
    if (ValKind(pcm_v) == VALSTR) {
      WAVEFORMATEX wfx = {0};
      wfx.wFormatTag = WAVE_FORMAT_PCM;
      wfx.nChannels = 1;
      wfx.nSamplesPerSec = (DWORD)ValToInt(rate_v);
      if (wfx.nSamplesPerSec == 0)
        wfx.nSamplesPerSec = 44100;
      wfx.wBitsPerSample = 16;
      wfx.nBlockAlign = (wfx.nChannels * wfx.wBitsPerSample) / 8;
      wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
      HWAVEOUT hWaveOut = NULL;
      if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) ==
          MMSYSERR_NOERROR) {
        WAVEHDR header = {0};
        header.lpData = (LPSTR)ValToStrPtr(pcm_v)->data;
        header.dwBufferLength = (DWORD)ValToStrPtr(pcm_v)->len;
        waveOutPrepareHeader(hWaveOut, &header, sizeof(WAVEHDR));
        waveOutWrite(hWaveOut, &header, sizeof(WAVEHDR));
        waveOutReset(hWaveOut);
        waveOutUnprepareHeader(hWaveOut, &header, sizeof(WAVEHDR));
        waveOutClose(hWaveOut);
      }
    }
#endif
    ValFree(&rate_v);
    ValFree(&pcm_v);
    PUSH(ValBool(play_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileWatcherNew") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FileWatcherNew() expects 1 argument (dir_path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int64_t handle = 0;
    if (ValKind(path_val) == VALSTR) {
#ifdef _WIN32
      const char *path = ValToStrPtr(path_val)->data;
      HANDLE hChange = FindFirstChangeNotificationA(
          path, FALSE,
          FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
              FILE_NOTIFY_CHANGE_SIZE);
      handle = (int64_t)(uintptr_t)hChange;
#else
      handle = 1;
#endif
    }
    ValFree(&path_val);
    PUSH(ValInt(handle));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileWatcherPoll") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FileWatcherPoll() expects 2 arguments "
                      "(handle, timeout_ms)\n");
      return -1;
    }
    AKSValue to_val = POP();
    AKSValue h_val = POP();
    int changed = 0;
    int timeout_ms = (int)ValToInt(to_val);
    if (timeout_ms < 0)
      timeout_ms = 0;
#ifdef _WIN32
    HANDLE hChange = (HANDLE)(uintptr_t)ValToInt(h_val);
    if (hChange != INVALID_HANDLE_VALUE && hChange != NULL) {
      DWORD waitRes = WaitForSingleObject(hChange, (DWORD)timeout_ms);
      if (waitRes == WAIT_OBJECT_0) {
        FindNextChangeNotification(hChange);
        changed = 1;
      }
    }
#else
    changed = 1;
#endif
    ValFree(&to_val);
    ValFree(&h_val);
    PUSH(ValBool(changed));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileWatcherClose") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FileWatcherClose() expects 1 argument (handle)\n");
      return -1;
    }
    AKSValue h_val = POP();
#ifdef _WIN32
    HANDLE hChange = (HANDLE)(uintptr_t)ValToInt(h_val);
    if (hChange != INVALID_HANDLE_VALUE && hChange != NULL) {
      FindCloseChangeNotification(hChange);
    }
#endif
    ValFree(&h_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadLocalNew") == 0) {
    int64_t slot = 0;
#ifdef _WIN32
    DWORD tlsIdx = TlsAlloc();
    if (tlsIdx != TLS_OUT_OF_INDEXES) {
      slot = (int64_t)tlsIdx;
    }
#endif
    PUSH(ValInt(slot));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadLocalSet") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: ThreadLocalSet() expects 2 arguments (slot, val)\n");
      return -1;
    }
    AKSValue val_obj = POP();
    AKSValue slot_val = POP();
    int ok = 0;
#ifdef _WIN32
    DWORD slot = (DWORD)ValToInt(slot_val);
    int64_t v = ValToInt(val_obj);
    if (TlsSetValue(slot, (LPVOID)(uintptr_t)v)) {
      ok = 1;
    }
#endif
    ValFree(&val_obj);
    ValFree(&slot_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadLocalGet") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ThreadLocalGet() expects 1 argument (slot)\n");
      return -1;
    }
    AKSValue slot_val = POP();
    int64_t v = 0;
#ifdef _WIN32
    DWORD slot = (DWORD)ValToInt(slot_val);
    v = (int64_t)(uintptr_t)TlsGetValue(slot);
#endif
    ValFree(&slot_val);
    PUSH(ValInt(v));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadLocalFree") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ThreadLocalFree() expects 1 argument (slot)\n");
      return -1;
    }
    AKSValue slot_val = POP();
#ifdef _WIN32
    DWORD slot = (DWORD)ValToInt(slot_val);
    TlsFree(slot);
#endif
    ValFree(&slot_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "IpcQueueCreate") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: IpcQueueCreate() expects 2 arguments "
                      "(name, capacity)\n");
      return -1;
    }
    AKSValue cap_val = POP();
    AKSValue name_val = POP();
    int cap = (int)ValToInt(cap_val);
    if (cap < 4)
      cap = 64;
    typedef struct {
      volatile uint32_t head;
      volatile uint32_t tail;
      uint32_t capacity;
      uint32_t entrySize;
    } AKSIpcHeader;
    typedef struct {
      void *hMap;
      void *pView;
      int isOwner;
      size_t totalSize;
    } AKSIpcQueue;

    AKSIpcQueue *q = (AKSIpcQueue *)malloc(sizeof(AKSIpcQueue));
    q->isOwner = 1;
    q->totalSize = sizeof(AKSIpcHeader) + (size_t)cap * 256;
    q->hMap = NULL;
    q->pView = NULL;

    if (ValKind(name_val) == VALSTR) {
#ifdef _WIN32
      const char *qname = ValToStrPtr(name_val)->data;
      q->hMap =
          (void *)CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                     0, (DWORD)q->totalSize, qname);
      if (q->hMap) {
        q->pView = MapViewOfFile((HANDLE)q->hMap, FILE_MAP_ALL_ACCESS, 0, 0,
                                 q->totalSize);
        if (q->pView) {
          AKSIpcHeader *hdr = (AKSIpcHeader *)q->pView;
          hdr->head = 0;
          hdr->tail = 0;
          hdr->capacity = (uint32_t)cap;
          hdr->entrySize = 256;
        }
      }
#endif
    }
    ValFree(&cap_val);
    ValFree(&name_val);
    PUSH(ValInt((int64_t)(uintptr_t)q));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "IpcQueueOpen") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: IpcQueueOpen() expects 1 argument (name)\n");
      return -1;
    }
    AKSValue name_val = POP();
    typedef struct {
      void *hMap;
      void *pView;
      int isOwner;
      size_t totalSize;
    } AKSIpcQueue;

    AKSIpcQueue *q = (AKSIpcQueue *)malloc(sizeof(AKSIpcQueue));
    q->isOwner = 0;
    q->totalSize = 0;
    q->hMap = NULL;
    q->pView = NULL;

    if (ValKind(name_val) == VALSTR) {
#ifdef _WIN32
      const char *qname = ValToStrPtr(name_val)->data;
      q->hMap = (void *)OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, qname);
      if (q->hMap) {
        q->pView = MapViewOfFile((HANDLE)q->hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
      }
#endif
    }
    ValFree(&name_val);
    PUSH(ValInt((int64_t)(uintptr_t)q));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "IpcQueuePush") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: IpcQueuePush() expects 2 arguments (queue, msg)\n");
      return -1;
    }
    AKSValue msg_val = POP();
    AKSValue q_val = POP();
    typedef struct {
      volatile uint32_t head;
      volatile uint32_t tail;
      uint32_t capacity;
      uint32_t entrySize;
    } AKSIpcHeader;
    typedef struct {
      void *hMap;
      void *pView;
      int isOwner;
      size_t totalSize;
    } AKSIpcQueue;

    AKSIpcQueue *q = (AKSIpcQueue *)(uintptr_t)ValToInt(q_val);
    int ok = 0;
    if (q && q->pView && ValKind(msg_val) == VALSTR) {
      AKSIpcHeader *hdr = (AKSIpcHeader *)q->pView;
      uint32_t cap = hdr->capacity;
      if (hdr->tail - hdr->head < cap) {
        char *entryPtr =
            (char *)q->pView + sizeof(AKSIpcHeader) + (hdr->tail % cap) * 256;
        AKSString *str = ValToStrPtr(msg_val);
        int copyLen = str->len < 255 ? str->len : 255;
        memcpy(entryPtr, str->data, copyLen);
        entryPtr[copyLen] = '\0';
#ifdef _WIN32
        MemoryBarrier();
#else
        __sync_synchronize();
#endif
        hdr->tail++;
        ok = 1;
      }
    }
    ValFree(&msg_val);
    ValFree(&q_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "IpcQueuePop") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: IpcQueuePop() expects 1 argument (queue)\n");
      return -1;
    }
    AKSValue q_val = POP();
    typedef struct {
      volatile uint32_t head;
      volatile uint32_t tail;
      uint32_t capacity;
      uint32_t entrySize;
    } AKSIpcHeader;
    typedef struct {
      void *hMap;
      void *pView;
      int isOwner;
      size_t totalSize;
    } AKSIpcQueue;

    AKSIpcQueue *q = (AKSIpcQueue *)(uintptr_t)ValToInt(q_val);
    AKSValue res = ValNull();
    if (q && q->pView) {
      AKSIpcHeader *hdr = (AKSIpcHeader *)q->pView;
      if (hdr->head < hdr->tail) {
        char *entryPtr = (char *)q->pView + sizeof(AKSIpcHeader) +
                         (hdr->head % hdr->capacity) * 256;
        res = ValStr(entryPtr);
#ifdef _WIN32
        MemoryBarrier();
#else
        __sync_synchronize();
#endif
        hdr->head++;
      }
    }
    ValFree(&q_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "IpcQueueClose") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: IpcQueueClose() expects 1 argument (queue)\n");
      return -1;
    }
    AKSValue q_val = POP();
    typedef struct {
      void *hMap;
      void *pView;
      int isOwner;
      size_t totalSize;
    } AKSIpcQueue;

    AKSIpcQueue *q = (AKSIpcQueue *)(uintptr_t)ValToInt(q_val);
    if (q) {
#ifdef _WIN32
      if (q->pView)
        UnmapViewOfFile(q->pView);
      if (q->hMap)
        CloseHandle((HANDLE)q->hMap);
#endif
      free(q);
    }
    ValFree(&q_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "EnvGet") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: EnvGet() expects 1 argument (key)\n");
      return -1;
    }
    AKSValue key_val = POP();
    AKSValue res = ValNull();
    if (ValKind(key_val) == VALSTR) {
      const char *key = ValToStrPtr(key_val)->data;
      const char *rep_s = NULL;
      if (task && AksTaskReplayStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, &rep_s)) {
        if (rep_s) res = ValStr(rep_s);
      } else {
#ifdef _WIN32
        char buf[4096];
        DWORD len = GetEnvironmentVariableA(key, buf, sizeof(buf));
        if (len > 0 && len < sizeof(buf)) {
          res = ValStrLen(buf, (int)len);
          if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "EnvGet", buf);
        } else {
          if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "EnvGet", NULL);
        }
#else
        const char *val = getenv(key);
        if (val) res = ValStr(val);
        if (task) AksTaskRecordStr(task->active_capsule, task->capsule_mode, AKS_EVT_IO, "EnvGet", val);
#endif
      }
    }
    ValFree(&key_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "EnvSet") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: EnvSet() expects 2 arguments (key, val)\n");
      return -1;
    }
    AKSValue val_obj = POP();
    AKSValue key_val = POP();
    int ok = 0;
    if (ValKind(key_val) == VALSTR) {
      const char *key = ValToStrPtr(key_val)->data;
      const char *val =
          (ValKind(val_obj) == VALSTR) ? ValToStrPtr(val_obj)->data : NULL;
#ifdef _WIN32
      ok = SetEnvironmentVariableA(key, val) ? 1 : 0;
#else
      if (val)
        setenv(key, val, 1);
      else
        unsetenv(key);
      ok = 1;
#endif
    }
    ValFree(&val_obj);
    ValFree(&key_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "EnvCwd") == 0) {
    char cwd[MAX_PATH];
    cwd[0] = '\0';
#ifdef _WIN32
    GetCurrentDirectoryA(sizeof(cwd), cwd);
#else
    if (!getcwd(cwd, sizeof(cwd)))
      cwd[0] = '\0';
#endif
    PUSH(ValStr(cwd));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "EnvSetCwd") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: EnvSetCwd() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int ok = 0;
    if (ValKind(path_val) == VALSTR) {
      const char *path = ValToStrPtr(path_val)->data;
#ifdef _WIN32
      ok = SetCurrentDirectoryA(path) ? 1 : 0;
#else
      ok = (chdir(path) == 0) ? 1 : 0;
#endif
    }
    ValFree(&path_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemSize") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemSize() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int64_t sz = -1;
    if (ValKind(path_val) == VALSTR) {
      const char *path = ValToStrPtr(path_val)->data;
#ifdef _WIN32
      WIN32_FILE_ATTRIBUTE_DATA fad;
      if (GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) {
        LARGE_INTEGER li;
        li.LowPart = fad.nFileSizeLow;
        li.HighPart = fad.nFileSizeHigh;
        sz = (int64_t)li.QuadPart;
      }
#else
      struct stat st;
      if (stat(path, &st) == 0)
        sz = (int64_t)st.st_size;
#endif
    }
    ValFree(&path_val);
    PUSH(ValInt(sz));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemIsFile") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemIsFile() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int isFile = 0;
    if (ValKind(path_val) == VALSTR) {
      const char *path = ValToStrPtr(path_val)->data;
#ifdef _WIN32
      DWORD attr = GetFileAttributesA(path);
      isFile = (attr != INVALID_FILE_ATTRIBUTES &&
                !(attr & FILE_ATTRIBUTE_DIRECTORY));
#else
      struct stat st;
      if (stat(path, &st) == 0 && S_ISREG(st.st_mode))
        isFile = 1;
#endif
    }
    ValFree(&path_val);
    PUSH(ValBool(isFile));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemIsDir") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemIsDir() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int isDir = 0;
    if (ValKind(path_val) == VALSTR) {
      const char *path = ValToStrPtr(path_val)->data;
#ifdef _WIN32
      DWORD attr = GetFileAttributesA(path);
      isDir = (attr != INVALID_FILE_ATTRIBUTES &&
               (attr & FILE_ATTRIBUTE_DIRECTORY));
#else
      struct stat st;
      if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
        isDir = 1;
#endif
    }
    ValFree(&path_val);
    PUSH(ValBool(isDir));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemModifiedTime") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FileSystemModifiedTime() expects 1 "
                      "argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int64_t mtime = 0;
    if (ValKind(path_val) == VALSTR) {
      const char *path = ValToStrPtr(path_val)->data;
#ifdef _WIN32
      WIN32_FILE_ATTRIBUTE_DATA fad;
      if (GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) {
        ULARGE_INTEGER uli;
        uli.LowPart = fad.ftLastWriteTime.dwLowDateTime;
        uli.HighPart = fad.ftLastWriteTime.dwHighDateTime;
        mtime = (int64_t)((uli.QuadPart - 116444736000000000ULL) / 10000ULL);
      }
#else
      struct stat st;
      if (stat(path, &st) == 0)
        mtime = (int64_t)st.st_mtime * 1000LL;
#endif
    }
    ValFree(&path_val);
    PUSH(ValInt(mtime));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemCopy") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: FileSystemCopy() expects 2 arguments (src, dst)\n");
      return -1;
    }
    AKSValue dst_val = POP();
    AKSValue src_val = POP();
    int ok = 0;
    if (ValKind(src_val) == VALSTR && ValKind(dst_val) == VALSTR) {
#ifdef _WIN32
      const char *src = ValToStrPtr(src_val)->data;
      const char *dst = ValToStrPtr(dst_val)->data;
      ok = CopyFileA(src, dst, FALSE) ? 1 : 0;
#endif
    }
    ValFree(&dst_val);
    ValFree(&src_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemWriteText") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FileSystemWriteText() expects 2 "
                      "arguments (path, content)\n");
      return -1;
    }
    AKSValue content_val = POP();
    AKSValue path_val = POP();
    int ok = 0;
    if (ValKind(path_val) == VALSTR && ValKind(content_val) == VALSTR) {
      FILE *fp = fopen(ValToStrPtr(path_val)->data, "wb");
      if (fp) {
        fwrite(ValToStrPtr(content_val)->data, 1, ValToStrPtr(content_val)->len,
               fp);
        fclose(fp);
        ok = 1;
      }
    }
    ValFree(&content_val);
    ValFree(&path_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemReadText") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FileSystemReadText() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    AKSValue res = ValNull();
    if (ValKind(path_val) == VALSTR) {
      FILE *fp = fopen(ValToStrPtr(path_val)->data, "rb");
      if (fp) {
        fseek(fp, 0, SEEK_END);
        long sz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (sz >= 0) {
          char *buf = (char *)malloc((size_t)sz + 1);
          size_t rd = fread(buf, 1, (size_t)sz, fp);
          buf[rd] = '\0';
          res = ValStrLen(buf, (int)rd);
          free(buf);
        }
        fclose(fp);
      }
    }
    ValFree(&path_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileSystemDelete") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileSystemDelete() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue path_val = POP();
    int ok = 0;
    if (ValKind(path_val) == VALSTR) {
      const char *p = ValToStrPtr(path_val)->data;
      if (remove(p) == 0) {
        ok = 1;
      } else {
#ifdef _WIN32
        ok = (RemoveDirectoryA(p) != 0) ? 1 : 0;
#else
        ok = (rmdir(p) == 0) ? 1 : 0;
#endif
      }
    }
    ValFree(&path_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryProtectSet") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: MemoryProtectSet() expects 3 arguments "
                      "(ptr, size, mode)\n");
      return -1;
    }
    AKSValue mode_val = POP();
    AKSValue size_val = POP();
    AKSValue ptr_val = POP();
    int ok = 0;
    uintptr_t ptr = (uintptr_t)ValToInt(ptr_val);
    size_t size = (size_t)ValToInt(size_val);
    if (ptr != 0 && size > 0 && ValKind(mode_val) == VALSTR) {
#ifdef _WIN32
      const char *mode = ValToStrPtr(mode_val)->data;
      DWORD prot = PAGE_READWRITE;
      if (strcmp(mode, "ro") == 0)
        prot = PAGE_READONLY;
      else if (strcmp(mode, "none") == 0)
        prot = PAGE_NOACCESS;
      else if (strcmp(mode, "rwx") == 0)
        prot = PAGE_EXECUTE_READWRITE;
      DWORD oldProt = 0;
      ok = VirtualProtect((LPVOID)ptr, size, prot, &oldProt) ? 1 : 0;
#endif
    }
    ValFree(&mode_val);
    ValFree(&size_val);
    ValFree(&ptr_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWorkingSet") == 0) {
    int64_t bytes = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
      bytes = (int64_t)pmc.WorkingSetSize;
    }
#endif
    PUSH(ValInt(bytes));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessPeakWorkingSet") == 0) {
    int64_t bytes = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
      bytes = (int64_t)pmc.PeakWorkingSetSize;
    }
#endif
    PUSH(ValInt(bytes));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessCpuTime") == 0) {
    int64_t totalMs = 0;
#ifdef _WIN32
    FILETIME createTime, exitTime, kernelTime, userTime;
    if (GetProcessTimes(GetCurrentProcess(), &createTime, &exitTime,
                        &kernelTime, &userTime)) {
      ULARGE_INTEGER k, u;
      k.LowPart = kernelTime.dwLowDateTime;
      k.HighPart = kernelTime.dwHighDateTime;
      u.LowPart = userTime.dwLowDateTime;
      u.HighPart = userTime.dwHighDateTime;
      totalMs = (int64_t)((k.QuadPart + u.QuadPart) / 10000ULL);
    }
#endif
    PUSH(ValInt(totalMs));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSignalIgnoreBreak") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSignalIgnoreBreak() expects 1 argument "
                      "(ignore_bool)\n");
      return -1;
    }
    AKSValue ign_val = POP();
    int ok = 0;
#ifdef _WIN32
    BOOL ignore = (BOOL)ValToBool(ign_val);
    ok = SetConsoleCtrlHandler(NULL, ignore) ? 1 : 0;
#endif
    ValFree(&ign_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSignalGenerateInterrupt") == 0) {
    int ok = 0;
#ifdef _WIN32
    ok = GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0) ? 1 : 0;
#endif
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuPhysicalCores") == 0) {
    int count = 1;
#ifdef _WIN32
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
    if (len > 0) {
      PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buffer =
          (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)malloc(len);
      if (buffer && GetLogicalProcessorInformationEx(RelationProcessorCore,
                                                     buffer, &len)) {
        count = 0;
        DWORD offset = 0;
        while (offset < len) {
          PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info =
              (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)((char *)buffer +
                                                         offset);
          if (info->Relationship == RelationProcessorCore)
            count++;
          offset += info->Size;
        }
      }
      if (buffer)
        free(buffer);
    }
    if (count <= 0)
      count = 1;
#endif
    PUSH(ValInt((int64_t)count));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuLogicalCores") == 0) {
    int count = 1;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    count = (int)si.dwNumberOfProcessors;
#endif
    PUSH(ValInt((int64_t)count));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CpuPageSize") == 0) {
    int64_t pageSize = 4096;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    pageSize = (int64_t)si.dwPageSize;
#endif
    PUSH(ValInt(pageSize));
    *stacktopptr = stacktop;
    return 1;
  }
  {
    int chained = ExecuteStdlibOsIpc(vm, task, name, argc, stacktopptr);
    if (chained != 0) {
      return chained;
    }
  }
  return 0;
#undef PUSH
#undef POP
}
