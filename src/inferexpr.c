// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "typer.h"

static const char *LegacyTypeNameFromSType(Compiler *c, SType *t) {
  if (!t)
    return "any";
  switch (t->kind) {
  case STYPE_INT:
    return "int";
  case STYPE_FLOAT:
    return "float";
  case STYPE_STR:
    return "string";
  case STYPE_BOOL:
    return "bool";
  case STYPE_VOID:
    return "void";
  case STYPE_NEVER:
    return "!";
  case STYPE_UNKNOWN:
    return (t->name[0] ? t->name : "any");
  default: {
    char buf[256];
    const char *nm = StypeName(t, buf, sizeof(buf));
    if (c) {
      int sid = AddStr(c, nm);
      return c->strpool[sid];
    }
    return t->name[0] ? t->name : "any";
  }
  }
}

SType *CompInferExprSType(Compiler *c, Node *expr) {
  if (!expr)
    return c ? StypeInternGet(c, STYPE_VOID, "void") : NULL;
  if (!c)
    return expr->stype;
  if (expr->stype && expr->stype->kind != STYPE_UNKNOWN &&
      expr->stype->kind != STYPE_GENERIC) {
    return expr->stype;
  }
  SType *res = NULL;
  switch (expr->type) {
  case NINT:
    res = StypeInternGet(c, STYPE_INT, "int");
    break;
  case NFLOAT:
    res = StypeInternGet(c, STYPE_FLOAT, "float");
    break;
  case NSTR:
    res = StypeInternGet(c, STYPE_STR, "str");
    break;
  case NBOOL:
    res = StypeInternGet(c, STYPE_BOOL, "bool");
    break;
  case NNULL:
    res = StypeInternGet(c, STYPE_UNKNOWN, "null");
    break;
  case NARRLIT: {
    SType *elem = StypeInternGet(c, STYPE_UNKNOWN, "any");
    if (expr->arrlit.count > 0 && expr->arrlit.elems[0]) {
      elem = CompInferExprSType(c, expr->arrlit.elems[0]);
    }
    res = StypeMakeArray(c, elem, expr->arrlit.count);
    break;
  }
  case NTUPLE: {
    SType *elems[32];
    int cnt = expr->tuple.count < 32 ? expr->tuple.count : 32;
    for (int i = 0; i < cnt; i++) {
      elems[i] = CompInferExprSType(c, expr->tuple.elems[i]);
    }
    res = StypeMakeTuple(c, elems, cnt);
    break;
  }
  case NNEW: {
    if (expr->newobj.tc > 0 && expr->newobj.name) {
      char mangled[256];
      int len = CompClampPos(
          0, snprintf(mangled, sizeof(mangled), "%s", expr->newobj.name),
          sizeof(mangled));
      for (int i = 0; i < expr->newobj.tc; i++) {
        char argmangled[128];
        CompMangleTypeName(expr->newobj.targs[i], argmangled,
                           sizeof(argmangled));
        int w = snprintf(mangled + len, sizeof(mangled) - (size_t)len, "_%s",
                         argmangled);
        len = CompClampPos(len, w, sizeof(mangled));
      }
      res = StypeResolve(c, mangled);
    } else {
      res = StypeResolve(c, expr->newobj.name ? expr->newobj.name : "Object");
    }
    break;
  }
  case NSTRUCTINIT:
    if (expr->structinit.typename)
      res = StypeResolve(c, expr->structinit.typename);
    else if (expr->structinit.spread)
      res = CompInferExprSType(c, expr->structinit.spread);
    else
      res = StypeResolve(c, "Object");
    break;
  case NCHAINEDCMP:
    res = StypeInternGet(c, STYPE_BOOL, "bool");
    break;
  case NIDENT: {
    int slot = CompResolveLocal(c, expr->sval);
    if (slot >= 0) {
      res = StypeResolve(c, c->current->locals[slot].typename);
      break;
    }
    const char *sep = expr->sval ? strstr(expr->sval, "::") : NULL;
    if (!sep && expr->sval)
      sep = strchr(expr->sval, '.');
    if (sep) {
      char pre[128];
      size_t plen = (size_t)(sep - expr->sval);
      if (plen >= sizeof(pre))
        plen = sizeof(pre) - 1;
      strncpy(pre, expr->sval, plen);
      pre[plen] = '\0';
      for (int i = 0; i < c->enumcount; i++) {
        if (strcmp(c->enums[i].name, pre) == 0) {
          res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
          break;
        }
      }
    } else if (expr->sval && strcmp(expr->sval, "None") == 0) {
      res = StypeResolve(c, "Option");
    } else if (expr->sval) {
      for (int i = 0; i < c->enumcount && !res; i++) {
        for (int m = 0; m < c->enums[i].count; m++) {
          if (strcmp(c->enums[i].members[m], expr->sval) == 0) {
            res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
            break;
          }
        }
      }
    }
    if (!res)
      res = StypeInternGet(c, STYPE_UNKNOWN, "any");
    break;
  }
  case NCAST:
    res =
        StypeResolve(c, expr->cast.targettype ? expr->cast.targettype : "any");
    break;
  case NBINOP: {
    const char *op = expr->binop.op ? expr->binop.op : "+";
    if (strcmp(op, "as") == 0 && expr->binop.right && expr->binop.right->sval) {
      res = StypeResolve(c, expr->binop.right->sval);
    } else if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
               strcmp(op, "<") == 0 || strcmp(op, ">") == 0 ||
               strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0 ||
               strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
      res = StypeInternGet(c, STYPE_BOOL, "bool");
    } else {
      SType *lt = CompInferExprSType(c, expr->binop.left);
      SType *rt = CompInferExprSType(c, expr->binop.right);
      if (strcmp(op, "+") == 0 &&
          ((lt && lt->kind == STYPE_STR) || (rt && rt->kind == STYPE_STR))) {
        res = StypeInternGet(c, STYPE_STR, "str");
      } else if ((lt && lt->kind == STYPE_FLOAT) ||
                 (rt && rt->kind == STYPE_FLOAT)) {
        res = StypeInternGet(c, STYPE_FLOAT, "float");
      } else if ((lt && lt->kind == STYPE_INT) &&
                 (rt && rt->kind == STYPE_INT)) {
        res = StypeInternGet(c, STYPE_INT, "int");
      } else {
        res = StypeInternGet(c, STYPE_UNKNOWN, "any");
      }
    }
    break;
  }
  case NTRYPROPAGATE: {
    const char *tname =
        LegacyTypeNameFromSType(c, CompInferExprSType(c, expr->single.expr));
    res = StypeResolve(c, CompGetPayLoadType(c, tname));
    break;
  }
  case NUNOP: {
    if (expr->unop.op && strcmp(expr->unop.op, "!") == 0) {
      res = StypeInternGet(c, STYPE_BOOL, "bool");
    } else {
      SType *lt = CompInferExprSType(c, expr->unop.operand);
      if (expr->unop.op && strcmp(expr->unop.op, "*") == 0 && lt && lt->inner) {
        res = lt->inner;
      } else {
        res = lt;
      }
    }
    break;
  }
  case NCALL: {
    if (expr->call.callee && expr->call.callee->type == NIDENT &&
        expr->call.callee->sval) {
      const char *csval = expr->call.callee->sval;
      if (strcmp(csval, "@embedFile") == 0 ||
          strcmp(csval, "embed_file") == 0 || strcmp(csval, "EmbedFile") == 0) {
        res = StypeResolve(c, "array");
      } else if (strcmp(csval, "@embedFileSize") == 0 ||
                 strcmp(csval, "embed_file_size") == 0 ||
                 strcmp(csval, "EmbedFileSize") == 0) {
        res = StypeInternGet(c, STYPE_INT, "int");
      } else if (strcmp(csval, "Some") == 0) {
        res = StypeResolve(c, "Option");
      } else if (strcmp(csval, "Ok") == 0 || strcmp(csval, "Err") == 0) {
        res = StypeResolve(c, "Result");
      } else {
        const char *sep = strstr(csval, "::");
        if (!sep)
          sep = strchr(csval, '.');
        if (sep) {
          char pre[128];
          size_t plen = (size_t)(sep - csval);
          if (plen >= sizeof(pre))
            plen = sizeof(pre) - 1;
          strncpy(pre, csval, plen);
          pre[plen] = '\0';
          const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
          for (int i = 0; i < c->enumcount && !res; i++) {
            if (strcmp(c->enums[i].name, pre) == 0) {
              for (int m = 0; m < c->enums[i].count; m++) {
                if (strcmp(c->enums[i].members[m], post) == 0) {
                  res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
                  break;
                }
              }
            }
          }
        }
        if (!res) {
          int fnid = CompResolveGlobal(c, csval, 0);
          if (fnid >= 0)
            res = StypeResolve(c, c->fns[fnid]->rettype);
        }
      }
    } else if (expr->call.callee && expr->call.callee->type == NMEMBER &&
               expr->call.callee->member.obj &&
               expr->call.callee->member.obj->type == NIDENT) {
      for (int i = 0; i < c->enumcount && !res; i++) {
        if (strcmp(c->enums[i].name, expr->call.callee->member.obj->sval) ==
            0) {
          for (int m = 0; m < c->enums[i].count; m++) {
            if (strcmp(c->enums[i].members[m],
                       expr->call.callee->member.field) == 0) {
              res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
              break;
            }
          }
        }
      }
      if (!res) {
        char fullname[256];
        snprintf(fullname, sizeof(fullname), "%s.%s",
                 expr->call.callee->member.obj->sval,
                 expr->call.callee->member.field);
        int fnid = CompResolveGlobal(c, fullname, 0);
        if (fnid >= 0)
          res = StypeResolve(c, c->fns[fnid]->rettype);
      }
    }
    if (!res)
      res = StypeInternGet(c, STYPE_UNKNOWN, "any");
    break;
  }
  case NMEMBER: {
    if (expr->member.obj && expr->member.obj->type == NIDENT) {
      for (int i = 0; i < c->enumcount && !res; i++) {
        if (strcmp(c->enums[i].name, expr->member.obj->sval) == 0) {
          for (int m = 0; m < c->enums[i].count; m++) {
            if (strcmp(c->enums[i].members[m], expr->member.field) == 0) {
              res = StypeInternGet(c, STYPE_ENUM, c->enums[i].name);
              break;
            }
          }
        }
      }
    }
    if (!res) {
      const char *objtype =
          LegacyTypeNameFromSType(c, CompInferExprSType(c, expr->member.obj));
      if (objtype) {
        char cleantype[128];
        CompRefBaseType(c, objtype, cleantype, sizeof(cleantype));
        for (int i = 0; i < c->structcount && !res; i++) {
          if (strcmp(c->structs[i].name, cleantype) == 0) {
            for (int j = 0; j < c->structs[i].fc; j++) {
              if (strcmp(c->structs[i].fnames[j], expr->member.field) == 0) {
                res = StypeResolve(c, c->structs[i].ftypes[j]);
                break;
              }
            }
          }
        }
      }
    }
    if (!res)
      res = StypeInternGet(c, STYPE_UNKNOWN, "any");
    break;
  }
  case NINDEX: {
    SType *arrst = CompInferExprSType(c, expr->index.arr);
    if (arrst && arrst->kind == STYPE_ARRAY && arrst->inner)
      res = arrst->inner;
    else
      res = StypeInternGet(c, STYPE_UNKNOWN, "any");
    break;
  }
  default:
    res = StypeInternGet(c, STYPE_UNKNOWN, "any");
    break;
  }
  expr->stype = res;
  return res;
}

