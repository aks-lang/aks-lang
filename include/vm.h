// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef VMH
#define VMH

#include "value.h"
#include "compiler.h"
#include "aks_plat.h"

#if defined(__linux__) && !defined(AKS_DISABLE_IO_URING)
#if defined(__has_include)
#if __has_include(<liburing.h>)
#define AKS_USE_IO_URING 1
#include <liburing.h>
#endif
#endif
#endif

#define MAXSTACK 65536
#define MAXFRAMES 2048
#define MAXGLOBALS 8192
#define MAXFNS 65536

typedef struct {
    uint8_t op;
    int ipoffset;
    int32_t jumpoffset;
    int guardoutcome;
    int64_t pushival;
    double pushfval;
    uint16_t slot;
} TraceStep;


typedef struct {
    FnProto *fn;
    uint8_t *ip;
    int slotsbase;
    int argc;
    uint32_t saved_cap_mask;
    uint8_t saved_cap_enforced;
    uint8_t cap_scoped;
} CallFrame;

typedef struct {
    char *name;
    AKSValue val;
} GlobalVar;

typedef struct FlameNode {
    char name[128];
    uint64_t samples;
    uint64_t self_samples;
    int parent_idx;
    int depth;
} FlameNode;

static inline int VMAtomicLoadInt(const int *p) {
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#else
    int v = *(const volatile int *)p;
    MemoryBarrier();
    return v;
#endif
}
static inline void VMAtomicStoreInt(int *p, int val) {
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(p, val, __ATOMIC_RELEASE);
#else
    MemoryBarrier();
    *(volatile int *)p = val;
#endif
}

typedef struct VMTask VMTask;
typedef struct VMChannel VMChannel;
typedef struct VMMutex VMMutex;
typedef struct VMSemaphore VMSemaphore;

#define MINSTACK 1024
#define STACKGROW 2048
#define MINFRAMES 16
#define FRAMESGROW 32

typedef struct {
    int frameindex;
    int stacktopbase;
    uint8_t *catchip;
    int deferbase;
} VMTryHandler;

typedef struct {
    int frameindex;
    uint8_t is_errdefer;
    uint8_t *handler_ip;
} VMDeferHandler;

typedef struct {
    VMChannel *chan;
    int is_send;
    AKSValue send_val;
} VMSelectOp;

typedef struct {
    int framecount;
    int stacktop;
    int handler_depth;
    uint32_t saved_mask;
    int resumed;
    AKSValue resume_val;
    AKSValue *saved_stack;
    int saved_stack_len;
    CallFrame *saved_frames;
    int saved_frame_len;
} VMContFrame;

struct VMTask {
    int refcount;
    int id;
    int state;
    int worker_done; // =ready, 1=running, 2=blocked, 3=completed
    AKSValue *stack;
    int stacktop;
    int stackcap;
    int stack_peak;  /* peak stack slot index ever reached (watermark) */
    CallFrame *frames;
    int framecount;
    int framecap;
    VMTryHandler *tryhandlers;
    int tryhandlercount;
    int tryhandlercap;
    VMDeferHandler *deferhandlers;
    int deferhandlercount;
    int deferhandlercap;
    int defer_unwinding;
    AKSValue result;
    
    VMTask **awaiters;
    int awaitercount;
    int awaitercap;
    
    void *blockedon; // channel, mutex, or semaphore
    int blockedontype; // =channel, 2=mutex, 3=semaphore, 4=task, 5=select
    int isyielded;
    int blockedonstdlib;
    char stdlibname[64];
    int stdlibargc;
    char stdlib_error_message[2048];

    int tracingmode; // =none, 1=recording
    int tracestartoffset;
    void *recordedtrace; // pointer to TraceStep array
    int tracestepcount;
    int totalinstructionsrun;
    int haserror;

    int timedout;
    int cancelled;
    int was_cancelled;
    int rendezvous_done;
    int is_in_select;
    int select_woken_index;
    int select_op_count;
    int select_op_cap;
    VMSelectOp *select_ops;

    char *stackarena;
    int stackarenatop;
    size_t stackarena_size;
    int arenatops[MAXFRAMES];

