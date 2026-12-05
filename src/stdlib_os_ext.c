// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "stdlib_os_internal.h"

int ExecuteStdlibOsExt(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "SharedRingBufferCreate") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SharedRingBufferCreate() expects 2 "
                      "arguments (name, capacity_bytes)\n");
      return -1;
    }
    AKSValue CapVal = POP();
    AKSValue NameVal = POP();
    uint32_t Capacity = (uint32_t)ValToInt(CapVal);
    if (Capacity < 64)
      Capacity = 64;
    HANDLE MapHandle = NULL;
    void *ViewPtr = NULL;
#ifdef _WIN32
    size_t TotalSize = sizeof(uint32_t) * 4 + Capacity;
    const char *NameStr = (ValKind(NameVal) == VALSTR)
                              ? ValToStrPtr(NameVal)->data
                              : "Local\\AksRingBuf";
    MapHandle = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                   0, (DWORD)TotalSize, NameStr);
    if (MapHandle) {
      ViewPtr = MapViewOfFile(MapHandle, FILE_MAP_ALL_ACCESS, 0, 0, TotalSize);
      if (ViewPtr) {
        uint32_t *Hdr = (uint32_t *)ViewPtr;
        if (Hdr[2] == 0) {
          Hdr[0] = 0; // head
          Hdr[1] = 0; // tail
          Hdr[2] = Capacity;
        }
      }
    }
#endif
    AKSValue ResStruct = ValStruct("SharedRingBufferHandle");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 3;
    StructPtr->fieldnames = malloc(3 * sizeof(char *));
    StructPtr->fieldvals = malloc(3 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("map_id");
    StructPtr->fieldvals[0] = ValInt((int64_t)(uintptr_t)MapHandle);
    StructPtr->fieldnames[1] = strdup("view_id");
    StructPtr->fieldvals[1] = ValInt((int64_t)(uintptr_t)ViewPtr);
    StructPtr->fieldnames[2] = strdup("capacity");
    StructPtr->fieldvals[2] = ValInt(Capacity);
    ValFree(&NameVal);
    ValFree(&CapVal);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedRingBufferWrite") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SharedRingBufferWrite() expects 2 "
                      "arguments (view_ptr, hex_str)\n");
      return -1;
    }
    AKSValue HexVal = POP();
    AKSValue ViewVal = POP();
    size_t BytesWritten = 0;
#ifdef _WIN32
    void *ViewPtr = (void *)(uintptr_t)ValToInt(ViewVal);
    if (ViewPtr && ValKind(HexVal) == VALSTR) {
      uint32_t *Hdr = (uint32_t *)ViewPtr;
      uint32_t Head = Hdr[0];
      uint32_t Tail = Hdr[1];
      uint32_t Capacity = Hdr[2];
      uint8_t *Buffer = (uint8_t *)(Hdr + 4);
      uint32_t FreeSpace =
          (Head > Tail) ? (Head - Tail - 1) : (Capacity - (Tail - Head) - 1);
      const char *HexData = ValToStrPtr(HexVal)->data;
      size_t HexLen = (size_t)ValToStrPtr(HexVal)->len;
      size_t InputBytes = HexLen / 2;
      size_t ToWrite = (InputBytes < FreeSpace) ? InputBytes : FreeSpace;
      for (size_t i = 0; i < ToWrite; i++) {
        unsigned int ByteVal = 0;
        sscanf(&HexData[i * 2], "%02x", &ByteVal);
        Buffer[Tail] = (uint8_t)ByteVal;
        Tail = (Tail + 1) % Capacity;
      }
      Hdr[1] = Tail;
      BytesWritten = ToWrite;
    }
#endif
    ValFree(&ViewVal);
    ValFree(&HexVal);
    PUSH(ValInt((int64_t)BytesWritten));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedRingBufferRead") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SharedRingBufferRead() expects 2 "
                      "arguments (view_ptr, max_bytes)\n");
      return -1;
    }
    AKSValue MaxVal = POP();
    AKSValue ViewVal = POP();
    char HexOut[4097] = {0};
#ifdef _WIN32
    void *ViewPtr = (void *)(uintptr_t)ValToInt(ViewVal);
    size_t MaxBytes = (size_t)ValToInt(MaxVal);
    if (MaxBytes > 2048)
      MaxBytes = 2048;
    if (ViewPtr) {
      uint32_t *Hdr = (uint32_t *)ViewPtr;
      uint32_t Head = Hdr[0];
      uint32_t Tail = Hdr[1];
      uint32_t Capacity = Hdr[2];
      uint8_t *Buffer = (uint8_t *)(Hdr + 4);
      uint32_t Available =
          (Tail >= Head) ? (Tail - Head) : (Capacity - (Head - Tail));
      size_t ToRead = (MaxBytes < Available) ? MaxBytes : Available;
      static const char HexChars[] = "0123456789abcdef";
      for (size_t i = 0; i < ToRead; i++) {
        uint8_t B = Buffer[Head];
        HexOut[i * 2] = HexChars[(B >> 4) & 0x0F];
        HexOut[i * 2 + 1] = HexChars[B & 0x0F];
        Head = (Head + 1) % Capacity;
      }
      HexOut[ToRead * 2] = '\0';
      Hdr[0] = Head;
    }
#endif
    ValFree(&ViewVal);
    ValFree(&MaxVal);
    PUSH(ValStr(HexOut));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedRingBufferAvailableRead") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SharedRingBufferAvailableRead() expects "
                      "1 argument (view_ptr)\n");
      return -1;
    }
    AKSValue ViewVal = POP();
    uint32_t Available = 0;
#ifdef _WIN32
    void *ViewPtr = (void *)(uintptr_t)ValToInt(ViewVal);
    if (ViewPtr) {
      uint32_t *Hdr = (uint32_t *)ViewPtr;
      uint32_t Head = Hdr[0];
      uint32_t Tail = Hdr[1];
      uint32_t Capacity = Hdr[2];
      Available = (Tail >= Head) ? (Tail - Head) : (Capacity - (Head - Tail));
    }
#endif
    ValFree(&ViewVal);
    PUSH(ValInt(Available));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedRingBufferAvailableWrite") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SharedRingBufferAvailableWrite() expects "
                      "1 argument (view_ptr)\n");
      return -1;
    }
    AKSValue ViewVal = POP();
    uint32_t FreeSpace = 0;
#ifdef _WIN32
    void *ViewPtr = (void *)(uintptr_t)ValToInt(ViewVal);
    if (ViewPtr) {
      uint32_t *Hdr = (uint32_t *)ViewPtr;
      uint32_t Head = Hdr[0];
      uint32_t Tail = Hdr[1];
      uint32_t Capacity = Hdr[2];
      FreeSpace =
          (Head > Tail) ? (Head - Tail - 1) : (Capacity - (Tail - Head) - 1);
    }
#endif
    ValFree(&ViewVal);
    PUSH(ValInt(FreeSpace));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SharedRingBufferDestroy") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SharedRingBufferDestroy() expects 2 "
                      "arguments (map_id, view_id)\n");
      return -1;
    }
    AKSValue ViewVal = POP();
    AKSValue MapVal = POP();
#ifdef _WIN32
    HANDLE MapHandle = (HANDLE)(uintptr_t)ValToInt(MapVal);
    void *ViewPtr = (void *)(uintptr_t)ValToInt(ViewVal);
    if (ViewPtr)
      UnmapViewOfFile(ViewPtr);
    if (MapHandle && MapHandle != INVALID_HANDLE_VALUE)
      CloseHandle(MapHandle);
#endif
    ValFree(&MapVal);
    ValFree(&ViewVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemIdentityUserName") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: SystemIdentityUserName() expects 0 arguments\n");
      return -1;
    }
    char UserBuf[256] = {0};
#ifdef _WIN32
    DWORD UserLen = sizeof(UserBuf);
    GetUserNameA(UserBuf, &UserLen);
#endif
    PUSH(ValStr(UserBuf));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemIdentityIsAdmin") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: SystemIdentityIsAdmin() expects 0 arguments\n");
      return -1;
    }
    BOOL IsAdmin = FALSE;
#ifdef _WIN32
    IsAdmin = IsUserAnAdmin();
#endif
    PUSH(ValBool(IsAdmin ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemIdentityProcessIntegrityLevel") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemIdentityProcessIntegrityLevel() "
                      "expects 0 arguments\n");
      return -1;
    }
    const char *IntegrityStr = "Medium";
#ifdef _WIN32
    HANDLE TokenHandle = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &TokenHandle)) {
      DWORD LengthNeeded = 0;
      GetTokenInformation(TokenHandle, TokenIntegrityLevel, NULL, 0,
                          &LengthNeeded);
      if (LengthNeeded > 0) {
        PTOKEN_MANDATORY_LABEL Label =
            (PTOKEN_MANDATORY_LABEL)malloc(LengthNeeded);
        if (Label && GetTokenInformation(TokenHandle, TokenIntegrityLevel,
                                         Label, LengthNeeded, &LengthNeeded)) {
          DWORD SubAuthorityCount = *GetSidSubAuthorityCount(Label->Label.Sid);
          DWORD IntegrityLevel =
              *GetSidSubAuthority(Label->Label.Sid, SubAuthorityCount - 1);
          if (IntegrityLevel >= SECURITY_MANDATORY_SYSTEM_RID)
            IntegrityStr = "System";
          else if (IntegrityLevel >= SECURITY_MANDATORY_HIGH_RID)
            IntegrityStr = "High";
          else if (IntegrityLevel >= SECURITY_MANDATORY_MEDIUM_RID)
            IntegrityStr = "Medium";
          else
            IntegrityStr = "Low";
        }
        if (Label)
          free(Label);
      }
      CloseHandle(TokenHandle);
    }
#endif
    PUSH(ValStr(IntegrityStr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConditionVariableNew") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ConditionVariableNew() expects 0 arguments\n");
      return -1;
    }
#ifdef _WIN32
    PCONDITION_VARIABLE CvPtr =
        (PCONDITION_VARIABLE)malloc(sizeof(CONDITION_VARIABLE));
    if (CvPtr) {
      InitializeConditionVariable(CvPtr);
    }
    PUSH(ValInt((int64_t)(uintptr_t)CvPtr));
#else
    AksPosixCond *CvPtr = (AksPosixCond *)calloc(1, sizeof(AksPosixCond));
    if (CvPtr) {
      pthread_mutex_init(&CvPtr->mtx, NULL);
      pthread_cond_init(&CvPtr->cv, NULL);
    }
    PUSH(ValInt((int64_t)(uintptr_t)CvPtr));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConditionVariableWaitSRW") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: ConditionVariableWaitSRW() expects 4 "
                      "arguments (cv, lock, timeout_ms, is_shared)\n");
      return -1;
    }
    AKSValue SharedVal = POP();
    AKSValue TimeoutVal = POP();
    AKSValue LockVal = POP();
    AKSValue CvVal = POP();
    BOOL WaitOk = FALSE;
