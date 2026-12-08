#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "compiler.h"
#include "vm.h"
#include "aks_plat.h"
#include "opcode.h"


#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

extern const char *gProgramName;
#include "prelude.h"

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

#ifdef _WIN32
static volatile LONG g_py_prelude_lock = 0;
static void PyLockPrelude(void) {
    while (InterlockedCompareExchange(&g_py_prelude_lock, 1, 0) != 0) Sleep(0);
}
static void PyUnlockPrelude(void) {
    InterlockedExchange(&g_py_prelude_lock, 0);
}
#else
#include <pthread.h>
static pthread_mutex_t g_py_prelude_lock = PTHREAD_MUTEX_INITIALIZER;
static void PyLockPrelude(void) { pthread_mutex_lock(&g_py_prelude_lock); }
static void PyUnlockPrelude(void) { pthread_mutex_unlock(&g_py_prelude_lock); }
#endif

static int AKSRunSourceInternal(const char *source) {
    Compiler *aksCompiler = CompNew();
    int parseError = 0;

    PyLockPrelude();
    int savedImmutable = gImmutableByDefault;
    int savedType = gTypeCheckingEnabled;
    int savedBorrow = gBorrowCheckerEnabled;
    gImmutableByDefault = 0;
    gTypeCheckingEnabled = 0;
    gBorrowCheckerEnabled = 0;

    Node *preludeAst = Parse(AKSPRELUDE, &parseError);
    if (parseError || !preludeAst) {
        if (preludeAst) NodeFree(preludeAst);
        CompFree(aksCompiler);
        gImmutableByDefault = savedImmutable;
        gTypeCheckingEnabled = savedType;
        gBorrowCheckerEnabled = savedBorrow;
        PyUnlockPrelude();
        return -1;
    }
    if (!CompCompile(aksCompiler, preludeAst)) {
        NodeFree(preludeAst);
        CompFree(aksCompiler);
        gImmutableByDefault = savedImmutable;
        gTypeCheckingEnabled = savedType;
        gBorrowCheckerEnabled = savedBorrow;
        PyUnlockPrelude();
        return -1;
    }
    NodeFree(preludeAst);

    if (aksCompiler->fns[0]->chunk.count > 0 && aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] == OPHALT) {
        aksCompiler->fns[0]->chunk.count--;
    }

    gImmutableByDefault = savedImmutable;
    gTypeCheckingEnabled = savedType;
    gBorrowCheckerEnabled = savedBorrow;
    PyUnlockPrelude();

    Node *programast = Parse(source, &parseError);
    if (parseError || !programast) {
        if (programast) NodeFree(programast);
        CompFree(aksCompiler);
        return -2;
    }
    if (!CompCompile(aksCompiler, programast)) {
        NodeFree(programast);
        CompFree(aksCompiler);
        return -3;
    }
    NodeFree(programast);

    VM *aksVM = VMNew();
    if (!VMLoadMem(aksVM, aksCompiler)) {
        CompFree(aksCompiler);
        VMFree(aksVM);
        return -4;
    }

    CompFree(aksCompiler);
    int res = VMRun(aksVM);
    VMFree(aksVM);
    return res ? 0 : 1;
}

struct ThreadArgs {
    const char *source;
    int result;
};

#ifdef _WIN32
static DWORD WINAPI RunThreadFunc(LPVOID lpParam) {
    struct ThreadArgs *args = (struct ThreadArgs *)lpParam;
#ifdef _MSC_VER
    __try {
        args->result = AKSRunSourceInternal(args->source);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        printf("CRASH in VM thread. Exception code: 0x%08X\n", GetExceptionCode()); fflush(stdout);
        args->result = -99;
    }
#else
    args->result = AKSRunSourceInternal(args->source);
#endif
    return 0;
}
#else
static void *RunThreadFuncPosix(void *lpParam) {
    struct ThreadArgs *args = (struct ThreadArgs *)lpParam;
    args->result = AKSRunSourceInternal(args->source);
    return NULL;
}
#endif

EXPORT int AKSRunSource(const char *source) {
    struct ThreadArgs args;
    args.source = source;
    args.result = -1;

#ifdef _WIN32
    HANDLE hThread = CreateThread(NULL, 16 * 1024 * 1024, RunThreadFunc, &args, 0, NULL);
    if (!hThread) {
        fprintf(stderr, "Error: CreateThread failed with error code %lu\n", GetLastError());
        return -5;
    }
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);
#else
    pthread_t tid;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) return -5;
    pthread_attr_setstacksize(&attr, 16u * 1024u * 1024u);
    int cr = pthread_create(&tid, &attr, RunThreadFuncPosix, &args);
    pthread_attr_destroy(&attr);
    if (cr != 0) {
        fprintf(stderr, "Error: pthread_create failed\n");
        return -5;
    }
    pthread_join(tid, NULL);
#endif
    return args.result;
}
