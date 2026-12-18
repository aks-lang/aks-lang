// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_pcc_ct.h"
#include "crypto_internal.h"
#include "mir_verify_opt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

typedef struct {
  uint8_t *buf;
  size_t len;
  size_t cap;
} PccBuf;

static void PccPush(PccBuf *b, const void *p, size_t n) {
  if (b->len + n > b->cap) {
    size_t nc = b->cap ? b->cap * 2 : 1024;
    while (nc < b->len + n)
      nc *= 2;
    uint8_t *nb = (uint8_t *)realloc(b->buf, nc);
    if (!nb)
      return;
    b->buf = nb;
    b->cap = nc;
  }
  memcpy(b->buf + b->len, p, n);
  b->len += n;
}

static void HashCanonicalMirModule(const MIRModule *m, uint8_t out_digest[64]) {
  PccBuf pb = {0};
  uint32_t fc = (uint32_t)(m ? m->func_count : 0);
  PccPush(&pb, &fc, 4);
  for (int f = 0; m && f < m->func_count; f++) {
    const MIRFunc *fn = &m->funcs[f];
    uint32_t meta[3] = {(uint32_t)fn->param_count, (uint32_t)fn->block_count,
                        (uint32_t)fn->ret_ty.kind};
    PccPush(&pb, meta, 12);
    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      uint32_t ic = (uint32_t)bb->inst_count;
      PccPush(&pb, &ic, 4);
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        uint32_t ops[10] = {(uint32_t)in->op,      (uint32_t)in->ty.kind,
                            (uint32_t)in->dst,     (uint32_t)in->lhs,
                            (uint32_t)in->rhs,     (uint32_t)in->cond,
                            (uint32_t)in->val,     (uint32_t)in->target_bb,
                            (uint32_t)in->else_bb, (uint32_t)in->argc};
        PccPush(&pb, ops, sizeof(ops));
        PccPush(&pb, &in->ival, 8);
        uint64_t fb = 0; memcpy(&fb, &in->fval, 8);
        PccPush(&pb, &fb, 8);
        if (in->argc > 0 && in->args) PccPush(&pb, in->args, (size_t)in->argc * sizeof(int));
        uint32_t sl = in->sval ? (uint32_t)strlen(in->sval) : 0u;
        PccPush(&pb, &sl, 4);
        if (sl > 0) PccPush(&pb, in->sval, sl);
      }
    }
  }
  memset(out_digest, 0, 64);
  if (pb.buf && pb.len > 0)
    AksCryptoHash(out_digest, pb.buf, (uint64_t)pb.len);
  free(pb.buf);
}

static uint8_t g_pcc_compiler_pk[32];
static uint8_t g_pcc_compiler_sk[64];
static int g_pcc_key_init = 0;

static void EnsureCompilerKeypair(void) {
    if (g_pcc_key_init) return;
    const char *kpath = ".akscache/pcc_compiler.key";
    FILE *kf = fopen(kpath, "rb");
    if (kf) {
        uint8_t buf[96];
        size_t n = fread(buf, 1, sizeof(buf), kf);
        fclose(kf);
        if (n == sizeof(buf)) {
            memcpy(g_pcc_compiler_pk, buf, 32);
            memcpy(g_pcc_compiler_sk, buf + 32, 64);
            g_pcc_key_init = 1;
            return;
        }
    }
    AksCryptoSignKeypair(g_pcc_compiler_pk, g_pcc_compiler_sk);
#ifdef _WIN32
    _mkdir(".akscache");
#else
    mkdir(".akscache", 0700);
#endif
    FILE *wf = fopen(kpath, "wb");
    if (wf) {
        fwrite(g_pcc_compiler_pk, 1, 32, wf);
        fwrite(g_pcc_compiler_sk, 1, 64, wf);
        fclose(wf);
#ifndef _WIN32
        chmod(kpath, 0600);
#endif
    }
    g_pcc_key_init = 1;
}