#ifdef _WIN32
    PCONDITION_VARIABLE CvPtr = (PCONDITION_VARIABLE)(uintptr_t)ValToInt(CvVal);
    PSRWLOCK LockPtr = (PSRWLOCK)(uintptr_t)ValToInt(LockVal);
    DWORD Timeout = (DWORD)ValToInt(TimeoutVal);
    ULONG Flags = ValToBool(SharedVal) ? CONDITION_VARIABLE_LOCKMODE_SHARED : 0;
    if (CvPtr && LockPtr) {
      WaitOk = SleepConditionVariableSRW(CvPtr, LockPtr, Timeout, Flags);
    }
#else
    AksPosixCond *CvPtr = (AksPosixCond *)(uintptr_t)ValToInt(CvVal);
    pthread_rwlock_t *LockPtr = (pthread_rwlock_t *)(uintptr_t)ValToInt(LockVal);
    int64_t tmo_ms = ValToInt(TimeoutVal);
    int is_shared = ValToBool(SharedVal);
    if (CvPtr && LockPtr) {
      pthread_mutex_lock(&CvPtr->mtx);
      pthread_rwlock_unlock(LockPtr);
      if (tmo_ms < 0) {
        while (!CvPtr->signaled)
          pthread_cond_wait(&CvPtr->cv, &CvPtr->mtx);
        CvPtr->signaled = 0;
        WaitOk = TRUE;
      } else {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += tmo_ms / 1000;
        ts.tv_nsec += (tmo_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
          ts.tv_sec++;
          ts.tv_nsec -= 1000000000L;
        }
        int rc = 0;
        while (!CvPtr->signaled && rc == 0)
          rc = pthread_cond_timedwait(&CvPtr->cv, &CvPtr->mtx, &ts);
        if (CvPtr->signaled) {
          CvPtr->signaled = 0;
          WaitOk = TRUE;
        }
      }
      pthread_mutex_unlock(&CvPtr->mtx);
      if (is_shared) pthread_rwlock_rdlock(LockPtr);
      else pthread_rwlock_wrlock(LockPtr);
    }
#endif
    ValFree(&CvVal);
    ValFree(&LockVal);
    ValFree(&TimeoutVal);
    ValFree(&SharedVal);
    PUSH(ValBool(WaitOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConditionVariableNotifyOne") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ConditionVariableNotifyOne() expects 1 "
                      "argument (cv)\n");
      return -1;
    }
    AKSValue CvVal = POP();
#ifdef _WIN32
    PCONDITION_VARIABLE CvPtr = (PCONDITION_VARIABLE)(uintptr_t)ValToInt(CvVal);
    if (CvPtr) {
      WakeConditionVariable(CvPtr);
    }
#else
    AksPosixCond *CvPtr = (AksPosixCond *)(uintptr_t)ValToInt(CvVal);
    if (CvPtr) {
      pthread_mutex_lock(&CvPtr->mtx);
      CvPtr->signaled = 1;
      pthread_cond_signal(&CvPtr->cv);
      pthread_mutex_unlock(&CvPtr->mtx);
    }
#endif
    ValFree(&CvVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConditionVariableNotifyAll") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ConditionVariableNotifyAll() expects 1 "
                      "argument (cv)\n");
      return -1;
    }
    AKSValue CvVal = POP();
#ifdef _WIN32
    PCONDITION_VARIABLE CvPtr = (PCONDITION_VARIABLE)(uintptr_t)ValToInt(CvVal);
    if (CvPtr) {
      WakeAllConditionVariable(CvPtr);
    }
#else
    AksPosixCond *CvPtr = (AksPosixCond *)(uintptr_t)ValToInt(CvVal);
    if (CvPtr) {
      pthread_mutex_lock(&CvPtr->mtx);
      CvPtr->signaled = 1;
      pthread_cond_broadcast(&CvPtr->cv);
      pthread_mutex_unlock(&CvPtr->mtx);
    }
#endif
    ValFree(&CvVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConditionVariableDestroy") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ConditionVariableDestroy() expects 1 "
                      "argument (cv)\n");
      return -1;
    }
    AKSValue CvVal = POP();
#ifdef _WIN32
    PCONDITION_VARIABLE CvPtr = (PCONDITION_VARIABLE)(uintptr_t)ValToInt(CvVal);
    if (CvPtr) {
      free(CvPtr);
    }
#else
    AksPosixCond *CvPtr = (AksPosixCond *)(uintptr_t)ValToInt(CvVal);
    if (CvPtr) {
      pthread_cond_destroy(&CvPtr->cv);
      pthread_mutex_destroy(&CvPtr->mtx);
      free(CvPtr);
    }
#endif
    ValFree(&CvVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessPrioritySetClass") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessPrioritySetClass() expects 1 "
                      "argument (priority_str)\n");
      return -1;
    }
    AKSValue PrioVal = POP();
    BOOL SetOk = FALSE;
#ifdef _WIN32
    if (ValKind(PrioVal) == VALSTR) {
      const char *PrioStr = ValToStrPtr(PrioVal)->data;
      DWORD Class = NORMAL_PRIORITY_CLASS;
      if (_stricmp(PrioStr, "idle") == 0)
        Class = IDLE_PRIORITY_CLASS;
      else if (_stricmp(PrioStr, "below_normal") == 0)
        Class = BELOW_NORMAL_PRIORITY_CLASS;
      else if (_stricmp(PrioStr, "normal") == 0)
        Class = NORMAL_PRIORITY_CLASS;
      else if (_stricmp(PrioStr, "above_normal") == 0)
        Class = ABOVE_NORMAL_PRIORITY_CLASS;
      else if (_stricmp(PrioStr, "high") == 0)
        Class = HIGH_PRIORITY_CLASS;
      else if (_stricmp(PrioStr, "realtime") == 0)
        Class = REALTIME_PRIORITY_CLASS;
      SetOk = SetPriorityClass(GetCurrentProcess(), Class);
    }
#endif
    ValFree(&PrioVal);
    PUSH(ValBool(SetOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessPriorityGetClass") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ProcessPriorityGetClass() expects 0 arguments\n");
      return -1;
    }
    const char *PrioStr = "normal";
#ifdef _WIN32
    DWORD Class = GetPriorityClass(GetCurrentProcess());
    if (Class == IDLE_PRIORITY_CLASS)
      PrioStr = "idle";
    else if (Class == BELOW_NORMAL_PRIORITY_CLASS)
      PrioStr = "below_normal";
    else if (Class == NORMAL_PRIORITY_CLASS)
      PrioStr = "normal";
    else if (Class == ABOVE_NORMAL_PRIORITY_CLASS)
      PrioStr = "above_normal";
    else if (Class == HIGH_PRIORITY_CLASS)
      PrioStr = "high";
    else if (Class == REALTIME_PRIORITY_CLASS)
      PrioStr = "realtime";
#endif
    PUSH(ValStr(PrioStr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessPrioritySetEcoMode") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessPrioritySetEcoMode() expects 1 "
                      "argument (enabled)\n");
      return -1;
    }
    AKSValue EcoVal = POP();
    BOOL EcoOk = TRUE;
#ifdef _WIN32
    BOOL Enable = ValToBool(EcoVal);
    PROCESS_POWER_THROTTLING_STATE ThrottlingState = {0};
    ThrottlingState.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    ThrottlingState.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    ThrottlingState.StateMask =
        Enable ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling,
                          &ThrottlingState, sizeof(ThrottlingState));
#endif
    ValFree(&EcoVal);
    PUSH(ValBool(EcoOk ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "VirtualMemoryMapQueryAddress") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: VirtualMemoryMapQueryAddress() expects 1 "
                      "argument (addr)\n");
      return -1;
    }
    AKSValue AddrVal = POP();
    int64_t BaseAddr = 0;
    int64_t RegionSize = 0;
    const char *StateStr = "free";
    const char *ProtectStr = "noaccess";
#ifdef _WIN32
    void *Address = (void *)(uintptr_t)ValToInt(AddrVal);
    MEMORY_BASIC_INFORMATION Mbi = {0};
    if (VirtualQuery(Address, &Mbi, sizeof(Mbi))) {
      BaseAddr = (int64_t)(uintptr_t)Mbi.BaseAddress;
      RegionSize = (int64_t)Mbi.RegionSize;
      if (Mbi.State == MEM_COMMIT)
        StateStr = "commit";
      else if (Mbi.State == MEM_RESERVE)
        StateStr = "reserve";
      else
        StateStr = "free";

      if (Mbi.Protect & PAGE_READWRITE)
        ProtectStr = "readwrite";
      else if (Mbi.Protect & PAGE_READONLY)
        ProtectStr = "readonly";
      else if (Mbi.Protect & PAGE_EXECUTE_READWRITE)
        ProtectStr = "exec_readwrite";
      else if (Mbi.Protect & PAGE_EXECUTE_READ)
        ProtectStr = "exec_read";
      else if (Mbi.Protect & PAGE_EXECUTE)
        ProtectStr = "exec";
      else
        ProtectStr = "noaccess";
    }
#endif
    AKSValue ResStruct = ValStruct("VirtualMemoryInfo");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 4;
    StructPtr->fieldnames = malloc(4 * sizeof(char *));
    StructPtr->fieldvals = malloc(4 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("base_addr");
    StructPtr->fieldvals[0] = ValInt(BaseAddr);
    StructPtr->fieldnames[1] = strdup("region_size");
    StructPtr->fieldvals[1] = ValInt(RegionSize);
    StructPtr->fieldnames[2] = strdup("mem_state");
    StructPtr->fieldvals[2] = ValStr(StateStr);
    StructPtr->fieldnames[3] = strdup("protect");
    StructPtr->fieldvals[3] = ValStr(ProtectStr);
    ValFree(&AddrVal);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "VirtualMemoryMapPageSize") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: VirtualMemoryMapPageSize() expects 0 arguments\n");
      return -1;
    }
    int64_t PageSize = 4096;
#ifdef _WIN32
    SYSTEM_INFO SysInfo;
    GetSystemInfo(&SysInfo);
    PageSize = (int64_t)SysInfo.dwPageSize;
#endif
    PUSH(ValInt(PageSize));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "VirtualMemoryMapAllocationGranularity") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: VirtualMemoryMapAllocationGranularity() "
                      "expects 0 arguments\n");
      return -1;
    }
    int64_t Granularity = 65536;
