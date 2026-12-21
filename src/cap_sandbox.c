// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "cap_sandbox.h"
#include "aks_plat.h"
#include "compiler.h"
#include "crypto_internal.h"
#include "mir_pcc_ct.h"
#include "mir_verify_opt.h"
#include "opcode.h"
#include "parser.h"
#include "prelude.h"
#include "vm.h"
#include "vm_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;
extern int gSandboxEnabled;

#ifndef _WIN32
#include <limits.h>
#include <unistd.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#endif
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static int64_t CapNowUnixMs(void) {
#ifdef _WIN32
  FILETIME ft;
  ULARGE_INTEGER uli;
  GetSystemTimeAsFileTime(&ft);
  uli.LowPart = ft.dwLowDateTime;
  uli.HighPart = ft.dwHighDateTime;
  const uint64_t epoch_diff = 116444736000000000ULL;
  if (uli.QuadPart <= epoch_diff)
    return 0;
  return (int64_t)((uli.QuadPart - epoch_diff) / 10000ULL);
#else
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
#endif
}

static uint8_t g_cap_lease_secret[32];
static volatile long g_cap_secret_init = 0;

static void EnsureLeaseSecret(void) {
  for (;;) {
#ifdef _WIN32
    long st = InterlockedCompareExchange(&g_cap_secret_init, 1, 0);
#else
    long st = __sync_val_compare_and_swap(&g_cap_secret_init, 0, 1);
#endif
    if (st == 0) {
      AksCryptoRandomBytes(g_cap_lease_secret, sizeof(g_cap_lease_secret));
#ifdef _WIN32
      InterlockedExchange(&g_cap_secret_init, 2);
#else
      __sync_synchronize();
      __sync_lock_test_and_set(&g_cap_secret_init, 2);
#endif
      return;
    }
    if (g_cap_secret_init == 2)
      return;
  }
}

static void RecordViolation(AksMirSafetyReport *rep, const MIRFunc *fn, int bb,
                            int inst, const char *msg) {
  rep->violations++;
  if (rep->violations == 1) {
    rep->bb_idx = bb;
    rep->inst_idx = inst;
    if (fn && fn->name)
      snprintf(rep->fn_name, sizeof(rep->fn_name), "%s", fn->name);
    snprintf(rep->first_reason, sizeof(rep->first_reason), "%s",
             msg ? msg : "MIR safety violation");
  }
}

static int IsIntTypeKind(MIRTypeKind k) {
  return k == MIR_TY_I1 || k == MIR_TY_I32 || k == MIR_TY_I64 ||
         k == MIR_TY_ANY || k == MIR_TY_VOID;
}

static int PropagateVregFactsForBlock(const MIRFunc *fn, int nv,
                                      uint8_t *is_const, int64_t *cval,
                                      uint8_t *is_nz, int *assumptions_out,
                                      AksMirSafetyReport *rep, int bb_idx) {
  const MIRBlock *bb = &fn->blocks[bb_idx];
  for (int i = 0; i < bb->inst_count; i++) {
    const MIRInst *in = &bb->insts[i];
    int d = in->dst;
    switch (in->op) {
    case MIR_CONST_INT:
    case MIR_CONST_BOOL:
      if (d >= 0 && d < nv) {
        is_const[d] = 1;
        cval[d] = in->ival;
        is_nz[d] = (in->ival != 0) ? 1 : 0;
      }
      break;
    case MIR_LOAD:
      if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) {
        if (is_nz[in->lhs])
          is_nz[d] = 1;
        if (is_const[in->lhs]) {
          is_const[d] = 1;
          cval[d] = cval[in->lhs];
        }
      }
      break;
    case MIR_STORE:
      if (in->lhs >= 0 && in->lhs < nv) {
        int r = in->rhs;
        is_nz[in->lhs] = (r >= 0 && r < nv) ? is_nz[r] : 0;
        is_const[in->lhs] = (r >= 0 && r < nv) ? is_const[r] : 0;
        cval[in->lhs] = (r >= 0 && r < nv) ? cval[r] : 0;
      }
      break;
    case MIR_CAST:
      if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv) {
        if (is_nz[in->lhs])
          is_nz[d] = 1;
        if (is_const[in->lhs]) {
          is_const[d] = 1;
          cval[d] = cval[in->lhs];
        }
      }
      break;
    case MIR_ADD:
    case MIR_SUB:
    case MIR_MUL:
      if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv &&
          is_const[in->lhs] && in->rhs >= 0 && in->rhs < nv &&
          is_const[in->rhs]) {
        is_const[d] = 1;
        if (in->op == MIR_ADD)
          cval[d] = cval[in->lhs] + cval[in->rhs];
        else if (in->op == MIR_SUB)
          cval[d] = cval[in->lhs] - cval[in->rhs];
        else
          cval[d] = cval[in->lhs] * cval[in->rhs];
        is_nz[d] = (cval[d] != 0) ? 1 : 0;
      } else if (d >= 0 && d < nv && in->op == MIR_MUL && in->lhs >= 0 &&
                 in->lhs < nv && is_nz[in->lhs] && in->rhs >= 0 &&
                 in->rhs < nv && is_nz[in->rhs]) {
        is_nz[d] = 1;
      }
      break;
    case MIR_ASSUME:
      if (in->lhs >= 0 && in->lhs < nv) {
        (*assumptions_out)++;
      }
      break;
    case MIR_DIV:
    case MIR_MOD: {
      if (IsIntTypeKind(in->ty.kind)) {
        int r = in->rhs;
        if (r < 0 || r >= nv) {
          RecordViolation(rep, fn, bb_idx, i, "invalid divisor vreg index");
        } else if (is_const[r] && cval[r] == 0) {
          RecordViolation(rep, fn, bb_idx, i,
                          "proven integer division/modulo by zero");
        } else if (!is_nz[r]) {
          RecordViolation(rep, fn, bb_idx, i,
                          "unproven integer divisor (missing non-zero guard or "
                          "requires proof)");
        } else if (d >= 0 && d < nv && in->lhs >= 0 && in->lhs < nv &&
                   is_const[in->lhs] && is_const[r] && cval[r] != 0) {
          if (!(cval[in->lhs] == INT64_MIN && cval[r] == -1)) {
            is_const[d] = 1;
            cval[d] = (in->op == MIR_DIV) ? (cval[in->lhs] / cval[r])
                                          : (cval[in->lhs] % cval[r]);
            is_nz[d] = (cval[d] != 0) ? 1 : 0;
          }
        }
      }
      break;
    }
    case MIR_SHL:
    case MIR_SHR: {
      int r = in->rhs;
      if (r >= 0 && r < nv && is_const[r]) {
        if (cval[r] < 0 || cval[r] >= 64) {
          RecordViolation(rep, fn, bb_idx, i,
                          "bit shift width outside safe [0, 63] range");
        }
      }
      break;
    }
    case MIR_BR:
      if (in->target_bb < 0 || in->target_bb >= fn->block_count) {
        RecordViolation(rep, fn, bb_idx, i,
                        "branch target basic block out of bounds");
      }
      break;
    case MIR_CONDBR:
      if (in->target_bb < 0 || in->target_bb >= fn->block_count ||
          in->else_bb < 0 || in->else_bb >= fn->block_count) {
        RecordViolation(rep, fn, bb_idx, i,
                        "conditional branch target basic block out of bounds");
      }
      break;
    default:
      break;
    }
  }
  return 1;
}

static void MarkNzWithSlot(int v, int nv, const int *load_slot,
                           const uint8_t *slot_mutable, uint8_t *is_nz) {
  if (v < 0 || v >= nv)
    return;
  is_nz[v] = 1;
  int s = load_slot ? load_slot[v] : -1;
  if (s >= 0 && s < nv && (!slot_mutable || !slot_mutable[s])) {
    is_nz[s] = 1;
  }
}

/* Looks at the terminating MIR_CONDBR in pred_bb and sees if taking edge ->
 * cur_bb strictly implies a vreg is non-zero (e.g. x > 0, x >= 1, x != 0 on
 * true edge; or x == 0 on false edge; or x < 0 on true edge). */
static void InferEdgeNonZeroFact(const MIRFunc *fn, int pred_bb, int cur_bb,
                                 const uint8_t *is_const, const int64_t *cval,
                                 const int *load_slot,
                                 const uint8_t *slot_mutable, uint8_t *is_nz,
                                 int nv) {
  if (pred_bb < 0 || pred_bb >= fn->block_count)
    return;
  const MIRBlock *pb = &fn->blocks[pred_bb];
  if (pb->inst_count <= 0)
    return;
  const MIRInst *term = &pb->insts[pb->inst_count - 1];
  if (term->op != MIR_CONDBR)
    return;
  int taken_true = (term->target_bb == cur_bb && term->else_bb != cur_bb);
  int taken_false = (term->else_bb == cur_bb && term->target_bb != cur_bb);
  if (!taken_true && !taken_false)
    return;

  int cond_v = term->cond;
  for (int j = pb->inst_count - 2; j >= 0; j--) {
    const MIRInst *ci = &pb->insts[j];
    if (ci->dst != cond_v)
      continue;
    int lhs = ci->lhs, rhs = ci->rhs;
    if (lhs < 0 || lhs >= nv || rhs < 0 || rhs >= nv)
      break;
    if (taken_true) {
      if (ci->op == MIR_NEQ && ((is_const[rhs] && cval[rhs] == 0) ||
                                (is_const[lhs] && cval[lhs] == 0))) {
        int nz_v = (is_const[rhs] && cval[rhs] == 0) ? lhs : rhs;
        MarkNzWithSlot(nz_v, nv, load_slot, slot_mutable, is_nz);
      } else if ((ci->op == MIR_GT || ci->op == MIR_GTE) && is_const[rhs]) {
        if ((ci->op == MIR_GT && cval[rhs] >= 0) ||
            (ci->op == MIR_GTE && cval[rhs] >= 1)) {
          MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
        }
      } else if ((ci->op == MIR_LT || ci->op == MIR_LTE) && is_const[rhs]) {
        if ((ci->op == MIR_LT && cval[rhs] <= 0) ||
            (ci->op == MIR_LTE && cval[rhs] <= -1)) {
          MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
        }
      }
    } else if (taken_false) {
      if (ci->op == MIR_EQ && ((is_const[rhs] && cval[rhs] == 0) ||
                               (is_const[lhs] && cval[lhs] == 0))) {
        int nz_v = (is_const[rhs] && cval[rhs] == 0) ? lhs : rhs;
        MarkNzWithSlot(nz_v, nv, load_slot, slot_mutable, is_nz);
      } else if ((ci->op == MIR_LT || ci->op == MIR_LTE) && is_const[rhs]) {
        if ((ci->op == MIR_LTE && cval[rhs] >= 0) ||
            (ci->op == MIR_LT && cval[rhs] >= 1)) {
          MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
        }
      }
    }
    break;
  }
}

/* Also recognize MIR_ASSUME condition comparison patterns (e.g. requires x >= 1
 * or x != 0) */
