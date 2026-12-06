// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "vm_stdlib.h"
#include "ast.h"
#include "parser.h"
#include "aksmir.h"
#include "mir_egraph.h"
#include "mir_verify_opt.h"
#include "mir_telescope.h"
#include "mir_pcc_ct.h"
#include "mir_hybrid_inv.h"
#include "mir_liquid.h"
#include "mir_multiverse.h"
#include "mir_swarm_net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void FrontierPopN(AKSValue **sp, int n) {
    for (int i = 0; i < n; i++) {
        AKSValue v = (*sp)[-1];
        *sp -= 1;
        ValFree(&v);
    }
}

static const char *ValCStr(AKSValue v) {
    return (ValKind(v) == VALSTR && ValToStrPtr(v)) ? ValToStrPtr(v)->data : "";
}

static void BytesToHexPrefix(const uint8_t *b, int nbytes, char *out) {
    for (int i = 0; i < nbytes; i++) snprintf(out + i * 2, 3, "%02x", b[i]);
    out[nbytes * 2] = '\0';
}

int ExecuteStdlibFrontier(VM *vm, VMTask *task, const char *name,
                          int argc, AKSValue **stacktopptr) {
    (void)vm;
    (void)task;

    if (strcmp(name, "MultiverseRecover") == 0 && argc >= 4) {
        AKSValue cands_v = (*stacktopptr)[-1];
        AKSValue parg_v = (*stacktopptr)[-2];
        AKSValue fn_v = (*stacktopptr)[-3];
        AKSValue src_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        const char *src = ValCStr(src_v);
        const char *fn_name = ValCStr(fn_v);
        int64_t parg = ValToInt(parg_v);
        int64_t cands[16] = {0};
        int ccnt = 0;
        if (ValKind(cands_v) == VALARR && ValToArr(cands_v)) {
            AKSArray *a = ValToArr(cands_v);
            ccnt = a->count < 16 ? a->count : 16;
            for (int i = 0; i < ccnt; i++) cands[i] = ValToInt(a->items[i]);
        }
        AksMultiverseRecoverReport rep = {0};
        AksMultiverseRecover(src, fn_name, parg, ccnt > 0 ? cands : NULL, ccnt, NULL, &rep);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&parg_v); ValFree(&cands_v);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.healed);
        ra->items[1] = ValInt(rep.winning_timeline_id);
        ra->items[2] = ValInt(rep.result_i64);
        ra->items[3] = ValInt(rep.timeline_diffs);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "HybridInverseSolve") == 0 && argc >= 4) {
        AKSValue init_v = (*stacktopptr)[-1];
        AKSValue tgt_v = (*stacktopptr)[-2];
        AKSValue fn_v = (*stacktopptr)[-3];
        AKSValue src_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        double target = ValToFloat(tgt_v);
        double init_p[8] = {1.0};
        int pc = 1;
        if (ValKind(init_v) == VALARR && ValToArr(init_v) && ValToArr(init_v)->count > 0) {
            AKSArray *a = ValToArr(init_v);
            pc = a->count < 8 ? a->count : 8;
            for (int i = 0; i < pc; i++) init_p[i] = ValToFloat(a->items[i]);
        }
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        double out_p[8] = {0};
        MIRHybridInvReport rep = {0};
        if (mir) {
            MIRHybridSolveInverse(mir, ValCStr(fn_v), target, init_p, pc, 300, 1e-7, out_p, &rep);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&tgt_v); ValFree(&init_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.solved);
        ra->items[1] = ValBool(rep.symbolic_closed_form);
        ra->items[2] = ValInt(rep.iterations);
        ra->items[3] = ValFloat(rep.abs_error);
        ra->items[4] = ValFloat(out_p[0]);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "LiquidDispatch") == 0 && argc >= 4) {
        AKSValue budget_v = (*stacktopptr)[-1];
        AKSValue n_v = (*stacktopptr)[-2];
        AKSValue fn_v = (*stacktopptr)[-3];
        AKSValue src_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksLiquidReport rep = {0};
        if (mir) {
            MIRRunStandardPasses(mir);
            AksLiquidExecuteI64(mir, ValCStr(fn_v), ValToInt(n_v), ValToFloat(budget_v), &rep);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&n_v); ValFree(&budget_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.executed);
        ra->items[1] = ValBool(rep.morphed_in_flight);
        ra->items[2] = ValInt(rep.threads_used);
        ra->items[3] = ValInt(rep.result);
        ra->items[4] = ValFloat(rep.estimated_joules);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "PccCertify") == 0 && argc >= 2) {
        AKSValue path_v = (*stacktopptr)[-1];
        AKSValue src_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        const char *out_path = ValCStr(path_v);
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksPccReport rep = {0};
        if (mir) {
            uint8_t *cert = NULL; size_t clen = 0;
            if (AksPccCertifyModule(mir, &cert, &clen, &rep)) {
                if (out_path && out_path[0]) {
                    FILE *f = fopen(out_path, "wb");
                    if (f) { fwrite(cert, 1, clen, f); fclose(f); }
                }
                AksPccReport vrep = {0};
                rep.verified = AksPccVerifyCertificate(mir, cert, clen, &vrep);
            }
            free(cert);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        char hex[33];
        BytesToHexPrefix(rep.mir_digest, 16, hex);
        ValFree(&src_v); ValFree(&path_v);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.certified && rep.verified);
        ra->items[1] = ValInt(rep.witness_count);
        ra->items[2] = ValInt((int64_t)rep.cert_bytes_len);
        ra->items[3] = ValStr(hex);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "PccVerifyFile") == 0 && argc >= 2) {
        AKSValue path_v = (*stacktopptr)[-1];
        AKSValue src_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int ok = 0;
        FILE *f = fopen(ValCStr(path_v), "rb");
        if (f) {
            fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
            if (sz > 0 && sz < (1 << 20)) {
                uint8_t *buf = (uint8_t *)malloc((size_t)sz);
                if (buf && fread(buf, 1, (size_t)sz, f) == (size_t)sz) {
                    int perr = 0;
                    Node *prog = Parse(ValCStr(src_v), &perr);
                    MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
                    if (mir) {
                        MIRPropagateProofsAndElide(mir, NULL);
                        AksPccReport vr = {0};
                        ok = AksPccVerifyCertificate(mir, buf, (size_t)sz, &vr);
                        MIRFreeModule(mir);
                    }
                    if (prog) NodeFree(prog);
                }
                free(buf);
            }
            fclose(f);
        }
        ValFree(&src_v); ValFree(&path_v);
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }

    if (strcmp(name, "SemanticMemoEval") == 0 && argc >= 5) {
        AKSValue arg_v = (*stacktopptr)[-1];
        AKSValue fn2_v = (*stacktopptr)[-2];
        AKSValue src2_v = (*stacktopptr)[-3];
        AKSValue fn1_v = (*stacktopptr)[-4];
        AKSValue src1_v = (*stacktopptr)[-5];
        *stacktopptr -= 5;
        int64_t arg0 = ValToInt(arg_v);
        uint8_t h1[32] = {0}, h2[32] = {0};
        uint64_t d1 = 0, d2 = 0;
        int64_t out_v = 0;
        int ok1 = 0, ok2 = 0, cache_hit = 0;

        int pe1 = 0, pe2 = 0;
        Node *p1 = Parse(ValCStr(src1_v), &pe1);
        MIRModule *m1 = (!pe1 && p1) ? MIRLowerProgram(p1, NULL) : NULL;
        if (m1) {
            ok1 = AksMirSemanticHash(m1, ValCStr(fn1_v), h1, &d1);
            if (ok1) {
                for (int f = 0; f < m1->func_count; f++) {
                    if (m1->funcs[f].name && strcmp(m1->funcs[f].name, ValCStr(fn1_v)) == 0) {
                        if (AksMirEvalI64(&m1->funcs[f], arg0, &out_v)) {
                            AksSemanticMemoStore(h1, arg0, out_v);
                        }
                        break;
                    }
                }
            }
            MIRFreeModule(m1);
        }
        if (p1) NodeFree(p1);

        Node *p2 = Parse(ValCStr(src2_v), &pe2);
        MIRModule *m2 = (!pe2 && p2) ? MIRLowerProgram(p2, NULL) : NULL;
        if (m2) {
            ok2 = AksMirSemanticHash(m2, ValCStr(fn2_v), h2, &d2);
            if (ok2) cache_hit = AksSemanticMemoLookup(h2, arg0, &out_v);
            MIRFreeModule(m2);
        }
        if (p2) NodeFree(p2);

        char hex[33];
        BytesToHexPrefix(h1, 16, hex);
        int hash_match = (ok1 && ok2 && memcmp(h1, h2, 32) == 0);
        ValFree(&src1_v); ValFree(&fn1_v); ValFree(&src2_v); ValFree(&fn2_v); ValFree(&arg_v);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(hash_match);
        ra->items[1] = ValBool(cache_hit);
        ra->items[2] = ValInt(out_v);
        ra->items[3] = ValStr(hex);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "WattSchedule") == 0 && argc >= 4) {
        AKSValue budget_v = (*stacktopptr)[-1];
        AKSValue trips_v = (*stacktopptr)[-2];
        AKSValue fn_v = (*stacktopptr)[-3];
        AKSValue src_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksWattScheduleReport wrep = {0};
        if (mir) {
            MIRRunStandardPasses(mir);
            MIROffloadReport vrep = {0};
            uint32_t dummy_spv[5] = {0x07230203u, 0x00010000u, 0, 1, 0};
            AksProbeVulkanRuntime(dummy_spv, 5, &vrep);
            AksWattScheduleKernel(mir, ValCStr(fn_v), ValToInt(trips_v),
                                  ValToFloat(budget_v), vrep.vk_device_count > 0, &wrep);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&trips_v); ValFree(&budget_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValInt((int64_t)wrep.selected_tier);
        ra->items[1] = ValInt(wrep.optimal_threads);
        ra->items[2] = ValFloat(wrep.estimated_watts);
        ra->items[3] = ValFloat(wrep.estimated_joules);
        ra->items[4] = ValFloat(wrep.energy_delay_product);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "VaccineHealAndPatch") == 0 && argc >= 5) {
        AKSValue fb_v = (*stacktopptr)[-1];
        AKSValue good_v = (*stacktopptr)[-2];
        AKSValue bad_v = (*stacktopptr)[-3];
        AKSValue fn_v = (*stacktopptr)[-4];
        AKSValue src_v = (*stacktopptr)[-5];
        *stacktopptr -= 5;
        const char *fn_name = ValCStr(fn_v);
        int64_t bad_arg = ValToInt(bad_v);
        int64_t good_arg = ValToInt(good_v);
        int64_t fb = ValToInt(fb_v);
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *m1 = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        MIRModule *m2 = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksVaccineReport rep = {0};
        int64_t good_res = 0, bad_m2 = 0;
        int m2_ok = 0;
        if (m1 && m2) {
            uint8_t *pkt = NULL; size_t plen = 0;
            if (AksVaccineSynthesizeAndApply(m1, fn_name, bad_arg, fb, &pkt, &plen, &rep)) {
                for (int f = 0; f < m1->func_count; f++) {
                    if (m1->funcs[f].name && strcmp(m1->funcs[f].name, fn_name) == 0) {
                        AksMirEvalI64(&m1->funcs[f], good_arg, &good_res);
                        break;
                    }
                }
                AksVaccineReport r2 = {0};
                if (AksVaccineApplyPacket(m2, pkt, plen, &r2)) {
                    for (int f = 0; f < m2->func_count; f++) {
                        if (m2->funcs[f].name && strcmp(m2->funcs[f].name, fn_name) == 0) {
                            m2_ok = AksMirEvalI64(&m2->funcs[f], bad_arg, &bad_m2);
                            break;
                        }
                    }
                }
            }
            free(pkt);
        }
        if (m1) MIRFreeModule(m1);
        if (m2) MIRFreeModule(m2);
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&bad_v); ValFree(&good_v); ValFree(&fb_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.patched_survived && m2_ok && bad_m2 == fb);
        ra->items[1] = ValBool(rep.verified_mir);
        ra->items[2] = ValInt(rep.patched_result);
        ra->items[3] = ValInt(good_res);
        ra->items[4] = ValInt((int64_t)rep.packet_bytes);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "ReverseBlame") == 0 && argc >= 4) {
        AKSValue exp_v = (*stacktopptr)[-1];
        AKSValue args_v = (*stacktopptr)[-2];
        AKSValue fn_v = (*stacktopptr)[-3];
        AKSValue src_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        double dargs[16] = {0};
        int ac = 0;
        if (ValKind(args_v) == VALARR && ValToArr(args_v)) {
            AKSArray *a = ValToArr(args_v);
            ac = a->count < 16 ? a->count : 16;
            for (int i = 0; i < ac; i++) dargs[i] = ValToFloat(a->items[i]);
        }
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksReverseBlameReport rep = {0};
        if (mir) {
            MIRReverseBlame(mir, ValCStr(fn_v), dargs, ac, ValToFloat(exp_v), NULL, &rep);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&args_v); ValFree(&exp_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        if (rep.entry_count > 0) {
            ra->items[0] = ValStr(rep.entries[0].label);
            ra->items[1] = ValFloat(rep.entries[0].sensitivity);
            ra->items[2] = ValFloat(rep.entries[0].causal_share);
            ra->items[3] = ValFloat(rep.entries[0].suggested_delta);
            ra->items[4] = ValFloat(rep.actual_val);
        } else {
            ra->items[0] = ValStr(""); ra->items[1] = ValFloat(0.0);
            ra->items[2] = ValFloat(0.0); ra->items[3] = ValFloat(0.0);
            ra->items[4] = ValFloat(0.0);
        }
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "TelescopeRun") == 0 && argc >= 3) {
        AKSValue n_v = (*stacktopptr)[-1];
        AKSValue fn_v = (*stacktopptr)[-2];
        AKSValue src_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        const char *fn_name = ValCStr(fn_v);
        int64_t n = ValToInt(n_v);
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        MIRTelescopeStats ts = {0};
        int64_t val = 0;
        int ok = 0;
        if (mir) {
            MIRLoopTelescope(mir, &ts);
            MIRConstFoldAndDCE(mir);
            for (int f = 0; f < mir->func_count; f++) {
                if (mir->funcs[f].name && strcmp(mir->funcs[f].name, fn_name) == 0) {
                    ok = AksMirEvalI64(&mir->funcs[f], n, &val);
                    break;
                }
            }
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&n_v);
        AKSValue res = ValArr(3);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValInt(ok ? ts.loops_telescoped : 0);
        ra->items[1] = ValInt(ts.poly_degree_max);
        ra->items[2] = ValInt(val);
        ra->count = 3;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "GhostPredict") == 0 && argc >= 3) {
        AKSValue arr_v = (*stacktopptr)[-1];
        AKSValue fn_v = (*stacktopptr)[-2];
        AKSValue src_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        int64_t preds[8] = {0};
        int cnt = 0;
        if (ValKind(arr_v) == VALARR && ValToArr(arr_v)) {
            AKSArray *a = ValToArr(arr_v);
            cnt = a->count < 8 ? a->count : 8;
            for (int i = 0; i < cnt; i++) preds[i] = ValToInt(a->items[i]);
        }
        int gid = AksGhostPredictLaunch(ValCStr(src_v), ValCStr(fn_v), preds, cnt);
        ValFree(&src_v); ValFree(&fn_v); ValFree(&arr_v);
        *(*stacktopptr)++ = ValInt(gid);
        return 1;
    }

    if (strcmp(name, "GhostResolve") == 0 && argc >= 2) {
        AKSValue act_v = (*stacktopptr)[-1];
        AKSValue gid_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        AksGhostReport rep = {0};
        AksGhostResolve((int)ValToInt(gid_v), ValToInt(act_v), &rep);
        ValFree(&gid_v); ValFree(&act_v);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.hit);
        ra->items[1] = ValInt(rep.matched_idx);
        ra->items[2] = ValInt(rep.result_i64);
        ra->items[3] = ValFloat(rep.worker_ms);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "WorkerLoopbackStart") == 0 && argc >= 1) {
        AKSValue mr_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        uint16_t bp = 0;
        int ok = AksWorkerStartThread("127.0.0.1", 0, (int)ValToInt(mr_v), &bp);
        ValFree(&mr_v);
        *(*stacktopptr)++ = ValInt(ok ? (int64_t)bp : 0);
        return 1;
    }

    if (strcmp(name, "WorkerLoopbackJoin") == 0) {
        FrontierPopN(stacktopptr, argc);
        AksWorkerJoinThread();
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    if (strcmp(name, "RemoteOffload") == 0 && argc >= 5) {
        AKSValue arg_v = (*stacktopptr)[-1];
        AKSValue fn_v = (*stacktopptr)[-2];
        AKSValue src_v = (*stacktopptr)[-3];
        AKSValue port_v = (*stacktopptr)[-4];
        AKSValue host_v = (*stacktopptr)[-5];
        *stacktopptr -= 5;
        AksRemoteOffloadReport rep = {0};
        AksRemoteOffloadExec(ValCStr(host_v), (uint16_t)ValToInt(port_v),
                             ValCStr(src_v), ValCStr(fn_v), ValToInt(arg_v), &rep);
        ValFree(&host_v); ValFree(&port_v); ValFree(&src_v); ValFree(&fn_v); ValFree(&arg_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.executed_remotely);
        ra->items[1] = ValBool(rep.verified_receipt);
        ra->items[2] = ValInt(rep.result_i64);
        ra->items[3] = ValInt(rep.worker_capsule_events);
        ra->items[4] = ValStr(rep.receipt_hex);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "CtVerify") == 0 && argc >= 2) {
        AKSValue mask_v = (*stacktopptr)[-1];
        AKSValue src_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksCtReport rep = {0};
        if (mir) {
            AksCtVerifyModule(mir, (uint64_t)ValToInt(mask_v), &rep);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&mask_v);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.ct_safe);
        ra->items[1] = ValInt(rep.branch_leaks);
        ra->items[2] = ValInt(rep.mem_leaks);
        ra->items[3] = ValInt(rep.div_leaks);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "CtHarden") == 0 && argc >= 2) {
        AKSValue mask_v = (*stacktopptr)[-1];
        AKSValue src_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksCtReport rep = {0};
        if (mir) {
            MIRConstantTimeHarden(mir, (uint64_t)ValToInt(mask_v), &rep);
            MIRFreeModule(mir);
        }
        if (prog) NodeFree(prog);
        ValFree(&src_v); ValFree(&mask_v);
        AKSValue res = ValArr(3);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.ct_safe);
        ra->items[1] = ValInt(rep.branches_hardened);
        ra->items[2] = ValInt(rep.branch_leaks);
        ra->count = 3;
        *(*stacktopptr)++ = res;
        return 1;
    }

    return 0;
}
