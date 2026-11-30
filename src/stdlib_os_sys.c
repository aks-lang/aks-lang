// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "stdlib_os_internal.h"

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
#ifdef _WIN32
      char buf[4096];
      DWORD len = GetEnvironmentVariableA(key, buf, sizeof(buf));
      if (len > 0 && len < sizeof(buf)) {
        res = ValStrLen(buf, (int)len);
      }
#else
      const char *val = getenv(key);
      if (val)
        res = ValStr(val);
#endif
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
  if (strcmp(name, "RegistryGetString") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: RegistryGetString() expects 3 arguments "
                      "(root, subkey, name)\n");
      return -1;
    }
    AKSValue n_val = POP();
    AKSValue k_val = POP();
    AKSValue r_val = POP();
    AKSValue res = ValNull();
    if (ValKind(r_val) == VALSTR && ValKind(k_val) == VALSTR &&
        ValKind(n_val) == VALSTR) {
#ifdef _WIN32
      const char *root = ValToStrPtr(r_val)->data;
      const char *subkey = ValToStrPtr(k_val)->data;
      const char *valName = ValToStrPtr(n_val)->data;
      HKEY hRoot = HKEY_CURRENT_USER;
      if (strcmp(root, "HKLM") == 0)
        hRoot = HKEY_LOCAL_MACHINE;
      else if (strcmp(root, "HKCR") == 0)
        hRoot = HKEY_CLASSES_ROOT;
      HKEY hKey = NULL;
      if (RegOpenKeyExA(hRoot, subkey, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        char buf[1024];
        DWORD sz = sizeof(buf);
        DWORD type = 0;
        if (RegQueryValueExA(hKey, valName, NULL, &type, (LPBYTE)buf, &sz) ==
            ERROR_SUCCESS) {
          if (type == REG_SZ || type == REG_EXPAND_SZ) {
            res = ValStr(buf);
          }
        }
        RegCloseKey(hKey);
      }
#endif
    }
    ValFree(&n_val);
    ValFree(&k_val);
    ValFree(&r_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegistrySetString") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: RegistrySetString() expects 4 arguments "
                      "(root, subkey, name, val)\n");
      return -1;
    }
    AKSValue v_val = POP();
    AKSValue n_val = POP();
    AKSValue k_val = POP();
    AKSValue r_val = POP();
    int ok = 0;
    if (ValKind(r_val) == VALSTR && ValKind(k_val) == VALSTR &&
        ValKind(n_val) == VALSTR && ValKind(v_val) == VALSTR) {
#ifdef _WIN32
      const char *root = ValToStrPtr(r_val)->data;
      const char *subkey = ValToStrPtr(k_val)->data;
      const char *valName = ValToStrPtr(n_val)->data;
      const char *valStr = ValToStrPtr(v_val)->data;
      HKEY hRoot = HKEY_CURRENT_USER;
      if (strcmp(root, "HKLM") == 0)
        hRoot = HKEY_LOCAL_MACHINE;
      else if (strcmp(root, "HKCR") == 0)
        hRoot = HKEY_CLASSES_ROOT;
      HKEY hKey = NULL;
      if (RegCreateKeyExA(hRoot, subkey, 0, NULL, 0, KEY_WRITE, NULL, &hKey,
                          NULL) == ERROR_SUCCESS) {
        if (RegSetValueExA(hKey, valName, 0, REG_SZ, (const BYTE *)valStr,
                           (DWORD)strlen(valStr) + 1) == ERROR_SUCCESS) {
          ok = 1;
        }
        RegCloseKey(hKey);
      }
#endif
    }
    ValFree(&v_val);
    ValFree(&n_val);
    ValFree(&k_val);
    ValFree(&r_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegistryGetDword") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: RegistryGetDword() expects 3 arguments "
                      "(root, subkey, name)\n");
      return -1;
    }
    AKSValue n_val = POP();
    AKSValue k_val = POP();
    AKSValue r_val = POP();
    AKSValue res = ValNull();
    if (ValKind(r_val) == VALSTR && ValKind(k_val) == VALSTR &&
        ValKind(n_val) == VALSTR) {
#ifdef _WIN32
      const char *root = ValToStrPtr(r_val)->data;
      const char *subkey = ValToStrPtr(k_val)->data;
      const char *valName = ValToStrPtr(n_val)->data;
      HKEY hRoot = HKEY_CURRENT_USER;
      if (strcmp(root, "HKLM") == 0)
        hRoot = HKEY_LOCAL_MACHINE;
      else if (strcmp(root, "HKCR") == 0)
        hRoot = HKEY_CLASSES_ROOT;
      HKEY hKey = NULL;
      if (RegOpenKeyExA(hRoot, subkey, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD dwVal = 0;
        DWORD sz = sizeof(dwVal);
        DWORD type = 0;
        if (RegQueryValueExA(hKey, valName, NULL, &type, (LPBYTE)&dwVal, &sz) ==
            ERROR_SUCCESS) {
          if (type == REG_DWORD) {
            res = ValInt((int64_t)dwVal);
          }
        }
        RegCloseKey(hKey);
      }
#endif
    }
    ValFree(&n_val);
    ValFree(&k_val);
    ValFree(&r_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegistrySetDword") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: RegistrySetDword() expects 4 arguments "
                      "(root, subkey, name, val)\n");
      return -1;
    }
    AKSValue v_val = POP();
    AKSValue n_val = POP();
    AKSValue k_val = POP();
    AKSValue r_val = POP();
    int ok = 0;
    if (ValKind(r_val) == VALSTR && ValKind(k_val) == VALSTR &&
        ValKind(n_val) == VALSTR) {
#ifdef _WIN32
      const char *root = ValToStrPtr(r_val)->data;
      const char *subkey = ValToStrPtr(k_val)->data;
      const char *valName = ValToStrPtr(n_val)->data;
      DWORD dwVal = (DWORD)ValToInt(v_val);
      HKEY hRoot = HKEY_CURRENT_USER;
      if (strcmp(root, "HKLM") == 0)
        hRoot = HKEY_LOCAL_MACHINE;
      else if (strcmp(root, "HKCR") == 0)
        hRoot = HKEY_CLASSES_ROOT;
      HKEY hKey = NULL;
      if (RegCreateKeyExA(hRoot, subkey, 0, NULL, 0, KEY_WRITE, NULL, &hKey,
                          NULL) == ERROR_SUCCESS) {
        if (RegSetValueExA(hKey, valName, 0, REG_DWORD, (const BYTE *)&dwVal,
                           sizeof(dwVal)) == ERROR_SUCCESS) {
          ok = 1;
        }
        RegCloseKey(hKey);
      }
#endif
    }
    ValFree(&v_val);
    ValFree(&n_val);
    ValFree(&k_val);
    ValFree(&r_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RegistryDeleteValue") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: RegistryDeleteValue() expects 3 "
                      "arguments (root, subkey, name)\n");
      return -1;
    }
    AKSValue n_val = POP();
    AKSValue k_val = POP();
    AKSValue r_val = POP();
    int ok = 0;
    if (ValKind(r_val) == VALSTR && ValKind(k_val) == VALSTR &&
        ValKind(n_val) == VALSTR) {
#ifdef _WIN32
      const char *root = ValToStrPtr(r_val)->data;
      const char *subkey = ValToStrPtr(k_val)->data;
      const char *valName = ValToStrPtr(n_val)->data;
      HKEY hRoot = HKEY_CURRENT_USER;
      if (strcmp(root, "HKLM") == 0)
        hRoot = HKEY_LOCAL_MACHINE;
      else if (strcmp(root, "HKCR") == 0)
        hRoot = HKEY_CLASSES_ROOT;
      HKEY hKey = NULL;
      if (RegOpenKeyExA(hRoot, subkey, 0, KEY_SET_VALUE, &hKey) ==
          ERROR_SUCCESS) {
        ok = (RegDeleteValueA(hKey, valName) == ERROR_SUCCESS) ? 1 : 0;
        RegCloseKey(hKey);
      }
#endif
    }
    ValFree(&n_val);
    ValFree(&k_val);
    ValFree(&r_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleSetColor") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: ConsoleSetColor() expects 2 arguments (fg, bg)\n");
      return -1;
    }
    AKSValue bg_val = POP();
    AKSValue fg_val = POP();
    int ok = 0;
