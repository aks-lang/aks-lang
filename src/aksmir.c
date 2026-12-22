// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "aksmir.h"
#include "mir_egraph.h"
#include "mir_verify_opt.h"
#include "typer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *MirStrdup(const char *s) {
  if (!s)
    return NULL;
  size_t n = strlen(s);
  char *p = (char *)malloc(n + 1);
  if (p)
    memcpy(p, s, n + 1);
  return p;
}

static const char *MirIntern(MIRModule *m, const char *s) {
  if (!s || !m)
    return NULL;
  for (int i = 0; i < m->intern_count; i++) {
    if (strcmp(m->intern_strs[i], s) == 0)
      return m->intern_strs[i];
  }
  if (m->intern_count >= m->intern_cap) {
    int nc = m->intern_cap ? m->intern_cap * 2 : 32;
    char **np = (char **)realloc(m->intern_strs, (size_t)nc * sizeof(char *));
    if (!np)
      return NULL;
    m->intern_strs = np;
    m->intern_cap = nc;
  }
  char *cp = MirStrdup(s);
  if (!cp)
    return NULL;
  m->intern_strs[m->intern_count++] = cp;
  return cp;
}

const char *MIRTypeName(MIRTypeKind k) {
  switch (k) {
  case MIR_TY_VOID:
    return "void";
  case MIR_TY_I1:
    return "i1";
  case MIR_TY_I32:
    return "i32";
  case MIR_TY_I64:
    return "i64";
  case MIR_TY_F64:
    return "f64";
  case MIR_TY_PTR:
    return "ptr";
  case MIR_TY_STR:
    return "str";
  case MIR_TY_STRUCT:
    return "struct";
  case MIR_TY_ARRAY:
    return "array";
  case MIR_TY_VEC4F:
    return "vec4f";
  default:
    return "any";
  }
}

const char *MIROpName(MIROp op) {
  switch (op) {
  case MIR_NOP:
    return "nop";
  case MIR_CONST_INT:
    return "const.i64";
  case MIR_CONST_FLOAT:
    return "const.f64";
  case MIR_CONST_BOOL:
    return "const.i1";
  case MIR_CONST_STR:
    return "const.str";
  case MIR_CONST_NULL:
    return "const.null";
  case MIR_ADD:
    return "add";
  case MIR_SUB:
    return "sub";
  case MIR_MUL:
    return "mul";
  case MIR_DIV:
    return "div";
  case MIR_MOD:
    return "mod";
  case MIR_NEG:
    return "neg";
  case MIR_NOT:
    return "not";
  case MIR_BITNOT:
    return "bitnot";
  case MIR_SHL:
    return "shl";
  case MIR_SHR:
    return "shr";
  case MIR_AND:
    return "and";
  case MIR_OR:
    return "or";
  case MIR_XOR:
    return "xor";
  case MIR_EQ:
    return "eq";
  case MIR_NEQ:
    return "neq";
  case MIR_LT:
    return "lt";
  case MIR_GT:
    return "gt";
  case MIR_LTE:
    return "lte";
  case MIR_GTE:
    return "gte";
  case MIR_LOG_AND:
    return "log_and";
  case MIR_LOG_OR:
    return "log_or";
  case MIR_ALLOCA:
    return "alloca";
  case MIR_LOAD:
    return "load";
  case MIR_STORE:
    return "store";
  case MIR_GEP_FIELD:
    return "gep.field";
  case MIR_GEP_INDEX:
    return "gep.index";
  case MIR_ADDR_OF:
    return "addr_of";
  case MIR_PTR_LOAD:
    return "ptr.load";
  case MIR_PTR_STORE:
    return "ptr.store";
  case MIR_STRUCT_INIT:
    return "struct.init";
  case MIR_ARRAY_INIT:
    return "array.init";
  case MIR_FIELD_STORE:
    return "field.store";
  case MIR_INDEX_STORE:
    return "index.store";
  case MIR_CLOSURE:
    return "closure";
  case MIR_CALL_INDIRECT:
    return "call.indirect";
  case MIR_PRINT:
    return "print";
  case MIR_SPAWN:
    return "spawn";
  case MIR_AWAIT:
    return "await";
  case MIR_PERFORM:
    return "perform";
  case MIR_HANDLE:
    return "handle";
  case MIR_RESUME:
    return "resume";
  case MIR_THROW:
    return "throw";
  case MIR_CALL:
    return "call";
  case MIR_CAST:
    return "cast";
  case MIR_ASSUME:
    return "assume";
  case MIR_PHI:
    return "phi";
  case MIR_BR:
    return "br";
  case MIR_CONDBR:
    return "condbr";
  case MIR_RET:
    return "ret";
  case MIR_UNREACHABLE:
    return "unreachable";
  default:
    return "unknown";
  }
}

static MIRType MIRTypeFromName(MIRModule *m, const char *tname) {
  MIRType t;
  memset(&t, 0, sizeof(t));
  if (!tname || !*tname || strcmp(tname, "void") == 0) {
    t.kind = MIR_TY_VOID;
    return t;
  }
  if (strcmp(tname, "int") == 0 || strcmp(tname, "i64") == 0 ||
      strcmp(tname, "int64") == 0) {
    t.kind = MIR_TY_I64;
  } else if (strcmp(tname, "i32") == 0 || strcmp(tname, "int32") == 0) {
    t.kind = MIR_TY_I32;
  } else if (strcmp(tname, "float") == 0 || strcmp(tname, "f64") == 0 ||
             strcmp(tname, "double") == 0) {
    t.kind = MIR_TY_F64;
  } else if (strcmp(tname, "bool") == 0 || strcmp(tname, "i1") == 0) {
    t.kind = MIR_TY_I1;
  } else if (strcmp(tname, "str") == 0 || strcmp(tname, "string") == 0) {
    t.kind = MIR_TY_STR;
  } else if (strcmp(tname, "vec4f") == 0 || strcmp(tname, "float4") == 0) {
    t.kind = MIR_TY_VEC4F;
    t.vec_len = 4;
  } else if (strcmp(tname, "ptr") == 0 || tname[0] == '*' || tname[0] == '&') {
    t.kind = MIR_TY_PTR;
    t.name = MirIntern(m, tname);
  } else if (strchr(tname, '[')) {
    t.kind = MIR_TY_ARRAY;
    t.name = MirIntern(m, tname);
  } else {
    t.kind = MIR_TY_STRUCT;
    t.name = MirIntern(m, tname);
  }
  return t;
}

static MIRType MIRTypeFromNode(MIRModule *m, Node *n, void *typer) {
  (void)typer;
  MIRType t;
  memset(&t, 0, sizeof(t));
  if (!n) {
    t.kind = MIR_TY_VOID;
    return t;
  }
  if (n->stype) {
    SType *st = n->stype;
    while (st && st->kind == STYPE_REFINEMENT && st->inner)
      st = st->inner;
    switch (st->kind) {
    case STYPE_INT:
      t.kind = MIR_TY_I64;
      return t;
    case STYPE_FLOAT:
      t.kind = MIR_TY_F64;
      return t;
    case STYPE_BOOL:
      t.kind = MIR_TY_I1;
      return t;
    case STYPE_STR:
      t.kind = MIR_TY_STR;
      return t;
    case STYPE_VOID:
      t.kind = MIR_TY_VOID;
      return t;
    case STYPE_PTR:
    case STYPE_REF:
    case STYPE_MUTREF:
    case STYPE_FN:
      t.kind = MIR_TY_PTR;
      return t;
    case STYPE_ARRAY:
    case STYPE_TUPLE:
      t.kind = MIR_TY_ARRAY;
      return t;
    case STYPE_STRUCT:
      t.kind = MIR_TY_STRUCT;
      t.name = MirIntern(m, st->name);
      return t;
    default:
      break;
    }
  }
  switch (n->type) {
  case NINT:
    t.kind = MIR_TY_I64;
    return t;
  case NFLOAT:
    t.kind = MIR_TY_F64;
    return t;
  case NBOOL:
    t.kind = MIR_TY_I1;
    return t;
  case NSTR:
    t.kind = MIR_TY_STR;
    return t;
  case NNULL:
  case NREF:
  case NMUTREF:
  case NFNDECL:
    t.kind = MIR_TY_PTR;
    return t;
  case NARRLIT:
  case NTUPLE:
    t.kind = MIR_TY_ARRAY;
    return t;
  case NSTRUCTINIT:
    t.kind = MIR_TY_STRUCT;
    t.name = MirIntern(m, n->structinit.typename);
    return t;
  default:
    t.kind = MIR_TY_I64;
    return t;
  }
}

typedef struct {
  int break_bb;
  int continue_bb;
} MIRLoopCtx;

typedef struct {
  MIRModule *mod;
  MIRFunc *fn;
  void *typer;
  int cur_bb;
  MIRLoopCtx *loops;
  int loop_depth;
  int loop_cap;
  Node *defers[64];
  int defer_count;
} MIRBuilder;

const MIRStructDef *MIRFindStruct(const MIRModule *m, const char *name) {
  if (!m || !name)
    return NULL;
  for (int i = 0; i < m->struct_count; i++) {
    if (m->structs[i].name && strcmp(m->structs[i].name, name) == 0) {
      return &m->structs[i];
    }
  }
  return NULL;
}

int MIRFindFieldIndex(const MIRModule *m, const char *sname, const char *fname,
                      MIRType *out_ty) {
  if (!m || !fname)
    return -1;
  if (sname && sname[0]) {
    const MIRStructDef *sd = MIRFindStruct(m, sname);
    if (sd) {
      for (int i = 0; i < sd->field_count; i++) {
        if (sd->field_names[i] && strcmp(sd->field_names[i], fname) == 0) {
          if (out_ty)
            *out_ty = sd->field_types[i];
          return i;
        }
      }
    }
  }
  for (int s = 0; s < m->struct_count; s++) {
    const MIRStructDef *sd = &m->structs[s];
    for (int i = 0; i < sd->field_count; i++) {
      if (sd->field_names[i] && strcmp(sd->field_names[i], fname) == 0) {
        if (out_ty)
          *out_ty = sd->field_types[i];
        return i;
      }
    }
  }
  return -1;
}

static void MIRRegisterStruct(MIRModule *m, Node *st_node) {
  if (!m || !st_node || st_node->type != NSTRUCTDECL || !st_node->strct.name)
    return;
  if (MIRFindStruct(m, st_node->strct.name))
    return;
  if (m->struct_count >= m->struct_cap) {
    int nc = m->struct_cap ? m->struct_cap * 2 : 16;
    MIRStructDef *ns =
        (MIRStructDef *)realloc(m->structs, (size_t)nc * sizeof(MIRStructDef));
    if (!ns)
      return;
    memset(ns + m->struct_cap, 0,
           (size_t)(nc - m->struct_cap) * sizeof(MIRStructDef));
    m->structs = ns;
    m->struct_cap = nc;
  }
  MIRStructDef *sd = &m->structs[m->struct_count++];
  memset(sd, 0, sizeof(*sd));
  sd->name = MirStrdup(st_node->strct.name);
  sd->field_count = st_node->strct.fc;
  if (sd->field_count > 0) {
    sd->field_names = (char **)calloc((size_t)sd->field_count, sizeof(char *));
    sd->field_types =
        (MIRType *)calloc((size_t)sd->field_count, sizeof(MIRType));
    for (int i = 0; i < sd->field_count; i++) {
      sd->field_names[i] =
          MirStrdup((st_node->strct.fnames && st_node->strct.fnames[i])
                        ? st_node->strct.fnames[i]
                        : "f");
      sd->field_types[i] = (st_node->strct.ftypes && st_node->strct.ftypes[i])
                               ? MIRTypeFromName(m, st_node->strct.ftypes[i])
                               : MIRMkTy(MIR_TY_I64);
      if (sd->field_types[i].kind == MIR_TY_VOID)
        sd->field_types[i].kind = MIR_TY_I64;
    }
  }
}

static void MIRRegisterFnName(MIRModule *m, const char *name) {
  if (!m || !name || !name[0])
    return;
  for (int i = 0; i < m->fn_name_count; i++) {
    if (strcmp(m->fn_names[i], name) == 0)
      return;
  }
  if (m->fn_name_count >= m->fn_name_cap) {
    int nc = m->fn_name_cap ? m->fn_name_cap * 2 : 32;
    char **na = (char **)realloc(m->fn_names, (size_t)nc * sizeof(char *));
    if (!na)
      return;
    m->fn_names = na;
    m->fn_name_cap = nc;
  }
  m->fn_names[m->fn_name_count++] = MirStrdup(name);
}

static int MIRIsKnownFnName(const MIRModule *m, const char *name) {
  if (!m || !name)
    return 0;
  for (int i = 0; i < m->fn_name_count; i++) {
    if (strcmp(m->fn_names[i], name) == 0)
      return 1;
  }
  return 0;
}

static int MIRNewBlock(MIRFunc *fn, const char *label) {
  if (fn->block_count >= fn->block_cap) {
    int nc = fn->block_cap ? fn->block_cap * 2 : 8;
    MIRBlock *nb =
        (MIRBlock *)realloc(fn->blocks, (size_t)nc * sizeof(MIRBlock));
    if (!nb)
      return -1;
    memset(nb + fn->block_cap, 0,
           (size_t)(nc - fn->block_cap) * sizeof(MIRBlock));
    fn->blocks = nb;
    fn->block_cap = nc;
  }
  int id = fn->block_count++;
  MIRBlock *b = &fn->blocks[id];
  b->id = id;
  snprintf(b->label, sizeof(b->label), "%s%d", label ? label : "bb", id);
  return id;
}

static void MIRBlockAddEdge(MIRFunc *fn, int from_bb, int to_bb) {
  if (from_bb < 0 || to_bb < 0 || from_bb >= fn->block_count ||
      to_bb >= fn->block_count)
    return;
  MIRBlock *fb = &fn->blocks[from_bb];
  MIRBlock *tb = &fn->blocks[to_bb];
  int *ns =
      (int *)realloc(fb->succs, (size_t)(fb->succ_count + 1) * sizeof(int));
  if (ns) {
    fb->succs = ns;
    fb->succs[fb->succ_count++] = to_bb;
  }
  int *np =
      (int *)realloc(tb->preds, (size_t)(tb->pred_count + 1) * sizeof(int));
  if (np) {
    tb->preds = np;
    tb->preds[tb->pred_count++] = from_bb;
  }
}