#ifdef _WIN32
    SYSTEM_INFO SysInfo;
    GetSystemInfo(&SysInfo);
    Granularity = (int64_t)SysInfo.dwAllocationGranularity;
#endif
    PUSH(ValInt(Granularity));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolWorkCreate") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ThreadPoolWorkCreate() expects 0 arguments\n");
      return -1;
    }
#ifdef _WIN32
    PTP_WORK Work = CreateThreadpoolWork(AksThreadPoolWorkCallback, NULL, NULL);
    PUSH(ValInt((int64_t)(uintptr_t)Work));
#else
    void *Work = calloc(1, sizeof(int));
    PUSH(ValInt((int64_t)(uintptr_t)Work));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolWorkSubmit") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadPoolWorkSubmit() expects 1 "
                      "argument (work_id)\n");
      return -1;
    }
    AKSValue WorkVal = POP();
#ifdef _WIN32
    PTP_WORK Work = (PTP_WORK)(uintptr_t)ValToInt(WorkVal);
    if (Work)
      SubmitThreadpoolWork(Work);
#endif
    ValFree(&WorkVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolWorkWait") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ThreadPoolWorkWait() expects 2 arguments "
                      "(work_id, cancel_pending)\n");
      return -1;
    }
    AKSValue CancelVal = POP();
    AKSValue WorkVal = POP();
#ifdef _WIN32
    PTP_WORK Work = (PTP_WORK)(uintptr_t)ValToInt(WorkVal);
    BOOL Cancel = ValToBool(CancelVal);
    if (Work)
      WaitForThreadpoolWorkCallbacks(Work, Cancel);
#endif
    ValFree(&WorkVal);
    ValFree(&CancelVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolWorkClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadPoolWorkClose() expects 1 argument "
                      "(work_id)\n");
      return -1;
    }
    AKSValue WorkVal = POP();
#ifdef _WIN32
    PTP_WORK Work = (PTP_WORK)(uintptr_t)ValToInt(WorkVal);
    if (Work)
      CloseThreadpoolWork(Work);
#else
    void *Work = (void *)(uintptr_t)ValToInt(WorkVal);
    if (Work)
      free(Work);
#endif
    ValFree(&WorkVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SymLinkCreateFile") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SymLinkCreateFile() expects 2 arguments "
                      "(link_path, target_path)\n");
      return -1;
    }
    AKSValue TargetVal = POP();
    AKSValue LinkVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    if (ValKind(LinkVal) == VALSTR && ValKind(TargetVal) == VALSTR) {
      const char *LinkPath = ValToStrPtr(LinkVal)->data;
      const char *TargetPath = ValToStrPtr(TargetVal)->data;
      Ok = CreateSymbolicLinkA(LinkPath, TargetPath,
                               SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
    }
#endif
    ValFree(&LinkVal);
    ValFree(&TargetVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SymLinkCreateDirectory") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SymLinkCreateDirectory() expects 2 "
                      "arguments (link_path, target_path)\n");
      return -1;
    }
    AKSValue TargetVal = POP();
    AKSValue LinkVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    if (ValKind(LinkVal) == VALSTR && ValKind(TargetVal) == VALSTR) {
      const char *LinkPath = ValToStrPtr(LinkVal)->data;
      const char *TargetPath = ValToStrPtr(TargetVal)->data;
      Ok =
          CreateSymbolicLinkA(LinkPath, TargetPath,
                              SYMBOLIC_LINK_FLAG_DIRECTORY |
                                  SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
    }
#endif
    ValFree(&LinkVal);
    ValFree(&TargetVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SymLinkResolve") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: SymLinkResolve() expects 1 argument (link_path)\n");
      return -1;
    }
    AKSValue LinkVal = POP();
    char ResolvedBuf[MAX_PATH] = {0};
#ifdef _WIN32
    if (ValKind(LinkVal) == VALSTR) {
      const char *LinkPath = ValToStrPtr(LinkVal)->data;
      HANDLE hFile =
          CreateFileA(LinkPath, GENERIC_READ,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
      if (hFile != INVALID_HANDLE_VALUE) {
        DWORD Len = GetFinalPathNameByHandleA(
            hFile, ResolvedBuf, sizeof(ResolvedBuf), FILE_NAME_NORMALIZED);
        CloseHandle(hFile);
        if (Len > 0 && strncmp(ResolvedBuf, "\\\\?\\", 4) == 0) {
          memmove(ResolvedBuf, ResolvedBuf + 4, strlen(ResolvedBuf + 4) + 1);
        }
      }
    }
#endif
    ValFree(&LinkVal);
    PUSH(ValStr(ResolvedBuf));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SymLinkIsSymLink") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: SymLinkIsSymLink() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue PathVal = POP();
    BOOL IsReparse = FALSE;
#ifdef _WIN32
    if (ValKind(PathVal) == VALSTR) {
      const char *Path = ValToStrPtr(PathVal)->data;
      DWORD Attr = GetFileAttributesA(Path);
      if (Attr != INVALID_FILE_ATTRIBUTES &&
          (Attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        IsReparse = TRUE;
      }
    }
#endif
    ValFree(&PathVal);
    PUSH(ValBool(IsReparse ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "StopwatchFrequency") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: StopwatchFrequency() expects 0 arguments\n");
      return -1;
    }
    int64_t FreqVal = 10000000;
#ifdef _WIN32
    LARGE_INTEGER Freq;
    QueryPerformanceFrequency(&Freq);
    FreqVal = (int64_t)Freq.QuadPart;
#endif
    PUSH(ValInt(FreqVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "StopwatchCounter") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: StopwatchCounter() expects 0 arguments\n");
      return -1;
    }
    int64_t CtrVal = 0;
#ifdef _WIN32
    LARGE_INTEGER Ctr;
    QueryPerformanceCounter(&Ctr);
    CtrVal = (int64_t)Ctr.QuadPart;
#endif
    PUSH(ValInt(CtrVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessMemInfoQuery") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ProcessMemInfoQuery() expects 1 argument (pid)\n");
      return -1;
    }
    AKSValue PidVal = POP();
    int64_t WorkingSet = 0;
    int64_t PeakWorkingSet = 0;
    int64_t PrivateUsage = 0;
    int64_t PageFaults = 0;
    int64_t PagefileUsage = 0;
#ifdef _WIN32
    DWORD TargetPid = (DWORD)ValToInt(PidVal);
    HANDLE hProc =
        (TargetPid == 0)
            ? GetCurrentProcess()
            : OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE,
                          TargetPid);
    if (hProc) {
      PROCESS_MEMORY_COUNTERS_EX Pmc = {0};
      Pmc.cb = sizeof(Pmc);
      if (GetProcessMemoryInfo(hProc, (PROCESS_MEMORY_COUNTERS *)&Pmc,
                               sizeof(Pmc))) {
        WorkingSet = (int64_t)Pmc.WorkingSetSize;
        PeakWorkingSet = (int64_t)Pmc.PeakWorkingSetSize;
        PrivateUsage = (int64_t)Pmc.PrivateUsage;
        PageFaults = (int64_t)Pmc.PageFaultCount;
        PagefileUsage = (int64_t)Pmc.PagefileUsage;
      }
      if (TargetPid != 0)
        CloseHandle(hProc);
    }
#endif
    AKSValue ResStruct = ValStruct("ProcessMemoryStats");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 5;
    StructPtr->fieldnames = malloc(5 * sizeof(char *));
    StructPtr->fieldvals = malloc(5 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("working_set");
    StructPtr->fieldvals[0] = ValInt(WorkingSet);
    StructPtr->fieldnames[1] = strdup("peak_working_set");
    StructPtr->fieldvals[1] = ValInt(PeakWorkingSet);
    StructPtr->fieldnames[2] = strdup("private_usage");
    StructPtr->fieldvals[2] = ValInt(PrivateUsage);
    StructPtr->fieldnames[3] = strdup("page_faults");
    StructPtr->fieldvals[3] = ValInt(PageFaults);
    StructPtr->fieldnames[4] = strdup("pagefile_usage");
    StructPtr->fieldvals[4] = ValInt(PagefileUsage);
    ValFree(&PidVal);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FilePrefetchVirtualRange") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FilePrefetchVirtualRange() expects 2 "
                      "arguments (ptr, size)\n");
      return -1;
    }
    AKSValue SizeVal = POP();
    AKSValue PtrVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    void *BaseAddr = (void *)(uintptr_t)ValToInt(PtrVal);
    size_t RangeSize = (size_t)ValToInt(SizeVal);
    if (BaseAddr && RangeSize > 0) {
      typedef BOOL(WINAPI * PFN_PrefetchVM)(HANDLE, ULONG_PTR,
                                            PWIN32_MEMORY_RANGE_ENTRY, ULONG);
      HMODULE hK32 = GetModuleHandleA("kernel32.dll");
      if (hK32) {
        PFN_PrefetchVM pPrefetch =
            (PFN_PrefetchVM)GetProcAddress(hK32, "PrefetchVirtualMemory");
        if (pPrefetch) {
          WIN32_MEMORY_RANGE_ENTRY Entry;
          Entry.VirtualAddress = BaseAddr;
          Entry.NumberOfBytes = RangeSize;
          Ok = pPrefetch(GetCurrentProcess(), 1, &Entry, 0);
        }
      }
    }
#endif
    ValFree(&PtrVal);
    ValFree(&SizeVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FilePrefetchSetAdvice") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FilePrefetchSetAdvice() expects 2 "
                      "arguments (path, advice)\n");
      return -1;
    }
    AKSValue AdviceVal = POP();
    AKSValue PathVal = POP();
    ValFree(&PathVal);
    ValFree(&AdviceVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolTimerCreate") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ThreadPoolTimerCreate() expects 0 arguments\n");
      return -1;
    }
#ifdef _WIN32
    PTP_TIMER Timer = CreateThreadpoolTimer(AksThreadPoolTimerCallback, NULL, NULL);
    PUSH(ValInt((int64_t)(uintptr_t)Timer));
#else
    void *Timer = calloc(1, sizeof(int));
    PUSH(ValInt((int64_t)(uintptr_t)Timer));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolTimerSet") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: ThreadPoolTimerSet() expects 3 arguments "
                      "(timer_id, due_ms, period_ms)\n");
      return -1;
    }
    AKSValue PeriodVal = POP();
    AKSValue DueVal = POP();
    AKSValue TimerVal = POP();
#ifdef _WIN32
    PTP_TIMER Timer = (PTP_TIMER)(uintptr_t)ValToInt(TimerVal);
    int64_t DueMs = ValToInt(DueVal);
    DWORD PeriodMs = (DWORD)ValToInt(PeriodVal);
    if (Timer) {
      int64_t RelNs = -DueMs * 10000;
      FILETIME FtDue;
      FtDue.dwLowDateTime = (DWORD)(RelNs & 0xFFFFFFFF);
      FtDue.dwHighDateTime = (DWORD)(RelNs >> 32);
      SetThreadpoolTimer(Timer, &FtDue, PeriodMs, 0);
    }
