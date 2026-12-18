// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "verifier.h"
#include "compiler_internal.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  int64_t lo;
  int64_t hi;
  int non_zero;
} Interval;

typedef struct {
  char name[128];
  Interval iv;
} VarInterval;

typedef struct {
  VarInterval *vars;
  int count;
  int cap;
} VerifyEnv;

static void VerifyEnvInit(VerifyEnv *env) {
  if (!env)
    return;
  env->vars = NULL;
  env->count = 0;
  env->cap = 0;
}

static void VerifyEnvFree(VerifyEnv *env) {
  if (!env)
    return;
  free(env->vars);
  env->vars = NULL;
  env->count = 0;
  env->cap = 0;
}

static Interval IvAny(void) {
  Interval iv = {INT64_MIN / 4, INT64_MAX / 4, 0};
  return iv;
}

static Interval IvConst(int64_t v) {
  Interval iv = {v, v, (v != 0) ? 1 : 0};
  return iv;
}

static int IvContainsZero(Interval iv) {
    if (iv.lo == 0 && iv.hi == 0) return 1;
  if (iv.non_zero)
    return 0;
  return (iv.lo <= 0 && iv.hi >= 0);
}

static int VerifySet(VerifyEnv *env, const char *name, Interval iv) {
  if (!env || !name || !name[0])
    return 1;
  for (int i = 0; i < env->count; i++) {
    if (strcmp(env->vars[i].name, name) == 0) {
      env->vars[i].iv = iv;
      return 1;
    }
  }
  if (env->count >= env->cap) {
    int ncap = env->cap > 0 ? env->cap * 2 : 32;
    VarInterval *nv =
        (VarInterval *)realloc(env->vars, (size_t)ncap * sizeof(VarInterval));
    if (!nv)
      return 0;
    env->vars = nv;
    env->cap = ncap;
  }
  CompSafeCopy(env->vars[env->count].name, sizeof(env->vars[env->count].name),
               name);
  env->vars[env->count].iv = iv;
  env->count++;
  return 1;
}

static int VerifyEnvCopy(VerifyEnv *dst, const VerifyEnv *src) {
  VerifyEnvInit(dst);
  if (!src || src->count == 0)
    return 1;
  dst->vars = (VarInterval *)malloc((size_t)src->count * sizeof(VarInterval));
  if (!dst->vars)
    return 0;
  memcpy(dst->vars, src->vars, (size_t)src->count * sizeof(VarInterval));
  dst->count = src->count;
  dst->cap = src->count;
  return 1;
}

static Interval VerifyGet(const VerifyEnv *env, const char *name) {
  if (!name)
    return IvAny();
  for (int i = env->count - 1; i >= 0; i--) {
    if (strcmp(env->vars[i].name, name) == 0)
      return env->vars[i].iv;
  }
  return IvAny();
}

#define IV_MIN (INT64_MIN / 4)
#define IV_MAX (INT64_MAX / 4)

static int64_t IvClamp(int64_t x) {
  if (x < IV_MIN)
    return IV_MIN;
  if (x > IV_MAX)
    return IV_MAX;
  return x;
}

static int64_t IvAddSat(int64_t a, int64_t b) {
  if (b > 0 && a > IV_MAX - b)
    return IV_MAX;
  if (b < 0 && a < IV_MIN - b)
    return IV_MIN;
  return IvClamp(a + b);
}

static int64_t IvSubSat(int64_t a, int64_t b) {
  if (b < 0 && a > IV_MAX + b)
    return IV_MAX;
  if (b > 0 && a < IV_MIN + b)
    return IV_MIN;
  return IvClamp(a - b);
}

static int64_t IvMulSat(int64_t a, int64_t b) {
  if (a == 0 || b == 0)
    return 0;
  uint64_t ua = a < 0 ? (uint64_t)(-(a + 1)) + 1ULL : (uint64_t)a;
  uint64_t ub = b < 0 ? (uint64_t)(-(b + 1)) + 1ULL : (uint64_t)b;
  int neg = (a < 0) != (b < 0);
  if (ua > (uint64_t)IV_MAX / ub)
    return neg ? IV_MIN : IV_MAX;
  int64_t prod = (int64_t)(ua * ub);
  return neg ? -prod : prod;
}

