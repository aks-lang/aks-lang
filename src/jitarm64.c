// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "jitarm64.h"
#include "jit_regalloc.h"
#include "opcode.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#include <pthread.h>
#endif
#endif

// Allocates memory with write-only permissions
static void *AllocExecMem(size_t size) {
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#elif defined(__APPLE__) && (defined(__arm64__) || defined(__aarch64__))
    void *ptr = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_ANONYMOUS | MAP_PRIVATE | MAP_JIT, -1, 0);
    if (ptr == MAP_FAILED) return NULL;
    pthread_jit_write_protect_np(0);
    return ptr;
#else
    void *ptr = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    return (ptr == MAP_FAILED) ? NULL : ptr;
#endif
}

// Transitions memory to execute-only and flushes instruction cache
static int MarkExecMem(void *ptr, size_t size) {
    if (!ptr || size == 0) return 0;
#ifdef _WIN32
    DWORD old_protect;
    int ok = VirtualProtect(ptr, size, PAGE_EXECUTE_READ, &old_protect) ? 1 : 0;
    FlushInstructionCache(GetCurrentProcess(), ptr, size);
    return ok;
#elif defined(__APPLE__) && (defined(__arm64__) || defined(__aarch64__))
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(ptr, size);
    return 1;
#else
    int ok = (mprotect(ptr, size, PROT_READ | PROT_EXEC) == 0) ? 1 : 0;
#if defined(__GNUC__) || defined(__clang__)
    __builtin___clear_cache((char *)ptr, (char *)ptr + size);
#endif
    return ok;
#endif
}

void JITArm64BufferInit(JITArm64Buffer *buf) {
    buf->cap = 1024;
    buf->size = 0;
    buf->code = (uint8_t *)malloc(buf->cap);
}

void JITArm64BufferFree(JITArm64Buffer *buf) {
    if (buf->code) {
        free(buf->code);
        buf->code = NULL;
    }
}

void JITArm64Emit32(JITArm64Buffer *buf, uint32_t inst) {
    if (buf->size + 4 > buf->cap) {
        buf->cap *= 2;
        buf->code = (uint8_t *)realloc(buf->code, buf->cap);
    }
    buf->code[buf->size++] = (uint8_t)(inst & 0xFF);
    buf->code[buf->size++] = (uint8_t)((inst >> 8) & 0xFF);
    buf->code[buf->size++] = (uint8_t)((inst >> 16) & 0xFF);
    buf->code[buf->size++] = (uint8_t)((inst >> 24) & 0xFF);
}

// Helpers called from ARM64 JIT
static AKSValue JITArm64HelperAdd(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValAddIntInt(a, b);
    }
    if (ValIsFloat(a) && ValIsFloat(b)) {
        return ValAddFloatFloat(a, b);
    }
    return ValAdd(a, b);
}

static AKSValue JITArm64HelperSub(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValSubIntInt(a, b);
    }
    if (ValIsFloat(a) && ValIsFloat(b)) {
        return ValSubFloatFloat(a, b);
    }
    return ValSub(a, b);
}

static AKSValue JITArm64HelperMul(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValMulIntInt(a, b);
    }
    if (ValIsFloat(a) && ValIsFloat(b)) {
        return ValMulFloatFloat(a, b);
    }
    return ValMul(a, b);
}

static AKSValue JITArm64HelperDiv(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t lhs = ValToInt(a);
        int64_t div = ValToInt(b);
        if (div == 0) return ValNull();
        if (lhs == AKS_INT48_MIN && div == -1) return ValInt(AKS_INT48_MIN);
        return ValInt(lhs / div);
    }
    double divisor = (ValKind(b) == VALFLOAT) ? ValToFloat(b) : (double)ValToInt(b);
    if (divisor != 0.0) {
        double fa = (ValKind(a) == VALFLOAT) ? ValToFloat(a) : (double)ValToInt(a);
        return ValFloat(fa / divisor);
    }
    return ValNull();
}

static AKSValue JITArm64HelperMod(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t lhs = ValToInt(a);
        int64_t div = ValToInt(b);
        if (div == 0) return ValNull();
        if (lhs == AKS_INT48_MIN && div == -1) return ValInt(0);
        return ValInt(lhs % div);
    }
    if ((ValKind(a) == VALFLOAT || ValKind(a) == VALINT) &&
        (ValKind(b) == VALFLOAT || ValKind(b) == VALINT)) {
        double da = (ValKind(a) == VALFLOAT) ? ValToFloat(a) : (double)ValToInt(a);
        double db = (ValKind(b) == VALFLOAT) ? ValToFloat(b) : (double)ValToInt(b);
        if (db == 0.0) return ValNull();
        return ValFloat(fmod(da, db));
    }
    return ValNull();
}

static AKSValue JITArm64HelperLt(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) < ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa < fb);
}

static AKSValue JITArm64HelperGt(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) > ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa > fb);
}

static AKSValue JITArm64HelperEq(AKSValue a, AKSValue b) {
    if (a == b) return ValBool(1);
    if (ValIsInt(a) && ValIsInt(b)) return ValBool(0);
    if (ValIsFloat(a) && ValIsFloat(b)) return ValBool(ValToFloat(a) == ValToFloat(b));
    return ValEq(a, b);
}

static AKSValue JITArm64HelperInc(AKSValue a) {
    if (ValIsInt(a)) {
        int64_t v = ValToIntUnchecked(a) + 1;
        return ValInt(v);
    }
    if (ValIsFloat(a)) return ValFloat(ValToFloat(a) + 1.0);
    return a;
}

static AKSValue JITArm64HelperDec(AKSValue a) {
    if (ValIsInt(a)) {
        int64_t v = ValToIntUnchecked(a) - 1;
        return ValInt(v);
    }
    if (ValIsFloat(a)) return ValFloat(ValToFloat(a) - 1.0);
    return a;
}

static AKSValue JITArm64HelperLte(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) <= ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa <= fb);
}

static AKSValue JITArm64HelperGte(AKSValue a, AKSValue b) {
    if (ValIsInt(a) && ValIsInt(b)) {
        return ValBool(ValToIntUnchecked(a) >= ValToIntUnchecked(b));
    }
    double fa = ValIsFloat(a) ? ValToFloat(a) : (double)ValToInt(a);
    double fb = ValIsFloat(b) ? ValToFloat(b) : (double)ValToInt(b);
    return ValBool(fa >= fb);
}

static AKSValue JITArm64HelperNeq(AKSValue a, AKSValue b) {
    AKSValue eq = JITArm64HelperEq(a, b);
    return ValBool(!ValToBool(eq));
}

static AKSValue JITArm64HelperCopyVal(AKSValue v) { return ValCopy(v); }
static void JITArm64HelperFreeVal(AKSValue v) { AKSValue tmp = v; ValFree(&tmp); }

#define DEFINE_ARM64_BIN_CONSUME(name, fn) static AKSValue name(AKSValue a, AKSValue b) {     AKSValue r = fn(a, b);     ValFree(&a);     ValFree(&b);     return r; }
#define DEFINE_ARM64_UN_CONSUME(name, fn) static AKSValue name(AKSValue a) {     AKSValue r = fn(a);     ValFree(&a);     return r; }

DEFINE_ARM64_BIN_CONSUME(JITArm64HelperAddConsume, JITArm64HelperAdd)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperSubConsume, JITArm64HelperSub)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperMulConsume, JITArm64HelperMul)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperDivConsume, JITArm64HelperDiv)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperModConsume, JITArm64HelperMod)
DEFINE_ARM64_UN_CONSUME(JITArm64HelperIncConsume, JITArm64HelperInc)
DEFINE_ARM64_UN_CONSUME(JITArm64HelperDecConsume, JITArm64HelperDec)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperLtConsume, JITArm64HelperLt)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperGtConsume, JITArm64HelperGt)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperEqConsume, JITArm64HelperEq)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperLteConsume, JITArm64HelperLte)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperGteConsume, JITArm64HelperGte)
DEFINE_ARM64_BIN_CONSUME(JITArm64HelperNeqConsume, JITArm64HelperNeq)