#endif
    ValFree(&TimerVal);
    ValFree(&DueVal);
    ValFree(&PeriodVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolTimerWait") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ThreadPoolTimerWait() expects 2 "
                      "arguments (timer_id, cancel_pending)\n");
      return -1;
    }
    AKSValue CancelVal = POP();
    AKSValue TimerVal = POP();
#ifdef _WIN32
    PTP_TIMER Timer = (PTP_TIMER)(uintptr_t)ValToInt(TimerVal);
    BOOL Cancel = ValToBool(CancelVal);
    if (Timer)
      WaitForThreadpoolTimerCallbacks(Timer, Cancel);
#endif
    ValFree(&TimerVal);
    ValFree(&CancelVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ThreadPoolTimerClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ThreadPoolTimerClose() expects 1 "
                      "argument (timer_id)\n");
      return -1;
    }
    AKSValue TimerVal = POP();
#ifdef _WIN32
    PTP_TIMER Timer = (PTP_TIMER)(uintptr_t)ValToInt(TimerVal);
    if (Timer)
      CloseThreadpoolTimer(Timer);
#else
    void *Timer = (void *)(uintptr_t)ValToInt(TimerVal);
    if (Timer)
      free(Timer);
#endif
    ValFree(&TimerVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DirectIoOpen") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: DirectIoOpen() expects 2 arguments (path, mode)\n");
      return -1;
    }
    AKSValue ModeVal = POP();
    AKSValue PathVal = POP();
    HANDLE hFile = INVALID_HANDLE_VALUE;
#ifdef _WIN32
    if (ValKind(PathVal) == VALSTR && ValKind(ModeVal) == VALSTR) {
      const char *Path = ValToStrPtr(PathVal)->data;
      const char *Mode = ValToStrPtr(ModeVal)->data;
      DWORD Access = GENERIC_READ;
      DWORD Share = FILE_SHARE_READ;
      DWORD Disp = OPEN_EXISTING;
      if (strchr(Mode, 'w') != NULL || strchr(Mode, 'a') != NULL ||
          strchr(Mode, '+') != NULL) {
        Access = GENERIC_READ | GENERIC_WRITE;
        Share = FILE_SHARE_READ | FILE_SHARE_WRITE;
        Disp = OPEN_ALWAYS;
      }
      hFile =
          CreateFileA(Path, Access, Share, NULL, Disp,
                      FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH, NULL);
    }
#endif
    ValFree(&PathVal);
    ValFree(&ModeVal);
    PUSH(ValInt((int64_t)(intptr_t)hFile));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DirectIoRead") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: DirectIoRead() expects 3 arguments "
                      "(handle, aligned_buf_ptr, size)\n");
      return -1;
    }
    AKSValue SizeVal = POP();
    AKSValue BufVal = POP();
    AKSValue HandleVal = POP();
    DWORD BytesRead = 0;
#ifdef _WIN32
    HANDLE hFile = (HANDLE)(intptr_t)ValToInt(HandleVal);
    void *Buf = (void *)(uintptr_t)ValToInt(BufVal);
    DWORD Size = (DWORD)ValToInt(SizeVal);
    if (hFile != INVALID_HANDLE_VALUE && Buf && Size > 0) {
      ReadFile(hFile, Buf, Size, &BytesRead, NULL);
    }
#endif
    ValFree(&HandleVal);
    ValFree(&BufVal);
    ValFree(&SizeVal);
    PUSH(ValInt((int64_t)BytesRead));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DirectIoWrite") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: DirectIoWrite() expects 3 arguments "
                      "(handle, aligned_buf_ptr, size)\n");
      return -1;
    }
    AKSValue SizeVal = POP();
    AKSValue BufVal = POP();
    AKSValue HandleVal = POP();
    DWORD BytesWritten = 0;
#ifdef _WIN32
    HANDLE hFile = (HANDLE)(intptr_t)ValToInt(HandleVal);
    void *Buf = (void *)(uintptr_t)ValToInt(BufVal);
    DWORD Size = (DWORD)ValToInt(SizeVal);
    if (hFile != INVALID_HANDLE_VALUE && Buf && Size > 0) {
      WriteFile(hFile, Buf, Size, &BytesWritten, NULL);
    }
#endif
    ValFree(&HandleVal);
    ValFree(&BufVal);
    ValFree(&SizeVal);
    PUSH(ValInt((int64_t)BytesWritten));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DirectIoClose") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: DirectIoClose() expects 1 argument (handle)\n");
      return -1;
    }
    AKSValue HandleVal = POP();
#ifdef _WIN32
    HANDLE hFile = (HANDLE)(intptr_t)ValToInt(HandleVal);
    if (hFile != INVALID_HANDLE_VALUE && hFile != NULL) {
      CloseHandle(hFile);
    }
#endif
    ValFree(&HandleVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleAnsiGetSize") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ConsoleAnsiGetSize() expects 0 arguments\n");
      return -1;
    }
    int64_t Cols = 80, Rows = 24;
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &Csbi)) {
      Cols = (int64_t)(Csbi.srWindow.Right - Csbi.srWindow.Left + 1);
      Rows = (int64_t)(Csbi.srWindow.Bottom - Csbi.srWindow.Top + 1);
    }
#endif
    AKSValue ResStruct = ValStruct("ConsoleSize");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("width");
    StructPtr->fieldvals[0] = ValInt(Cols);
    StructPtr->fieldnames[1] = strdup("height");
    StructPtr->fieldvals[1] = ValInt(Rows);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleAnsiGetCursorPosition") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: ConsoleAnsiGetCursorPosition() expects 0 "
                      "arguments\n");
      return -1;
    }
    int64_t CursorX = 0, CursorY = 0;
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &Csbi)) {
      CursorX = (int64_t)Csbi.dwCursorPosition.X;
      CursorY = (int64_t)Csbi.dwCursorPosition.Y;
    }
#endif
    AKSValue ResStruct = ValStruct("ConsoleCursor");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("x");
    StructPtr->fieldvals[0] = ValInt(CursorX);
    StructPtr->fieldnames[1] = strdup("y");
    StructPtr->fieldvals[1] = ValInt(CursorY);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleAnsiSetCursorPosition") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: ConsoleAnsiSetCursorPosition() expects 2 "
                      "arguments (x, y)\n");
      return -1;
    }
    AKSValue YVal = POP();
    AKSValue XVal = POP();
#ifdef _WIN32
    COORD Pos;
    Pos.X = (SHORT)ValToInt(XVal);
    Pos.Y = (SHORT)ValToInt(YVal);
    SetConsoleCursorPosition(GetStdHandle(STD_OUTPUT_HANDLE), Pos);
#endif
    ValFree(&XVal);
    ValFree(&YVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleAnsiClear") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ConsoleAnsiClear() expects 0 arguments\n");
      return -1;
    }
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO Csbi;
    DWORD Written = 0;
    if (GetConsoleScreenBufferInfo(hOut, &Csbi)) {
      DWORD CellCount = (DWORD)Csbi.dwSize.X * (DWORD)Csbi.dwSize.Y;
      COORD Home = {0, 0};
      FillConsoleOutputCharacterA(hOut, ' ', CellCount, Home, &Written);
      FillConsoleOutputAttribute(hOut, Csbi.wAttributes, CellCount, Home,
                                 &Written);
      SetConsoleCursorPosition(hOut, Home);
    }
#endif
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ConsoleAnsiEnableVirtualTerminal") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: ConsoleAnsiEnableVirtualTerminal() "
                      "expects 0 arguments\n");
      return -1;
    }
    BOOL Ok = FALSE;
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD Mode = 0;
    if (GetConsoleMode(hOut, &Mode)) {
      Ok = SetConsoleMode(hOut, Mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#endif
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitOnAddressWait") == 0) {
    if (argc != 4) {
      fprintf(stderr, "Runtime error: WaitOnAddressWait() expects 4 arguments "
                      "(target_ptr, compare_val, size_bytes, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue SizeVal = POP();
    AKSValue CmpVal = POP();
    AKSValue TargetVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    typedef BOOL(WINAPI * PFN_WaitOnAddress)(volatile VOID *, PVOID, SIZE_T,
                                             DWORD);
    HMODULE hSynch = GetModuleHandleA("kernel32.dll");
    PFN_WaitOnAddress pfnWait =
        hSynch ? (PFN_WaitOnAddress)GetProcAddress(hSynch, "WaitOnAddress")
               : NULL;
    if (pfnWait) {
      void *TargetAddr = (void *)(uintptr_t)ValToInt(TargetVal);
      int64_t CmpData = ValToInt(CmpVal);
      size_t SizeBytes = (size_t)ValToInt(SizeVal);
      DWORD TimeoutMs = (DWORD)ValToInt(TimeoutVal);
      if (SizeBytes != 1 && SizeBytes != 2 && SizeBytes != 4 && SizeBytes != 8)
        SizeBytes = 4;
      if (TargetAddr) {
        Ok = pfnWait(TargetAddr, &CmpData, SizeBytes, TimeoutMs);
      }
    }
#endif
    ValFree(&TargetVal);
    ValFree(&CmpVal);
    ValFree(&SizeVal);
    ValFree(&TimeoutVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitOnAddressWakeOne") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: WaitOnAddressWakeOne() expects 1 "
                      "argument (target_ptr)\n");
      return -1;
    }
    AKSValue TargetVal = POP();
#ifdef _WIN32
    typedef VOID(WINAPI * PFN_WakeByAddressSingle)(PVOID);
    HMODULE hSynch = GetModuleHandleA("kernel32.dll");
    PFN_WakeByAddressSingle pfnWake =
        hSynch ? (PFN_WakeByAddressSingle)GetProcAddress(hSynch,
                                                         "WakeByAddressSingle")
               : NULL;
    if (pfnWake) {
      void *TargetAddr = (void *)(uintptr_t)ValToInt(TargetVal);
      if (TargetAddr)
        pfnWake(TargetAddr);
    }
#endif
    ValFree(&TargetVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaitOnAddressWakeAll") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: WaitOnAddressWakeAll() expects 1 "
                      "argument (target_ptr)\n");
      return -1;
    }
    AKSValue TargetVal = POP();
#ifdef _WIN32
    typedef VOID(WINAPI * PFN_WakeByAddressAll)(PVOID);
    HMODULE hSynch = GetModuleHandleA("kernel32.dll");
    PFN_WakeByAddressAll pfnWakeAll =
        hSynch
            ? (PFN_WakeByAddressAll)GetProcAddress(hSynch, "WakeByAddressAll")
            : NULL;
    if (pfnWakeAll) {
      void *TargetAddr = (void *)(uintptr_t)ValToInt(TargetVal);
      if (TargetAddr)
        pfnWakeAll(TargetAddr);
    }
#endif
    ValFree(&TargetVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessAffinityGet") == 0) {
    if (argc != 0) {
      fprintf(stderr,
              "Runtime error: ProcessAffinityGet() expects 0 arguments\n");
      return -1;
    }
    int64_t ProcMask = 1;
    int64_t SysMask = 1;
#ifdef _WIN32
    DWORD_PTR DwProc = 0, DwSys = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &DwProc, &DwSys)) {
      ProcMask = (int64_t)DwProc;
      SysMask = (int64_t)DwSys;
    }
#endif
    AKSValue ResStruct = ValStruct("ProcessAffinityInfo");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("process_mask");
    StructPtr->fieldvals[0] = ValInt(ProcMask);
    StructPtr->fieldnames[1] = strdup("system_mask");
    StructPtr->fieldvals[1] = ValInt(SysMask);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessAffinitySet") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: ProcessAffinitySet() expects 1 argument (mask)\n");
      return -1;
    }
    AKSValue MaskVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    DWORD_PTR DwMask = (DWORD_PTR)ValToInt(MaskVal);
    Ok = SetProcessAffinityMask(GetCurrentProcess(), DwMask);
