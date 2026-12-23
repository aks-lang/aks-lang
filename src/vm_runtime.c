// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "crypto_internal.h"
#include "vm_internal.h"
#include "cap_sandbox.h"


static void VMRegisterStruct(VM *vm, const char *name, int fc, char **fnames,
                             char **ftypes);

// Custom Cryptography Prototypes
/* crypto_custom.c prototypes declared in vm_stdlib.h */

int AksRxMatchLen(const char *p, const char *t, int *out_len) {
  if (!p || !t)
    return 0;
  if (p[0] == 0) {
    *out_len = 0;
    return 1;
  }
  if (p[0] == '$' && p[1] == 0) {
    *out_len = 0;
    return *t == 0;
  }
  if (p[0] == '[' && p[1] == '0' && p[2] == '-' && p[3] == '9' && p[4] == ']' &&
      p[5] == '+') {
    int count = 0;
    const char *cur = t;
    while (*cur >= '0' && *cur <= '9') {
      cur++;
      count++;
    }
    if (count == 0)
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 6, cur, &sub)) {
      *out_len = count + sub;
      return 1;
    }
    return 0;
  }
  if (p[0] == '[' && p[1] == '0' && p[2] == '-' && p[3] == '9' && p[4] == ']') {
    if (*t < '0' || *t > '9')
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 5, t + 1, &sub)) {
      *out_len = sub + 1;
      return 1;
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 'd' && p[2] == '+') {
    int count = 0;
    const char *cur = t;
    while (*cur >= '0' && *cur <= '9') {
      cur++;
      count++;
    }
    if (count == 0)
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 3, cur, &sub)) {
      *out_len = count + sub;
      return 1;
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 'd' && p[2] == '*') {
    const char *cur = t;
    while (*cur >= '0' && *cur <= '9') {
      cur++;
    }
    for (const char *cand = cur; cand >= t; cand--) {
      int sub = 0;
      if (AksRxMatchLen(p + 3, cand, &sub)) {
        *out_len = (int)(cand - t) + sub;
        return 1;
      }
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 'd') {
    if (*t < '0' || *t > '9')
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 2, t + 1, &sub)) {
      *out_len = sub + 1;
      return 1;
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 's' && p[2] == '+') {
    int count = 0;
    const char *cur = t;
    while (*cur == ' ' || *cur == '\t' || *cur == '\n' || *cur == '\r') {
      cur++;
      count++;
    }
    if (count == 0)
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 3, cur, &sub)) {
      *out_len = count + sub;
      return 1;
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 's') {
    if (*t != ' ' && *t != '\t' && *t != '\n' && *t != '\r')
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 2, t + 1, &sub)) {
      *out_len = sub + 1;
      return 1;
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 'w' && p[2] == '+') {
    int count = 0;
    const char *cur = t;
    while ((*cur >= 'a' && *cur <= 'z') || (*cur >= 'A' && *cur <= 'Z') ||
           (*cur >= '0' && *cur <= '9') || *cur == '_') {
      cur++;
      count++;
    }
    if (count == 0)
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 3, cur, &sub)) {
      *out_len = count + sub;
      return 1;
    }
    return 0;
  }
  if (p[0] == '\\' && p[1] == 'w') {
    if (!((*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') ||
          (*t >= '0' && *t <= '9') || *t == '_'))
      return 0;
    int sub = 0;
    if (AksRxMatchLen(p + 2, t + 1, &sub)) {
      *out_len = sub + 1;
      return 1;
    }
    return 0;
  }
  if (p[1] == '+') {
    char ch = p[0];
    if (*t == 0 || (ch != '.' && *t != ch))
      return 0;
    const char *cur = t;
    while (*cur && (ch == '.' || *cur == ch))
      cur++;
    for (const char *cand = cur; cand > t; cand--) {
      int sub = 0;
      if (AksRxMatchLen(p + 2, cand, &sub)) {
        *out_len = (int)(cand - t) + sub;
        return 1;
      }
    }
    return 0;
  }
  if (p[1] == '*') {
    char ch = p[0];
    const char *cur = t;
    while (*cur && (ch == '.' || *cur == ch))
      cur++;
    for (const char *cand = cur; cand >= t; cand--) {
      int sub = 0;
      if (AksRxMatchLen(p + 2, cand, &sub)) {
        *out_len = (int)(cand - t) + sub;
        return 1;
      }
    }
    return 0;
  }
  if (*t && (p[0] == '.' || p[0] == *t)) {
    int sub = 0;
    if (AksRxMatchLen(p + 1, t + 1, &sub)) {
      *out_len = sub + 1;
      return 1;
    }
  }
  return 0;
}

int AksRxMatchHere(const char *p, const char *t) {
  int len = 0;
  return AksRxMatchLen(p, t, &len);
}
static void AksJPSkip(AksJP *p) {
  while (p->s[p->pos] == ' ' || p->s[p->pos] == '\t' || p->s[p->pos] == '\n' ||
         p->s[p->pos] == '\r')
    p->pos++;
}
AKSValue AksJPParseValue(AksJP *p);
static AKSValue AksJPParseString(AksJP *p) {
  p->pos++;
  char stackbuf[256];
  int cap = (int)sizeof(stackbuf);
  int bi = 0;
  char *buf = stackbuf;
  while (p->s[p->pos] && p->s[p->pos] != '"') {
    if (bi + 6 >= cap) {
      int new_cap = cap * 2 + 16;
      char *nb = (buf == stackbuf) ? malloc(new_cap) : realloc(buf, new_cap);
      if (!nb) {
        if (buf != stackbuf) free(buf);
        return ValNull();
      }
      if (buf == stackbuf) memcpy(nb, stackbuf, bi);
      buf = nb;
      cap = new_cap;
    }
    if (p->s[p->pos] == '\\') {
      p->pos++;
      char c = p->s[p->pos];
      if (c)
        p->pos++;
      switch (c) {
      case 'n':
        buf[bi++] = '\n';
        break;
      case 't':
        buf[bi++] = '\t';
        break;
      case 'r':
        buf[bi++] = '\r';
        break;
      case 'b':
        buf[bi++] = '\b';
        break;
      case 'f':
        buf[bi++] = '\f';
        break;
      case '/':
        buf[bi++] = '/';
        break;
      case '"':
        buf[bi++] = '"';
        break;
      case '\\':
        buf[bi++] = '\\';
        break;
      case 'u': {
        uint32_t cp = 0;
        int hex_ok = 1;
        for (int h = 0; h < 4; h++) {
          char hc = p->s[p->pos];
          int val;
          if (hc >= '0' && hc <= '9')
            val = hc - '0';
          else if (hc >= 'a' && hc <= 'f')
            val = hc - 'a' + 10;
          else if (hc >= 'A' && hc <= 'F')
            val = hc - 'A' + 10;
          else {
            hex_ok = 0;
            break;
          }
          cp = (cp << 4) | (uint32_t)val;
          p->pos++;
        }
        if (!hex_ok)
          break;
        if (cp <= 0x7F) {
          buf[bi++] = (char)cp;
        } else if (cp <= 0x7FF) {
          buf[bi++] = (char)(0xC0 | (cp >> 6));
          buf[bi++] = (char)(0x80 | (cp & 0x3F));
        } else {
          buf[bi++] = (char)(0xE0 | (cp >> 12));
          buf[bi++] = (char)(0x80 | ((cp >> 6) & 0x3F));
          buf[bi++] = (char)(0x80 | (cp & 0x3F));
        }
        break;
      }
      default:
        buf[bi++] = c;
        break;
      }
    } else {
      buf[bi++] = p->s[p->pos++];
    }
  }
  buf[bi] = 0;
  if (p->s[p->pos] == '"')
    p->pos++;
  AKSValue res = ValStrLen(buf, bi);
  if (buf != stackbuf)
    free(buf);
  return res;
}
void AksArrPush(AKSArray *a, AKSValue v) {
  AksArrayEnsureCapacity(a, a->count + 1);
  a->items[a->count++] = v;
}
AKSValue AksJPParseValue(AksJP *p) {
  AksJPSkip(p);
  char c = p->s[p->pos];
  if (c == '"')
    return AksJPParseString(p);
  if (c == 't') {
    p->pos += 4;
    return ValBool(1);
  }
  if (c == 'f') {
    p->pos += 5;
    return ValBool(0);
  }
  if (c == 'n') {
    p->pos += 4;
    return ValNull();
  }
  if (c == '[') {
    p->pos++;
    AksJPSkip(p);
    AKSValue arr = ValArr(4);
    AKSArray *a = ValToArr(arr);
    while (p->s[p->pos] && p->s[p->pos] != ']') {
      AKSValue elem = AksJPParseValue(p);
      AksJPSkip(p);
      AksArrPush(a, elem);
      if (p->s[p->pos] == ',')
        p->pos++;
      AksJPSkip(p);
    }
    if (p->s[p->pos] == ']')
      p->pos++;
    return arr;
  }
  if (c == '{') {
    p->pos++;
    AksJPSkip(p);
    AKSValue obj = ValStruct("Object");
    AKSStruct *s = ValToObj(obj);
    while (p->s[p->pos] && p->s[p->pos] != '}') {
      if (p->s[p->pos] != '"') {
        p->pos++;
        continue;
      }
      AKSValue key = AksJPParseString(p);
      AksJPSkip(p);
      if (p->s[p->pos] == ':')
        p->pos++;
      AksJPSkip(p);
      AKSValue val = AksJPParseValue(p);
      AksJPSkip(p);
      AksStructAppendField(s, ValToStrPtr(key)->data, val);
      ValFree(&key);
      if (p->s[p->pos] == ',')
        p->pos++;
      AksJPSkip(p);
    }
    if (p->s[p->pos] == '}')
      p->pos++;
    return obj;
  }
  if (c == '-' || (c >= '0' && c <= '9')) {
    char nbuf[64];
    int ni = 0;
    int is_float = 0;
    if (c == '-') {
      nbuf[ni++] = p->s[p->pos];
      p->pos++;
    }
    while (p->s[p->pos] >= '0' && p->s[p->pos] <= '9') {
      nbuf[ni++] = p->s[p->pos];
      p->pos++;
    }
    if (p->s[p->pos] == '.') {
      is_float = 1;
      nbuf[ni++] = p->s[p->pos];
      p->pos++;
      while (p->s[p->pos] >= '0' && p->s[p->pos] <= '9') {
        nbuf[ni++] = p->s[p->pos];
        p->pos++;
      }
    }
    if (p->s[p->pos] == 'e' || p->s[p->pos] == 'E') {
      is_float = 1;
      nbuf[ni++] = p->s[p->pos];
      p->pos++;
      if (p->s[p->pos] == '+' || p->s[p->pos] == '-') {
        nbuf[ni++] = p->s[p->pos];
        p->pos++;
      }
      while (p->s[p->pos] >= '0' && p->s[p->pos] <= '9') {
        nbuf[ni++] = p->s[p->pos];
        p->pos++;
      }
    }
    nbuf[ni] = 0;
    if (is_float)
      return ValFloat(atof(nbuf));
    return ValInt((int64_t)strtoll(nbuf, NULL, 10));
  }
  return ValNull();
}

int VMTryResolveVtableField(VM *vm, AKSValue objval, AKSStruct *s,
                            const char *fieldname, AKSValue *outval) {
  if (!s || !fieldname)
    return 0;
  for (int i = 0; i < s->fieldcount; i++) {
    if (strncmp(s->fieldnames[i], "$vtable_", 8) == 0 &&
        ValKind(s->fieldvals[i]) == VALSTRUCT && ValToObj(s->fieldvals[i])) {
      AKSStruct *vt = ValToObj(s->fieldvals[i]);
      for (int j = 0; j < vt->fieldcount; j++) {
        if (strcmp(vt->fieldnames[j], fieldname) == 0) {
          AKSValue fv = vt->fieldvals[j];
          if (ValKind(fv) == VALFN) {
            uint16_t fnid = ValToFn(fv);
            if (fnid < vm->fncount && vm->fns[fnid]->paramcount > 0 &&
                strcmp(vm->fns[fnid]->locals[0].name, "self") == 0) {
              *outval = ValBoundmethod(objval, fieldname);
              return 1;
            }
          }
          *outval = ValCopy(fv);
          return 1;
        }
      }
    }
  }
  return 0;
}

int VMTryExtractSwizzle(AKSStruct *s, const char *fieldname, AKSValue *outval) {

  if (!s || !fieldname)
    return 0;
  int flen = (int)strlen(fieldname);
  if (flen < 2 || flen > 4)
    return 0;
  AKSValue extracted[4];
  for (int i = 0; i < flen; i++) {
    char ch = fieldname[i];
    const char *c1 = NULL;
    const char *c2 = NULL;
    const char *c3 = NULL;
    if (ch == 'x' || ch == 'r' || ch == 's') {
      c1 = "x";
      c2 = "r";
      c3 = "s";
    } else if (ch == 'y' || ch == 'g' || ch == 't') {
      c1 = "y";
      c2 = "g";
      c3 = "t";
    } else if (ch == 'z' || ch == 'b' || ch == 'p') {
      c1 = "z";
      c2 = "b";
      c3 = "p";
    } else if (ch == 'w' || ch == 'a' || ch == 'q') {
      c1 = "w";
      c2 = "a";
      c3 = "q";
    } else {
      for (int k = 0; k < i; k++)
        ValFree(&extracted[k]);
      return 0;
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
      for (int k = 0; k < i; k++)
        ValFree(&extracted[k]);
      return 0;
    }
  }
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
  *outval = swiz_val;
  return 1;
}

#ifdef exit
#undef exit
#endif
#define exit(code)                                                             \
  do {                                                                         \
    fprintf(stderr, "exit(%d) called at %s:%d\n", (code), __FILE__, __LINE__); \
    exit(code);                                                                \
  } while (0)

typedef struct HuffNode HuffNode;
static HuffNode *huff_tree_root = NULL;
static void FreeHuffmanTree(HuffNode *node);

static uint64_t GetTimeMs(void) {
#ifdef _WIN32
  return GetTickCount64();
#else
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
#endif
}

void VMRemoveTimer(VM *vm, VMTask *task) {
  MutexLockNative(vm->globallock);
  for (int i = 0; i < vm->timercount; i++) {
    if (vm->timers[i].task == task) {
      vm->timers[i].active = 0;
    }
  }
  MutexUnlockNative(vm->globallock);
}

void VMAddTimer(VM *vm, VMTask *task, uint64_t timeout_ms) {
  MutexLockNative(vm->globallock);
  task->timedout = 0;
  int idx = -1;
  for (int i = 0; i < vm->timercount; i++) {
    if (!vm->timers[i].active) {
      idx = i;
      break;
    }
  }
  if (idx == -1 && VMEnsureTimerCap(vm)) {
    idx = vm->timercount++;
  }
  if (idx != -1) {
    vm->timers[idx].task = task;
    vm->timers[idx].awaiting_on = (VMTask *)task->blockedon;
    vm->timers[idx].target_ms = GetTimeMs() + timeout_ms;
    vm->timers[idx].active = 1;
  }
  MutexUnlockNative(vm->globallock);
}