static Interval EvalIv(const VerifyEnv *env, Node *n) {
  if (!n)
    return IvAny();
  if (n->type == NINT)
    return IvConst(IvClamp(n->ival));
  if (n->type == NBOOL)
    return IvConst(n->ival ? 1 : 0);
  if (n->type == NIDENT && n->sval)
    return VerifyGet(env, n->sval);
  if (n->type == NUNOP && n->unop.op && strcmp(n->unop.op, "-") == 0) {
    Interval a = EvalIv(env, n->unop.operand);
    Interval r = {IvClamp(a.hi <= IV_MIN ? IV_MAX : -a.hi),
                  IvClamp(a.lo <= IV_MIN ? IV_MAX : -a.lo), a.non_zero};
    return r;
  }
  if (n->type == NBINOP && n->binop.op) {
    Interval a = EvalIv(env, n->binop.left);
    Interval b = EvalIv(env, n->binop.right);
    const char *op = n->binop.op;
    if (strcmp(op, "+") == 0) {
      Interval r = {IvAddSat(a.lo, b.lo), IvAddSat(a.hi, b.hi), 0};
      if (r.lo > 0 || r.hi < 0)
        r.non_zero = 1;
      return r;
    }
    if (strcmp(op, "-") == 0) {
      Interval r = {IvSubSat(a.lo, b.hi), IvSubSat(a.hi, b.lo), 0};
      if (r.lo > 0 || r.hi < 0)
        r.non_zero = 1;
      return r;
    }
    if (strcmp(op, "*") == 0) {
      int64_t p1 = IvMulSat(a.lo, b.lo), p2 = IvMulSat(a.lo, b.hi);
      int64_t p3 = IvMulSat(a.hi, b.lo), p4 = IvMulSat(a.hi, b.hi);
      int64_t mn = p1, mx = p1;
      if (p2 < mn) mn = p2;
      if (p2 > mx) mx = p2;
      if (p3 < mn) mn = p3;
      if (p3 > mx) mx = p3;
      if (p4 < mn) mn = p4;
      if (p4 > mx) mx = p4;
      Interval r = {mn, mx, (a.non_zero && b.non_zero) ? 1 : 0};
      return r;
    }
    if (strcmp(op, "/") == 0 && !IvContainsZero(b)) {
      if (a.lo == a.hi && b.lo == b.hi && b.lo != 0 &&
          !(a.lo == INT64_MIN && b.lo == -1)) {
        return IvConst(a.lo / b.lo);
      }
      return IvAny();
    }
    if (strcmp(op, "==") == 0) {
      if (a.lo == a.hi && b.lo == b.hi)
        return IvConst(a.lo == b.lo);
      if (a.hi < b.lo || b.hi < a.lo)
        return IvConst(0);
    }
    if (strcmp(op, "!=") == 0) {
      if (a.lo == a.hi && b.lo == b.hi)
        return IvConst(a.lo != b.lo);
      if (a.hi < b.lo || b.hi < a.lo)
        return IvConst(1);
      if (b.lo == 0 && b.hi == 0 && a.non_zero)
        return IvConst(1);
    }
    if (strcmp(op, "<") == 0) {
      if (a.hi < b.lo)
        return IvConst(1);
      if (a.lo >= b.hi)
        return IvConst(0);
    }
    if (strcmp(op, "<=") == 0) {
      if (a.hi <= b.lo)
        return IvConst(1);
      if (a.lo > b.hi)
        return IvConst(0);
    }
    if (strcmp(op, ">") == 0) {
      if (a.lo > b.hi)
        return IvConst(1);
      if (a.hi <= b.lo)
        return IvConst(0);
    }
    if (strcmp(op, ">=") == 0) {
      if (a.lo >= b.hi)
        return IvConst(1);
      if (a.hi < b.lo)
        return IvConst(0);
    }
    if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
        strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
        strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
      return (Interval){0, 1, 0};
    }
  }
  return IvAny();
}