    AKSValue *effect_handlers;
    int *effect_handler_frames;
    int effect_handler_count;
    int effect_handler_cap;
    uint32_t effect_handler_mask;
    VMContFrame *cont_stack;
    int cont_depth;
    int cont_cap;
    void *active_capsule;
    int capsule_mode;
    int owns_capsule;
    uint32_t cap_mask;
    int cap_enforced;
    int cap_denied_count;
    char last_cap_denied[128];
    int teleport_paused;
    void *dst_ctx;
};

struct VMChannel {
    int refcount;
    AKSValue *buffer;
    int capacity;
    int head;
    int tail;
    int count;
    int isclosed;
    void *lock;
    VMTask **blockedreaders;
    int readercount;
    int readercap;
    VMTask **blockedwriters;
    int writercount;
    int writercap;
};

struct VMMutex {
    int refcount;
    int islocked;
    VMTask *owner;
    void *lock;
    VMTask **blockedtasks;
    int blockedcount;
    int blockedcap;
};

struct VMSemaphore {
    int refcount;
    int count;
    void *lock;
    VMTask **blockedtasks;
    int blockedcount;
    int blockedcap;
};

typedef struct {
    VMTask *task;
    VMTask *awaiting_on;
    uint64_t target_ms;
    int active;
} VMTimer;

typedef struct {
    void *threadhandle;
    int id;
    VMTask *deque[1024];
    uint32_t head;
    uint32_t tail;
    void *lock; // opaque pointer to CRITICAL_SECTION
} VMWorker;

typedef struct {
    char typename[48];
    char methodname[48];
    uint16_t fnid;
    uint8_t valid;
} VMMethodCacheEntry;

#define VM_METHOD_CACHE_SIZE 1024

typedef int (*VMJitLoopFn)(AKSValue *stack, int *stacktop, AKSValue *locals, void *vm,
                           AKSValue (*valcopy)(AKSValue), void (*valfree)(AKSValue *));

typedef struct {
    int fnid;
    int targetoffset;
    void *libhandle;
    VMJitLoopFn jitfn;
    uint32_t exec_count;
    int evolved;
} VMJitLoop;

typedef struct {
    char *name;
    void *func;
} VMRegisteredNative;

typedef struct {
    int framecount;
    int stacktop;
    int handler_depth;
    AKSValue resume_val;
} VMContCapture;

typedef struct {
    FnProto **fns;
    int fncount;
    int fncap;

    char **strpool;
    int strcount;

    GlobalVar globals[MAXGLOBALS];
    int globalcount;

    int isrepl;

    // JIT compilation fields
    int jitmode; // =c, 1=x64, 2=llvm, 3=qbe
    int jitcacheenabled;
    const char *pgoprofile;
    const char *pgouse;
    VMJitLoop *jitloops;
    int jitloopcount;
    int jitloopcap;
    int *fncallcounts;
    int fncallcounts_cap;
    int hot_loop_threshold;
    int hot_func_threshold;

    // concurrency scheduling fields
    VMTask *maintask;
    int nexttaskid;
    VMWorker workers[16];
    int workercount;
    void *globallock; // opaque pointer to CRITICAL_SECTION
    int shouldterminate;
    
#define PERMREAD   (1 << 0)
#define PERMWRITE  (1 << 1)
#define PERMEXEC   (1 << 2)
#define PERMENV    (1 << 3)
#define PERMFFI    (1 << 4)
#define PERMNET    (1 << 5)
#define PERMPOLICY (1 << 6)
#define PERMALL    (PERMREAD | PERMWRITE | PERMEXEC | PERMENV | PERMFFI | PERMNET | PERMPOLICY)

    // tracking list of all tasks for cleanup
    VMTask **alltasks;
    int alltaskscount;
    int alltaskscap;

    // security fields
    uint32_t permissions;
    int sandboxenabled;
    int capmode;
    int inrestrictedeval;
    uint64_t stackcanary;
    int64_t instructionlimit;
    int64_t instructioncount;

    // profiling & flamegraph fields
    int profilingmode;
    uint64_t instructioncounters[256];
    FlameNode flame_nodes[4096];
    int flame_node_count;
    int flame_profiling_enabled;
    char flame_output_path[512];
    int flame_current_node;
    uint64_t static_rc_eliminated;
    void *gsched;

    VMTimer *timers;
    int timercount;
    int timercap;
    void *timerthread;

#ifdef _WIN32
    void *iocp;
#elif defined(__APPLE__)
    int kq; /* macOS / Darwin kqueue event descriptor */
#elif defined(__linux__)
    int epoll_fd; /* Linux epoll event descriptor */
#if defined(AKS_USE_IO_URING)
    struct io_uring ring;
#endif
#else
    int event_fd; /* Generic POSIX event loop descriptor */
#endif

    VMRegisteredNative *registered_natives;
    int registered_natives_count;
    int registered_natives_cap;
    AKSValue panic_hook;
    CompilerStruct *structs;
    int structcount;
    int structcap;
    int is_ctfe;
    int no_bounds_check;
    int strict_ovf;
    int test_mode;
    int coverage_enabled;
    int sanitize_address;
    int sanitize_thread;
    int san_error_count;
    void *san_state;
    void *san_lock;
    int is_nested_subvm;
    uint32_t default_cap_mask;
    int default_cap_enforced;
    int disable_reg_vm;
    void *dst_ctx;
    void *zk_trace;
    void *tt_ctx;
    VMMethodCacheEntry method_cache[VM_METHOD_CACHE_SIZE];
} VM;