#ifdef _WIN32
    WORD fg = (WORD)ValToInt(fg_val);
    WORD bg = (WORD)ValToInt(bg_val);
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    WORD attr = (WORD)(fg | (bg << 4));
    if (hConsole != INVALID_HANDLE_VALUE &&
        SetConsoleTextAttribute(hConsole, attr)) {
      ok = 1;
    } else {
      HANDLE hCon = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
      if (hCon != INVALID_HANDLE_VALUE) {
        ok = SetConsoleTextAttribute(hCon, attr) ? 1 : 0;
        CloseHandle(hCon);
      } else {
        ok = 1;
      }
    }
#else
    ok = 1;
#endif
    ValFree(&bg_val);
    ValFree(&fg_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleResetColor") == 0) {
    int ok = 0;
#ifdef _WIN32
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    WORD attr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
    if (hConsole != INVALID_HANDLE_VALUE &&
        SetConsoleTextAttribute(hConsole, attr)) {
      ok = 1;
    } else {
      HANDLE hCon = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
      if (hCon != INVALID_HANDLE_VALUE) {
        ok = SetConsoleTextAttribute(hCon, attr) ? 1 : 0;
        CloseHandle(hCon);
      } else {
        ok = 1;
      }
    }
#else
    ok = 1;
#endif
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleSetCursorPos") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: ConsoleSetCursorPos() expects 2 arguments (x, y)\n");
      return -1;
    }
    AKSValue y_val = POP();
    AKSValue x_val = POP();
    int ok = 0;
#ifdef _WIN32
    SHORT x = (SHORT)ValToInt(x_val);
    SHORT y = (SHORT)ValToInt(y_val);
    COORD pos = {x, y};
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hConsole != INVALID_HANDLE_VALUE &&
        SetConsoleCursorPosition(hConsole, pos)) {
      ok = 1;
    } else {
      HANDLE hCon = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
      if (hCon != INVALID_HANDLE_VALUE) {
        ok = SetConsoleCursorPosition(hCon, pos) ? 1 : 0;
        CloseHandle(hCon);
      } else {
        ok = 1;
      }
    }
#else
    ok = 1;
#endif
    ValFree(&y_val);
    ValFree(&x_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleGetSize") == 0) {
    AKSValue res = ValArr(2);
    AKSArray *arr = ValToArr(res);
#ifdef _WIN32
    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (hConsole != INVALID_HANDLE_VALUE &&
        GetConsoleScreenBufferInfo(hConsole, &csbi)) {
      int width = csbi.srWindow.Right - csbi.srWindow.Left + 1;
      int height = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
      arr->items[arr->count++] = ValInt(width);
      arr->items[arr->count++] = ValInt(height);
    } else {
      arr->items[arr->count++] = ValInt(80);
      arr->items[arr->count++] = ValInt(25);
    }
#else
    arr->items[arr->count++] = ValInt(80);
    arr->items[arr->count++] = ValInt(25);
#endif
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DiskVolumeFreeSpace") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: DiskVolumeFreeSpace() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue p_val = POP();
    int64_t freeBytesVal = 0;
    if (ValKind(p_val) == VALSTR) {
#ifdef _WIN32
      const char *path = ValToStrPtr(p_val)->data;
      ULARGE_INTEGER freeBytes, totalBytes, totalFree;
      if (GetDiskFreeSpaceExA(path, &freeBytes, &totalBytes, &totalFree)) {
        freeBytesVal = (int64_t)freeBytes.QuadPart;
      }
#endif
    }
    ValFree(&p_val);
    PUSH(ValInt(freeBytesVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DiskVolumeTotalSpace") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: DiskVolumeTotalSpace() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue p_val = POP();
    int64_t totalBytesVal = 0;
    if (ValKind(p_val) == VALSTR) {
#ifdef _WIN32
      const char *path = ValToStrPtr(p_val)->data;
      ULARGE_INTEGER freeBytes, totalBytes, totalFree;
      if (GetDiskFreeSpaceExA(path, &freeBytes, &totalBytes, &totalFree)) {
        totalBytesVal = (int64_t)totalBytes.QuadPart;
      }
#endif
    }
    ValFree(&p_val);
    PUSH(ValInt(totalBytesVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DiskVolumeVolumeName") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: DiskVolumeVolumeName() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue p_val = POP();
    char volName[MAX_PATH + 1] = {0};
    if (ValKind(p_val) == VALSTR) {
#ifdef _WIN32
      const char *path = ValToStrPtr(p_val)->data;
      char fsName[MAX_PATH + 1] = {0};
      GetVolumeInformationA(path, volName, sizeof(volName), NULL, NULL, NULL,
                            fsName, sizeof(fsName));
#endif
    }
    ValFree(&p_val);
    PUSH(ValStr(volName));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DiskVolumeFileSystemName") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: DiskVolumeFileSystemName() expects 1 "
                      "argument (path)\n");
      return -1;
    }
    AKSValue p_val = POP();
    char fsName[MAX_PATH + 1] = {0};
    if (ValKind(p_val) == VALSTR) {
#ifdef _WIN32
      const char *path = ValToStrPtr(p_val)->data;
      char volName[MAX_PATH + 1] = {0};
      GetVolumeInformationA(path, volName, sizeof(volName), NULL, NULL, NULL,
                            fsName, sizeof(fsName));
#endif
    }
    ValFree(&p_val);
    PUSH(ValStr(fsName));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSyncCreateMutex") == 0) {
    int64_t handleId = 0;
#ifdef _WIN32
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)malloc(sizeof(CRITICAL_SECTION));
    if (cs) {
      InitializeCriticalSection(cs);
      handleId = (int64_t)(uintptr_t)cs;
    }
#endif
    PUSH(ValInt(handleId));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSyncLock") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ThreadSyncLock() expects 1 argument (mutex_id)\n");
      return -1;
    }
    AKSValue h_val = POP();
    int ok = 0;
#ifdef _WIN32
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)(uintptr_t)ValToInt(h_val);
    if (cs) {
      EnterCriticalSection(cs);
      ok = 1;
    }
#endif
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSyncUnlock") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ThreadSyncUnlock() expects 1 argument (mutex_id)\n");
      return -1;
    }
    AKSValue h_val = POP();
    int ok = 0;
#ifdef _WIN32
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)(uintptr_t)ValToInt(h_val);
    if (cs) {
      LeaveCriticalSection(cs);
      ok = 1;
    }
#endif
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSyncDestroy") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ThreadSyncDestroy() expects 1 argument (mutex_id)\n");
      return -1;
    }
    AKSValue h_val = POP();
    int ok = 0;
#ifdef _WIN32
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)(uintptr_t)ValToInt(h_val);
    if (cs) {
      DeleteCriticalSection(cs);
      free(cs);
      ok = 1;
    }
#endif
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemPowerAcStatus") == 0) {
    int64_t status = 255;
#ifdef _WIN32
    SYSTEM_POWER_STATUS sps;
    if (GetSystemPowerStatus(&sps)) {
      status = (int64_t)sps.ACLineStatus;
    }
#endif
    PUSH(ValInt(status));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemPowerBatteryPercent") == 0) {
    int64_t percent = 255;
#ifdef _WIN32
    SYSTEM_POWER_STATUS sps;
    if (GetSystemPowerStatus(&sps)) {
      percent = (int64_t)sps.BatteryLifePercent;
    }
#endif
    PUSH(ValInt(percent));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemPowerBatteryLifeTime") == 0) {
    int64_t lifeTime = -1;
#ifdef _WIN32
    SYSTEM_POWER_STATUS sps;
    if (GetSystemPowerStatus(&sps)) {
      lifeTime = (int64_t)(int32_t)sps.BatteryLifeTime;
    }
#endif
    PUSH(ValInt(lifeTime));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemPowerIsCharging") == 0) {
    int isCharging = 0;
#ifdef _WIN32
    SYSTEM_POWER_STATUS sps;
    if (GetSystemPowerStatus(&sps)) {
      isCharging = (sps.BatteryFlag & 8) ? 1 : 0;
    }
#endif
    PUSH(ValBool(isCharging));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NetworkInterfacePrimaryIp") == 0) {
    char ipStr[64] = "127.0.0.1";
