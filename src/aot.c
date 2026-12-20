// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *gcompiletarget;

static int32_t GetJumpOffset(uint8_t op, uint8_t *ip) {
  return (int32_t)(((uint32_t)ip[1] << 24) | ((uint32_t)ip[2] << 16) |
                   ((uint32_t)ip[3] << 8) | (uint32_t)ip[4]);
}

static int GetMaxLocalSlot(FnProto *fn) {
  int maxslot = fn->localcount - 1;
  int ip = 0;
  while (ip < fn->chunk.count) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPLOAD || op == OPSTORE) {
      uint16_t slot = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
      if (slot > maxslot) {
        maxslot = slot;
      }
    }
    ip += len;
  }
  return maxslot;
}

int CompAot(Compiler *c, const char *outputpath) {
  FILE *f = fopen(outputpath, "w");
  if (!f)
    return 0;

  // Tree-shaking analysis: detect used subsystems across all functions
  int has_channels = 0;
  int has_threads = 0;
  for (int i = 0; i < c->fncount; i++) {
    FnProto *fn = c->fns[i];
    if (!fn)
      continue;
    int ip = 0;
    while (ip < fn->chunk.count) {
      uint8_t op = fn->chunk.code[ip];
      int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
      if (op == OPSPAWN || op == OPAWAIT) {
        has_threads = 1;
      }
      if (op == OPSELECT) {
        has_channels = 1;
        has_threads = 1;
      }
      ip += len;
    }
  }
  for (int k = 0; k < c->strcount; k++) {
    if (c->strpool && c->strpool[k]) {
      if (strcmp(c->strpool[k], "chan") == 0 ||
          strcmp(c->strpool[k], "chanrecv") == 0 ||
          strcmp(c->strpool[k], "chansend") == 0 ||
          strcmp(c->strpool[k], "chanclose") == 0) {
        has_channels = 1;
        has_threads = 1;
      }
    }
  }

  AotEmitRuntimeHeader(f, has_threads, has_channels);

  fprintf(f, "#define MAXSTACK 4096\n\n");

  if (gcompiletarget && strcmp(gcompiletarget, "android") == 0) {
    fprintf(f, "// Target Mobile: Android\n");
    fprintf(f, "#include <android/log.h>\n");
    fprintf(f, "#define printf(...) __android_log_print(ANDROID_LOG_INFO, "
               "\"AKSAOT\", __VA_ARGS__)\n\n");
  } else if (gcompiletarget && strcmp(gcompiletarget, "ios") == 0) {
    fprintf(f, "// Target Mobile: iOS\n");
    fprintf(f, "#define printf(...) NSLog(@\"%%s\", __VA_ARGS__)\n\n");
  }

  fprintf(f, "typedef enum {\n");
  fprintf(f, "    VALFLOAT = 0,\n");
  fprintf(f, "    VALINT = 1,\n");
  fprintf(f, "    VALBOOL = 2,\n");
  fprintf(f, "    VALNULL = 3,\n");
  fprintf(f, "    VALSTR = 4,\n");
  fprintf(f, "    VALARR = 5,\n");
  fprintf(f, "    VALSTRUCT = 6,\n");
  fprintf(f, "    VALFN = 7,\n");
  fprintf(f, "    VALTASK = 8,\n");
  fprintf(f, "    VALCHANNEL = 9,\n");
  fprintf(f, "    VALMUTEX = 10,\n");
  fprintf(f, "    VALSEM = 11,\n");
  fprintf(f, "    VALBOUNDMETHOD = 12,\n");
  fprintf(f, "    VALARENA = 13\n");
  fprintf(f, "} ValType;\n\n");

  fprintf(f, "typedef uint64_t AKSValue;\n");
  fprintf(f, "typedef struct AKSString AKSString;\n");
  fprintf(f, "typedef struct AKSArray AKSArray;\n");
  fprintf(f, "typedef struct AKSStruct AKSStruct;\n");
  fprintf(f, "typedef struct AKSBoundMethod AKSBoundMethod;\n");
  fprintf(f, "typedef struct AKSArena AKSArena;\n\n");
  fprintf(f, "static void aot_secure_zero(void *p, size_t n);\n\n");
  fprintf(f, "struct AKSString {\n");
  fprintf(f, "    char *data;\n");
  fprintf(f, "    int len;\n");
  fprintf(f, "    int refcount;\n");
  fprintf(f, "    int is_secret;\n");
  fprintf(f, "};\n\n");
  fprintf(f, "struct AKSBoundMethod {\n");
  fprintf(f, "    AKSValue *receiver, recv_in;\n");
  fprintf(f, "    char *name, name_in[64];\n");
  fprintf(f, "    LONG refcount;\n");
  fprintf(f, "};\n\n");
  fprintf(f, "struct AKSArena {\n");
  fprintf(f, "    int refcount;\n");
  fprintf(f, "    void **allocations;\n");
  fprintf(f, "    int *alloc_types;\n");
  fprintf(f, "    int count;\n");
  fprintf(f, "    int capacity;\n");
  fprintf(f, "    int invalidated;\n");
  fprintf(f, "};\n\n");
  fprintf(f, "static inline AKSArena *valtoarena(AKSValue v) {\n");
  fprintf(f, "    return (AKSArena*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valarena(AKSArena *a) {\n");
  fprintf(f, "    return (0xFFFDULL << 48) | ((uintptr_t)a & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "#define VALFLOATLIMIT 0xFFF1000000000000ULL\n\n");
  fprintf(f, "static inline ValType valtype(AKSValue v) {\n");
  fprintf(f, "    if (v < VALFLOATLIMIT) return VALFLOAT;\n");
  fprintf(f, "    return (ValType)((v >> 48) - 0xFFF0);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline int64_t valtoint(AKSValue v) {\n");
  fprintf(f, "    return ((int64_t)(v << 16)) >> 16;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline double valtofloat(AKSValue v) {\n");
  fprintf(f, "    union { uint64_t u; double d; } u;\n");
  fprintf(f, "    u.u = v;\n");
  fprintf(f, "    return u.d;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline int valtobool(AKSValue v) {\n");
  fprintf(f, "    return (int)(v & 1);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline int valtofn(AKSValue v) {\n");
  fprintf(f, "    return (int)(v & 0xFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSString *valtostrptr(AKSValue v) {\n");
  fprintf(f,
          "    return (AKSString*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSArray *valtoarr(AKSValue v) {\n");
  fprintf(f, "    return (AKSArray*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSStruct *valtoobj(AKSValue v) {\n");
  fprintf(f,
          "    return (AKSStruct*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline void* valtotask(AKSValue v) {\n");
  fprintf(f, "    return (void*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline void* valtochan(AKSValue v) {\n");
  fprintf(f, "    return (void*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSBoundMethod *valtoboundmethod(AKSValue v) {\n");
  fprintf(
      f,
      "    return (AKSBoundMethod*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valint(int64_t i) {\n");
  fprintf(f, "    return (0xFFF1ULL << 48) | ((uint64_t)i & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valfloat(double f) {\n");
  fprintf(f, "    union { uint64_t u; double d; } u;\n");
  fprintf(f, "    u.d = f;\n");
  fprintf(
      f, "    if ((u.u & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL) {\n");
  fprintf(f, "        u.u = 0x7FF8000000000000ULL;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return u.u;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valbool(int b) {\n");
  fprintf(f, "    return (0xFFF2ULL << 48) | (b ? 1 : 0);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valnull(void) {\n");
  fprintf(f, "    return (0xFFF3ULL << 48);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valfn(int fnid) {\n");
  fprintf(f, "    return (0xFFF7ULL << 48) | (uint32_t)fnid;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valstr(const char *s);\n");
  fprintf(f, "AKSValue valarr(int cap);\n");
  fprintf(f, "AKSValue valarr_arena(int cap, void *arena);\n");
  fprintf(f, "AKSValue valstruct(const char *typename);\n");
  fprintf(f, "AKSValue valstruct_arena(const char *typename, void *arena);\n");
  fprintf(f, "AKSValue valclonestruct(AKSValue srcval);\n");
  fprintf(f, "AKSValue valboundmethod(AKSValue receiver, const char *name);\nstatic int aot_lookup_method_fnid(const char *t, const char *m);\nAKSValue aot_call_method(AKSValue recv, int gsid, AKSValue *args, int argc);\n");
  fprintf(f, "AKSValue valcopy_heap(AKSValue v);\n");
  fprintf(f, "#if defined(_MSC_VER)\n");
  fprintf(f, "#define ALWAYS_INLINE static __forceinline\n");
  fprintf(f, "#elif defined(__GNUC__) || defined(__clang__)\n");
  fprintf(
      f,
      "#define ALWAYS_INLINE static inline __attribute__((always_inline))\n");
  fprintf(f, "#else\n");
  fprintf(f, "#define ALWAYS_INLINE static inline\n");
  fprintf(f, "#endif\n\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valcopy(AKSValue v) { if (v < "
             "0xFFF4000000000000ULL) return v; return valcopy_heap(v); }\n");
  fprintf(f, "void valfreefunc(AKSValue *v);\n");
  fprintf(f, "ALWAYS_INLINE void valfree(AKSValue *v) { if (v && *v >= "
             "0xFFF4000000000000ULL) valfreefunc(v); }\n\n");

  fprintf(f, "typedef struct AKSDetachedBuffer AKSDetachedBuffer;\n");
  fprintf(f, "struct AKSDetachedBuffer {\n");
  fprintf(f, "    AKSValue *items;\n");
  fprintf(f, "    int count;\n");
  fprintf(f, "    AKSDetachedBuffer *next;\n");
  fprintf(f, "};\n\n");
  fprintf(f, "struct AKSArray {\n");
  fprintf(f, "    AKSValue *items;\n");
  fprintf(f, "    int count;\n");
  fprintf(f, "    int capacity;\n");
  fprintf(f, "    int refcount;\n");
  fprintf(f, "    int invalidated;\n");
  fprintf(f, "    int isstack;\n");
  fprintf(f, "    int isslice;\n");
  fprintf(f, "    int has_slices;\n");
  fprintf(f, "    AKSValue parent;\n");
  fprintf(f, "    void *arena;\n");
  fprintf(f, "    AKSDetachedBuffer *detached;\n");
  fprintf(f, "};\n\n");

  fprintf(f, "struct AKSStruct {\n");
  fprintf(f, "    char *typename, tn_in[32];\n");
  fprintf(f, "    int fieldcount, fieldcap;\n");
  fprintf(f, "    char **fieldnames; char *in_names[8];\n");
  fprintf(f, "    AKSValue *fieldvals; AKSValue in_vals[8];\n");
  fprintf(f, "    int refcount;\n");
  fprintf(f, "    int invalidated;\n");
  fprintf(f, "    int isstack;\n");
  fprintf(f, "    void *arena;\n");
  fprintf(f, "    void *native_data;\n");
  fprintf(f, "    void (*native_free)(void *);\n");
  fprintf(f, "};\n\n");

  fprintf(f, "typedef struct {\n");
  fprintf(f, "    int refcount;\n");
  fprintf(f, "    HANDLE threadhandle;\n");
  fprintf(f, "    CRITICAL_SECTION lock;\n");
  fprintf(f, "    CONDITIONVAR cond;\n");
  fprintf(f, "    int completed;\n");
  fprintf(f, "    AKSValue result;\n");
  fprintf(f, "    int cancelled;\n");
  fprintf(f, "    int was_cancelled;\n");
  fprintf(f, "    CRITICAL_SECTION *blocked_lock;\n");
  fprintf(f, "    CONDITIONVAR *blocked_cond;\n");
  fprintf(f, "} AOTTask;\n\n");
  fprintf(f, "#ifndef THREAD_LOCAL_DEF\n");
  fprintf(f, "#define THREAD_LOCAL_DEF\n");
  fprintf(f, "#ifdef _MSC_VER\n");
  fprintf(f, "#define THREAD_LOCAL __declspec(thread)\n");
  fprintf(f, "#else\n");
  fprintf(f, "#define THREAD_LOCAL __thread\n");
  fprintf(f, "#endif\n");
  fprintf(f, "#endif\n\n");
  fprintf(f, "THREAD_LOCAL AOTTask *g_current_task = NULL;\n");
  fprintf(f, "static void aot_raise_cancelled(void);\n\n");

  fprintf(f, "typedef struct {\n");
  fprintf(f, "    int refcount;\n");
  fprintf(f, "    int capacity;\n");
  fprintf(f, "    int head;\n");
  fprintf(f, "    int tail;\n");
  fprintf(f, "    int count;\n");
  fprintf(f, "    int isclosed;\n");
  fprintf(f, "    AKSValue *buffer;\n");
  fprintf(f, "    CRITICAL_SECTION lock;\n");
  fprintf(f, "    CONDITIONVAR cond;\n");
  fprintf(f, "    HANDLE wait_events[32];\n");
  fprintf(f, "    int wait_event_count;\n");
  fprintf(f, "} AOTChannel;\n\n");

  fprintf(f, "typedef struct {\n");
  fprintf(f, "    int fnid;\n");
  fprintf(f, "    int argc;\n");
  fprintf(f, "    AKSValue args[32];\n");
  fprintf(f, "    void *task;\n");
  fprintf(f, "} SpawnThreadArgs;\n\n");

  // diagnostic tracking & memory safety configuration
  fprintf(f, "int gActiveStrs = 0;\n");
  fprintf(f, "int gactivearrs = 0;\n");
  fprintf(f, "int gactivestructs = 0;\n");
  extern int gLockdownMode, gSandboxEnabled;
  fprintf(f, "int gNoBoundsCheck = %d;\n", (gLockdownMode || gSandboxEnabled) ? 0 : gNoBoundsCheck);
  fprintf(f, "int gStrictOvf = %d;\n", gStrictOvf);
  fprintf(f, "int gTypeCheckingEnabled = %d;\n", gTypeCheckingEnabled);
  fprintf(f, "int gBorrowCheckerEnabled = %d;\n", gBorrowCheckerEnabled);
  fprintf(f, "int gImmutableByDefault = %d;\n\n", gImmutableByDefault);

  // overflow helper functions
  fprintf(
      f, "static inline int chkaddovf(int64_t a, int64_t b, int64_t *res) {\n");
  fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
  fprintf(f, "    return __builtin_add_overflow(a, b, res);\n");
  fprintf(f, "#else\n");
  fprintf(f, "    if ((b > 0 && a > 9223372036854775807LL - b) || (b < 0 && a "
             "< (-9223372036854775807LL - 1LL) - b)) return 1;\n");
  fprintf(f, "    *res = a + b;\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "#endif\n");
  fprintf(f, "}\n\n");

  fprintf(
      f, "static inline int chksubovf(int64_t a, int64_t b, int64_t *res) {\n");
  fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
  fprintf(f, "    return __builtin_sub_overflow(a, b, res);\n");
  fprintf(f, "#else\n");
  fprintf(f, "    if ((b < 0 && a > 9223372036854775807LL + b) || (b > 0 && a "
             "< (-9223372036854775807LL - 1LL) + b)) return 1;\n");
  fprintf(f, "    *res = a - b;\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "#endif\n");
  fprintf(f, "}\n\n");

  fprintf(
      f, "static inline int chkmulovf(int64_t a, int64_t b, int64_t *res) {\n");
  fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
  fprintf(f, "    return __builtin_mul_overflow(a, b, res);\n");
  fprintf(f, "#else\n");
  fprintf(f, "    if (a == 0 || b == 0) { *res = 0; return 0; }\n");
  fprintf(f, "    if (a > 0) {\n");
  fprintf(
      f,
      "        if (b > 0) { if (b > 9223372036854775807LL / a) return 1; }\n");
  fprintf(f, "        else { if (b < (-9223372036854775807LL - 1LL) / a) "
             "return 1; }\n");
  fprintf(f, "    } else {\n");
  fprintf(f, "        if (b > 0) { if (a < (-9223372036854775807LL - 1LL) / b) "
             "return 1; }\n");
  fprintf(f, "        else { if (b < 9223372036854775807LL / a) return 1; }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    *res = a * b;\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "#endif\n");
  fprintf(f, "}\n\n");

  // standard constructor implementations
  fprintf(f, "AKSValue valstr(const char *s) {\n");
  fprintf(f, "    AKSString *str = malloc(sizeof(AKSString));\n");
  fprintf(f, "    str->data = strdup(s ? s : \"\");\n");
  fprintf(f, "    str->len = (int)strlen(str->data);\n");
  fprintf(f, "    str->refcount = 1;\n");
  fprintf(f, "    str->is_secret = 0;\n");
  fprintf(f, "    gActiveStrs++;\n");
  fprintf(f, "    return ((uint64_t)0xFFF4 << 48) | ((uintptr_t)str & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valarr(int cap) {\n");
  fprintf(f, "    AKSArray *arr = malloc(sizeof(AKSArray));\n");
  fprintf(
      f, "    arr->items = cap > 0 ? malloc(cap * sizeof(AKSValue)) : NULL;\n");
  fprintf(f, "    arr->count = 0; arr->capacity = cap; arr->refcount = 1; "
             "arr->invalidated = 0;\n");
  fprintf(f, "    arr->arena = NULL;\n");
  fprintf(f, "    InterlockedIncrement(&gactivearrs);\n");
  fprintf(f, "    return ((uint64_t)0xFFF5 << 48) | ((uintptr_t)arr & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valarr_arena(int cap, void *arena) {\n");
  fprintf(f, "    AKSValue res = valarr(cap);\n");
  fprintf(f, "    valtoarr(res)->arena = arena;\n");
  fprintf(f, "    return res;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static THREAD_LOCAL AKSStruct *gstruct_fl[32]; static THREAD_LOCAL int gstruct_fl_n = 0;\n");
  fprintf(f, "AKSValue valstruct(const char *typename) {\n");
  fprintf(f, "    AKSStruct *obj = gstruct_fl_n > 0 ? gstruct_fl[--gstruct_fl_n] : malloc(sizeof(AKSStruct));\n");
  fprintf(f, "    if (typename) { size_t tl = strlen(typename); if (tl < 32) { memcpy(obj->tn_in, typename, tl + 1); obj->typename = obj->tn_in; } else obj->typename = strdup(typename); } else obj->typename = NULL;\n");
  fprintf(f, "    obj->fieldcount = 0; obj->fieldcap = 8; obj->fieldnames = obj->in_names; obj->fieldvals = obj->in_vals;\n");
  fprintf(f, "    obj->refcount = 1; obj->invalidated = 0;\n");
  fprintf(f, "    obj->arena = NULL;\n");
  fprintf(f, "    obj->native_data = NULL; obj->native_free = NULL;\n");
  fprintf(f, "    InterlockedIncrement(&gactivestructs);\n");
  fprintf(f, "    return ((uint64_t)0xFFF6 << 48) | ((uintptr_t)obj & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valstruct_arena(const char *typename, void *arena) {\n");
  fprintf(f, "    AKSValue res = valstruct(typename);\n");
  fprintf(f, "    valtoobj(res)->arena = arena;\n");
  fprintf(f, "    return res;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valclonestruct(AKSValue srcval) {\n");
  fprintf(f, "    if (valtype(srcval) != VALSTRUCT) return srcval;\n");
  fprintf(f, "    AKSStruct *src = valtoobj(srcval);\n");
  fprintf(f, "    AKSValue cloneval = valstruct(src->typename);\n");
  fprintf(f, "    AKSStruct *dst = valtoobj(cloneval);\n");
  fprintf(f, "    dst->fieldcount = src->fieldcount; dst->fieldcap = src->fieldcount;\n");
  fprintf(f, "    if (src->fieldcount > 0) {\n");
  fprintf(
      f,
      "        dst->fieldnames = malloc(src->fieldcount * sizeof(char *));\n");
  fprintf(f, "        dst->fieldvals  = malloc(src->fieldcount * "
             "sizeof(AKSValue));\n");
  fprintf(f, "        for (int i = 0; i < src->fieldcount; i++) {\n");
  fprintf(f, "            dst->fieldnames[i] = strdup(src->fieldnames[i]);\n");
  fprintf(f, "            dst->fieldvals[i]  = valcopy(src->fieldvals[i]);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    } else {\n");
  fprintf(f, "        dst->fieldnames = NULL;\n");
  fprintf(f, "        dst->fieldvals  = NULL;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    valfree(&srcval);\n");
  fprintf(f, "    return cloneval;\n");
  fprintf(f, "}\n\n");
  fprintf(f,
          "AKSValue valboundmethod(AKSValue receiver, const char *name) {\n");
  fprintf(f, "    AKSBoundMethod *bm = malloc(sizeof(AKSBoundMethod));\n");
  fprintf(f, "    bm->recv_in = valcopy(receiver); bm->receiver = &bm->recv_in;\n");
  fprintf(f, "    if (name) { size_t nl = strlen(name); if (nl < 64) { memcpy(bm->name_in, name, nl + 1); bm->name = bm->name_in; } else bm->name = strdup(name); } else bm->name = NULL;\n");
  fprintf(f, "    bm->refcount = 1;\n");
  fprintf(f, "    return ((uint64_t)0xFFFC << 48) | ((uintptr_t)bm & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valtask(void *t) {\n");
  fprintf(f, "    return ((uint64_t)0xFFF8 << 48) | ((uintptr_t)t & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valchannel(void *c) {\n");
  fprintf(f, "    return ((uint64_t)0xFFF9 << 48) | ((uintptr_t)c & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");

  // memory invalidation check
  fprintf(f, "int valisinvalidated(AKSValue v) {\n");
  fprintf(f, "    if (valtype(v) == VALARR && valtoarr(v) && "
             "valtoarr(v)->invalidated) return 1;\n");
  fprintf(f, "    if (valtype(v) == VALSTRUCT && valtoobj(v) && "
             "valtoobj(v)->invalidated) return 1;\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "}\n\n");

  // concurrency helper functions & thread procedures (tree-shaken)
  if (!has_channels) {
    fprintf(f, "AOTChannel *aotchannew(int capacity) { return NULL; }\n");
    fprintf(f, "void aotchansend(AOTChannel *c, AKSValue val) {}\n");
    fprintf(f, "AKSValue aotchanrecv(AOTChannel *c) { return valnull(); }\n");
    fprintf(f, "void aotchanclose(AOTChannel *c) {}\n");
    fprintf(f, "void aotchanfree(AOTChannel *c) {}\n");
    fprintf(f, "int aotselect(AOTChannel **chans, int *is_send, int count, int "
               "has_default) { return -1; }\n\n");
  } else {
    fprintf(f, "AOTChannel *aotchannew(int capacity) {\n");
    fprintf(f, "    AOTChannel *c = calloc(1, sizeof(AOTChannel));\n");
    fprintf(f, "    c->refcount = 1;\n");
    fprintf(f, "    c->capacity = capacity >= 0 ? capacity : 1;\n");
    fprintf(f, "    c->buffer = calloc(c->capacity > 0 ? c->capacity : 1, "
               "sizeof(AKSValue));\n");
    fprintf(f, "    InitializeCriticalSection(&c->lock);\n");
    fprintf(f, "    InitializeConditionVariable(&c->cond);\n");
    fprintf(f, "    return c;\n");
    fprintf(f, "}\n\n");

    fprintf(f, "void aotchansend(AOTChannel *c, AKSValue val) {\n");
    fprintf(f, "    if (!c) return;\n");
    fprintf(f, "    EnterCriticalSection(&c->lock);\n");
    fprintf(f, "    AOTTask *task = g_current_task;\n");
    fprintf(f, "    if (task) {\n");
    fprintf(f, "        EnterCriticalSection(&task->lock);\n");
    fprintf(f, "        task->blocked_lock = &c->lock;\n");
    fprintf(f, "        task->blocked_cond = &c->cond;\n");
    fprintf(f, "        LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (c->capacity == 0) {\n");
    fprintf(f, "        while (c->count > 0 && !c->isclosed && !(task && "
               "task->cancelled)) {\n");
    fprintf(f, "            SleepConditionVariableCS(&c->cond, &c->lock, "
               "INFINITE);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (task && task->cancelled) {\n");
    fprintf(f, "            task->cancelled = 0;\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "            aot_raise_cancelled();\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (c->isclosed) {\n");
    fprintf(f, "            if (task) {\n");
    fprintf(f, "                EnterCriticalSection(&task->lock);\n");
    fprintf(f, "                task->blocked_lock = NULL;\n");
    fprintf(f, "                task->blocked_cond = NULL;\n");
    fprintf(f, "                LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "            }\n");
    fprintf(f, "            LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "            return;\n");
    fprintf(f, "        }\n");
    fprintf(f, "        c->buffer[0] = valcopy(val);\n");
    fprintf(f, "        c->count = 1;\n");
    fprintf(f, "        WakeAllConditionVariable(&c->cond);\n");
    fprintf(f, "        while (c->count > 0 && !c->isclosed && !(task && "
               "task->cancelled)) {\n");
    fprintf(f, "            SleepConditionVariableCS(&c->cond, &c->lock, "
               "INFINITE);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (task && task->cancelled) {\n");
    fprintf(f, "            task->cancelled = 0;\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "            aot_raise_cancelled();\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (task) {\n");
    fprintf(f, "            EnterCriticalSection(&task->lock);\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "        return;\n");
    fprintf(f, "    }\n");
    fprintf(f, "    while (c->count >= c->capacity && !c->isclosed && !(task "
               "&& task->cancelled)) {\n");
    fprintf(
        f, "        SleepConditionVariableCS(&c->cond, &c->lock, INFINITE);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (task && task->cancelled) {\n");
    fprintf(f, "        task->cancelled = 0;\n");
    fprintf(f, "        task->blocked_lock = NULL;\n");
    fprintf(f, "        task->blocked_cond = NULL;\n");
    fprintf(f, "        LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "        aot_raise_cancelled();\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (c->isclosed) {\n");
    fprintf(f, "        if (task) {\n");
    fprintf(f, "            EnterCriticalSection(&task->lock);\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "        return;\n");
    fprintf(f, "    }\n");
    fprintf(
        f,
        "    c->buffer[(c->head + c->count) %% c->capacity] = valcopy(val);\n");
    fprintf(f, "    c->count++;\n");
    fprintf(f, "    WakeAllConditionVariable(&c->cond);\n");
    fprintf(f, "    for (int i = 0; i < c->wait_event_count; i++) "
               "SetEvent(c->wait_events[i]);\n");
    fprintf(f, "    if (task) {\n");
    fprintf(f, "        EnterCriticalSection(&task->lock);\n");
    fprintf(f, "        task->blocked_lock = NULL;\n");
    fprintf(f, "        task->blocked_cond = NULL;\n");
    fprintf(f, "        LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "}\n\n");

    fprintf(f, "AKSValue aotchanrecv(AOTChannel *c) {\n");
    fprintf(f, "    if (!c) return valnull();\n");
    fprintf(f, "    EnterCriticalSection(&c->lock);\n");
    fprintf(f, "    AOTTask *task = g_current_task;\n");
    fprintf(f, "    if (task) {\n");
    fprintf(f, "        EnterCriticalSection(&task->lock);\n");
    fprintf(f, "        task->blocked_lock = &c->lock;\n");
    fprintf(f, "        task->blocked_cond = &c->cond;\n");
    fprintf(f, "        LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (c->capacity == 0) {\n");
    fprintf(f, "        while (c->count == 0 && !c->isclosed && !(task && "
               "task->cancelled)) {\n");
    fprintf(f, "            SleepConditionVariableCS(&c->cond, &c->lock, "
               "INFINITE);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (task && task->cancelled) {\n");
    fprintf(f, "            task->cancelled = 0;\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "            aot_raise_cancelled();\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (c->count == 0 && c->isclosed) {\n");
    fprintf(f, "            if (task) {\n");
    fprintf(f, "                EnterCriticalSection(&task->lock);\n");
    fprintf(f, "                task->blocked_lock = NULL;\n");
    fprintf(f, "                task->blocked_cond = NULL;\n");
    fprintf(f, "                LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "            }\n");
    fprintf(f, "            LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "            return valnull();\n");
    fprintf(f, "        }\n");
    fprintf(f, "        AKSValue val = c->buffer[0];\n");
    fprintf(f, "        c->count = 0;\n");
    fprintf(f, "        WakeAllConditionVariable(&c->cond);\n");
    fprintf(f, "        if (task) {\n");
    fprintf(f, "            EnterCriticalSection(&task->lock);\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "        return val;\n");
    fprintf(f, "    }\n");
    fprintf(f, "    while (c->count == 0 && !c->isclosed && !(task && "
               "task->cancelled)) {\n");
    fprintf(
        f, "        SleepConditionVariableCS(&c->cond, &c->lock, INFINITE);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (task && task->cancelled) {\n");
    fprintf(f, "        task->cancelled = 0;\n");
    fprintf(f, "        task->blocked_lock = NULL;\n");
    fprintf(f, "        task->blocked_cond = NULL;\n");
    fprintf(f, "        LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "        aot_raise_cancelled();\n");
    fprintf(f, "    }\n");
    fprintf(f, "    if (c->count == 0 && c->isclosed) {\n");
    fprintf(f, "        if (task) {\n");
    fprintf(f, "            EnterCriticalSection(&task->lock);\n");
    fprintf(f, "            task->blocked_lock = NULL;\n");
    fprintf(f, "            task->blocked_cond = NULL;\n");
    fprintf(f, "            LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "        }\n");
    fprintf(f, "        LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "        return valnull();\n");
    fprintf(f, "    }\n");
    fprintf(f, "    AKSValue val = c->buffer[c->head];\n");
    fprintf(f, "    c->head = (c->head + 1) %% c->capacity;\n");
    fprintf(f, "    c->count--;\n");
    fprintf(f, "    WakeAllConditionVariable(&c->cond);\n");
    fprintf(f, "    for (int i = 0; i < c->wait_event_count; i++) "
               "SetEvent(c->wait_events[i]);\n");
    fprintf(f, "    if (task) {\n");
    fprintf(f, "        EnterCriticalSection(&task->lock);\n");
    fprintf(f, "        task->blocked_lock = NULL;\n");
    fprintf(f, "        task->blocked_cond = NULL;\n");
    fprintf(f, "        LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "    return val;\n");
    fprintf(f, "}\n\n");

    fprintf(f, "void aotchanclose(AOTChannel *c) {\n");
    fprintf(f, "    if (!c) return;\n");
    fprintf(f, "    EnterCriticalSection(&c->lock);\n");
    fprintf(f, "    c->isclosed = 1;\n");
    fprintf(f, "    WakeAllConditionVariable(&c->cond);\n");
    fprintf(f, "    for (int i = 0; i < c->wait_event_count; i++) "
               "SetEvent(c->wait_events[i]);\n");
    fprintf(f, "    LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "}\n\n");

    fprintf(f, "void aotchanfree(AOTChannel *c) {\n");
    fprintf(f, "    if (!c) return;\n");
    fprintf(f, "    EnterCriticalSection(&c->lock);\n");
    fprintf(f, "    c->isclosed = 1;\n");
    fprintf(f, "    WakeAllConditionVariable(&c->cond);\n");
    fprintf(f, "    LeaveCriticalSection(&c->lock);\n");
    fprintf(f, "    DeleteCriticalSection(&c->lock);\n");
    fprintf(f, "    for (int i = 0; i < c->count; i++) {\n");
    fprintf(f, "        valfree(&c->buffer[(c->head + i) %% c->capacity]);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    free(c->buffer);\n");
    fprintf(f, "    free(c);\n");
    fprintf(f, "}\n\n");

    fprintf(f, "int aotselect(AOTChannel **chans, int *is_send, int count, int "
               "has_default) {\n");
    fprintf(f, "    if (count <= 0) return -1;\n");
    fprintf(f, "    HANDLE hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);\n");
    fprintf(f, "    AOTChannel *sorted_buf[32];\n");
    fprintf(f, "    AOTChannel **sorted_chans = (count <= 32) ? sorted_buf : malloc((size_t)count * sizeof(AOTChannel*));\n");
    fprintf(f, "    if (!sorted_chans) { CloseHandle(hEvent); return -1; }\n");
    fprintf(f, "    memcpy(sorted_chans, chans, (size_t)count * sizeof(AOTChannel*));\n");
    fprintf(f, "    for (int i = 0; i < count - 1; i++) {\n");
    fprintf(f, "        for (int j = i + 1; j < count; j++) {\n");
    fprintf(f, "            if ((uintptr_t)sorted_chans[i] > "
               "(uintptr_t)sorted_chans[j]) {\n");
    fprintf(f, "                AOTChannel *tmp = sorted_chans[i];\n");
    fprintf(f, "                sorted_chans[i] = sorted_chans[j];\n");
    fprintf(f, "                sorted_chans[j] = tmp;\n");
    fprintf(f, "            }\n");
    fprintf(f, "        }\n");
    fprintf(f, "    }\n");
    fprintf(f, "    while (1) {\n");
    fprintf(f, "        for (int i = 0; i < count; i++) "
               "EnterCriticalSection(&sorted_chans[i]->lock);\n");
    fprintf(f, "        for (int i = 0; i < count; i++) {\n");
    fprintf(f, "            AOTChannel *c = chans[i];\n");
    fprintf(f, "            if (is_send[i]) {\n");
    fprintf(f,
            "                if (c->isclosed || c->count < c->capacity) {\n");
    fprintf(f, "                    for (int j = 0; j < count; j++) {\n");
    fprintf(f, "                        for (int k = 0; k < "
               "chans[j]->wait_event_count; k++) {\n");
    fprintf(f, "                            if (chans[j]->wait_events[k] == "
               "hEvent) {\n");
    fprintf(f, "                                chans[j]->wait_events[k] = "
               "chans[j]->wait_events[chans[j]->wait_event_count - 1];\n");
    fprintf(f,
            "                                chans[j]->wait_event_count--;\n");
    fprintf(f, "                                break;\n");
    fprintf(f, "                            }\n");
    fprintf(f, "                        }\n");
    fprintf(f, "                    }\n");
    fprintf(f, "                    for (int j = 0; j < count; j++) "
               "LeaveCriticalSection(&sorted_chans[j]->lock);\n");
    fprintf(f, "                    if (sorted_chans != sorted_buf) free(sorted_chans);\n");
    fprintf(f, "                    CloseHandle(hEvent);\n");
    fprintf(f, "                    return i;\n");
    fprintf(f, "                }\n");
    fprintf(f, "            } else {\n");
    fprintf(f, "                if (c->isclosed || c->count > 0) {\n");
    fprintf(f, "                    for (int j = 0; j < count; j++) {\n");
    fprintf(f, "                        for (int k = 0; k < "
               "chans[j]->wait_event_count; k++) {\n");
    fprintf(f, "                            if (chans[j]->wait_events[k] == "
               "hEvent) {\n");
    fprintf(f, "                                chans[j]->wait_events[k] = "
               "chans[j]->wait_events[chans[j]->wait_event_count - 1];\n");
    fprintf(f,
            "                                chans[j]->wait_event_count--;\n");
    fprintf(f, "                                break;\n");
    fprintf(f, "                            }\n");
    fprintf(f, "                        }\n");
    fprintf(f, "                    }\n");
    fprintf(f, "                    for (int j = 0; j < count; j++) "
               "LeaveCriticalSection(&sorted_chans[j]->lock);\n");
    fprintf(f, "                    if (sorted_chans != sorted_buf) free(sorted_chans);\n");
    fprintf(f, "                    CloseHandle(hEvent);\n");
    fprintf(f, "                    return i;\n");
    fprintf(f, "                }\n");
    fprintf(f, "            }\n");
    fprintf(f, "        }\n");
    fprintf(f, "        if (has_default) {\n");
    fprintf(f, "            for (int j = 0; j < count; j++) {\n");
    fprintf(f, "                for (int k = 0; k < "
               "chans[j]->wait_event_count; k++) {\n");
    fprintf(f,
            "                    if (chans[j]->wait_events[k] == hEvent) {\n");
    fprintf(f, "                        chans[j]->wait_events[k] = "
               "chans[j]->wait_events[chans[j]->wait_event_count - 1];\n");
    fprintf(f, "                        chans[j]->wait_event_count--;\n");
    fprintf(f, "                        break;\n");
    fprintf(f, "                    }\n");
    fprintf(f, "                }\n");
    fprintf(f, "            }\n");
    fprintf(f, "            for (int j = 0; j < count; j++) "
               "LeaveCriticalSection(&sorted_chans[j]->lock);\n");
    fprintf(f, "            if (sorted_chans != sorted_buf) free(sorted_chans);\n");
    fprintf(f, "            CloseHandle(hEvent);\n");
    fprintf(f, "            return -1;\n");
    fprintf(f, "        }\n");
    fprintf(f, "        for (int i = 0; i < count; i++) {\n");
    fprintf(f, "            int found = 0;\n");
    fprintf(
        f,
        "            for (int k = 0; k < chans[i]->wait_event_count; k++) {\n");
    fprintf(f, "                if (chans[i]->wait_events[k] == hEvent) { "
               "found = 1; break; }\n");
    fprintf(f, "            }\n");
    fprintf(f,
            "            if (!found && chans[i]->wait_event_count < 32) {\n");
    fprintf(f,
            "                "
            "chans[i]->wait_events[chans[i]->wait_event_count++] = hEvent;\n");
    fprintf(f, "            }\n");
    fprintf(f, "        }\n");
    fprintf(f, "        for (int i = 0; i < count; i++) "
               "LeaveCriticalSection(&sorted_chans[i]->lock);\n");
    fprintf(f, "        WaitForSingleObject(hEvent, INFINITE);\n");
    fprintf(f, "    }\n");
    fprintf(f, "}\n\n");
  }

  fprintf(
      f,
      "AKSValue calldynamic(AKSValue callee, AKSValue *args, int argc);\n\n");

  if (has_threads) {
    fprintf(f, "DWORD WINAPI SpawnThreadProc(LPVOID lpParam) {\n");
    fprintf(f, "    SpawnThreadArgs *args = (SpawnThreadArgs*)lpParam;\n");
    fprintf(f, "    AOTTask *task = (AOTTask*)args->task;\n");
    fprintf(f, "    g_current_task = task;\n");
    fprintf(f, "    AKSValue callee = valfn(args->fnid);\n");
    fprintf(
        f, "    AKSValue ret = calldynamic(callee, args->args, args->argc);\n");
    fprintf(f, "    EnterCriticalSection(&task->lock);\n");
    fprintf(f, "    task->result = ret;\n");
    fprintf(f, "    task->completed = 1;\n");
    fprintf(f, "    WakeAllConditionVariable(&task->cond);\n");
    fprintf(f, "    LeaveCriticalSection(&task->lock);\n");
    fprintf(f, "    for (int i = 0; i < args->argc; i++) {\n");
    fprintf(f, "        valfree(&args->args[i]);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    free(args);\n");
    fprintf(f, "    if (InterlockedDecrement((volatile LONG*)&task->refcount) "
               "<= 0) {\n");
    fprintf(f, "        CloseHandle(task->threadhandle);\n");
    fprintf(f, "        DeleteCriticalSection(&task->lock);\n");
    fprintf(f, "        valfree(&task->result);\n");
    fprintf(f, "        free(task);\n");
    fprintf(f, "    }\n");
    fprintf(f, "    return 0;\n");
    fprintf(f, "}\n\n");
  }

  fprintf(f, "static int aot_cmp_doubles(const void *p1, const void *p2) {\n");
  fprintf(f, "    AKSValue v1 = *(const AKSValue*)p1;\n");
  fprintf(f, "    AKSValue v2 = *(const AKSValue*)p2;\n");
  fprintf(f, "    double d1 = ((v1 >> 48) == 0xFFF1ULL) ? "
             "(double)(((int64_t)(v1 << 16)) >> 16) :\n");
  fprintf(f, "                (v1 < VALFLOATLIMIT ? (*(double*)&v1) : "
             "(double)valtoint(v1));\n");
  fprintf(f, "    double d2 = ((v2 >> 48) == 0xFFF1ULL) ? "
             "(double)(((int64_t)(v2 << 16)) >> 16) :\n");
  fprintf(f, "                (v2 < VALFLOATLIMIT ? (*(double*)&v2) : "
             "(double)valtoint(v2));\n");
  fprintf(f, "    if (d1 < d2) return -1;\n");
  fprintf(f, "    if (d1 > d2) return 1;\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "}\n\n");

  fprintf(f, "void valfreefunc(AKSValue *v) {\n");
  fprintf(f, "    if(!v) return;\n");
  fprintf(f, "    switch(valtype(*v)) {\n");
  fprintf(f, "        case VALSTR:\n");
  fprintf(f, "            { AKSString *sp = valtostrptr(*v); if(sp && InterlockedDecrement(&sp->refcount) <= 0) { if(sp->data) { if(sp->is_secret) aot_secure_zero(sp->data, (size_t)sp->len); free(sp->data); } free(sp); InterlockedDecrement(&gActiveStrs); } }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        case VALARR:\n");
  fprintf(f, "            if(valtoarr(*v) && --valtoarr(*v)->refcount<=0) {\n");
  fprintf(f, "                for(int i=0;i<valtoarr(*v)->count;i++) "
             "valfree(&valtoarr(*v)->items[i]);\n");
  fprintf(f, "                free(valtoarr(*v)->items); free(valtoarr(*v)); "
             "InterlockedDecrement(&gactivearrs);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        case VALSTRUCT: {\n");
  fprintf(f, "            if(valtoobj(*v) && --valtoobj(*v)->refcount<=0) {\n");
  fprintf(f, "                { AKSStruct *o = valtoobj(*v); int is_in = (o->fieldnames == o->in_names);\n");
  fprintf(f, "                for(int i=0;i<o->fieldcount;i++){ if (!is_in) free(o->fieldnames[i]); valfree(&o->fieldvals[i]); }\n");
  fprintf(f, "                if (o->native_data && o->native_free) { o->native_free(o->native_data); o->native_data = NULL; }\n");
  fprintf(f, "                if (!is_in) { free(o->fieldnames); free(o->fieldvals); } if (o->typename && o->typename != o->tn_in) free(o->typename); if (gstruct_fl_n < 32) gstruct_fl[gstruct_fl_n++] = o; else free(o); InterlockedDecrement(&gactivestructs); }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        case VALBOUNDMETHOD:\n");
  fprintf(f, "            if (valtoboundmethod(*v) && InterlockedDecrement(&valtoboundmethod(*v)->refcount) <= 0) {\n");
  fprintf(f, "                { AKSBoundMethod *b = valtoboundmethod(*v); if (b->receiver) { valfree(b->receiver); if (b->receiver != &b->recv_in) free(b->receiver); }\n");
  fprintf(f, "                  if (b->name && b->name != b->name_in) free(b->name); free(b); }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        case VALCHANNEL:\n");
  fprintf(f, "            if (valtochan(*v)) {\n");
  fprintf(f, "                AOTChannel *c = (AOTChannel*)valtochan(*v);\n");
  fprintf(f, "                if (InterlockedDecrement((volatile "
             "LONG*)&c->refcount) <= 0) {\n");
  fprintf(f, "                    aotchanfree(c);\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        case VALTASK:\n");
  fprintf(f, "            if (valtotask(*v)) {\n");
  fprintf(f, "                AOTTask *t = (AOTTask*)valtotask(*v);\n");
  fprintf(f, "                if (InterlockedDecrement((volatile "
             "LONG*)&t->refcount) <= 0) {\n");
  fprintf(f, "                    CloseHandle(t->threadhandle);\n");
  fprintf(f, "                    DeleteCriticalSection(&t->lock);\n");
  fprintf(f, "                    valfree(&t->result);\n");
  fprintf(f, "                    free(t);\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        case VALARENA: {\n");
  fprintf(f, "            AKSArena *arena = valtoarena(*v);\n");
  fprintf(f, "            if (arena && --arena->refcount <= 0) {\n");
  fprintf(f, "                if (!arena->invalidated) {\n");
  fprintf(f, "                    for (int i = 0; i < arena->count; i++) {\n");
  fprintf(f, "                        void *ptr = arena->allocations[i];\n");
  fprintf(f, "                        int type = arena->alloc_types[i];\n");
  fprintf(f, "                        if (type == 1) {\n");
  fprintf(f, "                            AKSArray *arr = (AKSArray*)ptr;\n");
  fprintf(f, "                            if (!arr->invalidated) {\n");
  fprintf(f, "                                for (int j = 0; j < arr->count; "
             "j++) valfree(&arr->items[j]);\n");
  fprintf(f, "                                free(arr->items);\n");
  fprintf(f, "                                arr->invalidated = 1;\n");
  fprintf(f, "                                free(arr);\n");
  fprintf(
      f,
      "                                InterlockedDecrement(&gactivearrs);\n");
  fprintf(f, "                            }\n");
  fprintf(f, "                        } else if (type == 2) {\n");
  fprintf(f, "                            AKSStruct *obj = (AKSStruct*)ptr;\n");
  fprintf(f, "                            if (!obj->invalidated) {\n");
  fprintf(f, "                                { int is_in = (obj->fieldnames == obj->in_names); for (int j = 0; j < obj->fieldcount; j++) { if (!is_in) free(obj->fieldnames[j]); valfree(&obj->fieldvals[j]); }\n");
  fprintf(f, "                                if (!is_in) { free(obj->fieldnames); free(obj->fieldvals); } if (obj->typename && obj->typename != obj->tn_in) free(obj->typename); free(obj); }\n");
  fprintf(f, "                                "
             "InterlockedDecrement(&gactivestructs);\n");
  fprintf(f, "                            }\n");
  fprintf(f, "                        }\n");
  fprintf(f, "                    }\n");
  fprintf(f, "                    if (arena->allocations) "
             "free(arena->allocations);\n");
  fprintf(f, "                    if (arena->alloc_types) "
             "free(arena->alloc_types);\n");
  fprintf(f, "                    arena->invalidated = 1;\n");
  fprintf(f, "                }\n");
  fprintf(f, "                free(arena);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        default: break;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    *v = valnull();\n");
  fprintf(f, "}\n\n");
  fprintf(f, "    // valtypeof implementation\n");
  fprintf(f, "static const char *valtypename(ValType t) {\n");
  fprintf(f, "    switch (t) {\n");
  fprintf(f, "        case VALINT: return \"int\"; case VALFLOAT: return "
             "\"float\";\n");
  fprintf(f, "        case VALBOOL: return \"bool\"; case VALNULL: return "
             "\"null\";\n");
  fprintf(f, "        case VALSTR: return \"string\"; case VALARR: return "
             "\"array\";\n");
  fprintf(f, "        case VALSTRUCT: return \"struct\"; case VALFN: return "
             "\"fn\";\n");
  fprintf(f, "        case VALTASK: return \"task\"; case VALCHANNEL: return "
             "\"channel\";\n");
  fprintf(f, "        case VALMUTEX: return \"mutex\"; case VALSEM: return "
             "\"semaphore\";\n");
  fprintf(f, "        case VALARENA: return \"arena\";\n");
  fprintf(f, "        default: return \"?\";\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valtypeof(AKSValue v) {\n");
  fprintf(f, "    if (valtype(v) == VALSTRUCT) {\n");
  fprintf(f, "        const char *tname = valtoobj(v)->typename;\n");
  fprintf(f, "        const char *dot = strchr(tname, '.');\n");
  fprintf(f, "        if (dot) {\n");
  fprintf(f, "            size_t len = dot - tname;\n");
  fprintf(f, "            char *buf = malloc(len + 1);\n");
  fprintf(f, "            memcpy(buf, tname, len);\n");
  fprintf(f, "            buf[len] = '\\0';\n");
  fprintf(f, "            AKSValue res = valstr(buf);\n");
  fprintf(f, "            free(buf);\n");
  fprintf(f, "            return res;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        return valstr(tname);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return valstr(valtypename(valtype(v)));\n");
  fprintf(f, "}\n\n");

  // copy implementation
  fprintf(f, "AKSValue valcopy_heap(AKSValue v) {\n");
  fprintf(f,
          "    if(valtype(v)==VALSTR) return valstr(valtostrptr(v)->data);\n");
  fprintf(
      f,
      "    if(valtype(v)==VALARR)  { valtoarr(v)->refcount++; return v; }\n");
  fprintf(
      f,
      "    if(valtype(v)==VALSTRUCT) { valtoobj(v)->refcount++; return v; }\n");
  fprintf(f, "    if(valtype(v)==VALCHANNEL) { InterlockedIncrement((volatile "
             "LONG*)&((AOTChannel*)valtochan(v))->refcount); return v; }\n");
  fprintf(f, "    if(valtype(v)==VALTASK)    { InterlockedIncrement((volatile "
             "LONG*)&((AOTTask*)valtotask(v))->refcount); return v; }\n");
  fprintf(f, "    if(valtype(v)==VALBOUNDMETHOD) {\n");
  fprintf(f, "        return valboundmethod(*valtoboundmethod(v)->receiver, "
             "valtoboundmethod(v)->name);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return v;\n");
  fprintf(f, "}\n\n");

  // truthiness
  fprintf(f, "ALWAYS_INLINE int valistruthy(AKSValue v) {\n");
  fprintf(f, "    uint64_t hi = v >> 48;\n");
  fprintf(f, "    if (hi == 0xFFF2ULL) return (int)(v & 1);\n");
  fprintf(
      f,
      "    if (hi == 0xFFF1ULL) return (((int64_t)(v << 16)) >> 16) != 0;\n");
  fprintf(f, "    if (hi == 0xFFF3ULL) return 0;\n");
  fprintf(f, "    if (v < VALFLOATLIMIT) { union { uint64_t u; double d; } u; "
             "u.u = v; return u.d != 0.0; }\n");
  fprintf(f, "    switch(valtype(v)) {\n");
  fprintf(f, "        case VALSTR: return valtostrptr(v)->len > 0;\n");
  fprintf(f, "        default:     return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n\n");

  // helper macro to generate binary ops
  fprintf(f, "AKSValue valtostr(AKSValue a);\n");
  fprintf(f, "void valprint(AKSValue v);\n");
  fprintf(f, "void valprintln(AKSValue v);\n");
  fprintf(
      f,
      "AKSValue calldynamic(AKSValue callee, AKSValue *args, int argc);\n\n");

  fprintf(f, "int chkopoverload(AKSValue a, AKSValue b, const char *opname, "
             "AKSValue *result) {\n");
  fprintf(f, "    if (valtype(a) == VALSTRUCT && valtoobj(a)) {\n");
  fprintf(f, "        for (int i = 0; i < valtoobj(a)->fieldcount; i++) {\n");
  fprintf(
      f,
      "            if (strcmp(valtoobj(a)->fieldnames[i], opname) == 0) {\n");
  fprintf(f, "                AKSValue args[2];\n");
  fprintf(f, "                args[0] = valcopy(a);\n");
  fprintf(f, "                args[1] = valcopy(b);\n");
  fprintf(f, "                *result = calldynamic(valtoobj(a)->fieldvals[i], "
             "args, 2);\n");
  fprintf(f, "                valfree(&args[0]);\n");
  fprintf(f, "                valfree(&args[1]);\n");
  fprintf(f, "                return 1;\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return 0;\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valadd(AKSValue a, AKSValue b) {\n");
  fprintf(f,
          "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        int64_t ia = ((int64_t)(a << 16)) >> 16;\n");
  fprintf(f, "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n");
  fprintf(f, "        int64_t res = ia + ib;\n");
  fprintf(
      f,
      "        if (res >= -140737488355328LL && res <= 140737488355327LL) {\n");
  fprintf(f, "            return (0xFFF1ULL << 48) | ((uint64_t)res & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n");
  fprintf(f, "        union { uint64_t u; double d; } ua, ub, ur;\n");
  fprintf(f, "        ua.u = a; ub.u = b; ur.d = ua.d + ub.d;\n");
  fprintf(f, "        return ur.u;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opadd\", &ovres)) return ovres;\n");
  fprintf(f, "    if(valtype(a)==VALSTR || valtype(b)==VALSTR) {\n");
  fprintf(f, "        AKSValue as=valtostr(a), bs=valtostr(b);\n");
  fprintf(f, "        int is_sec=(valtostrptr(as)->is_secret || valtostrptr(bs)->is_secret);\n");
  fprintf(f, "        int len=valtostrptr(as)->len+valtostrptr(bs)->len;\n");
  fprintf(f, "        char *buf=malloc(len+1);\n");
  fprintf(f,
          "        memcpy(buf,valtostrptr(as)->data,valtostrptr(as)->len);\n");
  fprintf(f, "        "
             "memcpy(buf+valtostrptr(as)->len,valtostrptr(bs)->data,"
             "valtostrptr(bs)->len);\n");
  fprintf(f, "        buf[len]=0;\n");
  fprintf(f, "        AKSValue r=valstr(buf); if(is_sec && valtostrptr(r)){ valtostrptr(r)->is_secret=1; aot_secure_zero(buf,(size_t)len); } free(buf);\n");
  fprintf(f, "        valfree(&as); valfree(&bs);\n");
  fprintf(f, "        return r;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if(valtype(a)==VALINT && valtype(b)==VALINT) {\n");
  fprintf(f, "        int64_t ia = valtoint(a), ib = valtoint(b), res;\n");
  fprintf(f, "        if (chkaddovf(ia, ib, &res) || res < -140737488355328LL || res > 140737488355327LL) return "
             "valfloat((double)ia + (double)ib);\n");
  fprintf(f, "        return valint(res);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if(valtype(a)==VALFLOAT|| valtype(b)==VALFLOAT) {\n");
  fprintf(f, "        double "
             "fa=valtype(a)==VALFLOAT?valtofloat(a):(double)valtoint(a);\n");
  fprintf(f, "        double "
             "fb=valtype(b)==VALFLOAT?valtofloat(b):(double)valtoint(b);\n");
  fprintf(f, "        return valfloat(fa+fb);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valsub(AKSValue a, AKSValue b) {\n");
  fprintf(f,
          "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        int64_t ia = ((int64_t)(a << 16)) >> 16;\n");
  fprintf(f, "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n");
  fprintf(f, "        int64_t res = ia - ib;\n");
  fprintf(
      f,
      "        if (res >= -140737488355328LL && res <= 140737488355327LL) {\n");
  fprintf(f, "            return (0xFFF1ULL << 48) | ((uint64_t)res & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n");
  fprintf(f, "        union { uint64_t u; double d; } ua, ub, ur;\n");
  fprintf(f, "        ua.u = a; ub.u = b; ur.d = ua.d - ub.d;\n");
  fprintf(f, "        return ur.u;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opsub\", &ovres)) return ovres;\n");
  fprintf(f, "    if(valtype(a)==VALINT && valtype(b)==VALINT) {\n");
  fprintf(f, "        int64_t ia = valtoint(a), ib = valtoint(b), res;\n");
  fprintf(f, "        if (chksubovf(ia, ib, &res) || res < -140737488355328LL || res > 140737488355327LL) return "
             "valfloat((double)ia - (double)ib);\n");
  fprintf(f, "        return valint(res);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    double "
             "fa=valtype(a)==VALFLOAT?valtofloat(a):(double)valtoint(a);\n");
  fprintf(f, "    double "
             "fb=valtype(b)==VALFLOAT?valtofloat(b):(double)valtoint(b);\n");
  fprintf(f, "    return valfloat(fa-fb);\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valmul(AKSValue a, AKSValue b) {\n");
  fprintf(f,
          "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        int64_t ia = ((int64_t)(a << 16)) >> 16;\n");
  fprintf(f, "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n");
  fprintf(f, "        int64_t res = 0;\n");
  fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
  fprintf(f, "        if (!__builtin_mul_overflow(ia, ib, &res) && res >= -140737488355328LL && res <= 140737488355327LL) {\n");
  fprintf(f, "#else\n");
  fprintf(f, "        res = ia * ib;\n");
  fprintf(f, "        if (ia == 0 || (res / ia == ib && res >= -140737488355328LL && res <= 140737488355327LL)) {\n");
  fprintf(f, "#endif\n");
  fprintf(f, "            return (0xFFF1ULL << 48) | ((uint64_t)res & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n");
  fprintf(f, "        union { uint64_t u; double d; } ua, ub, ur;\n");
  fprintf(f, "        ua.u = a; ub.u = b; ur.d = ua.d * ub.d;\n");
  fprintf(f, "        return ur.u;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opmul\", &ovres)) return ovres;\n");
  fprintf(f, "    if(valtype(a)==VALINT && valtype(b)==VALINT) {\n");
  fprintf(f, "        int64_t ia = valtoint(a), ib = valtoint(b), res;\n");
  fprintf(f, "        if (chkmulovf(ia, ib, &res) || res < -140737488355328LL || res > 140737488355327LL) return "
             "valfloat((double)ia * (double)ib);\n");
  fprintf(f, "        return valint(res);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    double "
             "fa=valtype(a)==VALFLOAT?valtofloat(a):(double)valtoint(a);\n");
  fprintf(f, "    double "
             "fb=valtype(b)==VALFLOAT?valtofloat(b):(double)valtoint(b);\n");
  fprintf(f, "    return valfloat(fa*fb);\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valdiv(AKSValue a, AKSValue b) {\n");
  fprintf(f,
          "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n");
  fprintf(f, "        if (ib != 0) {\n");
  fprintf(f, "            int64_t ia = ((int64_t)(a << 16)) >> 16;\n");
  fprintf(f, "            return (0xFFF1ULL << 48) | ((uint64_t)(ia / ib) & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n");
  fprintf(f, "        union { uint64_t u; double d; } ua, ub, ur;\n");
  fprintf(f, "        ua.u = a; ub.u = b; ur.d = ua.d / ub.d;\n");
  fprintf(f, "        return ur.u;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opdiv\", &ovres)) return ovres;\n");
  fprintf(f, "    double "
             "fa=valtype(a)==VALFLOAT?valtofloat(a):(double)valtoint(a);\n");
  fprintf(f, "    double "
             "fb=valtype(b)==VALFLOAT?valtofloat(b):(double)valtoint(b);\n");
  fprintf(f, "    if(fb==0.0){ fprintf(stderr,\"Runtime error: division by "
             "zero\\n\"); return valnull(); }\n");
  fprintf(f, "    if(valtype(a)==VALINT && valtype(b)==VALINT) return "
             "valint(valtoint(a)/valtoint(b));\n");
  fprintf(f, "    return valfloat(fa/fb);\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valmod(AKSValue a, AKSValue b) {\n");
  fprintf(f,
          "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n");
  fprintf(f, "        if (ib != 0) {\n");
  fprintf(f, "            int64_t ia = ((int64_t)(a << 16)) >> 16;\n");
  fprintf(f, "            return (0xFFF1ULL << 48) | ((uint64_t)(ia %% ib) & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opmod\", &ovres)) return ovres;\n");
  fprintf(f, "    if(valtype(a)==VALINT && valtype(b)==VALINT){\n");
  fprintf(f, "        if(valtoint(b)==0){ fprintf(stderr,\"Runtime error: "
             "modulo by zero\\n\"); return valnull(); }\n");
  fprintf(f, "        return valint(valtoint(a)%%valtoint(b));\n");
  fprintf(f, "    }\n");
  fprintf(f,
          "    return "
          "valfloat(fmod(valtype(a)==VALFLOAT?valtofloat(a):(double)valtoint(a)"
          ", valtype(b)==VALFLOAT?valtofloat(b):(double)valtoint(b)));\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valneg(AKSValue a) {\n");
  fprintf(f, "    if ((a >> 48) == 0xFFF1ULL) {\n");
  fprintf(f, "        int64_t res = -(((int64_t)(a << 16)) >> 16);\n");
  fprintf(f, "        return (0xFFF1ULL << 48) | ((uint64_t)res & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (a < VALFLOATLIMIT) {\n");
  fprintf(f, "        union { uint64_t u; double d; } ua, ur; ua.u = a; ur.d = "
             "-ua.d; return ur.u;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if(valtype(a)==VALINT) return valint(-valtoint(a));\n");
  fprintf(f, "    return valfloat(-valtofloat(a));\n");
  fprintf(f, "}\n\n");

  // comparisons
  fprintf(f, "#define CMP(name,op,opname) \\\n");
  fprintf(f, "ALWAYS_INLINE AKSValue name(AKSValue a, AKSValue b) { \\\n");
  fprintf(
      f, "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) { \\\n");
  fprintf(f, "        return (0xFFF2ULL << 48) | ((((int64_t)(a << 16)) >> 16) "
             "op (((int64_t)(b << 16)) >> 16)); \\\n");
  fprintf(f, "    } \\\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) { \\\n");
  fprintf(f, "        union { uint64_t u; double d; } ua, ub; \\\n");
  fprintf(f, "        ua.u = a; ub.u = b; \\\n");
  fprintf(f, "        return (0xFFF2ULL << 48) | (ua.d op ub.d); \\\n");
  fprintf(f, "    } \\\n");
  fprintf(f, "    AKSValue ovres; \\\n");
  fprintf(f, "    if (chkopoverload(a, b, opname, &ovres)) return ovres; \\\n");
  fprintf(f, "    if(valtype(a)==VALINT && valtype(b)==VALINT) return "
             "valbool(valtoint(a) op valtoint(b)); \\\n");
  fprintf(f, "    "
             "if((valtype(a)==VALINT||valtype(a)==VALFLOAT)&&(valtype(b)=="
             "VALINT||valtype(b)==VALFLOAT)){ \\\n");
  fprintf(f, "        double "
             "fa=valtype(a)==VALFLOAT?valtofloat(a):(double)valtoint(a); \\\n");
  fprintf(f, "        double "
             "fb=valtype(b)==VALFLOAT?valtofloat(b):(double)valtoint(b); \\\n");
  fprintf(f, "        return valbool(fa op fb); } \\\n");
  fprintf(
      f,
      "    if(valtype(a)==VALSTR&&valtype(b)==VALSTR) return "
      "valbool(strcmp(valtostrptr(a)->data,valtostrptr(b)->data) op 0); \\\n");
  fprintf(f, "    return valbool(0); }\n\n");

  fprintf(f, "CMP(vallt,  <, \"oplt\")\n");
  fprintf(f, "CMP(valgt,  >, \"opgt\")\n");
  fprintf(f, "CMP(vallte, <=, \"oplte\")\n");
  fprintf(f, "CMP(valgte, >=, \"opgte\")\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valeq(AKSValue a, AKSValue b) {\n");
  fprintf(f, "    if (a == b) return (0xFFF2ULL << 48) | 1;\n");
  fprintf(f, "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) "
             "return (0xFFF2ULL << 48);\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n");
  fprintf(
      f,
      "        union { uint64_t u; double d; } ua, ub; ua.u = a; ub.u = b;\n");
  fprintf(f, "        return (0xFFF2ULL << 48) | (ua.d == ub.d);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opeq\", &ovres)) return ovres;\n");
  fprintf(f, "    if(valtype(a)!=valtype(b)) return valbool(0);\n");
  fprintf(f, "    switch(valtype(a)){\n");
  fprintf(
      f, "        case VALINT:    return valbool(valtoint(a)==valtoint(b));\n");
  fprintf(f, "        case VALFLOAT:  return "
             "valbool(valtofloat(a)==valtofloat(b));\n");
  fprintf(
      f,
      "        case VALBOOL:   return valbool(valtobool(a)==valtobool(b));\n");
  fprintf(f, "        case VALNULL:   return valbool(1);\n");
  fprintf(f,
          "        case VALSTR: return "
          "valbool(strcmp(valtostrptr(a)->data,valtostrptr(b)->data)==0);\n");
  fprintf(f, "        default:         return valbool(0);\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n\n");

  fprintf(f, "ALWAYS_INLINE AKSValue valneq(AKSValue a, AKSValue b) {\n");
  fprintf(f, "    if (a == b) return (0xFFF2ULL << 48);\n");
  fprintf(f, "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) "
             "return (0xFFF2ULL << 48) | 1;\n");
  fprintf(f, "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n");
  fprintf(
      f,
      "        union { uint64_t u; double d; } ua, ub; ua.u = a; ub.u = b;\n");
  fprintf(f, "        return (0xFFF2ULL << 48) | (ua.d != ub.d);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    AKSValue ovres;\n");
  fprintf(f, "    if (chkopoverload(a, b, \"opneq\", &ovres)) return ovres;\n");
  fprintf(f, "    AKSValue r=valeq(a,b);\n");
  fprintf(f, "    return valbool(!valtobool(r));\n");
  fprintf(f, "}\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valand(AKSValue a, AKSValue b) { return "
             "valbool(valistruthy(a)&&valistruthy(b)); }\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valor (AKSValue a, AKSValue b) { return "
             "valbool(valistruthy(a)||valistruthy(b)); }\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valnot(AKSValue a)             { return "
             "valbool(!valistruthy(a)); }\n\n");

  fprintf(f, "AKSValue valtostr(AKSValue a) {\n");
  fprintf(f, "    char buf[64];\n");
  fprintf(f, "    switch(valtype(a)){\n");
  fprintf(f, "        case VALINT:    snprintf(buf,sizeof(buf),\"%%lld\",(long "
             "long)valtoint(a)); return valstr(buf);\n");
  fprintf(
      f,
      "        case VALFLOAT:  "
      "snprintf(buf,sizeof(buf),\"%%g\",valtofloat(a)); return valstr(buf);\n");
  fprintf(f, "        case VALBOOL:   return "
             "valstr(valtobool(a)?\"true\":\"false\");\n");
  fprintf(f, "        case VALNULL:   return valstr(\"null\");\n");
  fprintf(f, "        case VALSTR: return valcopy(a);\n");
  fprintf(f, "        case VALFN:     return valstr(\"[function]\");\n");
  fprintf(f, "        case VALCHANNEL: return valstr(\"channel\");\n");
  fprintf(f, "        case VALTASK:    return valstr(\"task\");\n");
  fprintf(f, "        default:         return valstr(\"[object]\");\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n\n");

  fprintf(f, "void valprint(AKSValue v) {\n");
  fprintf(f, "    switch(valtype(v)){\n");
  fprintf(f, "        case VALINT:    printf(\"%%lld\",(long "
             "long)valtoint(v)); break;\n");
  fprintf(f, "        case VALFLOAT:  printf(\"%%g\",valtofloat(v)); break;\n");
  fprintf(f, "        case VALBOOL:   "
             "printf(\"%%s\",valtobool(v)?\"true\":\"false\"); break;\n");
  fprintf(f, "        case VALNULL:   printf(\"null\"); break;\n");
  fprintf(
      f, "        case VALSTR: printf(\"%%s\",valtostrptr(v)->is_secret?\"[REDACTED]\":valtostrptr(v)->data); break;\n");
  fprintf(f, "        case VALFN:     printf(\"<function>\"); break;\n");
  fprintf(f, "        case VALCHANNEL: printf(\"<channel>\"); break;\n");
  fprintf(f, "        case VALTASK:    printf(\"<task>\"); break;\n");
  fprintf(f, "        case VALARR:\n");
  fprintf(f, "            printf(\"[\");\n");
  fprintf(f, "            for(int i=0;i<valtoarr(v)->count;i++){\n");
  fprintf(f, "                if(i) printf(\", \");\n");
  fprintf(f, "                valprint(valtoarr(v)->items[i]);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            printf(\"]\");\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        case VALBOUNDMETHOD:\n");
  fprintf(f, "            printf(\"<bound method>\");\n");
  fprintf(f, "            break;\n");
  fprintf(f, "        default: printf(\"[object]\"); break;\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n");
  fprintf(f,
          "void valprintln(AKSValue v) { valprint(v); printf(\"\\n\"); }\n\n");

  // array & Struct setters/getters
  fprintf(f, "static AKSValue valarrget_slow(AKSValue arr, AKSValue idx) {\n");
  fprintf(f, "    if (valtype(arr) == VALNULL) {\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        fprintf(stderr, \"NullPointerException: attempt to "
             "access element on null value\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valisinvalidated(arr)) {\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        fprintf(stderr, \"UseAfterFreeError: attempt to use an "
             "explicitly freed/invalidated object\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valtype(arr) == VALARR && valtype(idx) == VALINT) {\n");
  fprintf(f, "        int64_t i = valtoint(idx);\n");
  fprintf(f, "        if (!gNoBoundsCheck) {\n");
  fprintf(f, "            if (i < 0 || i >= valtoarr(arr)->count) {\n");
  fprintf(f,
          "                fprintf(stderr, \"Array index out of bounds: index "
          "%%lld, size %%d\\n\", (long long)i, valtoarr(arr)->count);\n");
  fprintf(f, "                exit(1);\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue ret = valcopy(valtoarr(arr)->items[i]);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f, "    } else if (valtype(arr) == VALSTRUCT && "
             "strcmp(valtoobj(arr)->typename, \"Range\") == 0 && valtype(idx) "
             "== VALINT) {\n");
  fprintf(f, "        AKSStruct *r = valtoobj(arr);\n");
  fprintf(f, "        int64_t start = 0, end = 0;\n");
  fprintf(f, "        for (int i = 0; i < r->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(r->fieldnames[i], \"start\") == 0) start "
             "= valtoint(r->fieldvals[i]);\n");
  fprintf(f, "            else if (strcmp(r->fieldnames[i], \"end\") == 0) end "
             "= valtoint(r->fieldvals[i]);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int64_t i = valtoint(idx);\n");
  fprintf(f, "        int64_t count = end - start;\n");
  fprintf(f, "        if (!gNoBoundsCheck) {\n");
  fprintf(f, "            if (i < 0 || i >= count) {\n");
  fprintf(f,
          "                fprintf(stderr, \"Range index out of bounds: index "
          "%%lld, size %%lld\\n\", (long long)i, (long long)count);\n");
  fprintf(f, "                exit(1);\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue ret = valint(start + i);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f,
          "    } else if (valtype(arr) == VALARR && valtype(idx) == VALSTRUCT "
          "&& strcmp(valtoobj(idx)->typename, \"Range\") == 0) {\n");
  fprintf(f, "        AKSStruct *r = valtoobj(idx);\n");
  fprintf(f, "        int64_t start = 0, end = 0;\n");
  fprintf(f, "        for (int i = 0; i < r->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(r->fieldnames[i], \"start\") == 0) start "
             "= valtoint(r->fieldvals[i]);\n");
  fprintf(f, "            else if (strcmp(r->fieldnames[i], \"end\") == 0) end "
             "= valtoint(r->fieldvals[i]);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int64_t count = valtoarr(arr)->count;\n");
  fprintf(f, "        if (start < 0) start = 0;\n");
  fprintf(f, "        if (end < 0) end = 0;\n");
  fprintf(f, "        if (start > count) start = count;\n");
  fprintf(f, "        if (end > count) end = count;\n");
  fprintf(f, "        if (start > end) start = end;\n");
  fprintf(f, "        int length = (int)(end - start);\n");
  fprintf(f, "        AKSArray *slicearr = malloc(sizeof(AKSArray));\n");
  fprintf(f, "        slicearr->refcount = 1;\n");
  fprintf(f, "        slicearr->invalidated = 0;\n");
  fprintf(f, "        slicearr->isstack = 0;\n");
  fprintf(f, "        slicearr->isslice = 1;\n");
  fprintf(f, "        slicearr->has_slices = 0;\n");
  fprintf(f, "        slicearr->detached = NULL;\n");
  fprintf(f, "        valtoarr(arr)->has_slices = 1;\n");
  fprintf(f, "        slicearr->parent = valcopy(arr);\n");
  fprintf(f, "        slicearr->items = valtoarr(arr)->items + start;\n");
  fprintf(f, "        slicearr->count = length;\n");
  fprintf(f, "        slicearr->capacity = length;\n");
  fprintf(f, "        slicearr->arena = NULL;\n");
  fprintf(f, "        InterlockedIncrement(&gactivearrs);\n");
  fprintf(f, "        AKSValue sliceval = ((uint64_t)0xFFF5 << 48) | "
             "((uintptr_t)slicearr & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return sliceval;\n");
  fprintf(f,
          "    } else if (valtype(arr) == VALSTR && valtype(idx) == VALSTRUCT "
          "&& strcmp(valtoobj(idx)->typename, \"Range\") == 0) {\n");
  fprintf(f, "        AKSStruct *r = valtoobj(idx);\n");
  fprintf(f, "        int64_t start = 0, end = 0;\n");
  fprintf(f, "        for (int i = 0; i < r->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(r->fieldnames[i], \"start\") == 0) start "
             "= valtoint(r->fieldvals[i]);\n");
  fprintf(f, "            else if (strcmp(r->fieldnames[i], \"end\") == 0) end "
             "= valtoint(r->fieldvals[i]);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int64_t count = valtostrptr(arr)->len;\n");
  fprintf(f, "        if (start < 0) start = 0;\n");
  fprintf(f, "        if (end < 0) end = 0;\n");
  fprintf(f, "        if (start > count) start = count;\n");
  fprintf(f, "        if (end > count) end = count;\n");
  fprintf(f, "        if (start > end) start = end;\n");
  fprintf(f, "        int length = (int)(end - start);\n");
  fprintf(f, "        char *sub = malloc(length + 1);\n");
  fprintf(f, "        memcpy(sub, valtostrptr(arr)->data + start, length);\n");
  fprintf(f, "        sub[length] = '\\0';\n");
  fprintf(f, "        AKSValue sliceval = valstr(sub);\n");
  fprintf(f, "        free(sub);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return sliceval;\n");
  fprintf(
      f,
      "    } else if (valtype(arr) == VALSTR && valtype(idx) == VALINT) {\n");
  fprintf(f, "        int64_t i = valtoint(idx);\n");
  fprintf(f, "        int64_t count = valtostrptr(arr)->len;\n");
  fprintf(f, "        if (i < 0 || i >= count) {\n");
  fprintf(f, "            fprintf(stderr, \"String index out of bounds: index "
             "%%lld, size %%lld\\n\", (long long)i, (long long)count);\n");
  fprintf(f, "            exit(1);\n");
  fprintf(f, "        }\n");
  fprintf(f,
          "        char charstr[2] = { valtostrptr(arr)->data[i], '\\0' };\n");
  fprintf(f, "        AKSValue ret = valstr(charstr);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f, "    } else if (valtype(arr) == VALSTRUCT && valtype(idx) == "
             "VALSTR) {\n");
  fprintf(f, "        AKSStruct *s = valtoobj(arr);\n");
  fprintf(f, "        const char *fieldname = valtostrptr(idx)->data;\n");
  fprintf(f, "        int found = -1;\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(s->fieldnames[i], fieldname) == 0) { "
             "found = i; break; }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue ret = found >= 0 ? valcopy(s->fieldvals[found]) "
             ": valnull();\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    valfree(&arr); valfree(&idx);\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valarrget(AKSValue arr, AKSValue idx) {\n");
  fprintf(f, "    if (((arr >> 48) == 0xFFF5ULL) & ((idx >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        int64_t i = ((int64_t)(idx << 16)) >> 16;\n");
  fprintf(f, "        if (a && !a->invalidated && (uint64_t)i < (uint64_t)a->count) {\n");
  fprintf(f, "            AKSValue ret = a->items[i];\n");
  fprintf(f, "            if (ret >= 0xFFF4000000000000ULL) valcopy_heap(ret);\n");
  fprintf(f, "            if (a->refcount > 1) a->refcount--; else { AKSValue tmp = arr; valfreefunc(&tmp); }\n");
  fprintf(f, "            return ret;\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return valarrget_slow(arr, idx);\n");
  fprintf(f, "}\n\n");

  fprintf(f, "static AKSValue valarrset_slow(AKSValue val, AKSValue arr, AKSValue idx) {\n");
  fprintf(f, "    if (valtype(arr) == VALNULL) {\n");
  fprintf(f, "        valfree(&val); valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        fprintf(stderr, \"NullPointerException: attempt to "
             "access element on null value\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valisinvalidated(arr)) {\n");
  fprintf(f, "        valfree(&val); valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        fprintf(stderr, \"UseAfterFreeError: attempt to use an "
             "explicitly freed/invalidated object\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valtype(arr) == VALARR && valtype(idx) == VALINT) {\n");
  fprintf(f, "        int64_t i = valtoint(idx);\n");
  fprintf(f, "        if (!gNoBoundsCheck) {\n");
  fprintf(f, "            if (i < 0 || i >= valtoarr(arr)->count) {\n");
  fprintf(f,
          "                fprintf(stderr, \"Array index out of bounds: index "
          "%%lld, size %%d\\n\", (long long)i, valtoarr(arr)->count);\n");
  fprintf(f, "                exit(1);\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        valfree(&valtoarr(arr)->items[i]);\n");
  fprintf(f, "        valtoarr(arr)->items[i] = val;\n");
  fprintf(f, "        AKSValue ret = valcopy(val);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f, "    } else if (valtype(arr) == VALSTRUCT && valtype(idx) == "
             "VALSTR) {\n");
  fprintf(f, "        AKSStruct *s = valtoobj(arr);\n");
  fprintf(f, "        const char *fieldname = valtostrptr(idx)->data;\n");
  fprintf(f, "        int found = -1;\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(s->fieldnames[i], fieldname) == 0) { "
             "found = i; break; }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (found >= 0) {\n");
  fprintf(f, "            valfree(&s->fieldvals[found]);\n");
  fprintf(f, "            s->fieldvals[found] = val;\n");
  fprintf(f, "        } else {\n");
  fprintf(f, "            if (s->fieldnames == s->in_names || s->fieldcount >= s->fieldcap) { int nc = (s->fieldcap ? s->fieldcap * 2 : 8); if (nc <= s->fieldcount) nc = s->fieldcount + 8;\n");
  fprintf(f, "                if (s->fieldnames == s->in_names) { char **nn = malloc(nc * sizeof(char*)); AKSValue *nv = malloc(nc * sizeof(AKSValue));\n");
  fprintf(f, "                    for (int k = 0; k < s->fieldcount; k++) { nn[k] = strdup(s->fieldnames[k]); nv[k] = s->fieldvals[k]; }\n");
  fprintf(f, "                    s->fieldnames = nn; s->fieldvals = nv;\n");
  fprintf(f, "                } else { s->fieldnames = realloc(s->fieldnames, nc * sizeof(char*)); s->fieldvals = realloc(s->fieldvals, nc * sizeof(AKSValue)); }\n");
  fprintf(f, "                s->fieldcap = nc; }\n");
  fprintf(f, "            s->fieldnames[s->fieldcount] = strdup(fieldname);\n");
  fprintf(f, "            s->fieldvals[s->fieldcount++] = val;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue ret = valcopy(val);\n");
  fprintf(f, "        valfree(&arr); valfree(&idx);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    valfree(&val); valfree(&arr); valfree(&idx);\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valarrset(AKSValue val, AKSValue arr, AKSValue idx) {\n");
  fprintf(f, "    if (((arr >> 48) == 0xFFF5ULL) & ((idx >> 48) == 0xFFF1ULL)) {\n");
  fprintf(f, "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "        int64_t i = ((int64_t)(idx << 16)) >> 16;\n");
  fprintf(f, "        if (a && !a->invalidated && (uint64_t)i < (uint64_t)a->count) {\n");
  fprintf(f, "            AKSValue old = a->items[i];\n");
  fprintf(f, "            if (old >= 0xFFF4000000000000ULL) valfreefunc(&old);\n");
  fprintf(f, "            a->items[i] = val;\n");
  fprintf(f, "            if (val >= 0xFFF4000000000000ULL) valcopy_heap(val);\n");
  fprintf(f, "            if (a->refcount > 1) a->refcount--; else { AKSValue tmp = arr; valfreefunc(&tmp); }\n");
  fprintf(f, "            return val;\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return valarrset_slow(val, arr, idx);\n");
  fprintf(f, "}\n\n");

  // dynamic global variable array
  fprintf(f, "typedef struct {\n");
  fprintf(f, "    char *name;\n");
  fprintf(f, "    AKSValue val;\n");
  fprintf(f, "} GlobalVar;\n");
  fprintf(f, "GlobalVar *globals = NULL;\n");
  fprintf(f, "int globalcount = 0, globalcap = 0;\n\n");

  fprintf(f, "static const char *strpool[%d];\n",
          c->strcount > 0 ? c->strcount : 1);
  fprintf(f, "static int strcount = %d;\n\n", c->strcount);

  fprintf(f, "AKSValue getglobal(int gsid) {\n");
  fprintf(f, "    const char *name = strpool[gsid];\n");
  fprintf(f, "    for (int i = 0; i < globalcount; i++) {\n");
  fprintf(f, "        if (strcmp(globals[i].name, name) == 0) return "
             "valcopy(globals[i].val);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");

  fprintf(f, "void setglobal(int gsid, AKSValue val) {\n");
  fprintf(f, "    const char *name = strpool[gsid];\n");
  fprintf(f, "    for (int i = 0; i < globalcount; i++) {\n");
  fprintf(f, "        if (strcmp(globals[i].name, name) == 0) {\n");
  fprintf(f, "            valfree(&globals[i].val);\n");
  fprintf(f, "            globals[i].val = val;\n");
  fprintf(f, "            return;\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (globalcount >= globalcap) { int nc = globalcap ? globalcap * 2 : 64; GlobalVar *ng = realloc(globals, (size_t)nc * sizeof(GlobalVar)); if (!ng) abort(); globals = ng; globalcap = nc; }\n");
  fprintf(f, "    globals[globalcount].name = strdup(name);\n");
  fprintf(f, "    globals[globalcount].val = val;\n");
  fprintf(f, "    globalcount++;\n");
  fprintf(f, "}\n\n");

  fprintf(f, "int fn_expects_self(int fnid) {\n");
  fprintf(f, "    switch (fnid) {\n");
  for (int i = 0; i < c->fncount; i++) {
    FnProto *fn = c->fns[i];
    if (fn->paramcount > 0 && fn->locals &&
        strcmp(fn->locals[0].name, "self") == 0) {
      fprintf(f, "        case %d: return 1;\n", i);
    }
  }
  fprintf(f, "        default: return 0;\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n\n");

  // struct field getters & setters
  fprintf(f, "AKSValue valstructget(AKSValue obj, int gsid) {\n");
  fprintf(f, "    const char *fieldname = strpool[gsid];\n");
  fprintf(f, "    if (valtype(obj) == VALNULL) {\n");
  fprintf(f, "        valfree(&obj);\n");
  fprintf(f, "        fprintf(stderr, \"NullPointerException: attempt to "
             "access member on null value\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valisinvalidated(obj)) {\n");
  fprintf(f, "        valfree(&obj);\n");
  fprintf(f, "        fprintf(stderr, \"UseAfterFreeError: attempt to use an "
             "explicitly freed/invalidated object\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valtype(obj) == VALSTRUCT && valtoobj(obj)) {\n");
  fprintf(f, "        AKSStruct *s = valtoobj(obj);\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(s->fieldnames[i], fieldname) == 0) {\n");
  fprintf(f, "                AKSValue ret = valcopy(s->fieldvals[i]);\n");
  fprintf(f, "                if (valtype(ret) == VALFN && "
             "fn_expects_self(valtofn(ret))) {\n");
  fprintf(
      f, "                    AKSValue bm = valboundmethod(obj, fieldname);\n");
  fprintf(f, "                    valfree(&ret);\n");
  fprintf(f, "                    valfree(&obj);\n");
  fprintf(f, "                    return bm;\n");
  fprintf(f, "                }\n");
  fprintf(f, "                valfree(&obj);\n");
  fprintf(f, "                return ret;\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "            if (strncmp(s->fieldnames[i], \"$vtable_\", 8) == 0 "
             "&& valtype(s->fieldvals[i]) == VALSTRUCT && "
             "valtoobj(s->fieldvals[i])) {\n");
  fprintf(f, "                AKSStruct *vt = valtoobj(s->fieldvals[i]);\n");
  fprintf(f, "                for (int j = 0; j < vt->fieldcount; j++) {\n");
  fprintf(
      f,
      "                    if (strcmp(vt->fieldnames[j], fieldname) == 0) {\n");
  fprintf(
      f, "                        AKSValue ret = valcopy(vt->fieldvals[j]);\n");
  fprintf(f, "                        if (valtype(ret) == VALFN && "
             "fn_expects_self(valtofn(ret))) {\n");
  fprintf(f, "                            AKSValue bm = valboundmethod(obj, "
             "fieldname);\n");
  fprintf(f, "                            valfree(&ret);\n");
  fprintf(f, "                            valfree(&obj);\n");
  fprintf(f, "                            return bm;\n");
  fprintf(f, "                        }\n");
  fprintf(f, "                        valfree(&obj);\n");
  fprintf(f, "                        return ret;\n");
  fprintf(f, "                    }\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int mmfound = -1;\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(
      f,
      "            if (strcmp(s->fieldnames[i], \"methodmissing\") == 0) {\n");
  fprintf(f, "                mmfound = i; break;\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (mmfound >= 0) { AKSValue bm = valboundmethod(obj, fieldname); valfree(&obj); return bm; }\n");
  fprintf(f, "        int mid = aot_lookup_method_fnid(s->typename, fieldname);\n");
  fprintf(f, "        if (mid >= 0) { if (fn_expects_self(mid)) { AKSValue bm = valboundmethod(obj, fieldname); valfree(&obj); return bm; } valfree(&obj); return valfn(mid); }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    valfree(&obj);\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");

  fprintf(f, "AKSValue valstructset(AKSValue val, AKSValue obj, int gsid) {\n");
  fprintf(f, "    const char *fieldname = strpool[gsid];\n");
  fprintf(f, "    if (valtype(obj) == VALNULL) {\n");
  fprintf(f, "        valfree(&val); valfree(&obj);\n");
  fprintf(f, "        fprintf(stderr, \"NullPointerException: attempt to "
             "access member on null value\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valisinvalidated(obj)) {\n");
  fprintf(f, "        valfree(&val); valfree(&obj);\n");
  fprintf(f, "        fprintf(stderr, \"UseAfterFreeError: attempt to use an "
             "explicitly freed/invalidated object\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valtype(obj) == VALSTRUCT && valtoobj(obj)) {\n");
  fprintf(f, "        AKSStruct *s = valtoobj(obj);\n");
  fprintf(f, "        int found = -1;\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(s->fieldnames[i], fieldname) == 0) { "
             "found = i; break; }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (found >= 0) {\n");
  fprintf(f, "            valfree(&s->fieldvals[found]);\n");
  fprintf(f, "            s->fieldvals[found] = val;\n");
  fprintf(f, "        } else {\n");
  fprintf(f, "            if (s->fieldcount >= s->fieldcap) { int nc = s->fieldcap ? s->fieldcap * 2 : 8;\n");
  fprintf(f, "                if (s->fieldnames == s->in_names) { char **nn = malloc(nc * sizeof(char*)); AKSValue *nv = malloc(nc * sizeof(AKSValue));\n");
  fprintf(f, "                    for (int k = 0; k < s->fieldcount; k++) { nn[k] = strdup(s->fieldnames[k]); nv[k] = s->fieldvals[k]; }\n");
  fprintf(f, "                    s->fieldnames = nn; s->fieldvals = nv;\n");
  fprintf(f, "                } else { s->fieldnames = realloc(s->fieldnames, nc * sizeof(char*)); s->fieldvals = realloc(s->fieldvals, nc * sizeof(AKSValue)); }\n");
  fprintf(f, "                s->fieldcap = nc; }\n");
  fprintf(f, "            s->fieldnames[s->fieldcount] = (s->fieldnames == s->in_names) ? (char*)fieldname : strdup(fieldname);\n");
  fprintf(f, "            s->fieldvals[s->fieldcount++] = val;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue ret = valcopy(val);\n");
  fprintf(f, "        valfree(&obj);\n");
  fprintf(f, "        return ret;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    valfree(&val); valfree(&obj);\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valinc(AKSValue v) {\n");
  fprintf(f, "    if ((v >> 48) == 0xFFF1ULL) {\n");
  fprintf(f, "        int64_t res = (((int64_t)(v << 16)) >> 16) + 1;\n");
  fprintf(f, "        return (0xFFF1ULL << 48) | ((uint64_t)res & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valtype(v) == VALINT) return valint(valtoint(v) + 1);\n");
  fprintf(f, "    else if (valtype(v) == VALFLOAT) return "
             "valfloat(valtofloat(v) + 1.0);\n");
  fprintf(f, "    return v;\n");
  fprintf(f, "}\n\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valdec(AKSValue v) {\n");
  fprintf(f, "    if ((v >> 48) == 0xFFF1ULL) {\n");
  fprintf(f, "        int64_t res = (((int64_t)(v << 16)) >> 16) - 1;\n");
  fprintf(f, "        return (0xFFF1ULL << 48) | ((uint64_t)res & "
             "0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (valtype(v) == VALINT) return valint(valtoint(v) - 1);\n");
  fprintf(f, "    else if (valtype(v) == VALFLOAT) return "
             "valfloat(valtofloat(v) - 1.0);\n");
  fprintf(f, "    return v;\n");
  fprintf(f, "}\n\n");

  fprintf(f, "AKSValue valrange(AKSValue startval, AKSValue endval) {\n");
  fprintf(
      f,
      "    if (valtype(startval) == VALINT && valtype(endval) == VALINT) {\n");
  fprintf(f, "        int64_t start = valtoint(startval);\n");
  fprintf(f, "        int64_t end = valtoint(endval);\n");
  fprintf(f, "        AKSValue rangeval = valstruct(\"Range\");\n");
  fprintf(f, "        AKSStruct *s = valtoobj(rangeval);\n");
  fprintf(f, "        s->fieldcount = 2;\n");
  fprintf(f, "        s->fieldnames = malloc(2 * sizeof(char*));\n");
  fprintf(f, "        s->fieldvals = malloc(2 * sizeof(AKSValue));\n");
  fprintf(f, "        s->fieldnames[0] = strdup(\"start\");\n");
  fprintf(f, "        s->fieldvals[0] = valint(start);\n");
  fprintf(f, "        s->fieldnames[1] = strdup(\"end\");\n");
  fprintf(f, "        s->fieldvals[1] = valint(end);\n");
  fprintf(f, "        valfree(&startval); valfree(&endval);\n");
  fprintf(f, "        return rangeval;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    valfree(&startval); valfree(&endval);\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");

  // AOT task/vm standard library runner
  fprintf(f, "typedef struct {\n");
  fprintf(f, "    AKSValue stack[MAXSTACK];\n");
  fprintf(f, "    int stacktop;\n");
  fprintf(f, "} VMTask;\n");
  fprintf(f, "typedef struct {\n");
  fprintf(f, "    char **strpool;\n");
  fprintf(f, "    int globalcount;\n");
  fprintf(f, "    GlobalVar globals[512];\n");
  fprintf(f, "    uint32_t permissions;\n");
  fprintf(f, "    int sandboxenabled;\n");
  fprintf(f, "    int inrestrictedeval;\n");
  fprintf(f, "    int capmode;\n");
  fprintf(f, "} VM;\n\n");

  fprintf(f, "static const char *gfnnames[] = {\n");
  for (int i = 0; i < c->fncount; i++) {
    fprintf(f, "    \"%s\",\n", c->fns[i]->name);
  }
  fprintf(f, "};\n");
  fprintf(f, "static const int gfncount = %d;\n", c->fncount);
  fprintf(f, "static int aot_lookup_method_fnid(const char *t, const char *m) {\n");
  fprintf(f, "    if (!t || !m) return -1;\n");
  fprintf(f, "    static int *ht = NULL; static int hcap = 0;\n");
  fprintf(f, "    if (!ht) { int mc = 0; for (int i = 0; i < gfncount; i++) if (strchr(gfnnames[i], '.')) mc++;\n");
  fprintf(f, "        hcap = 16; while (hcap < mc * 2 + 8) hcap <<= 1;\n");
  fprintf(f, "        ht = malloc((size_t)hcap * sizeof(int)); for (int i = 0; i < hcap; i++) ht[i] = -1;\n");
  fprintf(f, "        for (int i = 0; i < gfncount; i++) { const char *nm = gfnnames[i]; if (!strchr(nm, '.')) continue;\n");
  fprintf(f, "            uint32_t h = 2166136261u; for (const char *p = nm; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;\n");
  fprintf(f, "            int idx = (int)(h & (uint32_t)(hcap - 1)); while (ht[idx] >= 0) idx = (idx + 1) & (hcap - 1); ht[idx] = i; } }\n");
  fprintf(f, "    uint32_t h = 2166136261u; size_t tl = 0; for (const char *p = t; *p; p++, tl++) h = (h ^ (uint8_t)*p) * 16777619u;\n");
  fprintf(f, "    h = (h ^ '.') * 16777619u; for (const char *p = m; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;\n");
  fprintf(f, "    int idx = (int)(h & (uint32_t)(hcap - 1));\n");
  fprintf(f, "    while (ht[idx] >= 0) { const char *nm = gfnnames[ht[idx]]; if (strncmp(nm, t, tl) == 0 && nm[tl] == '.' && strcmp(nm + tl + 1, m) == 0) return ht[idx]; idx = (idx + 1) & (hcap - 1); }\n");
  fprintf(f, "    return -1; }\n\n");

  // dynamic exception handlers & try catch stacks
  fprintf(f, "typedef struct { jmp_buf buf; int vtop; void *frame_ptr; int def_base; } TryHandler;\n");
  fprintf(f, "THREAD_LOCAL TryHandler *tryhandlers = NULL;\n");
  fprintf(f, "THREAD_LOCAL int tryhandlercount = 0, tryhandlercap = 0;\n");
  fprintf(f, "THREAD_LOCAL AKSValue gexception;\n");
  fprintf(f, "static inline int aot_ensure_try(void) { if (tryhandlercount >= tryhandlercap) { int nc = tryhandlercap ? tryhandlercap * 2 : 32; TryHandler *nt = realloc(tryhandlers, (size_t)nc * sizeof(TryHandler)); if (!nt) abort(); tryhandlers = nt; tryhandlercap = nc; } return 1; }\n\n");
  fprintf(f, "static void aot_raise_cancelled(void) {\n");
  fprintf(f,
          "    gexception = valstr(\"CancelledError: task was cancelled\");\n");
  fprintf(f, "    if (tryhandlercount > 0) {\n");
  fprintf(f, "        longjmp(tryhandlers[tryhandlercount - 1].buf, 1);\n");
  fprintf(f, "    } else {\n");
  fprintf(f, "        fprintf(stderr, \"Unhandled exception: CancelledError: "
             "task was cancelled\\\\n\");\n");
  fprintf(f, "        exit(1);\n");
  fprintf(f, "    }\n");
  fprintf(f, "}\n\n");

  AotEmitStdlibHelpers(f);
  AotEmitExtraRuntimeHelpers(f);

  // embedded stdlib execution code
  fprintf(f, "static int executestdlib(VM *vm, VMTask *task, const char *name, "
             "int argc, AKSValue **stacktopptr) {\n");
  fprintf(f, "    AKSValue *stacktop = *stacktopptr;\n");
  fprintf(f, "    AKSValue *stacklimit = task->stack + MAXSTACK;\n");
  fprintf(f, "#define PUSH(val) do { if (stacktop < stacklimit) { *stacktop++ "
             "= (val); } else { exit(1); } } while(0)\n");
  fprintf(f, "#define POP() (*--stacktop)\n");

  AotEmitStdlibArenaAndTasks(f);

  fprintf(f, "    if (strcmp(name, \"chkisect\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue expectedval = POP();\n");
  fprintf(f, "        AKSValue val = POP();\n");
  fprintf(f, "        if (valtype(expectedval) != VALSTR) {\n");
  fprintf(f, "            valfree(&expectedval); valfree(&val); *stacktopptr = "
             "stacktop; return -1;\n");
  fprintf(f, "        }\n");
  fprintf(
      f,
      "        const char *expectedtype = valtostrptr(expectedval)->data;\n");
  fprintf(f, "        if (valtype(val) != VALSTRUCT || !valtoobj(val)) {\n");
  fprintf(f, "            fprintf(stderr, \"IntersectionTypeError: value is "
             "not a struct\\n\");\n");
  fprintf(f, "            valfree(&expectedval); valfree(&val); *stacktopptr = "
             "stacktop; return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSStruct *s = valtoobj(val);\n");
  fprintf(f, "        int interfacesfieldidx = -1;\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(
      f, "            if (strcmp(s->fieldnames[i], \"$interfaces\") == 0) {\n");
  fprintf(f, "                interfacesfieldidx = i; break;\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        char typebuf[512];\n");
  fprintf(f, "        strncpy(typebuf, expectedtype, sizeof(typebuf) - 1);\n");
  fprintf(f, "        typebuf[sizeof(typebuf) - 1] = '\\0';\n");
  fprintf(f, "        char *token = strtok(typebuf, \"&\");\n");
  fprintf(f, "        int allmatch = 1;\n");
  fprintf(f, "        while (token != NULL) {\n");
  fprintf(f, "            while (*token == ' ' || *token == '\\t' || *token == "
             "'\\r' || *token == '\\n') token++;\n");
  fprintf(f, "            int len = (int)strlen(token);\n");
  fprintf(
      f,
      "            while (len > 0 && (token[len - 1] == ' ' || token[len - 1] "
      "== '\\t' || token[len - 1] == '\\r' || token[len - 1] == '\\n')) {\n");
  fprintf(f, "                token[--len] = '\\0';\n");
  fprintf(f, "            }\n");
  fprintf(f, "            int foundinterface = 0;\n");
  fprintf(f, "            if (interfacesfieldidx >= 0) {\n");
  fprintf(f, "                AKSValue intfarrval = "
             "s->fieldvals[interfacesfieldidx];\n");
  fprintf(f, "                if (valtype(intfarrval) == VALARR && "
             "valtoarr(intfarrval)) {\n");
  fprintf(f, "                    AKSArray *arr = valtoarr(intfarrval);\n");
  fprintf(f, "                    for (int j = 0; j < arr->count; j++) {\n");
  fprintf(f,
          "                        if (valtype(arr->items[j]) == VALSTR) {\n");
  fprintf(f, "                            if "
             "(strcmp(valtostrptr(arr->items[j])->data, token) == 0) {\n");
  fprintf(f, "                                foundinterface = 1; break;\n");
  fprintf(f, "                            }\n");
  fprintf(f, "                        }\n");
  fprintf(f, "                    }\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (!foundinterface) {\n");
  fprintf(
      f,
      "                fprintf(stderr, \"IntersectionTypeError: value of type "
      "'%%s' does not implement interface '%%s'\\n\", s->typename, token);\n");
  fprintf(f, "                allmatch = 0; break;\n");
  fprintf(f, "            }\n");
  fprintf(f, "            token = strtok(NULL, \"&\");\n");
  fprintf(f, "        }\n");
  fprintf(f, "        valfree(&expectedval);\n");
  fprintf(f, "        if (!allmatch) {\n");
  fprintf(f,
          "            valfree(&val); *stacktopptr = stacktop; return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(val);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"len\") == 0 || strcmp(name, \"Length\") "
             "== 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        if (valtype(arg) == VALSTR) "
             "PUSH(valint(valtostrptr(arg)->len));\n");
  fprintf(f, "        else if (valtype(arg) == VALARR) "
             "PUSH(valint(valtoarr(arg)->count));\n");
  fprintf(f, "        else if (valtype(arg) == VALSTRUCT && "
             "strcmp(valtoobj(arg)->typename, \"Range\") == 0) {\n");
  fprintf(f, "            AKSStruct *s = valtoobj(arg);\n");
  fprintf(f, "            int64_t start = 0, end = 0;\n");
  fprintf(f, "            for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "                if (strcmp(s->fieldnames[i], \"start\") == 0) "
             "start = valtoint(s->fieldvals[i]);\n");
  fprintf(f, "                else if (strcmp(s->fieldnames[i], \"end\") == 0) "
             "end = valtoint(s->fieldvals[i]);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            PUSH(valint(end - start));\n");
  fprintf(f, "        } else PUSH(valint(0));\n");
  fprintf(f, "        valfree(&arg); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"clock\") == 0) {\n");
  fprintf(f, "        if (argc != 0) return -1;\n");
  fprintf(f, "        PUSH(valfloat((double)clock() / CLOCKS_PER_SEC)); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"exit\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        int code = (int)valtoint(arg);\n");
  fprintf(f, "        valfree(&arg);\n");
  fprintf(f, "        exit(code);\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"sqrt\") == 0 || strcmp(name, \"SquareRoot\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valfloat(sqrt(vald))); valfree(&arg); *stacktopptr "
             "= stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"abs\") == 0 || strcmp(name, \"Absolute\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        if (valtype(arg) == VALINT) PUSH(valint(valtoint(arg) < "
             "0 ? -valtoint(arg) : valtoint(arg)));\n");
  fprintf(f, "        else if (valtype(arg) == VALFLOAT) "
             "PUSH(valfloat(valtofloat(arg) < 0 ? -valtofloat(arg) : "
             "valtofloat(arg)));\n");
  fprintf(f, "        else PUSH(valcopy(arg));\n");
  fprintf(f, "        valfree(&arg); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"str\") == 0 || strcmp(name, \"String\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); PUSH(valtostr(arg)); "
             "valfree(&arg); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"append\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue val = POP(); AKSValue arr = POP();\n");
  fprintf(f, "        if (valtype(arr) != VALARR) { valfree(&val); "
             "valfree(&arr); return -1; }\n");
  fprintf(f, "        AKSArray *a = valtoarr(arr);\n");
  fprintf(f, "        if (a->count >= a->capacity) {\n");
  fprintf(
      f, "            a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;\n");
  fprintf(f, "            a->items = realloc(a->items, a->capacity * "
             "sizeof(AKSValue));\n");
  fprintf(f, "        }\n");
  fprintf(f, "        a->items[a->count++] = valcopy(val);\n");
  fprintf(f, "        PUSH(valnull()); valfree(&val); valfree(&arr); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"pow\") == 0 || strcmp(name, \"Power\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue y = POP(); AKSValue x = POP();\n");
  fprintf(f, "        double dx = valtype(x) == VALFLOAT ? valtofloat(x) : "
             "(double)valtoint(x);\n");
  fprintf(f, "        double dy = valtype(y) == VALFLOAT ? valtofloat(y) : "
             "(double)valtoint(y);\n");
  fprintf(f, "        PUSH(valfloat(pow(dx, dy))); valfree(&x); valfree(&y); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"sin\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valfloat(sin(vald))); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"cos\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valfloat(cos(vald))); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"tan\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valfloat(tan(vald))); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"log\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valfloat(log(vald))); valfree(&arg); *stacktopptr = "
             "stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"ceil\") == 0 || strcmp(name, \"Ceiling\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valint((int64_t)ceil(vald))); valfree(&arg); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"floor\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP(); double vald = valtype(arg) == "
             "VALFLOAT ? valtofloat(arg) : (double)valtoint(arg);\n");
  fprintf(f, "        PUSH(valint((int64_t)floor(vald))); valfree(&arg); "
             "*stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"min\") == 0 || strcmp(name, \"Minimum\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue b = POP(); AKSValue a = POP();\n");
  fprintf(
      f,
      "        if (valtype(a) == VALINT && valtype(b) == VALINT) "
      "PUSH(valint(valtoint(a) < valtoint(b) ? valtoint(a) : valtoint(b)));\n");
  fprintf(f, "        else {\n");
  fprintf(f, "            double da = valtype(a) == VALFLOAT ? valtofloat(a) : "
             "(double)valtoint(a);\n");
  fprintf(f, "            double db = valtype(b) == VALFLOAT ? valtofloat(b) : "
             "(double)valtoint(b);\n");
  fprintf(f, "            PUSH(valfloat(da < db ? da : db));\n");
  fprintf(f, "        }\n");
  fprintf(
      f,
      "        valfree(&a); valfree(&b); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"max\") == 0 || strcmp(name, \"Maximum\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue b = POP(); AKSValue a = POP();\n");
  fprintf(
      f,
      "        if (valtype(a) == VALINT && valtype(b) == VALINT) "
      "PUSH(valint(valtoint(a) > valtoint(b) ? valtoint(a) : valtoint(b)));\n");
  fprintf(f, "        else {\n");
  fprintf(f, "            double da = valtype(a) == VALFLOAT ? valtofloat(a) : "
             "(double)valtoint(a);\n");
  fprintf(f, "            double db = valtype(b) == VALFLOAT ? valtofloat(b) : "
             "(double)valtoint(b);\n");
  fprintf(f, "            PUSH(valfloat(da > db ? da : db));\n");
  fprintf(f, "        }\n");
  fprintf(
      f,
      "        valfree(&a); valfree(&b); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"pop\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arr = POP();\n");
  fprintf(
      f, "        if (valtype(arr) != VALARR) { valfree(&arr); return -1; }\n");
  fprintf(f, "        if (valtoarr(arr)->count == 0) PUSH(valnull());\n");
  fprintf(f, "        else { AKSValue popped = "
             "valtoarr(arr)->items[valtoarr(arr)->count - 1]; "
             "valtoarr(arr)->count--; PUSH(popped); }\n");
  fprintf(f, "        valfree(&arr); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"insert\") == 0) {\n");
  fprintf(f, "        if (argc != 3) return -1;\n");
  fprintf(f, "        AKSValue val = POP();\n");
  fprintf(f, "        AKSValue idxval = POP();\n");
  fprintf(f, "        AKSValue arr = POP();\n");
  fprintf(
      f,
      "        if (valtype(arr) != VALARR || valtype(idxval) != VALINT) {\n");
  fprintf(f, "            valfree(&val); valfree(&idxval); valfree(&arr); "
             "return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int64_t idx = valtoint(idxval);\n");
  fprintf(f, "        AKSArray *a = valtoarr(arr);\n");
  fprintf(f, "        if (idx < 0 || idx > a->count) {\n");
  fprintf(f, "            valfree(&val); valfree(&idxval); valfree(&arr); "
             "return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (a->count >= a->capacity) {\n");
  fprintf(
      f, "            a->capacity = a->capacity == 0 ? 4 : a->capacity * 2;\n");
  fprintf(f, "            a->items = realloc(a->items, a->capacity * "
             "sizeof(AKSValue));\n");
  fprintf(f, "        }\n");
  fprintf(f, "        for (int i = a->count; i > idx; i--) {\n");
  fprintf(f, "            a->items[i] = a->items[i - 1];\n");
  fprintf(f, "        }\n");
  fprintf(f, "        a->items[idx] = valcopy(val);\n");
  fprintf(f, "        a->count++;\n");
  fprintf(f, "        PUSH(valnull());\n");
  fprintf(f, "        valfree(&val); valfree(&idxval); valfree(&arr);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");
  fprintf(f, "    if (strcmp(name, \"remove\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue idxval = POP();\n");
  fprintf(f, "        AKSValue arr = POP();\n");
  fprintf(
      f,
      "        if (valtype(arr) != VALARR || valtype(idxval) != VALINT) {\n");
  fprintf(f, "            valfree(&idxval); valfree(&arr); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int64_t idx = valtoint(idxval);\n");
  fprintf(f, "        AKSArray *a = valtoarr(arr);\n");
  fprintf(f, "        if (idx < 0 || idx >= a->count) {\n");
  fprintf(f, "            valfree(&idxval); valfree(&arr); return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue removed = a->items[idx];\n");
  fprintf(f, "        for (int i = idx; i < a->count - 1; i++) {\n");
  fprintf(f, "            a->items[i] = a->items[i + 1];\n");
  fprintf(f, "        }\n");
  fprintf(f, "        a->count--;\n");
  fprintf(f, "        PUSH(removed);\n");
  fprintf(f, "        valfree(&idxval); valfree(&arr);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"simdadd\") == 0 || strcmp(name, "
             "\"simdmul\") == 0 ||\n");
  fprintf(f, "        strcmp(name, \"simdsub\") == 0 || strcmp(name, "
             "\"simddiv\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue arg2 = POP();\n");
  fprintf(f, "        AKSValue arg1 = POP();\n");
  fprintf(
      f, "        if (valtype(arg1) != VALARR || valtype(arg2) != VALARR) {\n");
  fprintf(f, "            valfree(&arg1); valfree(&arg2); *stacktopptr = "
             "stacktop; return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (valtoarr(arg1)->count != valtoarr(arg2)->count) {\n");
  fprintf(f, "            valfree(&arg1); valfree(&arg2); *stacktopptr = "
             "stacktop; return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int size = valtoarr(arg1)->count;\n");
  fprintf(f, "        AKSValue resultval = valarr(size);\n");
  fprintf(f, "        valtoarr(resultval)->count = size;\n");
  fprintf(f, "        int op = 0;\n");
  fprintf(f, "        if (strcmp(name, \"simdmul\") == 0) op = 1;\n");
  fprintf(f, "        else if (strcmp(name, \"simdsub\") == 0) op = 2;\n");
  fprintf(f, "        else if (strcmp(name, \"simddiv\") == 0) op = 3;\n");
  fprintf(f, "        double *adata = malloc(size * sizeof(double));\n");
  fprintf(f, "        double *bdata = malloc(size * sizeof(double));\n");
  fprintf(f, "        double *cdata = malloc(size * sizeof(double));\n");
  fprintf(f, "        for (int i = 0; i < size; i++) {\n");
  fprintf(f, "            AKSValue va = valtoarr(arg1)->items[i];\n");
  fprintf(f, "            AKSValue vb = valtoarr(arg2)->items[i];\n");
  fprintf(f, "            adata[i] = valtype(va) == VALFLOAT ? valtofloat(va) "
             ": (double)valtoint(va);\n");
  fprintf(f, "            bdata[i] = valtype(vb) == VALFLOAT ? valtofloat(vb) "
             ": (double)valtoint(vb);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        int simd_pos = 0;\n");
  fprintf(f, "#if defined(__AVX2__)\n");
  fprintf(f, "        int avxlimit = (size / 4) * 4;\n");
  fprintf(f, "        for (int i = 0; i < avxlimit; i += 4) {\n");
  fprintf(f, "            __m256d va = _mm256_loadu_pd(&adata[i]);\n");
  fprintf(f, "            __m256d vb = _mm256_loadu_pd(&bdata[i]);\n");
  fprintf(f, "            __m256d vc;\n");
  fprintf(f, "            if (op == 0) vc = _mm256_add_pd(va, vb);\n");
  fprintf(f, "            else if (op == 1) vc = _mm256_mul_pd(va, vb);\n");
  fprintf(f, "            else if (op == 2) vc = _mm256_sub_pd(va, vb);\n");
  fprintf(f, "            else vc = _mm256_div_pd(va, vb);\n");
  fprintf(f, "            _mm256_storeu_pd(&cdata[i], vc);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        simd_pos = avxlimit;\n");
  fprintf(f, "#endif\n");
  fprintf(f, "#if defined(__SSE2__) || defined(_M_X64) || defined(_M_IX86)\n");
  fprintf(f,
          "        int sselimit = ((size - simd_pos) / 2) * 2 + simd_pos;\n");
  fprintf(f, "        for (int i = simd_pos; i < sselimit; i += 2) {\n");
  fprintf(f, "            __m128d va = _mm_loadu_pd(&adata[i]);\n");
  fprintf(f, "            __m128d vb = _mm_loadu_pd(&bdata[i]);\n");
  fprintf(f, "            __m128d vc;\n");
  fprintf(f, "            if (op == 0) vc = _mm_add_pd(va, vb);\n");
  fprintf(f, "            else if (op == 1) vc = _mm_mul_pd(va, vb);\n");
  fprintf(f, "            else if (op == 2) vc = _mm_sub_pd(va, vb);\n");
  fprintf(f, "            else vc = _mm_div_pd(va, vb);\n");
  fprintf(f, "            _mm_storeu_pd(&cdata[i], vc);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        simd_pos = sselimit;\n");
  fprintf(f, "#endif\n");
  fprintf(f, "        for (int i = simd_pos; i < size; i++) {\n");
  fprintf(f, "            if (op == 0) cdata[i] = adata[i] + bdata[i];\n");
  fprintf(f, "            else if (op == 1) cdata[i] = adata[i] * bdata[i];\n");
  fprintf(f, "            else if (op == 2) cdata[i] = adata[i] - bdata[i];\n");
  fprintf(f, "            else cdata[i] = adata[i] / bdata[i];\n");
  fprintf(f, "        }\n");
  fprintf(f, "        for (int i = 0; i < size; i++) {\n");
  fprintf(f,
          "            valtoarr(resultval)->items[i] = valfloat(cdata[i]);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        free(adata); free(bdata); free(cdata);\n");
  fprintf(f, "        PUSH(resultval);\n");
  fprintf(f, "        valfree(&arg1); valfree(&arg2);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"print\") == 0 || strcmp(name, "
             "\"println\") == 0) {\n");
  fprintf(f, "        int isln = strcmp(name, \"println\") == 0;\n");
  fprintf(f, "        for (int i = 0; i < argc; i++) {\n");
  fprintf(f, "            AKSValue arg = stacktop[-argc + i];\n");
  fprintf(f, "            if (i > 0) printf(\" \");\n");
  fprintf(f, "            valprint(arg);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (isln) printf(\"\\n\");\n");
  fprintf(f, "        for (int i = 0; i < argc; i++) { AKSValue popped = "
             "POP(); valfree(&popped); }\n");
  fprintf(f, "        PUSH(valnull()); *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"fields\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        if (valtype(arg) != VALSTRUCT || !valtoobj(arg)) {\n");
  fprintf(f, "            PUSH(valarr(0));\n");
  fprintf(f, "        } else {\n");
  fprintf(f, "            AKSStruct *s = valtoobj(arg);\n");
  fprintf(f, "            AKSValue arr = valarr(s->fieldcount);\n");
  fprintf(f, "            valtoarr(arr)->count = s->fieldcount;\n");
  fprintf(f, "            for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(
      f,
      "                valtoarr(arr)->items[i] = valstr(s->fieldnames[i]);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            PUSH(arr);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        valfree(&arg);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"hasfield\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue fnameval = POP();\n");
  fprintf(f, "        AKSValue structval = POP();\n");
  fprintf(f, "        int has = 0;\n");
  fprintf(f, "        if (valtype(structval) == VALSTRUCT && "
             "valtoobj(structval) && valtype(fnameval) == VALSTR) {\n");
  fprintf(f, "            AKSStruct *s = valtoobj(structval);\n");
  fprintf(f, "            for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "                if (strcmp(s->fieldnames[i], "
             "valtostrptr(fnameval)->data) == 0) {\n");
  fprintf(f, "                    has = 1; break;\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(valbool(has));\n");
  fprintf(f, "        valfree(&fnameval); valfree(&structval);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"getfield\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue fnameval = POP();\n");
  fprintf(f, "        AKSValue structval = POP();\n");
  fprintf(f, "        AKSValue result = valnull();\n");
  fprintf(f, "        if (valtype(structval) == VALSTRUCT && "
             "valtoobj(structval) && valtype(fnameval) == VALSTR) {\n");
  fprintf(f, "            AKSStruct *s = valtoobj(structval);\n");
  fprintf(f, "            for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "                if (strcmp(s->fieldnames[i], "
             "valtostrptr(fnameval)->data) == 0) {\n");
  fprintf(f, "                    result = valcopy(s->fieldvals[i]); break;\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(result);\n");
  fprintf(f, "        valfree(&fnameval); valfree(&structval);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"setfield\") == 0) {\n");
  fprintf(f, "        if (argc != 3) return -1;\n");
  fprintf(f, "        AKSValue val = POP();\n");
  fprintf(f, "        AKSValue fnameval = POP();\n");
  fprintf(f, "        AKSValue structval = POP();\n");
  fprintf(f, "        if (valtype(structval) == VALSTRUCT && "
             "valtoobj(structval) && valtype(fnameval) == VALSTR) {\n");
  fprintf(f, "            AKSStruct *s = valtoobj(structval);\n");
  fprintf(f, "            int found = -1;\n");
  fprintf(f, "            for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "                if (strcmp(s->fieldnames[i], "
             "valtostrptr(fnameval)->data) == 0) {\n");
  fprintf(f, "                    found = i; break;\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (found >= 0) {\n");
  fprintf(f, "                valfree(&s->fieldvals[found]);\n");
  fprintf(f, "                s->fieldvals[found] = valcopy(val);\n");
  fprintf(f, "            } else {\n");
  fprintf(f, "                s->fieldnames = realloc(s->fieldnames, "
             "(s->fieldcount + 1) * sizeof(char*));\n");
  fprintf(f, "                s->fieldvals = realloc(s->fieldvals, "
             "(s->fieldcount + 1) * sizeof(AKSValue));\n");
  fprintf(f, "                s->fieldnames[s->fieldcount] = "
             "strdup(valtostrptr(fnameval)->data);\n");
  fprintf(f, "                s->fieldvals[s->fieldcount] = valcopy(val);\n");
  fprintf(f, "                s->fieldcount++;\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(valnull());\n");
  fprintf(f,
          "        valfree(&val); valfree(&fnameval); valfree(&structval);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"getfn\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        AKSValue result = valnull();\n");
  fprintf(f, "        if (valtype(arg) == VALSTR) {\n");
  fprintf(f, "            for (int i = 0; i < gfncount; i++) {\n");
  fprintf(f, "                if (strcmp(gfnnames[i], valtostrptr(arg)->data) "
             "== 0) {\n");
  fprintf(f, "                    result = valfn(i); break;\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(result);\n");
  fprintf(f, "        valfree(&arg);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"fnname\") == 0) {\n");
  fprintf(f, "        if (argc != 1) return -1;\n");
  fprintf(f, "        AKSValue arg = POP();\n");
  fprintf(f, "        AKSValue result = valnull();\n");
  fprintf(f, "        if (valtype(arg) == VALFN) {\n");
  fprintf(f,
          "            if (valtofn(arg) >= 0 && valtofn(arg) < gfncount) {\n");
  fprintf(f, "                result = valstr(gfnnames[valtofn(arg)]);\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(result);\n");
  fprintf(f, "        valfree(&arg);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"globals\") == 0) {\n");
  fprintf(f, "        if (argc != 0) return -1;\n");
  fprintf(f, "        AKSValue arr = valarr(globalcount);\n");
  fprintf(f, "        valtoarr(arr)->count = globalcount;\n");
  fprintf(f, "        for (int i = 0; i < globalcount; i++) {\n");
  fprintf(f,
          "            valtoarr(arr)->items[i] = valstr(globals[i].name);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        PUSH(arr);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"channew\") == 0) {\n");
  fprintf(f, "        if (argc > 1) return -1;\n");
  fprintf(f, "        int capacity = 1;\n");
  fprintf(f, "        if (argc == 1) {\n");
  fprintf(f, "            AKSValue arg = POP();\n");
  fprintf(f, "            if (valtype(arg) == VALINT) capacity = "
             "(int)valtoint(arg);\n");
  fprintf(f, "            valfree(&arg);\n");
  fprintf(f, "        }\n");
  fprintf(f, "        AKSValue chanval = valchannel(aotchannew(capacity));\n");
  fprintf(f, "        PUSH(chanval);\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  fprintf(f, "    if (strcmp(name, \"chansend\") == 0) {\n");
  fprintf(f, "        if (argc != 2) return -1;\n");
  fprintf(f, "        AKSValue val = POP();\n");
  fprintf(f, "        AKSValue chanval = POP();\n");
  fprintf(f, "        if (valtype(chanval) != VALCHANNEL) {\n");
  fprintf(f, "            valfree(&val); valfree(&chanval);\n");
  fprintf(f, "            return -1;\n");
  fprintf(f, "        }\n");
  fprintf(f, "        aotchansend((AOTChannel*)valtochan(chanval), val);\n");
  fprintf(f, "        valfree(&val); valfree(&chanval);\n");
  fprintf(f, "        PUSH(valnull());\n");
  fprintf(f, "        *stacktopptr = stacktop; return 1;\n");
  fprintf(f, "    }\n");

  AotEmitStdlibTailAndCall(f);

  // Output forward declarations for all compiled AKS user functions
  for (int i = 0; i < c->fncount; i++) {
    fprintf(f, "static AKSValue fn_%d(AKSValue *args, int argc);\n", i);
  }
  MIRModule *mir = (MIRModule *)c->mir_mod;
  int *mir_eligible =
      c->fncount > 0 ? (int *)calloc((size_t)c->fncount, sizeof(int)) : NULL;
  const MIRFunc **mir_funcs =
      c->fncount > 0 ? (const MIRFunc **)calloc((size_t)c->fncount,
                                                sizeof(const MIRFunc *))
                     : NULL;
  if (mir && mir_eligible && mir_funcs) {
    for (int i = 0; i < c->fncount; i++) {
      FnProto *fn = c->fns[i];
      if (!fn)
        continue;
      const MIRFunc *mfn = AotFindMIRFunc(mir, fn->name);
      if (AotCanLowerFuncScalarMIR(fn, mfn)) {
        mir_eligible[i] = 1;
        mir_funcs[i] = mfn;
      }
    }
    int changed_elig = 1;
    while (changed_elig) {
      changed_elig = 0;
      for (int i = 0; i < c->fncount; i++) {
        if (!mir_eligible[i])
          continue;
        const MIRFunc *mfn = mir_funcs[i];
        for (int b = 0; b < mfn->block_count && mir_eligible[i]; b++) {
          const MIRBlock *bb = &mfn->blocks[b];
          for (int k = 0; k < bb->inst_count; k++) {
            const MIRInst *in = &bb->insts[k];
            if (in->op == MIR_CALL) {
              int tid = AotFindFnIndex(c, in->sval);
              if (tid >= 0 && (!mir_eligible[tid] || !mir_funcs[tid] ||
                               mir_funcs[tid]->param_count != in->argc)) {
                mir_eligible[i] = 0;
                changed_elig = 1;
                break;
              }
            }
          }
        }
      }
    }
    for (int i = 0; i < c->fncount; i++) {
      if (!mir_eligible[i])
        continue;
      const MIRFunc *mfn = mir_funcs[i];
      fprintf(f, "static %s aot_mir_%d(", AotCTypeFromMIR(mfn->ret_ty.kind),
              c->fns[i]->id);
      for (int p = 0; p < mfn->param_count && p < mfn->local_count; p++) {
        fprintf(f, "%s%s", p ? ", " : "",
                AotCTypeFromMIR(mfn->locals[p].ty.kind));
      }
      if (mfn->param_count == 0)
        fprintf(f, "void");
      fprintf(f, ");\n");
    }
  }
  fprintf(f, "\n");

  // dynamic call helper
  fprintf(
      f, "AKSValue calldynamic(AKSValue callee, AKSValue *args, int argc) {\n");
  fprintf(f, "    if (valtype(callee) == VALFN) {\n");
  fprintf(f, "        switch (valtofn(callee)) {\n");
  for (int i = 0; i < c->fncount; i++) {
    fprintf(f, "            case %d: return fn_%d(args, argc);\n", i, i);
  }
  fprintf(f, "            default: break;\n");
  fprintf(f, "        }\n");
  fprintf(f, "    } else if (valtype(callee) == VALSTR) {\n");
  fprintf(
      f, "        return callstdlib(valtostrptr(callee)->data, args, argc);\n");
  fprintf(f, "    } else if (valtype(callee) == VALBOUNDMETHOD) {\n");
  fprintf(f, "        AKSValue receiver = "
             "valcopy(*valtoboundmethod(callee)->receiver);\n");
  fprintf(f, "        const char *methodname = valtoboundmethod(callee)->name;\n");
  fprintf(f, "        AKSStruct *s = valtoobj(receiver);\n");
  fprintf(f, "        AKSValue targetfn = valnull(); int has_target = 0;\n");
  fprintf(f, "        for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "            if (strcmp(s->fieldnames[i], methodname) == 0 && "
             "valtype(s->fieldvals[i]) == VALFN) { targetfn = s->fieldvals[i]; "
             "has_target = 1; break; }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (!has_target) {\n");
  fprintf(
      f,
      "            for (int i = 0; i < s->fieldcount && !has_target; i++) {\n");
  fprintf(f, "                if (strncmp(s->fieldnames[i], \"$vtable_\", 8) "
             "== 0 && valtype(s->fieldvals[i]) == VALSTRUCT && "
             "valtoobj(s->fieldvals[i])) {\n");
  fprintf(f,
          "                    AKSStruct *vt = valtoobj(s->fieldvals[i]);\n");
  fprintf(f,
          "                    for (int j = 0; j < vt->fieldcount; j++) {\n");
  fprintf(f, "                        if (strcmp(vt->fieldnames[j], "
             "methodname) == 0 && valtype(vt->fieldvals[j]) == VALFN) { "
             "targetfn = vt->fieldvals[j]; has_target = 1; break; }\n");
  fprintf(f, "                    }\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "        }\n");
  fprintf(f, "        if (!has_target) { int mid = aot_lookup_method_fnid(s->typename, methodname); if (mid >= 0) { targetfn = valfn(mid); has_target = 1; } }\n");
  fprintf(f, "        if (has_target) {\n");
  fprintf(f, "            AKSValue sargs[8]; AKSValue *newargs = (argc + 1 <= 8) ? sargs : malloc((argc + 1) * sizeof(AKSValue));\n");
  fprintf(f, "            newargs[0] = valcopy(receiver); for (int i = 0; i < argc; i++) newargs[i + 1] = valcopy(args[i]);\n");
  fprintf(f, "            AKSValue ret = calldynamic(targetfn, newargs, argc + 1);\n");
  fprintf(f, "            for (int i = 0; i < argc + 1; i++) valfree(&newargs[i]);\n");
  fprintf(f, "            if (newargs != sargs) free(newargs);\n");
  /* methodname borrowed from boundmethod */
  fprintf(f, "            valfree(&receiver);\n");
  fprintf(f, "            return ret;\n");
  fprintf(f, "        } else {\n");
  fprintf(f, "            AKSValue arr = valarr(argc);\n");
  fprintf(f, "            valtoarr(arr)->count = argc;\n");
  fprintf(f, "            for (int i = 0; i < argc; i++) {\n");
  fprintf(f, "                valtoarr(arr)->items[i] = valcopy(args[i]);\n");
  fprintf(f, "            }\n");
  fprintf(f, "            int mmfound = -1;\n");
  fprintf(f, "            for (int i = 0; i < s->fieldcount; i++) {\n");
  fprintf(f, "                if (strcmp(s->fieldnames[i], \"methodmissing\") "
             "== 0) {\n");
  fprintf(f, "                    mmfound = i; break;\n");
  fprintf(f, "                }\n");
  fprintf(f, "            }\n");
  fprintf(f, "            if (mmfound >= 0 && valtype(s->fieldvals[mmfound]) "
             "== VALFN) {\n");
  fprintf(f, "                AKSValue mmfn = s->fieldvals[mmfound];\n");
  fprintf(f, "                AKSValue mmargs[3];\n");
  fprintf(f, "                mmargs[0] = receiver;\n");
  fprintf(f, "                mmargs[1] = valstr(methodname);\n");
  fprintf(f, "                mmargs[2] = arr;\n");
  fprintf(f, "                AKSValue ret = calldynamic(mmfn, mmargs, 3);\n");
  fprintf(f, "                /* borrowed */\n");
  fprintf(f, "                valfree(&mmargs[1]);\n");
  fprintf(f, "                valfree(&mmargs[2]);\n");
  fprintf(f, "                valfree(&receiver);\n");
  fprintf(f, "                return ret;\n");
  fprintf(f, "            }\n");

  fprintf(f, "            valfree(&arr);\n");
  fprintf(f, "            valfree(&receiver);\n");
  fprintf(f, "            return valnull();\n");
  fprintf(f, "        }\n");
  fprintf(f, "    }\n");
  fprintf(f, "    return valnull();\n");
  fprintf(f, "}\n\n");

  // Translate and output all functions
  for (int fidx = 0; fidx < c->fncount; fidx++) {
    FnProto *fn = c->fns[fidx];
    fprintf(f, "// Function: %s\n", fn->name);
    if (mir_eligible && mir_eligible[fidx] && mir_funcs && mir_funcs[fidx]) {
      AotEmitMIRFuncPair(f, c, fn, mir_funcs[fidx]);
      continue;
    }
    if (fn->id != 0 && fn->chunk.count == 0) {
      fprintf(f, "static AKSValue fn_%d(AKSValue *args, int argc) {\n", fn->id);
      fprintf(f, "    return callstdlib(\"%s\", args, argc);\n", fn->name);
      fprintf(f, "}\n\n");
      continue;
    }
    fprintf(f, "static AKSValue fn_%d(AKSValue *args, int argc) {\n", fn->id);

    // analyze stack depths
    int *depths = malloc(fn->chunk.count * sizeof(int));
    for (int i = 0; i < fn->chunk.count; i++)
      depths[i] = -1;

    int max_iters = fn->chunk.count + 256;
    depths[0] = 0;
    int changed = 1;
    int iter = 0;
    uint8_t *is_jt = calloc((size_t)(fn->chunk.count > 0 ? fn->chunk.count : 1), 1);
    int has_defers = 0;
    while (changed) {
      iter++;
      if (iter > max_iters) {
        break;
      }
      changed = 0;
      int ip = 0;
      while (ip < fn->chunk.count) {
        int currentdepth = depths[ip];
        if (currentdepth == -1) {
          uint8_t op = fn->chunk.code[ip];
          ip += AotGetInstrLen(op, &fn->chunk.code[ip]);
          continue;
        }
        uint8_t op = fn->chunk.code[ip];
        int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
        int nextdepth =
            currentdepth + AotGetStackEffect(op, &fn->chunk.code[ip]);

        if (op != OPJUMP && op != OPRETURN && op != OPRETURNVAL &&
            op != OPDEFERRET && op != OPHALT && op != OPTHROW &&
            op != OPTAILCALL) {
          if (ip + len < fn->chunk.count && depths[ip + len] != nextdepth) {
            depths[ip + len] = nextdepth;
            changed = 1;
          }
        }

        if (op == OPDEFERPUSH || op == OPERRDEFERPUSH) has_defers = 1;
        if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL ||
            op == OPCOALESCE || op == OPTRYPUSH ||
            op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
          int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
          int target = ip + len + offset;
          int targetdepth =
              (op == OPJUMP || op == OPDEFERPUSH || op == OPERRDEFERPUSH)
                  ? currentdepth
                  : ((op == OPTRYPUSH) ? (currentdepth + 1) : nextdepth);
          if (target >= 0 && target < fn->chunk.count) is_jt[target] = 1;
          if (target >= 0 && target < fn->chunk.count &&
              depths[target] != targetdepth) {
            depths[target] = targetdepth;
            changed = 1;
          }
        }
        ip += len;
      }
    }

    int maxstackdepth = 0;
    for (int i = 0; i < fn->chunk.count; i++) {
      if (depths[i] > maxstackdepth)
        maxstackdepth = depths[i];
    }
    int numregs = maxstackdepth + 8;
    if (numregs < 8)
      numregs = 8;
    if (has_defers)
      fprintf(f, "    int def_lbls[64]; uint8_t def_err[64]; int def_cnt = 0, def_min = 0, def_unwind = 0, def_rethrow = 0;\n");

    // parameters to locals
    int maxlocalslot = GetMaxLocalSlot(fn);
    for (int i = 0; i <= maxlocalslot; i++) {
      if (i < fn->paramcount) {
        fprintf(f,
                "    AKSValue local_%d = (%d < argc) ? valcopy(args[%d]) : "
                "valnull();\n",
                i, i, i);
      } else {
        fprintf(f, "    AKSValue local_%d = valnull();\n", i);
      }
    }

    // pre-declare evaluation stack register variables sized to analyzed depth
    fprintf(f, "    AKSValue r0");
    for (int i = 1; i < numregs; i++)
      fprintf(f, ", r%d", i);
    fprintf(f, ";\n");
    for (int i = 0; i < numregs; i++)
      fprintf(f, "    r%d = valnull();\n", i);

    fprintf(f, "    int vtop = 0;\n");
    fprintf(f, "    #define FREESTACKFROM(start) do { ");
    for (int i = 0; i < numregs; i++) {
      fprintf(f, "if ((start) <= %d) { valfree(&r%d); r%d = valnull(); } ", i,
              i, i);
    }
    fprintf(f, "} while(0)\n\n");

    // translate instructions linearly
    int ip = 0;
    while (ip < fn->chunk.count) {
      uint8_t op = fn->chunk.code[ip];
      int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
      int d = depths[ip];

      fprintf(f, "label_%d:\n", ip);

      if (d == -1) {
        // unreachable instruction
        ip += len;
        continue;
      }

      switch (op) {
      case OPHALT:
        fprintf(f, "    goto cleanupfn%d;\n", fn->id);
        break;
      case OPPUSHINT: {
        int64_t val = 0;
        for (int k = 0; k < 8; k++)
          val = (val << 8) | fn->chunk.code[ip + 1 + k];
        fprintf(f, "    r%d = valint(%lld);\n", d, (long long)val);
        break;
      }
      case OPPUSHFLOAT: {
        uint64_t bits = 0;
        for (int k = 0; k < 8; k++)
          bits = (bits << 8) | fn->chunk.code[ip + 1 + k];
        double dval;
        memcpy(&dval, &bits, 8);
        fprintf(f, "    r%d = valfloat(%g);\n", d, dval);
        break;
      }
      case OPPUSHSTR: {
        uint16_t sid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    r%d = valstr(strpool[%d]);\n", d, sid);
        break;
      }
      case OPPUSHBOOL: {
        uint8_t val = fn->chunk.code[ip + 1];
        fprintf(f, "    r%d = valbool(%d);\n", d, val);
        break;
      }
      case OPPUSHNULL:
        fprintf(f, "    r%d = valnull();\n", d);
        break;
      case OPLOAD: {
        uint16_t slot = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    r%d = valcopy(local_%d);\n", d, slot);
        break;
      }
      case OPLOADGLOBAL: {
        uint16_t gsid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    r%d = getglobal(%d);\n", d, gsid);
        break;
      }
      case OPSTORE: {
        uint16_t slot = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    valfree(&local_%d); local_%d = r%d; r%d = valnull();\n", slot, slot,
                d - 1, d - 1);
        break;
      }
      case OPSTOREGLOBAL: {
        uint16_t gsid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    setglobal(%d, r%d); r%d = valnull();\n", gsid, d - 1, d - 1);
        break;
      }
      case OPDUP:
        fprintf(f, "    r%d = valcopy(r%d);\n", d, d - 1);
        break;
      case OPPOP:
        fprintf(f, "    valfree(&r%d);\n", d - 1);
        break;
      case OPPRINTLN:
        fprintf(f, "    valprintln(r%d); valfree(&r%d);\n", d - 1, d - 1);
        break;
      case OPINPUTSTR: {
        uint16_t sid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    {\n");
        fprintf(f, "        char buf[1024];\n");
        fprintf(
            f,
            "        if (!fgets(buf, sizeof(buf), stdin)) buf[0] = '\\0';\n");
        fprintf(f, "        size_t len = strlen(buf);\n");
        fprintf(f, "        if (len > 0 && buf[len - 1] == '\\n') {\n");
        fprintf(f, "            buf[len - 1] = '\\0';\n");
        fprintf(f, "            if (len > 1 && buf[len - 2] == '\\r') buf[len "
                   "- 2] = '\\0';\n");
        fprintf(f, "        }\n");
        fprintf(f, "        setglobal(%d, valstr(buf));\n", sid);
        fprintf(f, "    }\n");
        break;
      }
      case OPADD:
        fprintf(f,
                "    { AKSValue res = valadd(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPSUB:
        fprintf(f,
                "    { AKSValue res = valsub(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPMUL:
        fprintf(f,
                "    { AKSValue res = valmul(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPDIV:
        fprintf(f,
                "    { AKSValue res = valdiv(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPMOD:
        fprintf(f,
                "    { AKSValue res = valmod(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPSHL:
        fprintf(f,
                "    { AKSValue res = valint(valtoint(r%d) << valtoint(r%d)); "
                "valfree(&r%d); valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPSHR:
        fprintf(f,
                "    { AKSValue res = valint(valtoint(r%d) >> valtoint(r%d)); "
                "valfree(&r%d); valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPBITAND:
        fprintf(f,
                "    { AKSValue res = valint(valtoint(r%d) & valtoint(r%d)); "
                "valfree(&r%d); valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPBITOR:
        fprintf(f,
                "    { AKSValue res = valint(valtoint(r%d) | valtoint(r%d)); "
                "valfree(&r%d); valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPBITXOR:
        fprintf(f,
                "    { AKSValue res = valint(valtoint(r%d) ^ valtoint(r%d)); "
                "valfree(&r%d); valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPBITNOT:
        fprintf(f,
                "    { AKSValue res = valint(~valtoint(r%d)); valfree(&r%d); "
                "r%d = res; }\n",
                d - 1, d - 1, d - 1);
        break;
      case OPTYPEOF:
        fprintf(f,
                "    { AKSValue res = valtypeof(r%d); valfree(&r%d); r%d = "
                "res; }\n",
                d - 1, d - 1, d - 1);
        break;
      case OPAPPLY: {
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue arrval = r%d;\n", d - 2);
        fprintf(f, "        AKSValue calleeval = r%d;\n", d - 1);
        fprintf(f, "        if (valtype(arrval) != VALARR) { \n");
        fprintf(f, "            fprintf(stderr, \"Runtime error: apply "
                   "argument must be an array\\n\");\n");
        fprintf(f, "            exit(1);\n");
        fprintf(f, "        }\n");
        fprintf(f, "        AKSValue ret = calldynamic(calleeval, "
                   "valtoarr(arrval)->items, valtoarr(arrval)->count);\n");
        fprintf(f, "        valfree(&arrval);\n");
        fprintf(f, "        valfree(&calleeval);\n");
        fprintf(f, "        r%d = ret;\n", d - 2);
        fprintf(f, "    }\n");
        break;
      }
      case OPRESTARGS: {
        uint8_t paramidx = fn->chunk.code[ip + 1];
        fprintf(f, "    {\n");
        fprintf(f, "        int count = argc - %d;\n", paramidx);
        fprintf(f, "        if (count < 0) count = 0;\n");
        fprintf(f, "        AKSValue arrval = valarr(count);\n");
        fprintf(f, "        valtoarr(arrval)->count = count;\n");
        fprintf(f, "        for (int i = 0; i < count; i++) {\n");
        fprintf(
            f,
            "            valtoarr(arrval)->items[i] = valcopy(args[%d + i]);\n",
            paramidx);
        fprintf(f, "        }\n");
        fprintf(f, "        valfree(&local_%d);\n", paramidx);
        fprintf(f, "        local_%d = arrval;\n", paramidx);
        fprintf(f, "    }\n");
        break;
      }
      case OPLT:
        fprintf(f,
                "    { AKSValue res = vallt(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPGT:
        fprintf(f,
                "    { AKSValue res = valgt(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPLTE:
        fprintf(f,
                "    { AKSValue res = vallte(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPGTE:
        fprintf(f,
                "    { AKSValue res = valgte(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPEQ:
        fprintf(f,
                "    { AKSValue res = valeq(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPNEQ:
        fprintf(f,
                "    { AKSValue res = valneq(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPAND:
        fprintf(f,
                "    { AKSValue res = valand(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPOR:
        fprintf(f,
                "    { AKSValue res = valor(r%d, r%d); valfree(&r%d); "
                "valfree(&r%d); r%d = res; }\n",
                d - 2, d - 1, d - 2, d - 1, d - 2);
        break;
      case OPNOT:
        fprintf(
            f,
            "    { AKSValue res = valnot(r%d); valfree(&r%d); r%d = res; }\n",
            d - 1, d - 1, d - 1);
        break;
      case OPNEG:
        fprintf(
            f,
            "    { AKSValue res = valneg(r%d); valfree(&r%d); r%d = res; }\n",
            d - 1, d - 1, d - 1);
        break;
      case OPJUMP: {
        int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
        fprintf(f, "    goto label_%d;\n", ip + len + offset);
        break;
      }
      case OPJUMPIFFALSE: {
        int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
        fprintf(f, "    {\n");
        fprintf(f, "        int truth = valistruthy(r%d);\n", d - 1);
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        fprintf(f, "        if (!truth) goto label_%d;\n", ip + len + offset);
        fprintf(f, "    }\n");
        break;
      }
      case OPJUMPIFNULL: {
        int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
        fprintf(f, "    if (valtype(r%d) == VALNULL) goto label_%d;\n", d - 1,
                ip + len + offset);
        break;
      }
      case OPCOALESCE: {
        int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
        fprintf(f,
                "    if (valtype(r%d) != VALNULL) goto label_%d; else "
                "valfree(&r%d);\n",
                d - 1, ip + len + offset, d - 1);
        break;
      }
      case OPCALL: {
        uint16_t fnid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        uint8_t argc = fn->chunk.code[ip + 3];
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue callargs[%d];\n", argc > 0 ? argc : 1);
        if (fnid == 65535) {
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc - 1 + k);
          }
          fprintf(f, "        AKSValue ret = calldynamic(r%d, callargs, %d);\n",
                  d - 1, argc);
          fprintf(f, "        valfree(&r%d);\n", d - 1);
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        valfree(&r%d);\n", d - argc - 1 + k);
          }
          fprintf(f, "        r%d = ret;\n", d - argc - 1);
        } else {
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc + k);
          }
          fprintf(f, "        AKSValue ret = fn_%d(callargs, %d);\n", fnid,
                  argc);
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        valfree(&r%d);\n", d - argc + k);
          }
          fprintf(f, "        r%d = ret;\n", d - argc);
        }
        fprintf(f, "    }\n");
        break;
      }
      case OPCALLDYNAMIC: {
        uint8_t argc = fn->chunk.code[ip + 1];
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue callargs[%d];\n", argc > 0 ? argc : 1);
        for (int k = 0; k < argc; k++) {
          fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc - 1 + k);
        }
        fprintf(f, "        AKSValue ret = calldynamic(r%d, callargs, %d);\n",
                d - 1, argc);
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        for (int k = 0; k < argc; k++) {
          fprintf(f, "        valfree(&r%d);\n", d - argc - 1 + k);
        }
        fprintf(f, "        r%d = ret;\n", d - argc - 1);
        fprintf(f, "    }\n");
        break;
      }
      case OPNEWARR: {
        uint16_t count = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        int actual_count = count & 0x7FFF;
        int is_stack = (count & 0x8000) != 0;
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue arr = valarr(%d);\n", actual_count);
        fprintf(f, "        valtoarr(arr)->count = %d;\n", actual_count);
        if (is_stack) {
          fprintf(f, "        valtoarr(arr)->isstack = 1;\n");
        }
        for (int k = 0; k < actual_count; k++) {
          fprintf(f, "        valtoarr(arr)->items[%d] = r%d;\n", k,
                  d - actual_count + k);
        }
        fprintf(f, "        r%d = arr;\n", d - actual_count);
        fprintf(f, "    }\n");
        break;
      }
      case OPARRGET:
        fprintf(f, "    r%d = valarrget(r%d, r%d);\n", d - 2, d - 2, d - 1);
        break;
      case OPARRSET:
        fprintf(f, "    r%d = valarrset(r%d, r%d, r%d);\n", d - 3, d - 3, d - 2,
                d - 1);
        break;
      case OPNEWSTRUCT: {
        uint16_t tid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    r%d = valstruct(strpool[%d]);\n", d, tid);
        break;
      }
      case OPGETFIELD: {
        uint16_t fid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        if (ip + len + 2 <= fn->chunk.count && !is_jt[ip + len] && fn->chunk.code[ip + len] == OPCALLDYNAMIC) {
          uint8_t argc = fn->chunk.code[ip + len + 1];
          fprintf(f, "    { AKSValue callargs[%d]; ", argc > 0 ? argc : 1);
          for (int k = 0; k < argc; k++) fprintf(f, "callargs[%d] = r%d; ", k, d - argc - 1 + k);
          fprintf(f, "AKSValue ret = aot_call_method(r%d, %d, callargs, %d); valfree(&r%d); ", d - 1, fid, argc, d - 1);
          for (int k = 0; k < argc; k++) fprintf(f, "valfree(&r%d); ", d - argc - 1 + k);
          fprintf(f, "r%d = ret; }\n", d - argc - 1);
          len += 2;
        } else {
          fprintf(f, "    r%d = valstructget(r%d, %d);\n", d - 1, d - 1, fid);
        }
        break;
      }
      case OPSETFIELD: {
        uint16_t fid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    r%d = valstructset(r%d, r%d, %d);\n", d - 2, d - 2,
                d - 1, fid);
        break;
      }
      case OPINC:
        fprintf(f, "    r%d = valinc(r%d);\n", d - 1, d - 1);
        break;
      case OPDEC:
        fprintf(f, "    r%d = valdec(r%d);\n", d - 1, d - 1);
        break;
      case OPPUSHFN: {
        uint16_t fnid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        fprintf(f, "    r%d = valfn(%d);\n", d, fnid);
        break;
      }
      case OPRANGE:
        fprintf(f, "    r%d = valrange(r%d, r%d);\n", d - 2, d - 2, d - 1);
        break;
      case OPCLONESTRUCT:
        fprintf(f, "    r%d = valclonestruct(r%d);\n", d - 1, d - 1);
        break;
      case OPTRYPUSH: {
        int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
        fprintf(f, "    if (aot_ensure_try()) {\n");
        fprintf(f, "        tryhandlers[tryhandlercount].vtop = vtop; tryhandlers[tryhandlercount].frame_ptr = &vtop; tryhandlers[tryhandlercount].def_base = %s;\n", has_defers ? "def_cnt" : "0");
        fprintf(f, "        if (setjmp(tryhandlers[tryhandlercount].buf) != 0) {\n");
        fprintf(f, "            vtop = tryhandlers[tryhandlercount].vtop; FREESTACKFROM(vtop); tryhandlercount--;\n");
        fprintf(f, "            r%d = gexception; gexception = valnull(); vtop++; goto label_%d;\n", d, ip + len + offset);
        fprintf(f, "        }\n");
        fprintf(f, "        tryhandlercount++;\n");
        fprintf(f, "    }\n");
        break;
      }
      case OPTRYPOP:
        fprintf(f, "    if (tryhandlercount > 0) tryhandlercount--;\n");
        break;
      case OPDEFERPUSH:
      case OPERRDEFERPUSH: {
        int32_t off = GetJumpOffset(op, &fn->chunk.code[ip]);
        fprintf(f, "    if (def_cnt < 64) { def_lbls[def_cnt] = %d; def_err[def_cnt++] = %d; }\n", ip + len + off, op == OPERRDEFERPUSH ? 1 : 0);
        break;
      }
      case OPDEFERPOP:
        fprintf(f, "    if (def_cnt > 0) def_cnt--;\n");
        break;
      case OPDEFERRET:
        fprintf(f, "    if (def_unwind) goto unwind_defers_%d;\n", fn->id);
        break;
      case OPTHROW:
        fprintf(f, "    gexception = r%d; r%d = valnull();\n", d - 1, d - 1);
        if (has_defers)
          fprintf(f, "    def_min = (tryhandlercount > 0 && tryhandlers[tryhandlercount-1].frame_ptr == &vtop) ? tryhandlers[tryhandlercount-1].def_base : 0; if (def_cnt > def_min) { def_rethrow = 1; goto unwind_defers_%d; }\n", fn->id);
        fprintf(f, "    if (tryhandlercount > 0) longjmp(tryhandlers[tryhandlercount - 1].buf, 1);\n");
        fprintf(f, "    fprintf(stderr, \"Unhandled exception: \"); valprintln(gexception); exit(1);\n");
        break;
      case OPCASTINT: fprintf(f, "    r%d = aot_cast_int(r%d);\n", d - 1, d - 1); break;
      case OPCASTFLOAT: fprintf(f, "    r%d = aot_cast_float(r%d);\n", d - 1, d - 1); break;
      case OPCASTBOOL: fprintf(f, "    r%d = aot_cast_bool(r%d);\n", d - 1, d - 1); break;
      case OPCASTSTR: fprintf(f, "    r%d = aot_cast_str(r%d);\n", d - 1, d - 1); break;
      case OPISERR: fprintf(f, "    r%d = aot_iserr(r%d);\n", d - 1, d - 1); break;
      case OPUNWRAP: fprintf(f, "    r%d = aot_unwrap(r%d);\n", d - 1, d - 1); break;
      case OPPRINTREPL: fprintf(f, "    valprintln(r%d); valfree(&r%d); r%d = valnull();\n", d - 1, d - 1, d - 1); break;
      case OPPUSHREF: { uint16_t slot = (fn->chunk.code[ip+1]<<8)|fn->chunk.code[ip+2]; fprintf(f, "    r%d = valcopy(local_%d);\n", d, slot); break; }
      case OPDEREF:
      case OP_STATIC_RELEASE: break;
      case OPNEWTUPLE: {
        uint16_t cnt = (uint16_t)(((fn->chunk.code[ip+1]<<8)|fn->chunk.code[ip+2]) & 0x7FFF);
        fprintf(f, "    { AKSValue arr = valarr(%d); valtoarr(arr)->count = %d; ", cnt, cnt);
        for (int k = 0; k < cnt; k++) fprintf(f, "valtoarr(arr)->items[%d] = r%d; r%d = valnull(); ", k, d - cnt + k, d - cnt + k);
        fprintf(f, "r%d = arr; }\n", d - cnt);
        break;
      }
      case OPRETURN:
        fprintf(f, "    goto cleanupfn%d;\n", fn->id);
        break;
      case OPRETURNVAL:
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue ret = valcopy(r%d);\n", d - 1);
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        fprintf(f, "        // Free local variables\n");
        for (int k = 0; k <= maxlocalslot; k++) {
          fprintf(f, "        valfree(&local_%d);\n", k);
        }
        fprintf(f, "        return ret;\n");
        fprintf(f, "    }\n");
        break;
      case OPTAILCALL: {
        uint16_t fnid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        uint8_t argc = fn->chunk.code[ip + 3];
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue callargs[%d];\n", argc > 0 ? argc : 1);
        if (fnid == 65535) {
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc - 1 + k);
          }
          fprintf(f, "        AKSValue ret = calldynamic(r%d, callargs, %d);\n",
                  d - 1, argc);
          fprintf(f, "        valfree(&r%d);\n", d - 1);
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        valfree(&r%d);\n", d - argc - 1 + k);
          }
          fprintf(f, "        // Free local variables\n");
          for (int k = 0; k <= maxlocalslot; k++) {
            fprintf(f, "        valfree(&local_%d);\n", k);
          }
          fprintf(f, "        return ret;\n");
        } else {
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc + k);
          }
          fprintf(f, "        AKSValue ret = fn_%d(callargs, %d);\n", fnid,
                  argc);
          for (int k = 0; k < argc; k++) {
            fprintf(f, "        valfree(&r%d);\n", d - argc + k);
          }
          // Free local variables
          for (int k = 0; k <= maxlocalslot; k++) {
            fprintf(f, "        valfree(&local_%d);\n", k);
          }
          fprintf(f, "        return ret;\n");
        }
        fprintf(f, "    }\n");
        break;
      }
      case OPSPAWN: {
        uint16_t fnid = (fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2];
        uint8_t argc = fn->chunk.code[ip + 3];
        fprintf(f, "    {\n");
        int safe_argc = (argc < 32) ? argc : 32;
        fprintf(f, "        SpawnThreadArgs *args = malloc(sizeof(SpawnThreadArgs));\n");
        fprintf(f, "        if (!args) abort();\n");
        fprintf(f, "        args->argc = %d;\n", safe_argc);
        if (fnid == 65535) {
          fprintf(f, "        AKSValue calleeval = r%d;\n", d - 1);
          fprintf(f, "        if (valtype(calleeval) != VALFN) {\n");
          fprintf(f, "            fprintf(stderr, \"Callee is not a "
                     "function\\\\n\");\n");
          fprintf(f, "            exit(1);\n");
          fprintf(f, "        }\n");
          fprintf(f, "        args->fnid = valtofn(calleeval);\n");
        } else {
          fprintf(f, "        args->fnid = %d;\n", fnid);
        }
        for (int k = 0; k < safe_argc; k++) {
          int baseidx = (fnid == 65535) ? (d - argc - 1) : (d - argc);
          fprintf(f, "        args->args[%d] = valcopy(r%d);\n", k,
                  baseidx + k);
        }
        fprintf(f, "        AOTTask *task = calloc(1, sizeof(AOTTask));\n");
        fprintf(f, "        task->refcount = 2;\n");
        fprintf(f, "        InitializeCriticalSection(&task->lock);\n");
        fprintf(f, "        InitializeConditionVariable(&task->cond);\n");
        fprintf(f, "        args->task = task;\n");
        fprintf(f, "        task->threadhandle = CreateThread(NULL, 0, "
                   "SpawnThreadProc, args, CREATE_SUSPENDED, NULL);\n");
        fprintf(f, "        ResumeThread(task->threadhandle);\n");
        if (fnid == 65535) {
          fprintf(f, "        valfree(&r%d);\n", d - 1);
        }
        for (int k = 0; k < argc; k++) {
          int baseidx = (fnid == 65535) ? (d - argc - 1) : (d - argc);
          fprintf(f, "        valfree(&r%d);\n", baseidx + k);
        }
        int destidx = (fnid == 65535) ? (d - argc - 1) : (d - argc);
        fprintf(f, "        AKSValue vtask = valtask(task);\n");
        fprintf(f, "        r%d = vtask;\n", destidx);
        fprintf(f, "    }\n");
        break;
      }
      case OPAWAIT: {
        fprintf(f, "    {\n");
        fprintf(f, "        AKSValue timeoutval = r%d;\n", d - 1);
        fprintf(f, "        AKSValue taskval = r%d;\n", d - 2);
        fprintf(f, "        if (valtype(taskval) != VALTASK) {\n");
        fprintf(f, "            fprintf(stderr, \"await operand is not a "
                   "task\\\\n\");\n");
        fprintf(f, "            exit(1);\n");
        fprintf(f, "        }\n");
        fprintf(f, "        AOTTask *t = (AOTTask*)valtotask(taskval);\n");
        fprintf(f, "        uint64_t t_ms = 0xFFFFFFFFFFFFFFFFULL;\n");
        fprintf(f, "        if (valtype(timeoutval) == VALINT) t_ms = "
                   "(uint64_t)valtoint(timeoutval);\n");
        fprintf(f, "        else if (valtype(timeoutval) == VALFLOAT) t_ms = "
                   "(uint64_t)valtofloat(timeoutval);\n");
        fprintf(f, "        AOTTask *curr = g_current_task;\n");
        fprintf(f, "        int timed_out = 0;\n");
        fprintf(f, "        uint64_t start_time = aot_get_time_ms();\n");
        fprintf(f, "        if (curr) {\n");
        fprintf(f, "            EnterCriticalSection(&curr->lock);\n");
        fprintf(f, "            curr->blocked_lock = &t->lock;\n");
        fprintf(f, "            curr->blocked_cond = &t->cond;\n");
        fprintf(f, "            LeaveCriticalSection(&curr->lock);\n");
        fprintf(f, "        }\n");
        fprintf(f, "        while (1) {\n");
        fprintf(f, "            if (curr) {\n");
        fprintf(f, "                EnterCriticalSection(&curr->lock);\n");
        fprintf(f, "                if (curr->cancelled) {\n");
        fprintf(f, "                    curr->cancelled = 0;\n");
        fprintf(f, "                    curr->blocked_lock = NULL;\n");
        fprintf(f, "                    curr->blocked_cond = NULL;\n");
        fprintf(f, "                    LeaveCriticalSection(&curr->lock);\n");
        fprintf(f, "                    aot_raise_cancelled();\n");
        fprintf(f, "                }\n");
        fprintf(f, "                LeaveCriticalSection(&curr->lock);\n");
        fprintf(f, "            }\n");
        fprintf(f, "            EnterCriticalSection(&t->lock);\n");
        fprintf(f, "            if (t->completed) {\n");
        fprintf(f, "                LeaveCriticalSection(&t->lock);\n");
        fprintf(f, "                break;\n");
        fprintf(f, "            }\n");
        fprintf(f, "            LeaveCriticalSection(&t->lock);\n");
        fprintf(f, "            if (t_ms != 0xFFFFFFFFFFFFFFFFULL) {\n");
        fprintf(f, "                uint64_t now = aot_get_time_ms();\n");
        fprintf(f, "                if (now - start_time >= t_ms) {\n");
        fprintf(f, "                    timed_out = 1;\n");
        fprintf(f, "                    break;\n");
        fprintf(f, "                }\n");
        fprintf(f, "            }\n");
        fprintf(f, "            sleepms(1);\n");
        fprintf(f, "        }\n");
        fprintf(f, "        if (curr) {\n");
        fprintf(f, "            EnterCriticalSection(&curr->lock);\n");
        fprintf(f, "            curr->blocked_lock = NULL;\n");
        fprintf(f, "            curr->blocked_cond = NULL;\n");
        fprintf(f, "            LeaveCriticalSection(&curr->lock);\n");
        fprintf(f, "        }\n");
        fprintf(f, "        if (timed_out) {\n");
        fprintf(f, "            gexception = valstr(\"TimeoutError: await "
                   "timed out\");\n");
        fprintf(f, "            if (tryhandlercount > 0) {\n");
        fprintf(f, "                longjmp(tryhandlers[tryhandlercount - "
                   "1].buf, 1);\n");
        fprintf(f, "            } else {\n");
        fprintf(f, "                fprintf(stderr, \"Unhandled exception: "
                   "TimeoutError: await timed out\\\\n\");\n");
        fprintf(f, "                exit(1);\n");
        fprintf(f, "            }\n");
        fprintf(f, "        }\n");
        fprintf(f, "        EnterCriticalSection(&t->lock);\n");
        fprintf(f, "        AKSValue res = valcopy(t->result);\n");
        fprintf(f, "        LeaveCriticalSection(&t->lock);\n");
        fprintf(f, "        valfree(&taskval);\n");
        fprintf(f, "        valfree(&timeoutval);\n");
        fprintf(f, "        r%d = res;\n", d - 2);
        fprintf(f, "    }\n");
        break;
      }
      case OPSELECT: {
        uint16_t count =
            (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
        uint8_t has_default = fn->chunk.code[ip + 3];

        int *case_targets = malloc(count * sizeof(int));
        for (int i = 0; i < count; i++) {
          int offset_pos = ip + 4 + i * 2;
          int16_t rel_offset = (int16_t)((fn->chunk.code[offset_pos] << 8) |
                                         fn->chunk.code[offset_pos + 1]);
          case_targets[i] = offset_pos + 2 + rel_offset;
        }
        int default_target = -1;
        if (has_default) {
          int offset_pos = ip + 4 + count * 2;
          int16_t rel_offset = (int16_t)((fn->chunk.code[offset_pos] << 8) |
                                         fn->chunk.code[offset_pos + 1]);
          default_target = offset_pos + 2 + rel_offset;
        }

        fprintf(f, "    {\n");
        fprintf(f, "        AOTChannel *chans[%d];\n", count);
        fprintf(f, "        int is_send[%d];\n", count);
        fprintf(f, "        AKSValue send_vals[%d];\n", count);
        for (int i = 0; i < count; i++) {
          int base = d - 3 * count + i * 3;
          fprintf(f, "        chans[%d] = (AOTChannel*)valtochan(r%d);\n", i,
                  base);
          fprintf(f, "        send_vals[%d] = r%d;\n", i, base + 1);
          fprintf(f, "        is_send[%d] = (int)valtoint(r%d);\n", i,
                  base + 2);
        }

        fprintf(f, "        int chosen = aotselect(chans, is_send, %d, %d);\n",
                count, (int)has_default);

        if (has_default) {
          fprintf(f, "        if (chosen == -1) {\n");
          for (int i = 0; i < count; i++) {
            int base = d - 3 * count + i * 3;
            fprintf(f, "            valfree(&r%d);\n", base);
            fprintf(f, "            valfree(&r%d);\n", base + 1);
            fprintf(f, "            valfree(&r%d);\n", base + 2);
          }
          fprintf(f, "            r%d = valnull();\n", d - 3 * count);
          fprintf(f, "            goto label_%d;\n", default_target);
          fprintf(f, "        }\n");
        }

        for (int i = 0; i < count; i++) {
          fprintf(f, "        if (chosen == %d) {\n", i);
          for (int j = 0; j < count; j++) {
            int base = d - 3 * count + j * 3;
            fprintf(f, "            valfree(&r%d);\n", base);
            if (j != i) {
              fprintf(f, "            valfree(&r%d);\n", base + 1);
            }
            fprintf(f, "            valfree(&r%d);\n", base + 2);
          }
          fprintf(f, "            AOTChannel *c = chans[%d];\n", i);
          fprintf(f, "            if (is_send[%d]) {\n", i);
          fprintf(f, "                aotchansend(c, send_vals[%d]);\n", i);
          fprintf(f, "                valfree(&r%d);\n",
                  d - 3 * count + i * 3 + 1);
          fprintf(f, "                r%d = valnull();\n", d - 3 * count);
          fprintf(f, "            } else {\n");
          fprintf(f, "                r%d = aotchanrecv(c);\n", d - 3 * count);
          fprintf(f, "            }\n");
          fprintf(f, "            goto label_%d;\n", case_targets[i]);
          fprintf(f, "        }\n");
        }
        fprintf(f, "    }\n");

        free(case_targets);
        break;
      }
      default:
        break;
      }
      ip += len;
    }

    AotEmitDeferDispatcher(f, fn);
    // output function cleanup label
    fprintf(f, "cleanupfn%d:\n", fn->id);
    for (int i = 0; i <= maxlocalslot; i++) {
      fprintf(f, "    valfree(&local_%d);\n", i);
    }
    fprintf(f, "    return valnull();\n");
    fprintf(f, "    #undef FREESTACKFROM\n");
    fprintf(f, "}\n\n");

    free(depths); free(is_jt);
  }

  AotEmitStrPoolAndEntry(f, c, outputpath);

  free(mir_eligible);
  free(mir_funcs);
  fclose(f);
  return 1;
}
