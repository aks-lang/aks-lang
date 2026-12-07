// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "mir_egraph.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define EG_MAX_NODES 2048
#define EG_MAX_CLASSES 2048

typedef enum {
  EOP_NONE = -1,
  EOP_VAR = 0,
  EOP_CONST,
  EOP_ADD,
  EOP_SUB,
  EOP_MUL,
  EOP_DIV,
  EOP_SHL,
  EOP_SHR,
  EOP_AND,
  EOP_OR,
  EOP_XOR,
  EOP_NEG,
  EOP_BITNOT
} EOp;

typedef struct {
  EOp op;
  int a;
  int b;
  int64_t ival;
  double fval;
  int eclass;
} ENode;

typedef struct {
  ENode nodes[EG_MAX_NODES];
  int node_count;
  int uf[EG_MAX_CLASSES];
  int has_const[EG_MAX_CLASSES];
  int64_t const_val[EG_MAX_CLASSES];
  double const_fval[EG_MAX_CLASSES];
  int best_node[EG_MAX_CLASSES];
  int best_cost[EG_MAX_CLASSES];
  int class_count;
  int merges;
  int is_fp;
} EGraph;

static int EGFind(EGraph *eg, int c) {
  if (c < 0 || c >= eg->class_count)
    return -1;
  while (eg->uf[c] != c) {
    eg->uf[c] = eg->uf[eg->uf[c]];
    c = eg->uf[c];
  }
  return c;
}

static int EOpIsCommutative(EOp op) {
  return (op == EOP_ADD || op == EOP_MUL || op == EOP_AND || op == EOP_OR ||
          op == EOP_XOR);
}

static int EOpCost(EOp op) {
  switch (op) {
  case EOP_VAR:
    return 0;
  case EOP_CONST:
    return 1;
  case EOP_MUL:
    return 3;
  case EOP_DIV:
    return 4;
  default:
    return 1;
  }
}

static EOp MIRToEOp(MIROp op, int *is_unary) {
  *is_unary = 0;
  switch (op) {
  case MIR_ADD:
    return EOP_ADD;
  case MIR_SUB:
    return EOP_SUB;
  case MIR_MUL:
    return EOP_MUL;
  case MIR_DIV:
    return EOP_DIV;
  case MIR_SHL:
    return EOP_SHL;
  case MIR_SHR:
    return EOP_SHR;
  case MIR_AND:
    return EOP_AND;
  case MIR_OR:
    return EOP_OR;
  case MIR_XOR:
    return EOP_XOR;
  case MIR_NEG:
    *is_unary = 1;
    return EOP_NEG;
  case MIR_BITNOT:
    *is_unary = 1;
    return EOP_BITNOT;
  default:
    return EOP_NONE;
  }
}

static MIROp EOpToMIR(EOp op, int is_fp) {
  switch (op) {
  case EOP_CONST:
    return is_fp ? MIR_CONST_FLOAT : MIR_CONST_INT;
  case EOP_ADD:
    return MIR_ADD;
  case EOP_SUB:
    return MIR_SUB;
  case EOP_MUL:
    return MIR_MUL;
  case EOP_DIV:
    return MIR_DIV;
  case EOP_SHL:
    return MIR_SHL;
  case EOP_SHR:
    return MIR_SHR;
  case EOP_AND:
    return MIR_AND;
  case EOP_OR:
    return MIR_OR;
  case EOP_XOR:
    return MIR_XOR;
  case EOP_NEG:
    return MIR_NEG;
  case EOP_BITNOT:
    return MIR_BITNOT;
  default:
    return MIR_NOP;
  }
}

static void EGCanon(EGraph *eg, ENode *n) {
  if (n->a >= 0)
    n->a = EGFind(eg, n->a);
  if (n->b >= 0)
    n->b = EGFind(eg, n->b);
  n->eclass = EGFind(eg, n->eclass);
  if (EOpIsCommutative(n->op) && n->a > n->b) {
    int t = n->a;
    n->a = n->b;
    n->b = t;
  }
}

static int EGConstEqual(const EGraph *eg, const ENode *a, const ENode *b) {
  if (eg->is_fp && a->op == EOP_CONST && b->op == EOP_CONST) {
    return memcmp(&a->fval, &b->fval, sizeof(double)) == 0;
  }
  return a->ival == b->ival;
}

static int EGAddNodeFull(EGraph *eg, EOp op, int a, int b, int64_t ival,
                         double fval) {
  ENode cand;
  cand.op = op;
  cand.a = (a >= 0) ? EGFind(eg, a) : -1;
  cand.b = (b >= 0) ? EGFind(eg, b) : -1;
  cand.ival = ival;
  cand.fval = fval;
  cand.eclass = -1;
  if (EOpIsCommutative(op) && cand.a > cand.b) {
    int t = cand.a;
    cand.a = cand.b;
    cand.b = t;
  }

  for (int i = 0; i < eg->node_count; i++) {
    ENode *ex = &eg->nodes[i];
    int ea = (ex->a >= 0) ? EGFind(eg, ex->a) : -1;
    int eb = (ex->b >= 0) ? EGFind(eg, ex->b) : -1;
    if (ex->op == cand.op && ea == cand.a && eb == cand.b &&
        EGConstEqual(eg, ex, &cand)) {
      return EGFind(eg, ex->eclass);
    }
  }
  if (eg->node_count >= EG_MAX_NODES || eg->class_count >= EG_MAX_CLASSES)
    return -1;

  int cid = eg->class_count++;
  eg->uf[cid] = cid;
  eg->has_const[cid] = (op == EOP_CONST) ? 1 : 0;
  eg->const_val[cid] = (op == EOP_CONST) ? ival : 0;
  eg->const_fval[cid] = (op == EOP_CONST) ? fval : 0.0;
  eg->best_node[cid] = eg->node_count;
  eg->best_cost[cid] = 1000000;

  cand.eclass = cid;
  eg->nodes[eg->node_count++] = cand;
  return cid;
}

