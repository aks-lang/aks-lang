// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "parser_internal.h"

static Node *ParseStmtInternal(Parser *p);

Node *ParseStmt(Parser *p) {
  if (++p->recursion_depth > PARSER_MAX_RECURSION_DEPTH) {
    if (!p->suppresserrors) {
      fprintf(stderr,
              "Syntax error on line %d: maximum parser recursion depth "
              "exceeded (%d)\n",
              p->cur.line, PARSER_MAX_RECURSION_DEPTH);
    }
    p->err = 1;
    p->recursion_depth--;
    return NULL;
  }
  Node *res = ParseStmtInternal(p);
  p->recursion_depth--;
  return res;
}

static Node *ParseStmtInternal(Parser *p) {
  if (Check(p, TIDENT) && strcmp(p->cur.val, "opaque") == 0 &&
      Check2(p, TTYPE)) {
    Token opq = Consume(p);
    TokFree(&opq);
    return ParseTypeAlias(p, 1);
  }

  if (Check(p, TIDENT) && strcmp(p->cur.val, "choreo") == 0 &&
      Check2(p, TIDENT)) {
    return ParseChoreo(p);
  }

  /* lazy import "file.aks"   -  deferred module loading */
  if (Check(p, TIDENT) && strcmp(p->cur.val, "lazy") == 0 &&
      Check2(p, TIMPORT)) {
    Token lk = Consume(p); /* consume 'lazy' */
    TokFree(&lk);
    int line = p->cur.line;
    Token kw = Consume(p); /* consume 'import' */
    TokFree(&kw);
    Token pathtok = (Check(p, TRAWSTRLIT) ? Consume(p) : Expect(p, TSTRLIT));
    char *path = strdup(pathtok.val);
    TokFree(&pathtok);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NIMPORT, line);
    n->single.var = path;
    n->decl.isconstflag = 1; /* islazy flag */
    return n;
  }

  /* Visibility modifier prefix: pub / private / internal */
  int visibility = VIS_DEFAULT;
  if (Check(p, TPUB) || Check(p, TPRIVATE) || Check(p, TINTERNAL)) {
    Token vt = Consume(p);
    if (vt.type == TPUB)
      visibility = VIS_PUB;
    else if (vt.type == TPRIVATE)
      visibility = VIS_PRIVATE;
    else if (vt.type == TINTERNAL)
      visibility = VIS_INTERNAL;
    TokFree(&vt);

    /* module keyword after visibility  -  handled below */
    if (Check(p, TMODULE)) {
      goto parse_module;
    }
    /* use keyword after visibility */
    if (Check(p, TUSE)) {
      goto parse_use;
    }
  }

  /* module / use without visibility prefix */
  if (Check(p, TMODULE)) {
  parse_module:;
    int mline = p->cur.line;
    Token mk = Consume(p);
    TokFree(&mk);
    Token nt = Expect(p, TIDENT);
    char *modname = strdup(nt.val);
    TokFree(&nt);
    Node *body = ParseBlock(p);
    Node *mod = NodeNew(NMODULE, mline);
    mod->single.var = modname;
    mod->single.expr = body;
    mod->decl.visibility = visibility;
    return mod;
  }
  if (Check(p, TUSE)) {
  parse_use:;
    int uline = p->cur.line;
    Token uk = Consume(p);
    TokFree(&uk);
    /* Parse the path: ident (:: ident)* (:: *)? */
    Token first = Expect(p, TIDENT);
    char *path = strdup(first.val);
    TokFree(&first);
    while (Check(p, TCOLONCOLON)) {
      Token cc = Consume(p);
      TokFree(&cc);
      if (Check(p, TIDENT)) {
        Token seg = Consume(p);
        int newlen = (int)(strlen(path) + 2 + strlen(seg.val) + 1);
        char *newpath = malloc(newlen);
        snprintf(newpath, newlen, "%s::%s", path, seg.val);
        free(path);
        path = newpath;
        TokFree(&seg);
      } else if (Check(p, TSTAR)) {
        Token star = Consume(p);
        TokFree(&star);
        int newlen = (int)(strlen(path) + 4);
        char *newpath = malloc(newlen);
        snprintf(newpath, newlen, "%s::*", path);
        free(path);
        path = newpath;
        break;
      } else {
        break;
      }
    }
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *un = NodeNew(NUSE, uline);
    un->decl.tname = path;             /* target path */
    un->decl.name = NULL;              /* alias extracted at compile time */
    un->decl.isconstflag = visibility; /* reuse as visibility store */
    un->decl.visibility = visibility;
    return un;
  }

  switch (p->cur.type) {
  case TAT:
    return ParseDecoratedStmt(p);
  case TMATCH:
    return ParseMatch(p);
  case TINTERFACE:
    return ParseInterface(p);
  case TLET: {
    Node *Vn = ParseVar(p, 0);
    if (Vn)
      Vn->decl.visibility = visibility;
    return Vn;
  }
  case TCONST: {
    Node *Vn = ParseVar(p, 1);
    if (Vn)
      Vn->decl.visibility = visibility;
    return Vn;
  }
  case TASYNC: {
    int line = p->cur.line;
    if (p->peek.type == TFOR) {
      Token asynctok = Consume(p);
      TokFree(&asynctok);
      Node *fornode = ParseFor(p);
      if (fornode && fornode->type == NFORIN) {
        fornode->forin.isasync = 1;
      }
      return fornode;
    }
    Token asynctok = Consume(p);
    TokFree(&asynctok);
    Token fnkw = Expect(p, TFN);
    TokFree(&fnkw);
    Token nm = Expect(p, TIDENT);
    char *fname;
    if (Check(p, TDOT)) {
      Token dot = Consume(p);
      TokFree(&dot);
      Token sub = Expect(p, TIDENT);
      size_t len = strlen(nm.val) + 1 + strlen(sub.val) + 1;
      fname = malloc(len);
      snprintf(fname, len, "%s.%s", nm.val, sub.val);
      TokFree(&sub);
    } else {
      fname = strdup(nm.val);
    }
    TokFree(&nm);
    Node *fndecl = ParseFnBody(p, line, fname);
    fndecl->fn.isasync = 1;
    return fndecl;
  }
  case TFN: {
    Node *fn = ParseFn(p);
    if (fn)
      fn->fn.visibility = visibility;
    return fn;
  }
  case TIF:
    return ParseIf(p);
  case TWHILE:
    return ParseWhile(p);
  case TFOR:
    return ParseFor(p);
  case TSELECT:
    return ParseSelect(p);
  case TIMPL:
    return ParseImpl(p);
  case TSTRUCT: {
    Node *sn = ParseStruct(p);
    if (sn)
      sn->strct.visibility = visibility;
    return sn;
  }
  case TACTOR: {
    Node *an = ParseActor(p);
    if (an)
      an->actordecl.visibility = visibility;
    return an;
  }
  case TEFFECT: {
    return ParseEffect(p);
  }
  case THANDLE: {
    return ParseHandle(p);
  }
  case TPERFORM: {
    Node *n = ParsePerform(p);
    if (Check(p, TSEMI)) {
      Token sc = Consume(p);
      TokFree(&sc);
    }
    return n;
  }
  case TRESUME: {
    Node *n = ParseResume(p);
    if (Check(p, TSEMI)) {
      Token sc = Consume(p);
      TokFree(&sc);
    }
    return n;
  }
  case TGPU: {
    Token g = Consume(p);
    TokFree(&g);
    if (Check(p, TFN)) {
      return ParseFn(p);
    }
    if (Check(p, TLBRACE)) {
      return ParseBlock(p);
    }
    return ParseStmt(p);
  }
  case TATOMIC: {
    return ParseAtomic(p);
  }
  case TTYPE:
    return ParseTypeAlias(p, 0);
  case TSWITCH:
    return ParseSwitch(p);
  case TENUM: {
    Node *en = ParseEnum(p);
    if (en)
      en->enumdecl.visibility = visibility;
    return en;
  }
  case TDEFER: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *stmt = NULL;
    if (Check(p, TLBRACE)) {
      stmt = ParseBlock(p);
    } else {
      stmt = ParseStmt(p);
    }
    Node *n = NodeNew(NDEFER, line);
    n->single.expr = stmt;
    return n;
  }
  case TERRDEFER: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *stmt = NULL;
    if (Check(p, TLBRACE)) {
      stmt = ParseBlock(p);
    } else {
      stmt = ParseStmt(p);
    }
    Node *n = NodeNew(NERRDEFER, line);
    n->single.expr = stmt;
    return n;
  }
  case TUNSAFE: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *stmt = NULL;
    if (Check(p, TLBRACE)) {
      stmt = ParseBlock(p);
    } else {
      stmt = ParseStmt(p);
    }
    Node *n = NodeNew(NUNSAFE, line);
    n->single.expr = stmt;
    return n;
  }
  case TRETURN: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    if (Check(p, TSEMI)) {
      Token sc = Consume(p);
      TokFree(&sc);
      return NodeNew(NRETURN, line);
    }
    // multi-return: return a, b;
    Node *first = ParserExpr(p);
    if (Check(p, TCOMMA)) {
      int cap = 4, count = 1;
      Node **exprs = malloc(cap * sizeof(Node *));
      exprs[0] = first;
      while (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
        if (count == cap) {
          cap *= 2;
          exprs = realloc(exprs, cap * sizeof(Node *));
        }
        exprs[count++] = ParserExpr(p);
      }
      Token sc = Expect(p, TSEMI);
      TokFree(&sc);
      Node *mr = NodeNew(NMULTIRETURN, line);
      mr->multiret.exprs = exprs;
      mr->multiret.count = count;
      Node *n = NodeNew(NRETURN, line);
      n->single.expr = mr;
      return n;
    }
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NRETURN, line);
    n->single.expr = first;
    return n;
  }
  case TBREAK: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    return NodeNew(NBREAK, line);
  }
  case TCONTINUE: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    return NodeNew(NCONTINUE, line);
  }
  case TPRINT: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Token lp = Expect(p, TLPAREN);
    TokFree(&lp);
    Node *e = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NPRINT, line);
    n->single.expr = e;
    return n;
  }
  case TINPUT: {
    if (Check2(p, TLPAREN)) {
      int line = p->cur.line;
      Token kw = Consume(p);
      TokFree(&kw);
      char *varname = NULL;
      Node *arg = NULL;
      Token lp = Consume(p);
      TokFree(&lp);
      if (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        if (Check(p, TIDENT) && (Check2(p, TRPAREN) || Check2(p, TSEMI))) {
          Token Vn = Consume(p);
          varname = strdup(Vn.val);
          TokFree(&Vn);
        } else {
          arg = ParserExpr(p);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      if (Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
      }
      Node *n = NodeNew(NINPUT, line);
      n->single.var = varname;
      n->single.expr = arg;
      return n;
    }
    int line = p->cur.line;
    Node *e = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NEXPRSTMT, line);
    n->single.expr = e;
    return n;
  }
  case TIMPORT: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    int is_c_import = 0;
    if (Check(p, TIDENT) && strcmp(p->cur.val, "c") == 0) {
      Token ctok = Consume(p);
      TokFree(&ctok);
      is_c_import = 1;
    }
    Token pathtok = (Check(p, TRAWSTRLIT) ? Consume(p) : Expect(p, TSTRLIT));
    char *path = strdup(pathtok.val);
    TokFree(&pathtok);
    // optional: as namespace
    char *alias = NULL;
    if (Match(p, TAS)) {
      Token at = Expect(p, TIDENT);
      alias = strdup(at.val);
      TokFree(&at);
    }
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NIMPORT, line);
    n->single.var = path;
    n->single.as_alias = alias;
    n->single.is_c = is_c_import;
    n->single.expr = NULL;
    return n;
  }
  case TTRY: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *tryblk = ParseBlock(p);
    Node *catchblk = NULL;
    char *errvar = NULL;
    if (Check(p, TCATCH)) {
      Token ck = Consume(p);
      TokFree(&ck);
      Token lp = Expect(p, TLPAREN);
      TokFree(&lp);
      Token ev = Expect(p, TIDENT);
      errvar = strdup(ev.val);
      TokFree(&ev);
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      catchblk = ParseBlock(p);
    }
    Node *finallyblk = NULL;
    // optional finally keyword (store as a new keyword would be nice, but reuse
    // Tident "finally")
    if (Check(p, TIDENT) && !strcmp(p->cur.val, "finally")) {
      Token fk = Consume(p);
      TokFree(&fk);
      finallyblk = ParseBlock(p);
    }
    Node *n = NodeNew(NTRYCATCH, line);
    n->trycatch.tryblock = tryblk;
    n->trycatch.errvar = errvar;
    n->trycatch.catchblock = catchblk;
    n->trycatch.finallyblock = finallyblk;
    return n;
  }
  case TTHROW: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *expr = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NTHROW, line);
    n->throwstmt.expr = expr;
    return n;
  }
  case TYIELD: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *expr = NULL;
    if (!Check(p, TSEMI))
      expr = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NYIELD, line);
    n->yieldstmt.expr = expr;
    return n;
  }
  case TLBRACE:
    return ParseBlock(p);
  case TASM: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    char *asm_str = NULL;
    if (Check(p, TLPAREN)) {
      Token lp = Consume(p);
      TokFree(&lp);
      if (Check(p, TSTR) || Check(p, TSTRLIT) || Check(p, TRAWSTRLIT)) {
        Token st = Consume(p);
        asm_str = strdup(st.val);
        TokFree(&st);
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      if (Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
      }
    } else if (Check(p, TLBRACE)) {
      Token lb = Consume(p);
      TokFree(&lb);
      TypeStr ts;
      TypeStrInit(&ts);
      while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
        Token t = Consume(p);
        TypeStrAppend(&ts, t.val);
        TypeStrAppend(&ts, " ");
        TokFree(&t);
      }
      Token rb = Expect(p, TRBRACE);
      TokFree(&rb);
      asm_str = ts.buf;
    } else if (Check(p, TSTR) || Check(p, TSTRLIT) || Check(p, TRAWSTRLIT)) {
      Token st = Consume(p);
      asm_str = strdup(st.val);
      TokFree(&st);
      if (Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
      }
    }
    Node *n = NodeNew(NASM, line);
    n->asmstmt.code = asm_str ? asm_str : strdup("");
    return n;
  }
  case TCOMPTIME: {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *body = NULL;
    if (Check(p, TLBRACE)) {
      body = ParseBlock(p);
    } else {
      body = ParserExpr(p);
      if (Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
      }
    }
    Node *n = NodeNew(NCONST_EVAL, line);
    n->single.expr = body;
    return n;
  }
  case TNURSERY:
    return ParseNursery(p);
  case TREGION:
    return ParseRegion(p);
  case TSEMI: {
    Token sc = Consume(p);
    TokFree(&sc);
    return NULL;
  }
  default: {
    if (Check(p, TIDENT) && strcmp(p->cur.val, "macro_rules") == 0) {
      int line = p->cur.line;
      Token kw = Consume(p);
      TokFree(&kw);
      Token nott = Expect(p, TNOT);
      TokFree(&nott);
      Token nm = Expect(p, TIDENT);
      char *mname = strdup(nm.val);
      TokFree(&nm);
      Token lb = Expect(p, TLBRACE);
      TokFree(&lb);

      int cap = 4, count = 0;
      Node **decls = malloc(cap * sizeof(Node *));

      while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
        Token lp = Expect(p, TLPAREN);
        TokFree(&lp);
        int pc = 0, pcap = 4;
        char **pnames = malloc(pcap * sizeof(char *));
        while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
          if (pc == pcap) {
            pcap *= 2;
            pnames = realloc(pnames, pcap * sizeof(char *));
          }
          Token pn = Expect(p, TIDENT);
          pnames[pc++] = strdup(pn.val);
          TokFree(&pn);

          if (Check(p, TCOLON)) {
            Token col = Consume(p);
            TokFree(&col);
            Token ptype = Expect(p, TIDENT);
            TokFree(&ptype);
          }

          if (!Check(p, TRPAREN)) {
            Token cm = Expect(p, TCOMMA);
            TokFree(&cm);
          }
        }
        Token rp = Expect(p, TRPAREN);
        TokFree(&rp);

        Token arrow = Expect(p, TFATARROW);
        TokFree(&arrow);

        Node *body = ParseBlock(p);

        if (Check(p, TSEMI)) {
          Token semi = Consume(p);
          TokFree(&semi);
        }

        Node *rule = NodeNew(NMACRODECL, line);
        rule->fn.name = strdup(mname);
        rule->fn.pnames = pnames;
        rule->fn.pc = pc;
        rule->fn.body = body;
        rule->fn.ptypes = NULL;
        rule->fn.pdefaults = NULL;
        rule->fn.tparams = NULL;
        rule->fn.tpc = 0;

        if (count == cap) {
          cap *= 2;
          decls = realloc(decls, cap * sizeof(Node *));
        }
        decls[count++] = rule;
      }
      Token rb = Expect(p, TRBRACE);
      TokFree(&rb);
      free(mname);

      Node *n = NodeNew(NPROGRAM, line);
      n->block.stmts = decls;
      n->block.count = count;
      return n;
    }
    if (Check(p, TIDENT) && strcmp(p->cur.val, "macro") == 0) {
      int line = p->cur.line;
      Token kw = Consume(p);
      TokFree(&kw);
      Token nm = Expect(p, TIDENT);
      char *mname = strdup(nm.val);
      TokFree(&nm);
      Token lp = Expect(p, TLPAREN);
      TokFree(&lp);
      int pc = 0, pcap = 4;
      char **pnames = malloc(pcap * sizeof(char *));
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        if (pc == pcap) {
          pcap *= 2;
          pnames = realloc(pnames, pcap * sizeof(char *));
        }
        Token pn = Expect(p, TIDENT);
        pnames[pc++] = strdup(pn.val);
        TokFree(&pn);
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *body = ParseBlock(p);
      Node *n = NodeNew(NMACRODECL, line);
      n->fn.name = mname;
      n->fn.pnames = pnames;
      n->fn.pc = pc;
      n->fn.body = body;
      n->fn.ptypes = NULL;
      n->fn.pdefaults = NULL;
      n->fn.tparams = NULL;
      n->fn.tpc = 0;
      return n;
    }
    int line = p->cur.line;
    Node *e = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NEXPRSTMT, line);
    n->single.expr = e;
    return n;
  }
  }
  return NULL;
}