static int JITArm64HelperIsTruthy(AKSValue v) {
    uint64_t hi = v >> 48;
    if (hi == 0xFFF2ULL) return (int)(v & 1);
    if (hi == 0xFFF1ULL) return (((int64_t)(v << 16)) >> 16) != 0;
    if (hi == 0xFFF3ULL) return 0;
    if (v < VALFLOATLIMIT) return ValToFloat(v) != 0.0;
    return ValIsTruthy(v);
}

static int JITArm64HelperIsTruthyConsume(AKSValue v) {
    int res = JITArm64HelperIsTruthy(v);
    ValFree(&v);
    return res;
}

// AArch64 instruction builders
static inline void EmitMovImm64(JITArm64Buffer *buf, int rd, uint64_t val) {
    // MOVZ Xd, imm16, LSL 0
    uint32_t inst = 0xD2800000 | ((val & 0xFFFF) << 5) | (rd & 31);
    JITArm64Emit32(buf, inst);

    for (int hw = 1; hw < 4; hw++) {
        uint16_t part = (uint16_t)((val >> (hw * 16)) & 0xFFFF);
        if (part != 0) {
            // MOVK Xd, imm16, LSL (hw * 16)
            uint32_t movk = 0xF2800000 | (hw << 21) | (part << 5) | (rd & 31);
            JITArm64Emit32(buf, movk);
        }
    }
}