#ifdef _WIN32
DWORD WINAPI TimerThreadFunc(LPVOID lpParam) {
#else
void *TimerThreadFunc(void *lpParam) {
#endif
  VM *vm = (VM *)lpParam;
  while (!vm->shouldterminate) {
    SleepMs(1);
    uint64_t now = GetTimeMs();
    MutexLockNative(vm->globallock);
    for (int i = 0; i < vm->timercount; i++) {
      if (vm->timers[i].active && now >= vm->timers[i].target_ms) {
        VMTask *t = vm->timers[i].task;
        vm->timers[i].active = 0;
        if (t->state == 2) { // Blocked
          t->timedout = 1;
          t->state = 0; // Ready
          int targetworker = rand() % vm->workercount;
          WorkerPushTail(&vm->workers[targetworker], t);
        }
      }
    }
    MutexUnlockNative(vm->globallock);
  }
  return 0;
}

void WakeBlockedTaskOnChannel(VM *vm, VMTask *t, VMChannel *c) {
  MutexLockNative(vm->globallock);
  if (t->is_in_select) {
    int woken_idx = -1;
    for (int i = 0; i < t->select_op_count; i++) {
      if (t->select_ops[i].chan == c) {
        woken_idx = i;
        break;
      }
    }
    t->select_woken_index = woken_idx;
    t->is_in_select = 0;
  }
  t->state = 0; // Ready
  int targetworker = rand() % vm->workercount;
  WorkerPushTail(&vm->workers[targetworker], t);
  MutexUnlockNative(vm->globallock);
}

static void VMSelectLockHelper(VMTask *task, int lock) {
  if (!task || task->select_op_count <= 0)
    return;
  VMChannel *stack_chans[32];
  VMChannel **chans = stack_chans;
  if (task->select_op_count > 32) {
    chans = (VMChannel **)malloc((size_t)task->select_op_count *
                                 sizeof(VMChannel *));
    if (!chans)
      return;
  }
  int c_count = 0;
  for (int i = 0; i < task->select_op_count; i++) {
    VMChannel *c = task->select_ops[i].chan;
    int dup = 0;
    for (int j = 0; j < c_count; j++) {
      if (chans[j] == c) {
        dup = 1;
        break;
      }
    }
    if (!dup) {
      chans[c_count++] = c;
    }
  }
  for (int i = 0; i < c_count - 1; i++) {
    for (int j = i + 1; j < c_count; j++) {
      if ((uintptr_t)chans[i] > (uintptr_t)chans[j]) {
        VMChannel *tmp = chans[i];
        chans[i] = chans[j];
        chans[j] = tmp;
      }
    }
  }
  for (int i = 0; i < c_count; i++) {
    if (lock)
      MutexLockNative(chans[i]->lock);
    else
      MutexUnlockNative(chans[i]->lock);
  }
  if (chans != stack_chans)
    free(chans);
}

void VMLockSelectChannels(VMTask *task) { VMSelectLockHelper(task, 1); }

void VMUnlockSelectChannels(VMTask *task) { VMSelectLockHelper(task, 0); }

#ifdef _WIN32
int VMPollIoCompletions(VM *vm, int timeout_ms) {
  DWORD bytes_transferred = 0;
  ULONG_PTR completion_key = 0;
  LPOVERLAPPED overlapped = NULL;
  DWORD current_timeout = (DWORD)timeout_ms;
  int completed_count = 0;

  for (int batch = 0; batch < 64; batch++) {
    BOOL res = GetQueuedCompletionStatus((HANDLE)vm->iocp, &bytes_transferred,
                                         &completion_key, &overlapped,
                                         current_timeout);

    if (!overlapped) {
      break;
    }
    completed_count++;

    AsyncIOContext *ctx = (AsyncIOContext *)overlapped;
    VMTask *task = ctx->task;
    if (ctx->handle != INVALID_HANDLE_VALUE) {
      if (ctx->op_type == 0 || ctx->op_type == 1) {
        CloseHandle(ctx->handle);
        ctx->handle = INVALID_HANDLE_VALUE;
      }
    }

    MutexLockNative(vm->globallock);
    if (task->state == 2) {
      if (ctx->op_type == 0) { // read file
        task->result = ValStrLen(ctx->buffer, bytes_transferred);
        task->state = 3;
      } else if (ctx->op_type == 1) { // write file
        task->result = ValBool(res);
        task->state = 3;
      } else if (ctx->op_type == 2) { // socket recv
        task->result = ValStrLen(ctx->buffer, bytes_transferred);
        task->state = 3;
      } else if (ctx->op_type == 3) { // socket send / udp send
        task->result = ValInt(bytes_transferred);
        task->state = 3;
      } else if (ctx->op_type == 4) { // socket accept
        SOCKET client_sock = (SOCKET)(uintptr_t)ctx->extra;
        SOCKET listen_sock = (SOCKET)(uintptr_t)ctx->handle;
        if (res) {
          setsockopt(client_sock, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT,
                     (char *)&listen_sock, sizeof(listen_sock));
          CreateIoCompletionPort((HANDLE)client_sock, vm->iocp,
                                 (ULONG_PTR)client_sock, 0);
          task->result = ValInt((int64_t)client_sock);
        } else {
          closesocket(client_sock);
          task->result = ValInt(-1);
        }
        task->state = 3;
      } else if (ctx->op_type == 5) { // socket connect
        task->result = res ? ValInt((int64_t)ctx->handle) : ValInt(-1);
        task->state = 3;
      }

      for (int i = 0; i < task->awaitercount; i++) {
        VMTask *awaiter = task->awaiters[i];
        awaiter->state = 0;
        int targetworker = rand() % vm->workercount;
        WorkerPushTail(&vm->workers[targetworker], awaiter);
      }
    }
    MutexUnlockNative(vm->globallock);

    if (ctx->buffer)
      free(ctx->buffer);
    if (ctx->extra) {
      if (ctx->op_type != 4) {
        free(ctx->extra);
      }
    }
    free(ctx);

    current_timeout = 0; // drain remaining queued completions without waiting
  }
  return completed_count;
}
#else
static void CompletePosixAsyncIo(VM *vm, AsyncIOContext *ctx,
                                 int bytes_transferred) {
  if (!ctx)
    return;
  VMTask *task = ctx->task;
  int fd = (int)(uintptr_t)ctx->handle;

  if (ctx->op_type == 0 || ctx->op_type == 1) {
    close(fd);
  }

  MutexLockNative(vm->globallock);
  if (task->state == 2) {
    if (bytes_transferred >= 0) {
      if (ctx->op_type == 0 || ctx->op_type == 2) {
        task->result = ValStrLen(ctx->buffer, bytes_transferred);
      } else if (ctx->op_type == 1) {
        task->result = ValBool(1);
      } else if (ctx->op_type == 3) {
        task->result = ValInt(bytes_transferred);
      } else if (ctx->op_type == 4) {
        task->result = ValInt(bytes_transferred);
      } else if (ctx->op_type == 5) {
        task->result = ValInt((int64_t)fd);
      }
    } else {
      if (ctx->op_type == 2)
        task->result = ValStr("");
      else if (ctx->op_type == 3)
        task->result = ValInt(0);
      else if (ctx->op_type == 4 || ctx->op_type == 5)
        task->result = ValInt(-1);
      else
        task->result = ValNull();
    }
    task->state = 3;

    for (int i = 0; i < task->awaitercount; i++) {
      VMTask *awaiter = task->awaiters[i];
      awaiter->state = 0;
      int targetworker = rand() % vm->workercount;
      WorkerPushTail(&vm->workers[targetworker], awaiter);
    }
  }
  MutexUnlockNative(vm->globallock);

  if (ctx->buffer)
    free(ctx->buffer);
  if (ctx->extra)
    free(ctx->extra);
  free(ctx);
}

static int PosixExecuteAsyncSyscall(AsyncIOContext *ctx) {
  int fd = (int)(uintptr_t)ctx->handle;
  if (ctx->op_type == 2) {
    if (ctx->is_udp && ctx->extra) {
      socklen_t sl = sizeof(struct sockaddr_in);
      return (int)recvfrom(fd, ctx->buffer, ctx->io_len, 0,
                           (struct sockaddr *)ctx->extra, &sl);
    }
    return (int)recv(fd, ctx->buffer, ctx->io_len, 0);
  } else if (ctx->op_type == 3) {
    if (ctx->is_udp && ctx->extra) {
      return (int)sendto(fd, ctx->buffer, ctx->io_len, 0,
                         (struct sockaddr *)ctx->extra,
                         sizeof(struct sockaddr_in));
    }
    return (int)send(fd, ctx->buffer, ctx->io_len, 0);
  } else if (ctx->op_type == 4) {
    return accept(fd, NULL, NULL);
  } else if (ctx->op_type == 5) {
    int err = 0;
    socklen_t el = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err != 0)
      return -1;
    return 0;
  }
  return -1;
}

int PosixRegisterAsyncIo(VM *vm, int fd, AsyncIOContext *ctx, int is_write) {
#if defined(__linux__) && !defined(AKS_USE_IO_URING)
  if (vm->epoll_fd >= 0) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = (is_write ? EPOLLOUT : EPOLLIN) | EPOLLONESHOT;
    ev.data.ptr = ctx;
    if (epoll_ctl(vm->epoll_fd, EPOLL_CTL_ADD, fd, &ev) == 0 ||
        epoll_ctl(vm->epoll_fd, EPOLL_CTL_MOD, fd, &ev) == 0) {
      return 1;
    }
  }
#elif defined(__APPLE__)
  if (vm->kq >= 0) {
    struct kevent kev;
    EV_SET(&kev, fd, is_write ? EVFILT_WRITE : EVFILT_READ, EV_ADD | EV_ONESHOT,
           0, 0, ctx);
    if (kevent(vm->kq, &kev, 1, NULL, 0, NULL) == 0) {
      return 1;
    }
  }
#else
  (void)vm;
  (void)fd;
  (void)ctx;
  (void)is_write;
#endif
  return 0;
}

#ifdef AKS_USE_IO_URING
int VMPollIoCompletions(VM *vm, int timeout_ms) {
  struct io_uring_cqe *cqe = NULL;
  struct __kernel_timespec ts = {.tv_sec = timeout_ms / 1000,
                                 .tv_nsec = (timeout_ms % 1000) * 1000000};
  int completed_count = 0;

  int res = io_uring_wait_cqe_timeout(&vm->ring, &cqe, &ts);
  if (res >= 0 && cqe) {
    completed_count++;
    AsyncIOContext *ctx = (AsyncIOContext *)io_uring_cqe_get_data(cqe);
    int bytes_transferred = cqe->res;
    CompletePosixAsyncIo(vm, ctx, bytes_transferred);
    io_uring_cqe_seen(&vm->ring, cqe);
  }
  return completed_count;
}
#elif defined(__linux__)
int VMPollIoCompletions(VM *vm, int timeout_ms) {
  if (vm->epoll_fd < 0)
    return 0;
  struct epoll_event events[64];
  int n = epoll_wait(vm->epoll_fd, events, 64, timeout_ms);
  if (n <= 0)
    return 0;
  int completed = 0;
  for (int i = 0; i < n; i++) {
    AsyncIOContext *ctx = (AsyncIOContext *)events[i].data.ptr;
    if (!ctx)
      continue;
    int fd = (int)(uintptr_t)ctx->handle;
    epoll_ctl(vm->epoll_fd, EPOLL_CTL_DEL, fd, NULL);
    int res = PosixExecuteAsyncSyscall(ctx);
    CompletePosixAsyncIo(vm, ctx, res);
    completed++;
  }
  return completed;
}
#elif defined(__APPLE__)
int VMPollIoCompletions(VM *vm, int timeout_ms) {
  if (vm->kq < 0)
    return 0;
  struct kevent events[64];
  struct timespec ts = {.tv_sec = timeout_ms / 1000,
                        .tv_nsec = (timeout_ms % 1000) * 1000000L};
  int n = kevent(vm->kq, NULL, 0, events, 64, &ts);
  if (n <= 0)
    return 0;
  int completed = 0;
  for (int i = 0; i < n; i++) {
    AsyncIOContext *ctx = (AsyncIOContext *)events[i].udata;
    if (!ctx)
      continue;
    int res = PosixExecuteAsyncSyscall(ctx);
    CompletePosixAsyncIo(vm, ctx, res);
    completed++;
  }
  return completed;
}
#else
int VMPollIoCompletions(VM *vm, int timeout_ms) {
  (void)vm;
  (void)timeout_ms;
  return 0;
}
#endif
#endif

