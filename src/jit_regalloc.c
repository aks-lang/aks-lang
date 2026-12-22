// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "jit_regalloc.h"
#include "vm_internal.h"
#include "opcode.h"
#include "cap_sandbox.h"
#include <stdlib.h>
#include <string.h>

int gAksJitExtraOptPasses = 0;

typedef struct {
    int ip;
    uint8_t op;
    int len;
    int64_t ival;
    double fval;
    int slot;
    int argc;
    int jump_ip;   /* resolved target byte offset, or -1 */
    int target_blk;
} DecodedInst;

static int JitOpLen(uint8_t op) {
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
        case OPADD: case OPSUB: case OPMUL: case OPDIV: case OPMOD:
        case OPEQ: case OPNEQ: case OPLT: case OPGT: case OPLTE: case OPGTE:
        case OPAND: case OPOR: case OPNOT: case OPNEG:
            return 1;
        case OPJUMP: case OPJUMPIFFALSE: case OPTRYPUSH:
        case OPCOALESCE: case OPJUMPIFNULL:
        case OPDEFERPUSH: case OPERRDEFERPUSH:
            return 5;
        case OPCALL: case OPTAILCALL: case OPSPAWN: case OP_EFFECT_PERFORM:
            return 4;
        case OPRETURN: case OPRETURNVAL:
        case OPARRGET: case OPARRSET:
        case OPINC: case OPDEC:
        case OPRANGE: case OPPRINTREPL: case OPAWAIT:
        case OPSHL: case OPSHR: case OPBITAND: case OPBITOR: case OPBITXOR: case OPBITNOT:
        case OPAPPLY: case OPTYPEOF:
        case OPCASTINT: case OPCASTFLOAT: case OPCASTBOOL: case OPCASTSTR:
        case OP_STATIC_RELEASE: case OPISERR: case OPUNWRAP:
        case OPDEFERPOP: case OPDEFERRET: case OPDEREF: case OPCLONESTRUCT:
        case OP_EFFECT_PUSH: case OP_EFFECT_POP: case OP_EFFECT_RESUME:
            return 1;
        case OPNEWARR: case OPNEWSTRUCT: case OPGETFIELD: case OPSETFIELD:
        case OPPUSHFN: case OPPUSHREF: case OPINVALIDATE: case OPNEWTUPLE: case OPASM:
            return 3;
        case OPCALLDYNAMIC: case OPRESTARGS:
            return 2;
        default:
            return 1;
    }
}

static int JitOpSupported(uint8_t op, FnProto *fn, const DecodedInst *di) {
    switch (op) {
        case OPHALT:
        case OPPUSHINT: case OPPUSHFLOAT: case OPPUSHBOOL: case OPPUSHNULL:
        case OPLOAD: case OPSTORE: case OPDUP: case OPPOP:
        case OPADD: case OPSUB: case OPMUL: case OPDIV: case OPMOD:
        case OPEQ: case OPNEQ: case OPLT: case OPGT: case OPLTE: case OPGTE:
        case OPAND: case OPOR: case OPNOT: case OPNEG:
        case OPINC: case OPDEC:
        case OPSHL: case OPSHR: case OPBITAND: case OPBITOR: case OPBITXOR: case OPBITNOT:
        case OPCASTINT: case OPCASTFLOAT: case OPCASTBOOL:
        case OPARRGET: case OPARRSET:
        case OPLOADGLOBAL: case OPSTOREGLOBAL:
        case OP_STATIC_RELEASE:
        case OPJUMP: case OPJUMPIFFALSE: case OPJUMPIFNULL: case OPCOALESCE:
        case OPRETURN: case OPRETURNVAL:
            return 1;
        case OPCALL:
            /* Self-recursion emits JIR_CALL_SELF; general calls emit JIR_CALL_FN */
            return (fn && di && di->slot >= 0 && di->argc <= JIT_MAX_CALL_ARGS);
        default:
            return 0;
    }
}

static int JitFindInstByIP(const DecodedInst *raw, int count, int ip) {
    int lo = 0, hi = count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (raw[mid].ip == ip) return mid;
        if (raw[mid].ip < ip) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static void JitAddPred(JitCfgBlock *blk, int pred_id) {
    for (int i = 0; i < blk->pred_count; i++) {
        if (blk->preds[i] == pred_id) return;
    }
    if (blk->pred_count >= blk->pred_cap) {
        int nc = blk->pred_cap ? blk->pred_cap * 2 : 4;
        blk->preds = (int *)realloc(blk->preds, (size_t)nc * sizeof(int));
        blk->pred_cap = nc;
    }
    blk->preds[blk->pred_count++] = pred_id;
}

static int JitEmitIR(JitCfgBlock *blk, JitIRInst inst) {
    if (blk->inst_count >= blk->inst_cap) {
        int nc = blk->inst_cap ? blk->inst_cap * 2 : 16;
        blk->insts = (JitIRInst *)realloc(blk->insts, (size_t)nc * sizeof(JitIRInst));
        blk->inst_cap = nc;
    }
    int idx = blk->inst_count++;
    blk->insts[idx] = inst;
    return idx;
}

static JitIRInst JitMakeIR(JitIRKind kind) {
    JitIRInst inst;
    memset(&inst, 0, sizeof(inst));
    inst.kind = kind;
    inst.vtype = JVT_ANY;
    inst.dst = -1;
    inst.src1 = -1;
    inst.src2 = -1;
    inst.src3 = -1;
    inst.target_blk = -1;
    inst.target_blk2 = -1;
    inst.pos = -1;
    return inst;
}

static void JitComputeRPO_DFS(JitMethodSSA *ssa, int b, uint8_t *vis, int *post, int *post_cnt) {
    vis[b] = 1;
    for (int i = 0; i < ssa->blocks[b].succ_count; i++) {
        int s = ssa->blocks[b].succs[i];
        if (s >= 0 && !vis[s]) JitComputeRPO_DFS(ssa, s, vis, post, post_cnt);
    }
    post[(*post_cnt)++] = b;
}

static int JitIntersectDom(const JitMethodSSA *ssa, int b1, int b2) {
    int f1 = b1, f2 = b2;
    while (f1 != f2) {
        while (ssa->blocks[f1].rpo_idx > ssa->blocks[f2].rpo_idx) {
            f1 = ssa->blocks[f1].idom;
            if (f1 < 0) return 0;
        }
        while (ssa->blocks[f2].rpo_idx > ssa->blocks[f1].rpo_idx) {
            f2 = ssa->blocks[f2].idom;
            if (f2 < 0) return 0;
        }
    }
    return f1;
}

static void JitComputeDominators(JitMethodSSA *ssa) {
    for (int i = 0; i < ssa->nblocks; i++) ssa->blocks[i].idom = -1;
    ssa->blocks[0].idom = 0;
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int r = 1; r < ssa->n_rpo; r++) {
            int b = ssa->rpo_order[r];
            int new_idom = -1;
            for (int p = 0; p < ssa->blocks[b].pred_count; p++) {
                int pr = ssa->blocks[b].preds[p];
                if (!ssa->blocks[pr].reachable || ssa->blocks[pr].idom < 0) continue;
                if (new_idom < 0) new_idom = pr;
                else new_idom = JitIntersectDom(ssa, pr, new_idom);
            }
            if (new_idom >= 0 && ssa->blocks[b].idom != new_idom) {
                ssa->blocks[b].idom = new_idom;
                changed = 1;
            }
        }
    }
}

static void JitMarkLoopDepth(JitMethodSSA *ssa) {
    uint8_t *in_loop = (uint8_t *)malloc((size_t)ssa->nblocks);
    int *wl = (int *)malloc((size_t)ssa->nblocks * sizeof(int));
    if (!in_loop || !wl) {
        free(in_loop); free(wl);
        return;
    }
    for (int i = 0; i < ssa->n_rpo; i++) {
        int tail = ssa->rpo_order[i];
        for (int s = 0; s < ssa->blocks[tail].succ_count; s++) {
            int hdr = ssa->blocks[tail].succs[s];
            if (hdr < 0 || !ssa->blocks[hdr].reachable) continue;
            if (ssa->blocks[tail].rpo_idx < ssa->blocks[hdr].rpo_idx) continue;
            memset(in_loop, 0, (size_t)ssa->nblocks);
            in_loop[hdr] = 1;
            int wtop = 0;
            if (!in_loop[tail]) {
                in_loop[tail] = 1;
                wl[wtop++] = tail;
            }
            while (wtop > 0) {
                int cur = wl[--wtop];
                for (int p = 0; p < ssa->blocks[cur].pred_count; p++) {
                    int pr = ssa->blocks[cur].preds[p];
                    if (ssa->blocks[pr].reachable && !in_loop[pr]) {
                        in_loop[pr] = 1;
                        wl[wtop++] = pr;
                    }
                }
            }
            for (int b = 0; b < ssa->nblocks; b++) {
                if (in_loop[b]) ssa->blocks[b].loop_depth++;
            }
        }
    }
    free(in_loop);
    free(wl);
}

static int JitInstClobbersCallerRegs(const JitIRInst *inst) {
    switch (inst->kind) {
        case JIR_ARRGET:
        case JIR_ARRSET:
        case JIR_LOADGLOBAL:
        case JIR_STOREGLOBAL:
        case JIR_CALL_SELF:
        case JIR_CALL_FN:
        case JIR_RELEASE_VAL:
        case JIR_CASTINT:
        case JIR_CASTFLOAT:
        case JIR_CASTBOOL:
            return 1;
        case JIR_SHL:
        case JIR_SHR:
        case JIR_BITAND:
        case JIR_BITOR:
        case JIR_BITXOR:
        case JIR_BITNOT:
        case JIR_AND:
        case JIR_OR:
        case JIR_NOT:
            return 1;
        case JIR_DIV:
        case JIR_MOD:
            return (inst->vtype != JVT_FLOAT);
        case JIR_EQ:
        case JIR_NEQ:
        case JIR_NEG:
        case JIR_INC:
        case JIR_DEC:
            return (inst->vtype != JVT_INT);
        case JIR_ADD:
        case JIR_SUB:
        case JIR_MUL:
        case JIR_LT:
        case JIR_GT:
        case JIR_LTE:
        case JIR_GTE:
            return (inst->vtype != JVT_INT);
        case JIR_JIF:
            return (inst->vtype == JVT_ANY);
        default:
            return 0;
    }
}

static int JitInstIsOwnedHeap(const JitIRInst *inst) {
    switch (inst->kind) {
        case JIR_ARRGET:
        case JIR_LOADGLOBAL:
        case JIR_CALL_SELF:
        case JIR_CALL_FN:
            return 1;
        case JIR_ADD:
            return (inst->vtype == JVT_ANY);
        default:
            return 0;
    }
}

static JitValType JitInferBinType(JitIRKind op, JitValType a, JitValType b) {
    if (op == JIR_EQ || op == JIR_NEQ || op == JIR_LT || op == JIR_GT ||
        op == JIR_LTE || op == JIR_GTE || op == JIR_AND || op == JIR_OR || op == JIR_NOT) {
        return JVT_BOOL;
    }
    if (op == JIR_SHL || op == JIR_SHR || op == JIR_BITAND || op == JIR_BITOR ||
        op == JIR_BITXOR || op == JIR_BITNOT || op == JIR_MOD) {
        return JVT_INT;
    }
    if (op == JIR_DIV) {
        if (a == JVT_FLOAT || b == JVT_FLOAT) return JVT_FLOAT;
        if (a == JVT_INT && b == JVT_INT) return JVT_INT;
        return JVT_ANY;
    }
    if (a == JVT_INT && b == JVT_INT) return JVT_INT;
    if ((a == JVT_FLOAT && (b == JVT_FLOAT || b == JVT_INT)) ||
        (b == JVT_FLOAT && (a == JVT_FLOAT || a == JVT_INT))) {
        return JVT_FLOAT;
    }
    return JVT_ANY;
}

typedef struct {
    JitIRKind op;
    int dst_var;   /* >= 0 if assigns local/stack variable */
    int vreg;
    int src1;
    int src2;
    int src3;
    int64_t ival;
    double fval;
    int slot;
    int argc;
    int args[JIT_MAX_CALL_ARGS];
    int targ1;
    int targ2;
    JitIRInst phi_stub;
} PendingOp;