static MIRInst *MIREmitRaw(MIRBuilder *b, MIROp op, MIRType ty, int line) {
  MIRBlock *bb = &b->fn->blocks[b->cur_bb];
  if (bb->inst_count >= bb->inst_cap) {
    int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
    MIRInst *ni = (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
    if (!ni)
      return NULL;
    memset(ni + bb->inst_cap, 0, (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
    bb->insts = ni;
    bb->inst_cap = nc;
  }
  MIRInst *inst = &bb->insts[bb->inst_count++];
  memset(inst, 0, sizeof(*inst));
  inst->op = op;
  inst->ty = ty;
  inst->dst =
      (ty.kind != MIR_TY_VOID && op != MIR_STORE && op != MIR_PTR_STORE &&
       op != MIR_FIELD_STORE && op != MIR_INDEX_STORE && op != MIR_PRINT &&
       op != MIR_THROW && op != MIR_BR &&
       op != MIR_CONDBR && op != MIR_RET && op != MIR_UNREACHABLE)
          ? b->fn->next_vreg++
          : -1;
  inst->lhs = -1;
  inst->rhs = -1;
  inst->val = -1;
  inst->cond = -1;
  inst->target_bb = -1;
  inst->else_bb = -1;
  inst->line = line;
  return inst;
}

static int MIRAddLocal(MIRBuilder *b, const char *name, MIRType ty,
                       int is_param, int line) {
  if (b->fn->local_count >= b->fn->local_cap) {
    int nc = b->fn->local_cap ? b->fn->local_cap * 2 : 16;
    MIRLocal *nl =
        (MIRLocal *)realloc(b->fn->locals, (size_t)nc * sizeof(MIRLocal));
    if (!nl)
      return -1;
    memset(nl + b->fn->local_cap, 0,
           (size_t)(nc - b->fn->local_cap) * sizeof(MIRLocal));
    b->fn->locals = nl;
    b->fn->local_cap = nc;
  }
  MIRInst *alloca_i = MIREmitRaw(b, MIR_ALLOCA, ty, line);
  int alloca_v = alloca_i ? alloca_i->dst : -1;
  int idx = b->fn->local_count++;
  b->fn->locals[idx].name = MirStrdup(name);
  b->fn->locals[idx].ty = ty;
  b->fn->locals[idx].alloca_val = alloca_v;
  b->fn->locals[idx].is_param = is_param;
  return alloca_v;
}

static int MIRFindLocal(MIRBuilder *b, const char *name, MIRType *out_ty) {
  if (!name)
    return -1;
  for (int i = b->fn->local_count - 1; i >= 0; i--) {
    if (b->fn->locals[i].name && strcmp(b->fn->locals[i].name, name) == 0) {
      if (out_ty)
        *out_ty = b->fn->locals[i].ty;
      return b->fn->locals[i].alloca_val;
    }
  }
  return -1;
}

static MIROp MapBinOp(const char *op) {
  if (!op)
    return MIR_NOP;
  if (strcmp(op, "+") == 0)
    return MIR_ADD;
  if (strcmp(op, "-") == 0)
    return MIR_SUB;
  if (strcmp(op, "*") == 0)
    return MIR_MUL;
  if (strcmp(op, "/") == 0)
    return MIR_DIV;
  if (strcmp(op, "%") == 0)
    return MIR_MOD;
  if (strcmp(op, "<<") == 0)
    return MIR_SHL;
  if (strcmp(op, ">>") == 0)
    return MIR_SHR;
  if (strcmp(op, "&") == 0)
    return MIR_AND;
  if (strcmp(op, "|") == 0)
    return MIR_OR;
  if (strcmp(op, "^") == 0)
    return MIR_XOR;
  if (strcmp(op, "==") == 0)
    return MIR_EQ;
  if (strcmp(op, "!=") == 0)
    return MIR_NEQ;
  if (strcmp(op, "<") == 0)
    return MIR_LT;
  if (strcmp(op, ">") == 0)
    return MIR_GT;
  if (strcmp(op, "<=") == 0)
    return MIR_LTE;
  if (strcmp(op, ">=") == 0)
    return MIR_GTE;
  if (strcmp(op, "&&") == 0)
    return MIR_LOG_AND;
  if (strcmp(op, "||") == 0)
    return MIR_LOG_OR;
  return MIR_NOP;
}

static int MIRLowerExpr(MIRBuilder *b, Node *n, MIRType *out_ty);
static void MIRLowerStmt(MIRBuilder *b, Node *n);
static MIRFunc *MIRLowerFnWithCaptures(MIRModule *m, Node *fn_node, void *typer,
                                       const char *override_name,
                                       char **cap_names, MIRType *cap_types,
                                       int cap_count);

static void MIRCollectIdentsRec(Node *n, MIRBuilder *outer, char ***names,
                                MIRType **tys, int *cnt, int *cap) {
  if (!n)
    return;
  switch (n->type) {
  case NIDENT:
    if (n->sval) {
      MIRType lty;
      if (MIRFindLocal(outer, n->sval, &lty) >= 0) {
        int seen = 0;
        for (int i = 0; i < *cnt; i++) {
          if (strcmp((*names)[i], n->sval) == 0) {
            seen = 1;
            break;
          }
        }
        if (!seen) {
          if (*cnt >= *cap) {
            int nc = *cap ? *cap * 2 : 8;
            char **nn = (char **)realloc(*names, (size_t)nc * sizeof(char *));
            MIRType *nt =
                (MIRType *)realloc(*tys, (size_t)nc * sizeof(MIRType));
            if (!nn || !nt)
              return;
            *names = nn;
            *tys = nt;
            *cap = nc;
          }
          (*names)[*cnt] = n->sval;
          (*tys)[*cnt] = lty;
          (*cnt)++;
        }
      }
    }
    break;
  case NBLOCK:
  case NPROGRAM:
    for (int i = 0; i < n->block.count; i++)
      MIRCollectIdentsRec(n->block.stmts[i], outer, names, tys, cnt, cap);
    break;
  case NVARDECL:
  case NCONSTDECL:
    MIRCollectIdentsRec(n->decl.init, outer, names, tys, cnt, cap);
    break;
  case NBINOP:
    MIRCollectIdentsRec(n->binop.left, outer, names, tys, cnt, cap);
    MIRCollectIdentsRec(n->binop.right, outer, names, tys, cnt, cap);
    break;
  case NUNOP:
    MIRCollectIdentsRec(n->unop.operand, outer, names, tys, cnt, cap);
    break;
  case NASSIGN:
    MIRCollectIdentsRec(n->assign.target, outer, names, tys, cnt, cap);
    MIRCollectIdentsRec(n->assign.value, outer, names, tys, cnt, cap);
    break;
  case NRETURN:
  case NEXPRSTMT:
  case NPRINT:
    MIRCollectIdentsRec(n->single.expr, outer, names, tys, cnt, cap);
    break;
  case NIF:
    MIRCollectIdentsRec(n->ifn.cond, outer, names, tys, cnt, cap);
    MIRCollectIdentsRec(n->ifn.then, outer, names, tys, cnt, cap);
    MIRCollectIdentsRec(n->ifn.els, outer, names, tys, cnt, cap);
    break;
  case NWHILE:
    MIRCollectIdentsRec(n->whilen.cond, outer, names, tys, cnt, cap);
    MIRCollectIdentsRec(n->whilen.body, outer, names, tys, cnt, cap);
    break;
  case NCALL:
    MIRCollectIdentsRec(n->call.callee, outer, names, tys, cnt, cap);
    for (int i = 0; i < n->call.argc; i++)
      MIRCollectIdentsRec(n->call.args[i], outer, names, tys, cnt, cap);
    break;
  case NINDEX:
    MIRCollectIdentsRec(n->index.arr, outer, names, tys, cnt, cap);
    MIRCollectIdentsRec(n->index.idx, outer, names, tys, cnt, cap);
    break;
  case NMEMBER:
    MIRCollectIdentsRec(n->member.obj, outer, names, tys, cnt, cap);
    break;
  case NCAST:
    MIRCollectIdentsRec(n->cast.expr, outer, names, tys, cnt, cap);
    break;
  case NREF:
  case NMUTREF:
    MIRCollectIdentsRec(n->refnode.expr, outer, names, tys, cnt, cap);
    break;
  default:
    break;
  }
}

static int MIRLowerHandle(MIRBuilder *b, Node *n, MIRType rty, int need_val) {
  MIRInst *hinst = MIREmitRaw(b, MIR_HANDLE, MIRMkTy(MIR_TY_VOID), n->line);
  if (hinst)
    hinst->ival = n->handlen.count;
  int end_bb = MIRNewBlock(b->fn, "handle_end");
  int res_slot = need_val ? MIRAddLocal(b, "__handle_res", rty, 0, n->line) : -1;
  if (n->handlen.body) {
    if (n->handlen.body->type == NBLOCK || !need_val) {
      MIRLowerStmt(b, n->handlen.body);
    } else {
      int bv = MIRLowerExpr(b, n->handlen.body, NULL);
      if (res_slot >= 0 && bv >= 0 && !b->fn->blocks[b->cur_bb].terminated) {
        MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
        if (st) {
          st->lhs = res_slot;
          st->rhs = bv;
        }
      }
    }
  }
  if (!b->fn->blocks[b->cur_bb].terminated) {
    MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
    if (br)
      br->target_bb = end_bb;
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, end_bb);
  }
  for (int h = 0; h < n->handlen.count; h++) {
    if (n->handlen.handlers && n->handlen.handlers[h]) {
      int hbb = MIRNewBlock(b->fn, "handle_arm");
      b->cur_bb = hbb;
      MIRLowerStmt(b, n->handlen.handlers[h]);
      if (!b->fn->blocks[b->cur_bb].terminated) {
        MIRInst *hbr = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
        if (hbr)
          hbr->target_bb = end_bb;
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, end_bb);
      }
    }
  }
  b->cur_bb = end_bb;
  if (!need_val || res_slot < 0)
    return -1;
  MIRInst *ld = MIREmitRaw(b, MIR_LOAD, rty, n->line);
  if (ld)
    ld->lhs = res_slot;
  return ld ? ld->dst : -1;
}

static int MIRLowerExpr(MIRBuilder *b, Node *n, MIRType *out_ty) {
  MIRType dummy;
  if (!out_ty)
    out_ty = &dummy;
  memset(out_ty, 0, sizeof(*out_ty));
  if (!n) {
    out_ty->kind = MIR_TY_VOID;
    return -1;
  }
  MIRType ty = MIRTypeFromNode(b->mod, n, b->typer);
  *out_ty = ty;

  switch (n->type) {
  case NINT: {
    MIRInst *i = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
    if (i)
      i->ival = n->ival;
    return i ? i->dst : -1;
  }
  case NFLOAT: {
    MIRInst *i = MIREmitRaw(b, MIR_CONST_FLOAT, ty, n->line);
    if (i)
      i->fval = n->fval;
    return i ? i->dst : -1;
  }
  case NBOOL: {
    MIRInst *i = MIREmitRaw(b, MIR_CONST_BOOL, ty, n->line);
    if (i)
      i->ival = n->ival ? 1 : 0;
    return i ? i->dst : -1;
  }
  case NSTR: {
    MIRType sty = MIRMkTy(MIR_TY_STR);
    *out_ty = sty;
    MIRInst *i = MIREmitRaw(b, MIR_CONST_STR, sty, n->line);
    if (i)
      i->sval = MirStrdup(n->sval);
    return i ? i->dst : -1;
  }
  case NNULL: {
    MIRType pty = MIRMkTy(MIR_TY_PTR);
    *out_ty = pty;
    MIRInst *i = MIREmitRaw(b, MIR_CONST_NULL, pty, n->line);
    return i ? i->dst : -1;
  }
  case NIDENT: {
    MIRType lty;
    int ptr = MIRFindLocal(b, n->sval, &lty);
    if (ptr >= 0) {
      *out_ty = lty;
      MIRInst *ld = MIREmitRaw(b, MIR_LOAD, lty, n->line);
      if (ld)
        ld->lhs = ptr;
      return ld ? ld->dst : -1;
    }
    if (n->sval && MIRIsKnownFnName(b->mod, n->sval)) {
      MIRType pty = MIRMkTy(MIR_TY_PTR);
      *out_ty = pty;
      MIRInst *cl = MIREmitRaw(b, MIR_CLOSURE, pty, n->line);
      if (cl)
        cl->sval = MirStrdup(n->sval);
      return cl ? cl->dst : -1;
    }
    b->fn->unsupported_nodes++;
    MIRInst *c = MIREmitRaw(b, MIR_CONST_NULL, ty, n->line);
    if (c)
      c->sval = MirStrdup(n->sval);
    return c ? c->dst : -1;
  }
  case NREF:
  case NMUTREF: {
    MIRType pty = MIRMkTy(MIR_TY_PTR);
    *out_ty = pty;
    Node *inner = n->refnode.expr;
    if (inner && inner->type == NIDENT && inner->sval) {
      MIRType lty;
      int slot = MIRFindLocal(b, inner->sval, &lty);
      if (slot >= 0) {
        MIRInst *ao = MIREmitRaw(b, MIR_ADDR_OF, pty, n->line);
        if (ao)
          ao->lhs = slot;
        return ao ? ao->dst : -1;
      }
    }
    int iv = MIRLowerExpr(b, inner, NULL);
    MIRInst *ao = MIREmitRaw(b, MIR_ADDR_OF, pty, n->line);
    if (ao)
      ao->lhs = iv;
    return ao ? ao->dst : -1;
  }
  case NUNOP: {
    MIRType oty;
    int operand = MIRLowerExpr(b, n->unop.operand, &oty);
    if (n->unop.op && strcmp(n->unop.op, "*") == 0) {
      MIRType rty = (ty.kind != MIR_TY_PTR && ty.kind != MIR_TY_VOID)
                        ? ty
                        : MIRMkTy(MIR_TY_I64);
      *out_ty = rty;
      MIRInst *pl = MIREmitRaw(b, MIR_PTR_LOAD, rty, n->line);
      if (pl)
        pl->lhs = operand;
      return pl ? pl->dst : -1;
    }
    MIROp op = MIR_NEG;
    if (n->unop.op && strcmp(n->unop.op, "!") == 0) {
      op = MIR_NOT;
      oty.kind = MIR_TY_I1;
    } else if (n->unop.op && strcmp(n->unop.op, "~") == 0) {
      op = MIR_BITNOT;
    }
    *out_ty = oty;
    MIRInst *i = MIREmitRaw(b, op, oty, n->line);
    if (i)
      i->lhs = operand;
    return i ? i->dst : -1;
  }
  case NBINOP: {
    if (n->binop.op && strcmp(n->binop.op, "as") == 0) {
      MIRType sty;
      int val = MIRLowerExpr(b, n->binop.left, &sty);
      MIRType tty = (n->binop.right && n->binop.right->sval)
                        ? MIRTypeFromName(b->mod, n->binop.right->sval)
                        : ty;
      if (tty.kind == MIR_TY_VOID) tty = sty;
      *out_ty = tty;
      MIRInst *ci = MIREmitRaw(b, MIR_CAST, tty, n->line);
      if (ci) ci->lhs = val;
      return ci ? ci->dst : -1;
    }
    MIRType lty, rty;
    int lhs = MIRLowerExpr(b, n->binop.left, &lty);
    int rhs = MIRLowerExpr(b, n->binop.right, &rty);
    MIROp op = MapBinOp(n->binop.op);
    MIRType res_ty = lty;
    if (op >= MIR_EQ && op <= MIR_LOG_OR) {
      res_ty.kind = MIR_TY_I1;
    } else if (lty.kind == MIR_TY_F64 || rty.kind == MIR_TY_F64) {
      res_ty.kind = MIR_TY_F64;
    }
    *out_ty = res_ty;
    MIRInst *i = MIREmitRaw(b, op, res_ty, n->line);
    if (i) {
      i->lhs = lhs;
      i->rhs = rhs;
    }
    return i ? i->dst : -1;
  }
  case NCALL: {
    int *argv = NULL;
    if (n->call.argc > 0) {
      argv = (int *)malloc((size_t)n->call.argc * sizeof(int));
      for (int a = 0; a < n->call.argc; a++) {
        argv[a] = MIRLowerExpr(b, n->call.args[a], NULL);
      }
    }
    if (n->call.callee && n->call.callee->type == NIDENT &&
        n->call.callee->sval &&
        MIRFindLocal(b, n->call.callee->sval, NULL) < 0) {
      MIRInst *i = MIREmitRaw(b, MIR_CALL, ty, n->line);
      if (i) {
        i->sval = MirStrdup(n->call.callee->sval);
        i->args = argv;
        i->argc = n->call.argc;
      } else {
        free(argv);
      }
      return i ? i->dst : -1;
    }
    int fptr = MIRLowerExpr(b, n->call.callee, NULL);
    MIRInst *ci = MIREmitRaw(b, MIR_CALL_INDIRECT, ty, n->line);
    if (ci) {
      ci->lhs = fptr;
      ci->args = argv;
      ci->argc = n->call.argc;
    } else {
      free(argv);
    }
    return ci ? ci->dst : -1;
  }
  case NSTRUCTINIT: {
    const char *sname = n->structinit.typename ? n->structinit.typename : "";
    const MIRStructDef *sd = MIRFindStruct(b->mod, sname);
    int fc = sd ? (sd->field_count > 0 ? sd->field_count : 1)
                : (n->structinit.fc > 0 ? n->structinit.fc : 1);
    int *argv = (int *)calloc((size_t)fc, sizeof(int));
    for (int f = 0; f < fc; f++)
      argv[f] = -1;
    if (sd && sd->field_count > 0) {
      for (int i = 0; i < n->structinit.fc; i++) {
        int val_v = MIRLowerExpr(b, n->structinit.fvals[i], NULL);
        int fidx = i;
        if (n->structinit.fnames && n->structinit.fnames[i]) {
          for (int k = 0; k < sd->field_count; k++) {
            if (sd->field_names[k] &&
                strcmp(sd->field_names[k], n->structinit.fnames[i]) == 0) {
              fidx = k;
              break;
            }
          }
        }
        if (fidx >= 0 && fidx < fc)
          argv[fidx] = val_v;
      }
      for (int f = 0; f < fc; f++) {
        if (argv[f] < 0) {
          MIRInst *z =
              MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
          if (z)
            z->ival = 0;
          argv[f] = z ? z->dst : 0;
        }
      }
    } else {
      for (int i = 0; i < n->structinit.fc && i < fc; i++) {
        argv[i] = MIRLowerExpr(b, n->structinit.fvals[i], NULL);
      }
    }
    MIRType sty = MIRMkTy(MIR_TY_STRUCT);
    sty.name = MirIntern(b->mod, sname);
    *out_ty = sty;
    MIRInst *si = MIREmitRaw(b, MIR_STRUCT_INIT, sty, n->line);
    if (si) {
      si->sval = MirStrdup(sname);
      si->args = argv;
      si->argc = fc;
    } else {
      free(argv);
    }
    return si ? si->dst : -1;
  }
  case NARRLIT:
  case NTUPLE: {
    int cnt = (n->type == NARRLIT) ? n->arrlit.count : n->tuple.count;
    Node **elems = (n->type == NARRLIT) ? n->arrlit.elems : n->tuple.elems;
    int *argv = NULL;
    if (cnt > 0) {
      argv = (int *)malloc((size_t)cnt * sizeof(int));
      for (int k = 0; k < cnt; k++) {
        argv[k] = MIRLowerExpr(b, elems[k], NULL);
      }
    }
    MIRType aty = MIRMkTy(MIR_TY_ARRAY);
    *out_ty = aty;
    MIRInst *ai = MIREmitRaw(b, MIR_ARRAY_INIT, aty, n->line);
    if (ai) {
      ai->args = argv;
      ai->argc = cnt;
    } else {
      free(argv);
    }
    return ai ? ai->dst : -1;
  }
  case NINDEX: {
    MIRType aty;
    int arr = MIRLowerExpr(b, n->index.arr, &aty);
    int idx = MIRLowerExpr(b, n->index.idx, NULL);
    MIRType ety = ty;
    if (n->index.arr && n->index.arr->stype && n->index.arr->stype->inner) {
      Node fake = {0};
      fake.stype = n->index.arr->stype->inner;
      ety = MIRTypeFromNode(b->mod, &fake, b->typer);
    }
    *out_ty = ety;
    MIRInst *gep = MIREmitRaw(b, MIR_GEP_INDEX, ety, n->line);
    if (gep) {
      gep->lhs = arr;
      gep->rhs = idx;
    }
    return gep ? gep->dst : -1;
  }
  case NMEMBER: {
    MIRType oty;
    int obj = MIRLowerExpr(b, n->member.obj, &oty);
    MIRType fty = ty;
    const char *sname = oty.name ? oty.name
                                 : ((n->member.obj && n->member.obj->stype &&
                                     n->member.obj->stype->name[0])
                                        ? n->member.obj->stype->name
                                        : NULL);
    int fidx = MIRFindFieldIndex(b->mod, sname, n->member.field, &fty);
    if (fidx >= 0 && fty.kind != MIR_TY_VOID) {
      *out_ty = fty;
    }
    MIRInst *gep = MIREmitRaw(b, MIR_GEP_FIELD, *out_ty, n->line);
    if (gep) {
      gep->lhs = obj;
      gep->sval = MirStrdup(n->member.field);
      gep->ival = fidx >= 0 ? fidx : 0;
    }
    return gep ? gep->dst : -1;
  }
  case NFNDECL: {
    char lname[64];
    if (n->fn.name && n->fn.name[0]) {
      snprintf(lname, sizeof(lname), "%s", n->fn.name);
    } else {
      snprintf(lname, sizeof(lname), "__mir_lambda_%d",
               b->mod->lambda_counter++);
    }
    char **cap_names = NULL;
    MIRType *cap_types = NULL;
    int cap_cnt = 0, cap_cap = 0;
    MIRCollectIdentsRec(n->fn.body, b, &cap_names, &cap_types, &cap_cnt,
                        &cap_cap);
    int *cap_vregs = NULL;
    if (cap_cnt > 0) {
      cap_vregs = (int *)malloc((size_t)cap_cnt * sizeof(int));
      for (int c = 0; c < cap_cnt; c++) {
        int slot = MIRFindLocal(b, cap_names[c], NULL);
        MIRInst *ld = MIREmitRaw(b, MIR_LOAD, cap_types[c], n->line);
        if (ld)
          ld->lhs = slot;
        cap_vregs[c] = ld ? ld->dst : -1;
      }
    }
    MIRLowerFnWithCaptures(b->mod, n, b->typer, lname, cap_names, cap_types,
                           cap_cnt);
    free(cap_names);
    free(cap_types);
    MIRType pty = MIRMkTy(MIR_TY_PTR);
    *out_ty = pty;
    MIRInst *cl = MIREmitRaw(b, MIR_CLOSURE, pty, n->line);
    if (cl) {
      cl->sval = MirStrdup(lname);
      cl->args = cap_vregs;
      cl->argc = cap_cnt;
    } else {
      free(cap_vregs);
    }
    return cl ? cl->dst : -1;
  }
  case NSPAWN: {
    int task_fn = MIRLowerExpr(b, n->spawnn.expr, NULL);
    MIRType rty = MIRMkTy(MIR_TY_I64);
    *out_ty = rty;
    MIRInst *sp = MIREmitRaw(b, MIR_SPAWN, rty, n->line);
    if (sp)
      sp->lhs = task_fn;
    return sp ? sp->dst : -1;
  }
  case NAWAIT: {
    int task = MIRLowerExpr(b, n->awaitn.expr, NULL);
    MIRType rty = (ty.kind != MIR_TY_VOID) ? ty : MIRMkTy(MIR_TY_I64);
    *out_ty = rty;
    MIRInst *aw = MIREmitRaw(b, MIR_AWAIT, rty, n->line);
    if (aw)
      aw->lhs = task;
    return aw ? aw->dst : -1;
  }
  case NPERFORM: {
    int *argv = NULL;
    if (n->performn.argcount > 0) {
      argv = (int *)malloc((size_t)n->performn.argcount * sizeof(int));
      for (int a = 0; a < n->performn.argcount; a++) {
        argv[a] = MIRLowerExpr(b, n->performn.args[a], NULL);
      }
    }
    MIRType rty = (ty.kind != MIR_TY_VOID) ? ty : MIRMkTy(MIR_TY_I64);
    *out_ty = rty;
    char effop[128];
    snprintf(effop, sizeof(effop), "%s.%s",
             n->performn.effectname ? n->performn.effectname : "",
             n->performn.opname ? n->performn.opname : "");
    MIRInst *pf = MIREmitRaw(b, MIR_PERFORM, rty, n->line);
    if (pf) {
      pf->sval = MirStrdup(effop);
      pf->args = argv;
      pf->argc = n->performn.argcount;
    } else {
      free(argv);
    }
    return pf ? pf->dst : -1;
  }
  case NRESUME: {
    int rv = n->single.expr ? MIRLowerExpr(b, n->single.expr, NULL) : -1;
    MIRType rty = (ty.kind != MIR_TY_VOID) ? ty : MIRMkTy(MIR_TY_I64);
    *out_ty = rty;
    MIRInst *ri = MIREmitRaw(b, MIR_RESUME, rty, n->line);
    if (ri)
      ri->lhs = rv;
    return ri ? ri->dst : -1;
  }
  case NHANDLE: {
    MIRType rty = (ty.kind != MIR_TY_VOID) ? ty : MIRMkTy(MIR_TY_I64);
    *out_ty = rty;
    return MIRLowerHandle(b, n, rty, 1);
  }
  case NTERNARY: {
    int cval = MIRLowerExpr(b, n->ternary.cond, NULL);
    int tbb = MIRNewBlock(b->fn, "tern_t");
    int fbb = MIRNewBlock(b->fn, "tern_f");
    int mbb = MIRNewBlock(b->fn, "tern_m");
    int res_slot = MIRAddLocal(b, "__tern", ty, 0, n->line);
    MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
    if (cbr) {
      cbr->cond = cval;
      cbr->target_bb = tbb;
      cbr->else_bb = fbb;
    }
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, tbb);
    MIRBlockAddEdge(b->fn, b->cur_bb, fbb);

    b->cur_bb = tbb;
    int tv = MIRLowerExpr(b, n->ternary.tval, NULL);
    MIRInst *st1 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
    if (st1) {
      st1->lhs = res_slot;
      st1->rhs = tv;
    }
    MIRInst *br1 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
    if (br1)
      br1->target_bb = mbb;
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, mbb);

    b->cur_bb = fbb;
    int fv = MIRLowerExpr(b, n->ternary.fval, NULL);
    MIRInst *st2 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
    if (st2) {
      st2->lhs = res_slot;
      st2->rhs = fv;
    }
    MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
    if (br2)
      br2->target_bb = mbb;
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, mbb);

    b->cur_bb = mbb;
    MIRInst *ld = MIREmitRaw(b, MIR_LOAD, ty, n->line);
    if (ld)
      ld->lhs = res_slot;
    return ld ? ld->dst : -1;
  }
  case NINC:
  case NDEC: {
    if (n->incdec.expr && n->incdec.expr->type == NIDENT &&
        n->incdec.expr->sval) {
      MIRType lty;
      int ptr = MIRFindLocal(b, n->incdec.expr->sval, &lty);
      if (ptr >= 0) {
        *out_ty = lty;
        MIRInst *ld = MIREmitRaw(b, MIR_LOAD, lty, n->line);
        if (ld)
          ld->lhs = ptr;
        int cur = ld ? ld->dst : -1;
        MIRInst *one =
            MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
        if (one)
          one->ival = 1;
        int one_v = one ? one->dst : -1;
        MIRInst *upd =
            MIREmitRaw(b, (n->type == NINC) ? MIR_ADD : MIR_SUB, lty, n->line);
        if (upd) {
          upd->lhs = cur;
          upd->rhs = one_v;
        }
        int upd_v = upd ? upd->dst : -1;
        MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
        if (st) {
          st->lhs = ptr;
          st->rhs = upd_v;
        }
        return cur;
      }
    }
    if (n->incdec.expr && n->incdec.expr->type == NINDEX) {
      MIRType aty;
      int arr = MIRLowerExpr(b, n->incdec.expr->index.arr, &aty);
      int idx = MIRLowerExpr(b, n->incdec.expr->index.idx, NULL);
      MIRInst *cur_i = MIREmitRaw(b, MIR_GEP_INDEX, ty, n->line);
      if (cur_i) {
        cur_i->lhs = arr;
        cur_i->rhs = idx;
      }
      int cur = cur_i ? cur_i->dst : -1;
      MIRInst *one = MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
      if (one)
        one->ival = 1;
      MIRInst *upd =
          MIREmitRaw(b, (n->type == NINC) ? MIR_ADD : MIR_SUB, ty, n->line);
      if (upd) {
        upd->lhs = cur;
        upd->rhs = one ? one->dst : -1;
      }
      MIRInst *st =
          MIREmitRaw(b, MIR_INDEX_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (st) {
        st->lhs = arr;
        st->rhs = idx;
        st->val = upd ? upd->dst : -1;
      }
      return cur;
    }
    if (n->incdec.expr && n->incdec.expr->type == NMEMBER) {
      MIRType oty;
      int obj = MIRLowerExpr(b, n->incdec.expr->member.obj, &oty);
      const char *sname = oty.name ? oty.name : NULL;
      int fidx =
          MIRFindFieldIndex(b->mod, sname, n->incdec.expr->member.field, NULL);
      MIRInst *cur_i = MIREmitRaw(b, MIR_GEP_FIELD, ty, n->line);
      if (cur_i) {
        cur_i->lhs = obj;
        cur_i->sval = MirStrdup(n->incdec.expr->member.field);
        cur_i->ival = fidx >= 0 ? fidx : 0;
      }
      int cur = cur_i ? cur_i->dst : -1;
      MIRInst *one = MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
      if (one)
        one->ival = 1;
      MIRInst *upd =
          MIREmitRaw(b, (n->type == NINC) ? MIR_ADD : MIR_SUB, ty, n->line);
      if (upd) {
        upd->lhs = cur;
        upd->rhs = one ? one->dst : -1;
      }
      MIRInst *fs =
          MIREmitRaw(b, MIR_FIELD_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (fs) {
        fs->lhs = obj;
        fs->rhs = upd ? upd->dst : -1;
        fs->sval = MirStrdup(n->incdec.expr->member.field);
        fs->ival = fidx >= 0 ? fidx : 0;
      }
      return cur;
    }
    b->fn->unsupported_nodes++;
    MIRInst *c = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
    return c ? c->dst : -1;
  }
  case NCAST: {
    MIRType sty;
    int val = MIRLowerExpr(b, n->cast.expr, &sty);
    MIRType tty = n->cast.targettype
                      ? MIRTypeFromName(b->mod, n->cast.targettype)
                      : ty;
    if (tty.kind == MIR_TY_VOID)
      tty = ty;
    *out_ty = tty;
    MIRInst *ci = MIREmitRaw(b, MIR_CAST, tty, n->line);
    if (ci)
      ci->lhs = val;
    return ci ? ci->dst : -1;
  }
  case NASSIGN: {
    if (n->assign.target && n->assign.target->type == NIDENT &&
        n->assign.target->sval) {
      MIRType lty;
      int ptr = MIRFindLocal(b, n->assign.target->sval, &lty);
      if (ptr >= 0) {
        MIRType vt = lty;
        int val = MIRLowerExpr(b, n->assign.value, &vt);
        MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
        if (st) {
          st->lhs = ptr;
          st->rhs = val;
        }
        *out_ty = lty;
        return val;
      }
    } else if (n->assign.target && n->assign.target->type == NMEMBER) {
      MIRType oty, vt;
      int obj = MIRLowerExpr(b, n->assign.target->member.obj, &oty);
      int val = MIRLowerExpr(b, n->assign.value, &vt);
      const char *sname = oty.name
                              ? oty.name
                              : ((n->assign.target->member.obj &&
                                  n->assign.target->member.obj->stype &&
                                  n->assign.target->member.obj->stype->name[0])
                                     ? n->assign.target->member.obj->stype->name
                                     : NULL);
      int fidx = MIRFindFieldIndex(b->mod, sname,
                                   n->assign.target->member.field, NULL);
      MIRInst *fs =
          MIREmitRaw(b, MIR_FIELD_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (fs) {
        fs->lhs = obj;
        fs->rhs = val;
        fs->sval = MirStrdup(n->assign.target->member.field);
        fs->ival = fidx >= 0 ? fidx : 0;
      }
      *out_ty = vt;
      return val;
    } else if (n->assign.target && n->assign.target->type == NINDEX) {
      MIRType vt;
      int arr = MIRLowerExpr(b, n->assign.target->index.arr, NULL);
      int idx = MIRLowerExpr(b, n->assign.target->index.idx, NULL);
      int val = MIRLowerExpr(b, n->assign.value, &vt);
      MIRInst *is =
          MIREmitRaw(b, MIR_INDEX_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (is) {
        is->lhs = arr;
        is->rhs = idx;
        is->val = val;
      }
      *out_ty = vt;
      return val;
    } else if (n->assign.target && n->assign.target->type == NUNOP &&
               n->assign.target->unop.op &&
               strcmp(n->assign.target->unop.op, "*") == 0) {
      MIRType vt;
      int ptr = MIRLowerExpr(b, n->assign.target->unop.operand, NULL);
      int val = MIRLowerExpr(b, n->assign.value, &vt);
      MIRInst *ps = MIREmitRaw(b, MIR_PTR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (ps) {
        ps->lhs = ptr;
        ps->rhs = val;
      }
      *out_ty = vt;
      return val;
    }
    b->fn->unsupported_nodes++;
    MIRInst *c = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
    return c ? c->dst : -1;
  }
  default: {
    b->fn->unsupported_nodes++;
    MIRInst *c = MIREmitRaw(b, MIR_CONST_INT, ty, n->line);
    return c ? c->dst : -1;
  }
  }
}

static void MIRPushLoop(MIRBuilder *b, int brk, int cont) {
  if (b->loop_depth >= b->loop_cap) {
    int nc = b->loop_cap ? b->loop_cap * 2 : 8;
    MIRLoopCtx *nl =
        (MIRLoopCtx *)realloc(b->loops, (size_t)nc * sizeof(MIRLoopCtx));
    if (!nl)
      return;
    b->loops = nl;
    b->loop_cap = nc;
  }
  b->loops[b->loop_depth].break_bb = brk;
  b->loops[b->loop_depth].continue_bb = cont;
  b->loop_depth++;
}

static void MIREmitDefers(MIRBuilder *b, int bottom) {
  for (int i = b->defer_count - 1; i >= bottom; i--) {
    if (b->defers[i] && !b->fn->blocks[b->cur_bb].terminated) {
      MIRLowerStmt(b, b->defers[i]);
    }
  }
}

static void MIRLowerStmt(MIRBuilder *b, Node *n) {
  if (!n || b->fn->blocks[b->cur_bb].terminated)
    return;
  switch (n->type) {
  case NBLOCK: {
    int saved_defers = b->defer_count;
    for (int i = 0; i < n->block.count; i++) {
      MIRLowerStmt(b, n->block.stmts[i]);
      if (b->fn->blocks[b->cur_bb].terminated)
        break;
    }
    if (!b->fn->blocks[b->cur_bb].terminated && b->defer_count > saved_defers) {
      MIREmitDefers(b, saved_defers);
    }
    b->defer_count = saved_defers;
    break;
  }
  case NVARDECL:
  case NCONSTDECL: {
    MIRType ty = n->decl.tname
                     ? MIRTypeFromName(b->mod, n->decl.tname)
                     : MIRTypeFromNode(b->mod, n->decl.init, b->typer);
    if (ty.kind == MIR_TY_VOID)
      ty.kind = MIR_TY_I64;
    int ptr = MIRAddLocal(b, n->decl.name, ty, 0, n->line);
    if (n->decl.init) {
      int v = MIRLowerExpr(b, n->decl.init, NULL);
      MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (st) {
        st->lhs = ptr;
        st->rhs = v;
      }
    }
    break;
  }
  case NASSIGN: {
    if (n->assign.target && n->assign.target->type == NIDENT) {
      MIRType lty;
      int ptr = MIRFindLocal(b, n->assign.target->sval, &lty);
      int v = MIRLowerExpr(b, n->assign.value, NULL);
      if (ptr >= 0) {
        MIRInst *st = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
        if (st) {
          st->lhs = ptr;
          st->rhs = v;
        }
      } else {
        b->fn->unsupported_nodes++;
      }
    } else if (n->assign.target && n->assign.target->type == NMEMBER) {
      MIRType oty;
      int obj = MIRLowerExpr(b, n->assign.target->member.obj, &oty);
      int v = MIRLowerExpr(b, n->assign.value, NULL);
      const char *sname = oty.name
                              ? oty.name
                              : ((n->assign.target->member.obj &&
                                  n->assign.target->member.obj->stype &&
                                  n->assign.target->member.obj->stype->name[0])
                                     ? n->assign.target->member.obj->stype->name
                                     : NULL);
      int fidx = MIRFindFieldIndex(b->mod, sname,
                                   n->assign.target->member.field, NULL);
      MIRInst *fs =
          MIREmitRaw(b, MIR_FIELD_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (fs) {
        fs->lhs = obj;
        fs->rhs = v;
        fs->sval = MirStrdup(n->assign.target->member.field);
        fs->ival = fidx >= 0 ? fidx : 0;
      }
    } else if (n->assign.target && n->assign.target->type == NINDEX) {
      int arr = MIRLowerExpr(b, n->assign.target->index.arr, NULL);
      int idx = MIRLowerExpr(b, n->assign.target->index.idx, NULL);
      int v = MIRLowerExpr(b, n->assign.value, NULL);
      MIRInst *is =
          MIREmitRaw(b, MIR_INDEX_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (is) {
        is->lhs = arr;
        is->rhs = idx;
        is->val = v;
      }
    } else if (n->assign.target && n->assign.target->type == NUNOP &&
               n->assign.target->unop.op &&
               strcmp(n->assign.target->unop.op, "*") == 0) {
      int ptr = MIRLowerExpr(b, n->assign.target->unop.operand, NULL);
      int v = MIRLowerExpr(b, n->assign.value, NULL);
      MIRInst *ps = MIREmitRaw(b, MIR_PTR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (ps) {
        ps->lhs = ptr;
        ps->rhs = v;
      }
    } else {
      b->fn->unsupported_nodes++;
      MIRLowerExpr(b, n->assign.value, NULL);
    }
    break;
  }
  case NINC:
  case NDEC:
    MIRLowerExpr(b, n, NULL);
    break;
  case NEXPRSTMT:
    MIRLowerExpr(b, n->single.expr, NULL);
    break;
  case NRETURN: {
    MIRType rty = MIRMkTy(MIR_TY_VOID);
    int val = n->single.expr ? MIRLowerExpr(b, n->single.expr, &rty) : -1;
    if (b->fn->ret_ty.kind == MIR_TY_VOID && val >= 0 &&
        rty.kind != MIR_TY_VOID) {
      b->fn->ret_ty = rty;
    }
    MIREmitDefers(b, 0);
    MIRInst *r = MIREmitRaw(b, MIR_RET, MIRMkTy(MIR_TY_VOID), n->line);
    if (r)
      r->lhs = val;
    b->fn->blocks[b->cur_bb].terminated = 1;
    break;
  }
  case NIF: {
    int cval = MIRLowerExpr(b, n->ifn.cond, NULL);
    int tbb = MIRNewBlock(b->fn, "if_then");
    int fbb = n->ifn.els ? MIRNewBlock(b->fn, "if_else") : -1;
    int mbb = MIRNewBlock(b->fn, "if_end");
    int else_target = (fbb >= 0) ? fbb : mbb;
    MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
    if (cbr) {
      cbr->cond = cval;
      cbr->target_bb = tbb;
      cbr->else_bb = else_target;
    }
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, tbb);
    MIRBlockAddEdge(b->fn, b->cur_bb, else_target);

    b->cur_bb = tbb;
    MIRLowerStmt(b, n->ifn.then);
    if (!b->fn->blocks[b->cur_bb].terminated) {
      MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br)
        br->target_bb = mbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, mbb);
    }
    if (fbb >= 0) {
      b->cur_bb = fbb;
      MIRLowerStmt(b, n->ifn.els);
      if (!b->fn->blocks[b->cur_bb].terminated) {
        MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
        if (br)
          br->target_bb = mbb;
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, mbb);
      }
    }
    b->cur_bb = mbb;
    break;
  }
  case NWHILE: {
    int hbb = MIRNewBlock(b->fn, "while_hdr");
    int bbb = MIRNewBlock(b->fn, "while_body");
    int ebb = MIRNewBlock(b->fn, "while_exit");
    MIRInst *br0 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
    if (br0)
      br0->target_bb = hbb;
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, hbb);

    b->cur_bb = hbb;
    int cval = MIRLowerExpr(b, n->whilen.cond, NULL);
    MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
    if (cbr) {
      cbr->cond = cval;
      cbr->target_bb = bbb;
      cbr->else_bb = ebb;
    }
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, hbb, bbb);
    MIRBlockAddEdge(b->fn, hbb, ebb);

    MIRPushLoop(b, ebb, hbb);
    b->cur_bb = bbb;
    MIRLowerStmt(b, n->whilen.body);
    if (!b->fn->blocks[b->cur_bb].terminated) {
      MIRInst *br1 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br1)
        br1->target_bb = hbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, hbb);
    }
    b->loop_depth--;
    b->cur_bb = ebb;
    break;
  }
  case NFOR: {
    if (n->forn.init)
      MIRLowerStmt(b, n->forn.init);
    int hbb = MIRNewBlock(b->fn, "for_hdr");
    int bbb = MIRNewBlock(b->fn, "for_body");
    int pbb = MIRNewBlock(b->fn, "for_post");
    int ebb = MIRNewBlock(b->fn, "for_exit");
    MIRInst *br0 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
    if (br0)
      br0->target_bb = hbb;
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, b->cur_bb, hbb);

    b->cur_bb = hbb;
    if (n->forn.cond) {
      int cval = MIRLowerExpr(b, n->forn.cond, NULL);
      MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
      if (cbr) {
        cbr->cond = cval;
        cbr->target_bb = bbb;
        cbr->else_bb = ebb;
      }
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, hbb, bbb);
      MIRBlockAddEdge(b->fn, hbb, ebb);
    } else {
      MIRInst *br1 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br1)
        br1->target_bb = bbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, hbb, bbb);
    }

    MIRPushLoop(b, ebb, pbb);
    b->cur_bb = bbb;
    MIRLowerStmt(b, n->forn.body);
    if (!b->fn->blocks[b->cur_bb].terminated) {
      MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br2)
        br2->target_bb = pbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, pbb);
    }
    b->cur_bb = pbb;
    if (n->forn.post)
      MIRLowerExpr(b, n->forn.post, NULL);
    MIRInst *br3 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
    if (br3)
      br3->target_bb = hbb;
    b->fn->blocks[b->cur_bb].terminated = 1;
    MIRBlockAddEdge(b->fn, pbb, hbb);
    b->loop_depth--;
    b->cur_bb = ebb;
    break;
  }
  case NBREAK:
    if (b->loop_depth > 0) {
      int target = b->loops[b->loop_depth - 1].break_bb;
      MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br)
        br->target_bb = target;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, target);
    }
    break;
  case NCONTINUE:
    if (b->loop_depth > 0) {
      int target = b->loops[b->loop_depth - 1].continue_bb;
      MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br)
        br->target_bb = target;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, target);
    }
    break;
  case NDEFER:
    if (b->defer_count < 64 && n->single.expr) {
      b->defers[b->defer_count++] = n->single.expr;
    }
    break;
  case NERRDEFER:
    b->fn->unsupported_nodes++;
    break;
  case NUNSAFE:
    if (n->single.expr)
      MIRLowerStmt(b, n->single.expr);
    break;
  case NPRINT: {
    int pv = n->single.expr ? MIRLowerExpr(b, n->single.expr, NULL) : -1;
    MIRInst *pi = MIREmitRaw(b, MIR_PRINT, MIRMkTy(MIR_TY_VOID), n->line);
    if (pi)
      pi->lhs = pv;
    break;
  }
  case NTHROW: {
    int ev = n->throwstmt.expr ? MIRLowerExpr(b, n->throwstmt.expr, NULL) : -1;
    MIRInst *ti = MIREmitRaw(b, MIR_THROW, MIRMkTy(MIR_TY_VOID), n->line);
    if (ti)
      ti->lhs = ev;
    break;
  }
  case NRESUME: {
    int rv = n->single.expr ? MIRLowerExpr(b, n->single.expr, NULL) : -1;
    MIRInst *ri = MIREmitRaw(b, MIR_RESUME, MIRMkTy(MIR_TY_VOID), n->line);
    if (ri)
      ri->lhs = rv;
    break;
  }
  case NMATCH: {
    int scr = MIRLowerExpr(b, n->match.expr, NULL);
    int end_bb = MIRNewBlock(b->fn, "match_end");
    int next_chk_bb = -1;
    for (int i = 0; i < n->match.count; i++) {
      Node *pat = n->match.patterns ? n->match.patterns[i] : NULL;
      int is_wild = (!pat || (pat->type == NIDENT && pat->sval &&
                              strcmp(pat->sval, "_") == 0));
      int arm_bb = MIRNewBlock(b->fn, "match_arm");
      int fall_bb =
          (i + 1 < n->match.count) ? MIRNewBlock(b->fn, "match_next") : end_bb;
      if (is_wild && (!n->match.guards || !n->match.guards[i])) {
        MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
        if (br)
          br->target_bb = arm_bb;
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, arm_bb);
      } else {
        int pval = MIRLowerExpr(b, pat, NULL);
        MIRInst *cmp = MIREmitRaw(b, MIR_EQ, MIRMkTy(MIR_TY_I1), n->line);
        if (cmp) {
          cmp->lhs = scr;
          cmp->rhs = pval;
        }
        MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
        if (cbr) {
          cbr->cond = cmp ? cmp->dst : -1;
          cbr->target_bb = arm_bb;
          cbr->else_bb = fall_bb;
        }
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, arm_bb);
        MIRBlockAddEdge(b->fn, b->cur_bb, fall_bb);
      }
      b->cur_bb = arm_bb;
      if (n->match.bodies && n->match.bodies[i]) {
        MIRLowerStmt(b, n->match.bodies[i]);
      }
      if (!b->fn->blocks[b->cur_bb].terminated) {
        MIRInst *ebr = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
        if (ebr)
          ebr->target_bb = end_bb;
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, end_bb);
      }
      next_chk_bb = fall_bb;
      b->cur_bb = next_chk_bb;
      if (is_wild)
        break;
    }
    if (!b->fn->blocks[b->cur_bb].terminated && b->cur_bb != end_bb) {
      MIRInst *ebr = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (ebr)
        ebr->target_bb = end_bb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, end_bb);
    }
    b->cur_bb = end_bb;
    break;
  }
  case NFORIN: {
    if (n->forin.iter && n->forin.iter->type == NRANGE && n->forin.var) {
      int sv = MIRLowerExpr(b, n->forin.iter->range.start, NULL);
      int ev = MIRLowerExpr(b, n->forin.iter->range.end, NULL);
      int ivar = MIRAddLocal(b, n->forin.var, MIRMkTy(MIR_TY_I64), 0, n->line);
      MIRInst *st0 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (st0) {
        st0->lhs = ivar;
        st0->rhs = sv;
      }
      int hbb = MIRNewBlock(b->fn, "forin_hdr");
      int bbb = MIRNewBlock(b->fn, "forin_body");
      int pbb = MIRNewBlock(b->fn, "forin_post");
      int ebb = MIRNewBlock(b->fn, "forin_exit");
      MIRInst *br0 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br0)
        br0->target_bb = hbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, hbb);

      b->cur_bb = hbb;
      MIRInst *ld = MIREmitRaw(b, MIR_LOAD, MIRMkTy(MIR_TY_I64), n->line);
      if (ld)
        ld->lhs = ivar;
      MIRInst *cmp = MIREmitRaw(b, MIR_LT, MIRMkTy(MIR_TY_I1), n->line);
      if (cmp) {
        cmp->lhs = ld ? ld->dst : -1;
        cmp->rhs = ev;
      }
      MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
      if (cbr) {
        cbr->cond = cmp ? cmp->dst : -1;
        cbr->target_bb = bbb;
        cbr->else_bb = ebb;
      }
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, hbb, bbb);
      MIRBlockAddEdge(b->fn, hbb, ebb);

      MIRPushLoop(b, ebb, pbb);
      b->cur_bb = bbb;
      MIRLowerStmt(b, n->forin.body);
      if (!b->fn->blocks[b->cur_bb].terminated) {
        MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
        if (br2)
          br2->target_bb = pbb;
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, pbb);
      }
      b->cur_bb = pbb;
      MIRInst *ld2 = MIREmitRaw(b, MIR_LOAD, MIRMkTy(MIR_TY_I64), n->line);
      if (ld2)
        ld2->lhs = ivar;
      MIRInst *one = MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
      if (one)
        one->ival = 1;
      MIRInst *inc = MIREmitRaw(b, MIR_ADD, MIRMkTy(MIR_TY_I64), n->line);
      if (inc) {
        inc->lhs = ld2 ? ld2->dst : -1;
        inc->rhs = one ? one->dst : -1;
      }
      MIRInst *st1 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (st1) {
        st1->lhs = ivar;
        st1->rhs = inc ? inc->dst : -1;
      }
      MIRInst *br3 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br3)
        br3->target_bb = hbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, pbb, hbb);
      b->loop_depth--;
      b->cur_bb = ebb;
    } else if (n->forin.iter && n->forin.var) {
      MIRType aty;
      int arrv = MIRLowerExpr(b, n->forin.iter, &aty);
      int *largs = (int *)malloc(sizeof(int));
      if (largs)
        largs[0] = arrv;
      MIRInst *lcall = MIREmitRaw(b, MIR_CALL, MIRMkTy(MIR_TY_I64), n->line);
      if (lcall) {
        lcall->sval = MirStrdup("len");
        lcall->args = largs;
        lcall->argc = 1;
      } else {
        free(largs);
      }
      int len_v = lcall ? lcall->dst : -1;
      int idx_slot =
          MIRAddLocal(b, "__forin_idx", MIRMkTy(MIR_TY_I64), 0, n->line);
      int evar = MIRAddLocal(b, n->forin.var, MIRMkTy(MIR_TY_I64), 0, n->line);
      MIRInst *z = MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
      if (z)
        z->ival = 0;
      MIRInst *st0 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (st0) {
        st0->lhs = idx_slot;
        st0->rhs = z ? z->dst : -1;
      }
      int hbb = MIRNewBlock(b->fn, "forin_hdr");
      int bbb = MIRNewBlock(b->fn, "forin_body");
      int pbb = MIRNewBlock(b->fn, "forin_post");
      int ebb = MIRNewBlock(b->fn, "forin_exit");
      MIRInst *br0 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br0)
        br0->target_bb = hbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, hbb);

      b->cur_bb = hbb;
      MIRInst *ld = MIREmitRaw(b, MIR_LOAD, MIRMkTy(MIR_TY_I64), n->line);
      if (ld)
        ld->lhs = idx_slot;
      MIRInst *cmp = MIREmitRaw(b, MIR_LT, MIRMkTy(MIR_TY_I1), n->line);
      if (cmp) {
        cmp->lhs = ld ? ld->dst : -1;
        cmp->rhs = len_v;
      }
      MIRInst *cbr = MIREmitRaw(b, MIR_CONDBR, MIRMkTy(MIR_TY_VOID), n->line);
      if (cbr) {
        cbr->cond = cmp ? cmp->dst : -1;
        cbr->target_bb = bbb;
        cbr->else_bb = ebb;
      }
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, hbb, bbb);
      MIRBlockAddEdge(b->fn, hbb, ebb);

      MIRPushLoop(b, ebb, pbb);
      b->cur_bb = bbb;
      MIRInst *ild = MIREmitRaw(b, MIR_LOAD, MIRMkTy(MIR_TY_I64), n->line);
      if (ild)
        ild->lhs = idx_slot;
      MIRInst *gep = MIREmitRaw(b, MIR_GEP_INDEX, MIRMkTy(MIR_TY_I64), n->line);
      if (gep) {
        gep->lhs = arrv;
        gep->rhs = ild ? ild->dst : -1;
      }
      MIRInst *est = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (est) {
        est->lhs = evar;
        est->rhs = gep ? gep->dst : -1;
      }
      MIRLowerStmt(b, n->forin.body);
      if (!b->fn->blocks[b->cur_bb].terminated) {
        MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
        if (br2)
          br2->target_bb = pbb;
        b->fn->blocks[b->cur_bb].terminated = 1;
        MIRBlockAddEdge(b->fn, b->cur_bb, pbb);
      }
      b->cur_bb = pbb;
      MIRInst *ld2 = MIREmitRaw(b, MIR_LOAD, MIRMkTy(MIR_TY_I64), n->line);
      if (ld2)
        ld2->lhs = idx_slot;
      MIRInst *one = MIREmitRaw(b, MIR_CONST_INT, MIRMkTy(MIR_TY_I64), n->line);
      if (one)
        one->ival = 1;
      MIRInst *inc = MIREmitRaw(b, MIR_ADD, MIRMkTy(MIR_TY_I64), n->line);
      if (inc) {
        inc->lhs = ld2 ? ld2->dst : -1;
        inc->rhs = one ? one->dst : -1;
      }
      MIRInst *st1 = MIREmitRaw(b, MIR_STORE, MIRMkTy(MIR_TY_VOID), n->line);
      if (st1) {
        st1->lhs = idx_slot;
        st1->rhs = inc ? inc->dst : -1;
      }
      MIRInst *br3 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br3)
        br3->target_bb = hbb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, pbb, hbb);
      b->loop_depth--;
      b->cur_bb = ebb;
    } else {
      b->fn->unsupported_nodes++;
    }
    break;
  }
  case NREGION:
    if (n->region.body)
      MIRLowerStmt(b, n->region.body);
    break;
  case NNURSERY:
    if (n->nursery.body)
      MIRLowerStmt(b, n->nursery.body);
    break;
  case NATOMIC:
    if (n->atomicn.body)
      MIRLowerStmt(b, n->atomicn.body);
    break;
  case NTRYCATCH: {
    b->fn->unsupported_nodes++;
    int try_entry_bb = b->cur_bb;
    int catch_bb = MIRNewBlock(b->fn, "try_catch");
    int fin_bb = MIRNewBlock(b->fn, "try_end");
    MIRBlockAddEdge(b->fn, try_entry_bb, catch_bb);
    if (n->trycatch.tryblock)
      MIRLowerStmt(b, n->trycatch.tryblock);
    if (!b->fn->blocks[b->cur_bb].terminated) {
      MIRInst *br = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br)
        br->target_bb = fin_bb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, fin_bb);
    }
    b->cur_bb = catch_bb;
    if (n->trycatch.errvar) {
      MIRAddLocal(b, n->trycatch.errvar, MIRMkTy(MIR_TY_STR), 0, n->line);
    }
    if (n->trycatch.catchblock)
      MIRLowerStmt(b, n->trycatch.catchblock);
    if (!b->fn->blocks[b->cur_bb].terminated) {
      MIRInst *br2 = MIREmitRaw(b, MIR_BR, MIRMkTy(MIR_TY_VOID), n->line);
      if (br2)
        br2->target_bb = fin_bb;
      b->fn->blocks[b->cur_bb].terminated = 1;
      MIRBlockAddEdge(b->fn, b->cur_bb, fin_bb);
    }
    b->cur_bb = fin_bb;
    if (n->trycatch.finallyblock)
      MIRLowerStmt(b, n->trycatch.finallyblock);
    break;
  }
  case NHANDLE:
    MIRLowerHandle(b, n, MIRMkTy(MIR_TY_VOID), 0);
    break;
  case NASM:
    b->fn->unsupported_nodes++;
    break;
  default: {
    int prev_u = b->fn->unsupported_nodes;
    MIRLowerExpr(b, n, NULL);
    if (n->type != NPERFORM && n->type != NSPAWN && n->type != NAWAIT &&
        n->type != NMUTREF && n->type != NREF && n->type != NFNDECL &&
        n->type != NSTRUCTINIT && n->type != NARRLIT && n->type != NTUPLE &&
        b->fn->unsupported_nodes == prev_u) {
      b->fn->unsupported_nodes++;
    }
    break;
  }
  }
}