VMTask *CreateAsyncPendingTask(VM *vm) {
  VMTask *t = calloc(1, sizeof(VMTask));
  t->refcount = 1;
  t->state = 2; // Blocked
  t->result = ValNull();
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

int gSandboxEnabled = 0;
int gLockdownMode = 0;
uint32_t gCapAllowMask = 0x7Fu;
int gStrictSecrets = 0;
int gRequireSignedBytecode = 0;
uint8_t gVerifyPubkey[32] = {0};
int gVerifyPubkeySet = 0;
int gCapMode = 0;
uint32_t gPermissions = 0xFFFFFFFF;
int gCustomPermissions = 0;

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define NewDir(path) (_mkdir(path) == 0)
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#define NewDir(path) (mkdir(path, 0777) == 0)
#endif

void VMRecordTraceStep(VMTask *task, uint8_t op, uint8_t *ip,
                       AKSValue *stacktop, FnProto *fn) {
  if (task->tracestepcount >= 256) {
    task->tracingmode = 0; // stop tracing if it gets too long
    return;
  }
  TraceStep *trace = (TraceStep *)task->recordedtrace;
  if (!trace) {
    trace = malloc(256 * sizeof(TraceStep));
    task->recordedtrace = trace;
  }
  TraceStep *step = &trace[task->tracestepcount++];
  step->op = op;
  step->ipoffset = (int)(ip - fn->chunk.code);
  step->jumpoffset = 0;
  step->guardoutcome = 0;
  step->pushival = 0;
  step->pushfval = 0;
  step->slot = 0;

  switch (op) {
  case OPPUSHINT: {
    int64_t val = 0;
    for (int k = 0; k < 8; k++) {
      val = (val << 8) | ip[1 + k];
    }
    step->pushival = val;
    break;
  }
  case OPPUSHFLOAT: {
    uint64_t bits = 0;
    for (int k = 0; k < 8; k++) {
      bits = (bits << 8) | ip[1 + k];
    }
    double dval;
    memcpy(&dval, &bits, 8);
    step->pushfval = dval;
    break;
  }
  case OPLOAD:
  case OPSTORE: {
    step->slot = (ip[1] << 8) | ip[2];
    break;
  }
  case OPJUMP: {
    int32_t offset =
        (int32_t)(((uint32_t)ip[1] << 24) | ((uint32_t)ip[2] << 16) |
                  ((uint32_t)ip[3] << 8) | (uint32_t)ip[4]);
    step->jumpoffset = offset;
    break;
  }
  case OPJUMPIFFALSE: {
    int32_t offset =
        (int32_t)(((uint32_t)ip[1] << 24) | ((uint32_t)ip[2] << 16) |
                  ((uint32_t)ip[3] << 8) | (uint32_t)ip[4]);
    step->jumpoffset = offset;
    int truthy = ValIsTruthy(stacktop[-1]);
    step->guardoutcome = !truthy; // if falsy jump taken, 0 if truthy
    break;
  }
  }
}

// native mutex wrappers
void *MutexNewNative(void) {
#ifdef _WIN32
  CRITICAL_SECTION *cs = malloc(sizeof(CRITICAL_SECTION));
  InitializeCriticalSection(cs);
  return cs;
#else
  pthread_mutex_t *m = malloc(sizeof(pthread_mutex_t));
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(m, &attr);
  pthread_mutexattr_destroy(&attr);
  return m;
#endif
}
void MutexFreeNative(void *m) {
  if (m) {
#ifdef _WIN32
    DeleteCriticalSection((CRITICAL_SECTION *)m);
#else
    pthread_mutex_destroy((pthread_mutex_t *)m);
#endif
    free(m);
  }
}
void MutexLockNative(void *m) {
  if (m) {
#ifdef _WIN32
    EnterCriticalSection((CRITICAL_SECTION *)m);
#else
    pthread_mutex_lock((pthread_mutex_t *)m);
#endif
  }
}
void MutexUnlockNative(void *m) {
  if (m) {
#ifdef _WIN32
    LeaveCriticalSection((CRITICAL_SECTION *)m);
#else
    pthread_mutex_unlock((pthread_mutex_t *)m);
#endif
  }
}

void *AllocStackArenaWithGuard(size_t size, size_t *allocated_size) {
#ifdef _WIN32
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  size_t page_size = si.dwPageSize;
  size = (size + page_size - 1) & ~(page_size - 1);

  char *base =
      (char *)VirtualAlloc(NULL, size + page_size, MEM_RESERVE, PAGE_NOACCESS);
  if (!base)
    return NULL;

  if (!VirtualAlloc(base, size, MEM_COMMIT, PAGE_READWRITE)) {
    VirtualFree(base, 0, MEM_RELEASE);
    return NULL;
  }

  char *guard_page = base + size;
  if (!VirtualAlloc(guard_page, page_size, MEM_COMMIT, PAGE_READWRITE)) {
    VirtualFree(base, 0, MEM_RELEASE);
    return NULL;
  }
  DWORD old_protect;
  if (!VirtualProtect(guard_page, page_size, PAGE_READWRITE | PAGE_GUARD,
                      &old_protect)) {
    VirtualFree(base, 0, MEM_RELEASE);
    return NULL;
  }

  *allocated_size = size;
  return base;
#else
  size_t page_size = sysconf(_SC_PAGESIZE);
  size = (size + page_size - 1) & ~(page_size - 1);

  char *base = mmap(NULL, size + page_size, PROT_NONE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (base == MAP_FAILED)
    return NULL;

  if (mprotect(base, size, PROT_READ | PROT_WRITE) != 0) {
    munmap(base, size + page_size);
    return NULL;
  }

  *allocated_size = size;
  return base;
#endif
}

VM *VMNew(void) {
  VM *vm = calloc(1, sizeof(VM));
  if (vm) {
    vm->panic_hook = ValNull();
    vm->permissions = gPermissions;
    vm->sandboxenabled = gSandboxEnabled;
    vm->capmode = gCapMode;
    vm->default_cap_enforced = gLockdownMode ? 1 : 0;
    vm->default_cap_mask = gLockdownMode ? (gCapAllowMask & 0x7Fu) : 0x7Fu;
    vm->inrestrictedeval = 0;
    vm->no_bounds_check = gNoBoundsCheck;
    vm->strict_ovf = gStrictOvf;
    vm->sanitize_address = gSanitizeAddress;
    vm->sanitize_thread = gSanitizeThread;
    AksSanInitVm(vm);
    uint64_t canary = 0;
    AksCryptoRandomBytes((uint8_t *)&canary, sizeof(canary));
    canary &= 0x00007FFFFFFFFFFFULL;
    if (canary == 0)
      canary = 0x13572468ACE1ULL;
    vm->stackcanary = canary;
    vm->instructionlimit = 10000000;
    vm->instructioncount = 0;
    vm->hot_loop_threshold = 50;
    vm->hot_func_threshold = 50;
    vm->flame_node_count = 0;
    vm->flame_profiling_enabled = 0;
    vm->flame_current_node = 0;
    vm->flame_output_path[0] = '\0';
    memset(vm->flame_nodes, 0, sizeof(vm->flame_nodes));

    vm->globalcount = 0;
    vm->fncount = 0;
    vm->strcount = 0;
    vm->isrepl = 0;
    vm->nexttaskid = 1;
    vm->registered_natives_count = 0;
    vm->fncallcounts_cap = 4096;
    vm->fncallcounts = calloc((size_t)vm->fncallcounts_cap, sizeof(int));
    vm->globallock = MutexNewNative();
    vm->shouldterminate = 0;
    memset(vm->globals, 0, sizeof(vm->globals));

    vm->timercount = 0;

#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
    vm->iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    vm->timerthread = CreateThread(NULL, 0, TimerThreadFunc, vm, 0, NULL);
#elif defined(__APPLE__)
    vm->kq = kqueue();
    vm->timerthread = CreateThread(NULL, 0, TimerThreadFunc, vm, 0, NULL);
#elif defined(__linux__)
#ifdef AKS_USE_IO_URING
    io_uring_queue_init(256, &vm->ring, 0);
#endif
    vm->epoll_fd = epoll_create1(0);
    vm->timerthread = CreateThread(NULL, 0, TimerThreadFunc, vm, 0, NULL);
#else
    vm->event_fd = -1;
    vm->timerthread = CreateThread(NULL, 0, TimerThreadFunc, vm, 0, NULL);
#endif

    // spawn worker threads
    SYSTEM_INFO sysinfo;
    GetSystemInfo(&sysinfo);
    vm->workercount = sysinfo.dwNumberOfProcessors;
    if (vm->workercount < 1)
      vm->workercount = 1;
    if (vm->workercount > 16)
      vm->workercount = 16;
    for (int i = 0; i < vm->workercount; i++) {
      vm->workers[i].id = i;
      vm->workers[i].lock = MutexNewNative();
      vm->workers[i].head = 0;
      vm->workers[i].tail = 0;
      WorkerContext *ctx = malloc(sizeof(WorkerContext));
      ctx->vm = vm;
      ctx->workerid = i;
      vm->workers[i].threadhandle =
          CreateThread(NULL, 16 * 1024 * 1024, WorkerThreadFunc, ctx, 0, NULL);
    }
  }
  return vm;
}

void VMFree(VM *vm) {
  if (!vm)
    return;
  if (vm->flame_profiling_enabled && vm->flame_output_path[0] != '\0') {
    VMGenerateFlamegraphSVG(vm, vm->flame_output_path);
  }
  if (vm->pgoprofile) {
    FILE *pf = fopen(vm->pgoprofile, "w");
    if (pf) {
      for (int i = 0; i < vm->fncount; i++) {
        if (vm->fns[i] && vm->fns[i]->chunk.loopcounters) {
          for (int offset = 0; offset < vm->fns[i]->chunk.count; offset++) {
            int c = vm->fns[i]->chunk.loopcounters[offset];
            if (c > 0) {
              fprintf(pf, "loop %d %d %d\n", i, offset, c);
            }
          }
        }
        if (i < vm->fncallcounts_cap && vm->fncallcounts[i] > 0) {
          fprintf(pf, "call %d %d\n", i, vm->fncallcounts[i]);
        }
      }
      fclose(pf);
    }
  }
  vm->shouldterminate = 1;
  if (vm->timerthread) {
    WaitForSingleObject((HANDLE)vm->timerthread, INFINITE);
    CloseHandle((HANDLE)vm->timerthread);
  }
  for (int i = 0; i < vm->workercount; i++) {
    if (vm->workers[i].threadhandle) {
      WaitForSingleObject((HANDLE)vm->workers[i].threadhandle, INFINITE);
      CloseHandle((HANDLE)vm->workers[i].threadhandle);
    }
    MutexFreeNative(vm->workers[i].lock);
  }

#ifdef _WIN32
  if (vm->iocp) {
    CloseHandle((HANDLE)vm->iocp);
  }
  WSACleanup();
#elif defined(__APPLE__)
  if (vm->kq >= 0) {
    close(vm->kq);
  }
#elif defined(__linux__)
#ifdef AKS_USE_IO_URING
  io_uring_queue_exit(&vm->ring);
#endif
  if (vm->epoll_fd >= 0) {
    close(vm->epoll_fd);
  }
#else
  if (vm->event_fd >= 0) {
    close(vm->event_fd);
  }
#endif

  MutexFreeNative(vm->globallock);
  ValFree(&vm->panic_hook);

  for (int i = 0; i < vm->globalcount; i++) {
    free(vm->globals[i].name);
    ValFree(&vm->globals[i].val);
  }
  for (int i = 0; i < vm->alltaskscount; i++) {
    TaskFree(vm->alltasks[i]);
  }
  for (int i = 0; i < vm->strcount; i++) {
    free(vm->strpool[i]);
  }
  free(vm->strpool);
  for (int i = 0; i < vm->fncount; i++) {
    if (vm->fns[i]) {
      free(vm->fns[i]->chunk.code);
      free(vm->fns[i]->chunk.lines);
      if (vm->fns[i]->chunk.globalcache)
        free(vm->fns[i]->chunk.globalcache);
      if (vm->fns[i]->chunk.fieldcache)
        free(vm->fns[i]->chunk.fieldcache);
      if (vm->fns[i]->chunk.loopcounters)
        free(vm->fns[i]->chunk.loopcounters);
      if (vm->fns[i]->chunk.executed)
        free(vm->fns[i]->chunk.executed);
      VMFreeRegIfNotNull(vm->fns[i]);
      free(vm->fns[i]->locals);
      free(vm->fns[i]->autopar_plan);
      free(vm->fns[i]);
    }
  }
  free(vm->fns);
  free(vm->timers);
  for (int i = 0; i < vm->jitloopcount; i++) {
    if (vm->jitloops[i].libhandle) {
#ifdef _WIN32
      FreeLibrary((HMODULE)vm->jitloops[i].libhandle);
      char dllfile[128];
      snprintf(dllfile, sizeof(dllfile), "jitloop%d%d.dll",
               vm->jitloops[i].fnid, vm->jitloops[i].targetoffset);
      DeleteFileA(dllfile);
      snprintf(dllfile, sizeof(dllfile), "jittrace%d%d.dll",
               vm->jitloops[i].fnid, vm->jitloops[i].targetoffset);
      DeleteFileA(dllfile);
#else
      dlclose(vm->jitloops[i].libhandle);
      char sofile[128];
      snprintf(sofile, sizeof(sofile), "jitloop%d%d.so", vm->jitloops[i].fnid,
               vm->jitloops[i].targetoffset);
      remove(sofile);
      snprintf(sofile, sizeof(sofile), "jittrace%d%d.so", vm->jitloops[i].fnid,
               vm->jitloops[i].targetoffset);
      remove(sofile);
#endif
    }
  }
  for (int i = 0; i < vm->registered_natives_count; i++) {
    free(vm->registered_natives[i].name);
  }
  for (int i = 0; i < vm->structcount; i++) {
    for (int f = 0; f < vm->structs[i].fc; f++) {
      free(vm->structs[i].fnames[f]);
      free(vm->structs[i].ftypes[f]);
    }
    free(vm->structs[i].fnames);
    free(vm->structs[i].ftypes);
  }
  free(vm->structs);
  free(vm->alltasks);
  free(vm->jitloops);
  free(vm->fncallcounts);
  free(vm->registered_natives);
  int nested = vm->is_nested_subvm;
  if (!nested) {
    FreeHuffmanTree(huff_tree_root);
    huff_tree_root = NULL;
    AksCollectCycles();
    AksFreeWeakRegistry();
    AksCloseAllFileHandles();
  }
  AksSanFreeVm(vm);
  free(vm);
  if (!nested) {
    if (gActiveStrs != 0 || gactivearrs != 0 || gactivestructs != 0) {
      fprintf(stderr,
              "\n[AKS ALLOC TRACKER ERROR] Active allocations remaining:\n");
      fprintf(stderr, "  Strings: %lld, Arrays: %lld, Structs: %lld\n",
              (long long)gActiveStrs, (long long)gactivearrs,
              (long long)gactivestructs);
    } else {
      printf("Memory diagnostics: all runtime references clean. 0 leaks.\n");
    }
  }
}

static inline uint16_t VMFindTypeMethod_local(VM *vm, const char *typename,
                                              const char *methodname) {
  return VMFindTypeMethod(vm, typename, methodname);
}

// stdlib helpers for system, string, array, and json

#include <sys/stat.h>
int FileExists(const char *path) {
  struct stat buffer;
  return (stat(path, &buffer) == 0);
}

int SetEnvironmentVar(const char *name, const char *val) {
#ifdef _WIN32
  return _putenv_s(name, val) == 0;
#else
  return setenv(name, val, 1) == 0;
#endif
}

void VMUnEscapeStrInplace(char *s) {
  char *src = s;
  char *dst = s;
  while (*src) {
    if (*src == '\\') {
      src++;
      if (*src == 'n') {
        *dst++ = '\n';
        src++;
      } else if (*src == 't') {
        *dst++ = '\t';
        src++;
      } else if (*src == 'r') {
        *dst++ = '\r';
        src++;
      } else if (*src == 'b') {
        *dst++ = '\b';
        src++;
      } else if (*src == 'f') {
        *dst++ = '\f';
        src++;
      } else if (*src == '"') {
        *dst++ = '"';
        src++;
      } else if (*src == '\\') {
        *dst++ = '\\';
        src++;
      } else if (*src == '/') {
        *dst++ = '/';
        src++;
      } else {
        *dst++ = '\\';
      } // keep backslash if not escape
    } else {
      *dst++ = *src++;
    }
  }
  *dst = '\0';
}

int64_t MathGcd(int64_t a, int64_t b) {
  a = a < 0 ? -a : a;
  b = b < 0 ? -b : b;
  while (b != 0) {
    int64_t t = b;
    b = a % b;
    a = t;
  }
  return a;
}

int64_t MathLcm(int64_t a, int64_t b) {
  if (a == 0 || b == 0)
    return 0;
  a = a < 0 ? -a : a;
  b = b < 0 ? -b : b;
  return (a / MathGcd(a, b)) * b;
}

int MathIsPrime(int64_t n) {
  if (n <= 1)
    return 0;
  if (n <= 3)
    return 1;
  if (n % 2 == 0 || n % 3 == 0)
    return 0;
  for (int64_t i = 5; i * i <= n; i += 6) {
    if (n % i == 0 || n % (i + 2) == 0)
      return 0;
  }
  return 1;
}

double MathFact(double n) {
  if (n < 0.0)
    return 0.0;
  double res = 1.0;
  int64_t lim = (int64_t)n;
  for (int64_t i = 2; i <= lim; i++) {
    res *= i;
  }
  return res;
}

double MathNpr(double n, double r) {
  if (n < 0 || r < 0 || n < r)
    return 0.0;
  double res = 1.0;
  int64_t Ln = (int64_t)n;
  int64_t lr = (int64_t)r;
  for (int64_t i = Ln - lr + 1; i <= Ln; i++) {
    res *= i;
  }
  return res;
}

double MathNcr(double n, double r) {
  if (n < 0 || r < 0 || n < r)
    return 0.0;
  int64_t Ln = (int64_t)n;
  int64_t lr = (int64_t)r;
  if (lr > Ln - lr)
    lr = Ln - lr;
  double res = 1.0;
  for (int64_t i = 1; i <= lr; i++) {
    res *= (double)(Ln - lr + i) / i;
  }
  return round(res);
}

#define ROTRIGHT(a, b) (((a) >> (b)) | ((a) << (32 - (b))))
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROTRIGHT(x, 2) ^ ROTRIGHT(x, 13) ^ ROTRIGHT(x, 22))
#define EP1(x) (ROTRIGHT(x, 6) ^ ROTRIGHT(x, 11) ^ ROTRIGHT(x, 25))
#define SIG0(x) (ROTRIGHT(x, 7) ^ ROTRIGHT(x, 18) ^ ((x) >> 3))
#define SIG1(x) (ROTRIGHT(x, 17) ^ ROTRIGHT(x, 19) ^ ((x) >> 10))

static const uint32_t sha256k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

/* AKSSHA256CTX declared in vm_stdlib.h */

static void Sha256Transform(AKSSHA256CTX *ctx, const uint8_t *data) {
  uint32_t a, b, c, d, e, f, g, h, i, j, t1, t2, m[64];
  for (i = 0, j = 0; i < 16; ++i, j += 4)
    m[i] = (data[j] << 24) | (data[j + 1] << 16) | (data[j + 2] << 8) |
           (data[j + 3]);
  for (; i < 64; ++i)
    m[i] = SIG1(m[i - 2]) + m[i - 7] + SIG0(m[i - 15]) + m[i - 16];
  a = ctx->state[0];
  b = ctx->state[1];
  c = ctx->state[2];
  d = ctx->state[3];
  e = ctx->state[4];
  f = ctx->state[5];
  g = ctx->state[6];
  h = ctx->state[7];
  for (i = 0; i < 64; ++i) {
    t1 = h + EP1(e) + CH(e, f, g) + sha256k[i] + m[i];
    t2 = EP0(a) + MAJ(a, b, c);
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  ctx->state[0] += a;
  ctx->state[1] += b;
  ctx->state[2] += c;
  ctx->state[3] += d;
  ctx->state[4] += e;
  ctx->state[5] += f;
  ctx->state[6] += g;
  ctx->state[7] += h;
}

void Sha256Init(AKSSHA256CTX *ctx) {
  ctx->datalen = 0;
  ctx->bitlen = 0;
  ctx->state[0] = 0x6a09e667;
  ctx->state[1] = 0xbb67ae85;
  ctx->state[2] = 0x3c6ef372;
  ctx->state[3] = 0xa54ff53a;
  ctx->state[4] = 0x510e527f;
  ctx->state[5] = 0x9b05688c;
  ctx->state[6] = 0x1f83d9ab;
  ctx->state[7] = 0x5be0cd19;
}

void Sha256Update(AKSSHA256CTX *ctx, const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    ctx->data[ctx->datalen] = data[i];
    ctx->datalen++;
    if (ctx->datalen == 64) {
      Sha256Transform(ctx, ctx->data);
      ctx->bitlen += 512;
      ctx->datalen = 0;
    }
  }
}

void Sha256Final(AKSSHA256CTX *ctx, uint8_t *hash) {
  uint32_t i = ctx->datalen;
  if (ctx->datalen < 56) {
    ctx->data[i++] = 0x80;
    while (i < 56)
      ctx->data[i++] = 0x00;
  } else {
    ctx->data[i++] = 0x80;
    while (i < 64)
      ctx->data[i++] = 0x00;
    Sha256Transform(ctx, ctx->data);
    memset(ctx->data, 0, 56);
  }
  ctx->bitlen += ctx->datalen * 8;
  ctx->data[63] = (uint8_t)(ctx->bitlen);
  ctx->data[62] = (uint8_t)(ctx->bitlen >> 8);
  ctx->data[61] = (uint8_t)(ctx->bitlen >> 16);
  ctx->data[60] = (uint8_t)(ctx->bitlen >> 24);
  ctx->data[59] = (uint8_t)(ctx->bitlen >> 32);
  ctx->data[58] = (uint8_t)(ctx->bitlen >> 40);
  ctx->data[57] = (uint8_t)(ctx->bitlen >> 48);
  ctx->data[56] = (uint8_t)(ctx->bitlen >> 56);
  Sha256Transform(ctx, ctx->data);
  for (i = 0; i < 4; ++i) {
    hash[i] = (ctx->state[0] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 4] = (ctx->state[1] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 8] = (ctx->state[2] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 12] = (ctx->state[3] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 16] = (ctx->state[4] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 20] = (ctx->state[5] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 24] = (ctx->state[6] >> (24 - i * 8)) & 0x000000ff;
    hash[i + 28] = (ctx->state[7] >> (24 - i * 8)) & 0x000000ff;
  }
}

#undef ROTRIGHT
#undef CH
#undef MAJ
#undef EP0
#undef EP1
#undef SIG0
#undef SIG1

/* AKSMD5CTX declared in vm_stdlib.h */

#define S11 7
#define S12 12
#define S13 17
#define S14 22
#define S21 5
#define S22 9
#define S23 14
#define S24 20
#define S31 4
#define S32 11
#define S33 16
#define S34 23
#define S41 6
#define S42 10
#define S43 15
#define S44 21

static uint8_t PADDING[64] = {
    0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0,    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0,    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

#define F(x, y, z) (((x) & (y)) | ((~x) & (z)))
#define G(x, y, z) (((x) & (z)) | ((y) & (~z)))
#define H(x, y, z) ((x) ^ (y) ^ (z))
#define I(x, y, z) ((y) ^ ((x) | (~z)))

#define ROTATELEFT(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

#define FF(a, b, c, d, x, s, ac)                                               \
  {                                                                            \
    (a) += F((b), (c), (d)) + (x) + (uint32_t)(ac);                            \
    (a) = ROTATELEFT((a), (s));                                                \
    (a) += (b);                                                                \
  }
#define GG(a, b, c, d, x, s, ac)                                               \
  {                                                                            \
    (a) += G((b), (c), (d)) + (x) + (uint32_t)(ac);                            \
    (a) = ROTATELEFT((a), (s));                                                \
    (a) += (b);                                                                \
  }
#define HH(a, b, c, d, x, s, ac)                                               \
  {                                                                            \
    (a) += H((b), (c), (d)) + (x) + (uint32_t)(ac);                            \
    (a) = ROTATELEFT((a), (s));                                                \
    (a) += (b);                                                                \
  }
#define II(a, b, c, d, x, s, ac)                                               \
  {                                                                            \
    (a) += I((b), (c), (d)) + (x) + (uint32_t)(ac);                            \
    (a) = ROTATELEFT((a), (s));                                                \
    (a) += (b);                                                                \
  }

static void MD5Encode(uint8_t *output, const uint32_t *input, size_t len) {
  size_t i, j;
  for (i = 0, j = 0; j < len; i++, j += 4) {
    output[j] = (uint8_t)(input[i] & 0xff);
    output[j + 1] = (uint8_t)((input[i] >> 8) & 0xff);
    output[j + 2] = (uint8_t)((input[i] >> 16) & 0xff);
    output[j + 3] = (uint8_t)((input[i] >> 24) & 0xff);
  }
}

static void MD5Decode(uint32_t *output, const uint8_t *input, size_t len) {
  size_t i, j;
  for (i = 0, j = 0; j < len; i++, j += 4)
    output[i] = ((uint32_t)input[j]) | (((uint32_t)input[j + 1]) << 8) |
                (((uint32_t)input[j + 2]) << 16) |
                (((uint32_t)input[j + 3]) << 24);
}

static void MD5Transform(uint32_t state[4], const uint8_t block[64]) {
  uint32_t a = state[0], b = state[1], c = state[2], d = state[3], x[16];
  MD5Decode(x, block, 64);
  /* Round 1 */
  FF(a, b, c, d, x[0], S11, 0xd76aa478);
  FF(d, a, b, c, x[1], S12, 0xe8c7b756);
  FF(c, d, a, b, x[2], S13, 0x242070db);
  FF(b, c, d, a, x[3], S14, 0xc1bdceee);
  FF(a, b, c, d, x[4], S11, 0xf57c0faf);
  FF(d, a, b, c, x[5], S12, 0x4787c62a);
  FF(c, d, a, b, x[6], S13, 0xa8304613);
  FF(b, c, d, a, x[7], S14, 0xfd469501);
  FF(a, b, c, d, x[8], S11, 0x698098d8);
  FF(d, a, b, c, x[9], S12, 0x8b44f7af);
  FF(c, d, a, b, x[10], S13, 0xffff5bb1);
  FF(b, c, d, a, x[11], S14, 0x895cd7be);
  FF(a, b, c, d, x[12], S11, 0x6b901122);
  FF(d, a, b, c, x[13], S12, 0xfd987193);
  FF(c, d, a, b, x[14], S13, 0xa679438e);
  FF(b, c, d, a, x[15], S14, 0x49b40821);
  /* Round 2 */
  GG(a, b, c, d, x[1], S21, 0xf61e2562);
  GG(d, a, b, c, x[6], S22, 0xc040b340);
  GG(c, d, a, b, x[11], S23, 0x265e5a51);
  GG(b, c, d, a, x[0], S24, 0xe9b6c7aa);
  GG(a, b, c, d, x[5], S21, 0xd62f105d);
  GG(d, a, b, c, x[10], S22, 0x2441453);
  GG(c, d, a, b, x[15], S23, 0xd8a1e681);
  GG(b, c, d, a, x[4], S24, 0xe7d3fbc8);
  GG(a, b, c, d, x[9], S21, 0x21e1cde6);
  GG(d, a, b, c, x[14], S22, 0xc33707d6);
  GG(c, d, a, b, x[3], S23, 0xf4d50d87);
  GG(b, c, d, a, x[8], S24, 0x455a14ed);
  GG(a, b, c, d, x[13], S21, 0xa9e3e905);
  GG(d, a, b, c, x[2], S22, 0xfcefa3f8);
  GG(c, d, a, b, x[7], S23, 0x676f02d9);
  GG(b, c, d, a, x[12], S24, 0x8d2a4c8a);
  /* Round 3 */
  HH(a, b, c, d, x[5], S31, 0xfffa3942);
  HH(d, a, b, c, x[8], S32, 0x8771f681);
  HH(c, d, a, b, x[11], S33, 0x6d9d6122);
  HH(b, c, d, a, x[14], S34, 0xfde5380c);
  HH(a, b, c, d, x[1], S31, 0xa4beea44);
  HH(d, a, b, c, x[4], S32, 0x4bdecfa9);
  HH(c, d, a, b, x[7], S33, 0xf6bb4b60);
  HH(b, c, d, a, x[10], S34, 0xbebfbc70);
  HH(a, b, c, d, x[13], S31, 0x289b7ec6);
  HH(d, a, b, c, x[0], S32, 0xeaa127fa);
  HH(c, d, a, b, x[3], S33, 0xd4ef3085);
  HH(b, c, d, a, x[6], S34, 0x4881d05);
  HH(a, b, c, d, x[9], S31, 0xd9d4d039);
  HH(d, a, b, c, x[12], S32, 0xe6db99e5);
  HH(c, d, a, b, x[15], S33, 0x1fa27cf8);
  HH(b, c, d, a, x[2], S34, 0xc4ac5665);
  /* Round 4 */
  II(a, b, c, d, x[0], S41, 0xf4292244);
  II(d, a, b, c, x[7], S42, 0x432aff97);
  II(c, d, a, b, x[14], S43, 0xab9423a7);
  II(b, c, d, a, x[5], S44, 0xfc93a039);
  II(a, b, c, d, x[12], S41, 0x655b59c3);
  II(d, a, b, c, x[3], S42, 0x8f0ccc92);
  II(c, d, a, b, x[10], S43, 0xffeff47d);
  II(b, c, d, a, x[1], S44, 0x85845dd1);
  II(a, b, c, d, x[8], S41, 0x6fa87e4f);
  II(d, a, b, c, x[15], S42, 0xfe2ce6e0);
  II(c, d, a, b, x[6], S43, 0xa3014314);
  II(b, c, d, a, x[13], S44, 0x4e0811a1);
  II(a, b, c, d, x[4], S41, 0xf7537e82);
  II(d, a, b, c, x[11], S42, 0xbd3af235);
  II(c, d, a, b, x[2], S43, 0x2ad7d2bb);
  II(b, c, d, a, x[9], S44, 0xeb86d391);

  state[0] += a;
  state[1] += b;
  state[2] += c;
  state[3] += d;
  memset((void *)x, 0, sizeof(x));
}

void MD5Init(AKSMD5CTX *ctx) {
  ctx->count[0] = ctx->count[1] = 0;
  ctx->state[0] = 0x67452301;
  ctx->state[1] = 0xefcdab89;
  ctx->state[2] = 0x98badcfe;
  ctx->state[3] = 0x10325476;
}

void MD5Update(AKSMD5CTX *ctx, const uint8_t *input, size_t inputLen) {
  size_t i, index, partLen;
  index = (size_t)((ctx->count[0] >> 3) & 0x3F);
  if ((ctx->count[0] += ((uint32_t)inputLen << 3)) < ((uint32_t)inputLen << 3))
    ctx->count[1]++;
  ctx->count[1] += ((uint32_t)inputLen >> 29);
  partLen = 64 - index;
  if (inputLen >= partLen) {
    memcpy((void *)&ctx->buffer[index], (const void *)input, partLen);
    MD5Transform(ctx->state, ctx->buffer);
    for (i = partLen; i + 63 < inputLen; i += 64)
      MD5Transform(ctx->state, &input[i]);
    index = 0;
  } else {
    i = 0;
  }
  memcpy((void *)&ctx->buffer[index], (const void *)&input[i], inputLen - i);
}

void MD5Final(AKSMD5CTX *ctx, uint8_t digest[16]) {
  uint8_t bits[8];
  size_t index, padLen;
  MD5Encode(bits, ctx->count, 8);
  index = (size_t)((ctx->count[0] >> 3) & 0x3f);
  padLen = (index < 56) ? (56 - index) : (120 - index);
  MD5Update(ctx, PADDING, padLen);
  MD5Update(ctx, bits, 8);
  MD5Encode(digest, ctx->state, 16);
  memset((void *)ctx, 0, sizeof(*ctx));
}

#undef S11
#undef S12
#undef S13
#undef S14
#undef S21
#undef S22
#undef S23
#undef S24
#undef S31
#undef S32
#undef S33
#undef S34
#undef S41
#undef S42
#undef S43
#undef S44
#undef F
#undef G
#undef H
#undef I
#undef ROTATELEFT
#undef FF
#undef GG
#undef HH
#undef II

static const char b64table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char *Base64EncodeStr(const uint8_t *src, size_t len) {
  size_t outlen = 4 * ((len + 2) / 3);
  char *out = malloc(outlen + 1);
  if (!out)
    return NULL;
  size_t i, j;
  for (i = 0, j = 0; i < len;) {
    uint32_t octeta = i < len ? src[i++] : 0;
    uint32_t octetb = i < len ? src[i++] : 0;
    uint32_t octetc = i < len ? src[i++] : 0;
    uint32_t triple = (octeta << 16) + (octetb << 8) + octetc;
    out[j++] = b64table[(triple >> 18) & 0x3F];
    out[j++] = b64table[(triple >> 12) & 0x3F];
    out[j++] = b64table[(triple >> 6) & 0x3F];
    out[j++] = b64table[triple & 0x3F];
  }
  size_t mod = len % 3;
  if (mod == 1) {
    out[outlen - 1] = '=';
    out[outlen - 2] = '=';
  } else if (mod == 2) {
    out[outlen - 1] = '=';
  }
  out[outlen] = '\0';
  return out;
}

uint8_t *Base64DecodeStr(const char *src, size_t *outlen) {
  size_t len = strlen(src);
  if (len % 4 != 0)
    return NULL;
  size_t plen = len;
  if (len > 0 && src[len - 1] == '=')
    plen--;
  if (len > 1 && src[len - 2] == '=')
    plen--;
  size_t reslen = (plen * 3) / 4;
  uint8_t *out = malloc(reslen + 1);
  if (!out)
    return NULL;

  static char revtable[256];
  static int initialized = 0;
  if (!initialized) {
    memset(revtable, 0, 256);
    for (int i = 0; i < 64; i++)
      revtable[(unsigned char)b64table[i]] = i;
    initialized = 1;
  }

  size_t i, j;
  for (i = 0, j = 0; i < len;) {
    uint32_t sexa = src[i] == '=' ? 0 : revtable[(unsigned char)src[i]];
    i++;
    uint32_t sexb = src[i] == '=' ? 0 : revtable[(unsigned char)src[i]];
    i++;
    uint32_t sexc = src[i] == '=' ? 0 : revtable[(unsigned char)src[i]];
    i++;
    uint32_t sexd = src[i] == '=' ? 0 : revtable[(unsigned char)src[i]];
    i++;
    uint32_t triple = (sexa << 18) + (sexb << 12) + (sexc << 6) + sexd;
    if (j < reslen)
      out[j++] = (triple >> 16) & 0xFF;
    if (j < reslen)
      out[j++] = (triple >> 8) & 0xFF;
    if (j < reslen)
      out[j++] = triple & 0xFF;
  }
  out[reslen] = '\0';
  *outlen = reslen;
  return out;
}

char *UrlEncodeStr(const char *str) {
  if (!str)
    return strdup("");
  size_t len = strlen(str);
  if (len > ((size_t)-1 - 1) / 3)
    return strdup("");
  size_t cap = len * 3 + 1;
  char *buf = malloc(cap);
  if (!buf)
    return strdup("");
  char *dst = buf;
  for (size_t i = 0; i < len; i++) {
    char c = str[i];
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      *dst++ = c;
    } else {
      snprintf(dst, 4, "%%%02X", (unsigned char)c);
      dst += 3;
    }
  }
  *dst = '\0';
  return buf;
}

char *UrlDecodeStr(const char *str) {
  if (!str)
    return strdup("");
  size_t len = strlen(str);
  char *buf = malloc(len + 1);
  if (!buf)
    return strdup("");
  char *dst = buf;
  for (size_t i = 0; i < len; i++) {
    if (str[i] == '%' && i + 2 < len) {
      char hex[3] = {str[i + 1], str[i + 2], '\0'};
      *dst++ = (char)strtol(hex, NULL, 16);
      i += 2;
    } else if (str[i] == '+') {
      *dst++ = ' ';
    } else {
      *dst++ = str[i];
    }
  }
  *dst = '\0';
  return buf;
}

#ifdef _WIN32
#include <direct.h>
#define GetCurrentDir(buf, size) _getcwd(buf, size)
#else
#include <unistd.h>
#define GetCurrentDir(buf, size) getcwd(buf, size)
#endif

char *GetCwdStr(void) {
  char buf[1024];
  if (GetCurrentDir(buf, sizeof(buf))) {
    return strdup(buf);
  }
  return strdup("");
}

int CompareAKSVals(const void *a, const void *b) {
  AKSValue va = *(const AKSValue *)a;
  AKSValue vb = *(const AKSValue *)b;
  ValType ta = ValKind(va);
  ValType tb = ValKind(vb);
  if ((ta == VALINT || ta == VALFLOAT) && (tb == VALINT || tb == VALFLOAT)) {
    double da = (ta == VALINT) ? (double)ValToInt(va) : ValToFloat(va);
    double db = (tb == VALINT) ? (double)ValToInt(vb) : ValToFloat(vb);
    return (da > db) - (da < db);
  }
  if (ta != tb) {
    return (int)ta - (int)tb;
  }
  if (ta == VALINT) {
    return (ValToInt(va) > ValToInt(vb)) - (ValToInt(va) < ValToInt(vb));
  }
  if (ta == VALFLOAT) {
    return (ValToFloat(va) > ValToFloat(vb)) -
           (ValToFloat(va) < ValToFloat(vb));
  }
  if (ta == VALSTR) {
    return strcmp(ValToStrPtr(va)->data, ValToStrPtr(vb)->data);
  }
  if (ta == VALBOOL) {
    return ValToBool(va) - ValToBool(vb);
  }
  return 0;
}

int IsPathSafe(VM *vm, const char *path) {
  if (!vm->sandboxenabled)
    return 1;
  if (!path)
    return 0;
  if (strstr(path, ".."))
    return 0;
  if (path[0] == '/' || path[0] == '\\')
    return 0;
  if (isalpha((unsigned char)path[0]) && path[1] == ':')
    return 0;
  return 1;
}

int ValidateCap(VM *vm, AKSValue cap, const char *expectedres,
                const char *expectedperm, const char *path) {
  if (ValKind(cap) == VALNULL) {
    return !vm->capmode;
  }
  if (ValKind(cap) != VALSTRUCT || !ValToObj(cap) ||
      strcmp(ValToObj(cap)->typename, "Capability") != 0) {
    return 0;
  }
  AKSValue resval = ValNull();
  AKSValue permval = ValNull();
  AKSValue pathval = ValNull();
  for (int i = 0; i < ValToObj(cap)->fieldcount; i++) {
    if (strcmp(ValToObj(cap)->fieldnames[i], "resource") == 0)
      resval = ValToObj(cap)->fieldvals[i];
    else if (strcmp(ValToObj(cap)->fieldnames[i], "permission") == 0)
      permval = ValToObj(cap)->fieldvals[i];
    else if (strcmp(ValToObj(cap)->fieldnames[i], "path") == 0)
      pathval = ValToObj(cap)->fieldvals[i];
  }
  if (ValKind(resval) != VALSTR || ValKind(permval) != VALSTR) {
    return 0;
  }
  if (strcmp(ValToStrPtr(resval)->data, expectedres) != 0) {
    return 0;
  }
  if (strcmp(ValToStrPtr(permval)->data, expectedperm) != 0) {
    return 0;
  }
  if (path && ValKind(pathval) == VALSTR &&
      strlen(ValToStrPtr(pathval)->data) > 0) {
    if (strncmp(path, ValToStrPtr(pathval)->data,
                strlen(ValToStrPtr(pathval)->data)) != 0) {
      return 0;
    }
  }
  return 1;
}

AKSValue StdlibPop(AKSValue **stacktopptr) {
  (*stacktopptr)--;
  AKSValue val = **stacktopptr;
  **stacktopptr = ValNull();
  return val;
}

void TaskCancel(VM *vm, VMTask *t) {
  MutexLockNative(vm->globallock);
  t->cancelled = 1;
  t->was_cancelled = 1;
  if (t->state == 2) { // Blocked
    for (int i = 0; i < vm->timercount; i++) {
      if (vm->timers[i].task == t) {
        vm->timers[i].active = 0;
      }
    }
    if (t->blockedontype == 1) { // Channel
      VMChannel *c = (VMChannel *)t->blockedon;
      if (c) {
        MutexLockNative(c->lock);
        for (int i = 0; i < c->readercount; i++) {
          if (c->blockedreaders[i] == t) {
            for (int j = i; j < c->readercount - 1; j++) {
              c->blockedreaders[j] = c->blockedreaders[j + 1];
            }
            c->readercount--;
            break;
          }
        }
        for (int i = 0; i < c->writercount; i++) {
          if (c->blockedwriters[i] == t) {
            for (int j = i; j < c->writercount - 1; j++) {
              c->blockedwriters[j] = c->blockedwriters[j + 1];
            }
            c->writercount--;
            break;
          }
        }
        MutexUnlockNative(c->lock);
      }
    } else if (t->blockedontype == 2) { // Mutex
      VMMutex *m = (VMMutex *)t->blockedon;
      if (m) {
        MutexLockNative(m->lock);
        for (int i = 0; i < m->blockedcount; i++) {
          if (m->blockedtasks[i] == t) {
            for (int j = i; j < m->blockedcount - 1; j++) {
              m->blockedtasks[j] = m->blockedtasks[j + 1];
            }
            m->blockedcount--;
            break;
          }
        }
        MutexUnlockNative(m->lock);
      }
    } else if (t->blockedontype == 3) { // Semaphore
      VMSemaphore *s = (VMSemaphore *)t->blockedon;
      if (s) {
        MutexLockNative(s->lock);
        for (int i = 0; i < s->blockedcount; i++) {
          if (s->blockedtasks[i] == t) {
            for (int j = i; j < s->blockedcount - 1; j++) {
              s->blockedtasks[j] = s->blockedtasks[j + 1];
            }
            s->blockedcount--;
            break;
          }
        }
        MutexUnlockNative(s->lock);
      }
    } else if (t->blockedontype == 4) { // Task await
      VMTask *target = (VMTask *)t->blockedon;
      if (target) {
        for (int i = 0; i < target->awaitercount; i++) {
          if (target->awaiters[i] == t) {
            for (int j = i; j < target->awaitercount - 1; j++) {
              target->awaiters[j] = target->awaiters[j + 1];
            }
            target->awaitercount--;
            break;
          }
        }
      }
    } else if (t->blockedontype == 5) { // Select
      t->is_in_select = 0;
      for (int k = 0; k < t->select_op_count; k++) {
        VMChannel *c = t->select_ops[k].chan;
        if (c) {
          MutexLockNative(c->lock);
          for (int i = 0; i < c->readercount; i++) {
            if (c->blockedreaders[i] == t) {
              for (int j = i; j < c->readercount - 1; j++) {
                c->blockedreaders[j] = c->blockedreaders[j + 1];
              }
              c->readercount--;
              break;
            }
          }
          for (int i = 0; i < c->writercount; i++) {
            if (c->blockedwriters[i] == t) {
              for (int j = i; j < c->writercount - 1; j++) {
                c->blockedwriters[j] = c->blockedwriters[j + 1];
              }
              c->writercount--;
              break;
            }
          }
          MutexUnlockNative(c->lock);
        }
      }
    }

    t->state = 0; // Ready
    int targetworker = rand() % vm->workercount;
    WorkerPushTail(&vm->workers[targetworker], t);
  }
  MutexUnlockNative(vm->globallock);
}

static const uint32_t huff_codes[257] = {
    0x3fffffc,  0x7fffffe,  0x7ffffff,  0xffffff8,  0xffffff9,  0xffffffa,
    0xffffffb,  0xffffffc,  0xffffffd,  0xffffffe,  0x7fffffc,  0xffffff0,
    0xffffff1,  0xffffff2,  0xffffff3,  0xffffff4,  0xffffff5,  0xffffff6,
    0xffffff7,  0x1ffffff0, 0x1ffffff1, 0x1ffffff2, 0x1ffffff3, 0x1ffffff4,
    0x1ffffff5, 0x1ffffff6, 0x1ffffff7, 0x1ffffff8, 0x1ffffff9, 0x1ffffffa,
    0x1ffffffb, 0x1ffffffc, 0x14,       0x3ffd,     0x3ffe,     0x7fffc,
    0x7fffd,    0xffe,      0x3fffe,    0x7fffe,    0x1fffc,    0x1fffd,
    0x3fffa,    0x7fff4,    0x3fffb,    0x15,       0x18,       0x19,
    0x1a,       0x1b,       0x1c,       0x1d,       0x1e,       0x1f,
    0x20,       0x21,       0x22,       0x23,       0x16,       0x3fffc,
    0x7fff5,    0x7fff6,    0x7fff7,    0x7fff8,    0x7fff9,    0x7fff0,
    0x7fff1,    0x7fff2,    0x7fff3,    0x3fff0,    0x3fff1,    0x3fff2,
    0x3fff3,    0x3fff4,    0x3fff5,    0x3fff6,    0x3fff7,    0x3fff8,
    0x3fff9,    0x3fff0,    0x7fffa,    0x7fffb,    0x7fffc,    0x7fffd,
    0x7fffe,    0x7ffff0,   0x7ffff1,   0x7ffff2,   0x7ffff3,   0x7ffff4,
    0x7ffff5,   0x7ffffa,   0x1fffe,    0x7ffffb,   0x7ffffc,   0x17,
    0x7ffffd,   0x0,        0x1,        0x2,        0x3,        0x4,
    0x5,        0x6,        0x7,        0x8,        0x9,        0xa,
    0xb,        0xc,        0xd,        0xe,        0xf,        0x10,
    0x11,       0x12,       0x13,       0x1fffa,    0x1fffb,    0x3fff6,
    0x3fff7,    0x3fff8,    0x7fffe,    0x7ffff6,   0x7ffff7,   0x7ffff8,
    0x7ffff9,   0xffffff10, 0xffffff11, 0xffffff12, 0xffffff13, 0xffffff14,
    0xffffff15, 0xffffff16, 0xffffff17, 0xffffff18, 0xffffff19, 0xffffff1a,
    0xffffff1b, 0xffffff1c, 0xffffff1d, 0xffffff1e, 0xffffff1f, 0xffffff20,
    0xffffff21, 0xffffff22, 0xffffff23, 0xffffff24, 0xffffff25, 0xffffff26,
    0xffffff27, 0xffffff28, 0xffffff29, 0xffffff2a, 0xffffff2b, 0xffffff2c,
    0xffffff2d, 0xffffff2e, 0xffffff2f, 0x3ffffff0, 0x3ffffff1, 0x3ffffff2,
    0x3ffffff3, 0x3ffffff4, 0x3ffffff5, 0x3ffffff6, 0x3ffffff7, 0x3ffffff8,
    0x3ffffff9, 0x3ffffffa, 0x3ffffffb, 0x3ffffffc, 0x3ffffffd, 0x3ffffffe,
    0x7ffffff0, 0x7ffffff1, 0x7ffffff2, 0x7ffffff3, 0x7ffffff4, 0x7ffffff5,
    0x7ffffff6, 0x7ffffff7, 0x7ffffff8, 0x7ffffff9, 0x7ffffffa, 0x7ffffffb,
    0x7ffffffc, 0x7ffffffd, 0x7ffffffe, 0xffffffa0, 0xffffffa1, 0xffffffa2,
    0xffffffa3, 0xffffffa4, 0xffffffa5, 0xffffffa6, 0xffffffa7, 0xffffffa8,
    0xffffffa9, 0xffffffaa, 0xffffffab, 0xffffffac, 0xffffffad, 0xffffffae,
    0xffffffaf, 0xffffffb0, 0xffffffb1, 0xffffffb2, 0xffffffb3, 0xffffffb4,
    0xffffffb5, 0xffffffb6, 0xffffffb7, 0xffffffb8, 0xffffffb9, 0xffffffba,
    0xffffffbb, 0xffffffbc, 0xffffffbd, 0xffffffbe, 0xffffffbf, 0xffffffc0,
    0xffffffc1, 0xffffffc2, 0xffffffc3, 0xffffffc4, 0xffffffc5, 0xffffffc6,
    0xffffffc7, 0xffffffc8, 0xffffffc9, 0xffffffca, 0xffffffcb, 0xffffffcc,
    0xffffffcd, 0xffffffce, 0xffffffcf, 0xffffffd0, 0xffffffd1, 0xffffffd2,
    0xffffffd3, 0xffffffd4, 0xffffffd5, 0xffffffd6, 0xffffffd7, 0xffffffd8,
    0xffffffd9, 0xffffffda, 0xffffffdb, 0xffffffdc, 0xffffffdd, 0xffffffde,
    0xffffffdf, 0xffffffe0, 0xffffffe1, 0x3fffffd};

static const uint8_t huff_lens[257] = {
    26, 27, 27, 28, 28, 28, 28, 28, 28, 28, 27, 28, 28, 28, 28, 28, 28, 28, 28,
    29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 6,  14, 14, 19, 19, 12,
    18, 19, 17, 17, 18, 19, 18, 5,  5,  5,  5,  5,  5,  5,  5,  5,  6,  6,  6,
    6,  6,  18, 19, 19, 19, 19, 19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 18, 18,
    18, 18, 18, 18, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 17, 19, 19,
    5,  19, 6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,
    6,  6,  6,  17, 17, 18, 18, 18, 19, 19, 19, 19, 19, 32, 32, 32, 32, 32, 32,
    32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32,
    32, 32, 32, 32, 32, 32, 32, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30,
    30, 30, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 32,
    32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32,
    32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32,
    32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32,
    32, 32, 32, 32, 32, 32, 32, 32, 26};

struct HuffNode {
  int symbol;
  struct HuffNode *children[2];
};

static void BuildHuffmanTree(void) {
  if (huff_tree_root)
    return;
  huff_tree_root = calloc(1, sizeof(HuffNode));
  huff_tree_root->symbol = -1;
  for (int i = 0; i < 257; i++) {
    uint32_t code = huff_codes[i];
    int len = huff_lens[i];
    HuffNode *curr = huff_tree_root;
    for (int j = len - 1; j >= 0; j--) {
      int bit = (code >> j) & 1;
      if (!curr->children[bit]) {
        curr->children[bit] = calloc(1, sizeof(HuffNode));
        curr->children[bit]->symbol = -1;
      }
      curr = curr->children[bit];
    }
    curr->symbol = i;
  }
}

static void FreeHuffmanTree(HuffNode *node) {
  if (!node)
    return;
  FreeHuffmanTree(node->children[0]);
  FreeHuffmanTree(node->children[1]);
  free(node);
}

char *HuffmanDecodeStr(const char *in_data, int in_len, int *out_len) {
  BuildHuffmanTree();
  int max_out = in_len * 2 + 16;
  char *out = malloc(max_out);
  int o_idx = 0;
  HuffNode *curr = huff_tree_root;
  for (int i = 0; i < in_len; i++) {
    uint8_t b = (uint8_t)in_data[i];
    for (int bit_idx = 7; bit_idx >= 0; bit_idx--) {
      int bit = (b >> bit_idx) & 1;
      curr = curr->children[bit];
      if (!curr) {
        free(out);
        return NULL;
      }
      if (curr->symbol >= 0) {
        if (curr->symbol == 256) {
          break;
        }
        if (o_idx >= max_out - 1) {
          max_out *= 2;
          out = realloc(out, max_out);
        }
        out[o_idx++] = (char)curr->symbol;
        curr = huff_tree_root;
      }
    }
  }
  out[o_idx] = '\0';
  *out_len = o_idx;
  return out;
}

#ifdef _WIN32
#define SECURITY_WIN32
#include <schnlsp.h>
#include <security.h>
#include <wincrypt.h>
#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")

typedef struct {
  SOCKET sock;
  CredHandle cred;
  CtxtHandle ctx;
  SecPkgContext_StreamSizes sizes;
  int has_context;
  int is_server;
  int in_use;
  char *in_buf;
  int in_buf_len;
  int in_buf_cap;
  char *dec_buf;
  int dec_buf_len;
  int dec_buf_cap;
  int dec_buf_offset;
} TLSContext;

#define MAX_TLS_CONTEXTS 128
static TLSContext tls_contexts[MAX_TLS_CONTEXTS];

int CreateTLSContext(SOCKET sock, int is_server) {
  int id = -1;
  for (int i = 0; i < MAX_TLS_CONTEXTS; i++) {
    if (!tls_contexts[i].in_use) {
      id = i;
      break;
    }
  }
  if (id < 0)
    return -1;
  TLSContext *c = &tls_contexts[id];
  memset(c, 0, sizeof(TLSContext));
  c->in_use = 1;
  c->sock = sock;
  c->has_context = 0;
  c->is_server = is_server;
  c->in_buf_cap = 65536;
  c->in_buf = malloc(c->in_buf_cap);
  c->in_buf_len = 0;
  c->dec_buf_cap = 65536;
  c->dec_buf = malloc(c->dec_buf_cap);
  c->dec_buf_len = 0;
  c->dec_buf_offset = 0;
  return id;
}

void TLSCloseContext(int tls_id) {
  if (tls_id < 0 || tls_id >= MAX_TLS_CONTEXTS || !tls_contexts[tls_id].in_use)
    return;
  TLSContext *c = &tls_contexts[tls_id];
  if (c->has_context) {
    DeleteSecurityContext(&c->ctx);
  }
  FreeCredentialsHandle(&c->cred);
  if (c->in_buf)
    free(c->in_buf);
  if (c->dec_buf)
    free(c->dec_buf);
  closesocket(c->sock);
  memset(c, 0, sizeof(TLSContext));
  c->in_use = 0;
}

int PerformTLSHandshake(int tls_id, const char *hostname) {
  if (tls_id < 0 || tls_id >= MAX_TLS_CONTEXTS || !tls_contexts[tls_id].in_use)
    return -1;
  TLSContext *c = &tls_contexts[tls_id];

  SCHANNEL_CRED schannel_cred;
  memset(&schannel_cred, 0, sizeof(schannel_cred));
  schannel_cred.dwVersion = SCHANNEL_CRED_VERSION;
  schannel_cred.grbitEnabledProtocols = SP_PROT_TLS1_2 | SP_PROT_TLS1_3;
  if (c->is_server) {
    schannel_cred.dwFlags = SCH_CRED_NO_SYSTEM_MAPPER;
  } else {
    schannel_cred.dwFlags =
        SCH_CRED_NO_DEFAULT_CREDS | SCH_CRED_AUTO_CRED_VALIDATION;
  }

  SECURITY_STATUS status = AcquireCredentialsHandleA(
      NULL, UNISP_NAME,
      c->is_server ? SECPKG_CRED_INBOUND : SECPKG_CRED_OUTBOUND, NULL,
      &schannel_cred, NULL, NULL, &c->cred, NULL);
  if (status != SEC_E_OK)
    return -1;

  DWORD dwSSPIFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                      ISC_REQ_CONFIDENTIALITY | ISC_RET_EXTENDED_ERROR |
                      ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM;
  if (c->is_server) {
    dwSSPIFlags = ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT |
                  ASC_REQ_CONFIDENTIALITY | ASC_REQ_EXTENDED_ERROR |
                  ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM;
  }

  SecBufferDesc out_buf_desc;
  SecBuffer out_bufs[1];
  SecBufferDesc in_buf_desc;
  SecBuffer in_bufs[2];

  int initial = 1;

  while (1) {
    out_bufs[0].pvBuffer = NULL;
    out_bufs[0].cbBuffer = 0;
    out_bufs[0].BufferType = SECBUFFER_TOKEN;
    out_buf_desc.ulVersion = SECBUFFER_VERSION;
    out_buf_desc.cBuffers = 1;
    out_buf_desc.pBuffers = out_bufs;

    in_bufs[0].pvBuffer = c->in_buf;
    in_bufs[0].cbBuffer = c->in_buf_len;
    in_bufs[0].BufferType = SECBUFFER_TOKEN;
    in_bufs[1].pvBuffer = NULL;
    in_bufs[1].cbBuffer = 0;
    in_bufs[1].BufferType = SECBUFFER_EMPTY;

    in_buf_desc.ulVersion = SECBUFFER_VERSION;
    in_buf_desc.cBuffers = 2;
    in_buf_desc.pBuffers = in_bufs;

    DWORD dwSSPIOutFlags = 0;
    TimeStamp tsExpiry;

    if (c->is_server) {
      status = AcceptSecurityContext(
          &c->cred, initial ? NULL : &c->ctx, &in_buf_desc, dwSSPIFlags,
          SECURITY_NATIVE_DREP, initial ? &c->ctx : NULL, &out_buf_desc,
          &dwSSPIOutFlags, &tsExpiry);
    } else {
      status = InitializeSecurityContextA(
          &c->cred, initial ? NULL : &c->ctx, (SEC_CHAR *)hostname, dwSSPIFlags,
          0, SECURITY_NATIVE_DREP, initial ? NULL : &in_buf_desc, 0,
          initial ? &c->ctx : NULL, &out_buf_desc, &dwSSPIOutFlags, &tsExpiry);
    }

    initial = 0;
    c->has_context = 1;

    if (out_bufs[0].cbBuffer > 0 && out_bufs[0].pvBuffer != NULL) {
      send(c->sock, out_bufs[0].pvBuffer, out_bufs[0].cbBuffer, 0);
      FreeContextBuffer(out_bufs[0].pvBuffer);
    }

    if (status == SEC_E_OK) {
      if (!c->is_server) {
        PCCERT_CONTEXT pCert = NULL;
        if (QueryContextAttributesA(&c->ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT,
                                    &pCert) != SEC_E_OK ||
            !pCert) {
          return -1;
        }
        CERT_CHAIN_PARA chainPara;
        memset(&chainPara, 0, sizeof(chainPara));
        chainPara.cbSize = sizeof(chainPara);
        PCCERT_CHAIN_CONTEXT pChain = NULL;
        BOOL got_chain = CertGetCertificateChain(
            NULL, pCert, NULL, pCert->hCertStore, &chainPara, 0, NULL, &pChain);
        int verified = 0;
        if (got_chain && pChain) {
          wchar_t wHost[256] = {0};
          if (hostname && hostname[0]) {
            MultiByteToWideChar(CP_UTF8, 0, hostname, -1, wHost, 255);
          }
          SSL_EXTRA_CERT_CHAIN_POLICY_PARA sslPara;
          memset(&sslPara, 0, sizeof(sslPara));
          sslPara.cbSize = sizeof(sslPara);
          sslPara.dwAuthType = AUTHTYPE_SERVER;
          sslPara.pwszServerName = (hostname && hostname[0]) ? wHost : NULL;

          CERT_CHAIN_POLICY_PARA polPara;
          memset(&polPara, 0, sizeof(polPara));
          polPara.cbSize = sizeof(polPara);
          polPara.pvExtraPolicyPara = &sslPara;

          CERT_CHAIN_POLICY_STATUS polStatus;
          memset(&polStatus, 0, sizeof(polStatus));
          polStatus.cbSize = sizeof(polStatus);
          if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, pChain,
                                               &polPara, &polStatus) &&
              polStatus.dwError == ERROR_SUCCESS) {
            verified = 1;
          }
          CertFreeCertificateChain(pChain);
        }
        CertFreeCertificateContext(pCert);
        if (!verified)
          return -1;
      }
      QueryContextAttributesA(&c->ctx, SECPKG_ATTR_STREAM_SIZES, &c->sizes);
      return 0;
    }

    if (status == SEC_I_CONTINUE_NEEDED) {
      if (in_bufs[1].BufferType == SECBUFFER_EXTRA) {
        int extra = in_bufs[1].cbBuffer;
        memmove(c->in_buf, c->in_buf + (c->in_buf_len - extra), extra);
        c->in_buf_len = extra;
      } else {
        c->in_buf_len = 0;
      }

      int n = recv(c->sock, c->in_buf + c->in_buf_len,
                   c->in_buf_cap - c->in_buf_len, 0);
      if (n <= 0)
        return -1;
      c->in_buf_len += n;
      continue;
    }

    if (status == SEC_E_INCOMPLETE_MESSAGE) {
      int n = recv(c->sock, c->in_buf + c->in_buf_len,
                   c->in_buf_cap - c->in_buf_len, 0);
      if (n <= 0)
        return -1;
      c->in_buf_len += n;
      continue;
    }

    return -1;
  }
}