static void ScanAssumptionsInBlock(const MIRBlock *bb, int nv,
                                   const uint8_t *is_const, const int64_t *cval,
                                   const int *load_slot,
                                   const uint8_t *slot_mutable,
                                   uint8_t *is_nz) {
  for (int i = 0; i < bb->inst_count; i++) {
    if (bb->insts[i].op != MIR_ASSUME)
      continue;
    int cv = bb->insts[i].lhs;
    for (int j = i - 1; j >= 0; j--) {
      const MIRInst *ci = &bb->insts[j];
      if (ci->dst != cv)
        continue;
      int lhs = ci->lhs, rhs = ci->rhs;
      if (lhs < 0 || lhs >= nv || rhs < 0 || rhs >= nv)
        break;
      if (ci->op == MIR_NEQ && is_const[rhs] && cval[rhs] == 0)
        MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
      else if (ci->op == MIR_GT && is_const[rhs] && cval[rhs] >= 0)
        MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
      else if (ci->op == MIR_GTE && is_const[rhs] && cval[rhs] >= 1)
        MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
      else if (ci->op == MIR_LT && is_const[rhs] && cval[rhs] <= 0)
        MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
      else if (ci->op == MIR_LTE && is_const[rhs] && cval[rhs] <= -1)
        MarkNzWithSlot(lhs, nv, load_slot, slot_mutable, is_nz);
      break;
    }
  }
}

int AksMirVerifySafetyGate(MIRModule *m, const uint8_t *optional_pcc,
                           size_t optional_pcc_len,
                           AksMirSafetyReport *report_out) {
  AksMirSafetyReport rep;
  memset(&rep, 0, sizeof(rep));
  rep.bb_idx = -1;
  rep.inst_idx = -1;
  if (!m || m->func_count <= 0) {
    snprintf(rep.first_reason, sizeof(rep.first_reason),
             "null or empty MIR module");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  if (!MIRVerify(m, NULL)) {
    rep.violations++;
    snprintf(rep.first_reason, sizeof(rep.first_reason),
             "structural MIRVerify failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  if (optional_pcc && optional_pcc_len > 0) {
    AksPccReport pcc_rep = {0};
    if (!AksPccVerifyCertificate(m, optional_pcc, optional_pcc_len, &pcc_rep) ||
        !pcc_rep.verified) {
      rep.violations++;
      snprintf(rep.first_reason, sizeof(rep.first_reason),
               "Ed25519 AKSPCC01 certificate verification failed");
      if (report_out)
        *report_out = rep;
      return 0;
    }
    rep.pcc_verified = 1;
  }

  MIRPromoteMemToReg(m);
  MIRInsertPhis(m);
  MIRProofStats pstats = {0};
  MIRPropagateProofsAndElide(m, &pstats);
  rep.assumptions_verified = pstats.assumptions_consumed +
                             pstats.checks_elided + pstats.branches_folded;

  for (int f = 0; f < m->func_count; f++) {
    const MIRFunc *fn = &m->funcs[f];
    if (fn->unsupported_nodes > 0) {
      RecordViolation(&rep, fn, 0, 0,
                      "contains unsupported/unverified AST/MIR nodes");
      continue;
    }
    int nv = fn->next_vreg > 0 ? fn->next_vreg : 1;
    if (nv > 65536)
      nv = 65536;
    uint8_t *is_const = (uint8_t *)calloc((size_t)nv, 1);
    int64_t *cval = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
    uint8_t *is_nz = (uint8_t *)calloc((size_t)nv, 1);
    int *load_slot = (int *)malloc((size_t)nv * sizeof(int));
    uint8_t *slot_mutable = (uint8_t *)calloc((size_t)nv, 1);
    int *store_cnt = (int *)calloc((size_t)nv, sizeof(int));
    if (!is_const || !cval || !is_nz || !load_slot || !slot_mutable ||
        !store_cnt) {
      free(is_const);
      free(cval);
      free(is_nz);
      free(load_slot);
      free(slot_mutable);
      free(store_cnt);
      RecordViolation(&rep, fn, 0, 0, "out of memory during verification");
      break;
    }
    for (int v = 0; v < nv; v++)
      load_slot[v] = -1;

    /* Pass 1: collect constants, load->slot aliases, and slot mutability */
    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if ((in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) &&
            in->dst >= 0 && in->dst < nv) {
          is_const[in->dst] = 1;
          cval[in->dst] = in->ival;
          is_nz[in->dst] = (in->ival != 0) ? 1 : 0;
        } else if (in->op == MIR_LOAD && in->dst >= 0 && in->dst < nv &&
                   in->lhs >= 0 && in->lhs < nv) {
          load_slot[in->dst] = in->lhs;
        } else if (in->op == MIR_STORE && in->lhs >= 0 && in->lhs < nv) {
          store_cnt[in->lhs]++;
          if (store_cnt[in->lhs] > 1 || b > 0)
            slot_mutable[in->lhs] = 1;
          if (in->rhs >= 0 && in->rhs < nv && load_slot[in->rhs] < 0)
            load_slot[in->rhs] = in->lhs;
        } else if (in->op == MIR_ADDR_OF && in->lhs >= 0 && in->lhs < nv) {
          slot_mutable[in->lhs] = 1;
        }
      }
    }
    /* Entry block assumptions hold across dominated body */
    if (fn->block_count > 0) {
      ScanAssumptionsInBlock(&fn->blocks[0], nv, is_const, cval, load_slot,
                             slot_mutable, is_nz);
    }

    /* Pass 2: verify block-by-block with temporary block/edge non-zero scoping
     */
    uint8_t *blk_nz = (uint8_t *)malloc((size_t)nv);
    uint8_t *blk_kc = (uint8_t *)malloc((size_t)nv);
    int64_t *blk_cv = (int64_t *)malloc((size_t)nv * sizeof(int64_t));
    if (blk_nz && blk_kc && blk_cv) {
      for (int b = 0; b < fn->block_count; b++) {
        memcpy(blk_nz, is_nz, (size_t)nv);
        memcpy(blk_kc, is_const, (size_t)nv);
        memcpy(blk_cv, cval, (size_t)nv * sizeof(int64_t));
        const MIRBlock *bb = &fn->blocks[b];
        /* Find unique CFG predecessor directly from branch instructions */
        int uniq_pred = -1, pred_cnt = 0;
        for (int pb = 0; pb < fn->block_count; pb++) {
          const MIRBlock *pblk = &fn->blocks[pb];
          if (pblk->inst_count <= 0)
            continue;
          const MIRInst *pt = &pblk->insts[pblk->inst_count - 1];
          if (pt->op == MIR_BR && pt->target_bb == b) {
            uniq_pred = pb;
            pred_cnt++;
          } else if (pt->op == MIR_CONDBR &&
                     (pt->target_bb == b || pt->else_bb == b)) {
            uniq_pred = pb;
            pred_cnt++;
          }
        }
        if (pred_cnt == 1 && uniq_pred >= 0) {
          InferEdgeNonZeroFact(fn, uniq_pred, b, blk_kc, blk_cv, load_slot,
                               slot_mutable, blk_nz, nv);
        }
        ScanAssumptionsInBlock(bb, nv, blk_kc, blk_cv, load_slot, slot_mutable,
                               blk_nz);
        PropagateVregFactsForBlock(fn, nv, blk_kc, blk_cv, blk_nz,
                                   &rep.assumptions_verified, &rep, b);
      }
    }
    free(blk_nz);
    free(blk_kc);
    free(blk_cv);
    free(is_const);
    free(cval);
    free(is_nz);
    free(load_slot);
    free(slot_mutable);
    free(store_cnt);
  }

  rep.safe = (rep.violations == 0) ? 1 : 0;
  if (report_out)
    *report_out = rep;
  return rep.safe;
}

static int HasPrefix(const char *s, const char *p) {
  return s && p && strncmp(s, p, strlen(p)) == 0;
}

static int HasSubstr(const char *s, const char *sub) {
  return s && sub && strstr(s, sub) != NULL;
}