static int JitStackDelta(uint8_t op, int argc, int *pop_out, int *push_out) {
    int pop = 0, push = 0;
    switch (op) {
        case OPPUSHINT: case OPPUSHFLOAT: case OPPUSHBOOL: case OPPUSHNULL:
        case OPLOAD: case OPLOADGLOBAL:
            push = 1; break;
        case OPSTORE: case OPSTOREGLOBAL: case OPPOP: case OP_STATIC_RELEASE:
            pop = 1; break;
        case OPDUP:
            pop = 1; push = 2; break;
        case OPADD: case OPSUB: case OPMUL: case OPDIV: case OPMOD:
        case OPEQ: case OPNEQ: case OPLT: case OPGT: case OPLTE: case OPGTE:
        case OPAND: case OPOR:
        case OPSHL: case OPSHR: case OPBITAND: case OPBITOR: case OPBITXOR:
            pop = 2; push = 1; break;
        case OPNOT: case OPNEG: case OPINC: case OPDEC: case OPBITNOT:
        case OPCASTINT: case OPCASTFLOAT: case OPCASTBOOL:
            pop = 1; push = 1; break;
        case OPARRGET:
            pop = 2; push = 1; break;
        case OPARRSET:
            pop = 3; push = 1; break;
        case OPCALL:
            pop = argc; push = 1; break;
        case OPJUMPIFFALSE:
            pop = 1; break;
        case OPCOALESCE: case OPJUMPIFNULL:
            break; /* peeks stack[vtop-1]; edge-specific */
        case OPRETURNVAL:
            pop = 1; break;
        default:
            break;
    }
    if (pop_out) *pop_out = pop;
    if (push_out) *push_out = push;
    return push - pop;
}

/* Cytron SSA Construction helpers */
typedef struct {
    JitMethodSSA *ssa;
    FnProto *fn;
    int nvars;
    int **dom_children;
    int *dom_child_count;
    int *def_stack;     /* flat [nvars * max_stack_depth] */
    int *def_sp;
    int max_stk;
    const DecodedInst *raw;
    int raw_count;
    int max_vtop;
    int has_error;
} SsaBuildCtx;

static int NewVReg(JitMethodSSA *ssa) {
    return ssa->nvregs++;
}

static void PushVarDef(SsaBuildCtx *ctx, int var, int vreg) {
    if (var < 0 || var >= ctx->nvars) return;
    int sp = ctx->def_sp[var];
    if (sp < ctx->max_stk) {
        ctx->def_stack[var * ctx->max_stk + sp] = vreg;
        ctx->def_sp[var] = sp + 1;
    }
}

static int TopVarDef(const SsaBuildCtx *ctx, int var) {
    if (var < 0 || var >= ctx->nvars) return -1;
    int sp = ctx->def_sp[var];
    if (sp <= 0) return -1;
    return ctx->def_stack[var * ctx->max_stk + sp - 1];
}

