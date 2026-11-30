// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "jitarm64.h"
#include "opcode.h"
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

static AKSValue JITArm64HelperMod(AKSValue a, AKSValue b) {
    if (ValKind(a) == VALINT && ValKind(b) == VALINT) {
        int64_t div = ValToInt(b);
        if (div != 0) return ValInt(ValToInt(a) % div);
    }
    return ValInt(0);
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
    return ValBool(ValKind(a) == ValKind(b) && a == b);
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

static int JITArm64HelperIsTruthy(AKSValue v) {
    uint64_t hi = v >> 48;
    if (hi == 0xFFF2ULL) return (int)(v & 1);
    if (hi == 0xFFF1ULL) return (((int64_t)(v << 16)) >> 16) != 0;
    if (hi == 0xFFF3ULL) return 0;
    if (v < VALFLOATLIMIT) return ValToFloat(v) != 0.0;
    return 1;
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
    if (!trace || stepcount <= 0) return NULL;
    for (int i = 0; i < stepcount; i++) {
        if (!IsArm64SupportedOp(trace[i].op)) return NULL;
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

    int patches[256];
    int patchcount = 0;
    int *step_buf_offsets = (int *)malloc((size_t)stepcount * sizeof(int));
    for (int k = 0; k < stepcount; k++) step_buf_offsets[k] = -1;
    Arm64InternalFixup fixups[256];
    int fixup_count = 0;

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
                    EmitStr64(&buf, hot_regs[pin], 21, vtop * 8);
                } else {
                    EmitLdr64(&buf, 9, 21, step->slot * 8);
                    EmitStr64(&buf, 9, 21, vtop * 8);
                }
                vtop++;
                break;
            }
            case OPSTORE: {
                vtop--;
                int pin = GetArm64PinnedHotIdx(hot_slots, step->slot);
                if (pin >= 0) {
                    EmitLdr64(&buf, hot_regs[pin], 21, vtop * 8);
                } else {
                    EmitLdr64(&buf, 9, 21, vtop * 8);
                    EmitStr64(&buf, 9, 21, step->slot * 8);
                }
                break;
            }
            case OPADD: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperAdd);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPSUB: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperSub);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPMUL: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperMul);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPDIV: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperDiv);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPMOD: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperMod);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPINC: {
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperInc);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPDEC: {
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperDec);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPLT: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperLt);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPGT: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperGt);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPLTE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperLte);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPGTE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperGte);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPEQ: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperEq);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPNEQ: {
                vtop--;
                EmitLdr64(&buf, 0, 21, (vtop - 1) * 8);
                EmitLdr64(&buf, 1, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperNeq);
                EmitBlr(&buf, 9);
                EmitStr64(&buf, 0, 21, (vtop - 1) * 8);
                break;
            }
            case OPDUP: {
                EmitLdr64(&buf, 9, 21, (vtop - 1) * 8);
                EmitStr64(&buf, 9, 21, vtop * 8);
                vtop++;
                break;
            }
            case OPPOP: {
                vtop--;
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
                    } else if (internal_step >= 0 && fixup_count < 256) {
                        fixups[fixup_count].patch_offset = buf.size;
                        fixups[fixup_count].target_step = internal_step;
                        fixup_count++;
                        EmitB(&buf, 0);
                    } else {
                        EmitStoreAbsoluteVtop(&buf, vtop);
                        EmitMovImm64(&buf, 0, (uint64_t)targetoffset);
                        patches[patchcount++] = buf.size;
                        EmitB(&buf, 0);
                    }
                }
                break;
            }
            case OPJUMPIFFALSE: {
                vtop--;
                EmitLdr64(&buf, 0, 21, vtop * 8);
                EmitMovImm64(&buf, 9, (uint64_t)(uintptr_t)JITArm64HelperIsTruthy);
                EmitBlr(&buf, 9);
                int targetoffset = (step->guardoutcome == 1) ? (step->ipoffset + 5) : (step->ipoffset + 5 + step->jumpoffset);
                int internal_step = -1;
                for (int k = 0; k < stepcount; k++) {
                    if (trace[k].ipoffset == targetoffset) { internal_step = k; break; }
                }
                // If truthy (W0 != 0), jump over bailout block
                int cbnz_pos = buf.size;
                JITArm64Emit32(&buf, 0x35000000);

                // False / guard path:
                if (internal_step >= 0 && step_buf_offsets[internal_step] >= 0) {
                    EmitB(&buf, (step_buf_offsets[internal_step] - buf.size) / 4);
                } else if (internal_step >= 0 && fixup_count < 256) {
                    fixups[fixup_count].patch_offset = buf.size;
                    fixups[fixup_count].target_step = internal_step;
                    fixup_count++;
                    EmitB(&buf, 0);
                } else {
                    EmitStoreAbsoluteVtop(&buf, vtop);
                    EmitMovImm64(&buf, 0, (uint64_t)targetoffset);
                    patches[patchcount++] = buf.size;
                    EmitB(&buf, 0);
                }

                // Patch CBNZ with exact relative branch offset
                int target_pos = buf.size;
                int diff_words = (target_pos - cbnz_pos) / 4;
                *(uint32_t *)(buf.code + cbnz_pos) = 0x35000000 | ((diff_words & 0x7FFFF) << 5) | 0;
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
        MarkExecMem(exec, buf.size);
    }
    JITArm64BufferFree(&buf);
    return exec;
}

void *CompileArm64Method(VM *vm, FnProto *fn) {
    if (!vm || !fn) return NULL;
    return NULL;
}