static void AssumeCond(VerifyEnv *env, Node *cond, int truth) {
  if (!cond) return;
  if (cond->type == NUNOP && cond->unop.op && strcmp(cond->unop.op, "!") == 0) {
    AssumeCond(env, cond->unop.operand, !truth);
    return;
  }
  if (cond->type != NBINOP || !cond->binop.op)
    return;
  if (strcmp(cond->binop.op, "&&") == 0 && truth) {
    AssumeCond(env, cond->binop.left, 1);
    AssumeCond(env, cond->binop.right, 1);
    return;
  }
  if (strcmp(cond->binop.op, "||") == 0 && !truth) {
    AssumeCond(env, cond->binop.left, 0);
    AssumeCond(env, cond->binop.right, 0);
    return;
  }
  if (!cond->binop.left || cond->binop.left->type != NIDENT ||
      !cond->binop.left->sval)
    return;
  const char *vname = cond->binop.left->sval;
  Interval rhs = EvalIv(env, cond->binop.right);
  Interval cur = VerifyGet(env, vname);
  const char *op = cond->binop.op;
  if (!truth) {
    if (strcmp(op, "==") == 0)
      op = "!=";
    else if (strcmp(op, "!=") == 0)
      op = "==";
    else if (strcmp(op, "<") == 0)
      op = ">=";
    else if (strcmp(op, "<=") == 0)
      op = ">";
    else if (strcmp(op, ">") == 0)
      op = "<=";
    else if (strcmp(op, ">=") == 0)
      op = "<";
  }
  if (strcmp(op, "!=") == 0 && rhs.lo == 0 && rhs.hi == 0) {
    cur.non_zero = 1;
  } else if (strcmp(op, "==") == 0 && rhs.lo == rhs.hi) {
    cur = rhs;
  } else if (strcmp(op, ">") == 0) {
    if (rhs.lo + 1 > cur.lo)
      cur.lo = rhs.lo + 1;
    if (cur.lo > 0)
      cur.non_zero = 1;
  } else if (strcmp(op, ">=") == 0) {
    if (rhs.lo > cur.lo)
      cur.lo = rhs.lo;
    if (cur.lo > 0)
      cur.non_zero = 1;
  } else if (strcmp(op, "<") == 0) {
    if (rhs.hi - 1 < cur.hi)
      cur.hi = rhs.hi - 1;
    if (cur.hi < 0)
      cur.non_zero = 1;
  } else if (strcmp(op, "<=") == 0) {
    if (rhs.hi < cur.hi)
      cur.hi = rhs.hi;
    if (cur.hi < 0)
      cur.non_zero = 1;
  }
  VerifySet(env, vname, cur);
}

static void VerifyJoinEnv(VerifyEnv *dst, const VerifyEnv *a,
                          const VerifyEnv *b) {
  if (!dst || !a || !b)
    return;
  VerifyEnv res;
  VerifyEnvInit(&res);
  for (int i = 0; i < a->count; i++) {
    Interval ia = a->vars[i].iv;
    Interval ib = VerifyGet(b, a->vars[i].name);
    Interval joined;
    joined.lo = (ia.lo < ib.lo) ? ia.lo : ib.lo;
    joined.hi = (ia.hi > ib.hi) ? ia.hi : ib.hi;
    joined.non_zero = (ia.non_zero && ib.non_zero) ? 1 : 0;
    VerifySet(&res, a->vars[i].name, joined);
  }
  for (int i = 0; i < b->count; i++) {
    int seen = 0;
    for (int j = 0; j < res.count; j++) {
      if (strcmp(res.vars[j].name, b->vars[i].name) == 0) {
        seen = 1;
        break;
      }
    }
    if (!seen)
      VerifySet(&res, b->vars[i].name, IvAny());
  }
  VerifyEnvFree(dst);
  *dst = res;
}