static void EmitBlockRename(SsaBuildCtx *ctx, int b) {
    if (ctx->has_error) return;
    JitMethodSSA *ssa = ctx->ssa;
    JitCfgBlock *blk = &ssa->blocks[b];
    int *saved_sp = (int *)malloc((size_t)ctx->nvars * sizeof(int));
    if (!saved_sp) { ctx->has_error = 1; return; }
    memcpy(saved_sp, ctx->def_sp, (size_t)ctx->nvars * sizeof(int));

    /* Rename existing PHI defs in block header */
    for (int i = 0; i < blk->inst_count; i++) {
        if (blk->insts[i].kind != JIR_PHI) break;
        int var = blk->insts[i].slot;
        int v = NewVReg(ssa);
        blk->insts[i].dst = v;
        PushVarDef(ctx, var, v);
    }

    int vstack[256];
    int sp = blk->entry_vtop;
    for (int s = 0; s < sp; s++) {
        int cur = TopVarDef(ctx, ssa->nlocals + s);
        vstack[s] = (cur >= 0) ? cur : 0;
    }

    for (int idx = blk->start_ip; idx <= blk->end_ip; idx++) {
        const DecodedInst *di = &ctx->raw[idx];
        switch (di->op) {
            case OPPUSHINT: {
                int v = NewVReg(ssa);
                JitIRInst ir = JitMakeIR(JIR_CONST_INT);
                ir.dst = v; ir.ival = di->ival; ir.vtype = JVT_INT;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPPUSHFLOAT: {
                int v = NewVReg(ssa);
                JitIRInst ir = JitMakeIR(JIR_CONST_FLOAT);
                ir.dst = v; ir.fval = di->fval; ir.vtype = JVT_FLOAT;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPPUSHBOOL: {
                int v = NewVReg(ssa);
                JitIRInst ir = JitMakeIR(JIR_CONST_BOOL);
                ir.dst = v; ir.ival = di->ival; ir.vtype = JVT_BOOL;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPPUSHNULL: {
                int v = NewVReg(ssa);
                JitIRInst ir = JitMakeIR(JIR_CONST_NULL);
                ir.dst = v; ir.vtype = JVT_NULL;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPLOAD: {
                int cur = TopVarDef(ctx, di->slot);
                if (cur < 0) {
                    cur = NewVReg(ssa);
                    JitIRInst ir = JitMakeIR(JIR_ENTRY_LOCAL);
                    ir.dst = cur; ir.slot = di->slot;
                    JitEmitIR(blk, ir);
                    PushVarDef(ctx, di->slot, cur);
                }
                vstack[sp++] = cur;
                break;
            }
            case OPSTORE: {
                int rhs = vstack[--sp];
                PushVarDef(ctx, di->slot, rhs);
                break;
            }
            case OPDUP: {
                int top = vstack[sp - 1];
                vstack[sp++] = top;
                break;
            }
            case OPPOP:
            case OP_STATIC_RELEASE: {
                sp--;
                break;
            }
            case OPLOADGLOBAL: {
                ssa->has_heap_ops = 1;
                ssa->has_calls = 1;
                int v = NewVReg(ssa);
                JitIRInst ir = JitMakeIR(JIR_LOADGLOBAL);
                ir.dst = v; ir.slot = di->slot; ir.vtype = JVT_ANY;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPSTOREGLOBAL: {
                ssa->has_heap_ops = 1;
                ssa->has_calls = 1;
                int rhs = vstack[--sp];
                JitIRInst ir = JitMakeIR(JIR_STOREGLOBAL);
                ir.src1 = rhs; ir.slot = di->slot;
                JitEmitIR(blk, ir);
                break;
            }
            case OPADD: case OPSUB: case OPMUL: case OPDIV: case OPMOD:
            case OPEQ: case OPNEQ: case OPLT: case OPGT: case OPLTE: case OPGTE:
            case OPAND: case OPOR:
            case OPSHL: case OPSHR: case OPBITAND: case OPBITOR: case OPBITXOR: {
                int breg = vstack[--sp];
                int areg = vstack[--sp];
                int v = NewVReg(ssa);
                JitIRKind k = JIR_ADD;
                switch (di->op) {
                    case OPADD: k = JIR_ADD; break;
                    case OPSUB: k = JIR_SUB; break;
                    case OPMUL: k = JIR_MUL; break;
                    case OPDIV: k = JIR_DIV; break;
                    case OPMOD: k = JIR_MOD; break;
                    case OPEQ: k = JIR_EQ; break;
                    case OPNEQ: k = JIR_NEQ; break;
                    case OPLT: k = JIR_LT; break;
                    case OPGT: k = JIR_GT; break;
                    case OPLTE: k = JIR_LTE; break;
                    case OPGTE: k = JIR_GTE; break;
                    case OPAND: k = JIR_AND; break;
                    case OPOR: k = JIR_OR; break;
                    case OPSHL: k = JIR_SHL; break;
                    case OPSHR: k = JIR_SHR; break;
                    case OPBITAND: k = JIR_BITAND; break;
                    case OPBITOR: k = JIR_BITOR; break;
                    case OPBITXOR: k = JIR_BITXOR; break;
                    default: break;
                }
                JitIRInst ir = JitMakeIR(k);
                ir.dst = v; ir.src1 = areg; ir.src2 = breg;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPNOT: case OPNEG: case OPBITNOT: case OPINC: case OPDEC:
            case OPCASTINT: case OPCASTFLOAT: case OPCASTBOOL: {
                int areg = vstack[--sp];
                int v = NewVReg(ssa);
                JitIRKind k = JIR_NEG;
                switch (di->op) {
                    case OPNOT: k = JIR_NOT; break;
                    case OPNEG: k = JIR_NEG; break;
                    case OPBITNOT: k = JIR_BITNOT; break;
                    case OPINC: k = JIR_INC; break;
                    case OPDEC: k = JIR_DEC; break;
                    case OPCASTINT: k = JIR_CASTINT; ssa->has_calls = 1; break;
                    case OPCASTFLOAT: k = JIR_CASTFLOAT; ssa->has_calls = 1; break;
                    case OPCASTBOOL: k = JIR_CASTBOOL; ssa->has_calls = 1; break;
                    default: break;
                }
                JitIRInst ir = JitMakeIR(k);
                ir.dst = v; ir.src1 = areg;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPARRGET: {
                ssa->has_heap_ops = 1;
                ssa->has_calls = 1;
                int idxv = vstack[--sp];
                int arrv = vstack[--sp];
                int v = NewVReg(ssa);
                JitIRInst ir = JitMakeIR(JIR_ARRGET);
                ir.dst = v; ir.src1 = arrv; ir.src2 = idxv;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPARRSET: {
                ssa->has_heap_ops = 1;
                ssa->has_calls = 1;
                int idxv = vstack[--sp];
                int arrv = vstack[--sp];
                int valv = vstack[--sp];
                JitIRInst ir = JitMakeIR(JIR_ARRSET);
                ir.src1 = arrv; ir.src2 = idxv; ir.src3 = valv;
                JitEmitIR(blk, ir);
                vstack[sp++] = valv;
                break;
            }
            case OPCALL: {
                ssa->has_calls = 1;
                int argc = di->argc;
                int is_self = (ctx->fn && di->slot == ctx->fn->id && argc == ctx->fn->paramcount);
                JitIRInst ir = JitMakeIR(is_self ? JIR_CALL_SELF : JIR_CALL_FN);
                ir.slot = di->slot;
                ir.call_argc = argc;
                for (int a = argc - 1; a >= 0; a--) {
                    ir.call_args[a] = vstack[--sp];
                }
                int v = NewVReg(ssa);
                ir.dst = v;
                JitEmitIR(blk, ir);
                vstack[sp++] = v;
                break;
            }
            case OPJUMP: {
                JitIRInst ir = JitMakeIR(JIR_JMP);
                ir.target_blk = di->target_blk;
                JitEmitIR(blk, ir);
                break;
            }
            case OPJUMPIFFALSE: {
                int condv = vstack[--sp];
                JitIRInst ir = JitMakeIR(JIR_JIF);
                ir.src1 = condv;
                ir.target_blk = blk->succs[0];
                ir.target_blk2 = di->target_blk;
                JitEmitIR(blk, ir);
                break;
            }
            case OPJUMPIFNULL: {
                int val = vstack[sp - 1]; /* peeks without pop */
                JitIRInst ir = JitMakeIR(JIR_JIN);
                ir.src1 = val;
                ir.target_blk = blk->succs[0];
                ir.target_blk2 = di->target_blk;
                JitEmitIR(blk, ir);
                break;
            }
            case OPCOALESCE: {
                /* Jump to target if NOT null, keeping value on stack; else pop null and fallthrough */
                int val = vstack[sp - 1];
                JitIRInst ir = JitMakeIR(JIR_JIN);
                ir.src1 = val;
                /* For OPCOALESCE, fallthrough expects NULL popped (handled via edge exit stack below) */
                ir.target_blk = di->target_blk; /* non-null branch target */
                ir.target_blk2 = blk->succs[0]; /* null branch fallthrough */
                JitEmitIR(blk, ir);
                /* Edge stack for fallthrough has sp-1 */
                sp--;
                break;
            }
            case OPRETURNVAL: {
                int rv = vstack[--sp];
                JitIRInst ir = JitMakeIR(JIR_RETVAL);
                ir.src1 = rv;
                JitEmitIR(blk, ir);
                break;
            }
            case OPRETURN:
            case OPHALT: {
                JitEmitIR(blk, JitMakeIR(JIR_RET));
                break;
            }
            default:
                ctx->has_error = 1;
                free(saved_sp);
                return;
        }
    }

    /* Fallthrough to next sequential block if block did not end with terminator */
    if (blk->end_ip < blk->start_ip) {
        if (blk->succ_count == 1) {
            JitIRInst ir = JitMakeIR(JIR_JMP);
            ir.target_blk = blk->succs[0];
            JitEmitIR(blk, ir);
        }
    } else {
        const DecodedInst *last = &ctx->raw[blk->end_ip];
        if (last->op != OPJUMP && last->op != OPRETURN && last->op != OPRETURNVAL && last->op != OPHALT &&
            last->op != OPJUMPIFFALSE && last->op != OPJUMPIFNULL && last->op != OPCOALESCE) {
            if (blk->succ_count == 1) {
                JitIRInst ir = JitMakeIR(JIR_JMP);
                ir.target_blk = blk->succs[0];
                JitEmitIR(blk, ir);
            } else {
                JitEmitIR(blk, JitMakeIR(JIR_RET));
            }
        }
    }

    /* Fill PHI arguments in successor blocks for both locals and live stack slots */
    const DecodedInst *last = (blk->end_ip >= blk->start_ip) ? &ctx->raw[blk->end_ip] : NULL;
    for (int sidx = 0; sidx < blk->succ_count; sidx++) {
        int sblk_id = blk->succs[sidx];
        if (sblk_id < 0) continue;
        JitCfgBlock *succ = &ssa->blocks[sblk_id];
        int edge_sp = (last && last->op == OPCOALESCE && sblk_id == last->target_blk) ? succ->entry_vtop : sp;
        for (int i = 0; i < succ->inst_count; i++) {
            JitIRInst *phi = &succ->insts[i];
            if (phi->kind != JIR_PHI) break;
            if (phi->phi_count >= JIT_MAX_PHI_ARGS) {
                ctx->has_error = 1;
                free(saved_sp);
                return;
            }
            int v = -1;
            if (phi->slot < ssa->nlocals) {
                v = TopVarDef(ctx, phi->slot);
            } else {
                int sslot = phi->slot - ssa->nlocals;
                v = (sslot < edge_sp) ? vstack[sslot] : TopVarDef(ctx, phi->slot);
            }
            if (v < 0) v = 0;
            phi->phi_preds[phi->phi_count] = b;
            phi->phi_args[phi->phi_count] = v;
            phi->phi_count++;
        }
    }

    /* Recurse down dominator tree children */
    for (int c = 0; c < ctx->dom_child_count[b]; c++) {
        EmitBlockRename(ctx, ctx->dom_children[b][c]);
    }

    memcpy(ctx->def_sp, saved_sp, (size_t)ctx->nvars * sizeof(int));
    free(saved_sp);
}

static void JitPropagateValTypes(JitMethodSSA *ssa) {
    int nv = ssa->nvregs + 1;
    JitValType *vtypes = (JitValType *)calloc((size_t)nv, sizeof(JitValType));
    uint8_t *known = (uint8_t *)calloc((size_t)nv, 1);
    if (!vtypes || !known) { free(vtypes); free(known); return; }
    int changed = 1;
    for (int iter = 0; changed && iter < 16; iter++) {
        changed = 0;
        for (int r = 0; r < ssa->n_rpo; r++) {
            JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
            for (int i = 0; i < blk->inst_count; i++) {
                JitIRInst *inst = &blk->insts[i];
                JitValType nt = JVT_ANY;
                uint8_t nk = 1;
                switch (inst->kind) {
                    case JIR_CONST_INT: nt = JVT_INT; break;
                    case JIR_CONST_FLOAT: nt = JVT_FLOAT; break;
                    case JIR_CONST_BOOL: nt = JVT_BOOL; break;
                    case JIR_CONST_NULL: nt = JVT_NULL; break;
                    case JIR_MOV: nt = known[inst->src1] ? vtypes[inst->src1] : JVT_ANY; nk = known[inst->src1]; break;
                    case JIR_CASTINT: nt = JVT_INT; break;
                    case JIR_CASTFLOAT: nt = JVT_FLOAT; break;
                    case JIR_CASTBOOL: nt = JVT_BOOL; break;
                    case JIR_NEG:
                    case JIR_INC:
                    case JIR_DEC:
                        nt = known[inst->src1] ? vtypes[inst->src1] : JVT_ANY;
                        nk = known[inst->src1];
                        break;
                    case JIR_ADD: case JIR_SUB: case JIR_MUL: case JIR_DIV: case JIR_MOD:
                    case JIR_SHL: case JIR_SHR: case JIR_BITAND: case JIR_BITOR: case JIR_BITXOR:
                    case JIR_EQ: case JIR_NEQ: case JIR_LT: case JIR_GT: case JIR_LTE: case JIR_GTE:
                    case JIR_AND: case JIR_OR:
                        if (!known[inst->src1] || !known[inst->src2]) {
                            nt = JVT_ANY; nk = 0;
                        } else {
                            nt = JitInferBinType(inst->kind, vtypes[inst->src1], vtypes[inst->src2]);
                        }
                        break;
                    case JIR_NOT:
                        nt = JVT_BOOL;
                        break;
                    case JIR_BITNOT:
                        nt = JVT_INT;
                        break;
                    case JIR_PHI: {
                        int first = 1;
                        nk = 0;
                        for (int p = 0; p < inst->phi_count; p++) {
                            int pa = inst->phi_args[p];
                            if (pa < 0 || pa >= nv || !known[pa]) continue;
                            JitValType pt = vtypes[pa];
                            if (first) { nt = pt; nk = 1; first = 0; continue; }
                            if (pt == JVT_ANY) { nt = JVT_ANY; break; }
                            if (pt != nt) {
                                if ((pt == JVT_FLOAT && nt == JVT_INT) || (pt == JVT_INT && nt == JVT_FLOAT)) {
                                    nt = JVT_FLOAT;
                                } else {
                                    nt = JVT_ANY;
                                    break;
                                }
                            }
                        }
                        break;
                    }
                    default:
                        nt = JVT_ANY;
                        break;
                }
                if (inst->dst >= 0 && inst->dst < nv) {
                    if (known[inst->dst] != nk || vtypes[inst->dst] != nt) {
                        known[inst->dst] = nk;
                        vtypes[inst->dst] = nt;
                        changed = 1;
                    }
                }
            }
        }
    }
    /* Finalize any unresolved optimistic vregs back to JVT_ANY before emitting code. */
    for (int v = 0; v < nv; v++) {
        if (!known[v]) vtypes[v] = JVT_ANY;
    }
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *inst = &blk->insts[i];
            if (inst->kind == JIR_JIF || inst->kind == JIR_JIN) {
                if (inst->src1 >= 0 && inst->src1 < nv) inst->vtype = vtypes[inst->src1];
            } else if (inst->dst >= 0 && inst->dst < nv) {
                inst->vtype = vtypes[inst->dst];
            }
        }
    }
    if (ssa->intervals) {
        for (int v = 0; v < ssa->nvregs; v++) ssa->intervals[v].vtype = vtypes[v];
    }
    free(known);
    free(vtypes);
}

static void JitRecordEdgeMove(JitMethodSSA *ssa, int pred_blk, int succ_blk, int dst_vreg, int src_vreg) {
    if (dst_vreg == src_vreg || dst_vreg < 0 || src_vreg < 0) return;
    JitEdgeMoves *em = NULL;
    for (int i = 0; i < ssa->num_edge_moves; i++) {
        if (ssa->edge_moves[i].pred_blk == pred_blk && ssa->edge_moves[i].succ_blk == succ_blk) {
            em = &ssa->edge_moves[i];
            break;
        }
    }
    if (!em) {
        ssa->edge_moves = (JitEdgeMoves *)realloc(ssa->edge_moves,
                                                  (size_t)(ssa->num_edge_moves + 1) * sizeof(JitEdgeMoves));
        em = &ssa->edge_moves[ssa->num_edge_moves++];
        memset(em, 0, sizeof(*em));
        em->pred_blk = pred_blk;
        em->succ_blk = succ_blk;
    }
    if (em->move_count >= em->move_cap) {
        int nc = em->move_cap ? em->move_cap * 2 : 4;
        em->moves = (JitPhiMove *)realloc(em->moves, (size_t)nc * sizeof(JitPhiMove));
        em->move_cap = nc;
    }
    em->moves[em->move_count].dst_vreg = dst_vreg;
    em->moves[em->move_count].src_vreg = src_vreg;
    em->move_count++;
}

static void JitComputeLivenessAndIntervals(JitMethodSSA *ssa) {
    int n = ssa->nblocks;
    int V = ssa->nvregs;
    int words = (V + 63) / 64;
    if (words <= 0) words = 1;

    uint64_t *live_in = (uint64_t *)calloc((size_t)(n * words), sizeof(uint64_t));
    uint64_t *live_out = (uint64_t *)calloc((size_t)(n * words), sizeof(uint64_t));
    uint64_t *tmp = (uint64_t *)calloc((size_t)words, sizeof(uint64_t));
    uint8_t *clobber_pos = NULL;
    if (!live_in || !live_out || !tmp) {
        free(live_in); free(live_out); free(tmp);
        return;
    }

    /* Assign linear positions in RPO order */
    int pos = 0;
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        blk->start_pos = pos;
        for (int i = 0; i < blk->inst_count; i++) {
            blk->insts[i].pos = pos++;
        }
        blk->end_pos = (blk->inst_count > 0) ? (pos - 1) : blk->start_pos;
    }
    int total_pos = pos + 1;
    clobber_pos = (uint8_t *)calloc((size_t)total_pos, 1);

    /* Backward iterative dataflow liveness over reachable CFG */
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int r = ssa->n_rpo - 1; r >= 0; r--) {
            int b = ssa->rpo_order[r];
            JitCfgBlock *blk = &ssa->blocks[b];
            uint64_t *out = &live_out[b * words];
            uint64_t *in = &live_in[b * words];

            memset(out, 0, (size_t)words * sizeof(uint64_t));
            for (int s = 0; s < blk->succ_count; s++) {
                int sb = blk->succs[s];
                if (sb < 0 || !ssa->blocks[sb].reachable) continue;
                uint64_t *sin = &live_in[sb * words];
                for (int w = 0; w < words; w++) out[w] |= sin[w];
                /* Phi definitions are excluded from succ live_in on entry,
                 * while matching incoming phi args for edge (b -> sb) become live-out of b. */
                JitCfgBlock *sblk = &ssa->blocks[sb];
                for (int i = 0; i < sblk->inst_count && sblk->insts[i].kind == JIR_PHI; i++) {
                    const JitIRInst *phi = &sblk->insts[i];
                    if (phi->dst >= 0 && phi->dst < V) {
                        out[phi->dst >> 6] &= ~(1ULL << (phi->dst & 63));
                    }
                    for (int p = 0; p < phi->phi_count; p++) {
                        if (phi->phi_preds[p] == b && phi->phi_args[p] >= 0 && phi->phi_args[p] < V) {
                            int pv = phi->phi_args[p];
                            out[pv >> 6] |= (1ULL << (pv & 63));
                        }
                    }
                }
            }

            memcpy(tmp, out, (size_t)words * sizeof(uint64_t));
            for (int i = blk->inst_count - 1; i >= 0; i--) {
                const JitIRInst *inst = &blk->insts[i];
                if (inst->kind == JIR_PHI) {
                    if (inst->dst >= 0 && inst->dst < V) {
                        tmp[inst->dst >> 6] &= ~(1ULL << (inst->dst & 63));
                    }
                    continue;
                }
                if (inst->dst >= 0 && inst->dst < V) {
                    tmp[inst->dst >> 6] &= ~(1ULL << (inst->dst & 63));
                }
                if (inst->src1 >= 0 && inst->src1 < V) tmp[inst->src1 >> 6] |= (1ULL << (inst->src1 & 63));
                if (inst->src2 >= 0 && inst->src2 < V) tmp[inst->src2 >> 6] |= (1ULL << (inst->src2 & 63));
                if (inst->src3 >= 0 && inst->src3 < V) tmp[inst->src3 >> 6] |= (1ULL << (inst->src3 & 63));
                if (inst->kind == JIR_CALL_SELF || inst->kind == JIR_CALL_FN) {
                    for (int a = 0; a < inst->call_argc; a++) {
                        int av = inst->call_args[a];
                        if (av >= 0 && av < V) tmp[av >> 6] |= (1ULL << (av & 63));
                    }
                }
            }

            for (int w = 0; w < words; w++) {
                if (in[w] != tmp[w]) {
                    in[w] = tmp[w];
                    changed = 1;
                }
            }
        }
    }

    /* Initialize intervals */
    for (int v = 0; v < V; v++) {
        ssa->intervals[v].vreg = v;
        ssa->intervals[v].start = total_pos;
        ssa->intervals[v].end = -1;
        ssa->intervals[v].phys_reg = -1;
        ssa->intervals[v].spill_slot = -1;
        ssa->intervals[v].crosses_call = 0;
        ssa->intervals[v].loop_weight = 0;
    }

    #define EXTEND_INTERVAL(vr, s_pos, e_pos, w) do { \
        if ((vr) >= 0 && (vr) < V) { \
            if ((s_pos) < ssa->intervals[(vr)].start) ssa->intervals[(vr)].start = (s_pos); \
            if ((e_pos) > ssa->intervals[(vr)].end)   ssa->intervals[(vr)].end   = (e_pos); \
            ssa->intervals[(vr)].loop_weight += (1 + (w) * 10); \
        } \
    } while (0)

    for (int r = 0; r < ssa->n_rpo; r++) {
        int b = ssa->rpo_order[r];
        JitCfgBlock *blk = &ssa->blocks[b];
        int bstart = blk->start_pos;
        int bend = blk->end_pos;
        /* Live_out extends across whole block [bstart, bend] */
        const uint64_t *out = &live_out[b * words];
        for (int w = 0; w < words; w++) {
            uint64_t bits = out[w];
            while (bits) {
                int bit = 0;
                uint64_t x = bits;
                while ((x & 1ULL) == 0) { x >>= 1; bit++; }
                int v = w * 64 + bit;
                if (v < V) EXTEND_INTERVAL(v, bstart, bend, blk->loop_depth);
                bits &= ~(1ULL << bit);
            }
        }
        /* Backward scan inside block narrows non-live-out intervals accurately */
        for (int i = blk->inst_count - 1; i >= 0; i--) {
            const JitIRInst *inst = &blk->insts[i];
            int p = inst->pos;
            if (JitInstClobbersCallerRegs(inst) && clobber_pos) {
                clobber_pos[p] = 1;
            }
            if (inst->kind == JIR_PHI) {
                if (inst->dst >= 0) {
                    EXTEND_INTERVAL(inst->dst, bstart, bstart, blk->loop_depth);
                }
                continue;
            }
            if (inst->dst >= 0) {
                EXTEND_INTERVAL(inst->dst, p, p, blk->loop_depth);
                if (JitInstIsOwnedHeap(inst)) ssa->intervals[inst->dst].is_owned_heap = 1;
            }
            if (inst->src1 >= 0) EXTEND_INTERVAL(inst->src1, bstart, p, blk->loop_depth);
            if (inst->src2 >= 0) EXTEND_INTERVAL(inst->src2, bstart, p, blk->loop_depth);
            if (inst->src3 >= 0) EXTEND_INTERVAL(inst->src3, bstart, p, blk->loop_depth);
            if (inst->kind == JIR_CALL_SELF || inst->kind == JIR_CALL_FN) {
                for (int a = 0; a < inst->call_argc; a++) {
                    EXTEND_INTERVAL(inst->call_args[a], bstart, p, blk->loop_depth);
                }
            }
        }
        /* Loop lifetime hole prevention (Wimmer): any variable live-in at loop header
         * extends to the end of the furthest back-edge tail in linear RPO order */
        for (int p = 0; p < blk->pred_count; p++) {
            int pr = blk->preds[p];
            if (ssa->blocks[pr].reachable && ssa->blocks[pr].rpo_idx >= blk->rpo_idx) {
                int back_end = ssa->blocks[pr].end_pos;
                const uint64_t *hin = &live_in[b * words];
                for (int w = 0; w < words; w++) {
                    uint64_t bits = hin[w];
                    while (bits) {
                        int bit = 0;
                        uint64_t x = bits;
                        while ((x & 1ULL) == 0) { x >>= 1; bit++; }
                        int v = w * 64 + bit;
                        if (v < V) EXTEND_INTERVAL(v, bstart, back_end, blk->loop_depth + 1);
                        bits &= ~(1ULL << bit);
                    }
                }
                for (int i = 0; i < blk->inst_count && blk->insts[i].kind == JIR_PHI; i++) {
                    int dv = blk->insts[i].dst;
                    if (dv >= 0 && dv < V) EXTEND_INTERVAL(dv, bstart, back_end, blk->loop_depth + 1);
                }
            }
        }
    }
    #undef EXTEND_INTERVAL

    /* Record crosses_call if any clobbering op lies strictly inside (start, end)
     * or equals start?Wait: dst of call starts AT p (call finishes producing dst, then saved),
     * so strictly (start < p && end > p) means v spans ACROSS the call! */
    for (int v = 0; v < V; v++) {
        int st = ssa->intervals[v].start;
        int en = ssa->intervals[v].end;
        if (en < st) continue;
        for (int p = st + 1; p < en && p < total_pos; p++) {
            if (clobber_pos[p]) {
                ssa->intervals[v].crosses_call = 1;
                break;
            }
        }
        /* Edge moves occur at pred end_pos: mark cross-call if pred terminator clobbers */
        if (ssa->intervals[v].start < ssa->intervals[v].end && clobber_pos[en]) {
            /* Input read before call completes doesn't need survival across call, unless used after */
        }
    }

    /* Emit parallel phi-edge move descriptors */
    for (int b = 0; b < n; b++) {
        JitCfgBlock *blk = &ssa->blocks[b];
        if (!blk->reachable) continue;
        for (int i = 0; i < blk->inst_count && blk->insts[i].kind == JIR_PHI; i++) {
            const JitIRInst *phi = &blk->insts[i];
            for (int p = 0; p < phi->phi_count; p++) {
                JitRecordEdgeMove(ssa, phi->phi_preds[p], b, phi->dst, phi->phi_args[p]);
            }
        }
    }

    free(live_in);
    free(live_out);
    free(tmp);
    free(clobber_pos);
}

static int CmpIntervalPtrStart(const void *a, const void *b) {
    const JitLiveInterval *ia = *(const JitLiveInterval *const *)a;
    const JitLiveInterval *ib = *(const JitLiveInterval *const *)b;
    if (ia->start != ib->start) return ia->start - ib->start;
    return ia->end - ib->end;
}

static void JitLinearScanAllocate(JitMethodSSA *ssa, int num_callee_regs, int num_caller_regs) {
    int total_regs = num_callee_regs + num_caller_regs;
    if (total_regs <= 0 || ssa->nvregs <= 0) return;

    JitLiveInterval **sorted = (JitLiveInterval **)malloc((size_t)ssa->nvregs * sizeof(JitLiveInterval *));
    JitLiveInterval **active = (JitLiveInterval **)malloc((size_t)ssa->nvregs * sizeof(JitLiveInterval *));
    uint8_t *reg_used = (uint8_t *)calloc((size_t)total_regs, 1);
    if (!sorted || !active || !reg_used) {
        free(sorted); free(active); free(reg_used);
        return;
    }

    int count = 0;
    for (int v = 0; v < ssa->nvregs; v++) {
        if (ssa->intervals[v].end >= ssa->intervals[v].start) {
            sorted[count++] = &ssa->intervals[v];
        }
    }
    if (count > 1) qsort(sorted, (size_t)count, sizeof(JitLiveInterval *), CmpIntervalPtrStart);

    int active_count = 0;
    for (int idx = 0; idx < count; idx++) {
        JitLiveInterval *cur = sorted[idx];
        /* Expire old intervals that ended BEFORE cur->start (<= allows immediate reuse of dead operand regs!) */
        for (int a = 0; a < active_count; ) {
            if (active[a]->end <= cur->start) {
                reg_used[active[a]->phys_reg] = 0;
                active[a] = active[--active_count];
            } else {
                a++;
            }
        }

        int reg = -1;
        if (!cur->crosses_call) {
            /* Prefer caller-saved registers first for short non-call-crossing temps */
            for (int r = num_callee_regs; r < total_regs; r++) {
                if (!reg_used[r]) { reg = r; break; }
            }
            if (reg < 0) {
                for (int r = 0; r < num_callee_regs; r++) {
                    if (!reg_used[r]) { reg = r; break; }
                }
            }
        } else {
            for (int r = 0; r < num_callee_regs; r++) {
                if (!reg_used[r]) { reg = r; break; }
            }
        }

        if (reg >= 0) {
            cur->phys_reg = reg;
            reg_used[reg] = 1;
            active[active_count++] = cur;
        } else {
            /* Poletto-Sarkar spill heuristic: spill eligible active interval with furthest end (if > cur->end) */
            int best_a = -1;
            int max_end = cur->end;
            int min_reg = 0;
            int max_reg = cur->crosses_call ? num_callee_regs : total_regs;
            for (int a = 0; a < active_count; a++) {
                if (active[a]->phys_reg >= min_reg && active[a]->phys_reg < max_reg &&
                    active[a]->end > max_end) {
                    max_end = active[a]->end;
                    best_a = a;
                }
            }
            if (best_a >= 0) {
                JitLiveInterval *sp = active[best_a];
                cur->phys_reg = sp->phys_reg;
                sp->phys_reg = -1;
                sp->spill_slot = ssa->num_spills++;
                active[best_a] = cur;
            } else {
                cur->spill_slot = ssa->num_spills++;
            }
        }
    }

    free(sorted);
    free(active);
    free(reg_used);
}

static void JitInsertOwnedReleases(JitMethodSSA *ssa) {
    if (!ssa->has_heap_ops || ssa->nvregs <= 0) return;
    /* Any owned heap temp whose lifetime does not enter a PHI, RETVAL, STOREGLOBAL, or ESCAPE
     * gets a clean JIR_RELEASE_VAL right after its last use within the defining block. */
    uint8_t *escapes = (uint8_t *)calloc((size_t)ssa->nvregs, 1);
    if (!escapes) return;
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            const JitIRInst *inst = &blk->insts[i];
            if (inst->kind == JIR_PHI) {
                for (int p = 0; p < inst->phi_count; p++) {
                    if (inst->phi_args[p] >= 0 && inst->phi_args[p] < ssa->nvregs) escapes[inst->phi_args[p]] = 1;
                }
                if (inst->dst >= 0 && inst->dst < ssa->nvregs) escapes[inst->dst] = 1;
            } else if (inst->kind == JIR_RETVAL || inst->kind == JIR_STOREGLOBAL) {
                if (inst->src1 >= 0 && inst->src1 < ssa->nvregs) escapes[inst->src1] = 1;
            } else if (inst->kind == JIR_ARRSET) {
                if (inst->src3 >= 0 && inst->src3 < ssa->nvregs) escapes[inst->src3] = 1;
            }
        }
    }
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *inst = &blk->insts[i];
            int v = inst->dst;
            if (v >= 0 && ssa->intervals[v].is_owned_heap && !escapes[v] &&
                ssa->intervals[v].end <= blk->end_pos && ssa->intervals[v].end >= inst->pos) {
                /* Find index matching ssa->intervals[v].end */
                int last_idx = -1;
                for (int k = i; k < blk->inst_count; k++) {
                    if (blk->insts[k].pos == ssa->intervals[v].end &&
                        blk->insts[k].kind != JIR_JMP && blk->insts[k].kind != JIR_RET &&
                        blk->insts[k].kind != JIR_RETVAL) {
                        last_idx = k;
                    }
                }
                if (last_idx >= i) {
                    /* Avoid inserting after terminal branch; insert right after last consumer */
                    JitIRKind lk = blk->insts[last_idx].kind;
                    int insert_pos = (lk == JIR_JIF || lk == JIR_JIN) ? last_idx : (last_idx + 1);
                    if (lk == JIR_JIF || lk == JIR_JIN) {
                        /* Only safe if release is AFTER condition evaluation; JIF evaluates src1 then tests, so cannot put before JIF! Skip cross-branch release here */
                    } else {
                        JitIRInst rel = JitMakeIR(JIR_RELEASE_VAL);
                        rel.src1 = v;
                        if (blk->inst_count >= blk->inst_cap) {
                            int nc = blk->inst_cap ? blk->inst_cap * 2 : 16;
                            blk->insts = (JitIRInst *)realloc(blk->insts, (size_t)nc * sizeof(JitIRInst));
                            blk->inst_cap = nc;
                        }
                        memmove(&blk->insts[insert_pos + 1], &blk->insts[insert_pos],
                                (size_t)(blk->inst_count - insert_pos) * sizeof(JitIRInst));
                        blk->insts[insert_pos] = rel;
                        blk->inst_count++;
                        if (insert_pos <= i) i++;
                    }
                }
            }
        }
    }
    free(escapes);
}

