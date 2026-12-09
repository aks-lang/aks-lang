// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"
#include <math.h>

typedef struct {
  AKSValue key;
  AKSValue val;
  uint64_t hash;
  uint8_t state; /* 0 = empty, 1 = occupied, 2 = tombstone */
} AKSMapSlot;

typedef struct {
  AKSMapSlot *slots;
  int cap;
  int count;
  int tombed;
} AKSNativeHashMap;

static inline uint64_t NativeMapMix64(uint64_t x) {
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ULL;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBULL;
  x ^= x >> 31;
  return x;
}

static uint64_t NativeMapHashVal(AKSValue v, int depth) {
  if (depth > 8) return 0x9E3779B97F4A7C15ULL;
  switch (ValKind(v)) {
  case VALINT:
    return NativeMapMix64((uint64_t)ValToInt(v));
  case VALFLOAT: {
    double d = ValToFloat(v);
    if (d == 0.0) return NativeMapMix64(0);
    if (d >= -4503599627370496.0 && d <= 4503599627370496.0) {
      int64_t iv = (int64_t)d;
      if ((double)iv == d) return NativeMapMix64((uint64_t)iv);
    }
    uint64_t bits = 0;
    memcpy(&bits, &d, sizeof(bits));
    return NativeMapMix64(bits);
  }
  case VALBOOL:
    return ValToBool(v) ? 0x9E3779B97F4A7C15ULL : 0x517CC1B727220A95ULL;
  case VALNULL:
    return 0x243F6A8885A308D3ULL;
  case VALSTR: {
    AKSString *s = ValToStrPtr(v);
    if (!s || !s->data) return 0x811C9DC5ULL;
    uint64_t h = 14695981039346656037ULL;
    const uint8_t *p = (const uint8_t *)s->data;
    for (int i = 0; i < s->len; i++) {
      h ^= p[i];
      h *= 1099511628211ULL;
    }
    return NativeMapMix64(h);
  }
  case VALARR:
  case VALTUPLE: {
    AKSArray *a = ValToArr(v);
    if (!a || a->invalidated) return 0x12345ULL;
    uint64_t h = NativeMapMix64((uint64_t)a->count ^ 0xA5A5A5A5ULL);
    int lim = a->count < 16 ? a->count : 16;
    for (int i = 0; i < lim; i++) {
      h = NativeMapMix64(h ^ NativeMapHashVal(a->items[i], depth + 1));
    }
    return h;
  }
  case VALSTRUCT: {
    AKSStruct *o = ValToObj(v);
    if (!o || o->invalidated) return 0x67890ULL;
    uint64_t h = 0x517CC1B727220A95ULL;
    if (o->typename) {
      for (const char *p = o->typename; *p; p++) {
        h = (h * 131ULL) + (uint8_t)*p;
      }
    }
    h = NativeMapMix64(h ^ (uint64_t)o->fieldcount);
    int lim = o->fieldcount < 8 ? o->fieldcount : 8;
    for (int i = 0; i < lim; i++) {
      h = NativeMapMix64(h ^ NativeMapHashVal(o->fieldvals[i], depth + 1));
    }
    return h;
  }
  default:
    return NativeMapMix64((uint64_t)v);
  }
}

static AKSNativeHashMap *NativeMapCreate(int init_cap) {
  int cap = 16;
  while (cap < init_cap && cap < (1 << 28)) cap <<= 1;
  AKSNativeHashMap *m = (AKSNativeHashMap *)calloc(1, sizeof(AKSNativeHashMap));
  if (!m) return NULL;
  m->slots = (AKSMapSlot *)calloc((size_t)cap, sizeof(AKSMapSlot));
  if (!m->slots) {
    free(m);
    return NULL;
  }
  m->cap = cap;
  return m;
}

static void NativeMapFree(void *raw) {
  AKSNativeHashMap *m = (AKSNativeHashMap *)raw;
  if (!m) return;
  if (m->slots) {
    for (int i = 0; i < m->cap; i++) {
      if (m->slots[i].state == 1) {
        ValFree(&m->slots[i].key);
        ValFree(&m->slots[i].val);
      }
    }
    free(m->slots);
  }
  free(m);
}

static void NativeMapVisit(void *raw, void (*cb)(AKSValue, void *), void *ctx) {
  AKSNativeHashMap *m = (AKSNativeHashMap *)raw;
  if (!m || !m->slots || !cb) return;
  for (int i = 0; i < m->cap; i++) {
    if (m->slots[i].state == 1) {
      cb(m->slots[i].key, ctx);
      cb(m->slots[i].val, ctx);
    }
  }
}

static int NativeMapRehash(AKSNativeHashMap *m, int new_cap) {
  int cap = 16;
  while (cap < new_cap && cap < (1 << 28)) cap <<= 1;
  AKSMapSlot *ns = (AKSMapSlot *)calloc((size_t)cap, sizeof(AKSMapSlot));
  if (!ns) return 0;
  uint32_t mask = (uint32_t)(cap - 1);
  for (int i = 0; i < m->cap; i++) {
    if (m->slots[i].state == 1) {
      uint32_t idx = (uint32_t)m->slots[i].hash & mask;
      while (ns[idx].state == 1) {
        idx = (idx + 1) & mask;
      }
      ns[idx] = m->slots[i];
    }
  }
  free(m->slots);
  m->slots = ns;
  m->cap = cap;
  m->tombed = m->count;
  return 1;
}

static int NativeMapClone(const void *src_raw, AKSStruct *dst, void *clone_ctx) {
  const AKSNativeHashMap *src = (const AKSNativeHashMap *)src_raw;
  if (!src || !dst) return 0;
  AKSNativeHashMap *nm = NativeMapCreate(src->cap);
  if (!nm) return 0;
  dst->native_data = nm;
  dst->native_free = NativeMapFree;
  dst->native_clone = NativeMapClone;
  dst->native_visit = NativeMapVisit;
  uint32_t mask = (uint32_t)(nm->cap - 1);
  for (int i = 0; i < src->cap; i++) {
    if (src->slots[i].state == 1) {
      AKSValue ck = AksDeepCloneWithCtx(src->slots[i].key, clone_ctx);
      AKSValue cv = AksDeepCloneWithCtx(src->slots[i].val, clone_ctx);
      uint64_t h = NativeMapHashVal(ck, 0);
      uint32_t idx = (uint32_t)h & mask;
      while (nm->slots[idx].state == 1) {
        idx = (idx + 1) & mask;
      }
      nm->slots[idx].key = ck;
      nm->slots[idx].val = cv;
      nm->slots[idx].hash = h;
      nm->slots[idx].state = 1;
      nm->count++;
      nm->tombed++;
    }
  }
  return 1;
}

static int NativeMapFindSlot(AKSNativeHashMap *m, AKSValue key, uint64_t h, int *first_tomb) {
  uint32_t mask = (uint32_t)(m->cap - 1);
  uint32_t idx = (uint32_t)h & mask;
  int tomb = -1;
  for (;;) {
    AKSMapSlot *s = &m->slots[idx];
    if (s->state == 0) {
      if (first_tomb) *first_tomb = (tomb >= 0) ? tomb : (int)idx;
      return -1;
    }
    if (s->state == 1) {
      if (s->hash == h && (s->key == key || ValEq(s->key, key))) {
        return (int)idx;
      }
    } else if (tomb < 0) {
      tomb = (int)idx;
    }
    idx = (idx + 1) & mask;
  }
}