static int EGAddNode(EGraph *eg, EOp op, int a, int b, int64_t ival) {
  return EGAddNodeFull(eg, op, a, b, ival, 0.0);
}

static int EGAddConstF64(EGraph *eg, double fval) {
  int64_t bits = 0;
  memcpy(&bits, &fval, sizeof(bits));
  return EGAddNodeFull(eg, EOP_CONST, -1, -1, bits, fval);
}

static int EGMerge(EGraph *eg, int c1, int c2) {
  c1 = EGFind(eg, c1);
  c2 = EGFind(eg, c2);
  if (c1 < 0 || c2 < 0 || c1 == c2)
    return c1;
  eg->uf[c2] = c1;
  if (eg->has_const[c2] && !eg->has_const[c1]) {
    eg->has_const[c1] = 1;
    eg->const_val[c1] = eg->const_val[c2];
    eg->const_fval[c1] = eg->const_fval[c2];
  }
  eg->merges++;
  return c1;
}

static int EGCongruenceRebuild(EGraph *eg) {
  int changed = 0;
  for (int i = 0; i < eg->node_count; i++) {
    EGCanon(eg, &eg->nodes[i]);
  }
  for (int i = 0; i < eg->node_count; i++) {
    ENode *ni = &eg->nodes[i];
    int ci = EGFind(eg, ni->eclass);
    if (ni->op == EOP_CONST && !eg->has_const[ci]) {
      eg->has_const[ci] = 1;
      eg->const_val[ci] = ni->ival;
      eg->const_fval[ci] = ni->fval;
    }
    for (int j = i + 1; j < eg->node_count; j++) {
      ENode *nj = &eg->nodes[j];
      if (ni->op == nj->op && ni->a == nj->a && ni->b == nj->b &&
          EGConstEqual(eg, ni, nj)) {
        if (EGFind(eg, ni->eclass) != EGFind(eg, nj->eclass)) {
          EGMerge(eg, ni->eclass, nj->eclass);
          changed = 1;
        }
      }
    }
  }
  return changed;
}

static int SafeAdd64(int64_t a, int64_t b, int64_t *out) {
  *out = (int64_t)((uint64_t)a + (uint64_t)b);
  return 1;
}

static int SafeSub64(int64_t a, int64_t b, int64_t *out) {
  *out = (int64_t)((uint64_t)a - (uint64_t)b);
  return 1;
}

static int SafeMul64(int64_t a, int64_t b, int64_t *out) {
  *out = (int64_t)((uint64_t)a * (uint64_t)b);
  return 1;
}

static int Pow2Log2(int64_t v) {
  if (v <= 1 || (v & (v - 1)) != 0)
    return -1;
  int k = 0;
  while ((1LL << k) < v && k < 60)
    k++;
  return ((1LL << k) == v) ? k : -1;
}