#ifdef _WIN32
    ULONG bufLen = sizeof(IP_ADAPTER_INFO);
    PIP_ADAPTER_INFO pAdapterInfo = (IP_ADAPTER_INFO *)malloc(bufLen);
    if (pAdapterInfo &&
        GetAdaptersInfo(pAdapterInfo, &bufLen) == ERROR_BUFFER_OVERFLOW) {
      free(pAdapterInfo);
      pAdapterInfo = (IP_ADAPTER_INFO *)malloc(bufLen);
    }
    if (pAdapterInfo && GetAdaptersInfo(pAdapterInfo, &bufLen) == NO_ERROR) {
      PIP_ADAPTER_INFO pAdapter = pAdapterInfo;
      while (pAdapter) {
        if (pAdapter->IpAddressList.IpAddress.String[0] != '\0' &&
            strcmp(pAdapter->IpAddressList.IpAddress.String, "0.0.0.0") != 0) {
          strncpy(ipStr, pAdapter->IpAddressList.IpAddress.String,
                  sizeof(ipStr) - 1);
          ipStr[sizeof(ipStr) - 1] = '\0';
          break;
        }
        pAdapter = pAdapter->Next;
      }
    }
    if (pAdapterInfo)
      free(pAdapterInfo);
#endif
    PUSH(ValStr(ipStr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "NetworkInterfacePrimaryMac") == 0) {
    char macStr[64] = "00:00:00:00:00:00";
#ifdef _WIN32
    ULONG bufLen = sizeof(IP_ADAPTER_INFO);
    PIP_ADAPTER_INFO pAdapterInfo = (IP_ADAPTER_INFO *)malloc(bufLen);
    if (pAdapterInfo &&
        GetAdaptersInfo(pAdapterInfo, &bufLen) == ERROR_BUFFER_OVERFLOW) {
      free(pAdapterInfo);
      pAdapterInfo = (IP_ADAPTER_INFO *)malloc(bufLen);
    }
    if (pAdapterInfo && GetAdaptersInfo(pAdapterInfo, &bufLen) == NO_ERROR) {
      PIP_ADAPTER_INFO pAdapter = pAdapterInfo;
      while (pAdapter) {
        if (pAdapter->AddressLength >= 6) {
          sprintf(macStr, "%02X:%02X:%02X:%02X:%02X:%02X", pAdapter->Address[0],
                  pAdapter->Address[1], pAdapter->Address[2],
                  pAdapter->Address[3], pAdapter->Address[4],
                  pAdapter->Address[5]);
          break;
        }
        pAdapter = pAdapter->Next;
      }
    }
    if (pAdapterInfo)
      free(pAdapterInfo);
#endif
    PUSH(ValStr(macStr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSemaphoreCreate") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: OsSemaphoreCreate() expects 3 arguments "
                      "(init_count, max_count, name)\n");
      return -1;
    }
    AKSValue NameVal = POP();
    AKSValue MaxVal = POP();
    AKSValue InitVal = POP();
    AKSValue ResVal = ValInt(0);
#ifdef _WIN32
    const char *NameStr =
        (ValKind(NameVal) == VALSTR) ? ValToStrPtr(NameVal)->data : NULL;
    LONG InitCount = (LONG)ValToInt(InitVal);
    LONG MaxCount = (LONG)ValToInt(MaxVal);
    HANDLE SemHandle = CreateSemaphoreA(NULL, InitCount, MaxCount, NameStr);
    ResVal = ValInt((int64_t)(uintptr_t)SemHandle);
#else
    ResVal = ValInt(1);
#endif
    ValFree(&InitVal);
    ValFree(&MaxVal);
    ValFree(&NameVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSemaphoreAcquire") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: OsSemaphoreAcquire() expects 2 arguments "
                      "(sem, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue SemVal = POP();
    AKSValue ResVal = ValBool(0);
#ifdef _WIN32
    HANDLE SemHandle = (HANDLE)(uintptr_t)ValToInt(SemVal);
    DWORD TimeoutMs = (DWORD)ValToInt(TimeoutVal);
    if (SemHandle && SemHandle != INVALID_HANDLE_VALUE) {
      DWORD WaitResult = WaitForSingleObject(SemHandle, TimeoutMs);
      ResVal = ValBool(WaitResult == WAIT_OBJECT_0 ? 1 : 0);
    }
#else
    ResVal = ValBool(1);
#endif
    ValFree(&SemVal);
    ValFree(&TimeoutVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSemaphoreRelease") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: OsSemaphoreRelease() expects 2 arguments "
                      "(sem, count)\n");
      return -1;
    }
    AKSValue CountVal = POP();
    AKSValue SemVal = POP();
    AKSValue ResVal = ValInt(-1);
#ifdef _WIN32
    HANDLE SemHandle = (HANDLE)(uintptr_t)ValToInt(SemVal);
    LONG RelCount = (LONG)ValToInt(CountVal);
    LONG PrevCount = 0;
    if (SemHandle && SemHandle != INVALID_HANDLE_VALUE) {
      if (ReleaseSemaphore(SemHandle, RelCount, &PrevCount)) {
        ResVal = ValInt((int64_t)PrevCount);
      }
    }
#else
    ResVal = ValInt(0);
#endif
    ValFree(&SemVal);
    ValFree(&CountVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSemaphoreDestroy") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsSemaphoreDestroy() expects 1 argument (sem)\n");
      return -1;
    }
    AKSValue SemVal = POP();
#ifdef _WIN32
    HANDLE SemHandle = (HANDLE)(uintptr_t)ValToInt(SemVal);
    if (SemHandle && SemHandle != INVALID_HANDLE_VALUE) {
      CloseHandle(SemHandle);
    }
#endif
    ValFree(&SemVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWorkingSetCurrent") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessWorkingSetCurrent() expects 1 "
                      "argument (pid)\n");
      return -1;
    }
    AKSValue PidVal = POP();
    int64_t WorkingSetBytes = 0;
#ifdef _WIN32
    DWORD TargetPid = (DWORD)ValToInt(PidVal);
    HANDLE ProcHandle =
        (TargetPid == 0)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE,
                          TargetPid);
    if (ProcHandle) {
      PROCESS_MEMORY_COUNTERS Pmc;
      memset(&Pmc, 0, sizeof(Pmc));
      if (GetProcessMemoryInfo(ProcHandle, &Pmc, sizeof(Pmc))) {
        WorkingSetBytes = (int64_t)Pmc.WorkingSetSize;
      }
      if (TargetPid != 0) {
        CloseHandle(ProcHandle);
      }
    }
#endif
    ValFree(&PidVal);
    PUSH(ValInt(WorkingSetBytes));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWorkingSetPeak") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ProcessWorkingSetPeak() expects 1 argument (pid)\n");
      return -1;
    }
    AKSValue PidVal = POP();
    int64_t PeakWorkingSetBytes = 0;
#ifdef _WIN32
    DWORD TargetPid = (DWORD)ValToInt(PidVal);
    HANDLE ProcHandle =
        (TargetPid == 0)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE,
                          TargetPid);
    if (ProcHandle) {
      PROCESS_MEMORY_COUNTERS Pmc;
      memset(&Pmc, 0, sizeof(Pmc));
      if (GetProcessMemoryInfo(ProcHandle, &Pmc, sizeof(Pmc))) {
        PeakWorkingSetBytes = (int64_t)Pmc.PeakWorkingSetSize;
      }
      if (TargetPid != 0) {
        CloseHandle(ProcHandle);
      }
    }
#endif
    ValFree(&PidVal);
    PUSH(ValInt(PeakWorkingSetBytes));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWorkingSetPageFaults") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessWorkingSetPageFaults() expects 1 "
                      "argument (pid)\n");
      return -1;
    }
    AKSValue PidVal = POP();
    int64_t PageFaultCount = 0;
#ifdef _WIN32
    DWORD TargetPid = (DWORD)ValToInt(PidVal);
    HANDLE ProcHandle =
        (TargetPid == 0)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE,
                          TargetPid);
    if (ProcHandle) {
      PROCESS_MEMORY_COUNTERS Pmc;
      memset(&Pmc, 0, sizeof(Pmc));
      if (GetProcessMemoryInfo(ProcHandle, &Pmc, sizeof(Pmc))) {
        PageFaultCount = (int64_t)Pmc.PageFaultCount;
      }
      if (TargetPid != 0) {
        CloseHandle(ProcHandle);
      }
    }