static void WidenLoopModifiedVars(VerifyEnv *env, Node *n) {
  if (!env || !n)
    return;
  switch (n->type) {
  case NASSIGN:
    if (n->assign.target && n->assign.target->type == NIDENT &&
        n->assign.target->sval) {
      VerifySet(env, n->assign.target->sval, IvAny());
    }
    WidenLoopModifiedVars(env, n->assign.value);
    break;
  case NINC:
  case NDEC:
    if (n->incdec.expr && n->incdec.expr->type == NIDENT &&
        n->incdec.expr->sval) {
      VerifySet(env, n->incdec.expr->sval, IvAny());
    }
    break;
  case NBLOCK:
  case NPROGRAM:
    for (int i = 0; i < n->block.count; i++)
      WidenLoopModifiedVars(env, n->block.stmts[i]);
    break;
  case NIF:
    WidenLoopModifiedVars(env, n->ifn.then);
    WidenLoopModifiedVars(env, n->ifn.els);
    break;
  case NWHILE:
    WidenLoopModifiedVars(env, n->whilen.body);
    break;
  case NFOR:
    WidenLoopModifiedVars(env, n->forn.post);
    WidenLoopModifiedVars(env, n->forn.body);
    break;
  case NFORIN:
    if (n->forin.var)
      VerifySet(env, n->forin.var, IvAny());
    WidenLoopModifiedVars(env, n->forin.iter);
    WidenLoopModifiedVars(env, n->forin.body);
    break;
  case NTRYCATCH:
    if (n->trycatch.errvar)
      VerifySet(env, n->trycatch.errvar, IvAny());
    WidenLoopModifiedVars(env, n->trycatch.tryblock);
    WidenLoopModifiedVars(env, n->trycatch.catchblock);
    WidenLoopModifiedVars(env, n->trycatch.finallyblock);
    break;
  case NMATCH:
    WidenLoopModifiedVars(env, n->match.expr);
    for (int i = 0; i < n->match.count; i++) {
      WidenLoopModifiedVars(env, n->match.guards[i]);
      WidenLoopModifiedVars(env, n->match.bodies[i]);
    }
    break;
  case NUNSAFE:
  case NEXPRSTMT:
    WidenLoopModifiedVars(env, n->single.expr);
    break;
  case NREGION:
    WidenLoopModifiedVars(env, n->region.body);
    break;
  case NNURSERY:
    WidenLoopModifiedVars(env, n->nursery.body);
    break;
  case NATOMIC:
    WidenLoopModifiedVars(env, n->atomicn.body);
    break;
  case NTERNARY:
    WidenLoopModifiedVars(env, n->ternary.cond);
    WidenLoopModifiedVars(env, n->ternary.tval);
    WidenLoopModifiedVars(env, n->ternary.fval);
    break;
  default:
    break;
  }
}

static int VerifyStmtAlwaysReturns(Node *n) {
  if (!n)
    return 0;
  switch (n->type) {
  case NRETURN:
  case NTHROW:
    return 1;
  case NBLOCK:
  case NPROGRAM:
    for (int i = 0; i < n->block.count; i++) {
      if (VerifyStmtAlwaysReturns(n->block.stmts[i]))
        return 1;
    }
    return 0;
  case NIF:
    return VerifyStmtAlwaysReturns(n->ifn.then) &&
           VerifyStmtAlwaysReturns(n->ifn.els);
  default:
    return 0;
  }
}