const char *CompInferExprType(Compiler *c, Node *expr) {
  if (!expr)
    return "void";
  if (c) {
    const char *raw_t = NULL;
    if (expr->type == NIDENT && expr->sval) {
      int slot = CompResolveLocal(c, expr->sval);
      if (slot >= 0 && c->current->locals[slot].typename[0]) {
        raw_t = c->current->locals[slot].typename;
      }
    } else if (expr->type == NCAST && expr->cast.targettype) {
      raw_t = expr->cast.targettype;
    }
    if (raw_t) {
      const char *resolved = CompResolveType(c, raw_t);
      if (resolved && CompIsRefType(c, resolved)) {
        int sid = AddStr(c, resolved);
        return c->strpool[sid];
      }
    }
  }
  return LegacyTypeNameFromSType(c, CompInferExprSType(c, expr));
}

const char *CompCanonicalPrimitiveType(const char *t) {
  if (!t)
    return "";
  if (strcmp(t, "u8") == 0 || strcmp(t, "u16") == 0 || strcmp(t, "u32") == 0 ||
      strcmp(t, "u64") == 0 || strcmp(t, "i8") == 0 || strcmp(t, "i16") == 0 ||
      strcmp(t, "i32") == 0 || strcmp(t, "i64") == 0 ||
      strcmp(t, "usize") == 0 || strcmp(t, "isize") == 0 ||
      strcmp(t, "int") == 0 || strcmp(t, "long") == 0 ||
      strcmp(t, "uint") == 0 || strcmp(t, "ulong") == 0)
    return "int";
  if (strcmp(t, "f32") == 0 || strcmp(t, "f64") == 0 ||
      strcmp(t, "float") == 0 || strcmp(t, "double") == 0)
    return "float";
  if (strcmp(t, "bool") == 0)
    return "bool";
  if (strcmp(t, "void") == 0)
    return "void";
  return t;
}

void CompGetNodeStr(Node *n, char *buf, size_t bufsize) {
  if (!n) {
    strncpy(buf, "null", bufsize);
    return;
  }
  if (n->type == NINT) {
    snprintf(buf, bufsize, "%lld", (long long)n->ival);
  } else if (n->type == NFLOAT) {
    snprintf(buf, bufsize, "%g", n->fval);
  } else if (n->type == NBOOL) {
    snprintf(buf, bufsize, "%s", n->ival ? "true" : "false");
  } else if (n->type == NSTR) {
    snprintf(buf, bufsize, "\"%s\"", n->sval);
  } else if (n->type == NNULL) {
    CompSafeCopy(buf, bufsize, "null");
  } else if (n->type == NIDENT) {
    CompSafeCopy(buf, bufsize, n->sval);
  } else if (n->type == NBINOP) {
    char lstr[128], rstr[128];
    CompGetNodeStr(n->binop.left, lstr, sizeof(lstr));
    CompGetNodeStr(n->binop.right, rstr, sizeof(rstr));
    if (strcmp(lstr, "?") == 0 || strcmp(rstr, "?") == 0 || strchr(lstr, '?') ||
        strchr(rstr, '?')) {
      CompSafeCopy(buf, bufsize, "?");
    } else {
      snprintf(buf, bufsize, "%.48s %.8s %.48s", lstr,
               n->binop.op ? n->binop.op : "", rstr);
    }
  } else {
    CompSafeCopy(buf, bufsize, "?");
  }
}

int CompIsNonPrimitiveType(const char *type) {
  if (!type || type[0] == '\0')
    return 0;
  // extract base type for refinement checks
  char base[128];
  CompRefBaseType(NULL, type, base, sizeof(base));
  // trim trailing whitespace
  int blen = (int)strlen(base);
  while (blen > 0 && (base[blen - 1] == ' ' || base[blen - 1] == '\t'))
    base[--blen] = '\0';
  if (strcmp(base, "any") == 0)
    return 0;
  const char *canon = CompCanonicalPrimitiveType(base);
  if (strcmp(canon, "int") == 0)
    return 0;
  if (strcmp(canon, "float") == 0)
    return 0;
  if (strcmp(canon, "bool") == 0)
    return 0;
  if (strcmp(canon, "void") == 0)
    return 0;
  if (strcmp(base, "string") == 0 || strcmp(base, "str") == 0)
    return 0;
  if (base[0] == '*')
    return 0;
  return 1;
}

void CompMangleTypeName(const char *type, char *dest, size_t destsize) {
  size_t d = 0;
  for (size_t s = 0; type[s] != '\0' && d + 1 < destsize; s++) {
    if (type[s] == '<') {
      dest[d++] = '_';
    } else if (type[s] == '>') {
      // skip
    } else if (type[s] == ',') {
      dest[d++] = '_';
    } else if (type[s] == ' ' || type[s] == '\t' || type[s] == '\n' ||
               type[s] == '\r') {
      // skip whitespace
    } else {
      dest[d++] = type[s];
    }
  }
  dest[d] = '\0';
}