static int JitDominatesBlock(const JitMethodSSA *ssa, int a, int b) {
    int cur = b;
    int guard = 0;
    while (cur >= 0 && cur < ssa->nblocks && guard++ < 4096) {
        if (cur == a) return 1;
        int idom = ssa->blocks[cur].idom;
        if (idom == cur) break;
        cur = idom;
    }
    return 0;
}

static void JitRewriteVregUses(JitMethodSSA *ssa, int old_v, int new_v) {
    if (old_v < 0 || new_v < 0 || old_v == new_v) return;
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *inst = &blk->insts[i];
            if (inst->kind == JIR_NOP) continue;
            if (inst->src1 == old_v) inst->src1 = new_v;
            if (inst->src2 == old_v) inst->src2 = new_v;
            if (inst->src3 == old_v) inst->src3 = new_v;
            for (int a = 0; a < inst->call_argc; a++) {
                if (inst->call_args[a] == old_v) inst->call_args[a] = new_v;
            }
            if (inst->kind == JIR_PHI) {
                for (int p = 0; p < inst->phi_count; p++) {
                    if (inst->phi_args[p] == old_v) inst->phi_args[p] = new_v;
                }
            }
        }
    }
}

static int JitCopyPropAndFoldPhis(JitMethodSSA *ssa) {
    int changed = 0;
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *inst = &blk->insts[i];
            if (inst->kind == JIR_MOV && inst->dst >= 0 && inst->src1 >= 0) {
                int dv = inst->dst, sv = inst->src1;
                inst->kind = JIR_NOP;
                inst->dst = -1;
                inst->src1 = -1;
                JitRewriteVregUses(ssa, dv, sv);
                changed = 1;
            } else if (inst->kind == JIR_PHI && inst->dst >= 0) {
                int uniq = -1, multi = 0;
                for (int p = 0; p < inst->phi_count; p++) {
                    int av = inst->phi_args[p];
                    if (av == inst->dst || av < 0) continue;
                    if (uniq < 0) uniq = av;
                    else if (uniq != av) { multi = 1; break; }
                }
                if (!multi && uniq >= 0) {
                    int dv = inst->dst;
                    inst->kind = JIR_NOP;
                    inst->dst = -1;
                    JitRewriteVregUses(ssa, dv, uniq);
                    changed = 1;
                }
            }
        }
    }
    return changed;
}