int ExecuteStdlibCollections(VM *vm, VMTask *task, const char *name, int argc,
                             AKSValue **stacktopptr) {
  AKSValue *stacktop = *stacktopptr;
  AKSValue *stacklimit =
      task->stack + (task->stackcap > 0 ? task->stackcap : MAXSTACK);
#define PUSH(val) AKS_STDLIB_PUSH(val)
#define POP() AKS_STDLIB_POP()

  if (strcmp(name, "_NativeHashMapNew") == 0) {
    if (argc != 0) {
      for (int i = 0; i < argc; i++) { AKSValue d = POP(); ValFree(&d); }
      return -1;
    }
    AKSValue obj = ValStruct("HashMap");
    AKSStruct *st = ValToObj(obj);
    AKSNativeHashMap *nm = NativeMapCreate(16);
    if (!st || !nm) {
      if (nm) NativeMapFree(nm);
      ValFree(&obj);
      return -1;
    }
    st->native_data = nm;
    st->native_free = NativeMapFree;
    st->native_clone = NativeMapClone;
    st->native_visit = NativeMapVisit;
    PUSH(obj);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapLen") == 0) {
    if (argc != 1) return -1;
    AKSValue mv = POP();
    int64_t len = 0;
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      len = nm->count;
    }
    ValFree(&mv);
    PUSH(ValInt(len));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapPut") == 0) {
    if (argc != 3) return -1;
    AKSValue val = POP(), key = POP(), mv = POP();
    if (ValKind(mv) != VALSTRUCT || !ValToObj(mv) || !ValToObj(mv)->native_data) {
      ValFree(&val); ValFree(&key); ValFree(&mv);
      return -1;
    }
    AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
    if ((nm->tombed + 1) * 10 >= nm->cap * 7) {
      int next_cap = (nm->count * 2 >= nm->cap) ? (nm->cap * 2) : nm->cap;
      if (!NativeMapRehash(nm, next_cap)) {
        ValFree(&val); ValFree(&key); ValFree(&mv);
        return -1;
      }
    }
    uint64_t h = NativeMapHashVal(key, 0);
    int ins_idx = -1;
    int found = NativeMapFindSlot(nm, key, h, &ins_idx);
    if (found >= 0) {
      ValFree(&nm->slots[found].val);
      nm->slots[found].val = val;
      ValFree(&key);
    } else {
      if (nm->slots[ins_idx].state == 0) nm->tombed++;
      nm->slots[ins_idx].key = key;
      nm->slots[ins_idx].val = val;
      nm->slots[ins_idx].hash = h;
      nm->slots[ins_idx].state = 1;
      nm->count++;
    }
    ValFree(&mv);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapGet") == 0) {
    if (argc != 2) return -1;
    AKSValue key = POP(), mv = POP();
    AKSValue res = ValNull();
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      uint64_t h = NativeMapHashVal(key, 0);
      int idx = NativeMapFindSlot(nm, key, h, NULL);
      if (idx >= 0) res = ValCopy(nm->slots[idx].val);
    }
    ValFree(&key);
    ValFree(&mv);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapHas") == 0) {
    if (argc != 2) return -1;
    AKSValue key = POP(), mv = POP();
    int found = 0;
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      uint64_t h = NativeMapHashVal(key, 0);
      found = (NativeMapFindSlot(nm, key, h, NULL) >= 0) ? 1 : 0;
    }
    ValFree(&key);
    ValFree(&mv);
    PUSH(ValBool(found));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapRemove") == 0) {
    if (argc != 2) return -1;
    AKSValue key = POP(), mv = POP();
    AKSValue res = ValNull();
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      uint64_t h = NativeMapHashVal(key, 0);
      int idx = NativeMapFindSlot(nm, key, h, NULL);
      if (idx >= 0) {
        ValFree(&nm->slots[idx].key);
        res = nm->slots[idx].val;
        nm->slots[idx].key = ValNull();
        nm->slots[idx].val = ValNull();
        nm->slots[idx].state = 2;
        nm->count--;
      }
    }
    ValFree(&key);
    ValFree(&mv);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapResize") == 0) {
    if (argc != 2) return -1;
    AKSValue capv = POP(), mv = POP();
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data && ValKind(capv) == VALINT) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      int nc = (int)ValToInt(capv);
      if (nc < nm->count * 2) nc = nm->count * 2;
      NativeMapRehash(nm, nc);
    }
    ValFree(&capv);
    ValFree(&mv);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapKeys") == 0) {
    if (argc != 1) return -1;
    AKSValue mv = POP();
    AKSValue arr = ValNull();
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      arr = ValArr(nm->count);
      AKSArray *a = ValToArr(arr);
      for (int i = 0; i < nm->cap; i++) {
        if (nm->slots[i].state == 1) {
          a->items[a->count++] = ValCopy(nm->slots[i].key);
        }
      }
    } else {
      arr = ValArr(0);
    }
    ValFree(&mv);
    PUSH(arr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "_NativeHashMapValues") == 0) {
    if (argc != 1) return -1;
    AKSValue mv = POP();
    AKSValue arr = ValNull();
    if (ValKind(mv) == VALSTRUCT && ValToObj(mv) && ValToObj(mv)->native_data) {
      AKSNativeHashMap *nm = (AKSNativeHashMap *)ValToObj(mv)->native_data;
      arr = ValArr(nm->count);
      AKSArray *a = ValToArr(arr);
      for (int i = 0; i < nm->cap; i++) {
        if (nm->slots[i].state == 1) {
          a->items[a->count++] = ValCopy(nm->slots[i].val);
        }
      }
    } else {
      arr = ValArr(0);
    }
    ValFree(&mv);
    PUSH(arr);
    *stacktopptr = stacktop;
    return 1;
  }

  if (strcmp(name, "StealingDequeNewC") == 0) {
    AKSValue root = ValStruct("StealingDeque");
    AKSStruct *s = ValToObj(root);
    s->fieldnames = malloc(sizeof(char *) * 3);
    s->fieldvals = malloc(sizeof(AKSValue) * 3);
    s->fieldnames[0] = strdup("items");
    s->fieldvals[0] = ValArr(64);
    s->fieldnames[1] = strdup("top");
    s->fieldvals[1] = ValInt(0);
    s->fieldnames[2] = strdup("bottom");
    s->fieldvals[2] = ValInt(0);
    s->fieldcount = 3;
    PUSH(root);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "StealingDequePushC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: StealingDequePushC() expects 2 args\n");
      return -1;
    }
    AKSValue item = POP(), dq_v = POP();
    if (ValKind(dq_v) == VALSTRUCT) {
      AKSStruct *s = ValToObj(dq_v);
      AKSArray *arr = ValToArr(s->fieldvals[0]);
      int64_t b = ValToInt(s->fieldvals[2]);
      if (b < (int64_t)arr->count) {
        ValFree(&arr->items[b]);
        arr->items[b] = item;
      } else {
        AksArrPush(arr, item);
      }
      s->fieldvals[2] = ValInt(b + 1);
    } else {
      ValFree(&item);
    }
    ValFree(&dq_v);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "StealingDequePopC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: StealingDequePopC() expects 1 arg\n");
      return -1;
    }
    AKSValue dq_v = POP();
    AKSValue res = ValNull();
    if (ValKind(dq_v) == VALSTRUCT) {
      AKSStruct *s = ValToObj(dq_v);
      AKSArray *arr = ValToArr(s->fieldvals[0]);
      int64_t b = ValToInt(s->fieldvals[2]) - 1;
      s->fieldvals[2] = ValInt(b >= 0 ? b : 0);
      int64_t t = ValToInt(s->fieldvals[1]);
      if (b >= t && b < (int64_t)arr->count) {
        res = arr->items[b];
        arr->items[b] = ValNull();
      }
    }
    ValFree(&dq_v);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "StealingDequeStealC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: StealingDequeStealC() expects 1 arg\n");
      return -1;
    }
    AKSValue dq_v = POP();
    AKSValue res = ValNull();
    if (ValKind(dq_v) == VALSTRUCT) {
      AKSStruct *s = ValToObj(dq_v);
      AKSArray *arr = ValToArr(s->fieldvals[0]);
      int64_t t = ValToInt(s->fieldvals[1]);
      int64_t b = ValToInt(s->fieldvals[2]);
      if (t < b && t < (int64_t)arr->count) {
        res = arr->items[t];
        arr->items[t] = ValNull();
        s->fieldvals[1] = ValInt(t + 1);
      }
    }
    ValFree(&dq_v);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HazardPointerNewC") == 0) {
    AKSValue hp_v = ValStruct("HazardPointer");
    AKSStruct *s = ValToObj(hp_v);
    s->fieldnames = malloc(sizeof(char *) * 2);
    s->fieldvals = malloc(sizeof(AKSValue) * 2);
    s->fieldnames[0] = strdup("pointer");
    s->fieldvals[0] = ValInt(0);
    s->fieldnames[1] = strdup("active");
    s->fieldvals[1] = ValBool(0);
    s->fieldcount = 2;
    PUSH(hp_v);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HazardPointerAcquireC") == 0) {
    if (argc != 2) {
      fprintf(stderr,
              "Runtime error: HazardPointerAcquireC() expects 2 args\n");
      return -1;
    }
    AKSValue ptr_v = POP(), hp_v = POP();
    if (ValKind(hp_v) == VALSTRUCT) {
      AKSStruct *s = ValToObj(hp_v);
      s->fieldvals[0] = ptr_v;
      s->fieldvals[1] = ValBool(1);
    }
    ValFree(&hp_v);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HazardPointerReleaseC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: HazardPointerReleaseC() expects 1 arg\n");
      return -1;
    }
    AKSValue hp_v = POP();
    if (ValKind(hp_v) == VALSTRUCT) {
      AKSStruct *s = ValToObj(hp_v);
      s->fieldvals[0] = ValInt(0);
      s->fieldvals[1] = ValBool(0);
    }
    ValFree(&hp_v);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HAMTNewC") == 0) {
    AKSValue hm_v = ValStruct("HAMT");
    AKSStruct *s = ValToObj(hm_v);
    s->fieldnames = NULL;
    s->fieldvals = NULL;
    s->fieldcount = 0;
    PUSH(hm_v);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HAMTInsertC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: HAMTInsertC() expects 3 args\n");
      return -1;
    }
    AKSValue val = POP(), key = POP(), hm_v = POP();
    if (ValKind(hm_v) == VALSTRUCT && ValKind(key) == VALSTR) {
      AKSStruct *s = ValToObj(hm_v);
      const char *kstr = ValToStrPtr(key)->data;
      int found = -1;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], kstr) == 0) {
          found = i;
          break;
        }
      }
      if (found >= 0) {
        ValFree(&s->fieldvals[found]);
        s->fieldvals[found] = val;
      } else {
        s->fieldnames =
            realloc(s->fieldnames, (s->fieldcount + 1) * sizeof(char *));
        s->fieldvals =
            realloc(s->fieldvals, (s->fieldcount + 1) * sizeof(AKSValue));
        s->fieldnames[s->fieldcount] = strdup(kstr);
        s->fieldvals[s->fieldcount] = val;
        s->fieldcount++;
      }
    }
    ValFree(&key);
    ValFree(&hm_v);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "HAMTGetC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: HAMTGetC() expects 2 args\n");
      return -1;
    }
    AKSValue key = POP(), hm_v = POP();
    AKSValue res = ValNull();
    if (ValKind(hm_v) == VALSTRUCT && ValKind(key) == VALSTR) {
      AKSStruct *s = ValToObj(hm_v);
      const char *kstr = ValToStrPtr(key)->data;
      for (int i = 0; i < s->fieldcount; i++) {
        if (strcmp(s->fieldnames[i], kstr) == 0) {
          res = s->fieldvals[i];
          break;
        }
      }
    }
    ValFree(&key);
    ValFree(&hm_v);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaveletNewC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: WaveletNewC() expects 1 arg\n");
      return -1;
    }
    AKSValue arr_v = POP();
    AKSValue wt_v = ValStruct("WaveletTree");
    AKSStruct *s = ValToObj(wt_v);
    s->fieldnames = malloc(sizeof(char *));
    s->fieldvals = malloc(sizeof(AKSValue));
    s->fieldnames[0] = strdup("data");
    s->fieldvals[0] = arr_v;
    s->fieldcount = 1;
    PUSH(wt_v);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "WaveletRankC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: WaveletRankC() expects 3 args (wt, val, "
                      "prefix_len)\n");
      return -1;
    }
    AKSValue len_v = POP(), target_v = POP(), wt_v = POP();
    int count = 0;
    if (ValKind(wt_v) == VALSTRUCT) {
      AKSStruct *s = ValToObj(wt_v);
      if (s->fieldcount > 0 && ValKind(s->fieldvals[0]) == VALARR) {
        AKSArray *arr = ValToArr(s->fieldvals[0]);
        int64_t limit = ValToInt(len_v);
        int64_t target = ValToInt(target_v);
        if (limit > (int64_t)arr->count)
          limit = arr->count;
        for (int i = 0; i < limit; i++) {
          if (ValToInt(arr->items[i]) == target)
            count++;
        }
      }
    }
    ValFree(&len_v);
    ValFree(&target_v);
    ValFree(&wt_v);
    PUSH(ValInt(count));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ArenaNew") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ArenaNew() expects 1 argument (capacity)\n");
      return -1;
    }
    AKSValue cap_val = POP();
    size_t cap = (size_t)ValToInt(cap_val);
    if (cap < 4096)
      cap = 4096;
    typedef struct {
      uint8_t *base;
      size_t capacity;
      size_t offset;
    } AKSArena;
    AKSArena *a = (AKSArena *)malloc(sizeof(AKSArena));
    a->capacity = cap;
    a->offset = 0;