uint32_t AksCapRequiredForStdlib(const char *name) {
  if (!name || !name[0])
    return AKS_CAP_EMPTY;

  /* Lowercase core stdlib OS/Process/Env aliases */
  if (strcmp(name, "readfile") == 0) return AKS_CAP_FS_READ;
  if (strcmp(name, "writefile") == 0) return AKS_CAP_FS_WRITE;
  if (strcmp(name, "exec") == 0 || strcmp(name, "system") == 0) return AKS_CAP_PROCESS;
  if (strcmp(name, "getenv") == 0 || strcmp(name, "setenv") == 0) return AKS_CAP_ENV;
  if (strcmp(name, "FFICall") == 0 || strcmp(name, "FFIFree") == 0) return AKS_CAP_FFI;

  /* Net */
  if (HasPrefix(name, "Socket") || HasPrefix(name, "Tcp") ||
      HasPrefix(name, "Udp") || HasPrefix(name, "Tls") ||
      HasPrefix(name, "Http") || HasPrefix(name, "WinHttp") ||
      strcmp(name, "SecretAuthFetch") == 0 ||
      HasPrefix(name, "Dns") || HasPrefix(name, "RawDns") ||
      HasPrefix(name, "Ntp") || HasPrefix(name, "Network") ||
      HasPrefix(name, "NamedPipe") || strcmp(name, "IcmpPingEchoC") == 0 ||
      strcmp(name, "SmtpSendC") == 0 || strcmp(name, "Socks5ConnectC") == 0 ||
      strcmp(name, "NetBannerScan") == 0 ||
      HasPrefix(name, "RemoteOffload") || HasPrefix(name, "Mesh") ||
      HasPrefix(name, "WorkerLoopback") || HasPrefix(name, "ClusterSemantic") ||
      HasPrefix(name, "TeleportRun")) {
    return AKS_CAP_NET;
  }

  /* Process */
  if (HasPrefix(name, "Process") || HasPrefix(name, "JobObject") ||
      HasPrefix(name, "Subprocess") || strcmp(name, "Exec") == 0 ||
      strcmp(name, "Execute") == 0 || strcmp(name, "shell") == 0 ||
      strcmp(name, "ShellExec") == 0 || strcmp(name, "KillProcess") == 0 ||
      strcmp(name, "OsSignalGenerateInterrupt") == 0 ||
      HasPrefix(name, "ChildProcess")) {
    return AKS_CAP_PROCESS;
  }

  /* Env */
  if (strcmp(name, "GetEnv") == 0 || strcmp(name, "SetEnv") == 0 ||
      strcmp(name, "EnvGet") == 0 || strcmp(name, "EnvSet") == 0 ||
      strcmp(name, "EnvCwd") == 0 || strcmp(name, "EnvSetCwd") == 0 ||
      strcmp(name, "CurrentWorkingDirectory") == 0 ||
      strcmp(name, "ClipboardGet") == 0 || strcmp(name, "ClipboardSet") == 0 ||
      strcmp(name, "EtwEmitC") == 0 || strcmp(name, "PdhQueryC") == 0 ||
      strcmp(name, "OsWindowEnumC") == 0 ||
      HasPrefix(name, "OsClipboard") || HasPrefix(name, "SystemIdentity") ||
      HasPrefix(name, "RegistryGet") || HasPrefix(name, "Environment")) {
    return AKS_CAP_ENV;
  }

  /* FFI / Raw Memory, Dynamic Loading, Host Introspection & IPC */
  if (strcmp(name, "CImportParseHeaderC") == 0) {
    return AKS_CAP_FFI | AKS_CAP_FS_READ;
  }
  if (strcmp(name, "ZipArchiveExtractC") == 0 ||
      strcmp(name, "ZipArchiveCreateC") == 0 ||
      strcmp(name, "AssertSnapshot") == 0) {
    return AKS_CAP_FS_READ | AKS_CAP_FS_WRITE;
  }
  if (strcmp(name, "ZipArchiveListC") == 0 ||
      strcmp(name, "TarExtractListC") == 0 ||
      strcmp(name, "PccVerifyFile") == 0 ||
      strcmp(name, "MirSafetyVerify") == 0) {
    return AKS_CAP_FS_READ;
  }
  if (strcmp(name, "PccCertify") == 0 ||
      strcmp(name, "GdiBitmapSaveC") == 0 ||
      strcmp(name, "FileMemoryCommitFlush") == 0) {
    return AKS_CAP_FS_WRITE;
  }
  if (strcmp(name, "GpuDispatch") == 0) {
    return AKS_CAP_FS_WRITE | AKS_CAP_FFI;
  }
  if (HasPrefix(name, "FFI") || HasPrefix(name, "NativeCall") ||
      HasPrefix(name, "NativeLibrary") || strcmp(name, "COMCall") == 0 ||
      HasPrefix(name, "CImport") || HasPrefix(name, "InPort") ||
      HasPrefix(name, "OutPort") || HasPrefix(name, "Mmio") ||
      HasPrefix(name, "Volatile") || HasPrefix(name, "Freestanding") ||
      HasPrefix(name, "MMap") || HasPrefix(name, "Shm") ||
      HasPrefix(name, "IpcQueue") || HasPrefix(name, "SharedRingBuffer") ||
      HasPrefix(name, "SharedSpinlock") || HasPrefix(name, "OsNamedEvent") ||
      HasPrefix(name, "OsSharedMemoryMutex") ||
      strcmp(name, "MemoryProtectSet") == 0 ||
      strcmp(name, "VirtualMemoryLockLock") == 0 ||
      strcmp(name, "OsVirtualProtectC") == 0 || strcmp(name, "OsVirtualQueryC") == 0 ||
      strcmp(name, "OsHeapWalkC") == 0 || strcmp(name, "OsModuleEnumC") == 0 ||
      strcmp(name, "OsProcessSnapshotC") == 0 || strcmp(name, "OsTokenPrivilegesC") == 0 ||
      strcmp(name, "PdbSymbolResolveC") == 0 || strcmp(name, "StackUnwinderC") == 0 ||
      HasPrefix(name, "Cpu")) {
    return AKS_CAP_FFI;
  }

  /* Filesystem Write vs Read */
  if (HasPrefix(name, "WriteFile") || HasPrefix(name, "SparseFile") ||
      HasPrefix(name, "OsSymlinkCreate") || HasPrefix(name, "OsHardLink") ||
      HasPrefix(name, "HardLinkCreate") || HasPrefix(name, "SymLinkCreate") ||
      HasPrefix(name, "FileLock") || strcmp(name, "PcapWrite") == 0 ||
      strcmp(name, "RemoveFile") == 0 || strcmp(name, "MakeDirectory") == 0 ||
      strcmp(name, "FileWrite") == 0 || strcmp(name, "FileWriteLine") == 0 ||
      strcmp(name, "FileIoRingSubmitCopy") == 0 || strcmp(name, "DirectIoOpen") == 0 ||
      strcmp(name, "DirectIoWrite") == 0 || strcmp(name, "NtfsAdsWriteC") == 0 ||
      strcmp(name, "SerialWrite") == 0 || strcmp(name, "RegistrySetDword") == 0 ||
      strcmp(name, "RegistrySetString") == 0 || strcmp(name, "RegistryDeleteValue") == 0) {
    return AKS_CAP_FS_WRITE;
  }
  if (strcmp(name, "ReadFile") == 0 || HasPrefix(name, "ReadFile") ||
      strcmp(name, "ReadBytes") == 0 || strcmp(name, "X509ParseFile") == 0 ||
      strcmp(name, "BinInspectFile") == 0 || strcmp(name, "PcapRead") == 0 ||
      strcmp(name, "exists") == 0 || strcmp(name, "FileOpen") == 0 ||
      strcmp(name, "FileReadBytes") == 0 || strcmp(name, "FileReadLine") == 0 ||
      strcmp(name, "DirectIoRead") == 0 || strcmp(name, "NtfsAdsReadC") == 0 ||
      strcmp(name, "OsSymlinkReadC") == 0 || strcmp(name, "HardLinkGetCount") == 0 ||
      strcmp(name, "SymLinkIsSymLink") == 0 || strcmp(name, "SymLinkResolve") == 0 ||
      strcmp(name, "BmpFileParseC") == 0 || strcmp(name, "WavFileParseC") == 0 ||
      HasPrefix(name, "DiskVolume")) {
    return AKS_CAP_FS_READ;
  }
  if (HasPrefix(name, "FileSystem") || HasPrefix(name, "Directory") ||
      HasPrefix(name, "FileWatcher")) {
    if (HasSubstr(name, "Write") || HasSubstr(name, "Create") ||
        HasSubstr(name, "Delete") || HasSubstr(name, "Remove") ||
        HasSubstr(name, "Append") || HasSubstr(name, "Copy") ||
        HasSubstr(name, "Move") || HasSubstr(name, "Rename") ||
        HasSubstr(name, "Mkdir") || HasSubstr(name, "MakeDir") || HasSubstr(name, "Touch")) {
      return AKS_CAP_FS_WRITE;
    }
    return AKS_CAP_FS_READ;
  }

  /* Policy-bound data capsule operations */
  if (HasPrefix(name, "Policy")) {
    return AKS_CAP_POLICY;
  }

  return AKS_CAP_EMPTY;
}

const char *AksCapMaskToString(uint32_t mask, char *buf, size_t buf_len) {
  if (!buf || buf_len == 0)
    return "";
  buf[0] = '\0';
  const struct {
    uint32_t bit;
    const char *name;
  } tbl[] = {{AKS_CAP_FS_READ, "FS_READ"}, {AKS_CAP_FS_WRITE, "FS_WRITE"},
             {AKS_CAP_NET, "NET"},         {AKS_CAP_ENV, "ENV"},
             {AKS_CAP_PROCESS, "PROCESS"}, {AKS_CAP_FFI, "FFI"},
             {AKS_CAP_POLICY, "POLICY"}};
  int first = 1;
  for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++) {
    if (mask & tbl[i].bit) {
      if (!first)
        strncat(buf, "|", buf_len - strlen(buf) - 1);
      strncat(buf, tbl[i].name, buf_len - strlen(buf) - 1);
      first = 0;
    }
  }
  if (first)
    snprintf(buf, buf_len, "NONE");
  return buf;
}

int AksCapCheckAndReport(void *task_ptr, const char *name) {
  VMTask *task = (VMTask *)task_ptr;
  if (!task || !name)
    return 1;
  uint32_t req = AksCapRequiredForStdlib(name);
  if (req == AKS_CAP_EMPTY)
    return 1;
  if (!task->cap_enforced) {
    if (gSandboxEnabled &&
        (req & (AKS_CAP_FFI | AKS_CAP_PROCESS | AKS_CAP_ENV))) {
      snprintf(task->stdlib_error_message, sizeof(task->stdlib_error_message),
               "Security error: '%.128s' is disabled in sandbox mode", name);
      snprintf(task->last_cap_denied, sizeof(task->last_cap_denied),
               "Sandbox denied: '%.64s'", name);
      task->cap_denied_count++;
      task->haserror = 1;
      return 0;
    }
    return 1;
  }
  if ((task->cap_mask & req) == req)
    return 1;

  char req_str[64];
  AksCapMaskToString(req, req_str, sizeof(req_str));
  snprintf(task->stdlib_error_message, sizeof(task->stdlib_error_message),
           "Capability denied: '%.128s' requires %.63s", name, req_str);
  snprintf(task->last_cap_denied, sizeof(task->last_cap_denied),
           "Capability denied: '%.48s' requires %.48s", name, req_str);
  task->cap_denied_count++;
  task->haserror = 1;
  return 0;
}

typedef struct {
  int is_cidr;
  uint32_t ip4_net;
  uint32_t ip4_mask;
  int is_wildcard;
  char host[384];
  int any_port;
  int port_count;
  uint16_t port_min[16];
  uint16_t port_max[16];
} AksNetScopeRule;

typedef struct {
  int fs_read_unrestricted;
  int fs_write_unrestricted;
  int net_unrestricted;
  char **fs_read_rules;
  int fs_read_count;
  int fs_read_cap;
  char **fs_write_rules;
  int fs_write_count;
  int fs_write_cap;
  AksNetScopeRule *net_rules;
  int net_count;
  int net_cap;
  FILE *trace_fp;
  int trace_atexit_set;
  int roe_locked;
  char trace_path[512];
  char roe_raw[2048];
} AksCapScopeState;

static AksCapScopeState g_cap_scope = {0};

static void CapAppendRoeLine(const char *prefix, const char *val) {
  if (!prefix || !val || !*val) return;
  size_t cur = strlen(g_cap_scope.roe_raw);
  size_t plen = strlen(prefix);
  size_t vlen = strlen(val);
  if (cur + plen + vlen + 3 > sizeof(g_cap_scope.roe_raw)) return;
  char *dst = g_cap_scope.roe_raw + cur;
  memcpy(dst, prefix, plen);
  dst[plen] = '=';
  memcpy(dst + plen + 1, val, vlen);
  dst[plen + 1 + vlen] = '\n';
  dst[plen + 2 + vlen] = '\0';
}

void AksCapSetRoeLock(int locked) {
  g_cap_scope.roe_locked = locked ? 1 : 0;
}

int AksCapIsRoeLocked(void) {
  return g_cap_scope.roe_locked;
}

int AksCapBuildRoeString(char *out, size_t cap) {
  if (!out || cap == 0) return 0;
  out[0] = '\0';
  if (!g_cap_scope.roe_raw[0]) return 0;
  snprintf(out, cap, "%s", g_cap_scope.roe_raw);
  return 1;
}

static int CapParseIPv4(const char *s, uint32_t *out_ip) {
  if (!s || !*s || !out_ip) return 0;
  uint32_t acc = 0;
  const char *p = s;
  for (int oct = 0; oct < 4; oct++) {
    if (*p < '0' || *p > '9') return 0;
    unsigned v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
      v = v * 10u + (unsigned)(*p - '0');
      if (v > 255u) return 0;
      p++;
      digits++;
    }
    if (digits == 0) return 0;
    acc = (acc << 8) | v;
    if (oct < 3) {
      if (*p != '.') return 0;
      p++;
    }
  }
  if (*p != '\0') return 0;
  *out_ip = acc;
  return 1;
}

static void CapNormalizeSlashesLowerIfWin(char *s) {
  if (!s) return;
  for (char *p = s; *p; p++) {
    if (*p == '\\') *p = '/';
#ifdef _WIN32
    if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
#endif
  }
  size_t len = strlen(s);
  while (len > 1 && s[len - 1] == '/') {
    if (len == 3 && s[1] == ':' && s[2] == '/') break;
    s[--len] = '\0';
  }
}

