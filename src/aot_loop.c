// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int AotGetInstrLen(uint8_t op, uint8_t *ip);
extern int AotGetStackEffect(uint8_t op, uint8_t *ip);

// General speculative type-specialized natural-loop versioning with exact OSR deopt.
#define TLV_MAX_SLOTS 256
#define TLV_MAX_STK 32
#define TLV_MAX_LEN 1024

enum {
  LT_UNK = 0, LT_INT = 1, LT_FLT = 2, LT_BOOL = 3, LT_NULL = 4,
  LT_VAL = 5, LT_ARRI = 6, LT_ARRF = 7, LT_MAP = 8, LT_CONF = 9
};

enum { IDX_NONE = 0, IDX_CTR = 1, IDX_MUL = 2, IDX_LIN2 = 3, IDX_VAR = 4, IDX_CONST = 5 };

typedef struct {
  const int *slot_to_group;
  int sroa_max, gcnt;
  const int *fc, *fids;
  int vbase;
} TlvSroa;

typedef struct {
  uint8_t ltype[TLV_MAX_SLOTS], used[TLV_MAX_SLOTS], written[TLV_MAX_SLOTS], rbw[TLV_MAX_SLOTS];
  uint8_t arr_set[TLV_MAX_SLOTS], arr_app[TLV_MAX_SLOTS], arr_rd[TLV_MAX_SLOTS], map_mut[TLV_MAX_SLOTS];
  uint8_t is_ctr[TLV_MAX_SLOTS], is_sq_ctr[TLV_MAX_SLOTS], is_sctr[TLV_MAX_SLOTS];
  uint8_t ctr_bad[TLV_MAX_SLOTS];
  int ctr_bound[TLV_MAX_SLOTS], ctr_inc_cnt[TLV_MAX_SLOTS], ctr_const_cnt[TLV_MAX_SLOTS];
  int ctr_nonconst[TLV_MAX_SLOTS], ctr_hdr_cnt[TLV_MAX_SLOTS], ctr_hdr_ip[TLV_MAX_SLOTS];
  int ctr_inc_ip[TLV_MAX_SLOTS], ctr_inc_add_ip[TLV_MAX_SLOTS], ctr_exit_ip[TLV_MAX_SLOTS];
  int sctr_step[TLV_MAX_SLOTS], sctr_init_sq[TLV_MAX_SLOTS], sctr_init_cnt[TLV_MAX_SLOTS];
  int sctr_init_ip[TLV_MAX_SLOTS], sctr_inc_cnt[TLV_MAX_SLOTS];
  int64_t ctr_mul_max[TLV_MAX_SLOTS];
  uint8_t bce_ctr[TLV_MAX_SLOTS], bce_lin2[TLV_MAX_SLOTS], bce_bad[TLV_MAX_SLOTS], bound_4k[TLV_MAX_SLOTS];
  int bce_bound[TLV_MAX_SLOTS], bce_lbound[TLV_MAX_SLOTS];
  uint8_t var_idx_k[TLV_MAX_SLOTS];
  int var_idx_b[TLV_MAX_SLOTS];
  int sroa_fn[TLV_MAX_SLOTS];
  uint8_t sroa_fn_rd[TLV_MAX_SLOTS];
} TlvInfo;

static uint16_t TlvU16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static int32_t TlvI32(const uint8_t *p) {
  return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
}
static int64_t TlvI64(const uint8_t *p) {
  uint64_t v = 0;
  for (int k = 0; k < 8; k++) v = (v << 8) | p[k];
  return (int64_t)v;
}
static int TlvSroaGroup(const TlvSroa *sr, int s) { return (s >= 0 && s < sr->sroa_max) ? sr->slot_to_group[s] : -1; }
static int TlvSroaField(const TlvSroa *sr, int g, int fid) {
  if (g < 0 || g >= sr->gcnt) return -1;
  for (int k = 0; k < sr->fc[g]; k++) if (sr->fids[g * 16 + k] == fid) return k;
  return -1;
}
static int TlvVSlot(const TlvSroa *sr, int g, int fidx) { return sr->vbase + g * 16 + fidx; }
static void TlvSlotName(const TlvSroa *sr, int vs, char *buf, size_t cap) {
  if (vs < sr->vbase) snprintf(buf, cap, "local_%d", vs);
  else { int r = vs - sr->vbase; snprintf(buf, cap, "sroa_g%d_%d", r / 16, r % 16); }
}
static int TlvIsArr(uint8_t t) { return t == LT_ARRI || t == LT_ARRF; }
static uint8_t TlvArrElem(uint8_t t) { return t == LT_ARRF ? LT_FLT : t == LT_ARRI ? LT_INT : LT_UNK; }
static int TlvMapMethod(const Compiler *c, uint16_t fid) {
  if (!c || fid >= c->strcount || !c->strpool[fid]) return 0;
  const char *s = c->strpool[fid];
  return strcmp(s, "Put") == 0 ? 1 : strcmp(s, "Get") == 0 ? 2 : strcmp(s, "Remove") == 0 ? 3 : strcmp(s, "ContainsKey") == 0 ? 4 : 0;
}
static int TlvIsAppend(const Compiler *c, uint16_t fnid, uint8_t argc) {
  return c && argc == 2 && fnid < c->fncount && c->fns[fnid] && strcmp(c->fns[fnid]->name, "append") == 0;
}
static uint8_t TlvJoinTy(uint8_t a, uint8_t b) {
  if (a == LT_UNK) return b;
  if (b == LT_UNK || a == b) return a;
  if ((a == LT_INT && b == LT_NULL) || (a == LT_NULL && b == LT_INT) ||
      (a == LT_VAL && (b == LT_INT || b == LT_NULL)) || (b == LT_VAL && (a == LT_INT || a == LT_NULL)))
    return LT_VAL;
  return LT_CONF;
}
static int TlvJoinSlot(uint8_t *dst, uint8_t t) {
  uint8_t o = *dst; *dst = TlvJoinTy(o, t); return *dst != o;
}

static void TlvScanArrHints(const Compiler *c, const FnProto *fn, int start_ip, int end_ip,
                            uint8_t *hint, int nslots) {
  memset(hint, LT_UNK, (size_t)nslots);
  const uint8_t *code = fn->chunk.code;
  int st[TLV_MAX_STK], sp = 0;
  uint8_t sty[TLV_MAX_STK];
  memset(st, -1, sizeof(st));
  memset(sty, LT_UNK, sizeof(sty));
  for (int ip = start_ip; ip < end_ip; ) {
    uint8_t op = code[ip];
    int len = AotGetInstrLen(op, (uint8_t *)&code[ip]);
    if (op == OPPUSHINT && sp < TLV_MAX_STK) { st[sp] = -1; sty[sp++] = LT_INT; }
    else if (op == OPPUSHFLOAT && sp < TLV_MAX_STK) { st[sp] = -1; sty[sp++] = LT_FLT; }
    else if (op == OPLOAD && sp < TLV_MAX_STK) { st[sp] = (int)TlvU16(&code[ip + 1]); sty[sp++] = LT_UNK; }
    else if ((op == OPADD || op == OPSUB || op == OPMUL || op == OPDIV || op == OPMOD) && sp >= 2) {
      uint8_t l = sty[sp - 2], r = sty[sp - 1];
      st[sp - 2] = -1;
      sty[sp - 2] = (op != OPMOD && (l == LT_FLT || r == LT_FLT)) ? LT_FLT : ((l == LT_INT && r == LT_INT) || op == OPMOD ? LT_INT : LT_UNK);
      sp--;
    } else if (op == OPCALL) {
      uint16_t fnid = TlvU16(&code[ip + 1]); uint8_t argc = code[ip + 3];
      if (TlvIsAppend(c, fnid, argc) && sp >= 2 && st[sp - 2] >= 0 && st[sp - 2] < nslots) {
        uint8_t vt = sty[sp - 1];
        if (vt == LT_INT || vt == LT_FLT) TlvJoinSlot(&hint[st[sp - 2]], vt == LT_FLT ? LT_ARRF : LT_ARRI);
      }
      sp = (sp >= argc) ? (sp - argc + 1) : 1;
      if (sp > 0 && sp <= TLV_MAX_STK) { st[sp - 1] = -1; sty[sp - 1] = LT_UNK; } else sp = 0;
    } else if (op == OPARRSET && sp >= 3) {
      int as = st[sp - 2]; uint8_t vt = sty[sp - 3];
      if (as >= 0 && as < nslots && (vt == LT_INT || vt == LT_FLT)) TlvJoinSlot(&hint[as], vt == LT_FLT ? LT_ARRF : LT_ARRI);
      sp -= 2; st[sp - 1] = -1; sty[sp - 1] = LT_UNK;
    } else {
      int eff = AotGetStackEffect(op, (uint8_t *)&code[ip]);
      sp += eff;
      if (sp < 0 || sp > TLV_MAX_STK) sp = 0;
      else if (eff > 0 && sp > 0) { st[sp - 1] = -1; sty[sp - 1] = LT_UNK; }
    }
    if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPSTORE || op == OPRETURN || op == OPRETURNVAL) sp = 0;
    ip += len;
  }
}

static int TlvMatchSroa(const uint8_t *code, int ip, int limit, const uint8_t *is_jt,
                        const TlvSroa *sr, int *olen, int *ovs, int *okind) {
  uint8_t op = code[ip];
  if (op == OPNEWSTRUCT && ip + 6 <= limit && !is_jt[ip + 3] && code[ip + 3] == OPSTORE) {
    int g = TlvSroaGroup(sr, (int)TlvU16(&code[ip + 4]));
    if (g >= 0) { *olen = 6; *ovs = g; *okind = 1; return 1; }
  }
  if (op == OPLOAD && ip + 10 <= limit && !is_jt[ip + 3] && !is_jt[ip + 4] && !is_jt[ip + 7] &&
      code[ip + 3] == OPDUP && code[ip + 4] == OPSTORE && code[ip + 7] == OPGETFIELD &&
      !(ip + 10 < limit && !is_jt[ip + 10] && code[ip + 10] == OPCALLDYNAMIC)) {
    int g = TlvSroaGroup(sr, (int)TlvU16(&code[ip + 1]));
    int f = g >= 0 ? TlvSroaField(sr, g, (int)TlvU16(&code[ip + 8])) : -1;
    if (f >= 0) { *olen = 10; *ovs = TlvVSlot(sr, g, f); *okind = 2; return 1; }
  }
  if (op == OPLOAD && ip + 6 <= limit && !is_jt[ip + 3] && code[ip + 3] == OPSTORE &&
      TlvSroaGroup(sr, (int)TlvU16(&code[ip + 1])) >= 0) {
    *olen = 6; *ovs = -1; *okind = 3; return 1;
  }
  if (op == OPLOAD && ip + 7 <= limit && !is_jt[ip + 3] && !is_jt[ip + 6] &&
      code[ip + 3] == OPSETFIELD && code[ip + 6] == OPPOP) {
    int g = TlvSroaGroup(sr, (int)TlvU16(&code[ip + 1]));
    int f = g >= 0 ? TlvSroaField(sr, g, (int)TlvU16(&code[ip + 4])) : -1;
    if (f >= 0) { *olen = 7; *ovs = TlvVSlot(sr, g, f); *okind = 4; return 1; }
  }
  if (op == OPLOAD && ip + 6 <= limit && !is_jt[ip + 3] && code[ip + 3] == OPGETFIELD &&
      !(ip + 6 < limit && !is_jt[ip + 6] && code[ip + 6] == OPCALLDYNAMIC)) {
    int g = TlvSroaGroup(sr, (int)TlvU16(&code[ip + 1]));
    int f = g >= 0 ? TlvSroaField(sr, g, (int)TlvU16(&code[ip + 4])) : -1;
    if (f >= 0) { *olen = 6; *ovs = TlvVSlot(sr, g, f); *okind = 2; return 1; }
  }
  if (op == OPPUSHFN && ip + 10 <= limit && !is_jt[ip + 3] && !is_jt[ip + 6] && !is_jt[ip + 9] &&
      code[ip + 3] == OPLOAD && code[ip + 6] == OPSETFIELD && code[ip + 9] == OPPOP) {
    int g = TlvSroaGroup(sr, (int)TlvU16(&code[ip + 4]));
    int f = g >= 0 ? TlvSroaField(sr, g, (int)TlvU16(&code[ip + 7])) : -1;
    if (f >= 0) { *olen = 10; *ovs = TlvVSlot(sr, g, f); *okind = 5; return 1; }
  }
  return 0;
}

