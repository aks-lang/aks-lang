// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "cap_sandbox.h"
#include "prelude.h"
#include "version.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <process.h>
#define aks_mkdir(p) _mkdir(p)
#define aks_getpid() ((unsigned long)_getpid())
#else
#include <unistd.h>
#include <sys/types.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#define aks_mkdir(p) mkdir((p), 0755)
#define aks_getpid() ((unsigned long)getpid())
#endif

extern int gLockdownMode;
extern int gSandboxEnabled;
extern uint32_t gCapAllowMask;
extern const char *gcompiletarget;
extern int AotEmitRuntimeAndPreludePublic(Compiler *c, FILE *f, int split_mode, int fn_limit);
extern void AotEmitCallDynamicPublic(FILE *f, int split_mode, int fn_limit);
extern int AotTryEmitTypedLoopRegion(FILE *f, const Compiler *c, FnProto *fn,
                                     int start_ip, int end_ip, int loop_ip,
                                     const int *depths, const uint8_t *is_jt,
                                     int maxlocalslot, const int *slot_to_group,
                                     int sroa_max, int sroa_gcnt,
                                     const int *sroa_fc, const int *sroa_fids);

static void EmitUnescapedCStr(FILE *f, const char *s) {
  fputc('"', f);
  if (s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
      unsigned char ch = *p;
      if (ch == '\\') {
        p++;
        if (*p == 'n') { fputs("\\n", f); p++; }
        else if (*p == 't') { fputs("\\t", f); p++; }
        else if (*p == 'r') { fputs("\\r", f); p++; }
        else if (*p == 'b') { fputs("\\b", f); p++; }
        else if (*p == 'f') { fputs("\\f", f); p++; }
        else if (*p == '"') { fputs("\\\"", f); p++; }
        else if (*p == '\\') { fputs("\\\\", f); p++; }
        else if (*p == '/') { fputc('/', f); p++; }
        else { fputs("\\\\", f); }
      } else {
        p++;
        if (ch == '"') fputs("\\\"", f);
        else if (ch == '\n') fputs("\\n", f);
        else if (ch == '\r') fputs("\\r", f);
        else if (ch == '\t') fputs("\\t", f);
        else if (ch == '\b') fputs("\\b", f);
        else if (ch == '\f') fputs("\\f", f);
        else if (ch < 0x20) fprintf(f, "\\%03o", (unsigned)ch);
        else fputc((int)ch, f);
      }
    }
  }
  fputc('"', f);
}

static int32_t GetJumpOffset(uint8_t op, const uint8_t *ip) {
  (void)op;
  return (int32_t)(((uint32_t)ip[1] << 24) | ((uint32_t)ip[2] << 16) |
                   ((uint32_t)ip[3] << 8) | (uint32_t)ip[4]);
}

static int GetMaxLocalSlotRange(FnProto *fn, int start_ip, int end_ip) {
  int maxslot = (start_ip == 0 && end_ip == fn->chunk.count) ? (fn->localcount - 1) : -1;
  int ip = start_ip;
  while (ip < end_ip) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPLOAD || op == OPSTORE || op == OPPUSHREF) {
      uint16_t slot = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      if ((int)slot > maxslot)
        maxslot = (int)slot;
    } else if (op == OPRESTARGS) {
      uint8_t slot = fn->chunk.code[ip + 1];
      if ((int)slot > maxslot)
        maxslot = (int)slot;
    }
    ip += len;
  }
  return maxslot;
}

void AotEmitCoreValueDefs(FILE *f) {
  fprintf(f, "#define MAXSTACK 4096\n\n");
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
  fprintf(f, "    return (0xFFFDULL << 48) | ((uintptr_t)a & 0x0000FFFFFFFFFFFFULL);\n");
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
  fprintf(f, "    return (AKSString*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSArray *valtoarr(AKSValue v) {\n");
  fprintf(f, "    return (AKSArray*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSStruct *valtoobj(AKSValue v) {\n");
  fprintf(f, "    return (AKSStruct*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline void* valtotask(AKSValue v) {\n");
  fprintf(f, "    return (void*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline void* valtochan(AKSValue v) {\n");
  fprintf(f, "    return (void*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSBoundMethod *valtoboundmethod(AKSValue v) {\n");
  fprintf(f, "    return (AKSBoundMethod*)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valint(int64_t i) {\n");
  fprintf(f, "    return (0xFFF1ULL << 48) | ((uint64_t)i & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valfloat(double f) {\n");
  fprintf(f, "    union { uint64_t u; double d; } u;\n");
  fprintf(f, "    u.d = f;\n");
  fprintf(f, "    if ((u.u & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL) {\n");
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
  fprintf(f, "static inline AKSValue valtask(void *t) {\n");
  fprintf(f, "    return (0xFFF8ULL << 48) | ((uintptr_t)t & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "static inline AKSValue valchannel(void *c) {\n");
  fprintf(f, "    return (0xFFF9ULL << 48) | ((uintptr_t)c & 0x0000FFFFFFFFFFFFULL);\n");
  fprintf(f, "}\n\n");
  fprintf(f, "AKSValue valstr(const char *s);\n");
  fprintf(f, "AKSValue valarr(int cap);\n");
  fprintf(f, "AKSValue valarr_arena(int cap, void *arena);\n");
  fprintf(f, "AKSValue valstruct(const char *typename);\n");
  fprintf(f, "AKSValue valstruct_arena(const char *typename, void *arena);\n");
  fprintf(f, "AKSValue valclonestruct(AKSValue srcval);\n");
  fprintf(f, "AKSValue valboundmethod(AKSValue receiver, const char *name);\n");
  fprintf(f, "AKSValue aot_call_method(AKSValue recv, int gsid, AKSValue *args, int argc);\n");
  fprintf(f, "#ifndef AKS_SPLIT_USER_FAST_METHOD\n");
  fprintf(f, "#define aks_fast_call_method(r, fid, m, args, argc) aot_call_method(r, fid, args, argc)\n");
  fprintf(f, "#endif\n");
  fprintf(f, "AKSValue valcopy_heap(AKSValue v);\n");
  fprintf(f, "#if defined(_MSC_VER)\n");
  fprintf(f, "#define ALWAYS_INLINE static __forceinline\n");
  fprintf(f, "#elif defined(__GNUC__) || defined(__clang__)\n");
  fprintf(f, "#define ALWAYS_INLINE static inline __attribute__((always_inline))\n");
  fprintf(f, "#else\n");
  fprintf(f, "#define ALWAYS_INLINE static inline\n");
  fprintf(f, "#endif\n\n");
  fprintf(f, "ALWAYS_INLINE AKSValue valcopy(AKSValue v) { if (v < 0xFFF4000000000000ULL) return v; return valcopy_heap(v); }\n");
  fprintf(f, "void valfreefunc(AKSValue *v);\n");
  fprintf(f, "ALWAYS_INLINE void valfree(AKSValue *v) { if (v && *v >= 0xFFF4000000000000ULL) valfreefunc(v); }\n\n");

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
  fprintf(f, "    uint8_t homog_kind;\n");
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

  fprintf(f, "typedef struct {\n");
  fprintf(f, "    char *name;\n");
  fprintf(f, "    AKSValue val;\n");
  fprintf(f, "} GlobalVar;\n\n");

  fprintf(f, "typedef struct { jmp_buf buf; int vtop; void *frame_ptr; int def_base; } TryHandler;\n\n");
}

static void EmitPreludeWriteback(FILE *f, int maxlocalslot) {
  for (int k = 0; k <= maxlocalslot; k++) {
    fprintf(f, "        if (%d < fn0_nlocals) { fn0_locals[%d] = local_%d; local_%d = valnull(); } else { valfree(&local_%d); }\n",
            k, k, k, k, k);
  }
}

#define AOT_SROA_MAX_LOCALS 128
#define AOT_SROA_MAX_GROUPS 8
#define AOT_SROA_MAX_FIELDS 16

typedef struct {
  int active;
  int owner_slot;
  int ns_ip;
  int max_use_ip;
  int field_count;
  int field_ids[AOT_SROA_MAX_FIELDS];
  int has_copy;
} AotSroaGroup;

typedef struct {
  int group_count;
  AotSroaGroup groups[AOT_SROA_MAX_GROUPS];
  int slot_to_group[AOT_SROA_MAX_LOCALS];
} AotSroaPlan;

static int SroaFindRoot(int *parent, int x) {
  while (parent[x] != x) {
    parent[x] = parent[parent[x]];
    x = parent[x];
  }
  return x;
}

static void SroaUnion(int *parent, int a, int b) {
  int ra = SroaFindRoot(parent, a);
  int rb = SroaFindRoot(parent, b);
  if (ra != rb)
    parent[rb] = ra;
}

static int SroaAddField(AotSroaGroup *g, int fid) {
  for (int i = 0; i < g->field_count; i++) {
    if (g->field_ids[i] == fid)
      return i;
  }
  if (g->field_count >= AOT_SROA_MAX_FIELDS)
    return -1;
  g->field_ids[g->field_count] = fid;
  return g->field_count++;
}

static int SroaFindField(const AotSroaGroup *g, int fid) {
  for (int i = 0; i < g->field_count; i++) {
    if (g->field_ids[i] == fid)
      return i;
  }
  return -1;
}

static uint16_t ReadU16BE(const uint8_t *p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void AotBuildSroaPlan(FnProto *fn, int start_ip, int end_ip,
                             const uint8_t *is_jt, int maxlocalslot,
                             int split_fn0_mode, AotSroaPlan *plan) {
  memset(plan, 0, sizeof(*plan));
  for (int i = 0; i < AOT_SROA_MAX_LOCALS; i++)
    plan->slot_to_group[i] = -1;
  if (split_fn0_mode != 0 || maxlocalslot < 0 || maxlocalslot >= AOT_SROA_MAX_LOCALS)
    return;

  int parent[AOT_SROA_MAX_LOCALS];
  uint8_t bad[AOT_SROA_MAX_LOCALS];
  int ns_count[AOT_SROA_MAX_LOCALS];
  int ns_ip[AOT_SROA_MAX_LOCALS];
  int ns_tid[AOT_SROA_MAX_LOCALS];
  int min_cp_ip[AOT_SROA_MAX_LOCALS];
  int min_use_ip[AOT_SROA_MAX_LOCALS];
  int max_use_ip[AOT_SROA_MAX_LOCALS];
  uint8_t is_alias[AOT_SROA_MAX_LOCALS];
  int alias_src[AOT_SROA_MAX_LOCALS];
  int copy_count[AOT_SROA_MAX_LOCALS];
  for (int i = 0; i <= maxlocalslot; i++) {
    parent[i] = i;
    bad[i] = (i < fn->paramcount) ? 1 : 0;
    ns_count[i] = 0;
    ns_ip[i] = -1;
    ns_tid[i] = -1;
    min_cp_ip[i] = 0x7FFFFFFF;
    min_use_ip[i] = 0x7FFFFFFF;
    max_use_ip[i] = -1;
    is_alias[i] = 0;
    alias_src[i] = -1;
    copy_count[i] = 0;
  }

  int ip = start_ip;
  while (ip < end_ip) {
    uint8_t op = fn->chunk.code[ip];
    if (op == OPTRYPUSH || op == OPDEFERPUSH || op == OPERRDEFERPUSH ||
        op == OPSPAWN || op == OPPUSHREF)
      return;
    ip += AotGetInstrLen(op, &fn->chunk.code[ip]);
  }

  ip = start_ip;
  while (ip < end_ip) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPNEWSTRUCT && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPSTORE) {
      int tid = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int slot = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      if (slot <= maxlocalslot) {
        if (ns_tid[slot] >= 0 && ns_tid[slot] != tid)
          bad[slot] = 1;
        ns_tid[slot] = tid;
        ns_count[slot]++;
        ns_ip[slot] = ip;
        if (ip > max_use_ip[slot])
          max_use_ip[slot] = ip;
      }
      ip += 6;
      continue;
    }
    if (op == OPLOAD && ip + 10 <= end_ip && !is_jt[ip + 3] && !is_jt[ip + 4] &&
        !is_jt[ip + 7] && fn->chunk.code[ip + 3] == OPDUP &&
        fn->chunk.code[ip + 4] == OPSTORE && fn->chunk.code[ip + 7] == OPGETFIELD &&
        !(ip + 10 < end_ip && !is_jt[ip + 10] && fn->chunk.code[ip + 10] == OPCALLDYNAMIC)) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int t = (int)ReadU16BE(&fn->chunk.code[ip + 5]);
      if (s <= maxlocalslot && t <= maxlocalslot) {
        SroaUnion(parent, s, t);
        if (t != s) {
          is_alias[t] = 1;
          alias_src[t] = s;
          copy_count[t]++;
          if (ip < min_cp_ip[t])
            min_cp_ip[t] = ip;
        }
        if (ip < min_use_ip[s])
          min_use_ip[s] = ip;
        if (ip + 7 > max_use_ip[s])
          max_use_ip[s] = ip + 7;
        if (ip > max_use_ip[t])
          max_use_ip[t] = ip;
      }
      ip += 10;
      continue;
    }
    if (op == OPLOAD && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPSTORE) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int t = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      if (s <= maxlocalslot && t <= maxlocalslot) {
        SroaUnion(parent, s, t);
        if (t != s) {
          is_alias[t] = 1;
          alias_src[t] = s;
          copy_count[t]++;
          if (ip < min_cp_ip[t])
            min_cp_ip[t] = ip;
        }
        if (ip < min_use_ip[s])
          min_use_ip[s] = ip;
        if (ip > max_use_ip[s])
          max_use_ip[s] = ip;
        if (ip > max_use_ip[t])
          max_use_ip[t] = ip;
      }
      ip += 6;
      continue;
    }
    if (op == OPLOAD && ip + 7 <= end_ip && !is_jt[ip + 3] && !is_jt[ip + 6] &&
        fn->chunk.code[ip + 3] == OPSETFIELD && fn->chunk.code[ip + 6] == OPPOP) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      if (s <= maxlocalslot) {
        if (ip < min_use_ip[s])
          min_use_ip[s] = ip;
        if (ip + 6 > max_use_ip[s])
          max_use_ip[s] = ip + 6;
      }
      ip += 7;
      continue;
    }
    if (op == OPLOAD && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPGETFIELD &&
        !(ip + 6 < end_ip && !is_jt[ip + 6] && fn->chunk.code[ip + 6] == OPCALLDYNAMIC)) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      if (s <= maxlocalslot) {
        if (ip < min_use_ip[s])
          min_use_ip[s] = ip;
        if (ip + 3 > max_use_ip[s])
          max_use_ip[s] = ip + 3;
      }
      ip += 6;
      continue;
    }
    if (op == OPLOAD || op == OPSTORE) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      if (s <= maxlocalslot)
        bad[s] = 1;
    }
    ip += len;
  }

  for (int i = 0; i <= maxlocalslot; i++) {
    if (bad[i])
      bad[SroaFindRoot(parent, i)] = 1;
  }

  int root_to_group[AOT_SROA_MAX_LOCALS];
  for (int i = 0; i <= maxlocalslot; i++)
    root_to_group[i] = -1;

  for (int r = 0; r <= maxlocalslot; r++) {
    if (SroaFindRoot(parent, r) != r || bad[r])
      continue;
    int owners = 0, owner = -1, has_copy = 0, gmax = -1;
    for (int s = 0; s <= maxlocalslot; s++) {
      if (SroaFindRoot(parent, s) != r)
        continue;
      if (ns_count[s] > 0) {
        owners += ns_count[s];
        owner = s;
      }
      if (is_alias[s])
        has_copy = 1;
      if (max_use_ip[s] > gmax)
        gmax = max_use_ip[s];
    }
    if (owners == 0 || owner < 0)
      continue;
    if (has_copy) {
      if (owners != 1)
        continue;
      int ok = 1;
      for (int s = 0; s <= maxlocalslot; s++) {
        if (SroaFindRoot(parent, s) != r || s == owner)
          continue;
        if (copy_count[s] != 1 || alias_src[s] != owner ||
            min_cp_ip[s] <= ns_ip[owner] || min_use_ip[s] < min_cp_ip[s]) {
          ok = 0;
          break;
        }
      }
      if (ok) {
        for (int k = ns_ip[owner] + 1; k <= gmax && k < end_ip; k++) {
          if (is_jt[k]) {
            ok = 0;
            break;
          }
        }
      }
      if (!ok)
        continue;
    }
    if (plan->group_count >= AOT_SROA_MAX_GROUPS)
      break;
    int gid = plan->group_count++;
    AotSroaGroup *g = &plan->groups[gid];
    g->active = 1;
    g->owner_slot = owner;
    g->ns_ip = ns_ip[owner];
    g->max_use_ip = gmax;
    g->has_copy = has_copy;
    root_to_group[r] = gid;
  }

  for (int s = 0; s <= maxlocalslot; s++) {
    int r = SroaFindRoot(parent, s);
    if (root_to_group[r] >= 0)
      plan->slot_to_group[s] = root_to_group[r];
  }

  ip = start_ip;
  while (ip < end_ip) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPLOAD && ip + 10 <= end_ip && !is_jt[ip + 3] && !is_jt[ip + 4] &&
        !is_jt[ip + 7] && fn->chunk.code[ip + 3] == OPDUP &&
        fn->chunk.code[ip + 4] == OPSTORE && fn->chunk.code[ip + 7] == OPGETFIELD &&
        !(ip + 10 < end_ip && !is_jt[ip + 10] && fn->chunk.code[ip + 10] == OPCALLDYNAMIC)) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int fid = (int)ReadU16BE(&fn->chunk.code[ip + 8]);
      if (s <= maxlocalslot && plan->slot_to_group[s] >= 0) {
        AotSroaGroup *g = &plan->groups[plan->slot_to_group[s]];
        if (SroaAddField(g, fid) < 0)
          g->active = 0;
      }
      ip += 10;
      continue;
    }
    if (op == OPLOAD && ip + 7 <= end_ip && !is_jt[ip + 3] && !is_jt[ip + 6] &&
        fn->chunk.code[ip + 3] == OPSETFIELD && fn->chunk.code[ip + 6] == OPPOP) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int fid = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      if (s <= maxlocalslot && plan->slot_to_group[s] >= 0) {
        AotSroaGroup *g = &plan->groups[plan->slot_to_group[s]];
        if (SroaAddField(g, fid) < 0)
          g->active = 0;
      }
      ip += 7;
      continue;
    }
    if (op == OPLOAD && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPGETFIELD &&
        !(ip + 6 < end_ip && !is_jt[ip + 6] && fn->chunk.code[ip + 6] == OPCALLDYNAMIC)) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int fid = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      if (s <= maxlocalslot && plan->slot_to_group[s] >= 0) {
        AotSroaGroup *g = &plan->groups[plan->slot_to_group[s]];
        if (SroaAddField(g, fid) < 0)
          g->active = 0;
      }
      ip += 6;
      continue;
    }
    if (op == OPNEWSTRUCT && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPSTORE) {
      ip += 6;
      continue;
    }
    if (op == OPLOAD && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPSTORE) {
      ip += 6;
      continue;
    }
    ip += len;
  }

  for (int gid = 0; gid < plan->group_count; gid++) {
    if (plan->groups[gid].field_count == 0)
      plan->groups[gid].active = 0;
  }
  for (int s = 0; s <= maxlocalslot; s++) {
    int gid = plan->slot_to_group[s];
    if (gid >= 0 && !plan->groups[gid].active)
      plan->slot_to_group[s] = -1;
  }
}