#endif
    ValFree(&PidVal);
    PUSH(ValInt(PageFaultCount));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessWorkingSetTrim") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ProcessWorkingSetTrim() expects 1 argument (pid)\n");
      return -1;
    }
    AKSValue PidVal = POP();
    BOOL TrimSuccess = FALSE;
#ifdef _WIN32
    DWORD TargetPid = (DWORD)ValToInt(PidVal);
    HANDLE ProcHandle =
        (TargetPid == 0)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_INFORMATION, FALSE,
                          TargetPid);
    if (ProcHandle) {
      TrimSuccess = EmptyWorkingSet(ProcHandle);
      if (TargetPid != 0) {
        CloseHandle(ProcHandle);
      }
    }
#endif
    ValFree(&PidVal);
    PUSH(ValBool(TrimSuccess ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardwareTimestampRdtsc") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: HardwareTimestampRdtsc() expects 0 arguments\n");
      return -1;
    }
    uint64_t CycleCount = 0;
#ifdef _WIN32
    CycleCount = __rdtsc();
#endif
    PUSH(ValInt((int64_t)(CycleCount & 0x7FFFFFFFFFFFFFFFLL)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardwareTimestampRdtscp") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: HardwareTimestampRdtscp() expects 0 arguments\n");
      return -1;
    }
    uint64_t CycleCount = 0;
    unsigned int CoreId = 0;
#ifdef _WIN32
    CycleCount = __rdtscp(&CoreId);
#endif
    AKSValue ResStruct = ValStruct("HardwareTimestampRdtscpResult");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("cycles");
    StructPtr->fieldvals[0] =
        ValInt((int64_t)(CycleCount & 0x7FFFFFFFFFFFFFFFLL));
    StructPtr->fieldnames[1] = strdup("core_id");
    StructPtr->fieldvals[1] = ValInt((int64_t)CoreId);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardwareTimestampTicksPerSecond") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: HardwareTimestampTicksPerSecond() "
                      "expects 0 arguments\n");
      return -1;
    }
    int64_t TicksPerSec = 10000000;
#ifdef _WIN32
    LARGE_INTEGER Freq;
    if (QueryPerformanceFrequency(&Freq)) {
      TicksPerSec = (int64_t)Freq.QuadPart;
    }
#endif
    PUSH(ValInt(TicksPerSec));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardwareTimestampNanoseconds") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: HardwareTimestampNanoseconds() expects 0 "
                      "arguments\n");
      return -1;
    }
    int64_t TotalNanoseconds = 0;
#ifdef _WIN32
    LARGE_INTEGER Freq, Counter;
    if (QueryPerformanceFrequency(&Freq) && QueryPerformanceCounter(&Counter) &&
        Freq.QuadPart > 0) {
      TotalNanoseconds =
          (int64_t)((Counter.QuadPart / Freq.QuadPart) * 1000000000LL +
                    ((Counter.QuadPart % Freq.QuadPart) * 1000000000LL) /
                        Freq.QuadPart);
    }
#endif
    PUSH(ValInt(TotalNanoseconds));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileLockAcquireShared") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: FileLockAcquireShared() expects 4 "
                      "arguments (path, offset, length, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue LenVal = POP();
    AKSValue OffVal = POP();
    AKSValue PathVal = POP();
    AKSValue ResVal = ValInt(0);