static int JitFoldConstIntBinOp(JitIRKind k, int64_t a, int64_t b, int64_t *out, int *out_bool) {
    *out_bool = 0;
    switch (k) {
        case JIR_ADD:    *out = a + b; return 1;
        case JIR_SUB:    *out = a - b; return 1;
        case JIR_MUL:    *out = a * b; return 1;
        case JIR_DIV:    if (b == 0) return 0; *out = a / b; return 1;
        case JIR_MOD:    if (b == 0) return 0; *out = a % b; return 1;
        case JIR_SHL:    *out = (int64_t)((uint64_t)a << (b & 63)); return 1;
        case JIR_SHR:    *out = a >> (b & 63); return 1;
        case JIR_BITAND: *out = a & b; return 1;
        case JIR_BITOR:  *out = a | b; return 1;
        case JIR_BITXOR: *out = a ^ b; return 1;
        case JIR_EQ:     *out = (a == b); *out_bool = 1; return 1;
        case JIR_NEQ:    *out = (a != b); *out_bool = 1; return 1;
        case JIR_LT:     *out = (a < b);  *out_bool = 1; return 1;
        case JIR_GT:     *out = (a > b);  *out_bool = 1; return 1;
        case JIR_LTE:    *out = (a <= b); *out_bool = 1; return 1;
        case JIR_GTE:    *out = (a >= b); *out_bool = 1; return 1;
        default:         return 0;
    }
}

typedef struct {
    JitIRKind kind;
    int s1;
    int s2;
    int dst;
    int blk;
} JitGvnEntry;

static int JitIsPureBinarySSA(JitIRKind k, int *is_comm) {
    *is_comm = 0;
    switch (k) {
        case JIR_ADD: case JIR_MUL: case JIR_EQ: case JIR_NEQ:
        case JIR_BITAND: case JIR_BITOR: case JIR_BITXOR:
            *is_comm = 1;
            return 1;
        case JIR_SUB: case JIR_SHL: case JIR_SHR:
        case JIR_LT: case JIR_GT: case JIR_LTE: case JIR_GTE:
            return 1;
        default:
            return 0;
    }
}

static void JitRangeFoldSSA(JitMethodSSA *ssa) {
    if (!ssa || ssa->nvregs <= 0 || ssa->n_rpo <= 0) return;
    int V = ssa->nvregs;
    int B = ssa->nblocks;
    int64_t *vmin = (int64_t *)malloc((size_t)(B * V) * sizeof(int64_t));
    int64_t *vmax = (int64_t *)malloc((size_t)(B * V) * sizeof(int64_t));
    JitIRInst **defs = (JitIRInst **)calloc((size_t)V, sizeof(JitIRInst *));
    if (!vmin || !vmax || !defs) {
        free(vmin); free(vmax); free(defs);
        return;
    }
    const int64_t LIM = (1LL << 58);
    for (int i = 0; i < B * V; i++) { vmin[i] = -LIM; vmax[i] = LIM; }
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *in = &blk->insts[i];
            if (in->kind != JIR_NOP && in->dst >= 0 && in->dst < V) defs[in->dst] = in;
        }
    }

    for (int r = 0; r < ssa->n_rpo; r++) {
        int b = ssa->rpo_order[r];
        JitCfgBlock *blk = &ssa->blocks[b];
        int64_t *lo = &vmin[b * V];
        int64_t *hi = &vmax[b * V];
        if (blk->pred_count == 1) {
            int pb = blk->preds[0];
            memcpy(lo, &vmin[pb * V], (size_t)V * sizeof(int64_t));
            memcpy(hi, &vmax[pb * V], (size_t)V * sizeof(int64_t));
            const JitCfgBlock *pblk = &ssa->blocks[pb];
            if (pblk->inst_count > 0) {
                const JitIRInst *term = &pblk->insts[pblk->inst_count - 1];
                if (term->kind == JIR_JIF && term->src1 >= 0 && term->src1 < V && defs[term->src1]) {
                    const JitIRInst *cd = defs[term->src1];
                    int truth = (b == term->target_blk) ? 1 : ((b == term->target_blk2) ? 0 : -1);
                    if (truth >= 0 && cd->src1 >= 0 && cd->src1 < V && cd->src2 >= 0 && cd->src2 < V) {
                        JitIRKind ck = cd->kind;
                        if (!truth) {
                            if (ck == JIR_LT) ck = JIR_GTE;
                            else if (ck == JIR_LTE) ck = JIR_GT;
                            else if (ck == JIR_GT) ck = JIR_LTE;
                            else if (ck == JIR_GTE) ck = JIR_LT;
                            else if (ck == JIR_EQ) ck = JIR_NEQ;
                            else if (ck == JIR_NEQ) ck = JIR_EQ;
                            else ck = JIR_NOP;
                        }
                        int l = cd->src1, r2 = cd->src2;
                        if (ck == JIR_LT)  { if (hi[r2] - 1 < hi[l]) hi[l] = hi[r2] - 1; if (lo[l] + 1 > lo[r2]) lo[r2] = lo[l] + 1; }
                        if (ck == JIR_LTE) { if (hi[r2] < hi[l]) hi[l] = hi[r2]; if (lo[l] > lo[r2]) lo[r2] = lo[l]; }
                        if (ck == JIR_GT)  { if (lo[r2] + 1 > lo[l]) lo[l] = lo[r2] + 1; if (hi[l] - 1 < hi[r2]) hi[r2] = hi[l] - 1; }
                        if (ck == JIR_GTE) { if (lo[r2] > lo[l]) lo[l] = lo[r2]; if (hi[l] < hi[r2]) hi[r2] = hi[l]; }
                        if (ck == JIR_EQ)  {
                            if (lo[r2] > lo[l]) lo[l] = lo[r2];
                            if (hi[r2] < hi[l]) hi[l] = hi[r2];
                            lo[r2] = lo[l];
                            hi[r2] = hi[l];
                        }
                    }
                }
            }
        }
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *in = &blk->insts[i];
            if (in->kind == JIR_NOP) continue;
            if (in->kind == JIR_CONST_INT && in->dst >= 0 && in->dst < V) {
                lo[in->dst] = in->ival;
                hi[in->dst] = in->ival;
            } else if (in->kind == JIR_ADD && in->dst >= 0 && in->src1 >= 0 && in->src2 >= 0 &&
                       lo[in->src1] > -LIM && hi[in->src1] < LIM && lo[in->src2] > -LIM && hi[in->src2] < LIM) {
                lo[in->dst] = lo[in->src1] + lo[in->src2];
                hi[in->dst] = hi[in->src1] + hi[in->src2];
            } else if (in->kind == JIR_SUB && in->dst >= 0 && in->src1 >= 0 && in->src2 >= 0 &&
                       lo[in->src1] > -LIM && hi[in->src1] < LIM && lo[in->src2] > -LIM && hi[in->src2] < LIM) {
                lo[in->dst] = lo[in->src1] - hi[in->src2];
                hi[in->dst] = hi[in->src1] - lo[in->src2];
            } else if ((in->kind == JIR_LT || in->kind == JIR_LTE || in->kind == JIR_GT ||
                        in->kind == JIR_GTE || in->kind == JIR_EQ || in->kind == JIR_NEQ) &&
                       in->dst >= 0 && in->src1 >= 0 && in->src2 >= 0) {
                int64_t llo = lo[in->src1], lhi = hi[in->src1], rlo = lo[in->src2], rhi = hi[in->src2];
                int tv = -1;
                if (llo > -LIM && lhi < LIM && rlo > -LIM && rhi < LIM) {
                    if (in->kind == JIR_LT)  { if (lhi < rlo) tv = 1; else if (llo >= rhi) tv = 0; }
                    if (in->kind == JIR_LTE) { if (lhi <= rlo) tv = 1; else if (llo > rhi) tv = 0; }
                    if (in->kind == JIR_GT)  { if (llo > rhi) tv = 1; else if (lhi <= rlo) tv = 0; }
                    if (in->kind == JIR_GTE) { if (llo >= rhi) tv = 1; else if (lhi < rlo) tv = 0; }
                    if (in->kind == JIR_EQ)  { if (llo == lhi && rlo == rhi && llo == rlo) tv = 1; else if (lhi < rlo || rhi < llo) tv = 0; }
                    if (in->kind == JIR_NEQ) { if (lhi < rlo || rhi < llo) tv = 1; else if (llo == lhi && rlo == rhi && llo == rlo) tv = 0; }
                }
                if (tv >= 0) {
                    in->kind = JIR_CONST_BOOL;
                    in->ival = tv;
                    in->src1 = -1;
                    in->src2 = -1;
                    lo[in->dst] = tv;
                    hi[in->dst] = tv;
                }
            } else if (in->kind == JIR_JIF && in->src1 >= 0 && in->src1 < V &&
                       lo[in->src1] == hi[in->src1] && lo[in->src1] > -LIM && hi[in->src1] < LIM) {
                int take_true = (lo[in->src1] != 0);
                int keep = take_true ? in->target_blk : in->target_blk2;
                int drop = take_true ? in->target_blk2 : in->target_blk;
                in->kind = JIR_JMP;
                in->target_blk = keep;
                in->target_blk2 = -1;
                in->src1 = -1;
                blk->succs[0] = keep;
                blk->succ_count = 1;
                if (drop >= 0 && drop < B && drop != keep) {
                    JitCfgBlock *db = &ssa->blocks[drop];
                    int pw = 0;
                    for (int p = 0; p < db->pred_count; p++) {
                        if (db->preds[p] != b) db->preds[pw++] = db->preds[p];
                    }
                    db->pred_count = pw;
                    for (int j = 0; j < db->inst_count; j++) {
                        JitIRInst *pi = &db->insts[j];
                        if (pi->kind != JIR_PHI) break;
                        int w = 0;
                        for (int k = 0; k < pi->phi_count; k++) {
                            if (pi->phi_preds[k] != b) {
                                pi->phi_preds[w] = pi->phi_preds[k];
                                pi->phi_args[w] = pi->phi_args[k];
                                w++;
                            }
                        }
                        pi->phi_count = w;
                    }
                }
            }
        }
    }
    free(vmin);
    free(vmax);
    free(defs);
}