static int CapCollapseLexPath(const char *in, char *out, size_t cap) {
  if (!in || !*in || !out || cap < 8) return 0;
  char abs_buf[4096];
  if (in[0] == '/' || (in[0] && in[1] == ':')) {
    snprintf(abs_buf, sizeof(abs_buf), "%s", in);
  } else {
    char cwd[2048] = {0};
#ifdef _WIN32
    if (GetCurrentDirectoryA((DWORD)sizeof(cwd), cwd) == 0) return 0;
#else
    if (!getcwd(cwd, sizeof(cwd))) return 0;
#endif
    snprintf(abs_buf, sizeof(abs_buf), "%.1024s/%.2048s", cwd, in);
  }
  CapNormalizeSlashesLowerIfWin(abs_buf);

  const char *segs[256];
  int seg_len[256];
  int sc = 0;
  char prefix[8] = {0};
  const char *p = abs_buf;
  if (p[0] && p[1] == ':') {
    prefix[0] = p[0];
    prefix[1] = ':';
    prefix[2] = '/';
    prefix[3] = '\0';
    p += 2;
    while (*p == '/') p++;
  } else if (p[0] == '/') {
    prefix[0] = '/';
    prefix[1] = '\0';
    while (*p == '/') p++;
  }
  while (*p) {
    while (*p == '/') p++;
    if (!*p) break;
    const char *start = p;
    while (*p && *p != '/') p++;
    int n = (int)(p - start);
    if (n == 1 && start[0] == '.') {
      continue;
    }
    if (n == 2 && start[0] == '.' && start[1] == '.') {
      if (sc > 0) sc--;
      continue;
    }
    if (sc >= 256) return 0;
    segs[sc] = start;
    seg_len[sc] = n;
    sc++;
  }
  size_t pos = 0;
  size_t plen = strlen(prefix);
  if (plen >= cap) return 0;
  memcpy(out, prefix, plen + 1);
  pos = plen;
  for (int i = 0; i < sc; i++) {
    if (pos > 0 && out[pos - 1] != '/') {
      if (pos + 1 >= cap) return 0;
      out[pos++] = '/';
    }
    if (pos + (size_t)seg_len[i] >= cap) return 0;
    memcpy(out + pos, segs[i], (size_t)seg_len[i]);
    pos += (size_t)seg_len[i];
  }
  out[pos] = '\0';
  CapNormalizeSlashesLowerIfWin(out);
  return 1;
}

static int CapResolveRealPrefix(const char *raw, char *out, size_t cap) {
  char norm[4096];
  if (!CapCollapseLexPath(raw, norm, sizeof(norm))) return 0;
#ifndef _WIN32
  char probe[4096];
  snprintf(probe, sizeof(probe), "%s", norm);
  for (;;) {
    char rp[PATH_MAX > 4096 ? PATH_MAX : 4096];
    if (realpath(probe, rp)) {
      size_t plen = strlen(probe);
      const char *rest = norm + plen;
      if (*rest == '/') {
        snprintf(out, cap, "%.2048s%.1024s", rp, rest);
      } else {
        snprintf(out, cap, "%s", rp);
      }
      CapNormalizeSlashesLowerIfWin(out);
      return 1;
    }
    char *slash = strrchr(probe, '/');
    if (!slash || slash == probe) break;
    *slash = '\0';
  }
#else
  char probe[4096];
  snprintf(probe, sizeof(probe), "%s", norm);
  for (;;) {
    HANDLE h = CreateFileA(probe, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h != INVALID_HANDLE_VALUE) {
      char fp[4096];
      DWORD fn = GetFinalPathNameByHandleA(h, fp, (DWORD)sizeof(fp), FILE_NAME_NORMALIZED);
      CloseHandle(h);
      if (fn > 0 && fn < sizeof(fp)) {
        const char *rp = (strncmp(fp, "\\\\?\\", 4) == 0) ? fp + 4 : fp;
        size_t plen = strlen(probe);
        const char *rest = norm + plen;
        if (*rest == '/') {
          snprintf(out, cap, "%.2048s%.1024s", rp, rest);
        } else {
          snprintf(out, cap, "%s", rp);
        }
        CapNormalizeSlashesLowerIfWin(out);
        return 1;
      }
    }
    char *slash = strrchr(probe, '/');
    if (!slash || slash == probe || (slash == probe + 2 && probe[1] == ':')) break;
    *slash = '\0';
  }
#endif
  snprintf(out, cap, "%s", norm);
  CapNormalizeSlashesLowerIfWin(out);
  return 1;
}

static int CapAppendStrRule(char ***arr, int *count, int *cap, const char *val) {
  if (!val || !*val) return 0;
  if (*count >= *cap) {
    int ncap = *cap == 0 ? 8 : (*cap) * 2;
    char **na = (char **)realloc(*arr, (size_t)ncap * sizeof(char *));
    if (!na) return 0;
    *arr = na;
    *cap = ncap;
  }
  size_t len = strlen(val) + 1;
  char *dup = (char *)malloc(len);
  if (!dup) return 0;
  memcpy(dup, val, len);
  (*arr)[(*count)++] = dup;
  return 1;
}

void AksCapCloseTraceFile(void) {
  if (g_cap_scope.trace_fp) {
    fflush(g_cap_scope.trace_fp);
    fclose(g_cap_scope.trace_fp);
    g_cap_scope.trace_fp = NULL;
  }
}

void AksCapResetRules(void) {
  for (int i = 0; i < g_cap_scope.fs_read_count; i++) free(g_cap_scope.fs_read_rules[i]);
  free(g_cap_scope.fs_read_rules);
  for (int i = 0; i < g_cap_scope.fs_write_count; i++) free(g_cap_scope.fs_write_rules[i]);
  free(g_cap_scope.fs_write_rules);
  free(g_cap_scope.net_rules);
  AksCapCloseTraceFile();
  int keep_atexit = g_cap_scope.trace_atexit_set;
  memset(&g_cap_scope, 0, sizeof(g_cap_scope));
  g_cap_scope.trace_atexit_set = keep_atexit;
}

int AksCapAddFsScope(uint32_t cap_bit, const char *path_prefix) {
  if (!path_prefix || !*path_prefix) {
    if (g_cap_scope.roe_locked) return 0;
    if (cap_bit == AKS_CAP_FS_READ) g_cap_scope.fs_read_unrestricted = 1;
    if (cap_bit == AKS_CAP_FS_WRITE) g_cap_scope.fs_write_unrestricted = 1;
    return 1;
  }
  char resolved[4096];
  if (!CapResolveRealPrefix(path_prefix, resolved, sizeof(resolved))) return 0;
  if (cap_bit == AKS_CAP_FS_READ) {
    CapAppendRoeLine("read", path_prefix);
    return CapAppendStrRule(&g_cap_scope.fs_read_rules, &g_cap_scope.fs_read_count,
                            &g_cap_scope.fs_read_cap, resolved);
  }
  if (cap_bit == AKS_CAP_FS_WRITE) {
    CapAppendRoeLine("write", path_prefix);
    return CapAppendStrRule(&g_cap_scope.fs_write_rules, &g_cap_scope.fs_write_count,
                            &g_cap_scope.fs_write_cap, resolved);
  }
  return 0;
}

static int CapParseDigitsRange(const char *s, const char *end, long lo, long hi, long *out) {
  if (!s || s >= end) return 0;
  long v = 0;
  for (const char *p = s; p < end; p++) {
    if (*p < '0' || *p > '9') return 0;
    v = v * 10 + (*p - '0');
    if (v > hi) return 0;
  }
  if (v < lo || v > hi) return 0;
  if (out) *out = v;
  return 1;
}

static int CapParsePorts(const char *pstr, AksNetScopeRule *r) {
  if (!pstr || !*pstr) return 0;
  if (strcmp(pstr, "*") == 0) {
    r->any_port = 1;
    return 1;
  }
  if (strlen(pstr) >= 256) return 0;
  char buf[256];
  snprintf(buf, sizeof(buf), "%s", pstr);
  char *tok = buf;
  while (tok && *tok) {
    char *comma = strchr(tok, ',');
    if (comma) *comma++ = '\0';
    if (r->port_count >= 16) return 0;
    char *dash = strchr(tok, '-');
    if (dash) {
      *dash++ = '\0';
      long a = 0, b = 0;
      if (!CapParseDigitsRange(tok, tok + strlen(tok), 1, 65535, &a) ||
          !CapParseDigitsRange(dash, dash + strlen(dash), a, 65535, &b)) return 0;
      r->port_min[r->port_count] = (uint16_t)a;
      r->port_max[r->port_count] = (uint16_t)b;
    } else {
      long a = 0;
      if (!CapParseDigitsRange(tok, tok + strlen(tok), 1, 65535, &a)) return 0;
      r->port_min[r->port_count] = (uint16_t)a;
      r->port_max[r->port_count] = (uint16_t)a;
    }
    r->port_count++;
    tok = comma;
  }
  return r->port_count > 0;
}

int AksCapAddNetScope(const char *spec) {
  if (!spec || !*spec || strcmp(spec, "*") == 0) {
    if (g_cap_scope.roe_locked) return 0;
    g_cap_scope.net_unrestricted = 1;
    return 1;
  }
  size_t slen = strlen(spec);
  char *buf = (char *)malloc(slen + 1);
  if (!buf) return 0;
  memcpy(buf, spec, slen + 1);
  AksNetScopeRule *pending = NULL;
  int pcount = 0, pcap = 0;
  int ok = 1;
  char *tok = buf;
  while (ok && tok && *tok) {
    char *semi = strchr(tok, ';');
    if (semi) *semi++ = '\0';
    while (*tok == ' ' || *tok == '\t') tok++;
    if (!*tok) { tok = semi; continue; }

    AksNetScopeRule r;
    memset(&r, 0, sizeof(r));
    r.any_port = 1;

    char hostpart[384];
    const char *portpart = NULL;
    if (tok[0] == '[') {
      char *rb = strchr(tok + 1, ']');
      if (!rb) { ok = 0; break; }
      size_t hl = (size_t)(rb - (tok + 1));
      if (hl == 0 || hl >= sizeof(hostpart)) { ok = 0; break; }
      memcpy(hostpart, tok + 1, hl);
      hostpart[hl] = '\0';
      if (rb[1] == ':') portpart = rb + 2;
      else if (rb[1] != '\0') { ok = 0; break; }
    } else {
      char *colon = strchr(tok, ':');
      if (colon) {
        *colon++ = '\0';
        portpart = colon;
      }
      if (strlen(tok) == 0 || strlen(tok) >= sizeof(hostpart)) { ok = 0; break; }
      snprintf(hostpart, sizeof(hostpart), "%s", tok);
    }
    if (portpart) {
      r.any_port = 0;
      if (!CapParsePorts(portpart, &r)) { ok = 0; break; }
    }
    char *slash = strchr(hostpart, '/');
    if (slash) {
      *slash++ = '\0';
      long prefix = -1;
      uint32_t ip4 = 0;
      if (!CapParseDigitsRange(slash, slash + strlen(slash), 0, 32, &prefix) ||
          !CapParseIPv4(hostpart, &ip4)) { ok = 0; break; }
      r.is_cidr = 1;
      r.ip4_mask = (prefix == 0) ? 0u : (0xFFFFFFFFu << (32 - prefix));
      r.ip4_net = ip4 & r.ip4_mask;
      snprintf(r.host, sizeof(r.host), "%s", hostpart);
    } else if (strncmp(hostpart, "*.", 2) == 0 && hostpart[2] != '\0') {
      r.is_wildcard = 1;
      snprintf(r.host, sizeof(r.host), "%.380s", hostpart + 1);
    } else {
      snprintf(r.host, sizeof(r.host), "%s", hostpart);
    }
    if (pcount >= pcap) {
      int nc = pcap == 0 ? 8 : pcap * 2;
      AksNetScopeRule *np = (AksNetScopeRule *)realloc(pending, (size_t)nc * sizeof(AksNetScopeRule));
      if (!np) { ok = 0; break; }
      pending = np; pcap = nc;
    }
    pending[pcount++] = r;
    tok = semi;
  }
  free(buf);
  if (!ok) { free(pending); return 0; }
  for (int i = 0; i < pcount; i++) {
    if (g_cap_scope.net_count >= g_cap_scope.net_cap) {
      int ncap = g_cap_scope.net_cap == 0 ? 8 : g_cap_scope.net_cap * 2;
      AksNetScopeRule *nr = (AksNetScopeRule *)realloc(
          g_cap_scope.net_rules, (size_t)ncap * sizeof(AksNetScopeRule));
      if (!nr) { free(pending); return 0; }
      g_cap_scope.net_rules = nr;
      g_cap_scope.net_cap = ncap;
    }
    g_cap_scope.net_rules[g_cap_scope.net_count++] = pending[i];
  }
  free(pending);
  CapAppendRoeLine("net", spec);
  return 1;
}