static void EmitSroaFreeAll(FILE *f, const AotSroaPlan *sroa, const char *indent) {
  for (int gid = 0; gid < sroa->group_count; gid++) {
    if (!sroa->groups[gid].active)
      continue;
    for (int k = 0; k < sroa->groups[gid].field_count; k++)
      fprintf(f, "%svalfree(&sroa_g%d_%d);\n", indent, gid, k);
  }
}


static const Compiler *g_aot_cur_comp = NULL;
static int g_aot_allow_fast_helpers = 0;

void AotSetCurrentCompiler(const Compiler *c) { g_aot_cur_comp = c; }

void AotEmitFnBody(FILE *f, FnProto *fn, int start_ip, int end_ip, const char *c_name,
                   int is_static, int split_fn0_mode) {
  if (split_fn0_mode == 0 && fn->id != 0 && end_ip == 0) {
    fprintf(f, "%sAKSValue %s(AKSValue *args, int argc) {\n",
            is_static ? "static " : "", c_name);
    fprintf(f, "    return callstdlib(\"%s\", args, argc);\n", fn->name);
    fprintf(f, "}\n\n");
    return;
  }

  if (split_fn0_mode == 1) {
    fprintf(f, "void %s(AKSValue *fn0_locals, int fn0_nlocals) {\n", c_name);
  } else {
    fprintf(f, "%sAKSValue %s(AKSValue *args, int argc) {\n",
            is_static ? "static " : "", c_name);
  }

  int analysis_end = (split_fn0_mode == 2) ? fn->chunk.count : end_ip;
  int alloc_len = analysis_end > 0 ? analysis_end : 1;
  int *depths = (int *)malloc((size_t)alloc_len * sizeof(int));
  uint8_t *is_jt = (uint8_t *)calloc((size_t)alloc_len, 1);
  if (!depths || !is_jt) {
    free(depths);
    free(is_jt);
    fprintf(f, "    abort();\n}\n\n");
    return;
  }
  for (int i = 0; i < alloc_len; i++)
    depths[i] = -1;

  int max_iters = analysis_end + 256;
  depths[0] = 0;
  int changed = (analysis_end > 0) ? 1 : 0;
  int iter = 0;
  int has_defers = 0;
  while (changed) {
    iter++;
    if (iter > max_iters)
      break;
    changed = 0;
    int ip = 0;
    while (ip < analysis_end) {
      int currentdepth = depths[ip];
      uint8_t op = fn->chunk.code[ip];
      int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
      if (currentdepth == -1) {
        ip += len;
        continue;
      }
      int nextdepth = currentdepth + AotGetStackEffect(op, &fn->chunk.code[ip]);
      if (op != OPJUMP && op != OPRETURN && op != OPRETURNVAL &&
          op != OPDEFERRET && op != OPHALT && op != OPTHROW &&
          op != OPTAILCALL) {
        if (ip + len < analysis_end && depths[ip + len] != nextdepth) {
          depths[ip + len] = nextdepth;
          changed = 1;
        }
      }
      if ((op == OPDEFERPUSH || op == OPERRDEFERPUSH) && ip >= start_ip && ip < end_ip)
        has_defers = 1;
      if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL ||
          op == OPCOALESCE || op == OPTRYPUSH ||
          op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
        int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
        int target = ip + len + offset;
        int targetdepth =
            (op == OPJUMP || op == OPDEFERPUSH || op == OPERRDEFERPUSH)
                ? currentdepth
                : ((op == OPTRYPUSH) ? (currentdepth + 1) : nextdepth);
        if (target >= 0 && target < analysis_end)
          is_jt[target] = 1;
        if (target >= 0 && target < analysis_end && depths[target] != targetdepth) {
          depths[target] = targetdepth;
          changed = 1;
        }
      }
      ip += len;
    }
  }

  int maxstackdepth = 0;
  for (int i = start_ip; i < end_ip; i++) {
    if (depths[i] > maxstackdepth)
      maxstackdepth = depths[i];
  }
  int numregs = maxstackdepth + 8;
  if (numregs < 8)
    numregs = 8;
  if (has_defers)
    fprintf(f, "    int def_lbls[64]; uint8_t def_err[64]; int def_cnt = 0, def_min = 0, def_unwind = 0, def_rethrow = 0;\n");

  int maxlocalslot = (split_fn0_mode == 2)
                         ? GetMaxLocalSlotRange(fn, 0, fn->chunk.count)
                         : GetMaxLocalSlotRange(fn, 0, end_ip);
  AotSroaPlan sroa;
  AotBuildSroaPlan(fn, start_ip, end_ip, is_jt, maxlocalslot, split_fn0_mode, &sroa);
  if (split_fn0_mode == 1) {
    for (int i = 0; i <= maxlocalslot; i++) {
      fprintf(f, "    AKSValue local_%d = (%d < fn0_nlocals) ? fn0_locals[%d] : valnull();\n",
              i, i, i);
    }
  } else {
    for (int i = 0; i <= maxlocalslot; i++) {
      if (i < AOT_SROA_MAX_LOCALS && sroa.slot_to_group[i] >= 0)
        continue;
      if (i < fn->paramcount) {
        fprintf(f, "    AKSValue local_%d = (%d < argc) ? valcopy(args[%d]) : valnull();\n",
                i, i, i);
      } else {
        fprintf(f, "    AKSValue local_%d = valnull();\n", i);
      }
    }
    for (int gid = 0; gid < sroa.group_count; gid++) {
      if (!sroa.groups[gid].active)
        continue;
      for (int k = 0; k < sroa.groups[gid].field_count; k++)
        fprintf(f, "    AKSValue sroa_g%d_%d = valnull();\n", gid, k);
    }
  }

  fprintf(f, "    AKSValue r0");
  for (int i = 1; i < numregs; i++)
    fprintf(f, ", r%d", i);
  fprintf(f, ";\n");
  for (int i = 0; i < numregs; i++)
    fprintf(f, "    r%d = valnull();\n", i);

  fprintf(f, "    int vtop = 0;\n");
  fprintf(f, "    #define FREESTACKFROM(start) do { ");
  for (int i = 0; i < numregs; i++) {
    fprintf(f, "if ((start) <= %d) { valfree(&r%d); r%d = valnull(); } ", i, i, i);
  }
  fprintf(f, "} while(0)\n\n");

  char cleanup_lbl[64];
  if (split_fn0_mode == 1)
    snprintf(cleanup_lbl, sizeof(cleanup_lbl), "cleanup_prelude_fn0");
  else
    snprintf(cleanup_lbl, sizeof(cleanup_lbl), "cleanupfn%d", fn->id);

  if (split_fn0_mode == 2) {
    if (maxlocalslot >= 0) {
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue _ploc[%d];\n", maxlocalslot + 1);
      fprintf(f, "        for (int _pi = 0; _pi <= %d; _pi++) _ploc[_pi] = valnull();\n", maxlocalslot);
      fprintf(f, "        aks_prelude_fn0(_ploc, %d);\n", maxlocalslot + 1);
      for (int i = 0; i <= maxlocalslot; i++)
        fprintf(f, "        local_%d = _ploc[%d];\n", i, i);
      fprintf(f, "    }\n");
    } else {
      fprintf(f, "    aks_prelude_fn0(NULL, 0);\n");
    }
    if (start_ip < end_ip)
      fprintf(f, "    goto label_%d;\n", start_ip);
    else
      fprintf(f, "    goto %s;\n", cleanup_lbl);
  }

  int ip = start_ip;
  int tlv_skip_until = -1;
  int sroa_fc[AOT_SROA_MAX_GROUPS];
  int sroa_fids[AOT_SROA_MAX_GROUPS * AOT_SROA_MAX_FIELDS];
  memset(sroa_fc, 0, sizeof(sroa_fc));
  memset(sroa_fids, 0, sizeof(sroa_fids));
  for (int g = 0; g < sroa.group_count && g < AOT_SROA_MAX_GROUPS; g++) {
    if (!sroa.groups[g].active) continue;
    sroa_fc[g] = sroa.groups[g].field_count;
    for (int fi = 0; fi < sroa.groups[g].field_count && fi < AOT_SROA_MAX_FIELDS; fi++)
      sroa_fids[g * AOT_SROA_MAX_FIELDS + fi] = sroa.groups[g].field_ids[fi];
  }
  while (ip < end_ip) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    int d = depths[ip];

    fprintf(f, "label_%d:\n", ip);
    if (d == -1) {
      ip += len;
      continue;
    }

    if (split_fn0_mode == 0 && d == 0 && ip >= tlv_skip_until && g_aot_cur_comp != NULL) {
      int rend = AotTryEmitTypedLoopRegion(f, g_aot_cur_comp, fn, start_ip, end_ip, ip,
                                           depths, is_jt, maxlocalslot,
                                           sroa.slot_to_group, AOT_SROA_MAX_LOCALS,
                                           sroa.group_count, sroa_fc, sroa_fids);
      if (rend > ip) tlv_skip_until = rend;
    }

    if (op == OPNEWSTRUCT && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPSTORE) {
      int slot = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      int gid = (slot < AOT_SROA_MAX_LOCALS) ? sroa.slot_to_group[slot] : -1;
      if (gid >= 0) {
        for (int k = 0; k < sroa.groups[gid].field_count; k++)
          fprintf(f, "    aks_fast_drop(sroa_g%d_%d); sroa_g%d_%d = valnull();\n", gid, k, gid, k);
        ip += 6;
        continue;
      }
    }
    if (op == OPLOAD && ip + 10 <= end_ip && !is_jt[ip + 3] && !is_jt[ip + 4] &&
        !is_jt[ip + 7] && fn->chunk.code[ip + 3] == OPDUP &&
        fn->chunk.code[ip + 4] == OPSTORE && fn->chunk.code[ip + 7] == OPGETFIELD &&
        !(ip + 10 < end_ip && !is_jt[ip + 10] && fn->chunk.code[ip + 10] == OPCALLDYNAMIC)) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int fid = (int)ReadU16BE(&fn->chunk.code[ip + 8]);
      int gid = (s < AOT_SROA_MAX_LOCALS) ? sroa.slot_to_group[s] : -1;
      if (gid >= 0) {
        int fidx = SroaFindField(&sroa.groups[gid], fid);
        if (fidx >= 0) {
          fprintf(f, "    r%d = valcopy(sroa_g%d_%d);\n", d, gid, fidx);
          ip += 10;
          continue;
        }
      }
    }
    if (op == OPLOAD && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPSTORE) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int gid = (s < AOT_SROA_MAX_LOCALS) ? sroa.slot_to_group[s] : -1;
      if (gid >= 0) {
        ip += 6;
        continue;
      }
    }
    if (op == OPLOAD && ip + 7 <= end_ip && !is_jt[ip + 3] && !is_jt[ip + 6] &&
        fn->chunk.code[ip + 3] == OPSETFIELD && fn->chunk.code[ip + 6] == OPPOP && d >= 1) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int fid = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      int gid = (s < AOT_SROA_MAX_LOCALS) ? sroa.slot_to_group[s] : -1;
      if (gid >= 0) {
        int fidx = SroaFindField(&sroa.groups[gid], fid);
        if (fidx >= 0) {
          fprintf(f, "    aks_fast_drop(sroa_g%d_%d); sroa_g%d_%d = r%d; r%d = valnull();\n",
                  gid, fidx, gid, fidx, d - 1, d - 1);
          ip += 7;
          continue;
        }
      }
    }
    if (op == OPLOAD && ip + 6 <= end_ip && !is_jt[ip + 3] &&
        fn->chunk.code[ip + 3] == OPGETFIELD &&
        !(ip + 6 < end_ip && !is_jt[ip + 6] && fn->chunk.code[ip + 6] == OPCALLDYNAMIC)) {
      int s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int fid = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      int gid = (s < AOT_SROA_MAX_LOCALS) ? sroa.slot_to_group[s] : -1;
      if (gid >= 0) {
        int fidx = SroaFindField(&sroa.groups[gid], fid);
        if (fidx >= 0) {
          fprintf(f, "    r%d = valcopy(sroa_g%d_%d);\n", d, gid, fidx);
          ip += 6;
          continue;
        }
      }
    }
    if (split_fn0_mode == 0 && op == OPLOAD && ip + 15 <= end_ip &&
        !is_jt[ip + 3] && !is_jt[ip + 6] && !is_jt[ip + 9] &&
        !is_jt[ip + 10] && !is_jt[ip + 13] && !is_jt[ip + 14] &&
        fn->chunk.code[ip + 3] == OPLOAD &&
        fn->chunk.code[ip + 6] == OPLOAD &&
        fn->chunk.code[ip + 9] == OPMUL &&
        fn->chunk.code[ip + 10] == OPLOAD &&
        fn->chunk.code[ip + 13] == OPADD &&
        fn->chunk.code[ip + 14] == OPARRGET) {
      int arr_s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int row_s = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      int str_s = (int)ReadU16BE(&fn->chunk.code[ip + 7]);
      int col_s = (int)ReadU16BE(&fn->chunk.code[ip + 11]);
      if ((arr_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[arr_s] < 0) &&
          (row_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[row_s] < 0) &&
          (str_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[str_s] < 0) &&
          (col_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[col_s] < 0)) {
        fprintf(f, "    r%d = aks_fast_valarrget2d_borrow(local_%d, local_%d, local_%d, local_%d);\n",
                d, arr_s, row_s, str_s, col_s);
        ip += 15;
        continue;
      }
    }
    if (split_fn0_mode == 0 && op == OPLOAD && ip + 7 <= end_ip && !is_jt[ip + 3] &&
        !is_jt[ip + 6] && fn->chunk.code[ip + 3] == OPLOAD &&
        fn->chunk.code[ip + 6] == OPARRGET) {
      int arr_s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int idx_s = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      if ((arr_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[arr_s] < 0) &&
          (idx_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[idx_s] < 0)) {
        fprintf(f, "    r%d = aks_fast_valarrget_borrow(local_%d, local_%d);\n", d, arr_s, idx_s);
        ip += 7;
        continue;
      }
    }
    if (split_fn0_mode == 0 && op == OPLOAD && ip + 8 <= end_ip && !is_jt[ip + 3] &&
        !is_jt[ip + 6] && !is_jt[ip + 7] && fn->chunk.code[ip + 3] == OPLOAD &&
        fn->chunk.code[ip + 6] == OPARRSET && fn->chunk.code[ip + 7] == OPPOP && d >= 1) {
      int arr_s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
      int idx_s = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
      if ((arr_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[arr_s] < 0) &&
          (idx_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[idx_s] < 0)) {
        fprintf(f, "    aks_fast_valarrset_borrow_void(r%d, local_%d, local_%d); r%d = valnull();\n",
                d - 1, arr_s, idx_s, d - 1);
        ip += 8;
        continue;
      }
    }
    if (split_fn0_mode == 0 && op == OPLOAD && ip + 12 <= end_ip &&
        !is_jt[ip + 3] && !is_jt[ip + 6] && !is_jt[ip + 7] &&
        fn->chunk.code[ip + 3] == OPLOAD &&
        fn->chunk.code[ip + 7] == OPJUMPIFFALSE) {
      uint8_t cop = fn->chunk.code[ip + 6];
      if (cop == OPLT || cop == OPGT || cop == OPLTE || cop == OPGTE || cop == OPEQ || cop == OPNEQ) {
        int a_s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
        int b_s = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
        if ((a_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[a_s] < 0) &&
            (b_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[b_s] < 0)) {
          int32_t offset = GetJumpOffset(OPJUMPIFFALSE, &fn->chunk.code[ip + 7]);
          const char *cmp_fn = (cop == OPLT) ? "aks_fast_lt_b" :
                               (cop == OPGT) ? "aks_fast_gt_b" :
                               (cop == OPLTE) ? "aks_fast_lte_b" :
                               (cop == OPGTE) ? "aks_fast_gte_b" :
                               (cop == OPEQ) ? "aks_fast_eq_b" : "aks_fast_neq_b";
          fprintf(f, "    if (!%s(local_%d, local_%d)) goto label_%d;\n",
                  cmp_fn, a_s, b_s, ip + 12 + offset);
          ip += 12;
          continue;
        }
      }
    }
    if (split_fn0_mode == 0 && op == OPLOAD && ip + 7 <= end_ip &&
        !is_jt[ip + 3] && !is_jt[ip + 6] && fn->chunk.code[ip + 3] == OPLOAD) {
      uint8_t bop = fn->chunk.code[ip + 6];
      if (bop == OPADD || bop == OPSUB || bop == OPMUL) {
        int a_s = (int)ReadU16BE(&fn->chunk.code[ip + 1]);
        int b_s = (int)ReadU16BE(&fn->chunk.code[ip + 4]);
        if ((a_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[a_s] < 0) &&
            (b_s >= AOT_SROA_MAX_LOCALS || sroa.slot_to_group[b_s] < 0)) {
          const char *bfn = (bop == OPADD) ? "valadd" : (bop == OPSUB) ? "valsub" : "valmul";
          fprintf(f, "    r%d = %s(local_%d, local_%d);\n", d, bfn, a_s, b_s);
          ip += 7;
          continue;
        }
      }
    }
    if (split_fn0_mode == 0 && d >= 2 &&
        (op == OPLT || op == OPGT || op == OPLTE || op == OPGTE || op == OPEQ || op == OPNEQ) &&
        ip + len + 5 <= end_ip && !is_jt[ip + len] &&
        fn->chunk.code[ip + len] == OPJUMPIFFALSE) {
      int32_t offset = GetJumpOffset(OPJUMPIFFALSE, &fn->chunk.code[ip + len]);
      const char *cmp_fn = (op == OPLT) ? "aks_fast_lt_b" :
                           (op == OPGT) ? "aks_fast_gt_b" :
                           (op == OPLTE) ? "aks_fast_lte_b" :
                           (op == OPGTE) ? "aks_fast_gte_b" :
                           (op == OPEQ) ? "aks_fast_eq_b" : "aks_fast_neq_b";
      fprintf(f, "    { int _t = %s(r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = valnull(); r%d = valnull(); if (!_t) goto label_%d; }\n",
              cmp_fn, d - 2, d - 1, d - 2, d - 1, d - 2, d - 1, ip + len + 5 + offset);
      ip += len + 5;
      continue;
    }

    switch (op) {
    case OPHALT:
      fprintf(f, "    goto %s;\n", cleanup_lbl);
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
      uint16_t sid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      if (g_aot_cur_comp && sid < g_aot_cur_comp->strcount && g_aot_cur_comp->strpool[sid]) {
        fprintf(f, "    r%d = valstr(", d);
        EmitUnescapedCStr(f, g_aot_cur_comp->strpool[sid]);
        fprintf(f, ");\n");
      } else {
        fprintf(f, "    r%d = valstr(strpool[%d]);\n", d, sid);
      }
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
      uint16_t slot = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    r%d = valcopy(local_%d);\n", d, slot);
      break;
    }
    case OPLOADGLOBAL: {
      uint16_t gsid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    r%d = getglobal(%d);\n", d, gsid);
      break;
    }
    case OPSTORE: {
      uint16_t slot = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    aks_fast_drop(local_%d); local_%d = r%d; r%d = valnull();\n", slot, slot, d - 1, d - 1);
      break;
    }
    case OPSTOREGLOBAL: {
      uint16_t gsid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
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
      uint16_t sid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    {\n");
      fprintf(f, "        char buf[1024];\n");
      fprintf(f, "        if (!fgets(buf, sizeof(buf), stdin)) buf[0] = '\\0';\n");
      fprintf(f, "        size_t len = strlen(buf);\n");
      fprintf(f, "        if (len > 0 && buf[len - 1] == '\\n') {\n");
      fprintf(f, "            buf[len - 1] = '\\0';\n");
      fprintf(f, "            if (len > 1 && buf[len - 2] == '\\r') buf[len - 2] = '\\0';\n");
      fprintf(f, "        }\n");
      fprintf(f, "        setglobal(%d, valstr(buf));\n", sid);
      fprintf(f, "    }\n");
      break;
    }
    case OPADD:
      fprintf(f, "    { AKSValue res = valadd(r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = res; r%d = valnull(); }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2, d - 1);
      break;
    case OPSUB:
      fprintf(f, "    { AKSValue res = valsub(r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = res; r%d = valnull(); }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2, d - 1);
      break;
    case OPMUL:
      fprintf(f, "    { AKSValue res = valmul(r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = res; r%d = valnull(); }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2, d - 1);
      break;
    case OPDIV:
      fprintf(f, "    { AKSValue res = valdiv(r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = res; r%d = valnull(); }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2, d - 1);
      break;
    case OPMOD:
      fprintf(f, "    { AKSValue res = valmod(r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = res; r%d = valnull(); }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2, d - 1);
      break;
    case OPSHL:
      fprintf(f, "    { AKSValue res = valint(valtoint(r%d) << valtoint(r%d)); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPSHR:
      fprintf(f, "    { AKSValue res = valint(valtoint(r%d) >> valtoint(r%d)); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPBITAND:
      fprintf(f, "    { AKSValue res = valint(valtoint(r%d) & valtoint(r%d)); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPBITOR:
      fprintf(f, "    { AKSValue res = valint(valtoint(r%d) | valtoint(r%d)); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPBITXOR:
      fprintf(f, "    { AKSValue res = valint(valtoint(r%d) ^ valtoint(r%d)); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPBITNOT:
      fprintf(f, "    { AKSValue res = valint(~valtoint(r%d)); valfree(&r%d); r%d = res; }\n",
              d - 1, d - 1, d - 1);
      break;
    case OPTYPEOF:
      fprintf(f, "    { AKSValue res = valtypeof(r%d); valfree(&r%d); r%d = res; }\n",
              d - 1, d - 1, d - 1);
      break;
    case OPAPPLY:
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue arrval = r%d;\n", d - 2);
      fprintf(f, "        AKSValue calleeval = r%d;\n", d - 1);
      fprintf(f, "        if (valtype(arrval) != VALARR) {\n");
      fprintf(f, "            fprintf(stderr, \"Runtime error: apply argument must be an array\\n\");\n");
      fprintf(f, "            exit(1);\n");
      fprintf(f, "        }\n");
      fprintf(f, "        AKSValue ret = calldynamic(calleeval, valtoarr(arrval)->items, valtoarr(arrval)->count);\n");
      fprintf(f, "        valfree(&arrval); valfree(&calleeval);\n");
      fprintf(f, "        r%d = ret;\n", d - 2);
      fprintf(f, "    }\n");
      break;
    case OPRESTARGS: {
      uint8_t paramidx = fn->chunk.code[ip + 1];
      if (split_fn0_mode == 1) {
        fprintf(f, "    { AKSValue arrval = valarr(0); valfree(&local_%d); local_%d = arrval; }\n",
                paramidx, paramidx);
      } else {
        fprintf(f, "    {\n");
        fprintf(f, "        int count = argc - %d; if (count < 0) count = 0;\n", paramidx);
        fprintf(f, "        AKSValue arrval = valarr(count); valtoarr(arrval)->count = count;\n");
        fprintf(f, "        for (int i = 0; i < count; i++) valtoarr(arrval)->items[i] = valcopy(args[%d + i]);\n", paramidx);
        fprintf(f, "        valfree(&local_%d); local_%d = arrval;\n", paramidx, paramidx);
        fprintf(f, "    }\n");
      }
      break;
    }
    case OPLT:
      fprintf(f, "    { AKSValue res = vallt(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPGT:
      fprintf(f, "    { AKSValue res = valgt(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPLTE:
      fprintf(f, "    { AKSValue res = vallte(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPGTE:
      fprintf(f, "    { AKSValue res = valgte(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPEQ:
      fprintf(f, "    { AKSValue res = valeq(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPNEQ:
      fprintf(f, "    { AKSValue res = valneq(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPAND:
      fprintf(f, "    { AKSValue res = valand(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPOR:
      fprintf(f, "    { AKSValue res = valor(r%d, r%d); valfree(&r%d); valfree(&r%d); r%d = res; }\n",
              d - 2, d - 1, d - 2, d - 1, d - 2);
      break;
    case OPNOT:
      fprintf(f, "    { AKSValue res = valnot(r%d); valfree(&r%d); r%d = res; }\n",
              d - 1, d - 1, d - 1);
      break;
    case OPNEG:
      fprintf(f, "    { AKSValue res = valneg(r%d); valfree(&r%d); r%d = res; }\n",
              d - 1, d - 1, d - 1);
      break;
    case OPJUMP: {
      int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
      fprintf(f, "    goto label_%d;\n", ip + len + offset);
      break;
    }
    case OPJUMPIFFALSE: {
      int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
      fprintf(f, "    { int truth = valistruthy(r%d); valfree(&r%d); if (!truth) goto label_%d; }\n",
              d - 1, d - 1, ip + len + offset);
      break;
    }
    case OPJUMPIFNULL: {
      int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
      fprintf(f, "    if (valtype(r%d) == VALNULL) goto label_%d;\n", d - 1, ip + len + offset);
      break;
    }
    case OPCOALESCE: {
      int32_t offset = GetJumpOffset(op, &fn->chunk.code[ip]);
      fprintf(f, "    if (valtype(r%d) != VALNULL) goto label_%d; else valfree(&r%d);\n",
              d - 1, ip + len + offset, d - 1);
      break;
    }
    case OPCALL: {
      uint16_t fnid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      uint8_t argc = fn->chunk.code[ip + 3];
      if (g_aot_allow_fast_helpers && split_fn0_mode == 0 && is_static && argc == 2 && g_aot_cur_comp &&
          fnid < g_aot_cur_comp->fncount && g_aot_cur_comp->fns[fnid] &&
          strcmp(g_aot_cur_comp->fns[fnid]->name, "append") == 0) {
        if (ip + len < end_ip && !is_jt[ip + len] && fn->chunk.code[ip + len] == OPPOP) {
          fprintf(f, "    aks_fast_append_void(r%d, r%d); r%d = valnull(); r%d = valnull();\n",
                  d - 2, d - 1, d - 2, d - 1);
          len += 1;
          break;
        }
        fprintf(f, "    r%d = aks_fast_append(r%d, r%d); r%d = valnull();\n",
                d - 2, d - 2, d - 1, d - 1);
        break;
      }
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue callargs[%d];\n", argc > 0 ? argc : 1);
      if (fnid == 65535) {
        for (int k = 0; k < argc; k++)
          fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc - 1 + k);
        fprintf(f, "        AKSValue ret = calldynamic(r%d, callargs, %d);\n", d - 1, argc);
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        for (int k = 0; k < argc; k++)
          fprintf(f, "        valfree(&r%d);\n", d - argc - 1 + k);
        fprintf(f, "        r%d = ret;\n", d - argc - 1);
      } else {
        for (int k = 0; k < argc; k++)
          fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc + k);
        fprintf(f, "        AKSValue ret = fn_%d(callargs, %d);\n", fnid, argc);
        for (int k = 0; k < argc; k++)
          fprintf(f, "        valfree(&r%d);\n", d - argc + k);
        fprintf(f, "        r%d = ret;\n", d - argc);
      }
      fprintf(f, "    }\n");
      break;
    }
    case OPCALLDYNAMIC: {
      uint8_t argc = fn->chunk.code[ip + 1];
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue callargs[%d];\n", argc > 0 ? argc : 1);
      for (int k = 0; k < argc; k++)
        fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc - 1 + k);
      fprintf(f, "        AKSValue ret = calldynamic(r%d, callargs, %d);\n", d - 1, argc);
      fprintf(f, "        valfree(&r%d);\n", d - 1);
      for (int k = 0; k < argc; k++)
        fprintf(f, "        valfree(&r%d);\n", d - argc - 1 + k);
      fprintf(f, "        r%d = ret;\n", d - argc - 1);
      fprintf(f, "    }\n");
      break;
    }
    case OPNEWARR: {
      uint16_t count = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      int actual_count = count & 0x7FFF;
      int is_stack = (count & 0x8000) != 0;
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue arr = valarr(%d);\n", actual_count);
      fprintf(f, "        valtoarr(arr)->count = %d;\n", actual_count);
      if (is_stack)
        fprintf(f, "        valtoarr(arr)->isstack = 1;\n");
      for (int k = 0; k < actual_count; k++)
        fprintf(f, "        valtoarr(arr)->items[%d] = r%d;\n", k, d - actual_count + k);
      fprintf(f, "        r%d = arr;\n", d - actual_count);
      fprintf(f, "    }\n");
      break;
    }
    case OPARRGET:
      fprintf(f, "    r%d = valarrget(r%d, r%d);\n", d - 2, d - 2, d - 1);
      break;
    case OPARRSET:
      fprintf(f, "    r%d = valarrset(r%d, r%d, r%d);\n", d - 3, d - 3, d - 2, d - 1);
      break;
    case OPNEWSTRUCT: {
      uint16_t tid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    r%d = valstruct(strpool[%d]);\n", d, tid);
      break;
    }
    case OPGETFIELD: {
      uint16_t fid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      if (ip + len + 2 <= end_ip && !is_jt[ip + len] && fn->chunk.code[ip + len] == OPCALLDYNAMIC) {
        uint8_t argc = fn->chunk.code[ip + len + 1];
        const char *mname = (g_aot_allow_fast_helpers && g_aot_cur_comp && fid < g_aot_cur_comp->strcount)
                                ? g_aot_cur_comp->strpool[fid]
                                : NULL;
        if (mname && argc == 2 && strcmp(mname, "Put") == 0) {
          fprintf(f, "    { AKSValue _r = aks_fast_hm_put(r%d, %d, r%d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = _r; r%d = valnull(); r%d = valnull(); }\n",
                  d - 1, fid, d - 3, d - 2, d - 1, d - 3, d - 2, d - 3, d - 2, d - 1);
          len += 2;
          break;
        }
        if (mname && argc == 1 && strcmp(mname, "Get") == 0) {
          fprintf(f, "    { AKSValue _r = aks_fast_hm_get(r%d, %d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = _r; r%d = valnull(); }\n",
                  d - 1, fid, d - 2, d - 1, d - 2, d - 2, d - 1);
          len += 2;
          break;
        }
        if (mname && argc == 1 && strcmp(mname, "Remove") == 0) {
          fprintf(f, "    { AKSValue _r = aks_fast_hm_remove(r%d, %d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = _r; r%d = valnull(); }\n",
                  d - 1, fid, d - 2, d - 1, d - 2, d - 2, d - 1);
          len += 2;
          break;
        }
        if (mname && argc == 1 && strcmp(mname, "ContainsKey") == 0) {
          fprintf(f, "    { AKSValue _r = aks_fast_hm_has(r%d, %d, r%d); aks_fast_drop(r%d); aks_fast_drop(r%d); r%d = _r; r%d = valnull(); }\n",
                  d - 1, fid, d - 2, d - 1, d - 2, d - 2, d - 1);
          len += 2;
          break;
        }
        fprintf(f, "    { AKSValue callargs[%d]; ", argc > 0 ? argc : 1);
        for (int k = 0; k < argc; k++)
          fprintf(f, "callargs[%d] = r%d; ", k, d - argc - 1 + k);
        fprintf(f, "AKSValue ret = aks_fast_call_method(r%d, %d, strpool[%d], callargs, %d); valfree(&r%d); ",
                d - 1, fid, fid, argc, d - 1);
        for (int k = 0; k < argc; k++)
          fprintf(f, "valfree(&r%d); ", d - argc - 1 + k);
        fprintf(f, "r%d = ret; }\n", d - argc - 1);
        len += 2;
      } else {
        fprintf(f, "    r%d = valstructget(r%d, %d);\n", d - 1, d - 1, fid);
      }
      break;
    }
    case OPSETFIELD: {
      uint16_t fid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    r%d = valstructset(r%d, r%d, %d);\n", d - 2, d - 2, d - 1, fid);
      break;
    }
    case OPINC:
      fprintf(f, "    r%d = valinc(r%d);\n", d - 1, d - 1);
      break;
    case OPDEC:
      fprintf(f, "    r%d = valdec(r%d);\n", d - 1, d - 1);
      break;
    case OPPUSHFN: {
      uint16_t fnid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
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
      fprintf(f, "        tryhandlers[tryhandlercount].vtop = vtop; tryhandlers[tryhandlercount].frame_ptr = &vtop; tryhandlers[tryhandlercount].def_base = %s;\n",
              has_defers ? "def_cnt" : "0");
      fprintf(f, "        if (setjmp(tryhandlers[tryhandlercount].buf) != 0) {\n");
      fprintf(f, "            vtop = tryhandlers[tryhandlercount].vtop; FREESTACKFROM(vtop); tryhandlercount--;\n");
      fprintf(f, "            r%d = gexception; gexception = valnull(); vtop++; goto label_%d;\n",
              d, ip + len + offset);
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
      fprintf(f, "    if (def_cnt < 64) { def_lbls[def_cnt] = %d; def_err[def_cnt++] = %d; }\n",
              ip + len + off, op == OPERRDEFERPUSH ? 1 : 0);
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
        fprintf(f, "    def_min = (tryhandlercount > 0 && tryhandlers[tryhandlercount-1].frame_ptr == &vtop) ? tryhandlers[tryhandlercount-1].def_base : 0; if (def_cnt > def_min) { def_rethrow = 1; goto unwind_defers_%d; }\n",
                fn->id);
      fprintf(f, "    if (tryhandlercount > 0) longjmp(tryhandlers[tryhandlercount - 1].buf, 1);\n");
      fprintf(f, "    fprintf(stderr, \"Unhandled exception: \"); if (aot_val_has_secret(gexception)) fprintf(stderr, \"[REDACTED:secret]\\n\"); else valprintln(gexception); exit(1);\n");
      break;
    case OPCASTINT:
      fprintf(f, "    r%d = aot_cast_int(r%d);\n", d - 1, d - 1);
      break;
    case OPCASTFLOAT:
      fprintf(f, "    r%d = aot_cast_float(r%d);\n", d - 1, d - 1);
      break;
    case OPCASTBOOL:
      fprintf(f, "    r%d = aot_cast_bool(r%d);\n", d - 1, d - 1);
      break;
    case OPCASTSTR:
      fprintf(f, "    r%d = aot_cast_str(r%d);\n", d - 1, d - 1);
      break;
    case OPISERR:
      fprintf(f, "    r%d = aot_iserr(r%d);\n", d - 1, d - 1);
      break;
    case OPUNWRAP:
      fprintf(f, "    r%d = aot_unwrap(r%d);\n", d - 1, d - 1);
      break;
    case OPPRINTREPL:
      fprintf(f, "    valprintln(r%d); valfree(&r%d); r%d = valnull();\n", d - 1, d - 1, d - 1);
      break;
    case OPPUSHREF: {
      uint16_t slot = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      fprintf(f, "    r%d = valcopy(local_%d);\n", d, slot);
      break;
    }
    case OPDEREF:
    case OP_STATIC_RELEASE:
      break;
    case OPNEWTUPLE: {
      uint16_t cnt = (uint16_t)(((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]) & 0x7FFF);
      fprintf(f, "    { AKSValue arr = valarr(%d); valtoarr(arr)->count = %d; ", cnt, cnt);
      for (int k = 0; k < cnt; k++)
        fprintf(f, "valtoarr(arr)->items[%d] = r%d; r%d = valnull(); ", k, d - cnt + k, d - cnt + k);
      fprintf(f, "r%d = arr; }\n", d - cnt);
      break;
    }
    case OPRETURN:
      fprintf(f, "    goto %s;\n", cleanup_lbl);
      break;
    case OPRETURNVAL:
      fprintf(f, "    {\n");
      if (split_fn0_mode == 1) {
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        EmitPreludeWriteback(f, maxlocalslot);
        fprintf(f, "        return;\n");
      } else {
        fprintf(f, "        AKSValue ret = valcopy(r%d);\n", d - 1);
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        for (int k = 0; k <= maxlocalslot; k++) {
          if (k < AOT_SROA_MAX_LOCALS && sroa.slot_to_group[k] >= 0)
            continue;
          fprintf(f, "        valfree(&local_%d);\n", k);
        }
        EmitSroaFreeAll(f, &sroa, "        ");
        fprintf(f, "        return ret;\n");
      }
      fprintf(f, "    }\n");
      break;
    case OPTAILCALL: {
      uint16_t fnid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      uint8_t argc = fn->chunk.code[ip + 3];
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue callargs[%d];\n", argc > 0 ? argc : 1);
      if (fnid == 65535) {
        for (int k = 0; k < argc; k++)
          fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc - 1 + k);
        fprintf(f, "        AKSValue ret = calldynamic(r%d, callargs, %d);\n", d - 1, argc);
        fprintf(f, "        valfree(&r%d);\n", d - 1);
        for (int k = 0; k < argc; k++)
          fprintf(f, "        valfree(&r%d);\n", d - argc - 1 + k);
      } else {
        for (int k = 0; k < argc; k++)
          fprintf(f, "        callargs[%d] = r%d;\n", k, d - argc + k);
        fprintf(f, "        AKSValue ret = fn_%d(callargs, %d);\n", fnid, argc);
        for (int k = 0; k < argc; k++)
          fprintf(f, "        valfree(&r%d);\n", d - argc + k);
      }
      if (split_fn0_mode == 1) {
        fprintf(f, "        valfree(&ret);\n");
        EmitPreludeWriteback(f, maxlocalslot);
        fprintf(f, "        return;\n");
      } else {
        for (int k = 0; k <= maxlocalslot; k++) {
          if (k < AOT_SROA_MAX_LOCALS && sroa.slot_to_group[k] >= 0)
            continue;
          fprintf(f, "        valfree(&local_%d);\n", k);
        }
        EmitSroaFreeAll(f, &sroa, "        ");
        fprintf(f, "        return ret;\n");
      }
      fprintf(f, "    }\n");
      break;
    }
    case OPSPAWN: {
      uint16_t fnid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      uint8_t argc = fn->chunk.code[ip + 3];
      int safe_argc = (argc < 32) ? argc : 32;
      int baseidx = (fnid == 65535) ? (d - argc - 1) : (d - argc);
      fprintf(f, "    {\n");
      fprintf(f, "        SpawnThreadArgs *targs = malloc(sizeof(SpawnThreadArgs));\n");
      fprintf(f, "        if (!targs) abort();\n");
      fprintf(f, "        targs->argc = %d;\n", safe_argc);
      if (fnid == 65535) {
        fprintf(f, "        AKSValue calleeval = r%d;\n", d - 1);
        fprintf(f, "        if (valtype(calleeval) != VALFN) { fprintf(stderr, \"Callee is not a function\\\\n\"); exit(1); }\n");
        fprintf(f, "        targs->fnid = valtofn(calleeval);\n");
      } else {
        fprintf(f, "        targs->fnid = %d;\n", fnid);
      }
      for (int k = 0; k < safe_argc; k++)
        fprintf(f, "        targs->args[%d] = valcopy(r%d);\n", k, baseidx + k);
      fprintf(f, "        AOTTask *task = calloc(1, sizeof(AOTTask));\n");
      fprintf(f, "        task->refcount = 2;\n");
      fprintf(f, "        InitializeCriticalSection(&task->lock);\n");
      fprintf(f, "        InitializeConditionVariable(&task->cond);\n");
      fprintf(f, "        targs->task = task;\n");
      fprintf(f, "        task->threadhandle = CreateThread(NULL, 0, SpawnThreadProc, targs, CREATE_SUSPENDED, NULL);\n");
      fprintf(f, "        ResumeThread(task->threadhandle);\n");
      if (fnid == 65535)
        fprintf(f, "        valfree(&r%d);\n", d - 1);
      for (int k = 0; k < argc; k++)
        fprintf(f, "        valfree(&r%d);\n", baseidx + k);
      fprintf(f, "        r%d = valtask(task);\n", baseidx);
      fprintf(f, "    }\n");
      break;
    }
    case OPAWAIT:
      fprintf(f, "    {\n");
      fprintf(f, "        AKSValue timeoutval = r%d;\n", d - 1);
      fprintf(f, "        AKSValue taskval = r%d;\n", d - 2);
      fprintf(f, "        if (valtype(taskval) != VALTASK) { fprintf(stderr, \"await operand is not a task\\\\n\"); exit(1); }\n");
      fprintf(f, "        AOTTask *t = (AOTTask*)valtotask(taskval);\n");
      fprintf(f, "        uint64_t t_ms = 0xFFFFFFFFFFFFFFFFULL;\n");
      fprintf(f, "        if (valtype(timeoutval) == VALINT) t_ms = (uint64_t)valtoint(timeoutval);\n");
      fprintf(f, "        else if (valtype(timeoutval) == VALFLOAT) t_ms = (uint64_t)valtofloat(timeoutval);\n");
      fprintf(f, "        AOTTask *curr = g_current_task;\n");
      fprintf(f, "        int timed_out = 0;\n");
      fprintf(f, "        uint64_t start_time = aot_get_time_ms();\n");
      fprintf(f, "        if (curr) { EnterCriticalSection(&curr->lock); curr->blocked_lock = &t->lock; curr->blocked_cond = &t->cond; LeaveCriticalSection(&curr->lock); }\n");
      fprintf(f, "        while (1) {\n");
      fprintf(f, "            if (curr) {\n");
      fprintf(f, "                EnterCriticalSection(&curr->lock);\n");
      fprintf(f, "                if (curr->cancelled) { curr->cancelled = 0; curr->blocked_lock = NULL; curr->blocked_cond = NULL; LeaveCriticalSection(&curr->lock); aot_raise_cancelled(); }\n");
      fprintf(f, "                LeaveCriticalSection(&curr->lock);\n");
      fprintf(f, "            }\n");
      fprintf(f, "            EnterCriticalSection(&t->lock);\n");
      fprintf(f, "            if (t->completed) { LeaveCriticalSection(&t->lock); break; }\n");
      fprintf(f, "            LeaveCriticalSection(&t->lock);\n");
      fprintf(f, "            if (t_ms != 0xFFFFFFFFFFFFFFFFULL && aot_get_time_ms() - start_time >= t_ms) { timed_out = 1; break; }\n");
      fprintf(f, "            sleepms(1);\n");
      fprintf(f, "        }\n");
      fprintf(f, "        if (curr) { EnterCriticalSection(&curr->lock); curr->blocked_lock = NULL; curr->blocked_cond = NULL; LeaveCriticalSection(&curr->lock); }\n");
      fprintf(f, "        if (timed_out) {\n");
      fprintf(f, "            gexception = valstr(\"TimeoutError: await timed out\");\n");
      fprintf(f, "            if (tryhandlercount > 0) longjmp(tryhandlers[tryhandlercount - 1].buf, 1);\n");
      fprintf(f, "            fprintf(stderr, \"Unhandled exception: TimeoutError: await timed out\\\\n\"); exit(1);\n");
      fprintf(f, "        }\n");
      fprintf(f, "        EnterCriticalSection(&t->lock); AKSValue res = valcopy(t->result); LeaveCriticalSection(&t->lock);\n");
      fprintf(f, "        valfree(&taskval); valfree(&timeoutval);\n");
      fprintf(f, "        r%d = res;\n", d - 2);
      fprintf(f, "    }\n");
      break;
    case OPSELECT: {
      uint16_t count = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      uint8_t has_default = fn->chunk.code[ip + 3];
      int *case_targets = (int *)malloc((size_t)(count > 0 ? count : 1) * sizeof(int));
      if (!case_targets)
        break;
      for (int i = 0; i < count; i++) {
        int offset_pos = ip + 4 + i * 2;
        int16_t rel_offset = (int16_t)((fn->chunk.code[offset_pos] << 8) | fn->chunk.code[offset_pos + 1]);
        case_targets[i] = offset_pos + 2 + rel_offset;
      }
      int default_target = -1;
      if (has_default) {
        int offset_pos = ip + 4 + count * 2;
        int16_t rel_offset = (int16_t)((fn->chunk.code[offset_pos] << 8) | fn->chunk.code[offset_pos + 1]);
        default_target = offset_pos + 2 + rel_offset;
      }
      fprintf(f, "    {\n");
      fprintf(f, "        AOTChannel *chans[%d]; int is_send[%d]; AKSValue send_vals[%d];\n",
              count > 0 ? count : 1, count > 0 ? count : 1, count > 0 ? count : 1);
      for (int i = 0; i < count; i++) {
        int base = d - 3 * count + i * 3;
        fprintf(f, "        chans[%d] = (AOTChannel*)valtochan(r%d);\n", i, base);
        fprintf(f, "        send_vals[%d] = r%d;\n", i, base + 1);
        fprintf(f, "        is_send[%d] = (int)valtoint(r%d);\n", i, base + 2);
      }
      fprintf(f, "        int chosen = aotselect(chans, is_send, %d, %d);\n", count, (int)has_default);
      if (has_default) {
        fprintf(f, "        if (chosen == -1) {\n");
        for (int i = 0; i < count; i++) {
          int base = d - 3 * count + i * 3;
          fprintf(f, "            valfree(&r%d); valfree(&r%d); valfree(&r%d);\n", base, base + 1, base + 2);
        }
        fprintf(f, "            r%d = valnull(); goto label_%d;\n", d - 3 * count, default_target);
        fprintf(f, "        }\n");
      }
      for (int i = 0; i < count; i++) {
        fprintf(f, "        if (chosen == %d) {\n", i);
        for (int j = 0; j < count; j++) {
          int base = d - 3 * count + j * 3;
          fprintf(f, "            valfree(&r%d);\n", base);
          if (j != i)
            fprintf(f, "            valfree(&r%d);\n", base + 1);
          fprintf(f, "            valfree(&r%d);\n", base + 2);
        }
        fprintf(f, "            AOTChannel *ch = chans[%d];\n", i);
        fprintf(f, "            if (is_send[%d]) { aotchansend(ch, send_vals[%d]); valfree(&r%d); r%d = valnull(); }\n",
                i, i, d - 3 * count + i * 3 + 1, d - 3 * count);
        fprintf(f, "            else { r%d = aotchanrecv(ch); }\n", d - 3 * count);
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

  AotEmitDeferDispatcherRange(f, fn, start_ip, end_ip, cleanup_lbl);
  fprintf(f, "%s:\n", cleanup_lbl);
  if (split_fn0_mode == 1) {
    EmitPreludeWriteback(f, maxlocalslot);
    fprintf(f, "    return;\n");
  } else {
    for (int i = 0; i <= maxlocalslot; i++) {
      if (i < AOT_SROA_MAX_LOCALS && sroa.slot_to_group[i] >= 0)
        continue;
      fprintf(f, "    valfree(&local_%d);\n", i);
    }
    EmitSroaFreeAll(f, &sroa, "    ");
    fprintf(f, "    return valnull();\n");
  }
  fprintf(f, "    #undef FREESTACKFROM\n");
  fprintf(f, "}\n\n");

  free(depths);
  free(is_jt);
}

static void EmitEscapedCStr(FILE *f, const char *s) {
  fputc('"', f);
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      if (*p == '"')
        fputs("\\\"", f);
      else if (*p == '\\')
        fputs("\\\\", f);
      else if (*p == '\n')
        fputs("\\n", f);
      else if (*p == '\r')
        fputs("\\r", f);
      else if (*p == '\t')
        fputs("\\t", f);
      else if (*p < 0x20)
        fprintf(f, "\\x%02x", (unsigned)*p);
      else
        fputc((int)*p, f);
    }
  }
  fputc('"', f);
}

static void EmitRtWrappers(FILE *f) {
  fputs(
      "AKSValue aks_rt_valadd(AKSValue a, AKSValue b) { return valadd(a, b); }\n"
      "AKSValue aks_rt_valsub(AKSValue a, AKSValue b) { return valsub(a, b); }\n"
      "AKSValue aks_rt_valmul(AKSValue a, AKSValue b) { return valmul(a, b); }\n"
      "AKSValue aks_rt_valdiv(AKSValue a, AKSValue b) { return valdiv(a, b); }\n"
      "AKSValue aks_rt_valmod(AKSValue a, AKSValue b) { return valmod(a, b); }\n"
      "AKSValue aks_rt_valneg(AKSValue a) { return valneg(a); }\n"
      "AKSValue aks_rt_vallt(AKSValue a, AKSValue b) { return vallt(a, b); }\n"
      "AKSValue aks_rt_valgt(AKSValue a, AKSValue b) { return valgt(a, b); }\n"
      "AKSValue aks_rt_vallte(AKSValue a, AKSValue b) { return vallte(a, b); }\n"
      "AKSValue aks_rt_valgte(AKSValue a, AKSValue b) { return valgte(a, b); }\n"
      "AKSValue aks_rt_valeq(AKSValue a, AKSValue b) { return valeq(a, b); }\n"
      "AKSValue aks_rt_valneq(AKSValue a, AKSValue b) { return valneq(a, b); }\n"
      "AKSValue aks_rt_valand(AKSValue a, AKSValue b) { return valand(a, b); }\n"
      "AKSValue aks_rt_valor(AKSValue a, AKSValue b) { return valor(a, b); }\n"
      "AKSValue aks_rt_valnot(AKSValue a) { return valnot(a); }\n"
      "AKSValue aks_rt_valinc(AKSValue v) { return valinc(v); }\n"
      "AKSValue aks_rt_valdec(AKSValue v) { return valdec(v); }\n"
      "AKSValue aks_rt_valarrget(AKSValue a, AKSValue i) { return valarrget(a, i); }\n"
      "AKSValue aks_rt_valarrset(AKSValue v, AKSValue a, AKSValue i) { return valarrset(v, a, i); }\n"
      "int aks_rt_valistruthy(AKSValue v) { return valistruthy(v); }\n"
      "int aks_rt_ensure_try(void) { return aot_ensure_try(); }\n\n",
      f);
}

static void EmitSplitUserPreamble(FILE *f) {
  AotEmitRuntimeHeader(f, 1, 1);
  AotEmitCoreValueDefs(f);
  fputs(
      "extern THREAD_LOCAL AOTTask *g_current_task;\n"
      "extern THREAD_LOCAL TryHandler *tryhandlers;\n"
      "extern THREAD_LOCAL int tryhandlercount, tryhandlercap;\n"
      "extern THREAD_LOCAL AKSValue gexception;\n"
      "extern GlobalVar *globals;\n"
      "extern int globalcount, globalcap;\n"
      "extern int gActiveStrs, gactivearrs, gactivestructs;\n"
      "extern AKSValue getglobal(int gsid);\n"
      "extern void setglobal(int gsid, AKSValue val);\n"
      "extern AKSValue valstructget(AKSValue obj, int gsid);\n"
      "extern AKSValue valstructset(AKSValue val, AKSValue obj, int gsid);\n"
      "extern AKSValue valrange(AKSValue startval, AKSValue endval);\n"
      "extern AKSValue calldynamic(AKSValue callee, AKSValue *args, int argc);\n"
      "extern AOTChannel *aotchannew(int capacity);\n"
      "extern void aotchansend(AOTChannel *c, AKSValue val);\n"
      "extern AKSValue aotchanrecv(AOTChannel *c);\n"
      "extern void aotchanclose(AOTChannel *c);\n"
      "extern void aotchanfree(AOTChannel *c);\n"
      "extern int aotselect(AOTChannel **chans, int *is_send, int count, int has_default);\n"
      "extern DWORD WINAPI SpawnThreadProc(LPVOID lpParam);\n"
      "extern void aot_raise_cancelled(void);\n"
      "extern AKSValue valtostr(AKSValue a);\n"
      "extern void valprint(AKSValue v);\n"
      "extern void valprintln(AKSValue v);\n"
      "extern AKSValue valtypeof(AKSValue v);\n"
      "extern AKSValue aks_rt_valadd(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valsub(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valmul(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valdiv(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valmod(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valneg(AKSValue a);\n"
      "extern AKSValue aks_rt_vallt(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valgt(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_vallte(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valgte(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valeq(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valneq(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valand(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valor(AKSValue a, AKSValue b);\n"
      "extern AKSValue aks_rt_valnot(AKSValue a);\n"
      "extern AKSValue aks_rt_valinc(AKSValue v);\n"
      "extern AKSValue aks_rt_valdec(AKSValue v);\n"
      "extern AKSValue aks_rt_valarrget(AKSValue a, AKSValue i);\n"
      "extern AKSValue aks_rt_valarrset(AKSValue v, AKSValue a, AKSValue i);\n"
      "extern int aks_rt_valistruthy(AKSValue v);\n"
      "extern int aks_rt_ensure_try(void);\n"
      "typedef struct { AKSValue key; AKSValue val; } AOTMapEntry;\n"
      "typedef struct { AOTMapEntry *entries; uint8_t *states; int cap; int count; int tombed; } AOTNativeHashMap;\n"
      "extern int aot_map_rehash(AOTNativeHashMap *m, int nc);\n"
      "extern void aot_map_free(void *raw);\n"
      "extern uint64_t aot_map_hash(AKSValue v, int d);\n"
      "extern int aot_map_find(AOTNativeHashMap *m, AKSValue k, uint64_t h, int *ft);\n"
      "#define AKS_SPLIT_USER_FAST_METHOD 1\n"
      "#undef aks_fast_call_method\n"
      "extern void aks_prelude_fn0(AKSValue *fn0_locals, int fn0_nlocals);\n"
      "#if defined(__GNUC__) || defined(__clang__)\n"
      "#define AKS_UNLIKELY(x) __builtin_expect(!!(x), 0)\n"
      "#define AKS_LIKELY(x) __builtin_expect(!!(x), 1)\n"
      "#define AKS_NOINLINE __attribute__((noinline))\n"
      "#else\n"
      "#define AKS_UNLIKELY(x) (x)\n"
      "#define AKS_LIKELY(x) (x)\n"
      "#define AKS_NOINLINE __declspec(noinline)\n"
      "#endif\n"
      "ALWAYS_INLINE AKSValue aks_fast_valcopy(AKSValue v) {\n"
      "    if (AKS_LIKELY(v < 0xFFF4000000000000ULL)) return v;\n"
      "    uint64_t t = v >> 48;\n"
      "    if (t == 0xFFF4ULL) { AKSString *sp = (AKSString *)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL); if (AKS_LIKELY(sp)) InterlockedIncrement(&sp->refcount); return v; }\n"
      "    if (t == 0xFFF5ULL) { AKSArray *a = (AKSArray *)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL); if (AKS_LIKELY(a)) a->refcount++; return v; }\n"
      "    if (t == 0xFFF6ULL) { AKSStruct *s = (AKSStruct *)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL); if (AKS_LIKELY(s)) s->refcount++; return v; }\n"
      "    return valcopy_heap(v);\n"
      "}\n"
      "ALWAYS_INLINE void aks_fast_drop(AKSValue v) {\n"
      "    if (AKS_LIKELY(v < 0xFFF4000000000000ULL)) return;\n"
      "    uint64_t t = v >> 48;\n"
      "    if (t == 0xFFF5ULL) { AKSArray *a = (AKSArray *)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL); if (AKS_LIKELY(a && a->refcount > 1)) { a->refcount--; return; } }\n"
      "    else if (t == 0xFFF6ULL) { AKSStruct *s = (AKSStruct *)(uintptr_t)(v & 0x0000FFFFFFFFFFFFULL); if (AKS_LIKELY(s && s->refcount > 1)) { s->refcount--; return; } }\n"
      "    AKSValue _t = v; valfreefunc(&_t);\n"
      "}\n"
      "#define valcopy aks_fast_valcopy\n"
      "static inline AKSValue aks_fast_valadd(AKSValue a, AKSValue b) {\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n"
      "        int64_t res = (((int64_t)(a << 16)) >> 16) + (((int64_t)(b << 16)) >> 16);\n"
      "        if (res >= -140737488355328LL && res <= 140737488355327LL)\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)res & 0x0000FFFFFFFFFFFFULL);\n"
      "    }\n"
      "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n"
      "        union { uint64_t u; double d; } ua, ub, ur;\n"
      "        ua.u = a; ub.u = b; ur.d = ua.d + ub.d;\n"
      "        return (ur.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : ur.u;\n"
      "    }\n"
      "    return aks_rt_valadd(a, b);\n"
      "}\n"
      "static inline AKSValue aks_fast_valsub(AKSValue a, AKSValue b) {\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n"
      "        int64_t res = (((int64_t)(a << 16)) >> 16) - (((int64_t)(b << 16)) >> 16);\n"
      "        if (res >= -140737488355328LL && res <= 140737488355327LL)\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)res & 0x0000FFFFFFFFFFFFULL);\n"
      "    }\n"
      "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n"
      "        union { uint64_t u; double d; } ua, ub, ur;\n"
      "        ua.u = a; ub.u = b; ur.d = ua.d - ub.d;\n"
      "        return (ur.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : ur.u;\n"
      "    }\n"
      "    return aks_rt_valsub(a, b);\n"
      "}\n"
      "static inline AKSValue aks_fast_valmul(AKSValue a, AKSValue b) {\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n"
      "        int64_t ia = ((int64_t)(a << 16)) >> 16;\n"
      "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n"
      "        int64_t res = 0;\n"
      "#if defined(__GNUC__) || defined(__clang__)\n"
      "        if (!__builtin_mul_overflow(ia, ib, &res) && res >= -140737488355328LL && res <= 140737488355327LL)\n"
      "#else\n"
      "        res = ia * ib;\n"
      "        if ((ia == 0 || (res / ia == ib)) && res >= -140737488355328LL && res <= 140737488355327LL)\n"
      "#endif\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)res & 0x0000FFFFFFFFFFFFULL);\n"
      "    }\n"
      "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n"
      "        union { uint64_t u; double d; } ua, ub, ur;\n"
      "        ua.u = a; ub.u = b; ur.d = ua.d * ub.d;\n"
      "        return (ur.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : ur.u;\n"
      "    }\n"
      "    return aks_rt_valmul(a, b);\n"
      "}\n"
      "static inline AKSValue aks_fast_valdiv(AKSValue a, AKSValue b) {\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n"
      "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n"
      "        if (ib != 0) {\n"
      "            int64_t ia = ((int64_t)(a << 16)) >> 16;\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)(ia / ib) & 0x0000FFFFFFFFFFFFULL);\n"
      "        }\n"
      "    }\n"
      "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) {\n"
      "        union { uint64_t u; double d; } ua, ub, ur;\n"
      "        ua.u = a; ub.u = b; ur.d = ua.d / ub.d;\n"
      "        return (ur.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : ur.u;\n"
      "    }\n"
      "    return aks_rt_valdiv(a, b);\n"
      "}\n"
      "static inline AKSValue aks_fast_valmod(AKSValue a, AKSValue b) {\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) {\n"
      "        int64_t ib = ((int64_t)(b << 16)) >> 16;\n"
      "        if (ib != 0) {\n"
      "            int64_t ia = ((int64_t)(a << 16)) >> 16;\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)(ia % ib) & 0x0000FFFFFFFFFFFFULL);\n"
      "        }\n"
      "    }\n"
      "    return aks_rt_valmod(a, b);\n"
      "}\n"
      "static inline AKSValue aks_fast_valneg(AKSValue a) {\n"
      "    if ((a >> 48) == 0xFFF1ULL) {\n"
      "        int64_t ia = ((int64_t)(a << 16)) >> 16;\n"
      "        if (ia > -140737488355328LL)\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)(-ia) & 0x0000FFFFFFFFFFFFULL);\n"
      "    }\n"
      "    if (a < VALFLOATLIMIT) {\n"
      "        union { uint64_t u; double d; } ua, ur;\n"
      "        ua.u = a; ur.d = -ua.d;\n"
      "        return (ur.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : ur.u;\n"
      "    }\n"
      "    return aks_rt_valneg(a);\n"
      "}\n"
      "static inline AKSValue aks_fast_valinc(AKSValue v) {\n"
      "    if ((v >> 48) == 0xFFF1ULL) {\n"
      "        int64_t ia = ((int64_t)(v << 16)) >> 16;\n"
      "        if (ia < 140737488355327LL)\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)(ia + 1) & 0x0000FFFFFFFFFFFFULL);\n"
      "    }\n"
      "    return aks_rt_valinc(v);\n"
      "}\n"
      "static inline AKSValue aks_fast_valdec(AKSValue v) {\n"
      "    if ((v >> 48) == 0xFFF1ULL) {\n"
      "        int64_t ia = ((int64_t)(v << 16)) >> 16;\n"
      "        if (ia > -140737488355328LL)\n"
      "            return (0xFFF1ULL << 48) | ((uint64_t)(ia - 1) & 0x0000FFFFFFFFFFFFULL);\n"
      "    }\n"
      "    return aks_rt_valdec(v);\n"
      "}\n"
      "static inline int aks_fast_valistruthy(AKSValue v) {\n"
      "    uint64_t tag = v >> 48;\n"
      "    if (tag == 0xFFF2ULL) return (int)(v & 1);\n"
      "    if (tag == 0xFFF1ULL) return (((int64_t)(v << 16)) >> 16) != 0;\n"
      "    if (tag == 0xFFF3ULL) return 0;\n"
      "    return aks_rt_valistruthy(v);\n"
      "}\n"
      "#define AKS_FAST_CMP(fn_b, fn_v, op, rt_fn) \\\n"
      "static inline int fn_b(AKSValue a, AKSValue b) { \\\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) \\\n"
      "        return (((int64_t)(a << 16)) >> 16) op (((int64_t)(b << 16)) >> 16); \\\n"
      "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) { \\\n"
      "        union { uint64_t u; double d; } ua, ub; ua.u = a; ub.u = b; \\\n"
      "        return ua.d op ub.d; \\\n"
      "    } \\\n"
      "    AKSValue _r = rt_fn(a, b); int _b = aks_fast_valistruthy(_r); valfree(&_r); return _b; \\\n"
      "} \\\n"
      "static inline AKSValue fn_v(AKSValue a, AKSValue b) { \\\n"
      "    if (((a >> 48) == 0xFFF1ULL) & ((b >> 48) == 0xFFF1ULL)) \\\n"
      "        return (0xFFF2ULL << 48) | ((((int64_t)(a << 16)) >> 16) op (((int64_t)(b << 16)) >> 16)); \\\n"
      "    if (a < VALFLOATLIMIT && b < VALFLOATLIMIT) { \\\n"
      "        union { uint64_t u; double d; } ua, ub; ua.u = a; ub.u = b; \\\n"
      "        return (0xFFF2ULL << 48) | (ua.d op ub.d); \\\n"
      "    } \\\n"
      "    return rt_fn(a, b); \\\n"
      "}\n"
      "AKS_FAST_CMP(aks_fast_lt_b, aks_fast_vallt, <, aks_rt_vallt)\n"
      "AKS_FAST_CMP(aks_fast_gt_b, aks_fast_valgt, >, aks_rt_valgt)\n"
      "AKS_FAST_CMP(aks_fast_lte_b, aks_fast_vallte, <=, aks_rt_vallte)\n"
      "AKS_FAST_CMP(aks_fast_gte_b, aks_fast_valgte, >=, aks_rt_valgte)\n"
      "AKS_FAST_CMP(aks_fast_eq_b, aks_fast_valeq, ==, aks_rt_valeq)\n"
      "AKS_FAST_CMP(aks_fast_neq_b, aks_fast_valneq, !=, aks_rt_valneq)\n"
      "#undef AKS_FAST_CMP\n"
      "static inline AKSValue aks_fast_valnot(AKSValue a) {\n"
      "    return (0xFFF2ULL << 48) | (aks_fast_valistruthy(a) ? 0 : 1);\n"
      "}\n"
      "static inline AKSValue aks_fast_valarrget2d_borrow(AKSValue arr, AKSValue row, AKSValue stride, AKSValue col) {\n"
      "    if (AKS_LIKELY(((arr >> 48) == 0xFFF5ULL) & ((row >> 48) == 0xFFF1ULL) &\n"
      "                   ((stride >> 48) == 0xFFF1ULL) & ((col >> 48) == 0xFFF1ULL))) {\n"
      "        int64_t r = ((int64_t)(row << 16)) >> 16;\n"
      "        int64_t s = ((int64_t)(stride << 16)) >> 16;\n"
      "        int64_t c = ((int64_t)(col << 16)) >> 16;\n"
      "        if (AKS_LIKELY((uint64_t)r < 65536ULL && (uint64_t)s < 65536ULL && (uint64_t)c < 65536ULL)) {\n"
      "            AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "            int64_t i = r * s + c;\n"
      "            if (AKS_LIKELY(a && !a->invalidated && (uint64_t)i < (uint64_t)a->count)) {\n"
      "                AKSValue ret = a->items[i];\n"
      "                if (AKS_UNLIKELY(ret >= 0xFFF4000000000000ULL)) ret = aks_fast_valcopy(ret);\n"
      "                return ret;\n"
      "            }\n"
      "        }\n"
      "    }\n"
      "    AKSValue _p = aks_fast_valmul(row, stride);\n"
      "    AKSValue _idx = aks_fast_valadd(_p, col);\n"
      "    aks_fast_drop(_p);\n"
      "    return aks_rt_valarrget(valcopy(arr), _idx);\n"
      "}\n"
      "static inline AKSValue aks_fast_valarrget_borrow(AKSValue arr, AKSValue idx) {\n"
      "    if (AKS_LIKELY(((arr >> 48) == 0xFFF5ULL) & ((idx >> 48) == 0xFFF1ULL))) {\n"
      "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "        int64_t i = ((int64_t)(idx << 16)) >> 16;\n"
      "        if (AKS_LIKELY(a && !a->invalidated && (uint64_t)i < (uint64_t)a->count)) {\n"
      "            AKSValue ret = a->items[i];\n"
      "            if (AKS_UNLIKELY(ret >= 0xFFF4000000000000ULL)) ret = aks_fast_valcopy(ret);\n"
      "            return ret;\n"
      "        }\n"
      "    }\n"
      "    return aks_rt_valarrget(valcopy(arr), valcopy(idx));\n"
      "}\n"
      "static inline AKSValue aks_fast_valarrget(AKSValue arr, AKSValue idx) {\n"
      "    if (((arr >> 48) == 0xFFF5ULL) & ((idx >> 48) == 0xFFF1ULL)) {\n"
      "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "        int64_t i = ((int64_t)(idx << 16)) >> 16;\n"
      "        if (a && !a->invalidated && (uint64_t)i < (uint64_t)a->count) {\n"
      "            AKSValue ret = a->items[i];\n"
      "            if (ret >= 0xFFF4000000000000ULL) ret = aks_fast_valcopy(ret);\n"
      "            if (a->refcount > 1) a->refcount--; else { AKSValue tmp = arr; valfreefunc(&tmp); }\n"
      "            return ret;\n"
      "        }\n"
      "    }\n"
      "    return aks_rt_valarrget(arr, idx);\n"
      "}\n"
      "static inline void aks_fast_valarrset_borrow_void(AKSValue val, AKSValue arr, AKSValue idx) {\n"
      "    if (((arr >> 48) == 0xFFF5ULL) & ((idx >> 48) == 0xFFF1ULL)) {\n"
      "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "        int64_t i = ((int64_t)(idx << 16)) >> 16;\n"
      "        if (a && !a->invalidated && (uint64_t)i < (uint64_t)a->count) {\n"
      "            AKSValue old = a->items[i];\n"
      "            if (old >= 0xFFF4000000000000ULL) valfreefunc(&old);\n"
      "            a->items[i] = val; a->homog_kind = 0;\n"
      "            return;\n"
      "        }\n"
      "    }\n"
      "    AKSValue _t = aks_rt_valarrset(val, valcopy(arr), valcopy(idx));\n"
      "    valfree(&_t);\n"
      "}\n"
      "static inline AKSValue aks_fast_valarrset(AKSValue val, AKSValue arr, AKSValue idx) {\n"
      "    if (((arr >> 48) == 0xFFF5ULL) & ((idx >> 48) == 0xFFF1ULL)) {\n"
      "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "        int64_t i = ((int64_t)(idx << 16)) >> 16;\n"
      "        if (a && !a->invalidated && (uint64_t)i < (uint64_t)a->count) {\n"
      "            AKSValue old = a->items[i];\n"
      "            if (old >= 0xFFF4000000000000ULL) valfreefunc(&old);\n"
      "            a->items[i] = val; a->homog_kind = 0;\n"
      "            if (val >= 0xFFF4000000000000ULL) val = aks_fast_valcopy(val);\n"
      "            if (a->refcount > 1) a->refcount--; else { AKSValue tmp = arr; valfreefunc(&tmp); }\n"
      "            return val;\n"
      "        }\n"
      "    }\n"
      "    return aks_rt_valarrset(val, arr, idx);\n"
      "}\n"
      "ALWAYS_INLINE uint64_t aks_fast_map_hash_int(AKSValue u) {\n"
      "    uint64_t h = (uint64_t)(((int64_t)(u << 16)) >> 16) * 11400714819323198485ULL;\n"
      "    return h ^ (h >> 32);\n"
      "}\n"
      "ALWAYS_INLINE int aks_fast_ctz32(uint32_t x) {\n"
      "#if defined(_MSC_VER)\n"
      "    unsigned long r = 0; _BitScanForward(&r, x); return (int)r;\n"
      "#else\n"
      "    return __builtin_ctz(x);\n"
      "#endif\n"
      "}\n"
      "ALWAYS_INLINE int aks_fast_map_find_raw(const AOTMapEntry *ent, const uint8_t *st, uint32_t mask, AKSValue k, uint64_t h, int *ft) {\n"
      "    uint32_t idx = (uint32_t)h & mask;\n"
      "    uint8_t tag = (uint8_t)(0x80U | (h >> 57));\n"
      "    int tomb = -1;\n"
      "#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)\n"
      "    __m128i vtag = _mm_set1_epi8((char)tag);\n"
      "    __m128i vzero = _mm_setzero_si128();\n"
      "    __m128i vtomb = _mm_set1_epi8(1);\n"
      "    for (;;) {\n"
      "        __m128i g = _mm_loadu_si128((const __m128i *)(st + idx));\n"
      "        uint32_t mm = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, vtag));\n"
      "        while (mm) { int b = aks_fast_ctz32(mm); uint32_t sidx = (idx + (uint32_t)b) & mask; if (ent[sidx].key == k) return (int)sidx; mm &= mm - 1U; }\n"
      "        uint32_t em = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, vzero));\n"
      "        if (em) {\n"
      "            if (ft) {\n"
      "                if (tomb >= 0) *ft = tomb;\n"
      "                else { uint32_t e0 = em & (0U - em); uint32_t tm = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, vtomb)) & (e0 - 1U); *ft = (int)((idx + (uint32_t)aks_fast_ctz32(tm ? tm : em)) & mask); }\n"
      "            }\n"
      "            return -1;\n"
      "        }\n"
      "        if (ft && tomb < 0) { uint32_t tm = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(g, vtomb)); if (tm) tomb = (int)((idx + (uint32_t)aks_fast_ctz32(tm)) & mask); }\n"
      "        idx = (idx + 16U) & mask;\n"
      "    }\n"
      "#else\n"
      "    for (;;) {\n"
      "        uint8_t s = st[idx];\n"
      "        if (s == 0) { if (ft) *ft = (tomb >= 0) ? tomb : (int)idx; return -1; }\n"
      "        if (s == tag && ent[idx].key == k) return (int)idx;\n"
      "        if (s == 1 && tomb < 0) tomb = (int)idx;\n"
      "        idx = (idx + 1U) & mask;\n"
      "    }\n"
      "#endif\n"
      "}\n"
      "ALWAYS_INLINE int aks_fast_map_find_int(AOTNativeHashMap *m, AKSValue k, uint64_t h, int *ft) {\n"
      "    return aks_fast_map_find_raw(m->entries, m->states, (uint32_t)(m->cap - 1), k, h, ft);\n"
      "}\n"
      "ALWAYS_INLINE void aks_fast_map_set_state(AOTNativeHashMap *m, int idx, uint8_t tg) {\n"
      "    m->states[idx] = tg; if (idx < 16) m->states[m->cap + idx] = tg;\n"
      "}\n"
      "AKS_NOINLINE static AKSValue aks_call_method_2_slow(AKSValue recv, int gsid, AKSValue a0, AKSValue a1) {\n"
      "    AKSValue args[2] = { a0, a1 }; return aot_call_method(recv, gsid, args, 2);\n"
      "}\n"
      "AKS_NOINLINE static AKSValue aks_call_method_1_slow(AKSValue recv, int gsid, AKSValue a0) {\n"
      "    AKSValue args[1] = { a0 }; return aot_call_method(recv, gsid, args, 1);\n"
      "}\n"
      "ALWAYS_INLINE AKSValue aks_fast_hm_put(AKSValue recv, int gsid, AKSValue k, AKSValue v) {\n"
      "    if (AKS_LIKELY((recv >> 48) == 0xFFF6ULL)) {\n"
      "        AKSStruct *s = valtoobj(recv);\n"
      "        if (AKS_LIKELY(s && !s->invalidated && s->native_free == aot_map_free && s->native_data)) {\n"
      "            AOTNativeHashMap *hm = (AOTNativeHashMap *)s->native_data;\n"
      "            if (AKS_UNLIKELY((hm->tombed + 1) * 4 >= hm->cap * 3))\n"
      "                aot_map_rehash(hm, (hm->count * 2 >= hm->cap) ? (hm->cap * 2) : hm->cap);\n"
      "            if (AKS_LIKELY((k >> 48) == 0xFFF1ULL)) {\n"
      "                uint64_t h = aks_fast_map_hash_int(k); int ins = -1;\n"
      "                int fi = aks_fast_map_find_int(hm, k, h, &ins);\n"
      "                if (fi >= 0) { aks_fast_drop(hm->entries[fi].val); hm->entries[fi].val = aks_fast_valcopy(v); }\n"
      "                else { if (hm->states[ins] == 0) hm->tombed++; hm->entries[ins].key = k; hm->entries[ins].val = aks_fast_valcopy(v); aks_fast_map_set_state(hm, ins, (uint8_t)(0x80U | (h >> 57))); hm->count++; }\n"
      "                return valnull();\n"
      "            }\n"
      "            uint64_t h = aot_map_hash(k, 0); int ins = -1;\n"
      "            int fi = aot_map_find(hm, k, h, &ins);\n"
      "            if (fi >= 0) { aks_fast_drop(hm->entries[fi].val); hm->entries[fi].val = aks_fast_valcopy(v); }\n"
      "            else { if (hm->states[ins] == 0) hm->tombed++; hm->entries[ins].key = aks_fast_valcopy(k); hm->entries[ins].val = aks_fast_valcopy(v); aks_fast_map_set_state(hm, ins, (uint8_t)(0x80U | (h >> 57))); hm->count++; }\n"
      "            return valnull();\n"
      "        }\n"
      "    }\n"
      "    return aks_call_method_2_slow(recv, gsid, k, v);\n"
      "}\n"
      "ALWAYS_INLINE AKSValue aks_fast_hm_get(AKSValue recv, int gsid, AKSValue k) {\n"
      "    if (AKS_LIKELY((recv >> 48) == 0xFFF6ULL)) {\n"
      "        AKSStruct *s = valtoobj(recv);\n"
      "        if (AKS_LIKELY(s && !s->invalidated && s->native_free == aot_map_free && s->native_data)) {\n"
      "            AOTNativeHashMap *hm = (AOTNativeHashMap *)s->native_data;\n"
      "            int fi = ((k >> 48) == 0xFFF1ULL) ? aks_fast_map_find_int(hm, k, aks_fast_map_hash_int(k), NULL) : aot_map_find(hm, k, aot_map_hash(k, 0), NULL);\n"
      "            return (fi >= 0) ? aks_fast_valcopy(hm->entries[fi].val) : valnull();\n"
      "        }\n"
      "    }\n"
      "    return aks_call_method_1_slow(recv, gsid, k);\n"
      "}\n"
      "ALWAYS_INLINE AKSValue aks_fast_hm_remove(AKSValue recv, int gsid, AKSValue k) {\n"
      "    if (AKS_LIKELY((recv >> 48) == 0xFFF6ULL)) {\n"
      "        AKSStruct *s = valtoobj(recv);\n"
      "        if (AKS_LIKELY(s && !s->invalidated && s->native_free == aot_map_free && s->native_data)) {\n"
      "            AOTNativeHashMap *hm = (AOTNativeHashMap *)s->native_data;\n"
      "            int fi = ((k >> 48) == 0xFFF1ULL) ? aks_fast_map_find_int(hm, k, aks_fast_map_hash_int(k), NULL) : aot_map_find(hm, k, aot_map_hash(k, 0), NULL);\n"
      "            if (fi >= 0) { AKSValue r = hm->entries[fi].val; aks_fast_drop(hm->entries[fi].key); hm->entries[fi].key = valnull(); hm->entries[fi].val = valnull(); aks_fast_map_set_state(hm, fi, 1); hm->count--; return r; }\n"
      "            return valnull();\n"
      "        }\n"
      "    }\n"
      "    return aks_call_method_1_slow(recv, gsid, k);\n"
      "}\n"
      "ALWAYS_INLINE AKSValue aks_fast_hm_has(AKSValue recv, int gsid, AKSValue k) {\n"
      "    if (AKS_LIKELY((recv >> 48) == 0xFFF6ULL)) {\n"
      "        AKSStruct *s = valtoobj(recv);\n"
      "        if (AKS_LIKELY(s && !s->invalidated && s->native_free == aot_map_free && s->native_data)) {\n"
      "            AOTNativeHashMap *hm = (AOTNativeHashMap *)s->native_data;\n"
      "            int fi = ((k >> 48) == 0xFFF1ULL) ? aks_fast_map_find_int(hm, k, aks_fast_map_hash_int(k), NULL) : aot_map_find(hm, k, aot_map_hash(k, 0), NULL);\n"
      "            return valbool(fi >= 0);\n"
      "        }\n"
      "    }\n"
      "    return aks_call_method_1_slow(recv, gsid, k);\n"
      "}\n"
      "static inline AKSValue aks_fast_call_method(AKSValue recv, int gsid, const char *m, AKSValue *args, int argc) {\n"
      "    if (m[0] == 'P' && m[1] == 'u' && m[2] == 't' && m[3] == 0 && argc == 2) return aks_fast_hm_put(recv, gsid, args[0], args[1]);\n"
      "    if (m[0] == 'G' && m[1] == 'e' && m[2] == 't' && m[3] == 0 && argc == 1) return aks_fast_hm_get(recv, gsid, args[0]);\n"
      "    if (m[0] == 'R' && m[1] == 'e' && m[2] == 'm' && m[3] == 'o' && m[4] == 'v' && m[5] == 'e' && m[6] == 0 && argc == 1) return aks_fast_hm_remove(recv, gsid, args[0]);\n"
      "    return aot_call_method(recv, gsid, args, argc);\n"
      "}\n"
      "extern AKSValue callstdlib(const char *name, AKSValue *args, int argc);\n"
      "AKS_NOINLINE static AKSValue aks_fast_append_slow(AKSValue arr, AKSValue val) {\n"
      "    AKSValue _args[2] = { arr, val };\n"
      "    AKSValue _r = callstdlib(\"append\", _args, 2);\n"
      "    aks_fast_drop(arr); aks_fast_drop(val);\n"
      "    return _r;\n"
      "}\n"
      "AKS_NOINLINE static int aks_arr_grow_slow(AKSArray *a) {\n"
      "    int nc = a->capacity ? a->capacity * 2 : 8;\n"
      "    AKSValue *ni = (AKSValue *)realloc(a->items, (size_t)nc * sizeof(AKSValue));\n"
      "    if (!ni) return 0;\n"
      "    a->items = ni; a->capacity = nc; return 1;\n"
      "}\n"
      "ALWAYS_INLINE AKSValue aks_fast_append(AKSValue arr, AKSValue val) {\n"
      "    if (AKS_LIKELY((arr >> 48) == 0xFFF5ULL)) {\n"
      "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "        if (AKS_LIKELY(a && !a->invalidated && (a->count < a->capacity || aks_arr_grow_slow(a)))) {\n"
      "            a->items[a->count++] = val; a->homog_kind = 0;\n"
      "            return arr;\n"
      "        }\n"
      "    }\n"
      "    return aks_fast_append_slow(arr, val);\n"
      "}\n"
      "ALWAYS_INLINE void aks_fast_append_void(AKSValue arr, AKSValue val) {\n"
      "    if (AKS_LIKELY((arr >> 48) == 0xFFF5ULL)) {\n"
      "        AKSArray *a = (AKSArray *)(uintptr_t)(arr & 0x0000FFFFFFFFFFFFULL);\n"
      "        if (AKS_LIKELY(a && !a->invalidated && (a->count < a->capacity || aks_arr_grow_slow(a)))) {\n"
      "            a->items[a->count++] = val; a->homog_kind = 0;\n"
      "            aks_fast_drop(arr);\n"
      "            return;\n"
      "        }\n"
      "    }\n"
      "    AKSValue _r = aks_fast_append_slow(arr, val); aks_fast_drop(_r);\n"
      "}\n"
      "#define valadd aks_fast_valadd\n"
      "#define valsub aks_fast_valsub\n"
      "#define valmul aks_fast_valmul\n"
      "#define valdiv aks_fast_valdiv\n"
      "#define valmod aks_fast_valmod\n"
      "#define valneg aks_fast_valneg\n"
      "#define vallt aks_fast_vallt\n"
      "#define valgt aks_fast_valgt\n"
      "#define vallte aks_fast_vallte\n"
      "#define valgte aks_fast_valgte\n"
      "#define valeq aks_fast_valeq\n"
      "#define valneq aks_fast_valneq\n"
      "#define valand aks_rt_valand\n"
      "#define valor aks_rt_valor\n"
      "#define valnot aks_fast_valnot\n"
      "#define valinc aks_fast_valinc\n"
      "#define valdec aks_fast_valdec\n"
      "#define valarrget aks_fast_valarrget\n"
      "#define valarrset aks_fast_valarrset\n"
      "#define valistruthy aks_fast_valistruthy\n"
      "#define aot_ensure_try aks_rt_ensure_try\n"
      "extern int aot_val_has_secret(AKSValue v);\n\n",
      f);
  AotEmitCastHelpers(f);
}

static void MarkUsedPreludeCalls(FnProto *fn, int start_ip, int end_ip,
                                 int prelude_fncount, uint8_t *used) {
  int ip = start_ip;
  while (ip < end_ip) {
    uint8_t op = fn->chunk.code[ip];
    int len = AotGetInstrLen(op, &fn->chunk.code[ip]);
    if (op == OPCALL || op == OPTAILCALL) {
      uint16_t fnid = (uint16_t)((fn->chunk.code[ip + 1] << 8) | fn->chunk.code[ip + 2]);
      if (fnid > 0 && fnid < prelude_fncount)
        used[fnid] = 1;
    }
    ip += len;
  }
}

int CompAotSplit(Compiler *c, const char *rt_c_path, const char *user_c_path,
                 int emit_rt, const char *outputpath) {
  if (!c || c->prelude_fncount <= 1 || c->prelude_fncount > c->fncount)
    return 0;

  if (emit_rt) {
    FILE *rf = fopen(rt_c_path, "w");
    if (!rf)
      return 0;
    AotEmitRuntimeAndPreludePublic(c, rf, 1, c->prelude_fncount);
    AotEmitCallDynamicPublic(rf, 1, c->prelude_fncount);
    g_aot_cur_comp = c;
    AotEmitFnBody(rf, c->fns[0], 0, c->prelude_fn0_end, "aks_prelude_fn0", 0, 1);
    for (int i = 1; i < c->prelude_fncount; i++) {
      FnProto *fn = c->fns[i];
      if (!fn)
        continue;
      char fname[64];
      snprintf(fname, sizeof(fname), "fn_%d", fn->id);
      fprintf(rf, "// Function: %s\n", fn->name);
      AotEmitFnBody(rf, fn, 0, fn->chunk.count, fname, 0, 0);
    }
    g_aot_cur_comp = NULL;
    EmitRtWrappers(rf);
    int rerr = ferror(rf);
    if (fclose(rf) != 0 || rerr)
      return 0;
  }

  FILE *uf = fopen(user_c_path, "w");
  if (!uf)
    return 0;

  EmitSplitUserPreamble(uf);

  // Security and runtime config globals live in user.c so policy flags never invalidate rt.o.
  fprintf(uf, "int gNoBoundsCheck = %d;\n", (gLockdownMode || gSandboxEnabled) ? 0 : gNoBoundsCheck);
  fprintf(uf, "int gStrictOvf = %d;\n", gStrictOvf);
  fprintf(uf, "int gTypeCheckingEnabled = %d;\n", gTypeCheckingEnabled);
  fprintf(uf, "int gBorrowCheckerEnabled = %d;\n", gBorrowCheckerEnabled);
  fprintf(uf, "int gImmutableByDefault = %d;\n", gImmutableByDefault);
  uint32_t baked_perms = (gLockdownMode || gSandboxEnabled) ? (gCapAllowMask & 0x7Fu) : 0xFFFFFFFFu;
  fprintf(uf, "const uint32_t g_aks_baked_perms = 0x%Xu;\n", baked_perms);
  const char *tp = AksCapGetTracePath();
  fprintf(uf, "const char *g_aks_baked_trace_path = ");
  if (tp && *tp)
    EmitEscapedCStr(uf, tp);
  else
    fprintf(uf, "NULL");
  fprintf(uf, ";\n");
  char net_rules[2048];
  int net_restricted = 0;
  if (AksCapExportNetAllowList(net_rules, sizeof(net_rules), &net_restricted) < 0) {
    net_rules[0] = '\0';
    net_restricted = 1;
  }
  fprintf(uf, "const char *g_aks_baked_net_rules = ");
  EmitEscapedCStr(uf, net_rules);
  fprintf(uf, ";\n");
  fprintf(uf, "const int g_aks_baked_net_restricted = %d;\n\n", net_restricted);

  fprintf(uf, "const char *strpool[] = {\n");
  for (int i = 0; i < c->strcount; i++) {
    fprintf(uf, "    ");
    EmitEscapedCStr(uf, c->strpool[i]);
    fprintf(uf, ",\n");
  }
  if (c->strcount == 0)
    fprintf(uf, "    \"\"\n");
  fprintf(uf, "};\n");
  fprintf(uf, "int strcount = %d;\n\n", c->strcount);

  fprintf(uf, "const char *gfnnames[] = {\n");
  for (int i = 0; i < c->fncount; i++) {
    fprintf(uf, "    ");
    EmitEscapedCStr(uf, c->fns[i]->name);
    fprintf(uf, ",\n");
  }
  if (c->fncount == 0)
    fprintf(uf, "    \"\"\n");
  fprintf(uf, "};\n");
  fprintf(uf, "const int gfncount = %d;\n\n", c->fncount);

  uint8_t *used_prelude = (uint8_t *)calloc((size_t)c->prelude_fncount, 1);
  int *mir_eligible = c->fncount > 0 ? (int *)calloc((size_t)c->fncount, sizeof(int)) : NULL;
  const MIRFunc **mir_funcs =
      c->fncount > 0 ? (const MIRFunc **)calloc((size_t)c->fncount, sizeof(const MIRFunc *)) : NULL;
  if (!used_prelude || !mir_eligible || !mir_funcs) {
    free(used_prelude);
    free(mir_eligible);
    free(mir_funcs);
    fclose(uf);
    return 0;
  }

  MarkUsedPreludeCalls(c->fns[0], c->prelude_fn0_end, c->fns[0]->chunk.count,
                       c->prelude_fncount, used_prelude);
  for (int i = c->prelude_fncount; i < c->fncount; i++) {
    if (c->fns[i])
      MarkUsedPreludeCalls(c->fns[i], 0, c->fns[i]->chunk.count,
                           c->prelude_fncount, used_prelude);
  }

  MIRModule *mir = (MIRModule *)c->mir_mod;
  if (mir) {
    for (int i = c->prelude_fncount; i < c->fncount; i++) {
      FnProto *fn = c->fns[i];
      if (!fn)
        continue;
      const MIRFunc *mfn = AotFindMIRFunc(mir, fn->name);
      if (AotCanLowerFuncScalarMIR(fn, mfn)) {
        mir_eligible[i] = 1;
        mir_funcs[i] = mfn;
      }
    }
    int changed = 1;
    while (changed) {
      changed = 0;
      for (int i = c->prelude_fncount; i < c->fncount; i++) {
        if (!mir_eligible[i])
          continue;
        const MIRFunc *mfn = mir_funcs[i];
        for (int b = 0; b < mfn->block_count && mir_eligible[i]; b++) {
          const MIRBlock *bb = &mfn->blocks[b];
          for (int k = 0; k < bb->inst_count; k++) {
            const MIRInst *in = &bb->insts[k];
            if (in->op == MIR_CALL) {
              int tid = AotFindFnIndex(c, in->sval);
              if (tid >= 0 && (tid < c->prelude_fncount || !mir_eligible[tid] ||
                               !mir_funcs[tid] || mir_funcs[tid]->param_count != in->argc)) {
                mir_eligible[i] = 0;
                changed = 1;
                break;
              }
            }
          }
        }
      }
    }
    for (int i = c->prelude_fncount; i < c->fncount; i++) {
      if (!mir_eligible[i])
        continue;
      const MIRFunc *mfn = mir_funcs[i];
      for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int k = 0; k < bb->inst_count; k++) {
          const MIRInst *in = &bb->insts[k];
          if (in->op == MIR_CLOSURE && in->sval) {
            int tid = AotFindFnIndex(c, in->sval);
            if (tid > 0 && tid < c->prelude_fncount)
              used_prelude[tid] = 1;
          }
        }
      }
    }
  }

  for (int i = 1; i < c->prelude_fncount; i++) {
    if (used_prelude[i])
      fprintf(uf, "extern AKSValue fn_%d(AKSValue *args, int argc);\n", i);
  }
  fprintf(uf, "static AKSValue fn_0(AKSValue *args, int argc);\n");
  for (int i = c->prelude_fncount; i < c->fncount; i++) {
    fprintf(uf, "static AKSValue fn_%d(AKSValue *args, int argc);\n", c->fns[i]->id);
    if (mir_eligible[i] && mir_funcs[i]) {
      const MIRFunc *mfn = mir_funcs[i];
      fprintf(uf, "static %s aot_mir_%d(", AotCTypeFromMIR(mfn->ret_ty.kind), c->fns[i]->id);
      for (int p = 0; p < mfn->param_count && p < mfn->local_count; p++)
        fprintf(uf, "%s%s", p ? ", " : "", AotCTypeFromMIR(mfn->locals[p].ty.kind));
      if (mfn->param_count == 0)
        fprintf(uf, "void");
      fprintf(uf, ");\n");
    }
  }
  fprintf(uf, "\n");

  fprintf(uf, "int aks_user_fn_expects_self(int fnid) {\n");
  fprintf(uf, "    switch (fnid) {\n");
  for (int i = c->prelude_fncount; i < c->fncount; i++) {
    FnProto *fn = c->fns[i];
    if (fn && fn->paramcount > 0 && fn->locals && strcmp(fn->locals[0].name, "self") == 0)
      fprintf(uf, "        case %d: return 1;\n", i);
  }
  fprintf(uf, "        default: return 0;\n");
  fprintf(uf, "    }\n}\n\n");

  fprintf(uf, "AKSValue aks_user_callfn(int fnid, AKSValue *args, int argc) {\n");
  fprintf(uf, "    switch (fnid) {\n");
  fprintf(uf, "        case 0: return fn_0(args, argc);\n");
  for (int i = c->prelude_fncount; i < c->fncount; i++) {
    fprintf(uf, "        case %d: return fn_%d(args, argc);\n", i, c->fns[i]->id);
  }
  fprintf(uf, "        default: return valnull();\n");
  fprintf(uf, "    }\n}\n\n");

  fprintf(uf, "// Function: %s (user slice)\n", c->fns[0]->name);
  g_aot_cur_comp = c;
  g_aot_allow_fast_helpers = 1;
  AotEmitFnBody(uf, c->fns[0], c->prelude_fn0_end, c->fns[0]->chunk.count, "fn_0", 1, 2);
  for (int i = c->prelude_fncount; i < c->fncount; i++) {
    FnProto *fn = c->fns[i];
    if (!fn)
      continue;
    fprintf(uf, "// Function: %s\n", fn->name);
    if (mir_eligible[i] && mir_funcs[i]) {
      AotEmitMIRFuncPair(uf, c, fn, mir_funcs[i]);
    } else {
      char fname[64];
      snprintf(fname, sizeof(fname), "fn_%d", fn->id);
      AotEmitFnBody(uf, fn, 0, fn->chunk.count, fname, 1, 0);
    }
  }
  g_aot_allow_fast_helpers = 0;
  g_aot_cur_comp = NULL;

  AotEmitEntryPoint(uf, c, outputpath);

  free(used_prelude);
  free(mir_eligible);
  free(mir_funcs);
  int uerr = ferror(uf);
  if (fclose(uf) != 0 || uerr)
    return 0;
  return 1;
}

static uint64_t Fnv1aMix(uint64_t h, const void *data, size_t n) {
  const unsigned char *p = (const unsigned char *)data;
  for (size_t i = 0; i < n; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ULL;
  }
  return h;
}

static uint64_t Fnv1aStr(uint64_t h, const char *s) {
  if (!s)
    s = "";
  return Fnv1aMix(h, s, strlen(s) + 1);
}

static uint64_t MixSelfBinaryStamp(uint64_t h) {
#ifdef _WIN32
  char exe_path[MAX_PATH];
  DWORD n = GetModuleFileNameA(NULL, exe_path, (DWORD)sizeof(exe_path));
  if (n > 0 && n < sizeof(exe_path)) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(exe_path, GetFileExInfoStandard, &fad)) {
      h = Fnv1aMix(h, &fad.nFileSizeHigh, sizeof(fad.nFileSizeHigh));
      h = Fnv1aMix(h, &fad.nFileSizeLow, sizeof(fad.nFileSizeLow));
      h = Fnv1aMix(h, &fad.ftLastWriteTime, sizeof(fad.ftLastWriteTime));
    }
  }
#elif defined(__APPLE__)
  char exe_path[1024];
  uint32_t sz = (uint32_t)sizeof(exe_path);
  if (_NSGetExecutablePath(exe_path, &sz) == 0) {
    struct stat st;
    if (stat(exe_path, &st) == 0) {
      int64_t s = (int64_t)st.st_size, m = (int64_t)st.st_mtime;
      h = Fnv1aMix(h, &s, sizeof(s));
      h = Fnv1aMix(h, &m, sizeof(m));
    }
  }
#else
  struct stat st;
  if (stat("/proc/self/exe", &st) == 0) {
    int64_t s = (int64_t)st.st_size, m = (int64_t)st.st_mtime;
    h = Fnv1aMix(h, &s, sizeof(s));
    h = Fnv1aMix(h, &m, sizeof(m));
  }
#endif
  return h;
}

static int EnsureDirRecursive(const char *path) {
  char tmp[1024];
  size_t len = strlen(path);
  if (len == 0 || len >= sizeof(tmp))
    return 0;
  memcpy(tmp, path, len + 1);
  for (size_t i = 1; i < len; i++) {
    if (tmp[i] == '/' || tmp[i] == '\\') {
      char saved = tmp[i];
      if (saved == '\\' && i == 2 && tmp[1] == ':')
        continue;
      tmp[i] = '\0';
      aks_mkdir(tmp);
      tmp[i] = saved;
    }
  }
  aks_mkdir(tmp);
  struct stat st;
  return stat(tmp, &st) == 0;
}

static int GetAotCacheDir(char *out, size_t cap) {
  const char *env = getenv("AKS_AOT_CACHE_DIR");
  if (env && *env) {
    snprintf(out, cap, "%s", env);
    if (EnsureDirRecursive(out))
      return 1;
  }
#ifdef _WIN32
  const char *la = getenv("LOCALAPPDATA");
  if (la && *la) {
    snprintf(out, cap, "%s\\aks\\aot-cache", la);
    if (EnsureDirRecursive(out))
      return 1;
  }
  snprintf(out, cap, ".akscache\\aot");
#else
  const char *xdg = getenv("XDG_CACHE_HOME");
  if (xdg && *xdg) {
    snprintf(out, cap, "%s/aks/aot", xdg);
    if (EnsureDirRecursive(out))
      return 1;
  }
  const char *home = getenv("HOME");
  if (home && *home) {
    snprintf(out, cap, "%s/.cache/aks/aot", home);
    if (EnsureDirRecursive(out))
      return 1;
  }
  snprintf(out, cap, ".akscache/aot");
#endif
  return EnsureDirRecursive(out);
}

static int FileExistsNonEmpty(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && st.st_size > 0;
}

static int ToolInPath(const char *name) {
#ifdef _WIN32
  char buf[MAX_PATH];
  char exe[64];
  snprintf(exe, sizeof(exe), "%s.exe", name);
  return SearchPathA(NULL, exe, NULL, MAX_PATH, buf, NULL) > 0;
#else
  const char *path = getenv("PATH");
  if (!path)
    return 0;
  const char *p = path;
  while (*p) {
    const char *col = strchr(p, ':');
    size_t len = col ? (size_t)(col - p) : strlen(p);
    if (len > 0 && len < 900) {
      char cand[1024];
      snprintf(cand, sizeof(cand), "%.*s/%s", (int)len, p, name);
      if (access(cand, X_OK) == 0)
        return 1;
    }
    if (!col)
      break;
    p = col + 1;
  }
  return 0;
#endif
}

static int RunClViaVcvars(const char *vcvars, const char *cl_cmd) {
  char tmp_bat[512] = "_aks_aot_rt.bat";
#ifdef _WIN32
  char tmp_dir[256] = ".";
  if (GetTempPathA((DWORD)sizeof(tmp_dir), tmp_dir) > 0)
    snprintf(tmp_bat, sizeof(tmp_bat), "%saks_aot_%lu.bat", tmp_dir, aks_getpid());
#endif
  FILE *bf = fopen(tmp_bat, "w");
  if (!bf)
    return -1;
  fprintf(bf, "@echo off\n");
  fprintf(bf, "call \"%s\" x64 >nul 2>nul\n", vcvars);
  fprintf(bf, "%s\n", cl_cmd);
  fclose(bf);
  char bat_cmd[640];
  snprintf(bat_cmd, sizeof(bat_cmd), "cmd.exe /c \"%s\"", tmp_bat);
  int res = system(bat_cmd);
  remove(tmp_bat);
  return res;
}

static void NormalizeWinSlashes(char *p) {
  for (; *p; p++)
    if (*p == '/')
      *p = '\\';
}

int AotCacheCompileBinary(Compiler *c, const char *sourcepath, const char *outputpath,
                          const char *optflag, const char *dbgflag, const char *sanflag,
                          const char *ltoflags, const char *targetflags, const char *vcvars) {
  (void)sourcepath;
  if (!optflag) optflag = "";
  if (!dbgflag) dbgflag = "";
  if (!sanflag) sanflag = "";
  if (!ltoflags) ltoflags = "";
  if (!targetflags) targetflags = "";
  if (!c || c->prelude_fncount <= 1 || ltoflags[0] ||
      (gcompiletarget && (strcmp(gcompiletarget, "android") == 0 ||
                          strcmp(gcompiletarget, "ios") == 0)))
    return 0;
  if (getenv("AKS_AOT_NO_CACHE"))
    return 0;

  const char *cc = NULL;
  int use_msvc = 0;
  if (ToolInPath("clang"))
    cc = "clang";
  else if (ToolInPath("gcc"))
    cc = "gcc";
#ifdef _WIN32
  else if (ToolInPath("cl") || vcvars) {
    cc = "cl";
    use_msvc = 1;
  }
#endif
  if (!cc)
    return 0;

  char cl_opt[64] = "/O2 /Oi /Ot /fp:precise /arch:AVX2 /DNDEBUG /GS /Gy";
  char cl_dbg[64] = "";
  char cl_san[32] = "";
  if (use_msvc) {
    if (strstr(dbgflag, "-DDEBUG")) {
      strcpy(cl_opt, "/Od");
      strcpy(cl_dbg, "/Zi /DDEBUG");
    } else if (strstr(dbgflag, "-DPROFILING")) {
      strcpy(cl_opt, "/O2");
      strcpy(cl_dbg, "/Zi /DPROFILING");
    }
    if (strstr(sanflag, "address")) {
      strcpy(cl_san, "/fsanitize=address");
      if (!cl_dbg[0])
        strcpy(cl_dbg, "/Zi");
    }
  }

  char cache_dir[1024];
  if (!GetAotCacheDir(cache_dir, sizeof(cache_dir)))
    return 0;

  uint64_t key = 14695981039346656037ULL;
  key = Fnv1aStr(key, "aks-aot-rt-v1");
  key = Fnv1aStr(key, AKS_VERSION_STRING);
  key = Fnv1aStr(key, AKSPRELUDE);
  key = Fnv1aMix(key, &c->prelude_fncount, sizeof(c->prelude_fncount));
  key = Fnv1aMix(key, &c->prelude_fn0_end, sizeof(c->prelude_fn0_end));
  key = Fnv1aMix(key, &c->prelude_strcount, sizeof(c->prelude_strcount));
  key = Fnv1aStr(key, cc);
  if (use_msvc) {
    key = Fnv1aStr(key, cl_opt);
    key = Fnv1aStr(key, cl_dbg);
    key = Fnv1aStr(key, cl_san);
  } else {
    key = Fnv1aStr(key, optflag);
    key = Fnv1aStr(key, dbgflag);
    key = Fnv1aStr(key, sanflag);
    key = Fnv1aStr(key, ltoflags);
    key = Fnv1aStr(key, targetflags);
  }
  size_t ptr_sz = sizeof(void *);
  key = Fnv1aMix(key, &ptr_sz, sizeof(ptr_sz));
  key = MixSelfBinaryStamp(key);

  const char *obj_ext = use_msvc ? ".obj" : ".o";
  const char *sep =
#ifdef _WIN32
      "\\"
#else
      "/"
#endif
      ;
  unsigned long pid = aks_getpid();
  char rt_obj[1200], rt_tmp_obj[1200], rt_c[1200], user_c[1200], user_obj[1200];
  snprintf(rt_obj, sizeof(rt_obj), "%s%saks_aot_rt_%016llx%s", cache_dir, sep,
           (unsigned long long)key, obj_ext);
  snprintf(rt_tmp_obj, sizeof(rt_tmp_obj), "%s%saks_aot_rt_%016llx.%lu.tmp%s", cache_dir, sep,
           (unsigned long long)key, pid, obj_ext);
  snprintf(rt_c, sizeof(rt_c), "%s%saks_aot_rt_%016llx.%lu.c", cache_dir, sep,
           (unsigned long long)key, pid);
  snprintf(user_c, sizeof(user_c), "%s.user.%lu.c", outputpath, pid);
  snprintf(user_obj, sizeof(user_obj), "%s.user.%lu%s", outputpath, pid, obj_ext);

  int need_rt = !FileExistsNonEmpty(rt_obj);
  if (!CompAotSplit(c, rt_c, user_c, need_rt, outputpath)) {
    remove(rt_c);
    remove(user_c);
    return 0;
  }

  int verbose = getenv("AKS_AOT_DEBUG") != NULL;
  char cmd[4096];
  int have_cl_in_path = use_msvc ? ToolInPath("cl") : 0;

  if (need_rt) {
    int rres = -1;
    if (use_msvc) {
      char w_rt_c[1200], w_rt_tmp[1200];
      snprintf(w_rt_c, sizeof(w_rt_c), "%s", rt_c);
      snprintf(w_rt_tmp, sizeof(w_rt_tmp), "%s", rt_tmp_obj);
      NormalizeWinSlashes(w_rt_c);
      NormalizeWinSlashes(w_rt_tmp);
      snprintf(cmd, sizeof(cmd), "cl /c %s %s %s \"%s\" /Fo:\"%s\"%s",
               cl_opt, cl_dbg, cl_san, w_rt_c, w_rt_tmp,
               verbose ? "" : " >nul 2>nul");
      rres = have_cl_in_path ? system(cmd) : RunClViaVcvars(vcvars, cmd);
    } else {
#ifdef _WIN32
      snprintf(cmd, sizeof(cmd), "%s -c %s %s %s %s \"%s\" -o \"%s\"%s",
               cc, optflag, dbgflag, sanflag, targetflags, rt_c, rt_tmp_obj,
               verbose ? "" : " 2>nul");
#else
      snprintf(cmd, sizeof(cmd), "%s -c %s %s %s %s \"%s\" -o \"%s\"%s",
               cc, optflag, dbgflag, sanflag, targetflags, rt_c, rt_tmp_obj,
               verbose ? "" : " >/dev/null 2>&1");
#endif
      rres = system(cmd);
    }
    remove(rt_c);
    if (rres != 0) {
      remove(rt_tmp_obj);
      remove(user_c);
      return 0;
    }
#ifdef _WIN32
    if (!MoveFileExA(rt_tmp_obj, rt_obj, MOVEFILE_REPLACE_EXISTING)) {
      remove(rt_tmp_obj);
      if (!FileExistsNonEmpty(rt_obj)) {
        remove(user_c);
        return 0;
      }
    }
#else
    if (rename(rt_tmp_obj, rt_obj) != 0) {
      remove(rt_tmp_obj);
      if (!FileExistsNonEmpty(rt_obj)) {
        remove(user_c);
        return 0;
      }
    }
#endif
  }

  int lres = -1;
  if (use_msvc) {
    char w_user_c[1200], w_user_obj[1200], w_rt_obj[1200], w_out[1200];
    snprintf(w_user_c, sizeof(w_user_c), "%s", user_c);
    snprintf(w_user_obj, sizeof(w_user_obj), "%s", user_obj);
    snprintf(w_rt_obj, sizeof(w_rt_obj), "%s", rt_obj);
    snprintf(w_out, sizeof(w_out), "%s", outputpath);
    NormalizeWinSlashes(w_user_c);
    NormalizeWinSlashes(w_user_obj);
    NormalizeWinSlashes(w_rt_obj);
    NormalizeWinSlashes(w_out);
    snprintf(cmd, sizeof(cmd),
             "cl %s %s %s \"%s\" \"%s\" /Fo:\"%s\" /Fe:\"%s\" user32.lib gdi32.lib shell32.lib /link /OPT:REF /OPT:ICF%s",
             cl_opt, cl_dbg, cl_san, w_user_c, w_rt_obj, w_user_obj, w_out,
             verbose ? "" : " >nul 2>nul");
    lres = have_cl_in_path ? system(cmd) : RunClViaVcvars(vcvars, cmd);
    remove(user_obj);
    char side[1200];
    snprintf(side, sizeof(side), "%s", w_out);
    char *dot = strrchr(side, '.');
    if (dot) {
      strcpy(dot, ".ilk");
      remove(side);
      strcpy(dot, ".pdb");
      remove(side);
    }
  } else {
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd),
             "%s %s %s %s %s \"%s\" \"%s\" -o \"%s\" -luser32 -lgdi32 -lshell32%s",
             cc, optflag, dbgflag, sanflag, targetflags, user_c, rt_obj, outputpath,
             verbose ? "" : " 2>nul");
#else
    snprintf(cmd, sizeof(cmd),
             "%s %s %s %s %s \"%s\" \"%s\" -o \"%s\" -lm -lpthread -ldl%s",
             cc, optflag, dbgflag, sanflag, targetflags, user_c, rt_obj, outputpath,
             verbose ? "" : " >/dev/null 2>&1");
#endif
    lres = system(cmd);
  }
  remove(user_c);
  return lres == 0 ? 1 : 0;
}