#endif
    ValFree(&MaskVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessAffinitySetCurrentThread") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: ProcessAffinitySetCurrentThread() "
                      "expects 1 argument (mask)\n");
      return -1;
    }
    AKSValue MaskVal = POP();
    int64_t PrevMask = 0;
#ifdef _WIN32
    DWORD_PTR DwMask = (DWORD_PTR)ValToInt(MaskVal);
    PrevMask = (int64_t)SetThreadAffinityMask(GetCurrentThread(), DwMask);
#endif
    ValFree(&MaskVal);
    PUSH(ValInt(PrevMask));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "VirtualMemoryLockLock") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: VirtualMemoryLockLock() expects 2 "
                      "arguments (ptr, size)\n");
      return -1;
    }
    AKSValue SizeVal = POP();
    AKSValue PtrVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    void *BaseAddr = (void *)(uintptr_t)ValToInt(PtrVal);
    SIZE_T SizeBytes = (SIZE_T)ValToInt(SizeVal);
    if (BaseAddr && SizeBytes > 0) {
      Ok = VirtualLock(BaseAddr, SizeBytes);
    }
#endif
    ValFree(&PtrVal);
    ValFree(&SizeVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "VirtualMemoryLockUnlock") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: VirtualMemoryLockUnlock() expects 2 "
                      "arguments (ptr, size)\n");
      return -1;
    }
    AKSValue SizeVal = POP();
    AKSValue PtrVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    void *BaseAddr = (void *)(uintptr_t)ValToInt(PtrVal);
    SIZE_T SizeBytes = (SIZE_T)ValToInt(SizeVal);
    if (BaseAddr && SizeBytes > 0) {
      Ok = VirtualUnlock(BaseAddr, SizeBytes);
    }
#endif
    ValFree(&PtrVal);
    ValFree(&SizeVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardLinkCreate") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: HardLinkCreate() expects 2 arguments "
                      "(target_path, link_path)\n");
      return -1;
    }
    AKSValue LinkVal = POP();
    AKSValue TargetVal = POP();
    BOOL Ok = FALSE;
    if (ValKind(TargetVal) == VALSTR && ValKind(LinkVal) == VALSTR) {
      const char *Target = ValToStrPtr(TargetVal)->data;
      const char *Link = ValToStrPtr(LinkVal)->data;
#ifdef _WIN32
      Ok = CreateHardLinkA(Link, Target, NULL);
#else
      Ok = (link(Target, Link) == 0) ? TRUE : FALSE;
#endif
    }
    ValFree(&TargetVal);
    ValFree(&LinkVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardLinkGetCount") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: HardLinkGetCount() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue PathVal = POP();
    int64_t LinkCount = 0;
    if (ValKind(PathVal) == VALSTR) {
      const char *Path = ValToStrPtr(PathVal)->data;
#ifdef _WIN32
      HANDLE hFile = CreateFileA(
          Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
          OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
      if (hFile != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION Info;
        if (GetFileInformationByHandle(hFile, &Info)) {
          LinkCount = (int64_t)Info.nNumberOfLinks;
        }
        CloseHandle(hFile);
      }
#else
      struct stat st;
      if (stat(Path, &st) == 0) {
        LinkCount = (int64_t)st.st_nlink;
      }
#endif
    }
    ValFree(&PathVal);
    PUSH(ValInt(LinkCount));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SparseFileSetSparse") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: SparseFileSetSparse() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue PathVal = POP();
    BOOL Ok = FALSE;
    if (ValKind(PathVal) == VALSTR) {
      const char *Path = ValToStrPtr(PathVal)->data;
#ifdef _WIN32
      HANDLE hFile = CreateFileA(Path, GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
      if (hFile != INVALID_HANDLE_VALUE) {
        DWORD BytesReturned = 0;
        Ok = DeviceIoControl(hFile, FSCTL_SET_SPARSE, NULL, 0, NULL, 0,
                             &BytesReturned, NULL);
        CloseHandle(hFile);
      }
#else
      Ok = (access(Path, F_OK) == 0) ? TRUE : FALSE;
#endif
    }
    ValFree(&PathVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SparseFileAllocateSparse") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: SparseFileAllocateSparse() expects 2 "
                      "arguments (path, virtual_size)\n");
      return -1;
    }
    AKSValue SizeVal = POP();
    AKSValue PathVal = POP();
    BOOL Ok = FALSE;
    if (ValKind(PathVal) == VALSTR) {
      const char *Path = ValToStrPtr(PathVal)->data;
      int64_t SizeBytes = ValToInt(SizeVal);
#ifdef _WIN32
      HANDLE hFile = CreateFileA(Path, GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
      if (hFile != INVALID_HANDLE_VALUE) {
        DWORD BytesReturned = 0;
        if (DeviceIoControl(hFile, FSCTL_SET_SPARSE, NULL, 0, NULL, 0,
                            &BytesReturned, NULL)) {
          LARGE_INTEGER LiSize;
          LiSize.QuadPart = SizeBytes;
          if (SetFilePointerEx(hFile, LiSize, NULL, FILE_BEGIN)) {
            Ok = SetEndOfFile(hFile);
          }
        }
        CloseHandle(hFile);
      }
#else
      int fd = AksPosixOpen(Path, O_RDWR | O_CREAT | O_TRUNC, 0666);
      if (fd >= 0) {
        if (ftruncate(fd, (off_t)SizeBytes) == 0)
          Ok = TRUE;
        close(fd);
      }
#endif
    }
    ValFree(&PathVal);
    ValFree(&SizeVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileMemoryCommitFlush") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: FileMemoryCommitFlush() expects 1 argument (path)\n");
      return -1;
    }
    AKSValue PathVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    if (ValKind(PathVal) == VALSTR) {
      const char *Path = ValToStrPtr(PathVal)->data;
      HANDLE hFile =
          CreateFileA(Path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
      if (hFile != INVALID_HANDLE_VALUE) {
        Ok = FlushFileBuffers(hFile);
        CloseHandle(hFile);
      }
    }
#endif
    ValFree(&PathVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemThreadTelemetryGetTimes") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemThreadTelemetryGetTimes() expects "
                      "0 arguments\n");
      return -1;
    }
    int64_t KernelUs = 0, UserUs = 0;
#ifdef _WIN32
    FILETIME FtCreate, FtExit, FtKernel, FtUser;
    if (GetThreadTimes(GetCurrentThread(), &FtCreate, &FtExit, &FtKernel,
                       &FtUser)) {
      ULARGE_INTEGER K, U;
      K.LowPart = FtKernel.dwLowDateTime;
      K.HighPart = FtKernel.dwHighDateTime;
      U.LowPart = FtUser.dwLowDateTime;
      U.HighPart = FtUser.dwHighDateTime;
      KernelUs = (int64_t)(K.QuadPart / 10);
      UserUs = (int64_t)(U.QuadPart / 10);
    }
#endif
    AKSValue ResStruct = ValStruct("ThreadTimesInfo");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 2;
    StructPtr->fieldnames = malloc(2 * sizeof(char *));
    StructPtr->fieldvals = malloc(2 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("kernel_time_us");
    StructPtr->fieldvals[0] = ValInt(KernelUs);
    StructPtr->fieldnames[1] = strdup("user_time_us");
    StructPtr->fieldvals[1] = ValInt(UserUs);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SystemThreadTelemetryGetCycles") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: SystemThreadTelemetryGetCycles() expects "
                      "0 arguments\n");
      return -1;
    }
    int64_t Cycles = 0;
#ifdef _WIN32
    ULONG64 ThreadCycles = 0;
    if (QueryThreadCycleTime(GetCurrentThread(), &ThreadCycles)) {
      Cycles = (int64_t)ThreadCycles;
    }
#endif
    PUSH(ValInt(Cycles));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryPressureWatcherQuery") == 0) {
    if (argc != 0) {
      fprintf(
          stderr,
          "Runtime error: MemoryPressureWatcherQuery() expects 0 arguments\n");
      return -1;
    }
    int64_t MemoryLoad = 0;
    int64_t TotalPhys = 0, AvailPhys = 0;
    int64_t TotalPageFile = 0, AvailPageFile = 0;
#ifdef _WIN32
    MEMORYSTATUSEX MemStat;
    MemStat.dwLength = sizeof(MemStat);
    if (GlobalMemoryStatusEx(&MemStat)) {
      MemoryLoad = (int64_t)MemStat.dwMemoryLoad;
      TotalPhys = (int64_t)MemStat.ullTotalPhys;
      AvailPhys = (int64_t)MemStat.ullAvailPhys;
      TotalPageFile = (int64_t)MemStat.ullTotalPageFile;
      AvailPageFile = (int64_t)MemStat.ullAvailPageFile;
    }
#endif
    AKSValue ResStruct = ValStruct("MemoryPressureInfo");
    AKSStruct *StructPtr = ValToObj(ResStruct);
    StructPtr->fieldcount = 5;
    StructPtr->fieldnames = malloc(5 * sizeof(char *));
    StructPtr->fieldvals = malloc(5 * sizeof(AKSValue));
    StructPtr->fieldnames[0] = strdup("memory_load_pct");
    StructPtr->fieldvals[0] = ValInt(MemoryLoad);
    StructPtr->fieldnames[1] = strdup("total_phys_bytes");
    StructPtr->fieldvals[1] = ValInt(TotalPhys);
    StructPtr->fieldnames[2] = strdup("avail_phys_bytes");
    StructPtr->fieldvals[2] = ValInt(AvailPhys);
    StructPtr->fieldnames[3] = strdup("total_pagefile_bytes");
    StructPtr->fieldvals[3] = ValInt(TotalPageFile);
    StructPtr->fieldnames[4] = strdup("avail_pagefile_bytes");
    StructPtr->fieldvals[4] = ValInt(AvailPageFile);
    PUSH(ResStruct);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FileIoRingSubmitCopy") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FileIoRingSubmitCopy() expects 2 "
                      "arguments (src, dst)\n");
      return -1;
    }
    AKSValue DstVal = POP();
    AKSValue SrcVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    if (ValKind(SrcVal) == VALSTR && ValKind(DstVal) == VALSTR) {
      const char *Src = ValToStrPtr(SrcVal)->data;
      const char *Dst = ValToStrPtr(DstVal)->data;
      HANDLE hSrc = CreateFileA(Src, GENERIC_READ, FILE_SHARE_READ, NULL,
                                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
      if (hSrc != INVALID_HANDLE_VALUE) {
        HANDLE hDst = CreateFileA(Dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, NULL);
        if (hDst != INVALID_HANDLE_VALUE) {
          DWORD BufSize = 64 * 1024;
          uint8_t *Buf = (uint8_t *)malloc(BufSize);
          if (Buf) {
            DWORD BytesRead = 0, BytesWritten = 0;
            Ok = TRUE;
            while (ReadFile(hSrc, Buf, BufSize, &BytesRead, NULL) &&
                   BytesRead > 0) {
              if (!WriteFile(hDst, Buf, BytesRead, &BytesWritten, NULL) ||
                  BytesWritten != BytesRead) {
                Ok = FALSE;
                break;
              }
            }
            free(Buf);
          }
          CloseHandle(hDst);
        }
        CloseHandle(hSrc);
      }
    }
#endif
    ValFree(&SrcVal);
    ValFree(&DstVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ProcessMemoryProtectProtect") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: ProcessMemoryProtectProtect() expects 3 "
                      "arguments (ptr, size, protect)\n");
      return -1;
    }
    AKSValue ProtVal = POP();
    AKSValue SizeVal = POP();
    AKSValue PtrVal = POP();
    int64_t OldProt = 0;
