// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "aks_plat.h"
#include "dst_sim.h"
#include "ast.h"
#include "parser.h"
#include "compiler.h"
#include "vm.h"
#include "vm_internal.h"
#include "opcode.h"
#include "prelude.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

static uint64_t SplitMix64(uint64_t *x) {
    uint64_t z = (*x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static inline uint64_t Rotl64(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

void AksDstInit(AksDstContext *ctx, uint64_t seed, int chaos_pct) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->seed = seed;
    ctx->chaos_pct = chaos_pct < 0 ? 0 : (chaos_pct > 100 ? 100 : chaos_pct);
    ctx->virtual_clock_ns = 1700000000000000000LL + (int64_t)(seed & 0xFFFFF);
    ctx->trace_hash = 0xcbf29ce484222325ULL ^ seed;
    uint64_t sm = seed ^ 0xA5A5A5A5A5A5A5A5ULL;
    for (int i = 0; i < 4; i++) ctx->prng_state[i] = SplitMix64(&sm);
}

uint64_t AksDstNextU64(AksDstContext *ctx) {
    if (!ctx) return 0;
    const uint64_t res = Rotl64(ctx->prng_state[1] * 5ULL, 7) * 9ULL;
    const uint64_t t = ctx->prng_state[1] << 17;
    ctx->prng_state[2] ^= ctx->prng_state[0];
    ctx->prng_state[3] ^= ctx->prng_state[1];
    ctx->prng_state[1] ^= ctx->prng_state[2];
    ctx->prng_state[0] ^= ctx->prng_state[3];
    ctx->prng_state[2] ^= t;
    ctx->prng_state[3] = Rotl64(ctx->prng_state[3], 45);
    ctx->steps_executed++;
    ctx->trace_hash = (ctx->trace_hash ^ res) * 1099511628211ULL;
    return res;
}

double AksDstNextFloat01(AksDstContext *ctx) {
    uint64_t r = AksDstNextU64(ctx);
    return (double)(r >> 11) * (1.0 / 9007199254740992.0);
}

int64_t AksDstAdvanceClockNs(AksDstContext *ctx, int64_t delta_ns) {
    if (!ctx) return 0;
    int64_t jitter = 0;
    if (ctx->chaos_pct > 0 && (int)(AksDstNextU64(ctx) % 100ULL) < ctx->chaos_pct) {
        jitter = (int64_t)((AksDstNextU64(ctx) % 50000ULL) + 1ULL);
        ctx->faults_injected++;
    }
    ctx->virtual_clock_ns += (delta_ns > 0 ? delta_ns : 1000LL) + jitter;
    ctx->steps_executed++;
    ctx->trace_hash = (ctx->trace_hash ^ (uint64_t)ctx->virtual_clock_ns) * 1099511628211ULL;
    return ctx->virtual_clock_ns;
}

int AksDstShouldDeliverPacket(AksDstContext *ctx) {
    if (!ctx) return 1;
    uint64_t r = AksDstNextU64(ctx) % 100ULL;
    if ((int)r < ctx->chaos_pct) {
        ctx->drops_injected++;
        ctx->faults_injected++;
        return 0;
    }
    return 1;
}

int AksDstRunSingleSeed(const char *src, uint64_t seed, int chaos_pct, AksDstReport *report_out) {
    AksDstReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.trials_run = 1;
    rep.chaos_pct = chaos_pct;
    if (!src || !src[0]) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "empty source");
        if (report_out) *report_out = rep;
        return 0;
    }

    int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled, saved_br = gBorrowCheckerEnabled;
    gImmutableByDefault = 0; gTypeCheckingEnabled = 0; gBorrowCheckerEnabled = 0;

    Compiler *comp = CompNew();
    int err1 = 0, err2 = 0, loaded = 0;
    VM *vm = NULL;
    Node *p_ast = Parse(AKSPRELUDE, &err1);
    Node *u_ast = Parse(src, &err2);
    if (comp && !err1 && !err2 && p_ast && u_ast && CompCompile(comp, p_ast)) {
        if (comp->fns[0]->chunk.count > 0 &&
            comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
            comp->fns[0]->chunk.count--;
        }
        if (CompCompile(comp, u_ast)) {
            vm = VMNew();
            if (vm) {
                vm->is_nested_subvm = 1;
                vm->hot_loop_threshold = 0x3FFFFFFF;
                vm->hot_func_threshold = 0x3FFFFFFF;
                if (VMLoadMem(vm, comp)) loaded = 1;
                else { VMFree(vm); vm = NULL; }
            }
        }
    }
    if (p_ast) NodeFree(p_ast);
    if (u_ast) NodeFree(u_ast);
    if (comp) CompFree(comp);
    gImmutableByDefault = saved_imm; gTypeCheckingEnabled = saved_ty; gBorrowCheckerEnabled = saved_br;

    if (!loaded || !vm) {
        snprintf(rep.error_msg, sizeof(rep.error_msg), "compile/load failed");
        if (report_out) *report_out = rep;
        return 0;
    }

    AksDstContext dctx;
    AksDstInit(&dctx, seed, chaos_pct);
    vm->disable_reg_vm = 1;
    vm->dst_ctx = &dctx;

    int run_ok = VMRun(vm);
    int has_err = (!run_ok || (vm->maintask && vm->maintask->haserror) || vm->shouldterminate);

    for (int g = vm->globalcount - 1; g >= 0; g--) {
        if (vm->globals[g].name && strcmp(vm->globals[g].name, "__aks_dst_ret") == 0) {
            AKSValue v = vm->globals[g].val;
            if (ValKind(v) == VALINT || ValKind(v) == VALBOOL) rep.result_i64 = ValToInt(v);
            else if (ValKind(v) == VALFLOAT) rep.result_i64 = (int64_t)ValToFloat(v);
            break;
        }
    }

    if (has_err) {
        rep.bug_found = 1;
        rep.failing_seed = seed;
        snprintf(rep.error_msg, sizeof(rep.error_msg), "invariant failure / panic under seed %llu",
                 (unsigned long long)seed);
    } else {
        rep.passed_all = 1;
    }
    rep.total_faults_injected = dctx.faults_injected;
    rep.trace_hash = dctx.trace_hash ^ (uint64_t)rep.result_i64;

    VMFree(vm);
    if (report_out) *report_out = rep;
    return !rep.bug_found;
}

int AksDstSweepChaos(const char *src, uint64_t base_seed, int trials, int chaos_pct,
                     AksDstReport *report_out) {
    AksDstReport agg;
    memset(&agg, 0, sizeof(agg));
    if (trials <= 0) trials = 1;
    agg.chaos_pct = chaos_pct;
    for (int i = 0; i < trials; i++) {
        AksDstReport single = {0};
        uint64_t s = base_seed + (uint64_t)i;
        int ok = AksDstRunSingleSeed(src, s, chaos_pct, &single);
        agg.trials_run++;
        agg.total_faults_injected += single.total_faults_injected;
        agg.trace_hash ^= single.trace_hash;
        agg.result_i64 = single.result_i64;
        if (!ok || single.bug_found) {
            agg.bug_found = 1;
            agg.passed_all = 0;
            agg.failing_seed = s;
            snprintf(agg.error_msg, sizeof(agg.error_msg), "%.191s", single.error_msg);
            if (report_out) *report_out = agg;
            return 0;
        }
    }
    agg.passed_all = 1;
    if (report_out) *report_out = agg;
    return 1;
}