static void SplitTypeTopLevel(const char *type, char op, char ***parts,
                              int *count) {
  *parts = NULL;
  *count = 0;
  if (!type) return;
  int cap = 4;
  *parts = (char **)malloc((size_t)cap * sizeof(char *));
  if (!*parts) return;

  int depth = 0;
  int brace_depth = 0;
  const char *start = type;
  const char *p = type;
  while (*p) {
    if (*p == '{')
      brace_depth++;
    else if (*p == '}' && brace_depth > 0)
      brace_depth--;
    else if (brace_depth == 0) {
      if (*p == '<' || *p == '(' || *p == '[')
        depth++;
      else if ((*p == '>' || *p == ')' || *p == ']') && depth > 0)
        depth--;
      else if (*p == op && depth == 0) {
        size_t len = (size_t)(p - start);
        char *part = (char *)malloc(len + 1);
        if (!part) return;
        memcpy(part, start, len);
        part[len] = '\0';
        if (*count == cap) {
          int ncap = cap * 2;
          char **np = (char **)realloc(*parts, (size_t)ncap * sizeof(char *));
          if (!np) { free(part); return; }
          *parts = np;
          cap = ncap;
        }
        (*parts)[(*count)++] = part;
        start = p + 1;
      }
    }
    p++;
  }
  size_t len = (size_t)(p - start);
  char *part = (char *)malloc(len + 1);
  if (!part) return;
  memcpy(part, start, len);
  part[len] = '\0';
  if (*count == cap) {
    int ncap = cap * 2;
    char **np = (char **)realloc(*parts, (size_t)ncap * sizeof(char *));
    if (!np) { free(part); return; }
    *parts = np;
    cap = ncap;
  }
  (*parts)[(*count)++] = part;
}

void CompAppendUnionDetails(char *buf, size_t bufsize, const char *expected) {
  if (!expected)
    return;
  char expclean[256];
  strncpy(expclean, expected, sizeof(expclean) - 1);
  expclean[sizeof(expclean) - 1] = '\0';

  char **parts = NULL;
  int count = 0;
  SplitTypeTopLevel(expclean, '|', &parts, &count);
  if (count > 1) {
    char listbuf[256] = "";
    for (int i = 0; i < count; i++) {
      char *brace = strchr(parts[i], '{');
      if (brace)
        *brace = '\0';

      strncat(listbuf, parts[i], sizeof(listbuf) - strlen(listbuf) - 1);
      if (i + 1 < count) {
        strncat(listbuf, ", ", sizeof(listbuf) - strlen(listbuf) - 1);
      }
      free(parts[i]);
    }
    free(parts);
    size_t len = strlen(buf);
    snprintf(buf + len, bufsize - len, " (valid types: %s)", listbuf);
  } else {
    if (count > 0) {
      free(parts[0]);
      free(parts);
    }
  }
}

void CompWarning(Compiler *c, int line, const char *msg) {
  fprintf(stderr, "Compiler warning on line %d: %s\n", line, msg);
}

void CompSubstituteVarWithConst(Node *node, const char *varname,
                                Node *valnode) {
  if (!node || !valnode)
    return;
  if (node->type == NIDENT && strcmp(node->sval, varname) == 0) {
    free(node->sval);
    node->type = valnode->type;
    if (valnode->type == NINT) {
      node->ival = valnode->ival;
    } else if (valnode->type == NFLOAT) {
      node->fval = valnode->fval;
    } else if (valnode->type == NBOOL) {
      node->ival = valnode->ival;
    } else if (valnode->type == NSTR) {
      node->sval = strdup(valnode->sval);
    }
    return;
  }
  switch (node->type) {
  case NBINOP:
    CompSubstituteVarWithConst(node->binop.left, varname, valnode);
    CompSubstituteVarWithConst(node->binop.right, varname, valnode);
    break;
  case NUNOP:
    CompSubstituteVarWithConst(node->unop.operand, varname, valnode);
    break;
  case NTERNARY:
    CompSubstituteVarWithConst(node->ternary.cond, varname, valnode);
    CompSubstituteVarWithConst(node->ternary.tval, varname, valnode);
    CompSubstituteVarWithConst(node->ternary.fval, varname, valnode);
    break;
  case NCAST:
    CompSubstituteVarWithConst(node->cast.expr, varname, valnode);
    break;
  case NARRLIT:
    for (int i = 0; i < node->arrlit.count; i++) {
      CompSubstituteVarWithConst(node->arrlit.elems[i], varname, valnode);
    }
    break;
  case NCALL:
    CompSubstituteVarWithConst(node->call.callee, varname, valnode);
    for (int i = 0; i < node->call.argc; i++) {
      CompSubstituteVarWithConst(node->call.args[i], varname, valnode);
    }
    break;
  case NMEMBER:
    CompSubstituteVarWithConst(node->member.obj, varname, valnode);
    break;
  case NINDEX:
    CompSubstituteVarWithConst(node->index.arr, varname, valnode);
    CompSubstituteVarWithConst(node->index.idx, varname, valnode);
    break;
  default:
    break;
  }
}

int StypePredNodeEq(const Node *a, const char *va, const Node *b, const char *vb) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (a->type != b->type) return 0;
    switch (a->type) {
        case NINT:   return a->ival == b->ival;
        case NFLOAT: return a->fval == b->fval;
        case NBOOL:  return a->ival == b->ival;
        case NNULL:  return 1;
        case NSTR:
            return (a->sval && b->sval) ? (strcmp(a->sval, b->sval) == 0) : (a->sval == b->sval);
        case NIDENT: {
            if (!a->sval || !b->sval) return a->sval == b->sval;
            int a_is_var = (va && *va && strcmp(a->sval, va) == 0);
            int b_is_var = (vb && *vb && strcmp(b->sval, vb) == 0);
            if (a_is_var && b_is_var) return 1;
            if (a_is_var || b_is_var) return 0;
            return strcmp(a->sval, b->sval) == 0;
        }
        case NUNOP:
            return (a->unop.op && b->unop.op && strcmp(a->unop.op, b->unop.op) == 0) &&
                   StypePredNodeEq(a->unop.operand, va, b->unop.operand, vb);
        case NBINOP:
            return (a->binop.op && b->binop.op && strcmp(a->binop.op, b->binop.op) == 0) &&
                   StypePredNodeEq(a->binop.left, va, b->binop.left, vb) &&
                   StypePredNodeEq(a->binop.right, va, b->binop.right, vb);
        case NCALL:
            if (!StypePredNodeEq(a->call.callee, va, b->call.callee, vb)) return 0;
            if (a->call.argc != b->call.argc) return 0;
            for (int i = 0; i < a->call.argc; i++) {
                if (!StypePredNodeEq(a->call.args[i], va, b->call.args[i], vb)) return 0;
            }
            return 1;
        default:
            return 0;
    }
}

static int StypePredContains(const Node *hay, const char *vhay, const Node *needle, const char *vneedle) {
    if (!hay || !needle) return 0;
    if (hay->type == NBINOP && hay->binop.op && strcmp(hay->binop.op, "&&") == 0) {
        if (StypePredContains(hay->binop.left, vhay, needle, vneedle)) return 1;
        if (StypePredContains(hay->binop.right, vhay, needle, vneedle)) return 1;
    }
    return StypePredNodeEq(hay, vhay, needle, vneedle);
}

static int StypeEvalConstNum(const Node *n, double *out) {
    if (!n || !out) return 0;
    if (n->type == NINT) { *out = (double)n->ival; return 1; }
    if (n->type == NFLOAT) { *out = n->fval; return 1; }
    if (n->type == NUNOP && n->unop.op) {
        double sub = 0.0;
        if (!StypeEvalConstNum(n->unop.operand, &sub)) return 0;
        if (strcmp(n->unop.op, "-") == 0) { *out = -sub; return 1; }
        if (strcmp(n->unop.op, "+") == 0) { *out = sub; return 1; }
    }
    if (n->type == NBINOP && n->binop.op) {
        double l = 0.0, r = 0.0;
        if (!StypeEvalConstNum(n->binop.left, &l) || !StypeEvalConstNum(n->binop.right, &r)) return 0;
        if (strcmp(n->binop.op, "+") == 0) { *out = l + r; return 1; }
        if (strcmp(n->binop.op, "-") == 0) { *out = l - r; return 1; }
        if (strcmp(n->binop.op, "*") == 0) { *out = l * r; return 1; }
        if (strcmp(n->binop.op, "/") == 0 && r != 0.0) { *out = l / r; return 1; }
    }
    return 0;
}

typedef struct {
    int has_lo, lo_inc;
    double lo;
    int has_hi, hi_inc;
    double hi;
    int has_eq;
    double eq_val;
    int has_neq;
    double neq_vals[16];
    int neq_count;
    int only_simple_bounds;
} StypeRefDomain;

