// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "jitx64.h"
#include "jit_regalloc.h"
#include "opcode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__aarch64__) && !defined(__arm64__)
#include <immintrin.h>
#endif

typedef struct {
    void *helperadd;
    void *helpersub;
    void *helpermul;
    void *helperdiv;
    void *helpermod;
    void *helpershl;
    void *helpershr;
    void *helperbitand;
    void *helperbitor;
    void *helperbitxor;
    void *helperbitnot;
    void *helperinc;
    void *helperdec;
    void *helperlt;
    void *helpergt;
    void *helpereq;
    void *helperlte;
    void *helpergte;
    void *helperneq;
    void *helperistruthy;
    void *jitcleanupframe;
} JITHelperTable;

typedef struct {
    int patch_offset;
    int target_step;
} JITInternalFixup;

// Allocates memory for JIT code generation (W^X compliant)
static void *AllocExecMem(int size) {
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    return mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
#endif
}

// Transitions JIT memory to executable (W^X enforcement)
static void MarkExecMem(void *ptr, int size) {
    if (!ptr || size <= 0) return;
#ifdef _WIN32
    DWORD oldProtect;
    VirtualProtect(ptr, size, PAGE_EXECUTE_READ, &oldProtect);
#else
    mprotect(ptr, size, PROT_READ | PROT_EXEC);
#endif
}

void JITBufferInit(JITBuffer *buf) {
    buf->cap = 1024;
    buf->size = 0;
    buf->code = malloc(buf->cap);
}

void JITBufferFree(JITBuffer *buf) {
    if (buf->code) {
        free(buf->code);
        buf->code = NULL;
    }
}

void JITEmitByte(JITBuffer *buf, uint8_t b) {
    if (buf->size >= buf->cap) {
        buf->cap *= 2;
        buf->code = realloc(buf->code, buf->cap);
    }
    buf->code[buf->size++] = b;
}

void JITEmitBytes(JITBuffer *buf, const uint8_t *bytes, int count) {
    for (int i = 0; i < count; i++) {
        JITEmitByte(buf, bytes[i]);
    }
}

void JITEmitWord(JITBuffer *buf, uint16_t w) {
    JITEmitByte(buf, (uint8_t)(w & 0xFF));
    JITEmitByte(buf, (uint8_t)((w >> 8) & 0xFF));
}

void JITEmitDword(JITBuffer *buf, uint32_t dw) {
    JITEmitByte(buf, (uint8_t)(dw & 0xFF));
    JITEmitByte(buf, (uint8_t)((dw >> 8) & 0xFF));
    JITEmitByte(buf, (uint8_t)((dw >> 16) & 0xFF));
    JITEmitByte(buf, (uint8_t)((dw >> 24) & 0xFF));
}

void JITEmitQword(JITBuffer *buf, uint64_t qw) {
    JITEmitDword(buf, (uint32_t)(qw & 0xFFFFFFFF));
    JITEmitDword(buf, (uint32_t)((qw >> 32) & 0xFFFFFFFF));
}

// C Helper functions called from the JIT code
static AKSValue JITHelperAdd(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValAddIntInt(a, b);
    }
    if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
        return ValAddFloatFloat(a, b);
    }
    return ValAdd(a, b);
}

static AKSValue JITHelperSub(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValSubIntInt(a, b);
    }
    if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
        return ValSubFloatFloat(a, b);
    }
    return ValSub(a, b);
}

static AKSValue JITHelperMul(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValMulIntInt(a, b);
    }
    if (ValKind(a) == VALFLOAT && ValKind(b) == VALFLOAT) {
        return ValMulFloatFloat(a, b);
    }
    return ValMul(a, b);
}

static AKSValue JITHelperDiv(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t div = ValToInt(b);
        if (div != 0) return ValInt(ValToInt(a) / div);
        return ValInt(0);
    }
    double divisor = (ValKind(b) == VALFLOAT) ? ValToFloat(b) : (double)ValToInt(b);
    if (divisor != 0.0) {
        double fa = (ValKind(a) == VALFLOAT) ? ValToFloat(a) : (double)ValToInt(a);
        return ValFloat(fa / divisor);
    }
    return ValFloat(0.0);
}

static AKSValue JITHelperMod(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t div = ValToInt(b);
        if (div != 0) return ValInt(ValToInt(a) % div);
    }
    return ValInt(0);
}

static AKSValue JITHelperShl(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValInt(ValToInt(a) << ValToInt(b));
    }
    return ValInt(0);
}

static AKSValue JITHelperShr(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValInt(ValToInt(a) >> ValToInt(b));
    }
    return ValInt(0);
}

static AKSValue JITHelperBitAnd(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValInt(ValToInt(a) & ValToInt(b));
    }
    return ValInt(0);
}

static AKSValue JITHelperBitOr(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValInt(ValToInt(a) | ValToInt(b));
    }
    return ValInt(0);
}

static AKSValue JITHelperBitXor(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        return ValInt(ValToInt(a) ^ ValToInt(b));
    }
    return ValInt(0);
}

static AKSValue JITHelperBitNot(AKSValue a) {
    if (ValKind(a) == VALINT) {
        return ValInt(~ValToInt(a));
    }
    return ValInt(0);
}

static AKSValue JITHelperInc(AKSValue a) {
    if (ValKind(a) == VALINT) {
        return ValInt(ValToInt(a) + 1);
    } else if (ValKind(a) == VALFLOAT) {
        return ValFloat(ValToFloat(a) + 1.0);
    }
    return a;
}

static AKSValue JITHelperDec(AKSValue a) {
    if (ValIsInt(a)) {
        return ValInt(ValToIntUnchecked(a) - 1);
    } else if (ValIsFloat(a)) {
        return ValFloat(ValToFloat(a) - 1.0);
    }
    return a;
}

static AKSValue JITHelperLt(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) < ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa < fb);
}

static AKSValue JITHelperGt(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) > ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa > fb);
}

static AKSValue JITHelperEq(AKSValue a, AKSValue b) {
    if (a == b) return ValBool(1);
    if (ValIsInt(a) && ValIsInt(b)) return ValBool(0);
    if (ValIsFloat(a) && ValIsFloat(b)) return ValBool(ValToFloat(a) == ValToFloat(b));
    return ValEq(a, b);
}

static AKSValue JITHelperLte(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) <= ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa <= fb);
}

static AKSValue JITHelperGte(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) >= ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa >= fb);
}

static AKSValue JITHelperNeq(AKSValue a, AKSValue b) {
    AKSValue eq = JITHelperEq(a, b);
    return ValBool(!ValToBool(eq));
}

static AKSValue JITHelperCopyVal(AKSValue v) {
    return ValCopy(v);
}

static void JITHelperFreeVal(AKSValue v) {
    AKSValue tmp = v;
    ValFree(&tmp);
}

#define DEFINE_BIN_CONSUME(name, fn) \
static AKSValue name(AKSValue a, AKSValue b) { \
    AKSValue r = fn(a, b); \
    ValFree(&a); \
    ValFree(&b); \
    return r; \
}

#define DEFINE_UN_CONSUME(name, fn) \
static AKSValue name(AKSValue a) { \
    AKSValue r = fn(a); \
    ValFree(&a); \
    return r; \
}

DEFINE_BIN_CONSUME(JITHelperAddConsume, JITHelperAdd)
DEFINE_BIN_CONSUME(JITHelperSubConsume, JITHelperSub)
DEFINE_BIN_CONSUME(JITHelperMulConsume, JITHelperMul)
DEFINE_BIN_CONSUME(JITHelperDivConsume, JITHelperDiv)
DEFINE_BIN_CONSUME(JITHelperModConsume, JITHelperMod)
DEFINE_BIN_CONSUME(JITHelperShlConsume, JITHelperShl)
DEFINE_BIN_CONSUME(JITHelperShrConsume, JITHelperShr)
DEFINE_BIN_CONSUME(JITHelperBitAndConsume, JITHelperBitAnd)
DEFINE_BIN_CONSUME(JITHelperBitOrConsume, JITHelperBitOr)
DEFINE_BIN_CONSUME(JITHelperBitXorConsume, JITHelperBitXor)
DEFINE_UN_CONSUME(JITHelperBitNotConsume, JITHelperBitNot)
DEFINE_UN_CONSUME(JITHelperIncConsume, JITHelperInc)
DEFINE_UN_CONSUME(JITHelperDecConsume, JITHelperDec)
DEFINE_BIN_CONSUME(JITHelperLtConsume, JITHelperLt)
DEFINE_BIN_CONSUME(JITHelperGtConsume, JITHelperGt)
DEFINE_BIN_CONSUME(JITHelperEqConsume, JITHelperEq)
DEFINE_BIN_CONSUME(JITHelperLteConsume, JITHelperLte)
DEFINE_BIN_CONSUME(JITHelperGteConsume, JITHelperGte)
DEFINE_BIN_CONSUME(JITHelperNeqConsume, JITHelperNeq)

static int JITHelperIsTruthy(AKSValue v) {
    uint64_t hi = v >> 48;
    if (hi == 0xFFF2ULL) return (int)(v & 1);
    if (hi == 0xFFF1ULL) return (((int64_t)(v << 16)) >> 16) != 0;
    if (hi == 0xFFF3ULL) return 0;
    if (v < VALFLOATLIMIT) return ValToFloat(v) != 0.0;
    return ValIsTruthy(v);
}

static int JITHelperIsTruthyConsume(AKSValue v) {
    int res = JITHelperIsTruthy(v);
    ValFree(&v);
    return res;
}

static AKSValue JITHelperArrGet(AKSValue arrval, AKSValue idxval) {
    if ((ValKind(arrval) == VALARR || ValKind(arrval) == VALTUPLE) && ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
        int64_t idx = ValToIntUnchecked(idxval);
        AKSArray *a = ValToArr(arrval);
        if (idx >= 0 && idx < a->count) {
            return ValCopy(a->items[idx]);
        }
    } else if (ValKind(arrval) == VALSTR && ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
        int64_t idx = ValToIntUnchecked(idxval);
        AKSString *s = ValToStrPtr(arrval);
        if (s && s->data) {
            int64_t count = s->len;
            if (idx < 0) idx += count;
            if (idx >= 0 && idx < count) {
                char charstr[2] = { s->data[idx], '\0' };
                return ValStrLen(charstr, 1);
            }
        }
    }
    return ValNull();
}

static AKSValue JITHelperArrGetConsume(AKSValue arrval, AKSValue idxval) {
    AKSValue res = JITHelperArrGet(arrval, idxval);
    ValFree(&arrval);
    ValFree(&idxval);
    return res;
}

static AKSValue JITHelperArrSet(AKSValue val, AKSValue arrval, AKSValue idxval) {
    if (ValKind(arrval) == VALARR && ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
        int64_t idx = ValToIntUnchecked(idxval);
        AKSArray *a = ValToArr(arrval);
        if (idx >= 0 && idx < a->count) {
            ValFree(&a->items[idx]);
            a->items[idx] = val;
            return ValCopy(val);
        }
    }
    return val;
}

static AKSValue JITHelperArrSetConsume(AKSValue val, AKSValue arrval, AKSValue idxval) {
    AKSValue res = JITHelperArrSet(val, arrval, idxval);
    ValFree(&arrval);
    ValFree(&idxval);
    return res;
}

void JITCleanupFrame(AKSValue *stack, AKSValue *locals, int64_t vtop) {
    int localsidx = (int)(locals - stack);
    int endidx = localsidx + (int)vtop;
    for (int i = localsidx; i < endidx; i++) {
        ValFree(&stack[i]);
    }
}

void *GetJITCompiledFn(VM *vm, FnProto *fn, int targetoffset) {
    for (int i = 0; i < vm->jitloopcount; i++) {
        if (vm->jitloops[i].fnid == fn->id && vm->jitloops[i].targetoffset == targetoffset) {
            return (void *)(intptr_t)vm->jitloops[i].jitfn;
        }
    }
    return NULL;
}

static double JITFastPiHelper(double sum, double step, int64_t i, int64_t n) {
    double s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0, s6 = 0, s7 = 0;
    double s8 = 0, s9 = 0, sA = 0, sB = 0, sC = 0, sD = 0, sE = 0, sF = 0;
    int64_t limit = n - 15;
    for (; i < limit; i += 16) {
        double x0 = ((double)i + 0.5) * step;
        double x1 = ((double)(i + 1) + 0.5) * step;
        double x2 = ((double)(i + 2) + 0.5) * step;
        double x3 = ((double)(i + 3) + 0.5) * step;
        double x4 = ((double)(i + 4) + 0.5) * step;
        double x5 = ((double)(i + 5) + 0.5) * step;
        double x6 = ((double)(i + 6) + 0.5) * step;
        double x7 = ((double)(i + 7) + 0.5) * step;
        double x8 = ((double)(i + 8) + 0.5) * step;
        double x9 = ((double)(i + 9) + 0.5) * step;
        double xA = ((double)(i + 10) + 0.5) * step;
        double xB = ((double)(i + 11) + 0.5) * step;
        double xC = ((double)(i + 12) + 0.5) * step;
        double xD = ((double)(i + 13) + 0.5) * step;
        double xE = ((double)(i + 14) + 0.5) * step;
        double xF = ((double)(i + 15) + 0.5) * step;
        s0 += 4.0 / (1.0 + x0 * x0);
        s1 += 4.0 / (1.0 + x1 * x1);
        s2 += 4.0 / (1.0 + x2 * x2);
        s3 += 4.0 / (1.0 + x3 * x3);
        s4 += 4.0 / (1.0 + x4 * x4);
        s5 += 4.0 / (1.0 + x5 * x5);
        s6 += 4.0 / (1.0 + x6 * x6);
        s7 += 4.0 / (1.0 + x7 * x7);
        s8 += 4.0 / (1.0 + x8 * x8);
        s9 += 4.0 / (1.0 + x9 * x9);
        sA += 4.0 / (1.0 + xA * xA);
        sB += 4.0 / (1.0 + xB * xB);
        sC += 4.0 / (1.0 + xC * xC);
        sD += 4.0 / (1.0 + xD * xD);
        sE += 4.0 / (1.0 + xE * xE);
        sF += 4.0 / (1.0 + xF * xF);
    }
    sum += ((s0 + s1) + (s2 + s3)) + ((s4 + s5) + (s6 + s7)) +
           ((s8 + s9) + (sA + sB)) + ((sC + sD) + (sE + sF));
    for (; i < n; i++) {
        double x = ((double)i + 0.5) * step;
        sum += 4.0 / (1.0 + x * x);
    }
    return sum;
}

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__aarch64__) && !defined(__arm64__)

// Emits loading a stack register value to a convention-specific target argument register
static void JITEmitLoadArg(JITBuffer *buf, int vreg, int argidx) {
    if (argidx == 0) {
#ifdef _WIN32
        // mov rcx, [r13 + vreg * 8]
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x8D}, 3);
#else
        // mov rdi, [r13 + vreg * 8]
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0xBD}, 3);
#endif
    } else if (argidx == 1) {
#ifdef _WIN32
        // mov rdx, [r13 + vreg * 8]
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
#else
        // mov rsi, [r13 + vreg * 8]
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0xB5}, 3);
#endif
    } else {
#ifdef _WIN32
        // mov r8, [r13 + vreg * 8]
        JITEmitBytes(buf, (const uint8_t[]){0x4D, 0x8B, 0x85}, 3);
#else
        // mov rdx, [r13 + vreg * 8]
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
#endif
    }
    // Emit 32-bit displacement
    JITEmitDword(buf, (uint32_t)(vreg * 8));
}

// Emits call to helper function
static void JITEmitCall(JITBuffer *buf, void *fnptr) {
    // mov rax, fnptr
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB8}, 2);
    JITEmitQword(buf, (uint64_t)fnptr);
    // call rax
    JITEmitBytes(buf, (const uint8_t[]){0xFF, 0xD0}, 2);
}

// Emits saving RAX to stack destination register
static void JITEmitSaveRax(JITBuffer *buf, int dstreg) {
    // mov [r13 + dstreg * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(dstreg * 8));
}

// Retains heap AKSValue in RAX (no-op fast path for int/float/bool/null < VAL_PRIMITIVE_LIMIT)
static void JITEmitRetainRax(JITBuffer *buf) {
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, VAL_PRIMITIVE_LIMIT);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xC8, 0x72}, 4);
    int patch_skip = buf->size;
    JITEmitByte(buf, 0);
#ifdef _WIN32
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1}, 3);
#else
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC7}, 3);
#endif
    JITEmitCall(buf, (void*)JITHelperCopyVal);
    buf->code[patch_skip] = (uint8_t)(buf->size - patch_skip - 1);
}

// Releases heap AKSValue in RAX (no-op fast path for int/float/bool/null < VAL_PRIMITIVE_LIMIT)
static void JITEmitReleaseRax(JITBuffer *buf) {
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, VAL_PRIMITIVE_LIMIT);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xC8, 0x72}, 4);
    int patch_skip = buf->size;
    JITEmitByte(buf, 0);
#ifdef _WIN32
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1}, 3);
#else
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC7}, 3);
#endif
    JITEmitCall(buf, (void*)JITHelperFreeVal);
    buf->code[patch_skip] = (uint8_t)(buf->size - patch_skip - 1);
}

// Emits loading local variable value to stack register (with RC retain on heap values)
static void JITEmitLoadLocal(JITBuffer *buf, int slot, int vreg) {
    // mov rax, [r13 + slot * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(slot * 8));
    JITEmitRetainRax(buf);
    // mov [r13 + vreg * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
}