static void VerifyNode(Compiler *c, VerifyEnv *env, Node *n, Node *current_fn) {
  if (!n)
    return;
  switch (n->type) {
  case NPROGRAM:
  case NBLOCK:
    for (int i = 0; i < n->block.count; i++)
      VerifyNode(c, env, n->block.stmts[i], current_fn);
    break;
  case NVARDECL:
  case NCONSTDECL:
    VerifyNode(c, env, n->decl.init, current_fn);
    if (n->decl.init)
      VerifySet(env, n->decl.name, EvalIv(env, n->decl.init));
    break;
  case NASSIGN:
    VerifyNode(c, env, n->assign.value, current_fn);
    if (n->assign.target && n->assign.target->type == NIDENT) {
      VerifySet(env, n->assign.target->sval, EvalIv(env, n->assign.value));
    }
    break;
  case NBINOP:
    VerifyNode(c, env, n->binop.left, current_fn);
    VerifyNode(c, env, n->binop.right, current_fn);
    if (current_fn && current_fn->fn.is_verified && n->binop.op &&
        (strcmp(n->binop.op, "/") == 0 || strcmp(n->binop.op, "%") == 0)) {
      Interval denom = EvalIv(env, n->binop.right);
      if (IvContainsZero(denom)) {
        CompError(c, n->line,
                  "VerificationError: potential division by zero cannot be "
                  "ruled out");
      }
    }
    break;
  case NIF: {
    VerifyNode(c, env, n->ifn.cond, current_fn);
    VerifyEnv pre_env, then_env;
    VerifyEnvCopy(&pre_env, env);
    VerifyEnvCopy(&then_env, env);
    AssumeCond(&then_env, n->ifn.cond, 1);
    VerifyNode(c, &then_env, n->ifn.then, current_fn);
    if (n->ifn.els) {
      VerifyEnv else_env;
      VerifyEnvCopy(&else_env, &pre_env);
      AssumeCond(&else_env, n->ifn.cond, 0);
      VerifyNode(c, &else_env, n->ifn.els, current_fn);
      VerifyJoinEnv(env, &then_env, &else_env);
      VerifyEnvFree(&else_env);
    } else {
      VerifyJoinEnv(env, &then_env, &pre_env);
    }
    VerifyEnvFree(&pre_env);
    VerifyEnvFree(&then_env);
    break;
  }
  case NRETURN:
    VerifyNode(c, env, n->single.expr, current_fn);
    if (current_fn && current_fn->fn.is_verified &&
        current_fn->fn.ens_count > 0) {
      VerifyEnv ret_env;
      VerifyEnvCopy(&ret_env, env);
      VerifySet(&ret_env, "result",
                n->single.expr ? EvalIv(env, n->single.expr) : IvAny());
      for (int e = 0; e < current_fn->fn.ens_count; e++) {
        Interval ev = EvalIv(&ret_env, current_fn->fn.ensures[e]);
        /* Reject both definitely-false [0, 0] and unproven/inconclusive [0, 1]
         * contracts */
        if ((ev.lo == 0 && ev.hi <= 1)) {
          char msg[256];
          snprintf(msg, sizeof(msg),
                   "VerificationError: postcondition violated or unproven on "
                   "return in '%s'",
                   current_fn->fn.name);
          CompError(c, n->line, msg);
        }
      }
      VerifyEnvFree(&ret_env);
    }
    break;
  case NCALL: {
    for (int i = 0; i < n->call.argc; i++)
      VerifyNode(c, env, n->call.args[i], current_fn);
    if (n->call.callee && n->call.callee->type == NIDENT &&
        n->call.callee->sval) {
      int fid = CompResolveGlobal(c, n->call.callee->sval, 0);
      if (fid >= 0 && fid < c->fncount && c->fns[fid] && c->fns[fid]->ast) {
        Node *fdecl = c->fns[fid]->ast;
        if (fdecl->type == NFNDECL && fdecl->fn.is_verified &&
            fdecl->fn.req_count > 0) {
          VerifyEnv call_env;
          VerifyEnvInit(&call_env);
          for (int p = 0; p < fdecl->fn.pc && p < n->call.argc; p++) {
            VerifySet(&call_env, fdecl->fn.pnames[p],
                      EvalIv(env, n->call.args[p]));
          }
          for (int r = 0; r < fdecl->fn.req_count; r++) {
            Interval rv = EvalIv(&call_env, fdecl->fn.requires[r]);
            if ((rv.lo == 0 && rv.hi <= 1)) {
              char msg[256];
              snprintf(msg, sizeof(msg),
                       "VerificationError: precondition violated or unproven "
                       "at call to '%s'",
                       n->call.callee->sval);
              CompError(c, n->line, msg);
            }
          }
          VerifyEnvFree(&call_env);
        }
      }
    }
    break;
  }
  case NFNDECL: {
    VerifyEnv fn_env;
    VerifyEnvInit(&fn_env);
    for (int p = 0; p < n->fn.pc; p++)
      VerifySet(&fn_env, n->fn.pnames[p], IvAny());
    for (int r = 0; r < n->fn.req_count; r++)
      AssumeCond(&fn_env, n->fn.requires[r], 1);
    VerifyNode(c, &fn_env, n->fn.body, n);
    if (n->fn.is_verified && n->fn.ens_count > 0 &&
        !VerifyStmtAlwaysReturns(n->fn.body)) {
      VerifySet(&fn_env, "result", IvAny());
      for (int e = 0; e < n->fn.ens_count; e++) {
        Interval ev = EvalIv(&fn_env, n->fn.ensures[e]);
        if (ev.lo == 0 && ev.hi <= 1) {
          char msg[256];
          snprintf(msg, sizeof(msg),
                   "VerificationError: postcondition violated or unproven on "
                   "implicit return in '%s'",
                   n->fn.name);
          CompError(c, n->line, msg);
        }
      }
    }
    VerifyEnvFree(&fn_env);
    break;
  }
  case NEXPRSTMT:
  case NPRINT:
  case NUNSAFE:
    VerifyNode(c, env, n->single.expr, current_fn);
    break;
  case NUNOP:
    VerifyNode(c, env, n->unop.operand, current_fn);
    break;
  case NTHROW:
    VerifyNode(c, env, n->throwstmt.expr, current_fn);
    break;
  case NINC:
  case NDEC:
    VerifyNode(c, env, n->incdec.expr, current_fn);
    break;
  case NCAST:
    VerifyNode(c, env, n->cast.expr, current_fn);
    break;
  case NMEMBER:
    VerifyNode(c, env, n->member.obj, current_fn);
    break;
  case NOPTCHAIN:
    VerifyNode(c, env, n->optchain.obj, current_fn);
    VerifyNode(c, env, n->optchain.idx, current_fn);
    break;
  case NREF:
  case NMUTREF:
    VerifyNode(c, env, n->refnode.expr, current_fn);
    break;
  case NCOALESCE:
    VerifyNode(c, env, n->coalesce.left, current_fn);
    VerifyNode(c, env, n->coalesce.right, current_fn);
    break;
  case NINDEX:
    VerifyNode(c, env, n->index.arr, current_fn);
    VerifyNode(c, env, n->index.idx, current_fn);
    break;
  case NTERNARY: {
    VerifyNode(c, env, n->ternary.cond, current_fn);
    VerifyEnv then_env, else_env;
    VerifyEnvCopy(&then_env, env);
    VerifyEnvCopy(&else_env, env);
    AssumeCond(&then_env, n->ternary.cond, 1);
    VerifyNode(c, &then_env, n->ternary.tval, current_fn);
    AssumeCond(&else_env, n->ternary.cond, 0);
    VerifyNode(c, &else_env, n->ternary.fval, current_fn);
    VerifyEnvFree(&then_env);
    VerifyEnvFree(&else_env);
    break;
  }
  case NARRLIT:
    for (int i = 0; i < n->arrlit.count; i++)
      VerifyNode(c, env, n->arrlit.elems[i], current_fn);
    break;
  case NTUPLE:
    for (int i = 0; i < n->tuple.count; i++)
      VerifyNode(c, env, n->tuple.elems[i], current_fn);
    break;
  case NMAPLIT:
    for (int i = 0; i < n->maplit.count; i++)
      VerifyNode(c, env, n->maplit.vals[i], current_fn);
    break;
  case NSTRUCTINIT:
    VerifyNode(c, env, n->structinit.spread, current_fn);
    for (int i = 0; i < n->structinit.fc; i++)
      VerifyNode(c, env, n->structinit.fvals[i], current_fn);
    break;
  case NREGION:
    VerifyNode(c, env, n->region.body, current_fn);
    break;
  case NNURSERY:
    VerifyNode(c, env, n->nursery.body, current_fn);
    break;
  case NATOMIC:
    VerifyNode(c, env, n->atomicn.body, current_fn);
    break;
  case NMATCH: {
    VerifyNode(c, env, n->match.expr, current_fn);
    for (int i = 0; i < n->match.count; i++) {
      VerifyEnv arm_env;
      VerifyEnvCopy(&arm_env, env);
      VerifyNode(c, &arm_env, n->match.guards[i], current_fn);
      VerifyNode(c, &arm_env, n->match.bodies[i], current_fn);
      VerifyEnvFree(&arm_env);
    }
    break;
  }
  case NTRYCATCH: {
    VerifyEnv try_env, catch_env;
    VerifyEnvCopy(&try_env, env);
    VerifyNode(c, &try_env, n->trycatch.tryblock, current_fn);
    VerifyEnvCopy(&catch_env, env);
    if (n->trycatch.errvar)
      VerifySet(&catch_env, n->trycatch.errvar, IvAny());
    VerifyNode(c, &catch_env, n->trycatch.catchblock, current_fn);
    VerifyJoinEnv(env, &try_env, &catch_env);
    VerifyEnvFree(&try_env);
    VerifyEnvFree(&catch_env);
    VerifyNode(c, env, n->trycatch.finallyblock, current_fn);
    break;
  }
  case NWHILE: {
    WidenLoopModifiedVars(env, n->whilen.body);
    VerifyNode(c, env, n->whilen.cond, current_fn);
    VerifyEnv body_env;
    VerifyEnvCopy(&body_env, env);
    AssumeCond(&body_env, n->whilen.cond, 1);
    for (int iv = 0; iv < n->whilen.inv_count; iv++) {
      if (n->whilen.invariants && n->whilen.invariants[iv]) {
        VerifyNode(c, env, n->whilen.invariants[iv], current_fn);
        AssumeCond(&body_env, n->whilen.invariants[iv], 1);
      }
    }
    VerifyNode(c, &body_env, n->whilen.body, current_fn);
    VerifyEnvFree(&body_env);
    WidenLoopModifiedVars(env, n->whilen.body);
    AssumeCond(env, n->whilen.cond, 0);
    break;
  }
  case NFOR: {
    VerifyNode(c, env, n->forn.init, current_fn);
    WidenLoopModifiedVars(env, n->forn.body);
    WidenLoopModifiedVars(env, n->forn.post);
    VerifyNode(c, env, n->forn.cond, current_fn);
    VerifyEnv body_env;
    VerifyEnvCopy(&body_env, env);
    AssumeCond(&body_env, n->forn.cond, 1);
    for (int iv = 0; iv < n->forn.inv_count; iv++) {
      if (n->forn.invariants && n->forn.invariants[iv]) {
        VerifyNode(c, env, n->forn.invariants[iv], current_fn);
        AssumeCond(&body_env, n->forn.invariants[iv], 1);
      }
    }
    VerifyNode(c, &body_env, n->forn.body, current_fn);
    VerifyNode(c, &body_env, n->forn.post, current_fn);
    VerifyEnvFree(&body_env);
    WidenLoopModifiedVars(env, n->forn.body);
    WidenLoopModifiedVars(env, n->forn.post);
    AssumeCond(env, n->forn.cond, 0);
    break;
  }
  case NFORIN: {
    VerifyNode(c, env, n->forin.iter, current_fn);
    WidenLoopModifiedVars(env, n->forin.body);
    VerifyEnv body_env;
    VerifyEnvCopy(&body_env, env);
    if (n->forin.var)
      VerifySet(&body_env, n->forin.var, IvAny());
    VerifyNode(c, &body_env, n->forin.body, current_fn);
    VerifyEnvFree(&body_env);
    WidenLoopModifiedVars(env, n->forin.body);
    break;
  }
  default:
    break;
  }
}

void VerifierCheckProgram(Compiler *c, Node *program) {
  if (!c || !program)
    return;
  VerifyEnv root;
  VerifyEnvInit(&root);
  VerifyNode(c, &root, program, NULL);
  VerifyEnvFree(&root);
}