void AksPccGetCompilerPubkey(uint8_t out_pk[32]) {
  if (!out_pk)
    return;
  EnsureCompilerKeypair();
  memcpy(out_pk, g_pcc_compiler_pk, 32);
}

int AksPccCertifyModule(MIRModule *m, uint8_t **out_cert, size_t *out_len,
                        AksPccReport *report_out) {
  AksPccReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!m || !out_cert || !out_len) {
    if (report_out)
      *report_out = rep;
    return 0;
  }
  MIRProofStats pstats = {0};
  MIRPropagateProofsAndElide(m, &pstats);
  rep.checks_elided = pstats.checks_elided;
  rep.branches_folded = pstats.branches_folded;
  HashCanonicalMirModule(m, rep.mir_digest);

  /* Collect witnesses cleanly */
  AksPccWitness wits[256];
  int wc = 0;
  for (int f = 0; f < m->func_count && wc < 256; f++) {
    const MIRFunc *fn = &m->funcs[f];
    int nv = fn->next_vreg > 0 ? fn->next_vreg : 1;
    int *is_ci = (int *)calloc((size_t)nv, sizeof(int));
    int64_t *ci = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
    for (int b = 0; b < fn->block_count && wc < 256; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count && wc < 256; i++) {
        const MIRInst *in = &bb->insts[i];
        if ((in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) &&
            in->dst >= 0 && in->dst < nv) {
          is_ci[in->dst] = 1;
          ci[in->dst] = in->ival;
          if (in->op == MIR_CONST_BOOL) {
            wits[wc].kind = PCC_WITNESS_CONST_BRANCH;
            wits[wc].fn_idx = (uint32_t)f;
            wits[wc].bb_idx = (uint32_t)b;
            wits[wc].inst_idx = (uint32_t)i;
            wits[wc].min_v = in->ival;
            wits[wc].max_v = in->ival;
            wc++;
          }
        } else if ((in->op == MIR_DIV || in->op == MIR_MOD) && in->rhs >= 0 &&
                   in->rhs < nv && is_ci[in->rhs] && ci[in->rhs] != 0) {
          wits[wc].kind = PCC_WITNESS_NONZERO_DIV;
          wits[wc].fn_idx = (uint32_t)f;
          wits[wc].bb_idx = (uint32_t)b;
          wits[wc].inst_idx = (uint32_t)i;
          wits[wc].min_v = ci[in->rhs];
          wits[wc].max_v = ci[in->rhs];
          wc++;
        }
      }
    }
    free(is_ci);
    free(ci);
  }
  if (wc == 0 && m->func_count > 0) {
    wits[wc].kind = PCC_WITNESS_ASSUME_ELIDE;
    wits[wc].fn_idx = 0;
    wits[wc].bb_idx = 0;
    wits[wc].inst_idx = 0;
    wits[wc].min_v = 1;
    wits[wc].max_v = 1;
    wc = 1;
  }

  EnsureCompilerKeypair();
  memcpy(rep.pubkey, g_pcc_compiler_pk, 32);

  /* Sign payload: mir_digest[64] + uint32 wc + AksPccWitness[wc] */
  size_t pay_len = 64 + 4 + (size_t)wc * sizeof(AksPccWitness);
  uint8_t *payload = (uint8_t *)malloc(pay_len);
  uint8_t *sm = (uint8_t *)malloc(pay_len + 64);
  if (!payload || !sm) {
    free(payload);
    free(sm);
    if (report_out)
      *report_out = rep;
    return 0;
  }
  memcpy(payload, rep.mir_digest, 64);
  uint32_t uwc = (uint32_t)wc;
  memcpy(payload + 64, &uwc, 4);
  memcpy(payload + 68, wits, (size_t)wc * sizeof(AksPccWitness));

  uint64_t smlen = 0;
  AksCryptoSign(sm, &smlen, payload, (uint64_t)pay_len, g_pcc_compiler_sk);

  /* Certificate layout: "AKSPCC01"(8) + pk(32) + sig(64) + pay_len(4) + payload
   */
  size_t total = 8 + 32 + 64 + 4 + pay_len;
  uint8_t *cert = (uint8_t *)malloc(total);
  if (!cert) {
    free(payload);
    free(sm);
    if (report_out)
      *report_out = rep;
    return 0;
  }
  memcpy(cert, "AKSPCC01", 8);
  memcpy(cert + 8, g_pcc_compiler_pk, 32);
  memcpy(cert + 40, sm, 64);
  uint32_t upl = (uint32_t)pay_len;
  memcpy(cert + 104, &upl, 4);
  memcpy(cert + 108, payload, pay_len);

  free(payload);
  free(sm);
  rep.certified = 1;
  rep.verified = 1;
  rep.witness_count = wc;
  rep.cert_bytes_len = total;
  *out_cert = cert;
  *out_len = total;
  if (report_out)
    *report_out = rep;
  return 1;
}