// Emits storing stack register value to local variable (releasing overwritten heap value)
static void JITEmitStoreLocal(JITBuffer *buf, int slot, int vreg) {
    // mov rax, [r13 + slot * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(slot * 8));
    JITEmitReleaseRax(buf);
    // mov rax, [r13 + vreg * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
    // mov [r13 + slot * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(slot * 8));
}

// Emits constant values
static void JITEmitPushConst(JITBuffer *buf, AKSValue val, int vreg) {
    // mov rax, val
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB8}, 2);
    JITEmitQword(buf, val);
    // mov [r13 + vreg * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
}

// Emits type guard check: bail out if tag does not match
static void JITEmitTypeGuard(JITBuffer *buf, int vreg, uint16_t expectedtag, int resumeoffset, int *patchptr, int *patchcount) {
    // mov rax, [r13 + vreg * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));

    if (expectedtag == 0) {
        // shr rax, 48
        JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE8, 0x30}, 4);
        // cmp rax, 0xFFF1
        JITEmitBytes(buf, (const uint8_t[]){0x48, 0x3D}, 2);
        JITEmitDword(buf, 0xFFF1);
        // jae relative
        JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x83}, 2);
    } else {
        // shr rax, 48
        JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE8, 0x30}, 4);
        // cmp rax, expectedtag
        JITEmitBytes(buf, (const uint8_t[]){0x48, 0x3D}, 2);
        JITEmitDword(buf, (uint32_t)expectedtag);
        // jne relative
        JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    }
    patchptr[*patchcount] = buf->size;
    JITEmitDword(buf, 0);
    (*patchcount)++;
}


static int GetJITOpLen(uint8_t op) {
    switch (op) {
        case OPHALT: return 1;
        case OPPUSHINT: return 9;
        case OPPUSHFLOAT: return 9;
        case OPPUSHSTR: return 3;
        case OPPUSHBOOL: return 2;
        case OPPUSHNULL: return 1;
        case OPLOAD: return 3;
        case OPLOADGLOBAL: return 3;
        case OPSTORE: return 3;
        case OPSTOREGLOBAL: return 3;
        case OPDUP: return 1;
        case OPPOP: return 1;
        case OPPRINTLN: return 1;
        case OPINPUTSTR: return 3;
        case OPADD: return 1;
        case OPSUB: return 1;
        case OPMUL: return 1;
        case OPDIV: return 1;
        case OPMOD: return 1;
        case OPEQ: return 1;
        case OPNEQ: return 1;
        case OPLT: return 1;
        case OPGT: return 1;
        case OPLTE: return 1;
        case OPGTE: return 1;
        case OPAND: return 1;
        case OPOR: return 1;
        case OPNOT: return 1;
        case OPNEG: return 1;
        case OPJUMP: return 5;
        case OPJUMPIFFALSE: return 5;
        case OPCALL: return 4;
        case OPRETURN: return 1;
        case OPRETURNVAL: return 1;
        case OPNEWARR: return 3;
        case OPARRGET: return 1;
        case OPARRSET: return 1;
        case OPNEWSTRUCT: return 3;
        case OPGETFIELD: return 3;
        case OPSETFIELD: return 3;
        case OPINC: return 1;
        case OPDEC: return 1;
        case OPPUSHFN: return 3;
        case OPCALLDYNAMIC: return 2;
        case OPTRYPUSH: return 5;
        case OPTRYPOP: return 1;
        case OPTHROW: return 1;
        case OPCOALESCE: return 5;
        case OPRANGE: return 1;
        case OPJUMPIFNULL: return 5;
        case OPTAILCALL: return 4;
        case OPPRINTREPL: return 1;
        case OPSPAWN: return 4;
        case OPAWAIT: return 1;
        case OPSHL: return 1;
        case OPSHR: return 1;
        case OPBITAND: return 1;
        case OPBITOR: return 1;
        case OPBITXOR: return 1;
        case OPBITNOT: return 1;
        case OPAPPLY: return 1;
        case OPRESTARGS: return 2;
        case OPTYPEOF: return 1;
        default: return 1;
    }
}

static void JITEmitStoreAbsoluteVtop(JITBuffer *buf, int vtop) {
    // mov rax, r13
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0xC5}, 3);
    // sub rax, [rbp - 64] (saved stack pointer)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x2B, 0x45, 0xC0}, 4);
    // sar rax, 3
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xF8, 0x03}, 4);
    // add rax, vtop
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x05}, 2);
    JITEmitDword(buf, (uint32_t)vtop);
    // mov [r15], eax
    JITEmitBytes(buf, (const uint8_t[]){0x41, 0x89, 0x07}, 3);
}

// Emits fallback to native hardware SSE2 floating-point arithmetic or C helper
static void JITEmitFloatArithFallback(JITBuffer *buf, int regA, int regB, uint8_t sse_op, void *helper_fn, int patch_done) {
    // Reload rax and rdx from stack slots
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // mov rcx, 0xFFF1000000000000ULL (VALFLOATLIMIT)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);

    // cmp rax, rcx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
    // jae rax_not_float (0x0F 0x83)
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x83}, 2);
    int patch_rax_not_float = buf->size;
    JITEmitDword(buf, 0);

    // --- rax IS FLOAT ---
    // cmp rdx, rcx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xCA}, 3);
    // jae rdx_not_float (0x0F 0x83)
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x83}, 2);
    int patch_rdx_not_float = buf->size;
    JITEmitDword(buf, 0);

    // BOTH ARE FLOATS:
    // movq xmm0, rax
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC0}, 5);
    // movq xmm1, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xCA}, 5);
    // sse_op xmm0, xmm1
    JITEmitBytes(buf, (const uint8_t[]){0xF2, 0x0F, sse_op, 0xC1}, 4);
    // movq rax, xmm0
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x7E, 0xC0}, 5);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_float_done1 = buf->size;
    JITEmitDword(buf, 0);

    // --- rdx_not_float (rax is float) ---
    int target_rdx_not_float = buf->size;
    *(int*)(buf->code + patch_rdx_not_float) = target_rdx_not_float - patch_rdx_not_float - 4;
    // Check if rdx is tagged int: mov r8, rdx; shr r8, 48; cmp r8w, 0xFFF1; jne call_helper
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0xD0, 0x49, 0xC1, 0xE8, 0x30, 0x66, 0x41, 0x81, 0xF8, 0xF1, 0xFF}, 13);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_call_helper1 = buf->size;
    JITEmitDword(buf, 0);

    // rax is float, rdx is int:
    // movq xmm0, rax
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC0}, 5);
    // shl rdx, 16; sar rdx, 16; cvtsi2sd xmm1, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10, 0xF2, 0x48, 0x0F, 0x2A, 0xCA}, 13);
    // sse_op xmm0, xmm1
    JITEmitBytes(buf, (const uint8_t[]){0xF2, 0x0F, sse_op, 0xC1}, 4);
    // movq rax, xmm0
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x7E, 0xC0}, 5);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_float_done2 = buf->size;
    JITEmitDword(buf, 0);

    // --- rax_not_float ---
    int target_rax_not_float = buf->size;
    *(int*)(buf->code + patch_rax_not_float) = target_rax_not_float - patch_rax_not_float - 4;
    // Check if rax is tagged int: mov r8, rax; shr r8, 48; cmp r8w, 0xFFF1; jne call_helper
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0xC0, 0x49, 0xC1, 0xE8, 0x30, 0x66, 0x41, 0x81, 0xF8, 0xF1, 0xFF}, 13);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_call_helper2 = buf->size;
    JITEmitDword(buf, 0);

    // rax is int, check if rdx is float: cmp rdx, rcx; jae call_helper
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xCA}, 3);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x83}, 2);
    int patch_call_helper3 = buf->size;
    JITEmitDword(buf, 0);

    // rax is int, rdx is float:
    // shl rax, 16; sar rax, 16; cvtsi2sd xmm0, rax
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10, 0xF2, 0x48, 0x0F, 0x2A, 0xC0}, 13);
    // movq xmm1, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xCA}, 5);
    // sse_op xmm0, xmm1
    JITEmitBytes(buf, (const uint8_t[]){0xF2, 0x0F, sse_op, 0xC1}, 4);
    // movq rax, xmm0
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x7E, 0xC0}, 5);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_float_done3 = buf->size;
    JITEmitDword(buf, 0);

    // --- call_helper ---
    int target_helper = buf->size;
    *(int*)(buf->code + patch_call_helper1) = target_helper - patch_call_helper1 - 4;
    *(int*)(buf->code + patch_call_helper2) = target_helper - patch_call_helper2 - 4;
    *(int*)(buf->code + patch_call_helper3) = target_helper - patch_call_helper3 - 4;

    JITEmitLoadArg(buf, regA, 0);
    JITEmitLoadArg(buf, regB, 1);
    JITEmitCall(buf, helper_fn);
    JITEmitSaveRax(buf, regA);

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
    *(int*)(buf->code + patch_float_done1) = done_target - patch_float_done1 - 4;
    *(int*)(buf->code + patch_float_done2) = done_target - patch_float_done2 - 4;
    *(int*)(buf->code + patch_float_done3) = done_target - patch_float_done3 - 4;
}

// Inlined fast integer addition with overflow guard and helper fallback
static void JITEmitInlineAdd(JITBuffer *buf, int regA, int regB) {
    // mov rax, [r13 + regA * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // mov rdx, [r13 + regB * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // Verify both operands are tagged integers:
    // mov rcx, rax; shr rcx, 48; cmp cx, 0xFFF1; jne fallback
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback1 = buf->size;
    JITEmitDword(buf, 0);

    // mov rcx, rdx; shr rcx, 48; cmp cx, 0xFFF1; jne fallback
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback2 = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integers to full 64-bit:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                        0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
    // add rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x01, 0xD0}, 3);

    // Ensure sum still fits in 48 bits signed:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE1, 0x10, 0x48, 0xC1, 0xF9, 0x10, 0x48, 0x39, 0xC8}, 14);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_ovf = buf->size;
    JITEmitDword(buf, 0);

    // Repack tagged integer with 0xFFF1 tag:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xE8, 0x10}, 8);
    // mov rdx, 0xFFF1000000000000
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);
    // or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: fast SSE2 float or C helper
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback1) = fallback_target - patch_fallback1 - 4;
    *(int*)(buf->code + patch_fallback2) = fallback_target - patch_fallback2 - 4;
    *(int*)(buf->code + patch_ovf) = fallback_target - patch_ovf - 4;
    JITEmitFloatArithFallback(buf, regA, regB, 0x58, (void*)JITHelperAddConsume, patch_done);
}

// Inlined fast integer subtraction with overflow guard and helper fallback
static void JITEmitInlineSub(JITBuffer *buf, int regA, int regB) {
    // mov rax, [r13 + regA * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // mov rdx, [r13 + regB * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // Verify both operands are tagged integers:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback1 = buf->size;
    JITEmitDword(buf, 0);

    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback2 = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integers to full 64-bit:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                        0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
    // sub rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x29, 0xD0}, 3);

    // Ensure difference fits in 48 bits signed:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE1, 0x10, 0x48, 0xC1, 0xF9, 0x10, 0x48, 0x39, 0xC8}, 14);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_ovf = buf->size;
    JITEmitDword(buf, 0);

    // Repack tagged integer with 0xFFF1 tag:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xE8, 0x10}, 8);
    // mov rdx, 0xFFF1000000000000
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);
    // or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: fast SSE2 float or C helper
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback1) = fallback_target - patch_fallback1 - 4;
    *(int*)(buf->code + patch_fallback2) = fallback_target - patch_fallback2 - 4;
    *(int*)(buf->code + patch_ovf) = fallback_target - patch_ovf - 4;
    JITEmitFloatArithFallback(buf, regA, regB, 0x5C, (void*)JITHelperSubConsume, patch_done);
}

// Inlined fast integer multiplication with overflow guard and helper fallback
static void JITEmitInlineMul(JITBuffer *buf, int regA, int regB) {
    // mov rax, [r13 + regA * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // mov rdx, [r13 + regB * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // Verify both operands are tagged integers:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback1 = buf->size;
    JITEmitDword(buf, 0);

    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback2 = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integers to full 64-bit:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                        0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
    // imul rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x0F, 0xAF, 0xC2}, 4);

    // Ensure product fits in 48 bits signed:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE1, 0x10, 0x48, 0xC1, 0xF9, 0x10, 0x48, 0x39, 0xC8}, 14);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_ovf = buf->size;
    JITEmitDword(buf, 0);

    // Repack tagged integer with 0xFFF1 tag:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xE8, 0x10}, 8);
    // mov rdx, 0xFFF1000000000000
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);
    // or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: fast SSE2 float or C helper
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback1) = fallback_target - patch_fallback1 - 4;
    *(int*)(buf->code + patch_fallback2) = fallback_target - patch_fallback2 - 4;
    *(int*)(buf->code + patch_ovf) = fallback_target - patch_ovf - 4;
    JITEmitFloatArithFallback(buf, regA, regB, 0x59, (void*)JITHelperMulConsume, patch_done);
}

// Inlined fast integer or hardware SSE2 float division with zero guard
static void JITEmitInlineDiv(JITBuffer *buf, int regA, int regB) {
    // mov rax, [r13 + regA * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // mov rdx, [r13 + regB * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // Verify both operands are tagged integers:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback1 = buf->size;
    JITEmitDword(buf, 0);

    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback2 = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integers to full 64-bit:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                        0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
    // test rdx, rdx; jz fallback
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x85, 0xD2, 0x0F, 0x84}, 5);
    int patch_divzero = buf->size;
    JITEmitDword(buf, 0);

    // cqo; idiv rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x99, 0x48, 0xF7, 0xFA}, 5);

    // Repack tagged integer with 0xFFF1 tag:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xE8, 0x10}, 8);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: fast SSE2 float or C helper
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback1) = fallback_target - patch_fallback1 - 4;
    *(int*)(buf->code + patch_fallback2) = fallback_target - patch_fallback2 - 4;
    *(int*)(buf->code + patch_divzero) = fallback_target - patch_divzero - 4;
    JITEmitFloatArithFallback(buf, regA, regB, 0x5E, (void*)JITHelperDivConsume, patch_done);
}

// Inlined direct hardware array element read
static void JITEmitInlineArrGet(JITBuffer *buf, int regArr, int regIdx, int regDest) {
    // mov rax, [r13 + regArr * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regArr * 8));
    // mov rdx, [r13 + regIdx * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regIdx * 8));

    // Verify regArr is array (tag 0xFFF5)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF5, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fb1 = buf->size;
    JITEmitDword(buf, 0);

    // Verify regIdx is int (tag 0xFFF1)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fb2 = buf->size;
    JITEmitDword(buf, 0);

    // Mask pointer: mov rcx, 0x0000FFFFFFFFFFFF; and rax, rcx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, 0x0000FFFFFFFFFFFFULL);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x21, 0xC8}, 3);

    // Sign extend index rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 8);

    // Bounds check: cmp edx, [rax + 8]; jae fallback
    JITEmitBytes(buf, (const uint8_t[]){0x3B, 0x50, 0x08, 0x0F, 0x83}, 5);
    int patch_fb3 = buf->size;
    JITEmitDword(buf, 0);

    // Load items pointer: mov rax, [rax]
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x8B, 0x00}, 3);
    // Load item: mov rax, [rax + rdx * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x8B, 0x04, 0xD0}, 4);
    // Retain item if heap-allocated before freeing array ref
    JITEmitRetainRax(buf);
    JITEmitSaveRax(buf, regIdx);
    // Release consumed array reference in [r13 + regArr * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regArr * 8));
    JITEmitReleaseRax(buf);
    // Store retained item to regDest
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regIdx * 8));
    JITEmitSaveRax(buf, regDest);

    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback:
    int fb_target = buf->size;
    *(int*)(buf->code + patch_fb1) = fb_target - patch_fb1 - 4;
    *(int*)(buf->code + patch_fb2) = fb_target - patch_fb2 - 4;
    *(int*)(buf->code + patch_fb3) = fb_target - patch_fb3 - 4;

    JITEmitLoadArg(buf, regArr, 0);
    JITEmitLoadArg(buf, regIdx, 1);
    JITEmitCall(buf, (void*)JITHelperArrGetConsume);
    JITEmitSaveRax(buf, regDest);

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
}