static void EGApplyRewritesFP(EGraph *eg, ENode n, int ec, int ca, int cb,
                              int snap) {
  if (ca >= 0 && cb >= 0 && eg->has_const[ca] && eg->has_const[cb]) {
    double va = eg->const_fval[ca], vb = eg->const_fval[cb], vr = 0.0;
    int ok = 1;
    if (n.op == EOP_ADD)
      vr = va + vb;
    else if (n.op == EOP_SUB)
      vr = va - vb;
    else if (n.op == EOP_MUL)
      vr = va * vb;
    else if (n.op == EOP_DIV && vb != 0.0)
      vr = va / vb;
    else
      ok = 0;
    if (ok)
      EGMerge(eg, ec, EGAddConstF64(eg, vr));
  } else if (n.op == EOP_NEG && ca >= 0 && eg->has_const[ca]) {
    EGMerge(eg, ec, EGAddConstF64(eg, -eg->const_fval[ca]));
  }

  if (n.op == EOP_ADD) {
    if (cb >= 0 && eg->has_const[cb] && eg->const_fval[cb] == 0.0)
      EGMerge(eg, ec, ca);
    if (ca >= 0 && eg->has_const[ca] && eg->const_fval[ca] == 0.0)
      EGMerge(eg, ec, cb);
  } else if (n.op == EOP_SUB) {
    if (cb >= 0 && eg->has_const[cb] && eg->const_fval[cb] == 0.0)
      EGMerge(eg, ec, ca);
    if (ca == cb)
      EGMerge(eg, ec, EGAddConstF64(eg, 0.0));
  } else if (n.op == EOP_MUL) {
    if (cb >= 0 && eg->has_const[cb]) {
      double cv = eg->const_fval[cb];
      if (cv == 0.0)
        EGMerge(eg, ec, EGAddConstF64(eg, 0.0));
      else if (cv == 1.0)
        EGMerge(eg, ec, ca);
      else if (cv == -1.0)
        EGMerge(eg, ec, EGAddNode(eg, EOP_NEG, ca, -1, 0));
    }
    if (ca >= 0 && eg->has_const[ca]) {
      double cv = eg->const_fval[ca];
      if (cv == 0.0)
        EGMerge(eg, ec, EGAddConstF64(eg, 0.0));
      else if (cv == 1.0)
        EGMerge(eg, ec, cb);
      else if (cv == -1.0)
        EGMerge(eg, ec, EGAddNode(eg, EOP_NEG, cb, -1, 0));
    }
  } else if (n.op == EOP_DIV) {
    if (cb >= 0 && eg->has_const[cb] && eg->const_fval[cb] == 1.0)
      EGMerge(eg, ec, ca);
  }

  if ((n.op == EOP_ADD || n.op == EOP_MUL) &&
      ((ca >= 0 && eg->has_const[ca]) || (cb >= 0 && eg->has_const[cb]))) {
    int c_class = (cb >= 0 && eg->has_const[cb]) ? cb : ca;
    int sub_class = (c_class == cb) ? ca : cb;
    double c2 = eg->const_fval[c_class];
    for (int k = 0; k < snap && eg->node_count < EG_MAX_NODES - 4; k++) {
      ENode *sn = &eg->nodes[k];
      if (EGFind(eg, sn->eclass) != sub_class || sn->op != n.op)
        continue;
      int sa = EGFind(eg, sn->a);
      int sb = EGFind(eg, sn->b);
      int sc_cls = -1, x_cls = -1;
      if (sb >= 0 && eg->has_const[sb]) {
        sc_cls = sb;
        x_cls = sa;
      } else if (sa >= 0 && eg->has_const[sa]) {
        sc_cls = sa;
        x_cls = sb;
      }
      if (sc_cls >= 0 && x_cls >= 0) {
        double c1 = eg->const_fval[sc_cls];
        double combined = (n.op == EOP_ADD) ? (c1 + c2) : (c1 * c2);
        int cc = EGAddConstF64(eg, combined);
        if (cc >= 0)
          EGMerge(eg, ec, EGAddNode(eg, n.op, x_cls, cc, 0));
        break;
      }
    }
  }
}