int AksGetTlsCertInfo(int tls_id, char *cipher, size_t cip_cap,
                      int *out_verified, uint8_t **out_der, size_t *out_der_len) {
  if (cipher && cip_cap) cipher[0] = '\0';
  if (out_verified) *out_verified = 0;
  if (out_der) *out_der = NULL;
  if (out_der_len) *out_der_len = 0;
  if (tls_id < 0 || tls_id >= MAX_TLS_CONTEXTS || !tls_contexts[tls_id].in_use ||
      !tls_contexts[tls_id].has_context) return 0;
  TLSContext *c = &tls_contexts[tls_id];
  SecPkgContext_ConnectionInfo ci;
  if (QueryContextAttributesA(&c->ctx, SECPKG_ATTR_CONNECTION_INFO, &ci) == SEC_E_OK && cipher && cip_cap) {
    snprintf(cipher, cip_cap, "alg=0x%x/proto=0x%x", (unsigned)ci.aiCipher, (unsigned)ci.dwProtocol);
  }
  PCCERT_CONTEXT pCert = NULL;
  if (QueryContextAttributesA(&c->ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &pCert) == SEC_E_OK && pCert) {
    if (out_verified) *out_verified = 1;
    if (out_der && out_der_len && pCert->cbCertEncoded > 0) {
      uint8_t *b = (uint8_t *)malloc(pCert->cbCertEncoded);
      if (b) { memcpy(b, pCert->pbCertEncoded, pCert->cbCertEncoded); *out_der = b; *out_der_len = pCert->cbCertEncoded; }
    }
    CertFreeCertificateContext(pCert);
  }
  return 1;
}