static inline int VMGrowArray(void **ptr, int *cap, int needed, size_t elem_size, int init_cap) {
    if (needed <= *cap) return 1;
    int newcap = (*cap > 0) ? (*cap * 2) : init_cap;
    while (newcap < needed) newcap *= 2;
    void *p = realloc(*ptr, (size_t)newcap * elem_size);
    if (!p) return 0;
    memset((char *)p + (size_t)(*cap) * elem_size, 0, (size_t)(newcap - *cap) * elem_size);
    *ptr = p;
    *cap = newcap;
    return 1;
}

static inline int VMEnsureFnCap(VM *vm, int needed) {
    return vm && VMGrowArray((void **)&vm->fns, &vm->fncap, needed, sizeof(FnProto *), 256);
}

static inline int VMEnsureTimerCap(VM *vm) {
    return vm && VMGrowArray((void **)&vm->timers, &vm->timercap, vm->timercount + 1, sizeof(VMTimer), 64);
}

static inline int TaskEnsureTryHandlerCap(VMTask *t) {
    return t && VMGrowArray((void **)&t->tryhandlers, &t->tryhandlercap, t->tryhandlercount + 1, sizeof(VMTryHandler), 16);
}

static inline int TaskEnsureSelectOpCap(VMTask *t) {
    return t && VMGrowArray((void **)&t->select_ops, &t->select_op_cap, t->select_op_count + 1, sizeof(VMSelectOp), 8);
}

static inline int TaskEnsureEffectHandlerCap(VMTask *t) {
    if (!t) return 0;
    if (t->effect_handler_count < t->effect_handler_cap) return 1;
    int newcap = (t->effect_handler_cap > 0) ? (t->effect_handler_cap * 2) : 16;
    AKSValue *hp = (AKSValue *)realloc(t->effect_handlers, (size_t)newcap * sizeof(AKSValue));
    int *fp = (int *)realloc(t->effect_handler_frames, (size_t)newcap * sizeof(int));
    if (!hp || !fp) {
        if (hp) t->effect_handlers = hp;
        if (fp) t->effect_handler_frames = fp;
        return 0;
    }
    memset(hp + t->effect_handler_cap, 0, (size_t)(newcap - t->effect_handler_cap) * sizeof(AKSValue));
    memset(fp + t->effect_handler_cap, 0, (size_t)(newcap - t->effect_handler_cap) * sizeof(int));
    t->effect_handlers = hp;
    t->effect_handler_frames = fp;
    t->effect_handler_cap = newcap;
    return 1;
}

static inline int TaskEnsureContCap(VMTask *t) {
    return t && VMGrowArray((void **)&t->cont_stack, &t->cont_cap, t->cont_depth + 1, sizeof(VMContFrame), 16);
}

static inline int ChanEnsureReaderCap(VMChannel *c) {
    return c && VMGrowArray((void **)&c->blockedreaders, &c->readercap, c->readercount + 1, sizeof(VMTask *), 16);
}

static inline int ChanEnsureWriterCap(VMChannel *c) {
    return c && VMGrowArray((void **)&c->blockedwriters, &c->writercap, c->writercount + 1, sizeof(VMTask *), 16);
}

static inline int VMTaskListEnsureCap(VMTask ***arr, int count, int *cap) {
    return VMGrowArray((void **)arr, cap, count + 1, sizeof(VMTask *), 16);
}