static void EGApplyRewrites(EGraph *eg) {
  for (int pass = 0; pass < 5; pass++) {
    int snap = eg->node_count;
    int prev_merges = eg->merges;
    for (int i = 0; i < snap && eg->node_count < EG_MAX_NODES - 8; i++) {
      ENode n = eg->nodes[i];
      int ec = EGFind(eg, n.eclass);
      int ca = (n.a >= 0) ? EGFind(eg, n.a) : -1;
      int cb = (n.b >= 0) ? EGFind(eg, n.b) : -1;
      if (n.op == EOP_VAR || n.op == EOP_CONST)
        continue;

      if (eg->is_fp) {
        EGApplyRewritesFP(eg, n, ec, ca, cb, snap);
      } else {
        if (ca >= 0 && cb >= 0 && eg->has_const[ca] &&
            eg->has_const[cb]) {
                int64_t va = eg->const_val[ca], vb = eg->const_val[cb], vr = 0;
                int ok = 1;
                if (n.op == EOP_ADD)
                  SafeAdd64(va, vb, &vr);
                else if (n.op == EOP_SUB)
                  SafeSub64(va, vb, &vr);
                else if (n.op == EOP_MUL)
                  SafeMul64(va, vb, &vr);
                else if (n.op == EOP_AND)
                  vr = va & vb;
                else if (n.op == EOP_OR)
                  vr = va | vb;
                else if (n.op == EOP_XOR)
                  vr = va ^ vb;
                else if (n.op == EOP_SHL && vb >= 0 && vb < 63)
                  vr = (int64_t)((uint64_t)va << vb);
                else if (n.op == EOP_SHR && vb >= 0 && vb < 63)
                  vr = va >> vb;
                else
                  ok = 0;
                if (ok)
                  EGMerge(eg, ec, EGAddNode(eg, EOP_CONST, -1, -1, vr));
              } else if (n.op == EOP_NEG && ca >= 0 && eg->has_const[ca]) {
                EGMerge(
                    eg, ec,
                    EGAddNode(eg, EOP_CONST, -1, -1,
                              (int64_t)(0ULL - (uint64_t)eg->const_val[ca])));
              }

              /* Identities and strength reductions */
              if (n.op == EOP_ADD) {
                if (cb >= 0 && eg->has_const[cb] && eg->const_val[cb] == 0)
                  EGMerge(eg, ec, ca);
                if (ca >= 0 && eg->has_const[ca] && eg->const_val[ca] == 0)
                  EGMerge(eg, ec, cb);
                /* (a - b) + b -> a */
                for (int k = 0; k < snap; k++) {
                  ENode *sn = &eg->nodes[k];
                  if (sn->op == EOP_SUB && EGFind(eg, sn->eclass) == ca &&
                      EGFind(eg, sn->b) == cb) {
                    EGMerge(eg, ec, EGFind(eg, sn->a));
                  } else if (sn->op == EOP_SUB &&
                             EGFind(eg, sn->eclass) == cb &&
                             EGFind(eg, sn->b) == ca) {
                    EGMerge(eg, ec, EGFind(eg, sn->a));
                  }
                }
              } else if (n.op == EOP_SUB) {
                if (cb >= 0 && eg->has_const[cb] && eg->const_val[cb] == 0)
                  EGMerge(eg, ec, ca);
                if (ca == cb)
                  EGMerge(eg, ec, EGAddNode(eg, EOP_CONST, -1, -1, 0));
                /* (a + b) - b -> a */
                for (int k = 0; k < snap; k++) {
                  ENode *sn = &eg->nodes[k];
                  if (sn->op == EOP_ADD && EGFind(eg, sn->eclass) == ca) {
                    int sa = EGFind(eg, sn->a), sb = EGFind(eg, sn->b);
                    if (sb == cb)
                      EGMerge(eg, ec, sa);
                    else if (sa == cb)
                      EGMerge(eg, ec, sb);
                  }
                }
              } else if (n.op == EOP_NEG || n.op == EOP_BITNOT) {
                for (int k = 0; k < snap; k++) {
                  ENode *sn = &eg->nodes[k];
                  if (sn->op == n.op && EGFind(eg, sn->eclass) == ca) {
                    EGMerge(eg, ec, EGFind(eg, sn->a));
                    break;
                  }
                }
              } else if (n.op == EOP_MUL) {
                if (cb >= 0 && eg->has_const[cb]) {
                  int64_t cv = eg->const_val[cb];
                  if (cv == 0)
                    EGMerge(eg, ec, EGAddNode(eg, EOP_CONST, -1, -1, 0));
                  else if (cv == 1)
                    EGMerge(eg, ec, ca);
                  else if (cv == -1)
                    EGMerge(eg, ec, EGAddNode(eg, EOP_NEG, ca, -1, 0));
                  else {
                    int sh = Pow2Log2(cv);
                    if (sh > 0 && sh < 30) {
                      int shc = EGAddNode(eg, EOP_CONST, -1, -1, sh);
                      EGMerge(eg, ec, EGAddNode(eg, EOP_SHL, ca, shc, 0));
                    }
                  }
                }
                if (ca >= 0 && eg->has_const[ca]) {
                  int64_t cv = eg->const_val[ca];
                  if (cv == 0)
                    EGMerge(eg, ec, EGAddNode(eg, EOP_CONST, -1, -1, 0));
                  else if (cv == 1)
                    EGMerge(eg, ec, cb);
                  else if (cv == -1)
                    EGMerge(eg, ec, EGAddNode(eg, EOP_NEG, cb, -1, 0));
                  else {
                    int sh = Pow2Log2(cv);
                    if (sh > 0 && sh < 30) {
                      int shc = EGAddNode(eg, EOP_CONST, -1, -1, sh);
                      EGMerge(eg, ec, EGAddNode(eg, EOP_SHL, cb, shc, 0));
                    }
                  }
                }
              } else if (n.op == EOP_XOR) {
                if (cb >= 0 && eg->has_const[cb] && eg->const_val[cb] == 0)
                  EGMerge(eg, ec, ca);
                if (ca >= 0 && eg->has_const[ca] && eg->const_val[ca] == 0)
                  EGMerge(eg, ec, cb);
                if (ca == cb)
                  EGMerge(eg, ec, EGAddNode(eg, EOP_CONST, -1, -1, 0));
                for (int k = 0; k < snap; k++) {
                  ENode *sn = &eg->nodes[k];
                  if (sn->op == EOP_XOR && EGFind(eg, sn->eclass) == ca) {
                    int sa = EGFind(eg, sn->a), sb = EGFind(eg, sn->b);
                    if (sb == cb)
                      EGMerge(eg, ec, sa);
                    else if (sa == cb)
                      EGMerge(eg, ec, sb);
                  }
                }
              } else if (n.op == EOP_AND) {
                if (cb >= 0 && eg->has_const[cb] && eg->const_val[cb] == 0)
                  EGMerge(eg, ec, EGAddNode(eg, EOP_CONST, -1, -1, 0));
                if (ca == cb)
                  EGMerge(eg, ec, ca);
              } else if (n.op == EOP_OR) {
                if (cb >= 0 && eg->has_const[cb] && eg->const_val[cb] == 0)
                  EGMerge(eg, ec, ca);
                if (ca == cb)
                  EGMerge(eg, ec, ca);
              }

              /* Associative constant folding: (x + c1) + c2 -> x + (c1 + c2),
               * (x * c1) * c2 */
              if ((n.op == EOP_ADD || n.op == EOP_MUL || n.op == EOP_XOR) &&
                  ((ca >= 0 && eg->has_const[ca]) ||
                   (cb >= 0 && eg->has_const[cb]))) {
                int c_class = (cb >= 0 && eg->has_const[cb]) ? cb : ca;
                int sub_class = (c_class == cb) ? ca : cb;
                int64_t c2 = eg->const_val[c_class];
                for (int k = 0; k < snap && eg->node_count < EG_MAX_NODES - 4;
                     k++) {
                  ENode *sn = &eg->nodes[k];
                  if (EGFind(eg, sn->eclass) != sub_class || sn->op != n.op)
                    continue;
                  int sa = EGFind(eg, sn->a);
                  int sb = EGFind(eg, sn->b);
                  int sc_cls = -1, x_cls = -1;
                  if (sb >= 0 && eg->has_const[sb]) {
                    sc_cls = sb;
                    x_cls = sa;
                  } else if (sa >= 0 && eg->has_const[sa]) {
                    sc_cls = sa;
                    x_cls = sb;
                  }
                  if (sc_cls >= 0 && x_cls >= 0) {
                    int64_t combined = 0;
                    int64_t c1 = eg->const_val[sc_cls];
                    if (n.op == EOP_ADD)
                      SafeAdd64(c1, c2, &combined);
                    else if (n.op == EOP_MUL)
                      SafeMul64(c1, c2, &combined);
                    else
                      combined = c1 ^ c2;
                    int cc = EGAddNode(eg, EOP_CONST, -1, -1, combined);
                    if (cc >= 0)
                      EGMerge(eg, ec, EGAddNode(eg, n.op, x_cls, cc, 0));
                    break;
                  }
                }
              }
            }
            /* Distributivity factoring (both i64 and f64): (a * b) + (a * c) -> a * (b + c) */
            if (n.op == EOP_ADD && ca >= 0 && cb >= 0) {
              for (int k = 0; k < snap && eg->node_count < EG_MAX_NODES - 4; k++) {
                ENode *ml = &eg->nodes[k];
                if (EGFind(eg, ml->eclass) != ca || ml->op != EOP_MUL)
                  continue;
                for (int m = 0; m < snap && eg->node_count < EG_MAX_NODES - 4; m++) {
                  ENode *mr = &eg->nodes[m];
                  if (EGFind(eg, mr->eclass) != cb || mr->op != EOP_MUL)
                    continue;
                  int la = EGFind(eg, ml->a), lb = EGFind(eg, ml->b);
                  int ra = EGFind(eg, mr->a), rb = EGFind(eg, mr->b);
                  int common = -1, x1 = -1, x2 = -1;
                  if (la == ra)      { common = la; x1 = lb; x2 = rb; }
                  else if (la == rb) { common = la; x1 = lb; x2 = ra; }
                  else if (lb == ra) { common = lb; x1 = la; x2 = rb; }
                  else if (lb == rb) { common = lb; x1 = la; x2 = ra; }
                  if (common >= 0) {
                    int sum_c = EGAddNode(eg, EOP_ADD, x1, x2, 0);
                    if (sum_c >= 0) {
                      int fact = EGAddNode(eg, EOP_MUL, common, sum_c, 0);
                      if (fact >= 0)
                        EGMerge(eg, ec, fact);
                    }
                  }
                }
              }
            }
    }
    while (EGCongruenceRebuild(eg)) {
    }
    if (eg->merges == prev_merges && eg->node_count == snap)
      break;
  }
}

