// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "time_travel.h"
#include "vm_internal.h"
#include "opcode.h"
#include "compiler.h"
#include "parser.h"
#include "ast.h"
#include "prelude.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

static uint16_t TtReadU16BE(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void TtCopyStr(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    if (n > 0) memcpy(dst, src, n);
    dst[n] = '\0';
}

static AksTtScalar ValToTtScalar(AKSValue v, uint64_t stackcanary, int is_canary) {
    AksTtScalar s;
    memset(&s, 0, sizeof(s));
    if (is_canary) {
        s.kind = TT_VAL_CANARY;
        return s;
    }
    int k = ValKind(v);
    if (k == VALINT) {
        s.kind = TT_VAL_INT;
        s.ival = ValToIntUnchecked(v);
    } else if (k == VALFLOAT) {
        s.kind = TT_VAL_FLOAT;
        s.fval = ValToFloat(v);
        s.ival = (int64_t)s.fval;
    } else if (k == VALBOOL) {
        s.kind = TT_VAL_BOOL;
        s.ival = ValToBool(v) ? 1 : 0;
    } else if (k == VALSTR && ValToStrPtr(v)) {
        s.kind = TT_VAL_STR;
        AKSString *sp = ValToStrPtr(v);
        size_t n = (size_t)(sp->len > 0 ? sp->len : 0);
        if (n >= sizeof(s.str)) n = sizeof(s.str) - 1;
        if (n > 0 && sp->data) memcpy(s.str, sp->data, n);
        s.str[n] = '\0';
        s.ival = (int64_t)sp->len;
    } else {
        (void)stackcanary;
        s.kind = TT_VAL_NULL;
    }
    return s;
}

static AKSValue TtScalarToVal(const AksTtScalar *s, uint64_t target_canary) {
    if (!s) return ValNull();
    switch (s->kind) {
        case TT_VAL_CANARY: return ValInt((int64_t)target_canary);
        case TT_VAL_INT:    return ValInt(s->ival);
        case TT_VAL_FLOAT:  return ValFloat(s->fval);
        case TT_VAL_BOOL:   return ValBool(s->ival != 0);
        case TT_VAL_STR:    return ValStr(s->str);
        default:            return ValNull();
    }
}

static int TtFindFnId(const VM *vm, const FnProto *fn) {
    if (!vm || !fn) return 0;
    for (int i = 0; i < vm->fncount; i++) {
        if (vm->fns[i] == fn) return i;
    }
    return 0;
}

static int TtCaptureSnapshot(AksTtSession *sess, const VM *vm, const VMTask *task,
                             uint32_t step, int32_t line) {
    if (sess->snap_count >= sess->snap_cap) {
        uint32_t ncap = sess->snap_cap ? sess->snap_cap * 2 : 128;
        AksTtSnapshot *ns = (AksTtSnapshot *)realloc(sess->snaps, (size_t)ncap * sizeof(AksTtSnapshot));
        if (!ns) { sess->oom = 1; return -1; }
        sess->snaps = ns;
        sess->snap_cap = ncap;
    }
    AksTtSnapshot sn;
    memset(&sn, 0, sizeof(sn));
    sn.step = step;
    sn.line = line;
    sn.framecount = (uint32_t)(task->framecount > 0 ? task->framecount : 0);
    sn.stacktop = (uint32_t)(task->stacktop > 0 ? task->stacktop : 0);

    uint32_t gc = 0;
    for (int g = 0; g < vm->globalcount; g++) {
        if (vm->globals[g].name && ValKind(vm->globals[g].val) != VALFN) gc++;
    }
    sn.globalcount = gc;

    if (sn.framecount > 0) {
        sn.frames = (AksTtFrameState *)calloc(sn.framecount, sizeof(AksTtFrameState));
        if (!sn.frames) { sess->oom = 1; return -1; }
        for (uint32_t f = 0; f < sn.framecount; f++) {
            const CallFrame *cf = &task->frames[f];
            if (cf->fn) TtCopyStr(sn.frames[f].fn_name, sizeof(sn.frames[f].fn_name), cf->fn->name);
            sn.frames[f].ip_off = (cf->fn && cf->ip >= cf->fn->chunk.code)
                                  ? (int32_t)(cf->ip - cf->fn->chunk.code) : 0;
            sn.frames[f].slotsbase = (int32_t)cf->slotsbase;
            sn.frames[f].argc = (int32_t)cf->argc;
        }
    }
    if (sn.stacktop > 0) {
        sn.stack = (AksTtScalar *)calloc(sn.stacktop, sizeof(AksTtScalar));
        if (!sn.stack) { free(sn.frames); sess->oom = 1; return -1; }
        for (uint32_t s = 0; s < sn.stacktop; s++) {
            int is_canary = 0;
            for (int f = 1; f < task->framecount; f++) {
                if (task->frames[f].slotsbase - 1 == (int)s &&
                    ValKind(task->stack[s]) == VALINT &&
                    (uint64_t)ValToIntUnchecked(task->stack[s]) == vm->stackcanary) {
                    is_canary = 1;
                    break;
                }
            }
            sn.stack[s] = ValToTtScalar(task->stack[s], vm->stackcanary, is_canary);
        }
    }
    if (sn.globalcount > 0) {
        sn.globals = (AksTtGlobalState *)calloc(sn.globalcount, sizeof(AksTtGlobalState));
        if (!sn.globals) { free(sn.frames); free(sn.stack); sess->oom = 1; return -1; }
        uint32_t idx = 0;
        for (int g = 0; g < vm->globalcount; g++) {
            if (!vm->globals[g].name || ValKind(vm->globals[g].val) == VALFN) continue;
            TtCopyStr(sn.globals[idx].name, sizeof(sn.globals[idx].name), vm->globals[g].name);
            sn.globals[idx].val = ValToTtScalar(vm->globals[g].val, vm->stackcanary, 0);
            idx++;
        }
    }

    int out_idx = (int)sess->snap_count;
    sess->snaps[sess->snap_count++] = sn;
    return out_idx;
}

static void TtRecordDelta(AksTtSession *sess, const AksTtDelta *d) {
    if (sess->delta_count >= sess->delta_cap) {
        uint32_t ncap = sess->delta_cap ? sess->delta_cap * 2 : 256;
        AksTtDelta *nd = (AksTtDelta *)realloc(sess->deltas, (size_t)ncap * sizeof(AksTtDelta));
        if (!nd) { sess->oom = 1; return; }
        sess->deltas = nd;
        sess->delta_cap = ncap;
    }
    sess->deltas[sess->delta_count++] = *d;
}

void AksTtRecordStep(void *vm_ptr, void *task_ptr, void *frame_ptr,
                     const uint8_t *ip, const AKSValue *stacktop) {
    VM *vm = (VM *)vm_ptr;
    VMTask *task = (VMTask *)task_ptr;
    CallFrame *frame = (CallFrame *)frame_ptr;
    if (!vm || !vm->tt_ctx || !task || !frame || !frame->fn || !ip) return;
    AksTtSession *sess = (AksTtSession *)vm->tt_ctx;
    if (sess->oom) return;
    if (sess->step_count >= 131072u) {
        sess->truncated = 1;
        return;
    }

    int pc = (int)(ip - frame->fn->chunk.code);
    if (sess->pause_only_mode == 1) {
        if (task->framecount == 1 && (uint32_t)pc >= sess->user_start_pc) {
            task->teleport_paused = 1;
        }
        return;
    }
    if (sess->pause_only_mode == 2) {
        if (sess->step_count >= sess->target_pause_step) {
            task->teleport_paused = 1;
            return;
        }
        sess->step_count++;
        return;
    }
    if (!sess->armed) {
        if (task->framecount == 1 && (uint32_t)pc >= sess->user_start_pc) {
            sess->armed = 1;
        } else {
            return;
        }
    }
    int line = (frame->fn->chunk.lines && pc >= 0 && pc < frame->fn->chunk.count)
               ? frame->fn->chunk.lines[pc] : 0;
    uint8_t op = *ip;

    if (sess->step_count >= sess->step_cap) {
        uint32_t ncap = sess->step_cap ? sess->step_cap * 2 : 256;
        AksTtStepInfo *ns = (AksTtStepInfo *)realloc(sess->steps, (size_t)ncap * sizeof(AksTtStepInfo));
        if (!ns) { sess->oom = 1; return; }
        sess->steps = ns;
        sess->step_cap = ncap;
    }

    uint32_t step = sess->step_count;
    int snap_idx = -1;

    /* Sync live frame ip & stacktop briefly to take exact restartable snapshots for low step counts */
    frame->ip = (uint8_t *)ip;
    int cur_sp = (int)(stacktop - task->stack);
    int saved_sp = task->stacktop;
    ((VMTask *)task)->stacktop = cur_sp;
    if (step < 4096 || (step & 7u) == 0) {
        snap_idx = TtCaptureSnapshot(sess, vm, task, step, line);
    }
    ((VMTask *)task)->stacktop = saved_sp;

    AksTtStepInfo info;
    memset(&info, 0, sizeof(info));
    info.step = step;
    info.line = line;
    info.fn_id = (uint32_t)TtFindFnId(vm, frame->fn);
    TtCopyStr(info.fn_name, sizeof(info.fn_name), frame->fn->name);
    info.pc = (uint32_t)pc;
    info.op = op;
    info.stacktop = cur_sp;
    info.framecount = task->framecount;
    info.snap_idx = snap_idx;
    sess->steps[sess->step_count++] = info;

    /* Record exact undo deltas when OPSTORE / OPSETGLOBAL mutate state */
    AKSValue *frameslots = task->stack + frame->slotsbase;
    if (op == OPSTORE && pc + 3 <= frame->fn->chunk.count && cur_sp >= 1) {
        uint16_t slot = TtReadU16BE(ip + 1);
        AKSValue oldv = (frameslots + slot < stacktop) ? frameslots[slot] : ValNull();
        AKSValue newv = stacktop[-1];
        AksTtDelta d;
        memset(&d, 0, sizeof(d));
        d.step = step;
        d.line = line;
        d.delta_kind = TT_DELTA_LOCAL;
        d.frame_idx = (uint16_t)(task->framecount > 0 ? task->framecount - 1 : 0);
        d.slot_idx = slot;
        TtCopyStr(d.fn_name, sizeof(d.fn_name), frame->fn->name);
        if ((int)slot < frame->fn->localcount && frame->fn->locals[slot].name[0]) {
            TtCopyStr(d.var_name, sizeof(d.var_name), frame->fn->locals[slot].name);
        } else {
            snprintf(d.var_name, sizeof(d.var_name), "slot_%u", (unsigned)slot);
        }
        d.old_val = ValToTtScalar(oldv, vm->stackcanary, 0);
        d.new_val = ValToTtScalar(newv, vm->stackcanary, 0);
        TtRecordDelta(sess, &d);
    } else if (op == OPSTOREGLOBAL && pc + 3 <= frame->fn->chunk.count && cur_sp >= 1) {
        uint16_t sid = TtReadU16BE(ip + 1);
        const char *gname = (sid < vm->strcount && vm->strpool[sid]) ? vm->strpool[sid] : "";
        AKSValue oldv = ValNull();
        for (int g = 0; g < vm->globalcount; g++) {
            if (vm->globals[g].name && strcmp(vm->globals[g].name, gname) == 0) {
                oldv = vm->globals[g].val;
                break;
            }
        }
        AKSValue newv = stacktop[-1];
        AksTtDelta d;
        memset(&d, 0, sizeof(d));
        d.step = step;
        d.line = line;
        d.delta_kind = TT_DELTA_GLOBAL;
        d.frame_idx = 0;
        d.slot_idx = sid;
        TtCopyStr(d.fn_name, sizeof(d.fn_name), frame->fn->name);
        TtCopyStr(d.var_name, sizeof(d.var_name), gname);
        d.old_val = ValToTtScalar(oldv, vm->stackcanary, 0);
        d.new_val = ValToTtScalar(newv, vm->stackcanary, 0);
        TtRecordDelta(sess, &d);
    }
}

static int CompileFreshTtVM(const char *src, VM **out_vm, uint32_t *out_user_pc) {
    if (!src || !out_vm) return 0;
    int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled, saved_br = gBorrowCheckerEnabled;
    gImmutableByDefault = 0; gTypeCheckingEnabled = 0; gBorrowCheckerEnabled = 0;

    Compiler *comp = CompNew();
    int err1 = 0, err2 = 0, ok = 0;
    VM *vm = NULL;
    uint32_t user_pc = 0;
    Node *p_ast = Parse(AKSPRELUDE, &err1);
    Node *u_ast = Parse(src, &err2);
    if (comp && !err1 && !err2 && p_ast && u_ast && CompCompile(comp, p_ast)) {
        if (comp->fns[0]->chunk.count > 0 &&
            comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
            comp->fns[0]->chunk.count--;
        }
        user_pc = (uint32_t)comp->fns[0]->chunk.count;
        if (CompCompile(comp, u_ast)) {
            vm = VMNew();
            if (vm) {
                vm->is_nested_subvm = 1;
                vm->disable_reg_vm = 1;
                vm->hot_loop_threshold = 0x3FFFFFFF;
                vm->hot_func_threshold = 0x3FFFFFFF;
                if (VMLoadMem(vm, comp)) ok = 1;
                else { VMFree(vm); vm = NULL; }
            }
        }
    }
    if (p_ast) NodeFree(p_ast);
    if (u_ast) NodeFree(u_ast);
    if (comp) CompFree(comp);
    gImmutableByDefault = saved_imm; gTypeCheckingEnabled = saved_ty; gBorrowCheckerEnabled = saved_br;
    *out_vm = ok ? vm : NULL;
    if (out_user_pc) *out_user_pc = user_pc;
    return ok;
}

static int64_t ExtractTtResult(const VM *vm) {
    for (int g = vm->globalcount - 1; g >= 0; g--) {
        if (vm->globals[g].name && strcmp(vm->globals[g].name, "__aks_tt_out") == 0) {
            AKSValue gv = vm->globals[g].val;
            if (ValKind(gv) == VALINT || ValKind(gv) == VALBOOL) return ValToInt(gv);
            if (ValKind(gv) == VALFLOAT) return (int64_t)ValToFloat(gv);
            break;
        }
    }
    if (vm->maintask && ValKind(vm->maintask->result) == VALINT) {
        return ValToInt(vm->maintask->result);
    }
    return 0;
}

AksTtSession *AksTtRunSession(const char *src) {
    if (!src || !src[0]) return NULL;
    AksTtSession *sess = (AksTtSession *)calloc(1, sizeof(AksTtSession));
    if (!sess) return NULL;
    sess->source = strdup(src);
    if (!sess->source) { free(sess); return NULL; }

    VM *vm = NULL;
    if (!CompileFreshTtVM(src, &vm, &sess->user_start_pc)) {
        snprintf(sess->failure_reason, sizeof(sess->failure_reason), "Compilation failed");
        return sess;
    }

    vm->tt_ctx = sess;
    int run_ok = VMRun(vm);
    vm->tt_ctx = NULL;

    sess->completed = (run_ok && !sess->oom && vm->maintask && !vm->maintask->haserror) ? 1 : 0;
    sess->final_result_i64 = ExtractTtResult(vm);

    /* Capture final post-execution snapshot at step == step_count so RewindTo(step_count) sees final globals */
    if (vm->maintask) {
        TtCaptureSnapshot(sess, vm, vm->maintask, sess->step_count, 0);
    }
    sess->cursor = sess->step_count;

    VMFree(vm);
    return sess;
}

void AksTtFreeSession(AksTtSession *sess) {
    if (!sess) return;
    free(sess->source);
    free(sess->steps);
    free(sess->deltas);
    if (sess->snaps) {
        for (uint32_t i = 0; i < sess->snap_count; i++) {
            free(sess->snaps[i].frames);
            free(sess->snaps[i].stack);
            free(sess->snaps[i].globals);
        }
        free(sess->snaps);
    }
    free(sess);
}

int AksTtRewindTo(AksTtSession *sess, uint32_t target_step) {
    if (!sess || sess->step_count == 0) return 0;
    if (target_step > sess->step_count) target_step = sess->step_count;
    sess->cursor = target_step;
    return 1;
}

int AksTtStepBack(AksTtSession *sess) {
    if (!sess || sess->cursor == 0) return 0;
    sess->cursor--;
    return 1;
}

int AksTtStepForward(AksTtSession *sess) {
    if (!sess || sess->cursor >= sess->step_count) return 0;
    sess->cursor++;
    return 1;
}

static const AksTtSnapshot *FindSnapshotAtOrBefore(const AksTtSession *sess, uint32_t step) {
    const AksTtSnapshot *best = NULL;
    for (uint32_t i = 0; i < sess->snap_count; i++) {
        if (sess->snaps[i].step <= step) best = &sess->snaps[i];
        else break;
    }
    return best;
}

static int GetCursorFrameInfo(const AksTtSession *sess, uint16_t *out_frame_idx,
                              const char **out_fn_name) {
    if (!sess || sess->step_count == 0) return 0;
    uint32_t idx = (sess->cursor < sess->step_count) ? sess->cursor : (sess->step_count - 1);
    const AksTtStepInfo *st = &sess->steps[idx];
    if (out_frame_idx) *out_frame_idx = (uint16_t)(st->framecount > 0 ? st->framecount - 1 : 0);
    if (out_fn_name) *out_fn_name = st->fn_name;
    return 1;
}

int AksTtGetGlobalAtCursor(const AksTtSession *sess, const char *name, int64_t *out_i64) {
    if (!sess || !name || !out_i64) return 0;
    AksTtScalar sc;
    memset(&sc, 0, sizeof(sc));
    const AksTtSnapshot *sn = FindSnapshotAtOrBefore(sess, sess->cursor);
    if (!sn) return 0;

    int found = 0;
    for (uint32_t g = 0; g < sn->globalcount; g++) {
        if (strcmp(sn->globals[g].name, name) == 0) {
            found = 1;
            sc = sn->globals[g].val;
            break;
        }
    }
    for (uint32_t i = 0; i < sess->delta_count; i++) {
        const AksTtDelta *d = &sess->deltas[i];
        if (d->step >= sn->step && d->step < sess->cursor &&
            d->delta_kind == TT_DELTA_GLOBAL && strcmp(d->var_name, name) == 0) {
            found = 1;
            sc = d->new_val;
        }
    }
    if (found) *out_i64 = sc.ival;
    return found;
}

static int FindScopedLocalDelta(const AksTtSession *sess, const char *name,
                                AksTtScalar *out_sc) {
    uint16_t cur_frame = 0;
    const char *cur_fn = "";
    if (!GetCursorFrameInfo(sess, &cur_frame, &cur_fn)) return 0;
    for (uint32_t i = sess->delta_count; i > 0; i--) {
        const AksTtDelta *d = &sess->deltas[i - 1];
        if (d->step >= sess->cursor || d->delta_kind != TT_DELTA_LOCAL) continue;
        if (d->frame_idx == cur_frame && strcmp(d->fn_name, cur_fn) == 0 &&
            strcmp(d->var_name, name) == 0) {
            *out_sc = d->new_val;
            return 1;
        }
    }
    return 0;
}

int AksTtGetLocalAtCursor(const AksTtSession *sess, const char *name, int64_t *out_i64) {
    if (!sess || !name || !out_i64) return 0;
    AksTtScalar sc;
    memset(&sc, 0, sizeof(sc));
    if (FindScopedLocalDelta(sess, name, &sc)) {
        *out_i64 = sc.ival;
        return 1;
    }
    return 0;
}

int AksTtGetVarScalarAtCursor(const AksTtSession *sess, const char *name, AksTtScalar *out_val) {
    if (!sess || !name || !out_val) return 0;
    memset(out_val, 0, sizeof(*out_val));
    if (FindScopedLocalDelta(sess, name, out_val))
        return 1;
    const AksTtSnapshot *sn = FindSnapshotAtOrBefore(sess, sess->cursor);
    if (!sn) return 0;
    int found = 0;
    for (uint32_t g = 0; g < sn->globalcount; g++) {
        if (strcmp(sn->globals[g].name, name) == 0) {
            found = 1;
            *out_val = sn->globals[g].val;
            break;
        }
    }
    for (uint32_t i = 0; i < sess->delta_count; i++) {
        const AksTtDelta *d = &sess->deltas[i];
        if (d->step >= sn->step && d->step < sess->cursor &&
            d->delta_kind == TT_DELTA_GLOBAL && strcmp(d->var_name, name) == 0) {
            found = 1;
            *out_val = d->new_val;
        }
    }
    return found;
}

int AksTtGetVarAtCursor(const AksTtSession *sess, const char *name, int64_t *out_i64) {
    if (!sess || !name || !out_i64) return 0;
    AksTtScalar sc;
    if (!AksTtGetVarScalarAtCursor(sess, name, &sc)) return 0;
    *out_i64 = sc.ival;
    return 1;
}

int AksTtWhoChanged(const AksTtSession *sess, const char *var_name,
                    uint32_t at_or_before_step, AksTtWatchEvent *out_ev) {
    if (!sess || !var_name || !out_ev) return 0;
    memset(out_ev, 0, sizeof(*out_ev));
    for (uint32_t i = sess->delta_count; i > 0; i--) {
        const AksTtDelta *d = &sess->deltas[i - 1];
        if (d->step <= at_or_before_step && strcmp(d->var_name, var_name) == 0) {
            out_ev->found = 1;
            out_ev->step = d->step;
            out_ev->line = d->line;
            TtCopyStr(out_ev->fn_name, sizeof(out_ev->fn_name), d->fn_name);
            TtCopyStr(out_ev->var_name, sizeof(out_ev->var_name), d->var_name);
            out_ev->old_i64 = d->old_val.ival;
            out_ev->new_i64 = d->new_val.ival;
            return 1;
        }
    }
    return 0;
}

int AksTtForkCounterfactual(const AksTtSession *sess, uint32_t fork_step,
                            const char *var_name, int64_t override_i64,
                            AksTtForkReport *report_out) {
    AksTtForkReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.fork_step = fork_step;
    if (var_name) TtCopyStr(rep.var_overridden, sizeof(rep.var_overridden), var_name);
    rep.override_i64 = override_i64;
    if (!sess || !sess->source || sess->step_count == 0) {
        snprintf(rep.failure_reason, sizeof(rep.failure_reason), "Empty time-travel session");
        if (report_out) *report_out = rep;
        return 0;
    }
    rep.original_steps = sess->step_count;
    rep.original_result_i64 = sess->final_result_i64;

    const AksTtSnapshot *sn = FindSnapshotAtOrBefore(sess, fork_step);
    if (!sn || sn->framecount == 0) {
        snprintf(rep.failure_reason, sizeof(rep.failure_reason), "No snapshot found at or before fork step");
        if (report_out) *report_out = rep;
        return 0;
    }

    VM *vm2 = NULL;
    uint32_t user_pc = 0;
    if (!CompileFreshTtVM(sess->source, &vm2, &user_pc)) {
        snprintf(rep.failure_reason, sizeof(rep.failure_reason), "Failed compiling counterfactual VM");
        if (report_out) *report_out = rep;
        return 0;
    }

    /* Run vm2 through AKSPRELUDE initialization up to user_pc so all Prelude structs/globals are live */
    AksTtSession boot_ctrl;
    memset(&boot_ctrl, 0, sizeof(boot_ctrl));
    boot_ctrl.pause_only_mode = 1;
    boot_ctrl.user_start_pc = user_pc;
    vm2->tt_ctx = &boot_ctrl;
    VMRun(vm2);
    vm2->tt_ctx = NULL;

    VMTask *t = vm2->maintask;
    if (!t) {
        VMFree(vm2);
        snprintf(rep.failure_reason, sizeof(rep.failure_reason), "Failed initializing counterfactual task");
        if (report_out) *report_out = rep;
        return 0;
    }
    int prev_stacktop = t->stacktop;
    t->teleport_paused = 0;
    VMFrameEnsure(t, (int)sn->framecount + 1);
    VMStackEnsure(t, (int)sn->stacktop + 64);
    t->framecount = (int)sn->framecount;
    t->stacktop = (int)sn->stacktop;

    int err = 0;
    for (uint32_t f = 0; f < sn->framecount; f++) {
        FnProto *tfn = NULL;
        for (int i = 0; i < vm2->fncount; i++) {
            if (vm2->fns[i] && strcmp(vm2->fns[i]->name, sn->frames[f].fn_name) == 0) {
                tfn = vm2->fns[i]; break;
            }
        }
        if (!tfn || sn->frames[f].ip_off < 0 || sn->frames[f].ip_off > tfn->chunk.count) {
            err = 1; break;
        }
        t->frames[f].fn = tfn;
        t->frames[f].ip = tfn->chunk.code + sn->frames[f].ip_off;
        t->frames[f].slotsbase = sn->frames[f].slotsbase;
        t->frames[f].argc = sn->frames[f].argc;
    }

    for (uint32_t s = 0; s < sn->stacktop && !err; s++) {
        if ((int)s < prev_stacktop) ValFree(&t->stack[s]);
        t->stack[s] = TtScalarToVal(&sn->stack[s], vm2->stackcanary);
    }

    for (uint32_t g = 0; g < sn->globalcount && !err; g++) {
        for (int idx = 0; idx < vm2->globalcount; idx++) {
            if (vm2->globals[idx].name && strcmp(vm2->globals[idx].name, sn->globals[g].name) == 0) {
                ValFree(&vm2->globals[idx].val);
                vm2->globals[idx].val = TtScalarToVal(&sn->globals[g].val, vm2->stackcanary);
                break;
            }
        }
    }

    /* Advance vm2 from the snapshot step to fork_step so ip, stack, and globals are exact. */
    if (!err && sn->step < fork_step) {
        AksTtSession step_ctrl;
        memset(&step_ctrl, 0, sizeof(step_ctrl));
        step_ctrl.pause_only_mode = 2;
        step_ctrl.step_count = sn->step;
        step_ctrl.target_pause_step = fork_step;
        vm2->tt_ctx = &step_ctrl;
        t->teleport_paused = 0;
        t->state = 0;
        t->worker_done = 0;
        WorkerPushTail(&vm2->workers[0], t);
        while (!VMAtomicLoadInt(&t->worker_done) && !VMAtomicLoadInt(&vm2->shouldterminate)) {
            SleepMs(1);
        }
        vm2->tt_ctx = NULL;
        if (!t->teleport_paused || t->haserror || VMAtomicLoadInt(&vm2->shouldterminate)) {
            err = 1;
        }
        t->teleport_paused = 0;
    }

    /* Override innermost matching active local frame first; fall back to global or recent delta slot. */
    int overridden = 0;
    if (!err && var_name && var_name[0]) {
        for (int f = t->framecount - 1; f >= 0 && !overridden; f--) {
            FnProto *ffn = t->frames[f].fn;
            if (!ffn) continue;
            for (int l = 0; l < ffn->localcount; l++) {
                if (strcmp(ffn->locals[l].name, var_name) == 0) {
                    int abs_slot = t->frames[f].slotsbase + l;
                    if (abs_slot >= 0 && abs_slot < t->stacktop) {
                        ValFree(&t->stack[abs_slot]);
                        t->stack[abs_slot] = ValInt(override_i64);
                        overridden = 1;
                        break;
                    }
                }
            }
        }
        if (!overridden) {
            for (int idx = 0; idx < vm2->globalcount; idx++) {
                if (vm2->globals[idx].name && strcmp(vm2->globals[idx].name, var_name) == 0) {
                    ValFree(&vm2->globals[idx].val);
                    vm2->globals[idx].val = ValInt(override_i64);
                    overridden = 1;
                }
            }
        }
        if (!overridden) {
            for (uint32_t i = sess->delta_count; i > 0; i--) {
                const AksTtDelta *d = &sess->deltas[i - 1];
                if (d->step < fork_step && strcmp(d->var_name, var_name) == 0 && d->delta_kind == TT_DELTA_LOCAL) {
                    int f = (int)d->frame_idx;
                    if (f >= 0 && f < t->framecount) {
                        int abs_slot = t->frames[f].slotsbase + (int)d->slot_idx;
                        if (abs_slot >= 0 && abs_slot < t->stacktop) {
                            ValFree(&t->stack[abs_slot]);
                            t->stack[abs_slot] = ValInt(override_i64);
                            overridden = 1;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (err) {
        VMFree(vm2);
        snprintf(rep.failure_reason, sizeof(rep.failure_reason), "Failed reconstructing frame state at fork step");
        if (report_out) *report_out = rep;
        return 0;
    }

    t->state = 0;
    t->worker_done = 0;
    WorkerPushTail(&vm2->workers[0], t);
    while (!VMAtomicLoadInt(&t->worker_done) && !VMAtomicLoadInt(&vm2->shouldterminate)) {
        SleepMs(1);
    }
    int ok = (t->state == 3 && !t->haserror && !VMAtomicLoadInt(&vm2->shouldterminate));
    rep.forked = ok ? 1 : 0;
    rep.counterfactual_result_i64 = ExtractTtResult(vm2);
    if (!ok) snprintf(rep.failure_reason, sizeof(rep.failure_reason), "Counterfactual execution terminated with error");

    VMFree(vm2);
    if (report_out) *report_out = rep;
    return ok;
}