#ifdef _WIN32
    void *Ptr = (void *)(uintptr_t)ValToInt(PtrVal);
    size_t Size = (size_t)ValToInt(SizeVal);
    DWORD NewProt = (DWORD)ValToInt(ProtVal);
    DWORD Old = 0;
    if (Ptr && Size > 0) {
      if (VirtualProtect(Ptr, Size, NewProt, &Old)) {
        OldProt = (int64_t)Old;
      }
    }
#endif
    ValFree(&PtrVal);
    ValFree(&SizeVal);
    ValFree(&ProtVal);
    PUSH(ValInt(OldProt));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HardwareCacheInfoGetHierarchy") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: HardwareCacheInfoGetHierarchy() expects "
                      "0 arguments\n");
      return -1;
    }
    int64_t L1d = 0, L1i = 0, L2 = 0, L3 = 0, LineSize = 64;
#ifdef _WIN32
    DWORD Len = 0;
    GetLogicalProcessorInformationEx(RelationCache, NULL, &Len);
    if (Len > 0) {
      PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX Buf =
          (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)malloc(Len);
      if (Buf && GetLogicalProcessorInformationEx(RelationCache, Buf, &Len)) {
        DWORD Offset = 0;
        while (Offset < Len) {
          PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX Info =
              (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)((char *)Buf + Offset);
          if (Info->Relationship == RelationCache) {
            CACHE_RELATIONSHIP *Cache = &Info->Cache;
            if (Cache->LineSize > 0)
              LineSize = (int64_t)Cache->LineSize;
            if (Cache->Level == 1) {
              if (Cache->Type == CacheData)
                L1d += Cache->CacheSize;
              else if (Cache->Type == CacheInstruction)
                L1i += Cache->CacheSize;
              else {
                L1d += Cache->CacheSize / 2;
                L1i += Cache->CacheSize / 2;
              }
            } else if (Cache->Level == 2) {
              L2 += Cache->CacheSize;
            } else if (Cache->Level == 3) {
              L3 += Cache->CacheSize;
            }
          }
          if (Info->Size == 0)
            break;
          Offset += Info->Size;
        }
      }
      if (Buf)
        free(Buf);
    }
#endif
    AKSValue Res = ValStruct("HardwareCacheHierarchy");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 5;
    S->fieldnames = malloc(5 * sizeof(char *));
    S->fieldvals = malloc(5 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("line_size_bytes");
    S->fieldvals[0] = ValInt(LineSize);
    S->fieldnames[1] = strdup("l1d_cache_bytes");
    S->fieldvals[1] = ValInt(L1d);
    S->fieldnames[2] = strdup("l1i_cache_bytes");
    S->fieldvals[2] = ValInt(L1i);
    S->fieldnames[3] = strdup("l2_cache_bytes");
    S->fieldvals[3] = ValInt(L2);
    S->fieldnames[4] = strdup("l3_cache_bytes");
    S->fieldvals[4] = ValInt(L3);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSharedMemoryMutexCreate") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSharedMemoryMutexCreate() expects 1 "
                      "argument (name)\n");
      return -1;
    }
    AKSValue NameVal = POP();
    int64_t HandleVal = 0;
#ifdef _WIN32
    if (ValKind(NameVal) == VALSTR) {
      HANDLE h = CreateMutexA(NULL, FALSE, ValToStrPtr(NameVal)->data);
      if (h != NULL)
        HandleVal = (int64_t)(uintptr_t)h;
    }
#endif
    ValFree(&NameVal);
    PUSH(ValInt(HandleVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSharedMemoryMutexAcquire") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: OsSharedMemoryMutexAcquire() expects 2 "
                      "arguments (handle, timeout_ms)\n");
      return -1;
    }
    AKSValue TimeoutVal = POP();
    AKSValue HandleVal = POP();
    BOOL Acquired = FALSE;
#ifdef _WIN32
    HANDLE h = (HANDLE)(uintptr_t)ValToInt(HandleVal);
    DWORD TimeoutMs = (DWORD)ValToInt(TimeoutVal);
    if (h != NULL) {
      DWORD Res = WaitForSingleObject(h, TimeoutMs);
      if (Res == WAIT_OBJECT_0 || Res == WAIT_ABANDONED)
        Acquired = TRUE;
    }
#endif
    ValFree(&HandleVal);
    ValFree(&TimeoutVal);
    PUSH(ValBool(Acquired ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSharedMemoryMutexRelease") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSharedMemoryMutexRelease() expects 1 "
                      "argument (handle)\n");
      return -1;
    }
    AKSValue HandleVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    HANDLE h = (HANDLE)(uintptr_t)ValToInt(HandleVal);
    if (h != NULL) {
      Ok = ReleaseMutex(h);
    }
#endif
    ValFree(&HandleVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSharedMemoryMutexClose") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSharedMemoryMutexClose() expects 1 "
                      "argument (handle)\n");
      return -1;
    }
    AKSValue HandleVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    HANDLE h = (HANDLE)(uintptr_t)ValToInt(HandleVal);
    if (h != NULL) {
      Ok = CloseHandle(h);
    }
#endif
    ValFree(&HandleVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSystemTimerResolutionGetCaps") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: OsSystemTimerResolutionGetCaps() expects "
                      "0 arguments\n");
      return -1;
    }
    int64_t MinPeriod = 1, MaxPeriod = 1000000;
#ifdef _WIN32
    TIMECAPS tc;
    if (timeGetDevCaps(&tc, sizeof(TIMECAPS)) == TIMERR_NOERROR) {
      MinPeriod = (int64_t)tc.wPeriodMin;
      MaxPeriod = (int64_t)tc.wPeriodMax;
    }
#endif
    AKSValue Res = ValStruct("SystemTimerCaps");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 2;
    S->fieldnames = malloc(2 * sizeof(char *));
    S->fieldvals = malloc(2 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("min_period_ms");
    S->fieldvals[0] = ValInt(MinPeriod);
    S->fieldnames[1] = strdup("max_period_ms");
    S->fieldvals[1] = ValInt(MaxPeriod);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSystemTimerResolutionBegin") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSystemTimerResolutionBegin() expects 1 "
                      "argument (ms)\n");
      return -1;
    }
    AKSValue MsVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    UINT Ms = (UINT)ValToInt(MsVal);
    if (timeBeginPeriod(Ms) == TIMERR_NOERROR)
      Ok = TRUE;
#endif
    ValFree(&MsVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSystemTimerResolutionEnd") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSystemTimerResolutionEnd() expects 1 "
                      "argument (ms)\n");
      return -1;
    }
    AKSValue MsVal = POP();
    BOOL Ok = FALSE;
#ifdef _WIN32
    UINT Ms = (UINT)ValToInt(MsVal);
    if (timeEndPeriod(Ms) == TIMERR_NOERROR)
      Ok = TRUE;