int AksCapSetTraceFile(const char *path) {
  AksCapCloseTraceFile();
  if (!path || !*path) return 0;
  FILE *f = fopen(path, "wb");
  if (!f) return 0;
  g_cap_scope.trace_fp = f;
  snprintf(g_cap_scope.trace_path, sizeof(g_cap_scope.trace_path), "%s", path);
  CapAppendRoeLine("trace", path);
  if (!g_cap_scope.trace_atexit_set) {
    atexit(AksCapCloseTraceFile);
    g_cap_scope.trace_atexit_set = 1;
  }
  return 1;
}

int AksCapTraceEnabled(void) {
  return g_cap_scope.trace_fp != NULL;
}

const char *AksCapGetTracePath(void) {
  if (!g_cap_scope.trace_fp || !g_cap_scope.trace_path[0])
    return NULL;
  return g_cap_scope.trace_path;
}

static void CapJsonWriteEsc(FILE *f, const char *s) {
  fputc('"', f);
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      if (*p == '"' || *p == '\\') {
        fputc('\\', f);
        fputc(*p, f);
      } else if (*p == '\n') {
        fputs("\\n", f);
      } else if (*p == '\r') {
        fputs("\\r", f);
      } else if (*p == '\t') {
        fputs("\\t", f);
      } else if (*p < 0x20) {
        fprintf(f, "\\u%04x", (unsigned)*p);
      } else {
        fputc(*p, f);
      }
    }
  }
  fputc('"', f);
}

static void CapTraceEmit(VMTask *task, const char *fn_name, uint32_t req,
                         const char *decision, const char *target,
                         const char *reason) {
  if (!g_cap_scope.trace_fp) return;
  char req_str[64];
  AksCapMaskToString(req, req_str, sizeof(req_str));
  const char *caller_fn = (task && task->framecount > 0 && task->frames &&
                           task->frames[task->framecount - 1].fn)
                              ? task->frames[task->framecount - 1].fn->name
                              : "";
  FILE *f = g_cap_scope.trace_fp;
  fprintf(f, "{\"ts_ms\":%lld,\"fn\":", (long long)CapNowUnixMs());
  CapJsonWriteEsc(f, fn_name ? fn_name : "");
  fputs(",\"cap\":", f);
  CapJsonWriteEsc(f, req_str);
  fputs(",\"decision\":", f);
  CapJsonWriteEsc(f, decision);
  fputs(",\"target\":", f);
  CapJsonWriteEsc(f, target ? target : "");
  fputs(",\"frame_fn\":", f);
  CapJsonWriteEsc(f, caller_fn);
  fprintf(f, ",\"cap_mask\":\"0x%02x\",\"reason\":", task ? task->cap_mask : 0u);
  CapJsonWriteEsc(f, reason ? reason : "");
  fputs("}\n", f);
  fflush(f);
}

void AksCapTraceEvent(VMTask *task, const char *fn_name, const char *decision,
                      const char *target, const char *reason) {
  CapTraceEmit(task, fn_name, 0u, decision, target, reason);
}

static int CapEqCase(const char *a, const char *b);
static int CapStrEqCase(const char *a, const char *b) {
  return CapEqCase(a, b);
}

static int CapStrEndsCase(const char *s, const char *suf) {
  if (!s || !suf) return 0;
  size_t ls = strlen(s), lsf = strlen(suf);
  if (ls <= lsf) return 0;
  return CapStrEqCase(s + (ls - lsf), suf);
}

static int CapMatchFsScopeList(char *const *rules, int rcount, const char *target) {
  char rtarget[4096];
  if (!CapResolveRealPrefix(target, rtarget, sizeof(rtarget))) return 0;
  for (int i = 0; i < rcount; i++) {
    const char *rule = rules[i];
    size_t rlen = strlen(rule);
    if (strncmp(rtarget, rule, rlen) == 0) {
      if (rtarget[rlen] == '\0' || rtarget[rlen] == '/' ||
          (rlen > 0 && rule[rlen - 1] == '/')) {
        return 1;
      }
    }
  }
  return 0;
}

static int CapPrefixCase(const char *s, const char *pfx) {
  for (size_t i = 0; pfx[i]; i++) {
    char a = s[i], b = pfx[i];
    if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
    if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
    if (a != b) return 0;
  }
  return 1;
}

static int CapParseUrlHostPort(const char *url, char *host, size_t hcap, int *port_out) {
  if (host && hcap > 0) host[0] = '\0';
  if (port_out) *port_out = 0;
  if (!url || !*url || !host || hcap == 0) return 0;
  int def_port = 80;
  const char *p = url;
  if (CapPrefixCase(p, "https://")) {
    def_port = 443;
    p += 8;
  } else if (CapPrefixCase(p, "http://")) {
    def_port = 80;
    p += 7;
  } else if (CapPrefixCase(p, "wss://")) {
    def_port = 443;
    p += 6;
  } else if (CapPrefixCase(p, "ws://")) {
    def_port = 80;
    p += 5;
  }
  const char *end = p;
  while (*end && *end != '/' && *end != '?' && *end != '#') {
    unsigned char c = (unsigned char)*end;
    if (c <= 0x20 || c == '@' || c == '\\' || c == '%') return 0;
    end++;
  }
  int port = def_port;
  if (*p == '[') {
    const char *rb = memchr(p + 1, ']', (size_t)(end - (p + 1)));
    if (!rb) return 0;
    size_t hl = (size_t)(rb - (p + 1));
    if (hl == 0 || hl >= hcap) return 0;
    if (rb + 1 < end) {
      long pv = 0;
      if (rb[1] != ':' || !CapParseDigitsRange(rb + 2, end, 1, 65535, &pv)) return 0;
      port = (int)pv;
    }
    memcpy(host, p + 1, hl);
    host[hl] = '\0';
  } else {
    const char *col = memchr(p, ':', (size_t)(end - p));
    size_t hl = col ? (size_t)(col - p) : (size_t)(end - p);
    if (hl == 0 || hl >= hcap || p[hl - 1] == '.') return 0;
    if (col) {
      long pv = 0;
      if (!CapParseDigitsRange(col + 1, end, 1, 65535, &pv)) return 0;
      port = (int)pv;
    }
    memcpy(host, p, hl);
    host[hl] = '\0';
  }
  if (port_out) *port_out = port;
  return 1;
}

int AksCapParseUrlHostPort(const char *url, char *host, size_t hcap, int *port_out) {
  return CapParseUrlHostPort(url, host, hcap, port_out);
}

int AksCapExportNetAllowList(char *out, size_t cap, int *out_restricted) {
  if (out && cap > 0) out[0] = '\0';
  if (out_restricted) *out_restricted = 0;
  if (g_cap_scope.net_unrestricted || g_cap_scope.net_count <= 0) return 0;
  if (out_restricted) *out_restricted = 1;
  if (!out || cap < 2) return -1;
  size_t pos = 0;
  for (int i = 0; i < g_cap_scope.net_count; i++) {
    const AksNetScopeRule *r = &g_cap_scope.net_rules[i];
    if (i > 0) {
      if (pos + 1 >= cap) { out[0] = '\0'; return -1; }
      out[pos++] = ';';
    }
    int n = 0;
    if (r->is_cidr) {
      int bits = 0;
      uint32_t m = r->ip4_mask;
      while (m & 0x80000000u) { bits++; m <<= 1; }
      n = snprintf(out + pos, cap - pos, "%u.%u.%u.%u/%d",
                   (r->ip4_net >> 24) & 0xFFu, (r->ip4_net >> 16) & 0xFFu,
                   (r->ip4_net >> 8) & 0xFFu, r->ip4_net & 0xFFu, bits);
    } else if (strchr(r->host, ':') != NULL) {
      n = snprintf(out + pos, cap - pos, "[%s]", r->host);
    } else {
      n = snprintf(out + pos, cap - pos, "%s", r->host);
    }
    if (n <= 0 || (size_t)n >= cap - pos) { out[0] = '\0'; return -1; }
    pos += (size_t)n;
    if (!r->any_port && r->port_count > 0) {
      if (pos + 1 >= cap) { out[0] = '\0'; return -1; }
      out[pos++] = ':';
      for (int p = 0; p < r->port_count; p++) {
        if (p > 0) {
          if (pos + 1 >= cap) { out[0] = '\0'; return -1; }
          out[pos++] = ',';
        }
        int pn = (r->port_min[p] == r->port_max[p])
                     ? snprintf(out + pos, cap - pos, "%u", (unsigned)r->port_min[p])
                     : snprintf(out + pos, cap - pos, "%u-%u", (unsigned)r->port_min[p], (unsigned)r->port_max[p]);
        if (pn <= 0 || (size_t)pn >= cap - pos) { out[0] = '\0'; return -1; }
        pos += (size_t)pn;
      }
    }
  }
  out[pos] = '\0';
  return g_cap_scope.net_count;
}

