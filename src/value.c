// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "vm.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <time.h>

extern volatile int gAksAsanActive;
void AksSanQuarantinePtr(void *ptr);
void AksSanUnquarantinePtr(void *ptr);

size_t gaslrshift = 0;

/* AKS_RELEASE_BUILD: production builds bypass all debug-allocator overhead.
 * Enable with /DAKS_RELEASE_BUILD (MSVC) or -DAKS_RELEASE_BUILD (GCC/Clang). */
#if defined(AKS_RELEASE_BUILD)
#undef AslrmAlloc
#undef AslrReAlloc
#undef AslrFree
#undef AslrStrDup
#undef AslrcAlloc

void *AslrmAlloc(size_t size) { return (malloc)(size); }
void *AslrReAlloc(void *ptr, size_t size) { return (realloc)(ptr, size); }
void  AslrFree(void *ptr) { (free)(ptr); }
char *AslrStrDup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *r = (char*)(malloc)(len + 1);
    if (r) memcpy(r, s, len + 1);
    return r;
}
void *AslrcAlloc(size_t num, size_t size) { return (calloc)(num, size); }

#else /* AKS_DEBUG_BUILD: full safety allocator below */

#define ALLOC_MAGIC 0x1A2B3C4D5E6F7A8BULL
#define FREED_MAGIC 0xDEADBEEFDEADBEEFULL

#define QUARANTINE_SIZE 2048
static void *g_quarantine[QUARANTINE_SIZE];
static int g_quarantine_head = 0;
static int g_quarantine_tail = 0;
static int g_quarantine_count = 0;

#ifdef _WIN32
#include <windows.h>
static CRITICAL_SECTION g_quarantine_cs;
static volatile LONG g_cs_init_flag = 0;
static inline void QuarantineLock(void) {
    if (g_cs_init_flag == 0) {
        if (InterlockedCompareExchange(&g_cs_init_flag, 1, 0) == 0) {
            InitializeCriticalSection(&g_quarantine_cs);
            g_cs_init_flag = 2;
        } else {
            while (g_cs_init_flag != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&g_quarantine_cs);
}
static inline void QuarantineUnlock(void) {
    LeaveCriticalSection(&g_quarantine_cs);
}
#else
#include <pthread.h>
static pthread_mutex_t g_quarantine_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void QuarantineLock(void) {
    pthread_mutex_lock(&g_quarantine_mutex);
}
static inline void QuarantineUnlock(void) {
    pthread_mutex_unlock(&g_quarantine_mutex);
}
#endif

/* Lockless per-thread xorshift64 PRNG: avoids the global rand() mutex. */
#ifdef _WIN32
static __declspec(thread) uint64_t t_xrand_state = 0;
#elif defined(__GNUC__) || defined(__clang__)
static __thread uint64_t t_xrand_state = 0;
#else
static uint64_t t_xrand_state = 0;
#endif
static inline uint64_t xrand(void) {
    if (!t_xrand_state) {
        t_xrand_state = (uint64_t)(uintptr_t)&t_xrand_state ^ (uint64_t)time(NULL);
        if (!t_xrand_state) t_xrand_state = 0xdeadbeefcafeull;
    }
    uint64_t x = t_xrand_state;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return (t_xrand_state = x);
}

void *AslrmAlloc(size_t size) {
    size_t header_size = sizeof(size_t) + sizeof(size_t) + sizeof(uint64_t);
    if (size > (size_t)-1 - (header_size + 256)) return NULL;
    size_t shift = ((xrand() & 15) + 1) * 8;
    char *raw = (char*)(malloc)(size + shift + header_size);
    if (!raw) return NULL;
    
    char *hdr = raw + shift;
    *(size_t*)hdr = shift;
    *(size_t*)(hdr + sizeof(size_t)) = size;
    *(uint64_t*)(hdr + sizeof(size_t) + sizeof(size_t)) = ALLOC_MAGIC;
    
    return hdr + header_size;
}

void *AslrReAlloc(void *ptr, size_t size) {
    if (!ptr) return AslrmAlloc(size);
    
    size_t header_size = sizeof(size_t) + sizeof(size_t) + sizeof(uint64_t);
    if (size > (size_t)-1 - (header_size + 256)) return NULL;
    size_t *shift_ptr = (size_t*)((char*)ptr - header_size);
    size_t *size_ptr = (size_t*)((char*)ptr - header_size + sizeof(size_t));
    uint64_t *magic_ptr = (uint64_t*)((char*)ptr - sizeof(uint64_t));
    
    size_t shift = *shift_ptr;
    size_t old_size = *size_ptr;
    uint64_t magic = *magic_ptr;
    
    if (magic == FREED_MAGIC) {
        fprintf(stderr, "CRITICAL ERROR: Reallocating already freed pointer %p!\n", ptr);
        fflush(stderr);
        exit(139);
    }
    if (magic != ALLOC_MAGIC) {
        fprintf(stderr, "CRITICAL ERROR: Reallocating corrupted pointer %p!\n", ptr);
        fflush(stderr);
        exit(139);
    }
    
    char *raw = (char*)ptr - header_size - shift;
    char *newraw = (char*)(realloc)(raw, size + shift + header_size);
    if (!newraw) return NULL;
    
    char *hdr = newraw + shift;
    *(size_t*)hdr = shift;
    *(size_t*)(hdr + sizeof(size_t)) = size;
    *(uint64_t*)(hdr + sizeof(size_t) + sizeof(size_t)) = ALLOC_MAGIC;
    
    return hdr + header_size;
}

void AslrFree(void *ptr) {
    if (!ptr) return;
    
    size_t header_size = sizeof(size_t) + sizeof(size_t) + sizeof(uint64_t);
    size_t *shift_ptr = (size_t*)((char*)ptr - header_size);
    size_t *size_ptr = (size_t*)((char*)ptr - header_size + sizeof(size_t));
    uint64_t *magic_ptr = (uint64_t*)((char*)ptr - sizeof(uint64_t));
    
    size_t shift = *shift_ptr;
    size_t size = *size_ptr;
    uint64_t magic = *magic_ptr;
    
    if (magic == FREED_MAGIC) {
        fprintf(stderr, "CRITICAL ERROR: Double-free or Use-After-Free detected on pointer %p!\n", ptr);
        fflush(stderr);
        exit(139);
    }
    if (magic != ALLOC_MAGIC) {
        fprintf(stderr, "CRITICAL ERROR: Invalid free or corrupted pointer %p detected!\n", ptr);
        fflush(stderr);
        exit(139);
    }
    
    // Poison memory block with 0x55 (UAF detector)
    memset(ptr, 0x55, size);
    
    // Mark as freed
    *magic_ptr = FREED_MAGIC;
    
    char *raw = (char*)ptr - header_size - shift;
    
    // Thread-safe quarantine push
    QuarantineLock();
    if (g_quarantine_count < QUARANTINE_SIZE) {
        g_quarantine[g_quarantine_tail] = raw;
        g_quarantine_tail = (g_quarantine_tail + 1) % QUARANTINE_SIZE;
        g_quarantine_count++;
    } else {
        void *old_raw = g_quarantine[g_quarantine_head];
        g_quarantine[g_quarantine_head] = raw;
        g_quarantine_head = (g_quarantine_head + 1) % QUARANTINE_SIZE;
        g_quarantine_tail = (g_quarantine_tail + 1) % QUARANTINE_SIZE;
        (free)(old_raw);
    }
    QuarantineUnlock();
}

char *AslrStrDup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *r = (char*)AslrmAlloc(len + 1);
    if (r) memcpy(r, s, len + 1);
    return r;
}

void *AslrcAlloc(size_t num, size_t size) {
    if (size != 0 && num > ((size_t)-1) / size) return NULL;
    size_t total = num * size;
    void *p = AslrmAlloc(total);
    if (p) memset(p, 0, total);
    return p;
}

#endif /* AKS_RELEASE_BUILD / AKS_DEBUG_BUILD */


volatile int gActiveStrs = 0;
volatile int gactivearrs = 0;
volatile int gactivestructs = 0;

AKSValue ValTask(VMTask *t) { return ((uint64_t)0xFFF8 << 48) | ((uintptr_t)t & 0x0000FFFFFFFFFFFFULL); }
AKSValue ValChannel(VMChannel *c) { return ((uint64_t)0xFFF9 << 48) | ((uintptr_t)c & 0x0000FFFFFFFFFFFFULL); }
AKSValue ValMutex(VMMutex *m) { return ((uint64_t)0xFFFA << 48) | ((uintptr_t)m & 0x0000FFFFFFFFFFFFULL); }
AKSValue ValSem(VMSemaphore *s) { return ((uint64_t)0xFFFB << 48) | ((uintptr_t)s & 0x0000FFFFFFFFFFFFULL); }

#define INTERN_BUCKETS 1024
#define INTERN_STRIPES 32

typedef struct StringInternEntry {
    AKSString *str;
    struct StringInternEntry *next;
} StringInternEntry;

static StringInternEntry *g_intern_buckets[INTERN_BUCKETS];

#ifdef _WIN32
static CRITICAL_SECTION g_intern_cs[INTERN_STRIPES];
static volatile LONG g_intern_init_flag = 0;
static inline void EnsureInternInit(void) {
    if (g_intern_init_flag == 0) {
        if (InterlockedCompareExchange(&g_intern_init_flag, 1, 0) == 0) {
            for (int i = 0; i < INTERN_STRIPES; i++) {
                InitializeCriticalSection(&g_intern_cs[i]);
            }
            g_intern_init_flag = 2;
        } else {
            while (g_intern_init_flag != 2) Sleep(0);
        }
    }
}
static inline void InternLock(uint32_t bucket) {
    EnsureInternInit();
    EnterCriticalSection(&g_intern_cs[bucket & (INTERN_STRIPES - 1)]);
}
static inline void InternUnlock(uint32_t bucket) {
    LeaveCriticalSection(&g_intern_cs[bucket & (INTERN_STRIPES - 1)]);
}
#else
static pthread_mutex_t g_intern_mutex[INTERN_STRIPES] = {
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER
};
static inline void InternLock(uint32_t bucket) { pthread_mutex_lock(&g_intern_mutex[bucket & (INTERN_STRIPES - 1)]); }
static inline void InternUnlock(uint32_t bucket) { pthread_mutex_unlock(&g_intern_mutex[bucket & (INTERN_STRIPES - 1)]); }
#endif

static inline uint32_t HashStr(const char *s, int len) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= 16777619u;
    }
    return h;
}