static void StypeExtractDomainRec(const Node *n, const char *var, StypeRefDomain *dom) {
    if (!n || !dom) { if (dom) dom->only_simple_bounds = 0; return; }
    if (n->type == NBINOP && n->binop.op && strcmp(n->binop.op, "&&") == 0) {
        StypeExtractDomainRec(n->binop.left, var, dom);
        StypeExtractDomainRec(n->binop.right, var, dom);
        return;
    }
    if (n->type == NBINOP && n->binop.op) {
        const char *op = n->binop.op;
        const Node *l = n->binop.left;
        const Node *r = n->binop.right;
        double val = 0.0;
        char norm_op[8] = "";
        if (l && l->type == NIDENT && l->sval && var && strcmp(l->sval, var) == 0 && StypeEvalConstNum(r, &val)) {
            snprintf(norm_op, sizeof(norm_op), "%s", op);
        } else if (r && r->type == NIDENT && r->sval && var && strcmp(r->sval, var) == 0 && StypeEvalConstNum(l, &val)) {
            if (strcmp(op, "<") == 0) snprintf(norm_op, sizeof(norm_op), ">");
            else if (strcmp(op, "<=") == 0) snprintf(norm_op, sizeof(norm_op), ">=");
            else if (strcmp(op, ">") == 0) snprintf(norm_op, sizeof(norm_op), "<");
            else if (strcmp(op, ">=") == 0) snprintf(norm_op, sizeof(norm_op), "<=");
            else snprintf(norm_op, sizeof(norm_op), "%s", op);
        }
        if (norm_op[0]) {
            if (strcmp(norm_op, ">") == 0) {
                if (!dom->has_lo || val > dom->lo || (val == dom->lo && dom->lo_inc)) {
                    dom->has_lo = 1; dom->lo = val; dom->lo_inc = 0;
                }
                return;
            } else if (strcmp(norm_op, ">=") == 0) {
                if (!dom->has_lo || val > dom->lo) {
                    dom->has_lo = 1; dom->lo = val; dom->lo_inc = 1;
                }
                return;
            } else if (strcmp(norm_op, "<") == 0) {
                if (!dom->has_hi || val < dom->hi || (val == dom->hi && dom->hi_inc)) {
                    dom->has_hi = 1; dom->hi = val; dom->hi_inc = 0;
                }
                return;
            } else if (strcmp(norm_op, "<=") == 0) {
                if (!dom->has_hi || val < dom->hi) {
                    dom->has_hi = 1; dom->hi = val; dom->hi_inc = 1;
                }
                return;
            } else if (strcmp(norm_op, "==") == 0) {
                dom->has_eq = 1; dom->eq_val = val;
                if (!dom->has_lo || val > dom->lo) { dom->has_lo = 1; dom->lo = val; dom->lo_inc = 1; }
                if (!dom->has_hi || val < dom->hi) { dom->has_hi = 1; dom->hi = val; dom->hi_inc = 1; }
                return;
            } else if (strcmp(norm_op, "!=") == 0) {
                dom->has_neq = 1;
                if (dom->neq_count < 16) dom->neq_vals[dom->neq_count++] = val;
                else dom->only_simple_bounds = 0;
                return;
            }
        }
    }
    dom->only_simple_bounds = 0;
}

static int StypeDomainImplies(const StypeRefDomain *act, const StypeRefDomain *exp) {
    if (!exp->only_simple_bounds) return 0;
    if (exp->has_lo) {
        if (!act->has_lo) return 0;
        if (act->lo < exp->lo) return 0;
        if (act->lo == exp->lo && !exp->lo_inc && act->lo_inc) return 0;
    }
    if (exp->has_hi) {
        if (!act->has_hi) return 0;
        if (act->hi > exp->hi) return 0;
        if (act->hi == exp->hi && !exp->hi_inc && act->hi_inc) return 0;
    }
    if (exp->has_eq) {
        int eq_ok = (act->has_eq && act->eq_val == exp->eq_val) ||
                    (act->has_lo && act->has_hi && act->lo_inc && act->hi_inc &&
                     act->lo == exp->eq_val && act->hi == exp->eq_val);
        if (!eq_ok) return 0;
    }
    for (int i = 0; i < exp->neq_count; i++) {
        double v = exp->neq_vals[i];
        int excluded = 0;
        if (act->has_lo && (act->lo > v || (act->lo == v && !act->lo_inc))) excluded = 1;
        if (act->has_hi && (act->hi < v || (act->hi == v && !act->hi_inc))) excluded = 1;
        for (int j = 0; j < act->neq_count && !excluded; j++) {
            if (act->neq_vals[j] == v) excluded = 1;
        }
        if (!excluded) return 0;
    }
    return 1;
}

static int StypeCheckExpConjunct(const Node *ec, const char *exp_var, const SType *actual, const StypeRefDomain *act_dom) {
    if (!ec) return 1;
    if (ec->type == NBINOP && ec->binop.op && strcmp(ec->binop.op, "&&") == 0) {
        return StypeCheckExpConjunct(ec->binop.left, exp_var, actual, act_dom) &&
               StypeCheckExpConjunct(ec->binop.right, exp_var, actual, act_dom);
    }
    if (actual->ref_pred && StypePredContains(actual->ref_pred, actual->ref_var, ec, exp_var)) {
        return 1;
    }
    StypeRefDomain exp_dom;
    memset(&exp_dom, 0, sizeof(exp_dom));
    exp_dom.only_simple_bounds = 1;
    StypeExtractDomainRec(ec, exp_var, &exp_dom);
    if (exp_dom.only_simple_bounds && StypeDomainImplies(act_dom, &exp_dom)) {
        return 1;
    }
    return 0;
}

int StypeCheckRefSubsumption(const SType *expected, const SType *actual) {
    if (!expected || expected->kind != STYPE_REFINEMENT) return 1;
    if (!actual || actual->kind != STYPE_REFINEMENT) return 0;
    if (!expected->ref_pred) return 1;
    if (!actual->ref_pred) return 0;
    if (StypePredNodeEq(expected->ref_pred, expected->ref_var, actual->ref_pred, actual->ref_var)) {
        return 1;
    }
    StypeRefDomain act_dom;
    memset(&act_dom, 0, sizeof(act_dom));
    act_dom.only_simple_bounds = 1;
    StypeExtractDomainRec(actual->ref_pred, actual->ref_var, &act_dom);
    return StypeCheckExpConjunct(expected->ref_pred, expected->ref_var, actual, &act_dom);
}

SType *StypeMakeRefinement(Compiler *c, SType *base, const char *var, const char *cond_str, struct Node *pred_ast) {
    if (!c) {
        if (pred_ast) NodeFree(pred_ast);
        return base;
    }
    if (!base) base = StypeInternGet(c, STYPE_UNKNOWN, "any");
    const char *vname = (var && *var) ? var : "x";
    const char *cstr = (cond_str && *cond_str) ? cond_str : "";
    char bname[64];
    StypeName(base, bname, sizeof(bname));
    char key[128];
    snprintf(key, sizeof(key), "%.44s{%.24s:%.55s}", bname, vname, cstr);
    unsigned int idx = TyperHashSType(STYPE_REFINEMENT, key);
    for (SType *t = c->stype_intern[idx]; t; t = t->next_bucket) {
        if (t->kind == STYPE_REFINEMENT && strcmp(t->name, key) == 0 &&
            t->inner == base && strcmp(t->ref_var, vname) == 0 &&
            strcmp(t->ref_src ? t->ref_src : "", cstr) == 0) {
            if (pred_ast) NodeFree(pred_ast);
            return t;
        }
    }
    if (!pred_ast && cstr[0] && !strchr(cstr, '?')) {
        int parseerr = 0;
        pred_ast = ParseExpr(cstr, &parseerr);
        if (parseerr && pred_ast) { NodeFree(pred_ast); pred_ast = NULL; }
    }
    if (pred_ast) pred_ast = NodeOpt(pred_ast);
    SType *t = TyperAllocSType(c, STYPE_REFINEMENT);
    t->inner = base;
    t->is_copy = base->is_copy;
    snprintf(t->name, sizeof(t->name), "%.127s", key);
    snprintf(t->ref_var, sizeof(t->ref_var), "%.63s", vname);
    t->ref_src = cstr[0] ? strdup(cstr) : NULL;
    t->ref_pred = pred_ast;
    t->next_bucket = c->stype_intern[idx];
    c->stype_intern[idx] = t;
    return t;
}


int CompIsRefType(Compiler *c, const char *typename) {
  if (!typename || !*typename)
    return 0;
  if (c) {
    SType *st = StypeResolve(c, typename);
    if (st)
      return st->kind == STYPE_REFINEMENT;
  }
  return strchr(typename, '{') != NULL;
}