static void TlvRecBce(TlvInfo *ti, int as, int ik, int ib, int vbase, int rel, uint8_t *k_bce) {
  if (as < 0 || as >= vbase) return;
  if (ik == IDX_CTR) {
    if (ti->bce_bound[as] < 0 || ti->bce_bound[as] == ib) { ti->bce_ctr[as] = 1; ti->bce_bound[as] = ib; k_bce[rel] = 1; }
    else ti->bce_bad[as] = 1;
  } else if (ik == IDX_LIN2) {
    if (ti->bce_lbound[as] < 0 || ti->bce_lbound[as] == ib) { ti->bce_lin2[as] = 1; ti->bce_lbound[as] = ib; k_bce[rel] = 1; }
    else ti->bce_bad[as] = 1;
  } else ti->bce_bad[as] = 1;
}

static int TlvFindLoopEnd(const uint8_t *code, int start_ip, int end_ip, int loop_ip) {
  int last_back = -1;
  for (int k = loop_ip; k < end_ip && k - loop_ip <= TLV_MAX_LEN; ) {
    uint8_t op = code[k];
    int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (len <= 0 || k + len > end_ip) break;
    if (op == OPJUMP && k + len + TlvI32(&code[k + 1]) == loop_ip) last_back = k + len;
    k += len;
  }
  if (last_back <= loop_ip + 12 || last_back - loop_ip > TLV_MAX_LEN) return 0;
  for (int k = start_ip; k < end_ip; ) {
    uint8_t op = code[k];
    int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (len <= 0 || k + len > end_ip) return 0;
    if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL || op == OPCOALESCE ||
        op == OPTRYPUSH || op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
      int tgt = k + len + TlvI32(&code[k + 1]);
      if ((k < loop_ip || k >= last_back) ? (tgt > loop_ip && tgt < last_back) : (tgt < loop_ip || tgt > last_back))
        return 0;
    }
    k += len;
  }
  return last_back;
}

// Verify no jump in [loop_ip, loop_end) enters (hdr_ip, inc_ip) from outside [hdr_ip, exit_ip).
static int TlvCtrDomClean(const uint8_t *code, int loop_ip, int loop_end,
                          int hdr_ip, int inc_ip, int exit_ip) {
  if (hdr_ip < loop_ip || inc_ip <= hdr_ip || exit_ip <= inc_ip || exit_ip > loop_end) return 0;
  for (int k = loop_ip; k < loop_end; ) {
    uint8_t op = code[k];
    int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (op == OPGETFIELD) len += 2;
    if (op == OPJUMP || op == OPJUMPIFFALSE) {
      int tgt = k + len + TlvI32(&code[k + 1]);
      int src_in = (k >= hdr_ip && k < exit_ip);
      if (!src_in && tgt > hdr_ip && tgt < inc_ip) return 0;
    }
    k += len;
  }
  return 1;
}

static int TlvCtrActiveAt(const TlvInfo *ti, int s, int k) {
  if (s < 0 || (!ti->is_ctr[s] && !ti->is_sq_ctr[s] && !ti->is_sctr[s])) return 0;
  int body_start = ti->ctr_hdr_ip[s] + (ti->is_sq_ctr[s] ? 16 : 12);
  return k >= body_start && k < ti->ctr_inc_ip[s];
}

static void TlvEmitFlush(FILE *f, const TlvSroa *sr, const TlvInfo *ti, int nslots, const char *ind) {
  for (int s = 0; s < nslots; s++) {
    if (!ti->used[s]) continue;
    char nm[64];
    TlvSlotName(sr, s, nm, sizeof(nm));
    if (ti->written[s]) {
      if (ti->sroa_fn[s] >= 0) fprintf(f, "%saks_fast_drop(%s); %s = valfn(%d);\n", ind, nm, nm, ti->sroa_fn[s]);
      else if (ti->ltype[s] == LT_INT) fprintf(f, "%saks_fast_drop(%s); %s = valint(_li_%d);\n", ind, nm, nm, s);
      else if (ti->ltype[s] == LT_FLT) fprintf(f, "%s{ union { double d; uint64_t u; } _fu; _fu.d = _lf_%d; aks_fast_drop(%s); %s = (_fu.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : _fu.u; }\n", ind, s, nm, nm);
      else if (ti->ltype[s] == LT_BOOL) fprintf(f, "%saks_fast_drop(%s); %s = valbool(_lb_%d);\n", ind, nm, nm, s);
      else if (ti->ltype[s] == LT_VAL) fprintf(f, "%saks_fast_drop(%s); %s = _lv_%d; _lv_%d = valnull();\n", ind, nm, nm, s, s);
    }
    if (TlvIsArr(ti->ltype[s])) {
      if (ti->arr_app[s]) fprintf(f, "%s_aa_%d->count = (int)_ac_%d;\n", ind, s, s);
      if (ti->ltype[s] == LT_ARRF && (ti->arr_set[s] || ti->arr_app[s]))
        fprintf(f, "%s{ uint64_t _p = 0; for (int64_t _q = 0; _q < _ac_%d; _q++) _p |= ((_aa_%d->items[_q] & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL); if (AKS_UNLIKELY(_p)) { _aa_%d->homog_kind = 0; for (int64_t _q = 0; _q < _ac_%d; _q++) if (_aa_%d->items[_q] >= VALFLOATLIMIT) _aa_%d->items[_q] = 0x7FF8000000000000ULL; } else if (!_aa_%d->isslice && !_aa_%d->has_slices) _aa_%d->homog_kind = 1; }\n",
                ind, s, s, s, s, s, s, s, s, s);
      else if (ti->ltype[s] == LT_ARRI && (ti->arr_set[s] || ti->arr_app[s]))
        fprintf(f, "%sif (!_aa_%d->isslice && !_aa_%d->has_slices && (%d || _ac0_%d == 0 || _hinit_%d == 2)) _aa_%d->homog_kind = 2; else _aa_%d->homog_kind = 0;\n",
                ind, s, s, ti->arr_set[s] ? 1 : 0, s, s, s, s);
    } else if (ti->ltype[s] == LT_MAP && ti->map_mut[s]) {
      fprintf(f, "%s_hm_%d->count = _hcnt_%d; _hm_%d->tombed = _htom_%d;\n", ind, s, s, s, s);
    }
  }
}

static void TlvEmitBoxToVar(FILE *f, const char *dst, uint8_t ty, int d) {
  if (ty == LT_FLT) fprintf(f, "{ union { double d; uint64_t u; } _fu; _fu.d = _rf%d; %s = (_fu.u >= VALFLOATLIMIT) ? 0x7FF8000000000000ULL : _fu.u; }", d, dst);
  else if (ty == LT_INT) fprintf(f, "%s = (0xFFF1ULL << 48) | ((uint64_t)_ri%d & 0x0000FFFFFFFFFFFFULL);", dst, d);
  else if (ty == LT_BOOL) fprintf(f, "%s = (0xFFF2ULL << 48) | (uint64_t)(_rb%d ? 1 : 0);", dst, d);
  else if (ty == LT_NULL) fprintf(f, "%s = 0xFFF3000000000000ULL;", dst);
  else fprintf(f, "%s = aks_fast_valcopy(_rv%d);", dst, d);
}

static void TlvMergeSlot(int *dst, int src) {
  if (src == -1) return;
  if (*dst == -1) *dst = src;
  else if (*dst != src) *dst = -2;
}