int TLSSendData(int tls_id, const char *data, int len) {
  if (tls_id < 0 || tls_id >= MAX_TLS_CONTEXTS || !tls_contexts[tls_id].in_use)
    return -1;
  TLSContext *c = &tls_contexts[tls_id];
  int max_payload = c->sizes.cbMaximumMessage;
  int offset = 0;

  while (offset < len) {
    int chunk = len - offset;
    if (chunk > max_payload)
      chunk = max_payload;

    int total_buf_size = c->sizes.cbHeader + chunk + c->sizes.cbTrailer;
    char *send_buf = malloc(total_buf_size);

    memcpy(send_buf + c->sizes.cbHeader, data + offset, chunk);

    SecBuffer buffers[4];
    buffers[0].pvBuffer = send_buf;
    buffers[0].cbBuffer = c->sizes.cbHeader;
    buffers[0].BufferType = SECBUFFER_STREAM_HEADER;

    buffers[1].pvBuffer = send_buf + c->sizes.cbHeader;
    buffers[1].cbBuffer = chunk;
    buffers[1].BufferType = SECBUFFER_DATA;

    buffers[2].pvBuffer = send_buf + c->sizes.cbHeader + chunk;
    buffers[2].cbBuffer = c->sizes.cbTrailer;
    buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;

    buffers[3].pvBuffer = NULL;
    buffers[3].cbBuffer = 0;
    buffers[3].BufferType = SECBUFFER_EMPTY;

    SecBufferDesc desc;
    desc.ulVersion = SECBUFFER_VERSION;
    desc.cBuffers = 4;
    desc.pBuffers = buffers;

    SECURITY_STATUS status = EncryptMessage(&c->ctx, 0, &desc, 0);
    if (status != SEC_E_OK) {
      free(send_buf);
      return -1;
    }

    int enc_len =
        buffers[0].cbBuffer + buffers[1].cbBuffer + buffers[2].cbBuffer;
    int sent = send(c->sock, send_buf, enc_len, 0);
    free(send_buf);
    if (sent <= 0)
      return -1;

    offset += chunk;
  }
  return len;
}