// expression parsing (Pratt)
static Node *ParseAssign(Parser *p);
static Node *ParseTernary(Parser *p);
static Node *ParseCoalesce(Parser *p);
static Node *ParseOr(Parser *p);
static Node *ParseAnd(Parser *p);
static Node *ParseBitOr(Parser *p);
static Node *ParseBitXor(Parser *p);
static Node *ParseBitAnd(Parser *p);
static Node *ParseEq(Parser *p);
static Node *ParseCmp(Parser *p);
static Node *ParseShift(Parser *p);
static Node *ParseRange(Parser *p);
static Node *ParseAdd(Parser *p);
static Node *ParseMul(Parser *p);
static Node *ParseUnary(Parser *p);
static Node *ParsePostfix(Parser *p);
Node *ParsePrimary(Parser *p);

Node *ParserExpr(Parser *p) {
  if (++p->recursion_depth > PARSER_MAX_RECURSION_DEPTH) {
    if (!p->suppresserrors) {
      fprintf(stderr,
              "Syntax error on line %d: maximum parser recursion depth "
              "exceeded (%d)\n",
              p->cur.line, PARSER_MAX_RECURSION_DEPTH);
    }
    p->err = 1;
    p->recursion_depth--;
    return NULL;
  }
  Node *res = ParseAssign(p);
  p->recursion_depth--;
  return res;
}

static Node *ParseAssign(Parser *p) {
  Node *left = ParseTernary(p);
  TType tt = p->cur.type;
  if (tt == TEQ || tt == TPLUSEQ || tt == TMINUSEQ || tt == TSTAREQ ||
      tt == TSLASHEQ || tt == TPERCENTEQ) {
    int line = p->cur.line;
    char opchar = 0;
    if (tt == TPLUSEQ)
      opchar = '+';
    else if (tt == TMINUSEQ)
      opchar = '-';
    else if (tt == TSTAREQ)
      opchar = '*';
    else if (tt == TSLASHEQ)
      opchar = '/';
    else if (tt == TPERCENTEQ)
      opchar = '%';
    Token eq = Consume(p);
    TokFree(&eq);
    Node *right = ParseAssign(p);
    if (opchar) {
      // desugar compound assign: make a deep copy of left as rhs operand
      Node *leftcopy = NodeCopy(left);
      Node *binop = NodeNew(NBINOP, line);
      char ops[2] = {opchar, 0};
      binop->binop.op = strdup(ops);
      binop->binop.left = leftcopy;
      binop->binop.right = right;
      right = binop;
    }
    Node *n = NodeNew(NASSIGN, line);
    n->assign.target = left;
    n->assign.value = right;
    return n;
  }
  return left;
}

static Node *ParseTernary(Parser *p) {
  Node *cond = ParseCoalesce(p);
  if (Check(p, TQUESTION)) {
    int line = p->cur.line;
    Token qt = Consume(p);
    TokFree(&qt);
    Node *tval = ParserExpr(p);
    Token co = Expect(p, TCOLON);
    TokFree(&co);
    Node *fval = ParserExpr(p);
    Node *n = NodeNew(NTERNARY, line);
    n->ternary.cond = cond;
    n->ternary.tval = tval;
    n->ternary.fval = fval;
    return n;
  }
  return cond;
}

static Node *ParsePipeline(Parser *p);

static Node *ParseCoalesce(Parser *p) {
  Node *left = ParsePipeline(p);
  while (Check(p, TQUESTIONQUESTION)) {
    int line = p->cur.line;
    Token qq = Consume(p);
    TokFree(&qq);
    Node *right = ParsePipeline(p);
    Node *n = NodeNew(NCOALESCE, line);
    n->coalesce.left = left;
    n->coalesce.right = right;
    left = n;
  }
  return left;
}