AKSValue ValStrLen(const char *s, int len) {
    if (!s) s = "";
    if (len <= 64) {
        uint32_t h = HashStr(s, len) & (INTERN_BUCKETS - 1);
        InternLock(h);
        for (StringInternEntry *e = g_intern_buckets[h]; e; e = e->next) {
            if (e->str && e->str->len == len && memcmp(e->str->data, s, len) == 0) {
                AtomicIncrement(&e->str->refcount);
                InternUnlock(h);
                return ((uint64_t)0xFFF4 << 48) | ((uintptr_t)e->str & 0x0000FFFFFFFFFFFFULL);
            }
        }
        InternUnlock(h);
    }

    AKSString *str = malloc(sizeof(AKSString));
    if (!str) return ValNull();
    str->data = malloc(len + 1);
    if (!str->data) { free(str); return ValNull(); }
    if (len > 0) memcpy(str->data, s, len);
    str->data[len] = '\0';
    str->len = len;
    str->refcount = 1;
    AtomicIncrement(&gActiveStrs);

    if (len <= 64) {
        uint32_t h = HashStr(s, len) & (INTERN_BUCKETS - 1);
        InternLock(h);
        StringInternEntry *entry = malloc(sizeof(StringInternEntry));
        if (entry) {
            entry->str = str;
            entry->next = g_intern_buckets[h];
            g_intern_buckets[h] = entry;
        }
        InternUnlock(h);
    }

    return ((uint64_t)0xFFF4 << 48) | ((uintptr_t)str & 0x0000FFFFFFFFFFFFULL);
}

void ValDumpActiveStrings(void) {
    for (int s = 0; s < INTERN_STRIPES; s++) InternLock(s);
    for (int i = 0; i < INTERN_BUCKETS; i++) {
        for (StringInternEntry *e = g_intern_buckets[i]; e; e = e->next) {
            if (e->str && e->str->refcount > 0) {
                fprintf(stderr, "[DEBUG LEAK] Leaked string: '%s' (refcount=%d)\n", e->str->data, e->str->refcount);
            }
        }
    }
    for (int s = 0; s < INTERN_STRIPES; s++) InternUnlock(s);
}

AKSValue ValStr(const char *s) {
    return ValStrLen(s, s ? (int)strlen(s) : 0);
}

#define GC_BLACK  0
#define GC_GRAY   1
#define GC_WHITE  2
#define GC_PURPLE 3
#define AKS_GC_SUSPECT_THRESHOLD 512

static AKSArray *g_gc_arr_head = NULL;
static AKSStruct *g_gc_obj_head = NULL;
static void **g_gc_roots = NULL;
static int *g_gc_root_kinds = NULL;
static int g_gc_root_count = 0;
static int g_gc_root_cap = 0;
static volatile int g_gc_collecting = 0;