static int CapMatchNetRule(const AksNetScopeRule *r, const char *host, int port) {
  int host_ok = 0;
  if (strcmp(r->host, "*") == 0) {
    host_ok = 1;
  } else if (r->is_cidr) {
    uint32_t ip4 = 0;
    if (CapParseIPv4(host, &ip4) && (ip4 & r->ip4_mask) == r->ip4_net) host_ok = 1;
  } else if (r->is_wildcard) {
    if (CapStrEndsCase(host, r->host) || CapStrEqCase(host, r->host + 1)) host_ok = 1;
  } else if (CapStrEqCase(host, r->host)) {
    host_ok = 1;
  }
  if (!host_ok) return 0;
  if (r->any_port) return 1;
  if (port <= 0) return 0;
  for (int i = 0; i < r->port_count; i++) {
    if (port >= (int)r->port_min[i] && port <= (int)r->port_max[i]) return 1;
  }
  return 0;
}

static void CapExtractTargetAndPort(const char *name, uint32_t req, int argc,
                                    const AKSValue *args, char *target, size_t tcap,
                                    int *port_out) {
  target[0] = '\0';
  if (port_out) *port_out = 0;
  if (!args || argc <= 0 || !name) return;

  if (req & (AKS_CAP_FS_READ | AKS_CAP_FS_WRITE)) {
    if (ValKind(args[0]) == VALSTR && ValToStrPtr(args[0])) {
      snprintf(target, tcap, "%s", ValToStrPtr(args[0])->data);
    }
    return;
  }
  if (req & AKS_CAP_NET) {
    if ((strcmp(name, "HttpFetch") == 0 || strcmp(name, "SecretAuthFetch") == 0) &&
        argc >= 2 && ValKind(args[1]) == VALSTR && ValToStrPtr(args[1])) {
      CapParseUrlHostPort(ValToStrPtr(args[1])->data, target, tcap, port_out);
    } else if ((strcmp(name, "WinHttpGetC") == 0 || strcmp(name, "WinHttpPostC") == 0) &&
               argc >= 1 && ValKind(args[0]) == VALSTR && ValToStrPtr(args[0])) {
      CapParseUrlHostPort(ValToStrPtr(args[0])->data, target, tcap, port_out);
    } else if (strcmp(name, "UdpSocketSendTo") == 0 && argc >= 3 &&
               ValKind(args[1]) == VALSTR && ValToStrPtr(args[1])) {
      snprintf(target, tcap, "%s", ValToStrPtr(args[1])->data);
      if (port_out && ValKind(args[2]) == VALINT) *port_out = (int)ValToInt(args[2]);
    } else if (strcmp(name, "UdpSendTo") == 0 && argc >= 4 &&
               ValKind(args[2]) == VALSTR && ValToStrPtr(args[2])) {
      snprintf(target, tcap, "%s", ValToStrPtr(args[2])->data);
      if (port_out && ValKind(args[3]) == VALINT) *port_out = (int)ValToInt(args[3]);
    } else if (strcmp(name, "TlsHandshake") == 0 && argc >= 2 &&
               ValKind(args[1]) == VALSTR && ValToStrPtr(args[1])) {
      snprintf(target, tcap, "%s", ValToStrPtr(args[1])->data);
    } else if ((strcmp(name, "SocketListen") == 0 || strcmp(name, "SocketListenSync") == 0 ||
                strcmp(name, "UdpSocketBind") == 0) && argc >= 1 &&
               ValKind(args[0]) == VALINT) {
      snprintf(target, tcap, "0.0.0.0");
      if (port_out) *port_out = (int)ValToInt(args[0]);
    } else if (strcmp(name, "NetBannerScan") == 0) {
      AKSValue h0 = (ValKind(args[0]) == VALARR && ValToArr(args[0]) && ValToArr(args[0])->count > 0)
                        ? ValToArr(args[0])->items[0] : args[0];
      if (ValKind(h0) == VALSTR && ValToStrPtr(h0)) {
        snprintf(target, tcap, "%s", ValToStrPtr(h0)->data);
      }
      if (port_out && argc >= 2) {
        AKSValue p0 = (ValKind(args[1]) == VALARR && ValToArr(args[1]) && ValToArr(args[1])->count > 0)
                          ? ValToArr(args[1])->items[0] : args[1];
        if (ValKind(p0) == VALINT) *port_out = (int)ValToInt(p0);
      }
    } else if (ValKind(args[0]) == VALSTR && ValToStrPtr(args[0])) {
      snprintf(target, tcap, "%s", ValToStrPtr(args[0])->data);
      if (port_out && argc >= 2 && ValKind(args[1]) == VALINT) {
        *port_out = (int)ValToInt(args[1]);
      }
    }
    return;
  }
  if ((req & (AKS_CAP_ENV | AKS_CAP_PROCESS)) && ValKind(args[0]) == VALSTR && ValToStrPtr(args[0])) {
    snprintf(target, tcap, "%s", ValToStrPtr(args[0])->data);
  }
}

int AksCapCheckCallAndAudit(void *task_ptr, const char *name,
                            int argc, const void *args_ptr) {
  VMTask *task = (VMTask *)task_ptr;
  if (!task || !name) return 1;
  uint32_t req = AksCapRequiredForStdlib(name);
  if (strcmp(name, "FileOpen") == 0 && argc >= 2 &&
      ValKind(((const AKSValue *)args_ptr)[1]) == VALSTR &&
      ValToStrPtr(((const AKSValue *)args_ptr)[1])) {
    const char *m = ValToStrPtr(((const AKSValue *)args_ptr)[1])->data;
    if (strchr(m, 'w') || strchr(m, 'a') || strchr(m, '+')) req = AKS_CAP_FS_WRITE;
  }
  if (req == AKS_CAP_EMPTY) return 1;

  char target[512] = {0};
  int port = 0;
  CapExtractTargetAndPort(name, req, argc, (const AKSValue *)args_ptr,
                          target, sizeof(target), &port);
  char audit_target[560];
  if (port > 0 && target[0]) {
    snprintf(audit_target, sizeof(audit_target), "%.480s:%d", target, port);
  } else {
    snprintf(audit_target, sizeof(audit_target), "%.511s", target);
  }

  if (!AksCapCheckAndReport(task_ptr, name)) {
    CapTraceEmit(task, name, req, "deny", audit_target, task->last_cap_denied);
    return 0;
  }

  if (task->cap_enforced) {
    if ((req & AKS_CAP_FS_READ) && !g_cap_scope.fs_read_unrestricted &&
        g_cap_scope.fs_read_count > 0) {
      if (!target[0] || !CapMatchFsScopeList(g_cap_scope.fs_read_rules,
                                             g_cap_scope.fs_read_count, target)) {
        snprintf(task->stdlib_error_message, sizeof(task->stdlib_error_message),
                 "Capability denied: read path '%.200s' is outside --allow-read scope",
                 target);
        snprintf(task->last_cap_denied, sizeof(task->last_cap_denied),
                 "Scope denied FS_READ: '%.80s'", target);
        task->cap_denied_count++;
        task->haserror = 1;
        CapTraceEmit(task, name, req, "deny", audit_target, task->last_cap_denied);
        return 0;
      }
    }
    if ((req & AKS_CAP_FS_WRITE) && !g_cap_scope.fs_write_unrestricted &&
        g_cap_scope.fs_write_count > 0) {
      int extra_dst_bad = 0;
      const char *dst2 = "";
      if ((strcmp(name, "FileSystemCopy") == 0 || strcmp(name, "FileSystemMove") == 0 ||
           strcmp(name, "FileSystemRename") == 0 || HasPrefix(name, "OsSymlinkCreate") ||
           HasPrefix(name, "SymLinkCreate") || HasPrefix(name, "OsHardLink") ||
           HasPrefix(name, "HardLinkCreate")) && argc >= 2 &&
          ValKind(((const AKSValue *)args_ptr)[1]) == VALSTR &&
          ValToStrPtr(((const AKSValue *)args_ptr)[1])) {
        dst2 = ValToStrPtr(((const AKSValue *)args_ptr)[1])->data;
        if (!CapMatchFsScopeList(g_cap_scope.fs_write_rules, g_cap_scope.fs_write_count, dst2)) {
          extra_dst_bad = 1;
        }
      }
      if (!target[0] || extra_dst_bad || !CapMatchFsScopeList(g_cap_scope.fs_write_rules,
                                             g_cap_scope.fs_write_count, target)) {
        snprintf(task->stdlib_error_message, sizeof(task->stdlib_error_message),
                 "Capability denied: write path '%.200s' is outside --allow-write scope",
                 target);
        snprintf(task->last_cap_denied, sizeof(task->last_cap_denied),
                 "Scope denied FS_WRITE: '%.80s'", target);
        task->cap_denied_count++;
        task->haserror = 1;
        CapTraceEmit(task, name, req, "deny", audit_target, task->last_cap_denied);
        return 0;
      }
    }
    if ((req & AKS_CAP_NET) && !g_cap_scope.net_unrestricted &&
        g_cap_scope.net_count > 0) {
      int matched = 0;
      if (target[0]) {
        for (int i = 0; i < g_cap_scope.net_count; i++) {
          if (CapMatchNetRule(&g_cap_scope.net_rules[i], target, port)) {
            matched = 1;
            break;
          }
        }
      } else if (strcmp(name, "TlsClose") == 0 || strcmp(name, "TlsSend") == 0 ||
                 strcmp(name, "TlsReceive") == 0 || strcmp(name, "SocketSend") == 0 ||
                 strcmp(name, "SocketSendSync") == 0 || strcmp(name, "SocketReceive") == 0 ||
                 strcmp(name, "SocketRecvSync") == 0 || strcmp(name, "SocketClose") == 0 ||
                 strcmp(name, "SocketAccept") == 0 || strcmp(name, "SocketAcceptSync") == 0 ||
                 strcmp(name, "UdpSocketNew") == 0 || strcmp(name, "UdpSocket") == 0 ||
                 strcmp(name, "UdpSocketClose") == 0) {
        matched = 1;
      }
      if (!matched) {
        snprintf(task->stdlib_error_message, sizeof(task->stdlib_error_message),
                 "Capability denied: network target '%.200s' is outside --allow-net scope",
                 audit_target);
        snprintf(task->last_cap_denied, sizeof(task->last_cap_denied),
                 "Scope denied NET: '%.80s'", audit_target);
        task->cap_denied_count++;
        task->haserror = 1;
        CapTraceEmit(task, name, req, "deny", audit_target, task->last_cap_denied);
        return 0;
      }
    }
  }

  if (AksCapTraceEnabled()) {
    CapTraceEmit(task, name, req, "allow", audit_target, "");
  }
  return 1;
}

/* Lease blob layout ("AKSCAP01", 56 bytes):
 * [0..7]   magic "AKSCAP01"
 * [8..11]  cap_mask (u32)
 * [12..19] expiry_unix_ms (i64)
 * [20..23] reserved/flags (u32)
 * [24..55] Blake2b MAC(g_cap_lease_secret[32] || bytes[0..23], 32)
 */