static void EGComputeCosts(EGraph *eg) {
  for (int c = 0; c < eg->class_count; c++) {
    eg->best_cost[c] = 1000000;
    eg->best_node[c] = -1;
  }
  for (int iter = 0; iter < 32; iter++) {
    int changed = 0;
    for (int i = 0; i < eg->node_count; i++) {
      ENode *n = &eg->nodes[i];
      int c = EGFind(eg, n->eclass);
      int cost = EOpCost(n->op);
      if (n->a >= 0) {
        int ca = EGFind(eg, n->a);
        if (ca == c)
          continue;
        cost += eg->best_cost[ca];
      }
      if (n->b >= 0) {
        int cb = EGFind(eg, n->b);
        if (cb == c)
          continue;
        cost += eg->best_cost[cb];
      }
      if (cost < eg->best_cost[c]) {
        eg->best_cost[c] = cost;
        eg->best_node[c] = i;
        changed = 1;
      }
    }
    if (!changed)
      break;
  }
}

static int EmitClassVreg(EGraph *eg, int c, int target_vreg, int *class_vreg,
                         int *visiting, MIRInst *out_buf, int *out_cnt,
                         int out_cap, int *next_vreg, int line) {
  c = EGFind(eg, c);
  if (c < 0 || c >= eg->class_count)
    return -1;
  if (class_vreg[c] >= 0)
    return class_vreg[c];
  if (visiting[c])
    return -1;
  int bidx = eg->best_node[c];
  if (bidx < 0 || bidx >= eg->node_count)
    return -1;

  ENode bn = eg->nodes[bidx];
  if (bn.op == EOP_VAR) {
    int v = (int)bn.ival;
    class_vreg[c] = v;
    return v;
  }

  visiting[c] = 1;
  int lv = -1, rv = -1;
  if (bn.a >= 0) {
    lv = EmitClassVreg(eg, bn.a, -1, class_vreg, visiting, out_buf, out_cnt,
                       out_cap, next_vreg, line);
    if (lv < 0) {
      visiting[c] = 0;
      return -1;
    }
  }
  if (bn.b >= 0) {
    rv = EmitClassVreg(eg, bn.b, -1, class_vreg, visiting, out_buf, out_cnt,
                       out_cap, next_vreg, line);
    if (rv < 0) {
      visiting[c] = 0;
      return -1;
    }
  }
  visiting[c] = 0;

  if (*out_cnt >= out_cap)
    return -1;
  int dst = (target_vreg >= 0) ? target_vreg : ((*next_vreg)++);
  MIRInst ni;
  memset(&ni, 0, sizeof(ni));
  ni.op = EOpToMIR(bn.op, eg->is_fp);
  ni.dst = dst;
  ni.ty = MIRMkTy(eg->is_fp ? MIR_TY_F64 : MIR_TY_I64);
  ni.lhs = lv;
  ni.rhs = rv;
  ni.val = -1;
  ni.cond = -1;
  ni.ival = (bn.op == EOP_CONST && !eg->is_fp) ? bn.ival : 0;
  ni.fval = (bn.op == EOP_CONST && eg->is_fp) ? bn.fval : 0.0;
  ni.target_bb = -1;
  ni.else_bb = -1;
  ni.line = line;
  out_buf[(*out_cnt)++] = ni;
  class_vreg[c] = dst;
  return dst;
}