#ifdef _WIN32
    if (ValKind(PathVal) == VALSTR) {
      const char *FilePath = ValToStrPtr(PathVal)->data;
      HANDLE FileHandle = CreateFileA(FilePath, GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      if (FileHandle != INVALID_HANDLE_VALUE) {
        OVERLAPPED OverlappedStruct;
        memset(&OverlappedStruct, 0, sizeof(OverlappedStruct));
        OverlappedStruct.Offset = (DWORD)ValToInt(OffVal);
        DWORD LockLength = (DWORD)ValToInt(LenVal);
        if (LockFileEx(FileHandle, 0, 0, LockLength, 0, &OverlappedStruct)) {
          ResVal = ValInt((int64_t)(uintptr_t)FileHandle);
        } else {
          CloseHandle(FileHandle);
        }
      }
    }
#else
    if (ValKind(PathVal) == VALSTR) {
      const char *FilePath = ValToStrPtr(PathVal)->data;
      int fd = AksPosixOpen(FilePath, O_RDWR | O_CREAT, 0666);
      if (fd >= 0) {
        struct flock fl;
        memset(&fl, 0, sizeof(fl));
        fl.l_type = F_RDLCK;
        fl.l_whence = SEEK_SET;
        fl.l_start = (off_t)ValToInt(OffVal);
        fl.l_len = (off_t)ValToInt(LenVal);
#ifdef F_OFD_SETLK
        if (fcntl(fd, F_OFD_SETLK, &fl) == 0) {
#else
        if (fcntl(fd, F_SETLK, &fl) == 0) {
#endif
          ResVal = ValInt((int64_t)(fd + 1));
        } else {
          close(fd);
        }
      }
    }
#endif
    ValFree(&PathVal);
    ValFree(&OffVal);
    ValFree(&LenVal);
    ValFree(&TimeoutVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileLockAcquireExclusive") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: FileLockAcquireExclusive() expects 4 "
                      "arguments (path, offset, length, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue LenVal = POP();
    AKSValue OffVal = POP();
    AKSValue PathVal = POP();
    AKSValue ResVal = ValInt(0);
#ifdef _WIN32
    if (ValKind(PathVal) == VALSTR) {
      const char *FilePath = ValToStrPtr(PathVal)->data;
      HANDLE FileHandle = CreateFileA(FilePath, GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      if (FileHandle != INVALID_HANDLE_VALUE) {
        OVERLAPPED OverlappedStruct;
        memset(&OverlappedStruct, 0, sizeof(OverlappedStruct));
        OverlappedStruct.Offset = (DWORD)ValToInt(OffVal);
        DWORD LockLength = (DWORD)ValToInt(LenVal);
        if (LockFileEx(FileHandle, LOCKFILE_EXCLUSIVE_LOCK, 0, LockLength, 0,
                       &OverlappedStruct)) {
          ResVal = ValInt((int64_t)(uintptr_t)FileHandle);
        } else {
          CloseHandle(FileHandle);
        }
      }
    }
#else
    if (ValKind(PathVal) == VALSTR) {
      const char *FilePath = ValToStrPtr(PathVal)->data;
      int fd = AksPosixOpen(FilePath, O_RDWR | O_CREAT, 0666);
      if (fd >= 0) {
        struct flock fl;
        memset(&fl, 0, sizeof(fl));
        fl.l_type = F_WRLCK;
        fl.l_whence = SEEK_SET;
        fl.l_start = (off_t)ValToInt(OffVal);
        fl.l_len = (off_t)ValToInt(LenVal);
#ifdef F_OFD_SETLK
        if (fcntl(fd, F_OFD_SETLK, &fl) == 0) {
#else
        if (fcntl(fd, F_SETLK, &fl) == 0) {
#endif
          ResVal = ValInt((int64_t)(fd + 1));
        } else {
          close(fd);
        }
      }
    }
#endif
    ValFree(&PathVal);
    ValFree(&OffVal);
    ValFree(&LenVal);
    ValFree(&TimeoutVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileLockRelease") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: FileLockRelease() expects 3 arguments "
                      "(handle, offset, length)\n");
      return -1;
    }
    AKSValue LenVal = POP();
    AKSValue OffVal = POP();
    AKSValue HandleVal = POP();
    BOOL UnlockOk = FALSE;
#ifdef _WIN32
    HANDLE FileHandle = (HANDLE)(uintptr_t)ValToInt(HandleVal);
    if (FileHandle && FileHandle != INVALID_HANDLE_VALUE) {
      OVERLAPPED OverlappedStruct;
      memset(&OverlappedStruct, 0, sizeof(OverlappedStruct));
      OverlappedStruct.Offset = (DWORD)ValToInt(OffVal);
      DWORD LockLength = (DWORD)ValToInt(LenVal);
      UnlockOk = UnlockFileEx(FileHandle, 0, LockLength, 0, &OverlappedStruct);
      CloseHandle(FileHandle);
    }
#else
    int fd = (int)(ValToInt(HandleVal) - 1);
    if (fd >= 0) {
      struct flock fl;
      memset(&fl, 0, sizeof(fl));
      fl.l_type = F_UNLCK;
      fl.l_whence = SEEK_SET;
      fl.l_start = (off_t)ValToInt(OffVal);
      fl.l_len = (off_t)ValToInt(LenVal);
#ifdef F_OFD_SETLK
      UnlockOk = (fcntl(fd, F_OFD_SETLK, &fl) == 0) ? TRUE : FALSE;
#else
      UnlockOk = (fcntl(fd, F_SETLK, &fl) == 0) ? TRUE : FALSE;
#endif
      close(fd);
    }
#endif
    ValFree(&HandleVal);
    ValFree(&OffVal);
    ValFree(&LenVal);
    PUSH(ValBool(UnlockOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileLockIsLocked") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: FileLockIsLocked() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue PathVal = POP();
    BOOL IsFileLocked = FALSE;
#ifdef _WIN32
    if (ValKind(PathVal) == VALSTR) {
      const char *FilePath = ValToStrPtr(PathVal)->data;
      HANDLE FileHandle =
          CreateFileA(FilePath, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
      if (FileHandle == INVALID_HANDLE_VALUE) {
        DWORD ErrorCode = GetLastError();
        if (ErrorCode == ERROR_SHARING_VIOLATION ||
            ErrorCode == ERROR_LOCK_VIOLATION) {
          IsFileLocked = TRUE;
        }
      } else {
        CloseHandle(FileHandle);
      }
    }
#else
    if (ValKind(PathVal) == VALSTR) {
      const char *FilePath = ValToStrPtr(PathVal)->data;
      int fd = AksPosixOpen(FilePath, O_RDWR, 0666);
      if (fd < 0)
        fd = AksPosixOpen(FilePath, O_RDONLY, 0666);
      if (fd >= 0) {
        struct flock fl;
        memset(&fl, 0, sizeof(fl));
        fl.l_type = F_WRLCK;
        fl.l_whence = SEEK_SET;
        fl.l_start = 0;
        fl.l_len = 0;
#ifdef F_OFD_GETLK
        if (fcntl(fd, F_OFD_GETLK, &fl) == 0 && fl.l_type != F_UNLCK) {
#else
        if (fcntl(fd, F_GETLK, &fl) == 0 && fl.l_type != F_UNLCK) {
#endif
          IsFileLocked = TRUE;
        }
        close(fd);
      }
    }
#endif
    ValFree(&PathVal);
    PUSH(ValBool(IsFileLocked ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsEventCreate") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: OsEventCreate() expects 3 arguments "
                      "(manual_reset, init_state, name)\n");
      return -1;
    }
    AKSValue NameVal = POP();
    AKSValue InitVal = POP();
    AKSValue ManualVal = POP();
    const char *NameStr =
        (ValKind(NameVal) == VALSTR) ? ValToStrPtr(NameVal)->data : NULL;
    BOOL ManualReset = ValToBool(ManualVal) ? TRUE : FALSE;
    BOOL InitState = ValToBool(InitVal) ? TRUE : FALSE;
#ifndef _WIN32
    (void)NameStr;
#endif
    HANDLE EventHandle = CreateEventA(NULL, ManualReset, InitState, NameStr);
    AKSValue ResVal = ValInt((int64_t)(uintptr_t)EventHandle);
    ValFree(&ManualVal);
    ValFree(&InitVal);
    ValFree(&NameVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsEventSet") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsEventSet() expects 1 argument (event)\n");
      return -1;
    }
    AKSValue EventVal = POP();
    BOOL SetOk = FALSE;
    HANDLE EventHandle = (HANDLE)(uintptr_t)ValToInt(EventVal);
    if (EventHandle && EventHandle != INVALID_HANDLE_VALUE) {
      SetOk = SetEvent(EventHandle);
    }
    ValFree(&EventVal);
    PUSH(ValBool(SetOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsEventReset") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsEventReset() expects 1 argument (event)\n");
      return -1;
    }
    AKSValue EventVal = POP();
    BOOL ResetOk = FALSE;
    HANDLE EventHandle = (HANDLE)(uintptr_t)ValToInt(EventVal);
    if (EventHandle && EventHandle != INVALID_HANDLE_VALUE) {
      ResetOk = ResetEvent(EventHandle);
    }
    ValFree(&EventVal);
    PUSH(ValBool(ResetOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsEventWait") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: OsEventWait() expects 2 arguments "
                      "(event, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue EventVal = POP();
    AKSValue ResVal = ValBool(0);
    HANDLE EventHandle = (HANDLE)(uintptr_t)ValToInt(EventVal);
    DWORD TimeoutMs = (DWORD)ValToInt(TimeoutVal);
    if (EventHandle && EventHandle != INVALID_HANDLE_VALUE) {
      DWORD WaitResult = WaitForSingleObject(EventHandle, TimeoutMs);
      ResVal = ValBool(WaitResult == WAIT_OBJECT_0 ? 1 : 0);
    }
    ValFree(&EventVal);
    ValFree(&TimeoutVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsEventDestroy") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsEventDestroy() expects 1 argument (event)\n");
      return -1;
    }
    AKSValue EventVal = POP();
    HANDLE EventHandle = (HANDLE)(uintptr_t)ValToInt(EventVal);
    if (EventHandle && EventHandle != INVALID_HANDLE_VALUE) {
      CloseHandle(EventHandle);
    }
    ValFree(&EventVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSchedulerSetAffinity") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadSchedulerSetAffinity() expects 1 "
                      "argument (mask)\n");
      return -1;
    }
    AKSValue MaskVal = POP();
    int64_t PrevAffinity = 0;
#ifdef _WIN32
    DWORD_PTR AffinityMask = (DWORD_PTR)ValToInt(MaskVal);
    DWORD_PTR PrevMask =
        SetThreadAffinityMask(GetCurrentThread(), AffinityMask);
    PrevAffinity = (int64_t)PrevMask;
#endif
    ValFree(&MaskVal);
    PUSH(ValInt(PrevAffinity));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSchedulerGetProcessAffinity") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: ThreadSchedulerGetProcessAffinity() "
                      "expects 0 arguments\n");
      return -1;
    }
    int64_t ProcessAffinity = 1;
#ifdef _WIN32
    DWORD_PTR ProcMask = 0, SysMask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &ProcMask, &SysMask)) {
      ProcessAffinity = (int64_t)ProcMask;
    }
#endif
    PUSH(ValInt(ProcessAffinity));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSchedulerSetPriority") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadSchedulerSetPriority() expects 1 "
                      "argument (priority)\n");
      return -1;
    }
    AKSValue PrioVal = POP();
    BOOL SetOk = FALSE;
#ifdef _WIN32
    int PriorityVal = (int)ValToInt(PrioVal);
    SetOk = SetThreadPriority(GetCurrentThread(), PriorityVal);
#endif
    ValFree(&PrioVal);
    PUSH(ValBool(SetOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadSchedulerGetPriority") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: ThreadSchedulerGetPriority() expects 0 arguments\n");
      return -1;
    }
    int CurrentPriority = 0;
#ifdef _WIN32
    CurrentPriority = GetThreadPriority(GetCurrentThread());
#endif
    PUSH(ValInt(CurrentPriority));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemLocaleCurrentLocaleName") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemLocaleCurrentLocaleName() expects "
                      "0 arguments\n");
      return -1;
    }
    char LocaleNameStr[128] = {0};
#ifdef _WIN32
    GetLocaleInfoA(LOCALE_USER_DEFAULT, LOCALE_SNAME, LocaleNameStr,
                   sizeof(LocaleNameStr));
    if (LocaleNameStr[0] == '\0')
      strcpy(LocaleNameStr, "en-US");
#else
    strcpy(LocaleNameStr, "en-US");
#endif
    PUSH(ValStr(LocaleNameStr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemLocaleTimezoneName") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: SystemLocaleTimezoneName() expects 0 arguments\n");
      return -1;
    }
    char TimezoneNameStr[128] = {0};