static void JitCompactNoOpsSSA(JitMethodSSA *ssa) {
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        int w = 0;
        for (int i = 0; i < blk->inst_count; i++) {
            if (blk->insts[i].kind != JIR_NOP) {
                if (w != i) blk->insts[w] = blk->insts[i];
                w++;
            }
        }
        blk->inst_count = w;
    }
}

static void JitOptimizeMethodSSA(JitMethodSSA *ssa) {
    if (!ssa || ssa->nvregs <= 0 || ssa->n_rpo <= 0) return;
    int V = ssa->nvregs;
    uint8_t *is_ci = (uint8_t *)calloc((size_t)V, 1);
    int64_t *ci = (int64_t *)calloc((size_t)V, sizeof(int64_t));
    uint8_t *uses = (uint8_t *)calloc((size_t)V, 1);
    if (!is_ci || !ci || !uses) {
        free(is_ci); free(ci); free(uses);
        return;
    }

    /* 1. Copy propagation + trivial PHI folding */
    while (JitCopyPropAndFoldPhis(ssa)) {}

    /* 2. SSA Constant Folding & Algebraic Identities */
    for (int r = 0; r < ssa->n_rpo; r++) {
        JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
        for (int i = 0; i < blk->inst_count; i++) {
            JitIRInst *inst = &blk->insts[i];
            if (inst->kind == JIR_CONST_INT || inst->kind == JIR_CONST_BOOL) {
                if (inst->dst >= 0 && inst->dst < V) {
                    is_ci[inst->dst] = (inst->kind == JIR_CONST_INT) ? 1 : 2;
                    ci[inst->dst] = inst->ival;
                }
            } else if (inst->src1 >= 0 && inst->src1 < V && inst->src2 >= 0 && inst->src2 < V) {
                int c1 = (is_ci[inst->src1] == 1);
                int c2 = (is_ci[inst->src2] == 1);
                if (c1 && c2 && inst->dst >= 0 && inst->dst < V) {
                    int64_t res = 0;
                    int is_b = 0;
                    if (JitFoldConstIntBinOp(inst->kind, ci[inst->src1], ci[inst->src2], &res, &is_b)) {
                        inst->kind = is_b ? JIR_CONST_BOOL : JIR_CONST_INT;
                        inst->ival = res;
                        inst->src1 = -1;
                        inst->src2 = -1;
                        is_ci[inst->dst] = is_b ? 2 : 1;
                        ci[inst->dst] = res;
                    }
                } else if (inst->vtype == JVT_INT && c2 &&
                           ((inst->kind == JIR_ADD && ci[inst->src2] == 0) ||
                            (inst->kind == JIR_SUB && ci[inst->src2] == 0) ||
                            (inst->kind == JIR_MUL && ci[inst->src2] == 1) ||
                            (inst->kind == JIR_BITOR && ci[inst->src2] == 0) ||
                            (inst->kind == JIR_BITXOR && ci[inst->src2] == 0))) {
                    inst->kind = JIR_MOV;
                    inst->src2 = -1;
                } else if (inst->vtype == JVT_INT && c1 &&
                           ((inst->kind == JIR_ADD && ci[inst->src1] == 0) ||
                            (inst->kind == JIR_MUL && ci[inst->src1] == 1))) {
                    inst->kind = JIR_MOV;
                    inst->src1 = inst->src2;
                    inst->src2 = -1;
                } else if (inst->vtype == JVT_INT &&
                           ((c2 && ci[inst->src2] == 0) || (c1 && ci[inst->src1] == 0)) &&
                           inst->kind == JIR_MUL && inst->dst >= 0 && inst->dst < V) {
                    inst->kind = JIR_CONST_INT;
                    inst->ival = 0;
                    inst->src1 = -1;
                    inst->src2 = -1;
                    is_ci[inst->dst] = 1;
                    ci[inst->dst] = 0;
                }
            } else if (inst->src1 >= 0 && inst->src1 < V && is_ci[inst->src1] == 1 &&
                       inst->dst >= 0 && inst->dst < V) {
                int64_t v = ci[inst->src1];
                int folded = 1;
                int64_t res = 0;
                JitIRKind rk = JIR_CONST_INT;
                if (inst->kind == JIR_NEG) res = -v;
                else if (inst->kind == JIR_INC) res = v + 1;
                else if (inst->kind == JIR_DEC) res = v - 1;
                else if (inst->kind == JIR_BITNOT) res = ~v;
                else if (inst->kind == JIR_NOT) { res = !v; rk = JIR_CONST_BOOL; }
                else folded = 0;
                if (folded) {
                    inst->kind = rk;
                    inst->ival = res;
                    inst->src1 = -1;
                    is_ci[inst->dst] = (rk == JIR_CONST_BOOL) ? 2 : 1;
                    ci[inst->dst] = res;
                }
            }
        }
    }
    while (JitCopyPropAndFoldPhis(ssa)) {}

    /* 3. Dominator-based Commutative GVN */
    int gcap = 64, gcnt = 0;
    JitGvnEntry *gtbl = (JitGvnEntry *)malloc((size_t)gcap * sizeof(JitGvnEntry));
    if (gtbl) {
        for (int r = 0; r < ssa->n_rpo; r++) {
            int b = ssa->rpo_order[r];
            JitCfgBlock *blk = &ssa->blocks[b];
            for (int i = 0; i < blk->inst_count; i++) {
                JitIRInst *inst = &blk->insts[i];
                int is_comm = 0;
                if (inst->dst < 0 || !JitIsPureBinarySSA(inst->kind, &is_comm) ||
                    inst->src1 < 0 || inst->src2 < 0) continue;
                int s1 = inst->src1, s2 = inst->src2;
                if (is_comm && s1 > s2) { int t = s1; s1 = s2; s2 = t; }
                int match_dst = -1;
                for (int e = 0; e < gcnt; e++) {
                    if (gtbl[e].kind == inst->kind && gtbl[e].s1 == s1 && gtbl[e].s2 == s2 &&
                        JitDominatesBlock(ssa, gtbl[e].blk, b)) {
                        match_dst = gtbl[e].dst;
                        break;
                    }
                }
                if (match_dst >= 0) {
                    int dv = inst->dst;
                    inst->kind = JIR_NOP;
                    inst->dst = -1;
                    inst->src1 = -1;
                    inst->src2 = -1;
                    JitRewriteVregUses(ssa, dv, match_dst);
                } else {
                    if (gcnt >= gcap) {
                        int nc = gcap * 2;
                        JitGvnEntry *nt = (JitGvnEntry *)realloc(gtbl, (size_t)nc * sizeof(JitGvnEntry));
                        if (!nt) continue;
                        gtbl = nt;
                        gcap = nc;
                    }
                    gtbl[gcnt++] = (JitGvnEntry){ inst->kind, s1, s2, inst->dst, b };
                }
            }
        }
        free(gtbl);
    }

    JitRangeFoldSSA(ssa);

    /* 4. Dead Code Elimination (pure SSA definitions with 0 uses) */
    for (int iter = 0; iter < 4; iter++) {
        memset(uses, 0, (size_t)V);
        for (int r = 0; r < ssa->n_rpo; r++) {
            JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
            for (int i = 0; i < blk->inst_count; i++) {
                const JitIRInst *inst = &blk->insts[i];
                if (inst->kind == JIR_NOP) continue;
                if (inst->src1 >= 0 && inst->src1 < V) uses[inst->src1] = 1;
                if (inst->src2 >= 0 && inst->src2 < V) uses[inst->src2] = 1;
                if (inst->src3 >= 0 && inst->src3 < V) uses[inst->src3] = 1;
                for (int a = 0; a < inst->call_argc; a++) {
                    if (inst->call_args[a] >= 0 && inst->call_args[a] < V) uses[inst->call_args[a]] = 1;
                }
                if (inst->kind == JIR_PHI) {
                    for (int p = 0; p < inst->phi_count; p++) {
                        if (inst->phi_args[p] >= 0 && inst->phi_args[p] < V) uses[inst->phi_args[p]] = 1;
                    }
                }
            }
        }
        int dead_hit = 0;
        for (int r = 0; r < ssa->n_rpo; r++) {
            JitCfgBlock *blk = &ssa->blocks[ssa->rpo_order[r]];
            for (int i = 0; i < blk->inst_count; i++) {
                JitIRInst *inst = &blk->insts[i];
                if (inst->kind != JIR_NOP && inst->dst >= 0 && inst->dst < V && !uses[inst->dst] &&
                    inst->kind != JIR_CALL_SELF && inst->kind != JIR_CALL_FN &&
                    inst->kind != JIR_ARRGET &&
                    inst->kind != JIR_LOADGLOBAL && inst->kind != JIR_ENTRY_LOCAL) {
                    inst->kind = JIR_NOP;
                    inst->dst = -1;
                    dead_hit = 1;
                }
            }
        }
        if (!dead_hit) break;
    }

    JitCompactNoOpsSSA(ssa);
    free(is_ci);
    free(ci);
    free(uses);
}