#ifdef _WIN32
    a->base = (uint8_t *)VirtualAlloc(NULL, cap, MEM_RESERVE | MEM_COMMIT,
                                      PAGE_READWRITE);
#else
    a->base = (uint8_t *)mmap(NULL, cap, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    ValFree(&cap_val);
    PUSH(ValInt((int64_t)(uintptr_t)a));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ArenaAlloc") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: ArenaAlloc() expects 2 arguments (arena, size)\n");
      return -1;
    }
    AKSValue sz_val = POP();
    AKSValue a_val = POP();
    size_t sz = (size_t)ValToInt(sz_val);
    size_t aligned = (sz + 7) & ~7;
    typedef struct {
      uint8_t *base;
      size_t capacity;
      size_t offset;
    } AKSArena;
    AKSArena *a = (AKSArena *)(uintptr_t)ValToInt(a_val);
    int64_t ptr = 0;
    if (a && a->base && a->offset + aligned <= a->capacity) {
      ptr = (int64_t)(uintptr_t)(a->base + a->offset);
      a->offset += aligned;
    }
    ValFree(&sz_val);
    ValFree(&a_val);
    PUSH(ValInt(ptr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ArenaReset") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ArenaReset() expects 1 argument (arena)\n");
      return -1;
    }
    AKSValue peek_val = *(stacktop - 1);
    if (ValKind(peek_val) != VALARENA) {
      AKSValue a_val = POP();
      typedef struct {
        uint8_t *base;
        size_t capacity;
        size_t offset;
      } AKSRawArena;
      AKSRawArena *a = (AKSRawArena *)(uintptr_t)ValToInt(a_val);
      if (a) {
        a->offset = 0;
      }
      ValFree(&a_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
  }
  if (strcmp(name, "ArenaUsed") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ArenaUsed() expects 1 argument (arena)\n");
      return -1;
    }
    AKSValue a_val = POP();
    typedef struct {
      uint8_t *base;
      size_t capacity;
      size_t offset;
    } AKSArena;
    AKSArena *a = (AKSArena *)(uintptr_t)ValToInt(a_val);
    int64_t used = a ? (int64_t)a->offset : 0;
    ValFree(&a_val);
    PUSH(ValInt(used));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "ArenaFree") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: ArenaFree() expects 1 argument (arena)\n");
      return -1;
    }
    AKSValue peek_val = *(stacktop - 1);
    if (ValKind(peek_val) != VALARENA) {
      AKSValue a_val = POP();
      typedef struct {
        uint8_t *base;
        size_t capacity;
        size_t offset;
      } AKSRawArena;
      AKSRawArena *a = (AKSRawArena *)(uintptr_t)ValToInt(a_val);
      if (a) {
#ifdef _WIN32
        if (a->base)
          VirtualFree(a->base, 0, MEM_RELEASE);
#else
        if (a->base)
          munmap(a->base, a->capacity);
#endif
        free(a);
      }
      ValFree(&a_val);
      PUSH(ValNull());
      *stacktopptr = stacktop;
      return 1;
    }
  }
  if (strcmp(name, "LockFreeQueueNew") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: LockFreeQueueNew() expects 1 argument (capacity)\n");
      return -1;
    }
    AKSValue cap_val = POP();
    size_t cap = (size_t)ValToInt(cap_val);
    if (cap < 4)
      cap = 1024;
    typedef struct {
      int64_t *buffer;
      size_t capacity;
      volatile int64_t head;
      volatile int64_t tail;
    } AKSQueue;
    AKSQueue *q = (AKSQueue *)malloc(sizeof(AKSQueue));
    q->capacity = cap;
    q->buffer = (int64_t *)calloc(cap, sizeof(int64_t));
    q->head = 0;
    q->tail = 0;
    ValFree(&cap_val);
    PUSH(ValInt((int64_t)(uintptr_t)q));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "LockFreeQueuePush") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: LockFreeQueuePush() expects 2 arguments "
                      "(queue, val)\n");
      return -1;
    }
    AKSValue val_obj = POP();
    AKSValue q_val = POP();
    int64_t val = ValToInt(val_obj);
    typedef struct {
      int64_t *buffer;
      size_t capacity;
      volatile int64_t head;
      volatile int64_t tail;
    } AKSQueue;
    AKSQueue *q = (AKSQueue *)(uintptr_t)ValToInt(q_val);
    int success = 0;
    if (q) {
      int64_t next_tail = (q->tail + 1) % q->capacity;
      if (next_tail != q->head) {
        q->buffer[q->tail] = val;
#ifdef _WIN32
        MemoryBarrier();
#else
        __sync_synchronize();
#endif
        q->tail = next_tail;
        success = 1;
      }
    }
    ValFree(&val_obj);
    ValFree(&q_val);
    PUSH(ValBool(success));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "LockFreeQueuePop") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: LockFreeQueuePop() expects 1 argument (queue)\n");
      return -1;
    }
    AKSValue q_val = POP();
    typedef struct {
      int64_t *buffer;
      size_t capacity;
      volatile int64_t head;
      volatile int64_t tail;
    } AKSQueue;
    AKSQueue *q = (AKSQueue *)(uintptr_t)ValToInt(q_val);
    AKSValue res = ValNull();
    if (q && q->head != q->tail) {
      int64_t val = q->buffer[q->head];
#ifdef _WIN32
      MemoryBarrier();
#else
      __sync_synchronize();
#endif
      q->head = (q->head + 1) % q->capacity;
      res = ValInt(val);
    }
    ValFree(&q_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "LockFreeQueueFree") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: LockFreeQueueFree() expects 1 argument (queue)\n");
      return -1;
    }
    AKSValue q_val = POP();
    typedef struct {
      int64_t *buffer;
      size_t capacity;
      volatile int64_t head;
      volatile int64_t tail;
    } AKSQueue;
    AKSQueue *q = (AKSQueue *)(uintptr_t)ValToInt(q_val);
    if (q) {
      if (q->buffer)
        free(q->buffer);
      free(q);
    }
    ValFree(&q_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryPoolNew") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryPoolNew() expects 2 arguments "
                      "(block_size, block_count)\n");
      return -1;
    }
    AKSValue count_val = POP();
    AKSValue size_val = POP();
    size_t blkSize = (size_t)ValToInt(size_val);
    size_t blkCount = (size_t)ValToInt(count_val);
    if (blkSize < 8)
      blkSize = 8;
    blkSize = (blkSize + 7) & ~7;
    if (blkCount < 1)
      blkCount = 64;

    typedef struct {
      uint8_t *slab;
      size_t blockSize;
      size_t blockCount;
      int32_t *freeList;
      int32_t freeTop;
    } AKSMemoryPool;

    AKSMemoryPool *pool = (AKSMemoryPool *)malloc(sizeof(AKSMemoryPool));
    pool->blockSize = blkSize;
    pool->blockCount = blkCount;
    pool->freeTop = (int32_t)blkCount;
    pool->freeList = (int32_t *)malloc(blkCount * sizeof(int32_t));
    for (size_t i = 0; i < blkCount; i++) {
      pool->freeList[i] = (int32_t)i;
    }