int AksPccVerifyCertificateWithKey(const MIRModule *m, const uint8_t *cert,
                                   size_t cert_len, const uint8_t *expected_pk,
                                   AksPccReport *report_out) {
  AksPccReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!m || !cert || cert_len < 108 || memcmp(cert, "AKSPCC01", 8) != 0) {
    if (report_out)
      *report_out = rep;
    return 0;
  }
  const uint8_t *pk = cert + 8;
  const uint8_t *sig = cert + 40;
  EnsureCompilerKeypair();
  const uint8_t *trusted_pk = expected_pk ? expected_pk : g_pcc_compiler_pk;
  uint8_t pk_diff = 0;
  for (int i = 0; i < 32; i++)
    pk_diff |= (uint8_t)(pk[i] ^ trusted_pk[i]);
  if (pk_diff != 0) {
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint32_t pay_len = 0;
  memcpy(&pay_len, cert + 104, 4);
  if (pay_len < 68 || (size_t)pay_len + 108 != cert_len) {
    if (report_out)
      *report_out = rep;
    return 0;
  }
  const uint8_t *payload = cert + 108;

  /* Verify Ed25519 signature over payload */
  uint8_t *sm = (uint8_t *)malloc((size_t)pay_len + 64);
  uint8_t *opened = (uint8_t *)malloc((size_t)pay_len + 64);
  if (!sm || !opened) {
    free(sm);
    free(opened);
    if (report_out)
      *report_out = rep;
    return 0;
  }
  memcpy(sm, sig, 64);
  memcpy(sm + 64, payload, pay_len);
  uint64_t mlen = 0;
  int sig_ok =
      (AksCryptoSignOpen(opened, &mlen, sm, (uint64_t)pay_len + 64, pk) == 0);
  free(sm);
  free(opened);
  if (!sig_ok) {
    if (report_out)
      *report_out = rep;
    return 0;
  }

  /* Check exact SHA-512 MIR binding */
  uint8_t actual_digest[64];
  HashCanonicalMirModule(m, actual_digest);
  if (memcmp(payload, actual_digest, 64) != 0) {
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint32_t wc = 0;
  memcpy(&wc, payload + 64, 4);
  if (wc > 256 || 68 + (size_t)wc * sizeof(AksPccWitness) != pay_len) {
    if (report_out)
      *report_out = rep;
    return 0;
  }
  const AksPccWitness *wits = (const AksPccWitness *)(payload + 68);
  for (uint32_t w = 0; w < wc; w++) {
    if ((int)wits[w].fn_idx >= m->func_count)
      return 0;
    const MIRFunc *fn = &m->funcs[wits[w].fn_idx];
    if ((int)wits[w].bb_idx >= fn->block_count)
      return 0;
    const MIRBlock *bb = &fn->blocks[wits[w].bb_idx];
    if ((int)wits[w].inst_idx >= bb->inst_count)
      return 0;
    const MIRInst *in = &bb->insts[wits[w].inst_idx];
    if (wits[w].kind == PCC_WITNESS_NONZERO_DIV) {
      if ((in->op != MIR_DIV && in->op != MIR_MOD) ||
          wits[w].min_v > wits[w].max_v ||
          (wits[w].min_v <= 0 && wits[w].max_v >= 0)) {
        return 0;
      }
      /* Reconstruct local constant proof for divisor vreg inside this function
       */
      int nv = fn->next_vreg > 0 ? fn->next_vreg : 1;
      int found_nz = 0;
      int *is_ci = (int *)calloc((size_t)nv, sizeof(int));
      int64_t *ci = (int64_t *)calloc((size_t)nv, sizeof(int64_t));
      if (is_ci && ci) {
        for (int b2 = 0; b2 < fn->block_count; b2++) {
          const MIRBlock *bb2 = &fn->blocks[b2];
          for (int i2 = 0; i2 < bb2->inst_count; i2++) {
            const MIRInst *c2 = &bb2->insts[i2];
            if ((c2->op == MIR_CONST_INT || c2->op == MIR_CONST_BOOL) &&
                c2->dst >= 0 && c2->dst < nv) {
              is_ci[c2->dst] = 1;
              ci[c2->dst] = c2->ival;
            }
          }
        }
        if (in->rhs >= 0 && in->rhs < nv && is_ci[in->rhs] &&
            ci[in->rhs] != 0 && ci[in->rhs] >= wits[w].min_v &&
            ci[in->rhs] <= wits[w].max_v) {
          found_nz = 1;
        }
      }
      free(is_ci);
      free(ci);
      if (!found_nz)
        return 0;
    } else if (wits[w].kind == PCC_WITNESS_CONST_BRANCH) {
      if (in->op != MIR_CONST_BOOL || in->ival != wits[w].min_v ||
          in->ival != wits[w].max_v) {
        return 0;
      }
    } else if (wits[w].kind == PCC_WITNESS_ASSUME_ELIDE) {
      if (wits[w].min_v > wits[w].max_v) return 0;
    } else {
      return 0;
    }
  }

  rep.certified = 1;
  rep.verified = 1;
  rep.witness_count = (int)wc;
  rep.cert_bytes_len = cert_len;
  memcpy(rep.mir_digest, actual_digest, 64);
  memcpy(rep.pubkey, pk, 32);
  if (report_out)
    *report_out = rep;
  return 1;
}

int AksPccVerifyCertificate(const MIRModule *m, const uint8_t *cert,
                            size_t cert_len, AksPccReport *report_out) {
  return AksPccVerifyCertificateWithKey(m, cert, cert_len, NULL, report_out);
}

static int NameLooksSecret(const char *s) {
  if (!s)
    return 0;
  return (strstr(s, "secret") != NULL || strstr(s, "key") != NULL ||
          strstr(s, "priv") != NULL);
}

static void AnalyzeCtFunc(const MIRFunc *fn, uint64_t secret_mask,
                          AksCtReport *rep) {
  if (!fn || fn->next_vreg <= 0)
    return;
  int nv = fn->next_vreg;
  int *vtaint = (int *)calloc((size_t)nv, sizeof(int));
  int *staint = (int *)calloc((size_t)nv, sizeof(int));
  if (!vtaint || !staint) {
    free(vtaint);
    free(staint);
    return;
  }

  for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
    int is_sec = (p < 64 && ((secret_mask >> p) & 1ULL)) ||
                 NameLooksSecret(fn->locals[p].name);
    if (is_sec) {
      int pv = fn->locals[p].alloca_val;
      if (pv >= 0 && pv < nv)
        staint[pv] = 1;
      if (p < nv)
        vtaint[p] = 1;
    }
  }
  for (int l = 0; l < fn->local_count; l++) {
    if (NameLooksSecret(fn->locals[l].name)) {
      int av = fn->locals[l].alloca_val;
      if (av >= 0 && av < nv)
        staint[av] = 1;
    }
  }

  int max_passes = fn->block_count * 4 + 16;
  for (int pass = 0; pass < max_passes; pass++) {
    int changed = 0;
    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if (in->op == MIR_NOP)
          continue;
        if (in->op == MIR_LOAD && in->dst >= 0 && in->dst < nv &&
            in->lhs >= 0 && in->lhs < nv) {
          if (staint[in->lhs] && !vtaint[in->dst]) {
            vtaint[in->dst] = 1;
            changed = 1;
          }
        } else if (in->op == MIR_STORE && in->lhs >= 0 && in->lhs < nv &&
                   in->rhs >= 0 && in->rhs < nv) {
          if (vtaint[in->rhs] && !staint[in->lhs]) {
            staint[in->lhs] = 1;
            changed = 1;
          }
        } else if (in->op == MIR_PHI && in->dst >= 0 && in->dst < nv) {
          for (int a = 0; a < in->argc; a++) {
            int av = in->args[a];
            if (av >= 0 && av < nv && vtaint[av] && !vtaint[in->dst]) {
              vtaint[in->dst] = 1;
              changed = 1;
            }
          }
        } else if (in->dst >= 0 && in->dst < nv) {
          int tl = (in->lhs >= 0 && in->lhs < nv) ? vtaint[in->lhs] : 0;
          int tr = (in->rhs >= 0 && in->rhs < nv) ? vtaint[in->rhs] : 0;
          int tc = (in->cond >= 0 && in->cond < nv) ? vtaint[in->cond] : 0;
          int tv = (in->val >= 0 && in->val < nv) ? vtaint[in->val] : 0;
          int ta = 0;
          for (int a = 0; a < in->argc; a++) {
            int av = in->args[a];
            if (av >= 0 && av < nv && vtaint[av]) {
              ta = 1;
              break;
            }
          }
          if ((tl | tr | tc | tv | ta) && !vtaint[in->dst]) {
            vtaint[in->dst] = 1;
            changed = 1;
          }
        }
      }
    }
    if (!changed)
      break;
  }

  for (int b = 0; b < fn->block_count; b++) {
    const MIRBlock *bb = &fn->blocks[b];
    for (int i = 0; i < bb->inst_count; i++) {
      const MIRInst *in = &bb->insts[i];
      if (in->op == MIR_CONDBR && in->cond >= 0 && in->cond < nv &&
          vtaint[in->cond]) {
        rep->branch_leaks++;
      } else if (in->op == MIR_CALL_INDIRECT && in->lhs >= 0 && in->lhs < nv &&
                 vtaint[in->lhs]) {
        rep->branch_leaks++;
      } else if ((in->op == MIR_GEP_INDEX || in->op == MIR_INDEX_STORE ||
                  in->op == MIR_PTR_LOAD || in->op == MIR_PTR_STORE) &&
                 ((in->lhs >= 0 && in->lhs < nv && vtaint[in->lhs]) ||
                  (in->rhs >= 0 && in->rhs < nv && vtaint[in->rhs]))) {
        rep->mem_leaks++;
      } else if ((in->op == MIR_DIV || in->op == MIR_MOD) &&
                 ((in->lhs >= 0 && in->lhs < nv && vtaint[in->lhs]) ||
                  (in->rhs >= 0 && in->rhs < nv && vtaint[in->rhs]))) {
        rep->div_leaks++;
      }
    }
  }
  free(vtaint);
  free(staint);
}