#ifdef _WIN32
    TIME_ZONE_INFORMATION TzInfo;
    memset(&TzInfo, 0, sizeof(TzInfo));
    GetTimeZoneInformation(&TzInfo);
    WideCharToMultiByte(CP_UTF8, 0, TzInfo.StandardName, -1, TimezoneNameStr,
                        sizeof(TimezoneNameStr), NULL, NULL);
    if (TimezoneNameStr[0] == '\0')
      strcpy(TimezoneNameStr, "UTC");
#else
    strcpy(TimezoneNameStr, "UTC");
#endif
    PUSH(ValStr(TimezoneNameStr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemLocaleTimezoneBiasMinutes") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemLocaleTimezoneBiasMinutes() "
                      "expects 0 arguments\n");
      return -1;
    }
    int64_t BiasMinutes = 0;
#ifdef _WIN32
    TIME_ZONE_INFORMATION TzInfo;
    memset(&TzInfo, 0, sizeof(TzInfo));
    GetTimeZoneInformation(&TzInfo);
    BiasMinutes = (int64_t)TzInfo.Bias;
#endif
    PUSH(ValInt(BiasMinutes));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemLocaleIsDaylightSaving") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemLocaleIsDaylightSaving() expects 0 "
                      "arguments\n");
      return -1;
    }
    BOOL IsDaylight = FALSE;
#ifdef _WIN32
    TIME_ZONE_INFORMATION TzInfo;
    memset(&TzInfo, 0, sizeof(TzInfo));
    DWORD TzResult = GetTimeZoneInformation(&TzInfo);
    IsDaylight = (TzResult == TIME_ZONE_ID_DAYLIGHT);
#endif
    PUSH(ValBool(IsDaylight ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitableTimerCreate") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: WaitableTimerCreate() expects 2 "
                      "arguments (manual_reset, name)\n");
      return -1;
    }
    AKSValue NameVal = POP();
    AKSValue ManualVal = POP();
    AKSValue ResVal = ValInt(0);
#ifdef _WIN32
    const char *NameStr =
        (ValKind(NameVal) == VALSTR) ? ValToStrPtr(NameVal)->data : NULL;
    BOOL ManualReset = ValToBool(ManualVal) ? TRUE : FALSE;
    HANDLE TimerHandle = CreateWaitableTimerA(NULL, ManualReset, NameStr);
    ResVal = ValInt((int64_t)(uintptr_t)TimerHandle);
#else
    ResVal = ValInt(1);
#endif
    ValFree(&ManualVal);
    ValFree(&NameVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitableTimerSet") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: WaitableTimerSet() expects 3 arguments "
                      "(timer, due_ms, period_ms)\n");
      return -1;
    }
    AKSValue PeriodVal = POP();
    AKSValue DueVal = POP();
    AKSValue TimerVal = POP();
    BOOL SetOk = FALSE;
#ifdef _WIN32
    HANDLE TimerHandle = (HANDLE)(uintptr_t)ValToInt(TimerVal);
    int64_t DueMs = ValToInt(DueVal);
    LONG PeriodMs = (LONG)ValToInt(PeriodVal);
    if (TimerHandle && TimerHandle != INVALID_HANDLE_VALUE) {
      LARGE_INTEGER DueTime;
      DueTime.QuadPart = -10000LL * DueMs;
      SetOk =
          SetWaitableTimer(TimerHandle, &DueTime, PeriodMs, NULL, NULL, FALSE);
    }
#endif
    ValFree(&TimerVal);
    ValFree(&DueVal);
    ValFree(&PeriodVal);
    PUSH(ValBool(SetOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitableTimerWait") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: WaitableTimerWait() expects 2 arguments "
                      "(timer, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue TimerVal = POP();
    AKSValue ResVal = ValBool(0);
#ifdef _WIN32
    HANDLE TimerHandle = (HANDLE)(uintptr_t)ValToInt(TimerVal);
    DWORD TimeoutMs = (DWORD)ValToInt(TimeoutVal);
    if (TimerHandle && TimerHandle != INVALID_HANDLE_VALUE) {
      DWORD WaitResult = WaitForSingleObject(TimerHandle, TimeoutMs);
      ResVal = ValBool(WaitResult == WAIT_OBJECT_0 ? 1 : 0);
    }
#else
    ResVal = ValBool(1);
#endif
    ValFree(&TimerVal);
    ValFree(&TimeoutVal);
    PUSH(ResVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitableTimerCancel") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: WaitableTimerCancel() expects 1 argument (timer)\n");
      return -1;
    }
    AKSValue TimerVal = POP();
    BOOL CancelOk = FALSE;
#ifdef _WIN32
    HANDLE TimerHandle = (HANDLE)(uintptr_t)ValToInt(TimerVal);
    if (TimerHandle && TimerHandle != INVALID_HANDLE_VALUE) {
      CancelOk = CancelWaitableTimer(TimerHandle);
    }
#endif
    ValFree(&TimerVal);
    PUSH(ValBool(CancelOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitableTimerDestroy") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: WaitableTimerDestroy() expects 1 argument (timer)\n");
      return -1;
    }
    AKSValue TimerVal = POP();
#ifdef _WIN32
    HANDLE TimerHandle = (HANDLE)(uintptr_t)ValToInt(TimerVal);
    if (TimerHandle && TimerHandle != INVALID_HANDLE_VALUE) {
      CloseHandle(TimerHandle);
    }
#endif
    ValFree(&TimerVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessTelemetryCommandLine") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: ProcessTelemetryCommandLine() expects 0 arguments\n");
      return -1;
    }
#ifdef _WIN32
    const char *CmdLineStr = GetCommandLineA();
    PUSH(ValStr(CmdLineStr ? CmdLineStr : ""));
#else
    char cmdline_buf[4096] = {0};
    FILE *fcmd = fopen("/proc/self/cmdline", "rb");
    if (fcmd) {
      size_t n = fread(cmdline_buf, 1, sizeof(cmdline_buf) - 1, fcmd);
      fclose(fcmd);
      if (n > 0) {
        for (size_t i = 0; i < n - 1; i++) {
          if (cmdline_buf[i] == '\0')
            cmdline_buf[i] = ' ';
        }
      }
    }
    PUSH(ValStr(cmdline_buf));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessTelemetryExecutablePath") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: ProcessTelemetryExecutablePath() expects "
                      "0 arguments\n");
      return -1;
    }
    char ExecutablePathBuf[512] = {0};
#ifdef _WIN32
    GetModuleFileNameA(NULL, ExecutablePathBuf, sizeof(ExecutablePathBuf));
#else
    ssize_t len = readlink("/proc/self/exe", ExecutablePathBuf,
                           sizeof(ExecutablePathBuf) - 1);
    if (len != -1) {
      ExecutablePathBuf[len] = '\0';
    }
#endif
    PUSH(ValStr(ExecutablePathBuf));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessTelemetryProcessId") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: ProcessTelemetryProcessId() expects 0 arguments\n");
      return -1;
    }
    int64_t CurrentPid = 0;
#ifdef _WIN32
    CurrentPid = (int64_t)GetCurrentProcessId();
#else
    CurrentPid = (int64_t)getpid();
#endif
    PUSH(ValInt(CurrentPid));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessTelemetryThreadId") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: ProcessTelemetryThreadId() expects 0 arguments\n");
      return -1;
    }
    int64_t CurrentTid = 0;
#ifdef _WIN32
    CurrentTid = (int64_t)GetCurrentThreadId();
#else
    CurrentTid = (int64_t)(uintptr_t)pthread_self();
#endif
    PUSH(ValInt(CurrentTid));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessTelemetryKernelUserCpuTimes") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: ProcessTelemetryKernelUserCpuTimes() "
                      "expects 0 arguments\n");
      return -1;
    }
    int64_t KernelTimeMs = 0;
    int64_t UserTimeMs = 0;
#ifdef _WIN32
    FILETIME CreationTime, ExitTime, KernelTime, UserTime;
    if (GetProcessTimes(GetCurrentProcess(), &CreationTime, &ExitTime,
                        &KernelTime, &UserTime)) {
      ULARGE_INTEGER KTime, UTime;
      KTime.LowPart = KernelTime.dwLowDateTime;
      KTime.HighPart = KernelTime.dwHighDateTime;
      UTime.LowPart = UserTime.dwLowDateTime;
      UTime.HighPart = UserTime.dwHighDateTime;
      KernelTimeMs = (int64_t)(KTime.QuadPart / 10000);
      UserTimeMs = (int64_t)(UTime.QuadPart / 10000);
    }