static MIRFunc *MIRLowerFnWithCaptures(MIRModule *m, Node *fn_node, void *typer,
                                       const char *override_name,
                                       char **cap_names, MIRType *cap_types,
                                       int cap_count) {
  if (!fn_node || (fn_node->type != NFNDECL && fn_node->type != NGPUFN))
    return NULL;
  if (m->func_count >= m->func_cap) {
    int nc = m->func_cap ? m->func_cap * 2 : 16;
    MIRFunc *nf = (MIRFunc *)realloc(m->funcs, (size_t)nc * sizeof(MIRFunc));
    if (!nf)
      return NULL;
    memset(nf + m->func_cap, 0, (size_t)(nc - m->func_cap) * sizeof(MIRFunc));
    m->funcs = nf;
    m->func_cap = nc;
  }
  MIRFunc *fn = &m->funcs[m->func_count++];
  memset(fn, 0, sizeof(*fn));
  const char *fname = override_name
                          ? override_name
                          : (fn_node->fn.name ? fn_node->fn.name : "anon");
  fn->name = MirStrdup(fname);
  fn->ret_ty = MIRTypeFromName(m, fn_node->fn.ret);
  if (!fn_node->fn.ret && fn_node->stype && fn_node->stype->kind == STYPE_FN &&
      fn_node->stype->ret) {
    Node fake = {0};
    fake.stype = fn_node->stype->ret;
    fn->ret_ty = MIRTypeFromNode(m, &fake, typer);
  }
  fn->param_count = cap_count + fn_node->fn.pc;
  fn->is_simd = fn_node->fn.is_simd;
  fn->is_gpu = (fn_node->type == NGPUFN);
  fn->is_variadic = fn_node->fn.isvariadic;
  fn->is_async = fn_node->fn.isasync;
  fn->is_closure = (override_name != NULL);

  MIRBuilder b;
  memset(&b, 0, sizeof(b));
  b.mod = m;
  b.fn = fn;
  b.typer = typer;
  b.cur_bb = MIRNewBlock(fn, "entry");

  for (int c = 0; c < cap_count; c++) {
    MIRAddLocal(&b, cap_names[c], cap_types[c], 1, fn_node->line);
  }
  for (int i = 0; i < fn_node->fn.pc; i++) {
    MIRType pty = (fn_node->fn.ptypes && fn_node->fn.ptypes[i])
                      ? MIRTypeFromName(m, fn_node->fn.ptypes[i])
                      : MIRMkTy(MIR_TY_I64);
    if (pty.kind == MIR_TY_VOID)
      pty.kind = MIR_TY_I64;
    MIRAddLocal(&b, fn_node->fn.pnames[i], pty, 1, fn_node->line);
  }
  if (fn_node->fn.requires && fn_node->fn.req_count > 0) {
    for (int r = 0; r < fn_node->fn.req_count; r++) {
      if (!fn_node->fn.requires[r])
        continue;
      int cond_v = MIRLowerExpr(&b, fn_node->fn.requires[r], NULL);
      if (cond_v >= 0) {
        MIRInst *ai =
            MIREmitRaw(&b, MIR_ASSUME, MIRMkTy(MIR_TY_VOID), fn_node->line);
        if (ai)
          ai->cond = cond_v;
      }
    }
  }

  MIRLowerStmt(&b, fn_node->fn.body);
  if (!fn->blocks[b.cur_bb].terminated) {
    MIREmitDefers(&b, 0);
    MIRInst *ret = MIREmitRaw(&b, MIR_RET, MIRMkTy(MIR_TY_VOID), fn_node->line);
    if (ret)
      ret->lhs = -1;
    fn->blocks[b.cur_bb].terminated = 1;
  }
  free(b.loops);
  return fn;
}