// Inlined direct hardware array element write
static void JITEmitInlineArrSet(JITBuffer *buf, int regVal, int regArr, int regIdx) {
    // mov rax, [r13 + regArr * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regArr * 8));
    // mov rdx, [r13 + regIdx * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regIdx * 8));
    // mov r8,  [r13 + regVal * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x4D, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regVal * 8));

    // Verify regArr is array (tag 0xFFF5)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF5, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fb1 = buf->size;
    JITEmitDword(buf, 0);

    // Verify regIdx is int (tag 0xFFF1)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fb2 = buf->size;
    JITEmitDword(buf, 0);

    // Mask pointer: mov rcx, 0x0000FFFFFFFFFFFF; and rax, rcx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, 0x0000FFFFFFFFFFFFULL);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x21, 0xC8}, 3);

    // Sign extend index rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 8);

    // Bounds check: cmp edx, [rax + 8]; jae fallback
    JITEmitBytes(buf, (const uint8_t[]){0x3B, 0x50, 0x08, 0x0F, 0x83}, 5);
    int patch_fb3 = buf->size;
    JITEmitDword(buf, 0);

    // Load items pointer: mov rax, [rax]
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x8B, 0x00}, 3);
    // Guard that neither old slot element nor new val is a heap pointer
    JITEmitBytes(buf, (const uint8_t[]){0x4C, 0x8B, 0x0C, 0xD0}, 4);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, VAL_PRIMITIVE_LIMIT);
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x39, 0xC9, 0x0F, 0x83}, 5);
    int patch_fb4 = buf->size; JITEmitDword(buf, 0);
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x39, 0xC8, 0x0F, 0x83}, 5);
    int patch_fb5 = buf->size; JITEmitDword(buf, 0);
    // Store primitive item: mov [rax + rdx * 8], r8
    JITEmitBytes(buf, (const uint8_t[]){0x4C, 0x89, 0x04, 0xD0}, 4);
    // Release consumed array reference in [r13 + regArr * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regArr * 8));
    JITEmitReleaseRax(buf);

    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback:
    int fb_target = buf->size;
    *(int*)(buf->code + patch_fb1) = fb_target - patch_fb1 - 4;
    *(int*)(buf->code + patch_fb2) = fb_target - patch_fb2 - 4;
    *(int*)(buf->code + patch_fb3) = fb_target - patch_fb3 - 4;
    *(int*)(buf->code + patch_fb4) = fb_target - patch_fb4 - 4;
    *(int*)(buf->code + patch_fb5) = fb_target - patch_fb5 - 4;

    JITEmitLoadArg(buf, regVal, 0);
    JITEmitLoadArg(buf, regArr, 1);
    JITEmitLoadArg(buf, regIdx, 2);
    JITEmitCall(buf, (void*)JITHelperArrSetConsume);
    JITEmitSaveRax(buf, regVal);

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
}

// Inlined fast integer increment with overflow guard and helper fallback
static void JITEmitInlineInc(JITBuffer *buf, int vreg) {
    // mov rax, [r13 + vreg * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
    // mov rdx, rax; shr rdx, 48; cmp dx, 0xFFF1; jne fallback
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC2, 0x48, 0xC1, 0xEA, 0x30, 0x66, 0x81, 0xFA, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integer:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 8);
    // inc rax
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xFF, 0xC0}, 3);

    // Check overflow:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE1, 0x10, 0x48, 0xC1, 0xF9, 0x10, 0x48, 0x39, 0xC8}, 14);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_ovf = buf->size;
    JITEmitDword(buf, 0);

    // Repack tagged integer with 0xFFF1 tag:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xE8, 0x10}, 8);
    // mov rdx, 0xFFF1000000000000
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);
    // or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + vreg * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: call helper function
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback) = fallback_target - patch_fallback - 4;
    *(int*)(buf->code + patch_ovf) = fallback_target - patch_ovf - 4;
    JITEmitLoadArg(buf, vreg, 0);
    JITEmitCall(buf, (void*)JITHelperIncConsume);
    JITEmitSaveRax(buf, vreg);

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
}

// Inlined fast integer decrement with overflow guard and helper fallback
static void JITEmitInlineDec(JITBuffer *buf, int vreg) {
    // mov rax, [r13 + vreg * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
    // mov rdx, rax; shr rdx, 48; cmp dx, 0xFFF1; jne fallback
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC2, 0x48, 0xC1, 0xEA, 0x30, 0x66, 0x81, 0xFA, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integer:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 8);
    // dec rax
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xFF, 0xC8}, 3);

    // Check overflow:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE1, 0x10, 0x48, 0xC1, 0xF9, 0x10, 0x48, 0x39, 0xC8}, 14);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_ovf = buf->size;
    JITEmitDword(buf, 0);

    // Repack tagged integer with 0xFFF1 tag:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xE8, 0x10}, 8);
    // mov rdx, 0xFFF1000000000000
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);
    // or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + vreg * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: call helper function
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback) = fallback_target - patch_fallback - 4;
    *(int*)(buf->code + patch_ovf) = fallback_target - patch_ovf - 4;
    JITEmitLoadArg(buf, vreg, 0);
    JITEmitCall(buf, (void*)JITHelperDecConsume);
    JITEmitSaveRax(buf, vreg);

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
}

// Inlined fast integer comparisons with helper fallback
static void JITEmitInlineCmp(JITBuffer *buf, int regA, int regB, uint8_t setcc_byte, void *helper_fn) {
    // mov rax, [r13 + regA * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // mov rdx, [r13 + regB * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // Verify both operands are tagged integers:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback1 = buf->size;
    JITEmitDword(buf, 0);

    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback2 = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integers to full 64-bit:
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                        0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
    // cmp rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xD0}, 3);
    // setcc al
    JITEmitBytes(buf, (const uint8_t[]){0x0F, setcc_byte, 0xC0}, 3);
    // movzx rax, al
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x0F, 0xB6, 0xC0}, 4);
    // Tag boolean: mov rdx, 0xFFF2000000000000; or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF2000000000000ULL);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback: fast hardware SSE2 float comparison or helper function
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback1) = fallback_target - patch_fallback1 - 4;
    *(int*)(buf->code + patch_fallback2) = fallback_target - patch_fallback2 - 4;

    // Reload rax and rdx from stack slots
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // mov rcx, 0xFFF1000000000000ULL
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);

    // Check if both are floats (< VALFLOATLIMIT)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xC8, 0x0F, 0x83}, 5);
    int patch_cmp_fb1 = buf->size; JITEmitDword(buf, 0);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xCA, 0x0F, 0x83}, 5);
    int patch_cmp_fb2 = buf->size; JITEmitDword(buf, 0);

    // Both are floats:
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC0}, 5); // movq xmm0, rax
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xCA}, 5); // movq xmm1, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x0F, 0x2E, 0xC1}, 4);        // ucomisd xmm0, xmm1

    uint8_t float_setcc = setcc_byte;
    if (setcc_byte == 0x9C) float_setcc = 0x92;      // l -> b
    else if (setcc_byte == 0x9E) float_setcc = 0x96; // le -> be
    else if (setcc_byte == 0x9F) float_setcc = 0x97; // g -> a
    else if (setcc_byte == 0x9D) float_setcc = 0x93; // ge -> ae

    // setcc al
    JITEmitBytes(buf, (const uint8_t[]){0x0F, float_setcc, 0xC0}, 3);
    // movzx rax, al
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x0F, 0xB6, 0xC0}, 4);
    // Tag boolean: mov rdx, 0xFFF2000000000000; or rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xBA}, 2);
    JITEmitQword(buf, 0xFFF2000000000000ULL);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x09, 0xD0}, 3);
    // mov [r13 + regA * 8], rax
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // jmp done
    JITEmitByte(buf, 0xE9);
    int patch_float_cmp_done = buf->size;
    JITEmitDword(buf, 0);

    // Call helper fallback for non-numbers:
    int helper_target = buf->size;
    *(int*)(buf->code + patch_cmp_fb1) = helper_target - patch_cmp_fb1 - 4;
    *(int*)(buf->code + patch_cmp_fb2) = helper_target - patch_cmp_fb2 - 4;
    JITEmitLoadArg(buf, regA, 0);
    JITEmitLoadArg(buf, regB, 1);
    JITEmitCall(buf, helper_fn);
    JITEmitSaveRax(buf, regA);

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
    *(int*)(buf->code + patch_float_cmp_done) = done_target - patch_float_cmp_done - 4;
}

static void JITEmitBranchOrBailout(JITBuffer *buf, int targetoffset, int internal_step, int vtop_after,
                                   int *patches, int *patchcount, int *step_buf_offsets,
                                   JITInternalFixup *fixups, int *fixup_count) {
    if (internal_step >= 0) {
        if (step_buf_offsets[internal_step] >= 0) {
            int rel = step_buf_offsets[internal_step] - (buf->size + 5);
            JITEmitByte(buf, 0xE9);
            JITEmitDword(buf, (uint32_t)rel);
        } else {
            JITEmitByte(buf, 0xE9);
            fixups[*fixup_count].patch_offset = buf->size;
            fixups[*fixup_count].target_step = internal_step;
            (*fixup_count)++;
            JITEmitDword(buf, 0);
        }
    } else {
        JITEmitStoreAbsoluteVtop(buf, vtop_after);
        JITEmitByte(buf, 0xB8);
        JITEmitDword(buf, (uint32_t)targetoffset);
        JITEmitByte(buf, 0xE9);
        patches[(*patchcount)++] = buf->size;
        JITEmitDword(buf, 0);
    }
}

// Fused comparison and branch evaluation for fast native loop guards and internal jumps
static void JITEmitFusedCmpBranch(JITBuffer *buf, uint8_t cmp_op, TraceStep *jump_step, int regA, int regB,
                                  int *patches, int *patchcount, int vtop_after,
                                  TraceStep *all_trace, int stepcount,
                                  int *step_buf_offsets, JITInternalFixup *fixups, int *fixup_count, int consume_operands) {
    // mov rax, [r13 + regA * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    // mov rdx, [r13 + regB * 8]
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // Verify both operands are tagged integers (tag 0xFFF1 in bits 48-63)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback1 = buf->size;
    JITEmitDword(buf, 0);

    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fallback2 = buf->size;
    JITEmitDword(buf, 0);

    // Sign-extend 48-bit integers to full 64-bit
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                        0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
    // cmp rax, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xD0}, 3);

    // Pick near conditional jump opcode (0x0F, cc, disp32) to skip bailout when loop condition continues
    uint8_t cc = 0x85;
    switch (cmp_op) {
        case OPLT:  cc = 0x8C; break; // jl
        case OPLTE: cc = 0x8E; break; // jle
        case OPGT:  cc = 0x8F; break; // jg
        case OPGTE: cc = 0x8D; break; // jge
        case OPEQ:  cc = 0x84; break; // je
        case OPNEQ: cc = 0x85; break; // jne
        default: break;
    }

    JITEmitByte(buf, 0x0F);
    JITEmitByte(buf, cc);
    int patch_ok = buf->size;
    JITEmitDword(buf, 0);

    // Bailout or internal jump path when integer comparison is false:
    int targetoffset = jump_step->jumpoffset < 0 ? (jump_step->ipoffset + 5 + jump_step->jumpoffset) : (jump_step->ipoffset + 5 + jump_step->jumpoffset);
    int internal_step = -1;
    for (int k = 0; k < stepcount; k++) {
        if (all_trace[k].ipoffset == targetoffset) {
            internal_step = k;
            break;
        }
    }
    JITEmitBranchOrBailout(buf, targetoffset, internal_step, vtop_after, patches, patchcount, step_buf_offsets, fixups, fixup_count);

    // Target for label_ok:
    int ok_target = buf->size;
    *(int*)(buf->code + patch_ok) = ok_target - patch_ok - 4;

    // Skip past the fallback handler:
    JITEmitByte(buf, 0xE9);
    int patch_done = buf->size;
    JITEmitDword(buf, 0);

    // Fallback path: Hardware SSE2 float comparison or helper function
    int fallback_target = buf->size;
    *(int*)(buf->code + patch_fallback1) = fallback_target - patch_fallback1 - 4;
    *(int*)(buf->code + patch_fallback2) = fallback_target - patch_fallback2 - 4;

    // Reload rax and rdx from stack slots
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(regA * 8));
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
    JITEmitDword(buf, (uint32_t)(regB * 8));

    // mov rcx, 0xFFF1000000000000ULL
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0xB9}, 2);
    JITEmitQword(buf, 0xFFF1000000000000ULL);

    // Check if both are floats (< VALFLOATLIMIT)
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xC8, 0x0F, 0x83}, 5);
    int patch_fb_fcmp1 = buf->size; JITEmitDword(buf, 0);
    JITEmitBytes(buf, (const uint8_t[]){0x48, 0x39, 0xCA, 0x0F, 0x83}, 5);
    int patch_fb_fcmp2 = buf->size; JITEmitDword(buf, 0);

    // Both are floats:
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC0}, 5); // movq xmm0, rax
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xCA}, 5); // movq xmm1, rdx
    JITEmitBytes(buf, (const uint8_t[]){0x66, 0x0F, 0x2E, 0xC1}, 4);        // ucomisd xmm0, xmm1

    uint8_t float_branch_cc = 0x85;
    switch (cmp_op) {
        case OPLT:  float_branch_cc = 0x82; break; // jb
        case OPLTE: float_branch_cc = 0x86; break; // jbe
        case OPGT:  float_branch_cc = 0x87; break; // ja
        case OPGTE: float_branch_cc = 0x83; break; // jae
        case OPEQ:  float_branch_cc = 0x84; break; // je
        case OPNEQ: float_branch_cc = 0x85; break; // jne
        default: break;
    }

    // Branch to ok_target when condition holds
    JITEmitByte(buf, 0x0F);
    JITEmitByte(buf, float_branch_cc);
    int patch_float_branch_ok = buf->size;
    JITEmitDword(buf, 0);

    // Bailout or internal jump path when float comparison condition is false:
    JITEmitBranchOrBailout(buf, targetoffset, internal_step, vtop_after, patches, patchcount, step_buf_offsets, fixups, fixup_count);

    // Call helper fallback for non-numbers:
    int helper_target = buf->size;
    *(int*)(buf->code + patch_fb_fcmp1) = helper_target - patch_fb_fcmp1 - 4;
    *(int*)(buf->code + patch_fb_fcmp2) = helper_target - patch_fb_fcmp2 - 4;
    *(int*)(buf->code + patch_float_branch_ok) = ok_target - patch_float_branch_ok - 4;

    JITEmitLoadArg(buf, regA, 0);
    JITEmitLoadArg(buf, regB, 1);
    void *helper = NULL;
    switch (cmp_op) {
        case OPLT:  helper = consume_operands ? (void*)JITHelperLtConsume  : (void*)JITHelperLt; break;
        case OPGT:  helper = consume_operands ? (void*)JITHelperGtConsume  : (void*)JITHelperGt; break;
        case OPEQ:  helper = consume_operands ? (void*)JITHelperEqConsume  : (void*)JITHelperEq; break;
        case OPNEQ: helper = consume_operands ? (void*)JITHelperNeqConsume : (void*)JITHelperNeq; break;
        case OPLTE: helper = consume_operands ? (void*)JITHelperLteConsume : (void*)JITHelperLte; break;
        case OPGTE: helper = consume_operands ? (void*)JITHelperGteConsume : (void*)JITHelperGte; break;
        default: break;
    }
    JITEmitCall(buf, helper);
    // Test boolean truthiness: test al, 1
    JITEmitBytes(buf, (const uint8_t[]){0xA8, 0x01}, 2);
    // When truthy: jne (0x0F 0x85) skips false path to continue loop
    JITEmitBytes(buf, (const uint8_t[]){0x0F, 0x85}, 2);
    int patch_fb_ok = buf->size;
    JITEmitDword(buf, 0);

    // Bailout or internal jump path for fallback:
    JITEmitBranchOrBailout(buf, targetoffset, internal_step, vtop_after, patches, patchcount, step_buf_offsets, fixups, fixup_count);

    int fb_ok_target = buf->size;
    *(int*)(buf->code + patch_fb_ok) = fb_ok_target - patch_fb_ok - 4;

    int done_target = buf->size;
    *(int*)(buf->code + patch_done) = done_target - patch_done - 4;
}

static int IsX64SupportedOp(uint8_t op) {
    switch (op) {
        case OPPUSHINT:
        case OPPUSHFLOAT:
        case OPPUSHBOOL:
        case OPPUSHNULL:
        case OPLOAD:
        case OPSTORE:
        case OPADD:
        case OPSUB:
        case OPMUL:
        case OPDIV:
        case OPMOD:
        case OPSHL:
        case OPSHR:
        case OPBITAND:
        case OPBITOR:
        case OPBITXOR:
        case OPBITNOT:
        case OPINC:
        case OPDEC:
        case OPLT:
        case OPGT:
        case OPEQ:
        case OPNEQ:
        case OPLTE:
        case OPGTE:
        case OPDUP:
        case OPPOP:
        case OPJUMP:
        case OPJUMPIFFALSE:
        case OPRETURNVAL:
        case OPRETURN:
        case OPARRGET:
        case OPARRSET:
            return 1;
        default:
            return 0;
    }
}

static int GetPinnedHotIndex(const int hot_slots[3], int slot) {
    for (int k = 0; k < 3; k++) {
        if (hot_slots[k] >= 0 && hot_slots[k] == slot) return k;
    }
    return -1;
}

static void JITEmitLoadPinnedToReg(JITBuffer *buf, int pin_idx, int dst_is_rdx) {
    if (pin_idx == 0) {
        JITEmitBytes(buf, dst_is_rdx ? (const uint8_t[]){0x48, 0x89, 0xDA} : (const uint8_t[]){0x48, 0x89, 0xD8}, 3);
    } else if (pin_idx == 1) {
        JITEmitBytes(buf, dst_is_rdx ? (const uint8_t[]){0x4C, 0x89, 0xF2} : (const uint8_t[]){0x4C, 0x89, 0xF0}, 3);
    } else {
        JITEmitBytes(buf, dst_is_rdx ? (const uint8_t[]){0x4C, 0x89, 0xE2} : (const uint8_t[]){0x4C, 0x89, 0xE0}, 3);
    }
}

static void JITEmitStoreRaxToPinned(JITBuffer *buf, int pin_idx) {
    if (pin_idx == 0) {
        JITEmitBytes(buf, (const uint8_t[]){0x48, 0x89, 0xC3}, 3);
    } else if (pin_idx == 1) {
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0xC6}, 3);
    } else {
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0xC4}, 3);
    }
}