#endif
    AKSValue ResStruct = ValStruct("ProcessTelemetryCpuTimesResult");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("kernel_ms");
    StructPtr->fieldvals[0] = ValInt(KernelTimeMs);
    StructPtr->fieldnames[1] = strdup("user_ms");
    StructPtr->fieldvals[1] = ValInt(UserTimeMs);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockNew") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ReadWriteLockNew() expects 0 arguments\n");
      return -1;
    }
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)malloc(sizeof(SRWLOCK));
    if (LockPtr) {
      InitializeSRWLock(LockPtr);
    }
    PUSH(ValInt((int64_t)(uintptr_t)LockPtr));
#else
    pthread_rwlock_t *LockPtr =
        (pthread_rwlock_t *)malloc(sizeof(pthread_rwlock_t));
    if (LockPtr && pthread_rwlock_init(LockPtr, NULL) != 0) {
      free(LockPtr);
      LockPtr = NULL;
    }
    PUSH(ValInt((int64_t)(uintptr_t)LockPtr));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockLockShared") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ReadWriteLockLockShared() expects 1 "
                      "argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      AcquireSRWLockShared(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      pthread_rwlock_rdlock(LockPtr);
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockUnlockShared") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ReadWriteLockUnlockShared() expects 1 "
                      "argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      ReleaseSRWLockShared(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      pthread_rwlock_unlock(LockPtr);
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockLockExclusive") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ReadWriteLockLockExclusive() expects 1 "
                      "argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      AcquireSRWLockExclusive(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      pthread_rwlock_wrlock(LockPtr);
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockUnlockExclusive") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ReadWriteLockUnlockExclusive() expects 1 "
                      "argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      ReleaseSRWLockExclusive(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      pthread_rwlock_unlock(LockPtr);
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockTryLockShared") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ReadWriteLockTryLockShared() expects 1 "
                      "argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
    BOOL LockOk = FALSE;
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      LockOk = TryAcquireSRWLockShared(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      LockOk = (pthread_rwlock_tryrdlock(LockPtr) == 0) ? TRUE : FALSE;
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(LockOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockTryLockExclusive") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ReadWriteLockTryLockExclusive() expects "
                      "1 argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
    BOOL LockOk = FALSE;
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      LockOk = TryAcquireSRWLockExclusive(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      LockOk = (pthread_rwlock_trywrlock(LockPtr) == 0) ? TRUE : FALSE;
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(LockOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ReadWriteLockDestroy") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ReadWriteLockDestroy() expects 1 argument (lock)\n");
      return -1;
    }
    AKSValue LockVal = POP();
#ifdef _WIN32
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      free(LockPtr);
    }
#else
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    if (LockPtr) {
      pthread_rwlock_destroy(LockPtr);
      free(LockPtr);
    }
#endif
    ValFree(&LockVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemDisplayPrimaryResolution") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemDisplayPrimaryResolution() expects "
                      "0 arguments\n");
      return -1;
    }
    int ScreenWidth = 1920;
    int ScreenHeight = 1080;
#ifdef _WIN32
    ScreenWidth = GetSystemMetrics(SM_CXSCREEN);
    ScreenHeight = GetSystemMetrics(SM_CYSCREEN);
#endif
    AKSValue ResStruct = ValStruct("DisplayResolution");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("width");
    StructPtr->fieldvals[0] = ValInt(ScreenWidth);
    StructPtr->fieldnames[1] = strdup("height");
    StructPtr->fieldvals[1] = ValInt(ScreenHeight);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemDisplayVirtualScreenBounds") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemDisplayVirtualScreenBounds() "
                      "expects 0 arguments\n");
      return -1;
    }
    int VirtLeft = 0, VirtTop = 0, VirtWidth = 1920, VirtHeight = 1080;
#ifdef _WIN32
    VirtLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
    VirtTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    VirtWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    VirtHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
#endif
    AKSValue ResStruct = ValStruct("DisplayBounds");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 4;
    StructPtr->fieldnames = malloc(4 * sizeof(char *));
    StructPtr->fieldvals = malloc(4 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("left");
    StructPtr->fieldvals[0] = ValInt(VirtLeft);
    StructPtr->fieldnames[1] = strdup("top");
    StructPtr->fieldvals[1] = ValInt(VirtTop);
    StructPtr->fieldnames[2] = strdup("width");
    StructPtr->fieldvals[2] = ValInt(VirtWidth);
    StructPtr->fieldnames[3] = strdup("height");
    StructPtr->fieldvals[3] = ValInt(VirtHeight);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemDisplayWorkArea") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: SystemDisplayWorkArea() expects 0 arguments\n");
      return -1;
    }
    int WorkWidth = 1920, WorkHeight = 1080;
#ifdef _WIN32
    RECT WorkAreaRect;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &WorkAreaRect, 0)) {
      WorkWidth = WorkAreaRect.right - WorkAreaRect.left;
      WorkHeight = WorkAreaRect.bottom - WorkAreaRect.top;
    }
#endif
    AKSValue ResStruct = ValStruct("DisplayWorkArea");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("width");
    StructPtr->fieldvals[0] = ValInt(WorkWidth);
    StructPtr->fieldnames[1] = strdup("height");
    StructPtr->fieldvals[1] = ValInt(WorkHeight);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemDisplayMonitorCount") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: SystemDisplayMonitorCount() expects 0 arguments\n");
      return -1;
    }
    int MonitorCount = 1;
#ifdef _WIN32
    MonitorCount = GetSystemMetrics(SM_CMONITORS);
    if (MonitorCount <= 0)
      MonitorCount = 1;
#endif
    PUSH(ValInt(MonitorCount));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedSpinlockOpenOrCreate") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SharedSpinlockOpenOrCreate() expects 1 "
                      "argument (name)\n");
      return -1;
    }
    AKSValue NameVal = POP();
    HANDLE MapHandle = NULL;
    void *ViewPtr = NULL;
#ifdef _WIN32
    if (ValKind(NameVal) == VALSTR) {
      const char *NameStr = ValToStrPtr(NameVal)->data;
      MapHandle = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                     0, 64, NameStr);
      if (MapHandle) {
        ViewPtr = MapViewOfFile(MapHandle, FILE_MAP_ALL_ACCESS, 0, 0, 64);
      }
    }
#endif
    AKSValue ResStruct = ValStruct("SharedSpinlockHandle");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("map_id");
    StructPtr->fieldvals[0] = ValInt((int64_t)(uintptr_t)MapHandle);
    StructPtr->fieldnames[1] = strdup("view_id");
    StructPtr->fieldvals[1] = ValInt((int64_t)(uintptr_t)ViewPtr);
    ValFree(&NameVal);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedSpinlockAcquire") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SharedSpinlockAcquire() expects 2 "
                      "arguments (view_ptr, max_spins)\n");
      return -1;
    }
    AKSValue SpinVal = POP();
    AKSValue ViewVal = POP();
    BOOL Acquired = FALSE;
#ifdef _WIN32
    volatile LONG *LockPtr = (volatile LONG *)(uintptr_t)ValToInt(ViewVal);
    int MaxSpins = (int)ValToInt(SpinVal);
    if (MaxSpins <= 0)
      MaxSpins = 1000000;
    if (LockPtr) {
      for (int Spin = 0; Spin < MaxSpins; Spin++) {
        if (*LockPtr == 0 && InterlockedExchange(LockPtr, 1) == 0) {
          Acquired = TRUE;
          break;
        }
        _mm_pause();
      }
    }
#endif
    ValFree(&ViewVal);
    ValFree(&SpinVal);
    PUSH(ValBool(Acquired ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedSpinlockTryAcquire") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SharedSpinlockTryAcquire() expects 1 "
                      "argument (view_ptr)\n");
      return -1;
    }
    AKSValue ViewVal = POP();
    BOOL Acquired = FALSE;
#ifdef _WIN32
    volatile LONG *LockPtr = (volatile LONG *)(uintptr_t)ValToInt(ViewVal);
    if (LockPtr) {
      Acquired = (InterlockedExchange(LockPtr, 1) == 0);
    }