const char *CompRefBaseType(Compiler *c, const char *typename, char *buf,
                            size_t bufsize) {
  if (!buf || bufsize == 0)
    return "";
  buf[0] = '\0';
  if (!typename || !*typename)
    return buf;
  if (c) {
    SType *st = StypeResolve(c, typename);
    while (st && (st->kind == STYPE_REFINEMENT || st->kind == STYPE_REF ||
                  st->kind == STYPE_MUTREF || st->kind == STYPE_PTR) && st->inner)
      st = st->inner;
    if (st && st->name[0]) {
      CompSafeCopy(buf, bufsize, st->name);
      return buf;
    }
  }
  const char *p = typename;
  for (;;) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '&') {
      p++;
      while (*p == ' ' || *p == '\t') p++;
      if (strncmp(p, "mut", 3) == 0 && (p[3] == ' ' || p[3] == '\t')) p += 3;
      continue;
    }
    if (*p == '*') {
      p++;
      while (*p == ' ' || *p == '\t') p++;
      if (strncmp(p, "mut", 3) == 0 && (p[3] == ' ' || p[3] == '\t')) p += 3;
      else if (strncmp(p, "const", 5) == 0 && (p[5] == ' ' || p[5] == '\t')) p += 5;
      continue;
    }
    break;
  }
  while (*p == ' ' || *p == '\t') p++;
  CompSafeCopy(buf, bufsize, p);
  char *brace = strchr(buf, '{');
  if (brace)
    *brace = '\0';
  size_t bl = strlen(buf);
  while (bl > 0 && (buf[bl - 1] == ' ' || buf[bl - 1] == '\t')) buf[--bl] = '\0';
  return buf;
}

int CompParseRefParts(const char *typename, char *basetype, char *varname,
                      char *condstr);

int CompParseRefParts(const char *typename, char *basetype, char *varname,
                      char *condstr) {
  if (!typename)
    return 0;
  const char *brace = strchr(typename, '{');
  if (!brace)
    return 0;
  int baselen = (int)(brace - typename);
  if (baselen >= 128)
    baselen = 127;
  strncpy(basetype, typename, baselen);
  basetype[baselen] = '\0';
  const char *start = brace + 1;
  const char *sep = strchr(start, ':');
  if (!sep)
    sep = strchr(start, '|');
  if (!sep)
    return 0;
  int varlen = (int)(sep - start);
  if (varlen >= 128)
    varlen = 127;
  strncpy(varname, start, varlen);
  varname[varlen] = '\0';
  const char *condstart = sep + 1;
  int len = (int)strlen(condstart);
  if (len > 0 && condstart[len - 1] == '}')
    len--;
  if (len >= 512)
    len = 511;
  strncpy(condstr, condstart, len);
  condstr[len] = '\0';
  return 1;
}

static int ResolveRefAst(Compiler *c, const char *typename, char *varname_out,
                         size_t var_sz, const char **condstr_out, char *condbuf,
                         size_t cond_sz, Node **ast_out) {
  SType *rst = c ? StypeResolve(c, typename) : NULL;
  if (rst && rst->kind == STYPE_REFINEMENT && rst->ref_pred) {
    CompSafeCopy(varname_out, var_sz, rst->ref_var[0] ? rst->ref_var : "x");
    *condstr_out = rst->ref_src ? rst->ref_src : "true";
    *ast_out = NodeCopy(rst->ref_pred);
    return 1;
  }
  char basetype[128], varname[128], condstr[512];
  if (!CompParseRefParts(typename, basetype, varname, condstr))
    return 0;
  char *condptr = condstr;
  while (*condptr == ' ' || *condptr == '\t')
    condptr++;
  int clen = (int)strlen(condptr);
  while (clen > 0 && (condptr[clen - 1] == ' ' || condptr[clen - 1] == '\t'))
    condptr[--clen] = '\0';
  int parseerr = 0;
  Node *condast = ParseExpr(condptr, &parseerr);
  if (parseerr || !condast) {
    if (condast)
      NodeFree(condast);
    return -1;
  }
  CompSafeCopy(varname_out, var_sz, varname);
  CompSafeCopy(condbuf, cond_sz, condptr);
  *condstr_out = condbuf;
  *ast_out = condast;
  return 1;
}

void CompChkRefConst(Compiler *c, const char *typename, int line,
                     Node *valnode) {
  char varname[128], condbuf[512];
  const char *condptr = NULL;
  Node *condast = NULL;
  if (ResolveRefAst(c, typename, varname, sizeof(varname), &condptr, condbuf,
                    sizeof(condbuf), &condast) <= 0) {
    return;
  }
  if (valnode) {
    Node *folded = NodeOpt(NodeCopy(valnode));
    if (folded && (folded->type == NINT || folded->type == NFLOAT ||
                   folded->type == NBOOL || folded->type == NSTR)) {
      Node *condastcopy = NodeCopy(condast);
      CompSubstituteVarWithConst(condastcopy, varname, folded);
      Node *optimized = NodeOpt(condastcopy);
      if (optimized->type == NBOOL) {
        if (!optimized->ival) {
          char errmsg[1024];
          snprintf(
              errmsg, sizeof(errmsg),
              "TypeError: value does not satisfy refinement condition '%s'",
              condptr);
          CompError(c, line, errmsg);
        }
      }
      NodeFree(optimized);
    }
    if (folded)
      NodeFree(folded);
  }
  NodeFree(condast);
}

void CompEmitRefCheck(Compiler *c, const char *typename, int line,
                      Node *valnode) {
  char varname[128], condbuf[512];
  const char *condptr = NULL;
  Node *condast = NULL;
  int rstat = ResolveRefAst(c, typename, varname, sizeof(varname), &condptr,
                            condbuf, sizeof(condbuf), &condast);
  if (rstat == 0)
    return;
  if (rstat < 0 || !condast) {
    CompError(c, line, "Failed to parse refinement type condition");
    return;
  }

  if (valnode) {
    Node *folded = NodeOpt(NodeCopy(valnode));
    if (folded && (folded->type == NINT || folded->type == NFLOAT ||
                   folded->type == NBOOL || folded->type == NSTR)) {
      Node *condastcopy = NodeCopy(condast);
      CompSubstituteVarWithConst(condastcopy, varname, folded);
      Node *optimized = NodeOpt(condastcopy);
      if (optimized->type == NBOOL) {
        if (!optimized->ival) {
          char errmsg[1024];
          snprintf(
              errmsg, sizeof(errmsg),
              "TypeError: value does not satisfy refinement condition '%s'",
              condptr);
          CompError(c, line, errmsg);
        }
        NodeFree(optimized);
        NodeFree(condast);
        NodeFree(folded);
        return;
      }
      NodeFree(optimized);
    }
    if (folded)
      NodeFree(folded);
  }

  Chunk *ch = &c->current->chunk;
  ChunkWrite(ch, OPDUP, line);
  c->current->scopedepth++;
  int slot = CompAddLocal(c, varname, 0);
  c->current->scopedepth--;
  if (slot < 0) {
    ChunkWrite(ch, OPPOP, line);
    NodeFree(condast);
    return;
  }
  ChunkWrite(ch, OPSTORE, line);
  ChunkWriteU16(ch, (uint16_t)slot, line);

  CompEmitExpr(c, condast);
  NodeFree(condast);
  int jumpiffalse = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
  int skipthrow = ChunkEmitJump(ch, OPJUMP, line);
  ChunkPatchJump(ch, jumpiffalse);
  char errmsg[1024];
  snprintf(
      errmsg, sizeof(errmsg),
      "DependentTypeError: value does not satisfy refinement condition '%s'",
      condptr);
  int msgsid = AddStr(c, errmsg);
  ChunkWrite(ch, OPPUSHSTR, line);
  ChunkWriteU16(ch, (uint16_t)msgsid, line);
  ChunkWrite(ch, OPTHROW, line);
  ChunkPatchJump(ch, skipthrow);
  c->current->localcount--;
}

int CompMatchClosingDelim(const char *s, size_t open_pos, char open_ch,
                          char close_ch) {
  if (!s || s[open_pos] != open_ch) return -1;
  int ad = 0, pd = 0, bd = 0, kd = 0;
  for (size_t i = open_pos; s[i]; i++) {
    char ch = s[i];
    if (ch == '<') ad++;
    else if (ch == '>' && ad > 0) ad--;
    else if (ch == '(') pd++;
    else if (ch == ')' && pd > 0) pd--;
    else if (ch == '[') bd++;
    else if (ch == ']' && bd > 0) bd--;
    else if (ch == '{') kd++;
    else if (ch == '}' && kd > 0) kd--;
    if (i > open_pos && ch == close_ch && ad == 0 && pd == 0 && bd == 0 && kd == 0) {
      return (int)i;
    }
  }
  return -1;
}

static void TrimSpaceRange(const char *s, size_t *start_out, size_t *end_out) {
  size_t a = *start_out, b = *end_out;
  while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
  *start_out = a;
  *end_out = b;
}