static inline void EmitLdr64(JITArm64Buffer *buf, int rt, int rn, int imm) {
    // LDR Xt, [Xn, #imm] where imm % 8 == 0
    uint32_t inst = 0xF9400000 | (((imm / 8) & 0xFFF) << 10) | ((rn & 31) << 5) | (rt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitStr64(JITArm64Buffer *buf, int rt, int rn, int imm) {
    // STR Xt, [Xn, #imm] where imm % 8 == 0
    uint32_t inst = 0xF9000000 | (((imm / 8) & 0xFFF) << 10) | ((rn & 31) << 5) | (rt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitStr32(JITArm64Buffer *buf, int wt, int xn, int imm) {
    // STR Wt, [Xn, #imm]
    uint32_t inst = 0xB9000000 | (((imm / 4) & 0xFFF) << 10) | ((xn & 31) << 5) | (wt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitBlr(JITArm64Buffer *buf, int rn) {
    // BLR Xn
    uint32_t inst = 0xD63F0000 | ((rn & 31) << 5);
    JITArm64Emit32(buf, inst);
}

static inline void EmitStpPre64(JITArm64Buffer *buf, int rt, int rt2, int rn, int imm_bytes) {
    uint32_t inst = 0xA9800000 | (((imm_bytes / 8) & 0x7F) << 15) | ((rt2 & 31) << 10) | ((rn & 31) << 5) | (rt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitStp64(JITArm64Buffer *buf, int rt, int rt2, int rn, int imm_bytes) {
    uint32_t inst = 0xA9000000 | (((imm_bytes / 8) & 0x7F) << 15) | ((rt2 & 31) << 10) | ((rn & 31) << 5) | (rt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitLdp64(JITArm64Buffer *buf, int rt, int rt2, int rn, int imm_bytes) {
    uint32_t inst = 0xA9400000 | (((imm_bytes / 8) & 0x7F) << 15) | ((rt2 & 31) << 10) | ((rn & 31) << 5) | (rt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitLdpPost64(JITArm64Buffer *buf, int rt, int rt2, int rn, int imm_bytes) {
    uint32_t inst = 0xA8C00000 | (((imm_bytes / 8) & 0x7F) << 15) | ((rt2 & 31) << 10) | ((rn & 31) << 5) | (rt & 31);
    JITArm64Emit32(buf, inst);
}

static inline void EmitMovReg64(JITArm64Buffer *buf, int rd, int rm) {
    uint32_t inst = 0xAA0003E0 | ((rm & 31) << 16) | (rd & 31);
    JITArm64Emit32(buf, inst);
}

static void EmitArm64RetainX0(JITArm64Buffer *buf) {
    EmitMovImm64(buf, 9, (uint64_t)VAL_PRIMITIVE_LIMIT);
    JITArm64Emit32(buf, 0xEB09001F); /* CMP X0, X9 */
    int bcc_pos = buf->size;
    JITArm64Emit32(buf, 0x54000003); /* B.LO +skip */
    EmitMovImm64(buf, 9, (uint64_t)(uintptr_t)JITArm64HelperCopyVal);
    EmitBlr(buf, 9);
    int diff_words = (buf->size - bcc_pos) / 4;
    *(uint32_t *)(buf->code + bcc_pos) = 0x54000003 | ((diff_words & 0x7FFFF) << 5);
}

static void EmitArm64ReleaseX0(JITArm64Buffer *buf) {
    EmitMovImm64(buf, 9, (uint64_t)VAL_PRIMITIVE_LIMIT);
    JITArm64Emit32(buf, 0xEB09001F); /* CMP X0, X9 */
    int bcc_pos = buf->size;
    JITArm64Emit32(buf, 0x54000003); /* B.LO +skip */
    EmitMovImm64(buf, 9, (uint64_t)(uintptr_t)JITArm64HelperFreeVal);
    EmitBlr(buf, 9);
    int diff_words = (buf->size - bcc_pos) / 4;
    *(uint32_t *)(buf->code + bcc_pos) = 0x54000003 | ((diff_words & 0x7FFFF) << 5);
}

static int GetArm64OpLen(uint8_t op) {
    switch (op) {
        case OPPUSHINT: case OPPUSHFLOAT: return 9;
        case OPPUSHBOOL: return 2;
        case OPLOAD: case OPSTORE: return 3;
        case OPJUMP: case OPJUMPIFFALSE: return 5;
        default: return 1;
    }
}

typedef struct {
    int patch_offset;
    int target_step;
} Arm64InternalFixup;

static int GetArm64PinnedHotIdx(const int hot_slots[4], int slot) {
    for (int k = 0; k < 4; k++) {
        if (hot_slots[k] >= 0 && hot_slots[k] == slot) return k;
    }
    return -1;
}

static void ComputeArm64LoopHotSlots(const TraceStep *trace, int stepcount, int startoffset, int hot_slots[4]) {
    for (int k = 0; k < 4; k++) hot_slots[k] = -1;
    int slot_weight[256];
    int in_backedge[256];
    memset(slot_weight, 0, sizeof(slot_weight));
    memset(in_backedge, 0, sizeof(in_backedge));

    int *loop_depth = (int *)calloc((size_t)(stepcount > 0 ? stepcount : 1), sizeof(int));
    if (loop_depth) {
        for (int j = 0; j < stepcount; j++) {
            if (trace[j].op == OPJUMP || trace[j].op == OPJUMPIFFALSE) {
                int len = GetArm64OpLen(trace[j].op);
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

    for (int k = 0; k < 4; k++) {
        int best_s = -1, best_w = 1;
        for (int s = 0; s < 256; s++) {
            int seen = 0;
            for (int p = 0; p < k; p++) {
                if (hot_slots[p] == s) { seen = 1; break; }
            }
            if (!seen && slot_weight[s] > best_w) {
                best_w = slot_weight[s];
                best_s = s;
            }
        }
        hot_slots[k] = best_s;
    }
}

static inline void EmitB(JITArm64Buffer *buf, int imm26) {
    // B imm26
    uint32_t inst = 0x14000000 | (imm26 & 0x03FFFFFF);
    JITArm64Emit32(buf, inst);
}

static int IsArm64SupportedOp(uint8_t op) {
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
        case OPINC:
        case OPDEC:
        case OPLT:
        case OPGT:
        case OPLTE:
        case OPGTE:
        case OPEQ:
        case OPNEQ:
        case OPDUP:
        case OPPOP:
        case OP_STATIC_RELEASE:
        case OPJUMP:
        case OPJUMPIFFALSE:
            return 1;
        default:
            return 0;
    }
}

static inline void EmitStoreAbsoluteVtop(JITArm64Buffer *buf, int vtop) {
    // SUB X9, X21, X19   (0xCB1302A9: X9 = locals - stack in bytes)
    JITArm64Emit32(buf, 0xCB1302A9);
    // ASR X9, X9, #3     (0x9343FD29: X9 = slotsbase in elements)
    JITArm64Emit32(buf, 0x9343FD29);
    // ADD X9, X9, #vtop  (X9 = slotsbase + vtop)
    if (vtop > 0) {
        uint32_t add_inst = 0x91000000 | ((vtop & 0xFFF) << 10) | (9 << 5) | 9;
        JITArm64Emit32(buf, add_inst);
    }
    // STR W9, [X20, #0]  (store 32-bit int to *vtopptr)
    EmitStr32(buf, 9, 20, 0);
}

void *CompileArm64Trace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
    if (!trace || stepcount <= 0 || stepcount > 1024 || startdepth < 0) return NULL;
    int sim_depth = startdepth;
    for (int i = 0; i < stepcount; i++) {
        if (!IsArm64SupportedOp(trace[i].op)) return NULL;
        if ((trace[i].op == OPLOAD || trace[i].op == OPSTORE) && trace[i].slot >= 4096)
            return NULL;
        if (sim_depth >= 4090) return NULL;
        switch (trace[i].op) {
            case OPPUSHINT: case OPPUSHFLOAT: case OPPUSHBOOL: case OPPUSHNULL:
            case OPLOAD: case OPDUP: sim_depth++; break;
            case OPSTORE: case OPPOP: case OP_STATIC_RELEASE:
            case OPADD: case OPSUB: case OPMUL: case OPDIV: case OPMOD:
            case OPLT: case OPGT: case OPLTE: case OPGTE: case OPEQ: case OPNEQ:
            case OPJUMPIFFALSE: if (sim_depth > 0) sim_depth--; break;
            default: break;
        }
    }

    JITArm64Buffer buf;
    JITArm64BufferInit(&buf);

    // Prologue: save X19..X26, X29, X30 (80 bytes, 16-byte aligned)
    EmitStpPre64(&buf, 19, 20, 31, -80);
    EmitStp64(&buf, 21, 22, 31, 16);
    EmitStp64(&buf, 23, 24, 31, 32);
    EmitStp64(&buf, 25, 26, 31, 48);
    EmitStp64(&buf, 29, 30, 31, 64);
    // ADD X29, SP, #64
    JITArm64Emit32(&buf, 0x910103FD);

    // Copy incoming args:
    EmitMovReg64(&buf, 19, 0); // X19 = stack
    EmitMovReg64(&buf, 20, 1); // X20 = vtopptr
    EmitMovReg64(&buf, 21, 2); // X21 = locals
    EmitMovReg64(&buf, 22, 3); // X22 = vm

    // Pin top 4 loop-back-edge local slots into callee-saved X23..X26
    static const int hot_regs[4] = { 23, 24, 25, 26 };
    int hot_slots[4] = { -1, -1, -1, -1 };
    ComputeArm64LoopHotSlots(trace, stepcount, startoffset, hot_slots);
    for (int k = 0; k < 4; k++) {
        if (hot_slots[k] >= 0) {
            EmitLdr64(&buf, hot_regs[k], 21, hot_slots[k] * 8);
        }
    }

    int vtop = startdepth;
    int loop_body_start = buf.size;

    int patches[1024];
    int patchcount = 0;
    int *step_buf_offsets = (int *)malloc((size_t)stepcount * sizeof(int));
    if (!step_buf_offsets) { JITArm64BufferFree(&buf); return NULL; }
    for (int k = 0; k < stepcount; k++) step_buf_offsets[k] = -1;
    Arm64InternalFixup fixups[1024];
    int fixup_count = 0;
    int trace_overflow = 0;

    for (int i = 0; i < stepcount; i++) {
        step_buf_offsets[i] = buf.size;
        for (int f = 0; f < fixup_count; f++) {
            if (fixups[f].target_step == i && fixups[f].patch_offset >= 0) {
                int rel_words = (buf.size - fixups[f].patch_offset) / 4;
                *(uint32_t *)(buf.code + fixups[f].patch_offset) = 0x14000000 | (rel_words & 0x03FFFFFF);
                fixups[f].patch_offset = -1;
            }
        }
        TraceStep *step = &trace[i];
        switch (step->op) {
            case OPPUSHINT: {
                EmitMovImm64(&buf, 9, (uint64_t)ValInt(step->pushival));
                EmitStr64(&buf, 9, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPPUSHFLOAT: {
                EmitMovImm64(&buf, 9, (uint64_t)ValFloat(step->pushfval));
                EmitStr64(&buf, 9, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPPUSHBOOL: {
                EmitMovImm64(&buf, 9, (uint64_t)ValBool((int)step->pushival));
                EmitStr64(&buf, 9, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPPUSHNULL: {
                EmitMovImm64(&buf, 9, (uint64_t)ValNull());
                EmitStr64(&buf, 9, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPLOAD: {
                int pin = GetArm64PinnedHotIdx(hot_slots, step->slot);
                if (pin >= 0) {
                    EmitMovReg64(&buf, 0, hot_regs[pin]);
                } else {
                    EmitLdr64(&buf, 0, 21, step->slot * 8);
                }
                EmitArm64RetainX0(&buf);
                EmitStr64(&buf, 0, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPSTORE: {
                vtop--;
                int pin = GetArm64PinnedHotIdx(hot_slots, step->slot);
                if (pin >= 0) {
                    EmitMovReg64(&buf, 0, hot_regs[pin]);
                    EmitArm64ReleaseX0(&buf);
                    EmitLdr64(&buf, hot_regs[pin], 21, vtop * 8);
                } else {
                    EmitLdr64(&buf, 0, 21, step->slot * 8);
                    EmitArm64ReleaseX0(&buf);
                    EmitLdr64(&buf, 9, 21, vtop * 8);
                    EmitStr64(&buf, 9, 21, step->slot * 8);
                }
                break;
            }
            case OPADD: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperAddConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPSUB: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperSubConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPMUL: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperMulConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPDIV: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperDivConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPMOD: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperModConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPINC: {
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperIncConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPDEC: {
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperDecConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPLT: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperLtConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPGT: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperGtConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPLTE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperLteConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPGTE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperGteConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPEQ: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperEqConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPNEQ: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperNeqConsume);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPDUP: {
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitArm64RetainX0(&buf);
                EmitStr64(&buf, 0, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPPOP:
            case OP_STATIC_RELEASE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, vtop * 8);
                EmitArm64ReleaseX0(&buf);
                break;
            }
            case OPJUMP: {
                int targetoffset = step->ipoffset + 5 + step->jumpoffset;
                if (step->jumpoffset < 0 && targetoffset == startoffset && loop_body_start >= 0) {
                    /* Back-edge loop branch: keep hot_slots pinned in X23..X26 across loop iteration */
                    int rel_bytes = loop_body_start - buf.size;
                    EmitB(&buf, rel_bytes / 4);
                } else {
                    int internal_step = -1;
                    for (int k = 0; k < stepcount; k++) {
                        if (trace[k].ipoffset == targetoffset) { internal_step = k; break; }
                    }
                    if (internal_step >= 0 && step_buf_offsets[internal_step] >= 0) {
                        EmitB(&buf, (step_buf_offsets[internal_step] - buf.size) / 4);
                    } else if (internal_step >= 0) {
                        if (fixup_count >= 1024) { trace_overflow = 1; break; }
                        fixups[fixup_count].patch_offset = buf.size;
                        fixups[fixup_count].target_step = internal_step;
                        fixup_count++;
                        EmitB(&buf, 0);
                    } else {
                        EmitStoreAbsoluteVtop(&buf, vtop);
                        EmitMovImm64(&buf, 0, (uint64_t)targetoffset);
                        if (patchcount >= 1024) { trace_overflow = 1; break; }
                        patches[patchcount++] = buf.size;
                        EmitB(&buf, 0);
                    }
                }
                break;
            }
            case OPJUMPIFFALSE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperIsTruthyConsume);
                EmitBlr(&buf, 9);
                int targetoffset = (step->guardoutcome == 1) ? (step->ipoffset + 5) : (step->ipoffset + 5 + step->jumpoffset);
                int internal_step = -1;
                for (int k = 0; k < stepcount; k++) {
                    if (trace[k].ipoffset == targetoffset) { internal_step = k; break; }
                }
                // Skip bailout if runtime truthiness matches the recorded branch outcome (1=falsy/CBZ, 0=truthy/CBNZ)
                uint32_t br_op = (step->guardoutcome == 1) ? 0x34000000u : 0x35000000u;
                int cbnz_pos = buf.size;
                JITArm64Emit32(&buf, br_op);

                // Guard miss path:
                if (internal_step >= 0 && step_buf_offsets[internal_step] >= 0) {
                    EmitB(&buf, (step_buf_offsets[internal_step] - buf.size) / 4);
                } else if (internal_step >= 0) {
                    if (fixup_count >= 1024) { trace_overflow = 1; break; }
                    fixups[fixup_count].patch_offset = buf.size;
                    fixups[fixup_count].target_step = internal_step;
                    fixup_count++;
                    EmitB(&buf, 0);
                } else {
                    EmitStoreAbsoluteVtop(&buf, vtop);
                    EmitMovImm64(&buf, 0, (uint64_t)targetoffset);
                    if (patchcount >= 1024) { trace_overflow = 1; break; }
                    patches[patchcount++] = buf.size;
                    EmitB(&buf, 0);
                }

                int target_pos = buf.size;
                int diff_words = (target_pos - cbnz_pos) / 4;
                *(uint32_t *)(buf.code + cbnz_pos) = br_op | ((diff_words & 0x7FFFF) << 5) | 0;
                break;
            }
            default:
                break;
        }
    }

    // Default exit path (success return)
    EmitStoreAbsoluteVtop(&buf, vtop);

    int lastoffset = startoffset;
    if (stepcount > 0) {
        lastoffset = trace[stepcount - 1].ipoffset + GetArm64OpLen(trace[stepcount - 1].op);
    }
    EmitMovImm64(&buf, 0, (uint64_t)lastoffset);

    // Epilogue label: flush pinned X23..X26 registers back to locals array, then restore frame
    int epilogue_offset = buf.size;
    for (int k = 0; k < 4; k++) {
        if (hot_slots[k] >= 0) {
            EmitStr64(&buf, hot_regs[k], 21, hot_slots[k] * 8);
        }
    }
    EmitLdp64(&buf, 29, 30, 31, 64);
    EmitLdp64(&buf, 25, 26, 31, 48);
    EmitLdp64(&buf, 23, 24, 31, 32);
    EmitLdp64(&buf, 21, 22, 31, 16);
    EmitLdpPost64(&buf, 19, 20, 31, 80);
    // RET
    JITArm64Emit32(&buf, 0xD65F03C0);

    free(step_buf_offsets);
    if (trace_overflow) {
        JITArm64BufferFree(&buf);
        return NULL;
    }

    // Patch forward branches to epilogue
    for (int p = 0; p < patchcount; p++) {
        int pos = patches[p];
        int rel_bytes = epilogue_offset - pos;
        int imm26 = rel_bytes / 4;
        uint32_t inst = 0x14000000 | (imm26 & 0x03FFFFFF);
        uint32_t *slot = (uint32_t *)(buf.code + pos);
        *slot = inst;
    }

    uint8_t *exec = (uint8_t *)AllocExecMem(buf.size);
    if (exec) {
        memcpy(exec, buf.code, buf.size);
        if (!MarkExecMem(exec, buf.size)) {
#ifdef _WIN32
            VirtualFree(exec, 0, MEM_RELEASE);
#else
            munmap(exec, buf.size);
#endif
            exec = NULL;
        }
    }
    JITArm64BufferFree(&buf);
    return exec;
}

/* General Method CFG SSA Linear-Scan Codegen (AArch64 / ARM64) */

static const int kArm64PhysRegs[10] = {
    23, 24, 25, 26, 27, 28, /* callee-saved X23..X28 */
    12, 13, 14, 15          /* caller-saved X12..X15 */
};

typedef struct {
    int frame_bytes;
    int vm_off;          /* 0 */
    int valcopy_off;     /* 8 */
    int valfree_off;     /* 16 */
    int spill_base_off;  /* 32 + k*8 */
    int child_base_off;  /* 32 + nspills*8 + m*8 */
    int internal_entry;
} Arm64MethodLayout;

typedef struct {
    int code_off;
    int target_blk;
} Arm64BlkPatch;

static void Arm64EmitAddImm12(JITArm64Buffer *b, int rd, int rn, int imm12) {
    uint32_t inst = 0x91000000 | ((imm12 & 0xFFF) << 10) | ((rn & 31) << 5) | (rd & 31);
    JITArm64Emit32(b, inst);
}

static void Arm64EmitLdrSpOff(JITArm64Buffer *b, int rt, int off) {
    if (off >= 0 && off < 32760 && (off & 7) == 0) {
        EmitLdr64(b, rt, 31, off);
    } else {
        EmitMovImm64(b, 16, (uint64_t)(int64_t)off);
        JITArm64Emit32(b, 0x910003F1); /* MOV X17, SP */
        JITArm64Emit32(b, 0x8B100230); /* ADD X16, X17, X16 */
        EmitLdr64(b, rt, 16, 0);
    }
}

static void Arm64EmitStrSpOff(JITArm64Buffer *b, int rt, int off) {
    if (off >= 0 && off < 32760 && (off & 7) == 0) {
        EmitStr64(b, rt, 31, off);
    } else {
        EmitMovImm64(b, 16, (uint64_t)(int64_t)off);
        JITArm64Emit32(b, 0x910003F1); /* MOV X17, SP */
        JITArm64Emit32(b, 0x8B100230); /* ADD X16, X17, X16 */
        EmitStr64(b, rt, 16, 0);
    }
}

static void Arm64EmitLoadLocs(JITArm64Buffer *b, int rt, int slot) {
    int off = slot * 8;
    if (off >= 0 && off < 32760) {
        EmitLdr64(b, rt, 21, off);
    } else {
        EmitMovImm64(b, 16, (uint64_t)(int64_t)off);
        JITArm64Emit32(b, 0x8B1002B0); /* ADD X16, X21, X16 */
        EmitLdr64(b, rt, 16, 0);
    }
}

static int Arm64VRegSpillOff(const Arm64MethodLayout *lay, const JitMethodSSA *ssa, int vreg) {
    return lay->spill_base_off + ssa->intervals[vreg].spill_slot * 8;
}

static void Arm64LoadVReg(JITArm64Buffer *b, const Arm64MethodLayout *lay, const JitMethodSSA *ssa, int vreg, int dst_gpr) {
    if (vreg < 0 || vreg >= ssa->nvregs) {
        EmitMovImm64(b, dst_gpr, ValNull());
        return;
    }
    int pr = ssa->intervals[vreg].phys_reg;
    if (pr >= 0) {
        if (kArm64PhysRegs[pr] != dst_gpr) EmitMovReg64(b, dst_gpr, kArm64PhysRegs[pr]);
    } else {
        Arm64EmitLdrSpOff(b, dst_gpr, Arm64VRegSpillOff(lay, ssa, vreg));
    }
}

static void Arm64StoreVReg(JITArm64Buffer *b, const Arm64MethodLayout *lay, const JitMethodSSA *ssa, int vreg, int src_gpr) {
    if (vreg < 0 || vreg >= ssa->nvregs) return;
    int pr = ssa->intervals[vreg].phys_reg;
    if (pr >= 0) {
        if (kArm64PhysRegs[pr] != src_gpr) EmitMovReg64(b, kArm64PhysRegs[pr], src_gpr);
    } else {
        Arm64EmitStrSpOff(b, src_gpr, Arm64VRegSpillOff(lay, ssa, vreg));
    }
}

static int Arm64LocId(const JitMethodSSA *ssa, int vreg) {
    if (vreg < 0 || vreg >= ssa->nvregs) return -1;
    if (ssa->intervals[vreg].phys_reg >= 0) return ssa->intervals[vreg].phys_reg;
    if (ssa->intervals[vreg].spill_slot < 0) return -2;
    return 100 + ssa->intervals[vreg].spill_slot;
}

static void Arm64EmitRawLocMove(JITArm64Buffer *b, const Arm64MethodLayout *lay, const JitMethodSSA *ssa,
                                int dst_vreg, int src_vreg) {
    if (src_vreg == -999) {
        Arm64StoreVReg(b, lay, ssa, dst_vreg, 11 /* cycle-temp X11 */);
        return;
    }
    int d_pr = ssa->intervals[dst_vreg].phys_reg;
    int s_pr = ssa->intervals[src_vreg].phys_reg;
    if (d_pr >= 0 && s_pr >= 0) {
        EmitMovReg64(b, kArm64PhysRegs[d_pr], kArm64PhysRegs[s_pr]);
    } else if (d_pr >= 0) {
        Arm64EmitLdrSpOff(b, kArm64PhysRegs[d_pr], Arm64VRegSpillOff(lay, ssa, src_vreg));
    } else if (s_pr >= 0) {
        Arm64EmitStrSpOff(b, kArm64PhysRegs[s_pr], Arm64VRegSpillOff(lay, ssa, dst_vreg));
    } else {
        Arm64EmitLdrSpOff(b, 10 /* X10 */, Arm64VRegSpillOff(lay, ssa, src_vreg));
        Arm64EmitStrSpOff(b, 10 /* X10 */, Arm64VRegSpillOff(lay, ssa, dst_vreg));
    }
}

static void Arm64EmitEdgeMoves(JITArm64Buffer *b, const Arm64MethodLayout *lay, const JitMethodSSA *ssa,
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
        int dl = Arm64LocId(ssa, dv);
        int sl = Arm64LocId(ssa, sv);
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
            int dl = Arm64LocId(ssa, dst_v[i]);
            int clobbers = 0;
            for (int j = 0; j < n; j++) {
                if (i == j || done[j]) continue;
                if (src_loc[j] == dl) { clobbers = 1; break; }
            }
            if (!clobbers) { ready = i; break; }
        }
        if (ready >= 0) {
            int arg = (src_loc[ready] == -999) ? -999 : src_v[ready];
            Arm64EmitRawLocMove(b, lay, ssa, dst_v[ready], arg);
            done[ready] = 1;
            active--;
        } else {
            int cyc = -1;
            for (int i = 0; i < n; i++) {
                if (!done[i]) { cyc = i; break; }
            }
            if (cyc < 0) break;
            int dl = Arm64LocId(ssa, dst_v[cyc]);
            Arm64LoadVReg(b, lay, ssa, dst_v[cyc], 11 /* X11 */);
            for (int j = 0; j < n; j++) {
                if (!done[j] && src_loc[j] == dl) src_loc[j] = -999;
            }
            int arg = (src_loc[cyc] == -999) ? -999 : src_v[cyc];
            Arm64EmitRawLocMove(b, lay, ssa, dst_v[cyc], arg);
            done[cyc] = 1;
            active--;
        }
    }
    free(dst_v); free(src_v); free(src_loc); free(done);
}

static void Arm64UnboxInt(JITArm64Buffer *b, int reg) {
    /* LSL Xreg, Xreg, #16; ASR Xreg, Xreg, #16 */
    JITArm64Emit32(b, 0xD370BC00 | ((reg & 31) << 5) | (reg & 31));
    JITArm64Emit32(b, 0x9350FC00 | ((reg & 31) << 5) | (reg & 31));
}

static void Arm64BoxIntX0(JITArm64Buffer *b) {
    /* AND X0, X0, #0x0000FFFFFFFFFFFF; ORR X0, X0, #0xFFF1000000000000 */
    EmitMovImm64(b, 9, 0x0000FFFFFFFFFFFFULL);
    JITArm64Emit32(b, 0x8A090000); /* AND X0, X0, X9 */
    EmitMovImm64(b, 9, 0xFFF1000000000000ULL);
    JITArm64Emit32(b, 0xAA090000); /* ORR X0, X0, X9 */
}

static void Arm64BoxBoolX0(JITArm64Buffer *b) {
    /* X0 contains 0 or 1; ORR with 0xFFF2 << 48 */
    EmitMovImm64(b, 9, 0xFFF2000000000000ULL);
    JITArm64Emit32(b, 0xAA090000); /* ORR X0, X0, X9 */
}

static void Arm64LoadFloatD0X0(JITArm64Buffer *b, JitValType t) {
    if (t == JVT_INT) {
        Arm64UnboxInt(b, 0);
        JITArm64Emit32(b, 0x9E620000); /* SCVTF D0, X0 */
    } else {
        JITArm64Emit32(b, 0x9E670000); /* FMOV D0, X0 */
    }
}

static void Arm64LoadFloatD1X1(JITArm64Buffer *b, JitValType t) {
    if (t == JVT_INT) {
        Arm64UnboxInt(b, 1);
        JITArm64Emit32(b, 0x9E620021); /* SCVTF D1, X1 */
    } else {
        JITArm64Emit32(b, 0x9E670021); /* FMOV D1, X1 */
    }
}

static void Arm64CallAbs(JITArm64Buffer *b, void *fnptr) {
    EmitMovImm64(b, 16, (uint64_t)(uintptr_t)fnptr);
    EmitBlr(b, 16);
}

static int Arm64IsSignedIntPair(const JitIRInst *inst, const JitMethodSSA *ssa) {
    return (inst->src1 >= 0 && inst->src2 >= 0 &&
            ssa->intervals[inst->src1].vtype == JVT_INT &&
            ssa->intervals[inst->src2].vtype == JVT_INT);
}

static int Arm64IsFloatPair(const JitIRInst *inst, const JitMethodSSA *ssa) {
    if (inst->src1 < 0 || inst->src2 < 0) return 0;
    JitValType t1 = ssa->intervals[inst->src1].vtype;
    JitValType t2 = ssa->intervals[inst->src2].vtype;
    return ((t1 == JVT_FLOAT || t1 == JVT_INT) &&
            (t2 == JVT_FLOAT || t2 == JVT_INT) &&
            (t1 == JVT_FLOAT || t2 == JVT_FLOAT));
}

void *CompileArm64Method(VM *vm, FnProto *fn) {
    if (!vm || !fn || !fn->chunk.code || fn->chunk.count <= 0) return NULL;
    JitMethodSSA *ssa = JitCompileMethodSSA(fn, 6, 4);
    if (!ssa) return NULL;

    JITArm64Buffer buf;
    JITArm64BufferInit(&buf);

    Arm64MethodLayout lay;
    memset(&lay, 0, sizeof(lay));
    lay.vm_off = 0;
    lay.valcopy_off = 8;
    lay.valfree_off = 16;
    lay.spill_base_off = 32;
    lay.child_base_off = lay.spill_base_off + ssa->num_spills * 8;
    int child_slots = (ssa->nlocals > JIT_MAX_CALL_ARGS) ? ssa->nlocals : JIT_MAX_CALL_ARGS;
    int raw_bytes = lay.child_base_off + child_slots * 8 + 16;
    lay.frame_bytes = (raw_bytes + 15) & ~15;

    /* Entry offset 0: VM JIT ABI wrapper
     * int jitfn(X0=stack, X1=stacktopptr, X2=locals, X3=vm, X4=valcopy, X5=valfree) */
    EmitStpPre64(&buf, 19, 20, 31, -64);
    EmitStp64(&buf, 21, 22, 31, 16);
    EmitStp64(&buf, 29, 30, 31, 48);
    Arm64EmitAddImm12(&buf, 29, 31, 48);
    EmitMovReg64(&buf, 19, 0); /* X19 = stack */
    EmitMovReg64(&buf, 20, 1); /* X20 = stacktopptr */
    EmitMovReg64(&buf, 21, 2); /* X21 = locals */

    /* Call internal_entry(X0=locals, X1=vm, X2=valcopy, X3=valfree) */
    EmitMovReg64(&buf, 0, 2);
    EmitMovReg64(&buf, 1, 3);
    EmitMovReg64(&buf, 2, 4);
    EmitMovReg64(&buf, 3, 5);
    int wrap_bl_pos = buf.size;
    JITArm64Emit32(&buf, 0x94000000); /* BL internal_entry */

    EmitStr64(&buf, 0, 31, 32); /* save owned ret_val at [SP, #32] */
    for (int p = 0; p < fn->paramcount; p++) {
        Arm64EmitLoadLocs(&buf, 0, p);
        EmitMovImm64(&buf, 9, (uint64_t)VAL_PRIMITIVE_LIMIT);
        JITArm64Emit32(&buf, 0xEB09001F); /* CMP X0, X9 */
        int blo_pos = buf.size;
        JITArm64Emit32(&buf, 0x54000003); /* B.LO +skip */
        Arm64CallAbs(&buf, (void *)JitMethodRelease);
        int dw = (buf.size - blo_pos) / 4;
        *(uint32_t *)(buf.code + blo_pos) = 0x54000003 | ((dw & 0x7FFFF) << 5);
    }
    EmitLdr64(&buf, 0, 31, 32);
    /* STUR X0, [X21, #-8] -> locals[-1] = ret_val */
    JITArm64Emit32(&buf, 0xF81F82A0);
    /* SUB X9, X21, X19; ASR X9, X9, #3; STR W9, [X20, #0] */
    JITArm64Emit32(&buf, 0xCB1302A9);
    JITArm64Emit32(&buf, 0x9343FD29); /* ASR X9, X9, #3 */
    EmitStr32(&buf, 9, 20, 0);
    JITArm64Emit32(&buf, 0x12800000); /* MOVN W0, #0 -> -1 */
    EmitLdp64(&buf, 29, 30, 31, 48);
    EmitLdp64(&buf, 21, 22, 31, 16);
    EmitLdpPost64(&buf, 19, 20, 31, 64);
    JITArm64Emit32(&buf, 0xD65F03C0); /* RET */

    /* Internal Native Entry: AKSValue fn(X0=locals, X1=vm, X2=valcopy, X3=valfree) */
    lay.internal_entry = buf.size;
    {
        int dw = (lay.internal_entry - wrap_bl_pos) / 4;
        *(uint32_t *)(buf.code + wrap_bl_pos) = 0x94000000 | (dw & 0x03FFFFFF);
    }

    EmitStpPre64(&buf, 19, 20, 31, -96);
    EmitStp64(&buf, 21, 22, 31, 16);
    EmitStp64(&buf, 23, 24, 31, 32);
    EmitStp64(&buf, 25, 26, 31, 48);
    EmitStp64(&buf, 27, 28, 31, 64);
    EmitStp64(&buf, 29, 30, 31, 80);
    Arm64EmitAddImm12(&buf, 29, 31, 80);

    EmitMovImm64(&buf, 9, (uint64_t)lay.frame_bytes);
    JITArm64Emit32(&buf, 0xCB2963FF); /* SUB SP, SP, X9 */

    EmitMovReg64(&buf, 21, 0); /* X21 = locals */
    EmitMovReg64(&buf, 22, 1); /* X22 = vm */
    Arm64EmitStrSpOff(&buf, 1, lay.vm_off);
    Arm64EmitStrSpOff(&buf, 2, lay.valcopy_off);
    Arm64EmitStrSpOff(&buf, 3, lay.valfree_off);

    int *blk_offsets = (int *)malloc((size_t)ssa->nblocks * sizeof(int));
    for (int i = 0; i < ssa->nblocks; i++) blk_offsets[i] = -1;
    Arm64BlkPatch *patches = NULL;
    int patch_cnt = 0, patch_cap = 0;
    int *epilogue_jmps = NULL;
    int epi_cnt = 0, epi_cap = 0;

    #define ARM_ADD_PATCH(off, tblk) do { \
        if (patch_cnt >= patch_cap) { \
            patch_cap = patch_cap ? patch_cap * 2 : 32; \
            patches = (Arm64BlkPatch *)realloc(patches, (size_t)patch_cap * sizeof(Arm64BlkPatch)); \
        } \
        patches[patch_cnt].code_off = (off); \
        patches[patch_cnt].target_blk = (tblk); \
        patch_cnt++; \
    } while (0)
    #define ARM_ADD_EPI(off) do { \
        if (epi_cnt >= epi_cap) { \
            epi_cap = epi_cap ? epi_cap * 2 : 16; \
            epilogue_jmps = (int *)realloc(epilogue_jmps, (size_t)epi_cap * sizeof(int)); \
        } \
        epilogue_jmps[epi_cnt++] = (off); \
    } while (0)

    int branch_overflow = 0;
    for (int r = 0; r < ssa->n_rpo && !branch_overflow; r++) {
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
                    Arm64EmitLoadLocs(&buf, 0, inst->slot);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_INT:
                    EmitMovImm64(&buf, 0, ValInt(inst->ival));
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_FLOAT:
                    EmitMovImm64(&buf, 0, ValFloat(inst->fval));
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_BOOL:
                    EmitMovImm64(&buf, 0, ValBool(inst->ival != 0));
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CONST_NULL:
                    EmitMovImm64(&buf, 0, ValNull());
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_MOV:
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_ADD: case JIR_SUB: case JIR_MUL: case JIR_DIV: case JIR_MOD: {
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    if (Arm64IsSignedIntPair(inst, ssa) && inst->kind != JIR_DIV && inst->kind != JIR_MOD) {
                        Arm64UnboxInt(&buf, 0);
                        Arm64UnboxInt(&buf, 1);
                        if (inst->kind == JIR_ADD) {
                            JITArm64Emit32(&buf, 0x8B010000); /* ADD X0, X0, X1 */
                        } else if (inst->kind == JIR_SUB) {
                            JITArm64Emit32(&buf, 0xCB010000); /* SUB X0, X0, X1 */
                        } else {
                            JITArm64Emit32(&buf, 0x9B017C00); /* MUL X0, X0, X1 */
                        }
                        Arm64BoxIntX0(&buf);
                    } else if (Arm64IsFloatPair(inst, ssa) && inst->kind != JIR_MOD) {
                        Arm64LoadFloatD0X0(&buf, ssa->intervals[inst->src1].vtype);
                        Arm64LoadFloatD1X1(&buf, ssa->intervals[inst->src2].vtype);
                        uint32_t fop = (inst->kind == JIR_ADD) ? 0x1E612800 :
                                       (inst->kind == JIR_SUB) ? 0x1E613800 :
                                       (inst->kind == JIR_MUL) ? 0x1E610800 : 0x1E611800;
                        JITArm64Emit32(&buf, fop);
                        JITArm64Emit32(&buf, 0x9E660000); /* FMOV X0, D0 */
                        /* Canonicalize any NaN so negative QNaN cannot collide with tagged pointers. */
                        EmitMovImm64(&buf, 9, 0x7FF0000000000000ULL);
                        JITArm64Emit32(&buf, 0x8A09000A); /* AND X10, X0, X9 */
                        JITArm64Emit32(&buf, 0xEB09015F); /* CMP X10, X9 */
                        int bne_nan = buf.size;
                        JITArm64Emit32(&buf, 0x54000001); /* B.NE +skip */
                        EmitMovImm64(&buf, 0, 0x7FF8000000000000ULL);
                        int nan_dw = (buf.size - bne_nan) / 4;
                        *(uint32_t *)(buf.code + bne_nan) = 0x54000001 | ((uint32_t)(nan_dw & 0x7FFFF) << 5);
                    } else {
                        void *h = (inst->kind == JIR_ADD) ? (void *)JITArm64HelperAdd :
                                  (inst->kind == JIR_SUB) ? (void *)JITArm64HelperSub :
                                  (inst->kind == JIR_MUL) ? (void *)JITArm64HelperMul :
                                  (inst->kind == JIR_DIV) ? (void *)JITArm64HelperDiv : (void *)JITArm64HelperMod;
                        Arm64CallAbs(&buf, h);
                    }
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_SHL: case JIR_SHR: case JIR_BITAND: case JIR_BITOR: case JIR_BITXOR: {
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    void *h = (inst->kind == JIR_SHL) ? (void *)JitMethodShl :
                              (inst->kind == JIR_SHR) ? (void *)JitMethodShr :
                              (inst->kind == JIR_BITAND) ? (void *)JitMethodBitAnd :
                              (inst->kind == JIR_BITOR) ? (void *)JitMethodBitOr : (void *)JitMethodBitXor;
                    Arm64CallAbs(&buf, h);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_EQ: case JIR_NEQ: case JIR_LT: case JIR_GT: case JIR_LTE: case JIR_GTE: {
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    if (Arm64IsSignedIntPair(inst, ssa)) {
                        JITArm64Emit32(&buf, 0xD370BC00); /* LSL X0, X0, #16 */
                        JITArm64Emit32(&buf, 0xD370BC21); /* LSL X1, X1, #16 */
                        JITArm64Emit32(&buf, 0xEB01001F); /* CMP X0, X1 */
                        uint32_t cond = (inst->kind == JIR_EQ)  ? 0x0 :
                                        (inst->kind == JIR_NEQ) ? 0x1 :
                                        (inst->kind == JIR_LT)  ? 0xB :
                                        (inst->kind == JIR_GT)  ? 0xC :
                                        (inst->kind == JIR_LTE) ? 0xD : 0xA;
                        JITArm64Emit32(&buf, 0x9A9F07E0 | (((cond ^ 1) & 0xF) << 12));
                        Arm64BoxBoolX0(&buf);
                    } else if (Arm64IsFloatPair(inst, ssa) && (inst->kind == JIR_LT || inst->kind == JIR_GT ||
                                                                inst->kind == JIR_LTE || inst->kind == JIR_GTE)) {
                        Arm64LoadFloatD0X0(&buf, ssa->intervals[inst->src1].vtype);
                        Arm64LoadFloatD1X1(&buf, ssa->intervals[inst->src2].vtype);
                        JITArm64Emit32(&buf, 0x1E612000); /* FCMP D0, D1 */
                        uint32_t cond = (inst->kind == JIR_LT) ? 0x4 /* MI */ :
                                        (inst->kind == JIR_LTE) ? 0x9 /* LS */ :
                                        (inst->kind == JIR_GT) ? 0xC /* GT */ : 0xA /* GE */;
                        JITArm64Emit32(&buf, 0x9A9F07E0 | (((cond ^ 1) & 0xF) << 12));
                        Arm64BoxBoolX0(&buf);
                    } else {
                        void *h = (inst->kind == JIR_EQ) ? (void *)JITArm64HelperEq :
                                  (inst->kind == JIR_NEQ) ? (void *)JITArm64HelperNeq :
                                  (inst->kind == JIR_LT) ? (void *)JITArm64HelperLt :
                                  (inst->kind == JIR_GT) ? (void *)JITArm64HelperGt :
                                  (inst->kind == JIR_LTE) ? (void *)JITArm64HelperLte : (void *)JITArm64HelperGte;
                        Arm64CallAbs(&buf, h);
                    }
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_AND: case JIR_OR:
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    Arm64CallAbs(&buf, (inst->kind == JIR_AND) ? (void *)JitMethodAnd : (void *)JitMethodOr);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_INC: case JIR_DEC: case JIR_NEG: case JIR_NOT: case JIR_BITNOT:
                case JIR_CASTINT: case JIR_CASTFLOAT: case JIR_CASTBOOL: {
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    if ((inst->kind == JIR_INC || inst->kind == JIR_DEC || inst->kind == JIR_NEG) &&
                        ssa->intervals[inst->src1].vtype == JVT_INT) {
                        Arm64UnboxInt(&buf, 0);
                        if (inst->kind == JIR_INC) {
                            JITArm64Emit32(&buf, 0x91000400); /* ADD X0, X0, #1 */
                        } else if (inst->kind == JIR_DEC) {
                            JITArm64Emit32(&buf, 0xD1000400); /* SUB X0, X0, #1 */
                        } else {
                            JITArm64Emit32(&buf, 0xCB0003E0); /* NEG X0, X0 */
                        }
                        Arm64BoxIntX0(&buf);
                    } else {
                        void *h = (inst->kind == JIR_INC) ? (void *)JITArm64HelperInc :
                                  (inst->kind == JIR_DEC) ? (void *)JITArm64HelperDec :
                                  (inst->kind == JIR_NEG) ? (void *)JitMethodNeg :
                                  (inst->kind == JIR_NOT) ? (void *)JitMethodNot :
                                  (inst->kind == JIR_BITNOT) ? (void *)JitMethodBitNot :
                                  (inst->kind == JIR_CASTINT) ? (void *)JitMethodCastInt :
                                  (inst->kind == JIR_CASTFLOAT) ? (void *)JitMethodCastFloat : (void *)JitMethodCastBool;
                        Arm64CallAbs(&buf, h);
                    }
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_ARRGET:
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    Arm64CallAbs(&buf, (void *)JitMethodArrGet);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_ARRSET:
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src3, 0);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 1);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src2, 2);
                    Arm64CallAbs(&buf, (void *)JitMethodArrSet);
                    break;
                case JIR_LOADGLOBAL:
                    EmitMovReg64(&buf, 0, 22 /* vm */);
                    EmitMovImm64(&buf, 1, (uint64_t)(uint32_t)inst->slot);
                    Arm64CallAbs(&buf, (void *)JitMethodLoadGlobal);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_STOREGLOBAL:
                    EmitMovReg64(&buf, 0, 22 /* vm */);
                    EmitMovImm64(&buf, 1, (uint64_t)(uint32_t)inst->slot);
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 2);
                    Arm64CallAbs(&buf, (void *)JitMethodStoreGlobal);
                    break;
                case JIR_RELEASE_VAL:
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    EmitArm64ReleaseX0(&buf);
                    break;
                case JIR_CALL_SELF:
                    for (int a = 0; a < inst->call_argc; a++) {
                        Arm64LoadVReg(&buf, &lay, ssa, inst->call_args[a], 0);
                        Arm64EmitStrSpOff(&buf, 0, lay.child_base_off + a * 8);
                    }
                    for (int m = inst->call_argc; m < ssa->nlocals; m++) {
                        EmitMovImm64(&buf, 0, ValNull());
                        Arm64EmitStrSpOff(&buf, 0, lay.child_base_off + m * 8);
                    }
                    if (lay.child_base_off < 4096) {
                        Arm64EmitAddImm12(&buf, 0, 31, lay.child_base_off);
                    } else {
                        EmitMovImm64(&buf, 16, (uint64_t)lay.child_base_off);
                        JITArm64Emit32(&buf, 0x910003F1); /* MOV X17, SP */
                        JITArm64Emit32(&buf, 0x8B100220); /* ADD X0, X17, X16 */
                    }
                    Arm64EmitLdrSpOff(&buf, 1, lay.vm_off);
                    Arm64EmitLdrSpOff(&buf, 2, lay.valcopy_off);
                    Arm64EmitLdrSpOff(&buf, 3, lay.valfree_off);
                    {
                        int dw = (lay.internal_entry - buf.size) / 4;
                        JITArm64Emit32(&buf, 0x94000000 | (dw & 0x03FFFFFF));
                    }
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_CALL_FN:
                    for (int a = 0; a < inst->call_argc; a++) {
                        Arm64LoadVReg(&buf, &lay, ssa, inst->call_args[a], 0);
                        Arm64EmitStrSpOff(&buf, 0, lay.child_base_off + a * 8);
                    }
                    if (lay.child_base_off < 4096) {
                        Arm64EmitAddImm12(&buf, 3 /* X3 = argv */, 31, lay.child_base_off);
                    } else {
                        EmitMovImm64(&buf, 16, (uint64_t)lay.child_base_off);
                        JITArm64Emit32(&buf, 0x910003F1); /* MOV X17, SP */
                        JITArm64Emit32(&buf, 0x8B100223); /* ADD X3, X17, X16 */
                    }
                    Arm64EmitLdrSpOff(&buf, 0 /* X0 = vm */, lay.vm_off);
                    EmitMovImm64(&buf, 1 /* X1 = fnid */, (uint64_t)(uint32_t)inst->slot);
                    EmitMovImm64(&buf, 2 /* X2 = argc */, (uint64_t)(uint32_t)inst->call_argc);
                    Arm64CallAbs(&buf, (void *)JitMethodCallFn);
                    Arm64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                case JIR_JMP:
                    Arm64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk);
                    if (inst->target_blk != next_rpo) {
                        ARM_ADD_PATCH(buf.size, inst->target_blk);
                        EmitB(&buf, 0);
                    }
                    break;
                case JIR_JIF:
                case JIR_JIN: {
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    int bcc_pos = 0;
                    if (inst->kind == JIR_JIN) {
                        /* Branch to target_blk2 if tag == 0xFFF3 */
                        JITArm64Emit32(&buf, 0xD370FC09); /* LSR X9, X0, #48 */
                        EmitMovImm64(&buf, 10, 0xFFF3ULL);
                        JITArm64Emit32(&buf, 0xEB0A013F); /* CMP X9, X10 */
                        bcc_pos = buf.size;
                        JITArm64Emit32(&buf, 0x54000001); /* B.NE +fallthrough (inverted!) */
                    } else {
                        JitValType ct = ssa->intervals[inst->src1].vtype;
                        if (ct == JVT_BOOL) {
                            JITArm64Emit32(&buf, 0x92400009); /* AND X9, X0, #1 */
                            bcc_pos = buf.size;
                            JITArm64Emit32(&buf, 0xB5000009); /* CBNZ X9, +fallthrough */
                        } else if (ct == JVT_INT) {
                            JITArm64Emit32(&buf, 0xD370BC09); /* LSL X9, X0, #16 */
                            bcc_pos = buf.size;
                            JITArm64Emit32(&buf, 0xB5000009); /* CBNZ X9, +fallthrough */
                        } else if (ct == JVT_FLOAT) {
                            JITArm64Emit32(&buf, 0xD37FF809); /* LSL X9, X0, #1 */
                            bcc_pos = buf.size;
                            JITArm64Emit32(&buf, 0xB5000009); /* CBNZ X9, +fallthrough */
                        } else {
                            Arm64CallAbs(&buf, (void *)JITArm64HelperIsTruthy);
                            bcc_pos = buf.size;
                            JITArm64Emit32(&buf, 0x35000000); /* CBNZ W0, +fallthrough */
                        }
                    }
                    /* Taken false/null stub (long imm26 B so arbitrarily large methods work!) */
                    Arm64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk2);
                    ARM_ADD_PATCH(buf.size, inst->target_blk2);
                    EmitB(&buf, 0);

                    /* Patch inverted condition to jump to fallthrough here */
                    int fall_off = buf.size;
                    int dw = (fall_off - bcc_pos) / 4;
                    if (dw <= -262144 || dw >= 262144) {
                        branch_overflow = 1;
                        break;
                    }
                    *(uint32_t *)(buf.code + bcc_pos) |= ((uint32_t)(dw & 0x7FFFF) << 5);

                    Arm64EmitEdgeMoves(&buf, &lay, ssa, b, inst->target_blk);
                    if (inst->target_blk != next_rpo) {
                        ARM_ADD_PATCH(buf.size, inst->target_blk);
                        EmitB(&buf, 0);
                    }
                    break;
                }
                case JIR_RET:
                    EmitMovImm64(&buf, 0, ValNull());
                    ARM_ADD_EPI(buf.size);
                    EmitB(&buf, 0);
                    break;
                case JIR_RETVAL:
                    Arm64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    if (inst->src1 >= 0 && !ssa->intervals[inst->src1].is_owned_heap &&
                        ssa->intervals[inst->src1].vtype == JVT_ANY) {
                        EmitArm64RetainX0(&buf);
                    }
                    ARM_ADD_EPI(buf.size);
                    EmitB(&buf, 0);
                    break;
            }
        }
    }

    int epilogue_off = buf.size;
    EmitMovImm64(&buf, 9, (uint64_t)lay.frame_bytes);
    JITArm64Emit32(&buf, 0x8B2963FF); /* ADD SP, SP, X9 */
    EmitLdp64(&buf, 29, 30, 31, 80);
    EmitLdp64(&buf, 27, 28, 31, 64);
    EmitLdp64(&buf, 25, 26, 31, 48);
    EmitLdp64(&buf, 23, 24, 31, 32);
    EmitLdp64(&buf, 21, 22, 31, 16);
    EmitLdpPost64(&buf, 19, 20, 31, 96);
    JITArm64Emit32(&buf, 0xD65F03C0); /* RET */

    for (int i = 0; i < patch_cnt; i++) {
        int tb = patches[i].target_blk;
        int coff = patches[i].code_off;
        if (tb >= 0 && tb < ssa->nblocks && blk_offsets[tb] >= 0) {
            int dw = (blk_offsets[tb] - coff) / 4;
            *(uint32_t *)(buf.code + coff) = 0x14000000 | (dw & 0x03FFFFFF);
        }
    }
    for (int i = 0; i < epi_cnt; i++) {
        int coff = epilogue_jmps[i];
        int dw = (epilogue_off - coff) / 4;
        *(uint32_t *)(buf.code + coff) = 0x14000000 | (dw & 0x03FFFFFF);
    }

    free(blk_offsets);
    free(patches);
    free(epilogue_jmps);
    JitMethodSSAFree(ssa);
    if (branch_overflow) {
        JITArm64BufferFree(&buf);
        return NULL;
    }

    uint8_t *exec = (uint8_t *)AllocExecMem(buf.size);
    if (exec) {
        memcpy(exec, buf.code, buf.size);
        if (!MarkExecMem(exec, buf.size)) {
#ifdef _WIN32
            VirtualFree(exec, 0, MEM_RELEASE);
#else
            munmap(exec, buf.size);
#endif
            exec = NULL;
        }
    }
    JITArm64BufferFree(&buf);
    return exec;
}