#endif
    ValFree(&ViewVal);
    PUSH(ValBool(Acquired ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedSpinlockRelease") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SharedSpinlockRelease() expects 1 "
                      "argument (view_ptr)\n");
      return -1;
    }
    AKSValue ViewVal = POP();
#ifdef _WIN32
    volatile LONG *LockPtr = (volatile LONG *)(uintptr_t)ValToInt(ViewVal);
    if (LockPtr) {
      InterlockedExchange(LockPtr, 0);
    }
#endif
    ValFree(&ViewVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedSpinlockDestroy") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SharedSpinlockDestroy() expects 2 "
                      "arguments (map_id, view_id)\n");
      return -1;
    }
    AKSValue ViewVal = POP();
    AKSValue MapVal = POP();
#ifdef _WIN32
    HANDLE MapHandle = (HANDLE)(uintptr_t)ValToInt(MapVal);
    void *ViewPtr = (void *)(uintptr_t)ValToInt(ViewVal);
    if (ViewPtr) {
      UnmapViewOfFile(ViewPtr);
    }
    if (MapHandle && MapHandle != INVALID_HANDLE_VALUE) {
      CloseHandle(MapHandle);
    }
#endif
    ValFree(&MapVal);
    ValFree(&ViewVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadBarrierNew") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadBarrierNew() expects 1 argument "
                      "(total_threads)\n");
      return -1;
    }
    AKSValue CountVal = POP();
#ifdef _WIN32
    PSYNCHRONIZATION_BARRIER BarrierPtr = NULL;
    DWORD TotalThreads = (DWORD)ValToInt(CountVal);
    if (TotalThreads < 1)
      TotalThreads = 1;
    BarrierPtr =
        (PSYNCHRONIZATION_BARRIER)malloc(sizeof(SYNCHRONIZATION_BARRIER));
    if (BarrierPtr) {
      InitializeSynchronizationBarrier(BarrierPtr, TotalThreads, -1);
    }
    PUSH(ValInt((int64_t)(uintptr_t)BarrierPtr));
#else
    int total = (int)ValToInt(CountVal);
    if (total < 1) total = 1;
    AksPosixBarrier *bp = (AksPosixBarrier *)calloc(1, sizeof(AksPosixBarrier));
    if (bp) {
      pthread_mutex_init(&bp->mtx, NULL);
      pthread_cond_init(&bp->cv, NULL);
      bp->threshold = total;
      bp->count = 0;
      bp->generation = 0;
    }
    PUSH(ValInt((int64_t)(uintptr_t)bp));
#endif
    ValFree(&CountVal);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadBarrierWait") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ThreadBarrierWait() expects 1 argument (barrier)\n");
      return -1;
    }
    AKSValue BarrierVal = POP();
    BOOL IsLeader = FALSE;
#ifdef _WIN32
    PSYNCHRONIZATION_BARRIER BarrierPtr =
        (PSYNCHRONIZATION_BARRIER)(uintptr_t)ValToInt(BarrierVal);
    if (BarrierPtr) {
      IsLeader = EnterSynchronizationBarrier(BarrierPtr, 0);
    }
#else
    AksPosixBarrier *bp = (AksPosixBarrier *)(uintptr_t)ValToInt(BarrierVal);
    if (bp) {
      pthread_mutex_lock(&bp->mtx);
      int gen = bp->generation;
      bp->count++;
      if (bp->count >= bp->threshold) {
        bp->count = 0;
        bp->generation++;
        pthread_cond_broadcast(&bp->cv);
        IsLeader = TRUE;
      } else {
        while (gen == bp->generation)
          pthread_cond_wait(&bp->cv, &bp->mtx);
      }
      pthread_mutex_unlock(&bp->mtx);
    }
#endif
    ValFree(&BarrierVal);
    PUSH(ValBool(IsLeader ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadBarrierDestroy") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadBarrierDestroy() expects 1 "
                      "argument (barrier)\n");
      return -1;
    }
    AKSValue BarrierVal = POP();
#ifdef _WIN32
    PSYNCHRONIZATION_BARRIER BarrierPtr =
        (PSYNCHRONIZATION_BARRIER)(uintptr_t)ValToInt(BarrierVal);
    if (BarrierPtr) {
      DeleteSynchronizationBarrier(BarrierPtr);
      free(BarrierPtr);
    }
#else
    AksPosixBarrier *bp = (AksPosixBarrier *)(uintptr_t)ValToInt(BarrierVal);
    if (bp) {
      pthread_cond_destroy(&bp->cv);
      pthread_mutex_destroy(&bp->mtx);
      free(bp);
    }
#endif
    ValFree(&BarrierVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JobObjectCreate") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: JobObjectCreate() expects 1 argument (name)\n");
      return -1;
    }
    AKSValue NameVal = POP();
    HANDLE JobHandle = NULL;
#ifdef _WIN32
    const char *NameStr =
        (ValKind(NameVal) == VALSTR) ? ValToStrPtr(NameVal)->data : NULL;
    JobHandle = CreateJobObjectA(NULL, NameStr);
#endif
    ValFree(&NameVal);
    PUSH(ValInt((int64_t)(uintptr_t)JobHandle));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JobObjectAssignProcess") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: JobObjectAssignProcess() expects 2 "
                      "arguments (job, pid)\n");
      return -1;
    }
    AKSValue PidVal = POP();
    AKSValue JobVal = POP();
    BOOL AssignOk = FALSE;
#ifdef _WIN32
    HANDLE JobHandle = (HANDLE)(uintptr_t)ValToInt(JobVal);
    DWORD Pid = (DWORD)ValToInt(PidVal);
    if (Pid == 0)
      Pid = GetCurrentProcessId();
    HANDLE ProcHandle =
        OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, Pid);
    if (ProcHandle && JobHandle) {
      AssignOk = AssignProcessToJobObject(JobHandle, ProcHandle);
      CloseHandle(ProcHandle);
    }
#endif
    ValFree(&JobVal);
    ValFree(&PidVal);
    PUSH(ValBool(AssignOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JobObjectSetMemoryLimit") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: JobObjectSetMemoryLimit() expects 2 "
                      "arguments (job, max_bytes)\n");
      return -1;
    }
    AKSValue BytesVal = POP();
    AKSValue JobVal = POP();
    BOOL LimitOk = FALSE;
#ifdef _WIN32
    HANDLE JobHandle = (HANDLE)(uintptr_t)ValToInt(JobVal);
    size_t MaxBytes = (size_t)ValToInt(BytesVal);
    if (JobHandle) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION LimitInfo = {0};
      LimitInfo.BasicLimitInformation.LimitFlags =
          JOB_OBJECT_LIMIT_PROCESS_MEMORY;
      LimitInfo.ProcessMemoryLimit = MaxBytes;
      LimitOk =
          SetInformationJobObject(JobHandle, JobObjectExtendedLimitInformation,
                                  &LimitInfo, sizeof(LimitInfo));
    }
#endif
    ValFree(&JobVal);
    ValFree(&BytesVal);
    PUSH(ValBool(LimitOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JobObjectTerminateAll") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: JobObjectTerminateAll() expects 2 "
                      "arguments (job, exit_code)\n");
      return -1;
    }
    AKSValue CodeVal = POP();
    AKSValue JobVal = POP();
    BOOL TermOk = FALSE;
#ifdef _WIN32
    HANDLE JobHandle = (HANDLE)(uintptr_t)ValToInt(JobVal);
    UINT ExitCode = (UINT)ValToInt(CodeVal);
    if (JobHandle) {
      TermOk = TerminateJobObject(JobHandle, ExitCode);
    }
#endif
    ValFree(&JobVal);
    ValFree(&CodeVal);
    PUSH(ValBool(TermOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "JobObjectDestroy") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: JobObjectDestroy() expects 1 argument (job)\n");
      return -1;
    }
    AKSValue JobVal = POP();
#ifdef _WIN32
    HANDLE JobHandle = (HANDLE)(uintptr_t)ValToInt(JobVal);
    if (JobHandle && JobHandle != INVALID_HANDLE_VALUE) {
      CloseHandle(JobHandle);
    }
#endif
    ValFree(&JobVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  return 0;
#undef PUSH
#undef POP
}