int TLSRecvData(int tls_id, char *out_buf, int max_len) {
  if (tls_id < 0 || tls_id >= MAX_TLS_CONTEXTS || !tls_contexts[tls_id].in_use)
    return -1;
  TLSContext *c = &tls_contexts[tls_id];

  if (c->dec_buf_len > 0) {
    int to_copy = c->dec_buf_len;
    if (to_copy > max_len)
      to_copy = max_len;
    memcpy(out_buf, c->dec_buf + c->dec_buf_offset, to_copy);
    c->dec_buf_len -= to_copy;
    c->dec_buf_offset += to_copy;
    return to_copy;
  }

  c->dec_buf_offset = 0;
  c->dec_buf_len = 0;

  while (1) {
    if (c->in_buf_len > 0) {
      SecBuffer buffers[4];
      buffers[0].pvBuffer = c->in_buf;
      buffers[0].cbBuffer = c->in_buf_len;
      buffers[0].BufferType = SECBUFFER_DATA;

      buffers[1].pvBuffer = NULL;
      buffers[1].cbBuffer = 0;
      buffers[1].BufferType = SECBUFFER_EMPTY;
      buffers[2].pvBuffer = NULL;
      buffers[2].cbBuffer = 0;
      buffers[2].BufferType = SECBUFFER_EMPTY;
      buffers[3].pvBuffer = NULL;
      buffers[3].cbBuffer = 0;
      buffers[3].BufferType = SECBUFFER_EMPTY;

      SecBufferDesc desc;
      desc.ulVersion = SECBUFFER_VERSION;
      desc.cBuffers = 4;
      desc.pBuffers = buffers;

      SECURITY_STATUS status = DecryptMessage(&c->ctx, &desc, 0, NULL);

      if (status == SEC_E_OK) {
        SecBuffer *data_buf = NULL;
        SecBuffer *extra_buf = NULL;
        for (int i = 0; i < 4; i++) {
          if (buffers[i].BufferType == SECBUFFER_DATA) {
            data_buf = &buffers[i];
          }
          if (buffers[i].BufferType == SECBUFFER_EXTRA) {
            extra_buf = &buffers[i];
          }
        }

        if (data_buf) {
          if (data_buf->cbBuffer > (DWORD)c->dec_buf_cap) {
            c->dec_buf_cap = (int)(data_buf->cbBuffer + 1024);
            c->dec_buf = realloc(c->dec_buf, (size_t)c->dec_buf_cap);
          }
          memcpy(c->dec_buf, data_buf->pvBuffer, data_buf->cbBuffer);
          c->dec_buf_len = data_buf->cbBuffer;
          c->dec_buf_offset = 0;
        }

        if (extra_buf) {
          int extra = extra_buf->cbBuffer;
          memmove(c->in_buf, extra_buf->pvBuffer, extra);
          c->in_buf_len = extra;
        } else {
          c->in_buf_len = 0;
        }

        if (c->dec_buf_len > 0) {
          int to_copy = c->dec_buf_len;
          if (to_copy > max_len)
            to_copy = max_len;
          memcpy(out_buf, c->dec_buf + c->dec_buf_offset, to_copy);
          c->dec_buf_len -= to_copy;
          c->dec_buf_offset += to_copy;
          return to_copy;
        }
        continue;
      }

      if (status == SEC_E_INCOMPLETE_MESSAGE) {
        int n = recv(c->sock, c->in_buf + c->in_buf_len,
                     c->in_buf_cap - c->in_buf_len, 0);
        if (n <= 0)
          return n;
        c->in_buf_len += n;
        continue;
      }

      if (status == SEC_I_CONTEXT_EXPIRED) {
        return 0;
      }

      return -1;
    } else {
      int n = recv(c->sock, c->in_buf, c->in_buf_cap, 0);
      if (n <= 0)
        return n;
      c->in_buf_len = n;
    }
  }
}
#else
typedef struct {
  int sock;
  void *ctx;
  void *ssl;
  int is_server;
  int in_use;
} PosixTLSContext;