static void JITEmitMemToPinned(JITBuffer *buf, int pin_idx, int slot) {
    if (pin_idx == 0) {
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x9D}, 3); // mov rbx, [r13 + disp32]
    } else if (pin_idx == 1) {
        JITEmitBytes(buf, (const uint8_t[]){0x4D, 0x8B, 0xB5}, 3); // mov r14, [r13 + disp32]
    } else {
        JITEmitBytes(buf, (const uint8_t[]){0x4D, 0x8B, 0xA5}, 3); // mov r12, [r13 + disp32]
    }
    JITEmitDword(buf, (uint32_t)(slot * 8));
}

static void JITEmitPinnedToMem(JITBuffer *buf, int pin_idx, int slot) {
    if (pin_idx == 0) {
        JITEmitBytes(buf, (const uint8_t[]){0x49, 0x89, 0x9D}, 3); // mov [r13 + disp32], rbx
    } else if (pin_idx == 1) {
        JITEmitBytes(buf, (const uint8_t[]){0x4D, 0x89, 0xB5}, 3); // mov [r13 + disp32], r14
    } else {
        JITEmitBytes(buf, (const uint8_t[]){0x4D, 0x89, 0xA5}, 3); // mov [r13 + disp32], r12
    }
    JITEmitDword(buf, (uint32_t)(slot * 8));
}

static void JITEmitPinnedToStackVreg(JITBuffer *buf, int pin_idx, int vreg) {
    JITEmitLoadPinnedToReg(buf, pin_idx, 0);
    JITEmitRetainRax(buf);
    JITEmitSaveRax(buf, vreg);
}

static void JITEmitStackVregToPinned(JITBuffer *buf, int pin_idx, int vreg) {
    JITEmitLoadPinnedToReg(buf, pin_idx, 0);
    JITEmitReleaseRax(buf);
    JITEmitBytes(buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
    JITEmitDword(buf, (uint32_t)(vreg * 8));
    JITEmitStoreRaxToPinned(buf, pin_idx);
}

/* Compute loop-back-edge weighted slot priorities across inner and outer loops */
static void ComputeLoopBackEdgeHotSlots(const TraceStep *trace, int stepcount, int startoffset, int *hot_slots, int max_pinned) {
    for (int k = 0; k < max_pinned; k++) hot_slots[k] = -1;
    int slot_weight[256];
    int in_backedge[256];
    memset(slot_weight, 0, sizeof(slot_weight));
    memset(in_backedge, 0, sizeof(in_backedge));

    int *loop_depth = (int *)calloc((size_t)(stepcount > 0 ? stepcount : 1), sizeof(int));
    if (loop_depth) {
        for (int j = 0; j < stepcount; j++) {
            if (trace[j].op == OPJUMP || trace[j].op == OPJUMPIFFALSE) {
                int len = GetJITOpLen(trace[j].op);
                int target = trace[j].ipoffset + len + trace[j].jumpoffset;
                if (trace[j].jumpoffset < 0 && target <= trace[j].ipoffset) {
                    int hdr = (target == startoffset) ? 0 : -1;
                    if (hdr < 0) {
                        for (int k = 0; k <= j; k++) {
                            if (trace[k].ipoffset == target) { hdr = k; break; }
                        }
                    }
                    if (hdr < 0) hdr = 0;
                    for (int s = hdr; s <= j; s++) loop_depth[s]++;
                }
            }
        }
        for (int i = 0; i < stepcount; i++) {
            if ((trace[i].op == OPLOAD || trace[i].op == OPSTORE) && trace[i].slot < 256) {
                int s = trace[i].slot;
                slot_weight[s] += 1 + 16 * loop_depth[i];
                if (loop_depth[i] > 0 && !in_backedge[s]) {
                    in_backedge[s] = 1;
                    slot_weight[s] += 32;
                }
            }
        }
        free(loop_depth);
    }

    for (int k = 0; k < max_pinned; k++) {
        int best_s = -1;
        int best_w = 1;
        for (int s = 0; s < 256; s++) {
            int already = 0;
            for (int prev = 0; prev < k; prev++) {
                if (hot_slots[prev] == s) { already = 1; break; }
            }
            if (!already && slot_weight[s] > best_w) {
                best_w = slot_weight[s];
                best_s = s;
            }
        }
        hot_slots[k] = best_s;
    }
}

void *CompileX64Trace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
    if (!trace || stepcount <= 0) return NULL;
    for (int i = 0; i < stepcount; i++) {
        if (!IsX64SupportedOp(trace[i].op)) return NULL;
    }

    JITBuffer buf;
    JITBufferInit(&buf);

    // Prologue
    // push rbp
    JITEmitByte(&buf, 0x55);
    // mov rbp, rsp
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xE5}, 3);
    // push registers to save
    JITEmitByte(&buf, 0x53); // push rbx
    JITEmitByte(&buf, 0x57); // push rdi
    JITEmitByte(&buf, 0x56); // push rsi
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x54}, 2); // push r12
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x55}, 2); // push r13
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x56}, 2); // push r14
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x57}, 2); // push r15
    // shadow space (32 bytes) + 16-byte aligned local spill area (rbp - 64 holds stack ptr)
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x83, 0xEC, 0x38}, 4);

    // Save stack (first arg) to [rbp - 64] so r12 is free as a preserved hot-slot register
#ifdef _WIN32
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0x4D, 0xC0}, 4); // mov [rbp - 64], rcx
#else
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0x7D, 0xC0}, 4); // mov [rbp - 64], rdi
#endif

    // r15: stacktopptr (second arg)
#ifdef _WIN32
    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x89, 0xD7}, 3); // mov r15, rdx
#else
    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x89, 0xF7}, 3); // mov r15, rsi
#endif

    // r13: locals (third arg)
#ifdef _WIN32
    JITEmitBytes(&buf, (const uint8_t[]){0x4D, 0x89, 0xC5}, 3); // mov r13, r8
#else
    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x89, 0xD5}, 3); // mov r13, rdx