static int ExtractTypeBindingDepth(const char *pat, const char *conc,
                                   const char *param, char *out,
                                   size_t out_cap, int depth) {
  if (!pat || !conc || !param || !out || out_cap == 0 || depth > 32) return 0;
  size_t ps = 0, pe = strlen(pat);
  size_t cs = 0, ce = strlen(conc);
  TrimSpaceRange(pat, &ps, &pe);
  TrimSpaceRange(conc, &cs, &ce);
  size_t plen = pe - ps, clen = ce - cs;
  if (plen == 0 || clen == 0) return 0;

  if (strlen(param) == plen && strncmp(pat + ps, param, plen) == 0) {
    if (clen >= out_cap) clen = out_cap - 1;
    memcpy(out, conc + cs, clen);
    out[clen] = '\0';
    return 1;
  }
  if (pat[ps] == '&' && conc[cs] == '&') {
    ps++; cs++;
    TrimSpaceRange(pat, &ps, &pe);
    TrimSpaceRange(conc, &cs, &ce);
    int pm = (pe - ps >= 3 && strncmp(pat + ps, "mut", 3) == 0 &&
              (pat[ps + 3] == ' ' || pat[ps + 3] == '\t'));
    int cm = (ce - cs >= 3 && strncmp(conc + cs, "mut", 3) == 0 &&
              (conc[cs + 3] == ' ' || conc[cs + 3] == '\t'));
    if (pm != cm) return 0;
    if (pm) { ps += 3; cs += 3; }
    char pb[256], cb[256];
    snprintf(pb, sizeof(pb), "%.*s", (int)(pe - ps), pat + ps);
    snprintf(cb, sizeof(cb), "%.*s", (int)(ce - cs), conc + cs);
    return ExtractTypeBindingDepth(pb, cb, param, out, out_cap, depth + 1);
  }
  if (pat[ps] == '[' && conc[cs] == '[' && pat[pe - 1] == ']' && conc[ce - 1] == ']') {
    const char *psemi = NULL, *csemi = NULL;
    int pd = 0, ad = 0, bd = 0;
    for (size_t i = ps + 1; i + 1 < pe; i++) {
      if (pat[i] == '<') ad++; else if (pat[i] == '>' && ad > 0) ad--;
      else if (pat[i] == '(') pd++; else if (pat[i] == ')' && pd > 0) pd--;
      else if (pat[i] == '[') bd++; else if (pat[i] == ']' && bd > 0) bd--;
      else if (pat[i] == ';' && ad == 0 && pd == 0 && bd == 0) { psemi = pat + i; break; }
    }
    pd = ad = bd = 0;
    for (size_t i = cs + 1; i + 1 < ce; i++) {
      if (conc[i] == '<') ad++; else if (conc[i] == '>' && ad > 0) ad--;
      else if (conc[i] == '(') pd++; else if (conc[i] == ')' && pd > 0) pd--;
      else if (conc[i] == '[') bd++; else if (conc[i] == ']' && bd > 0) bd--;
      else if (conc[i] == ';' && ad == 0 && pd == 0 && bd == 0) { csemi = conc + i; break; }
    }
    size_t p_end = psemi ? (size_t)(psemi - pat) : (pe - 1);
    size_t c_end = csemi ? (size_t)(csemi - conc) : (ce - 1);
    char pb[256], cb[256];
    snprintf(pb, sizeof(pb), "%.*s", (int)(p_end - (ps + 1)), pat + ps + 1);
    snprintf(cb, sizeof(cb), "%.*s", (int)(c_end - (cs + 1)), conc + cs + 1);
    return ExtractTypeBindingDepth(pb, cb, param, out, out_cap, depth + 1);
  }
  if (pat[ps] == '(' && conc[cs] == '(' && pat[pe - 1] == ')' && conc[ce - 1] == ')') {
    char pb[256], cb[256];
    snprintf(pb, sizeof(pb), "%.*s", (int)(pe - ps - 2), pat + ps + 1);
    snprintf(cb, sizeof(cb), "%.*s", (int)(ce - cs - 2), conc + cs + 1);
    char **pp = NULL, **cp = NULL;
    int pc = 0, cc = 0, found = 0;
    SplitTypeTopLevel(pb, ',', &pp, &pc);
    SplitTypeTopLevel(cb, ',', &cp, &cc);
    for (int i = 0; i < pc && i < cc && !found; i++) {
      found = ExtractTypeBindingDepth(pp[i], cp[i], param, out, out_cap, depth + 1);
    }
    for (int i = 0; i < pc; i++) free(pp[i]);
    free(pp);
    for (int i = 0; i < cc; i++) free(cp[i]);
    free(cp);
    return found;
  }
  const char *plt = memchr(pat + ps, '<', plen);
  const char *clt = memchr(conc + cs, '<', clen);
  if (plt && clt && pat[pe - 1] == '>' && conc[ce - 1] == '>') {
    size_t pbase = (size_t)(plt - (pat + ps));
    size_t cbase = (size_t)(clt - (conc + cs));
    if (pbase == cbase && strncmp(pat + ps, conc + cs, pbase) == 0) {
      size_t pin_len = (size_t)((pat + pe - 1) - (plt + 1));
      size_t cin_len = (size_t)((conc + ce - 1) - (clt + 1));
      char pb[256], cb[256];
      snprintf(pb, sizeof(pb), "%.*s", (int)pin_len, plt + 1);
      snprintf(cb, sizeof(cb), "%.*s", (int)cin_len, clt + 1);
      char **pp = NULL, **cp = NULL;
      int pc = 0, cc = 0, found = 0;
      SplitTypeTopLevel(pb, ',', &pp, &pc);
      SplitTypeTopLevel(cb, ',', &cp, &cc);
      for (int i = 0; i < pc && i < cc && !found; i++) {
        found = ExtractTypeBindingDepth(pp[i], cp[i], param, out, out_cap, depth + 1);
      }
      for (int i = 0; i < pc; i++) free(pp[i]);
      free(pp);
      for (int i = 0; i < cc; i++) free(cp[i]);
      free(cp);
      return found;
    }
  }
  return 0;
}

int CompExtractTypeParamBinding(const char *pattern, const char *concrete,
                                const char *param, char *out, size_t out_cap) {
  return ExtractTypeBindingDepth(pattern, concrete, param, out, out_cap, 0);
}

static int ParseFnTypeParts(const char *fntype, char ***params, int *paramcount,
                            char **ret) {
  *params = NULL;
  *paramcount = 0;
  *ret = NULL;
  if (!fntype || strncmp(fntype, "fn(", 3) != 0)
    return 0;
  const char *p = fntype + 3;
  int cap = 4;
  *params = (char **)malloc((size_t)cap * sizeof(char *));
  if (!*params) return 0;
  int depth = 0;
  const char *start = p;
  while (*p) {
    if (*p == '<' || *p == '(' || *p == '[')
      depth++;
    else if (*p == '>' || *p == ')' || *p == ']')
      depth--;

    if (depth < 0) {
      break;
    }
    if (*p == ',' && depth == 0) {
      size_t len = (size_t)(p - start);
      char *part = (char *)malloc(len + 1);
      if (!part) goto oom;
      memcpy(part, start, len);
      part[len] = '\0';
      if (*paramcount == cap) {
        int ncap = cap * 2;
        char **np = (char **)realloc(*params, (size_t)ncap * sizeof(char *));
        if (!np) { free(part); goto oom; }
        *params = np;
        cap = ncap;
      }
      (*params)[(*paramcount)++] = part;
      start = p + 1;
    }
    p++;
  }
  if (p > start) {
    size_t len = (size_t)(p - start);
    char *part = (char *)malloc(len + 1);
    if (!part) goto oom;
    memcpy(part, start, len);
    part[len] = '\0';
    if (*paramcount == cap) {
      int ncap = cap * 2;
      char **np = (char **)realloc(*params, (size_t)ncap * sizeof(char *));
      if (!np) { free(part); goto oom; }
      *params = np;
      cap = ncap;
    }
    (*params)[(*paramcount)++] = part;
  }

  if (*p == ')')
    p++;
  if (strncmp(p, "->", 2) == 0) {
    *ret = strdup(p + 2);
  } else {
    *ret = strdup("void");
  }
  if (!*ret) goto oom;
  return 1;

oom:
  for (int i = 0; i < *paramcount; i++) free((*params)[i]);
  free(*params);
  *params = NULL;
  *paramcount = 0;
  return 0;
}

static void ParseGenericArgs(const char *typename, char ***args,
                             int *argcount) {
  *args = NULL;
  *argcount = 0;
  if (!typename) return;
  const char *start = strchr(typename, '<');
  if (!start) return;
  int close_idx = CompMatchClosingDelim(typename, (size_t)(start - typename), '<', '>');
  if (close_idx <= (int)(start - typename) + 1) return;
  const char *end = typename + close_idx;
  start++;
  size_t len = (size_t)(end - start);
  char *inner = (char *)malloc(len + 1);
  if (!inner) return;
  memcpy(inner, start, len);
  inner[len] = '\0';
  SplitTypeTopLevel(inner, ',', args, argcount);
  free(inner);
}