int AotTryEmitTypedLoopRegion(FILE *f, const Compiler *c, FnProto *fn,
                              int start_ip, int end_ip, int loop_ip,
                              const int *depths, const uint8_t *is_jt,
                              int maxlocalslot, const int *slot_to_group,
                              int sroa_max, int sroa_gcnt, const int *sroa_fc,
                              const int *sroa_fids) {
  if (!fn || !depths || !is_jt || depths[loop_ip] != 0) return 0;
  int vbase = maxlocalslot + 1, nslots = vbase + sroa_gcnt * 16;
  if (vbase < 1 || nslots > TLV_MAX_SLOTS) return 0;
  TlvSroa sr = { slot_to_group, sroa_max, sroa_gcnt, sroa_fc, sroa_fids, vbase };
  const uint8_t *code = fn->chunk.code;
  int loop_end = TlvFindLoopEnd(code, start_ip, end_ip, loop_ip);
  if (!loop_end) return 0;
  int rlen = loop_end - loop_ip;

  int deopt_ips[128], deopt_cnt = 0;
  for (int k = loop_ip; k < loop_end; ) {
    if (depths[k] == -1) { k += AotGetInstrLen(code[k], (uint8_t *)&code[k]); continue; }
    if (depths[k] == 0 && deopt_cnt < 128) deopt_ips[deopt_cnt++] = k;
    int slen = 0, svs = 0, skind = 0;
    if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) { k += slen; continue; }
    uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (op == OPGETFIELD && k + len + 2 <= loop_end && !is_jt[k + len] && code[k + len] == OPCALLDYNAMIC) {
      int mk = TlvMapMethod(c, TlvU16(&code[k + 1])); uint8_t argc = code[k + len + 1];
      if ((mk == 1 && argc == 2) || ((mk == 2 || mk == 3 || mk == 4) && argc == 1)) { k += len + 2; continue; }
      return 0;
    }
    if (op == OPCALL) { if (TlvIsAppend(c, TlvU16(&code[k + 1]), code[k + 3])) { k += len; continue; } return 0; }
    switch (op) {
    case OPLOAD: case OPSTORE: case OPDUP: case OPPOP: case OP_STATIC_RELEASE:
    case OPPUSHINT: case OPPUSHFLOAT: case OPPUSHBOOL: case OPPUSHNULL:
    case OPADD: case OPSUB: case OPMUL: case OPDIV: case OPMOD: case OPNEG: case OPINC: case OPDEC:
    case OPBITAND: case OPBITOR: case OPBITXOR: case OPBITNOT: case OPSHL: case OPSHR:
    case OPLT: case OPGT: case OPLTE: case OPGTE: case OPEQ: case OPNEQ: case OPNOT:
    case OPJUMP: case OPJUMPIFFALSE: case OPARRGET: case OPARRSET:
      break;
    default: return 0;
    }
    k += len;
  }

  uint8_t hints[TLV_MAX_SLOTS];
  TlvScanArrHints(c, fn, start_ip, end_ip, hints, nslots);
  TlvInfo ti;
  memset(&ti, 0, sizeof(ti));
  for (int s = 0; s < nslots; s++) {
    ti.ctr_bound[s] = -1; ti.ctr_hdr_ip[s] = -1; ti.ctr_inc_ip[s] = -1;
    ti.ctr_inc_add_ip[s] = -1; ti.ctr_exit_ip[s] = -1; ti.sctr_step[s] = -1;
    ti.sctr_init_ip[s] = -1; ti.bce_bound[s] = -1; ti.bce_lbound[s] = -1; ti.sroa_fn[s] = -1;
  }
  uint8_t *stk = (uint8_t *)calloc((size_t)(rlen + 1) * TLV_MAX_STK, 1);
  int *csnap = (int *)malloc((size_t)(rlen + 1) * TLV_MAX_STK * sizeof(int));
  int *bs1 = (int *)malloc((size_t)(rlen + 1) * TLV_MAX_STK * sizeof(int));
  int *bs2 = (int *)malloc((size_t)(rlen + 1) * TLV_MAX_STK * sizeof(int));
  if (!stk || !csnap || !bs1 || !bs2) { free(stk); free(csnap); free(bs1); free(bs2); return 0; }
  for (int i = 0; i < (rlen + 1) * TLV_MAX_STK; i++) { csnap[i] = -1; bs1[i] = -1; bs2[i] = -1; }

  int has_cmp = 0, has_work = 0;
  for (int pass = 0; pass < 10; pass++) {
    int changed = 0;
    for (int k = loop_ip; k < loop_end; ) {
      int d = depths[k], rel = k - loop_ip;
      if (d < 0 || d >= TLV_MAX_STK - 4) { k += AotGetInstrLen(code[k], (uint8_t *)&code[k]); continue; }
      uint8_t *st = &stk[rel * TLV_MAX_STK], nxt[TLV_MAX_STK];
      int *cs = &csnap[rel * TLV_MAX_STK], ncs[TLV_MAX_STK];
      int *b1 = &bs1[rel * TLV_MAX_STK], nb1[TLV_MAX_STK];
      int *b2 = &bs2[rel * TLV_MAX_STK], nb2[TLV_MAX_STK];
      memcpy(nxt, st, (size_t)d); memcpy(ncs, cs, (size_t)d * sizeof(int));
      memcpy(nb1, b1, (size_t)d * sizeof(int)); memcpy(nb2, b2, (size_t)d * sizeof(int));
      int nd = d, slen = 0, svs = 0, skind = 0;
      if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) {
        if (skind == 1) {
          for (int q = 0; q < sr.fc[svs]; q++) {
            int vs = TlvVSlot(&sr, svs, q);
            ti.used[vs] = 1; ti.written[vs] = 1;
            if (ti.ltype[vs] == LT_UNK) { ti.ltype[vs] = LT_INT; changed = 1; }
          }
        } else if (skind == 2) {
          ti.used[svs] = 1; ti.sroa_fn_rd[svs] = 1; if (!ti.written[svs]) ti.rbw[svs] = 1;
          nxt[nd] = ti.ltype[svs]; ncs[nd] = -1; nb1[nd] = -1; nb2[nd++] = -1;
        } else if (skind == 4 && d >= 1) {
          ti.used[svs] = 1; ti.written[svs] = 1;
          changed |= TlvJoinSlot(&ti.ltype[svs], st[d - 1]); nd = d - 1;
        } else if (skind == 5) {
          int fnid = (int)TlvU16(&code[k + 1]);
          if (ti.sroa_fn[svs] == -1 || ti.sroa_fn[svs] == fnid) ti.sroa_fn[svs] = fnid;
          else ti.sroa_fn_rd[svs] = 1;
          ti.used[svs] = 1; ti.written[svs] = 1;
        }
        if (k + slen < loop_end) {
          for (int j = 0; j < nd; j++) {
            int off = (rel + slen) * TLV_MAX_STK + j;
            stk[off] = TlvJoinTy(stk[off], nxt[j]);
            TlvMergeSlot(&csnap[off], ncs[j]);
            TlvMergeSlot(&bs1[off], nb1[j]);
            TlvMergeSlot(&bs2[off], nb2[j]);
          }
        }
        k += slen; continue;
      }
      uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
      if (op == OPPUSHINT) { nxt[nd] = LT_INT; ncs[nd] = -1; nb1[nd] = -1; nb2[nd++] = -1; }
      else if (op == OPPUSHFLOAT) { nxt[nd] = LT_FLT; ncs[nd] = -1; nb1[nd] = -1; nb2[nd++] = -1; }
      else if (op == OPPUSHBOOL) { nxt[nd] = LT_BOOL; ncs[nd] = -1; nb1[nd] = -1; nb2[nd++] = -1; }
      else if (op == OPPUSHNULL) { nxt[nd] = LT_NULL; ncs[nd] = -1; nb1[nd] = -1; nb2[nd++] = -1; }
      else if (op == OPLOAD) {
        int s = (int)TlvU16(&code[k + 1]);
        if (s < 0 || s >= vbase) { free(stk); free(csnap); free(bs1); free(bs2); return 0; }
        ti.used[s] = 1; if (!ti.written[s]) ti.rbw[s] = 1;
        nxt[nd] = ti.ltype[s]; ncs[nd] = s; nb1[nd] = -1; nb2[nd++] = -1;
      } else if (op == OPSTORE && d >= 1) {
        int s = (int)TlvU16(&code[k + 1]);
        if (s < 0 || s >= vbase) { free(stk); free(csnap); free(bs1); free(bs2); return 0; }
        ti.used[s] = 1; ti.written[s] = 1;
        changed |= TlvJoinSlot(&ti.ltype[s], st[d - 1]);
        if (cs[d - 1] >= 0 && cs[d - 1] < nslots && ti.ltype[cs[d - 1]] == LT_UNK && st[d - 1] != LT_UNK)
          changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], st[d - 1]);
        nd = d - 1;
      } else if (op == OPDUP && d >= 1) {
        nxt[nd] = st[d - 1]; ncs[nd] = cs[d - 1]; nb1[nd] = b1[d - 1]; nb2[nd] = b2[d - 1]; nd++;
      } else if ((op == OPPOP || op == OP_STATIC_RELEASE) && d >= 1) { nd = d - 1; }
      else if (op == OPNEG && d >= 1) { has_work = 1; nxt[d - 1] = st[d - 1] == LT_FLT ? LT_FLT : LT_INT; ncs[d - 1] = -1; nb1[d - 1] = -1; nb2[d - 1] = -1; }
      else if ((op == OPINC || op == OPDEC || op == OPBITNOT) && d >= 1) {
        has_work = 1;
        if (cs[d - 1] >= 0 && cs[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], LT_INT);
        nxt[d - 1] = LT_INT; ncs[d - 1] = -1; nb1[d - 1] = -1; nb2[d - 1] = -1;
      } else if ((op == OPADD || op == OPSUB || op == OPMUL || op == OPDIV || op == OPMOD) && d >= 2) {
        has_work = 1;
        uint8_t a = st[d - 2], b = st[d - 1];
        nb1[d - 2] = -1; nb2[d - 2] = -1;
        if (op == OPMOD) {
          if (cs[d - 2] >= 0 && cs[d - 2] < nslots && ti.ltype[cs[d - 2]] == LT_UNK) changed |= TlvJoinSlot(&ti.ltype[cs[d - 2]], LT_INT);
          if (cs[d - 1] >= 0 && cs[d - 1] < nslots && ti.ltype[cs[d - 1]] == LT_UNK) changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], LT_INT);
          nxt[d - 2] = LT_INT;
        } else if (a == LT_FLT || b == LT_FLT) {
          nxt[d - 2] = LT_FLT;
        } else if (a == LT_INT || b == LT_INT || a == LT_VAL || b == LT_VAL) {
          if (a == LT_UNK && cs[d - 2] >= 0 && cs[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 2]], LT_INT);
          if (b == LT_UNK && cs[d - 1] >= 0 && cs[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], LT_INT);
          if (a == LT_UNK && b1[d - 2] >= 0 && b1[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[b1[d - 2]], LT_INT);
          if (a == LT_UNK && b2[d - 2] >= 0 && b2[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[b2[d - 2]], LT_INT);
          if (b == LT_UNK && b1[d - 1] >= 0 && b1[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[b1[d - 1]], LT_INT);
          if (b == LT_UNK && b2[d - 1] >= 0 && b2[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[b2[d - 1]], LT_INT);
          nxt[d - 2] = LT_INT;
        } else {
          nxt[d - 2] = LT_UNK;
          if (op == OPMUL || op == OPSUB) {
            nb1[d - 2] = cs[d - 2];
            nb2[d - 2] = cs[d - 1];
          }
        }
        ncs[d - 2] = -1; nd = d - 1;
      } else if ((op == OPBITAND || op == OPBITOR || op == OPBITXOR || op == OPSHL || op == OPSHR) && d >= 2) {
        has_work = 1;
        if (cs[d - 2] >= 0 && cs[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 2]], LT_INT);
        if (cs[d - 1] >= 0 && cs[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], LT_INT);
        nxt[d - 2] = LT_INT; ncs[d - 2] = -1; nb1[d - 2] = -1; nb2[d - 2] = -1; nd = d - 1;
      } else if ((op == OPLT || op == OPGT || op == OPLTE || op == OPGTE || op == OPEQ || op == OPNEQ) && d >= 2) {
        has_cmp = 1;
        uint8_t a = st[d - 2], b = st[d - 1];
        if (op != OPEQ && op != OPNEQ) {
          if (a == LT_FLT && b == LT_UNK) {
            if (cs[d - 1] >= 0 && cs[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], LT_FLT);
          } else if (b == LT_FLT && a == LT_UNK) {
            if (cs[d - 2] >= 0 && cs[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 2]], LT_FLT);
          } else if (a == LT_INT && b == LT_UNK) {
            if (cs[d - 1] >= 0 && cs[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 1]], LT_INT);
            if (b1[d - 1] >= 0 && b1[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[b1[d - 1]], LT_INT);
            if (b2[d - 1] >= 0 && b2[d - 1] < nslots) changed |= TlvJoinSlot(&ti.ltype[b2[d - 1]], LT_INT);
          } else if (b == LT_INT && a == LT_UNK) {
            if (cs[d - 2] >= 0 && cs[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[cs[d - 2]], LT_INT);
            if (b1[d - 2] >= 0 && b1[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[b1[d - 2]], LT_INT);
            if (b2[d - 2] >= 0 && b2[d - 2] < nslots) changed |= TlvJoinSlot(&ti.ltype[b2[d - 2]], LT_INT);
          }
        }
        nxt[d - 2] = LT_BOOL; ncs[d - 2] = -1; nb1[d - 2] = -1; nb2[d - 2] = -1; nd = d - 1;
      } else if (op == OPNOT && d >= 1) { nxt[d - 1] = LT_BOOL; ncs[d - 1] = -1; nb1[d - 1] = -1; nb2[d - 1] = -1; }
      else if (op == OPARRGET && d >= 2) {
        has_work = 1;
        int as = cs[d - 2], is = cs[d - 1];
        if (as >= 0 && as < vbase) {
          ti.arr_rd[as] = 1;
          if (ti.ltype[as] == LT_UNK && (hints[as] == LT_ARRF || hints[as] == LT_ARRI)) changed |= TlvJoinSlot(&ti.ltype[as], hints[as]);
          nxt[d - 2] = TlvArrElem(ti.ltype[as]);
        } else nxt[d - 2] = LT_UNK;
        if (is >= 0 && is < vbase && ti.ltype[is] == LT_UNK) changed |= TlvJoinSlot(&ti.ltype[is], LT_INT);
        ncs[d - 2] = -1; nb1[d - 2] = -1; nb2[d - 2] = -1; nd = d - 1;
      } else if (op == OPARRSET && d >= 3) {
        has_work = 1;
        int as = cs[d - 2], is = cs[d - 1];
        if (as >= 0 && as < vbase) {
          ti.arr_set[as] = 1;
          uint8_t at = st[d - 3] == LT_FLT ? LT_ARRF : st[d - 3] == LT_INT ? LT_ARRI : hints[as];
          if (ti.ltype[as] == LT_UNK && (at == LT_ARRF || at == LT_ARRI)) changed |= TlvJoinSlot(&ti.ltype[as], at);
        }
        if (is >= 0 && is < vbase && ti.ltype[is] == LT_UNK) changed |= TlvJoinSlot(&ti.ltype[is], LT_INT);
        nxt[d - 3] = st[d - 3]; ncs[d - 3] = -1; nb1[d - 3] = -1; nb2[d - 3] = -1; nd = d - 2;
      } else if (op == OPCALL && d >= 2) {
        has_work = 1;
        int as = cs[d - 2];
        if (as >= 0 && as < vbase) {
          ti.arr_app[as] = 1;
          uint8_t at = st[d - 1] == LT_FLT ? LT_ARRF : st[d - 1] == LT_INT ? LT_ARRI : hints[as];
          if (ti.ltype[as] == LT_UNK && (at == LT_ARRF || at == LT_ARRI)) changed |= TlvJoinSlot(&ti.ltype[as], at);
        }
        nxt[d - 2] = (as >= 0 && as < vbase) ? ti.ltype[as] : LT_UNK;
        ncs[d - 2] = as; nb1[d - 2] = -1; nb2[d - 2] = -1; nd = d - 1;
      } else if (op == OPGETFIELD) {
        has_work = 1;
        int mk = TlvMapMethod(c, TlvU16(&code[k + 1]));
        int ms = cs[d - 1];
        if (ms >= 0 && ms < vbase) {
          changed |= TlvJoinSlot(&ti.ltype[ms], LT_MAP);
          if (mk == 1 || mk == 3) ti.map_mut[ms] = 1;
        }
        if (mk == 1) { nxt[d - 3] = LT_NULL; ncs[d - 3] = -1; nb1[d - 3] = -1; nb2[d - 3] = -1; nd = d - 2; }
        else if (mk == 2 || mk == 3) { nxt[d - 2] = LT_VAL; ncs[d - 2] = -1; nb1[d - 2] = -1; nb2[d - 2] = -1; nd = d - 1; }
        else { nxt[d - 2] = LT_BOOL; ncs[d - 2] = -1; nb1[d - 2] = -1; nb2[d - 2] = -1; nd = d - 1; }
        len += 2;
      } else if (op == OPJUMPIFFALSE && d >= 1) { nd = d - 1; }
      if (op == OPJUMP || op == OPJUMPIFFALSE) {
        int tgt = k + len + TlvI32(&code[k + 1]);
        if (tgt >= loop_ip && tgt < loop_end) {
          for (int j = 0; j < nd; j++) {
            int off = (tgt - loop_ip) * TLV_MAX_STK + j;
            stk[off] = TlvJoinTy(stk[off], nxt[j]);
            TlvMergeSlot(&csnap[off], ncs[j]);
            TlvMergeSlot(&bs1[off], nb1[j]);
            TlvMergeSlot(&bs2[off], nb2[j]);
          }
        }
        if (op == OPJUMP) { k += len; continue; }
      }
      if (k + len < loop_end) {
        for (int j = 0; j < nd; j++) {
          int off = (rel + len) * TLV_MAX_STK + j;
          stk[off] = TlvJoinTy(stk[off], nxt[j]);
          TlvMergeSlot(&csnap[off], ncs[j]);
          TlvMergeSlot(&bs1[off], nb1[j]);
          TlvMergeSlot(&bs2[off], nb2[j]);
        }
      }
      k += len;
    }
    if (!changed && pass >= 2) break;
  }
  free(bs1); free(bs2);

  if (!has_cmp || !has_work) { free(stk); free(csnap); return 0; }
  for (int s = 0; s < nslots; s++) {
    if (!ti.used[s]) continue;
    if (ti.sroa_fn[s] >= 0) { if (ti.sroa_fn_rd[s]) { free(stk); free(csnap); return 0; } continue; }
    uint8_t t = ti.ltype[s];
    if (t == LT_UNK || t == LT_CONF || t == LT_NULL) { free(stk); free(csnap); return 0; }
    if ((TlvIsArr(t) || t == LT_MAP) && ti.written[s]) { free(stk); free(csnap); return 0; }
    if (ti.arr_app[s] && (ti.arr_rd[s] || ti.arr_set[s])) { free(stk); free(csnap); return 0; }
  }
  for (int k = loop_ip; k < loop_end; ) {
    int d = depths[k], rel = k - loop_ip;
    if (d < 0) { k += AotGetInstrLen(code[k], (uint8_t *)&code[k]); continue; }
    int slen = 0, svs = 0, skind = 0;
    if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) { k += slen; continue; }
    uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    int *cs = &csnap[rel * TLV_MAX_STK];
    if (op == OPARRGET && (cs[d - 2] < 0 || cs[d - 2] >= vbase || !TlvIsArr(ti.ltype[cs[d - 2]]))) { free(stk); free(csnap); return 0; }
    if (op == OPARRSET && (cs[d - 2] < 0 || cs[d - 2] >= vbase || !TlvIsArr(ti.ltype[cs[d - 2]]))) { free(stk); free(csnap); return 0; }
    if (op == OPCALL && (cs[d - 2] < 0 || cs[d - 2] >= vbase || !TlvIsArr(ti.ltype[cs[d - 2]]))) { free(stk); free(csnap); return 0; }
    if (op == OPGETFIELD) {
      if (cs[d - 1] < 0 || cs[d - 1] >= vbase || ti.ltype[cs[d - 1]] != LT_MAP) { free(stk); free(csnap); return 0; }
      len += 2;
    }
    k += len;
  }

  // Detect unit counters (outer + nested), square-bounded counters, and additive-step counters.
  int ctr_const_ips[TLV_MAX_SLOTS][4];
  memset(ctr_const_ips, -1, sizeof(ctr_const_ips));
  uint8_t ctr_is_sq_hdr[TLV_MAX_SLOTS];
  memset(ctr_is_sq_hdr, 0, sizeof(ctr_is_sq_hdr));
  for (int k = loop_ip; k < loop_end; ) {
    int slen = 0, svs = 0, skind = 0;
    if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) { k += slen; continue; }
    uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (op == OPSTORE) {
      int s = (int)TlvU16(&code[k + 1]);
      if (s < vbase && ti.ltype[s] == LT_INT) {
        int inc1 = (k >= loop_ip + 13 && code[k - 13] == OPLOAD && (int)TlvU16(&code[k - 12]) == s && code[k - 10] == OPPUSHINT && TlvI64(&code[k - 9]) == 1 && code[k - 1] == OPADD);
        int inc2 = (k >= loop_ip + 14 && code[k - 14] == OPLOAD && (int)TlvU16(&code[k - 13]) == s && code[k - 11] == OPPUSHINT && TlvI64(&code[k - 10]) == 1 && code[k - 2] == OPADD && code[k - 1] == OPDUP);
        int cst = (k >= loop_ip + 9 && code[k - 9] == OPPUSHINT && TlvI64(&code[k - 8]) >= 0 && TlvI64(&code[k - 8]) <= 1048576LL);
        int sinc1 = (!inc1 && k >= loop_ip + 7 && code[k - 7] == OPLOAD && (int)TlvU16(&code[k - 6]) == s && code[k - 4] == OPLOAD && code[k - 1] == OPADD);
        int sinc2 = (!inc2 && k >= loop_ip + 8 && code[k - 8] == OPLOAD && (int)TlvU16(&code[k - 7]) == s && code[k - 5] == OPLOAD && code[k - 2] == OPADD && code[k - 1] == OPDUP);
        int sqinit = (k >= loop_ip + 7 && code[k - 7] == OPLOAD && code[k - 4] == OPLOAD && TlvU16(&code[k - 6]) == TlvU16(&code[k - 3]) && code[k - 1] == OPMUL);
        if (inc1 || inc2) {
          ti.ctr_inc_cnt[s]++;
          ti.ctr_inc_ip[s] = k - (inc1 ? 13 : 14);
          ti.ctr_inc_add_ip[s] = k - (inc1 ? 1 : 2);
        } else if (cst) {
          if (ti.ctr_const_cnt[s] < 4) ctr_const_ips[s][ti.ctr_const_cnt[s]] = k - 9;
          ti.ctr_const_cnt[s]++;
        } else if (sinc1 || sinc2) {
          int stp = (int)TlvU16(&code[k - (sinc1 ? 3 : 4)]);
          ti.sctr_inc_cnt[s]++;
          ti.sctr_step[s] = stp;
          ti.ctr_inc_ip[s] = k - (sinc1 ? 7 : 8);
          ti.ctr_inc_add_ip[s] = k - (sinc1 ? 1 : 2);
          ti.ctr_nonconst[s]++;
        } else {
          ti.ctr_nonconst[s]++;
          if (sqinit) { ti.sctr_init_sq[s] = (int)TlvU16(&code[k - 6]); ti.sctr_init_cnt[s]++; ti.sctr_init_ip[s] = k; }
        }
      }
    }
    if (op == OPLOAD && k + 12 <= loop_end && code[k + 3] == OPLOAD && code[k + 6] == OPLT && code[k + 7] == OPJUMPIFFALSE) {
      int cs = (int)TlvU16(&code[k + 1]), bs = (int)TlvU16(&code[k + 4]);
      if (cs < vbase && bs < vbase && ti.ltype[cs] == LT_INT && ti.ltype[bs] == LT_INT && !ti.written[bs]) {
        if (ti.ctr_bound[cs] >= 0 && ti.ctr_bound[cs] != bs) ti.ctr_bad[cs] = 1;
        ti.ctr_bound[cs] = bs;
        ti.ctr_hdr_cnt[cs]++;
        ti.ctr_hdr_ip[cs] = k;
        ti.ctr_exit_ip[cs] = k + 12 + TlvI32(&code[k + 8]);
      }
    } else if (op == OPLOAD && k + 16 <= loop_end && code[k + 3] == OPLOAD &&
               TlvU16(&code[k + 1]) == TlvU16(&code[k + 4]) && code[k + 6] == OPMUL &&
               code[k + 7] == OPLOAD && code[k + 10] == OPLT && code[k + 11] == OPJUMPIFFALSE) {
      int cs = (int)TlvU16(&code[k + 1]), bs = (int)TlvU16(&code[k + 8]);
      if (cs < vbase && bs < vbase && ti.ltype[cs] == LT_INT && ti.ltype[bs] == LT_INT && !ti.written[bs]) {
        if (ti.ctr_bound[cs] >= 0 && ti.ctr_bound[cs] != bs) ti.ctr_bad[cs] = 1;
        ti.ctr_bound[cs] = bs;
        ti.ctr_hdr_cnt[cs]++;
        ti.ctr_hdr_ip[cs] = k;
        ti.ctr_exit_ip[cs] = k + 16 + TlvI32(&code[k + 12]);
        ctr_is_sq_hdr[cs] = 1;
      }
    }
    if (op == OPGETFIELD) len += 2;
    k += len;
  }
  for (int s = 0; s < vbase; s++) {
    if (ti.ctr_bad[s] || ti.ctr_hdr_cnt[s] != 1 || ti.ctr_bound[s] < 0) continue;
    if (!TlvCtrDomClean(code, loop_ip, loop_end, ti.ctr_hdr_ip[s], ti.ctr_inc_ip[s], ti.ctr_exit_ip[s])) continue;
    int cst_in = 0;
    for (int q = 0; q < ti.ctr_const_cnt[s] && q < 4; q++)
      if (ctr_const_ips[s][q] > ti.ctr_hdr_ip[s] && ctr_const_ips[s][q] < ti.ctr_inc_ip[s]) cst_in = 1;
    if (cst_in) continue;
    if (ti.ctr_inc_cnt[s] == 1 && ti.ctr_nonconst[s] == 0) {
      if (ctr_is_sq_hdr[s]) ti.is_sq_ctr[s] = 1;
      else ti.is_ctr[s] = 1;
    } else if (ti.sctr_inc_cnt[s] == 1 && ti.ctr_inc_cnt[s] == 0 && ti.ctr_nonconst[s] == 2 &&
               ti.sctr_init_cnt[s] == 1 && ti.ctr_const_cnt[s] == 0 && ti.sctr_step[s] >= 0 &&
               ti.sctr_step[s] < vbase && ti.sctr_step[s] == ti.sctr_init_sq[s] &&
               !(ti.sctr_init_ip[s] > ti.ctr_hdr_ip[s] && ti.sctr_init_ip[s] < ti.ctr_exit_ip[s]) &&
               (ti.is_ctr[ti.sctr_step[s]] || ti.is_sq_ctr[ti.sctr_step[s]]) &&
               ti.ctr_bound[ti.sctr_step[s]] == ti.ctr_bound[s] &&
               !(ti.ctr_inc_ip[ti.sctr_step[s]] >= ti.ctr_hdr_ip[s] && ti.ctr_inc_ip[ti.sctr_step[s]] < ti.ctr_exit_ip[s])) {
      ti.is_sctr[s] = 1;
    }
  }

  int ik[TLV_MAX_STK], ia[TLV_MAX_STK], ib[TLV_MAX_STK], isp = 0;
  memset(ik, 0, sizeof(ik)); memset(ia, 0, sizeof(ia)); memset(ib, 0, sizeof(ib));
  uint8_t k_noovf[TLV_MAX_LEN + 1], k_bce[TLV_MAX_LEN + 1];
  memset(k_noovf, 0, sizeof(k_noovf)); memset(k_bce, 0, sizeof(k_bce));
  for (int s = 0; s < vbase; s++) {
    if ((ti.is_ctr[s] || ti.is_sq_ctr[s] || ti.is_sctr[s]) && ti.ctr_inc_add_ip[s] >= loop_ip && ti.ctr_inc_add_ip[s] < loop_end)
      k_noovf[ti.ctr_inc_add_ip[s] - loop_ip] = 1;
    if (ti.is_sq_ctr[s] && ti.ctr_hdr_ip[s] + 6 < loop_end)
      k_noovf[ti.ctr_hdr_ip[s] + 6 - loop_ip] = 1;
  }
  for (int k = loop_ip; k < loop_end; ) {
    int rel = k - loop_ip, d = depths[k];
    int slen = 0, svs = 0, skind = 0;
    if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) {
      if (skind == 2 && isp < TLV_MAX_STK) ik[isp++] = IDX_NONE;
      else if (skind == 4 && isp >= 1) isp--;
      k += slen; continue;
    }
    uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (op == OPLOAD && isp < TLV_MAX_STK) {
      int s = (int)TlvU16(&code[k + 1]);
      if (s < vbase && TlvCtrActiveAt(&ti, s, k)) { ik[isp] = IDX_CTR; ia[isp] = s; ib[isp] = ti.ctr_bound[s]; }
      else if (s < vbase && ti.var_idx_k[s] && ti.var_idx_k[s] == IDX_CTR && TlvCtrActiveAt(&ti, ti.var_idx_b[s], k)) {
        ik[isp] = IDX_CTR; ia[isp] = s; ib[isp] = ti.ctr_bound[ti.var_idx_b[s]];
      } else if (s < vbase && ti.var_idx_k[s] == IDX_LIN2) {
        ik[isp] = IDX_LIN2; ia[isp] = s; ib[isp] = ti.var_idx_b[s];
      } else { ik[isp] = IDX_VAR; ia[isp] = s; ib[isp] = 0; }
      isp++;
    } else if (op == OPPUSHINT && isp < TLV_MAX_STK) {
      int64_t cv = TlvI64(&code[k + 1]);
      ik[isp] = (cv != 0 && cv > -2000000000LL && cv < 2000000000LL) ? IDX_CONST : IDX_NONE;
      ia[isp] = (int)cv; ib[isp] = (cv == 1) ? 1 : 0; isp++;
    } else if (op == OPMUL && isp >= 2) {
      if (ik[isp - 2] == IDX_CTR && ik[isp - 1] == IDX_VAR && ia[isp - 1] == ib[isp - 2]) {
        ik[isp - 2] = IDX_MUL; k_noovf[rel] = 1;
        if (ib[isp - 2] >= 0 && ib[isp - 2] < vbase) ti.bound_4k[ib[isp - 2]] = 1;
      } else if (ik[isp - 2] == IDX_CTR && ik[isp - 1] == IDX_CTR && ia[isp - 2] == ia[isp - 1] &&
                 ia[isp - 2] >= 0 && ia[isp - 2] < vbase && ti.is_sq_ctr[ia[isp - 2]]) {
        k_noovf[rel] = 1; ik[isp - 2] = IDX_NONE;
      } else if (ik[isp - 2] == IDX_CTR && ik[isp - 1] == IDX_CONST) {
        int cs = ia[isp - 2]; int64_t av = ia[isp - 1] < 0 ? -(int64_t)ia[isp - 1] : (int64_t)ia[isp - 1];
        if (av > ti.ctr_mul_max[cs]) ti.ctr_mul_max[cs] = av;
        k_noovf[rel] = 1; ik[isp - 2] = IDX_NONE;
      } else ik[isp - 2] = IDX_NONE;
      isp--;
    } else if (op == OPADD && isp >= 2) {
      if (ik[isp - 2] == IDX_MUL && ik[isp - 1] == IDX_CTR && ib[isp - 2] == ib[isp - 1]) {
        ik[isp - 2] = IDX_LIN2; k_noovf[rel] = 1;
      } else if (ik[isp - 2] == IDX_CTR && ik[isp - 1] == IDX_CONST && ib[isp - 1] == 1) {
        k_noovf[rel] = 1; ik[isp - 2] = IDX_NONE;
      } else ik[isp - 2] = IDX_NONE;
      isp--;
    } else if (op == OPSTORE && isp >= 1) {
      int s = (int)TlvU16(&code[k + 1]);
      if (s < vbase && ik[isp - 1] == IDX_LIN2) {
        ti.var_idx_k[s] = IDX_LIN2; ti.var_idx_b[s] = ib[isp - 1];
      } else if (s < vbase) { ti.var_idx_k[s] = IDX_NONE; }
      isp--;
    } else if (op == OPARRGET && isp >= 2 && d >= 2) {
      TlvRecBce(&ti, csnap[rel * TLV_MAX_STK + d - 2], ik[isp - 1], ib[isp - 1], vbase, rel, k_bce);
      ik[isp - 2] = IDX_NONE; isp--;
    } else if (op == OPARRSET && isp >= 3 && d >= 3) {
      TlvRecBce(&ti, csnap[rel * TLV_MAX_STK + d - 2], ik[isp - 1], ib[isp - 1], vbase, rel, k_bce);
      ik[isp - 3] = IDX_NONE; isp -= 2;
    } else if (op == OPGETFIELD) {
      uint8_t argc = code[k + len + 1]; len += 2;
      isp = (isp >= argc + 1) ? (isp - argc) : 1;
      if (isp > 0) ik[isp - 1] = IDX_NONE;
    } else {
      int eff = AotGetStackEffect(op, (uint8_t *)&code[k]);
      isp += eff; if (isp < 0 || isp >= TLV_MAX_STK) isp = 0; else if (eff > 0 && isp > 0) ik[isp - 1] = IDX_NONE;
    }
    if (op == OPJUMP || op == OPJUMPIFFALSE) isp = 0;
    k += len;
  }

  int sole_ctr = -1, n_ctrs = 0, has_inner_br = 0, has_any_nonint = 0;
  for (int s = 0; s < vbase; s++) if (ti.is_ctr[s] || ti.is_sq_ctr[s] || ti.is_sctr[s]) { sole_ctr = s; n_ctrs++; }
  for (int s = 0; s < nslots; s++) {
    if (!ti.used[s] || ti.sroa_fn[s] >= 0) continue;
    if (ti.ltype[s] != LT_INT) has_any_nonint = 1;
  }
  for (int k = loop_ip + 12; k < loop_end - 5; ) {
    int slen = 0, svs = 0, skind = 0;
    if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) { k += slen; continue; }
    uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (op == OPJUMP || op == OPJUMPIFFALSE) has_inner_br = 1;
    if (op == OPGETFIELD) len += 2;
    k += len;
  }
  int app_res_ok = (n_ctrs == 1 && sole_ctr >= 0 && ti.is_ctr[sole_ctr] && !has_inner_br &&
                    code[loop_ip] == OPLOAD && (int)TlvU16(&code[loop_ip + 1]) == sole_ctr &&
                    code[loop_ip + 6] == OPLT && code[loop_ip + 7] == OPJUMPIFFALSE &&
                    loop_ip + 12 + TlvI32(&code[loop_ip + 8]) == loop_end);
  int64_t int_rng_scale = 0, int_rng_const = 1;
  int int_rng_ok = (app_res_ok && !has_any_nonint);
  if (int_rng_ok) {
    int64_t sc[TLV_MAX_STK], vc[TLV_MAX_SLOTS]; uint32_t am[TLV_MAX_STK]; int ui[TLV_MAX_STK], sp2 = 0, vw[TLV_MAX_SLOTS];
    memset(sc, 0, sizeof(sc)); memset(vc, 0, sizeof(vc)); memset(am, 0, sizeof(am)); memset(ui, 0, sizeof(ui)); memset(vw, 0, sizeof(vw));
    for (int k = loop_ip + 12; k < loop_end - 5 && int_rng_ok; ) {
      int slen = 0, svs = 0, skind = 0;
      if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) {
        if (skind == 1) { for (int q = 0; q < sr.fc[svs]; q++) { int v = TlvVSlot(&sr, svs, q); vc[v] = 0; vw[v] = 1; } }
        else if (skind == 5) { }
        else if (skind == 2 && sp2 < TLV_MAX_STK) { sc[sp2] = vw[svs] ? vc[svs] : 1; am[sp2] = ti.rbw[svs] && svs < 32 ? (1U << svs) : 0; ui[sp2] = 0; sp2++; }
        else if (skind == 4 && sp2 >= 1) { vc[svs] = sc[--sp2]; vw[svs] = 1; }
        k += slen; continue;
      }
      uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
      if (op == OPPUSHINT && sp2 < TLV_MAX_STK) {
        int64_t v = TlvI64(&code[k + 1]), av = v < 0 ? -v : v;
        if (av > 1000000LL) int_rng_ok = 0; else { sc[sp2] = av ? av : 1; if (av > int_rng_const) int_rng_const = av; am[sp2] = 0; ui[sp2] = 0; sp2++; }
      } else if (op == OPLOAD && sp2 < TLV_MAX_STK) {
        int s = (int)TlvU16(&code[k + 1]);
        if (s == sole_ctr) { sc[sp2] = 1; am[sp2] = 0; ui[sp2] = 1; }
        else if (vw[s] && !ti.rbw[s]) { sc[sp2] = vc[s]; am[sp2] = 0; ui[sp2] = 0; }
        else { sc[sp2] = 0; am[sp2] = (s < 32 && ti.rbw[s]) ? (1U << s) : 0xFFFFFFFFU; ui[sp2] = 2; }
        sp2++;
      } else if (op == OPSTORE && sp2 >= 1) {
        int s = (int)TlvU16(&code[k + 1]); sp2--;
        if (s != sole_ctr) { if (am[sp2] & ~((s < 32) ? (1U << s) : 0U)) int_rng_ok = 0; vc[s] = sc[sp2]; vw[s] = 1; }
      } else if (op == OPDUP && sp2 >= 1 && sp2 < TLV_MAX_STK) { sc[sp2] = sc[sp2-1]; am[sp2] = am[sp2-1]; ui[sp2] = ui[sp2-1]; sp2++; }
      else if ((op == OPPOP || op == OP_STATIC_RELEASE) && sp2 >= 1) sp2--;
      else if ((op == OPADD || op == OPSUB) && sp2 >= 2) {
        if (am[sp2-2] & am[sp2-1]) int_rng_ok = 0;
        sc[sp2-2] = sc[sp2-2] + sc[sp2-1] + 2; am[sp2-2] |= am[sp2-1]; ui[sp2-2] = 0;
        if (sc[sp2-2] > 1000000LL) int_rng_ok = 0; else if (sc[sp2-2] > int_rng_scale) int_rng_scale = sc[sp2-2];
        sp2--;
      } else if (op == OPMUL && sp2 >= 2) {
        if (sc[sp2-2] > 1000 || sc[sp2-1] > 1000 || am[sp2-2] || am[sp2-1]) int_rng_ok = 0;
        else { sc[sp2-2] *= sc[sp2-1]; am[sp2-2] = 0; ui[sp2-2] = 0; if (sc[sp2-2] > int_rng_scale) int_rng_scale = sc[sp2-2]; }
        sp2--;
      } else if ((op == OPBITXOR || op == OPBITAND || op == OPBITOR) && sp2 >= 2) {
        if (am[sp2-2] || am[sp2-1]) int_rng_ok = 0;
        int64_t mx = sc[sp2-2] > sc[sp2-1] ? sc[sp2-2] : sc[sp2-1];
        sc[sp2-2] = mx * 2 + 2; am[sp2-2] = 0; ui[sp2-2] = 0;
        if (sc[sp2-2] > 1000000LL) int_rng_ok = 0; else if (sc[sp2-2] > int_rng_scale) int_rng_scale = sc[sp2-2];
        sp2--;
      } else int_rng_ok = 0;
      k += len;
    }
    if (int_rng_ok && int_rng_scale > 0) {
      for (int k = loop_ip + 12; k < loop_end - 5; ) {
        int slen = 0, svs = 0, skind = 0;
        if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) { k += slen; continue; }
        uint8_t op = code[k]; if (op == OPADD || op == OPSUB || op == OPMUL) k_noovf[k - loop_ip] = 1;
        k += AotGetInstrLen(op, (uint8_t *)&code[k]);
      }
    } else int_rng_ok = 0;
  }

  fprintf(f, "    {\n        if (AKS_LIKELY(");
  int gf = 1;
  for (int s = 0; s < nslots; s++) {
    if (!ti.used[s] || ti.sroa_fn[s] >= 0) continue;
    uint8_t t = ti.ltype[s];
    if (!ti.rbw[s] && !TlvIsArr(t) && t != LT_MAP) continue;
    char nm[64]; TlvSlotName(&sr, s, nm, sizeof(nm));
    if (t == LT_INT) fprintf(f, "%s((%s >> 48) == 0xFFF1ULL)", gf ? "" : " & ", nm);
    else if (t == LT_FLT) fprintf(f, "%s((%s < VALFLOATLIMIT) & ((%s & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL))", gf ? "" : " & ", nm, nm);
    else if (t == LT_BOOL) fprintf(f, "%s((%s >> 48) == 0xFFF2ULL)", gf ? "" : " & ", nm);
    else if (TlvIsArr(t)) fprintf(f, "%s((%s >> 48) == 0xFFF5ULL)", gf ? "" : " & ", nm);
    else if (t == LT_MAP) fprintf(f, "%s((%s >> 48) == 0xFFF6ULL)", gf ? "" : " & ", nm);
    else continue;
    gf = 0;
  }
  if (gf) fprintf(f, "1");
  fprintf(f, ")) {\n");

  for (int s = 0; s < nslots; s++) {
    if (!ti.used[s] || ti.sroa_fn[s] >= 0) continue;
    char nm[64]; TlvSlotName(&sr, s, nm, sizeof(nm)); uint8_t t = ti.ltype[s];
    if (t == LT_INT) { if (ti.rbw[s]) fprintf(f, "            int64_t _li_%d = valtoint(%s);\n", s, nm); else fprintf(f, "            int64_t _li_%d = 0;\n", s); }
    else if (t == LT_FLT) { fprintf(f, "            double _lf_%d = 0.0;\n", s); if (ti.rbw[s]) fprintf(f, "            { union { uint64_t u; double d; } _fu; _fu.u = %s; _lf_%d = _fu.d; }\n", nm, s); }
    else if (t == LT_BOOL) { if (ti.rbw[s]) fprintf(f, "            int _lb_%d = (int)(%s & 1);\n", s, nm); else fprintf(f, "            int _lb_%d = 0;\n", s); }
    else if (t == LT_VAL) { if (ti.rbw[s]) fprintf(f, "            AKSValue _lv_%d = aks_fast_valcopy(%s);\n", s, nm); else fprintf(f, "            AKSValue _lv_%d = valnull();\n", s); }
    else if (TlvIsArr(t)) fprintf(f, "            AKSArray *_aa_%d = (AKSArray *)(uintptr_t)(%s & 0x0000FFFFFFFFFFFFULL);\n", s, nm);
    else if (t == LT_MAP) fprintf(f, "            AKSStruct *_ms_%d = valtoobj(%s);\n", s, nm);
  }

  fprintf(f, "            if (AKS_LIKELY(1");
  for (int s = 0; s < nslots; s++) {
    if (!ti.used[s]) continue;
    uint8_t t = ti.ltype[s];
    if (TlvIsArr(t)) {
      fprintf(f, " && _aa_%d && !_aa_%d->invalidated && _aa_%d->count <= 1048576", s, s, s);
      if (ti.arr_app[s]) fprintf(f, " && !_aa_%d->isslice && !_aa_%d->has_slices && !_aa_%d->arena", s, s, s);
      if (!ti.bce_bad[s] && ti.bce_ctr[s] && !ti.arr_app[s])
        fprintf(f, " && _li_%d >= 0 && _li_%d <= (int64_t)_aa_%d->count", ti.bce_bound[s], ti.bce_bound[s], s);
      if (!ti.bce_bad[s] && ti.bce_lin2[s] && !ti.arr_app[s])
        fprintf(f, " && _li_%d >= 0 && _li_%d <= 4096 && _li_%d * _li_%d <= (int64_t)_aa_%d->count",
                ti.bce_lbound[s], ti.bce_lbound[s], ti.bce_lbound[s], ti.bce_lbound[s], s);
    } else if (t == LT_MAP) {
      fprintf(f, " && _ms_%d && !_ms_%d->invalidated && _ms_%d->native_free == aot_map_free && _ms_%d->native_data", s, s, s, s);
    }
    if (ti.used[s] && ti.ltype[s] == LT_INT && ti.rbw[s] && int_rng_ok && s != sole_ctr && s != ti.ctr_bound[sole_ctr])
      fprintf(f, " && _li_%d >= -1000000000LL && _li_%d <= 1000000000LL", s, s);
    if (ti.is_ctr[s] || ti.is_sq_ctr[s] || ti.is_sctr[s]) {
      fprintf(f, " && _li_%d >= 0 && _li_%d <= 1048576", ti.ctr_bound[s], ti.ctr_bound[s]);
      if (ti.rbw[s]) {
        if (ti.is_sq_ctr[s]) fprintf(f, " && _li_%d >= 0 && _li_%d <= 1048576", s, s);
        else fprintf(f, " && _li_%d >= 0", s);
      }
      if (ti.bound_4k[ti.ctr_bound[s]]) fprintf(f, " && _li_%d <= 4096", ti.ctr_bound[s]);
      if (ti.ctr_mul_max[s] > 1)
        fprintf(f, " && _li_%d <= %lldLL", ti.ctr_bound[s], (long long)(140737488355327LL / ti.ctr_mul_max[s]));
      if (int_rng_ok && s == sole_ctr)
        fprintf(f, " && (uint64_t)_li_%d * (uint64_t)_li_%d <= %lluULL", ti.ctr_bound[s], ti.ctr_bound[s],
                (unsigned long long)(70368744177663ULL / (uint64_t)(int_rng_scale + int_rng_const + 4)));
    }
  }
  for (int p = 0; p < nslots; p++) {
    if (!ti.used[p] || !TlvIsArr(ti.ltype[p]) || !(ti.arr_set[p] || ti.arr_app[p])) continue;
    for (int q = 0; q < nslots; q++) {
      if (p == q || !ti.used[q] || !TlvIsArr(ti.ltype[q])) continue;
      if (ti.arr_app[p] || ti.arr_app[q]) fprintf(f, " && _aa_%d != _aa_%d", p, q);
      else fprintf(f, " && _aa_%d != _aa_%d && (((uintptr_t)_aa_%d->items + (size_t)_aa_%d->count * 8ULL <= (uintptr_t)_aa_%d->items) || ((uintptr_t)_aa_%d->items + (size_t)_aa_%d->count * 8ULL <= (uintptr_t)_aa_%d->items))",
                   p, q, p, p, q, q, q, p);
    }
  }
  fprintf(f, ")) {\n");

  int any_scan = 0;
  for (int s = 0; s < nslots; s++) if (ti.used[s] && TlvIsArr(ti.ltype[s]) && !ti.arr_app[s]) any_scan = 1;
  if (any_scan) {
    fprintf(f, "                uint64_t _abad = 0;\n");
    for (int s = 0; s < nslots; s++) {
      if (!ti.used[s] || !TlvIsArr(ti.ltype[s]) || ti.arr_app[s]) continue;
      if (ti.ltype[s] == LT_ARRF)
        fprintf(f, "                if (_aa_%d->homog_kind != 1) { uint64_t _ab = 0; for (int64_t _q = 0; _q < _aa_%d->count; _q++) _ab |= ((_aa_%d->items[_q] & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL); if (!_ab && !_aa_%d->isslice && !_aa_%d->has_slices) _aa_%d->homog_kind = 1; _abad |= _ab; }\n", s, s, s, s, s, s);
      else
        fprintf(f, "                if (_aa_%d->homog_kind != 2) { uint64_t _ab = 0; for (int64_t _q = 0; _q < _aa_%d->count; _q++) _ab |= ((_aa_%d->items[_q] >> 48) != 0xFFF1ULL); if (!_ab && !_aa_%d->isslice && !_aa_%d->has_slices) _aa_%d->homog_kind = 2; _abad |= _ab; }\n", s, s, s, s, s, s);
    }
    fprintf(f, "                if (AKS_LIKELY(!_abad)) {\n");
  }

  for (int s = 0; s < nslots; s++) {
    if (!ti.used[s]) continue;
    if (ti.ltype[s] == LT_ARRF) {
      int mut = ti.arr_set[s] || ti.arr_app[s];
      fprintf(f, "                %sdouble * __restrict _ap_%d = (%sdouble *)_aa_%d->items; int64_t _ac_%d = _aa_%d->count, _acap_%d = _aa_%d->capacity, _ac0_%d = _aa_%d->count; uint8_t _hinit_%d = _aa_%d->homog_kind;\n",
              mut ? "" : "const ", s, mut ? "" : "const ", s, s, s, s, s, s, s, s, s);
      fprintf(f, "                (void)_ac_%d; (void)_acap_%d; (void)_ac0_%d; (void)_hinit_%d;\n", s, s, s, s);
    } else if (ti.ltype[s] == LT_ARRI) {
      int mut = ti.arr_set[s] || ti.arr_app[s];
      fprintf(f, "                %suint64_t * __restrict _ap_%d = (%suint64_t *)_aa_%d->items; int64_t _ac_%d = _aa_%d->count, _acap_%d = _aa_%d->capacity, _ac0_%d = _aa_%d->count; uint8_t _hinit_%d = _aa_%d->homog_kind;\n",
              mut ? "" : "const ", s, mut ? "" : "const ", s, s, s, s, s, s, s, s, s);
      fprintf(f, "                (void)_ac_%d; (void)_acap_%d; (void)_ac0_%d; (void)_hinit_%d;\n", s, s, s, s);
    } else if (ti.ltype[s] == LT_MAP) {
      fprintf(f, "                AOTNativeHashMap *_hm_%d = (AOTNativeHashMap *)_ms_%d->native_data;\n", s, s);
      fprintf(f, "                AOTMapEntry *_ent_%d = _hm_%d->entries; uint8_t *_st_%d = _hm_%d->states; uint32_t _mask_%d = (uint32_t)(_hm_%d->cap - 1);\n", s, s, s, s, s, s);
      fprintf(f, "                int _hcnt_%d = _hm_%d->count, _htom_%d = _hm_%d->tombed, _hcap_%d = _hm_%d->cap;\n", s, s, s, s, s, s);
      fprintf(f, "                (void)_hcnt_%d; (void)_htom_%d; (void)_hcap_%d;\n", s, s, s);
    }
  }
  int maxd = 8;
  for (int k = loop_ip; k < loop_end; k++) if (depths[k] + 4 > maxd) maxd = depths[k] + 4;
  if (maxd > TLV_MAX_STK) maxd = TLV_MAX_STK;
  int64_t cpos[TLV_MAX_STK]; uint8_t nn[TLV_MAX_STK];
  memset(cpos, 0, sizeof(cpos)); memset(nn, 0, sizeof(nn));
  for (int s = 0; s < nslots; s++) {
    if (app_res_ok && ti.used[s] && ti.arr_app[s] && sole_ctr >= 0) {
      int sb = ti.ctr_bound[sole_ctr];
      fprintf(f, "                if (_li_%d > _li_%d && _ac_%d + (_li_%d - _li_%d) > _acap_%d) { int _nc = (int)(_ac_%d + (_li_%d - _li_%d)); AKSValue *_ni = (AKSValue *)realloc(_aa_%d->items, (size_t)_nc * sizeof(AKSValue)); if (AKS_UNLIKELY(!_ni)) { _dip = %d; goto tdeopt_%d; } _aa_%d->items = _ni; _aa_%d->capacity = _nc; _ap_%d = (%s *)_ni; _acap_%d = _nc; }\n",
              sb, sole_ctr, s, sb, sole_ctr, s, s, sb, sole_ctr, s, loop_ip, loop_ip, s, s, s, ti.ltype[s] == LT_ARRF ? "double" : "uint64_t", s);
    }
  }
  for (int j = 0; j < maxd; j++)
    fprintf(f, "                int64_t _ri%d = 0; double _rf%d = 0.0; int _rb%d = 0; AKSValue _rv%d = valnull(); (void)_ri%d; (void)_rf%d; (void)_rb%d; (void)_rv%d;\n", j, j, j, j, j, j, j, j);
  fprintf(f, "                int _dip = %d; (void)_dip;\n", loop_ip);

  int cur_dip = loop_ip;
  for (int k = loop_ip; k < loop_end; ) {
    int d = depths[k], rel = k - loop_ip;
    if (d < 0) { k += AotGetInstrLen(code[k], (uint8_t *)&code[k]); continue; }
    fprintf(f, "tloop_%d_%d:\n", loop_ip, k);
    if (d == 0) cur_dip = k;
    uint8_t *st = &stk[rel * TLV_MAX_STK]; int *cs = &csnap[rel * TLV_MAX_STK];
    int slen = 0, svs = 0, skind = 0;
    if (TlvMatchSroa(code, k, loop_end, is_jt, &sr, &slen, &svs, &skind)) {
      if (skind == 1) { for (int q = 0; q < sr.fc[svs]; q++) { int vs = TlvVSlot(&sr, svs, q); if (ti.sroa_fn[vs] < 0) fprintf(f, "                _li_%d = 0;\n", vs); } }
      else if (skind == 5) { }
      else if (skind == 2) {
        uint8_t t = ti.ltype[svs];
        if (t == LT_INT) fprintf(f, "                _ri%d = _li_%d;\n", d, svs);
        else if (t == LT_FLT) fprintf(f, "                _rf%d = _lf_%d;\n", d, svs);
        else if (t == LT_BOOL) fprintf(f, "                _rb%d = _lb_%d;\n", d, svs);
        else if (t == LT_VAL) fprintf(f, "                _rv%d = aks_fast_valcopy(_lv_%d);\n", d, svs);
      } else if (skind == 4 && d >= 1) {
        uint8_t t = ti.ltype[svs];
        if (t == LT_INT) fprintf(f, "                _li_%d = _ri%d;\n", svs, d - 1);
        else if (t == LT_FLT) fprintf(f, "                _lf_%d = _rf%d;\n", svs, d - 1);
        else if (t == LT_BOOL) fprintf(f, "                _lb_%d = _rb%d;\n", svs, d - 1);
        else if (t == LT_VAL) fprintf(f, "                aks_fast_drop(_lv_%d); _lv_%d = _rv%d; _rv%d = valnull();\n", svs, svs, d - 1, d - 1);
      }
      k += slen; continue;
    }
    uint8_t op = code[k]; int len = AotGetInstrLen(op, (uint8_t *)&code[k]);
    if (op == OPPUSHINT) { int64_t cv = TlvI64(&code[k + 1]); fprintf(f, "                _ri%d = %lldLL;\n", d, (long long)cv); if (d < TLV_MAX_STK) { cpos[d] = (cv > 0 && cv <= 1000000LL) ? cv : 0; nn[d] = (cv >= 0 && cv <= 1000LL) ? 2 : 0; } }
    else if (op == OPPUSHFLOAT) { uint64_t b = (uint64_t)TlvI64(&code[k + 1]); double dv = 0.0; memcpy(&dv, &b, sizeof(dv)); fprintf(f, "                _rf%d = %.17g;\n", d, dv); }
    else if (op == OPPUSHBOOL) fprintf(f, "                _rb%d = %d;\n", d, code[k + 1] ? 1 : 0);
    else if (op == OPPUSHNULL) fprintf(f, "                _rv%d = valnull();\n", d);
    else if (op == OPLOAD) {
      int s = (int)TlvU16(&code[k + 1]); uint8_t t = ti.ltype[s];
      if (t == LT_INT) { fprintf(f, "                _ri%d = _li_%d;\n", d, s); if (d < TLV_MAX_STK) { cpos[d] = 0; nn[d] = ((ti.is_ctr[s] || ti.is_sq_ctr[s] || ti.is_sctr[s]) && ti.ctr_mul_max[s] <= 1000LL) ? 1 : 0; } }
      else if (t == LT_FLT) fprintf(f, "                _rf%d = _lf_%d;\n", d, s);
      else if (t == LT_BOOL) fprintf(f, "                _rb%d = _lb_%d;\n", d, s);
      else if (t == LT_VAL) fprintf(f, "                _rv%d = aks_fast_valcopy(_lv_%d);\n", d, s);
    } else if (op == OPSTORE && d >= 1) {
      int s = (int)TlvU16(&code[k + 1]); uint8_t t = ti.ltype[s];
      if (t == LT_INT) fprintf(f, "                _li_%d = _ri%d;\n", s, d - 1);
      else if (t == LT_FLT) fprintf(f, "                _lf_%d = _rf%d;\n", s, d - 1);
      else if (t == LT_BOOL) fprintf(f, "                _lb_%d = _rb%d;\n", s, d - 1);
      else if (t == LT_VAL) fprintf(f, "                aks_fast_drop(_lv_%d); _lv_%d = _rv%d; _rv%d = valnull();\n", s, s, d - 1, d - 1);
    } else if (op == OPDUP && d >= 1) {
      uint8_t t = st[d - 1];
      if (t == LT_INT) fprintf(f, "                _ri%d = _ri%d;\n", d, d - 1);
      else if (t == LT_FLT) fprintf(f, "                _rf%d = _rf%d;\n", d, d - 1);
      else if (t == LT_BOOL) fprintf(f, "                _rb%d = _rb%d;\n", d, d - 1);
      else if (t == LT_VAL) fprintf(f, "                _rv%d = aks_fast_valcopy(_rv%d);\n", d, d - 1);
    } else if ((op == OPPOP || op == OP_STATIC_RELEASE) && d >= 1) {
      if (st[d - 1] == LT_VAL) fprintf(f, "                aks_fast_drop(_rv%d); _rv%d = valnull();\n", d - 1, d - 1);
    } else if (op == OPNEG && d >= 1) {
      if (st[d - 1] == LT_FLT) fprintf(f, "                _rf%d = -_rf%d;\n", d - 1, d - 1);
      else fprintf(f, "                if (AKS_UNLIKELY(_ri%d <= -140737488355328LL)) { _dip = %d; goto tdeopt_%d; } _ri%d = -_ri%d;\n", d - 1, cur_dip, loop_ip, d - 1, d - 1);
    } else if ((op == OPINC || op == OPDEC) && d >= 1) {
      fprintf(f, "                _ri%d = (int64_t)((uint64_t)_ri%d %s 1ULL); if (AKS_UNLIKELY((((uint64_t)_ri%d + 140737488355328ULL) >> 48) != 0)) { _dip = %d; goto tdeopt_%d; }\n", d - 1, d - 1, op == OPINC ? "+" : "-", d - 1, cur_dip, loop_ip);
    } else if (op == OPBITNOT && d >= 1) fprintf(f, "                _ri%d = ~_ri%d;\n", d - 1, d - 1);
    else if (op == OPNOT && d >= 1) fprintf(f, "                _rb%d = !_rb%d;\n", d - 1, d - 1);
    else if ((op == OPADD || op == OPSUB || op == OPMUL || op == OPDIV || op == OPMOD) && d >= 2) {
      uint8_t a = st[d - 2], b = st[d - 1];
      if (op == OPMOD) {
        if (d - 1 < TLV_MAX_STK && cpos[d - 1] > 0 && d - 2 < TLV_MAX_STK && nn[d - 2])
          fprintf(f, "                _ri%d = (int64_t)((uint32_t)_ri%d %% (uint32_t)%lldU);\n", d - 2, d - 2, (long long)cpos[d - 1]);
        else if (d - 1 < TLV_MAX_STK && cpos[d - 1] > 0)
          fprintf(f, "                _ri%d = ((uint64_t)_ri%d < 0x80000000ULL) ? (int64_t)((uint32_t)_ri%d %% (uint32_t)%lldU) : (_ri%d %% %lldLL);\n", d - 2, d - 2, d - 2, (long long)cpos[d - 1], d - 2, (long long)cpos[d - 1]);
        else
          fprintf(f, "                if (AKS_UNLIKELY(_ri%d == 0)) { _dip = %d; goto tdeopt_%d; } _ri%d = ((uint64_t)_ri%d < 0x80000000ULL && (uint64_t)_ri%d < 0x80000000ULL) ? (int64_t)((uint32_t)_ri%d %% (uint32_t)_ri%d) : (_ri%d %% _ri%d);\n", d - 1, cur_dip, loop_ip, d - 2, d - 2, d - 1, d - 2, d - 1, d - 2, d - 1);
        if (d - 2 < TLV_MAX_STK) cpos[d - 2] = 0;
      } else if (a == LT_FLT || b == LT_FLT)
        fprintf(f, "                _rf%d = %s%d %s %s%d;\n", d - 2, a == LT_FLT ? "_rf" : "(double)_ri", d - 2, op == OPADD ? "+" : op == OPSUB ? "-" : op == OPMUL ? "*" : "/", b == LT_FLT ? "_rf" : "(double)_ri", d - 1);
      else {
        if (d - 2 < TLV_MAX_STK) { cpos[d - 2] = 0; nn[d - 2] = (op == OPMUL && ((nn[d - 2] == 1 && nn[d - 1] == 2) || (nn[d - 2] == 2 && nn[d - 1] == 1))) ? 3 : 0; }
        if (a == LT_VAL) fprintf(f, "                if (AKS_UNLIKELY((_rv%d >> 48) != 0xFFF1ULL)) { _dip = %d; goto tdeopt_%d; } _ri%d = valtoint(_rv%d); _rv%d = valnull();\n", d - 2, cur_dip, loop_ip, d - 2, d - 2, d - 2);
        if (b == LT_VAL) fprintf(f, "                if (AKS_UNLIKELY((_rv%d >> 48) != 0xFFF1ULL)) { _dip = %d; goto tdeopt_%d; } _ri%d = valtoint(_rv%d); _rv%d = valnull();\n", d - 1, cur_dip, loop_ip, d - 1, d - 1, d - 1);
        if (op == OPADD || op == OPSUB) {
          if (k_noovf[rel]) fprintf(f, "                _ri%d = _ri%d %s _ri%d;\n", d - 2, d - 2, op == OPADD ? "+" : "-", d - 1);
          else fprintf(f, "                _ri%d = (int64_t)((uint64_t)_ri%d %s (uint64_t)_ri%d); if (AKS_UNLIKELY((((uint64_t)_ri%d + 140737488355328ULL) >> 48) != 0)) { _dip = %d; goto tdeopt_%d; }\n",
                       d - 2, d - 2, op == OPADD ? "+" : "-", d - 1, d - 2, cur_dip, loop_ip);
        } else if (op == OPMUL) {
          if (k_noovf[rel]) fprintf(f, "                _ri%d = _ri%d * _ri%d;\n", d - 2, d - 2, d - 1);
          else fprintf(f, "                { int64_t _mp = 0;\n"
                       "#if defined(__GNUC__) || defined(__clang__)\n"
                       "if (AKS_UNLIKELY(__builtin_mul_overflow(_ri%d, _ri%d, &_mp) || ((((uint64_t)_mp + 140737488355328ULL) >> 48) != 0))) { _dip = %d; goto tdeopt_%d; }\n"
                       "#else\n"
                       "_mp = _ri%d * _ri%d; if (AKS_UNLIKELY((_ri%d != 0 && _mp / _ri%d != _ri%d) || ((((uint64_t)_mp + 140737488355328ULL) >> 48) != 0))) { _dip = %d; goto tdeopt_%d; }\n"
                       "#endif\n"
                       "_ri%d = _mp; }\n", d - 2, d - 1, cur_dip, loop_ip, d - 2, d - 1, d - 2, d - 2, d - 1, cur_dip, loop_ip, d - 2);
        } else fprintf(f, "                if (AKS_UNLIKELY(_ri%d == 0)) { _dip = %d; goto tdeopt_%d; } _ri%d = _ri%d / _ri%d;\n", d - 1, cur_dip, loop_ip, d - 2, d - 2, d - 1);
      }
    } else if ((op == OPBITAND || op == OPBITOR || op == OPBITXOR || op == OPSHL || op == OPSHR) && d >= 2) {
      fprintf(f, "                _ri%d = _ri%d %s _ri%d;\n", d - 2, d - 2, op == OPBITAND ? "&" : op == OPBITOR ? "|" : op == OPBITXOR ? "^" : op == OPSHL ? "<<" : ">>", d - 1);
    } else if ((op == OPLT || op == OPGT || op == OPLTE || op == OPGTE || op == OPEQ || op == OPNEQ) && d >= 2) {
      uint8_t a = st[d - 2], b = st[d - 1];
      const char *cop = op == OPLT ? "<" : op == OPGT ? ">" : op == OPLTE ? "<=" : op == OPGTE ? ">=" : op == OPEQ ? "==" : "!=";
      if ((a == LT_VAL && b == LT_NULL) || (a == LT_NULL && b == LT_VAL)) {
        int vi = a == LT_VAL ? d - 2 : d - 1;
        fprintf(f, "                _rb%d = (_rv%d %s 0xFFF3000000000000ULL); aks_fast_drop(_rv%d); _rv%d = valnull();\n", d - 2, vi, op == OPEQ ? "==" : "!=", vi, vi);
      } else if (a == LT_FLT || b == LT_FLT)
        fprintf(f, "                _rb%d = (%s%d %s %s%d);\n", d - 2, a == LT_FLT ? "_rf" : "(double)_ri", d - 2, cop, b == LT_FLT ? "_rf" : "(double)_ri", d - 1);
      else if (a == LT_BOOL && b == LT_BOOL)
        fprintf(f, "                _rb%d = (_rb%d %s _rb%d);\n", d - 2, d - 2, cop, d - 1);
      else fprintf(f, "                _rb%d = (_ri%d %s _ri%d);\n", d - 2, d - 2, cop, d - 1);
    } else if (op == OPARRGET && d >= 2) {
      int as = cs[d - 2];
      if (!k_bce[rel] || ti.bce_bad[as])
        fprintf(f, "                if (AKS_UNLIKELY((uint64_t)_ri%d >= (uint64_t)_ac_%d)) { _dip = %d; goto tdeopt_%d; }\n", d - 1, as, cur_dip, loop_ip);
      if (ti.ltype[as] == LT_ARRF) fprintf(f, "                _rf%d = _ap_%d[_ri%d];\n", d - 2, as, d - 1);
      else fprintf(f, "                _ri%d = valtoint(_ap_%d[_ri%d]);\n", d - 2, as, d - 1);
    } else if (op == OPARRSET && d >= 3) {
      int as = cs[d - 2]; uint8_t vt = st[d - 3];
      if (!k_bce[rel] || ti.bce_bad[as])
        fprintf(f, "                if (AKS_UNLIKELY((uint64_t)_ri%d >= (uint64_t)_ac_%d)) { _dip = %d; goto tdeopt_%d; }\n", d - 1, as, cur_dip, loop_ip);
      if (ti.ltype[as] == LT_ARRF) fprintf(f, "                _ap_%d[_ri%d] = %s%d;\n", as, d - 1, vt == LT_FLT ? "_rf" : "(double)_ri", d - 3);
      else fprintf(f, "                _ap_%d[_ri%d] = (0xFFF1ULL << 48) | ((uint64_t)_ri%d & 0x0000FFFFFFFFFFFFULL);\n", as, d - 1, d - 3);
    } else if (op == OPCALL && d >= 2) {
      int as = cs[d - 2]; uint8_t vt = st[d - 1];
      if (!(app_res_ok && sole_ctr >= 0))
        fprintf(f, "                if (AKS_UNLIKELY(_ac_%d >= _acap_%d)) { int _nc = _acap_%d ? _acap_%d * 2 : 64; AKSValue *_ni = (AKSValue *)realloc(_aa_%d->items, (size_t)_nc * sizeof(AKSValue)); if (AKS_UNLIKELY(!_ni)) { _dip = %d; goto tdeopt_%d; } _aa_%d->items = _ni; _aa_%d->capacity = _nc; _ap_%d = (%s *)_ni; _acap_%d = _nc; }\n",
                as, as, as, as, as, cur_dip, loop_ip, as, as, as, ti.ltype[as] == LT_ARRF ? "double" : "uint64_t", as);
      if (ti.ltype[as] == LT_ARRF) fprintf(f, "                _ap_%d[_ac_%d++] = %s%d;\n", as, as, vt == LT_FLT ? "_rf" : "(double)_ri", d - 1);
      else fprintf(f, "                _ap_%d[_ac_%d++] = (0xFFF1ULL << 48) | ((uint64_t)_ri%d & 0x0000FFFFFFFFFFFFULL);\n", as, as, d - 1);
    } else if (op == OPGETFIELD) {
      int mk = TlvMapMethod(c, TlvU16(&code[k + 1]));
      int ms = cs[d - 1];
      int kreg = (mk == 1) ? (d - 3) : (d - 2);
      if (st[kreg] != LT_INT) fprintf(f, "                if (AKS_UNLIKELY((_rv%d >> 48) != 0xFFF1ULL)) { _dip = %d; goto tdeopt_%d; } _ri%d = valtoint(_rv%d);\n", kreg, cur_dip, loop_ip, kreg, kreg);
      if (mk == 1) {
        fprintf(f, "                if (AKS_UNLIKELY((_htom_%d + 1) * 4 >= _hcap_%d * 3)) { _hm_%d->tombed = _htom_%d; _hm_%d->count = _hcnt_%d; aot_map_rehash(_hm_%d, (_hcnt_%d * 2 >= _hcap_%d) ? (_hcap_%d * 2) : _hcap_%d); _ent_%d = _hm_%d->entries; _st_%d = _hm_%d->states; _hcap_%d = _hm_%d->cap; _mask_%d = (uint32_t)(_hcap_%d - 1); _htom_%d = _hm_%d->tombed; }\n",
                ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, ms);
        fprintf(f, "                { AKSValue _ku = (0xFFF1ULL << 48) | ((uint64_t)_ri%d & 0x0000FFFFFFFFFFFFULL); uint64_t _h = (uint64_t)_ri%d * 11400714819323198485ULL; _h ^= (_h >> 32); int _tb = -1, _fi = aks_fast_map_find_raw(_ent_%d, _st_%d, _mask_%d, _ku, _h, &_tb);\n",
                kreg, kreg, ms, ms, ms);
        fprintf(f, "                  AKSValue _bv = 0; ");
        TlvEmitBoxToVar(f, "_bv", st[d - 2], d - 2);
        fprintf(f, " if (_fi >= 0) { aks_fast_drop(_ent_%d[_fi].val); _ent_%d[_fi].val = _bv; } else { uint8_t _tg = (uint8_t)(0x80U | (_h >> 57)); if (_st_%d[_tb] == 0) _htom_%d++; _ent_%d[_tb].key = _ku; _ent_%d[_tb].val = _bv; _st_%d[_tb] = _tg; if (_tb < 16) _st_%d[_hcap_%d + _tb] = _tg; _hcnt_%d++; } _rv%d = valnull(); }\n",
                ms, ms, ms, ms, ms, ms, ms, ms, ms, ms, d - 3);
      } else {
        fprintf(f, "                { AKSValue _ku = (0xFFF1ULL << 48) | ((uint64_t)_ri%d & 0x0000FFFFFFFFFFFFULL); uint64_t _h = (uint64_t)_ri%d * 11400714819323198485ULL; _h ^= (_h >> 32); int _fi = aks_fast_map_find_raw(_ent_%d, _st_%d, _mask_%d, _ku, _h, NULL);\n",
                kreg, kreg, ms, ms, ms);
        if (mk == 2) fprintf(f, "                  _rv%d = (_fi >= 0) ? aks_fast_valcopy(_ent_%d[_fi].val) : valnull(); }\n", d - 2, ms);
        else if (mk == 3) fprintf(f, "                  if (_fi >= 0) { _rv%d = _ent_%d[_fi].val; _ent_%d[_fi].key = valnull(); _ent_%d[_fi].val = valnull(); _st_%d[_fi] = 1; if (_fi < 16) _st_%d[_hcap_%d + _fi] = 1; _hcnt_%d--; } else _rv%d = valnull(); }\n", d - 2, ms, ms, ms, ms, ms, ms, ms, d - 2);
        else fprintf(f, "                  _rb%d = (_fi >= 0); }\n", d - 2);
      }
      len += 2;
    } else if (op == OPJUMP) {
      int tgt = k + len + TlvI32(&code[k + 1]);
      if (tgt == loop_end) fprintf(f, "                goto texit_%d;\n", loop_ip);
      else fprintf(f, "                goto tloop_%d_%d;\n", loop_ip, tgt);
    } else if (op == OPJUMPIFFALSE && d >= 1) {
      int tgt = k + len + TlvI32(&code[k + 1]);
      if (tgt == loop_end) fprintf(f, "                if (!_rb%d) goto texit_%d;\n", d - 1, loop_ip);
      else fprintf(f, "                if (!_rb%d) goto tloop_%d_%d;\n", d - 1, loop_ip, tgt);
    }
    k += len;
  }

  fprintf(f, "texit_%d:\n", loop_ip);
  TlvEmitFlush(f, &sr, &ti, nslots, "                ");
  fprintf(f, "                goto label_%d;\n", loop_end);
  fprintf(f, "tdeopt_%d:\n", loop_ip);
  for (int j = 0; j < maxd; j++) fprintf(f, "                aks_fast_drop(_rv%d); _rv%d = valnull();\n", j, j);
  TlvEmitFlush(f, &sr, &ti, nslots, "                ");
  fprintf(f, "                switch (_dip) {\n");
  for (int i = 0; i < deopt_cnt; i++) fprintf(f, "                    case %d: goto label_%d;\n", deopt_ips[i], deopt_ips[i]);
  fprintf(f, "                    default: goto label_%d;\n                }\n", loop_ip);
  if (any_scan) fprintf(f, "                }\n");
  fprintf(f, "            }\n        }\n    }\n");
  free(stk); free(csnap);
  return loop_end;
}