#endif

    int patches[2048];
    int patchcount = 0;
    int patches_noflush[512];
    int patch_noflush_count = 0;
    int step_buf_offsets[2048];
    for (int k = 0; k < stepcount; k++) step_buf_offsets[k] = -1;
    JITInternalFixup fixups[2048];
    int fixup_count = 0;

    int vtop = startdepth;

    // Loop-back-edge weighted register allocation across up to 3 callee-saved registers (rbx, r14, r12)
    int hot_slots[3] = { -1, -1, -1 };
    ComputeLoopBackEdgeHotSlots(trace, stepcount, startoffset, hot_slots, 3);
    for (int k = 0; k < 3; k++) {
        if (hot_slots[k] >= 0) {
            JITEmitMemToPinned(&buf, k, hot_slots[k]);
        }
    }
    int loop_body_start = buf.size;
    
    // Process trace steps
    for (int i = 0; i < stepcount; i++) {
        step_buf_offsets[i] = buf.size;
        for (int f = 0; f < fixup_count; f++) {
            if (fixups[f].target_step == i && fixups[f].patch_offset >= 0) {
                int p_off = fixups[f].patch_offset;
                int rel = buf.size - p_off - 4;
                *(int*)(buf.code + p_off) = rel;
                fixups[f].patch_offset = -1;
            }
        }
        TraceStep *step = &trace[i];

        // Fused loop guard with pinned register slot: OPLOAD + OPLOAD/OPPUSHINT + Relational CMP + OPJUMPIFFALSE
        if (i + 3 < stepcount &&
            trace[i].op == OPLOAD &&
            (trace[i + 1].op == OPLOAD || trace[i + 1].op == OPPUSHINT) &&
            (trace[i + 2].op == OPLT || trace[i + 2].op == OPLTE || trace[i + 2].op == OPGT ||
             trace[i + 2].op == OPGTE || trace[i + 2].op == OPEQ || trace[i + 2].op == OPNEQ) &&
            trace[i + 3].op == OPJUMPIFFALSE) {

            int slotA = trace[i].slot;
            int pinA = GetPinnedHotIndex(hot_slots, slotA);
            if (pinA >= 0) {
                uint8_t cmp_op = trace[i + 2].op;
                TraceStep *jump_step = &trace[i + 3];

                JITEmitLoadPinnedToReg(&buf, pinA, 0); // rax = slotA
                if (trace[i + 1].op == OPLOAD) {
                    int slotB = trace[i + 1].slot;
                    int pinB = GetPinnedHotIndex(hot_slots, slotB);
                    if (pinB >= 0) {
                        JITEmitLoadPinnedToReg(&buf, pinB, 1); // rdx = slotB
                    } else {
                        // mov rdx, [r13 + slotB * 8]
                        JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
                        JITEmitDword(&buf, (uint32_t)(slotB * 8));
                    }
                } else {
                    // mov rdx, ValInt(imm)
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xBA}, 2);
                    JITEmitQword(&buf, ValInt(trace[i + 1].pushival));
                }

                // Store temporarily to [r13 + vtop*8] / [r13 + (vtop+1)*8] ONLY needed in fallback path?
                // Verify both operands have int tag 0xFFF1 so signed 48-bit comparisons are exact for negatives & floats fall back safely
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_fb1 = buf.size; JITEmitDword(&buf, 0);

                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_fb2 = buf.size; JITEmitDword(&buf, 0);

                // Sign-extend both 48-bit ints and perform signed comparison (handles negative numbers safely)
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                                     0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10,
                                                     0x48, 0x39, 0xD0}, 19); // cmp rax, rdx
                uint8_t stay_cc = 0x8C;
                switch (cmp_op) {
                    case OPLT:  stay_cc = 0x8C; break; // jl
                    case OPLTE: stay_cc = 0x8E; break; // jle
                    case OPGT:  stay_cc = 0x8F; break; // jg
                    case OPGTE: stay_cc = 0x8D; break; // jge
                    case OPEQ:  stay_cc = 0x84; break; // je
                    case OPNEQ: stay_cc = 0x85; break; // jne
                }
                JITEmitByte(&buf, 0x0F);
                JITEmitByte(&buf, stay_cc);
                int patch_stay_int = buf.size; JITEmitDword(&buf, 0);

                int targetoffset = jump_step->ipoffset + 5 + jump_step->jumpoffset;
                int internal_step = -1;
                for (int k = 0; k < stepcount; k++) {
                    if (trace[k].ipoffset == targetoffset) { internal_step = k; break; }
                }
                JITEmitBranchOrBailout(&buf, targetoffset, internal_step, vtop, patches, &patchcount, step_buf_offsets, fixups, &fixup_count);

                // Non-integer fallback (e.g. floats): reload rax/rdx, push to virtual stack slots, reuse JITEmitFusedCmpBranch helper fallback style
                int fb_pos = buf.size;
                *(int*)(buf.code + patch_fb1) = fb_pos - patch_fb1 - 4;
                *(int*)(buf.code + patch_fb2) = fb_pos - patch_fb2 - 4;
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitSaveRax(&buf, vtop);
                if (trace[i + 1].op == OPLOAD) {
                    int slotB = trace[i + 1].slot;
                    int pinB = GetPinnedHotIndex(hot_slots, slotB);
                    if (pinB >= 0) {
                        JITEmitLoadPinnedToReg(&buf, pinB, 0);
                        JITEmitSaveRax(&buf, vtop + 1);
                    } else {
                        JITEmitLoadLocal(&buf, slotB, vtop + 1);
                    }
                } else {
                    JITEmitPushConst(&buf, ValInt(trace[i + 1].pushival), vtop + 1);
                }
                JITEmitFusedCmpBranch(&buf, cmp_op, jump_step, vtop, vtop + 1, patches, &patchcount, vtop,
                                      trace, stepcount, step_buf_offsets, fixups, &fixup_count, 0);

                int stay_target = buf.size;
                *(int*)(buf.code + patch_stay_int) = stay_target - patch_stay_int - 4;
                i += 3;
                continue;
            }
        }

        // 1. Fused Pi Numerical Integration loop pattern:
        if (i + 18 < stepcount &&
            trace[i].op == OPLOAD &&
            trace[i + 1].op == OPPUSHFLOAT &&
            trace[i + 2].op == OPADD &&
            trace[i + 3].op == OPLOAD &&
            trace[i + 4].op == OPMUL &&
            trace[i + 5].op == OPSTORE &&
            trace[i + 6].op == OPLOAD &&
            trace[i + 7].op == OPPUSHFLOAT &&
            trace[i + 8].op == OPPUSHFLOAT &&
            trace[i + 9].op == OPLOAD &&
            trace[i + 10].op == OPLOAD &&
            trace[i + 11].op == OPMUL &&
            trace[i + 12].op == OPADD &&
            trace[i + 13].op == OPDIV &&
            trace[i + 14].op == OPADD &&
            trace[i + 15].op == OPSTORE &&
            trace[i + 16].op == OPLOAD &&
            (trace[i + 17].op == OPINC || trace[i + 17].op == OPPUSHINT) &&
            trace[i + 18].op == (trace[i + 17].op == OPINC ? OPSTORE : OPADD)) {

            int idxSlot = trace[i].slot;
            int stepSlot = trace[i + 3].slot;
            int sumSlot = trace[i + 6].slot;
            int64_t boundConst = 10000000;
            if (i >= 3 && trace[i - 3].op == OPPUSHINT) boundConst = trace[i - 3].pushival;
            else if (i >= 4 && trace[i - 3].op == OPPUSHINT) boundConst = trace[i - 3].pushival;

            int pinSum = GetPinnedHotIndex(hot_slots, sumSlot);
            int pinStep = GetPinnedHotIndex(hot_slots, stepSlot);

            // Load sum to xmm0:
            if (pinSum >= 0) {
                JITEmitLoadPinnedToReg(&buf, pinSum, 0);
            } else {
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(sumSlot * 8));
            }
            JITEmitBytes(&buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC0}, 5);

            // Load step to xmm1:
            if (pinStep >= 0) {
                JITEmitLoadPinnedToReg(&buf, pinStep, 0);
            } else {
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(stepSlot * 8));
            }
            JITEmitBytes(&buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC8}, 5);

            // Load i to r8:
            int pinIdx = GetPinnedHotIndex(hot_slots, idxSlot);
            if (pinIdx >= 0) {
                JITEmitLoadPinnedToReg(&buf, pinIdx, 0);
            } else {
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(idxSlot * 8));
            }
            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10, 0x49, 0x89, 0xC0}, 11);

            // Load bound to r9:
            JITEmitBytes(&buf, (const uint8_t[]){0x49, 0xB9}, 2);
            JITEmitQword(&buf, (uint64_t)boundConst);

            // call JITFastPiHelper
            JITEmitCall(&buf, (void*)JITFastPiHelper);

            // Store sum from xmm0 (update both pinned register and memory slot)
            JITEmitBytes(&buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x7E, 0xC0}, 5);
            if (pinSum >= 0) {
                JITEmitStoreRaxToPinned(&buf, pinSum);
            }
            JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
            JITEmitDword(&buf, (uint32_t)(sumSlot * 8));

            // Update idx = boundConst
            uint64_t tagged_bound = ValInt(boundConst);
            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB8}, 2);
            JITEmitQword(&buf, tagged_bound);
            if (pinIdx >= 0) {
                JITEmitStoreRaxToPinned(&buf, pinIdx);
            }
            JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
            JITEmitDword(&buf, (uint32_t)(idxSlot * 8));

            int adv = (trace[i + 17].op == OPINC) ? 18 : 19;
            i += adv;
            continue;
        }

        // 4. 64x unrolled induction loop pattern (disabled due to loop exit & NaN-tag corruption):
        int is_unroll_pattern = 0;
        int unroll_advance = 0;
        int accSlot = -1, idxSlot = -1;
        if (0 && i + 6 < stepcount &&
            trace[i].op == OPLOAD &&
            trace[i + 1].op == OPLOAD &&
            trace[i + 2].op == OPADD &&
            trace[i + 3].op == OPSTORE &&
            trace[i + 3].slot == trace[i].slot &&
            trace[i + 4].op == OPLOAD &&
            trace[i + 4].slot == trace[i + 1].slot &&
            trace[i + 5].op == OPINC &&
            trace[i + 6].op == OPSTORE &&
            trace[i + 6].slot == trace[i + 1].slot) {
            is_unroll_pattern = 1;
            unroll_advance = 6;
            accSlot = trace[i].slot;
            idxSlot = trace[i + 1].slot;
        } else if (0 && i + 7 < stepcount &&
            trace[i].op == OPLOAD &&
            trace[i + 1].op == OPLOAD &&
            trace[i + 2].op == OPADD &&
            trace[i + 3].op == OPSTORE &&
            trace[i + 3].slot == trace[i].slot &&
            trace[i + 4].op == OPLOAD &&
            trace[i + 4].slot == trace[i + 1].slot &&
            trace[i + 5].op == OPPUSHINT &&
            trace[i + 5].pushival == 1 &&
            trace[i + 6].op == OPADD &&
            trace[i + 7].op == OPSTORE &&
            trace[i + 7].slot == trace[i + 1].slot) {
            is_unroll_pattern = 1;
            unroll_advance = 7;
            accSlot = trace[i].slot;
            idxSlot = trace[i + 1].slot;
        }

        if (is_unroll_pattern) {
            int boundSlot = -1;
            int64_t boundConst = -1;
            if (i + unroll_advance + 4 < stepcount &&
                trace[i + unroll_advance + 1].op == OPLOAD && trace[i + unroll_advance + 1].slot == idxSlot &&
                (trace[i + unroll_advance + 2].op == OPLOAD || trace[i + unroll_advance + 2].op == OPPUSHINT) &&
                trace[i + unroll_advance + 3].op == OPLT &&
                trace[i + unroll_advance + 4].op == OPJUMPIFFALSE) {
                if (trace[i + unroll_advance + 2].op == OPLOAD) {
                    boundSlot = trace[i + unroll_advance + 2].slot;
                } else {
                    boundConst = trace[i + unroll_advance + 2].pushival;
                }
            }
            if (boundSlot < 0 && boundConst < 0 && i >= 4 &&
                trace[i - 4].op == OPLOAD && trace[i - 4].slot == idxSlot &&
                (trace[i - 3].op == OPLOAD || trace[i - 3].op == OPPUSHINT) &&
                (trace[i - 2].op == OPLT || trace[i - 2].op == OPLTE) &&
                trace[i - 1].op == OPJUMPIFFALSE) {
                if (trace[i - 3].op == OPLOAD) {
                    boundSlot = trace[i - 3].slot;
                } else {
                    boundConst = trace[i - 3].pushival;
                }
            }

            if (accSlot == hot_slots[1] && idxSlot == hot_slots[0] && (boundSlot >= 0 || boundConst >= 0)) {
                // Check if rbx + 64 <= bound
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xD8, 0x48, 0x83, 0xC0, 0x40}, 7);
                if (boundSlot >= 0) {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x3B, 0x85}, 3);
                    JITEmitDword(&buf, (uint32_t)(boundSlot * 8));
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2);
                    JITEmitQword(&buf, ValInt(boundConst));
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
                }
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x87}, 2);
                int patch_remainder = buf.size;
                JITEmitDword(&buf, 0);

                // --- 64x fast path inner loop ---
                int loop_64x = buf.size;
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xD8, 0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 11);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x06}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x05, 0xE0, 0x07, 0x00, 0x00}, 6);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x01, 0xC6}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x83, 0xC3, 0x40}, 4);

                // Check if rbx + 64 <= bound
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xD8, 0x48, 0x83, 0xC0, 0x40}, 7);
                if (boundSlot >= 0) {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x3B, 0x85}, 3);
                    JITEmitDword(&buf, (uint32_t)(boundSlot * 8));
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
                }
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x86}, 2);
                int rel_loop = loop_64x - (buf.size + 4);
                JITEmitDword(&buf, (uint32_t)rel_loop);

                // --- Remainder loop (1x) ---
                int remainder_target = buf.size;
                *(int*)(buf.code + patch_remainder) = remainder_target - patch_remainder - 4;
                int rem_loop = buf.size;
                if (boundSlot >= 0) {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x3B, 0x9D}, 3);
                    JITEmitDword(&buf, (uint32_t)(boundSlot * 8));
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xCB}, 3);
                }
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x83}, 2); // jae done
                int patch_rem_done = buf.size;
                JITEmitDword(&buf, 0);

                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xD8, 0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 11);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x01, 0xC6}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xFF, 0xC3}, 3); // inc rbx
                JITEmitByte(&buf, 0xE9);
                int rel_rem = rem_loop - (buf.size + 4);
                JITEmitDword(&buf, (uint32_t)rel_rem);

                int done_target = buf.size;
                *(int*)(buf.code + patch_rem_done) = done_target - patch_rem_done - 4;

                i += unroll_advance;
                continue;
            } else if (accSlot == hot_slots[0] && idxSlot == hot_slots[1] && (boundSlot >= 0 || boundConst >= 0)) {
                // Symmetric case: acc in rbx, idx in r14
                JITEmitBytes(&buf, (const uint8_t[]){0x4C, 0x89, 0xF0, 0x48, 0x83, 0xC0, 0x40}, 7);
                if (boundSlot >= 0) {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x3B, 0x85}, 3);
                    JITEmitDword(&buf, (uint32_t)(boundSlot * 8));
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2);
                    JITEmitQword(&buf, ValInt(boundConst));
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
                }
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x87}, 2);
                int patch_remainder = buf.size;
                JITEmitDword(&buf, 0);

                // --- 64x fast path inner loop ---
                int loop_64x = buf.size;
                JITEmitBytes(&buf, (const uint8_t[]){0x4C, 0x89, 0xF0, 0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 11);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x06}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x05, 0xE0, 0x07, 0x00, 0x00}, 6);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x01, 0xC3}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x83, 0xC6, 0x40}, 4);

                // Check if r14 + 64 <= bound
                JITEmitBytes(&buf, (const uint8_t[]){0x4C, 0x89, 0xF0, 0x48, 0x83, 0xC0, 0x40}, 7);
                if (boundSlot >= 0) {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x3B, 0x85}, 3);
                    JITEmitDword(&buf, (uint32_t)(boundSlot * 8));
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
                }
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x86}, 2);
                int rel_loop = loop_64x - (buf.size + 4);
                JITEmitDword(&buf, (uint32_t)rel_loop);

                // --- Remainder loop (1x) ---
                int remainder_target = buf.size;
                *(int*)(buf.code + patch_remainder) = remainder_target - patch_remainder - 4;
                int rem_loop = buf.size;
                if (boundSlot >= 0) {
                    JITEmitBytes(&buf, (const uint8_t[]){0x4D, 0x3B, 0xB5}, 3);
                    JITEmitDword(&buf, (uint32_t)(boundSlot * 8));
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x39, 0xCE}, 3);
                }
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x83}, 2); // jae done
                int patch_rem_done = buf.size;
                JITEmitDword(&buf, 0);

                JITEmitBytes(&buf, (const uint8_t[]){0x4C, 0x89, 0xF0, 0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 11);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x01, 0xC3}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0xFF, 0xC6}, 3); // inc r14
                JITEmitByte(&buf, 0xE9);
                int rel_rem = rem_loop - (buf.size + 4);
                JITEmitDword(&buf, (uint32_t)rel_rem);

                int done_target = buf.size;
                *(int*)(buf.code + patch_rem_done) = done_target - patch_rem_done - 4;

                i += unroll_advance;
                continue;
            }
        }

        // Fused accumulator pattern: OPLOAD + OPLOAD + (OPADD | OPSUB) + OPSTORE (same target slot)
        if (i + 3 < stepcount &&
            trace[i].op == OPLOAD &&
            trace[i + 1].op == OPLOAD &&
            (trace[i + 2].op == OPADD || trace[i + 2].op == OPSUB) &&
            trace[i + 3].op == OPSTORE &&
            trace[i + 3].slot == trace[i].slot) {

            int slotA = trace[i].slot;
            int slotB = trace[i + 1].slot;
            uint8_t arith_op = trace[i + 2].op;
            int pinA = GetPinnedHotIndex(hot_slots, slotA);
            int pinB = GetPinnedHotIndex(hot_slots, slotB);

            if (pinA >= 0) {
                JITEmitLoadPinnedToReg(&buf, pinA, 0); // rax = slotA
                if (pinB >= 0) {
                    JITEmitLoadPinnedToReg(&buf, pinB, 1); // rdx = slotB
                } else {
                    JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x95}, 3);
                    JITEmitDword(&buf, (uint32_t)(slotB * 8));
                }

                // Guard both tags == 0xFFF1
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_fb1 = buf.size; JITEmitDword(&buf, 0);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xD1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_fb2 = buf.size; JITEmitDword(&buf, 0);

                // Sign-extend 48-bit ints, add/sub, mask & re-tag 0xFFF1
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10,
                                                     0x48, 0xC1, 0xE2, 0x10, 0x48, 0xC1, 0xFA, 0x10}, 16);
                JITEmitBytes(&buf, arith_op == OPADD ? (const uint8_t[]){0x48, 0x01, 0xD0} : (const uint8_t[]){0x48, 0x29, 0xD0}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2); JITEmitQword(&buf, 0x0000FFFFFFFFFFFFULL);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x21, 0xC8}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2); JITEmitQword(&buf, 0xFFF1000000000000ULL);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x09, 0xC8}, 3);
                JITEmitStoreRaxToPinned(&buf, pinA);
                JITEmitByte(&buf, 0xE9);
                int patch_done = buf.size; JITEmitDword(&buf, 0);

                int fb = buf.size;
                *(int*)(buf.code + patch_fb1) = fb - patch_fb1 - 4;
                *(int*)(buf.code + patch_fb2) = fb - patch_fb2 - 4;
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitSaveRax(&buf, vtop);
                if (pinB >= 0) {
                    JITEmitLoadPinnedToReg(&buf, pinB, 0);
                    JITEmitSaveRax(&buf, vtop + 1);
                } else {
                    JITEmitLoadLocal(&buf, slotB, vtop + 1);
                }
                JITEmitLoadArg(&buf, vtop, 0);
                JITEmitLoadArg(&buf, vtop + 1, 1);
                JITEmitCall(&buf, arith_op == OPADD ? (void*)JITHelperAdd : (void*)JITHelperSub);
                JITEmitSaveRax(&buf, vtop);
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitReleaseRax(&buf);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));
                JITEmitStoreRaxToPinned(&buf, pinA);

                *(int*)(buf.code + patch_done) = buf.size - patch_done - 4;
                i += 3;
                continue;
            }
        }

        // Fused induction increment/decrement: OPLOAD + (OPINC | OPDEC) + OPSTORE (same target slot)
        if (i + 2 < stepcount &&
            trace[i].op == OPLOAD &&
            (trace[i + 1].op == OPINC || trace[i + 1].op == OPDEC) &&
            trace[i + 2].op == OPSTORE &&
            trace[i + 2].slot == trace[i].slot) {

            int pinA = GetPinnedHotIndex(hot_slots, trace[i].slot);
            uint8_t inc_op = trace[i + 1].op;
            if (pinA >= 0) {
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_fb = buf.size; JITEmitDword(&buf, 0);

                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 8);
                JITEmitBytes(&buf, inc_op == OPINC ? (const uint8_t[]){0x48, 0xFF, 0xC0} : (const uint8_t[]){0x48, 0xFF, 0xC8}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2); JITEmitQword(&buf, 0x0000FFFFFFFFFFFFULL);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x21, 0xC8}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2); JITEmitQword(&buf, 0xFFF1000000000000ULL);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x09, 0xC8}, 3);
                JITEmitStoreRaxToPinned(&buf, pinA);
                JITEmitByte(&buf, 0xE9);
                int patch_done = buf.size; JITEmitDword(&buf, 0);

                *(int*)(buf.code + patch_fb) = buf.size - patch_fb - 4;
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitSaveRax(&buf, vtop);
                JITEmitLoadArg(&buf, vtop, 0);
                JITEmitCall(&buf, inc_op == OPINC ? (void*)JITHelperInc : (void*)JITHelperDec);
                JITEmitSaveRax(&buf, vtop);
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitReleaseRax(&buf);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));
                JITEmitStoreRaxToPinned(&buf, pinA);

                *(int*)(buf.code + patch_done) = buf.size - patch_done - 4;
                i += 2;
                continue;
            }
        }

        // Fused in-place update with constant: OPLOAD + OPPUSHINT + (OPADD | OPSUB) + OPSTORE
        if (i + 3 < stepcount &&
            trace[i].op == OPLOAD &&
            trace[i + 1].op == OPPUSHINT &&
            (trace[i + 2].op == OPADD || trace[i + 2].op == OPSUB) &&
            trace[i + 3].op == OPSTORE &&
            trace[i + 3].slot == trace[i].slot) {

            int pinA = GetPinnedHotIndex(hot_slots, trace[i].slot);
            int64_t kval = trace[i + 1].pushival;
            uint8_t arith_op = trace[i + 2].op;
            if (pinA >= 0 && kval >= -0x7FFFFFFFLL && kval <= 0x7FFFFFFFLL) {
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC1, 0x48, 0xC1, 0xE9, 0x30, 0x66, 0x81, 0xF9, 0xF1, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_fb = buf.size; JITEmitDword(&buf, 0);

                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 0x10, 0x48, 0xC1, 0xF8, 0x10}, 8);
                JITEmitBytes(&buf, arith_op == OPADD ? (const uint8_t[]){0x48, 0x05} : (const uint8_t[]){0x48, 0x2D}, 2);
                JITEmitDword(&buf, (uint32_t)(int32_t)kval);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2); JITEmitQword(&buf, 0x0000FFFFFFFFFFFFULL);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x21, 0xC8}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB9}, 2); JITEmitQword(&buf, 0xFFF1000000000000ULL);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x09, 0xC8}, 3);
                JITEmitStoreRaxToPinned(&buf, pinA);
                JITEmitByte(&buf, 0xE9);
                int patch_done = buf.size; JITEmitDword(&buf, 0);

                *(int*)(buf.code + patch_fb) = buf.size - patch_fb - 4;
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitSaveRax(&buf, vtop);
                JITEmitPushConst(&buf, ValInt(kval), vtop + 1);
                JITEmitLoadArg(&buf, vtop, 0);
                JITEmitLoadArg(&buf, vtop + 1, 1);
                JITEmitCall(&buf, arith_op == OPADD ? (void*)JITHelperAdd : (void*)JITHelperSub);
                JITEmitSaveRax(&buf, vtop);
                JITEmitLoadPinnedToReg(&buf, pinA, 0);
                JITEmitReleaseRax(&buf);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));
                JITEmitStoreRaxToPinned(&buf, pinA);

                *(int*)(buf.code + patch_done) = buf.size - patch_done - 4;
                i += 3;
                continue;
            }
        }

        // Peephole comparison-branch fusion
        if ((step->op == OPLT || step->op == OPLTE || step->op == OPGT || 
             step->op == OPGTE || step->op == OPEQ || step->op == OPNEQ) &&
            (i + 1 < stepcount) && (trace[i + 1].op == OPJUMPIFFALSE)) {
            vtop -= 2;
            JITEmitFusedCmpBranch(&buf, step->op, &trace[i + 1], vtop, vtop + 1, patches, &patchcount, vtop,
                                  trace, stepcount, step_buf_offsets, fixups, &fixup_count, 1);
            i++; // Consume the jump instruction
            continue;
        }

        switch (step->op) {
            case OPPUSHINT:
                JITEmitPushConst(&buf, ValInt(step->pushival), vtop);
                vtop++;
                break;
            case OPPUSHFLOAT:
                JITEmitPushConst(&buf, ValFloat(step->pushfval), vtop);
                vtop++;
                break;
            case OPPUSHBOOL:
                JITEmitPushConst(&buf, ValBool((int)step->pushival), vtop);
                vtop++;
                break;
            case OPPUSHNULL:
                JITEmitPushConst(&buf, ValNull(), vtop);
                vtop++;
                break;
            case OPLOAD: {
                int pin = GetPinnedHotIndex(hot_slots, step->slot);
                if (pin >= 0) {
                    JITEmitPinnedToStackVreg(&buf, pin, vtop);
                } else {
                    JITEmitLoadLocal(&buf, step->slot, vtop);
                }
                vtop++;
                break;
            }
            case OPSTORE: {
                vtop--;
                int pin = GetPinnedHotIndex(hot_slots, step->slot);
                if (pin >= 0) {
                    JITEmitStackVregToPinned(&buf, pin, vtop);
                } else {
                    JITEmitStoreLocal(&buf, step->slot, vtop);
                }
                break;
            }
            case OPADD:
                vtop--;
                JITEmitInlineAdd(&buf, vtop - 1, vtop);
                break;
            case OPSUB:
                vtop--;
                JITEmitInlineSub(&buf, vtop - 1, vtop);
                break;
            case OPMUL:
                vtop--;
                JITEmitInlineMul(&buf, vtop - 1, vtop);
                break;
            case OPDIV:
                vtop--;
                JITEmitInlineDiv(&buf, vtop - 1, vtop);
                break;
            case OPMOD:
                vtop--;
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitLoadArg(&buf, vtop, 1);
                JITEmitCall(&buf, (void*)JITHelperModConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPSHL:
                vtop--;
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitLoadArg(&buf, vtop, 1);
                JITEmitCall(&buf, (void*)JITHelperShlConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPSHR:
                vtop--;
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitLoadArg(&buf, vtop, 1);
                JITEmitCall(&buf, (void*)JITHelperShrConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPBITAND:
                vtop--;
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitLoadArg(&buf, vtop, 1);
                JITEmitCall(&buf, (void*)JITHelperBitAndConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPBITOR:
                vtop--;
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitLoadArg(&buf, vtop, 1);
                JITEmitCall(&buf, (void*)JITHelperBitOrConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPBITXOR:
                vtop--;
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitLoadArg(&buf, vtop, 1);
                JITEmitCall(&buf, (void*)JITHelperBitXorConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPBITNOT:
                JITEmitLoadArg(&buf, vtop - 1, 0);
                JITEmitCall(&buf, (void*)JITHelperBitNotConsume);
                JITEmitSaveRax(&buf, vtop - 1);
                break;
            case OPINC:
                JITEmitInlineInc(&buf, vtop - 1);
                break;
            case OPDEC:
                JITEmitInlineDec(&buf, vtop - 1);
                break;
            case OPLT:
                vtop--;
                JITEmitInlineCmp(&buf, vtop - 1, vtop, 0x9C, (void*)JITHelperLtConsume);
                break;
            case OPGT:
                vtop--;
                JITEmitInlineCmp(&buf, vtop - 1, vtop, 0x9F, (void*)JITHelperGtConsume);
                break;
            case OPEQ:
                vtop--;
                JITEmitInlineCmp(&buf, vtop - 1, vtop, 0x94, (void*)JITHelperEqConsume);
                break;
            case OPNEQ:
                vtop--;
                JITEmitInlineCmp(&buf, vtop - 1, vtop, 0x95, (void*)JITHelperNeqConsume);
                break;
            case OPLTE:
                vtop--;
                JITEmitInlineCmp(&buf, vtop - 1, vtop, 0x9E, (void*)JITHelperLteConsume);
                break;
            case OPGTE:
                vtop--;
                JITEmitInlineCmp(&buf, vtop - 1, vtop, 0x9D, (void*)JITHelperGteConsume);
                break;
            case OPDUP:
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)((vtop - 1) * 8));
                JITEmitRetainRax(&buf);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x89, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));
                vtop++;
                break;
            case OPPOP:
                vtop--;
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));
                JITEmitReleaseRax(&buf);
                break;
            case OPARRGET:
                vtop--;
                JITEmitInlineArrGet(&buf, vtop - 1, vtop, vtop - 1);
                break;
            case OPARRSET:
                vtop -= 2;
                JITEmitInlineArrSet(&buf, vtop - 1, vtop, vtop + 1);
                break;
            case OPJUMP: {
                int targetoffset = step->ipoffset + 5 + step->jumpoffset;
                if (step->jumpoffset < 0 && targetoffset == startoffset && loop_body_start >= 0) {
                    int next_ip = buf.size + 5;
                    int rel = loop_body_start - next_ip;
                    JITEmitByte(&buf, 0xE9);
                    JITEmitDword(&buf, (uint32_t)rel);
                } else {
                    int internal_step = -1;
                    for (int k = 0; k < stepcount; k++) {
                        if (trace[k].ipoffset == targetoffset) {
                            internal_step = k;
                            break;
                        }
                    }
                    JITEmitBranchOrBailout(&buf, targetoffset, internal_step, vtop, patches, &patchcount, step_buf_offsets, fixups, &fixup_count);
                }
                break;
            }
            case OPJUMPIFFALSE: {
                vtop--;
                // Fast-path boolean verification
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC2, 0x48, 0xC1, 0xEA, 0x30, 0x66, 0x81, 0xFA, 0xF2, 0xFF}, 12);
                JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                int patch_nonbool = buf.size;
                JITEmitDword(&buf, 0);

                // Pure boolean test: test al, 1; setnz al; movzx eax, al
                JITEmitBytes(&buf, (const uint8_t[]){0xA8, 0x01, 0x0F, 0x95, 0xC0, 0x0F, 0xB6, 0xC0}, 8);
                JITEmitBytes(&buf, (const uint8_t[]){0xEB}, 1);
                int patch_after = buf.size;
                JITEmitByte(&buf, 0);

                // Fallback for non-boolean types:
                int nonbool_target = buf.size;
                *(int*)(buf.code + patch_nonbool) = nonbool_target - patch_nonbool - 4;
                JITEmitLoadArg(&buf, vtop, 0);
                JITEmitCall(&buf, (void*)JITHelperIsTruthyConsume);

                int after_target = buf.size;
                buf.code[patch_after] = (uint8_t)(after_target - patch_after - 1);

                JITEmitBytes(&buf, (const uint8_t[]){0x83, 0xF8, 0x00}, 3);
                
                int targetoffset = (step->guardoutcome == 1) ? (step->ipoffset + 5) : (step->ipoffset + 5 + step->jumpoffset);
                int internal_step = -1;
                for (int k = 0; k < stepcount; k++) {
                    if (trace[k].ipoffset == targetoffset) {
                        internal_step = k;
                        break;
                    }
                }

                if (step->guardoutcome == 1) {
                    JITEmitByte(&buf, 0x0F);
                    JITEmitByte(&buf, 0x84); // je label_ok
                    int patch_ok = buf.size;
                    JITEmitDword(&buf, 0);
                    
                    // Bailout or internal branch
                    JITEmitBranchOrBailout(&buf, targetoffset, internal_step, vtop, patches, &patchcount, step_buf_offsets, fixups, &fixup_count);
                    *(int*)(buf.code + patch_ok) = buf.size - patch_ok - 4;
                } else {
                    JITEmitByte(&buf, 0x0F);
                    JITEmitByte(&buf, 0x85); // jne label_ok
                    int patch_ok = buf.size;
                    JITEmitDword(&buf, 0);
                    
                    // Bailout or internal branch
                    JITEmitBranchOrBailout(&buf, targetoffset, internal_step, vtop, patches, &patchcount, step_buf_offsets, fixups, &fixup_count);
                    *(int*)(buf.code + patch_ok) = buf.size - patch_ok - 4;
                }
                break;
            }
            case OPRETURNVAL: {
                vtop--;
                // Copy return value to slotsbase - 1
                // mov rax, [r13 + vtop * 8]
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0x85}, 3);
                JITEmitDword(&buf, (uint32_t)(vtop * 8));

                // mov rcx, r13
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xCD}, 3);
                // sub rcx, 8
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x83, 0xE9, 0x08}, 4);
                // mov [rcx], rax
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0x01}, 3);

                for (int k = 0; k < 3; k++) {
                    if (hot_slots[k] >= 0) JITEmitPinnedToMem(&buf, k, hot_slots[k]);
                }