static void MIRLowerFn(MIRModule *m, Node *fn_node, void *typer) {
  MIRLowerFnWithCaptures(m, fn_node, typer, NULL, NULL, NULL, 0);
}

static void MIRPreRegisterDecls(MIRModule *m, Node *prog) {
  if (!prog)
    return;
  if (prog->type == NPROGRAM || prog->type == NBLOCK) {
    for (int i = 0; i < prog->block.count; i++) {
      MIRPreRegisterDecls(m, prog->block.stmts[i]);
    }
  } else if (prog->type == NSTRUCTDECL) {
    MIRRegisterStruct(m, prog);
  } else if ((prog->type == NFNDECL || prog->type == NGPUFN) && prog->fn.name) {
    MIRRegisterFnName(m, prog->fn.name);
  } else if (prog->type == NMODULE && prog->single.expr) {
    MIRPreRegisterDecls(m, prog->single.expr);
  }
}

static void MIRLowerProgramNode(MIRModule *m, Node *prog, void *typer) {
  if (!prog)
    return;
  if (prog->type == NPROGRAM || prog->type == NBLOCK) {
    for (int i = 0; i < prog->block.count; i++) {
      Node *st = prog->block.stmts[i];
      if (!st)
        continue;
      if (st->type == NFNDECL || st->type == NGPUFN) {
        MIRLowerFn(m, st, typer);
      } else if (st->type == NMODULE && st->single.expr) {
        MIRLowerProgramNode(m, st->single.expr, typer);
      }
    }
  } else if (prog->type == NFNDECL || prog->type == NGPUFN) {
    MIRLowerFn(m, prog, typer);
  } else if (prog->type == NMODULE && prog->single.expr) {
    MIRLowerProgramNode(m, prog->single.expr, typer);
  }
}