static int IdxInWindow(const int *pure_idxs, int pure_count, int idx) {
  for (int k = 0; k < pure_count; k++) {
    if (pure_idxs[k] == idx)
      return 1;
    if (pure_idxs[k] > idx)
      break;
  }
  return 0;
}

static void OptimizeBlockEGraphWindow(MIRFunc *fn, MIRBlock *bb,
                                      const int *pure_idxs, int pure_count,
                                      int is_fp, MIREGraphStats *stats) {
  if (pure_count < 2)
    return;
  int pure_start = pure_idxs[0];
  int pure_end = pure_idxs[pure_count - 1];

  EGraph *eg = (EGraph *)calloc(1, sizeof(EGraph));
  if (!eg)
    return;
  eg->is_fp = is_fp;
  int *vreg_class = (int *)malloc((size_t)(fn->next_vreg + 16) * sizeof(int));
  int *root_vregs = (int *)malloc((size_t)pure_count * sizeof(int));
  int *orig_costs = (int *)malloc((size_t)pure_count * sizeof(int));
  if (!vreg_class || !root_vregs || !orig_costs) {
    free(eg);
    free(vreg_class);
    free(root_vregs);
    free(orig_costs);
    return;
  }
  for (int v = 0; v < fn->next_vreg + 16; v++)
    vreg_class[v] = -1;

  int num_roots = 0;
  for (int p = 0; p < pure_count; p++) {
    MIRInst *in = &bb->insts[pure_idxs[p]];
    if ((!is_fp && in->op == MIR_CONST_INT) ||
        (is_fp && in->op == MIR_CONST_FLOAT)) {
      int ec = is_fp ? EGAddConstF64(eg, in->fval)
                     : EGAddNode(eg, EOP_CONST, -1, -1, in->ival);
      if (ec >= 0 && in->dst >= 0 && in->dst < fn->next_vreg + 16)
        vreg_class[in->dst] = ec;
      root_vregs[num_roots] = in->dst;
      orig_costs[num_roots++] = 1;
    } else {
      int unary = 0;
      EOp eop = MIRToEOp(in->op, &unary);
      int lc = (in->lhs >= 0 && in->lhs < fn->next_vreg + 16)
                   ? vreg_class[in->lhs]
                   : -1;
      if (lc < 0 && in->lhs >= 0) {
        lc = EGAddNode(eg, EOP_VAR, -1, -1, in->lhs);
        if (in->lhs < fn->next_vreg + 16)
          vreg_class[in->lhs] = lc;
      }
      int rc = -1;
      if (!unary && in->rhs >= 0) {
        rc = (in->rhs < fn->next_vreg + 16) ? vreg_class[in->rhs] : -1;
        if (rc < 0) {
          rc = EGAddNode(eg, EOP_VAR, -1, -1, in->rhs);
          if (in->rhs < fn->next_vreg + 16)
            vreg_class[in->rhs] = rc;
        }
      }
      int ec = EGAddNode(eg, eop, lc, rc, 0);
      if (ec >= 0 && in->dst >= 0 && in->dst < fn->next_vreg + 16)
        vreg_class[in->dst] = ec;
      root_vregs[num_roots] = in->dst;
      orig_costs[num_roots++] = EOpCost(eop);
    }
  }

  EGApplyRewrites(eg);
  EGComputeCosts(eg);
  if (stats) {
    stats->eclasses_created += eg->class_count;
    stats->merges_performed += eg->merges;
  }

  int last_vreg = root_vregs[num_roots - 1];
  int last_ec = (last_vreg >= 0 && last_vreg < fn->next_vreg + 16)
                    ? EGFind(eg, vreg_class[last_vreg])
                    : -1;
  int orig_total = 0;
  for (int k = 0; k < num_roots; k++)
    orig_total += orig_costs[k];

  if (last_ec >= 0 && eg->best_cost[last_ec] < orig_total) {
    int class_vreg[EG_MAX_CLASSES];
    int visiting[EG_MAX_CLASSES];
    for (int c = 0; c < EG_MAX_CLASSES; c++) {
      class_vreg[c] = -1;
      visiting[c] = 0;
    }
    /* Preserve any intermediate root vregs referenced after pure_end or on
     * skipped insns */
    int *used_after = (int *)calloc((size_t)(fn->next_vreg + 16), sizeof(int));
    MIRInst *emit_buf =
        (MIRInst *)calloc((size_t)EG_MAX_NODES, sizeof(MIRInst));
    if (used_after && emit_buf) {
      for (int b2 = 0; b2 < fn->block_count; b2++) {
        MIRBlock *ob = &fn->blocks[b2];
        int start_j = (ob == bb) ? pure_start : 0;
        for (int j = start_j; j < ob->inst_count; j++) {
          MIRInst *oi = &ob->insts[j];
          if (oi->op == MIR_NOP)
            continue;
          if (ob == bb && j <= pure_end &&
              IdxInWindow(pure_idxs, pure_count, j))
            continue;
          if (oi->lhs >= 0 && oi->lhs < fn->next_vreg)
            used_after[oi->lhs] = 1;
          if (oi->rhs >= 0 && oi->rhs < fn->next_vreg)
            used_after[oi->rhs] = 1;
          if (oi->val >= 0 && oi->val < fn->next_vreg)
            used_after[oi->val] = 1;
          if (oi->cond >= 0 && oi->cond < fn->next_vreg)
            used_after[oi->cond] = 1;
          for (int a = 0; a < oi->argc; a++) {
            if (oi->args[a] >= 0 && oi->args[a] < fn->next_vreg)
              used_after[oi->args[a]] = 1;
          }
        }
      }
      int emit_cnt = 0;
      int tmp_next = fn->next_vreg;
      int ok_emit = 1;
      int *remap = (int *)malloc((size_t)(fn->next_vreg + 16) * sizeof(int));
      int has_remap = 0;
      if (!remap)
        ok_emit = 0;
      for (int v = 0; ok_emit && v < fn->next_vreg + 16; v++)
        remap[v] = -1;
      for (int r = 0; ok_emit && r < num_roots; r++) {
        int rv = root_vregs[r];
        if (rv >= 0 && rv < fn->next_vreg && used_after[rv]) {
          int ec = EGFind(eg, vreg_class[rv]);
          int bnode =
              (ec >= 0 && ec < eg->class_count) ? eg->best_node[ec] : -1;
          if (bnode >= 0 && eg->nodes[bnode].op == EOP_VAR) {
            remap[rv] = (int)eg->nodes[bnode].ival;
            has_remap = 1;
          } else {
            int got = EmitClassVreg(eg, ec, rv, class_vreg, visiting, emit_buf,
                                    &emit_cnt, EG_MAX_NODES, &tmp_next,
                                    bb->insts[pure_start].line);
            if (got < 0) {
              ok_emit = 0;
              break;
            }
            if (got != rv) {
              remap[rv] = got;
              has_remap = 1;
            }
          }
        }
      }
      if (ok_emit && (emit_cnt < pure_count || has_remap) &&
          emit_cnt <= pure_count) {
        int old_nv = fn->next_vreg;
        fn->next_vreg = tmp_next;
        int offset = pure_count - emit_cnt;
        for (int k = 0; k < offset; k++) {
          int idx = pure_idxs[k];
          bb->insts[idx].op = MIR_NOP;
          bb->insts[idx].dst = -1;
        }
        for (int k = 0; k < emit_cnt; k++) {
          int idx = pure_idxs[offset + k];
          free(bb->insts[idx].sval);
          free(bb->insts[idx].args);
          bb->insts[idx] = emit_buf[k];
        }
        if (has_remap) {
          for (int b2 = 0; b2 < fn->block_count; b2++) {
            MIRBlock *ob = &fn->blocks[b2];
            int start_j = (ob == bb) ? pure_start : 0;
            for (int j = start_j; j < ob->inst_count; j++) {
              MIRInst *oi = &ob->insts[j];
              if (oi->op == MIR_NOP)
                continue;
              if (ob == bb && j <= pure_end &&
                  IdxInWindow(pure_idxs, pure_count, j))
                continue;
              if (oi->lhs >= 0 && oi->lhs < old_nv && remap[oi->lhs] >= 0)
                oi->lhs = remap[oi->lhs];
              if (oi->rhs >= 0 && oi->rhs < old_nv && remap[oi->rhs] >= 0)
                oi->rhs = remap[oi->rhs];
              if (oi->val >= 0 && oi->val < old_nv && remap[oi->val] >= 0)
                oi->val = remap[oi->val];
              if (oi->cond >= 0 && oi->cond < old_nv && remap[oi->cond] >= 0)
                oi->cond = remap[oi->cond];
              for (int a = 0; a < oi->argc; a++) {
                if (oi->args[a] >= 0 && oi->args[a] < old_nv &&
                    remap[oi->args[a]] >= 0)
                  oi->args[a] = remap[oi->args[a]];
              }
            }
          }
        }
        if (stats) {
          stats->blocks_optimized++;
          if (pure_count > emit_cnt)
            stats->nodes_eliminated += (pure_count - emit_cnt);
        }
      }
      free(remap);
    }
    free(used_after);
    free(emit_buf);
  }

  free(eg);
  free(vreg_class);
  free(root_vregs);
  free(orig_costs);
}