typedef enum {
    regophalt = 0,
    regoppushconst,
    regopload,
    regopstore,
    regoploadglobal,
    regopstoreglobal,
    regopadd,
    regopsub,
    regopmul,
    regopdiv,
    regopmod,
    regopneg,
    regoplt,
    regopgt,
    regoplte,
    regopgte,
    regopeq,
    regopneq,
    regopand,
    regopor,
    regopnot,
    regopjmp,
    regopjmpiffalse,
    regopjmpifnull,
    regopcall,
    regopcalldynamic,
    regopret,
    regopretval,
    regopnewarr,
    regopnewtuple,
    regoparrget,
    regoparrset,
    regopnewstruct,
    regopgetfield,
    regopsetfield,
    regopinc,
    regopdec,
    regoppushfn,
    regoptrypush,
    regoptrypop,
    regopthrow,
    regopcoalesce,
    regoprange,
    regoptailcall,
    regopspawn,
    regopawait,
    regopshl,
    regopshr,
    regopbitand,
    regopbitor,
    regopbitxor,
    regopbitnot,
    regopapply,
    regoprestargs,
    regopaddreg,
    regopaddint,
    regopcopy,
    regopwriteln,
    regopinputstr,
    regopprintrepl,
    regoptypeof,
    regopclonestruct,
    regopcastint,
    regopcastfloat,
    regopcastbool,
    regopcaststr,
    regopdeferpush,
    regoperrdeferpush,
    regopdeferpop,
    regopdeferret
} RegOpCode;

typedef struct {
    int op;
    int dst;
    int src1;
    int src2;
    AKSValue constval;
    char *fieldname;
    char *cachedtypename;
    int cachedindex;
    int targetip;
    int bytecodeoffset;
} RegInst;

void TranslateToRegister(VM *vm, FnProto *fn);

VM *VMNew(void);
void VMFree(VM *vm);
int VMLoad(VM *vm, const char *path);
int VMLoadMem(VM *vm, Compiler *c);
int VMRun(VM *vm);
int VMRepl(VM *vm, int startipoffset);
void VMSync(VM *vm, Compiler *c, int syncmain);

// VM task and resource lifecycle helpers (called by value freeing logic)
VMTask *TaskNew(VM *vm, FnProto *fn, int startipoffset);
void TaskFree(VMTask *t);
void TaskReLease(VM *vm, VMTask *t);
void VMPushTask(VM *vm, VMTask *task);
void *AllocStackArenaWithGuard(size_t size, size_t *allocated_size);
void FreeStackArenaWithGuard(void *ptr, size_t size);
void ChanFree(VMChannel *c);
void MutexFree(VMMutex *m);
void SemFree(VMSemaphore *s);

// DAP debugger support declarations
extern int GDapActive;
extern int GDapPaused;
extern int gTestMode;
extern int gCoverageEnabled;
extern int gSanitizeAddress;
extern int gSanitizeThread;

void DAPInit(int port);
void DAPCheckDebugger(VM *vm, VMTask *task, CallFrame *frame, int offset);
int RunTaskSlice(VM *vm, VMTask *task, int maxinstructions);
int VMGenerateFlamegraphSVG(VM *vm, const char *filepath);

/* JIT Hot Path Profiling and Detection Infrastructure */
typedef struct VMProfilingStats {
    uint64_t total_instructions;
    uint64_t hot_loop_triggers;
    uint64_t hot_function_triggers;
    uint64_t jit_tierings;
    uint64_t native_executions;
} VMProfilingStats;

extern VMProfilingStats gVMProfiling;

int DetectHotFunction(VM *vm, FnProto *fn);
int DetectHotLoop(VM *vm, FnProto *fn, int offset);

static inline int VMTakeJitPendingError(VMTask *task, char *buf, size_t cap) {
    if (!task || !task->haserror || task->state == 3 || !buf || cap == 0)
        return 0;
    const char *src = task->stdlib_error_message[0]
                          ? task->stdlib_error_message
                          : (task->last_cap_denied[0] ? task->last_cap_denied
                                                      : "Security error");
    size_t len = strlen(src);
    if (len >= cap)
        len = cap - 1;
    memcpy(buf, src, len);
    buf[len] = '\0';
    task->haserror = 0;
    task->stdlib_error_message[0] = '\0';
    return 1;
}

#endif // Vmh