#endif
    ValFree(&MsVal);
    PUSH(ValBool(Ok ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsClipboardGetC") == 0) {
#ifdef _WIN32
    if (!OpenClipboard(NULL)) {
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    HANDLE hcb = GetClipboardData(CF_TEXT);
    if (!hcb) {
      CloseClipboard();
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
    const char *cbp = (const char *)GlobalLock(hcb);
    AKSValue cbres = cbp ? ValStr(cbp) : ValNull();
    if (cbp)
      GlobalUnlock(hcb);
    CloseClipboard();
    PUSH(cbres);
#else
    char *txt = SysClipGetText();
    PUSH(txt ? ValStr(txt) : ValNull());
    if (txt)
      free(txt);
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsClipboardSetC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsClipboardSetC() expects 1 arg\n");
      return -1;
    }
    AKSValue SV = POP();
    if (ValKind(SV) != VALSTR) {
      ValFree(&SV);
      PUSH(ValBool(0));
      *stacktopptr = stacktop;
      return 1;
    }
    const char *txt = ValToStrPtr(SV)->data;
    int cbset_ok = 0;
#ifdef _WIN32
    int tlen = ValToStrPtr(SV)->len;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)(tlen + 1));
    if (hg) {
      char *dst = (char *)GlobalLock(hg);
      memcpy(dst, txt, tlen);
      dst[tlen] = 0;
      GlobalUnlock(hg);
      if (OpenClipboard(NULL)) {
        EmptyClipboard();
        cbset_ok = SetClipboardData(CF_TEXT, hg) != NULL;
        CloseClipboard();
      } else
        GlobalFree(hg);
    }
#else
    SysClipSetText(txt);
    cbset_ok = 1;
#endif
    ValFree(&SV);
    PUSH(ValBool(cbset_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsClipboardClearC") == 0) {
    int ok3 = 0;
#ifdef _WIN32
    if (OpenClipboard(NULL)) {
      EmptyClipboard();
      CloseClipboard();
      ok3 = 1;
    }
#else
    SysClipSetText("");
    ok3 = 1;
#endif
    PUSH(ValBool(ok3));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsProcessSnapshotC") == 0) {
    AKSValue ps_arr = ValArr(32);
    AKSArray *ps_a = ValToArr(ps_arr);
    (void)ps_a;
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
      PROCESSENTRY32 pe;
      pe.dwSize = sizeof(pe);
      if (Process32First(snap, &pe)) {
        do {
          AKSValue entry = ValStruct("ProcessEntry");
          AKSStruct *es = ValToObj(entry);
          es->fieldnames = malloc(3 * sizeof(char *));
          es->fieldvals = malloc(3 * sizeof(AKSValue));
          es->fieldnames[0] = strdup("pid");
          es->fieldvals[0] = ValInt((int64_t)pe.th32ProcessID);
          es->fieldnames[1] = strdup("ppid");
          es->fieldvals[1] = ValInt((int64_t)pe.th32ParentProcessID);
          es->fieldnames[2] = strdup("name");
          es->fieldvals[2] = ValStr(pe.szExeFile);
          es->fieldcount = 3;
          AksArrPush(ps_a, entry);
        } while (Process32Next(snap, &pe));
      }
      CloseHandle(snap);
    }
#elif defined(__linux__)
    DIR *procdir = opendir("/proc");
    if (procdir) {
      struct dirent *de;
      while ((de = readdir(procdir)) != NULL && ps_a->count < 256) {
        if (de->d_name[0] < '0' || de->d_name[0] > '9')
          continue;
        long pid = strtol(de->d_name, NULL, 10);
        char ppath[128], pname[256] = {0};
        snprintf(ppath, sizeof(ppath), "/proc/%ld/comm", pid);
        FILE *cf = fopen(ppath, "r");
        if (!cf)
          continue;
        if (fgets(pname, sizeof(pname), cf)) {
          size_t plen = strlen(pname);
          while (plen > 0 && (pname[plen - 1] == '\n' || pname[plen - 1] == '\r'))
            pname[--plen] = '\0';
        }
        fclose(cf);
        AKSValue entry = ValStruct("ProcessEntry");
        AKSStruct *es = ValToObj(entry);
        es->fieldnames = malloc(3 * sizeof(char *));
        es->fieldvals = malloc(3 * sizeof(AKSValue));
        es->fieldnames[0] = strdup("pid");
        es->fieldvals[0] = ValInt((int64_t)pid);
        es->fieldnames[1] = strdup("ppid");
        es->fieldvals[1] = ValInt(0);
        es->fieldnames[2] = strdup("name");
        es->fieldvals[2] = ValStr(pname[0] ? pname : "proc");
        es->fieldcount = 3;
        AksArrPush(ps_a, entry);
      }
      closedir(procdir);
    }
#endif
    PUSH(ps_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsModuleEnumC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsModuleEnumC() expects 1 arg (pid)\n");
      return -1;
    }
    AKSValue PV = POP();
    AKSValue me_arr = ValArr(16);
#ifdef _WIN32
    AKSArray *me_a = ValToArr(me_arr);
    DWORD me_pid = (DWORD)ValToInt(PV);
    HANDLE me_proc =
        OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, me_pid);
    if (me_proc) {
      HMODULE mods[1024];
      DWORD me_needed = 0;
      if (EnumProcessModules(me_proc, mods, sizeof(mods), &me_needed)) {
        int me_cnt = (int)(me_needed / sizeof(HMODULE));
        for (int i = 0; i < me_cnt; i++) {
          char mname[MAX_PATH] = {0};
          if (GetModuleFileNameExA(me_proc, mods[i], mname, sizeof(mname))) {
            AKSValue me_e = ValStruct("ModuleEntry");
            AKSStruct *me_s = ValToObj(me_e);
            me_s->fieldnames = malloc(2 * sizeof(char *));
            me_s->fieldvals = malloc(2 * sizeof(AKSValue));
            me_s->fieldnames[0] = strdup("base");
            me_s->fieldvals[0] = ValInt((int64_t)(uintptr_t)mods[i]);
            me_s->fieldnames[1] = strdup("name");
            me_s->fieldvals[1] = ValStr(mname);
            me_s->fieldcount = 2;
            AksArrPush(me_a, me_e);
          }
        }
      }
      CloseHandle(me_proc);
    }
#endif
    ValFree(&PV);
    PUSH(me_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsWindowEnumC") == 0) {
    AKSValue we_arr = ValArr(32);
    AKSArray *we_a = ValToArr(we_arr);
#ifdef _WIN32
    HWND hw2 = GetTopWindow(NULL);
    while (hw2) {
      char we_title[512] = {0};
      GetWindowTextA(hw2, we_title, sizeof(we_title));
      if (IsWindowVisible(hw2) && we_title[0]) {
        AKSValue we_e = ValStruct("WindowEntry");
        AKSStruct *we_s = ValToObj(we_e);
        we_s->fieldnames = malloc(2 * sizeof(char *));
        we_s->fieldvals = malloc(2 * sizeof(AKSValue));
        we_s->fieldnames[0] = strdup("hwnd");
        we_s->fieldvals[0] = ValInt((int64_t)(uintptr_t)hw2);
        we_s->fieldnames[1] = strdup("title");
        we_s->fieldvals[1] = ValStr(we_title);
        we_s->fieldcount = 2;
        AksArrPush(we_a, we_e);
      }
      hw2 = GetWindow(hw2, GW_HWNDNEXT);
    }
#else
    (void)we_a;
#endif
    PUSH(we_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsConsoleRawModeC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsConsoleRawModeC() expects 1 arg (enable)\n");
      return -1;
    }
    AKSValue EV = POP();
    int crm_en = ValToBool(EV);
    ValFree(&EV);
#ifdef _WIN32
    HANDLE crm_h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD crm_mode = 0;
    GetConsoleMode(crm_h, &crm_mode);
    if (crm_en) {
      crm_mode &=
          ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
      crm_mode |= ENABLE_VIRTUAL_TERMINAL_INPUT;
    } else {
      crm_mode |=
          (ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
      crm_mode &= ~ENABLE_VIRTUAL_TERMINAL_INPUT;
    }
    PUSH(ValBool(SetConsoleMode(crm_h, crm_mode)));
#else
    PUSH(ValBool(PosixSetConsoleRawMode(crm_en)));
#endif
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsFiberCreateC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsFiberCreateC() expects 1 arg (stack_size)\n");
      return -1;
    }
    AKSValue SzV = POP();
#ifdef _WIN32
    SIZE_T fib_ss = (SIZE_T)ValToInt(SzV);
    if (fib_ss == 0)
      fib_ss = 65536;
    ConvertThreadToFiber(NULL);
    PUSH(ValInt((int64_t)(uintptr_t)GetCurrentFiber()));
#else
    PUSH(ValInt(1));
#endif
    ValFree(&SzV);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsTokenPrivilegesC") == 0) {
    AKSValue tp_arr = ValArr(8);
    AKSArray *tp_a = ValToArr(tp_arr);
#ifdef _WIN32
    HANDLE tp_tok = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tp_tok)) {
      DWORD tp_len = 0;
      GetTokenInformation(tp_tok, TokenPrivileges, NULL, 0, &tp_len);
      TOKEN_PRIVILEGES *tp_buf = (TOKEN_PRIVILEGES *)malloc(tp_len);
      if (tp_buf && GetTokenInformation(tp_tok, TokenPrivileges, tp_buf, tp_len,
                                        &tp_len)) {
        for (DWORD i = 0; i < tp_buf->PrivilegeCount; i++) {
          char tp_pn[256] = {0};
          DWORD tp_pnl = sizeof(tp_pn);
          LookupPrivilegeNameA(NULL, &tp_buf->Privileges[i].Luid, tp_pn,
                               &tp_pnl);
          AKSValue tp_e = ValStruct("Privilege");
          AKSStruct *tp_s = ValToObj(tp_e);
          tp_s->fieldnames = malloc(2 * sizeof(char *));
          tp_s->fieldvals = malloc(2 * sizeof(AKSValue));
          tp_s->fieldnames[0] = strdup("name");
          tp_s->fieldvals[0] = ValStr(tp_pn);
          tp_s->fieldnames[1] = strdup("enabled");
          tp_s->fieldvals[1] = ValBool(
              (tp_buf->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) != 0);
          tp_s->fieldcount = 2;
          AksArrPush(tp_a, tp_e);
        }
      }
      if (tp_buf)
        free(tp_buf);
      CloseHandle(tp_tok);
    }
#else
    (void)tp_a;