static void OptimizeBlockEGraph(MIRFunc *fn, MIRBlock *bb,
                                MIREGraphStats *stats) {
  if (!fn || !bb || bb->inst_count < 2)
    return;
  int pure_idxs[256];
  for (int mode = 0; mode < 2; mode++) {
    int is_fp = mode;
    MIRTypeKind target_ty = is_fp ? MIR_TY_F64 : MIR_TY_I64;
    int pure_count = 0;
    for (int i = 0; i < bb->inst_count; i++) {
      MIRInst *in = &bb->insts[i];
      int unary = 0;
      EOp eop = MIRToEOp(in->op, &unary);
      int op_ok = (eop != EOP_NONE && (int)eop >= 0) &&
                  (!is_fp || eop == EOP_ADD || eop == EOP_SUB ||
                   eop == EOP_MUL || eop == EOP_DIV || eop == EOP_NEG);
      int const_ok = (!is_fp && in->op == MIR_CONST_INT) ||
                     (is_fp && in->op == MIR_CONST_FLOAT);
      int is_pure_arith = (in->ty.kind == target_ty && (const_ok || op_ok));
      if (is_pure_arith && in->dst >= 0 && pure_count < 256) {
        pure_idxs[pure_count++] = i;
      } else if (in->op == MIR_NOP || in->op == MIR_ALLOCA) {
        continue;
      } else {
        if (pure_count >= 2) {
          OptimizeBlockEGraphWindow(fn, bb, pure_idxs, pure_count, is_fp,
                                    stats);
        }
        pure_count = 0;
        if (is_pure_arith && in->dst >= 0) {
          pure_idxs[pure_count++] = i;
        }
      }
    }
    if (pure_count >= 2) {
      OptimizeBlockEGraphWindow(fn, bb, pure_idxs, pure_count, is_fp, stats);
    }
  }
}

