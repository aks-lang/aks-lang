// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "zkvm_prover.h"
#include "ast.h"
#include "compiler.h"
#include "crypto_internal.h"
#include "opcode.h"
#include "parser.h"
#include "prelude.h"
#include "vm_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int gImmutableByDefault;
extern int gTypeCheckingEnabled;
extern int gBorrowCheckerEnabled;

/* Goldilocks Field Arithmetic (P = 2^64 - 2^32 + 1) */

uint64_t AksZkFpFromI64(int64_t x) {
  if (x >= 0) {
    return ((uint64_t)x) % AKS_ZK_GOLDILOCKS_P;
  }
  uint64_t mag = (uint64_t)(-(x + 1)) + 1ULL;
  uint64_t r = mag % AKS_ZK_GOLDILOCKS_P;
  return r == 0 ? 0 : (AKS_ZK_GOLDILOCKS_P - r);
}

static inline uint64_t FpReduce128(uint64_t hi, uint64_t lo) {
  uint64_t hi_hi = hi >> 32;
  uint64_t hi_lo = hi & 0xFFFFFFFFULL;

  /* 2^96 == -1 (mod P), subtract hi_hi cleanly from lo */
  uint64_t r1;
  if (lo >= hi_hi) {
    r1 = lo - hi_hi;
  } else {
    r1 = AKS_ZK_GOLDILOCKS_P - (hi_hi - lo);
  }
  if (r1 >= AKS_ZK_GOLDILOCKS_P)
    r1 -= AKS_ZK_GOLDILOCKS_P;

  /* 2^64 == (2^32 - 1) (mod P), hi_lo < 2^32 => hi_lo*(2^32 - 1) < P */
  uint64_t t = (hi_lo << 32) - hi_lo;
  return AksZkFpAdd(r1, t);
}

uint64_t AksZkFpAdd(uint64_t a, uint64_t b) {
  a %= AKS_ZK_GOLDILOCKS_P;
  b %= AKS_ZK_GOLDILOCKS_P;
  uint64_t s = a + b;
  /* Check unsigned wrap or >= P */
  if (s < a || s >= AKS_ZK_GOLDILOCKS_P) {
    /* Exact wraparound subtract: s - P == (a + b) - (2^64 - 2^32 + 1) == s +
     * 2^32 - 1 */
    return s - AKS_ZK_GOLDILOCKS_P;
  }
  return s;
}

uint64_t AksZkFpSub(uint64_t a, uint64_t b) {
  a %= AKS_ZK_GOLDILOCKS_P;
  b %= AKS_ZK_GOLDILOCKS_P;
  return (a >= b) ? (a - b) : (AKS_ZK_GOLDILOCKS_P - (b - a));
}

uint64_t AksZkFpMul(uint64_t a, uint64_t b) {
  a %= AKS_ZK_GOLDILOCKS_P;
  b %= AKS_ZK_GOLDILOCKS_P;
  uint64_t a0 = (uint32_t)a, a1 = a >> 32;
  uint64_t b0 = (uint32_t)b, b1 = b >> 32;

  uint64_t p0 = a0 * b0;
  uint64_t m1 = a0 * b1;
  uint64_t m2 = a1 * b0;
  uint64_t mid = (m1 & 0xFFFFFFFFULL) + (m2 & 0xFFFFFFFFULL) + (p0 >> 32);
  uint64_t lo = (p0 & 0xFFFFFFFFULL) | ((mid & 0xFFFFFFFFULL) << 32);
  uint64_t hi = (a1 * b1) + (m1 >> 32) + (m2 >> 32) + (mid >> 32);
  return FpReduce128(hi, lo);
}

static uint64_t FpPow(uint64_t base, uint64_t exp) {
  uint64_t res = 1;
  base %= AKS_ZK_GOLDILOCKS_P;
  while (exp > 0) {
    if (exp & 1ULL)
      res = AksZkFpMul(res, base);
    base = AksZkFpMul(base, base);
    exp >>= 1;
  }
  return res;
}

uint64_t AksZkFpInv(uint64_t a) {
  a %= AKS_ZK_GOLDILOCKS_P;
  if (a == 0)
    return 0;
  return FpPow(a, AKS_ZK_GOLDILOCKS_P - 2ULL);
}

/* Serialization & Trace Recording */

static uint64_t ValueToFp(AKSValue v) {
  int k = ValKind(v);
  if (k == VALINT)
    return AksZkFpFromI64(ValToIntUnchecked(v));
  if (k == VALBOOL)
    return ValToBool(v) ? 1ULL : 0ULL;
  if (k == VALFLOAT) {
    uint64_t bits = 0;
    double d = ValToFloat(v);
    memcpy(&bits, &d, 8);
    return bits % AKS_ZK_GOLDILOCKS_P;
  }
  if (k == VALSTR && ValToStrPtr(v)) {
    uint8_t h[32] = {0};
    AKSString *sp = ValToStrPtr(v);
    Blake2b((const uint8_t *)sp->data, (size_t)sp->len, h, 32);
    uint64_t w = 0;
    memcpy(&w, h, 8);
    return w % AKS_ZK_GOLDILOCKS_P;
  }
  return v % AKS_ZK_GOLDILOCKS_P;
}