MIRModule *MIRLowerProgram(Node *prog, void *typer) {
  MIRModule *m = (MIRModule *)calloc(1, sizeof(MIRModule));
  if (!m || !prog)
    return m;
  MIRPreRegisterDecls(m, prog);
  MIRLowerProgramNode(m, prog, typer);
  return m;
}

static void MIRRewriteVregUsesInBlock(MIRBlock *bb, int start_idx, int old_v,
                                      int new_v) {
  for (int i = start_idx; i < bb->inst_count; i++) {
    MIRInst *in = &bb->insts[i];
    if (in->op == MIR_NOP)
      continue;
    if (in->lhs == old_v)
      in->lhs = new_v;
    if (in->rhs == old_v)
      in->rhs = new_v;
    if (in->val == old_v)
      in->val = new_v;
    if (in->cond == old_v)
      in->cond = new_v;
    for (int a = 0; a < in->argc; a++) {
      if (in->args[a] == old_v)
        in->args[a] = new_v;
    }
  }
}

static void MIRRewriteVregUsesInFunc(MIRFunc *fn, int old_v, int new_v) {
  for (int b = 0; b < fn->block_count; b++) {
    MIRRewriteVregUsesInBlock(&fn->blocks[b], 0, old_v, new_v);
  }
}

void MIRPromoteMemToReg(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    if (fn->next_vreg <= 0)
      continue;
    int *last_val = (int *)malloc((size_t)fn->next_vreg * sizeof(int));
    int *is_param_alloca = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
    int *has_load = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
    int *is_escaped = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
    if (!last_val || !is_param_alloca || !has_load || !is_escaped) {
      free(last_val);
      free(is_param_alloca);
      free(has_load);
      free(is_escaped);
      continue;
    }
    for (int l = 0; l < fn->local_count && l < fn->param_count; l++) {
      if (fn->locals[l].alloca_val >= 0 &&
          fn->locals[l].alloca_val < fn->next_vreg) {
        is_param_alloca[fn->locals[l].alloca_val] = 1;
      }
    }
    /* Mark all address-taken or aggregate-referenced slots so SROA preserves
     * them */
    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if (in->op == MIR_ADDR_OF || in->op == MIR_GEP_FIELD ||
            in->op == MIR_GEP_INDEX || in->op == MIR_PTR_LOAD ||
            in->op == MIR_PTR_STORE || in->op == MIR_FIELD_STORE ||
            in->op == MIR_INDEX_STORE) {
          if (in->lhs >= 0 && in->lhs < fn->next_vreg) {
            has_load[in->lhs] = 1;
            is_escaped[in->lhs] = 1;
          }
        }
      }
    }
    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      for (int v = 0; v < fn->next_vreg; v++)
        last_val[v] = -1;
      for (int i = 0; i < bb->inst_count; i++) {
        MIRInst *in = &bb->insts[i];
        if (in->op == MIR_NOP)
          continue;
        if (in->op == MIR_STORE && in->lhs >= 0 && in->lhs < fn->next_vreg) {
          last_val[in->lhs] = in->rhs;
        } else if (in->op == MIR_LOAD && in->lhs >= 0 &&
                   in->lhs < fn->next_vreg) {
          if (last_val[in->lhs] >= 0 && in->dst >= 0 && !is_escaped[in->lhs]) {
            int rep = last_val[in->lhs];
            MIRRewriteVregUsesInFunc(fn, in->dst, rep);
            in->op = MIR_NOP;
          } else {
            has_load[in->lhs] = 1;
            if (in->dst >= 0)
              last_val[in->lhs] = in->dst;
          }
        }
      }
    }
    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        MIRInst *in = &bb->insts[i];
        if ((in->op == MIR_STORE && in->lhs >= 0 && in->lhs < fn->next_vreg &&
             !is_param_alloca[in->lhs] && !has_load[in->lhs]) ||
            (in->op == MIR_ALLOCA && in->dst >= 0 && in->dst < fn->next_vreg &&
             !is_param_alloca[in->dst] && !has_load[in->dst])) {
          in->op = MIR_NOP;
        }
      }
    }
    free(last_val);
    free(is_param_alloca);
    free(has_load);
    free(is_escaped);
  }
}