static const char *CompResolveTypeDepth(Compiler *c, const char *typename, int depth) {
  if (!typename || depth > 32)
    return typename;
  const char *lt = strchr(typename, '<');
  if (lt) {
    int close_idx = CompMatchClosingDelim(typename, (size_t)(lt - typename), '<', '>');
    if (close_idx > 0 && typename[close_idx + 1] == '\0') {
      char base[128];
      size_t len = (size_t)(lt - typename);
      if (len >= 128) len = 127;
      memcpy(base, typename, len);
      base[len] = '\0';
      for (int i = 0; i < c->aliascount; i++) {
        if (strcmp(c->aliases[i].name, base) == 0) {
          char **targs = NULL;
          int tc = 0;
          ParseGenericArgs(typename, &targs, &tc);
          char *target = CompSubstTypeParams(c->aliases[i].target, c->aliases[i].tparams,
                                             c->aliases[i].tpc, targs, tc);
          const char *res = target ? CompResolveTypeDepth(c, target, depth + 1) : typename;
          int sid = AddStr(c, res);
          free(target);
          for (int k = 0; k < tc; k++) free(targs[k]);
          free(targs);
          return (c->strpool && sid >= 0 && sid < c->strcount) ? c->strpool[sid] : typename;
        }
      }
    }
  }
  for (int i = 0; i < c->aliascount; i++) {
    if (strcmp(c->aliases[i].name, typename) == 0) {
      if (c->aliases[i].isopaque) {
        return typename;
      }
      return CompResolveTypeDepth(c, c->aliases[i].target, depth + 1);
    }
  }
  return typename;
}

const char *CompResolveType(Compiler *c, const char *typename) {
  return CompResolveTypeDepth(c, typename, 0);
}

int CompTypeNameMatches(const char *t1, const char *t2) {
  if (!t1 || !t2)
    return 0;
  if (strcmp(t1, t2) == 0)
    return 1;
  if (strcmp(CompCanonicalPrimitiveType(t1), CompCanonicalPrimitiveType(t2)) ==
      0)
    return 1;
  const char *p1 = strrchr(t1, ':');
  p1 = p1 ? p1 + 1 : t1;
  const char *p2 = strrchr(t2, ':');
  p2 = p2 ? p2 + 1 : t2;
  return strcmp(p1, p2) == 0;
}