static void BytesToHexZ(const uint8_t *b, size_t n, char *out) {
  static const char hx[] = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[i * 2] = hx[(b[i] >> 4) & 0xF];
    out[i * 2 + 1] = hx[b[i] & 0xF];
  }
  out[n * 2] = '\0';
}

static uint16_t ReadU16BE(const uint8_t *p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int64_t ReadI64BE(const uint8_t *p) {
  uint64_t u = 0;
  for (int i = 0; i < 8; i++)
    u = (u << 8) | p[i];
  return (int64_t)u;
}

static int FindFnId(const VM *vm, const FnProto *fn) {
  if (!vm || !fn)
    return 0;
  for (int i = 0; i < vm->fncount; i++) {
    if (vm->fns[i] == fn)
      return i;
  }
  return 0;
}

void AksZkRecorderInit(AksZkTraceRecorder *rec) {
  if (!rec)
    return;
  memset(rec, 0, sizeof(*rec));
}

void AksZkRecorderFree(AksZkTraceRecorder *rec) {
  if (!rec)
    return;
  free(rec->rows);
  memset(rec, 0, sizeof(*rec));
}

/* AIR transition constraint C(r, r_next) evaluated over Goldilocks F_p */
static uint64_t EvalAirConstraint(const AksZkTraceRow *r,
                                  const AksZkTraceRow *rn, uint64_t alpha) {
  if (!r)
    return 1;
  uint64_t a2 = AksZkFpMul(alpha, alpha);
  uint64_t acc = 0;

  int op_is_arith = (r->op == OPPUSHINT || r->op == OPADD || r->op == OPSUB ||
                     r->op == OPMUL || r->op == OPNEG);
  if ((r->is_arith ? 1 : 0) != op_is_arith) {
    return 1;
  }
  if (op_is_arith) {
    if (r->op == OPPUSHINT) {
      /* sp_post == sp_pre + 1 and res == imm */
      uint64_t c_sp = AksZkFpSub(AksZkFpFromI64(r->sp_post),
                                 AksZkFpFromI64((int64_t)r->sp_pre + 1));
      uint64_t c_val = AksZkFpSub(r->res, r->imm);
      acc = AksZkFpAdd(c_sp, AksZkFpMul(alpha, c_val));
    } else if (r->op == OPADD) {
      uint64_t c_sp = AksZkFpSub(AksZkFpFromI64(r->sp_post),
                                 AksZkFpFromI64((int64_t)r->sp_pre - 1));
      uint64_t c_val = AksZkFpSub(r->res, AksZkFpAdd(r->arg0, r->arg1));
      acc = AksZkFpAdd(c_sp, AksZkFpMul(alpha, c_val));
    } else if (r->op == OPSUB) {
      uint64_t c_sp = AksZkFpSub(AksZkFpFromI64(r->sp_post),
                                 AksZkFpFromI64((int64_t)r->sp_pre - 1));
      uint64_t c_val = AksZkFpSub(r->res, AksZkFpSub(r->arg0, r->arg1));
      acc = AksZkFpAdd(c_sp, AksZkFpMul(alpha, c_val));
    } else if (r->op == OPMUL) {
      uint64_t c_sp = AksZkFpSub(AksZkFpFromI64(r->sp_post),
                                 AksZkFpFromI64((int64_t)r->sp_pre - 1));
      uint64_t c_val = AksZkFpSub(r->res, AksZkFpMul(r->arg0, r->arg1));
      acc = AksZkFpAdd(c_sp, AksZkFpMul(alpha, c_val));
    } else if (r->op == OPNEG) {
      uint64_t c_sp =
          AksZkFpSub(AksZkFpFromI64(r->sp_post), AksZkFpFromI64(r->sp_pre));
      uint64_t c_val = AksZkFpSub(r->res, AksZkFpSub(0, r->arg0));
      acc = AksZkFpAdd(c_sp, AksZkFpMul(alpha, c_val));
    }
  }

  /* Step counter monotonicity & PC chaining constraint when transitioning to
   * non-padding row */
  if (rn && rn->step == r->step + 1 && !(r->flags & 2)) {
    uint64_t c_pc = 0;
    if (r->op == OPPUSHINT || r->op == OPADD || r->op == OPSUB ||
        r->op == OPMUL || r->op == OPNEG) {
      c_pc = AksZkFpSub((uint64_t)rn->pc, (uint64_t)r->pc_next);
    }
    acc = AksZkFpAdd(acc, AksZkFpMul(a2, c_pc));
  }

  return acc;
}

static void ClosePendingRow(AksZkTraceRecorder *rec, uint32_t post_fn,
                            uint32_t post_pc, int32_t sp_post,
                            AKSValue tos_post) {
  if (!rec || !rec->has_pending || rec->pending_idx >= rec->count)
    return;
  AksZkTraceRow *prev = &rec->rows[rec->pending_idx];
  prev->sp_post = sp_post;
  prev->pc_next = post_pc;
  prev->res = (sp_post > 0) ? ValueToFp(tos_post) : 0;

  /* Preserve is_arith strictly as captured before execution; never suppress
   * constraint failures */
  (void)post_fn;
  rec->has_pending = 0;
}

void AksZkTraceOnStep(void *vm_ptr, void *task_ptr, void *frame_ptr,
                      const uint8_t *ip, const AKSValue *stacktop) {
  VM *vm = (VM *)vm_ptr;
  VMTask *task = (VMTask *)task_ptr;
  CallFrame *frame = (CallFrame *)frame_ptr;
  if (!vm || !vm->zk_trace || !task || !frame || !frame->fn || !ip)
    return;
  AksZkTraceRecorder *rec = (AksZkTraceRecorder *)vm->zk_trace;
  if (rec->oom)
    return;

  int32_t cur_sp = (int32_t)(stacktop - task->stack);
  AKSValue tos = (cur_sp > 0) ? stacktop[-1] : ValNull();
  uint32_t fn_id = (uint32_t)FindFnId(vm, frame->fn);
  uint32_t pc = (uint32_t)(ip - frame->fn->chunk.code);

  ClosePendingRow(rec, fn_id, pc, cur_sp, tos);

  if (rec->count >= rec->cap) {
    size_t ncap = rec->cap ? rec->cap * 2 : 256;
    if (ncap > (1u << 20)) {
      rec->oom = 1;
      return;
    }
    AksZkTraceRow *nr =
        (AksZkTraceRow *)realloc(rec->rows, ncap * sizeof(AksZkTraceRow));
    if (!nr) {
      rec->oom = 1;
      return;
    }
    rec->rows = nr;
    rec->cap = ncap;
  }

  AksZkTraceRow row;
  memset(&row, 0, sizeof(row));
  row.step = (uint32_t)rec->count;
  row.fn_id = fn_id;
  row.pc = pc;
  uint8_t op = *ip;
  row.op = op;
  row.sp_pre = cur_sp;

  if (op == OPPUSHINT && (size_t)(frame->fn->chunk.count - (int)pc) >= 9) {
    row.imm = AksZkFpFromI64(ReadI64BE(ip + 1));
    row.pc_next = pc + 9;
    row.is_arith = 1;
  } else if ((op == OPADD || op == OPSUB || op == OPMUL) && cur_sp >= 2) {
    AKSValue va = stacktop[-2], vb = stacktop[-1];
    row.arg0 = ValueToFp(va);
    row.arg1 = ValueToFp(vb);
    row.pc_next = pc + 1;
    row.is_arith = (ValKind(va) == VALINT && ValKind(vb) == VALINT) ? 1 : 0;
  } else if (op == OPNEG && cur_sp >= 1) {
    AKSValue va = stacktop[-1];
    row.arg0 = ValueToFp(va);
    row.pc_next = pc + 1;
    row.is_arith = (ValKind(va) == VALINT) ? 1 : 0;
  } else if (op == OPLOAD || op == OPSTORE || op == OPLOADGLOBAL ||
             op == OPSTOREGLOBAL) {
    if ((size_t)(frame->fn->chunk.count - (int)pc) >= 3) {
      row.imm = (uint64_t)ReadU16BE(ip + 1);
      row.pc_next = pc + 3;
    }
    if (cur_sp >= 1)
      row.arg0 = ValueToFp(stacktop[-1]);
  } else {
    row.pc_next = pc + 1;
    if (cur_sp >= 1)
      row.arg0 = ValueToFp(stacktop[-1]);
  }
  row.aux = ((uint64_t)row.fn_id << 32) ^ row.pc ^ row.op;

  rec->pending_idx = rec->count;
  rec->rows[rec->count++] = row;
  rec->has_pending = 1;
}

void AksZkTraceFinalize(void *vm_ptr, void *task_ptr) {
  VM *vm = (VM *)vm_ptr;
  VMTask *task = (VMTask *)task_ptr;
  if (!vm || !vm->zk_trace || !task)
    return;
  AksZkTraceRecorder *rec = (AksZkTraceRecorder *)vm->zk_trace;
  if (rec->has_pending && rec->pending_idx < rec->count) {
    AksZkTraceRow *last = &rec->rows[rec->pending_idx];
    last->flags |= 2;
    last->sp_post = task->stacktop;
    last->pc_next = last->pc + 1;
    last->res = ValueToFp(task->result);
    rec->has_pending = 0;
  }
}

/* Merkle Commitment & Fiat-Shamir Prover */

static void HashRowLeaf(const AksZkTraceRow *r, uint8_t out[32]) {
  uint8_t tag[1 + sizeof(AksZkTraceRow)];
  tag[0] = 0x00;
  memcpy(tag + 1, r, sizeof(AksZkTraceRow));
  Blake2b(tag, sizeof(tag), out, 32);
}

static void HashU64Leaf(uint64_t idx, uint64_t val, uint8_t out[32]) {
  uint8_t buf[17];
  buf[0] = 0x02;
  memcpy(buf + 1, &idx, 8);
  memcpy(buf + 9, &val, 8);
  Blake2b(buf, sizeof(buf), out, 32);
}

static void HashMerkleNode(const uint8_t left[32], const uint8_t right[32],
                           uint8_t out[32]) {
  uint8_t buf[65];
  buf[0] = 0x01;
  memcpy(buf + 1, left, 32);
  memcpy(buf + 33, right, 32);
  Blake2b(buf, sizeof(buf), out, 32);
}

static uint32_t ComputeMerkleTree(uint8_t *tree_nodes, uint32_t nleaves) {
  /* Layout: [0 .. nleaves-2] internal, [nleaves-1 .. 2*nleaves-2] leaves
   * (1-based heap indexing helper) */
  /* Simpler bottom-up indexing: node 1 = root, leaves = [nleaves .. 2*nleaves -
   * 1] */
  uint32_t depth = 0;
  uint32_t t = nleaves;
  while (t > 1) {
    t >>= 1;
    depth++;
  }
  for (uint32_t i = nleaves - 1; i >= 1; i--) {
    HashMerkleNode(tree_nodes + (size_t)(2 * i) * 32,
                   tree_nodes + (size_t)(2 * i + 1) * 32,
                   tree_nodes + (size_t)i * 32);
  }
  return depth;
}

static void ExtractAuthPath(const uint8_t *tree_nodes, uint32_t nleaves,
                            uint32_t index, uint32_t depth,
                            uint8_t path[AKS_ZK_MAX_DEPTH][32]) {
  uint32_t cur = nleaves + index;
  for (uint32_t d = 0; d < depth && d < AKS_ZK_MAX_DEPTH; d++) {
    uint32_t sib = cur ^ 1u;
    memcpy(path[d], tree_nodes + (size_t)sib * 32, 32);
    cur >>= 1;
  }
}

static int VerifyAuthPath(const uint8_t root[32], const uint8_t leaf[32],
                          uint32_t nleaves, uint32_t index, uint32_t depth,
                          const uint8_t path[AKS_ZK_MAX_DEPTH][32]) {
  if (nleaves == 0 || (nleaves & (nleaves - 1u)) != 0 || index >= nleaves ||
      depth > AKS_ZK_MAX_DEPTH)
    return 0;
  uint32_t expected_d = 0;
  for (uint32_t t = nleaves; t > 1; t >>= 1)
    expected_d++;
  if (depth != expected_d)
    return 0;

  uint8_t cur[32];
  memcpy(cur, leaf, 32);
  uint32_t pos = nleaves + index;
  for (uint32_t d = 0; d < depth; d++) {
    uint8_t next[32];
    if (pos & 1u) {
      HashMerkleNode(path[d], cur, next);
    } else {
      HashMerkleNode(cur, path[d], next);
    }
    memcpy(cur, next, 32);
    pos >>= 1;
  }
  return AksCryptoConstTimeMemEq(cur, root, 32);
}

static void ComputeProgramDigest(const VM *vm, uint8_t out[32]) {
  uint8_t acc[32] = {0};
  for (int i = 0; i < vm->fncount; i++) {
    if (!vm->fns[i]) continue;
    uint8_t fh[32] = {0};
    if (vm->fns[i]->chunk.code && vm->fns[i]->chunk.count > 0) {
      Blake2b(vm->fns[i]->chunk.code, (size_t)vm->fns[i]->chunk.count, fh, 32);
    }
    HashMerkleNode(acc, fh, acc);
  }
  for (int s = 0; s < vm->strcount; s++) {
    const char *sp = (vm->strpool && vm->strpool[s]) ? vm->strpool[s] : "";
    uint8_t sh[32] = {0};
    Blake2b((const uint8_t *)sp, strlen(sp), sh, 32);
    HashMerkleNode(acc, sh, acc);
  }
  memcpy(out, acc, 32);
}

static uint64_t DeriveChallengeAlpha(const AksZkExecProof *p) {
  uint8_t buf[8 + 4 + 4 + 8 + 32 + 32];
  size_t pos = 0;
  memcpy(buf + pos, "AKSZKCH1", 8);
  pos += 8;
  memcpy(buf + pos, &p->raw_steps, 4);
  pos += 4;
  memcpy(buf + pos, &p->padded_steps, 4);
  pos += 4;
  memcpy(buf + pos, &p->claimed_output, 8);
  pos += 8;
  memcpy(buf + pos, p->program_digest, 32);
  pos += 32;
  memcpy(buf + pos, p->trace_root, 32);
  pos += 32;
  uint8_t h[32] = {0};
  Blake2b(buf, pos, h, 32);
  uint64_t alpha = 0;
  memcpy(&alpha, h, 8);
  alpha %= AKS_ZK_GOLDILOCKS_P;
  if (alpha < 2)
    alpha += 2;
  return alpha;
}

static uint32_t DeriveQueryIndex(const uint8_t constraint_root[32],
                                 uint64_t alpha, uint32_t q_slot,
                                 uint32_t raw_steps) {
  uint8_t buf[32 + 8 + 4];
  memcpy(buf, constraint_root, 32);
  memcpy(buf + 32, &alpha, 8);
  memcpy(buf + 40, &q_slot, 4);
  uint8_t h[32] = {0};
  Blake2b(buf, sizeof(buf), h, 32);
  uint32_t v = 0;
  memcpy(&v, h, 4);
  return raw_steps > 0 ? (v % raw_steps) : 0;
}

static void ComputeProofDigest(const AksZkExecProof *p, uint8_t out[32]) {
  uint8_t buf[32 + 32 + 32 + 8 + 4 + 4 + 4];
  memcpy(buf, p->program_digest, 32);
  memcpy(buf + 32, p->trace_root, 32);
  memcpy(buf + 64, p->constraint_root, 32);
  memcpy(buf + 96, &p->claimed_output, 8);
  memcpy(buf + 104, &p->raw_steps, 4);
  memcpy(buf + 108, &p->padded_steps, 4);
  memcpy(buf + 112, &p->num_queries, 4);
  Blake2b(buf, sizeof(buf), out, 32);
}

static void PopulateQuery(AksZkQuery *q, const AksZkTraceRow *rows,
                          uint32_t raw_steps, const uint8_t *trace_tree,
                          const uint8_t *cons_tree, uint32_t nleaves,
                          uint32_t depth, uint32_t idx, uint64_t alpha) {
  memset(q, 0, sizeof(*q));
  q->index = idx;
  q->row = rows[idx];
  uint32_t nidx = (idx + 1 < raw_steps) ? (idx + 1) : idx;
  q->next_row = rows[nidx];
  q->depth = depth;
  ExtractAuthPath(trace_tree, nleaves, idx, depth, q->auth_path);
  ExtractAuthPath(trace_tree, nleaves, nidx, depth, q->next_auth_path);
  ExtractAuthPath(cons_tree, nleaves, idx, depth, q->cons_auth_path);
  q->constraint_eval = EvalAirConstraint(
      &q->row, (idx + 1 < raw_steps) ? &q->next_row : NULL, alpha);
}

static int ZkCheckAstWalk(const Node *n, char *reason_out, size_t reason_cap) {
  if (!n)
    return 1;
  switch (n->type) {
  case NCALL: {
    const char *cname = (n->call.callee && n->call.callee->type == NIDENT &&
                         n->call.callee->sval)
                            ? n->call.callee->sval
                            : "";
    if (strcmp(cname, "Random") == 0 || strcmp(cname, "RandomInt") == 0 ||
        strcmp(cname, "RandomFloat") == 0 || strcmp(cname, "TimeNow") == 0 ||
        strcmp(cname, "ReadFile") == 0 || strcmp(cname, "SocketConnect") == 0 ||
        strcmp(cname, "HttpGet") == 0 || strcmp(cname, "GetEnv") == 0) {
      if (reason_out && reason_cap > 0) {
        snprintf(reason_out, reason_cap,
                 "@zkprove error: nondeterministic call '%s()' is forbidden "
                 "inside verifiable function",
                 cname);
      }
      return 0;
    }
    if (!ZkCheckAstWalk(n->call.callee, reason_out, reason_cap))
      return 0;
    for (int i = 0; i < n->call.argc; i++) {
      if (!ZkCheckAstWalk(n->call.args[i], reason_out, reason_cap))
        return 0;
    }
    return 1;
  }
  case NPROGRAM:
  case NBLOCK:
    for (int i = 0; i < n->block.count; i++) {
      if (!ZkCheckAstWalk(n->block.stmts[i], reason_out, reason_cap))
        return 0;
    }
    return 1;
  case NFNDECL:
    return ZkCheckAstWalk(n->fn.body, reason_out, reason_cap);
  case NIF:
    return ZkCheckAstWalk(n->ifn.cond, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->ifn.then, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->ifn.els, reason_out, reason_cap);
  case NWHILE:
    return ZkCheckAstWalk(n->whilen.cond, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->whilen.body, reason_out, reason_cap);
  case NFOR:
    return ZkCheckAstWalk(n->forn.init, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->forn.cond, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->forn.post, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->forn.body, reason_out, reason_cap);
  case NVARDECL:
  case NCONSTDECL:
    return ZkCheckAstWalk(n->decl.init, reason_out, reason_cap);
  case NASSIGN:
    return ZkCheckAstWalk(n->assign.value, reason_out, reason_cap);
  case NBINOP:
    return ZkCheckAstWalk(n->binop.left, reason_out, reason_cap) &&
           ZkCheckAstWalk(n->binop.right, reason_out, reason_cap);
  case NUNOP:
    return ZkCheckAstWalk(n->unop.operand, reason_out, reason_cap);
  case NRETURN:
  case NEXPRSTMT:
  case NPRINT:
    return ZkCheckAstWalk(n->single.expr, reason_out, reason_cap);
  default:
    return 1;
  }
}

int AksZkCheckAstNode(const struct Node *n, char *reason_out,
                      size_t reason_cap) {
  if (reason_out && reason_cap > 0)
    reason_out[0] = '\0';
  return ZkCheckAstWalk((const Node *)n, reason_out, reason_cap);
}

static int ZkBuildAndVerifyFromTrace(const VM *vm, AksZkTraceRecorder *rec,
                                     int64_t final_res,
                                     AksZkExecProof *proof_out,
                                     AksZkReport *report_out) {
  AksZkReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!vm || !rec || rec->oom || rec->count == 0) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Empty or OOM trace");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint32_t raw_n = (uint32_t)rec->count;
  uint32_t pad_n = 8;
  while (pad_n < raw_n)
    pad_n <<= 1;

  uint8_t *trace_tree = (uint8_t *)calloc((size_t)(2 * pad_n), 32);
  uint8_t *cons_tree = (uint8_t *)calloc((size_t)(2 * pad_n), 32);
  AksZkTraceRow *padded = (AksZkTraceRow *)calloc(pad_n, sizeof(AksZkTraceRow));
  if (!trace_tree || !cons_tree || !padded) {
    free(trace_tree);
    free(cons_tree);
    free(padded);
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Out of memory allocating proof trees");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  memcpy(padded, rec->rows, raw_n * sizeof(AksZkTraceRow));
  padded[raw_n - 1].flags |= 2;
  padded[raw_n - 1].aux = AksZkFpFromI64(final_res);
  for (uint32_t i = raw_n; i < pad_n; i++) {
    padded[i].step = i;
    padded[i].op = OPHALT;
    padded[i].flags = 2;
    padded[i].sp_pre = padded[raw_n - 1].sp_post;
    padded[i].sp_post = padded[raw_n - 1].sp_post;
    padded[i].res = AksZkFpFromI64(final_res);
  }

  for (uint32_t i = 0; i < pad_n; i++) {
    HashRowLeaf(&padded[i], trace_tree + (size_t)(pad_n + i) * 32);
  }
  uint32_t depth = ComputeMerkleTree(trace_tree, pad_n);

  AksZkExecProof *proof = (AksZkExecProof *)calloc(1, sizeof(AksZkExecProof));
  if (!proof) {
    free(trace_tree);
    free(cons_tree);
    free(padded);
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Out of memory allocating proof struct");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  memcpy(proof->magic, "AKSZK01", 8);
  proof->version = 1;
  proof->raw_steps = raw_n;
  proof->padded_steps = pad_n;
  proof->claimed_output = final_res;
  ComputeProgramDigest(vm, proof->program_digest);
  memcpy(proof->trace_root, trace_tree + 32, 32);

  proof->challenge_alpha = DeriveChallengeAlpha(proof);

  for (uint32_t i = 0; i < pad_n; i++) {
    uint64_t ce =
        EvalAirConstraint(&padded[i], (i + 1 < raw_n) ? &padded[i + 1] : NULL,
                          proof->challenge_alpha);
    HashU64Leaf(i, ce, cons_tree + (size_t)(pad_n + i) * 32);
  }
  ComputeMerkleTree(cons_tree, pad_n);
  memcpy(proof->constraint_root, cons_tree + 32, 32);

  PopulateQuery(&proof->boundary_first, padded, raw_n, trace_tree, cons_tree,
                pad_n, depth, 0, proof->challenge_alpha);
  PopulateQuery(&proof->boundary_last, padded, raw_n, trace_tree, cons_tree,
                pad_n, depth, raw_n - 1, proof->challenge_alpha);
  proof->num_queries = AKS_ZK_NUM_QUERIES;
  for (uint32_t q = 0; q < proof->num_queries; q++) {
    uint32_t qidx = DeriveQueryIndex(proof->constraint_root,
                                     proof->challenge_alpha, q, raw_n);
    PopulateQuery(&proof->queries[q], padded, raw_n, trace_tree, cons_tree,
                  pad_n, depth, qidx, proof->challenge_alpha);
  }
  ComputeProofDigest(proof, proof->proof_digest);

  free(trace_tree);
  free(cons_tree);
  free(padded);

  int ver_ok = AksZkVerifyExecProof(proof, proof->program_digest, &rep);
  if (proof_out)
    *proof_out = *proof;
  if (report_out)
    *report_out = rep;
  free(proof);
  return ver_ok;
}

int AksZkProveProgram(const char *src, AksZkExecProof *proof_out,
                      AksZkReport *report_out) {
  AksZkReport rep;
  memset(&rep, 0, sizeof(rep));
  if (proof_out)
    memset(proof_out, 0, sizeof(*proof_out));
  if (!src || !src[0]) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Empty source program");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  int saved_imm = gImmutableByDefault, saved_ty = gTypeCheckingEnabled,
      saved_br = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  Compiler *comp = CompNew();
  int err1 = 0, err2 = 0;
  Node *p_ast = Parse(AKSPRELUDE, &err1);
  Node *u_ast = Parse(src, &err2);
  VM *vm = NULL;
  int comp_ok = 0;

  if (comp && !err1 && !err2 && p_ast && u_ast && CompCompile(comp, p_ast)) {
    if (comp->fns[0]->chunk.count > 0 &&
        comp->fns[0]->chunk.code[comp->fns[0]->chunk.count - 1] == OPHALT) {
      comp->fns[0]->chunk.count--;
    }
    if (CompCompile(comp, u_ast)) {
      vm = VMNew();
      if (vm) {
        vm->is_nested_subvm = 1;
        vm->disable_reg_vm = 1;
        vm->hot_loop_threshold = 0x3FFFFFFF;
        vm->hot_func_threshold = 0x3FFFFFFF;
        if (VMLoadMem(vm, comp))
          comp_ok = 1;
        else {
          VMFree(vm);
          vm = NULL;
        }
      }
    }
  }
  if (p_ast)
    NodeFree(p_ast);
  if (u_ast)
    NodeFree(u_ast);
  if (comp)
    CompFree(comp);
  gImmutableByDefault = saved_imm;
  gTypeCheckingEnabled = saved_ty;
  gBorrowCheckerEnabled = saved_br;

  if (!comp_ok || !vm) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Compilation failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  AksZkTraceRecorder rec;
  AksZkRecorderInit(&rec);
  vm->zk_trace = &rec;
  int run_ok = VMRun(vm);
  AksZkTraceFinalize(vm, vm->maintask);
  vm->zk_trace = NULL;

  if (!run_ok || rec.oom || rec.count == 0 || !vm->maintask ||
      vm->maintask->haserror) {
    AksZkRecorderFree(&rec);
    VMFree(vm);
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Execution error or empty trace");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  int64_t final_res = 0;
  int has_zk_out = 0;
  for (int g = vm->globalcount - 1; g >= 0; g--) {
    if (vm->globals[g].name &&
        strcmp(vm->globals[g].name, "__aks_zk_out") == 0) {
      AKSValue gv = vm->globals[g].val;
      if (ValKind(gv) == VALINT || ValKind(gv) == VALBOOL) {
        final_res = ValToInt(gv);
        has_zk_out = 1;
      }
      break;
    }
  }
  if (!has_zk_out && ValKind(vm->maintask->result) == VALINT) {
    final_res = ValToInt(vm->maintask->result);
  }

  int ok =
      ZkBuildAndVerifyFromTrace(vm, &rec, final_res, proof_out, report_out);
  AksZkRecorderFree(&rec);
  VMFree(vm);
  return ok;
}

int AksZkProveCompiledFn(void *vm_ptr, AKSValue fn_val, const AKSValue *args,
                         int argc, AksZkExecProof *proof_out,
                         AksZkReport *report_out) {
  AksZkReport rep;
  memset(&rep, 0, sizeof(rep));
  if (proof_out)
    memset(proof_out, 0, sizeof(*proof_out));
  VM *vm = (VM *)vm_ptr;
  if (!vm || ValKind(fn_val) != VALFN) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "ZkProveCall requires a valid function value");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  int fnid = ValToFn(fn_val);
  FnProto *fn = (fnid >= 0 && fnid < vm->fncount) ? vm->fns[fnid] : NULL;
  if (!fn) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Target function ID out of range");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (!fn->chunk.code || fn->chunk.count <= 0) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Target function has empty bytecode chunk");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  VMTask *t = TaskNew(vm, fn, 0);
  if (!t) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Failed allocating ZK trace task");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  int needed_top = fn->localcount;
  if (fn->maxregisters > needed_top)
    needed_top = fn->maxregisters;
  if (argc > needed_top)
    needed_top = argc;
  if (needed_top >= t->stackcap - 8) {
    TaskReLease(vm, t);
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Parameter count exceeds VM task stack");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  while (t->stacktop < needed_top) {
    t->stack[t->stacktop++] = ValNull();
  }
  for (int i = 0; i < fn->paramcount && i < argc; i++) {
    ValFree(&t->stack[i]);
    t->stack[i] = ValCopy(args[i]);
  }

  int saved_reg = vm->disable_reg_vm;
  int saved_hloop = vm->hot_loop_threshold;
  int saved_hfn = vm->hot_func_threshold;
  void *saved_trace = vm->zk_trace;

  AksZkTraceRecorder rec;
  AksZkRecorderInit(&rec);
  vm->disable_reg_vm = 1;
  vm->hot_loop_threshold = 0x3FFFFFFF;
  vm->hot_func_threshold = 0x3FFFFFFF;
  vm->zk_trace = &rec;

  int slices = 0;
  while (t->state != 3 && !t->haserror && slices < 64) {
    int r = RunTaskSlice(vm, t, 500000);
    slices++;
    if (r < 0 || t->state == 3 || t->haserror)
      break;
  }
  AksZkTraceFinalize(vm, t);

  vm->disable_reg_vm = saved_reg;
  vm->hot_loop_threshold = saved_hloop;
  vm->hot_func_threshold = saved_hfn;
  vm->zk_trace = saved_trace;

  int failed = t->haserror || t->state != 3 || rec.oom || rec.count == 0;
  int64_t final_res = 0;
  if (!failed &&
      (ValKind(t->result) == VALINT || ValKind(t->result) == VALBOOL)) {
    final_res = ValToInt(t->result);
  }
  TaskReLease(vm, t);

  if (failed) {
    AksZkRecorderFree(&rec);
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Target function execution failed during proof trace");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  int ok =
      ZkBuildAndVerifyFromTrace(vm, &rec, final_res, proof_out, report_out);
  AksZkRecorderFree(&rec);
  return ok;
}

static int VerifyQueryItem(const AksZkExecProof *p, const AksZkQuery *q,
                           uint32_t expected_idx, uint64_t alpha) {
  if (q->index != expected_idx || q->index >= p->raw_steps)
    return 0;
  if (q->row.step != q->index)
    return 0;
  uint8_t leaf[32];
  HashRowLeaf(&q->row, leaf);
  if (!VerifyAuthPath(p->trace_root, leaf, p->padded_steps, q->index, q->depth,
                      q->auth_path)) {
    return 0;
  }
  uint32_t nidx = (q->index + 1 < p->raw_steps) ? (q->index + 1) : q->index;
  uint8_t nleaf[32];
  HashRowLeaf(&q->next_row, nleaf);
  if (!VerifyAuthPath(p->trace_root, nleaf, p->padded_steps, nidx, q->depth,
                      q->next_auth_path)) {
    return 0;
  }
  uint64_t ce = EvalAirConstraint(
      &q->row, (q->index + 1 < p->raw_steps) ? &q->next_row : NULL, alpha);
  if (ce != 0 || q->constraint_eval != 0)
    return 0;
  uint8_t cleaf[32];
  HashU64Leaf(q->index, q->constraint_eval, cleaf);
  if (!VerifyAuthPath(p->constraint_root, cleaf, p->padded_steps, q->index,
                      q->depth, q->cons_auth_path)) {
    return 0;
  }
  return 1;
}

int AksZkVerifyExecProof(const AksZkExecProof *proof,
                         const uint8_t expected_prog_digest[32],
                         AksZkReport *report_out) {
  AksZkReport rep;
  memset(&rep, 0, sizeof(rep));
  if (!proof || memcmp(proof->magic, "AKSZK01", 8) != 0 ||
      proof->version != 1) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Invalid AKSZK01 header");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  rep.executed = 1;
  rep.proved = 1;
  rep.trace_steps = proof->raw_steps;
  rep.padded_steps = proof->padded_steps;
  rep.output_i64 = proof->claimed_output;
  rep.challenge_alpha = proof->challenge_alpha;
  BytesToHexZ(proof->program_digest, 32, rep.program_digest_hex);
  BytesToHexZ(proof->trace_root, 32, rep.trace_root_hex);
  BytesToHexZ(proof->proof_digest, 32, rep.proof_digest_hex);

  if (proof->raw_steps == 0 || proof->padded_steps < proof->raw_steps ||
      (proof->padded_steps & (proof->padded_steps - 1u)) != 0 ||
      proof->num_queries == 0 || proof->num_queries > AKS_ZK_NUM_QUERIES) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Malformed trace geometry");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (expected_prog_digest &&
      !AksCryptoConstTimeMemEq(proof->program_digest, expected_prog_digest,
                               32)) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Program digest mismatch");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint64_t alpha = DeriveChallengeAlpha(proof);
  if (alpha != proof->challenge_alpha) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Fiat-Shamir challenge alpha tampered");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint8_t exp_digest[32];
  ComputeProofDigest(proof, exp_digest);
  if (!AksCryptoConstTimeMemEq(exp_digest, proof->proof_digest, 32)) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Proof root binding mismatch");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  if (!VerifyQueryItem(proof, &proof->boundary_first, 0, alpha)) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Boundary row 0 verification failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (!VerifyQueryItem(proof, &proof->boundary_last, proof->raw_steps - 1,
                       alpha)) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Boundary last row verification failed");
    if (report_out)
      *report_out = rep;
    return 0;
  }
  if (proof->boundary_last.row.aux != AksZkFpFromI64(proof->claimed_output)) {
    snprintf(rep.failure_reason, sizeof(rep.failure_reason),
             "Final output leaf commitment mismatch");
    if (report_out)
      *report_out = rep;
    return 0;
  }

  uint32_t qv = 2; /* boundary first + last */
  uint32_t cc = 2;
  for (uint32_t q = 0; q < proof->num_queries; q++) {
    uint32_t exp_idx =
        DeriveQueryIndex(proof->constraint_root, alpha, q, proof->raw_steps);
    if (!VerifyQueryItem(proof, &proof->queries[q], exp_idx, alpha)) {
      snprintf(rep.failure_reason, sizeof(rep.failure_reason),
               "Merkle/AIR verification failed at query %u (step %u)", q,
               exp_idx);
      if (report_out)
        *report_out = rep;
      return 0;
    }
    qv++;
    cc++;
  }

  rep.verified = 1;
  rep.queries_verified = qv;
  rep.constraints_checked = cc;
  if (report_out)
    *report_out = rep;
  return 1;
}

int AksZkTamperAndVerifyFail(const AksZkExecProof *orig, int tamper_mode,
                             AksZkReport *report_out) {
  if (!orig)
    return 0;
  AksZkExecProof *copy = (AksZkExecProof *)malloc(sizeof(AksZkExecProof));
  if (!copy)
    return 0;
  *copy = *orig;
  if (tamper_mode == 0) {
    copy->claimed_output += 1;
  } else if (tamper_mode == 1) {
    copy->queries[0].row.res ^= 1ULL;
  } else {
    copy->trace_root[0] ^= 0x80;
  }
  AksZkReport tmp = {0};
  int ok = AksZkVerifyExecProof(copy, orig->program_digest, &tmp);
  free(copy);
  if (report_out)
    *report_out = tmp;
  return !ok; /* returns 1 if tampering was properly caught/rejected */
}
