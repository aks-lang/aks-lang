// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "stdlib_os_internal.h"

int ExecuteStdlibOsIpc(VM *vm, VMTask *task, const char *name, int argc, AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit = task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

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