static int MIRIntersect(const int *idom, int b1, int b2) {
  int f1 = b1, f2 = b2;
  int guard = 0;
  while (f1 != f2 && guard++ < 4096) {
    while (f1 > f2 && f1 >= 0)
      f1 = idom[f1];
    while (f2 > f1 && f2 >= 0)
      f2 = idom[f2];
    if (f1 < 0 || f2 < 0)
      return 0;
  }
  return f1;
}

int MIRComputeIdoms(const MIRFunc *fn, int *idom_out) {
  if (!fn || !idom_out || fn->block_count <= 0)
    return 0;
  int n = fn->block_count;
  for (int i = 0; i < n; i++)
    idom_out[i] = -1;
  idom_out[0] = 0;
  int changed = 1;
  int iter = 0;
  while (changed && iter++ < n * 4 + 8) {
    changed = 0;
    for (int b = 1; b < n; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      int new_idom = -1;
      for (int p = 0; p < bb->pred_count; p++) {
        int pr = bb->preds[p];
        if (pr >= 0 && pr < n && idom_out[pr] != -1) {
          if (new_idom == -1)
            new_idom = pr;
          else
            new_idom = MIRIntersect(idom_out, pr, new_idom);
        }
      }
      if (new_idom != -1 && idom_out[b] != new_idom) {
        idom_out[b] = new_idom;
        changed = 1;
      }
    }
  }
  return 1;
}

void MIRVectorizeLoops(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    int has_backedge = 0;
    int pure_arith = 1;
    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      for (int s = 0; s < bb->succ_count; s++) {
        if (bb->succs[s] <= b)
          has_backedge = 1;
      }
      for (int i = 0; i < bb->inst_count; i++) {
        if (bb->insts[i].op == MIR_CALL)
          pure_arith = 0;
      }
    }
    if (has_backedge && pure_arith) {
      fn->is_simd = 1;
    }
  }
}

static int MIRDominates(const int *idom, int a, int b) {
  int cur = b;
  int guard = 0;
  while (cur >= 0 && guard++ < 4096) {
    if (cur == a)
      return 1;
    if (cur == idom[cur])
      break;
    cur = idom[cur];
  }
  return 0;
}

void MIRLoopInvariantHoist(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    if (fn->block_count < 2)
      continue;
    int *idom = (int *)malloc((size_t)fn->block_count * sizeof(int));
    if (!idom)
      continue;
    if (!MIRComputeIdoms(fn, idom)) {
      free(idom);
      continue;
    }

    for (int b = 1; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      int is_loop_body = 0;
      for (int s = 0; s < bb->succ_count; s++) {
        int hdr = bb->succs[s];
        if (hdr >= 0 && hdr <= b && MIRDominates(idom, hdr, b)) {
          is_loop_body = 1;
          break;
        }
      }
      if (!is_loop_body)
        continue;

      MIRBlock *entry = &fn->blocks[0];
      for (int i = 0; i < bb->inst_count; i++) {
        MIRInst *in = &bb->insts[i];
        if (in->op == MIR_CONST_INT || in->op == MIR_CONST_FLOAT ||
            in->op == MIR_CONST_BOOL) {
          if (entry->inst_count >= entry->inst_cap) {
            int nc = entry->inst_cap ? entry->inst_cap * 2 : 16;
            MIRInst *ni =
                (MIRInst *)realloc(entry->insts, (size_t)nc * sizeof(MIRInst));
            if (!ni)
              break;
            memset(ni + entry->inst_cap, 0,
                   (size_t)(nc - entry->inst_cap) * sizeof(MIRInst));
            entry->insts = ni;
            entry->inst_cap = nc;
          }
          if (entry->inst_count > 0 &&
              (entry->insts[entry->inst_count - 1].op == MIR_BR ||
               entry->insts[entry->inst_count - 1].op == MIR_CONDBR ||
               entry->insts[entry->inst_count - 1].op == MIR_RET)) {
            int pos = entry->inst_count - 1;
            entry->insts[entry->inst_count] = entry->insts[pos];
            entry->insts[pos] = *in;
            entry->inst_count++;
          } else {
            entry->insts[entry->inst_count++] = *in;
          }
          in->op = MIR_NOP;
        }
      }
    }
    free(idom);
  }
}

static int MIRIsPureValueOp(MIROp op) {
  return (op >= MIR_ADD && op <= MIR_LOG_OR &&
          op != MIR_DIV && op != MIR_MOD &&
          op != MIR_NEG && op != MIR_NOT && op != MIR_BITNOT) ||
         op == MIR_NEG || op == MIR_NOT || op == MIR_BITNOT;
}

void MIRGvn(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    if (fn->block_count <= 0)
      continue;
    int *idom = (int *)malloc((size_t)fn->block_count * sizeof(int));
    if (!idom)
      continue;
    if (!MIRComputeIdoms(fn, idom)) {
      free(idom);
      continue;
    }

    typedef struct {
      MIROp op;
      MIRTypeKind ty;
      int lhs;
      int rhs;
      int dst;
      int block;
    } GvnEntry;
    int cap = 64, cnt = 0;
    GvnEntry *tbl = (GvnEntry *)malloc((size_t)cap * sizeof(GvnEntry));
    if (!tbl) {
      free(idom);
      continue;
    }

    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        MIRInst *in = &bb->insts[i];
        if (!MIRIsPureValueOp(in->op) || in->dst < 0)
          continue;
        int l = in->lhs, r = in->rhs;
        if ((in->op == MIR_ADD || in->op == MIR_MUL || in->op == MIR_AND ||
             in->op == MIR_OR || in->op == MIR_XOR || in->op == MIR_EQ ||
             in->op == MIR_NEQ) &&
            l > r) {
          int tmp = l;
          l = r;
          r = tmp;
        }
        int found_dst = -1;
        for (int e = 0; e < cnt; e++) {
          if (tbl[e].op == in->op && tbl[e].ty == in->ty.kind &&
              tbl[e].lhs == l && tbl[e].rhs == r &&
              MIRDominates(idom, tbl[e].block, b)) {
            found_dst = tbl[e].dst;
            break;
          }
        }
        if (found_dst >= 0) {
          MIRRewriteVregUsesInFunc(fn, in->dst, found_dst);
          in->op = MIR_NOP;
        } else {
          if (cnt >= cap) {
            int nc = cap * 2;
            GvnEntry *nt =
                (GvnEntry *)realloc(tbl, (size_t)nc * sizeof(GvnEntry));
            if (!nt)
              continue;
            tbl = nt;
            cap = nc;
          }
          tbl[cnt++] = (GvnEntry){in->op, in->ty.kind, l, r, in->dst, b};
        }
      }
    }
    free(tbl);
    free(idom);
  }
}

static const MIRFunc *MIRFindLeafCandidate(const MIRModule *m, const char *name,
                                           const MIRFunc *caller) {
  if (!m || !name)
    return NULL;
  for (int f = 0; f < m->func_count; f++) {
    const MIRFunc *fn = &m->funcs[f];
    if (fn == caller || !fn->name || strcmp(fn->name, name) != 0)
      continue;
    if (fn->block_count != 1 || fn->blocks[0].inst_count > 24 ||
        fn->next_vreg <= 0 || fn->unsupported_nodes > 0)
      continue;
    int ok = 1;
    const MIRBlock *bb = &fn->blocks[0];
    for (int i = 0; i < bb->inst_count; i++) {
      MIROp op = bb->insts[i].op;
      if (op == MIR_CALL || op == MIR_CALL_INDIRECT || op == MIR_BR ||
          op == MIR_CONDBR || op == MIR_PHI || op == MIR_ADDR_OF ||
          op == MIR_PTR_LOAD || op == MIR_PTR_STORE || op == MIR_STRUCT_INIT ||
          op == MIR_ARRAY_INIT || op == MIR_GEP_FIELD || op == MIR_GEP_INDEX ||
          op == MIR_FIELD_STORE || op == MIR_INDEX_STORE || op == MIR_CLOSURE ||
          op == MIR_PRINT || op == MIR_SPAWN || op == MIR_AWAIT ||
          op == MIR_PERFORM || op == MIR_HANDLE || op == MIR_RESUME ||
          op == MIR_THROW) {
        ok = 0;
        break;
      }
    }
    if (ok)
      return fn;
  }
  return NULL;
}