int AksCapMintLease(uint32_t cap_mask, int64_t ttl_ms, uint8_t **out_lease,
                    size_t *out_len) {
  if (!out_lease || !out_len)
    return 0;
  EnsureLeaseSecret();
  uint8_t *blob = (uint8_t *)calloc(1, 56);
  if (!blob)
    return 0;
  if (ttl_ms <= 0) return 0;
  int64_t exp_ms = CapNowUnixMs() + ttl_ms;
  uint32_t masked = cap_mask & AKS_CAP_ALL;
  uint32_t flags = 1u;
  memcpy(blob, "AKSCAP01", 8);
  memcpy(blob + 8, &masked, 4);
  memcpy(blob + 12, &exp_ms, 8);
  memcpy(blob + 20, &flags, 4);

  uint8_t mac_in[32 + 24];
  memcpy(mac_in, g_cap_lease_secret, 32);
  memcpy(mac_in + 32, blob, 24);
  Blake2b(mac_in, sizeof(mac_in), blob + 24, 32);
  AksCryptoSecureZero(mac_in, sizeof(mac_in));

  *out_lease = blob;
  *out_len = 56;
  return 1;
}

int AksCapVerifyLease(const uint8_t *lease, size_t lease_len,
                      uint32_t *out_mask) {
  if (!lease || lease_len != 56 || memcmp(lease, "AKSCAP01", 8) != 0)
    return 0;
  EnsureLeaseSecret();

  uint8_t mac_in[32 + 24], exp_mac[32];
  memcpy(mac_in, g_cap_lease_secret, 32);
  memcpy(mac_in + 32, lease, 24);
  Blake2b(mac_in, sizeof(mac_in), exp_mac, 32);
  AksCryptoSecureZero(mac_in, sizeof(mac_in));

  uint8_t diff = 0;
  for (int i = 0; i < 32; i++)
    diff |= (uint8_t)(exp_mac[i] ^ lease[24 + i]);
  AksCryptoSecureZero(exp_mac, sizeof(exp_mac));
  if (diff != 0)
    return 0;

  int64_t exp_ms = 0;
  uint32_t masked = 0;
  memcpy(&masked, lease + 8, 4);
  memcpy(&exp_ms, lease + 12, 8);
  if (exp_ms > 0 && CapNowUnixMs() > exp_ms)
    return 0;

  if (out_mask)
    *out_mask = masked & AKS_CAP_ALL;
  return 1;
}

