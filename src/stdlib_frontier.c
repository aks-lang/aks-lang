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
#include "policy_capsule.h"
#include "media_provenance.h"
#include "cap_sandbox.h"
#include "crypto_internal.h"
#include "vm.h"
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

    if (strcmp(name, "PolicySeal") == 0 && argc >= 4) {
        AKSValue ttl_v = (*stacktopptr)[-1];
        AKSValue maxr_v = (*stacktopptr)[-2];
        AKSValue tok_v = (*stacktopptr)[-3];
        AKSValue txt_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        const char *txt = ValCStr(txt_v);
        PolicyCapsuleSpec pol;
        pol.max_reads = (uint32_t)(ValToInt(maxr_v) > 0 ? ValToInt(maxr_v) : 0);
        pol.ttl_ms = ValToInt(ttl_v);
        pol.allow_export = 0;
        pol.principal_token = ValCStr(tok_v);
        uint8_t *blob = NULL; size_t blen = 0; char cid[33] = {0};
        int ok = (AksPolicySeal((const uint8_t *)txt, strlen(txt), &pol, &blob, &blen, cid) == POLICY_OK);
        char *hex = (ok && blob && blen > 0) ? (char *)malloc(blen * 2 + 1) : NULL;
        if (ok && hex) HexEncodeC(blob, blen, hex);
        if (blob) { AksCryptoSecureZero(blob, blen); free(blob); }
        ValFree(&txt_v); ValFree(&tok_v); ValFree(&maxr_v); ValFree(&ttl_v);
        AKSValue res = ValArr(3);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok && hex != NULL);
        ra->items[1] = ValStr(cid);
        ra->items[2] = ValStr(hex ? hex : "");
        ra->count = 3;
        free(hex);
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "PolicyOpen") == 0 && argc >= 2) {
        AKSValue tok_v = (*stacktopptr)[-1];
        AKSValue hex_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        const char *bhex = ValCStr(hex_v);
        size_t hlen = strlen(bhex);
        uint8_t *blob = (hlen > 0 && hlen % 2 == 0) ? (uint8_t *)malloc(hlen / 2) : NULL;
        size_t blen = blob && HexDecodeC(bhex, blob) ? (hlen / 2) : 0;
        uint8_t *plain = NULL; size_t plen = 0;
        PolicyOpenReport rep = {0};
        int st = blen > 0 ? AksPolicyOpen(blob, blen, ValCStr(tok_v), &plain, &plen, &rep) : POLICY_ERR_FORMAT;
        if (blob) { AksCryptoSecureZero(blob, hlen / 2); free(blob); }
        ValFree(&hex_v); ValFree(&tok_v);
        AKSValue res = ValArr(6);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(st == POLICY_OK);
        ra->items[1] = ValInt(st);
        ra->items[2] = ValStr(plain ? (const char *)plain : "");
        ra->items[3] = ValInt((int64_t)rep.reads_used);
        ra->items[4] = ValInt((int64_t)rep.reads_remaining);
        ra->items[5] = ValBool(rep.shredded);
        ra->count = 6;
        if (plain) { AksCryptoSecureZero(plain, plen + 1); free(plain); }
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "PolicyShred") == 0 && argc >= 1) {
        AKSValue id_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        const char *s = ValCStr(id_v);
        size_t slen = strlen(s);
        int ok = 0;
        if (slen == 32) {
            ok = (AksPolicyShred(NULL, 0, s) == POLICY_OK);
        } else if (slen > 0 && slen % 2 == 0) {
            uint8_t *b = (uint8_t *)malloc(slen / 2);
            if (b && HexDecodeC(s, b)) ok = (AksPolicyShred(b, slen / 2, NULL) == POLICY_OK);
            if (b) { AksCryptoSecureZero(b, slen / 2); free(b); }
        }
        ValFree(&id_v);
        *(*stacktopptr)++ = ValBool(ok);
        return 1;
    }

    if (strcmp(name, "ProvenanceSign") == 0 && argc >= 4) {
        AKSValue kind_v = (*stacktopptr)[-1];
        AKSValue seq_v = (*stacktopptr)[-2];
        AKSValue csz_v = (*stacktopptr)[-3];
        AKSValue data_v = (*stacktopptr)[-4];
        *stacktopptr -= 4;
        const char *d = ValCStr(data_v);
        size_t dlen = strlen(d);
        uint8_t *seal = NULL; size_t slen = 0;
        ProvenanceReport rep = {0};
        int ok = AksProvenanceSign((const uint8_t *)d, dlen, (uint32_t)ValToInt(csz_v),
                                   (uint64_t)ValToInt(seq_v), ValCStr(kind_v),
                                   &seal, &slen, &rep);
        char *shex = (ok && seal && slen > 0) ? (char *)malloc(slen * 2 + 1) : NULL;
        char *dhex = (ok && dlen > 0) ? (char *)malloc(dlen * 2 + 1) : NULL;
        if (shex) HexEncodeC(seal, slen, shex);
        if (dhex) HexEncodeC((const uint8_t *)d, dlen, dhex);
        free(seal);
        ValFree(&data_v); ValFree(&csz_v); ValFree(&seq_v); ValFree(&kind_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok && shex != NULL);
        ra->items[1] = ValStr(shex ? shex : "");
        ra->items[2] = ValStr(dhex ? dhex : "");
        ra->items[3] = ValStr(rep.root_hex);
        ra->items[4] = ValInt((int64_t)rep.num_chunks);
        ra->count = 5;
        free(shex); free(dhex);
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "ProvenanceRedact") == 0 && argc >= 3) {
        AKSValue idx_v = (*stacktopptr)[-1];
        AKSValue seal_v = (*stacktopptr)[-2];
        AKSValue data_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        const char *dhex_in = ValCStr(data_v);
        const char *shex_in = ValCStr(seal_v);
        size_t dhl = strlen(dhex_in), shl = strlen(shex_in);
        uint8_t *d = (dhl > 0 && dhl % 2 == 0) ? (uint8_t *)malloc(dhl / 2) : NULL;
        uint8_t *s = (shl > 0 && shl % 2 == 0) ? (uint8_t *)malloc(shl / 2) : NULL;
        int d_ok = d && HexDecodeC(dhex_in, d);
        int s_ok = s && HexDecodeC(shex_in, s);
        uint32_t ridx[64] = {0}; size_t rc = 0;
        if (ValKind(idx_v) == VALARR && ValToArr(idx_v)) {
            AKSArray *a = ValToArr(idx_v);
            rc = (size_t)(a->count < 64 ? a->count : 64);
            for (size_t i = 0; i < rc; i++) ridx[i] = (uint32_t)ValToInt(a->items[i]);
        }
        uint8_t *rd = NULL, *rs = NULL; size_t rslen = 0;
        int ok = (d_ok && s_ok) ? AksProvenanceRedact(d, dhl / 2, s, shl / 2, ridx, rc, &rd, &rs, &rslen) : 0;
        char *rdhex = (ok && rd && dhl > 0) ? (char *)malloc(dhl + 1) : NULL;
        char *rshex = (ok && rs && rslen > 0) ? (char *)malloc(rslen * 2 + 1) : NULL;
        if (rdhex) HexEncodeC(rd, dhl / 2, rdhex);
        if (rshex) HexEncodeC(rs, rslen, rshex);
        free(d); free(s); free(rd); free(rs);
        ValFree(&data_v); ValFree(&seal_v); ValFree(&idx_v);
        AKSValue res = ValArr(3);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok && rdhex && rshex);
        ra->items[1] = ValStr(rdhex ? rdhex : "");
        ra->items[2] = ValStr(rshex ? rshex : "");
        ra->count = 3;
        free(rdhex); free(rshex);
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "ProvenanceVerify") == 0 && argc >= 2) {
        AKSValue seal_v = (*stacktopptr)[-1];
        AKSValue data_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        const char *dhex_in = ValCStr(data_v);
        const char *shex_in = ValCStr(seal_v);
        size_t dhl = strlen(dhex_in), shl = strlen(shex_in);
        uint8_t *d = (dhl > 0 && dhl % 2 == 0) ? (uint8_t *)malloc(dhl / 2) : NULL;
        uint8_t *s = (shl > 0 && shl % 2 == 0) ? (uint8_t *)malloc(shl / 2) : NULL;
        ProvenanceReport rep = {0};
        if (d && s && HexDecodeC(dhex_in, d) && HexDecodeC(shex_in, s)) {
            AksProvenanceVerify(d, dhl / 2, s, shl / 2, &rep);
        }
        free(d); free(s);
        ValFree(&data_v); ValFree(&seal_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.verified);
        ra->items[1] = ValInt((int64_t)rep.unredacted_chunks);
        ra->items[2] = ValInt((int64_t)rep.redacted_chunks);
        ra->items[3] = ValStr(rep.media_kind);
        ra->items[4] = ValStr(rep.root_hex);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "MirSafetyVerify") == 0 && argc >= 1) {
        AKSValue src_v = (*stacktopptr)[-argc];
        const char *cpath = (argc >= 2) ? ValCStr((*stacktopptr)[-1]) : "";
        uint8_t *cbuf = NULL; size_t clen = 0;
        if (cpath && cpath[0]) {
            FILE *f = fopen(cpath, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long sz = ftell(f);
                fseek(f, 0, SEEK_SET);
                if (sz > 0) {
                    cbuf = (uint8_t *)malloc((size_t)sz);
                    if (cbuf) clen = fread(cbuf, 1, (size_t)sz, f);
                }
                fclose(f);
            }
        }
        int perr = 0;
        Node *prog = Parse(ValCStr(src_v), &perr);
        MIRModule *mir = (!perr && prog) ? MIRLowerProgram(prog, NULL) : NULL;
        AksMirSafetyReport rep = {0};
        if (mir) {
            AksMirVerifySafetyGate(mir, cbuf, clen, &rep);
            MIRFreeModule(mir);
        } else {
            snprintf(rep.first_reason, sizeof(rep.first_reason), "parse or MIR lowering error");
        }
        if (prog) NodeFree(prog);
        free(cbuf);
        FrontierPopN(stacktopptr, argc);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.safe);
        ra->items[1] = ValInt(rep.violations);
        ra->items[2] = ValInt(rep.assumptions_verified);
        ra->items[3] = ValBool(rep.pcc_verified);
        ra->items[4] = ValStr(rep.first_reason);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "CapDrop") == 0 && argc >= 1) {
        AKSValue m_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        uint32_t drop = (uint32_t)ValToInt(m_v);
        ValFree(&m_v);
        if (task) {
            if (!task->cap_enforced) {
                task->cap_mask = AKS_CAP_ALL;
                task->cap_enforced = 1;
            }
            task->cap_mask &= ~drop;
        }
        *(*stacktopptr)++ = ValInt(task ? (int64_t)task->cap_mask : 0);
        return 1;
    }

    if (strcmp(name, "CapGetMask") == 0 && argc >= 0) {
        FrontierPopN(stacktopptr, argc);
        uint32_t mask = (task && task->cap_enforced) ? task->cap_mask : AKS_CAP_ALL;
        *(*stacktopptr)++ = ValInt((int64_t)mask);
        return 1;
    }

    if (strcmp(name, "CapHas") == 0 && argc >= 1) {
        AKSValue b_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        uint32_t bit = (uint32_t)ValToInt(b_v);
        ValFree(&b_v);
        uint32_t mask = (task && task->cap_enforced) ? task->cap_mask : AKS_CAP_ALL;
        *(*stacktopptr)++ = ValBool((mask & bit) == bit);
        return 1;
    }

    if (strcmp(name, "CapMintLease") == 0 && argc >= 2) {
        AKSValue ttl_v = (*stacktopptr)[-1];
        AKSValue mask_v = (*stacktopptr)[-2];
        *stacktopptr -= 2;
        uint8_t *lbuf = NULL; size_t llen = 0;
        int ok = AksCapMintLease((uint32_t)ValToInt(mask_v), ValToInt(ttl_v), &lbuf, &llen);
        char hex[128] = {0};
        if (ok && lbuf && llen == 56) HexEncodeC(lbuf, llen, hex);
        if (lbuf) { AksCryptoSecureZero(lbuf, llen); free(lbuf); }
        ValFree(&mask_v); ValFree(&ttl_v);
        *(*stacktopptr)++ = ValStr(ok ? hex : "");
        return 1;
    }

    if (strcmp(name, "CapVerifyLease") == 0 && argc >= 1) {
        AKSValue l_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        const char *lhex = ValCStr(l_v);
        uint8_t lbuf[56]; uint32_t mask = 0;
        int ok = (strlen(lhex) == 112 && HexDecodeC(lhex, lbuf) && AksCapVerifyLease(lbuf, 56, &mask));
        ValFree(&l_v);
        AKSValue res = ValArr(2);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValInt((int64_t)mask);
        ra->count = 2;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "CapEvalIsolated") == 0 && argc >= 3) {
        AKSValue req_v = (*stacktopptr)[-1];
        AKSValue mask_v = (*stacktopptr)[-2];
        AKSValue src_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        AksSandboxedEvalReport rep = {0};
        int ok = AksEvalSandboxedSource(ValCStr(src_v), (uint32_t)ValToInt(mask_v),
                                        ValToBool(req_v), &rep);
        ValFree(&src_v); ValFree(&mask_v); ValFree(&req_v);
        AKSValue res = ValArr(5);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(ok);
        ra->items[1] = ValBool(rep.blocked_by_cap);
        ra->items[2] = ValBool(rep.rejected_by_proof);
        ra->items[3] = ValInt(rep.result_i64);
        ra->items[4] = ValStr(rep.error_msg);
        ra->count = 5;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "MeshNodeStart") == 0 && argc >= 1) {
        AKSValue maxr_v = (*stacktopptr)[-1];
        *stacktopptr -= 1;
        int maxr = (int)ValToInt(maxr_v);
        ValFree(&maxr_v);
        uint16_t tcp_p = 0, udp_p = 0;
        int w_ok = AksWorkerStartThread("127.0.0.1", 0, maxr > 0 ? maxr : 1, &tcp_p);
        int u_ok = (w_ok && tcp_p > 0) ? AksMeshBeaconStart("127.0.0.1", 0, tcp_p, &udp_p) : 0;
        if (!u_ok && w_ok) { AksWorkerJoinThread(); tcp_p = 0; }
        AKSValue res = ValArr(2);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValInt(u_ok ? tcp_p : 0);
        ra->items[1] = ValInt(u_ok ? udp_p : 0);
        ra->count = 2;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "MeshDiscoverPeers") == 0 && argc >= 3) {
        AKSValue to_v = (*stacktopptr)[-1];
        AKSValue uport_v = (*stacktopptr)[-2];
        AKSValue host_v = (*stacktopptr)[-3];
        *stacktopptr -= 3;
        AksSwarmPeerInfo peers[8];
        int cnt = AksMeshDiscoverPeers(ValCStr(host_v), (uint16_t)ValToInt(uport_v),
                                       (int)ValToInt(to_v), peers, 8);
        ValFree(&host_v); ValFree(&uport_v); ValFree(&to_v);
        AKSValue res = ValArr(cnt > 0 ? cnt : 1);
        AKSArray *ra = ValToArr(res);
        for (int i = 0; i < cnt; i++) {
            AKSValue row = ValArr(4);
            AKSArray *r = ValToArr(row);
            r->items[0] = ValStr(peers[i].ip);
            r->items[1] = ValInt(peers[i].tcp_port);
            r->items[2] = ValInt(peers[i].cpu_cores);
            r->items[3] = ValFloat(peers[i].rtt_ms);
            r->count = 4;
            ra->items[i] = row;
        }
        ra->count = cnt;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "MeshAutoOffload") == 0 && argc >= 5) {
        AKSValue arg_v = (*stacktopptr)[-1];
        AKSValue fn_v = (*stacktopptr)[-2];
        AKSValue src_v = (*stacktopptr)[-3];
        AKSValue uport_v = (*stacktopptr)[-4];
        AKSValue host_v = (*stacktopptr)[-5];
        *stacktopptr -= 5;
        AksRemoteOffloadReport rep = {0};
        AksMeshAutoOffload(ValCStr(host_v), (uint16_t)ValToInt(uport_v), 400,
                           ValCStr(src_v), ValCStr(fn_v), ValToInt(arg_v), &rep);
        ValFree(&host_v); ValFree(&uport_v); ValFree(&src_v); ValFree(&fn_v); ValFree(&arg_v);
        AKSValue res = ValArr(6);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.executed_remotely);
        ra->items[1] = ValBool(rep.verified_receipt);
        ra->items[2] = ValInt(rep.result_i64);
        ra->items[3] = ValStr(rep.peer_ip);
        ra->items[4] = ValInt(rep.peer_port);
        ra->items[5] = ValStr(rep.receipt_hex);
        ra->count = 6;
        *(*stacktopptr)++ = res;
        return 1;
    }

    if (strcmp(name, "MeshNodeStop") == 0 && argc >= 0) {
        FrontierPopN(stacktopptr, argc);
        AksMeshBeaconStop();
        AksWorkerJoinThread();
        *(*stacktopptr)++ = ValBool(1);
        return 1;
    }

    if (strcmp(name, "ClusterSemanticEval") == 0 && argc >= 6) {
        AKSValue comp_v = (*stacktopptr)[-1];
        AKSValue arg_v = (*stacktopptr)[-2];
        AKSValue fn_v = (*stacktopptr)[-3];
        AKSValue src_v = (*stacktopptr)[-4];
        AKSValue port_v = (*stacktopptr)[-5];
        AKSValue host_v = (*stacktopptr)[-6];
        *stacktopptr -= 6;
        AksClusterSemReport rep = {0};
        AksClusterSemanticEval(ValCStr(host_v), (uint16_t)ValToInt(port_v),
                               ValCStr(src_v), ValCStr(fn_v), ValToInt(arg_v),
                               ValToBool(comp_v), &rep);
        ValFree(&host_v); ValFree(&port_v); ValFree(&src_v);
        ValFree(&fn_v); ValFree(&arg_v); ValFree(&comp_v);
        AKSValue res = ValArr(4);
        AKSArray *ra = ValToArr(res);
        ra->items[0] = ValBool(rep.ok);
        ra->items[1] = ValBool(rep.cluster_cache_hit);
        ra->items[2] = ValInt(rep.result_i64);
        ra->items[3] = ValStr(rep.sem_hash_hex);
        ra->count = 4;
        *(*stacktopptr)++ = res;
        return 1;
    }

    return 0;
}