void MIRInlineSmallLeafFuncs(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *caller = &m->funcs[f];
    for (int b = 0; b < caller->block_count; b++) {
      MIRBlock *bb = &caller->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        MIRInst *call = &bb->insts[i];
        if (call->op != MIR_CALL || !call->sval)
          continue;
        const MIRFunc *callee = MIRFindLeafCandidate(m, call->sval, caller);
        if (!callee || call->argc != callee->param_count)
          continue;

        const MIRBlock *cbb = &callee->blocks[0];
        int *vmap = (int *)malloc((size_t)callee->next_vreg * sizeof(int));
        if (!vmap)
          continue;
        for (int v = 0; v < callee->next_vreg; v++)
          vmap[v] = -1;

        int param_idx = 0;
        int ret_vreg = -1;
        int extra_insts = 0;
        int has_param_store = 0;
        for (int k = 0; k < cbb->inst_count; k++) {
          const MIRInst *ci = &cbb->insts[k];
          if (ci->op == MIR_NOP)
            continue;
          if (ci->op == MIR_ALLOCA && param_idx < callee->param_count) {
            if (ci->dst >= 0 && ci->dst < callee->next_vreg) {
              vmap[ci->dst] = -2 - param_idx; /* special: maps to arg */
            }
            param_idx++;
            continue;
          }
          if (ci->op == MIR_STORE && ci->lhs >= 0 &&
              ci->lhs < callee->next_vreg && vmap[ci->lhs] <= -2) {
            has_param_store = 1;
            break;
          }
          if (ci->op == MIR_LOAD && ci->lhs >= 0 &&
              ci->lhs < callee->next_vreg && vmap[ci->lhs] <= -2) {
            int p = -(vmap[ci->lhs] + 2);
            if (ci->dst >= 0 && ci->dst < callee->next_vreg) {
              vmap[ci->dst] = call->args[p];
            }
            continue;
          }
          if (ci->op == MIR_RET) {
            if (ci->lhs >= 0 && ci->lhs < callee->next_vreg) {
              ret_vreg = vmap[ci->lhs];
            }
            continue;
          }
          if (ci->dst >= 0 && ci->dst < callee->next_vreg) {
            vmap[ci->dst] = caller->next_vreg++;
          }
          extra_insts++;
        }
        if (has_param_store) {
          free(vmap);
          continue;
        }

        if (extra_insts > 0) {
          int need = bb->inst_count + extra_insts;
          if (need > bb->inst_cap) {
            int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
            while (nc < need)
              nc *= 2;
            MIRInst *ni =
                (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
            if (!ni) {
              free(vmap);
              continue;
            }
            memset(ni + bb->inst_cap, 0,
                   (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
            bb->insts = ni;
            bb->inst_cap = nc;
            call = &bb->insts[i];
          }
          int tail_cnt = bb->inst_count - (i + 1);
          if (tail_cnt > 0) {
            memmove(&bb->insts[i + 1 + extra_insts], &bb->insts[i + 1],
                    (size_t)tail_cnt * sizeof(MIRInst));
          }
          bb->inst_count += extra_insts;

          int wpos = i + 1;
          param_idx = 0;
          for (int k = 0; k < cbb->inst_count; k++) {
            const MIRInst *ci = &cbb->insts[k];
            if (ci->op == MIR_NOP || ci->op == MIR_RET)
              continue;
            if (ci->op == MIR_ALLOCA && param_idx < callee->param_count) {
              param_idx++;
              continue;
            }
            if (ci->op == MIR_LOAD && ci->lhs >= 0 &&
                ci->lhs < callee->next_vreg && vmap[ci->lhs] <= -2)
              continue;

            MIRInst cloned = *ci;
            cloned.sval = ci->sval ? MirStrdup(ci->sval) : NULL;
            cloned.args = NULL;
            cloned.argc = 0;
            if (cloned.dst >= 0 && cloned.dst < callee->next_vreg)
              cloned.dst = vmap[cloned.dst];
            if (cloned.lhs >= 0 && cloned.lhs < callee->next_vreg &&
                vmap[cloned.lhs] >= 0)
              cloned.lhs = vmap[cloned.lhs];
            if (cloned.rhs >= 0 && cloned.rhs < callee->next_vreg &&
                vmap[cloned.rhs] >= 0)
              cloned.rhs = vmap[cloned.rhs];
            if (cloned.cond >= 0 && cloned.cond < callee->next_vreg &&
                vmap[cloned.cond] >= 0)
              cloned.cond = vmap[cloned.cond];
            if (cloned.val >= 0 && cloned.val < callee->next_vreg &&
                vmap[cloned.val] >= 0)
              cloned.val = vmap[cloned.val];
            bb->insts[wpos++] = cloned;
          }
        }

        if (call->dst >= 0 && ret_vreg >= 0) {
          MIRRewriteVregUsesInFunc(caller, call->dst, ret_vreg);
        }
        free(call->sval);
        call->sval = NULL;
        free(call->args);
        call->args = NULL;
        call->argc = 0;
        call->op = MIR_NOP;
        free(vmap);
      }
    }
  }
}

void MIRInsertPhis(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    if (fn->block_count < 2 || fn->local_count <= 0 || fn->next_vreg <= 0)
      continue;
    /* Track last stored vreg per (block, local_alloca) */
    int *out_val = (int *)malloc((size_t)fn->block_count *
                                 (size_t)fn->local_count * sizeof(int));
    if (!out_val)
      continue;
    for (int i = 0; i < fn->block_count * fn->local_count; i++)
      out_val[i] = -1;

    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if (in->op == MIR_STORE && in->lhs >= 0) {
          for (int l = 0; l < fn->local_count; l++) {
            if (fn->locals[l].alloca_val == in->lhs) {
              out_val[b * fn->local_count + l] = in->rhs;
              break;
            }
          }
        }
      }
    }

    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      if (bb->pred_count < 2)
        continue;
      for (int l = 0; l < fn->local_count; l++) {
        int incoming_cnt = 0;
        int distinct = 0;
        int first_v = -1;
        for (int p = 0; p < bb->pred_count; p++) {
          int pb = bb->preds[p];
          if (pb >= 0 && pb < fn->block_count) {
            int v = out_val[pb * fn->local_count + l];
            if (v >= 0) {
              incoming_cnt++;
              if (first_v < 0)
                first_v = v;
              else if (v != first_v)
                distinct = 1;
            }
          }
        }
        if (incoming_cnt >= 2 && distinct) {
          if (bb->inst_count >= bb->inst_cap) {
            int nc = bb->inst_cap ? bb->inst_cap * 2 : 16;
            MIRInst *ni =
                (MIRInst *)realloc(bb->insts, (size_t)nc * sizeof(MIRInst));
            if (!ni)
              continue;
            memset(ni + bb->inst_cap, 0,
                   (size_t)(nc - bb->inst_cap) * sizeof(MIRInst));
            bb->insts = ni;
            bb->inst_cap = nc;
          }
          memmove(&bb->insts[1], &bb->insts[0],
                  (size_t)bb->inst_count * sizeof(MIRInst));
          bb->inst_count++;
          MIRInst *phi = &bb->insts[0];
          memset(phi, 0, sizeof(*phi));
          phi->op = MIR_PHI;
          phi->dst = fn->next_vreg++;
          phi->ty = fn->locals[l].ty;
          phi->lhs = -1;
          phi->rhs = -1;
          phi->val = -1;
          phi->cond = -1;
          phi->target_bb = -1;
          phi->else_bb = -1;
          phi->argc = bb->pred_count;
          phi->args = (int *)malloc((size_t)bb->pred_count * sizeof(int));
          for (int p = 0; p < bb->pred_count; p++) {
            int pb = bb->preds[p];
            int v = (pb >= 0 && pb < fn->block_count)
                        ? out_val[pb * fn->local_count + l]
                        : -1;
            phi->args[p] = (v >= 0) ? v : first_v;
          }
          int phi_dst = phi->dst;
          int alloca_v = fn->locals[l].alloca_val;
          for (int k = 1; k < bb->inst_count; k++) {
            MIRInst *ki = &bb->insts[k];
            if (ki->op == MIR_STORE && ki->lhs == alloca_v)
              break;
            if (ki->op == MIR_LOAD && ki->lhs == alloca_v && ki->dst >= 0) {
              MIRRewriteVregUsesInFunc(fn, ki->dst, phi_dst);
              ki->op = MIR_NOP;
            }
          }
        }
      }
    }
    free(out_val);
  }
}

void MIRStrengthReduce(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    if (fn->next_vreg <= 0)
      continue;
    int *is_ci = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
    int64_t *ci = (int64_t *)calloc((size_t)fn->next_vreg, sizeof(int64_t));
    if (!is_ci || !ci) {
      free(is_ci);
      free(ci);
      continue;
    }
    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        MIRInst *in = &bb->insts[i];
        if (in->op == MIR_CONST_INT && in->dst >= 0 &&
            in->dst < fn->next_vreg) {
          is_ci[in->dst] = 1;
          ci[in->dst] = in->ival;
        } else if (in->dst >= 0 && in->lhs >= 0 && in->rhs >= 0 &&
                   in->lhs < fn->next_vreg && in->rhs < fn->next_vreg &&
                   (in->ty.kind == MIR_TY_I64 || in->ty.kind == MIR_TY_I32 ||
                    in->ty.kind == MIR_TY_I1)) {
          if ((in->op == MIR_ADD && is_ci[in->rhs] && ci[in->rhs] == 0) ||
              (in->op == MIR_SUB && is_ci[in->rhs] && ci[in->rhs] == 0) ||
              (in->op == MIR_MUL && is_ci[in->rhs] && ci[in->rhs] == 1) ||
              (in->op == MIR_DIV && is_ci[in->rhs] && ci[in->rhs] == 1) ||
              (in->op == MIR_OR  && is_ci[in->rhs] && ci[in->rhs] == 0) ||
              (in->op == MIR_XOR && is_ci[in->rhs] && ci[in->rhs] == 0)) {
            MIRRewriteVregUsesInFunc(fn, in->dst, in->lhs);
            in->op = MIR_NOP;
          } else if ((in->op == MIR_ADD && is_ci[in->lhs] && ci[in->lhs] == 0) ||
                     (in->op == MIR_MUL && is_ci[in->lhs] && ci[in->lhs] == 1) ||
                     (in->op == MIR_OR  && is_ci[in->lhs] && ci[in->lhs] == 0) ||
                     (in->op == MIR_XOR && is_ci[in->lhs] && ci[in->lhs] == 0)) {
            MIRRewriteVregUsesInFunc(fn, in->dst, in->rhs);
            in->op = MIR_NOP;
          } else if ((in->op == MIR_SUB || in->op == MIR_XOR) && in->lhs == in->rhs) {
            in->op = MIR_CONST_INT;
            in->ival = 0;
            in->lhs = -1;
            in->rhs = -1;
            is_ci[in->dst] = 1;
            ci[in->dst] = 0;
          } else if ((in->op == MIR_MUL || in->op == MIR_AND) &&
                     ((is_ci[in->rhs] && ci[in->rhs] == 0) ||
                      (is_ci[in->lhs] && ci[in->lhs] == 0))) {
            in->op = MIR_CONST_INT;
            in->ival = 0;
            in->lhs = -1;
            in->rhs = -1;
            is_ci[in->dst] = 1;
            ci[in->dst] = 0;
          }
        }
      }
    }
    free(is_ci);
    free(ci);
  }
}

void MIRConstFoldAndDCE(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    if (fn->next_vreg <= 0)
      continue;
    int *is_const_i = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
    int64_t *const_i =
        (int64_t *)calloc((size_t)fn->next_vreg, sizeof(int64_t));
    int *uses = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
    if (!is_const_i || !const_i || !uses) {
      free(is_const_i);
      free(const_i);
      free(uses);
      continue;
    }
    for (int iter = 0; iter < 4; iter++) {
      int iter_changes = 0;
      memset(uses, 0, (size_t)fn->next_vreg * sizeof(int));
      for (int b = 0; b < fn->block_count; b++) {
        MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
          MIRInst *in = &bb->insts[i];
          if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
            if (in->dst >= 0 && in->dst < fn->next_vreg) {
              is_const_i[in->dst] = 1;
              const_i[in->dst] = in->ival;
            }
          } else if (in->lhs >= 0 && in->rhs < 0 && in->lhs < fn->next_vreg &&
                     is_const_i[in->lhs] && in->ty.kind != MIR_TY_F64) {
            int64_t a = const_i[in->lhs], res = 0;
            int folded = 1;
            switch (in->op) {
            case MIR_NEG: res = (int64_t)(0ULL - (uint64_t)a); break;
            case MIR_NOT: res = !a; break;
            case MIR_BITNOT: res = ~a; break;
            default: folded = 0; break;
            }
            if (folded && in->dst >= 0 && in->dst < fn->next_vreg) {
              if (in->ty.kind == MIR_TY_I32 && in->op == MIR_NEG)
                res = (int64_t)(int32_t)(uint32_t)res;
              in->op = (in->op == MIR_NOT || in->ty.kind == MIR_TY_I1) ? MIR_CONST_BOOL : MIR_CONST_INT;
              in->ival = res; in->lhs = -1;
              is_const_i[in->dst] = 1; const_i[in->dst] = res;
              iter_changes++;
            }
          } else if (in->lhs >= 0 && in->rhs >= 0 && in->lhs < fn->next_vreg &&
                     in->rhs < fn->next_vreg && is_const_i[in->lhs] &&
                     is_const_i[in->rhs] &&
                     in->ty.kind != MIR_TY_F64) {
            int64_t a = const_i[in->lhs], c = const_i[in->rhs], res = 0;
            int is_i32 = (in->ty.kind == MIR_TY_I32);
            int folded = 1;
            switch (in->op) {
            case MIR_ADD: res = (int64_t)((uint64_t)a + (uint64_t)c); break;
            case MIR_SUB: res = (int64_t)((uint64_t)a - (uint64_t)c); break;
            case MIR_MUL: res = (int64_t)((uint64_t)a * (uint64_t)c); break;
            case MIR_AND: res = a & c; break;
            case MIR_OR:  res = a | c; break;
            case MIR_XOR: res = a ^ c; break;
            case MIR_SHL:
              if (c >= 0 && c < (is_i32 ? 32 : 64))
                res = (int64_t)((uint64_t)a << (unsigned)c);
              else folded = 0;
              break;
            case MIR_SHR:
              if (c >= 0 && c < (is_i32 ? 32 : 64))
                res = is_i32 ? (int64_t)((int32_t)a >> (unsigned)c) : (a >> (unsigned)c);
              else folded = 0;
              break;
            case MIR_DIV:
              if (is_i32) {
                int32_t a32 = (int32_t)a, c32 = (int32_t)c;
                if (c32 != 0 && !(a32 == INT32_MIN && c32 == -1)) res = (int64_t)(a32 / c32);
                else folded = 0;
              } else if (c != 0 && !(a == INT64_MIN && c == -1)) {
                res = a / c;
              } else folded = 0;
              break;
            case MIR_MOD:
              if (is_i32) {
                int32_t a32 = (int32_t)a, c32 = (int32_t)c;
                if (c32 != 0 && !(a32 == INT32_MIN && c32 == -1)) res = (int64_t)(a32 % c32);
                else folded = 0;
              } else if (c != 0 && !(a == INT64_MIN && c == -1)) {
                res = a % c;
              } else folded = 0;
              break;
            case MIR_EQ:  res = (a == c); break;
            case MIR_NEQ: res = (a != c); break;
            case MIR_LT:  res = (a < c); break;
            case MIR_GT:  res = (a > c); break;
            case MIR_LTE: res = (a <= c); break;
            case MIR_GTE: res = (a >= c); break;
            default: folded = 0; break;
            }
            if (folded && in->dst >= 0 && in->dst < fn->next_vreg) {
              if (is_i32 && (in->op == MIR_ADD || in->op == MIR_SUB || in->op == MIR_MUL || in->op == MIR_SHL))
                res = (int64_t)(int32_t)(uint32_t)res;
              in->op = (in->ty.kind == MIR_TY_I1) ? MIR_CONST_BOOL : MIR_CONST_INT;
              in->ival = res; in->lhs = -1; in->rhs = -1;
              is_const_i[in->dst] = 1; const_i[in->dst] = res;
              iter_changes++;
            }
          } else if (in->op == MIR_CONDBR && in->cond >= 0 &&
                     in->cond < fn->next_vreg && is_const_i[in->cond]) {
            int keep = const_i[in->cond] ? in->target_bb : in->else_bb;
            int drop = const_i[in->cond] ? in->else_bb : in->target_bb;
            in->op = MIR_BR;
            in->target_bb = keep;
            in->else_bb = -1;
            in->cond = -1;
            if (drop >= 0 && drop < fn->block_count && drop != keep) {
              MIRBlock *dbb = &fn->blocks[drop];
              int w = 0;
              for (int p = 0; p < dbb->pred_count; p++) {
                if (dbb->preds[p] != b) dbb->preds[w++] = dbb->preds[p];
              }
              dbb->pred_count = w;
            }
            if (bb->succs && bb->succ_count > 0) {
              if (keep >= 0) { bb->succs[0] = keep; bb->succ_count = 1; }
              else bb->succ_count = 0;
            }
            iter_changes++;
          }
        }
        for (int i = 0; i < bb->inst_count; i++) {
          MIRInst *in = &bb->insts[i];
          if (in->op == MIR_NOP) continue;
          if (in->lhs >= 0 && in->lhs < fn->next_vreg) uses[in->lhs]++;
          if (in->rhs >= 0 && in->rhs < fn->next_vreg) uses[in->rhs]++;
          if (in->val >= 0 && in->val < fn->next_vreg) uses[in->val]++;
          if (in->cond >= 0 && in->cond < fn->next_vreg) uses[in->cond]++;
          for (int a = 0; a < in->argc; a++) {
            if (in->args[a] >= 0 && in->args[a] < fn->next_vreg) uses[in->args[a]]++;
          }
        }
      }
      for (int b = 0; b < fn->block_count; b++) {
        MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
          MIRInst *in = &bb->insts[i];
          int dead_safe_div = (in->op == MIR_DIV || in->op == MIR_MOD) &&
                              in->rhs >= 0 && in->rhs < fn->next_vreg &&
                              is_const_i[in->rhs] && const_i[in->rhs] != 0;
          if (in->op != MIR_NOP && in->dst >= 0 && in->dst < fn->next_vreg &&
              uses[in->dst] == 0 && in->op != MIR_ALLOCA && in->op != MIR_CALL &&
              in->op != MIR_CALL_INDIRECT && in->op != MIR_SPAWN &&
              in->op != MIR_AWAIT && in->op != MIR_PERFORM &&
              in->op != MIR_STRUCT_INIT && in->op != MIR_ARRAY_INIT &&
              in->op != MIR_CLOSURE &&
              ((in->op != MIR_DIV && in->op != MIR_MOD) || dead_safe_div) &&
              in->op != MIR_PTR_LOAD && in->op != MIR_PTR_STORE &&
              in->op != MIR_GEP_INDEX && in->op != MIR_GEP_FIELD &&
              in->op != MIR_FIELD_STORE && in->op != MIR_INDEX_STORE &&
              in->op != MIR_RESUME && in->op != MIR_HANDLE &&
              in->op != MIR_THROW && in->op != MIR_PRINT &&
              in->op != MIR_ASSUME) {
            in->op = MIR_NOP;
            iter_changes++;
          }
        }
      }
      if (!iter_changes) break;
    }
    free(is_const_i);
    free(const_i);
    free(uses);
  }
}

