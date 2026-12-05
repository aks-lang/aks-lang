// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_autopar.h"
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

static const MIRFunc *FindParFn(const MIRModule *m, const char *fn_name) {
    if (!m) return NULL;
    if (!fn_name && m->func_count > 0) return &m->funcs[0];
    for (int i = 0; i < m->func_count; i++) {
        if (m->funcs[i].name && fn_name && strcmp(m->funcs[i].name, fn_name) == 0) {
            return &m->funcs[i];
        }
    }
    return NULL;
}

int MIRAnalyzeLoopParallelism(const MIRModule *m, const char *fn_name, MIRAutoParReport *rep_out) {
    MIRAutoParReport rep;
    memset(&rep, 0, sizeof(rep));
    const MIRFunc *fn = FindParFn(m, fn_name);
    if (!fn || fn->block_count <= 0) {
        if (rep_out) *rep_out = rep;
        return 0;
    }

    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int s = 0; s < bb->succ_count; s++) {
            int hdr = bb->succs[s];
            if (hdr < 0 || hdr > b) continue;
            rep.loops_analyzed++;

            int has_ind_phi = 0;
            const MIRBlock *hbb = &fn->blocks[hdr];
            for (int i = 0; i < hbb->inst_count; i++) {
                if (hbb->insts[i].op == MIR_PHI) {
                    has_ind_phi = 1;
                    break;
                }
            }

            int pure = 1;
            int has_red = 0;
            int has_idx_store = 0;
            int has_load_step = 0;
            int has_store_step = 0;
            for (int lb = hdr; lb <= b; lb++) {
                const MIRBlock *lblk = &fn->blocks[lb];
                for (int i = 0; i < lblk->inst_count; i++) {
                    const MIRInst *in = &lblk->insts[i];
                    if (in->op == MIR_PRINT || in->op == MIR_THROW ||
                        in->op == MIR_PERFORM || in->op == MIR_HANDLE ||
                        in->op == MIR_CALL_INDIRECT || in->op == MIR_SPAWN ||
                        in->op == MIR_PTR_STORE || in->op == MIR_FIELD_STORE) {
                        pure = 0;
                    }
                    if (in->op == MIR_LOAD) has_load_step = 1;
                    if (in->op == MIR_STORE) has_store_step = 1;
                    if (in->op == MIR_INDEX_STORE) has_idx_store = 1;
                    if (in->op == MIR_ADD || in->op == MIR_MUL || in->op == MIR_SUB) has_red = 1;
                }
            }

            if (pure && (has_ind_phi || (has_load_step && has_store_step)) && (has_red || has_idx_store)) {
                rep.parallelizable_loops++;
                if (has_red) rep.reduction_loops++;
                if (has_idx_store) rep.disjoint_store_loops++;
            }
        }
    }
    rep.is_parallel_safe = (rep.parallelizable_loops > 0) ? 1 : 0;
    if (rep_out) *rep_out = rep;
    return rep.parallelizable_loops;
}

int AksAutoParDetectThreads(void) {
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors;
#else
    long v = sysconf(_SC_NPROCESSORS_ONLN);
    int n = (int)(v > 0 ? v : 2);
#endif
    if (n < 1) n = 1;
    if (n > 16) n = 16;
    return n;
}

typedef struct {
    int64_t start;
    int64_t end;
    AksAutoParSliceFn slice_fn;
    void *userdata;
    double partial_result;
} AutoParWorkerCtx;

#ifdef _WIN32
static DWORD WINAPI AutoParWinWorker(LPVOID arg) {
    AutoParWorkerCtx *w = (AutoParWorkerCtx *)arg;
    w->partial_result = w->slice_fn(w->start, w->end, w->userdata);
    return 0;
}
#else
static void *AutoParPosixWorker(void *arg) {
    AutoParWorkerCtx *w = (AutoParWorkerCtx *)arg;
    w->partial_result = w->slice_fn(w->start, w->end, w->userdata);
    return NULL;
}
#endif

int AksAutoParExecute(int64_t total_iters, AksAutoParSliceFn slice_fn, void *userdata,
                      int requested_threads, double *out_total_reduce) {
    if (!slice_fn || total_iters <= 0) {
        if (out_total_reduce) *out_total_reduce = 0.0;
        return 0;
    }
    int nt = (requested_threads > 0) ? requested_threads : AksAutoParDetectThreads();
    if (nt > 16) nt = 16;
    if (total_iters < nt || nt == 1) {
        double r = slice_fn(0, total_iters, userdata);
        if (out_total_reduce) *out_total_reduce = r;
        return 1;
    }

    AutoParWorkerCtx ctxs[16];
    memset(ctxs, 0, sizeof(ctxs));
    int64_t chunk = total_iters / nt;
    int64_t rem = total_iters % nt;
    int64_t cur = 0;
    for (int t = 0; t < nt; t++) {
        int64_t sz = chunk + (t < rem ? 1 : 0);
        ctxs[t].start = cur;
        ctxs[t].end = cur + sz;
        ctxs[t].slice_fn = slice_fn;
        ctxs[t].userdata = userdata;
        cur += sz;
    }

#ifdef _WIN32
    HANDLE th[16] = {0};
    for (int t = 1; t < nt; t++) {
        th[t] = CreateThread(NULL, 0, AutoParWinWorker, &ctxs[t], 0, NULL);
    }
    ctxs[0].partial_result = ctxs[0].slice_fn(ctxs[0].start, ctxs[0].end, ctxs[0].userdata);
    for (int t = 1; t < nt; t++) {
        if (th[t]) {
            WaitForSingleObject(th[t], INFINITE);
            CloseHandle(th[t]);
        } else {
            ctxs[t].partial_result = ctxs[t].slice_fn(ctxs[t].start, ctxs[t].end, ctxs[t].userdata);
        }
    }
#else
    pthread_t th[16];
    int ok_th[16] = {0};
    for (int t = 1; t < nt; t++) {
        if (pthread_create(&th[t], NULL, AutoParPosixWorker, &ctxs[t]) == 0) ok_th[t] = 1;
    }
    ctxs[0].partial_result = ctxs[0].slice_fn(ctxs[0].start, ctxs[0].end, ctxs[0].userdata);
    for (int t = 1; t < nt; t++) {
        if (ok_th[t]) pthread_join(th[t], NULL);
        else ctxs[t].partial_result = ctxs[t].slice_fn(ctxs[t].start, ctxs[t].end, ctxs[t].userdata);
    }
#endif

    double total = 0.0;
    for (int t = 0; t < nt; t++) total += ctxs[t].partial_result;
    if (out_total_reduce) *out_total_reduce = total;
    return nt;
}