static Node *ParsePipeline(Parser *p) {
  Node *left = ParseOr(p);
  while (Check(p, TPIPEOP)) {
    int line = p->cur.line;
    Token op = Consume(p);
    TokFree(&op);
    Node *right = ParseOr(p);
    if (!right) {
      p->err = 1;
      return left;
    }
    if (right->type == NCALL) {
      right->call.args =
          realloc(right->call.args, (right->call.argc + 1) * sizeof(Node *));
      right->call.isspread =
          realloc(right->call.isspread, (right->call.argc + 1) * sizeof(int));
      memmove(right->call.args + 1, right->call.args,
              right->call.argc * sizeof(Node *));
      memmove(right->call.isspread + 1, right->call.isspread,
              right->call.argc * sizeof(int));
      right->call.args[0] = left;
      right->call.isspread[0] = 0;
      right->call.argc++;
      left = right;
    } else {
      Node *callnode = NodeNew(NCALL, line);
      callnode->call.callee = right;
      callnode->call.argc = 1;
      callnode->call.args = malloc(sizeof(Node *));
      callnode->call.args[0] = left;
      callnode->call.isspread = calloc(1, sizeof(int));
      callnode->call.tc = 0;
      callnode->call.targs = NULL;
      left = callnode;
    }
  }
  return left;
}

#define BINLEVEL(name, next, ...)                                              \
  static Node *name(Parser *p) {                                               \
    Node *l = next(p);                                                         \
    for (;;) {                                                                 \
      TType tt = p->cur.type;                                                  \
      const char *op = NULL;                                                   \
      __VA_ARGS__                                                              \
      if (!op)                                                                 \
        break;                                                                 \
      int line = p->cur.line;                                                  \
      Token ot = Consume(p);                                                   \
      TokFree(&ot);                                                            \
      Node *r = next(p);                                                       \
      Node *n = NodeNew(NBINOP, line);                                         \
      n->binop.op = strdup(op);                                                \
      n->binop.left = l;                                                       \
      n->binop.right = r;                                                      \
      l = n;                                                                   \
    }                                                                          \
    return l;                                                                  \
  }

BINLEVEL(ParseOr, ParseAnd, if (tt == TOR) op = "||";)
BINLEVEL(ParseAnd, ParseBitOr, if (tt == TAND) op = "&&";)
BINLEVEL(ParseBitOr, ParseBitXor, if (tt == TPIPE) op = "|";)
BINLEVEL(ParseBitXor, ParseBitAnd, if (tt == TCARET) op = "^";)
BINLEVEL(ParseBitAnd, ParseEq, if (tt == TAMPERSAND) op = "&";)
BINLEVEL(ParseEq, ParseCmp, if (tt == TEQEQ) op = "==";
         else if (tt == TNEQ) op = "!=";)
static Node *ParseCmp(Parser *p) {
  Node *left = ParseShift(p);
  TType tt = p->cur.type;
  if (tt != TLT && tt != TGT && tt != TLTE && tt != TGTE)
    return left;
  /* collect a chain: expr op expr op expr ... */
  int cap = 4, count = 0;
  Node **exprs = malloc(cap * sizeof(Node *));
  char **ops = malloc(cap * sizeof(char *));
  exprs[count++] = left;
  for (;;) {
    tt = p->cur.type;
    const char *op = NULL;
    if (tt == TLT)
      op = "<";
    else if (tt == TGT)
      op = ">";
    else if (tt == TLTE)
      op = "<=";
    else if (tt == TGTE)
      op = ">=";
    else
      break;
    int line = p->cur.line;
    Token ot = Consume(p);
    TokFree(&ot);
    Node *right = ParseShift(p);
    if (!right) {
      right = NodeNew(NNULL, line);
      p->err = 1;
    }
    if (count + 1 >= cap) {
      cap *= 2;
      exprs = realloc(exprs, cap * sizeof(Node *));
      ops = realloc(ops, cap * sizeof(char *));
    }
    ops[count - 1] = strdup(op);
    exprs[count++] = right;
    (void)line;
  }
  if (count == 2) {
    /* single comparison - produce ordinary NBINOP to stay compatible */
    Node *n = NodeNew(NBINOP, exprs[0]->line);
    n->binop.op = ops[0];
    n->binop.left = exprs[0];
    n->binop.right = exprs[1];
    free(exprs);
    free(ops);
    return n;
  }
  /* chained comparison: a < b < c */
  Node *n = NodeNew(NCHAINEDCMP, exprs[0]->line);
  n->chainedcmp.exprs = exprs;
  n->chainedcmp.ops = ops;
  n->chainedcmp.count = count;
  return n;
}
BINLEVEL(ParseShift, ParseRange, if (tt == TSHL) op = "<<";
         else if (tt == TSHR) op = ">>";)

static Node *ParseRange(Parser *p) {
  Node *left = ParseAdd(p);
  if (Check(p, TDOTDOT)) {
    int line = p->cur.line;
    Token dd = Consume(p);
    TokFree(&dd);
    Node *right = ParseAdd(p);
    Node *n = NodeNew(NRANGE, line);
    n->range.start = left;
    n->range.end = right;
    return n;
  }
  return left;
}

BINLEVEL(ParseAdd, ParseMul, if (tt == TPLUS) op = "+";
         else if (tt == TMINUS) op = "-";)
BINLEVEL(ParseMul, ParseUnary, if (tt == TSTAR) op = "*";
         else if (tt == TSLASH) op = "/"; else if (tt == TPERCENT) op = "%";
         else if (tt == TAT) op = "@";)

static int IsTernary(Parser *p) {
  Parser saved = ParserSaveState(p);
  int level = 0;
  int found = 0;
  for (;;) {
    Token t = Consume(p);
    TType tt = t.type;
    TokFree(&t);
    if (tt == TEOF) {
      break;
    }
    if (tt == TLPAREN || tt == TLBRACKET || tt == TLBRACE) {
      level++;
    } else if (tt == TRPAREN || tt == TRBRACKET || tt == TRBRACE) {
      level--;
      if (level < 0) break;
    } else if (tt == TCOLON && level == 0) {
      found = 1;
      break;
    } else if (tt == TSEMI && level == 0) {
      break;
    }
  }
  ParserRestoreState(p, &saved);
  return found;
}

static Node *ParsePostfix(Parser *p);

static Node *ParseAs(Parser *p) {
  Node *left = ParsePostfix(p);
  while (Check(p, TAS)) {
    int line = p->cur.line;
    Token op = Consume(p);
    TokFree(&op);
    char *target = ParseType(p);
    Node *n = NodeNew(NCAST, line);
    n->cast.expr = left;
    n->cast.targettype = target;
    left = n;
  }
  return left;
}

static Node *ParseUnary(Parser *p) {
  if (p->recursion_depth >= PARSER_MAX_RECURSION_DEPTH) {
    if (!p->suppresserrors) {
      fprintf(stderr, "Syntax error on line %d: unary nesting exceeds maximum recursion depth\n", p->cur.line);
      p->error_count++;
    }
    p->err = 1;
    if (!Check(p, TEOF)) {
      Token skip = Consume(p);
      TokFree(&skip);
    }
    return NodeNew(NNULL, p->cur.line);
  }
  p->recursion_depth++;
  Node *u_res = NULL;
  if (Check(p, TAMPERSAND)) {
    int line = p->cur.line;
    Token amp = Consume(p);
    TokFree(&amp);
    int is_mut = 0;
    if (Check(p, TLIFETIME)) {
      Token life = Consume(p);
      TokFree(&life);
    }
    if (Check(p, TMUT)) {
      Token mt = Consume(p);
      TokFree(&mt);
      is_mut = 1;
    }
    Node *operand = ParseUnary(p);
    u_res = NodeNew(is_mut ? NMUTREF : NREF, line);
    u_res->refnode.expr = operand;
    u_res->refnode.is_mutable = is_mut;
  } else if (Check(p, TNOT) || Check(p, TMINUS) || Check(p, TTILDE) ||
             Check(p, TSTAR)) {
    int line = p->cur.line;
    Token op = Consume(p);
    char *ops = strdup(op.val);
    TokFree(&op);
    Node *operand = ParseUnary(p);
    u_res = NodeNew(NUNOP, line);
    u_res->unop.op = ops;
    u_res->unop.operand = operand;
  } else if (Check(p, TAWAIT)) {
    int line = p->cur.line;
    Token op = Consume(p);
    TokFree(&op);
    Node *operand = ParseUnary(p);
    Node *timeout = NULL;
    if (Check(p, TIDENT) && !strcmp(p->cur.val, "with_timeout")) {
      Token wt = Consume(p);
      TokFree(&wt);
      timeout = ParserExpr(p);
      if (timeout && Check(p, TIDENT) &&
          (!strcmp(p->cur.val, "s") || !strcmp(p->cur.val, "ms"))) {
        Token unit = Consume(p);
        if (!strcmp(unit.val, "s")) {
          Node *mul = NodeNew(NBINOP, timeout->line);
          mul->binop.op = strdup("*");
          mul->binop.left = timeout;
          mul->binop.right = NodeNew(NINT, timeout->line);
          mul->binop.right->ival = 1000;
          timeout = mul;
        }
        TokFree(&unit);
      }
    }
    u_res = NodeNew(NAWAIT, line);
    u_res->awaitn.expr = operand;
    u_res->awaitn.timeout = timeout;
  } else if (Check(p, TSPAWN)) {
    int line = p->cur.line;
    Token op = Consume(p);
    TokFree(&op);
    Node *operand = ParseUnary(p);
    u_res = NodeNew(NSPAWN, line);
    u_res->spawnn.expr = operand;
  } else {
    u_res = ParseAs(p);
  }
  p->recursion_depth--;
  return u_res;
}

/* Lookahead: does the '{' starting at p->cur begin a trailing lambda?
   A trailing lambda looks like: { IDENT => ... } or { IDENT, IDENT => ... }
   We speculatively scan: { id (,id)* => */
static int CheckIsTrailingLambda(Parser *p) {
  if (!Check(p, TLBRACE))
    return 0;
  Parser saved = ParserSaveState(p);
  p->suppresserrors = 1;
  Token lb = Consume(p);
  TokFree(&lb);
  int ok = 0;
  /* expect at least one identifier */
  if (Check(p, TIDENT) || Check(p, TVOID) || Check(p, TINT) || Check(p, TSTR) ||
      Check(p, TBOOL)) {
    Token id = Consume(p);
    TokFree(&id);
    /* optional further params: , id */
    while (Check(p, TCOMMA)) {
      Token cm = Consume(p);
      TokFree(&cm);
      if (Check(p, TIDENT) || Check(p, TVOID) || Check(p, TINT) ||
          Check(p, TSTR) || Check(p, TBOOL)) {
        Token id2 = Consume(p);
        TokFree(&id2);
      } else
        break;
    }
    if (Check(p, TFATARROW))
      ok = 1;
  }
  ParserRestoreState(p, &saved);
  return ok;
}