JitMethodSSA *JitCompileMethodSSA(FnProto *fn, int num_callee_regs, int num_caller_regs) {
    if (!fn || !fn->chunk.code || fn->chunk.count <= 0) return NULL;
    const uint8_t *code = fn->chunk.code;
    int len = fn->chunk.count;

    DecodedInst *raw = (DecodedInst *)calloc((size_t)(len + 1), sizeof(DecodedInst));
    uint8_t *is_leader = (uint8_t *)calloc((size_t)(len + 1), 1);
    if (!raw || !is_leader) { free(raw); free(is_leader); return NULL; }

    int raw_count = 0;
    int ip = 0;
    int max_slot = fn->localcount > fn->paramcount ? fn->localcount : fn->paramcount;
    if (fn->maxregisters > max_slot) max_slot = fn->maxregisters;

    while (ip < len) {
        uint8_t op = code[ip];
        int olen = JitOpLen(op);
        if (ip + olen > len) { free(raw); free(is_leader); return NULL; }
        DecodedInst *di = &raw[raw_count];
        di->ip = ip;
        di->op = op;
        di->len = olen;
        di->jump_ip = -1;
        di->target_blk = -1;

        if (op == OPPUSHINT && ip + 8 < len) {
            int64_t v = 0;
            for (int b = 0; b < 8; b++) v = (v << 8) | code[ip + 1 + b];
            di->ival = v;
        } else if (op == OPPUSHFLOAT && ip + 8 < len) {
            uint64_t v = 0;
            for (int b = 0; b < 8; b++) v = (v << 8) | code[ip + 1 + b];
            memcpy(&di->fval, &v, 8);
        } else if (op == OPPUSHBOOL && ip + 1 < len) {
            di->ival = code[ip + 1];
        } else if ((op == OPLOAD || op == OPSTORE || op == OPLOADGLOBAL || op == OPSTOREGLOBAL) && ip + 2 < len) {
            di->slot = (code[ip + 1] << 8) | code[ip + 2];
            if ((op == OPLOAD || op == OPSTORE) && di->slot + 1 > max_slot) max_slot = di->slot + 1;
        } else if (op == OPCALL && ip + 3 < len) {
            di->slot = (code[ip + 1] << 8) | code[ip + 2];
            di->argc = code[ip + 3];
        } else if ((op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL || op == OPCOALESCE) && ip + 4 < len) {
            int32_t off = (int32_t)(((uint32_t)code[ip + 1] << 24) |
                                    ((uint32_t)code[ip + 2] << 16) |
                                    ((uint32_t)code[ip + 3] << 8) |
                                    (uint32_t)code[ip + 4]);
            di->jump_ip = ip + olen + off;
        }
        if (!JitOpSupported(op, fn, di)) {
            free(raw); free(is_leader);
            return NULL;
        }
        raw_count++;
        ip += olen;
    }
    if (raw_count == 0 || max_slot > 60) {
        free(raw); free(is_leader);
        return NULL;
    }

    is_leader[0] = 1;
    for (int i = 0; i < raw_count; i++) {
        uint8_t op = raw[i].op;
        if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL || op == OPCOALESCE) {
            int tidx = JitFindInstByIP(raw, raw_count, raw[i].jump_ip);
            if (tidx < 0) { free(raw); free(is_leader); return NULL; }
            raw[i].jump_ip = tidx; /* convert byte offset -> DecodedInst index */
            is_leader[tidx] = 1;
            if (i + 1 < raw_count) is_leader[i + 1] = 1;
        } else if (op == OPRETURN || op == OPRETURNVAL || op == OPHALT) {
            if (i + 1 < raw_count) is_leader[i + 1] = 1;
        }
    }

    JitMethodSSA *ssa = (JitMethodSSA *)calloc(1, sizeof(JitMethodSSA));
    if (!ssa) { free(raw); free(is_leader); return NULL; }
    ssa->fn = fn;
    ssa->nlocals = max_slot;

    int *inst_to_blk = (int *)malloc((size_t)raw_count * sizeof(int));
    int nblocks = 0;
    int jumps_to_0 = 0;
    for (int i = 0; i < raw_count; i++) {
        if (raw[i].jump_ip == 0) jumps_to_0 = 1;
        if (is_leader[i]) nblocks++;
    }
    int block_offset = jumps_to_0 ? 1 : 0;
    nblocks += block_offset;
    ssa->blocks = (JitCfgBlock *)calloc((size_t)nblocks, sizeof(JitCfgBlock));
    ssa->nblocks = nblocks;
    if (jumps_to_0) {
        ssa->blocks[0].id = 0;
        ssa->blocks[0].start_ip = 0;
        ssa->blocks[0].end_ip = -1;
        ssa->blocks[0].entry_vtop = -1;
        ssa->blocks[0].exit_vtop = -1;
        ssa->blocks[0].idom = -1;
        ssa->blocks[0].succs[0] = 1;
        ssa->blocks[0].succs[1] = -1;
        ssa->blocks[0].succ_count = 1;
    }
    int cur_b = block_offset - 1;
    for (int i = 0; i < raw_count; i++) {
        if (is_leader[i]) {
            cur_b++;
            ssa->blocks[cur_b].id = cur_b;
            ssa->blocks[cur_b].start_ip = i;
            ssa->blocks[cur_b].entry_vtop = -1;
            ssa->blocks[cur_b].exit_vtop = -1;
            ssa->blocks[cur_b].idom = -1;
            ssa->blocks[cur_b].succs[0] = ssa->blocks[cur_b].succs[1] = -1;
        }
        inst_to_blk[i] = cur_b;
        ssa->blocks[cur_b].end_ip = i;
    }
    for (int i = 0; i < raw_count; i++) {
        if (raw[i].jump_ip >= 0) raw[i].target_blk = inst_to_blk[raw[i].jump_ip];
    }

    if (jumps_to_0) JitAddPred(&ssa->blocks[1], 0);
    for (int b = block_offset; b < nblocks; b++) {
        JitCfgBlock *blk = &ssa->blocks[b];
        uint8_t last_op = raw[blk->end_ip].op;
        if (last_op == OPJUMP) {
            int t = raw[blk->end_ip].target_blk;
            blk->succs[0] = t; blk->succ_count = 1;
            JitAddPred(&ssa->blocks[t], b);
        } else if (last_op == OPJUMPIFFALSE || last_op == OPJUMPIFNULL || last_op == OPCOALESCE) {
            int f = (b + 1 < nblocks) ? (b + 1) : -1;
            int t = raw[blk->end_ip].target_blk;
            blk->succs[0] = f;
            blk->succs[1] = t;
            blk->succ_count = (f >= 0) ? 2 : 1;
            if (f < 0) blk->succs[0] = t;
            if (f >= 0) JitAddPred(&ssa->blocks[f], b);
            JitAddPred(&ssa->blocks[t], b);
        } else if (last_op == OPRETURN || last_op == OPRETURNVAL || last_op == OPHALT) {
            blk->succ_count = 0;
        } else if (b + 1 < nblocks) {
            blk->succs[0] = b + 1;
            blk->succ_count = 1;
            JitAddPred(&ssa->blocks[b + 1], b);
        }
    }

    /* RPO reachability */
    uint8_t *vis = (uint8_t *)calloc((size_t)nblocks, 1);
    int *post = (int *)malloc((size_t)nblocks * sizeof(int));
    int post_cnt = 0;
    JitComputeRPO_DFS(ssa, 0, vis, post, &post_cnt);
    ssa->rpo_order = (int *)malloc((size_t)post_cnt * sizeof(int));
    ssa->n_rpo = post_cnt;
    for (int i = 0; i < post_cnt; i++) {
        int b = post[post_cnt - 1 - i];
        ssa->rpo_order[i] = b;
        ssa->blocks[b].reachable = 1;
        ssa->blocks[b].rpo_idx = i;
    }
    free(vis); free(post);

    /* Edge stack height propagation & consistency check */
    int *wl = (int *)malloc((size_t)nblocks * sizeof(int));
    int wh = 0, wt = 0;
    ssa->blocks[0].entry_vtop = 0;
    wl[wt++] = 0;
    int max_vtop = 0;
    int stack_ok = 1;
    while (wh < wt && stack_ok) {
        int b = wl[wh++];
        JitCfgBlock *blk = &ssa->blocks[b];
        int cur_sp = blk->entry_vtop;
        int taken_sp = cur_sp;
        for (int i = blk->start_ip; i <= blk->end_ip; i++) {
            int pop_c = 0, push_c = 0;
            JitStackDelta(raw[i].op, raw[i].argc, &pop_c, &push_c);
            if (cur_sp < pop_c || cur_sp - pop_c + push_c > 250) { stack_ok = 0; break; }
            if (raw[i].op == OPCOALESCE) {
                if (cur_sp <= 0) { stack_ok = 0; break; }
                taken_sp = cur_sp; /* non-null jump keeps peeked value */
                cur_sp--;          /* fallthrough pops null */
            } else if (raw[i].op == OPJUMPIFNULL) {
                if (cur_sp <= 0) { stack_ok = 0; break; }
                taken_sp = cur_sp;
            } else {
                cur_sp = cur_sp - pop_c + push_c;
                taken_sp = cur_sp;
            }
            if (cur_sp > max_vtop) max_vtop = cur_sp;
            if (taken_sp > max_vtop) max_vtop = taken_sp;
        }
        if (!stack_ok) break;
        blk->exit_vtop = cur_sp;
        uint8_t lop = (blk->end_ip >= blk->start_ip) ? raw[blk->end_ip].op : OPHALT;
        for (int s = 0; s < blk->succ_count; s++) {
            int sb = blk->succs[s];
            int exp_sp = (lop == OPCOALESCE && s == 1) ? taken_sp : cur_sp;
            if (ssa->blocks[sb].entry_vtop < 0) {
                ssa->blocks[sb].entry_vtop = exp_sp;
                wl[wt++] = sb;
            } else if (ssa->blocks[sb].entry_vtop != exp_sp) {
                stack_ok = 0;
                break;
            }
        }
    }
    free(wl);
    if (!stack_ok) {
        free(inst_to_blk); free(raw); free(is_leader);
        JitMethodSSAFree(ssa);
        return NULL;
    }

    JitComputeDominators(ssa);
    JitMarkLoopDepth(ssa);

    /* Dominance Frontiers & Iterated DF Phi Insertion */
    uint8_t *df = (uint8_t *)calloc((size_t)(nblocks * nblocks), 1);
    for (int r = 0; r < ssa->n_rpo; r++) {
        int b = ssa->rpo_order[r];
        if (ssa->blocks[b].pred_count < 2) continue;
        for (int p = 0; p < ssa->blocks[b].pred_count; p++) {
            int runner = ssa->blocks[b].preds[p];
            if (!ssa->blocks[runner].reachable) continue;
            while (runner != ssa->blocks[b].idom && runner >= 0) {
                df[runner * nblocks + b] = 1;
                if (runner == ssa->blocks[runner].idom) break;
                runner = ssa->blocks[runner].idom;
            }
        }
    }

    int nvars = ssa->nlocals + max_vtop;
    uint8_t *has_phi = (uint8_t *)calloc((size_t)nblocks, 1);
    uint8_t *ever_w = (uint8_t *)calloc((size_t)nblocks, 1);
    int *pwl = (int *)malloc((size_t)nblocks * sizeof(int));

    for (int slot = 0; slot < ssa->nlocals; slot++) {
        memset(has_phi, 0, (size_t)nblocks);
        memset(ever_w, 0, (size_t)nblocks);
        int pw_top = 0;
        for (int r = 0; r < ssa->n_rpo; r++) {
            int b = ssa->rpo_order[r];
            for (int i = ssa->blocks[b].start_ip; i <= ssa->blocks[b].end_ip; i++) {
                if (raw[i].op == OPSTORE && raw[i].slot == slot) {
                    if (!ever_w[b]) { ever_w[b] = 1; pwl[pw_top++] = b; }
                    break;
                }
            }
        }
        while (pw_top > 0) {
            int x = pwl[--pw_top];
            for (int y = 0; y < nblocks; y++) {
                if (df[x * nblocks + y] && ssa->blocks[y].reachable && !has_phi[y]) {
                    has_phi[y] = 1;
                    JitIRInst phi = JitMakeIR(JIR_PHI);
                    phi.slot = slot;
                    JitEmitIR(&ssa->blocks[y], phi);
                    if (!ever_w[y]) { ever_w[y] = 1; pwl[pw_top++] = y; }
                }
            }
        }
    }
    /* Stack slot merge phis at multi-pred join headers */
    for (int r = 0; r < ssa->n_rpo; r++) {
        int b = ssa->rpo_order[r];
        if (ssa->blocks[b].pred_count >= 2 && ssa->blocks[b].entry_vtop > 0) {
            for (int s = 0; s < ssa->blocks[b].entry_vtop; s++) {
                JitIRInst phi = JitMakeIR(JIR_PHI);
                phi.slot = ssa->nlocals + s;
                JitEmitIR(&ssa->blocks[b], phi);
            }
        }
    }
    free(df); free(has_phi); free(ever_w); free(pwl);

    /* Dominator tree children */
    int **dom_ch = (int **)calloc((size_t)nblocks, sizeof(int *));
    int *dom_cc = (int *)calloc((size_t)nblocks, sizeof(int));
    for (int r = 1; r < ssa->n_rpo; r++) {
        int b = ssa->rpo_order[r];
        int p = ssa->blocks[b].idom;
        if (p >= 0) {
            dom_ch[p] = (int *)realloc(dom_ch[p], (size_t)(dom_cc[p] + 1) * sizeof(int));
            dom_ch[p][dom_cc[p]++] = b;
        }
    }

    SsaBuildCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ssa = ssa;
    ctx.fn = fn;
    ctx.nvars = nvars;
    ctx.dom_children = dom_ch;
    ctx.dom_child_count = dom_cc;
    ctx.max_stk = nblocks * 4 + 32;
    ctx.def_stack = (int *)malloc((size_t)(nvars * ctx.max_stk) * sizeof(int));
    ctx.def_sp = (int *)calloc((size_t)nvars, sizeof(int));
    ctx.raw = raw;
    ctx.raw_count = raw_count;
    ctx.max_vtop = max_vtop;

    /* Emit entry local loads for params / locals used before definition */
    for (int s = 0; s < ssa->nlocals; s++) {
        int used = (s < fn->paramcount);
        if (!used) {
            for (int i = 0; i < raw_count && !used; i++) {
                if (raw[i].op == OPLOAD && raw[i].slot == s) used = 1;
            }
        }
        if (used) {
            int v = NewVReg(ssa);
            JitIRInst ir = JitMakeIR(JIR_ENTRY_LOCAL);
            ir.dst = v; ir.slot = s;
            JitEmitIR(&ssa->blocks[0], ir);
            PushVarDef(&ctx, s, v);
        }
    }

    EmitBlockRename(&ctx, 0);

    for (int i = 0; i < nblocks; i++) free(dom_ch[i]);
    free(dom_ch); free(dom_cc);
    free(ctx.def_stack); free(ctx.def_sp);
    free(inst_to_blk); free(raw); free(is_leader);

    if (ctx.has_error || ssa->nvregs <= 0) {
        JitMethodSSAFree(ssa);
        return NULL;
    }

    ssa->intervals = (JitLiveInterval *)calloc((size_t)ssa->nvregs, sizeof(JitLiveInterval));
    if (!ssa->intervals) {
        JitMethodSSAFree(ssa);
        return NULL;
    }

    JitPropagateValTypes(ssa);
    JitOptimizeMethodSSA(ssa);
    if (gAksJitExtraOptPasses > 0) {
        for (int p = 0; p < gAksJitExtraOptPasses && p < 3; p++) {
            JitPropagateValTypes(ssa);
            JitOptimizeMethodSSA(ssa);
        }
    }
    JitPropagateValTypes(ssa);
    JitComputeLivenessAndIntervals(ssa);
    if (ssa->has_heap_ops) {
        JitInsertOwnedReleases(ssa);
        if (ssa->edge_moves) {
            for (int i = 0; i < ssa->num_edge_moves; i++) free(ssa->edge_moves[i].moves);
            free(ssa->edge_moves);
            ssa->edge_moves = NULL;
            ssa->num_edge_moves = 0;
        }
        JitComputeLivenessAndIntervals(ssa);
    }
    JitLinearScanAllocate(ssa, num_callee_regs, num_caller_regs);
    return ssa;
}