#ifdef _WIN32
static CRITICAL_SECTION g_gc_cs;
static volatile LONG g_gc_cs_init = 0;
static inline void GcLock(void) {
    if (g_gc_cs_init == 0) {
        if (InterlockedCompareExchange(&g_gc_cs_init, 1, 0) == 0) {
            InitializeCriticalSection(&g_gc_cs);
            g_gc_cs_init = 2;
        } else {
            while (g_gc_cs_init != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&g_gc_cs);
}
static inline void GcUnlock(void) { LeaveCriticalSection(&g_gc_cs); }
#else
static pthread_mutex_t g_gc_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void GcLock(void) { pthread_mutex_lock(&g_gc_mutex); }
static inline void GcUnlock(void) { pthread_mutex_unlock(&g_gc_mutex); }
#endif

void AksGcRegisterContainer(void *ptr, int kind) {
    if (!ptr) return;
    GcLock();
    if (kind == 1) {
        AKSArray *a = (AKSArray *)ptr;
        if (!a->gc_tracked) {
            a->gc_tracked = 1;
            a->gc_refs = 0;
            a->gc_color = 0;
            a->gc_prev = NULL;
            a->gc_next = g_gc_arr_head;
            if (g_gc_arr_head) g_gc_arr_head->gc_prev = a;
            g_gc_arr_head = a;
        }
    } else if (kind == 2) {
        AKSStruct *o = (AKSStruct *)ptr;
        if (!o->gc_tracked) {
            o->gc_tracked = 2;
            o->gc_refs = 0;
            o->gc_color = 0;
            o->gc_prev = NULL;
            o->gc_next = g_gc_obj_head;
            if (g_gc_obj_head) g_gc_obj_head->gc_prev = o;
            g_gc_obj_head = o;
        }
    }
    GcUnlock();
}

static void GcRemoveFromRootsLocked(void *ptr) {
    for (int i = g_gc_root_count - 1; i >= 0; i--) {
        if (g_gc_roots[i] == ptr) {
            g_gc_roots[i] = g_gc_roots[g_gc_root_count - 1];
            g_gc_root_kinds[i] = g_gc_root_kinds[g_gc_root_count - 1];
            g_gc_root_count--;
        }
    }
}

void AksGcUnregisterContainer(void *ptr, int kind) {
    if (!ptr) return;
    GcLock();
    if (kind == 1) {
        AKSArray *a = (AKSArray *)ptr;
        if (a->gc_color == GC_PURPLE) GcRemoveFromRootsLocked(a);
        if (a->gc_tracked == 1) {
            AKSArray *prev = (AKSArray *)a->gc_prev;
            AKSArray *next = (AKSArray *)a->gc_next;
            if (prev) prev->gc_next = next;
            else if (g_gc_arr_head == a) g_gc_arr_head = next;
            if (next) next->gc_prev = prev;
            a->gc_tracked = 0;
            a->gc_color = GC_BLACK;
            a->gc_prev = NULL;
            a->gc_next = NULL;
        }
    } else if (kind == 2) {
        AKSStruct *o = (AKSStruct *)ptr;
        if (o->gc_color == GC_PURPLE) GcRemoveFromRootsLocked(o);
        if (o->gc_tracked == 2) {
            AKSStruct *prev = (AKSStruct *)o->gc_prev;
            AKSStruct *next = (AKSStruct *)o->gc_next;
            if (prev) prev->gc_next = next;
            else if (g_gc_obj_head == o) g_gc_obj_head = next;
            if (next) next->gc_prev = prev;
            o->gc_tracked = 0;
            o->gc_color = GC_BLACK;
            o->gc_prev = NULL;
            o->gc_next = NULL;
        }
    }
    GcUnlock();
}

void AksGcRecordSuspect(void *ptr, int kind) {
    if (!ptr) return;
    GcLock();
    if (kind == 1) {
        AKSArray *a = (AKSArray *)ptr;
        if (a->gc_tracked != 1 || a->gc_color == GC_PURPLE || a->invalidated) {
            GcUnlock();
            return;
        }
        a->gc_color = GC_PURPLE;
    } else if (kind == 2) {
        AKSStruct *o = (AKSStruct *)ptr;
        if (o->gc_tracked != 2 || o->gc_color == GC_PURPLE || o->invalidated) {
            GcUnlock();
            return;
        }
        o->gc_color = GC_PURPLE;
    } else {
        GcUnlock();
        return;
    }
    if (g_gc_root_count >= g_gc_root_cap) {
        int nc = g_gc_root_cap ? g_gc_root_cap * 2 : 256;
        void **np = (void **)realloc(g_gc_roots, (size_t)nc * sizeof(void *));
        int *nk = (int *)realloc(g_gc_root_kinds, (size_t)nc * sizeof(int));
        if (!np || !nk) {
            if (np) g_gc_roots = np;
            if (nk) g_gc_root_kinds = nk;
            GcUnlock();
            return;
        }
        g_gc_roots = np;
        g_gc_root_kinds = nk;
        g_gc_root_cap = nc;
    }
    g_gc_roots[g_gc_root_count] = ptr;
    g_gc_root_kinds[g_gc_root_count] = kind;
    g_gc_root_count++;
    GcUnlock();
}

static AKSValue ValArrInternal(int cap, int track_gc) {
    AKSArray *arr = malloc(sizeof(AKSArray));
    if (!arr) return ValNull();
    arr->items = cap > 0 ? SAFE_ALLOC(cap, sizeof(AKSValue)) : NULL;
    arr->count = 0;
    arr->capacity = cap;
    arr->refcount = 1;
    arr->invalidated = 0;
    arr->isstack = 0;
    arr->isslice = 0;
    arr->has_slices = 0;
    arr->parent = ValNull();
    arr->arena = NULL;
    arr->detached = NULL;
    arr->gc_refs = 0;
    arr->gc_color = 0;
    arr->gc_tracked = 0;
    arr->gc_prev = NULL;
    arr->gc_next = NULL;
    if (gAksAsanActive) AksSanUnquarantinePtr(arr);
    AtomicIncrement(&gactivearrs);
    if (track_gc) AksGcRegisterContainer(arr, 1);
    return ((uint64_t)0xFFF5 << 48) | ((uintptr_t)arr & 0x0000FFFFFFFFFFFFULL);
}

AKSValue ValArr(int cap) {
    return ValArrInternal(cap, 1);
}

AKSValue ValArrArena(int cap, void *arena) {
    AKSValue res = ValArrInternal(cap, 0);
    if (ValKind(res) == VALARR) ValToArr(res)->arena = arena;
    return res;
}

static AKSValue ValStructInternal(const char *typename, int track_gc) {
    AKSStruct *obj = malloc(sizeof(AKSStruct));
    if (!obj) return ValNull();
    obj->typename = strdup(typename ? typename : "struct");
    obj->fieldcount = 0;
    obj->fieldnames = NULL;
    obj->fieldvals = NULL;
    obj->refcount = 1;
    obj->invalidated = 0;
    obj->isstack = 0;
    obj->arena = NULL;
    obj->gc_refs = 0;
    obj->gc_color = 0;
    obj->gc_tracked = 0;
    obj->gc_prev = NULL;
    obj->gc_next = NULL;
    if (gAksAsanActive) AksSanUnquarantinePtr(obj);
    AtomicIncrement(&gactivestructs);
    if (track_gc) AksGcRegisterContainer(obj, 2);
    return ((uint64_t)0xFFF6 << 48) | ((uintptr_t)obj & 0x0000FFFFFFFFFFFFULL);
}

AKSValue ValStruct(const char *typename) {
    return ValStructInternal(typename, 1);
}

AKSValue ValStructArena(const char *typename, void *arena) {
    AKSValue res = ValStructInternal(typename, 0);
    if (ValKind(res) == VALSTRUCT) ValToObj(res)->arena = arena;
    return res;
}


AKSValue ValBoundmethod(AKSValue receiver, const char *name) {
    AKSBoundMethod *bm = malloc(sizeof(AKSBoundMethod));
    if (!bm) return ValNull();
    bm->refcount = 1;
    bm->receiver = malloc(sizeof(AKSValue));
    if (!bm->receiver) { free(bm); return ValNull(); }
    *bm->receiver = ValCopy(receiver);
    bm->name = name ? strdup(name) : NULL;
    return ((uint64_t)0xFFFC << 48) | ((uintptr_t)bm & 0x0000FFFFFFFFFFFFULL);
}

int gStaticSafeMode = 0;

typedef struct {
    void *ptr;
    int kind; /* 1 = arr, 2 = struct */
    int alive;
} AksWeakSlot;

static AksWeakSlot *g_weak_slots = NULL;
static int g_weak_count = 0;
static int g_weak_capacity = 0;

#ifdef _WIN32
static CRITICAL_SECTION g_weak_cs;
static volatile LONG g_weak_cs_init = 0;
static inline void WeakLock(void) {
    if (g_weak_cs_init == 0) {
        if (InterlockedCompareExchange(&g_weak_cs_init, 1, 0) == 0) {
            InitializeCriticalSection(&g_weak_cs);
            g_weak_cs_init = 2;
        } else {
            while (g_weak_cs_init != 2) Sleep(0);
        }
    }
    EnterCriticalSection(&g_weak_cs);
}
static inline void WeakUnlock(void) {
    LeaveCriticalSection(&g_weak_cs);
}
#else
static pthread_mutex_t g_weak_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void WeakLock(void) { pthread_mutex_lock(&g_weak_mutex); }
static inline void WeakUnlock(void) { pthread_mutex_unlock(&g_weak_mutex); }
#endif

void AksNotifyWeakFreed(void *ptr) {
    if (!ptr || g_weak_count == 0) return;
    WeakLock();
    for (int i = 0; i < g_weak_count; i++) {
        if (g_weak_slots[i].ptr == ptr && g_weak_slots[i].alive) {
            g_weak_slots[i].alive = 0;
            g_weak_slots[i].ptr = NULL;
        }
    }
    WeakUnlock();
}

int AksWeakNew(AKSValue target) {
    void *ptr = NULL;
    int kind = 0;
    if (ValKind(target) == VALARR) {
        ptr = (void*)ValToArr(target);
        kind = 1;
    } else if (ValKind(target) == VALSTRUCT) {
        ptr = (void*)ValToObj(target);
        kind = 2;
    } else {
        return -1;
    }
    if (!ptr) return -1;

    WeakLock();
    int slot_idx = -1;
    for (int i = 0; i < g_weak_count; i++) {
        if (!g_weak_slots[i].alive) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx < 0) {
        if (g_weak_count >= g_weak_capacity) {
            int new_cap = g_weak_capacity == 0 ? 16 : g_weak_capacity * 2;
            AksWeakSlot *new_slots = (AksWeakSlot*)realloc(g_weak_slots, new_cap * sizeof(AksWeakSlot));
            if (!new_slots) {
                WeakUnlock();
                return -1;
            }
            g_weak_slots = new_slots;
            g_weak_capacity = new_cap;
        }
        slot_idx = g_weak_count++;
    }
    g_weak_slots[slot_idx].ptr = ptr;
    g_weak_slots[slot_idx].kind = kind;
    g_weak_slots[slot_idx].alive = 1;
    WeakUnlock();
    return slot_idx;
}

int AksWeakAlive(int id) {
    if (id < 0) return 0;
    int alive = 0;
    WeakLock();
    if (id < g_weak_count && g_weak_slots[id].alive && g_weak_slots[id].ptr != NULL) {
        if (g_weak_slots[id].kind == 1) {
            AKSArray *arr = (AKSArray*)g_weak_slots[id].ptr;
            if (!arr->invalidated) alive = 1;
        } else if (g_weak_slots[id].kind == 2) {
            AKSStruct *obj = (AKSStruct*)g_weak_slots[id].ptr;
            if (!obj->invalidated) alive = 1;
        }
    }
    WeakUnlock();
    return alive;
}

AKSValue AksWeakRawUpgrade(int id) {
    if (id < 0) return ValNull();
    AKSValue res = ValNull();
    WeakLock();
    if (id < g_weak_count && g_weak_slots[id].alive && g_weak_slots[id].ptr != NULL) {
        if (g_weak_slots[id].kind == 1) {
            AKSArray *arr = (AKSArray*)g_weak_slots[id].ptr;
            if (!arr->invalidated) {
                AtomicIncrement(&arr->refcount);
                res = ((uint64_t)0xFFF5 << 48) | ((uintptr_t)arr & 0x0000FFFFFFFFFFFFULL);
            }
        } else if (g_weak_slots[id].kind == 2) {
            AKSStruct *obj = (AKSStruct*)g_weak_slots[id].ptr;
            if (!obj->invalidated) {
                AtomicIncrement(&obj->refcount);
                res = ((uint64_t)0xFFF6 << 48) | ((uintptr_t)obj & 0x0000FFFFFFFFFFFFULL);
            }
        }
    }
    WeakUnlock();
    return res;
}

void AksFreeWeakRegistry(void) {
    WeakLock();
    if (g_weak_slots) {
        free(g_weak_slots);
        g_weak_slots = NULL;
    }
    g_weak_count = 0;
    g_weak_capacity = 0;
    WeakUnlock();
}

static inline void GcTrialDecVal(AKSValue v) {
    ValType t = ValKind(v);
    if (t == VALARR || t == VALTUPLE) {
        AKSArray *ca = ValToArr(v);
        if (ca && ca->gc_tracked == 1 && ca->gc_color == GC_GRAY) ca->gc_refs--;
    } else if (t == VALSTRUCT) {
        AKSStruct *co = ValToObj(v);
        if (co && co->gc_tracked == 2 && co->gc_color == GC_GRAY) co->gc_refs--;
    } else if (t == VALBOUNDMETHOD) {
        AKSBoundMethod *bm = ValToBoundMethod(v);
        if (bm && bm->receiver && bm->refcount == 1) GcTrialDecVal(*bm->receiver);
    }
}

typedef struct {
    void **ptrs;
    int *kinds;
    int count;
    int cap;
} GcWorkList;

static void GcWorkPush(GcWorkList *wl, void *ptr, int kind) {
    if (!ptr) return;
    if (wl->count >= wl->cap) {
        int nc = wl->cap ? wl->cap * 2 : 64;
        void **np = (void **)realloc(wl->ptrs, (size_t)nc * sizeof(void *));
        int *nk = (int *)realloc(wl->kinds, (size_t)nc * sizeof(int));
        if (!np || !nk) {
            if (np) wl->ptrs = np;
            if (nk) wl->kinds = nk;
            return;
        }
        wl->ptrs = np;
        wl->kinds = nk;
        wl->cap = nc;
    }
    wl->ptrs[wl->count] = ptr;
    wl->kinds[wl->count] = kind;
    wl->count++;
}

static void GcVisitColorVal(GcWorkList *wl, AKSValue v, int target_color, int init_refs) {
    ValType t = ValKind(v);
    if (t == VALARR || t == VALTUPLE) {
        AKSArray *ca = ValToArr(v);
        if (ca && ca->gc_tracked == 1 && ca->gc_color != target_color && !ca->invalidated) {
            if (init_refs) ca->gc_refs = ca->refcount;
            ca->gc_color = target_color;
            GcWorkPush(wl, ca, 1);
        }
    } else if (t == VALSTRUCT) {
        AKSStruct *co = ValToObj(v);
        if (co && co->gc_tracked == 2 && co->gc_color != target_color && !co->invalidated) {
            if (init_refs) co->gc_refs = co->refcount;
            co->gc_color = target_color;
            GcWorkPush(wl, co, 2);
        }
    } else if (t == VALBOUNDMETHOD) {
        AKSBoundMethod *bm = ValToBoundMethod(v);
        if (bm && bm->receiver) GcVisitColorVal(wl, *bm->receiver, target_color, init_refs);
    }
}

static void GcVisitChildren(void *ptr, int kind, GcWorkList *wl, int target_color, int init_refs, int trial_dec) {
    if (kind == 1) {
        AKSArray *a = (AKSArray *)ptr;
        if (a->invalidated) return;
        if (a->isslice) {
            if (trial_dec) GcTrialDecVal(a->parent);
            else GcVisitColorVal(wl, a->parent, target_color, init_refs);
        } else {
            for (int i = 0; i < a->count; i++) {
                if (trial_dec) GcTrialDecVal(a->items[i]);
                else GcVisitColorVal(wl, a->items[i], target_color, init_refs);
            }
        }
        for (AKSDetachedBuffer *d = a->detached; d; d = d->next) {
            for (int i = 0; i < d->count; i++) {
                if (trial_dec) GcTrialDecVal(d->items[i]);
                else GcVisitColorVal(wl, d->items[i], target_color, init_refs);
            }
        }
    } else {
        AKSStruct *o = (AKSStruct *)ptr;
        if (o->invalidated) return;
        for (int i = 0; i < o->fieldcount; i++) {
            if (trial_dec) GcTrialDecVal(o->fieldvals[i]);
            else GcVisitColorVal(wl, o->fieldvals[i], target_color, init_refs);
        }
    }
}

void AksGcCollectIfReady(void) {
    if (g_gc_root_count >= AKS_GC_SUSPECT_THRESHOLD && !g_gc_collecting) {
        AksCollectCycles();
    }
}

void AksCollectCycles(void) {
    for (int pass = 0; pass < 8; pass++) {
        GcLock();
        if (g_gc_collecting || g_gc_root_count == 0) {
            GcUnlock();
            return;
        }
        g_gc_collecting = 1;

        /* Phase 1: Collect reachable subgraph from purple suspect roots only: O(suspects) */
        GcWorkList subgraph = { NULL, NULL, 0, 0 };
        for (int r = 0; r < g_gc_root_count; r++) {
            void *ptr = g_gc_roots[r];
            int kind = g_gc_root_kinds[r];
            if (kind == 1) {
                AKSArray *a = (AKSArray *)ptr;
                if (a && a->gc_tracked == 1 && a->gc_color == GC_PURPLE && !a->invalidated) {
                    a->gc_color = GC_GRAY;
                    a->gc_refs = a->refcount;
                    GcWorkPush(&subgraph, a, 1);
                }
            } else if (kind == 2) {
                AKSStruct *o = (AKSStruct *)ptr;
                if (o && o->gc_tracked == 2 && o->gc_color == GC_PURPLE && !o->invalidated) {
                    o->gc_color = GC_GRAY;
                    o->gc_refs = o->refcount;
                    GcWorkPush(&subgraph, o, 2);
                }
            }
        }
        g_gc_root_count = 0;

        for (int i = 0; i < subgraph.count; i++) {
            GcVisitChildren(subgraph.ptrs[i], subgraph.kinds[i], &subgraph, GC_GRAY, 1, 0);
        }

        if (subgraph.count == 0) {
            free(subgraph.ptrs);
            free(subgraph.kinds);
            g_gc_collecting = 0;
            GcUnlock();
            return;
        }

        /* Phase 2: Trial-decrement internal edges strictly inside gray subgraph */
        for (int i = 0; i < subgraph.count; i++) {
            GcVisitChildren(subgraph.ptrs[i], subgraph.kinds[i], NULL, 0, 0, 1);
        }

        /* Phase 3: ScanBlack all nodes still referenced externally (gc_refs > 0) */
        GcWorkList black_wl = { NULL, NULL, 0, 0 };
        for (int i = 0; i < subgraph.count; i++) {
            if (subgraph.kinds[i] == 1) {
                AKSArray *a = (AKSArray *)subgraph.ptrs[i];
                if (a->gc_refs > 0 && a->gc_color == GC_GRAY) {
                    a->gc_color = GC_BLACK;
                    GcWorkPush(&black_wl, a, 1);
                }
            } else {
                AKSStruct *o = (AKSStruct *)subgraph.ptrs[i];
                if (o->gc_refs > 0 && o->gc_color == GC_GRAY) {
                    o->gc_color = GC_BLACK;
                    GcWorkPush(&black_wl, o, 2);
                }
            }
        }
        for (int i = 0; i < black_wl.count; i++) {
            GcVisitChildren(black_wl.ptrs[i], black_wl.kinds[i], &black_wl, GC_BLACK, 0, 0);
        }
        free(black_wl.ptrs);
        free(black_wl.kinds);

        /* Phase 4: Remaining GC_GRAY nodes in subgraph are unreachable cyclic garbage (GC_WHITE) */
        GcWorkList garbage = { NULL, NULL, 0, 0 };
        for (int i = 0; i < subgraph.count; i++) {
            if (subgraph.kinds[i] == 1) {
                AKSArray *a = (AKSArray *)subgraph.ptrs[i];
                if (a->gc_color == GC_GRAY) {
                    a->gc_color = GC_WHITE;
                    GcWorkPush(&garbage, a, 1);
                }
            } else {
                AKSStruct *o = (AKSStruct *)subgraph.ptrs[i];
                if (o->gc_color == GC_GRAY) {
                    o->gc_color = GC_WHITE;
                    GcWorkPush(&garbage, o, 2);
                }
            }
        }
        free(subgraph.ptrs);
        free(subgraph.kinds);

        if (garbage.count == 0) {
            free(garbage.ptrs);
            free(garbage.kinds);
            g_gc_collecting = 0;
            GcUnlock();
            return;
        }
        for (int i = 0; i < garbage.count; i++) {
            if (garbage.kinds[i] == 1) {
                AKSArray *a = (AKSArray *)garbage.ptrs[i];
                a->refcount += 1000;
                AKSArray *prev = (AKSArray *)a->gc_prev;
                AKSArray *next = (AKSArray *)a->gc_next;
                if (prev) prev->gc_next = next;
                else if (g_gc_arr_head == a) g_gc_arr_head = next;
                if (next) next->gc_prev = prev;
                a->gc_tracked = 0;
                a->gc_color = GC_BLACK;
                a->gc_prev = NULL;
                a->gc_next = NULL;
            } else {
                AKSStruct *o = (AKSStruct *)garbage.ptrs[i];
                o->refcount += 1000;
                AKSStruct *prev = (AKSStruct *)o->gc_prev;
                AKSStruct *next = (AKSStruct *)o->gc_next;
                if (prev) prev->gc_next = next;
                else if (g_gc_obj_head == o) g_gc_obj_head = next;
                if (next) next->gc_prev = prev;
                o->gc_tracked = 0;
                o->gc_color = GC_BLACK;
                o->gc_prev = NULL;
                o->gc_next = NULL;
            }
        }
        g_gc_collecting = 0;
        GcUnlock();

        for (int i = 0; i < garbage.count; i++) {
            AksNotifyWeakFreed(garbage.ptrs[i]);
            if (garbage.kinds[i] == 1) {
                AKSArray *a = (AKSArray *)garbage.ptrs[i];
                if (!a->invalidated) {
                    if (a->isslice) {
                        AKSValue parent = a->parent;
                        a->parent = ValNull();
                        a->isslice = 0;
                        a->items = NULL;
                        a->count = 0;
                        ValFree(&parent);
                    } else {
                        AKSValue *items = a->items;
                        int cnt = a->count;
                        int isstk = a->isstack;
                        a->items = NULL;
                        a->count = 0;
                        for (int j = 0; j < cnt; j++) ValFree(&items[j]);
                        if (isstk != 1 && items) free(items);
                    }
                    AKSDetachedBuffer *d = a->detached;
                    a->detached = NULL;
                    while (d) {
                        AKSDetachedBuffer *nd = d->next;
                        for (int j = 0; j < d->count; j++) ValFree(&d->items[j]);
                        free(d->items);
                        free(d);
                        d = nd;
                    }
                }
                if (!a->isstack) {
                    if (gAksAsanActive) AksSanQuarantinePtr(a);
                    free(a);
                }
                AtomicDecrement(&gactivearrs);
            } else {
                AKSStruct *o = (AKSStruct *)garbage.ptrs[i];
                if (!o->invalidated) {
                    int fc = o->fieldcount;
                    char **fnames = o->fieldnames;
                    AKSValue *fvals = o->fieldvals;
                    int isstk = o->isstack;
                    o->fieldcount = 0;
                    o->fieldnames = NULL;
                    o->fieldvals = NULL;
                    for (int j = 0; j < fc; j++) {
                        if (fnames && isstk != 1) free(fnames[j]);
                        ValFree(&fvals[j]);
                    }
                    if (fnames) free(fnames);
                    if (fvals) free(fvals);
                    if (!isstk && o->typename) {
                        free(o->typename);
                        o->typename = NULL;
                    }
                }
                if (!o->isstack) {
                    if (gAksAsanActive) AksSanQuarantinePtr(o);
                    free(o);
                }
                AtomicDecrement(&gactivestructs);
            }
        }
        free(garbage.ptrs);
        free(garbage.kinds);
        GcLock();
        g_gc_collecting = 0;
        if (g_gc_root_count == 0 && !g_gc_arr_head && !g_gc_obj_head) {
            free(g_gc_roots);
            free(g_gc_root_kinds);
            g_gc_roots = NULL;
            g_gc_root_kinds = NULL;
            g_gc_root_cap = 0;
        }
        GcUnlock();
    }
}

void ValFreeFunc(AKSValue *v) {
    if (!v) return;
    ValType t = ValKind(*v);
    switch (t) {
        case VALSTR: {
            AKSString *str = ValToStrPtr(*v);
            if (str) {
                int should_free = 0;
                if (str->len <= 64 && str->data) {
                    uint32_t h = HashStr(str->data, str->len) & (INTERN_BUCKETS - 1);
                    InternLock(h);
                    if (AtomicDecrement(&str->refcount) <= 0) {
                        StringInternEntry **curr = &g_intern_buckets[h];
                        while (*curr) {
                            if ((*curr)->str == str) {
                                StringInternEntry *to_free = *curr;
                                *curr = (*curr)->next;
                                free(to_free);
                                break;
                            }
                            curr = &(*curr)->next;
                        }
                        should_free = 1;
                    }
                    InternUnlock(h);
                } else {
                    if (AtomicDecrement(&str->refcount) <= 0) {
                        should_free = 1;
                    }
                }
                if (should_free) {
                    if (gAksAsanActive) AksSanQuarantinePtr(str);
                    if (str->data) free(str->data);
                    free(str);
                    AtomicDecrement(&gActiveStrs);
                }
            }
            break;
        }
        case VALTUPLE:
        case VALARR: {
            AKSArray *arr = ValToArr(*v);
            if (arr) {
                if (AtomicDecrement(&arr->refcount) <= 0) {
                    AksGcUnregisterContainer(arr, 1);
                    AksNotifyWeakFreed(arr);
                    if (arr->invalidated) {
                        // Arena-freed: items already freed in arena_free.
                        // Just free the header and update the counter.
                        if (!arr->isstack) {
                            if (gAksAsanActive) AksSanQuarantinePtr(arr);
                            free(arr);
                        }
                        AtomicDecrement(&gactivearrs);
                    } else {
                        if (arr->isslice) {
                            ValFree(&arr->parent);
                        } else {
                            for (int i = 0; i < arr->count; i++) ValFree(&arr->items[i]);
                            if (arr->isstack != 1 && arr->items) free(arr->items);
                        }
                        AKSDetachedBuffer *cur_detached = arr->detached;
                        while (cur_detached) {
                            AKSDetachedBuffer *next_detached = cur_detached->next;
                            for (int i = 0; i < cur_detached->count; i++) ValFree(&cur_detached->items[i]);
                            free(cur_detached->items);
                            free(cur_detached);
                            cur_detached = next_detached;
                        }
                        if (!arr->isstack) {
                            if (gAksAsanActive) AksSanQuarantinePtr(arr);
                            free(arr);
                        }
                        AtomicDecrement(&gactivearrs);
                    }
                } else if (arr->gc_tracked == 1) {
                    AksGcRecordSuspect(arr, 1);
                }
            }
            break;
        }
        case VALSTRUCT: {
            AKSStruct *obj = ValToObj(*v);
            if (obj) {
                if (AtomicDecrement(&obj->refcount) <= 0) {
                    AksGcUnregisterContainer(obj, 2);
                    AksNotifyWeakFreed(obj);
                    if (obj->invalidated) {
                        // Arena-freed: items and typename already freed in arena_free.
                        // Just free the header and update the counter.
                        if (!obj->isstack) free(obj);
                        AtomicDecrement(&gactivestructs);
                    } else {
                        if (obj->typename && strcmp(obj->typename, "SecureString") == 0) {
                            for (int i = 0; i < obj->fieldcount; i++) {
                                if (obj->fieldnames && strcmp(obj->fieldnames[i], "data") == 0) {
                                    AKSValue val = obj->fieldvals[i];
                                    if (ValKind(val) == VALSTR && ValToStrPtr(val)->data) {
                                        memset(ValToStrPtr(val)->data, 0, ValToStrPtr(val)->len);
                                    }
                                }
                            }
                        }
                        for (int i = 0; i < obj->fieldcount; i++) {
                            if (obj->fieldnames && obj->isstack != 1) free(obj->fieldnames[i]);
                            ValFree(&obj->fieldvals[i]);
                        }
                        if (obj->fieldnames) free(obj->fieldnames);
                        if (obj->fieldvals) free(obj->fieldvals);
                        if (!obj->isstack && obj->typename) free(obj->typename);
                        if (!obj->isstack) {
                            if (gAksAsanActive) AksSanQuarantinePtr(obj);
                            free(obj);
                        }
                        AtomicDecrement(&gactivestructs);
                    }
                } else if (obj->gc_tracked == 2) {
                    AksGcRecordSuspect(obj, 2);
                }
            }
            break;
        }
        case VALTASK: {
            VMTask *task = ValToTask(*v);
            if (task) {
                if (AtomicDecrement(&task->refcount) <= 0) {
                    TaskFree(task);
                }
            }
            break;
        }
        case VALCHANNEL: {
            VMChannel *chan = ValToChan(*v);
            if (chan && AtomicDecrement(&chan->refcount) <= 0) {
                ChanFree(chan);
            }
            break;
        }
        case VALMUTEX: {
            VMMutex *mutex = ValToMutex(*v);
            if (mutex && AtomicDecrement(&mutex->refcount) <= 0) {
                MutexFree(mutex);
            }
            break;
        }
        case VALSEM: {
            VMSemaphore *sem = ValToSem(*v);
            if (sem && AtomicDecrement(&sem->refcount) <= 0) {
                SemFree(sem);
            }
            break;
        }
        case VALBOUNDMETHOD: {
            AKSBoundMethod *bm = ValToBoundMethod(*v);
            if (bm) {
                if (AtomicDecrement(&bm->refcount) <= 0) {
                    if (bm->receiver) {
                        ValFree(bm->receiver);
                        free(bm->receiver);
                    }
                    if (bm->name) free(bm->name);
                    free(bm);
                }
            }
            break;
        }
        case VALARENA: {
            AKSArena *arena = ValToArena(*v);
            if (arena) {
                if (AtomicDecrement(&arena->refcount) <= 0) {
                    if (!arena->invalidated) {
                        for (int i = 0; i < arena->count; i++) {
                            void *ptr = arena->allocations[i];
                            int type = arena->alloc_types[i];
                            if (type == 1) {
                                AKSArray *arr = (AKSArray*)ptr;
                                if (!arr->invalidated) {
                                    for (int j = 0; j < arr->count; j++) ValFree(&arr->items[j]);
                                    free(arr->items);
                                    if (!arr->isstack) free(arr);
                                    AtomicDecrement(&gactivearrs);
                                }
                            } else if (type == 2) {
                                AKSStruct *obj = (AKSStruct*)ptr;
                                if (!obj->invalidated) {
                                    for (int j = 0; j < obj->fieldcount; j++) {
                                        if (obj->fieldnames) free(obj->fieldnames[j]);
                                        ValFree(&obj->fieldvals[j]);
                                    }
                                    free(obj->fieldnames);
                                    free(obj->fieldvals);
                                    free(obj->typename);
                                    if (!obj->isstack) free(obj);
                                    AtomicDecrement(&gactivestructs);
                                }
                            }
                        }
                        free(arena->allocations);
                        free(arena->alloc_types);
                        arena->invalidated = 1;
                    }
                    free(arena);
                }
            }
            break;
        }
        default: break;
    }
    *v = ValNull();
}

AKSValue ValCopySlow(AKSValue v) {
    switch (ValKind(v)) {
        case VALSTR:
            AtomicIncrement(&ValToStrPtr(v)->refcount);
            return v;
        case VALARR:
        case VALTUPLE:
            AtomicIncrement(&ValToArr(v)->refcount);
            return v;
        case VALSTRUCT:
            AtomicIncrement(&ValToObj(v)->refcount);
            return v;
        case VALTASK:
            AtomicIncrement(&ValToTask(v)->refcount);
            return v;
        case VALCHANNEL:
            AtomicIncrement(&ValToChan(v)->refcount);
            return v;
        case VALMUTEX:
            AtomicIncrement(&ValToMutex(v)->refcount);
            return v;
        case VALSEM:
            AtomicIncrement(&ValToSem(v)->refcount);
            return v;
        case VALARENA:
            AtomicIncrement(&ValToArena(v)->refcount);
            return v;
        case VALBOUNDMETHOD:
            AtomicIncrement(&ValToBoundMethod(v)->refcount);
            return v;
        default:
            return v;
    }
}

AKSValue ValDeepClone(AKSValue v) {
    if (ValIsPrimitive(v)) return v;
    switch (ValKind(v)) {
        case VALSTR: {
            AKSString *s = ValToStrPtr(v);
            if (!s || !s->data) return ValNull();
            return ValStrLen(s->data, s->len);
        }
        case VALARR: {
            AKSArray *arr = ValToArr(v);
            if (!arr) return ValNull();
            AKSValue clone_val = ValArr(arr->count);
            AKSArray *dst = ValToArr(clone_val);
            dst->count = arr->count;
            for (int i = 0; i < arr->count; i++) {
                dst->items[i] = ValDeepClone(arr->items[i]);
            }
            return clone_val;
        }
        case VALTUPLE: {
            AKSArray *arr = ValToArr(v);
            if (!arr) return ValNull();
            AKSValue clone_val = ValTuple(arr->count);
            AKSArray *dst = ValToArr(clone_val);
            dst->count = arr->count;
            for (int i = 0; i < arr->count; i++) {
                dst->items[i] = ValDeepClone(arr->items[i]);
            }
            return clone_val;
        }
        case VALSTRUCT: {
            AKSStruct *st = ValToObj(v);
            if (!st) return ValNull();
            AKSValue clone_val = ValStruct(st->typename ? st->typename : "");
            AKSStruct *dst = ValToObj(clone_val);
            dst->fieldcount = st->fieldcount;
            if (st->fieldcount > 0) {
                dst->fieldnames = malloc(st->fieldcount * sizeof(char *));
                dst->fieldvals = malloc(st->fieldcount * sizeof(AKSValue));
                for (int i = 0; i < st->fieldcount; i++) {
                    dst->fieldnames[i] = strdup(st->fieldnames[i]);
                    dst->fieldvals[i] = ValDeepClone(st->fieldvals[i]);
                }
            } else {
                dst->fieldnames = NULL;
                dst->fieldvals = NULL;
            }
            return clone_val;
        }
        default:
            return ValCopy(v);
    }
}

AKSValue ValAdd(AKSValue a, AKSValue b) {
    ValType ta = ValKind(a);
    ValType tb = ValKind(b);
    if (ta == VALSTR && tb == VALSTR) {
        AKSString *sa = ValToStrPtr(a);
        AKSString *sb = ValToStrPtr(b);
        int len = sa->len + sb->len;
        char stackbuf[512];
        char *buf = (len < 512) ? stackbuf : malloc(len + 1);
        if (!buf) return ValNull();
        memcpy(buf, sa->data, sa->len);
        memcpy(buf + sa->len, sb->data, sb->len);
        buf[len] = 0;
        AKSValue r = ValStrLen(buf, len);
        if (buf != stackbuf) free(buf);
        return r;
    }
    if (ta == VALSTR || tb == VALSTR) {
        AKSValue as = (ta == VALSTR) ? ValCopy(a) : ValToStr(a);
        AKSValue bs = (tb == VALSTR) ? ValCopy(b) : ValToStr(b);
        int len = ValToStrPtr(as)->len + ValToStrPtr(bs)->len;
        char stackbuf[512];
        char *buf = (len < 512) ? stackbuf : malloc(len + 1);
        if (!buf) {
            ValFree(&as);
            ValFree(&bs);
            return ValNull();
        }
        memcpy(buf, ValToStrPtr(as)->data, ValToStrPtr(as)->len);
        memcpy(buf + ValToStrPtr(as)->len, ValToStrPtr(bs)->data, ValToStrPtr(bs)->len);
        buf[len] = 0;
        AKSValue r = ValStrLen(buf, len);
        if (buf != stackbuf) free(buf);
        ValFree(&as);
        ValFree(&bs);
        return r;
    }
    if (ta == VALINT && tb == VALINT) {
        return ValAddIntInt(a, b);
    }
    if (ta == VALFLOAT && tb == VALFLOAT) {
        return ValAddFloatFloat(a, b);
    }
    if (ta == VALFLOAT || tb == VALFLOAT || ta == VALINT || tb == VALINT) {
        double fa = ta == VALFLOAT ? ValToFloat(a) : (double)ValToIntUnchecked(a);
        double fb = tb == VALFLOAT ? ValToFloat(b) : (double)ValToIntUnchecked(b);
        return ValFloat(fa + fb);
    }
    return ValNull();
}

AKSValue ValSub(AKSValue a, AKSValue b) {
    ValType ta = ValKind(a);
    ValType tb = ValKind(b);
    if (ta == VALINT && tb == VALINT) {
        return ValSubIntInt(a, b);
    }
    if (ta == VALFLOAT && tb == VALFLOAT) {
        return ValSubFloatFloat(a, b);
    }
    double fa = ta == VALFLOAT ? ValToFloat(a) : (double)ValToIntUnchecked(a);
    double fb = tb == VALFLOAT ? ValToFloat(b) : (double)ValToIntUnchecked(b);
    return ValFloat(fa - fb);
}

AKSValue ValMul(AKSValue a, AKSValue b) {
    ValType ta = ValKind(a);
    ValType tb = ValKind(b);
    if (ta == VALARR && tb == VALINT) {
        AKSArray *base = ValToArr(a);
        int count = (int)ValToIntUnchecked(b);
        if (count <= 0) return ValArr(0);
        int total = base->count * count;
        AKSValue res = ValArr(total);
        for (int i = 0; i < count; i++) {
            for (int j = 0; j < base->count; j++) {
                ValToArr(res)->items[ValToArr(res)->count++] = ValCopy(base->items[j]);
            }
        }
        return res;
    }
    if (ta == VALINT && tb == VALARR) {
        return ValMul(b, a);
    }
    if (ta == VALINT && tb == VALINT) {
        return ValMulIntInt(a, b);
    }
    if (ta == VALFLOAT && tb == VALFLOAT) {
        return ValMulFloatFloat(a, b);
    }
    double fa = ta == VALFLOAT ? ValToFloat(a) : (double)ValToIntUnchecked(a);
    double fb = tb == VALFLOAT ? ValToFloat(b) : (double)ValToIntUnchecked(b);
    return ValFloat(fa * fb);
}

AKSValue ValDiv(AKSValue a, AKSValue b) {
    ValType ta = ValKind(a);
    ValType tb = ValKind(b);
    if (ta == VALINT && tb == VALINT) {
        return ValDivIntInt(a, b);
    }
    if (ta == VALFLOAT && tb == VALFLOAT) {
        double fb = ValToFloat(b);
        if (fb == 0.0) {
            fprintf(stderr, "Runtime error: division by zero\n");
            return ValNull();
        }
        return ValDivFloatFloat(a, b);
    }
    double fa = ta == VALFLOAT ? ValToFloat(a) : (double)ValToIntUnchecked(a);
    double fb = tb == VALFLOAT ? ValToFloat(b) : (double)ValToIntUnchecked(b);
    if (fb == 0.0) {
        fprintf(stderr, "Runtime error: division by zero\n");
        return ValNull();
    }
    return ValFloat(fa / fb);
}

AKSValue ValMod(AKSValue a, AKSValue b) {
    ValType ta = ValKind(a);
    ValType tb = ValKind(b);
    if (ta == VALINT && tb == VALINT) {
        return ValModIntInt(a, b);
    }
    double fa = ta == VALFLOAT ? ValToFloat(a) : (double)ValToIntUnchecked(a);
    double fb = tb == VALFLOAT ? ValToFloat(b) : (double)ValToIntUnchecked(b);
    if (fb == 0.0) {
        fprintf(stderr, "Runtime error: modulo by zero\n");
        return ValNull();
    }
    return ValFloat(fmod(fa, fb));
}

AKSValue ValNeg(AKSValue a) {
    ValType ta = ValKind(a);
    if (ta == VALINT) return ValInt(-ValToInt(a));
    if (ta == VALFLOAT) return ValFloat(-ValToFloat(a));
    return ValNull();
}

#define CMP(name,op) \
AKSValue name(AKSValue a, AKSValue b) { \
    if (ValIsInt(a) & ValIsInt(b)) return ValBool(ValToInt(a) op ValToInt(b)); \
    ValType ta = ValKind(a); \
    ValType tb = ValKind(b); \
    if ((ta == VALINT || ta == VALFLOAT) && (tb == VALINT || tb == VALFLOAT)) { \
        double fa = ta == VALFLOAT ? ValToFloat(a) : (double)ValToInt(a); \
        double fb = tb == VALFLOAT ? ValToFloat(b) : (double)ValToInt(b); \
        return ValBool(fa op fb); \
    } \
    if (ta == VALSTR && tb == VALSTR) { \
        AKSString *sa = ValToStrPtr(a); \
        AKSString *sb = ValToStrPtr(b); \
        if (sa == sb) return ValBool(0 op 0); \
        return ValBool(strcmp(sa->data ? sa->data : "", sb->data ? sb->data : "") op 0); \
    } \
    return ValBool(0); \
}

CMP(ValLt,  <)
CMP(ValGt,  >)
CMP(ValLte, <=)
CMP(ValGte, >=)

AKSValue ValEq(AKSValue a, AKSValue b) {
    if (a == b) return ValBool(1);
    if ((ValIsInt(a) | ValIsBool(a) | ValIsNull(a)) && (ValIsInt(b) | ValIsBool(b) | ValIsNull(b))) {
        return ValBool(0);
    }
    ValType ta = ValKind(a);
    ValType tb = ValKind(b);
    if ((ta == VALINT && tb == VALFLOAT) || (ta == VALFLOAT && tb == VALINT)) {
        double fa = (ta == VALFLOAT) ? ValToFloat(a) : (double)ValToInt(a);
        double fb = (tb == VALFLOAT) ? ValToFloat(b) : (double)ValToInt(b);
        return ValBool(fa == fb);
    }
    if (ta != tb) return ValBool(0);
    switch (ta) {
        case VALINT:
        case VALBOOL:
        case VALNULL:   return ValBool(0);
        case VALFLOAT:  return ValBool(ValToFloat(a) == ValToFloat(b));
        case VALSTR: {
            AKSString *sa = ValToStrPtr(a);
            AKSString *sb = ValToStrPtr(b);
            if (sa == sb) return ValBool(1);
            if (sa->len != sb->len) return ValBool(0);
            return ValBool(memcmp(sa->data, sb->data, sa->len) == 0);
        }
        case VALSTRUCT: {
            AKSStruct *sa = ValToObj(a);
            AKSStruct *sb = ValToObj(b);
            if (sa == sb) return ValBool(1);
            if (strcmp(sa->typename, sb->typename) != 0) return ValBool(0);
            if (sa->fieldcount != sb->fieldcount) return ValBool(0);
            for (int i = 0; i < sa->fieldcount; i++) {
                int found = -1;
                for (int j = 0; j < sb->fieldcount; j++) {
                    if (strcmp(sa->fieldnames[i], sb->fieldnames[j]) == 0) {
                        found = j;
                        break;
                    }
                }
                if (found < 0) return ValBool(0);
                AKSValue eq = ValEq(sa->fieldvals[i], sb->fieldvals[found]);
                if (!ValToBool(eq)) return ValBool(0);
            }
            return ValBool(1);
        }
        default:        return ValBool(0);
    }
}

AKSValue ValNeq(AKSValue a, AKSValue b) {
    return ValBool(!ValToBool(ValEq(a, b)));
}

AKSValue ValAnd(AKSValue a, AKSValue b) { return ValBool(ValIsTruthy(a) && ValIsTruthy(b)); }
AKSValue ValOr (AKSValue a, AKSValue b) { return ValBool(ValIsTruthy(a) || ValIsTruthy(b)); }
AKSValue ValNot(AKSValue a)             { return ValBool(!ValIsTruthy(a)); }

AKSValue ValToStr(AKSValue a) {
    char buf[64];
    switch (ValKind(a)) {
        case VALINT:    snprintf(buf, sizeof(buf), "%lld", (long long)ValToInt(a)); return ValStr(buf);
        case VALFLOAT:  snprintf(buf, sizeof(buf), "%g", ValToFloat(a)); return ValStr(buf);
        case VALBOOL:   return ValStr(ValToBool(a) ? "true" : "false");
        case VALNULL:   return ValStr("null");
        case VALSTR:    return ValCopy(a);
        case VALFN:     return ValStr("[function]");
        case VALTUPLE: {
            /* Dynamic builder to avoid fixed 4 KB buffer overflow */
            size_t bufsz = 64;
            char *buf = malloc(bufsz);
            if (!buf) return ValStr("()");
            size_t buflen = 0;
            buf[buflen++] = '(';
            for (int i = 0; i < ValToArr(a)->count; i++) {
                if (i > 0) {
                    while (buflen + 2 + 1 > bufsz) { bufsz *= 2; char *nb = realloc(buf, bufsz); if (nb) buf = nb; }
                    buf[buflen++] = ',';
                    buf[buflen++] = ' ';
                }
                AKSValue str_elem = ValToStr(ValToArr(a)->items[i]);
                AKSString *sp = ValToStrPtr(str_elem);
                size_t elen = (size_t)(sp ? sp->len : 0);
                while (buflen + elen + 4 > bufsz) { bufsz *= 2; char *nb = realloc(buf, bufsz); if (nb) buf = nb; }
                if (sp && sp->data) { memcpy(buf + buflen, sp->data, elen); buflen += elen; }
                ValFree(&str_elem);
            }
            if (ValToArr(a)->count == 1) {
                while (buflen + 2 > bufsz) { bufsz *= 2; char *nb = realloc(buf, bufsz); if (nb) buf = nb; }
                buf[buflen++] = ',';
            }
            while (buflen + 2 > bufsz) { bufsz *= 2; char *nb = realloc(buf, bufsz); if (nb) buf = nb; }
            buf[buflen++] = ')';
            buf[buflen] = '\0';
            AKSValue res = ValStrLen(buf, (int)buflen);
            free(buf);
            return res;
        }
        default:        return ValStr("[object]");
    }
}

void ValPrint(AKSValue v) {
    switch (ValKind(v)) {
        case VALINT:    printf("%lld", (long long)ValToInt(v)); break;
        case VALFLOAT:  printf("%g", ValToFloat(v)); break;
        case VALBOOL:   printf("%s", ValToBool(v) ? "true" : "false"); break;
        case VALNULL:   printf("null"); break;
        case VALSTR:    printf("%s", ValToStrPtr(v)->data); break;
        case VALFN:     printf("<function>"); break;
        case VALTASK:   printf("<task>"); break;
        case VALCHANNEL: printf("<channel>"); break;
        case VALMUTEX:  printf("<mutex>"); break;
        case VALSEM:    printf("<semaphore>"); break;
        case VALARR: {
            printf("[");
            for (int i = 0; i < ValToArr(v)->count; i++) {
                if (i) printf(", ");
                ValPrint(ValToArr(v)->items[i]);
            }
            printf("]");
            break;
        }
        case VALTUPLE: {
            printf("(");
            for (int i = 0; i < ValToArr(v)->count; i++) {
                if (i) printf(", ");
                ValPrint(ValToArr(v)->items[i]);
            }
            if (ValToArr(v)->count == 1) printf(",");
            printf(")");
            break;
        }
        default: printf("[object]"); break;
    }
}

void ValPrintln(AKSValue v) { ValPrint(v); printf("\n"); fflush(stdout); }

const char *ValTypeName(ValType t) {
    switch(t){
        case VALINT: return "int"; case VALFLOAT: return "float";
        case VALSTR: return "string"; case VALBOOL: return "bool";
        case VALNULL: return "null"; case VALARR: return "array";
        case VALSTRUCT: return "struct"; case VALFN: return "fn";
        case VALTASK: return "task"; case VALCHANNEL: return "channel";
        case VALMUTEX: return "mutex"; case VALSEM: return "semaphore";
        case VALARENA: return "arena";
        case VALTUPLE: return "tuple";
        default: return "?";
    }
}

AKSValue ValTypeof(AKSValue v) {
    if (ValKind(v) == VALSTRUCT) {
        const char *tname = ValToObj(v)->typename;
        const char *sep = strstr(tname, "::");
        if (!sep) sep = strchr(tname, '.');
        if (sep) {
            size_t len = sep - tname;
            char *buf = malloc(len + 1);
            memcpy(buf, tname, len);
            buf[len] = '\0';
            AKSValue res = ValStr(buf);
            free(buf);
            return res;
        }
        return ValStr(tname);
    }
    return ValStr(ValTypeName(ValKind(v)));
}

AKSValue ValCastInt(AKSValue val, int *ok) {
    if (ok) *ok = 1;
    if (ValKind(val) == VALINT) return ValCopy(val);
    if (ValKind(val) == VALFLOAT) return ValInt((int64_t)ValToFloat(val));
    if (ValKind(val) == VALBOOL) return ValInt(ValToBool(val) ? 1 : 0);
    if (ValKind(val) == VALNULL) return ValInt(0);
    if (ValKind(val) == VALSTR) {
        const char *s = ValToStrPtr(val)->data;
        if (!s || !*s) { if (ok) *ok = 0; return ValInt(0); }
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        const char *p = s;
        if (*p == '-' || *p == '+') p++;
        if (*p < '0' || *p > '9') { if (ok) *ok = 0; return ValInt(0); }
        char *endptr;
        int64_t res = strtoll(s, &endptr, 10);
        return ValInt(res);
    }
    return ValInt(ValToInt(val));
}

AKSValue ValCastFloat(AKSValue val, int *ok) {
    if (ok) *ok = 1;
    if (ValKind(val) == VALFLOAT) return ValCopy(val);
    if (ValKind(val) == VALINT) return ValFloat((double)ValToInt(val));
    if (ValKind(val) == VALBOOL) return ValFloat(ValToBool(val) ? 1.0 : 0.0);
    if (ValKind(val) == VALNULL) return ValFloat(0.0);
    if (ValKind(val) == VALSTR) {
        const char *s = ValToStrPtr(val)->data;
        if (!s || !*s) { if (ok) *ok = 0; return ValFloat(0.0); }
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        char *endptr;
        double res = strtod(s, &endptr);
        if (endptr == s) { if (ok) *ok = 0; return ValFloat(0.0); }
        return ValFloat(res);
    }
    return ValFloat(ValToFloat(val));
}

AKSValue ValCastBool(AKSValue val, int *ok) {
    if (ok) *ok = 1;
    if (ValKind(val) == VALBOOL) return ValCopy(val);
    if (ValKind(val) == VALINT) return ValBool(ValToInt(val) != 0);
    if (ValKind(val) == VALFLOAT) return ValBool(ValToFloat(val) != 0.0);
    if (ValKind(val) == VALNULL) return ValBool(0);
    if (ValKind(val) == VALSTR) {
        const char *s = ValToStrPtr(val)->data;
        if (!s || !*s) { if (ok) *ok = 0; return ValBool(0); }
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
        if (strcmp(s, "1") == 0 || strcmp(s, "true") == 0 || strcmp(s, "TRUE") == 0) return ValBool(1);
        if (strcmp(s, "0") == 0 || strcmp(s, "false") == 0 || strcmp(s, "FALSE") == 0) return ValBool(0);
        if (ok) *ok = 0;
        return ValBool(0);
    }
    return ValBool(ValToBool(val));
}

AKSValue ValCastStr(AKSValue val) {
    return ValToStr(val);
}

static inline void *StackAlloc(VMTask *task, size_t size) {
    if (!task || !task->stackarena) return NULL;
    size = (size + 7) & ~7;
    int limit = task->stackarena_size > 0 ? (int)task->stackarena_size : 65536;
    if (task->stackarenatop + (int)size > limit) {
        return NULL;
    }
    void *ptr = task->stackarena + task->stackarenatop;
    task->stackarenatop += (int)size;
    return ptr;
}

AKSValue ValArrStack(VMTask *task, int cap) {
    if (!task || !task->stackarena) return ValArr(cap);
    size_t hdr_sz = (sizeof(AKSArray) + 7) & ~7;
    size_t items_sz = cap > 0 ? ((cap * sizeof(AKSValue) + 7) & ~7) : 0;
    int limit = task->stackarena_size > 0 ? (int)task->stackarena_size : 65536;
    if (task->stackarenatop + (int)(hdr_sz + items_sz) > limit) {
        return ValArr(cap);
    }
    AKSArray *arr = (AKSArray*)StackAlloc(task, sizeof(AKSArray));
    if (!arr) return ValArr(cap);
    arr->items = cap > 0 ? (AKSValue*)StackAlloc(task, cap * sizeof(AKSValue)) : NULL;
    arr->count = 0;
    arr->capacity = cap;
    arr->refcount = 1;
    arr->invalidated = 0;
    arr->isstack = 1;
    arr->isslice = 0;
    arr->has_slices = 0;
    arr->parent = ValNull();
    arr->arena = NULL;
    arr->detached = NULL;
    arr->gc_refs = 0;
    arr->gc_color = 0;
    arr->gc_tracked = 0;
    arr->gc_prev = NULL;
    arr->gc_next = NULL;
    if (gAksAsanActive) AksSanUnquarantinePtr(arr);
    AtomicIncrement(&gactivearrs);
    return ((uint64_t)0xFFF5 << 48) | ((uintptr_t)arr & 0x0000FFFFFFFFFFFFULL);
}

AKSValue ValTuple(int cap) {
    AKSValue arr = ValArr(cap);
    return (arr & 0x0000FFFFFFFFFFFFULL) | ((uint64_t)0xFFFE << 48);
}

AKSValue ValTupleStack(VMTask *task, int cap) {
    AKSValue arr = ValArrStack(task, cap);
    return (arr & 0x0000FFFFFFFFFFFFULL) | ((uint64_t)0xFFFE << 48);
}

AKSValue ValStructStack(VMTask *task, const char *typename) {
    if (!task || !task->stackarena) return ValStruct(typename);
    AKSStruct *obj = (AKSStruct*)StackAlloc(task, sizeof(AKSStruct));
    if (!obj) return ValStruct(typename);
    obj->typename = (char*)typename;
    obj->fieldcount = 0;
    obj->fieldnames = NULL;
    obj->fieldvals = NULL;
    obj->refcount = 1;
    obj->invalidated = 0;
    obj->isstack = 1;
    obj->arena = NULL;
    obj->gc_refs = 0;
    obj->gc_color = 0;
    obj->gc_tracked = 0;
    obj->gc_prev = NULL;
    obj->gc_next = NULL;
    if (gAksAsanActive) AksSanUnquarantinePtr(obj);
    AtomicIncrement(&gactivestructs);
    return ((uint64_t)0xFFF6 << 48) | ((uintptr_t)obj & 0x0000FFFFFFFFFFFFULL);
}