#endif
    PUSH(tp_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsHeapWalkC") == 0) {
    AKSValue hw3_arr = ValArr(8);
    AKSArray *hw3_a = ValToArr(hw3_arr);
#ifdef _WIN32
    HANDLE hw3 = HeapCreate(0, 0, 0);
    if (hw3) {
      PROCESS_HEAP_ENTRY hw3_e;
      hw3_e.lpData = NULL;
      int hw3_n = 0;
      while (HeapWalk(hw3, &hw3_e) && hw3_n < 64) {
        AKSValue hw3_entry = ValStruct("HeapBlock");
        AKSStruct *hw3_s = ValToObj(hw3_entry);
        hw3_s->fieldnames = malloc(3 * sizeof(char *));
        hw3_s->fieldvals = malloc(3 * sizeof(AKSValue));
        hw3_s->fieldnames[0] = strdup("addr");
        hw3_s->fieldvals[0] = ValInt((int64_t)(uintptr_t)hw3_e.lpData);
        hw3_s->fieldnames[1] = strdup("size");
        hw3_s->fieldvals[1] = ValInt((int64_t)hw3_e.cbData);
        hw3_s->fieldnames[2] = strdup("used");
        hw3_s->fieldvals[2] =
            ValBool((hw3_e.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0);
        hw3_s->fieldcount = 3;
        AksArrPush(hw3_a, hw3_entry);
        hw3_n++;
      }
      HeapDestroy(hw3);
    }
#else
    (void)hw3_a;
#endif
    PUSH(hw3_arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsVirtualQueryC") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: OsVirtualQueryC() expects 1 arg (addr)\n");
      return -1;
    }
    AKSValue AV2 = POP();
    void *vq_addr = (void *)(uintptr_t)ValToInt(AV2);
    ValFree(&AV2);
    AKSValue vq_res = ValStruct("MemRegion");
    AKSStruct *vq_s = ValToObj(vq_res);
    vq_s->fieldnames = malloc(4 * sizeof(char *));
    vq_s->fieldvals = malloc(4 * sizeof(AKSValue));
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION vq_mbi;
    memset(&vq_mbi, 0, sizeof(vq_mbi));
    VirtualQuery(vq_addr, &vq_mbi, sizeof(vq_mbi));
    vq_s->fieldnames[0] = strdup("base");
    vq_s->fieldvals[0] = ValInt((int64_t)(uintptr_t)vq_mbi.BaseAddress);
    vq_s->fieldnames[1] = strdup("size");
    vq_s->fieldvals[1] = ValInt((int64_t)vq_mbi.RegionSize);
    vq_s->fieldnames[2] = strdup("state");
    vq_s->fieldvals[2] = ValInt((int64_t)vq_mbi.State);
    vq_s->fieldnames[3] = strdup("protect");
    vq_s->fieldvals[3] = ValInt((int64_t)vq_mbi.Protect);
#else
    long psz = sysconf(_SC_PAGESIZE);
    if (psz <= 0) psz = 4096;
    uintptr_t pg_base = ((uintptr_t)vq_addr) & ~((uintptr_t)psz - 1);
    vq_s->fieldnames[0] = strdup("base");
    vq_s->fieldvals[0] = ValInt((int64_t)pg_base);
    vq_s->fieldnames[1] = strdup("size");
    vq_s->fieldvals[1] = ValInt((int64_t)psz);
    vq_s->fieldnames[2] = strdup("state");
    vq_s->fieldvals[2] = ValInt(0x1000);
    vq_s->fieldnames[3] = strdup("protect");
    vq_s->fieldvals[3] = ValInt(0x04);
#endif
    vq_s->fieldcount = 4;
    PUSH(vq_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsVirtualProtectC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: OsVirtualProtectC() expects 3 args "
                      "(addr, size, prot)\n");
      return -1;
    }
    AKSValue vp_pr = POP(), vp_sz2 = POP(), vp_ad = POP();
    void *vp_addr = (void *)(uintptr_t)ValToInt(vp_ad);
#ifdef _WIN32
    SIZE_T vp_sz = (SIZE_T)ValToInt(vp_sz2);
    DWORD vp_prot = (DWORD)ValToInt(vp_pr), vp_old = 0;
    BOOL vp_ok = VirtualProtect(vp_addr, vp_sz, vp_prot, &vp_old);
#else
    size_t vp_sz = (size_t)ValToInt(vp_sz2);
    int64_t vp_prot = ValToInt(vp_pr);
    long psz = sysconf(_SC_PAGESIZE);
    if (psz <= 0) psz = 4096;
    uintptr_t aligned = ((uintptr_t)vp_addr) & ~((uintptr_t)psz - 1);
    size_t span = (size_t)(((uintptr_t)vp_addr + vp_sz) - aligned);
    int mprot = PROT_READ;
    if (vp_prot & 0x40) mprot = PROT_READ | PROT_WRITE | PROT_EXEC;
    else if (vp_prot & 0x20) mprot = PROT_READ | PROT_EXEC;
    else if (vp_prot & 0x04) mprot = PROT_READ | PROT_WRITE;
    BOOL vp_ok = (mprotect((void *)aligned, span ? span : (size_t)psz, mprot) == 0)
                     ? TRUE
                     : FALSE;
#endif
    ValFree(&vp_pr);
    ValFree(&vp_sz2);
    ValFree(&vp_ad);
    PUSH(ValBool(vp_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsWow64QueryC") == 0) {
    AKSValue wq2 = ValStruct("Wow64Info");
    AKSStruct *wq2_s = ValToObj(wq2);
    wq2_s->fieldnames = malloc(2 * sizeof(char *));
    wq2_s->fieldvals = malloc(2 * sizeof(AKSValue));
#ifdef _WIN32
    BOOL wq2_is64 = FALSE;
    IsWow64Process(GetCurrentProcess(), &wq2_is64);
    SYSTEM_INFO wq2_si;
    memset(&wq2_si, 0, sizeof(wq2_si));
    GetNativeSystemInfo(&wq2_si);
    wq2_s->fieldnames[0] = strdup("is_wow64");
    wq2_s->fieldvals[0] = ValBool(wq2_is64);
    wq2_s->fieldnames[1] = strdup("native_cpu_arch");
    wq2_s->fieldvals[1] = ValInt((int64_t)wq2_si.wProcessorArchitecture);
#else
    wq2_s->fieldnames[0] = strdup("is_wow64");
    wq2_s->fieldvals[0] = ValBool(0);
    wq2_s->fieldnames[1] = strdup("native_cpu_arch");
#if defined(__aarch64__) || defined(_M_ARM64)
    wq2_s->fieldvals[1] = ValInt(12);
#else
    wq2_s->fieldvals[1] = ValInt(9);
#endif
#endif
    wq2_s->fieldcount = 2;
    PUSH(wq2);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsNamedEventCreateC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: OsNamedEventCreateC() expects 2 args "
                      "(name, manual_reset)\n");
      return -1;
    }
    AKSValue ne_mr = POP(), ne_nv = POP();
    int ne_manual = ValToBool(ne_mr);
#ifdef _WIN32
    const char *ne_name =
        (ValKind(ne_nv) == VALSTR) ? ValToStrPtr(ne_nv)->data : "AksEvent";
    HANDLE ne_h = CreateEventA(NULL, ne_manual, FALSE, ne_name);
#else
    HANDLE ne_h = LnxCreateEvent(ne_manual, FALSE);
#endif
    ValFree(&ne_mr);
    ValFree(&ne_nv);
    PUSH(ValInt((int64_t)(uintptr_t)ne_h));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsNamedEventSetC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsNamedEventSetC() expects 1 arg\n");
      return -1;
    }
    AKSValue ne_hv = POP();
    HANDLE ne_h2 = (HANDLE)(uintptr_t)ValToInt(ne_hv);
    ValFree(&ne_hv);
    PUSH(ValBool(SetEvent(ne_h2)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsNamedEventResetC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsNamedEventResetC() expects 1 arg\n");
      return -1;
    }
    AKSValue ne_hv = POP();
    HANDLE ne_h2 = (HANDLE)(uintptr_t)ValToInt(ne_hv);
    ValFree(&ne_hv);
    PUSH(ValBool(ResetEvent(ne_h2)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsNamedEventWaitC") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: OsNamedEventWaitC() expects 2 args (handle, ms)\n");
      return -1;
    }
    AKSValue ne_ms = POP(), ne_hv = POP();
    HANDLE ne_h2 = (HANDLE)(uintptr_t)ValToInt(ne_hv);
    DWORD ne_wait_ms = (DWORD)ValToInt(ne_ms);
    DWORD ne_wr = WaitForSingleObject(ne_h2, ne_wait_ms);
    ValFree(&ne_ms);
    ValFree(&ne_hv);
    PUSH(ValBool(ne_wr == WAIT_OBJECT_0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsNamedEventCloseC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsNamedEventCloseC() expects 1 arg\n");
      return -1;
    }
    AKSValue ne_hv = POP();
    HANDLE ne_h2 = (HANDLE)(uintptr_t)ValToInt(ne_hv);
    ValFree(&ne_hv);
    PUSH(ValBool(CloseHandle(ne_h2)));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSymlinkCreateC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: OsSymlinkCreateC() expects 3 args (link, "
                      "target, is_dir)\n");
      return -1;
    }
    AKSValue sl_dv = POP(), sl_tv = POP(), sl_lv = POP();
    int sl_isdir = ValToBool(sl_dv);
    const char *sl_lnk =
        (ValKind(sl_lv) == VALSTR) ? ValToStrPtr(sl_lv)->data : "";
    const char *sl_tgt =
        (ValKind(sl_tv) == VALSTR) ? ValToStrPtr(sl_tv)->data : "";
#ifdef _WIN32
    wchar_t sl_wlnk[MAX_PATH], sl_wtgt[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, sl_lnk, -1, sl_wlnk, MAX_PATH);
    MultiByteToWideChar(CP_UTF8, 0, sl_tgt, -1, sl_wtgt, MAX_PATH);
    DWORD sl_flags = (DWORD)(sl_isdir ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0);
    sl_flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
    BOOL sl_ok = CreateSymbolicLinkW(sl_wlnk, sl_wtgt, sl_flags);
#else
    (void)sl_isdir;
    BOOL sl_ok = (symlink(sl_tgt, sl_lnk) == 0) ? TRUE : FALSE;
#endif
    ValFree(&sl_dv);
    ValFree(&sl_tv);
    ValFree(&sl_lv);
    PUSH(ValBool(sl_ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "OsSymlinkReadC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: OsSymlinkReadC() expects 1 arg (path)\n");
      return -1;
    }
    AKSValue sl_pv = POP();
    const char *sl_path =
        (ValKind(sl_pv) == VALSTR) ? ValToStrPtr(sl_pv)->data : "";
    AKSValue sl_res = ValNull();
#ifdef _WIN32
    wchar_t sl_wpath[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, sl_path, -1, sl_wpath, MAX_PATH);
    HANDLE sl_fh = CreateFileW(
        sl_wpath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (sl_fh != INVALID_HANDLE_VALUE) {
      wchar_t sl_final[MAX_PATH] = {0};
      DWORD sl_n = GetFinalPathNameByHandleW(sl_fh, sl_final, MAX_PATH,
                                             FILE_NAME_NORMALIZED);
      if (sl_n > 0 && sl_n < MAX_PATH) {
        char sl_finalA[MAX_PATH] = {0};
        WideCharToMultiByte(CP_UTF8, 0, sl_final, -1, sl_finalA, MAX_PATH, NULL,
                            NULL);
        sl_res = ValStr(sl_finalA);
      }
      CloseHandle(sl_fh);
    }
#else
    char sl_buf[4096];
    ssize_t sl_n = readlink(sl_path, sl_buf, sizeof(sl_buf) - 1);
    if (sl_n >= 0) {
      sl_buf[sl_n] = '\0';
      sl_res = ValStr(sl_buf);
    }
#endif
    ValFree(&sl_pv);
    PUSH(sl_res);
    *stacktopptr = stacktop;
    return 1;
  }
  {
    int chained = ExecuteStdlibOsExt2(vm, task, name, argc, stacktopptr);
    if (chained != 0) {
      return chained;
    }
  }
  return 0;
#undef PUSH
#undef POP
}