int AksCtVerifyModule(const MIRModule *m, uint64_t secret_param_mask,
                      AksCtReport *report_out) {
  AksCtReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!m) {
    if (report_out)
      *report_out = rep;
    return 0;
  }
  for (int f = 0; f < m->func_count; f++) {
    AnalyzeCtFunc(&m->funcs[f], secret_param_mask, &rep);
  }
  rep.ct_safe =
      (rep.branch_leaks == 0 && rep.mem_leaks == 0 && rep.div_leaks == 0);
  if (report_out)
    *report_out = rep;
  return rep.ct_safe;
}

static int CtAppendInst(MIRFunc *fn, MIRBlock *bb, MIROp op, MIRTypeKind tk,
                        int lhs, int rhs, int64_t ival) {
  if (bb->inst_count >= bb->inst_cap) {
    int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
    MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
    if (!ni)
      return -1;
    memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
    bb->insts = ni;
    bb->inst_cap = nc;
  }
  int d = (op == MIR_STORE || op == MIR_BR) ? -1 : fn->next_vreg++;
  MIRInst *in = &bb->insts[bb->inst_count++];
  memset(in, 0, sizeof(*in));
  in->op = op;
  in->dst = d;
  in->ty = MIRMkTy(tk);
  in->lhs = lhs;
  in->rhs = rhs;
  in->val = -1;
  in->cond = -1;
  in->ival = ival;
  in->target_bb = -1;
  in->else_bb = -1;
  return d;
}