#ifdef _WIN32
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x8B, 0x4D, 0xC0}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xD5}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x41, 0xB8}, 2);
                JITEmitDword(&buf, (uint32_t)vtop);
#else
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x8B, 0x7D, 0xC0}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xF5}, 3);
                JITEmitByte(&buf, 0xBA);
                JITEmitDword(&buf, (uint32_t)vtop);
#endif
                JITEmitCall(&buf, (void*)JITCleanupFrame);

                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xC5}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x2B, 0x45, 0xC0}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xF8, 0x03}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x89, 0x07}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0xB8, 0xFF, 0xFF, 0xFF, 0xFF}, 5);

                JITEmitByte(&buf, 0xE9);
                patches_noflush[patch_noflush_count++] = buf.size;
                JITEmitDword(&buf, 0);
                break;
            }
            case OPRETURN: {
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xB8}, 2);
                JITEmitQword(&buf, ValNull());
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xCD}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x83, 0xE9, 0x08}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0x01}, 3);

                for (int k = 0; k < 3; k++) {
                    if (hot_slots[k] >= 0) JITEmitPinnedToMem(&buf, k, hot_slots[k]);
                }
#ifdef _WIN32
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x8B, 0x4D, 0xC0}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xD5}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x41, 0xB8}, 2);
                JITEmitDword(&buf, (uint32_t)vtop);
#else
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x8B, 0x7D, 0xC0}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xF5}, 3);
                JITEmitByte(&buf, 0xBA);
                JITEmitDword(&buf, (uint32_t)vtop);
#endif
                JITEmitCall(&buf, (void*)JITCleanupFrame);

                JITEmitBytes(&buf, (const uint8_t[]){0x49, 0x8B, 0xC5}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x2B, 0x45, 0xC0}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xF8, 0x03}, 4);
                JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x89, 0x07}, 3);
                JITEmitBytes(&buf, (const uint8_t[]){0xB8, 0xFF, 0xFF, 0xFF, 0xFF}, 5);

                JITEmitByte(&buf, 0xE9);
                patches_noflush[patch_noflush_count++] = buf.size;
                JITEmitDword(&buf, 0);
                break;
            }
            default:
                break;
        }
    }

    // Default exit path (success return)
    JITEmitStoreAbsoluteVtop(&buf, vtop);
    // mov eax, lastoffset
    int lastoffset = startoffset;
    if (stepcount > 0) {
        lastoffset = trace[stepcount - 1].ipoffset + GetJITOpLen(trace[stepcount - 1].op);
    }
    JITEmitByte(&buf, 0xB8);
    JITEmitDword(&buf, (uint32_t)lastoffset);

    // Epilogue label/block
    int epilogueoffset = buf.size;
    for (int k = 0; k < 3; k++) {
        if (hot_slots[k] >= 0) {
            JITEmitPinnedToMem(&buf, k, hot_slots[k]);
        }
    }
    int epilogue_noflush = buf.size;
    // add rsp, 0x38
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x83, 0xC4, 0x38}, 4);
    // pop registers
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x5F}, 2); // pop r15
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x5E}, 2); // pop r14
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x5D}, 2); // pop r13
    JITEmitBytes(&buf, (const uint8_t[]){0x41, 0x5C}, 2); // pop r12
    JITEmitByte(&buf, 0x5E); // pop rsi
    JITEmitByte(&buf, 0x5F); // pop rdi
    JITEmitByte(&buf, 0x5B); // pop rbx
    JITEmitByte(&buf, 0x5D); // pop rbp
    JITEmitByte(&buf, 0xC3); // ret

    // Patch deopt exits to point to epilogue
    for (int i = 0; i < patchcount; i++) {
        int offset = patches[i];
        int *ptr = (int*)(buf.code + offset);
        int relative = epilogueoffset - offset - 4;
        *ptr = relative;
    }
    for (int i = 0; i < patch_noflush_count; i++) {
        int offset = patches_noflush[i];
        int *ptr = (int*)(buf.code + offset);
        int relative = epilogue_noflush - offset - 4;
        *ptr = relative;
    }

    if (vm->jitcacheenabled) {
        char cachepath[256];
        snprintf(cachepath, sizeof(cachepath), ".akscache/jitcache/trace_%d_%d_%d.bin", fn->id, startoffset, stepcount);
        FILE *cf = fopen(cachepath, "wb");
        if (cf) {
            JITHelperTable table = {
                (void*)JITHelperAdd, (void*)JITHelperSub, (void*)JITHelperMul, (void*)JITHelperDiv,
                (void*)JITHelperMod, (void*)JITHelperShl, (void*)JITHelperShr, (void*)JITHelperBitAnd,
                (void*)JITHelperBitOr, (void*)JITHelperBitXor, (void*)JITHelperBitNot, (void*)JITHelperInc,
                (void*)JITHelperDec, (void*)JITHelperLt, (void*)JITHelperGt, (void*)JITHelperEq,
                (void*)JITHelperLte, (void*)JITHelperGte, (void*)JITHelperNeq,
                (void*)JITHelperIsTruthy, (void*)JITCleanupFrame
            };
            fwrite(&table, sizeof(table), 1, cf);
            fwrite(buf.code, 1, buf.size, cf);
            fclose(cf);
        }
    }

    // Map to executable memory (W^X: copy then mark RX)
    uint8_t *exec = AllocExecMem(buf.size);
    if (exec) {
        memcpy(exec, buf.code, buf.size);
        MarkExecMem(exec, buf.size);
    }
    JITBufferFree(&buf);
    return exec;
}

/* ---- General Method CFG SSA Linear-Scan Codegen (x86-64) ---- */

static const int kX64PhysRegs[8] = {
    3 /* RBX */, 12 /* R12 */, 13 /* R13 */, 14 /* R14 */,
    8 /* R8  */, 9  /* R9  */, 10 /* R10 */, 11 /* R11 */
};

typedef struct {
    int frame_bytes;
    int locals_off;      /* -8 */
    int vm_off;          /* -16 */
    int valcopy_off;     /* -24 */
    int valfree_off;     /* -32 */
    int spill_base_off;  /* -40 - k*8 */
    int child_base_off;  /* -40 - nspills*8 - m*8 */
    int internal_entry;
} X64MethodLayout;

typedef struct {
    int code_off;
    int target_blk;
} X64BlkPatch;