int AksEvalSandboxedSource(const char *src, uint32_t allowed_caps,
                           int require_mir_proof,
                           AksSandboxedEvalReport *report_out) {
  AksSandboxedEvalReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!src || !src[0]) {
    snprintf(rep.error_msg, sizeof(rep.error_msg), "empty source");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  int parse_err = 0;
  Node *prog = Parse(src, &parse_err);
  if (parse_err || !prog) {
    if (prog)
      NodeFree(prog);
    snprintf(rep.error_msg, sizeof(rep.error_msg), "parse error");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  if (require_mir_proof) {
    MIRModule *mir = MIRLowerProgram(prog, NULL);
    if (mir && mir->func_count == 0) {
      MIRFreeModule(mir);
      mir = NULL;
      size_t wlen = strlen(src) + 64;
      char *wsrc = (char *)malloc(wlen);
      if (wsrc) {
        snprintf(wsrc, wlen, "fn __aks_sbx_entry() {\n%s\n}\n", src);
        int werr = 0;
        Node *wprog = Parse(wsrc, &werr);
        if (!werr && wprog)
          mir = MIRLowerProgram(wprog, NULL);
        if (wprog)
          NodeFree(wprog);
        free(wsrc);
      }
    }
    AksMirSafetyReport srep = {0};
    int safe = mir ? AksMirVerifySafetyGate(mir, NULL, 0, &srep) : 0;
    if (mir)
      MIRFreeModule(mir);
    if (!safe) {
      NodeFree(prog);
      rep.rejected_by_proof = 1;
      snprintf(rep.error_msg, sizeof(rep.error_msg),
               "MIR proof gate rejected: %s",
               srep.first_reason[0] ? srep.first_reason : "unsafe MIR");
      if (report_out)
        *report_out = rep;
      return 0;
    }
  }

  int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled,
      saved_br = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  Compiler *comp = CompNew();
  int err1 = 0, loaded = 0;
  VM *vm = NULL;
  Node *p_ast = Parse(AKSPRELUDE, &err1);
  if (comp && !err1 && p_ast && CompCompile(comp, p_ast)) {
    if (comp->fns[0]->chunk.count > 0 &&
        comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
      comp->fns[0]->chunk.count--;
    }
    if (CompCompile(comp, prog)) {
      vm = VMNew();
      if (vm) {
        vm->is_nested_subvm = 1;
        vm->default_cap_enforced = 1;
        vm->default_cap_mask = allowed_caps & AKS_CAP_ALL;
        if (VMLoadMem(vm, comp)) {
          loaded = 1;
        } else {
          VMFree(vm);
          vm = NULL;
        }
      }
    }
  }
  if (p_ast)
    NodeFree(p_ast);
  NodeFree(prog);
  if (comp)
    CompFree(comp);
  gImmutableByDefault = saved_imm;
  gTypeCheckingEnabled = saved_ty;
  gBorrowCheckerEnabled = saved_br;

  if (!loaded || !vm) {
    snprintf(rep.error_msg, sizeof(rep.error_msg), "compile/load failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  int run_ok = VMRun(vm);
  rep.executed = 1;
  int has_err = (!run_ok || (vm->maintask && vm->maintask->haserror) ||
                 vm->shouldterminate);
  rep.has_error = has_err ? 1 : 0;
  if (vm->maintask && vm->maintask->cap_denied_count > 0) {
    rep.blocked_by_cap = 1;
    snprintf(rep.error_msg, sizeof(rep.error_msg), "%.127s",
             vm->maintask->last_cap_denied);
  } else if (vm->maintask && vm->maintask->stdlib_error_message[0]) {
    snprintf(rep.error_msg, sizeof(rep.error_msg), "%.255s",
             vm->maintask->stdlib_error_message);
  }
  if (!rep.has_error) {
    for (int g = vm->globalcount - 1; g >= 0; g--) {
      if (vm->globals[g].name &&
          strcmp(vm->globals[g].name, "__aks_cap_ret") == 0) {
        AKSValue v = vm->globals[g].val;
        if (ValKind(v) == VALINT || ValKind(v) == VALBOOL)
          rep.result_i64 = ValToInt(v);
        else if (ValKind(v) == VALFLOAT)
          rep.result_i64 = (int64_t)ValToFloat(v);
        break;
      }
    }
  }

  VMFree(vm);
  if (report_out)
    *report_out = rep;
  return !rep.has_error;
}

static int CapEqCase(const char *a, const char *b) {
  if (!a || !b) return 0;
  while (*a && *b) {
    char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
    char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
    if (ca != cb) return 0;
    a++; b++;
  }
  return *a == '\0' && *b == '\0';
}

int AksCapFromMaskName(const char *name, uint32_t *out_bit) {
  if (!name || !out_bit) return 0;
  if (CapEqCase(name, "NONE") || CapEqCase(name, "EMPTY")) { *out_bit = AKS_CAP_EMPTY; return 1; }
  if (CapEqCase(name, "ALL")) { *out_bit = AKS_CAP_ALL; return 1; }
  if (CapEqCase(name, "FS_READ") || CapEqCase(name, "READ")) { *out_bit = AKS_CAP_FS_READ; return 1; }
  if (CapEqCase(name, "FS_WRITE") || CapEqCase(name, "WRITE")) { *out_bit = AKS_CAP_FS_WRITE; return 1; }
  if (CapEqCase(name, "NET") || CapEqCase(name, "NETWORK")) { *out_bit = AKS_CAP_NET; return 1; }
  if (CapEqCase(name, "ENV")) { *out_bit = AKS_CAP_ENV; return 1; }
  if (CapEqCase(name, "PROCESS") || CapEqCase(name, "EXEC")) { *out_bit = AKS_CAP_PROCESS; return 1; }
  if (CapEqCase(name, "FFI")) { *out_bit = AKS_CAP_FFI; return 1; }
  if (CapEqCase(name, "POLICY")) { *out_bit = AKS_CAP_POLICY; return 1; }
  return 0;
}

int AksCapParseMaskList(const char *csv, uint32_t *out_mask) {
  if (!csv || !out_mask) return 0;
  uint32_t m = AKS_CAP_EMPTY;
  char buf[256];
  snprintf(buf, sizeof(buf), "%s", csv);
  char *p = buf;
  while (p && *p) {
    while (*p == ' ' || *p == '\t' || *p == ',') p++;
    if (!*p) break;
    char *sep = strchr(p, ',');
    if (sep) *sep++ = '\0';
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) p[--len] = '\0';
    uint32_t bit = 0;
    if (!AksCapFromMaskName(p, &bit)) return 0;
    m |= bit;
    p = sep;
  }
  *out_mask = m;
  return 1;
}

static int HexNibVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

int AksParseHexBytes(const char *hex, uint8_t *out, size_t expected_len) {
  if (!hex || !out || expected_len == 0) return 0;
  if (strlen(hex) != expected_len * 2) return 0;
  for (size_t i = 0; i < expected_len; i++) {
    int hi = HexNibVal(hex[i * 2]);
    int lo = HexNibVal(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) return 0;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return 1;
}

int AksLoadHexKeyOrArg(const char *arg, uint8_t *out, size_t expected_len) {
  if (!arg || !out || expected_len == 0) return 0;
  if (AksParseHexBytes(arg, out, expected_len)) return 1;
  FILE *f = fopen(arg, "rb");
  if (!f) return 0;
  char fbuf[512];
  size_t nr = fread(fbuf, 1, sizeof(fbuf) - 1, f);
  fclose(f);
  fbuf[nr] = '\0';
  while (nr > 0 && (fbuf[nr - 1] == '\n' || fbuf[nr - 1] == '\r' ||
                    fbuf[nr - 1] == ' ' || fbuf[nr - 1] == '\t')) {
    fbuf[--nr] = '\0';
  }
  int ok = AksParseHexBytes(fbuf, out, expected_len);
  AksCryptoSecureZero(fbuf, sizeof(fbuf));
  return ok;
}

static void WriteU32Le(uint8_t *dst, uint32_t v) {
  dst[0] = (uint8_t)(v & 0xFFu);
  dst[1] = (uint8_t)((v >> 8) & 0xFFu);
  dst[2] = (uint8_t)((v >> 16) & 0xFFu);
  dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t ReadU32Le(const uint8_t *src) {
  return (uint32_t)src[0] | ((uint32_t)src[1] << 8) |
         ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

static void WriteU64Le(uint8_t *dst, uint64_t v) {
  for (int i = 0; i < 8; i++) dst[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
}

static uint64_t ReadU64Le(const uint8_t *src) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) v |= ((uint64_t)src[i]) << (i * 8);
  return v;
}

/* Signed .aksb envelope ("AKSBSEC1", 120-byte header + raw bytecode payload):
 * [0..7]   magic "AKSBSEC1"
 * [8..11]  flags (u32 LE: bit 0 = enforce_cap)
 * [12..15] cap_mask (u32 LE)
 * [16..47] signer_pubkey[32]
 * [48..55] payload_len (u64 LE)
 * [56..119] Ed25519 signature[64] over bytes[0..55] || payload[0..payload_len]
 */
int AksCapApplyRoeString(const char *roe_text) {
  if (!roe_text || !*roe_text) return 0;
  char buf[2048];
  snprintf(buf, sizeof(buf), "%s", roe_text);
  char *line = buf;
  while (line && *line) {
    char *nl = strchr(line, '\n');
    if (nl) *nl++ = '\0';
    size_t ln = strlen(line);
    while (ln > 0 && line[ln - 1] == '\r') line[--ln] = '\0';
    if (strncmp(line, "read=", 5) == 0 && line[5]) {
      if (!AksCapAddFsScope(AKS_CAP_FS_READ, line + 5)) return 0;
    } else if (strncmp(line, "write=", 6) == 0 && line[6]) {
      if (!AksCapAddFsScope(AKS_CAP_FS_WRITE, line + 6)) return 0;
    } else if (strncmp(line, "net=", 4) == 0 && line[4]) {
      if (!AksCapAddNetScope(line + 4)) return 0;
    } else if (strncmp(line, "trace=", 6) == 0 && line[6]) {
      AksCapSetTraceFile(line + 6);
    }
    line = nl;
  }
  return 1;
}

int AksBytecodeSignFileWithRoe(const char *raw_aksb_path, const char *out_path,
                               const uint8_t sk[64], uint32_t cap_mask,
                               int enforce_cap, const char *roe_text) {
  if (!raw_aksb_path || !out_path || !sk) return 0;
  FILE *fi = fopen(raw_aksb_path, "rb");
  if (!fi) return 0;
  fseek(fi, 0, SEEK_END);
  long sz_l = ftell(fi);
  fseek(fi, 0, SEEK_SET);
  if (sz_l <= 0 || sz_l > 64L * 1024L * 1024L) { fclose(fi); return 0; }
  size_t raw_len = (size_t)sz_l;
  size_t rlen = (roe_text && *roe_text) ? strlen(roe_text) : 0u;
  size_t roe_hdr = (rlen > 0) ? (12u + rlen) : 0u;
  size_t payload_len = roe_hdr + raw_len;
  size_t msg_len = 56u + payload_len;
  uint8_t *msg = (uint8_t *)malloc(msg_len);
  uint8_t *sm = (uint8_t *)malloc(msg_len + 64u);
  if (!msg || !sm) { free(msg); free(sm); fclose(fi); return 0; }
  if (rlen > 0) {
    memcpy(msg + 56, "AKSROE01", 8);
    WriteU32Le(msg + 64, (uint32_t)rlen);
    memcpy(msg + 68, roe_text, rlen);
  }
  if (fread(msg + 56 + roe_hdr, 1, raw_len, fi) != raw_len) {
    free(msg); free(sm); fclose(fi); return 0;
  }
  fclose(fi);

  uint32_t flags = (enforce_cap ? 1u : 0u) | (rlen > 0 ? 2u : 0u);
  memcpy(msg, "AKSBSEC1", 8);
  WriteU32Le(msg + 8, flags);
  WriteU32Le(msg + 12, cap_mask & AKS_CAP_ALL);
  memcpy(msg + 16, sk + 32, 32);
  WriteU64Le(msg + 48, (uint64_t)payload_len);

  uint64_t smlen = 0;
  AksCryptoSign(sm, &smlen, msg, (uint64_t)msg_len, sk);

  uint8_t hdr[120];
  memcpy(hdr, msg, 56);
  memcpy(hdr + 56, sm, 64);

  FILE *fo = fopen(out_path, "wb");
  int ok = 0;
  if (fo) {
    ok = (fwrite(hdr, 1, 120, fo) == 120 &&
          fwrite(msg + 56, 1, payload_len, fo) == payload_len);
    if (fclose(fo) != 0) ok = 0;
  }
  AksCryptoSecureZero(sm, msg_len + 64u);
  free(msg);
  free(sm);
  return ok;
}

int AksBytecodeWrapRoeFile(const char *raw_aksb_path, const char *out_path,
                           uint32_t cap_mask, int enforce_cap, const char *roe_text) {
  if (!raw_aksb_path || !out_path) return 0;
  FILE *fi = fopen(raw_aksb_path, "rb");
  if (!fi) return 0;
  fseek(fi, 0, SEEK_END);
  long sz_l = ftell(fi);
  fseek(fi, 0, SEEK_SET);
  if (sz_l <= 0 || sz_l > 64L * 1024L * 1024L) { fclose(fi); return 0; }
  size_t raw_len = (size_t)sz_l;
  uint8_t *raw = (uint8_t *)malloc(raw_len);
  if (!raw) { fclose(fi); return 0; }
  if (fread(raw, 1, raw_len, fi) != raw_len) { free(raw); fclose(fi); return 0; }
  fclose(fi);

  size_t rlen = (roe_text && *roe_text) ? strlen(roe_text) : 0u;
  uint8_t hdr[16];
  memcpy(hdr, "AKSROE01", 8);
  WriteU32Le(hdr + 8, (uint32_t)rlen);
  WriteU32Le(hdr + 12, (enforce_cap ? 0x80000000u : 0u) | (cap_mask & AKS_CAP_ALL));

  FILE *fo = fopen(out_path, "wb");
  int ok = 0;
  if (fo) {
    ok = (fwrite(hdr, 1, 16, fo) == 16 &&
          (rlen == 0 || fwrite(roe_text, 1, rlen, fo) == rlen) &&
          fwrite(raw, 1, raw_len, fo) == raw_len);
    if (fclose(fo) != 0) ok = 0;
  }
  free(raw);
  return ok;
}

int AksBytecodeSignFile(const char *raw_aksb_path, const char *out_path,
                        const uint8_t sk[64], uint32_t cap_mask, int enforce_cap) {
  return AksBytecodeSignFileWithRoe(raw_aksb_path, out_path, sk, cap_mask, enforce_cap, NULL);
}

int AksBytecodeVerifyBufferEx(const uint8_t *buf, size_t len,
                              const uint8_t *expected_pk32, int require_signed,
                              int *out_is_signed, uint32_t *out_cap_mask,
                              int *out_cap_enforced, size_t *out_payload_off,
                              size_t *out_payload_len, char *out_roe, size_t roe_cap) {
  if (out_is_signed) *out_is_signed = 0;
  if (out_cap_mask) *out_cap_mask = AKS_CAP_ALL;
  if (out_cap_enforced) *out_cap_enforced = 0;
  if (out_payload_off) *out_payload_off = 0;
  if (out_payload_len) *out_payload_len = len;
  if (out_roe && roe_cap > 0) out_roe[0] = '\0';
  if (!buf || len == 0) return 0;

  if (len >= 16 && memcmp(buf, "AKSROE01", 8) == 0) {
    if (expected_pk32 || require_signed) {
      fprintf(stderr, "Security error: unsigned AKSROE01 bytecode rejected (AKSBSEC1 signature required)\n");
      return 0;
    }
    uint32_t rlen = ReadU32Le(buf + 8);
    uint32_t cap_word = ReadU32Le(buf + 12);
    if (16u + (size_t)rlen > len || rlen > 16384u) return 0;
    if (out_roe && roe_cap > 0 && rlen > 0) {
      size_t cp = rlen < roe_cap - 1 ? (size_t)rlen : roe_cap - 1;
      memcpy(out_roe, buf + 16, cp);
      out_roe[cp] = '\0';
    }
    if (out_cap_mask) *out_cap_mask = cap_word & AKS_CAP_ALL;
    if (out_cap_enforced) *out_cap_enforced = (cap_word & 0x80000000u) ? 1 : 0;
    if (out_payload_off) *out_payload_off = 16u + (size_t)rlen;
    if (out_payload_len) *out_payload_len = len - (16u + (size_t)rlen);
    return 1;
  }

  if (len < 8 || memcmp(buf, "AKSBSEC1", 8) != 0) {
    if (expected_pk32 || require_signed) {
      fprintf(stderr, "Security error: unsigned .aksb bytecode rejected (AKSBSEC1 signature required)\n");
      return 0;
    }
    return 1;
  }
  if (len < 120) {
    fprintf(stderr, "Security error: truncated AKSBSEC1 signed bytecode header\n");
    return 0;
  }
  uint32_t flags = ReadU32Le(buf + 8);
  uint32_t cap_mask = ReadU32Le(buf + 12) & AKS_CAP_ALL;
  const uint8_t *pk = buf + 16;
  uint64_t plen_u64 = ReadU64Le(buf + 48);
  if (plen_u64 == 0 || plen_u64 > (uint64_t)(len - 120) ||
      plen_u64 != (uint64_t)(len - 120)) {
    fprintf(stderr, "Security error: AKSBSEC1 payload length mismatch\n");
    return 0;
  }
  if (expected_pk32 && !AksCryptoConstTimeMemEq(pk, expected_pk32, 32)) {
    fprintf(stderr, "Security error: AKSBSEC1 signer public key mismatch\n");
    return 0;
  }
  size_t plen = (size_t)plen_u64;
  size_t msg_len = 56u + plen;
  size_t sm_len = 64u + msg_len;
  uint8_t *sm = (uint8_t *)malloc(sm_len);
  uint8_t *opened = (uint8_t *)malloc(sm_len);
  if (!sm || !opened) { free(sm); free(opened); return 0; }
  memcpy(sm, buf + 56, 64);
  memcpy(sm + 64, buf, 56);
  memcpy(sm + 120, buf + 120, plen);
  uint64_t mlen = 0;
  int rc = AksCryptoSignOpen(opened, &mlen, sm, (uint64_t)sm_len, pk);
  free(sm);
  free(opened);
  if (rc != 0 || mlen != (uint64_t)msg_len) {
    fprintf(stderr, "Security error: AKSBSEC1 Ed25519 signature verification failed\n");
    return 0;
  }

  size_t poff = 120u;
  size_t raw_len = plen;
  if ((flags & 2u) && plen >= 12u && memcmp(buf + 120u, "AKSROE01", 8) == 0) {
    uint32_t rlen = ReadU32Le(buf + 128u);
    if (12u + (size_t)rlen > plen || rlen > 16384u) {
      fprintf(stderr, "Security error: AKSBSEC1 malformed ROE metadata\n");
      return 0;
    }
    if (out_roe && roe_cap > 0 && rlen > 0) {
      size_t cp = rlen < roe_cap - 1 ? (size_t)rlen : roe_cap - 1;
      memcpy(out_roe, buf + 132u, cp);
      out_roe[cp] = '\0';
    }
    poff += 12u + (size_t)rlen;
    raw_len -= 12u + (size_t)rlen;
  }

  if (out_is_signed) *out_is_signed = 1;
  if (out_cap_mask) *out_cap_mask = cap_mask;
  if (out_cap_enforced) *out_cap_enforced = (flags & 1u) ? 1 : 0;
  if (out_payload_off) *out_payload_off = poff;
  if (out_payload_len) *out_payload_len = raw_len;
  return 1;
}

int AksBytecodeVerifyBuffer(const uint8_t *buf, size_t len,
                            const uint8_t *expected_pk32, int require_signed,
                            int *out_is_signed, uint32_t *out_cap_mask,
                            int *out_cap_enforced, size_t *out_payload_off,
                            size_t *out_payload_len) {
  return AksBytecodeVerifyBufferEx(buf, len, expected_pk32, require_signed,
                                   out_is_signed, out_cap_mask, out_cap_enforced,
                                   out_payload_off, out_payload_len, NULL, 0);
}