static int TypesCompatibleInternal(Compiler *c, const char *expected,
                                   const char *actual) {
  expected = CompResolveType(c, expected);
  actual = CompResolveType(c, actual);
  if (!expected || expected[0] == '\0' || strcmp(expected, "any") == 0)
    return 1;
  if (!actual || actual[0] == '\0' || strcmp(actual, "any") == 0)
    return 1;
  if (expected[0] == '$' || actual[0] == '$')
    return 1;
  if (strcmp(actual, "null") == 0)
    return 1;

  if (strcmp(expected, "array") == 0 &&
      (actual[0] == '(' || strncmp(actual, "Array<", 6) == 0 ||
       actual[0] == '['))
    return 1;
  if (strcmp(actual, "array") == 0 &&
      (expected[0] == '(' || strncmp(expected, "Array<", 6) == 0 ||
       expected[0] == '['))
    return 1;
  if ((expected[0] == '[' || !strncmp(expected, "Array<", 6) ||
       !strcmp(expected, "array")) &&
      (actual[0] == '[' || !strncmp(actual, "Array<", 6) ||
       !strcmp(actual, "array")))
    return 1;

  if (!strchr(expected, '|') && !strchr(actual, '|') &&
      !strchr(expected, '&') && !strchr(actual, '&')) {
    const char *exp_ang = strchr(expected, '<');
    const char *act_ang = strchr(actual, '<');
    if (exp_ang && !act_ang) {
      size_t blen = (size_t)(exp_ang - expected);
      while (blen > 0 &&
             (expected[blen - 1] == ' ' || expected[blen - 1] == '\t'))
        blen--;
      char *base = (char *)malloc(blen + 1);
      if (base) {
        memcpy(base, expected, blen);
        base[blen] = '\0';
        int ok = CompTypeNameMatches(base, actual);
        free(base);
        if (ok)
          return 1;
      }
    } else if (act_ang && !exp_ang) {
      size_t blen = (size_t)(act_ang - actual);
      while (blen > 0 && (actual[blen - 1] == ' ' || actual[blen - 1] == '\t'))
        blen--;
      char *base = (char *)malloc(blen + 1);
      if (base) {
        memcpy(base, actual, blen);
        base[blen] = '\0';
        int ok = CompTypeNameMatches(expected, base);
        free(base);
        if (ok)
          return 1;
      }
    }
  }

  if (expected[0] == '(' && expected[strlen(expected) - 1] == ')' &&
      actual[0] == '(' && actual[strlen(actual) - 1] == ')') {
    size_t explen = strlen(expected);
    size_t actlen = strlen(actual);
    if (explen > 2 && actlen > 2) {
      char *expinner = (char *)malloc(explen - 1);
      char *actinner = (char *)malloc(actlen - 1);
      if (!expinner || !actinner) {
        free(expinner);
        free(actinner);
        return 0;
      }
      memcpy(expinner, expected + 1, explen - 2);
      expinner[explen - 2] = '\0';
      memcpy(actinner, actual + 1, actlen - 2);
      actinner[actlen - 2] = '\0';

      char **expparts = NULL;
      int expcount = 0;
      SplitTypeTopLevel(expinner, ',', &expparts, &expcount);

      char **actparts = NULL;
      int actcount = 0;
      SplitTypeTopLevel(actinner, ',', &actparts, &actcount);
      free(expinner);
      free(actinner);

      int match = 1;
      if (expcount == actcount) {
        for (int i = 0; i < expcount; i++) {
          if (!TypesCompatibleInternal(c, expparts[i], actparts[i])) {
            match = 0;
            break;
          }
        }
      } else {
        match = 0;
      }

      for (int i = 0; i < expcount; i++)
        free(expparts[i]);
      free(expparts);
      for (int i = 0; i < actcount; i++)
        free(actparts[i]);
      free(actparts);

      if (match)
        return 1;
      return 0;
    }
  }

  size_t elen_tot = strlen(expected);
  size_t alen_tot = strlen(actual);
  char *expclean = (char *)malloc(elen_tot + 1);
  char *actclean = (char *)malloc(alen_tot + 1);
  if (!expclean || !actclean) {
    free(expclean);
    free(actclean);
    return 0;
  }
  memcpy(expclean, expected, elen_tot + 1);
  char *brace = strchr(expclean, '{');
  if (brace)
    *brace = '\0';

  memcpy(actclean, actual, alen_tot + 1);
  brace = strchr(actclean, '{');
  if (brace)
    *brace = '\0';

  size_t mcap_e = strlen(expclean) + 64;
  size_t mcap_a = strlen(actclean) + 64;
  char *expmangled = (char *)malloc(mcap_e);
  char *actmangled = (char *)malloc(mcap_a);
  if (!expmangled || !actmangled) {
    free(expclean);
    free(actclean);
    free(expmangled);
    free(actmangled);
    return 0;
  }
  CompMangleTypeName(expclean, expmangled, mcap_e);
  CompMangleTypeName(actclean, actmangled, mcap_a);
  free(expclean);
  free(actclean);

  const char *exp_eff = expmangled;
  if (strncmp(exp_eff, "dyn", 3) == 0 && exp_eff[3] >= 'A' && exp_eff[3] <= 'Z')
    exp_eff += 3;
  const char *act_eff = actmangled;
  if (strncmp(act_eff, "dyn", 3) == 0 && act_eff[3] >= 'A' && act_eff[3] <= 'Z')
    act_eff += 3;

  if (CompTypeNameMatches(expmangled, actmangled) ||
      CompTypeNameMatches(exp_eff, act_eff)) {
    free(expmangled);
    free(actmangled);
    return 1;
  }

  for (int i = 0; i < c->enumcount; i++) {
    size_t elen = strlen(c->enums[i].name);
    if ((strncmp(expmangled, c->enums[i].name, elen) == 0 &&
         (expmangled[elen] == '_' || expmangled[elen] == '\0') &&
         strcmp(actmangled, c->enums[i].name) == 0) ||
        (strncmp(actmangled, c->enums[i].name, elen) == 0 &&
         (actmangled[elen] == '_' || actmangled[elen] == '\0') &&
         strcmp(expmangled, c->enums[i].name) == 0)) {
      free(expmangled);
      free(actmangled);
      return 1;
    }
  }

  int result = 0;

  if (strchr(expmangled, '|')) {
    char **parts = NULL;
    int count = 0;
    SplitTypeTopLevel(expmangled, '|', &parts, &count);
    int match = 0;
    for (int i = 0; i < count; i++) {
      if (TypesCompatibleInternal(c, parts[i], actmangled)) {
        match = 1;
        break;
      }
    }
    for (int i = 0; i < count; i++)
      free(parts[i]);
    free(parts);
    if (match) {
      result = 1;
      goto done;
    }
  }

  if (strchr(actmangled, '|')) {
    char **parts = NULL;
    int count = 0;
    SplitTypeTopLevel(actmangled, '|', &parts, &count);
    int allmatch = 1;
    for (int i = 0; i < count; i++) {
      if (!TypesCompatibleInternal(c, expmangled, parts[i])) {
        allmatch = 0;
        break;
      }
    }
    for (int i = 0; i < count; i++)
      free(parts[i]);
    free(parts);
    result = allmatch ? 1 : 0;
    goto done;
  }

  if (strchr(expmangled, '&')) {
    char **parts = NULL;
    int count = 0;
    SplitTypeTopLevel(expmangled, '&', &parts, &count);
    int allmatch = 1;
    for (int i = 0; i < count; i++) {
      if (!TypesCompatibleInternal(c, parts[i], actmangled)) {
        allmatch = 0;
        break;
      }
    }
    for (int i = 0; i < count; i++)
      free(parts[i]);
    free(parts);
    result = allmatch;
    goto done;
  }

  if (strchr(actmangled, '&')) {
    char **parts = NULL;
    int count = 0;
    SplitTypeTopLevel(actmangled, '&', &parts, &count);
    int match = 0;
    for (int i = 0; i < count; i++) {
      if (TypesCompatibleInternal(c, expmangled, parts[i])) {
        match = 1;
        break;
      }
    }
    for (int i = 0; i < count; i++)
      free(parts[i]);
    free(parts);
    if (match) {
      result = 1;
      goto done;
    }
  }

  if (strncmp(expmangled, "fn(", 3) == 0 &&
      strncmp(actmangled, "fn(", 3) == 0) {
    char **expparams = NULL;
    int expparamcount = 0;
    char *expret = NULL;
    char **actparams = NULL;
    int actparamcount = 0;
    char *actret = NULL;

    int expok =
        ParseFnTypeParts(expmangled, &expparams, &expparamcount, &expret);
    int actok =
        ParseFnTypeParts(actmangled, &actparams, &actparamcount, &actret);

    int match = 0;
    if (expok && actok && expparamcount == actparamcount) {
      match = 1;
      for (int i = 0; i < expparamcount; i++) {
        if (!TypesCompatibleInternal(c, actparams[i], expparams[i])) {
          match = 0;
          break;
        }
      }
      if (match) {
        if (!TypesCompatibleInternal(c, expret, actret)) {
          match = 0;
        }
      }
    }

    if (expok) {
      for (int i = 0; i < expparamcount; i++)
        free(expparams[i]);
      free(expparams);
      free(expret);
    }
    if (actok) {
      for (int i = 0; i < actparamcount; i++)
        free(actparams[i]);
      free(actparams);
      free(actret);
    }
    result = match;
    goto done;
  }

  int intfidx = -1;
  for (int i = 0; i < c->interfacecount; i++) {
    if (strcmp(c->interfaces[i].name, expmangled) == 0 ||
        strcmp(c->interfaces[i].name, exp_eff) == 0) {
      intfidx = i;
      break;
    }
  }

  if (intfidx >= 0) {
    int structidx = -1;
    for (int i = 0; i < c->structcount; i++) {
      if (strcmp(c->structs[i].name, actmangled) == 0 ||
          strcmp(c->structs[i].name, act_eff) == 0) {
        structidx = i;
        break;
      }
    }

    if (structidx >= 0) {
      for (int j = 0; j < c->structs[structidx].ic; j++) {
        if (strcmp(c->structs[structidx].interfaces[j], expmangled) == 0 ||
            strcmp(c->structs[structidx].interfaces[j], exp_eff) == 0) {
          result = 1;
          goto done;
        }
      }
      CompilerInterface *intf = &c->interfaces[intfidx];
      CompilerStruct *str = &c->structs[structidx];

      char *resolvedassoc[32] = {NULL};
      for (int i = 0; i < intf->assoccount && i < 32; i++) {
        for (int m = 0; m < intf->count; m++) {
          int foundsf = -1;
          for (int sfield = 0; sfield < str->fc; sfield++) {
            if (strcmp(str->fnames[sfield], intf->fnames[m]) == 0) {
              foundsf = sfield;
              break;
            }
          }
          if (foundsf >= 0) {
            char **sparams = NULL;
            int sparamcount = 0;
            char *sret = NULL;
            if (ParseFnTypeParts(str->ftypes[foundsf], &sparams, &sparamcount,
                                 &sret)) {
              if (strcmp(intf->rettypes[m], intf->assoctypes[i]) == 0) {
                resolvedassoc[i] = strdup(sret);
              }
              for (int k = 0; k < intf->paramcounts[m] && k < sparamcount;
                   k++) {
                if (strcmp(intf->paramtypes[m][k], intf->assoctypes[i]) == 0) {
                  resolvedassoc[i] = strdup(sparams[k]);
                }
              }
              for (int k = 0; k < sparamcount; k++)
                free(sparams[k]);
              free(sparams);
              free(sret);
            }
          }
          if (resolvedassoc[i])
            break;
        }
      }

      int allmethodsok = 1;
      for (int i = 0; i < intf->count; i++) {
        int foundfield = 0;
        for (int j = 0; j < str->fc; j++) {
          if (strcmp(str->fnames[j], intf->fnames[i]) == 0) {
            foundfield = 1;
            char expectedsig[512];
            CompSafeCopy(expectedsig, sizeof(expectedsig), "fn(");
            for (int k = 0; k < intf->paramcounts[i]; k++) {
              const char *ptype = intf->paramtypes[i][k];
              for (int a = 0; a < intf->assoccount && a < 32; a++) {
                if (resolvedassoc[a] &&
                    strcmp(ptype, intf->assoctypes[a]) == 0) {
                  ptype = resolvedassoc[a];
                  break;
                }
              }
              CompSafeCat(expectedsig, sizeof(expectedsig), ptype);
              if (k + 1 < intf->paramcounts[i]) {
                CompSafeCat(expectedsig, sizeof(expectedsig), ",");
              }
            }
            CompSafeCat(expectedsig, sizeof(expectedsig), ")->");
            const char *rtype = intf->rettypes[i];
            for (int a = 0; a < intf->assoccount && a < 32; a++) {
              if (resolvedassoc[a] && strcmp(rtype, intf->assoctypes[a]) == 0) {
                rtype = resolvedassoc[a];
                break;
              }
            }
            CompSafeCat(expectedsig, sizeof(expectedsig), rtype);

            if (!TypesCompatibleInternal(c, expectedsig, str->ftypes[j])) {
              allmethodsok = 0;
            }
            break;
          }
        }
        if (!foundfield) {
          allmethodsok = 0;
        }
        if (!allmethodsok)
          break;
      }

      for (int a = 0; a < intf->assoccount && a < 32; a++) {
        if (resolvedassoc[a])
          free(resolvedassoc[a]);
      }
      result = allmethodsok;
      goto done;
    }
    result = 0;
    goto done;
  }

  result = (strcmp(expmangled, actmangled) == 0);
done:
  free(expmangled);
  free(actmangled);
  return result;
}

int CompTypesCompatibleSType(Compiler *c, SType *expected, SType *actual) {
  return StypeIsCompatible(c, expected, actual);
}

int CompTypesCompatible(Compiler *c, const char *expected, const char *actual) {
  SType *est = c ? StypeResolve(c, expected) : NULL;
  SType *ast = c ? StypeResolve(c, actual) : NULL;
  if (est && ast) {
    if (est->kind == STYPE_REFINEMENT || ast->kind == STYPE_REFINEMENT) {
      return StypeIsCompatible(c, est, ast);
    }
    if (est->kind == STYPE_ARRAY && ast->kind == STYPE_ARRAY) {
      return StypeIsCompatible(c, est, ast);
    }
    if (StypeIsCompatible(c, est, ast))
      return 1;
  }
  expected = CompResolveType(c, expected);
  actual = CompResolveType(c, actual);
  return TypesCompatibleInternal(c, expected, actual);
}