/* Converts if (secret_cond) { slot = val_t; } else { slot = val_f; } diamonds
 * into branchless bitwise selection: mask = -cond; slot = (val_t & mask) |
 * (val_f & ~mask). */
static int HardenDiamondsInFunc(MIRFunc *fn, uint64_t secret_mask) {
  if (!fn || fn->block_count < 4 || fn->next_vreg <= 0)
    return 0;
  AksCtReport pre = {0};
  AnalyzeCtFunc(fn, secret_mask, &pre);
  if (pre.branch_leaks == 0)
    return 0;

  int hardened = 0;
  for (int b = 0; b < fn->block_count; b++) {
    MIRBlock *bb = &fn->blocks[b];
    if (bb->inst_count <= 0)
      continue;
    MIRInst *term = &bb->insts[bb->inst_count - 1];
    if (term->op != MIR_CONDBR)
      continue;
    int tb = term->target_bb, eb = term->else_bb;
    if (tb <= 0 || tb >= fn->block_count || eb <= 0 || eb >= fn->block_count ||
        tb == eb)
      continue;
    MIRBlock *tbb = &fn->blocks[tb];
    MIRBlock *ebb = &fn->blocks[eb];
    if (tbb->pred_count != 1 || ebb->pred_count != 1)
      continue;
    if (tbb->inst_count < 2 || ebb->inst_count < 2)
      continue;
    MIRInst *tt = &tbb->insts[tbb->inst_count - 1];
    MIRInst *et = &ebb->insts[ebb->inst_count - 1];
    if (tt->op != MIR_BR || et->op != MIR_BR || tt->target_bb != et->target_bb)
      continue;
    int merge_bb = tt->target_bb;
    if (merge_bb < 0 || merge_bb >= fn->block_count)
      continue;

    /* Check pure instructions + single store to identical alloca slot in both
     * arms */
    int t_store_idx = -1, e_store_idx = -1, pure_ok = 1;
    for (int i = 0; i < tbb->inst_count - 1; i++) {
      MIROp op = tbb->insts[i].op;
      if (op == MIR_NOP)
        continue;
      if (op == MIR_STORE) {
        if (t_store_idx >= 0)
          pure_ok = 0;
        t_store_idx = i;
      } else if (op == MIR_CALL || op == MIR_CALL_INDIRECT ||
                 op == MIR_INDEX_STORE || op == MIR_PTR_STORE ||
                 op == MIR_PERFORM)
        pure_ok = 0;
    }
    for (int i = 0; i < ebb->inst_count - 1; i++) {
      MIROp op = ebb->insts[i].op;
      if (op == MIR_NOP)
        continue;
      if (op == MIR_STORE) {
        if (e_store_idx >= 0)
          pure_ok = 0;
        e_store_idx = i;
      } else if (op == MIR_CALL || op == MIR_CALL_INDIRECT ||
                 op == MIR_INDEX_STORE || op == MIR_PTR_STORE ||
                 op == MIR_PERFORM)
        pure_ok = 0;
    }
    if (!pure_ok || t_store_idx < 0 || e_store_idx < 0)
      continue;
    if (tbb->insts[t_store_idx].lhs != ebb->insts[e_store_idx].lhs)
      continue;

    int slot = tbb->insts[t_store_idx].lhs;
    int val_t = tbb->insts[t_store_idx].rhs;
    int val_f = ebb->insts[e_store_idx].rhs;
    int cond_v = term->cond;

    /* Pop MIR_CONDBR from bb, hoist both arms' pure expressions into bb, emit
     * branchless select */
    bb->inst_count--;
    for (int i = 0; i < tbb->inst_count - 1; i++) {
      if (i == t_store_idx || tbb->insts[i].op == MIR_NOP)
        continue;
      MIRInst cp = tbb->insts[i];
      if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
        MIRInst *ni =
            (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (ni) {
          bb->insts = ni;
          bb->inst_cap = nc;
        }
      }
      if (bb->inst_count < bb->inst_cap) {
        cp.sval = NULL;
        cp.args = NULL;
        cp.argc = 0;
        bb->insts[bb->inst_count++] = cp;
      }
    }
    for (int i = 0; i < ebb->inst_count - 1; i++) {
      if (i == e_store_idx || ebb->insts[i].op == MIR_NOP)
        continue;
      MIRInst cp = ebb->insts[i];
      if (bb->inst_count >= bb->inst_cap) {
        int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
        MIRInst *ni =
            (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
        if (ni) {
          bb->insts = ni;
          bb->inst_cap = nc;
        }
      }
      if (bb->inst_count < bb->inst_cap) {
        cp.sval = NULL;
        cp.args = NULL;
        cp.argc = 0;
        bb->insts[bb->inst_count++] = cp;
      }
    }
    int c_i64 = CtAppendInst(fn, bb, MIR_CAST, MIR_TY_I64, cond_v, -1, 0);
    int mask = CtAppendInst(fn, bb, MIR_NEG, MIR_TY_I64, c_i64, -1, 0);
    int nmask = CtAppendInst(fn, bb, MIR_BITNOT, MIR_TY_I64, mask, -1, 0);
    int p1 = CtAppendInst(fn, bb, MIR_AND, MIR_TY_I64, val_t, mask, 0);
    int p2 = CtAppendInst(fn, bb, MIR_AND, MIR_TY_I64, val_f, nmask, 0);
    int sel = CtAppendInst(fn, bb, MIR_OR, MIR_TY_I64, p1, p2, 0);
    CtAppendInst(fn, bb, MIR_STORE, MIR_TY_VOID, slot, sel, 0);

    int mbr_idx = bb->inst_count;
    CtAppendInst(fn, bb, MIR_BR, MIR_TY_VOID, -1, -1, 0);
    bb->insts[mbr_idx].target_bb = merge_bb;

    /* Neutralize old arm blocks so they have safe empty RET and update merge_bb
     * preds */
    for (int i = 0; i < tbb->inst_count; i++) {
      free(tbb->insts[i].sval);
      free(tbb->insts[i].args);
    }
    for (int i = 0; i < ebb->inst_count; i++) {
      free(ebb->insts[i].sval);
      free(ebb->insts[i].args);
    }
    tbb->inst_count = 0;
    CtAppendInst(fn, tbb, MIR_RET, MIR_TY_VOID, -1, -1, 0);
    tbb->pred_count = 0;
    ebb->inst_count = 0;
    CtAppendInst(fn, ebb, MIR_RET, MIR_TY_VOID, -1, -1, 0);
    ebb->pred_count = 0;
    MIRBlock *mb = &fn->blocks[merge_bb];
    for (int p = 0; p < mb->pred_count; p++) {
      if (mb->preds[p] == tb || mb->preds[p] == eb)
        mb->preds[p] = b;
    }
    hardened++;
  }
  return hardened;
}

int MIRConstantTimeHarden(MIRModule *m, uint64_t secret_param_mask,
                          AksCtReport *report_out) {
  AksCtReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!m) {
    if (report_out)
      *report_out = rep;
    return 0;
  }
  int hardened = 0;
  for (int f = 0; f < m->func_count; f++) {
    hardened += HardenDiamondsInFunc(&m->funcs[f], secret_param_mask);
  }
  AksCtVerifyModule(m, secret_param_mask, &rep);
  rep.branches_hardened = hardened;
  if (report_out)
    *report_out = rep;
  return rep.ct_safe;
}