#define MAX_POSIX_TLS 128
static PosixTLSContext g_posix_tls[MAX_POSIX_TLS];
static void *g_libssl = NULL;
static int g_libssl_tried = 0;
static const void *(*pTLS_client_method)(void) = NULL;
static const void *(*pTLS_server_method)(void) = NULL;
static void *(*pSSL_CTX_new)(const void *) = NULL;
static void (*pSSL_CTX_free)(void *) = NULL;
static int (*pSSL_CTX_set_default_verify_paths)(void *) = NULL;
static void (*pSSL_CTX_set_verify)(void *, int, void *) = NULL;
static void *(*pSSL_new)(void *) = NULL;
static void (*pSSL_free)(void *) = NULL;
static int (*pSSL_set_fd)(void *, int) = NULL;
static int (*pSSL_connect)(void *) = NULL;
static int (*pSSL_accept)(void *) = NULL;
static int (*pSSL_write)(void *, const void *, int) = NULL;
static int (*pSSL_read)(void *, void *, int) = NULL;
static int (*pSSL_shutdown)(void *) = NULL;
static long (*pSSL_ctrl)(void *, int, long, void *) = NULL;
static int (*pSSL_set1_host)(void *, const char *) = NULL;

static int LoadPosixOpenSSL(void) {
  if (g_libssl_tried)
    return g_libssl != NULL;
  g_libssl_tried = 1;
  const char *cands[] = {"libssl.so.3",
                         "libssl.so",
                         "libssl.dylib",
                         "/opt/homebrew/opt/openssl/lib/libssl.dylib",
                         "/usr/local/opt/openssl/lib/libssl.dylib",
                         NULL};
  for (int i = 0; cands[i]; i++) {
    g_libssl = dlopen(cands[i], RTLD_LAZY | RTLD_LOCAL);
    if (g_libssl)
      break;
  }
  if (!g_libssl)
    return 0;
  *(void **)(&pTLS_client_method) = dlsym(g_libssl, "TLS_client_method");
  *(void **)(&pTLS_server_method) = dlsym(g_libssl, "TLS_server_method");
  *(void **)(&pSSL_CTX_new) = dlsym(g_libssl, "SSL_CTX_new");
  *(void **)(&pSSL_CTX_free) = dlsym(g_libssl, "SSL_CTX_free");
  *(void **)(&pSSL_CTX_set_default_verify_paths) =
      dlsym(g_libssl, "SSL_CTX_set_default_verify_paths");
  *(void **)(&pSSL_CTX_set_verify) = dlsym(g_libssl, "SSL_CTX_set_verify");
  *(void **)(&pSSL_new) = dlsym(g_libssl, "SSL_new");
  *(void **)(&pSSL_free) = dlsym(g_libssl, "SSL_free");
  *(void **)(&pSSL_set_fd) = dlsym(g_libssl, "SSL_set_fd");
  *(void **)(&pSSL_connect) = dlsym(g_libssl, "SSL_connect");
  *(void **)(&pSSL_accept) = dlsym(g_libssl, "SSL_accept");
  *(void **)(&pSSL_write) = dlsym(g_libssl, "SSL_write");
  *(void **)(&pSSL_read) = dlsym(g_libssl, "SSL_read");
  *(void **)(&pSSL_shutdown) = dlsym(g_libssl, "SSL_shutdown");
  *(void **)(&pSSL_ctrl) = dlsym(g_libssl, "SSL_ctrl");
  *(void **)(&pSSL_set1_host) = dlsym(g_libssl, "SSL_set1_host");
  if (!pTLS_client_method || !pSSL_CTX_new || !pSSL_new || !pSSL_set_fd ||
      !pSSL_connect || !pSSL_write || !pSSL_read || !pSSL_free ||
      !pSSL_CTX_free) {
    dlclose(g_libssl);
    g_libssl = NULL;
    return 0;
  }
  return 1;
}

int CreateTLSContext(SOCKET sock, int is_server) {
  if (!LoadPosixOpenSSL()) {
    fprintf(stderr,
            "Security error: POSIX TLS requires OpenSSL libssl runtime\n");
    return -1;
  }
  for (int i = 0; i < MAX_POSIX_TLS; i++) {
    if (!g_posix_tls[i].in_use) {
      memset(&g_posix_tls[i], 0, sizeof(PosixTLSContext));
      g_posix_tls[i].sock = (int)sock;
      g_posix_tls[i].is_server = is_server;
      g_posix_tls[i].in_use = 1;
      return i;
    }
  }
  return -1;
}

int PerformTLSHandshake(int tls_id, const char *hostname) {
  if (tls_id < 0 || tls_id >= MAX_POSIX_TLS || !g_posix_tls[tls_id].in_use)
    return -1;
  if (!LoadPosixOpenSSL())
    return -1;
  PosixTLSContext *c = &g_posix_tls[tls_id];
  const void *meth = c->is_server && pTLS_server_method ? pTLS_server_method()
                                                        : pTLS_client_method();
  if (!meth)
    return -1;
  c->ctx = pSSL_CTX_new(meth);
  if (!c->ctx)
    return -1;
  if (!c->is_server) {
    if (pSSL_CTX_set_default_verify_paths)
      pSSL_CTX_set_default_verify_paths(c->ctx);
    if (pSSL_CTX_set_verify)
      pSSL_CTX_set_verify(c->ctx, 1 /* SSL_VERIFY_PEER */, NULL);
  }
  c->ssl = pSSL_new(c->ctx);
  if (!c->ssl)
    return -1;
  if (!c->is_server && hostname && hostname[0]) {
    if (pSSL_ctrl)
      pSSL_ctrl(c->ssl, 55 /* SSL_CTRL_SET_TLSEXT_HOSTNAME */,
                0 /* TLSEXT_NAMETYPE_host_name */, (void *)hostname);
    if (pSSL_set1_host)
      pSSL_set1_host(c->ssl, hostname);
  }
  if (pSSL_set_fd(c->ssl, c->sock) != 1)
    return -1;
  int rc = c->is_server ? (pSSL_accept ? pSSL_accept(c->ssl) : -1)
                        : pSSL_connect(c->ssl);
  return (rc == 1) ? 0 : -1;
}

int TLSSendData(int tls_id, const char *data, int len) {
  if (tls_id < 0 || tls_id >= MAX_POSIX_TLS || !g_posix_tls[tls_id].in_use ||
      !g_posix_tls[tls_id].ssl || !pSSL_write)
    return -1;
  return pSSL_write(g_posix_tls[tls_id].ssl, data, len);
}

int TLSRecvData(int tls_id, char *out_buf, int max_len) {
  if (tls_id < 0 || tls_id >= MAX_POSIX_TLS || !g_posix_tls[tls_id].in_use ||
      !g_posix_tls[tls_id].ssl || !pSSL_read)
    return -1;
  return pSSL_read(g_posix_tls[tls_id].ssl, out_buf, max_len);
}

void TLSCloseContext(int tls_id) {
  if (tls_id < 0 || tls_id >= MAX_POSIX_TLS || !g_posix_tls[tls_id].in_use)
    return;
  PosixTLSContext *c = &g_posix_tls[tls_id];
  if (c->ssl) {
    if (pSSL_shutdown)
      pSSL_shutdown(c->ssl);
    if (pSSL_free)
      pSSL_free(c->ssl);
  }
  if (c->ctx && pSSL_CTX_free)
    pSSL_CTX_free(c->ctx);
  if (c->sock >= 0)
    close(c->sock);
  memset(c, 0, sizeof(PosixTLSContext));
}

int AksGetTlsCertInfo(int tls_id, char *cipher, size_t cip_cap,
                      int *out_verified, uint8_t **out_der, size_t *out_der_len) {
  if (cipher && cip_cap) cipher[0] = '\0';
  if (out_verified) *out_verified = 0;
  if (out_der) *out_der = NULL;
  if (out_der_len) *out_der_len = 0;
  if (tls_id < 0 || tls_id >= MAX_POSIX_TLS || !g_posix_tls[tls_id].in_use ||
      !g_posix_tls[tls_id].ssl || !g_libssl) return 0;
  void *ssl = g_posix_tls[tls_id].ssl;
  const void *(*pGetCip)(const void *) = NULL; const char *(*pCipNm)(const void *) = NULL;
  long (*pVerRes)(const void *) = NULL; void *(*pGetPeer)(const void *) = NULL;
  int (*pI2d)(void *, unsigned char **) = NULL; void (*pXFree)(void *) = NULL;
  *(void **)(&pGetCip) = dlsym(g_libssl, "SSL_get_current_cipher");
  *(void **)(&pCipNm) = dlsym(g_libssl, "SSL_CIPHER_get_name");
  *(void **)(&pVerRes) = dlsym(g_libssl, "SSL_get_verify_result");
  *(void **)(&pGetPeer) = dlsym(g_libssl, "SSL_get1_peer_certificate");
  if (!pGetPeer) *(void **)(&pGetPeer) = dlsym(g_libssl, "SSL_get_peer_certificate");
  *(void **)(&pI2d) = dlsym(g_libssl, "i2d_X509");
  *(void **)(&pXFree) = dlsym(g_libssl, "X509_free");
  if (pGetCip && pCipNm && cipher && cip_cap) { const void *c = pGetCip(ssl); const char *cn = c ? pCipNm(c) : NULL; if (cn) snprintf(cipher, cip_cap, "%s", cn); }
  if (out_verified && pVerRes) *out_verified = (pVerRes(ssl) == 0);
  if (out_der && out_der_len && pGetPeer && pI2d && pXFree) {
    void *x = pGetPeer(ssl);
    if (x) {
      int n = pI2d(x, NULL);
      if (n > 0) { uint8_t *b = (uint8_t *)malloc((size_t)n); unsigned char *q = b; if (b && pI2d(x, &q) == n) { *out_der = b; *out_der_len = (size_t)n; } else free(b); }
      pXFree(x);
    }
  }
  return 1;
}
#endif

MemOrder ParseMemOrder(AKSValue val) {
  if (ValKind(val) == VALSTR && ValToStrPtr(val)->data) {
    const char *s = ValToStrPtr(val)->data;
    if (strcmp(s, "acquire") == 0)
      return ORDER_ACQUIRE;
    if (strcmp(s, "release") == 0)
      return ORDER_RELEASE;
    if (strcmp(s, "relaxed") == 0)
      return ORDER_RELAXED;
  }
  return ORDER_SEQ_CST;
}