void JitMethodSSAFree(JitMethodSSA *ssa) {
    if (!ssa) return;
    if (ssa->blocks) {
        for (int i = 0; i < ssa->nblocks; i++) {
            free(ssa->blocks[i].preds);
            free(ssa->blocks[i].insts);
        }
        free(ssa->blocks);
    }
    free(ssa->rpo_order);
    free(ssa->intervals);
    if (ssa->edge_moves) {
        for (int i = 0; i < ssa->num_edge_moves; i++) {
            free(ssa->edge_moves[i].moves);
        }
        free(ssa->edge_moves);
    }
    free(ssa);
}

const JitEdgeMoves *JitGetEdgeMoves(const JitMethodSSA *ssa, int pred_blk, int succ_blk) {
    if (!ssa) return NULL;
    for (int i = 0; i < ssa->num_edge_moves; i++) {
        if (ssa->edge_moves[i].pred_blk == pred_blk &&
            ssa->edge_moves[i].succ_blk == succ_blk) {
            return &ssa->edge_moves[i];
        }
    }
    return NULL;
}

AKSValue JitMethodLoadGlobal(VM *vm, uint64_t gsid) {
    if (!vm || gsid >= (uint64_t)vm->strcount) return ValNull();
    const char *name = vm->strpool[gsid];
    for (int i = 0; i < vm->globalcount; i++) {
        if (vm->globals[i].name && strcmp(vm->globals[i].name, name) == 0) {
            return ValCopy(vm->globals[i].val);
        }
    }
    for (uint16_t k = 0; k < vm->fncount; k++) {
        if (vm->fns[k] && vm->fns[k]->name[0] && strcmp(vm->fns[k]->name, name) == 0) {
            return ValFn(k);
        }
    }
    return ValStr(name);
}

void JitMethodStoreGlobal(VM *vm, uint64_t gsid, AKSValue val) {
    if (!vm || gsid >= (uint64_t)vm->strcount) return;
    const char *name = vm->strpool[gsid];
    for (int i = 0; i < vm->globalcount; i++) {
        if (vm->globals[i].name && strcmp(vm->globals[i].name, name) == 0) {
            AKSValue retained = ValCopy(val);
            ValFree(&vm->globals[i].val);
            vm->globals[i].val = retained;
            return;
        }
    }
    if (vm->globalcount < MAXGLOBALS) {
        int idx = vm->globalcount++;
        vm->globals[idx].name = strdup(name);
        vm->globals[idx].val = ValCopy(val);
    }
}

AKSValue JitMethodNeg(AKSValue v) {
    if (ValIsInt(v)) return ValInt(-ValToIntUnchecked(v));
    return ValFloat(-ValToFloat(v));
}

AKSValue JitMethodNot(AKSValue v) {
    return ValBool(!ValIsTruthy(v));
}

AKSValue JitMethodAnd(AKSValue a, AKSValue b) {
    return ValBool(ValIsTruthy(a) && ValIsTruthy(b));
}

AKSValue JitMethodOr(AKSValue a, AKSValue b) {
    return ValBool(ValIsTruthy(a) || ValIsTruthy(b));
}

AKSValue JitMethodCastInt(AKSValue v) {
    int ok = 1;
    return ValCastInt(v, &ok);
}

AKSValue JitMethodCastFloat(AKSValue v) {
    int ok = 1;
    return ValCastFloat(v, &ok);
}

AKSValue JitMethodCastBool(AKSValue v) {
    return ValBool(ValIsTruthy(v));
}

AKSValue JitMethodCopy(AKSValue v) {
    return ValCopy(v);
}

void JitMethodRelease(AKSValue v) {
    if (v >= VAL_PRIMITIVE_LIMIT) {
        AKSValue tmp = v;
        ValFree(&tmp);
    }
}

AKSValue JitMethodArrGet(AKSValue arrval, AKSValue idxval) {
    if ((ValKind(arrval) == VALARR || ValKind(arrval) == VALTUPLE) &&
        ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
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

void JitMethodArrSet(AKSValue val, AKSValue arrval, AKSValue idxval) {
    if (ValKind(arrval) == VALARR && ValIsInt(idxval) && !ValIsInvalidated(arrval)) {
        int64_t idx = ValToIntUnchecked(idxval);
        AKSArray *a = ValToArr(arrval);
        if (idx >= 0 && idx < a->count) {
            AKSValue retained = ValCopy(val);
            ValFree(&a->items[idx]);
            a->items[idx] = retained;
        }
    }
}

AKSValue JitMethodShl(AKSValue a, AKSValue b) {
    int64_t ia = ValIsInt(a) ? ValToIntUnchecked(a) : (int64_t)ValToFloat(a);
    int64_t ib = ValIsInt(b) ? ValToIntUnchecked(b) : (int64_t)ValToFloat(b);
    return ValInt((int64_t)((uint64_t)ia << (ib & 63)));
}

AKSValue JitMethodShr(AKSValue a, AKSValue b) {
    int64_t ia = ValIsInt(a) ? ValToIntUnchecked(a) : (int64_t)ValToFloat(a);
    int64_t ib = ValIsInt(b) ? ValToIntUnchecked(b) : (int64_t)ValToFloat(b);
    return ValInt(ia >> (ib & 63));
}

AKSValue JitMethodBitAnd(AKSValue a, AKSValue b) {
    int64_t ia = ValIsInt(a) ? ValToIntUnchecked(a) : (int64_t)ValToFloat(a);
    int64_t ib = ValIsInt(b) ? ValToIntUnchecked(b) : (int64_t)ValToFloat(b);
    return ValInt(ia & ib);
}

AKSValue JitMethodBitOr(AKSValue a, AKSValue b) {
    int64_t ia = ValIsInt(a) ? ValToIntUnchecked(a) : (int64_t)ValToFloat(a);
    int64_t ib = ValIsInt(b) ? ValToIntUnchecked(b) : (int64_t)ValToFloat(b);
    return ValInt(ia | ib);
}

AKSValue JitMethodBitXor(AKSValue a, AKSValue b) {
    int64_t ia = ValIsInt(a) ? ValToIntUnchecked(a) : (int64_t)ValToFloat(a);
    int64_t ib = ValIsInt(b) ? ValToIntUnchecked(b) : (int64_t)ValToFloat(b);
    return ValInt(ia ^ ib);
}

AKSValue JitMethodBitNot(AKSValue a) {
    int64_t ia = ValIsInt(a) ? ValToIntUnchecked(a) : (int64_t)ValToFloat(a);
    return ValInt(~ia);
}

AKSValue JitMethodCallFn(VM *vm, int64_t fnid, int64_t argc, AKSValue *argv) {
    if (!vm || fnid < 0 || fnid >= vm->fncount || argc < 0 || argc > JIT_MAX_CALL_ARGS) {
        return ValNull();
    }
    if (vm->maintask && vm->maintask->haserror) {
        return ValNull();
    }
    FnProto *callee = vm->fns[fnid];
    if (!callee) return ValNull();

    if (callee->id >= 0 && callee->id < vm->fncallcounts_cap) {
        vm->fncallcounts[callee->id]++;
    }

    if (callee->chunk.count == 0 && !callee->isasync) {
        VMTask tmp;
        AKSValue stk[64];
        memset(&tmp, 0, sizeof(tmp));
        tmp.cap_enforced = vm->maintask ? vm->maintask->cap_enforced : vm->default_cap_enforced;
        tmp.cap_mask = vm->maintask ? vm->maintask->cap_mask : vm->default_cap_mask;
        for (int i = 0; i < (int)argc; i++) stk[i] = ValCopy(argv[i]);
        tmp.stack = stk;
        tmp.stackcap = 64;
        tmp.stacktop = (int)argc;
        AKSValue *sp = stk + (int)argc;
        if (!AksCapCheckCallAndAudit(&tmp, callee->name, (int)argc, stk)) {
            while (sp > stk) { --sp; ValFree(sp); }
            if (vm->maintask) {
                if (tmp.stdlib_error_message[0]) {
                    snprintf(vm->maintask->stdlib_error_message,
                             sizeof(vm->maintask->stdlib_error_message), "%s",
                             tmp.stdlib_error_message);
                }
                if (tmp.last_cap_denied[0]) {
                    snprintf(vm->maintask->last_cap_denied,
                             sizeof(vm->maintask->last_cap_denied), "%s",
                             tmp.last_cap_denied);
                }
                vm->maintask->cap_denied_count += tmp.cap_denied_count;
                vm->maintask->haserror = 1;
            } else if (tmp.stdlib_error_message[0]) {
                fprintf(stderr, "%s\n", tmp.stdlib_error_message);
            }
            return ValNull();
        }
        int rc = AksExecuteStdlibHashed(vm, &tmp, callee, callee->name, (int)argc, &sp);
        if (rc > 0 && sp > stk) {
            AKSValue ret = *--sp;
            while (sp > stk) {
                --sp;
                ValFree(sp);
            }
            return ret;
        }
        while (sp > stk) {
            --sp;
            ValFree(sp);
        }
        return ValNull();
    }

    if (!callee->isasync && callee->chunk.count > 0 &&
        callee->paramcount == (int)argc) {
        VMJitLoopFn jitfn = NULL;
        MutexLockNative(vm->globallock);
        for (int i = 0; i < vm->jitloopcount; i++) {
            if (vm->jitloops[i].fnid == callee->id && vm->jitloops[i].targetoffset == -1) {
                jitfn = vm->jitloops[i].jitfn;
                break;
            }
        }
        MutexUnlockNative(vm->globallock);
        if (!jitfn && !vm->sandboxenabled && DetectHotFunction(vm, callee)) {
            VMTriggerMethodJIT(vm, vm->maintask, callee);
            MutexLockNative(vm->globallock);
            for (int i = 0; i < vm->jitloopcount; i++) {
                if (vm->jitloops[i].fnid == callee->id && vm->jitloops[i].targetoffset == -1) {
                    jitfn = vm->jitloops[i].jitfn;
                    break;
                }
            }
            MutexUnlockNative(vm->globallock);
        }
        if (jitfn && callee->localcount <= 60) {
            AKSValue stk[64];
            stk[0] = ValNull();
            for (int i = 0; i < (int)argc; i++) stk[1 + i] = ValCopy(argv[i]);
            int nloc = callee->localcount > (int)argc ? callee->localcount : (int)argc;
            for (int i = (int)argc; i < nloc; i++) stk[1 + i] = ValNull();
            int st = 1 + nloc;
            jitfn(stk, &st, &stk[1], (void *)vm, ValCopy, ValFreeFunc);
            gVMProfiling.native_executions++;
            return stk[0];
        }
    }

    VMTask *t = TaskNew(vm, callee, 0);
    if (!t) return ValNull();
    if ((int)argc > t->stackcap) {
        VMStackEnsure(t, (int)argc + 1);
    }
    if ((int)argc > t->stacktop) {
        t->stacktop = (int)argc;
    }
    for (int i = 0; i < (int)argc && i < t->stackcap; i++) {
        ValFree(&t->stack[i]);
        t->stack[i] = ValCopy(argv[i]);
    }
    t->frames[0].argc = (int)argc;
    while (t->state != 3 && !vm->shouldterminate) {
        int r = RunTaskSlice(vm, t, 10000);
        if (r == 2) SleepMs(1);
        else if (r == 0) break;
    }
    AKSValue ret = ValCopy(t->result);
    TaskReLease(vm, t);
    return ret;
}
