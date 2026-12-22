// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "jitx64.h"
#include "jit_regalloc.h"
#include "opcode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(__aarch64__) && !defined(__arm64__)

/* General Method CFG SSA Linear-Scan Codegen (x86-64) */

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

static inline void X64PatchI32(uint8_t *code, int off, int32_t rel) {
    memcpy(code + off, &rel, 4);
}
#define JITPatchI32 X64PatchI32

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
    if (ssa->intervals[vreg].spill_slot < 0) return -2;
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

static void X64EmitCall4(JITBuffer *b, void *fnptr, int gpr0, int gpr1, int gpr2, int gpr3) {
    X64Push(b, gpr3);
    X64Push(b, gpr2);
    X64Push(b, gpr1);
    X64Push(b, gpr0);
#ifdef _WIN32
    X64Pop(b, 1 /* RCX */);
    X64Pop(b, 2 /* RDX */);
    X64Pop(b, 8 /* R8  */);
    X64Pop(b, 9 /* R9  */);
#else
    X64Pop(b, 7 /* RDI */);
    X64Pop(b, 6 /* RSI */);
    X64Pop(b, 2 /* RDX */);
    X64Pop(b, 1 /* RCX */);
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
    int child_slots = (ssa->nlocals > JIT_MAX_CALL_ARGS) ? ssa->nlocals : JIT_MAX_CALL_ARGS;
    int raw_bytes = 40 + (ssa->num_spills + child_slots) * 8 + 48;
    /* Pushes in internal_entry: Win64 saves rbx,r12,r13,r14,r15,rsi,rdi,rbp (+ret=72 -> %16==8)
     * SysV saves rbx,r12,r13,r14,r15,rbp (+ret=56 -> %16==8). Both need frame_bytes % 16 == 8. */
    lay.frame_bytes = ((raw_bytes + 15) & ~15) + 8;

    /* Entry offset 0: VM JIT ABI wrapper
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

    /* Internal Native Entry: AKSValue fn(locals, vm, valcopy, valfree) */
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
                        /* Canonicalize any NaN so negative QNaN cannot collide with NaN-boxed tags. */
                        X64MovRI64(&buf, 1 /* RCX */, 0x7FF0000000000000ULL);
                        JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC2, 0x48, 0x21, 0xCA, 0x48, 0x39, 0xCA}, 9);
                        JITEmitBytes(&buf, (const uint8_t[]){0x75, 0x0A}, 2);
                        X64MovRI64(&buf, 0 /* RAX */, 0x7FF8000000000000ULL);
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
                case JIR_ARRGET: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX = arr */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1 /* RCX = idx */);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC2, 0x48, 0xC1, 0xEA, 48, 0x66, 0x81, 0xFA, 0xF5, 0xFF}, 12);
                    JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                    int p_fb1 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xCA, 0x48, 0xC1, 0xEA, 48, 0x66, 0x81, 0xFA, 0xF1, 0xFF}, 12);
                    JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                    int p_fb2 = buf.size; JITEmitDword(&buf, 0);
                    X64MovRI64(&buf, 2 /* RDX */, 0x0000FFFFFFFFFFFFULL);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x21, 0xD0}, 3);
                    JITEmitBytes(&buf, (const uint8_t[]){0x83, 0x78, 0x14, 0x00, 0x0F, 0x85}, 6);
                    int p_fb3 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE1, 16, 0x48, 0xC1, 0xF9, 16}, 8);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x63, 0x50, 0x08, 0x48, 0x39, 0xD1, 0x0F, 0x83}, 9);
                    int p_fb4 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x8B, 0x00, 0x48, 0x8B, 0x04, 0xC8}, 7);
                    X64MovRI64(&buf, 2 /* RDX */, VAL_PRIMITIVE_LIMIT);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xD0, 0x0F, 0x83}, 5);
                    int p_fb5 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitByte(&buf, 0xE9);
                    int p_done = buf.size; JITEmitDword(&buf, 0);
                    int fb = buf.size;
                    JITPatchI32(buf.code, p_fb1, (int32_t)(fb - p_fb1 - 4));
                    JITPatchI32(buf.code, p_fb2, (int32_t)(fb - p_fb2 - 4));
                    JITPatchI32(buf.code, p_fb3, (int32_t)(fb - p_fb3 - 4));
                    JITPatchI32(buf.code, p_fb4, (int32_t)(fb - p_fb4 - 4));
                    JITPatchI32(buf.code, p_fb5, (int32_t)(fb - p_fb5 - 4));
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1);
                    X64EmitCall2(&buf, (void *)JitMethodArrGet, 0, 1);
                    int done = buf.size;
                    JITPatchI32(buf.code, p_done, (int32_t)(done - p_done - 4));
                    X64StoreVReg(&buf, &lay, ssa, inst->dst, 0);
                    break;
                }
                case JIR_ARRSET: {
                    X64LoadVReg(&buf, &lay, ssa, inst->src3, 2 /* RDX = val */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 0 /* RAX = arr */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 1 /* RCX = idx */);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xC2, 0x48, 0xC1, 0xEA, 48, 0x66, 0x81, 0xFA, 0xF5, 0xFF}, 12);
                    JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                    int p_fb1 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0xCA, 0x48, 0xC1, 0xEA, 48, 0x66, 0x81, 0xFA, 0xF1, 0xFF}, 12);
                    JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x85}, 2);
                    int p_fb2 = buf.size; JITEmitDword(&buf, 0);
                    X64MovRI64(&buf, 2 /* RDX */, 0x0000FFFFFFFFFFFFULL);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x21, 0xD0}, 3);
                    JITEmitBytes(&buf, (const uint8_t[]){0x83, 0x78, 0x14, 0x00, 0x0F, 0x85}, 6);
                    int p_fb3 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0xC1, 0xE1, 16, 0x48, 0xC1, 0xF9, 16}, 8);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x63, 0x50, 0x08, 0x48, 0x39, 0xD1, 0x0F, 0x83}, 9);
                    int p_fb4 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x8B, 0x00, 0x48, 0x8B, 0x14, 0xC8}, 7);
                    X64MovRI64(&buf, 2 /* RDX */, VAL_PRIMITIVE_LIMIT);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x3B, 0x14, 0xC8, 0x0F, 0x86}, 6);
                    int p_fb5 = buf.size; JITEmitDword(&buf, 0);
                    X64Push(&buf, 0 /* items */);
                    X64Push(&buf, 1 /* idx */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src3, 0 /* val */);
                    X64MovRI64(&buf, 2 /* RDX */, VAL_PRIMITIVE_LIMIT);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x39, 0xD0}, 3);
                    X64Pop(&buf, 1 /* idx */);
                    X64Pop(&buf, 2 /* items */);
                    JITEmitBytes(&buf, (const uint8_t[]){0x0F, 0x83}, 2);
                    int p_fb6 = buf.size; JITEmitDword(&buf, 0);
                    JITEmitBytes(&buf, (const uint8_t[]){0x48, 0x89, 0x04, 0xCA}, 4);
                    JITEmitByte(&buf, 0xE9);
                    int p_done = buf.size; JITEmitDword(&buf, 0);
                    int fb = buf.size;
                    JITPatchI32(buf.code, p_fb1, (int32_t)(fb - p_fb1 - 4));
                    JITPatchI32(buf.code, p_fb2, (int32_t)(fb - p_fb2 - 4));
                    JITPatchI32(buf.code, p_fb3, (int32_t)(fb - p_fb3 - 4));
                    JITPatchI32(buf.code, p_fb4, (int32_t)(fb - p_fb4 - 4));
                    JITPatchI32(buf.code, p_fb5, (int32_t)(fb - p_fb5 - 4));
                    JITPatchI32(buf.code, p_fb6, (int32_t)(fb - p_fb6 - 4));
                    X64LoadVReg(&buf, &lay, ssa, inst->src3, 0 /* val */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src1, 1 /* arr */);
                    X64LoadVReg(&buf, &lay, ssa, inst->src2, 2 /* idx */);
                    X64EmitCall3(&buf, (void *)JitMethodArrSet, 0, 1, 2);
                    int done = buf.size;
                    JITPatchI32(buf.code, p_done, (int32_t)(done - p_done - 4));
                    break;
                }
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
                    /* Write args directly via RBP before setting R10 so caller-saved R10 arg vregs aren't clobbered */
                    for (int a = 0; a < inst->call_argc; a++) {
                        X64LoadVReg(&buf, &lay, ssa, inst->call_args[a], 0);
                        X64MovMR_Rbp(&buf, child_start_off + a * 8, 0);
                    }
                    for (int m = inst->call_argc; m < ssa->nlocals; m++) {
                        X64MovRI64(&buf, 0, ValNull());
                        X64MovMR_Rbp(&buf, child_start_off + m * 8, 0);
                    }
                    X64LeaRbp(&buf, 10 /* R10 */, child_start_off);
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
                case JIR_CALL_FN: {
                    int nslots = (inst->call_argc > 0) ? inst->call_argc : 1;
                    int child_start_off = lay.child_base_off - (nslots - 1) * 8;
                    for (int a = 0; a < inst->call_argc; a++) {
                        X64LoadVReg(&buf, &lay, ssa, inst->call_args[a], 0);
                        X64MovMR_Rbp(&buf, child_start_off + a * 8, 0);
                    }
                    X64LeaRbp(&buf, 10 /* R10 */, child_start_off);
                    X64MovRM_Rbp(&buf, 0 /* RAX = vm */, lay.vm_off);
                    X64MovRI64(&buf, 1 /* RCX = fnid */, (uint64_t)(uint32_t)inst->slot);
                    X64MovRI64(&buf, 2 /* RDX = argc */, (uint64_t)(uint32_t)inst->call_argc);
                    X64EmitCall4(&buf, (void *)JitMethodCallFn, 0, 1, 2, 10);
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

    void *exec = JITAllocExecMem(buf.size);
    if (exec) {
        memcpy(exec, buf.code, (size_t)buf.size);
        JITMarkExecMem(exec, buf.size);
    }
    JITBufferFree(&buf);
    return exec;
}

#else
void *CompileX64Method(VM *vm, FnProto *fn) {
    (void)vm; (void)fn;
    return NULL;
}
#endif