void StructSetFieldNative(AKSStruct *s, const char *fieldname, AKSValue val);
#ifndef _WIN32
int PosixSetConsoleRawMode(int enable);
/* Small helper outside monolithic ExecuteStdlib so glibc _FORTIFY_SOURCE
 * evaluates open() flags statically cleanly. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline))
#endif
int AksPosixOpen(const char *path, int flags, int mode) {
  return (flags & O_CREAT) ? open(path, flags, (mode_t)mode)
                           : open(path, flags);
}
#endif

static int AksDispatchRegisteredNative(VM *vm, VMTask *task, const char *name,
                                       int argc, AKSValue **stacktopptr) {
  if (!vm || !name || vm->registered_natives_count <= 0)
    return 0;
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit =
      task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
  for (int i = 0; i < vm->registered_natives_count; i++) {
    if (strcmp(vm->registered_natives[i].name, name) == 0) {
      typedef AKSValue (*AksNativeFn)(void *vm, int argc, AKSValue *args);
      AksNativeFn func = (AksNativeFn)vm->registered_natives[i].func;
      AKSValue *args = malloc(sizeof(AKSValue) * (argc > 0 ? argc : 1));
      if (!args)
        return -1;
      for (int j = argc - 1; j >= 0; j--) {
        args[j] = StdlibPop(&stacktop);
      }
      AKSValue res = func(vm, argc, args);
      for (int j = 0; j < argc; j++) {
        ValFree(&args[j]);
      }
      free(args);
      AKS_STDLIB_PUSH(res);
      *stacktopptr = stacktop;
      return 1;
    }
  }
  return 0;
}

int AksExecuteStdlibFn(VM *vm, VMTask *task, const char *name, int argc,
                       AKSValue **stacktopptr) {
  if (name && stacktopptr && *stacktopptr) {
    const AKSValue *cap_args = (argc > 0) ? (*stacktopptr - argc) : NULL;
    if (!AksCapCheckCallAndAudit(task, name, argc, cap_args)) {
      return -1;
    }
  }
  int nat = AksDispatchRegisteredNative(vm, task, name, argc, stacktopptr);
  if (nat != 0)
    return nat;
  return AksExecuteStdlibHashed(vm, task, NULL, name, argc, stacktopptr);
}

int VMExecuteStdlib(VM *vm, VMTask *task, const char *name, int argc,
                    AKSValue **stacktopptr) {
  return AksExecuteStdlibFn(vm, task, name, argc, stacktopptr);
}

/* Helper outside #pragma optimize(O0) so glibc FORTIFY evaluates fgets cleanly.
 */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline))
#endif
void VMReadStdinLine(char *buf, int cap) {
  if (!buf || cap <= 0)
    return;
  if (!fgets(buf, cap, stdin)) {
    buf[0] = '\0';
    return;
  }
  size_t len = strlen(buf);
  while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
    buf[--len] = '\0';
  }
}

typedef int (*FastBuiltinFn)(VM *vm, VMTask *task, int argc,
                             AKSValue **stacktopptr);

typedef struct {
  const char *name;
  FastBuiltinFn fn;
} FastBuiltinEntry;

static int FastBuiltin_Length(VM *vm, VMTask *task, int argc,
                              AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  if (ValKind(arg) == VALSTR) {
    *stacktop++ = ValInt(ValToStrPtr(arg)->len);
  } else if (ValKind(arg) == VALARR || ValKind(arg) == VALTUPLE) {
    *stacktop++ = ValInt(ValToArr(arg)->count);
  } else if (ValKind(arg) == VALSTRUCT &&
             strcmp(ValToObj(arg)->typename, "Range") == 0) {
    AKSStruct *s = ValToObj(arg);
    int64_t start = 0, end = 0;
    for (int i = 0; i < s->fieldcount; i++) {
      if (strcmp(s->fieldnames[i], "start") == 0)
        start = ValToInt(s->fieldvals[i]);
      else if (strcmp(s->fieldnames[i], "end") == 0)
        end = ValToInt(s->fieldvals[i]);
    }
    *stacktop++ = ValInt(end - start);
  } else {
    *stacktop++ = ValInt(0);
  }
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_ByteAt(VM *vm, VMTask *task, int argc,
                              AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc < 1 || argc > 2)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  int64_t idx = 0;
  if (argc == 2) {
    AKSValue idx_val = StdlibPop(&stacktop);
    if (!ValIsInt(idx_val)) {
      ValFree(&idx_val);
      *stacktopptr = stacktop;
      return -1;
    }
    idx = ValToInt(idx_val);
  }
  AKSValue arg = StdlibPop(&stacktop);
  if (ValKind(arg) != VALSTR) {
    ValFree(&arg);
    *stacktopptr = stacktop;
    return -1;
  }
  AKSString *s = ValToStrPtr(arg);
  int code = -1;
  if (s && s->data && idx >= 0 && idx < s->len) {
    code = (unsigned char)s->data[idx];
  }
  *stacktop++ = ValInt(code);
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_HashCode(VM *vm, VMTask *task, int argc,
                                AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  uint64_t h = 0;
  ValType t = ValKind(arg);
  switch (t) {
  case VALINT: {
    uint64_t x = (uint64_t)ValToInt(arg);
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x ^= (x >> 31);
    h = x & 0x7FFFFFFFFFFFFFFFULL;
    break;
  }
  case VALFLOAT: {
    union {
      double d;
      uint64_t u;
    } u;
    u.d = ValToFloat(arg);
    if (u.d == 0.0)
      u.u = 0;
    uint64_t x = u.u;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x ^= (x >> 31);
    h = x & 0x7FFFFFFFFFFFFFFFULL;
    break;
  }
  case VALBOOL:
    h = ValToBool(arg) ? 1231 : 1237;
    break;
  case VALNULL:
    h = 0;
    break;
  case VALSTR: {
    AKSString *s = ValToStrPtr(arg);
    if (s && s->data) {
      uint64_t x = 14695981039346656037ULL;
      for (int i = 0; i < s->len; i++) {
        x ^= (uint8_t)s->data[i];
        x *= 1099511628211ULL;
      }
      h = x & 0x7FFFFFFFFFFFFFFFULL;
    }
    break;
  }
  default: {
    uintptr_t ptr = (uintptr_t)(arg & 0x0000FFFFFFFFFFFFULL);
    uint64_t x = (uint64_t)ptr;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x ^= (x >> 31);
    h = x & 0x7FFFFFFFFFFFFFFFULL;
    break;
  }
  }
  *stacktop++ = ValInt((int64_t)h);
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_SquareRoot(VM *vm, VMTask *task, int argc,
                                  AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double vald =
      ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValFloat(sqrt(vald));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_Absolute(VM *vm, VMTask *task, int argc,
                                AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  if (ValKind(arg) == VALINT) {
    int64_t v = ValToInt(arg);
    *stacktop++ = ValInt(v < 0 ? -v : v);
  } else if (ValKind(arg) == VALFLOAT) {
    double v = ValToFloat(arg);
    *stacktop++ = ValFloat(v < 0 ? -v : v);
  } else {
    *stacktop++ = ValCopy(arg);
  }
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_String(VM *vm, VMTask *task, int argc,
                              AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  *stacktop++ = ValToStr(arg);
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_clock(VM *vm, VMTask *task, int argc,
                             AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 0)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  double secs = (double)clock() / CLOCKS_PER_SEC;
  *stacktop++ = ValFloat(secs);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_sin(VM *vm, VMTask *task, int argc,
                           AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double v = ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValFloat(sin(v));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_cos(VM *vm, VMTask *task, int argc,
                           AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double v = ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValFloat(cos(v));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_tan(VM *vm, VMTask *task, int argc,
                           AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double v = ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValFloat(tan(v));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_log(VM *vm, VMTask *task, int argc,
                           AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double v = ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValFloat(log(v));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_floor(VM *vm, VMTask *task, int argc,
                             AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double v = ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValInt((int64_t)floor(v));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_Ceiling(VM *vm, VMTask *task, int argc,
                               AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 1)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue arg = StdlibPop(&stacktop);
  double v = ValKind(arg) == VALFLOAT ? ValToFloat(arg) : (double)ValToInt(arg);
  *stacktop++ = ValInt((int64_t)ceil(v));
  ValFree(&arg);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_Minimum(VM *vm, VMTask *task, int argc,
                               AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 2)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue b = StdlibPop(&stacktop);
  AKSValue a = StdlibPop(&stacktop);
  if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
    int64_t va = ValToInt(a), vb = ValToInt(b);
    *stacktop++ = ValInt(va < vb ? va : vb);
  } else {
    double va = ValKind(a) == VALFLOAT ? ValToFloat(a) : (double)ValToInt(a);
    double vb = ValKind(b) == VALFLOAT ? ValToFloat(b) : (double)ValToInt(b);
    *stacktop++ = ValFloat(va < vb ? va : vb);
  }
  ValFree(&b);
  ValFree(&a);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_Maximum(VM *vm, VMTask *task, int argc,
                               AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 2)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue b = StdlibPop(&stacktop);
  AKSValue a = StdlibPop(&stacktop);
  if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
    int64_t va = ValToInt(a), vb = ValToInt(b);
    *stacktop++ = ValInt(va > vb ? va : vb);
  } else {
    double va = ValKind(a) == VALFLOAT ? ValToFloat(a) : (double)ValToInt(a);
    double vb = ValKind(b) == VALFLOAT ? ValToFloat(b) : (double)ValToInt(b);
    *stacktop++ = ValFloat(va > vb ? va : vb);
  }
  ValFree(&b);
  ValFree(&a);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_Power(VM *vm, VMTask *task, int argc,
                             AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 2)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue b = StdlibPop(&stacktop);
  AKSValue a = StdlibPop(&stacktop);
  double va = ValKind(a) == VALFLOAT ? ValToFloat(a) : (double)ValToInt(a);
  double vb = ValKind(b) == VALFLOAT ? ValToFloat(b) : (double)ValToInt(b);
  *stacktop++ = ValFloat(pow(va, vb));
  ValFree(&b);
  ValFree(&a);
  *stacktopptr = stacktop;
  return 1;
}

static int FastBuiltin_slice(VM *vm, VMTask *task, int argc,
                             AKSValue **stacktopptr) {
  (void)vm;
  (void)task;
  if (argc != 3)
    return -1;
  AKSValue *stacktop = *stacktopptr;
  AKSValue endval = StdlibPop(&stacktop);
  AKSValue startval = StdlibPop(&stacktop);
  AKSValue arr = StdlibPop(&stacktop);
  if ((ValKind(arr) != VALARR && ValKind(arr) != VALTUPLE &&
       ValKind(arr) != VALSTR) ||
      ValKind(startval) != VALINT || ValKind(endval) != VALINT) {
    ValFree(&endval);
    ValFree(&startval);
    ValFree(&arr);
    return -1;
  }
  int64_t start = ValToInt(startval);
  int64_t end = ValToInt(endval);
  int64_t count = (ValKind(arr) == VALSTR) ? (int64_t)ValToStrPtr(arr)->len
                                           : (int64_t)ValToArr(arr)->count;

  if (start < 0)
    start += count;
  if (start < 0)
    start = 0;
  if (start > count)
    start = count;

  if (end >= 2147483647LL) {
    end = count;
  } else if (end < 0) {
    end += count;
  }
  if (end < 0)
    end = 0;
  if (end > count)
    end = count;
  if (end < start)
    end = start;

  int slicelen = (int)(end - start);
  if (ValKind(arr) == VALSTR) {
    const char *s = ValToStrPtr(arr)->data;
    *stacktop++ = ValToStrPtr(arr)->is_secret ? ValSecretStrLen(s + start, slicelen) : ValStrLen(s + start, slicelen);
  } else {
    AKSValue res = ValArr(slicelen);
    ValToArr(res)->count = slicelen;
    for (int i = 0; i < slicelen; i++) {
      ValToArr(res)->items[i] = ValCopy(ValToArr(arr)->items[start + i]);
    }
    *stacktop++ = res;
  }
  ValFree(&endval);
  ValFree(&startval);
  ValFree(&arr);
  *stacktopptr = stacktop;
  return 1;
}

static const FastBuiltinEntry g_fast_builtins[] = {
    {"Length", FastBuiltin_Length},
    {"ByteAt", FastBuiltin_ByteAt},
    {"Ordinal", FastBuiltin_ByteAt},
    {"HashCode", FastBuiltin_HashCode},
    {"SquareRoot", FastBuiltin_SquareRoot},
    {"Absolute", FastBuiltin_Absolute},
    {"String", FastBuiltin_String},
    {"str", FastBuiltin_String},
    {"clock", FastBuiltin_clock},
    {"sin", FastBuiltin_sin},
    {"cos", FastBuiltin_cos},
    {"tan", FastBuiltin_tan},
    {"log", FastBuiltin_log},
    {"floor", FastBuiltin_floor},
    {"Ceiling", FastBuiltin_Ceiling},
    {"ceil", FastBuiltin_Ceiling},
    {"Minimum", FastBuiltin_Minimum},
    {"Maximum", FastBuiltin_Maximum},
    {"Power", FastBuiltin_Power},
    {"slice", FastBuiltin_slice},
    {NULL, NULL}};

static FastBuiltinFn FindFastBuiltin(const char *name) {
  if (!name)
    return NULL;
  for (int i = 0; g_fast_builtins[i].name != NULL; i++) {
    if (strcmp(g_fast_builtins[i].name, name) == 0) {
      return g_fast_builtins[i].fn;
    }
  }
  return NULL;
}

int VMDispatchFastOrStdlib(VM *vm, VMTask *task, FnProto *callee,
                           const char *name, int argc, AKSValue **stacktopptr) {
  extern int AksCapCheckCallAndAudit(void *task_ptr, const char *name,
                                     int argc, const void *args_ptr);
  extern int AksCapTraceEnabled(void);
  const char *cap_name = callee ? callee->name : name;
  if (task && (task->cap_enforced || (vm && vm->sandboxenabled) || AksCapTraceEnabled()) &&
      cap_name && argc >= 0 &&
      !AksCapCheckCallAndAudit(task, cap_name, argc, (*stacktopptr) - argc)) {
    for (int i = 0; i < argc; i++) {
      AKSValue v = (*stacktopptr)[-1];
      *stacktopptr -= 1;
      ValFree(&v);
    }
    return -1;
  }
  if (callee) {
    if (callee->fast_handler) {
      return ((FastBuiltinFn)callee->fast_handler)(vm, task, argc, stacktopptr);
    }
    if (callee->stdlib_handler) {
      return callee->stdlib_handler(vm, task, callee->name, argc, stacktopptr);
    }
    int nat =
        AksDispatchRegisteredNative(vm, task, callee->name, argc, stacktopptr);
    if (nat != 0)
      return nat;
    FastBuiltinFn fn = FindFastBuiltin(callee->name);
    if (fn) {
      callee->fast_handler = (void *)fn;
      return fn(vm, task, argc, stacktopptr);
    }
    return AksExecuteStdlibHashed(vm, task, callee, callee->name, argc,
                                  stacktopptr);
  }
  if (name) {
    int nat = AksDispatchRegisteredNative(vm, task, name, argc, stacktopptr);
    if (nat != 0)
      return nat;
    FastBuiltinFn fn = FindFastBuiltin(name);
    if (fn) {
      return fn(vm, task, argc, stacktopptr);
    }
    return AksExecuteStdlibHashed(vm, task, NULL, name, argc, stacktopptr);
  }
  return 0;
}