#ifdef _WIN32
    pool->slab = (uint8_t *)VirtualAlloc(
        NULL, blkSize * blkCount, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    pool->slab =
        (uint8_t *)mmap(NULL, blkSize * blkCount, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    ValFree(&count_val);
    ValFree(&size_val);
    PUSH(ValInt((int64_t)(uintptr_t)pool));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryPoolAlloc") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: MemoryPoolAlloc() expects 1 argument (pool)\n");
      return -1;
    }
    AKSValue p_val = POP();
    typedef struct {
      uint8_t *slab;
      size_t blockSize;
      size_t blockCount;
      int32_t *freeList;
      int32_t freeTop;
    } AKSMemoryPool;
    AKSMemoryPool *pool = (AKSMemoryPool *)(uintptr_t)ValToInt(p_val);
    int64_t ptr = 0;
    if (pool && pool->freeTop > 0) {
      int32_t idx = pool->freeList[--pool->freeTop];
      ptr = (int64_t)(uintptr_t)(pool->slab + (size_t)idx * pool->blockSize);
    }
    ValFree(&p_val);
    PUSH(ValInt(ptr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryPoolFree") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: MemoryPoolFree() expects 2 arguments (pool, ptr)\n");
      return -1;
    }
    AKSValue ptr_val = POP();
    AKSValue p_val = POP();
    typedef struct {
      uint8_t *slab;
      size_t blockSize;
      size_t blockCount;
      int32_t *freeList;
      int32_t freeTop;
    } AKSMemoryPool;
    AKSMemoryPool *pool = (AKSMemoryPool *)(uintptr_t)ValToInt(p_val);
    uintptr_t ptr = (uintptr_t)ValToInt(ptr_val);
    if (pool && ptr >= (uintptr_t)pool->slab &&
        ptr < (uintptr_t)(pool->slab + pool->blockCount * pool->blockSize)) {
      if ((size_t)pool->freeTop < pool->blockCount) {
        int32_t idx =
            (int32_t)((ptr - (uintptr_t)pool->slab) / pool->blockSize);
        pool->freeList[pool->freeTop++] = idx;
      }
    }
    ValFree(&ptr_val);
    ValFree(&p_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryPoolAvailable") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: MemoryPoolAvailable() expects 1 argument (pool)\n");
      return -1;
    }
    AKSValue p_val = POP();
    typedef struct {
      uint8_t *slab;
      size_t blockSize;
      size_t blockCount;
      int32_t *freeList;
      int32_t freeTop;
    } AKSMemoryPool;
    AKSMemoryPool *pool = (AKSMemoryPool *)(uintptr_t)ValToInt(p_val);
    int64_t avail = pool ? (int64_t)pool->freeTop : 0;
    ValFree(&p_val);
    PUSH(ValInt(avail));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryPoolDestroy") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: MemoryPoolDestroy() expects 1 argument (pool)\n");
      return -1;
    }
    AKSValue p_val = POP();
    typedef struct {
      uint8_t *slab;
      size_t blockSize;
      size_t blockCount;
      int32_t *freeList;
      int32_t freeTop;
    } AKSMemoryPool;
    AKSMemoryPool *pool = (AKSMemoryPool *)(uintptr_t)ValToInt(p_val);
    if (pool) {
#ifdef _WIN32
      if (pool->slab)
        VirtualFree(pool->slab, 0, MEM_RELEASE);
#else
      if (pool->slab)
        munmap(pool->slab, pool->blockSize * pool->blockCount);
#endif
      if (pool->freeList)
        free(pool->freeList);
      free(pool);
    }
    ValFree(&p_val);
    PUSH(ValNull());
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamNew") == 0) {
    int64_t cap = 256;
    if (argc == 1) {
      AKSValue c_val = POP();
      cap = ValToInt(c_val);
      if (cap < 16)
        cap = 16;
      ValFree(&c_val);
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSMemoryStreamObj *ms =
        (AKSMemoryStreamObj *)malloc(sizeof(AKSMemoryStreamObj));
    if (ms) {
      ms->buffer = (uint8_t *)malloc((size_t)cap);
      ms->position = 0;
      ms->length = 0;
      ms->capacity = cap;
    }
    PUSH(ValInt((int64_t)(uintptr_t)ms));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamWriteByte") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryStreamWriteByte() expects 2 "
                      "arguments (stream, byte)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue b_val = POP();
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int ok = 0;
    if (ms && ms->buffer) {
      if (ms->position + 1 > ms->capacity) {
        ms->capacity = (ms->capacity * 2) + 64;
        ms->buffer = (uint8_t *)realloc(ms->buffer, (size_t)ms->capacity);
      }
      ms->buffer[ms->position++] = (uint8_t)ValToInt(b_val);
      if (ms->position > ms->length)
        ms->length = ms->position;
      ok = 1;
    }
    ValFree(&b_val);
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamWriteInt32") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryStreamWriteInt32() expects 2 "
                      "arguments (stream, int32)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue v_val = POP();
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int ok = 0;
    if (ms && ms->buffer) {
      if (ms->position + 4 > ms->capacity) {
        ms->capacity = (ms->capacity * 2) + 64;
        ms->buffer = (uint8_t *)realloc(ms->buffer, (size_t)ms->capacity);
      }
      int32_t val32 = (int32_t)ValToInt(v_val);
      memcpy(ms->buffer + ms->position, &val32, 4);
      ms->position += 4;
      if (ms->position > ms->length)
        ms->length = ms->position;
      ok = 1;
    }
    ValFree(&v_val);
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamWriteInt64") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryStreamWriteInt64() expects 2 "
                      "arguments (stream, int64)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue v_val = POP();
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int ok = 0;
    if (ms && ms->buffer) {
      if (ms->position + 8 > ms->capacity) {
        ms->capacity = (ms->capacity * 2) + 64;
        ms->buffer = (uint8_t *)realloc(ms->buffer, (size_t)ms->capacity);
      }
      int64_t val64 = ValToInt(v_val);
      memcpy(ms->buffer + ms->position, &val64, 8);
      ms->position += 8;
      if (ms->position > ms->length)
        ms->length = ms->position;
      ok = 1;
    }
    ValFree(&v_val);
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamWriteString") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryStreamWriteString() expects 2 "
                      "arguments (stream, str)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue s_val = POP();
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int ok = 0;
    if (ms && ms->buffer && ValKind(s_val) == VALSTR) {
      AKSString *str = ValToStrPtr(s_val);
      if (ms->position + str->len > ms->capacity) {
        ms->capacity = (ms->capacity + str->len) * 2;
        ms->buffer = (uint8_t *)realloc(ms->buffer, (size_t)ms->capacity);
      }
      memcpy(ms->buffer + ms->position, str->data, (size_t)str->len);
      ms->position += str->len;
      if (ms->position > ms->length)
        ms->length = ms->position;
      ok = 1;
    }
    ValFree(&s_val);
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamReadByte") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MemoryStreamReadByte() expects 1 "
                      "argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int64_t bVal = -1;
    if (ms && ms->buffer && ms->position < ms->length) {
      bVal = (int64_t)ms->buffer[ms->position++];
    }
    ValFree(&h_val);
    PUSH(ValInt(bVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamReadInt32") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MemoryStreamReadInt32() expects 1 "
                      "argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int64_t resVal = 0;
    if (ms && ms->buffer && ms->position + 4 <= ms->length) {
      int32_t val32 = 0;
      memcpy(&val32, ms->buffer + ms->position, 4);
      ms->position += 4;
      resVal = (int64_t)val32;
    }
    ValFree(&h_val);
    PUSH(ValInt(resVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamReadInt64") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MemoryStreamReadInt64() expects 1 "
                      "argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int64_t resVal = 0;
    if (ms && ms->buffer && ms->position + 8 <= ms->length) {
      memcpy(&resVal, ms->buffer + ms->position, 8);
      ms->position += 8;
    }
    ValFree(&h_val);
    PUSH(ValInt(resVal));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamReadString") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryStreamReadString() expects 2 "
                      "arguments (stream, len)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue l_val = POP();
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int64_t reqLen = ValToInt(l_val);
    AKSValue res = ValNull();
    if (ms && ms->buffer && reqLen > 0) {
      int64_t avail = ms->length - ms->position;
      if (reqLen > avail)
        reqLen = avail;
      if (reqLen > 0) {
        res = ValStrLen((const char *)(ms->buffer + ms->position), (int)reqLen);
        ms->position += reqLen;
      }
    }
    if (ValKind(res) == VALNULL) {
      res = ValStr("");
    }
    ValFree(&l_val);
    ValFree(&h_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamSeek") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MemoryStreamSeek() expects 2 arguments "
                      "(stream, pos)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue p_val = POP();
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int ok = 0;
    if (ms) {
      int64_t targetPos = ValToInt(p_val);
      if (targetPos < 0)
        targetPos = 0;
      if (targetPos > ms->length)
        targetPos = ms->length;
      ms->position = targetPos;
      ok = 1;
    }
    ValFree(&p_val);
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamPosition") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MemoryStreamPosition() expects 1 "
                      "argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int64_t pos = ms ? ms->position : 0;
    ValFree(&h_val);
    PUSH(ValInt(pos));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamLength") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: MemoryStreamLength() expects 1 argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int64_t len = ms ? ms->length : 0;
    ValFree(&h_val);
    PUSH(ValInt(len));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamToHex") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: MemoryStreamToHex() expects 1 argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    AKSValue res = ValNull();
    if (ms && ms->buffer && ms->length > 0) {
      char *hexBuf = (char *)malloc((size_t)(ms->length * 2 + 1));
      if (hexBuf) {
        for (int64_t i = 0; i < ms->length; i++) {
          sprintf(hexBuf + i * 2, "%02x", (unsigned int)ms->buffer[i]);
        }
        hexBuf[ms->length * 2] = '\0';
        res = ValStrLen(hexBuf, (int)(ms->length * 2));
        free(hexBuf);
      }
    }
    if (ValKind(res) == VALNULL) {
      res = ValStr("");
    }
    ValFree(&h_val);
    PUSH(res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MemoryStreamDestroy") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: MemoryStreamDestroy() expects 1 argument (stream)\n");
      return -1;
    }
    typedef struct {
      uint8_t *buffer;
      int64_t position;
      int64_t length;
      int64_t capacity;
    } AKSMemoryStreamObj;
    AKSValue h_val = POP();
    AKSMemoryStreamObj *ms = (AKSMemoryStreamObj *)(uintptr_t)ValToInt(h_val);
    int ok = 0;
    if (ms) {
      if (ms->buffer)
        free(ms->buffer);
      free(ms);
      ok = 1;
    }
    ValFree(&h_val);
    PUSH(ValBool(ok));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AlignedBufferAlloc") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: AlignedBufferAlloc() expects 2 arguments "
                      "(size, alignment)\n");
      return -1;
    }
    AKSValue AlignVal = POP();
    AKSValue SizeVal = POP();
    size_t BufSize = (size_t)ValToInt(SizeVal);
    size_t Alignment = (size_t)ValToInt(AlignVal);
    if (Alignment < 8 || (Alignment & (Alignment - 1)) != 0) {
      Alignment = 64;
    }
    void *MemPtr = _aligned_malloc(BufSize, Alignment);
    if (MemPtr) {
      memset(MemPtr, 0, BufSize);
    }
    ValFree(&SizeVal);
    ValFree(&AlignVal);
    PUSH(ValInt((int64_t)(uintptr_t)MemPtr));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AlignedBufferWriteBytes") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: AlignedBufferWriteBytes() expects 3 "
                      "arguments (ptr, offset, hex_str)\n");
      return -1;
    }
    AKSValue HexVal = POP();
    AKSValue OffVal = POP();
    AKSValue PtrVal = POP();
    uint8_t *BufPtr = (uint8_t *)(uintptr_t)ValToInt(PtrVal);
    size_t Offset = (size_t)ValToInt(OffVal);
    if (BufPtr && ValKind(HexVal) == VALSTR) {
      const char *HexData = ValToStrPtr(HexVal)->data;
      size_t HexLen = (size_t)ValToStrPtr(HexVal)->len;
      for (size_t Idx = 0; Idx + 1 < HexLen; Idx += 2) {
        unsigned int ByteVal = 0;
        sscanf(&HexData[Idx], "%02x", &ByteVal);
        BufPtr[Offset + (Idx / 2)] = (uint8_t)ByteVal;
      }
    }
    ValFree(&PtrVal);
    ValFree(&OffVal);
    ValFree(&HexVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AlignedBufferReadBytes") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: AlignedBufferReadBytes() expects 3 "
                      "arguments (ptr, offset, count)\n");
      return -1;
    }
    AKSValue CountVal = POP();
    AKSValue OffVal = POP();
    AKSValue PtrVal = POP();
    uint8_t *BufPtr = (uint8_t *)(uintptr_t)ValToInt(PtrVal);
    size_t Offset = (size_t)ValToInt(OffVal);
    size_t ByteCount = (size_t)ValToInt(CountVal);
    if (ByteCount > 2048)
      ByteCount = 2048;
    char HexOut[4097] = {0};
    if (BufPtr) {
      static const char HexChars[] = "0123456789abcdef";
      for (size_t Idx = 0; Idx < ByteCount; Idx++) {
        HexOut[Idx * 2] = HexChars[(BufPtr[Offset + Idx] >> 4) & 0x0F];
        HexOut[Idx * 2 + 1] = HexChars[BufPtr[Offset + Idx] & 0x0F];
      }
      HexOut[ByteCount * 2] = '\0';
    }
    ValFree(&PtrVal);
    ValFree(&OffVal);
    ValFree(&CountVal);
    PUSH(ValStr(HexOut));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AlignedBufferIsAligned") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: AlignedBufferIsAligned() expects 2 "
                      "arguments (ptr, alignment)\n");
      return -1;
    }
    AKSValue AlignVal = POP();
    AKSValue PtrVal = POP();
    uintptr_t RawAddr = (uintptr_t)ValToInt(PtrVal);
    size_t Alignment = (size_t)ValToInt(AlignVal);
    BOOL IsAligned = (Alignment > 0) ? ((RawAddr % Alignment) == 0) : FALSE;
    ValFree(&PtrVal);
    ValFree(&AlignVal);
    PUSH(ValBool(IsAligned ? 1 : 0));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "AlignedBufferFree") == 0) {
    if (argc != 1) {
      fprintf(stderr,
              "Runtime error: AlignedBufferFree() expects 1 argument (ptr)\n");
      return -1;
    }
    AKSValue PtrVal = POP();
    void *MemPtr = (void *)(uintptr_t)ValToInt(PtrVal);
    if (MemPtr) {
      _aligned_free(MemPtr);
    }
    ValFree(&PtrVal);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMemSearchFindByte") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMemSearchFindByte() expects 2 "
                      "arguments (hex_data, byte_val)\n");
      return -1;
    }
    AKSValue ByteVal = POP();
    AKSValue DataVal = POP();
    int64_t FoundOffset = -1;
    if (ValKind(DataVal) == VALSTR) {
      const char *HexData = ValToStrPtr(DataVal)->data;
      size_t HexLen = (size_t)ValToStrPtr(DataVal)->len;
      size_t ByteCount = HexLen / 2;
      uint8_t TargetByte = (uint8_t)ValToInt(ByteVal);
      if (ByteCount > 0) {
        uint8_t *Buf = (uint8_t *)malloc(ByteCount);
        if (Buf) {
          for (size_t i = 0; i < ByteCount; i++) {
            unsigned int B = 0;
            sscanf(&HexData[i * 2], "%02x", &B);
            Buf[i] = (uint8_t)B;
          }
          FoundOffset = AksSimdFindByte(Buf, ByteCount, TargetByte);
          free(Buf);
        }
      }
    }
    ValFree(&DataVal);
    ValFree(&ByteVal);
    PUSH(ValInt(FoundOffset));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMemSearchFindSequence") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMemSearchFindSequence() expects 2 "
                      "arguments (hex_haystack, hex_needle)\n");
      return -1;
    }
    AKSValue NeedleVal = POP();
    AKSValue HayVal = POP();
    int64_t FoundOffset = -1;
    if (ValKind(HayVal) == VALSTR && ValKind(NeedleVal) == VALSTR) {
      const char *HayHex = ValToStrPtr(HayVal)->data;
      size_t HayLen = (size_t)ValToStrPtr(HayVal)->len / 2;
      const char *NeedleHex = ValToStrPtr(NeedleVal)->data;
      size_t NeedleLen = (size_t)ValToStrPtr(NeedleVal)->len / 2;
      if (NeedleLen > 0 && HayLen >= NeedleLen) {
        uint8_t *HayBuf = (uint8_t *)malloc(HayLen);
        uint8_t *NeedleBuf = (uint8_t *)malloc(NeedleLen);
        if (HayBuf && NeedleBuf) {
          for (size_t i = 0; i < HayLen; i++) {
            unsigned int B = 0;
            sscanf(&HayHex[i * 2], "%02x", &B);
            HayBuf[i] = (uint8_t)B;
          }
          for (size_t i = 0; i < NeedleLen; i++) {
            unsigned int B = 0;
            sscanf(&NeedleHex[i * 2], "%02x", &B);
            NeedleBuf[i] = (uint8_t)B;
          }
          for (size_t i = 0; i + NeedleLen <= HayLen; i++) {
            if (HayBuf[i] == NeedleBuf[0] &&
                memcmp(HayBuf + i, NeedleBuf, NeedleLen) == 0) {
              FoundOffset = (int64_t)i;
              break;
            }
          }
        }
        if (HayBuf)
          free(HayBuf);
        if (NeedleBuf)
          free(NeedleBuf);
      }
    }
    ValFree(&HayVal);
    ValFree(&NeedleVal);
    PUSH(ValInt(FoundOffset));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastMemSearchCountByte") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastMemSearchCountByte() expects 2 "
                      "arguments (hex_data, byte_val)\n");
      return -1;
    }
    AKSValue ByteVal = POP();
    AKSValue DataVal = POP();
    int64_t Count = 0;
    if (ValKind(DataVal) == VALSTR) {
      const char *HexData = ValToStrPtr(DataVal)->data;
      size_t HexLen = (size_t)ValToStrPtr(DataVal)->len;
      size_t ByteCount = HexLen / 2;
      uint8_t TargetByte = (uint8_t)ValToInt(ByteVal);
      if (ByteCount > 0) {
        uint8_t *Buf = (uint8_t *)malloc(ByteCount);
        if (Buf) {
          for (size_t i = 0; i < ByteCount; i++) {
            unsigned int B = 0;
            sscanf(&HexData[i * 2], "%02x", &B);
            Buf[i] = (uint8_t)B;
          }
          Count = AksSimdCountByte(Buf, ByteCount, TargetByte);
          free(Buf);
        }
      }
    }
    ValFree(&DataVal);
    ValFree(&ByteVal);
    PUSH(ValInt(Count));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitSet256NewC") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: BitSet256NewC() expects 0 arguments\n");
      return -1;
    }
    AKSValue Res = ValStruct("BitSet256");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 8;
    S->fieldnames = malloc(8 * sizeof(char *));
    S->fieldvals = malloc(8 * sizeof(AKSValue));
    for (int i = 0; i < 8; i++) {
      char fname[16];
      snprintf(fname, sizeof(fname), "w%d", i);
      S->fieldnames[i] = strdup(fname);
      S->fieldvals[i] = ValInt(0);
    }
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitSet256SetC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: BitSet256SetC() expects 3 arguments "
                      "(self, bit, val)\n");
      return -1;
    }
    AKSValue ValV = POP(), BitV = POP(), SelfV = POP();
    if (ValKind(SelfV) == VALSTRUCT) {
      AKSStruct *S = ValToObj(SelfV);
      int bit = (int)ValToInt(BitV) & 0xFF;
      int set_val = ValIsTruthy(ValV);
      int w_idx = bit / 32;
      int b_idx = bit % 32;
      if (w_idx >= 0 && w_idx < 8 && w_idx < S->fieldcount) {
        uint32_t cur = (uint32_t)ValToInt(S->fieldvals[w_idx]);
        if (set_val)
          cur |= (1U << b_idx);
        else
          cur &= ~(1U << b_idx);
        S->fieldvals[w_idx] = ValInt((int64_t)cur);
      }
    }
    ValFree(&BitV);
    ValFree(&ValV);
    PUSH(SelfV);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitSet256TestC") == 0) {
    if (argc != 2) {
      fprintf(
          stderr,
          "Runtime error: BitSet256TestC() expects 2 arguments (self, bit)\n");
      return -1;
    }
    AKSValue BitV = POP(), SelfV = POP();
    int is_set = 0;
    if (ValKind(SelfV) == VALSTRUCT) {
      AKSStruct *S = ValToObj(SelfV);
      int bit = (int)ValToInt(BitV) & 0xFF;
      int w_idx = bit / 32;
      int b_idx = bit % 32;
      if (w_idx >= 0 && w_idx < 8 && w_idx < S->fieldcount) {
        uint32_t cur = (uint32_t)ValToInt(S->fieldvals[w_idx]);
        is_set = ((cur >> b_idx) & 1) ? 1 : 0;
      }
    }
    ValFree(&SelfV);
    ValFree(&BitV);
    PUSH(ValBool(is_set));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitSet256CountOnesC") == 0) {
    if (argc != 1) {
      fprintf(
          stderr,
          "Runtime error: BitSet256CountOnesC() expects 1 argument (self)\n");
      return -1;
    }
    AKSValue SelfV = POP();
    int total_ones = 0;
    if (ValKind(SelfV) == VALSTRUCT) {
      AKSStruct *S = ValToObj(SelfV);
      for (int i = 0; i < 8 && i < S->fieldcount; i++) {
        uint32_t w = (uint32_t)ValToInt(S->fieldvals[i]);
#ifdef _MSC_VER
        total_ones += (int)__popcnt(w);
#elif defined(__GNUC__) || defined(__clang__)
        total_ones += __builtin_popcount(w);
#else
        while (w) {
          total_ones += (w & 1);
          w >>= 1;
        }
#endif
      }
    }
    ValFree(&SelfV);
    PUSH(ValInt(total_ones));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "BitSet256BitAndC") == 0 ||
      strcmp(name, "BitSet256BitOrC") == 0 ||
      strcmp(name, "BitSet256BitXorC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: %s expects 2 arguments (self, other)\n",
              name);
      return -1;
    }
    AKSValue OtherV = POP(), SelfV = POP();
    AKSValue Res = ValStruct("BitSet256");
    AKSStruct *SRes = ValToObj(Res);
    SRes->fieldcount = 8;
    SRes->fieldnames = malloc(8 * sizeof(char *));
    SRes->fieldvals = malloc(8 * sizeof(AKSValue));
    for (int i = 0; i < 8; i++) {
      char fname[16];
      snprintf(fname, sizeof(fname), "w%d", i);
      SRes->fieldnames[i] = strdup(fname);
    }

    if (ValKind(SelfV) == VALSTRUCT && ValKind(OtherV) == VALSTRUCT) {
      AKSStruct *S1 = ValToObj(SelfV);
      AKSStruct *S2 = ValToObj(OtherV);
      for (int i = 0; i < 8; i++) {
        uint32_t a =
            (i < S1->fieldcount) ? (uint32_t)ValToInt(S1->fieldvals[i]) : 0;
        uint32_t b =
            (i < S2->fieldcount) ? (uint32_t)ValToInt(S2->fieldvals[i]) : 0;
        uint32_t r = 0;
        if (strcmp(name, "BitSet256BitAndC") == 0)
          r = a & b;
        else if (strcmp(name, "BitSet256BitOrC") == 0)
          r = a | b;
        else
          r = a ^ b;
        SRes->fieldvals[i] = ValInt((int64_t)r);
      }
    } else {
      for (int i = 0; i < 8; i++)
        SRes->fieldvals[i] = ValInt(0);
    }
    ValFree(&SelfV);
    ValFree(&OtherV);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBloomFilterCreateC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastBloomFilterCreateC() expects 2 "
                      "arguments (capacity_bits, hash_count)\n");
      return -1;
    }
    AKSValue HashCountV = POP(), CapV = POP();
    int64_t CapBits = ValToInt(CapV);
    int64_t HashCount = ValToInt(HashCountV);
    if (CapBits < 64)
      CapBits = 64;
    if (HashCount < 1)
      HashCount = 1;
    if (HashCount > 16)
      HashCount = 16;

    int num_words = (int)((CapBits + 31) / 32);
    AKSValue BitsArr = ValArr(num_words);
    AKSArray *Arr = ValToArr(BitsArr);
    Arr->count = num_words;
    for (int i = 0; i < num_words; i++)
      Arr->items[i] = ValInt(0);

    AKSValue Res = ValStruct("FastBloomFilter");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 3;
    S->fieldnames = malloc(3 * sizeof(char *));
    S->fieldvals = malloc(3 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("bit_count");
    S->fieldvals[0] = ValInt(CapBits);
    S->fieldnames[1] = strdup("hash_count");
    S->fieldvals[1] = ValInt(HashCount);
    S->fieldnames[2] = strdup("bits");
    S->fieldvals[2] = BitsArr;

    ValFree(&CapV);
    ValFree(&HashCountV);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBloomFilterAddC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastBloomFilterAddC() expects 2 "
                      "arguments (self, item_str)\n");
      return -1;
    }
    AKSValue ItemV = POP(), SelfV = POP();
    if (ValKind(SelfV) == VALSTRUCT && ValKind(ItemV) == VALSTR) {
      AKSStruct *S = ValToObj(SelfV);
      AKSString *Item = ValToStrPtr(ItemV);
      int64_t CapBits = ValToInt(S->fieldvals[0]);
      int64_t HashCount = ValToInt(S->fieldvals[1]);
      AKSArray *BitsArr = ValToArr(S->fieldvals[2]);

      static const uint8_t seed1[16] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab,
                                        0xcd, 0xef, 0xfe, 0xdc, 0xba, 0x98,
                                        0x76, 0x54, 0x32, 0x10};
      static const uint8_t seed2[16] = {0x11, 0x33, 0x55, 0x77, 0x99, 0xbb,
                                        0xdd, 0xff, 0xee, 0xcc, 0xaa, 0x88,
                                        0x66, 0x44, 0x22, 0x00};

      uint64_t h1 =
          CryptoSipHash64(seed1, (const uint8_t *)Item->data, Item->len);
      uint64_t h2 =
          CryptoSipHash64(seed2, (const uint8_t *)Item->data, Item->len);

      for (int i = 0; i < HashCount; i++) {
        uint64_t combined = (h1 + (uint64_t)i * h2) % (uint64_t)CapBits;
        int word_idx = (int)(combined / 32);
        int bit_idx = (int)(combined % 32);
        if (word_idx < BitsArr->count) {
          uint32_t cur = (uint32_t)ValToInt(BitsArr->items[word_idx]);
          cur |= (1U << bit_idx);
          BitsArr->items[word_idx] = ValInt((int64_t)cur);
        }
      }
    }
    ValFree(&SelfV);
    ValFree(&ItemV);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FastBloomFilterContainsC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FastBloomFilterContainsC() expects 2 "
                      "arguments (self, item_str)\n");
      return -1;
    }
    AKSValue ItemV = POP(), SelfV = POP();
    int contains = 1;
    if (ValKind(SelfV) == VALSTRUCT && ValKind(ItemV) == VALSTR) {
      AKSStruct *S = ValToObj(SelfV);
      AKSString *Item = ValToStrPtr(ItemV);
      int64_t CapBits = ValToInt(S->fieldvals[0]);
      int64_t HashCount = ValToInt(S->fieldvals[1]);
      AKSArray *BitsArr = ValToArr(S->fieldvals[2]);

      static const uint8_t seed1[16] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab,
                                        0xcd, 0xef, 0xfe, 0xdc, 0xba, 0x98,
                                        0x76, 0x54, 0x32, 0x10};
      static const uint8_t seed2[16] = {0x11, 0x33, 0x55, 0x77, 0x99, 0xbb,
                                        0xdd, 0xff, 0xee, 0xcc, 0xaa, 0x88,
                                        0x66, 0x44, 0x22, 0x00};

      uint64_t h1 =
          CryptoSipHash64(seed1, (const uint8_t *)Item->data, Item->len);
      uint64_t h2 =
          CryptoSipHash64(seed2, (const uint8_t *)Item->data, Item->len);

      for (int i = 0; i < HashCount; i++) {
        uint64_t combined = (h1 + (uint64_t)i * h2) % (uint64_t)CapBits;
        int word_idx = (int)(combined / 32);
        int bit_idx = (int)(combined % 32);
        if (word_idx < BitsArr->count) {
          uint32_t cur = (uint32_t)ValToInt(BitsArr->items[word_idx]);
          if (!((cur >> bit_idx) & 1)) {
            contains = 0;
            break;
          }
        } else {
          contains = 0;
          break;
        }
      }
    }
    ValFree(&SelfV);
    ValFree(&ItemV);
    PUSH(ValBool(contains));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CircularByteBufferNewC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: CircularByteBufferNewC() expects 1 "
                      "argument (capacity)\n");
      return -1;
    }
    AKSValue CapV = POP();
    int cap = (int)ValToInt(CapV);
    if (cap < 16)
      cap = 16;

    AKSValue BufferArr = ValArr(cap);
    AKSArray *Arr = ValToArr(BufferArr);
    Arr->count = cap;
    for (int i = 0; i < cap; i++)
      Arr->items[i] = ValInt(0);

    AKSValue Res = ValStruct("CircularByteBuffer");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 5;
    S->fieldnames = malloc(5 * sizeof(char *));
    S->fieldvals = malloc(5 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("capacity");
    S->fieldvals[0] = ValInt(cap);
    S->fieldnames[1] = strdup("read_pos");
    S->fieldvals[1] = ValInt(0);
    S->fieldnames[2] = strdup("write_pos");
    S->fieldvals[2] = ValInt(0);
    S->fieldnames[3] = strdup("count");
    S->fieldvals[3] = ValInt(0);
    S->fieldnames[4] = strdup("buffer");
    S->fieldvals[4] = BufferArr;

    ValFree(&CapV);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CircularByteBufferWriteC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: CircularByteBufferWriteC() expects 2 "
                      "arguments (self, data_str)\n");
      return -1;
    }
    AKSValue DataV = POP(), SelfV = POP();
    int written = 0;
    if (ValKind(SelfV) == VALSTRUCT && ValKind(DataV) == VALSTR) {
      AKSStruct *S = ValToObj(SelfV);
      AKSString *Data = ValToStrPtr(DataV);
      int cap = (int)ValToInt(S->fieldvals[0]);
      int wpos = (int)ValToInt(S->fieldvals[2]);
      int count = (int)ValToInt(S->fieldvals[3]);
      AKSArray *Arr = ValToArr(S->fieldvals[4]);

      int space = cap - count;
      int to_write = (int)Data->len;
      if (to_write > space)
        to_write = space;

      for (int i = 0; i < to_write; i++) {
        Arr->items[wpos] = ValInt((uint8_t)Data->data[i]);
        wpos = (wpos + 1) % cap;
      }
      count += to_write;
      written = to_write;

      S->fieldvals[2] = ValInt(wpos);
      S->fieldvals[3] = ValInt(count);
    }
    ValFree(&SelfV);
    ValFree(&DataV);
    PUSH(ValInt(written));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "CircularByteBufferReadC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: CircularByteBufferReadC() expects 2 "
                      "arguments (self, max_bytes)\n");
      return -1;
    }
    AKSValue MaxV = POP(), SelfV = POP();
    char *OutStr = NULL;
    if (ValKind(SelfV) == VALSTRUCT) {
      AKSStruct *S = ValToObj(SelfV);
      int max_bytes = (int)ValToInt(MaxV);
      int cap = (int)ValToInt(S->fieldvals[0]);
      int rpos = (int)ValToInt(S->fieldvals[1]);
      int count = (int)ValToInt(S->fieldvals[3]);
      AKSArray *Arr = ValToArr(S->fieldvals[4]);

      int to_read = count;
      if (max_bytes > 0 && to_read > max_bytes)
        to_read = max_bytes;

      OutStr = malloc(to_read + 1);
      for (int i = 0; i < to_read; i++) {
        OutStr[i] = (char)(uint8_t)ValToInt(Arr->items[rpos]);
        rpos = (rpos + 1) % cap;
      }
      OutStr[to_read] = '\0';
      count -= to_read;

      S->fieldvals[1] = ValInt(rpos);
      S->fieldvals[3] = ValInt(count);
    }
    ValFree(&SelfV);
    ValFree(&MaxV);
    PUSH(ValStr(OutStr ? OutStr : ""));
    if (OutStr)
      free(OutStr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RadixTreeNewC") == 0) {
    if (argc != 0) {
      fprintf(stderr, "Runtime error: RadixTreeNewC() expects 0 arguments\n");
      return -1;
    }
    AKSValue Res = ValStruct("RadixTree");
    AKSStruct *S = ValToObj(Res);
    S->fieldcount = 3;
    S->fieldnames = malloc(3 * sizeof(char *));
    S->fieldvals = malloc(3 * sizeof(AKSValue));
    S->fieldnames[0] = strdup("count");
    S->fieldvals[0] = ValInt(0);
    S->fieldnames[1] = strdup("keys");
    S->fieldvals[1] = ValArr(0);
    S->fieldnames[2] = strdup("values");
    S->fieldvals[2] = ValArr(0);

    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RadixTreeInsertC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: RadixTreeInsertC() expects 3 arguments "
                      "(self, key, val)\n");
      return -1;
    }
    AKSValue ValV = POP(), KeyV = POP(), SelfV = POP();
    if (ValKind(SelfV) == VALSTRUCT && ValKind(KeyV) == VALSTR) {
      AKSStruct *S = ValToObj(SelfV);
      AKSArray *KeysArr = ValToArr(S->fieldvals[1]);
      AKSArray *ValsArr = ValToArr(S->fieldvals[2]);
      AKSString *KeyStr = ValToStrPtr(KeyV);
      int found_idx = -1;
      for (int i = 0; i < KeysArr->count; i++) {
        if (ValKind(KeysArr->items[i]) == VALSTR) {
          AKSString *K = ValToStrPtr(KeysArr->items[i]);
          if (strcmp(K->data, KeyStr->data) == 0) {
            found_idx = i;
            break;
          }
        }
      }
      if (found_idx >= 0) {
        ValFree(&ValsArr->items[found_idx]);
        ValsArr->items[found_idx] = ValCopy(ValV);
      } else {
        if (KeysArr->count >= KeysArr->capacity) {
          int nc = KeysArr->capacity ? KeysArr->capacity * 2 : 4;
          KeysArr->items = realloc(KeysArr->items, nc * sizeof(AKSValue));
          KeysArr->capacity = nc;
        }
        if (ValsArr->count >= ValsArr->capacity) {
          int nc = ValsArr->capacity ? ValsArr->capacity * 2 : 4;
          ValsArr->items = realloc(ValsArr->items, nc * sizeof(AKSValue));
          ValsArr->capacity = nc;
        }
        KeysArr->items[KeysArr->count++] = ValCopy(KeyV);
        ValsArr->items[ValsArr->count++] = ValCopy(ValV);
        S->fieldvals[0] = ValInt(KeysArr->count);
      }
    }
    ValFree(&SelfV);
    ValFree(&KeyV);
    ValFree(&ValV);
    PUSH(ValBool(1));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RadixTreeLookupC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: RadixTreeLookupC() expects 2 arguments "
                      "(self, key)\n");
      return -1;
    }
    AKSValue KeyV = POP(), SelfV = POP();
    AKSValue Res = ValNull();
    if (ValKind(SelfV) == VALSTRUCT && ValKind(KeyV) == VALSTR) {
      AKSStruct *S = ValToObj(SelfV);
      AKSArray *KeysArr = ValToArr(S->fieldvals[1]);
      AKSArray *ValsArr = ValToArr(S->fieldvals[2]);
      AKSString *KeyStr = ValToStrPtr(KeyV);
      for (int i = 0; i < KeysArr->count; i++) {
        if (ValKind(KeysArr->items[i]) == VALSTR) {
          AKSString *K = ValToStrPtr(KeysArr->items[i]);
          if (strcmp(K->data, KeyStr->data) == 0) {
            Res = ValCopy(ValsArr->items[i]);
            break;
          }
        }
      }
    }
    ValFree(&SelfV);
    ValFree(&KeyV);
    PUSH(Res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "RadixTreePrefixSearchC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: RadixTreePrefixSearchC() expects 2 "
                      "arguments (self, prefix)\n");
      return -1;
    }
    AKSValue PrefixV = POP(), SelfV = POP();
    AKSValue ResultArr = ValArr(0);
    AKSArray *Arr = ValToArr(ResultArr);

    if (ValKind(SelfV) == VALSTRUCT && ValKind(PrefixV) == VALSTR) {
      AKSStruct *S = ValToObj(SelfV);
      AKSArray *KeysArr = ValToArr(S->fieldvals[1]);
      AKSString *Prefix = ValToStrPtr(PrefixV);

      for (int i = 0; i < KeysArr->count; i++) {
        if (ValKind(KeysArr->items[i]) == VALSTR) {
          AKSString *K = ValToStrPtr(KeysArr->items[i]);
          if (strncmp(K->data, Prefix->data, Prefix->len) == 0) {
            if (Arr->count >= Arr->capacity) {
              int nc = Arr->capacity ? Arr->capacity * 2 : 4;
              Arr->items = realloc(Arr->items, nc * sizeof(AKSValue));
              Arr->capacity = nc;
            }
            Arr->items[Arr->count++] = ValCopy(KeysArr->items[i]);
          }
        }
      }
    }
    ValFree(&SelfV);
    ValFree(&PrefixV);
    PUSH(ResultArr);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FenwickTreeNewC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: FenwickTreeNewC() expects 1 arg\n");
      return -1;
    }
    AKSValue SzV = POP();
    int ft_n = (int)ValToInt(SzV);
    ValFree(&SzV);
    if (ft_n <= 0)
      ft_n = 1;
    AKSValue tree_arr = ValArr(ft_n + 1);
    AKSArray *ta = ValToArr(tree_arr);
    for (int i = 0; i <= ft_n; i++)
      AksArrPush(ta, ValInt(0));
    AKSValue ft_res = ValStruct("FenwickTree");
    AKSStruct *fs = ValToObj(ft_res);
    fs->fieldnames = malloc(2 * sizeof(char *));
    fs->fieldvals = malloc(2 * sizeof(AKSValue));
    fs->fieldnames[0] = strdup("n");
    fs->fieldvals[0] = ValInt(ft_n);
    fs->fieldnames[1] = strdup("tree");
    fs->fieldvals[1] = tree_arr;
    fs->fieldcount = 2;
    PUSH(ft_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FenwickTreeAddC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: FenwickTreeAddC() expects 3 args\n");
      return -1;
    }
    AKSValue DV = POP(), IV = POP(), TV = POP();
    int ft_delta = (int)ValToInt(DV), ft_i = (int)ValToInt(IV) + 1;
    AKSStruct *fs = ValToObj(TV);
    int ft_n = (int)ValToInt(fs->fieldvals[0]);
    AKSArray *ta = ValToArr(fs->fieldvals[1]);
    while (ft_i <= ft_n && ft_i < ta->count) {
      ta->items[ft_i] = ValInt(ValToInt(ta->items[ft_i]) + ft_delta);
      ft_i += ft_i & (-ft_i);
    }
    ValFree(&DV);
    ValFree(&IV);
    PUSH(TV);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "FenwickTreeQueryC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: FenwickTreeQueryC() expects 2 args\n");
      return -1;
    }
    AKSValue IV = POP(), TV = POP();
    int ft_i = (int)ValToInt(IV) + 1;
    AKSStruct *fs = ValToObj(TV);
    AKSArray *ta = ValToArr(fs->fieldvals[1]);
    int64_t ft_sum = 0;
    while (ft_i > 0 && ft_i < ta->count) {
      ft_sum += ValToInt(ta->items[ft_i]);
      ft_i -= ft_i & (-ft_i);
    }
    ValFree(&IV);
    ValFree(&TV);
    PUSH(ValInt(ft_sum));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SegTreeNewC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: SegTreeNewC() expects 1 arg\n");
      return -1;
    }
    AKSValue SzV = POP();
    int st_n = (int)ValToInt(SzV);
    ValFree(&SzV);
    if (st_n <= 0)
      st_n = 1;
    int st_sz = 4 * st_n;
    AKSValue st_arr = ValArr(st_sz);
    AKSArray *sa = ValToArr(st_arr);
    for (int i = 0; i < st_sz; i++)
      AksArrPush(sa, ValInt(0x7fffffff));
    AKSValue st_res = ValStruct("SegTree");
    AKSStruct *ss = ValToObj(st_res);
    ss->fieldnames = malloc(2 * sizeof(char *));
    ss->fieldvals = malloc(2 * sizeof(AKSValue));
    ss->fieldnames[0] = strdup("n");
    ss->fieldvals[0] = ValInt(st_n);
    ss->fieldnames[1] = strdup("tree");
    ss->fieldvals[1] = st_arr;
    ss->fieldcount = 2;
    PUSH(st_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SegTreeUpdateC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: SegTreeUpdateC() expects 3 args\n");
      return -1;
    }
    AKSValue VV = POP(), PV = POP(), TV = POP();
    int st_pos = (int)ValToInt(PV), st_val = (int)ValToInt(VV);
    AKSStruct *ss = ValToObj(TV);
    int st_n = (int)ValToInt(ss->fieldvals[0]);
    AKSArray *sa = ValToArr(ss->fieldvals[1]);
    int st_node = 1, st_lo = 0, st_hi = st_n - 1;
    while (st_lo < st_hi) {
      int st_mid = (st_lo + st_hi) / 2;
      if (st_pos <= st_mid) {
        st_node = 2 * st_node;
        st_hi = st_mid;
      } else {
        st_node = 2 * st_node + 1;
        st_lo = st_mid + 1;
      }
    }
    if (st_node < sa->count)
      sa->items[st_node] = ValInt(st_val);
    st_node /= 2;
    while (st_node >= 1) {
      int l = 2 * st_node, r = 2 * st_node + 1;
      if (r < sa->count) {
        int lv = (int)ValToInt(sa->items[l]), rv = (int)ValToInt(sa->items[r]);
        sa->items[st_node] = ValInt(lv < rv ? lv : rv);
      }
      st_node /= 2;
    }
    ValFree(&VV);
    ValFree(&PV);
    PUSH(TV);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "SegTreeQueryC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: SegTreeQueryC() expects 3 args\n");
      return -1;
    }
    AKSValue RV = POP(), LV = POP(), TV = POP();
    int stq_l = (int)ValToInt(LV), stq_r = (int)ValToInt(RV);
    AKSStruct *ss = ValToObj(TV);
    int stq_n = (int)ValToInt(ss->fieldvals[0]);
    AKSArray *sa = ValToArr(ss->fieldvals[1]);
    int stq_min = 0x7fffffff;
    typedef struct {
      int node, lo, hi;
    } StqFr;
    StqFr stq_stk[128];
    int stq_sp = 0;
    stq_stk[stq_sp].node = 1;
    stq_stk[stq_sp].lo = 0;
    stq_stk[stq_sp].hi = stq_n - 1;
    stq_sp++;
    while (stq_sp > 0) {
      StqFr fr = stq_stk[--stq_sp];
      if (fr.lo > stq_r || fr.hi < stq_l)
        continue;
      if (fr.lo >= stq_l && fr.hi <= stq_r) {
        if (fr.node < sa->count) {
          int v = (int)ValToInt(sa->items[fr.node]);
          if (v < stq_min)
            stq_min = v;
        }
        continue;
      }
      int mid = (fr.lo + fr.hi) / 2;
      if (stq_sp + 1 < 128) {
        if (2 * fr.node < sa->count) {
          stq_stk[stq_sp].node = 2 * fr.node;
          stq_stk[stq_sp].lo = fr.lo;
          stq_stk[stq_sp].hi = mid;
          stq_sp++;
        }
        if (2 * fr.node + 1 < sa->count) {
          stq_stk[stq_sp].node = 2 * fr.node + 1;
          stq_stk[stq_sp].lo = mid + 1;
          stq_stk[stq_sp].hi = fr.hi;
          stq_sp++;
        }
      }
    }
    ValFree(&RV);
    ValFree(&LV);
    ValFree(&TV);
    PUSH(ValInt(stq_min));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DSUNewC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: DSUNewC() expects 1 arg\n");
      return -1;
    }
    AKSValue NV = POP();
    int dsu_n = (int)ValToInt(NV);
    ValFree(&NV);
    if (dsu_n <= 0)
      dsu_n = 1;
    AKSValue par_arr = ValArr(dsu_n);
    AKSValue rk_arr = ValArr(dsu_n);
    AKSArray *pa = ValToArr(par_arr), *ra = ValToArr(rk_arr);
    for (int i = 0; i < dsu_n; i++) {
      AksArrPush(pa, ValInt(i));
      AksArrPush(ra, ValInt(0));
    }
    AKSValue dsu_res = ValStruct("DSU");
    AKSStruct *ds = ValToObj(dsu_res);
    ds->fieldnames = malloc(3 * sizeof(char *));
    ds->fieldvals = malloc(3 * sizeof(AKSValue));
    ds->fieldnames[0] = strdup("n");
    ds->fieldvals[0] = ValInt(dsu_n);
    ds->fieldnames[1] = strdup("parent");
    ds->fieldvals[1] = par_arr;
    ds->fieldnames[2] = strdup("rank");
    ds->fieldvals[2] = rk_arr;
    ds->fieldcount = 3;
    PUSH(dsu_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DSUFindC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: DSUFindC() expects 2 args\n");
      return -1;
    }
    AKSValue XV = POP(), DV = POP();
    int dsu_x = (int)ValToInt(XV);
    AKSStruct *ds = ValToObj(DV);
    AKSArray *pa = ValToArr(ds->fieldvals[1]);
    while ((int)ValToInt(pa->items[dsu_x]) != dsu_x) {
      int par = (int)ValToInt(pa->items[dsu_x]);
      int gpar = (int)ValToInt(pa->items[par]);
      pa->items[dsu_x] = ValInt(gpar);
      dsu_x = gpar;
    }
    ValFree(&XV);
    PUSH(DV);
    PUSH(ValInt(dsu_x));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DSUUnionC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: DSUUnionC() expects 3 args\n");
      return -1;
    }
    AKSValue BV = POP(), AV2 = POP(), DV = POP();
    AKSStruct *ds = ValToObj(DV);
    AKSArray *pa = ValToArr(ds->fieldvals[1]);
    AKSArray *ra = ValToArr(ds->fieldvals[2]);
    int dsu_a = (int)ValToInt(AV2), dsu_b = (int)ValToInt(BV);
    while ((int)ValToInt(pa->items[dsu_a]) != dsu_a) {
      int p = (int)ValToInt(pa->items[dsu_a]);
      pa->items[dsu_a] = pa->items[p];
      dsu_a = (int)ValToInt(pa->items[dsu_a]);
    }
    while ((int)ValToInt(pa->items[dsu_b]) != dsu_b) {
      int p = (int)ValToInt(pa->items[dsu_b]);
      pa->items[dsu_b] = pa->items[p];
      dsu_b = (int)ValToInt(pa->items[dsu_b]);
    }
    if (dsu_a != dsu_b) {
      if (ValToInt(ra->items[dsu_a]) < ValToInt(ra->items[dsu_b])) {
        int t = dsu_a;
        dsu_a = dsu_b;
        dsu_b = t;
      }
      pa->items[dsu_b] = ValInt(dsu_a);
      if (ValToInt(ra->items[dsu_a]) == ValToInt(ra->items[dsu_b]))
        ra->items[dsu_a] = ValInt(ValToInt(ra->items[dsu_a]) + 1);
    }
    ValFree(&AV2);
    ValFree(&BV);
    PUSH(DV);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "DSUSameC") == 0) {
    if (argc != 3) {
      fprintf(stderr, "Runtime error: DSUSameC() expects 3 args\n");
      return -1;
    }
    AKSValue BV = POP(), AV2 = POP(), DV = POP();
    AKSStruct *ds = ValToObj(DV);
    AKSArray *pa = ValToArr(ds->fieldvals[1]);
    int dsu_a = (int)ValToInt(AV2), dsu_b = (int)ValToInt(BV);
    while ((int)ValToInt(pa->items[dsu_a]) != dsu_a) {
      int p = (int)ValToInt(pa->items[dsu_a]);
      pa->items[dsu_a] = pa->items[p];
      dsu_a = (int)ValToInt(pa->items[dsu_a]);
    }
    while ((int)ValToInt(pa->items[dsu_b]) != dsu_b) {
      int p = (int)ValToInt(pa->items[dsu_b]);
      pa->items[dsu_b] = pa->items[p];
      dsu_b = (int)ValToInt(pa->items[dsu_b]);
    }
    int same = (dsu_a == dsu_b) ? 1 : 0;
    ValFree(&AV2);
    ValFree(&BV);
    ValFree(&DV);
    PUSH(ValBool(same));
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MinMaxHeapNewC") == 0) {
    AKSValue data_arr = ValArr(8);
    AKSValue mmh_res = ValStruct("MinMaxHeap");
    AKSStruct *ms = ValToObj(mmh_res);
    ms->fieldnames = malloc(2 * sizeof(char *));
    ms->fieldvals = malloc(2 * sizeof(AKSValue));
    ms->fieldnames[0] = strdup("size");
    ms->fieldvals[0] = ValInt(0);
    ms->fieldnames[1] = strdup("data");
    ms->fieldvals[1] = data_arr;
    ms->fieldcount = 2;
    PUSH(mmh_res);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MinMaxHeapPushC") == 0) {
    if (argc != 2) {
      fprintf(stderr, "Runtime error: MinMaxHeapPushC() expects 2 args\n");
      return -1;
    }
    AKSValue VV = POP(), HV = POP();
    AKSStruct *ms = ValToObj(HV);
    int mmh_n = (int)ValToInt(ms->fieldvals[0]);
    AKSArray *da = ValToArr(ms->fieldvals[1]);
    AksArrPush(da, ValCopy(VV));
    ms->fieldvals[0] = ValInt(mmh_n + 1);
    int idx = mmh_n;
    while (idx > 0) {
      int par = (idx - 1) / 2;
      int lvl = 0;
      int tmp = idx + 1;
      while (tmp > 1) {
        tmp >>= 1;
        lvl++;
      }
      int64_t iv = ValToInt(da->items[idx]), pv = ValToInt(da->items[par]);
      if (lvl % 2 == 0) {
        if (iv > pv) {
          AKSValue t = da->items[idx];
          da->items[idx] = da->items[par];
          da->items[par] = t;
          idx = par;
        } else {
          int gp = (par - 1) / 2;
          while (idx > 2 && gp >= 0) {
            if (ValToInt(da->items[idx]) < ValToInt(da->items[gp])) {
              AKSValue t = da->items[idx];
              da->items[idx] = da->items[gp];
              da->items[gp] = t;
              idx = gp;
              par = (idx - 1) / 2;
              gp = (par - 1) / 2;
            } else
              break;
          }
          break;
        }
      } else {
        if (iv < pv) {
          AKSValue t = da->items[idx];
          da->items[idx] = da->items[par];
          da->items[par] = t;
          idx = par;
        } else {
          int gp = (par - 1) / 2;
          while (idx > 2 && gp >= 0) {
            if (ValToInt(da->items[idx]) > ValToInt(da->items[gp])) {
              AKSValue t = da->items[idx];
              da->items[idx] = da->items[gp];
              da->items[gp] = t;
              idx = gp;
              par = (idx - 1) / 2;
              gp = (par - 1) / 2;
            } else
              break;
          }
          break;
        }
      }
    }
    ValFree(&VV);
    PUSH(HV);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MinMaxHeapMinC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MinMaxHeapMinC() expects 1 arg\n");
      return -1;
    }
    AKSValue HV = POP();
    AKSStruct *ms = ValToObj(HV);
    int mmh_n = (int)ValToInt(ms->fieldvals[0]);
    if (mmh_n == 0) {
      ValFree(&HV);
      PUSH(ValInt(0));
      *stacktopptr = stacktop;
      return 1;
    }
    AKSArray *da = ValToArr(ms->fieldvals[1]);
    AKSValue mmh_min = ValCopy(da->items[0]);
    ValFree(&HV);
    PUSH(mmh_min);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MinMaxHeapMaxC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MinMaxHeapMaxC() expects 1 arg\n");
      return -1;
    }
    AKSValue HV = POP();
    AKSStruct *ms = ValToObj(HV);
    int mmh_n = (int)ValToInt(ms->fieldvals[0]);
    AKSArray *da = ValToArr(ms->fieldvals[1]);
    AKSValue mmh_max;
    if (mmh_n == 0)
      mmh_max = ValInt(0);
    else if (mmh_n == 1)
      mmh_max = ValCopy(da->items[0]);
    else if (mmh_n == 2)
      mmh_max = ValCopy(da->items[1]);
    else
      mmh_max = ValCopy(ValToInt(da->items[1]) >= ValToInt(da->items[2])
                            ? da->items[1]
                            : da->items[2]);
    ValFree(&HV);
    PUSH(mmh_max);
    *stacktopptr = stacktop;
    return 1;
  }
  if (strcmp(name, "MinMaxHeapSizeC") == 0) {
    if (argc != 1) {
      fprintf(stderr, "Runtime error: MinMaxHeapSizeC() expects 1 arg\n");
      return -1;
    }
    AKSValue HV = POP();
    AKSStruct *ms = ValToObj(HV);
    int sz = (int)ValToInt(ms->fieldvals[0]);
    ValFree(&HV);
    PUSH(ValInt(sz));
    *stacktopptr = stacktop;
    return 1;
  }
  {
    int str_res = ExecuteStdlibStringsJson(vm, task, name, argc, &stacktop);
    if (str_res != 0) {
      *stacktopptr = stacktop;
      return str_res;
    }
  }
#undef PUSH
#undef POP
  return 0;
}