/* Parse a trailing lambda: { x => expr } or { x, y => expr }
   Produces an NFNDECL node (anonymous function). */
static Node *ParseTrailingLambda(Parser *p) {
  static int lambdacounter = 0;
  char lname[64];
  snprintf(lname, sizeof(lname), "__lambda_%d", lambdacounter++);
  int line = p->cur.line;
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  /* parse parameter list until => */
  int pc = 0, pcap = 4;
  char **pnames = malloc(pcap * sizeof(char *));
  char **ptypes = malloc(pcap * sizeof(char *));
  Node **pdefaults = malloc(pcap * sizeof(Node *));
  while (!Check(p, TFATARROW) && !Check(p, TEOF)) {
    if (pc >= pcap) {
      pcap *= 2;
      pnames = realloc(pnames, pcap * sizeof(char *));
      ptypes = realloc(ptypes, pcap * sizeof(char *));
      pdefaults = realloc(pdefaults, pcap * sizeof(Node *));
    }
    Token pn = Expect(p, TIDENT);
    pnames[pc] = strdup(pn.val);
    ptypes[pc] = NULL;
    pdefaults[pc] = NULL;
    TokFree(&pn);
    pc++;
    if (!Check(p, TFATARROW)) {
      Token cm = Expect(p, TCOMMA);
      TokFree(&cm);
    }
  }
  Token arr = Expect(p, TFATARROW);
  TokFree(&arr);
  /* body: either a block { ... } or a single expression */
  Node *body = NULL;
  if (Check(p, TLBRACE)) {
    body = ParseBlock(p);
  } else {
    /* single expression: wrap in implicit return block */
    Node *retexpr = ParserExpr(p);
    Node *retstmt = NodeNew(NRETURN, line);
    retstmt->single.expr = retexpr;
    retstmt->single.var = NULL;
    body = NodeNew(NBLOCK, line);
    body->block.count = 1;
    body->block.stmts = malloc(sizeof(Node *));
    body->block.stmts[0] = retstmt;
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  Node *fn = NodeNew(NFNDECL, line);
  fn->fn.name = strdup(lname);
  fn->fn.ret = NULL;
  fn->fn.pnames = pnames;
  fn->fn.ptypes = ptypes;
  fn->fn.pdefaults = pdefaults;
  fn->fn.pc = pc;
  fn->fn.isvariadic = 0;
  fn->fn.requires = NULL;
  fn->fn.req_count = 0;
  fn->fn.ensures = NULL;
  fn->fn.ens_count = 0;
  fn->fn.body = body;
  fn->fn.effect = NULL;
  return fn;
}

/* Lookahead: does the '{' starting at p->cur begin a struct initializer?
   Struct init looks like: { ...expr, field: val } or { field: val }
   We distinguish from a map literal / block by requiring spread or ident:colon.
 */
static int CheckIsStructInit(Parser *p) {
  if (!Check(p, TLBRACE))
    return 0;
  /* { ...  => struct update (spread) */
  if (Check2(p, TDOTDOTDOT))
    return 1;
  /* { IDENT : => struct field init (never string literals or non-ident tokens) */
  if (ParserIsMemberIdentLike(&p->peek)) {
    Parser saved = ParserSaveState(p);
    p->suppresserrors = 1;
    Token lb = Consume(p);
    TokFree(&lb);
    int ok = 0;
    if (ParserIsMemberIdentLike(&p->cur)) {
      Token id = Consume(p);
      TokFree(&id);
      if (Check(p, TCOLON))
        ok = 1;
    }
    ParserRestoreState(p, &saved);
    return ok;
  }
  return 0;
}
static char *ReConstructTypeName(Node *n) {
  if (!n)
    return NULL;
  if (n->type == NIDENT) {
    return strdup(n->sval);
  }
  if (n->type == NMEMBER) {
    char *obj_name = ReConstructTypeName(n->member.obj);
    if (!obj_name)
      return NULL;
    size_t sz = strlen(obj_name) + 1 + strlen(n->member.field) + 1;
    char *buf = malloc(sz);
    snprintf(buf, sz, "%s.%s", obj_name, n->member.field);
    free(obj_name);
    return buf;
  }
  return NULL;
}

/* Parse a struct initializer/updater expression.
   typename may be NULL for anonymous (spread-based) form.
   Syntax: { ...spread_expr, field1: val1, field2: val2 }
   or:     { field1: val1, field2: val2 } */
static Node *ParseStructinit(Parser *p, char *typename_str) {
  int line = p->cur.line;
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  Node *spread = NULL;
  int fc = 0, fcap = 4;
  char **fnames = malloc(fcap * sizeof(char *));
  Node **fvals = malloc(fcap * sizeof(Node *));
  int first = 1;
  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (first && Check(p, TDOTDOTDOT)) {
      Token dt = Consume(p);
      TokFree(&dt);
      spread = ParserExpr(p);
      first = 0;
      if (!Check(p, TRBRACE)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
      continue;
    }
    first = 0;
    if (fc >= fcap) {
      fcap *= 2;
      fnames = realloc(fnames, fcap * sizeof(char *));
      fvals = realloc(fvals, fcap * sizeof(Node *));
    }
    Token kn;
    if (ParserIsMemberIdentLike(&p->cur)) {
      kn = Consume(p);
    } else {
      kn = Expect(p, TIDENT);
    }
    fnames[fc] = strdup(kn.val);
    TokFree(&kn);
    Token co = Expect(p, TCOLON);
    TokFree(&co);
    fvals[fc] = ParserExpr(p);
    fc++;
    if (!Check(p, TRBRACE)) {
      Token cm = Expect(p, TCOMMA);
      TokFree(&cm);
    }
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  Node *n = NodeNew(NSTRUCTINIT, line);
  n->structinit.typename = typename_str ? strdup(typename_str) : NULL;
  n->structinit.spread = spread;
  n->structinit.fnames = fnames;
  n->structinit.fvals = fvals;
  n->structinit.fc = fc;
  return n;
}

static Node *ParsePostfix(Parser *p) {

  Node *expr = ParsePrimary(p);
  for (;;) {
    int line = p->cur.line;
    if (Check(p, TLPAREN)) {
      Token lp = Consume(p);
      TokFree(&lp);
      int ac = 0, acap = 4;
      Node **args = malloc(acap * sizeof(Node *));
      int *isspread = calloc(acap, sizeof(int));
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        if (ac == acap) {
          acap *= 2;
          args = realloc(args, acap * sizeof(Node *));
          isspread = realloc(isspread, acap * sizeof(int));
        }
        isspread[ac] = 0;
        if (Check(p, TDOTDOTDOT)) {
          Token dt = Consume(p);
          TokFree(&dt);
          isspread[ac] = 1;
        }
        args[ac++] = ParserExpr(p);
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *n = NodeNew(NCALL, line);
      n->call.callee = expr;
      n->call.args = args;
      n->call.argc = ac;
      n->call.isspread = isspread;
      n->call.targs = NULL;
      n->call.tc = 0;
      expr = n;
      /* trailing lambda: fn(args) { x => body } */
      while (CheckIsTrailingLambda(p)) {
        Node *lam = ParseTrailingLambda(p);
        /* append lambda as extra argument */
        Node *call = expr; /* expr is now the NCALL */
        call->call.argc++;
        call->call.args =
            realloc(call->call.args, call->call.argc * sizeof(Node *));
        call->call.isspread =
            realloc(call->call.isspread, call->call.argc * sizeof(int));
        call->call.args[call->call.argc - 1] = lam;
        call->call.isspread[call->call.argc - 1] = 0;
      }
    } else if (Check(p, TNOT) && expr->type == NIDENT && Check2(p, TLPAREN)) {
      Token nott = Consume(p);
      TokFree(&nott);
      Token lp = Consume(p);
      TokFree(&lp);
      int ac = 0, acap = 4;
      Node **args = malloc(acap * sizeof(Node *));
      int *isspread = calloc(acap, sizeof(int));
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        if (ac == acap) {
          acap *= 2;
          args = realloc(args, acap * sizeof(Node *));
          isspread = realloc(isspread, acap * sizeof(int));
        }
        isspread[ac] = 0;
        if (Check(p, TDOTDOTDOT)) {
          Token dt = Consume(p);
          TokFree(&dt);
          isspread[ac] = 1;
        }
        args[ac++] = ParserExpr(p);
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *n = NodeNew(NMACROCALL, line);
      n->call.callee = expr;
      n->call.args = args;
      n->call.argc = ac;
      n->call.isspread = isspread;
      n->call.targs = NULL;
      n->call.tc = 0;
      expr = n;
    } else if ((Check(p, TCOLONCOLON) && Check2(p, TLT)) ||
               (Check(p, TLT) && expr->type == NIDENT)) {
      // backtracking peek for template call: expr::<types>(args) or
      // expr<types>(args)
      int has_turbofish = Check(p, TCOLONCOLON);
      Parser saved = ParserSaveState(p);
      int savedsuppress = p->suppresserrors;
      p->suppresserrors = 1; // suppress errors during speculative parse
      int savederr = p->err;
      int istemplate = 0;
      if (has_turbofish) {
        Token cc = Consume(p);
        TokFree(&cc);
      }
      Token lt = Consume(p);
      TokFree(&lt);
      int tc = 0, tcap = 4;
      char **targs = malloc(tcap * sizeof(char *));
      while (!ParserCheckGT(p) && !Check(p, TEOF)) {
        char *tname = ParseType(p);
        if (tname && tname[0]) {
          if (tc == tcap) {
            tcap *= 2;
            targs = realloc(targs, tcap * sizeof(char *));
          }
          targs[tc++] = tname;
        } else {
          if (tname)
            free(tname);
          break;
        }
        if (!ParserCheckGT(p)) {
          if (!Match(p, TCOMMA))
            break;
        }
      }
      if (ParserCheckGT(p) && tc > 0) {
        Token gt = ParserConsumeGT(p);
        TokFree(&gt);
        if (Check(p, TLPAREN)) {
          istemplate = 1;
        }
      }
      p->suppresserrors = savedsuppress; // restore error reporting
      if (istemplate) {
        ParserFreeSavedState(&saved);
        p->suppresserrors = 0; // restore error reporting
        Token lp = Expect(p, TLPAREN);
        TokFree(&lp);
        int ac = 0, acap = 4;
        Node **args = malloc(acap * sizeof(Node *));
        int *isspread = calloc(acap, sizeof(int));
        while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
          if (ac == acap) {
            acap *= 2;
            args = realloc(args, acap * sizeof(Node *));
            isspread = realloc(isspread, acap * sizeof(int));
          }
          isspread[ac] = 0;
          if (Check(p, TDOTDOTDOT)) {
            Token dt = Consume(p);
            TokFree(&dt);
            isspread[ac] = 1;
          }
          args[ac++] = ParserExpr(p);
          if (!Check(p, TRPAREN)) {
            Token cm = Expect(p, TCOMMA);
            TokFree(&cm);
          }
        }
        Token rp = Expect(p, TRPAREN);
        TokFree(&rp);
        Node *n = NodeNew(NTEMPLATECALL, line);
        n->call.callee = expr;
        n->call.args = args;
        n->call.argc = ac;
        n->call.isspread = isspread;
        n->call.targs = targs;
        n->call.tc = tc;
        expr = n;
      } else {
        p->err = savederr; // restore error state from before speculation
        for (int i = 0; i < tc; i++)
          free(targs[i]);
        free(targs);
        ParserRestoreState(p, &saved);
        break; // continue parsing binary operations
      }
    } else if (Check(p, TLBRACKET)) {
      Token lb = Consume(p);
      TokFree(&lb);
      Node *idx = NULL;
      if (Check(p, TCOLON) || Check(p, TDOTDOT)) {
        Token sep = Consume(p);
        TokFree(&sep);
        Node *endnode = NULL;
        if (!Check(p, TRBRACKET) && !Check(p, TEOF)) {
          endnode = ParserExpr(p);
        }
        Node *rng = NodeNew(NRANGE, line);
        rng->range.start = NULL;
        rng->range.end = endnode;
        idx = rng;
      } else {
        Node *startnode = ParserExpr(p);
        if (Check(p, TCOLON)) {
          Token col = Consume(p);
          TokFree(&col);
          Node *endnode = NULL;
          if (!Check(p, TRBRACKET) && !Check(p, TEOF)) {
            endnode = ParserExpr(p);
          }
          Node *rng = NodeNew(NRANGE, line);
          rng->range.start = startnode;
          rng->range.end = endnode;
          idx = rng;
        } else if (Check(p, TDOTDOT) && startnode && startnode->type != NRANGE) {
          Token dd = Consume(p);
          TokFree(&dd);
          Node *endnode = NULL;
          if (!Check(p, TRBRACKET) && !Check(p, TEOF)) {
            endnode = ParserExpr(p);
          }
          Node *rng = NodeNew(NRANGE, line);
          rng->range.start = startnode;
          rng->range.end = endnode;
          idx = rng;
        } else {
          idx = startnode;
        }
      }
      Token rb = Expect(p, TRBRACKET);
      TokFree(&rb);
      Node *n = NodeNew(NINDEX, line);
      n->index.arr = expr;
      n->index.idx = idx;
      expr = n;
    } else if (Check(p, TDOT)) {
      Token dt = Consume(p);
      TokFree(&dt);
      Token fn;
      if (ParserIsMemberIdentLike(&p->cur)) {
        fn = Consume(p);
      } else {
        fn = Expect(p, TIDENT);
      }
      char *field = fn.val ? strdup(fn.val) : strdup("");
      TokFree(&fn);
      Node *n = NodeNew(NMEMBER, line);
      n->member.obj = expr;
      n->member.field = field;
      expr = n;
    } else if (Check(p, TPLUSPLUS)) {
      Token t = Consume(p);
      TokFree(&t);
      Node *n = NodeNew(NINC, line);
      n->incdec.expr = expr;
      expr = n;
    } else if (Check(p, TMINUSMINUS)) {
      Token t = Consume(p);
      TokFree(&t);
      Node *n = NodeNew(NDEC, line);
      n->incdec.expr = expr;
      expr = n;
    } else if (Check(p, TQUESTIONDOT)) {
      Token qd = Consume(p);
      TokFree(&qd);
      if (Check(p, TLBRACKET)) {
        Token lb = Consume(p);
        TokFree(&lb);
        Node *idx = ParserExpr(p);
        Token rb = Expect(p, TRBRACKET);
        TokFree(&rb);
        Node *n = NodeNew(NOPTCHAIN, line);
        n->optchain.obj = expr;
        n->optchain.field = NULL;
        n->optchain.idx = idx;
        expr = n;
      } else {
        Token fn;
        if (ParserIsMemberIdentLike(&p->cur)) {
          fn = Consume(p);
        } else {
          fn = Expect(p, TIDENT);
        }
        char *field = fn.val ? strdup(fn.val) : strdup("");
        TokFree(&fn);
        Node *n = NodeNew(NOPTCHAIN, line);
        n->optchain.obj = expr;
        n->optchain.field = field;
        n->optchain.idx = NULL;
        expr = n;
      }
    } else if (Check(p, TQUESTION)) {
      if (!IsTernary(p)) {
        Token qt = Consume(p);
        TokFree(&qt);
        Node *n = NodeNew(NTRYPROPAGATE, line);
        n->single.expr = expr;
        expr = n;
      } else {
        break;
      }
    } else if (CheckIsStructInit(p)) {
      char *tname = ReConstructTypeName(expr);
      if (tname) {
        Node *si = ParseStructinit(p, tname);
        free(tname);
        NodeFree(expr);
        expr = si;
      } else {
        break;
      }
    } else if (CheckIsTrailingLambda(p)) {
      Node *lam = ParseTrailingLambda(p);
      Node *n = NodeNew(NCALL, line);
      n->call.callee = expr;
      n->call.args = malloc(sizeof(Node *));
      n->call.args[0] = lam;
      n->call.argc = 1;
      n->call.isspread = calloc(1, sizeof(int));
      n->call.targs = NULL;
      n->call.tc = 0;
      expr = n;
    } else if (Check(p, TAS)) {
      Token astok = Consume(p);
      TokFree(&astok);
      char *targettype = ParseType(p);
      Node *n = NodeNew(NCAST, line);
      n->cast.expr = expr;
      n->cast.targettype = targettype;
      expr = n;
    } else
      break;
  }
  return expr;
}

Node *ParsePrimary(Parser *p) {
  int line = p->cur.line;
  if (Check(p, TAT) &&
      (Check2(p, TIDENT) &&
       (!strcmp(p->peek.val, "toJson") || !strcmp(p->peek.val, "toBytes") ||
        !strcmp(p->peek.val, "hash") || !strcmp(p->peek.val, "debugStr") ||
        !strcmp(p->peek.val, "typeInfo") || !strcmp(p->peek.val, "fields")))) {
    Token at = Consume(p);
    TokFree(&at);
    Token id = Consume(p);
    Token lp = Expect(p, TLPAREN);
    TokFree(&lp);
    Node *arg = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    Node *n = NodeNew(NCALL, line);
    Node *callee = NodeNew(NIDENT, line);
    char buf[64];
    snprintf(buf, sizeof(buf), "@%s", id.val);
    callee->sval = strdup(buf);
    n->call.callee = callee;
    n->call.argc = 1;
    n->call.args = malloc(sizeof(Node *));
    n->call.isspread = calloc(1, sizeof(int));
    n->call.args[0] = arg;
    TokFree(&id);
    return n;
  }
  if (Check(p, TAT) &&
      (Check2(p, TIDENT) && (!strcmp(p->peek.val, "embedFile") ||
                             !strcmp(p->peek.val, "embed_file") ||
                             !strcmp(p->peek.val, "embedFileSize") ||
                             !strcmp(p->peek.val, "embed_file_size")))) {
    Token at = Consume(p);
    TokFree(&at);
    Token id = Consume(p);
    Token lp = Expect(p, TLPAREN);
    TokFree(&lp);
    Token str = (Check(p, TRAWSTRLIT) ? Consume(p) : Expect(p, TSTRLIT));
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    Node *n = NodeNew(NCALL, line);
    Node *callee = NodeNew(NIDENT, line);
    char buf[64];
    snprintf(buf, sizeof(buf), "@%s", id.val);
    callee->sval = strdup(buf);
    n->call.callee = callee;
    n->call.argc = 1;
    n->call.args = malloc(sizeof(Node *));
    n->call.isspread = calloc(1, sizeof(int));
    Node *arg = NodeNew(NSTR, line);
    arg->sval = strdup(str.val);
    n->call.args[0] = arg;
    TokFree(&id);
    TokFree(&str);
    return n;
  }
  if (Check(p, TINT) || Check(p, TINTLIT)) {
    Token t = Consume(p);
    Node *n = NodeNew(NINT, line);
    n->ival = atoll(t.val);
    TokFree(&t);
    return n;
  }
  if (Check(p, TFLOAT) || Check(p, TFLOATLIT)) {
    Token t = Consume(p);
    Node *n = NodeNew(NFLOAT, line);
    n->fval = atof(t.val);
    TokFree(&t);
    return n;
  }
  if (Check(p, TRAWSTRLIT)) {
    Token t = Consume(p);
    Node *n = NodeNew(NSTR, line);
    n->sval = strdup(t.val);
    TokFree(&t);
    return n;
  }
  if (Check(p, TSTR) || Check(p, TSTRLIT)) {
    Token t = Consume(p);
    Node *n = ParseInterpolatedStr(t.val, line);
    TokFree(&t);
    return n;
  }
  if (Check(p, TTRUE) || Check(p, TFALSE)) {
    Token t = Consume(p);
    Node *n = NodeNew(NBOOL, line);
    n->ival = (strcmp(t.val, "true") == 0) ? 1 : 0;
    TokFree(&t);
    return n;
  }
  if (Check(p, TNULL)) {
    Token t = Consume(p);
    TokFree(&t);
    return NodeNew(NNULL, line);
  }
  if (Check(p, TINPUT)) {
    if (Check2(p, TLPAREN)) {
      int line = p->cur.line;
      Token kw = Consume(p);
      TokFree(&kw);
      Node *promptnode = NULL;
      Token lp = Consume(p);
      TokFree(&lp);
      if (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        promptnode = ParserExpr(p);
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *n = NodeNew(NINPUT, line);
      n->single.var = NULL;
      n->single.expr = promptnode;
      return n;
    } else {
      int line = p->cur.line;
      Token kw = Consume(p);
      Node *n = NodeNew(NIDENT, line);
      n->sval = strdup(kw.val ? kw.val : "input");
      TokFree(&kw);
      return n;
    }
  }
  if (Check(p, TMATCH)) {
    return ParsePatternMatch(p);
  }
  if (Check(p, TNURSERY)) {
    return ParseNursery(p);
  }
  if (Check(p, TREGION)) {
    return ParseRegion(p);
  }
  if (Check(p, TACTOR)) {
    int line = p->cur.line;
    Token t = Consume(p);
    Node *n = NodeNew(NIDENT, line);
    n->sval = strdup("actor");
    TokFree(&t);
    return n;
  }
  if (Check(p, TGPU)) {
    int line = p->cur.line;
    Token t = Consume(p);
    TokFree(&t);
    Node *callee = NodeNew(NIDENT, line);
    callee->sval = strdup("GpuGetGlobalState");
    Node *call = NodeNew(NCALL, line);
    call->call.callee = callee;
    call->call.argc = 0;
    call->call.args = NULL;
    call->call.isspread = NULL;
    call->call.tc = 0;
    call->call.targs = NULL;
    return call;
  }
  if (Check(p, TPERFORM)) {
    return ParsePerform(p);
  }
  if (Check(p, THANDLE)) {
    return ParseHandle(p);
  }
  if (Check(p, TRESUME)) {
    return ParseResume(p);
  }
  if (Check(p, TATOMIC)) {
    return ParseAtomic(p);
  }
  if (Check(p, TUNSAFE)) {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    Node *stmt = NULL;
    if (Check(p, TLBRACE)) {
      stmt = ParseBlock(p);
    } else {
      stmt = ParseStmt(p);
    }
    Node *n = NodeNew(NUNSAFE, line);
    n->single.expr = stmt;
    return n;
  }
  if (Check(p, TFN)) {
    static int anoncounter = 0;
    char anonname[64];
    snprintf(anonname, sizeof(anonname), "__anon_%d", anoncounter++);
    int fnline = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    return ParseFnBody(p, fnline, strdup(anonname));
  }
  if (Check(p, TASM)) {
    int line = p->cur.line;
    Token kw = Consume(p);
    TokFree(&kw);
    char *asm_str = NULL;
    if (Check(p, TLPAREN)) {
      Token lp = Consume(p);
      TokFree(&lp);
      if (Check(p, TSTR) || Check(p, TSTRLIT) || Check(p, TRAWSTRLIT)) {
        Token st = Consume(p);
        asm_str = strdup(st.val);
        TokFree(&st);
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
    } else if (Check(p, TLBRACE)) {
      Token lb = Consume(p);
      TokFree(&lb);
      TypeStr ts;
      TypeStrInit(&ts);
      while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
        Token t = Consume(p);
        TypeStrAppend(&ts, t.val);
        TypeStrAppend(&ts, " ");
        TokFree(&t);
      }
      Token rb = Expect(p, TRBRACE);
      TokFree(&rb);
      asm_str = ts.buf;
    } else if (Check(p, TSTR) || Check(p, TSTRLIT) || Check(p, TRAWSTRLIT)) {
      Token st = Consume(p);
      asm_str = strdup(st.val);
      TokFree(&st);
    }
    Node *n = NodeNew(NASM, line);
    n->asmstmt.code = asm_str ? asm_str : strdup("");
    return n;
  }
  if (Check(p, TCOMPTIME) ||
      (Check(p, TIDENT) && strcmp(p->cur.val, "comptime") == 0)) {
    int line = p->cur.line;
    Token ct = Consume(p);
    TokFree(&ct);
    Node *expr = NULL;
    if (Check(p, TLBRACE)) {
      expr = ParseBlock(p);
    } else {
      expr = ParsePostfix(p);
    }
    Node *n = NodeNew(NCONST_EVAL, line);
    n->single.expr = expr;
    return n;
  }
  if (Check(p, TIDENT) || Check(p, TACTOR) || Check(p, TINT) ||
      Check(p, TFLOAT) || Check(p, TSTR) || Check(p, TBOOL) ||
      Check(p, TVOID) || Check(p, TTYPE)) {
    Token t = Consume(p);
    char *name = strdup(t.val);
    TokFree(&t);

    /* Consume :: path segments: ident::ident::... or ident::* */
    while (Check(p, TCOLONCOLON)) {
      if (p->peek.type != TIDENT && p->peek.type != TSTAR) {
        break;
      }
      Token cctok = Consume(p);
      TokFree(&cctok);
      if (Check(p, TIDENT)) {
        Token seg = Consume(p);
        int newlen = (int)(strlen(name) + 2 + strlen(seg.val) + 1);
        char *newname = malloc(newlen);
        snprintf(newname, newlen, "%s::%s", name, seg.val);
        free(name);
        name = newname;
        TokFree(&seg);
      } else if (Check(p, TSTAR)) {
        Token star = Consume(p);
        TokFree(&star);
        int newlen = (int)(strlen(name) + 4);
        char *newname = malloc(newlen);
        snprintf(newname, newlen, "%s::*", name);
        free(name);
        name = newname;
        break;
      }
    }

    if (Check(p, TLBRACE) && CheckIsStructInit(p)) {
      Node *si = ParseStructinit(p, name);
      free(name);
      return si;
    }
    Node *n = NodeNew(NIDENT, line);
    n->sval = name;
    return n;
  }
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    Node *first = ParserExpr(p);
    if (Check(p, TCOMMA)) {
      int cap = 4;
      int count = 0;
      Node **elems = malloc(cap * sizeof(Node *));
      elems[count++] = first;
      while (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
        if (Check(p, TRPAREN))
          break;
        if (count == cap) {
          cap *= 2;
          elems = realloc(elems, cap * sizeof(Node *));
        }
        elems[count++] = ParserExpr(p);
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *n = NodeNew(NTUPLE, line);
      n->tuple.elems = elems;
      n->tuple.count = count;
      return n;
    }
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    return first;
  }
  if (Check(p, TLBRACKET)) {
    Token lb = Consume(p);
    TokFree(&lb);
    int ec = 0, ecap = 4;
    Node **elems = malloc(ecap * sizeof(Node *));
    int *isspread = calloc(ecap, sizeof(int));
    int first = 1;
    while (!Check(p, TRBRACKET) && !Check(p, TEOF)) {
      if (ec == ecap) {
        ecap *= 2;
        elems = realloc(elems, ecap * sizeof(Node *));
        isspread = realloc(isspread, ecap * sizeof(int));
      }
      isspread[ec] = 0;
      if (Check(p, TDOTDOTDOT)) {
        Token dt = Consume(p);
        TokFree(&dt);
        isspread[ec] = 1;
      }
      Node *expr = ParserExpr(p);
      if (first && Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
        Node *c_expr = ParserExpr(p);
        Token rb = Expect(p, TRBRACKET);
        TokFree(&rb);
        if (c_expr && c_expr->type == NINT && c_expr->ival > 0 &&
            c_expr->ival <= 1048576) {
          int rcount = (int)c_expr->ival;
          Node **repeats = malloc((size_t)rcount * sizeof(Node *));
          int *rsp = calloc((size_t)rcount, sizeof(int));
          NodeFree(c_expr);
          free(elems);
          free(isspread);
          if (!repeats || !rsp) {
            free(repeats);
            free(rsp);
            NodeFree(expr);
            p->err = 1;
            return NodeNew(NNULL, line);
          }
          repeats[0] = expr;
          for (int i = 1; i < rcount; i++) {
            repeats[i] = NodeCopy(expr);
          }
          Node *n = NodeNew(NARRLIT, line);
          n->arrlit.elems = repeats;
          n->arrlit.count = rcount;
          n->arrlit.isspread = rsp;
          return n;
        }
        if (!p->suppresserrors) {
          fprintf(stderr, "Syntax error on line %d: array repeat count must be a positive integer literal\n", line);
          p->error_count++;
        }
        p->err = 1;
        if (expr) NodeFree(expr);
        if (c_expr) NodeFree(c_expr);
        free(elems);
        free(isspread);
        return NodeNew(NNULL, line);
      }
      if (first && Check(p, TFOR)) {
        Token fortok = Consume(p);
        TokFree(&fortok);
        Token vartok = Expect(p, TIDENT);
        char *varname = strdup(vartok.val);
        TokFree(&vartok);
        Token intok = Expect(p, TIN);
        TokFree(&intok);
        Node *iterexpr = ParserExpr(p);
        Node *condexpr = NULL;
        if (Match(p, TIF)) {
          condexpr = ParserExpr(p);
        }
        Token rb = Expect(p, TRBRACKET);
        TokFree(&rb);
        static int listcompcounter = 0;
        char listname[64];
        snprintf(listname, sizeof(listname), "__comp_%d", listcompcounter++);
        Node *vardecl = NodeNew(NVARDECL, line);
        vardecl->decl.name = strdup(listname);
        vardecl->decl.tname = NULL;
        vardecl->decl.init = NodeNew(NARRLIT, line);
        vardecl->decl.init->arrlit.elems = NULL;
        vardecl->decl.init->arrlit.count = 0;
        vardecl->decl.init->arrlit.isspread = NULL;
        vardecl->decl.isconstflag = 0;
        Node *appendcall = NodeNew(NCALL, line);
        appendcall->call.callee = NodeNew(NIDENT, line);
        appendcall->call.callee->sval = strdup("append");
        appendcall->call.argc = 2;
        appendcall->call.args = malloc(2 * sizeof(Node *));
        appendcall->call.args[0] = NodeNew(NIDENT, line);
        appendcall->call.args[0]->sval = strdup(listname);
        appendcall->call.args[1] = expr;
        appendcall->call.isspread = calloc(2, sizeof(int));
        appendcall->call.tc = 0;
        appendcall->call.targs = NULL;
        Node *appendstmt = NodeNew(NEXPRSTMT, line);
        appendstmt->single.expr = appendcall;
        appendstmt->single.var = NULL;
        Node *loopbody = NULL;
        if (condexpr) {
          Node *ifnode = NodeNew(NIF, line);
          ifnode->ifn.cond = condexpr;
          ifnode->ifn.then = appendstmt;
          ifnode->ifn.els = NULL;
          loopbody = ifnode;
        } else {
          loopbody = appendstmt;
        }
        Node *blockbody = NodeNew(NBLOCK, line);
        blockbody->block.count = 1;
        blockbody->block.stmts = malloc(sizeof(Node *));
        blockbody->block.stmts[0] = loopbody;
        Node *forin = NodeNew(NFORIN, line);
        forin->forin.var = varname;
        forin->forin.iter = iterexpr;
        forin->forin.body = blockbody;
        Node *retexpr = NodeNew(NIDENT, line);
        retexpr->sval = strdup(listname);
        Node *retstmt = NodeNew(NEXPRSTMT, line);
        retstmt->single.expr = retexpr;
        retstmt->single.var = NULL;
        Node *block = NodeNew(NBLOCK, line);
        block->block.count = 3;
        block->block.stmts = malloc(3 * sizeof(Node *));
        block->block.stmts[0] = vardecl;
        block->block.stmts[1] = forin;
        block->block.stmts[2] = retstmt;
        free(elems);
        free(isspread);
        return block;
      }
      elems[ec] = expr;
      ec++;
      first = 0;
      if (!Check(p, TRBRACKET)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rb = Expect(p, TRBRACKET);
    TokFree(&rb);
    Node *n = NodeNew(NARRLIT, line);
    n->arrlit.elems = elems;
    n->arrlit.count = ec;
    n->arrlit.isspread = isspread;
    return n;
  }
  // struct initializer: { ...base, field: val } or { field: val }
  if (CheckIsStructInit(p)) {
    return ParseStructinit(p, NULL);
  }
  // map literal: { "key": expr, ... }
  if (Check(p, TLBRACE)) {
    Token lb = Consume(p);
    TokFree(&lb);
    int mc = 0, mcap = 4;
    char **keys = malloc(mcap * sizeof(char *));
    Node **vals = malloc(mcap * sizeof(Node *));
    while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
      if (mc == mcap) {
        mcap *= 2;
        keys = realloc(keys, mcap * sizeof(char *));
        vals = realloc(vals, mcap * sizeof(Node *));
      }
      // key can be string literal or identifier
      char *key = NULL;
      if (Check(p, TSTRLIT) || Check(p, TRAWSTRLIT)) {
        Token kt = Consume(p);
        key = strdup(kt.val);
        TokFree(&kt);
      } else {
        Token kt;
        if (ParserIsMemberIdentLike(&p->cur)) {
          kt = Consume(p);
        } else {
          kt = Expect(p, TIDENT);
        }
        key = strdup(kt.val);
        TokFree(&kt);
      }
      Token co = Expect(p, TCOLON);
      TokFree(&co);
      Node *val = ParserExpr(p);
      keys[mc] = key;
      vals[mc] = val;
      mc++;
      if (!Check(p, TRBRACE)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rb = Expect(p, TRBRACE);
    TokFree(&rb);
    Node *n = NodeNew(NMAPLIT, line);
    n->maplit.keys = keys;
    n->maplit.vals = vals;
    n->maplit.count = mc;
    return n;
  }
  if (Check(p, TNEW)) {
    Token kw = Consume(p);
    TokFree(&kw);
    Token tn = Expect(p, TIDENT);
    Node *n = NodeNew(NNEW, line);
    n->newobj.name = strdup(tn.val);
    TokFree(&tn);

    char **targs = NULL;
    int tc = 0;
    if (Check(p, TLT)) {
      Token lt = Consume(p);
      TokFree(&lt);
      int tcap = 4;
      targs = malloc(tcap * sizeof(char *));
      while (!ParserCheckGT(p) && !Check(p, TEOF)) {
        char *arg = ParseType(p);
        if (tc == tcap) {
          tcap *= 2;
          targs = realloc(targs, tcap * sizeof(char *));
        }
        targs[tc++] = arg;
        if (!ParserCheckGT(p)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token gt = ParserConsumeGT(p);
      TokFree(&gt);
    }
    n->newobj.targs = targs;
    n->newobj.tc = tc;

    Token lp = Expect(p, TLPAREN);
    TokFree(&lp);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    return n;
  }
  if (Check(p, TDOTDOTDOT)) {
    if (p->recursion_depth >= PARSER_MAX_RECURSION_DEPTH) {
      if (!p->suppresserrors) {
        fprintf(stderr, "Syntax error on line %d: spread nesting exceeds maximum recursion depth\n", line);
        p->error_count++;
      }
      p->err = 1;
      Token dt = Consume(p);
      TokFree(&dt);
      return NodeNew(NNULL, line);
    }
    p->recursion_depth++;
    Token dt = Consume(p);
    TokFree(&dt);
    Node *expr = ParsePrimary(p);
    p->recursion_depth--;
    Node *n = NodeNew(NSPREAD, line);
    n->spread.expr = expr;
    return n;
  }
  if (!p->suppresserrors) {
    if (p->error_count < 50) {
      fprintf(stderr, "Parser error on line %d: unexpected token '%s'\n", line,
              p->cur.val);
    } else if (p->error_count == 50) {
      fprintf(stderr, "... (further syntax errors suppressed)\n");
    }
    p->error_count++;
  }
  p->err = 1;
  Token bad = Consume(p);
  TokFree(&bad);
  return NodeNew(NNULL, line);
}

Node *Parse(const char *source, int *haderror) {
  Parser p;
  memset(&p, 0, sizeof(Parser));
  p.lex = LexNew(source);
  p.err = 0;
  p.suppresserrors = 0;
  p.recursion_depth = 0;
  p.error_count = 0;
  p.delim_depth = 0;
  p.cur = LexNext(&p.lex);
  p.peek = LexNext(&p.lex);

  Node *prog = NodeNew(NPROGRAM, 1);
  int cap = 16;
  prog->block.stmts = malloc(cap * sizeof(Node *));
  prog->block.count = 0;
  while (!Check(&p, TEOF)) {
    size_t prev_pos = p.lex.pos;
    TType prev_type = p.cur.type;
    int prev_q = p.lex.queued_count;
    Node *s = ParseStmt(&p);
    if (!s) {
      if (p.lex.pos == prev_pos && p.cur.type == prev_type &&
          p.lex.queued_count == prev_q) {
        ParseSynchronize(&p);
        if (p.lex.pos == prev_pos && p.cur.type == prev_type &&
            p.lex.queued_count == prev_q && !Check(&p, TEOF)) {
          Token skip = Consume(&p);
          TokFree(&skip);
        }
      }
      continue;
    }
    if (prog->block.count == cap) {
      cap *= 2;
      prog->block.stmts = realloc(prog->block.stmts, cap * sizeof(Node *));
    }
    prog->block.stmts[prog->block.count++] = s;
  }
  if (p.delim_depth > 0 && !p.suppresserrors) {
    if (!p.err) {
      fprintf(stderr,
              "Syntax error: unexpected EOF with %d unclosed delimiter(s)\n",
              p.delim_depth);
      EmitUnclosedDelimiterDiagnostic(&p);
    }
    p.err = 1;
  }
  TokFree(&p.cur);
  TokFree(&p.peek);
  LexFree(&p.lex);
  if (haderror)
    *haderror = p.err;
  return prog;
}

Node *ParseExpr(const char *source, int *haderror) {
  Parser p;
  memset(&p, 0, sizeof(Parser));
  p.lex = LexNew(source);
  p.err = 0;
  p.suppresserrors = 0;
  p.recursion_depth = 0;
  p.error_count = 0;
  p.delim_depth = 0;
  p.cur = LexNext(&p.lex);
  p.peek = LexNext(&p.lex);
  Node *expr = ParserExpr(&p);
  if (!Check(&p, TEOF)) {
    p.err = 1;
  }
  TokFree(&p.cur);
  TokFree(&p.peek);
  LexFree(&p.lex);
  if (haderror)
    *haderror = p.err;
  return expr;
}

static volatile int hyg_counter = 0;

static void FindAndRenameLocals(Node *node, char **pnames, int pc,
                                char ***old_names, char ***new_names,
                                int *count, int *cap) {
  if (!node)
    return;

  if (node->type == NVARDECL || node->type == NCONSTDECL) {
    char *name = node->decl.name;
    if (name) {
      int is_param = 0;
      for (int i = 0; i < pc; i++) {
        if (strcmp(name, pnames[i]) == 0) {
          is_param = 1;
          break;
        }
      }
      if (!is_param) {
        int idx = -1;
        for (int i = 0; i < *count; i++) {
          if (strcmp((*old_names)[i], name) == 0) {
            idx = i;
            break;
          }
        }
        if (idx < 0) {
          char newname[256];
          int hid = AtomicIncrement(&hyg_counter);
          snprintf(newname, sizeof(newname), "__hyg_%s_%d", name, hid);
          if (*count >= *cap) {
            int ncap = *cap * 2;
            char **no =
                (char **)realloc(*old_names, (size_t)ncap * sizeof(char *));
            char **nn =
                (char **)realloc(*new_names, (size_t)ncap * sizeof(char *));
            if (!no || !nn) {
              if (no)
                *old_names = no;
              if (nn)
                *new_names = nn;
              return;
            }
            *old_names = no;
            *new_names = nn;
            *cap = ncap;
          }
          (*old_names)[*count] = strdup(name);
          (*new_names)[*count] = strdup(newname);
          (*count)++;

          free(node->decl.name);
          node->decl.name = strdup(newname);
        } else {
          free(node->decl.name);
          node->decl.name = strdup((*new_names)[idx]);
        }
      }
    }
  }

  if (node->type == NFNDECL) {
    char *name = node->fn.name;
    if (name && !strchr(name, '.')) {
      int is_param = 0;
      for (int i = 0; i < pc; i++) {
        if (strcmp(name, pnames[i]) == 0) {
          is_param = 1;
          break;
        }
      }
      if (!is_param) {
        int idx = -1;
        for (int i = 0; i < *count; i++) {
          if (strcmp((*old_names)[i], name) == 0) {
            idx = i;
            break;
          }
        }
        if (idx < 0) {
          char newname[256];
          int hid = AtomicIncrement(&hyg_counter);
          snprintf(newname, sizeof(newname), "__hyg_%s_%d", name, hid);
          if (*count >= *cap) {
            int ncap = *cap * 2;
            char **no =
                (char **)realloc(*old_names, (size_t)ncap * sizeof(char *));
            char **nn =
                (char **)realloc(*new_names, (size_t)ncap * sizeof(char *));
            if (!no || !nn) {
              if (no)
                *old_names = no;
              if (nn)
                *new_names = nn;
              return;
            }
            *old_names = no;
            *new_names = nn;
            *cap = ncap;
          }
          (*old_names)[*count] = strdup(name);
          (*new_names)[*count] = strdup(newname);
          (*count)++;

          free(node->fn.name);
          node->fn.name = strdup(newname);
        } else {
          free(node->fn.name);
          node->fn.name = strdup((*new_names)[idx]);
        }
      }
    }
  }

  switch (node->type) {
  case NBINOP:
    FindAndRenameLocals(node->binop.left, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->binop.right, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NUNOP:
    FindAndRenameLocals(node->unop.operand, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NVARDECL:
  case NCONSTDECL:
    FindAndRenameLocals(node->decl.init, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->decl.isconst, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NFNDECL:
  case NMACRODECL:
    if (node->fn.pdefaults) {
      for (int i = 0; i < node->fn.pc; i++) {
        FindAndRenameLocals(node->fn.pdefaults[i], pnames, pc, old_names,
                            new_names, count, cap);
      }
    }
    FindAndRenameLocals(node->fn.body, pnames, pc, old_names, new_names, count,
                        cap);
    break;
  case NBLOCK:
  case NPROGRAM:
    for (int i = 0; i < node->block.count; i++) {
      FindAndRenameLocals(node->block.stmts[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  case NIF:
    FindAndRenameLocals(node->ifn.cond, pnames, pc, old_names, new_names, count,
                        cap);
    FindAndRenameLocals(node->ifn.then, pnames, pc, old_names, new_names, count,
                        cap);
    FindAndRenameLocals(node->ifn.els, pnames, pc, old_names, new_names, count,
                        cap);
    break;
  case NTERNARY:
    FindAndRenameLocals(node->ternary.cond, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->ternary.tval, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->ternary.fval, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NWHILE:
    FindAndRenameLocals(node->whilen.cond, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->whilen.body, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NFOR:
    if (node->forn.init)
      FindAndRenameLocals(node->forn.init, pnames, pc, old_names, new_names,
                          count, cap);
    if (node->forn.cond)
      FindAndRenameLocals(node->forn.cond, pnames, pc, old_names, new_names,
                          count, cap);
    if (node->forn.post)
      FindAndRenameLocals(node->forn.post, pnames, pc, old_names, new_names,
                          count, cap);
    FindAndRenameLocals(node->forn.body, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NFORIN:
    FindAndRenameLocals(node->forin.iter, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->forin.body, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NEXPRSTMT:
  case NRETURN:
    FindAndRenameLocals(node->single.expr, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NTRYCATCH:
    FindAndRenameLocals(node->trycatch.tryblock, pnames, pc, old_names,
                        new_names, count, cap);
    FindAndRenameLocals(node->trycatch.catchblock, pnames, pc, old_names,
                        new_names, count, cap);
    if (node->trycatch.finallyblock)
      FindAndRenameLocals(node->trycatch.finallyblock, pnames, pc, old_names,
                          new_names, count, cap);
    break;
  case NTHROW:
    FindAndRenameLocals(node->throwstmt.expr, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NCOALESCE:
    FindAndRenameLocals(node->coalesce.left, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->coalesce.right, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NOPTCHAIN:
    FindAndRenameLocals(node->optchain.obj, pnames, pc, old_names, new_names,
                        count, cap);
    if (node->optchain.idx)
      FindAndRenameLocals(node->optchain.idx, pnames, pc, old_names, new_names,
                          count, cap);
    break;
  case NSTRUCTINIT:
    if (node->structinit.spread)
      FindAndRenameLocals(node->structinit.spread, pnames, pc, old_names,
                          new_names, count, cap);
    for (int i = 0; i < node->structinit.fc; i++) {
      FindAndRenameLocals(node->structinit.fvals[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  case NCHAINEDCMP:
    for (int i = 0; i < node->chainedcmp.count; i++) {
      FindAndRenameLocals(node->chainedcmp.exprs[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  case NRANGE:
    FindAndRenameLocals(node->range.start, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->range.end, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NASSIGN:
    FindAndRenameLocals(node->assign.target, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->assign.value, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NCALL:
  case NMACROCALL:
  case NTEMPLATECALL:
    FindAndRenameLocals(node->call.callee, pnames, pc, old_names, new_names,
                        count, cap);
    for (int i = 0; i < node->call.argc; i++) {
      FindAndRenameLocals(node->call.args[i], pnames, pc, old_names, new_names,
                          count, cap);
    }
    break;
  case NINDEX:
    FindAndRenameLocals(node->index.arr, pnames, pc, old_names, new_names,
                        count, cap);
    FindAndRenameLocals(node->index.idx, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NMEMBER:
    FindAndRenameLocals(node->member.obj, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NARRLIT:
    for (int i = 0; i < node->arrlit.count; i++) {
      FindAndRenameLocals(node->arrlit.elems[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  case NTUPLE:
    for (int i = 0; i < node->tuple.count; i++) {
      FindAndRenameLocals(node->tuple.elems[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  case NMAPLIT:
    for (int i = 0; i < node->maplit.count; i++) {
      FindAndRenameLocals(node->maplit.vals[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  case NINC:
  case NDEC:
    FindAndRenameLocals(node->incdec.expr, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NAWAIT:
    FindAndRenameLocals(node->awaitn.expr, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NSPAWN:
    FindAndRenameLocals(node->spawnn.expr, pnames, pc, old_names, new_names,
                        count, cap);
    break;
  case NSELECT:
    for (int i = 0; i < node->selectn.count; i++) {
      FindAndRenameLocals(node->selectn.bodies[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    if (node->selectn.defaultbody)
      FindAndRenameLocals(node->selectn.defaultbody, pnames, pc, old_names,
                          new_names, count, cap);
    break;
  case NMATCH:
    FindAndRenameLocals(node->match.expr, pnames, pc, old_names, new_names,
                        count, cap);
    for (int i = 0; i < node->match.count; i++) {
      FindAndRenameLocals(node->match.bodies[i], pnames, pc, old_names,
                          new_names, count, cap);
    }
    break;
  default:
    break;
  }
}

static void SubstituteHygIdents(Node *node, char **old_names, char **new_names,
                                int count) {
  if (!node)
    return;

  if (node->type == NIDENT && node->sval) {
    for (int i = 0; i < count; i++) {
      if (strcmp(node->sval, old_names[i]) == 0) {
        free(node->sval);
        node->sval = strdup(new_names[i]);
        break;
      }
    }
  }

  switch (node->type) {
  case NBINOP:
    SubstituteHygIdents(node->binop.left, old_names, new_names, count);
    SubstituteHygIdents(node->binop.right, old_names, new_names, count);
    break;
  case NUNOP:
    SubstituteHygIdents(node->unop.operand, old_names, new_names, count);
    break;
  case NREF:
  case NMUTREF:
    SubstituteHygIdents(node->refnode.expr, old_names, new_names, count);
    break;
  case NVARDECL:
  case NCONSTDECL:
    SubstituteHygIdents(node->decl.init, old_names, new_names, count);
    SubstituteHygIdents(node->decl.isconst, old_names, new_names, count);
    break;
  case NFNDECL:
  case NMACRODECL:
    if (node->fn.pdefaults) {
      for (int i = 0; i < node->fn.pc; i++) {
        SubstituteHygIdents(node->fn.pdefaults[i], old_names, new_names, count);
      }
    }
    SubstituteHygIdents(node->fn.body, old_names, new_names, count);
    break;
  case NBLOCK:
  case NPROGRAM:
    for (int i = 0; i < node->block.count; i++) {
      SubstituteHygIdents(node->block.stmts[i], old_names, new_names, count);
    }
    break;
  case NIF:
    SubstituteHygIdents(node->ifn.cond, old_names, new_names, count);
    SubstituteHygIdents(node->ifn.then, old_names, new_names, count);
    SubstituteHygIdents(node->ifn.els, old_names, new_names, count);
    break;
  case NTERNARY:
    SubstituteHygIdents(node->ternary.cond, old_names, new_names, count);
    SubstituteHygIdents(node->ternary.tval, old_names, new_names, count);
    SubstituteHygIdents(node->ternary.fval, old_names, new_names, count);
    break;
  case NWHILE:
    SubstituteHygIdents(node->whilen.cond, old_names, new_names, count);
    SubstituteHygIdents(node->whilen.body, old_names, new_names, count);
    break;
  case NFOR:
    if (node->forn.init)
      SubstituteHygIdents(node->forn.init, old_names, new_names, count);
    if (node->forn.cond)
      SubstituteHygIdents(node->forn.cond, old_names, new_names, count);
    if (node->forn.post)
      SubstituteHygIdents(node->forn.post, old_names, new_names, count);
    SubstituteHygIdents(node->forn.body, old_names, new_names, count);
    break;
  case NFORIN:
    SubstituteHygIdents(node->forin.iter, old_names, new_names, count);
    SubstituteHygIdents(node->forin.body, old_names, new_names, count);
    break;
  case NEXPRSTMT:
  case NRETURN:
    SubstituteHygIdents(node->single.expr, old_names, new_names, count);
    break;
  case NTRYCATCH:
    SubstituteHygIdents(node->trycatch.tryblock, old_names, new_names, count);
    SubstituteHygIdents(node->trycatch.catchblock, old_names, new_names, count);
    if (node->trycatch.finallyblock)
      SubstituteHygIdents(node->trycatch.finallyblock, old_names, new_names,
                          count);
    break;
  case NTHROW:
    SubstituteHygIdents(node->throwstmt.expr, old_names, new_names, count);
    break;
  case NCOALESCE:
    SubstituteHygIdents(node->coalesce.left, old_names, new_names, count);
    SubstituteHygIdents(node->coalesce.right, old_names, new_names, count);
    break;
  case NOPTCHAIN:
    SubstituteHygIdents(node->optchain.obj, old_names, new_names, count);
    if (node->optchain.idx)
      SubstituteHygIdents(node->optchain.idx, old_names, new_names, count);
    break;
  case NSTRUCTINIT:
    if (node->structinit.spread)
      SubstituteHygIdents(node->structinit.spread, old_names, new_names, count);
    for (int i = 0; i < node->structinit.fc; i++) {
      SubstituteHygIdents(node->structinit.fvals[i], old_names, new_names,
                          count);
    }
    break;
  case NCHAINEDCMP:
    for (int i = 0; i < node->chainedcmp.count; i++) {
      SubstituteHygIdents(node->chainedcmp.exprs[i], old_names, new_names,
                          count);
    }
    break;
  case NRANGE:
    SubstituteHygIdents(node->range.start, old_names, new_names, count);
    SubstituteHygIdents(node->range.end, old_names, new_names, count);
    break;
  case NASSIGN:
    SubstituteHygIdents(node->assign.target, old_names, new_names, count);
    SubstituteHygIdents(node->assign.value, old_names, new_names, count);
    break;
  case NCALL:
  case NMACROCALL:
  case NTEMPLATECALL:
    SubstituteHygIdents(node->call.callee, old_names, new_names, count);
    for (int i = 0; i < node->call.argc; i++) {
      SubstituteHygIdents(node->call.args[i], old_names, new_names, count);
    }
    break;
  case NINDEX:
    SubstituteHygIdents(node->index.arr, old_names, new_names, count);
    SubstituteHygIdents(node->index.idx, old_names, new_names, count);
    break;
  case NMEMBER:
    SubstituteHygIdents(node->member.obj, old_names, new_names, count);
    break;
  case NARRLIT:
    for (int i = 0; i < node->arrlit.count; i++) {
      SubstituteHygIdents(node->arrlit.elems[i], old_names, new_names, count);
    }
    break;
  case NTUPLE:
    for (int i = 0; i < node->tuple.count; i++) {
      SubstituteHygIdents(node->tuple.elems[i], old_names, new_names, count);
    }
    break;
  case NMAPLIT:
    for (int i = 0; i < node->maplit.count; i++) {
      SubstituteHygIdents(node->maplit.vals[i], old_names, new_names, count);
    }
    break;
  case NINC:
  case NDEC:
    SubstituteHygIdents(node->incdec.expr, old_names, new_names, count);
    break;
  case NAWAIT:
    SubstituteHygIdents(node->awaitn.expr, old_names, new_names, count);
    break;
  case NSPAWN:
    SubstituteHygIdents(node->spawnn.expr, old_names, new_names, count);
    break;
  case NSELECT:
    for (int i = 0; i < node->selectn.count; i++) {
      SubstituteHygIdents(node->selectn.bodies[i], old_names, new_names, count);
    }
    if (node->selectn.defaultbody)
      SubstituteHygIdents(node->selectn.defaultbody, old_names, new_names,
                          count);
    break;
  case NMATCH:
    SubstituteHygIdents(node->match.expr, old_names, new_names, count);
    for (int i = 0; i < node->match.count; i++) {
      SubstituteHygIdents(node->match.bodies[i], old_names, new_names, count);
    }
    break;
  default:
    break;
  }
}

Node *ASTMacroExpand(Node *body, char **pnames, Node **args, int pc) {
  Node *expanded = NodeCopy(body);

  int hyg_cap = 8, hyg_count = 0;
  char **old_names = malloc(hyg_cap * sizeof(char *));
  char **new_names = malloc(hyg_cap * sizeof(char *));
  FindAndRenameLocals(expanded, pnames, pc, &old_names, &new_names, &hyg_count,
                      &hyg_cap);
  if (hyg_count > 0) {
    SubstituteHygIdents(expanded, old_names, new_names, hyg_count);
    for (int i = 0; i < hyg_count; i++) {
      free(old_names[i]);
      free(new_names[i]);
    }
  }
  free(old_names);
  free(new_names);

  ASTSubstitute(&expanded, pnames, args, pc);
  return expanded;
}