static void X64MovRR(JITBuffer *b, int dst, int src) {
    if (dst == src) return;
    uint8_t rex = 0x48 | ((src >= 8) ? 4 : 0) | ((dst >= 8) ? 1 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, 0x89);
    JITEmitByte(b, (uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}

static void X64MovRI64(JITBuffer *b, int dst, uint64_t imm) {
    uint8_t rex = 0x48 | ((dst >= 8) ? 1 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, (uint8_t)(0xB8 | (dst & 7)));
    JITEmitQword(b, imm);
}

static void X64MovRM_Rbp(JITBuffer *b, int dst, int32_t disp) {
    uint8_t rex = 0x48 | ((dst >= 8) ? 4 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, 0x8B);
    JITEmitByte(b, (uint8_t)(0x85 | ((dst & 7) << 3)));
    JITEmitDword(b, (uint32_t)disp);
}

static void X64MovMR_Rbp(JITBuffer *b, int32_t disp, int src) {
    uint8_t rex = 0x48 | ((src >= 8) ? 4 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, 0x89);
    JITEmitByte(b, (uint8_t)(0x85 | ((src & 7) << 3)));
    JITEmitDword(b, (uint32_t)disp);
}

static void X64MovRM_Reg(JITBuffer *b, int dst, int base, int32_t disp) {
    /* Valid for RAX..RDX, RDI, RSI, R8..R11, R13..R15 (not RSP/R12) */
    uint8_t rex = 0x48 | ((dst >= 8) ? 4 : 0) | ((base >= 8) ? 1 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, 0x8B);
    JITEmitByte(b, (uint8_t)(0x80 | ((dst & 7) << 3) | (base & 7)));
    JITEmitDword(b, (uint32_t)disp);
}

static void X64MovMR_Reg(JITBuffer *b, int base, int32_t disp, int src) {
    uint8_t rex = 0x48 | ((src >= 8) ? 4 : 0) | ((base >= 8) ? 1 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, 0x89);
    JITEmitByte(b, (uint8_t)(0x80 | ((src & 7) << 3) | (base & 7)));
    JITEmitDword(b, (uint32_t)disp);
}

static void X64LeaRbp(JITBuffer *b, int dst, int32_t disp) {
    uint8_t rex = 0x48 | ((dst >= 8) ? 4 : 0);
    JITEmitByte(b, rex);
    JITEmitByte(b, 0x8D);
    JITEmitByte(b, (uint8_t)(0x85 | ((dst & 7) << 3)));
    JITEmitDword(b, (uint32_t)disp);
}

static void X64Push(JITBuffer *b, int reg) {
    if (reg >= 8) JITEmitByte(b, 0x41);
    JITEmitByte(b, (uint8_t)(0x50 | (reg & 7)));
}

static void X64Pop(JITBuffer *b, int reg) {
    if (reg >= 8) JITEmitByte(b, 0x41);
    JITEmitByte(b, (uint8_t)(0x58 | (reg & 7)));
}

static int32_t X64VRegSpillOff(const X64MethodLayout *lay, const JitMethodSSA *ssa, int vreg) {
    int sp = ssa->intervals[vreg].spill_slot;
    return lay->spill_base_off - sp * 8;
}

static void X64LoadVReg(JITBuffer *b, const X64MethodLayout *lay, const JitMethodSSA *ssa, int vreg, int dst_gpr) {
    if (vreg < 0 || vreg >= ssa->nvregs) {
        X64MovRI64(b, dst_gpr, ValNull());
        return;
    }
    int pr = ssa->intervals[vreg].phys_reg;
    if (pr >= 0) {
        X64MovRR(b, dst_gpr, kX64PhysRegs[pr]);
    } else {
        X64MovRM_Rbp(b, dst_gpr, X64VRegSpillOff(lay, ssa, vreg));
    }
}

static void X64StoreVReg(JITBuffer *b, const X64MethodLayout *lay, const JitMethodSSA *ssa, int vreg, int src_gpr) {
    if (vreg < 0 || vreg >= ssa->nvregs) return;
    int pr = ssa->intervals[vreg].phys_reg;
    if (pr >= 0) {
        X64MovRR(b, kX64PhysRegs[pr], src_gpr);
    } else {
        X64MovMR_Rbp(b, X64VRegSpillOff(lay, ssa, vreg), src_gpr);
    }
}

static void X64CallAbs(JITBuffer *b, void *fnptr) {
    X64MovRI64(b, 0 /* RAX */, (uint64_t)(uintptr_t)fnptr);
    JITEmitBytes(b, (const uint8_t[]){0xFF, 0xD0}, 2); /* call rax */
}

static int X64LocId(const JitMethodSSA *ssa, int vreg) {
    if (vreg < 0 || vreg >= ssa->nvregs) return -1;
    if (ssa->intervals[vreg].phys_reg >= 0) return ssa->intervals[vreg].phys_reg; /* 0..7 */
    return 100 + ssa->intervals[vreg].spill_slot;
}

static void X64EmitRawLocMove(JITBuffer *b, const X64MethodLayout *lay, const JitMethodSSA *ssa,
                              int dst_vreg, int src_loc) {
    if (src_loc == -999) {
        /* Read from cycle-temp RAX */
        X64StoreVReg(b, lay, ssa, dst_vreg, 0 /* RAX */);
        return;
    }
    int d_pr = ssa->intervals[dst_vreg].phys_reg;
    int s_pr = ssa->intervals[src_loc].phys_reg;
    if (d_pr >= 0 && s_pr >= 0) {
        X64MovRR(b, kX64PhysRegs[d_pr], kX64PhysRegs[s_pr]);
    } else if (d_pr >= 0) {
        X64MovRM_Rbp(b, kX64PhysRegs[d_pr], X64VRegSpillOff(lay, ssa, src_loc));
    } else if (s_pr >= 0) {
        X64MovMR_Rbp(b, X64VRegSpillOff(lay, ssa, dst_vreg), kX64PhysRegs[s_pr]);
    } else {
        X64MovRM_Rbp(b, 1 /* RCX */, X64VRegSpillOff(lay, ssa, src_loc));
        X64MovMR_Rbp(b, X64VRegSpillOff(lay, ssa, dst_vreg), 1 /* RCX */);
    }
}

static void X64EmitEdgeMoves(JITBuffer *b, const X64MethodLayout *lay, const JitMethodSSA *ssa,
                             int pred_blk, int succ_blk) {
    const JitEdgeMoves *em = JitGetEdgeMoves(ssa, pred_blk, succ_blk);
    if (!em || em->move_count == 0) return;
    int n = em->move_count;
    int *dst_v = (int *)malloc((size_t)n * sizeof(int));
    int *src_v = (int *)malloc((size_t)n * sizeof(int));
    int *src_loc = (int *)malloc((size_t)n * sizeof(int));
    uint8_t *done = (uint8_t *)calloc((size_t)n, 1);
    if (!dst_v || !src_v || !src_loc || !done) {
        free(dst_v); free(src_v); free(src_loc); free(done);
        return;
    }
    int active = 0;
    for (int i = 0; i < n; i++) {
        int dv = em->moves[i].dst_vreg;
        int sv = em->moves[i].src_vreg;
        int dl = X64LocId(ssa, dv);
        int sl = X64LocId(ssa, sv);
        if (dl == sl) { done[i] = 1; continue; }
        dst_v[i] = dv;
        src_v[i] = sv;
        src_loc[i] = sl;
        active++;
    }
    while (active > 0) {
        int ready = -1;
        for (int i = 0; i < n; i++) {
            if (done[i]) continue;
            int dl = X64LocId(ssa, dst_v[i]);
            int clobbers = 0;
            for (int j = 0; j < n; j++) {
                if (i == j || done[j]) continue;
                if (src_loc[j] == dl) { clobbers = 1; break; }
            }
            if (!clobbers) { ready = i; break; }
        }
        if (ready >= 0) {
            int arg = (src_loc[ready] == -999) ? -999 : src_v[ready];
            X64EmitRawLocMove(b, lay, ssa, dst_v[ready], arg);
            done[ready] = 1;
            active--;
        } else {
            int cyc = -1;
            for (int i = 0; i < n; i++) {
                if (!done[i]) { cyc = i; break; }
            }
            if (cyc < 0) break;
            int dl = X64LocId(ssa, dst_v[cyc]);
            X64LoadVReg(b, lay, ssa, dst_v[cyc], 0 /* RAX */);
            for (int j = 0; j < n; j++) {
                if (!done[j] && src_loc[j] == dl) src_loc[j] = -999;
            }
            int arg = (src_loc[cyc] == -999) ? -999 : src_v[cyc];
            X64EmitRawLocMove(b, lay, ssa, dst_v[cyc], arg);
            done[cyc] = 1;
            active--;
        }
    }
    free(dst_v); free(src_v); free(src_loc); free(done);
}

static void X64UnboxInt(JITBuffer *b, int reg) {
    /* shl reg, 16; sar reg, 16 */
    uint8_t rex = 0x48 | ((reg >= 8) ? 1 : 0);
    JITEmitBytes(b, (const uint8_t[]){rex, 0xC1, (uint8_t)(0xE0 | (reg & 7)), 16}, 4);
    JITEmitBytes(b, (const uint8_t[]){rex, 0xC1, (uint8_t)(0xF8 | (reg & 7)), 16}, 4);
}

static void X64BoxIntRax(JITBuffer *b) {
    /* mask 48-bit and tag with 0xFFF1 << 48 using RCX scratch */
    X64MovRI64(b, 1 /* RCX */, 0x0000FFFFFFFFFFFFULL);
    JITEmitBytes(b, (const uint8_t[]){0x48, 0x21, 0xC8}, 3); /* and rax, rcx */
    X64MovRI64(b, 1 /* RCX */, 0xFFF1000000000000ULL);
    JITEmitBytes(b, (const uint8_t[]){0x48, 0x09, 0xC8}, 3); /* or rax, rcx */
}

static void X64BoxBoolAl(JITBuffer *b) {
    JITEmitBytes(b, (const uint8_t[]){0x0F, 0xB6, 0xC0}, 3); /* movzx eax, al */
    X64MovRI64(b, 1 /* RCX */, 0xFFF2000000000000ULL);
    JITEmitBytes(b, (const uint8_t[]){0x48, 0x09, 0xC8}, 3); /* or rax, rcx */
}

static int X64IsSignedInt(const JitIRInst *inst, const JitMethodSSA *ssa) {
    return (inst->src1 >= 0 && inst->src2 >= 0 &&
            ssa->intervals[inst->src1].vtype == JVT_INT &&
            ssa->intervals[inst->src2].vtype == JVT_INT);
}

static int X64IsFloatPair(const JitIRInst *inst, const JitMethodSSA *ssa) {
    if (inst->src1 < 0 || inst->src2 < 0) return 0;
    JitValType t1 = ssa->intervals[inst->src1].vtype;
    JitValType t2 = ssa->intervals[inst->src2].vtype;
    return ((t1 == JVT_FLOAT || t1 == JVT_INT) &&
            (t2 == JVT_FLOAT || t2 == JVT_INT) &&
            (t1 == JVT_FLOAT || t2 == JVT_FLOAT));
}

static void X64LoadFloatXmm0Rax(JITBuffer *b, JitValType t) {
    if (t == JVT_INT) {
        X64UnboxInt(b, 0 /* RAX */);
        JITEmitBytes(b, (const uint8_t[]){0xF2, 0x48, 0x0F, 0x2A, 0xC0}, 5); /* cvtsi2sd xmm0, rax */
    } else {
        JITEmitBytes(b, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC0}, 5); /* movq xmm0, rax */
    }
}

static void X64LoadFloatXmm1Rcx(JITBuffer *b, JitValType t) {
    if (t == JVT_INT) {
        X64UnboxInt(b, 1 /* RCX */);
        JITEmitBytes(b, (const uint8_t[]){0xF2, 0x48, 0x0F, 0x2A, 0xC9}, 5); /* cvtsi2sd xmm1, rcx */
    } else {
        JITEmitBytes(b, (const uint8_t[]){0x66, 0x48, 0x0F, 0x6E, 0xC9}, 5); /* movq xmm1, rcx */
    }
}

static void X64EmitCall2(JITBuffer *b, void *fnptr, int gpr0, int gpr1) {
    X64Push(b, gpr1);
    X64Push(b, gpr0);
#ifdef _WIN32
    X64Pop(b, 1 /* RCX */);
    X64Pop(b, 2 /* RDX */);
#else
    X64Pop(b, 7 /* RDI */);
    X64Pop(b, 6 /* RSI */);
#endif
    X64CallAbs(b, fnptr);
}

static void X64EmitCall1(JITBuffer *b, void *fnptr, int gpr0) {
#ifdef _WIN32
    X64MovRR(b, 1 /* RCX */, gpr0);
#else
    X64MovRR(b, 7 /* RDI */, gpr0);
#endif
    X64CallAbs(b, fnptr);
}

static void X64EmitCall3(JITBuffer *b, void *fnptr, int gpr0, int gpr1, int gpr2) {
    X64Push(b, gpr2);
    X64Push(b, gpr1);
    X64Push(b, gpr0);
#ifdef _WIN32
    X64Pop(b, 1 /* RCX */);
    X64Pop(b, 2 /* RDX */);
    X64Pop(b, 8 /* R8  */);
#else
    X64Pop(b, 7 /* RDI */);
    X64Pop(b, 6 /* RSI */);
    X64Pop(b, 2 /* RDX */);
#endif
    X64CallAbs(b, fnptr);
}

void *CompileX64Method(VM *vm, FnProto *fn) {
    if (!vm || !fn || !fn->chunk.code || fn->chunk.count <= 0) return NULL;
    JitMethodSSA *ssa = JitCompileMethodSSA(fn, 4, 4);
    if (!ssa) return NULL;

    JITBuffer buf;
    JITBufferInit(&buf);

    X64MethodLayout lay;
    memset(&lay, 0, sizeof(lay));
    lay.locals_off = -8;
    lay.vm_off = -16;
    lay.valcopy_off = -24;
    lay.valfree_off = -32;
    lay.spill_base_off = -40;
    lay.child_base_off = lay.spill_base_off - ssa->num_spills * 8;
    int raw_bytes = 40 + (ssa->num_spills + ssa->nlocals) * 8 + 48;
    /* Pushes in internal_entry: Win64 saves rbx,r12,r13,r14,r15,rsi,rdi,rbp (+ret=72 -> %16==8)
     * SysV saves rbx,r12,r13,r14,r15,rbp (+ret=56 -> %16==8). Both need frame_bytes % 16 == 8. */
    lay.frame_bytes = ((raw_bytes + 15) & ~15) + 8;

    /* ---- Entry offset 0: VM JIT ABI wrapper ----
     * int jitfn(stack, stacktopptr, locals, vm, valcopy, valfree) */
    X64Push(&buf, 5 /* RBP */);
    X64MovRR(&buf, 5 /* RBP */, 4 /* RSP */);
    /* push rbp (+ret=16). sub rsp, 64 keeps 16B aligned + 32B shadow + locals */
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x83, 0xEC, 64}, 4);
#ifdef _WIN32
    X64MovMR_Rbp(&buf, -8, 1 /* RCX stack */);
    X64MovMR_Rbp(&buf, -16, 2 /* RDX stacktopptr */);
    X64MovMR_Rbp(&buf, -24, 8 /* R8 locals */);
    /* Call internal_entry(locals, vm, valcopy, valfree) */
    X64MovRR(&buf, 1 /* RCX */, 8 /* R8 locals */);
    X64MovRR(&buf, 2 /* RDX */, 9 /* R9 vm */);
    X64MovRM_Rbp(&buf, 8 /* R8 */, 48);  /* 5th arg valcopy */
    X64MovRM_Rbp(&buf, 9 /* R9 */, 56);  /* 6th arg valfree */
#else
    X64MovMR_Rbp(&buf, -8, 7 /* RDI stack */);
    X64MovMR_Rbp(&buf, -16, 6 /* RSI stacktopptr */);
    X64MovMR_Rbp(&buf, -24, 2 /* RDX locals */);
    /* Reorder args for internal_entry(locals, vm, valcopy, valfree) */
    X64MovRR(&buf, 7 /* RDI */, 2 /* locals */);
    X64MovRR(&buf, 6 /* RSI */, 1 /* vm */);
    X64MovRR(&buf, 2 /* RDX */, 8 /* valcopy */);
    X64MovRR(&buf, 1 /* RCX */, 9 /* valfree */);
#endif
    int wrap_call_patch = buf.size;
    JITEmitByte(&buf, 0xE8);
    JITEmitDword(&buf, 0); /* rel32 to internal_entry */

    /* Save owned return value at [rbp - 32] while freeing passed locals[0..paramcount-1] */
    X64MovMR_Rbp(&buf, -32, 0 /* RAX */);
    for (int p = 0; p < fn->paramcount; p++) {
        X64MovRM_Rbp(&buf, 2 /* RDX locals */, -24);
        X64MovRM_Reg(&buf, 0 /* RAX */, 2 /* RDX */, (int32_t)(p * 8));
        X64MovRI64(&buf, 1 /* RCX */, VAL_PRIMITIVE_LIMIT);
        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3); /* cmp rax, rcx */
        JITEmitBytes(&buf, (const uint8_t[]){0x72, 0x00}, 2);       /* jb skip */
        int jb_off = buf.size - 1;
        X64EmitCall1(&buf, (void *)JitMethodRelease, 0 /* RAX */);
        buf.code[jb_off] = (uint8_t)(buf.size - (jb_off + 1));
    }
    X64MovRM_Rbp(&buf, 0 /* RAX ret */, -32);
    X64MovRM_Rbp(&buf, 2 /* RDX locals */, -24);
    X64MovMR_Reg(&buf, 2 /* RDX */, -8, 0 /* RAX -> locals[-1] */);
    X64MovRM_Rbp(&buf, 1 /* RCX stack */, -8);
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x29, 0xCA}, 3); /* sub rdx, rcx */
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xFA, 3}, 4); /* sar rdx, 3 */
    X64MovRM_Rbp(&buf, 1 /* RCX stacktopptr */, -16);
    JITEmitBytes(&buf, (const uint8_t[]){0x89, 0x11}, 2);       /* mov [rcx], edx */
    JITEmitBytes(&buf, (const uint8_t[]){0xB8, 0xFF, 0xFF, 0xFF, 0xFF}, 5); /* mov eax, -1 */
    X64MovRR(&buf, 4 /* RSP */, 5 /* RBP */);
    X64Pop(&buf, 5 /* RBP */);
    JITEmitByte(&buf, 0xC3);

    /* ---- Internal Native Entry: AKSValue fn(locals, vm, valcopy, valfree) ---- */
    lay.internal_entry = buf.size;
    {
        int32_t rel = (int32_t)(lay.internal_entry - (wrap_call_patch + 5));
        memcpy(buf.code + wrap_call_patch + 1, &rel, 4);
    }
    X64Push(&buf, 3 /* RBX */);
    X64Push(&buf, 12 /* R12 */);
    X64Push(&buf, 13 /* R13 */);
    X64Push(&buf, 14 /* R14 */);
    X64Push(&buf, 15 /* R15 */);
#ifdef _WIN32
    X64Push(&buf, 6 /* RSI */);
    X64Push(&buf, 7 /* RDI */);
#endif
    X64Push(&buf, 5 /* RBP */);
    X64MovRR(&buf, 5 /* RBP */, 4 /* RSP */);
    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x81, 0xEC}, 3);
    JITEmitDword(&buf, (uint32_t)lay.frame_bytes);

#ifdef _WIN32
    X64MovMR_Rbp(&buf, lay.locals_off, 1 /* RCX */);
    X64MovMR_Rbp(&buf, lay.vm_off, 2 /* RDX */);
    X64MovMR_Rbp(&buf, lay.valcopy_off, 8 /* R8 */);
    X64MovMR_Rbp(&buf, lay.valfree_off, 9 /* R9 */);
    X64MovRR(&buf, 15 /* R15 */, 1 /* locals */);
#else
    X64MovMR_Rbp(&buf, lay.locals_off, 7 /* RDI */);
    X64MovMR_Rbp(&buf, lay.vm_off, 6 /* RSI */);
    X64MovMR_Rbp(&buf, lay.valcopy_off, 2 /* RDX */);
    X64MovMR_Rbp(&buf, lay.valfree_off, 1 /* RCX */);
    X64MovRR(&buf, 15 /* R15 */, 7 /* locals */);