void MIRRunStandardPasses(MIRModule *m) {
  if (!m)
    return;
  MIRInlineSmallLeafFuncs(m);
  MIRPromoteMemToReg(m);
  MIRLoopInvariantHoist(m);
  MIRGvn(m);
  MIREGraphOptimize(m, NULL);
  MIRStrengthReduce(m);
  MIRPropagateProofsAndElide(m, NULL);
  MIRConstFoldAndDCE(m);
}

static int MIRVerifyVreg(int reg, int next_vreg, const char *role,
                         const char *fn_name, FILE *err_out) {
  if (reg < -1 || (reg >= 0 && reg >= next_vreg)) {
    if (err_out)
      fprintf(err_out, "MIRVerify: invalid %s vreg %%%d in '%s' (next_vreg=%d)\n",
              role, reg, fn_name ? fn_name : "?", next_vreg);
    return 0;
  }
  return 1;
}

static int MIRIsTerminatorOp(MIROp op) {
  return op == MIR_BR || op == MIR_CONDBR || op == MIR_RET ||
         op == MIR_UNREACHABLE || op == MIR_THROW;
}

static int MIRVerifyDefUse(int reg, const int *defined, int next_vreg,
                           const char *role, const char *fn_name,
                           FILE *err_out) {
  if (reg < 0) return 1;
  if (reg >= next_vreg || !defined || defined[reg] == 0) {
    if (err_out)
      fprintf(err_out, "MIRVerify: undefined %s vreg %%%d in '%s'\n",
              role, reg, fn_name ? fn_name : "?");
    return 0;
  }
  return 1;
}

int MIRVerify(const MIRModule *m, FILE *err_out) {
  if (!m)
    return 1;
  if (m->func_count < 0 || (m->func_count > 0 && !m->funcs)) {
    if (err_out)
      fprintf(err_out, "MIRVerify: invalid module function table\n");
    return 0;
  }
  int ok = 1;
  for (int f = 0; f < m->func_count; f++) {
    const MIRFunc *fn = &m->funcs[f];
    const char *fname = fn->name ? fn->name : "?";
    if (fn->block_count <= 0 || !fn->blocks) {
      if (err_out)
        fprintf(err_out, "MIRVerify: function '%s' has no valid blocks\n", fname);
      ok = 0;
      continue;
    }
    if (fn->next_vreg < 0) {
      if (err_out)
        fprintf(err_out, "MIRVerify: negative next_vreg %d in '%s'\n",
                fn->next_vreg, fname);
      ok = 0;
      continue;
    }
    int *defined = NULL;
    if (fn->next_vreg > 0) {
      defined = (int *)calloc((size_t)fn->next_vreg, sizeof(int));
      if (!defined) {
        if (err_out)
          fprintf(err_out, "MIRVerify: OOM allocating def table in '%s'\n", fname);
        return 0;
      }
    }

    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      if (bb->inst_count < 0 || (bb->inst_count > 0 && !bb->insts)) {
        if (err_out)
          fprintf(err_out, "MIRVerify: invalid inst table in '%s' bb%d\n", fname, b);
        ok = 0;
        continue;
      }
      if (bb->pred_count < 0 || (bb->pred_count > 0 && !bb->preds)) {
        if (err_out)
          fprintf(err_out, "MIRVerify: invalid preds in '%s' bb%d\n", fname, b);
        ok = 0;
      } else {
        for (int p = 0; p < bb->pred_count; p++) {
          if (bb->preds[p] < 0 || bb->preds[p] >= fn->block_count) {
            if (err_out)
              fprintf(err_out, "MIRVerify: pred %d out of range in '%s' bb%d\n",
                      bb->preds[p], fname, b);
            ok = 0;
          }
        }
      }
      if (bb->succ_count < 0 || (bb->succ_count > 0 && !bb->succs)) {
        if (err_out)
          fprintf(err_out, "MIRVerify: invalid succs in '%s' bb%d\n", fname, b);
        ok = 0;
      } else {
        for (int s = 0; s < bb->succ_count; s++) {
          if (bb->succs[s] < 0 || bb->succs[s] >= fn->block_count) {
            if (err_out)
              fprintf(err_out, "MIRVerify: succ %d out of range in '%s' bb%d\n",
                      bb->succs[s], fname, b);
            ok = 0;
          }
        }
      }

      MIROp last_op = MIR_NOP;
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if ((int)in->op < 0 || (int)in->op > (int)MIR_UNREACHABLE) {
          if (err_out)
            fprintf(err_out, "MIRVerify: invalid opcode %d in '%s'\n",
                    (int)in->op, fname);
          ok = 0;
          continue;
        }
        if (in->op == MIR_NOP)
          continue;
        last_op = in->op;
        if (!MIRVerifyVreg(in->dst, fn->next_vreg, "dst", fname, err_out)) {
          ok = 0;
        } else if (in->dst >= 0 && defined) {
          defined[in->dst]++;
        }
        if (!MIRVerifyVreg(in->lhs, fn->next_vreg, "lhs", fname, err_out))
          ok = 0;
        if (!MIRVerifyVreg(in->rhs, fn->next_vreg, "rhs", fname, err_out))
          ok = 0;
        if (!MIRVerifyVreg(in->val, fn->next_vreg, "val", fname, err_out))
          ok = 0;
        if (!MIRVerifyVreg(in->cond, fn->next_vreg, "cond", fname, err_out))
          ok = 0;
        if (in->argc < 0) {
          if (err_out)
            fprintf(err_out, "MIRVerify: negative argc %d in '%s'\n",
                    in->argc, fname);
          ok = 0;
        } else if (in->argc > 0) {
          if (!in->args) {
            if (err_out)
              fprintf(err_out, "MIRVerify: null args with argc=%d in '%s'\n",
                      in->argc, fname);
            ok = 0;
          } else {
            for (int a = 0; a < in->argc; a++) {
              if (!MIRVerifyVreg(in->args[a], fn->next_vreg, "arg", fname, err_out))
                ok = 0;
            }
          }
        }
        if ((in->op == MIR_BR || in->op == MIR_CONDBR) &&
            (in->target_bb < 0 || in->target_bb >= fn->block_count)) {
          if (err_out)
            fprintf(err_out, "MIRVerify: invalid target_bb %d in '%s'\n",
                    in->target_bb, fname);
          ok = 0;
        }
        if (in->op == MIR_CONDBR &&
            (in->else_bb < 0 || in->else_bb >= fn->block_count)) {
          if (err_out)
            fprintf(err_out, "MIRVerify: invalid else_bb %d in '%s'\n",
                    in->else_bb, fname);
          ok = 0;
        }
      }
      if (last_op != MIR_NOP && !MIRIsTerminatorOp(last_op)) {
        if (err_out)
          fprintf(err_out, "MIRVerify: block bb%d in '%s' missing terminator\n",
                  b, fname);
        ok = 0;
      }
    }

    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      if (!bb->insts || bb->inst_count <= 0) continue;
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if ((int)in->op < 0 || (int)in->op > (int)MIR_UNREACHABLE || in->op == MIR_NOP)
          continue;
        if (!MIRVerifyDefUse(in->lhs, defined, fn->next_vreg, "lhs", fname, err_out))
          ok = 0;
        if (!MIRVerifyDefUse(in->rhs, defined, fn->next_vreg, "rhs", fname, err_out))
          ok = 0;
        if (!MIRVerifyDefUse(in->val, defined, fn->next_vreg, "val", fname, err_out))
          ok = 0;
        if (!MIRVerifyDefUse(in->cond, defined, fn->next_vreg, "cond", fname, err_out))
          ok = 0;
        if (in->argc > 0 && in->args) {
          for (int a = 0; a < in->argc; a++) {
            if (!MIRVerifyDefUse(in->args[a], defined, fn->next_vreg, "arg", fname, err_out))
              ok = 0;
          }
        }
      }
    }

    free(defined);
  }
  return ok;
}

void MIRDump(const MIRModule *m, FILE *out) {
  if (!m || !out)
    return;
  for (int f = 0; f < m->func_count; f++) {
    const MIRFunc *fn = &m->funcs[f];
    fprintf(out, "func @%s(", fn->name ? fn->name : "anon");
    for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
      fprintf(out, "%s%s: %s", p ? ", " : "",
              fn->locals[p].name ? fn->locals[p].name : "arg",
              MIRTypeName(fn->locals[p].ty.kind));
    }
    fprintf(out, ") -> %s {\n", MIRTypeName(fn->ret_ty.kind));
    for (int b = 0; b < fn->block_count; b++) {
      const MIRBlock *bb = &fn->blocks[b];
      fprintf(out, "  %s:\n", bb->label);
      for (int i = 0; i < bb->inst_count; i++) {
        const MIRInst *in = &bb->insts[i];
        if (in->op == MIR_NOP)
          continue;
        fprintf(out, "    ");
        if (in->dst >= 0)
          fprintf(out, "%%%d = ", in->dst);
        fprintf(out, "%s", MIROpName(in->op));
        if (in->op == MIR_CONST_INT || in->op == MIR_CONST_BOOL) {
          fprintf(out, " %lld", (long long)in->ival);
        } else if (in->op == MIR_CONST_FLOAT) {
          fprintf(out, " %g", in->fval);
        } else if (in->op == MIR_CONST_STR && in->sval) {
          fprintf(out, " \"%s\"", in->sval);
        } else if (in->op == MIR_PHI) {
          fprintf(out, " [");
          for (int a = 0; a < in->argc; a++) {
            fprintf(out, "%s%%%d", a ? ", " : "", in->args[a]);
          }
          fprintf(out, "]");
        } else if (in->op == MIR_CALL) {
          fprintf(out, " @%s(", in->sval ? in->sval : "unknown");
          for (int a = 0; a < in->argc; a++) {
            fprintf(out, "%s%%%d", a ? ", " : "", in->args[a]);
          }
          fprintf(out, ")");
        } else if (in->op == MIR_BR) {
          fprintf(out, " bb%d", in->target_bb);
        } else if (in->op == MIR_CONDBR) {
          fprintf(out, " %%%d, bb%d, bb%d", in->cond, in->target_bb,
                  in->else_bb);
        } else if (in->op == MIR_RET) {
          if (in->lhs >= 0)
            fprintf(out, " %%%d", in->lhs);
        } else {
          if (in->lhs >= 0)
            fprintf(out, " %%%d", in->lhs);
          if (in->rhs >= 0)
            fprintf(out, ", %%%d", in->rhs);
          if (in->val >= 0)
            fprintf(out, ", %%%d", in->val);
        }
        fprintf(out, " : %s\n", MIRTypeName(in->ty.kind));
      }
    }
    fprintf(out, "}\n\n");
  }
}

void MIRFreeModule(MIRModule *m) {
  if (!m)
    return;
  for (int f = 0; f < m->func_count; f++) {
    MIRFunc *fn = &m->funcs[f];
    free(fn->name);
    for (int l = 0; l < fn->local_count; l++) {
      free(fn->locals[l].name);
    }
    free(fn->locals);
    for (int b = 0; b < fn->block_count; b++) {
      MIRBlock *bb = &fn->blocks[b];
      for (int i = 0; i < bb->inst_count; i++) {
        free(bb->insts[i].sval);
        free(bb->insts[i].args);
      }
      free(bb->insts);
      free(bb->preds);
      free(bb->succs);
    }
    free(fn->blocks);
  }
  for (int s = 0; s < m->struct_count; s++) {
    free(m->structs[s].name);
    for (int i = 0; i < m->structs[s].field_count; i++) {
      free(m->structs[s].field_names[i]);
    }
    free(m->structs[s].field_names);
    free(m->structs[s].field_types);
  }
  free(m->structs);
  for (int i = 0; i < m->fn_name_count; i++) {
    free(m->fn_names[i]);
  }
  free(m->fn_names);
  for (int i = 0; i < m->intern_count; i++) {
    free(m->intern_strs[i]);
  }
  free(m->intern_strs);
  free(m->funcs);
  free(m);
}

int MIRIsStandardBackendOp(MIROp op) {
  switch (op) {
    case MIR_NOP:
    case MIR_CONST_INT: case MIR_CONST_FLOAT: case MIR_CONST_BOOL:
    case MIR_CONST_STR: case MIR_CONST_NULL:
    case MIR_ALLOCA: case MIR_LOAD: case MIR_STORE:
    case MIR_ADDR_OF: case MIR_PTR_LOAD: case MIR_PTR_STORE:
    case MIR_STRUCT_INIT: case MIR_ARRAY_INIT:
    case MIR_GEP_FIELD: case MIR_GEP_INDEX:
    case MIR_FIELD_STORE: case MIR_INDEX_STORE:
    case MIR_CLOSURE: case MIR_CALL_INDIRECT:
    case MIR_PRINT: case MIR_SPAWN: case MIR_AWAIT:
    case MIR_PERFORM: case MIR_HANDLE: case MIR_RESUME: case MIR_THROW:
    case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD:
    case MIR_SHL: case MIR_SHR: case MIR_AND: case MIR_OR: case MIR_XOR:
    case MIR_NEG: case MIR_NOT: case MIR_BITNOT:
    case MIR_EQ: case MIR_NEQ: case MIR_LT: case MIR_GT: case MIR_LTE: case MIR_GTE:
    case MIR_LOG_AND: case MIR_LOG_OR:
    case MIR_CAST: case MIR_ASSUME: case MIR_PHI: case MIR_BR: case MIR_CONDBR: case MIR_RET:
    case MIR_CALL: case MIR_UNREACHABLE:
      return 1;
    default:
      return 0;
  }
}

int MIRValidateBackendFunc(const MIRFunc *mfn) {
  if (!mfn || mfn->unsupported_nodes || mfn->block_count <= 0)
    return 0;
  for (int b = 0; b < mfn->block_count; b++) {
    const MIRBlock *bb = &mfn->blocks[b];
    for (int i = 0; i < bb->inst_count; i++) {
      if (!MIRIsStandardBackendOp(bb->insts[i].op))
        return 0;
    }
  }
  return 1;
}

void MIRForEachPhiCopyOnEdge(const MIRFunc *mfn, int from_bb, int to_bb,
                             MIRPhiCopyFn cb, void *ctx) {
  if (!mfn || !cb || to_bb < 0 || to_bb >= mfn->block_count)
    return;
  const MIRBlock *tbb = &mfn->blocks[to_bb];
  int pred_idx = -1;
  if (tbb->preds) {
    for (int p = 0; p < tbb->pred_count; p++) {
      if (tbb->preds[p] == from_bb) {
        pred_idx = p;
        break;
      }
    }
  }
  for (int i = 0; i < tbb->inst_count; i++) {
    const MIRInst *in = &tbb->insts[i];
    if (in->op == MIR_NOP)
      continue;
    if (in->op != MIR_PHI)
      break;
    if (in->dst >= 0 && in->argc > 0 && in->args) {
      int arg_v = (pred_idx >= 0 && pred_idx < in->argc) ? in->args[pred_idx]
                                                         : in->args[0];
      cb(ctx, in->ty.kind, in->dst, arg_v);
    }
  }
}