static void CompactLinearSuperblocks(MIRFunc *fn) {
  if (!fn || fn->block_count < 2)
    return;
  int progress = 1;
  while (progress) {
    progress = 0;
    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      if (bb->inst_count <= 0)
        continue;
      MIRInst *term = &bb->insts[bb->inst_count - 1];
      if (term->op != MIR_BR)
        continue;
      int tgt = term->target_bb;
      if (tgt <= 0 || tgt >= fn->block_count || tgt == b)
        continue;
      MIRBlock *tb = &fn->blocks[tgt];
      if (tb->inst_count <= 0 || tb->pred_count != 1)
        continue;
      int has_phi = 0;
      for (int i = 0; i < tb->inst_count; i++) {
        if (tb->insts[i].op == MIR_PHI) {
          has_phi = 1;
          break;
        }
      }
      if (has_phi)
        continue;
      int need = bb->inst_count - 1 + tb->inst_count;
      if (need > bb->inst_cap) {
        int ncap = (bb->inst_cap > 0) ? bb->inst_cap * 2 : 16;
        while (ncap < need)
          ncap *= 2;
        MIRInst *np =
            (MIRInst *)realloc(bb->insts, (size_t)ncap * sizeof(MIRInst));
        if (!np)
          continue;
        bb->insts = np;
        bb->inst_cap = ncap;
        term = &bb->insts[bb->inst_count - 1];
      }
      free(term->sval);
      free(term->args);
      bb->inst_count--;
      for (int i = 0; i < tb->inst_count; i++) {
        bb->insts[bb->inst_count++] = tb->insts[i];
      }
      memset(&tb->insts[0], 0, sizeof(MIRInst));
      tb->insts[0].op = MIR_RET;
      tb->insts[0].dst = -1;
      tb->insts[0].lhs = -1;
      tb->insts[0].rhs = -1;
      tb->insts[0].val = -1;
      tb->insts[0].cond = -1;
      tb->insts[0].target_bb = -1;
      tb->insts[0].else_bb = -1;
      tb->inst_count = 1;
      tb->pred_count = 0;
      bb->terminated = tb->terminated;
      /* Copy tb's successors into bb and update preds of those successors */
      free(bb->succs);
      bb->succs = tb->succs;
      bb->succ_count = tb->succ_count;
      tb->succs = NULL;
      tb->succ_count = 0;
      for (int s = 0; s < bb->succ_count; s++) {
        int sbb = bb->succs[s];
        if (sbb >= 0 && sbb < fn->block_count) {
          MIRBlock *sb = &fn->blocks[sbb];
          for (int p = 0; p < sb->pred_count; p++) {
            if (sb->preds[p] == tgt)
              sb->preds[p] = b;
          }
        }
      }
      progress = 1;
    }
  }
}

int MIREGraphOptimize(MIRModule *m, MIREGraphStats *stats_out) {
  MIREGraphStats stats = {0};
  if (!m) {
    if (stats_out)
      *stats_out = stats;
    return 0;
  }
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    CompactLinearSuperblocks(fn);
    for (int b = 0; b < fn->block_count; b++) {
      OptimizeBlockEGraph(fn, &fn->blocks[b], &stats);
    }
  }
  if (stats.nodes_eliminated > 0) {
    MIRConstFoldAndDCE(m);
  }
  if (stats_out)
    *stats_out = stats;
  return stats.nodes_eliminated;
}