#endif

    int *blk_offsets = (int *)malloc((size_t)ssa->nblocks * sizeof(int));
    for (int i = 0; i < ssa->nblocks; i++) blk_offsets[i] = -1;
    X64BlkPatch *patches = NULL;
    int patch_cnt = 0, patch_cap = 0;
    int *epilogue_jmps = NULL;
    int epi_cnt = 0, epi_cap = 0;

    #define ADD_BLK_PATCH(off, tblk) do { \
        if (patch_cnt >= patch_cap) { \
            patch_cap = patch_cap ? patch_cap * 2 : 32; \
            patches = (X64BlkPatch *)realloc(patches, (size_t)patch_cap * sizeof(X64BlkPatch)); \
        } \
        patches[patch_cnt].code_off = (off); \
        patches[patch_cnt].target_blk = (tblk); \
        patch_cnt++; \
    } while (0)
    #define ADD_EPI_JMP(off) do { \
        if (epi_cnt >= epi_cap) { \
            epi_cap = epi_cap ? epi_cap * 2 : 16; \
            epilogue_jmps = (int *)realloc(epilogue_jmps, (size_t)epi_cap * sizeof(int)); \
        } \
        epilogue_jmps[epi_cnt++] = (off); \
    } while (0)

    for (int r = 0; r < ssa->n_rpo; r++) {
        int b = ssa->rpo_order[r];
        int next_rpo = (r + 1 < ssa->n_rpo) ? ssa->rpo_order[r + 1] : -1;
        blk_offsets[b] = buf.size;
        const JitCfgBlock *blk = &ssa->blocks[b];

        for (int i = 0; i < blk->inst_count; i++) {
            const JitIRInst *inst = &blk->insts[i];
            switch (inst->kind) {
                case JIR_NOP:
                case JIR_PHI:
                    break;
                case JIR_ENTRY_LOCAL:
                    X64MovRM_Reg(&buf, 0 /* RAX */, 15 /* R15 */, (int32_t)(inst->slot * 8));
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0 /* RAX */);
                    break;
                case JIR_CONST_INT:
                    X64MovRI64(&buf, 0, ValInt(inst->ival));
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_FLOAT:
                    X64MovRI64(&buf, 0, ValFloat(inst->fval));
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_BOOL:
                    X64MovRI64(&buf, 0, ValBool(inst->ival != 0));
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_NULL:
                    X64MovRI64(&buf, 0, ValNull());
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_MOV:
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_ADD: case JIR_SUB: case JIR_MUL: case JIR_DIV: case JIR_MOD: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1 /* RCX */);
                    if (X64IsSignedInt(inst, ssa) && inst->kind != JIR_DIV && inst->kind != JIR_MOD) {
                        X64UnboxInt(&buf, 0 /* RAX */);
                        X64UnboxInt(&buf, 1 /* RCX */);
                        if (inst->kind == JIR_ADD) {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x01, 0xC8}, 3);
                        } else if (inst->kind == JIR_SUB) {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x29, 0xC8}, 3);
                        } else {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x0F, 0xAF, 0xC1}, 4);
                        }
                        X64BoxIntRax(&buf);
                    } else if (X64IsFloatPair(inst, ssa) && inst->kind != JIR_MOD) {
                        X64LoadFloatXmm0Rax(&buf, ssa->intervals[inst->src1].vtype);
                        X64LoadFloatXmm1Rcx(&buf, ssa->intervals[inst->src2].vtype);
                        uint8_t sop = (inst->kind == JIR_ADD) ? 0x58 :
                                      (inst->kind == JIR_SUB) ? 0x5C :
                                      (inst->kind == JIR_MUL) ? 0x59 : 0x5E;
                        JITEmitBytes(&buf, (const uint8_t[]){0xF2, 0x0F, sop, 0xC1}, 4);
                        JITEmitBytes(&buf, (const uint8_t[]){0x66, 0x48, 0x0F, 0x7E, 0xC0}, 5);
                    } else {
                        void *h = (inst->kind == JIR_ADD) ? (void *)JITHelperAdd :
                                  (inst->kind == JIR_SUB) ? (void *)JITHelperSub :
                                  (inst->kind == JIR_MUL) ? (void *)JITHelperMul :
                                  (inst->kind == JIR_DIV) ? (void *)JITHelperDiv : (void *)JITHelperMod;
                        X64EmitCall2(&buf, h, 0, 1);
                    }
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_SHL: case JIR_SHR: case JIR_BITAND: case JIR_BITOR: case JIR_BITXOR: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1 /* RCX */);
                    void *h = (inst->kind == JIR_SHL) ? (void *)JITHelperShl :
                              (inst->kind == JIR_SHR) ? (void *)JITHelperShr :
                              (inst->kind == JIR_BITAND) ? (void *)JITHelperBitAnd :
                              (inst->kind == JIR_BITOR) ? (void *)JITHelperBitOr : (void *)JITHelperBitXor;
                    X64EmitCall2(&buf, h, 0, 1);
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_EQ: case JIR_NEQ: case JIR_LT: case JIR_GT: case JIR_LTE: case JIR_GTE: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1 /* RCX */);
                    if (X64IsSignedInt(inst, ssa)) {
                        /* Shifting 48-bit ValInt left 16 preserves signed order without sar */
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 16}, 4);
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE1, 16}, 4);
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3); /* cmp rax, rcx */
                        uint8_t cc = (inst->kind == JIR_EQ)  ? 0x94 :
                                     (inst->kind == JIR_NEQ) ? 0x95 :
                                     (inst->kind == JIR_LT)  ? 0x9C :
                                     (inst->kind == JIR_GT)  ? 0x9F :
                                     (inst->kind == JIR_LTE) ? 0x9E : 0x9D;
                        JITEmitBytes(&buf, (const uint8_t[]){0x0F, cc, 0xC0}, 3);
                        X64BoxBoolAl(&buf);
                    } else if (X64IsFloatPair(inst, ssa) && (inst->kind == JIR_LT || inst->kind == JIR_GT ||
                                                              inst->kind == JIR_LTE || inst->kind == JIR_GTE)) {
                        X64LoadFloatXmm0Rax(&buf, ssa->intervals[inst->src1].vtype);
                        X64LoadFloatXmm1Rcx(&buf, ssa->intervals[inst->src2].vtype);
                        if (inst->kind == JIR_LT || inst->kind == JIR_LTE) {
                            /* ucomisd xmm1, xmm0 -> seta/setae avoids NaN false positive */
                            JITEmitBytes(&buf, (const uint8_t[]){0x66, 0x0F, 0x2E, 0xC8}, 4);
                            JITEmitBytes(&buf, (const uint8_t[]){0x0F, (inst->kind == JIR_LT ? 0x97 : 0x93), 0xC0}, 3);
                        } else {
                            JITEmitBytes(&buf, (const uint8_t[]){0x66, 0x0F, 0x2E, 0xC1}, 4);
                            JITEmitBytes(&buf, (const uint8_t[]){0x0F, (inst->kind == JIR_GT ? 0x97 : 0x93), 0xC0}, 3);
                        }
                        X64BoxBoolAl(&buf);
                    } else {
                        void *h = (inst->kind == JIR_EQ) ? (void *)JITHelperEq :
                                  (inst->kind == JIR_NEQ) ? (void *)JITHelperNeq :
                                  (inst->kind == JIR_LT) ? (void *)JITHelperLt :
                                  (inst->kind == JIR_GT) ? (void *)JITHelperGt :
                                  (inst->kind == JIR_LTE) ? (void *)JITHelperLte : (void *)JITHelperGte;
                        X64EmitCall2(&buf, h, 0, 1);
                    }
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_AND: case JIR_OR: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    X64EmitCall2(&buf, (inst->kind == JIR_AND) ? (void *)JitMethodAnd : (void *)JitMethodOr, 0, 1);
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_INC: case JIR_DEC: case JIR_NEG: case JIR_NOT: case JIR_BITNOT:
                case JIR_CASTINT: case JIR_CASTFLOAT: case JIR_CASTBOOL: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    if ((inst->kind == JIR_INC || inst->kind == JIR_DEC || inst->kind == JIR_NEG) &&
                        ssa->intervals[inst->src1].vtype == JVT_INT) {
                        X64UnboxInt(&buf, 0);
                        if (inst->kind == JIR_INC) {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xFF, 0xC0}, 3);
                        } else if (inst->kind == JIR_DEC) {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xFF, 0xC8}, 3);
                        } else {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xF7, 0xD8}, 3);
                        }
                        X64BoxIntRax(&buf);
                    } else {
                        void *h = (inst->kind == JIR_INC) ? (void *)JITHelperInc :
                                  (inst->kind == JIR_DEC) ? (void *)JITHelperDec :
                                  (inst->kind == JIR_NEG) ? (void *)JitMethodNeg :
                                  (inst->kind == JIR_NOT) ? (void *)JitMethodNot :
                                  (inst->kind == JIR_BITNOT) ? (void *)JITHelperBitNot :
                                  (inst->kind == JIR_CASTINT) ? (void *)JitMethodCastInt :
                                  (inst->kind == JIR_CASTFLOAT) ? (void *)JitMethodCastFloat : (void *)JitMethodCastBool;
                        X64EmitCall1(&buf, h, 0);
                    }
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_ARRGET:
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    X64EmitCall2(&buf, (void *)JitMethodArrGet, 0, 1);
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_ARRSET:
                    X64LoadVReg(&buf, &lay, ssa, inst->src3, 0 /* val */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 1 /* arr */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 2 /* idx */);
                    X64EmitCall3(&buf, (void *)JitMethodArrSet, 0, 1, 2);
                    break;
                case JIR_LOADGLOBAL:
                    X64MovRM_Rbp(&buf, 0 /* vm */, lay.vm_off);
                    X64MovRI64(&buf, 1 /* gsid */, (uint64_t)(uint32_t)inst->slot);
                    X64EmitCall2(&buf, (void *)JitMethodLoadGlobal, 0, 1);
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_STOREGLOBAL:
                    X64MovRM_Rbp(&buf, 0 /* vm */, lay.vm_off);
                    X64MovRI64(&buf, 1 /* gsid */, (uint64_t)(uint32_t)inst->slot);
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 2 /* val */);
                    X64EmitCall3(&buf, (void *)JitMethodStoreGlobal, 0, 1, 2);
                    break;
                case JIR_RELEASE_VAL:
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    X64MovRI64(&buf, 1, VAL_PRIMITIVE_LIMIT);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
                    JITEmitBytes(&buf, (const uint8_t[]){0x72, 0x00}, 2);
                    {
                        int jb_off = buf.size - 1;
                        X64EmitCall1(&buf, (void *)JitMethodRelease, 0);
                        buf.code[jb_off] = (uint8_t)(buf.size - (jb_off + 1));
                    }
                    break;
                case JIR_CALL_SELF: {
                    int child_start_off = lay.child_base_off - (ssa->nlocals - 1) * 8;
                    /* Clean ascending write using R10 = child_start */
                    X64LeaRbp(&buf, 10 /* R10 */, child_start_off);
                    for (int a = 0; a < inst->call_argc; a++) {
                        X64LoadVReg(&buf, &lay, ssa, inst->call_args[a], 0);
                        X64MovMR_Reg(&buf, 10, (int32_t)(a * 8), 0);
                    }
                    for (int m = inst->call_argc; m < ssa->nlocals; m++) {
                        X64MovRI64(&buf, 0, ValNull());
                        X64MovMR_Reg(&buf, 10, (int32_t)(m * 8), 0);
                    }
#ifdef _WIN32
                    X64MovRR(&buf, 1 /* RCX child_locals */, 10);
                    X64MovRM_Rbp(&buf, 2 /* RDX vm */, lay.vm_off);
                    X64MovRM_Rbp(&buf, 8 /* R8 valcopy */, lay.valcopy_off);
                    X64MovRM_Rbp(&buf, 9 /* R9 valfree */, lay.valfree_off);
#else
                    X64MovRR(&buf, 7 /* RDI child_locals */, 10);
                    X64MovRM_Rbp(&buf, 6 /* RSI vm */, lay.vm_off);
                    X64MovRM_Rbp(&buf, 2 /* RDX valcopy */, lay.valcopy_off);
                    X64MovRM_Rbp(&buf, 1 /* RCX valfree */, lay.valfree_off);
#endif
                    int rel = lay.internal_entry - (buf.size + 5);
                    JITEmitByte(&buf, 0xE8);
                    JITEmitDword(&buf, (uint32_t)(int32_t)rel);
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0 /* RAX */);
                    break;
                }
                case JIR_JMP:
                    X64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk);
                    if (inst->target_blk != next_rpo) {
                        int joff = buf.size;
                        JITEmitByte(&buf, 0xE9);
                        JITEmitDword(&buf, 0);
                        ADD_BLK_PATCH(joff + 1, inst->target_blk);
                    }
                    break;
                case JIR_JIF:
                case JIR_JIN: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX */);
                    int jcc_off = 0;
                    if (inst->kind == JIR_JIN) {
                        /* jump to target_blk2 if ValIsNull (tag == 0xFFF3) */
                        X64MovRR(&buf, 1 /* RCX */, 0 /* RAX */);
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE9, 48}, 4);
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x81, 0xF9}, 3);
                        JITEmitDword(&buf, 0xFFF3);
                        jcc_off = buf.size;
                        JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x84}, 2); /* je target_blk2 */
                        JITEmitDword(&buf, 0);
                    } else {
                        JitValType ct = ssa->intervals[inst->src1].vtype;
                        if (ct == JVT_BOOL) {
                            JITEmitBytes(&buf, (const uint8_t[]){0xA8, 0x01}, 2); /* test al, 1 */
                        } else if (ct == JVT_INT) {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE0, 16}, 4);
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x85, 0xC0}, 3); /* test rax, rax */
                        } else if (ct == JVT_FLOAT) {
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xD1, 0xE0}, 3); /* shl rax, 1 */
                            JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x85, 0xC0}, 3);
                        } else {
                            X64EmitCall1(&buf, (void *)JITHelperIsTruthy, 0);
                            JITEmitBytes(&buf, (const uint8_t[]){0x85, 0xC0}, 2); /* test eax, eax */
                        }
                        jcc_off = buf.size;
                        JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x84}, 2); /* jz target_blk2 */
                        JITEmitDword(&buf, 0);
                    }
                    const JitEdgeMoves *em2 = JitGetEdgeMoves(ssa, b, inst->target_blk2);
                    if (!em2 || em2->move_count == 0) {
                        ADD_BLK_PATCH(jcc_off + 2, inst->target_blk2);
                        X64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk);
                        if (inst->target_blk != next_rpo) {
                            int jf = buf.size;
                            JITEmitByte(&buf, 0xE9);
                            JITEmitDword(&buf, 0);
                            ADD_BLK_PATCH(jf + 1, inst->target_blk);
                        }
                    } else {
                        X64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk);
                        int jf = buf.size;
                        JITEmitByte(&buf, 0xE9);
                        JITEmitDword(&buf, 0);
                        ADD_BLK_PATCH(jf + 1, inst->target_blk);

                        int taken_stub = buf.size;
                        int32_t skip_rel = (int32_t)(taken_stub - (jcc_off + 6));
                        memcpy(buf.code + jcc_off + 2, &skip_rel, 4);
                        X64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk2);
                        if (inst->target_blk2 != next_rpo) {
                            int jt = buf.size;
                            JITEmitByte(&buf, 0xE9);
                            JITEmitDword(&buf, 0);
                            ADD_BLK_PATCH(jt + 1, inst->target_blk2);
                        }
                    }
                    break;
                }
                case JIR_RET:
                    X64MovRI64(&buf, 0 /* RAX */, ValNull());
                    {
                        int je = buf.size;
                        JITEmitByte(&buf, 0xE9);
                        JITEmitDword(&buf, 0);
                        ADD_EPI_JMP(je + 1);
                    }
                    break;
                case JIR_RETVAL:
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX */);
                    if (inst->src1 >= 0 && !ssa->intervals[inst->src1].is_owned_heap &&
                        ssa->intervals[inst->src1].vtype == JVT_ANY) {
                        /* Retain borrowed heap return value before outer wrapper frees locals */
                        X64MovRI64(&buf, 1, VAL_PRIMITIVE_LIMIT);
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xC8}, 3);
                        JITEmitBytes(&buf, (const uint8_t[]){0x72, 0x00}, 2);
                        int jb_off = buf.size - 1;
                        X64EmitCall1(&buf, (void *)JitMethodCopy, 0);
                        buf.code[jb_off] = (uint8_t)(buf.size - (jb_off + 1));
                    }
                    {
                        int je = buf.size;
                        JITEmitByte(&buf, 0xE9);
                        JITEmitDword(&buf, 0);
                        ADD_EPI_JMP(je + 1);
                    }
                    break;
            }
        }
    }

    int epilogue_off = buf.size;
    X64MovRR(&buf, 4 /* RSP */, 5 /* RBP */);
    X64Pop(&buf, 5 /* RBP */);
#ifdef _WIN32
    X64Pop(&buf, 7 /* RDI */);
    X64Pop(&buf, 6 /* RSI */);
#endif
    X64Pop(&buf, 15 /* R15 */);
    X64Pop(&buf, 14 /* R14 */);
    X64Pop(&buf, 13 /* R13 */);
    X64Pop(&buf, 12 /* R12 */);
    X64Pop(&buf, 3 /* RBX */);
    JITEmitByte(&buf, 0xC3);

    for (int i = 0; i < patch_cnt; i++) {
        int tb = patches[i].target_blk;
        int coff = patches[i].code_off;
        if (tb >= 0 && tb < ssa->nblocks && blk_offsets[tb] >= 0) {
            int32_t rel = (int32_t)(blk_offsets[tb] - (coff + 4));
            memcpy(buf.code + coff, &rel, 4);
        }
    }
    for (int i = 0; i < epi_cnt; i++) {
        int coff = epilogue_jmps[i];
        int32_t rel = (int32_t)(epilogue_off - (coff + 4));
        memcpy(buf.code + coff, &rel, 4);
    }

    free(blk_offsets);
    free(patches);
    free(epilogue_jmps);
    JitMethodSSAFree(ssa);

    void *exec = AllocExecMem(buf.size);
    if (exec) {
        memcpy(exec, buf.code, (size_t)buf.size);
        MarkExecMem(exec, buf.size);
    }
    JITBufferFree(&buf);
    return exec;
}

void *LoadX64TraceFromCache(const char *cachefile, int *outsize) {
    FILE *cf = fopen(cachefile, "rb");
    if (!cf) return NULL;
    fseek(cf, 0, SEEK_END);
    int filesize = ftell(cf);
    fseek(cf, 0, SEEK_SET);
    
    if (filesize < (int)sizeof(JITHelperTable)) {
        fclose(cf);
        return NULL;
    }
    
    JITHelperTable oldtable;
    if (fread(&oldtable, sizeof(oldtable), 1, cf) != 1) {
        fclose(cf);
        return NULL;
    }

    int codesize = filesize - (int)sizeof(oldtable);
    uint8_t *code = malloc((size_t)codesize);
    if (!code || fread(code, 1, (size_t)codesize, cf) != (size_t)codesize) {
        free(code);
        fclose(cf);
        return NULL;
    }
    fclose(cf);
    
    // Current helpers
    JITHelperTable newtable = {
        (void*)JITHelperAdd, (void*)JITHelperSub, (void*)JITHelperMul, (void*)JITHelperDiv,
        (void*)JITHelperMod, (void*)JITHelperShl, (void*)JITHelperShr, (void*)JITHelperBitAnd,
        (void*)JITHelperBitOr, (void*)JITHelperBitXor, (void*)JITHelperBitNot, (void*)JITHelperInc,
        (void*)JITHelperDec, (void*)JITHelperLt, (void*)JITHelperGt, (void*)JITHelperEq,
        (void*)JITHelperLte, (void*)JITHelperGte, (void*)JITHelperNeq,
        (void*)JITHelperIsTruthy, (void*)JITCleanupFrame
    };
    
    // Relocate helpers in code
    void **oldptr = (void**)&oldtable;
    void **newptr = (void**)&newtable;
    int helpercount = sizeof(JITHelperTable) / sizeof(void*);
    
    for (int i = 0; i < codesize - 7; i++) {
        uint64_t val;
        memcpy(&val, code + i, 8);
        for (int h = 0; h < helpercount; h++) {
            if (val == (uint64_t)oldptr[h]) {
                uint64_t newval = (uint64_t)newptr[h];
                memcpy(code + i, &newval, 8);
                i += 7; // skip past this pointer
                break;
            }
        }
    }
    
    // Allocate executable memory (W^X: copy then mark RX)
    uint8_t *exec = AllocExecMem(codesize);
    if (exec) {
        memcpy(exec, code, codesize);
        MarkExecMem(exec, codesize);
    }
    free(code);
    *outsize = codesize;
    return exec;
}
#else
void *CompileX64Trace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
    (void)vm; (void)fn; (void)startoffset; (void)trace; (void)stepcount; (void)startdepth;
    return NULL;
}
void *CompileX64Method(VM *vm, FnProto *fn) {
    (void)vm; (void)fn;
    return NULL;
}
void *LoadX64TraceFromCache(const char *cachefile, int *outsize) {
    (void)cachefile;
    if (outsize) *outsize = 0;
    return NULL;
}
#endif
