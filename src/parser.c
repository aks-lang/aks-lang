// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "parser_internal.h"
#include "cap_sandbox.h"

Token Consume(Parser *p) {
  Token old = p->cur;
  if (old.type == TLBRACE) {
    if (p->delim_depth < 512) {
      p->delim_stack[p->delim_depth].line = old.line;
      p->delim_stack[p->delim_depth].col = old.col;
      p->delim_stack[p->delim_depth].type = '{';
      p->delim_depth++;
    }
  } else if (old.type == TLPAREN) {
    if (p->delim_depth < 512) {
      p->delim_stack[p->delim_depth].line = old.line;
      p->delim_stack[p->delim_depth].col = old.col;
      p->delim_stack[p->delim_depth].type = '(';
      p->delim_depth++;
    }
  } else if (old.type == TLBRACKET) {
    if (p->delim_depth < 512) {
      p->delim_stack[p->delim_depth].line = old.line;
      p->delim_stack[p->delim_depth].col = old.col;
      p->delim_stack[p->delim_depth].type = '[';
      p->delim_depth++;
    }
  } else if (old.type == TRBRACE) {
    if (p->delim_depth > 0 && p->delim_stack[p->delim_depth - 1].type == '{') {
      p->delim_depth--;
    }
  } else if (old.type == TRPAREN) {
    if (p->delim_depth > 0 && p->delim_stack[p->delim_depth - 1].type == '(') {
      p->delim_depth--;
    }
  } else if (old.type == TRBRACKET) {
    if (p->delim_depth > 0 && p->delim_stack[p->delim_depth - 1].type == '[') {
      p->delim_depth--;
    }
  }
  p->cur = p->peek;
  p->peek = LexNext(&p->lex);
  return old;
}
void EmitUnclosedDelimiterDiagnostic(const Parser *p) {
  if (!p || p->delim_depth <= 0)
    return;
  DelimSpan top = p->delim_stack[p->delim_depth - 1];
  if (g_current_file[0] != '\0' && top.line > 0) {
    Diagnostic d;
    char msg[128];
    snprintf(msg, sizeof(msg), "unclosed delimiter '%c'", top.type);
    DiagnosticInit(&d, DIAG_ERROR, "E0001", msg);
    DiagnosticAddSpan(&d, g_current_file, top.line, top.col > 0 ? top.col : 1,
                      1, "unclosed block or group opened here", 1);
    DiagnosticEmit(&d);
  }
  fprintf(stderr,
          "  --> Note: Unclosed delimiter '%c' opened on line %d, column %d\n",
          top.type, top.line, top.col);
}

Token Expect(Parser *p, TType t) {
  if (t == TIDENT && p->cur.type == TINPUT) {
    return Consume(p);
  }
  if (!Check(p, t)) {
    if (!p->suppresserrors) {
      if (p->error_count < 50) {
        fprintf(
            stderr,
            "Syntax error on line %d: expected '%s' (%d) but found '%s' (%d)\n",
            p->cur.line, ToktypeName(t), t, ToktypeName(p->cur.type),
            p->cur.type);
        if (p->delim_depth > 0 && (t == TRBRACE || t == TRPAREN ||
                                   t == TRBRACKET || p->cur.type == TEOF)) {
          EmitUnclosedDelimiterDiagnostic(p);
        }
      } else if (p->error_count == 50) {
        fprintf(stderr, "... (further syntax errors suppressed)\n");
      }
      p->error_count++;
    }
    p->err = 1;
  }
  return Consume(p);
}

void ParseSynchronize(Parser *p) {
  while (!Check(p, TEOF)) {
    if (p->cur.type == TSEMI) {
      Token semi = Consume(p);
      TokFree(&semi);
      return;
    }
    switch (p->cur.type) {
    case TFN:
    case TLET:
    case TCONST:
    case TIF:
    case TWHILE:
    case TFOR:
    case TRETURN:
    case TSTRUCT:
    case TENUM:
    case TIMPORT:
    case TTYPE:
    case TINTERFACE:
    case TRBRACE:
      return;
    default:
      break;
    }
    Token discard = Consume(p);
    TokFree(&discard);
  }
}

static void ParseUnionType(Parser *p, TypeStr *ts);

static void ParseBaseType(Parser *p, TypeStr *ts) {
  if (Check(p, TSTAR)) {
    Token star = Consume(p);
    TokFree(&star);
    TypeStrAppend(ts, "*");
    if (Check(p, TMUT)) {
      Token mt = Consume(p);
      TypeStrAppend(ts, "mut ");
      TokFree(&mt);
    } else if (Check(p, TCONST)) {
      Token ct = Consume(p);
      TypeStrAppend(ts, "const ");
      TokFree(&ct);
    }
    ParseUnionType(p, ts);
    return;
  }
  if (Check(p, TAMPERSAND)) {
    Token amp = Consume(p);
    TokFree(&amp);
    TypeStrAppend(ts, "&");
    if (Check(p, TLIFETIME)) {
      Token life = Consume(p);
      TypeStrAppend(ts, life.val);
      TypeStrAppend(ts, " ");
      TokFree(&life);
    }
    if (Check(p, TMUT)) {
      Token mt = Consume(p);
      TypeStrAppend(ts, "mut ");
      TokFree(&mt);
    }
    ParseUnionType(p, ts);
    return;
  }
  if (Check(p, TLBRACKET)) {
    Token lb = Consume(p);
    TokFree(&lb);
    TypeStrAppend(ts, "[");
    ParseUnionType(p, ts);
    if (Check(p, TSEMI)) {
      Token sm = Consume(p);
      TokFree(&sm);
      TypeStrAppend(ts, "; ");
      if (Check(p, TINTLIT) || Check(p, TIDENT)) {
        Token len = Consume(p);
        TypeStrAppend(ts, len.val);
        TokFree(&len);
      }
    }
    Token rb = Expect(p, TRBRACKET);
    TokFree(&rb);
    TypeStrAppend(ts, "]");
    return;
  }
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    TypeStrAppend(ts, "(");
    int first = 1;
    while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
      if (!first) {
        Token cm = Expect(p, TCOMMA);
        TypeStrAppend(ts, ",");
        TokFree(&cm);
      }
      first = 0;
      ParseUnionType(p, ts);
    }
    Token rp = Expect(p, TRPAREN);
    TypeStrAppend(ts, ")");
    TokFree(&rp);
    return;
  }
  if (Check(p, TFN)) {
    Token tok = Consume(p);
    TypeStrAppend(ts, "fn");
    TokFree(&tok);

    Token lp = Expect(p, TLPAREN);
    TypeStrAppend(ts, "(");
    TokFree(&lp);

    while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
      ParseUnionType(p, ts);
      if (!Check(p, TRPAREN)) {
        Token cm = Expect(p, TCOMMA);
        TypeStrAppend(ts, ",");
        TokFree(&cm);
      }
    }
    Token rp = Expect(p, TRPAREN);
    TypeStrAppend(ts, ")");
    TokFree(&rp);

    Token arrow = Expect(p, TARROW);
    TypeStrAppend(ts, "->");
    TokFree(&arrow);

    ParseUnionType(p, ts);
  } else if (Check(p, TDYN) ||
             (Check(p, TIDENT) && strcmp(p->cur.val, "dyn") == 0)) {
    Token dyn = Consume(p);
    TypeStrAppend(ts, "dyn ");
    TokFree(&dyn);
    ParseUnionType(p, ts);
    return;
  } else if (Check(p, TIDENT) || Check(p, TINT) || Check(p, TFLOAT) ||
             Check(p, TSTR) || Check(p, TBOOL) || Check(p, TVOID) ||
             Check(p, TNULL) || Check(p, TINTLIT)) {
    Token tok = Consume(p);
    TypeStrAppend(ts, tok.val);
    TokFree(&tok);

    if (Check(p, TLT)) {
      Token lt = Consume(p);
      TypeStrAppend(ts, "<");
      TokFree(&lt);

      while (!ParserCheckGT(p) && !Check(p, TEOF)) {
        int prev_err = p->error_count;
        size_t prev_pos = p->lex.pos;
        TType prev_type = p->cur.type;
        ParseUnionType(p, ts);
        if (!ParserCheckGT(p)) {
          if (Check(p, TCOMMA)) {
            Token cm = Consume(p);
            TypeStrAppend(ts, ",");
            TokFree(&cm);
          } else if (p->error_count == prev_err ||
                     (p->lex.pos == prev_pos && p->cur.type == prev_type)) {
            Token cm = Expect(p, TCOMMA);
            TypeStrAppend(ts, ",");
            TokFree(&cm);
          } else {
            break;
          }
        }
      }
      Token gt = ParserConsumeGT(p);
      TypeStrAppend(ts, ">");
      TokFree(&gt);
    }
  } else {
    Token tok = Consume(p);
    if (!p->suppresserrors) {
      if (p->error_count < 50) {
        fprintf(stderr,
                "Syntax error on line %d: expected type but found '%s'\n",
                tok.line, tok.val);
      } else if (p->error_count == 50) {
        fprintf(stderr, "... (further syntax errors suppressed)\n");
      }
      p->error_count++;
    }
    TypeStrAppend(ts, tok.val);
    TokFree(&tok);
    p->err = 1;
  }
}

static void ParseIsectType(Parser *p, TypeStr *ts) {
  ParseBaseType(p, ts);
  while (Check(p, TAMPERSAND)) {
    Token amp = Consume(p);
    TypeStrAppend(ts, "&");
    TokFree(&amp);
    ParseBaseType(p, ts);
  }
}

static void ParseUnionType(Parser *p, TypeStr *ts) {
  if (p->recursion_depth >= PARSER_MAX_RECURSION_DEPTH) {
    if (!p->suppresserrors) {
      fprintf(stderr, "Syntax error on line %d: type nesting exceeds maximum recursion depth\n", p->cur.line);
      p->error_count++;
    }
    p->err = 1;
    if (!Check(p, TEOF)) {
      Token skip = Consume(p);
      TokFree(&skip);
    }
    return;
  }
  p->recursion_depth++;
  ParseIsectType(p, ts);
  while (Check(p, TPIPE)) {
    Token pipetok = Consume(p);
    TypeStrAppend(ts, "|");
    TokFree(&pipetok);
    ParseIsectType(p, ts);
  }
  p->recursion_depth--;
}

static void ParseRefTypeSuffix(Parser *p, TypeStr *ts) {
  if (Check(p, TLBRACE)) {
    Token lb = Consume(p);
    TypeStrAppend(ts, "{");
    TokFree(&lb);
    int depth = 1;
    int first = 1;
    while (depth > 0 && !Check(p, TEOF)) {
      if (Check(p, TLBRACE)) {
        depth++;
      } else if (Check(p, TRBRACE)) {
        depth--;
        if (depth == 0) {
          Token rb = Consume(p);
          TypeStrAppend(ts, "}");
          TokFree(&rb);
          break;
        }
      }
      Token tok = Consume(p);
      if (!first && tok.type != TCOLON) {
        TypeStrAppend(ts, " ");
      }
      TypeStrAppend(ts, tok.val);
      TokFree(&tok);
      first = 0;
    }
  }
}

Parser ParserSaveState(const Parser *p) {
  Parser saved = *p;
  if (saved.cur.val)
    saved.cur.val = strdup(saved.cur.val);
  if (saved.peek.val)
    saved.peek.val = strdup(saved.peek.val);
  saved.lex.queued = NULL;
  saved.lex.queued_head = 0;
  saved.lex.queued_count = 0;
  saved.lex.queued_capacity = 0;
  if (p->lex.queued && p->lex.queued_count > 0) {
    int n = p->lex.queued_count;
    Token *qcopy = (Token *)calloc((size_t)n, sizeof(Token));
    if (qcopy) {
      for (int i = 0; i < n; i++) {
        Token orig = p->lex.queued[p->lex.queued_head + i];
        qcopy[i] = orig;
        qcopy[i].val = orig.val ? strdup(orig.val) : NULL;
      }
      saved.lex.queued = qcopy;
      saved.lex.queued_count = n;
      saved.lex.queued_capacity = n;
    }
  }
  return saved;
}

void ParserFreeSavedState(Parser *saved) {
  if (!saved) return;
  TokFree(&saved->cur);
  TokFree(&saved->peek);
  LexFree(&saved->lex);
}

void ParserRestoreState(Parser *p, Parser *saved) {
  TokFree(&p->cur);
  TokFree(&p->peek);
  LexFree(&p->lex);
  *p = *saved;
}

char *ParseType(Parser *p) {
  TypeStr ts;
  TypeStrInit(&ts);
  ParseUnionType(p, &ts);
  // only consume { as refinement suffix if it looks like {ident: ...}
  // this disambiguates from function body braces
  if (Check(p, TLBRACE) && Check2(p, TIDENT)) {
    // save state and peek ahead to confirm ident followed by colon
    Parser saved = ParserSaveState(p);
    Token lb = Consume(p);
    TokFree(&lb); // consume {
    Token id = Consume(p);
    TokFree(&id); // consume ident
    int isref = Check(p, TCOLON);
    // restore parser state
    ParserRestoreState(p, &saved);
    if (isref) {
      ParseRefTypeSuffix(p, &ts);
    }
  }
  char *res = ts.buf ? strdup(ts.buf) : strdup("");
  TypeStrFree(&ts);
  return res;
}

// bracket-aware scan for interpolation end
static const char *FindIntErpEnd(const char *s) {
  int depth = 0;
  while (*s) {
    if (*s == '{')
      depth++;
    else if (*s == '}') {
      if (depth == 0)
        return s;
      depth--;
    }
    s++;
  }
  return NULL;
}

static Node *ParseExprFromStr(const char *source, int line);

static Node *ParseInterpolatedStrDepth(const char *str, int line, int depth) {
  const char *start = str;
  const char *p = NULL;
  int brace_len = 1;
  if (depth < PARSER_MAX_RECURSION_DEPTH) {
    for (const char *scan = start; *scan; scan++) {
      if (*scan == '\\' && scan[1]) {
        scan++;
        continue;
      }
      if (scan[0] == '$' && scan[1] == '{') {
        p = scan;
        brace_len = 2;
        break;
      }
      if (scan[0] == '{') {
        p = scan;
        brace_len = 1;
        break;
      }
    }
  }
  if (!p) {
    Node *n = NodeNew(NSTR, line);
    n->sval = strdup(str);
    return n;
  }
  const char *exprstart = p + brace_len;
  const char *exprend = FindIntErpEnd(exprstart);
  if (!exprend) {
    Node *n = NodeNew(NSTR, line);
    n->sval = strdup(str);
    return n;
  }
  size_t prefixlen = p - start;
  char *prefix = malloc(prefixlen + 1);
  memcpy(prefix, start, prefixlen);
  prefix[prefixlen] = '\0';
  Node *prefixnode = NodeNew(NSTR, line);
  prefixnode->sval = prefix;
  const char *colon = NULL;
  int paren_depth = 0;
  int bracket_depth = 0;
  for (const char *c = exprstart; c < exprend; c++) {
    if (*c == '(')
      paren_depth++;
    else if (*c == ')')
      paren_depth--;
    else if (*c == '[')
      bracket_depth++;
    else if (*c == ']')
      bracket_depth--;
    else if (*c == ':' && paren_depth == 0 && bracket_depth == 0) {
      colon = c;
      break;
    }
  }

  Node *exprnode = NULL;
  if (colon) {
    size_t subexprlen = colon - exprstart;
    char *subexpr = malloc(subexprlen + 1);
    memcpy(subexpr, exprstart, subexprlen);
    subexpr[subexprlen] = '\0';
    Node *raw_expr = ParseExprFromStr(subexpr, line);
    free(subexpr);

    if (raw_expr) {
      size_t speclen = exprend - (colon + 1);
      char *spec = malloc(speclen + 1);
      memcpy(spec, colon + 1, speclen);
      spec[speclen] = '\0';

      Node *callee = NodeNew(NIDENT, line);
      callee->sval = strdup("FormatValue");
      Node *spec_node = NodeNew(NSTR, line);
      spec_node->sval = spec;

      Node **args = malloc(2 * sizeof(Node *));
      args[0] = raw_expr;
      args[1] = spec_node;
      int *isspread = calloc(2, sizeof(int));

      Node *callnode = NodeNew(NCALL, line);
      callnode->call.callee = callee;
      callnode->call.args = args;
      callnode->call.argc = 2;
      callnode->call.isspread = isspread;
      callnode->call.targs = NULL;
      callnode->call.tc = 0;
      exprnode = callnode;
    }
  } else {
    size_t exprlen = exprend - exprstart;
    char *exprstr = malloc(exprlen + 1);
    memcpy(exprstr, exprstart, exprlen);
    exprstr[exprlen] = '\0';
    exprnode = ParseExprFromStr(exprstr, line);
    free(exprstr);
  }

  if (!exprnode) {
    NodeFree(prefixnode);
    Node *n = NodeNew(NSTR, line);
    n->sval = strdup(str);
    return n;
  }

  Node *add1 = NodeNew(NBINOP, line);
  add1->binop.op = strdup("+");
  add1->binop.left = prefixnode;
  add1->binop.right = exprnode;

  Node *suffixnode = ParseInterpolatedStrDepth(exprend + 1, line, depth + 1);
  Node *add2 = NodeNew(NBINOP, line);
  add2->binop.op = strdup("+");
  add2->binop.left = add1;
  add2->binop.right = suffixnode;
  return add2;
}

Node *ParseInterpolatedStr(const char *str, int line) {
  return ParseInterpolatedStrDepth(str ? str : "", line, 0);
}

static Node *ParseExprFromStr(const char *source, int line) {
  Parser p;
  memset(&p, 0, sizeof(Parser));
  p.lex = LexNew(source);
  p.err = 0;
  p.suppresserrors = 1;
  p.recursion_depth = 0;
  p.error_count = 0;
  p.cur = LexNext(&p.lex);
  p.peek = LexNext(&p.lex);
  Node *expr = ParserExpr(&p);
  if (p.err || !Check(&p, TEOF)) {
    if (expr) {
      NodeFree(expr);
      expr = NULL;
    }
  }
  TokFree(&p.cur);
  TokFree(&p.peek);
  LexFree(&p.lex);
  return expr;
}

Node *ParseBlock(Parser *p) {
  int line = p->cur.line;
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  Node *blk = NodeNew(NBLOCK, line);
  int cap = 8;
  blk->block.stmts = malloc(cap * sizeof(Node *));
  blk->block.count = 0;
  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    size_t prev_pos = p->lex.pos;
    TType prev_type = p->cur.type;
    int prev_q = p->lex.queued_count;
    Node *s = ParseStmt(p);
    if (!s) {
      if (p->lex.pos == prev_pos && p->cur.type == prev_type &&
          p->lex.queued_count == prev_q) {
        ParseSynchronize(p);
        if (p->lex.pos == prev_pos && p->cur.type == prev_type &&
            p->lex.queued_count == prev_q &&
            !Check(p, TRBRACE) && !Check(p, TEOF)) {
          Token skip = Consume(p);
          TokFree(&skip);
        }
      }
      continue;
    }
    if (blk->block.count == cap) {
      int ncap = cap * 2;
      Node **ns =
          (Node **)realloc(blk->block.stmts, (size_t)ncap * sizeof(Node *));
      if (!ns) {
        NodeFree(s);
        break;
      }
      blk->block.stmts = ns;
      cap = ncap;
    }
    blk->block.stmts[blk->block.count++] = s;
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  return blk;
}

Node *ParseVar(Parser *p, int isconst) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  if (Check(p, TMUT)) {
    Token mt = Consume(p);
    TokFree(&mt);
  }

  // tuple destructure: let (a, b) = expr;
  if (Check(p, TLPAREN)) {
    Token lb = Consume(p);
    TokFree(&lb);
    int cap = 4, count = 0;
    char **names = malloc(cap * sizeof(char *));
    while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
      if (count == cap) {
        cap *= 2;
        names = realloc(names, cap * sizeof(char *));
      }
      Token nm = Expect(p, TIDENT);
      names[count++] = strdup(nm.val);
      TokFree(&nm);
      if (!Check(p, TRPAREN)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rb = Expect(p, TRPAREN);
    TokFree(&rb);
    Token eq = Expect(p, TEQ);
    TokFree(&eq);
    Node *val = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NDESTRUCTARR, line);
    n->destructarr.names = names;
    n->destructarr.count = count;
    n->destructarr.value = val;
    return n;
  }

  // array destructure: let [a, b] = expr;
  if (Check(p, TLBRACKET)) {
    Token lb = Consume(p);
    TokFree(&lb);
    int cap = 4, count = 0;
    char **names = malloc(cap * sizeof(char *));
    while (!Check(p, TRBRACKET) && !Check(p, TEOF)) {
      if (count == cap) {
        cap *= 2;
        names = realloc(names, cap * sizeof(char *));
      }
      Token nm = Expect(p, TIDENT);
      names[count++] = strdup(nm.val);
      TokFree(&nm);
      if (!Check(p, TRBRACKET)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rb = Expect(p, TRBRACKET);
    TokFree(&rb);
    Token eq = Expect(p, TEQ);
    TokFree(&eq);
    Node *val = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NDESTRUCTARR, line);
    n->destructarr.names = names;
    n->destructarr.count = count;
    n->destructarr.value = val;
    return n;
  }

  // object destructure: let {x, y} = expr;
  if (Check(p, TLBRACE)) {
    Token lb = Consume(p);
    TokFree(&lb);
    int cap = 4, count = 0;
    char **keys = malloc(cap * sizeof(char *));
    char **aliases = malloc(cap * sizeof(char *));
    while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
      if (count == cap) {
        cap *= 2;
        keys = realloc(keys, cap * sizeof(char *));
        aliases = realloc(aliases, cap * sizeof(char *));
      }
      Token nm = Expect(p, TIDENT);
      keys[count] = strdup(nm.val);
      TokFree(&nm);
      if (Match(p, TCOLON)) {
        Token alias = Expect(p, TIDENT);
        aliases[count] = strdup(alias.val);
        TokFree(&alias);
      } else
        aliases[count] = strdup(keys[count]);
      count++;
      if (!Check(p, TRBRACE)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rb = Expect(p, TRBRACE);
    TokFree(&rb);
    Token eq = Expect(p, TEQ);
    TokFree(&eq);
    Node *val = ParserExpr(p);
    Token sc = Expect(p, TSEMI);
    TokFree(&sc);
    Node *n = NodeNew(NDESTRUCTOBJ, line);
    n->destructobj.keys = keys;
    n->destructobj.aliases = aliases;
    n->destructobj.count = count;
    n->destructobj.value = val;
    return n;
  }

  char *name = NULL;
  if (ParserIsIdentLike(&p->cur)) {
    Token nm = Consume(p);
    name = strdup(nm.val);
    TokFree(&nm);
  } else {
    Token nm = Expect(p, TIDENT);
    name = strdup(nm.val);
    TokFree(&nm);
  }
  char *tname = NULL;
  if (Match(p, TCOLON))
    tname = ParseType(p);
  Node *init = NULL;
  if (Match(p, TEQ))
    init = ParserExpr(p);
  Token sc = Expect(p, TSEMI);
  TokFree(&sc);
  Node *n = NodeNew(isconst ? NCONSTDECL : NVARDECL, line);
  n->decl.name = name;
  n->decl.tname = tname;
  n->decl.init = init;
  n->decl.isconstflag = isconst;
  return n;
}

Node *ParseFnBody(Parser *p, int line, char *fname) {
  Token lp = Expect(p, TLPAREN);
  TokFree(&lp);
  int pc = 0, pcap = 4, isvariadic = 0;
  char **pnames = malloc(pcap * sizeof(char *));
  char **ptypes = malloc(pcap * sizeof(char *));
  Node **pdefaults = malloc(pcap * sizeof(Node *));

  typedef struct {
    char *var_name;
    char *arg_name;
    int is_tuple;
    int tuple_idx;
    char *field_name;
  } DestructBinding;
  DestructBinding destruct_bindings[64];
  int destruct_count = 0;

  while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
    // variadic ...args
    if (Check(p, TDOTDOTDOT)) {
      Token dt = Consume(p);
      TokFree(&dt);
      isvariadic = 1;
    }
    if (pc == pcap) {
      pcap *= 2;
      pnames = realloc(pnames, pcap * sizeof(char *));
      ptypes = realloc(ptypes, pcap * sizeof(char *));
      pdefaults = realloc(pdefaults, pcap * sizeof(Node *));
    }
    if (Check(p, TLPAREN)) {
      // Tuple pattern parameter: fn foo((a, b))
      Token lp_pat = Consume(p);
      TokFree(&lp_pat);
      char synth[64];
      snprintf(synth, sizeof(synth), "__aks_pat_arg_%d", pc);
      pnames[pc] = strdup(synth);
      int t_idx = 0;
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        Token sub_id = Expect(p, TIDENT);
        if (destruct_count < 64) {
          destruct_bindings[destruct_count].var_name = strdup(sub_id.val);
          destruct_bindings[destruct_count].arg_name = strdup(synth);
          destruct_bindings[destruct_count].is_tuple = 1;
          destruct_bindings[destruct_count].tuple_idx = t_idx++;
          destruct_bindings[destruct_count].field_name = NULL;
          destruct_count++;
        }
        TokFree(&sub_id);
        if (Check(p, TCOLON)) {
          Token col = Consume(p);
          TokFree(&col);
          char *sub_type = ParseType(p);
          if (sub_type)
            free(sub_type);
        }
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp_pat = Expect(p, TRPAREN);
      TokFree(&rp_pat);
    } else if (Check(p, TLBRACE)) {
      // Struct pattern parameter: fn foo({ x, y })
      Token lb_pat = Consume(p);
      TokFree(&lb_pat);
      char synth[64];
      snprintf(synth, sizeof(synth), "__aks_pat_arg_%d", pc);
      pnames[pc] = strdup(synth);
      while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
        Token sub_id = Expect(p, TIDENT);
        char *target_var = strdup(sub_id.val);
        char *source_field = strdup(sub_id.val);
        TokFree(&sub_id);
        if (Check(p, TCOLON)) {
          Token col = Consume(p);
          TokFree(&col);
          if (Check(p, TIDENT)) {
            Token renamed = Consume(p);
            free(target_var);
            target_var = strdup(renamed.val);
            TokFree(&renamed);
          } else {
            char *sub_type = ParseType(p);
            if (sub_type)
              free(sub_type);
          }
        }
        if (destruct_count < 64) {
          destruct_bindings[destruct_count].var_name = target_var;
          destruct_bindings[destruct_count].arg_name = strdup(synth);
          destruct_bindings[destruct_count].is_tuple = 0;
          destruct_bindings[destruct_count].tuple_idx = 0;
          destruct_bindings[destruct_count].field_name = source_field;
          destruct_count++;
        }
        if (!Check(p, TRBRACE)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rb_pat = Expect(p, TRBRACE);
      TokFree(&rb_pat);
    } else {
      Token pn = Expect(p, TIDENT);
      pnames[pc] = strdup(pn.val);
      TokFree(&pn);
    }
    ptypes[pc] = NULL;
    if (Match(p, TCOLON))
      ptypes[pc] = ParseType(p);
    pdefaults[pc] = NULL;
    if (Match(p, TEQ))
      pdefaults[pc] = ParserExpr(p);
    pc++;
    if (isvariadic)
      break; // rest param must be last
    if (!Check(p, TRPAREN)) {
      Token cm = Expect(p, TCOMMA);
      TokFree(&cm);
    }
  }
  Token rp = Expect(p, TRPAREN);
  TokFree(&rp);
  char *ret = NULL;
  if (Match(p, TARROW) || Match(p, TCOLON))
    ret = ParseType(p);
  char *effect = NULL;
  int has_effects_spec = 0;
  if (Check(p, TNOT)) {
    Token nt = Consume(p);
    TokFree(&nt);
    Token eff = Expect(p, TIDENT);
    effect = strdup(eff.val);
    has_effects_spec = 1;
    TokFree(&eff);
  } else if (Check(p, TIDENT) && strcmp(p->cur.val, "effects") == 0) {
    Token ekw = Consume(p);
    TokFree(&ekw);
    Token lb = Expect(p, TLBRACE);
    TokFree(&lb);
    char effbuf[512] = "";
    while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
      Token en = Expect(p, TIDENT);
      if (effbuf[0] != '\0' && strlen(effbuf) + 2 < sizeof(effbuf))
        strcat(effbuf, ",");
      strncat(effbuf, en.val, sizeof(effbuf) - strlen(effbuf) - 1);
      TokFree(&en);
      if (Check(p, TCOLONCOLON)) {
        Token cc = Consume(p);
        TokFree(&cc);
        Token sub = Expect(p, TIDENT);
        strncat(effbuf, "::", sizeof(effbuf) - strlen(effbuf) - 1);
        strncat(effbuf, sub.val, sizeof(effbuf) - strlen(effbuf) - 1);
        TokFree(&sub);
      }
      if (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
      } else
        break;
    }
    Token rb = Expect(p, TRBRACE);
    TokFree(&rb);
    effect = strdup(effbuf);
    has_effects_spec = 1;
  }
  Node **requires = NULL;
  int req_count = 0;
  Node **ensures = NULL;
  int ens_count = 0;
  while (
      Check(p, TREQUIRES) || Check(p, TENSURES) ||
      (Check(p, TIDENT) &&
       (!strcmp(p->cur.val, "req") || !strcmp(p->cur.val, "ens") ||
        !strcmp(p->cur.val, "requires") || !strcmp(p->cur.val, "ensures")))) {
    int is_req = (Check(p, TREQUIRES) ||
                  (Check(p, TIDENT) && (!strcmp(p->cur.val, "req") ||
                                        !strcmp(p->cur.val, "requires"))));
    Token kw = Consume(p);
    TokFree(&kw);
    Node *expr = NULL;
    if (Check(p, TLBRACE)) {
      Token lb = Consume(p);
      TokFree(&lb);
      expr = ParserExpr(p);
      Token rb = Expect(p, TRBRACE);
      TokFree(&rb);
    } else {
      expr = ParserExpr(p);
    }
    if (is_req) {
      requires = realloc(requires, (req_count + 1) * sizeof(Node *));
      requires[req_count++] = expr;
    } else {
      ensures = realloc(ensures, (ens_count + 1) * sizeof(Node *));
      ensures[ens_count++] = expr;
    }
  }
  if (Check(p, TWHERE) ||
      (Check(p, TIDENT) && strcmp(p->cur.val, "where") == 0)) {
    Token wh = Consume(p);
    TokFree(&wh);
    if ((Check(p, TIDENT) || Check(p, TLIFETIME)) && Check2(p, TCOLON)) {
      while ((Check(p, TIDENT) || Check(p, TLIFETIME)) && !Check(p, TLBRACE) &&
             !Check(p, TEOF)) {
        Token param = Consume(p);
        TokFree(&param);
        if (Check(p, TCOLON)) {
          Token col = Consume(p);
          TokFree(&col);
          char *btype = ParseType(p);
          free(btype);
          while (Check(p, TPLUS)) {
            Token pl = Consume(p);
            TokFree(&pl);
            char *b2 = ParseType(p);
            free(b2);
          }
        }
        if (Check(p, TCOMMA)) {
          Token cm = Consume(p);
          TokFree(&cm);
        } else {
          break;
        }
      }
    } else {
      while (!Check(p, TLBRACE) && !Check(p, TFATARROW) && !Check(p, TEOF)) {
        Node *wexpr = ParserExpr(p);
        requires = realloc(requires, (req_count + 1) * sizeof(Node *));
        requires[req_count++] = wexpr;
        if (Check(p, TCOMMA)) {
          Token cm = Consume(p);
          TokFree(&cm);
        } else {
          break;
        }
      }
    }
  }
  Node *body = NULL;
  if (Check(p, TFATARROW)) {
    Token fa = Consume(p);
    TokFree(&fa);
    Node *expr = ParserExpr(p);
    Node *retnode = NodeNew(NRETURN, line);
    retnode->single.expr = expr;
    body = NodeNew(NBLOCK, line);
    body->block.count = 1;
    body->block.stmts = malloc(sizeof(Node *));
    body->block.stmts[0] = retnode;
  } else {
    body = ParseBlock(p);
  }
  if (destruct_count > 0 && body && body->type == NBLOCK) {
    Node **new_stmts =
        malloc((body->block.count + destruct_count) * sizeof(Node *));
    for (int d = 0; d < destruct_count; d++) {
      Node *vdecl = NodeNew(NVARDECL, line);
      vdecl->decl.name = destruct_bindings[d].var_name;
      vdecl->decl.tname = NULL;
      vdecl->decl.isconst = NULL;
      vdecl->decl.isconstflag = 0;

      Node *target = NodeNew(NIDENT, line);
      target->sval = destruct_bindings[d].arg_name;

      if (destruct_bindings[d].is_tuple) {
        Node *idx = NodeNew(NINT, line);
        idx->ival = destruct_bindings[d].tuple_idx;
        Node *acc = NodeNew(NINDEX, line);
        acc->index.arr = target;
        acc->index.idx = idx;
        vdecl->decl.init = acc;
      } else {
        Node *acc = NodeNew(NMEMBER, line);
        acc->member.obj = target;
        acc->member.field = destruct_bindings[d].field_name;
        vdecl->decl.init = acc;
      }
      new_stmts[d] = vdecl;
    }
    for (int s = 0; s < body->block.count; s++) {
      new_stmts[destruct_count + s] = body->block.stmts[s];
    }
    free(body->block.stmts);
    body->block.stmts = new_stmts;
    body->block.count += destruct_count;
  }
  Node *n = NodeNew(NFNDECL, line);
  n->fn.name = fname;
  n->fn.ret = ret;
  n->fn.pnames = pnames;
  n->fn.ptypes = ptypes;
  n->fn.pdefaults = pdefaults;
  n->fn.pc = pc;
  n->fn.isvariadic = isvariadic;
  n->fn.requires = requires;
  n->fn.req_count = req_count;
  n->fn.ensures = ensures;
  n->fn.ens_count = ens_count;
  n->fn.body = body;
  n->fn.effect = effect;
  n->fn.has_effects_spec = has_effects_spec;
  return n;
}

Node *ParseFn(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  int isgen = 0;
  if (Check(p, TSTAR)) {
    Token star = Consume(p);
    TokFree(&star);
    isgen = 1;
  }
  Token nm;
  if (ParserIsIdentLike(&p->cur)) {
    nm = Consume(p);
  } else {
    nm = Expect(p, TIDENT);
  }
  char *fname;
  if (Check(p, TDOT)) {
    Token dot = Consume(p);
    TokFree(&dot);
    Token sub;
    if (ParserIsIdentLike(&p->cur)) {
      sub = Consume(p);
    } else {
      sub = Expect(p, TIDENT);
    }
    size_t len = strlen(nm.val) + 1 + strlen(sub.val) + 1;
    fname = malloc(len);
    snprintf(fname, len, "%s.%s", nm.val, sub.val);
    TokFree(&sub);
  } else {
    fname = strdup(nm.val);
  }
  TokFree(&nm);
  char **tparams = NULL;
  int tpc = 0;
  if (Check(p, TLT)) {
    Token lt = Consume(p);
    TokFree(&lt);
    int cap = 4;
    tparams = malloc(cap * sizeof(char *));
    while (!Check(p, TGT) && !Check(p, TEOF)) {
      if (tpc == cap) {
        cap *= 2;
        tparams = realloc(tparams, cap * sizeof(char *));
      }
      Token param = (Check(p, TLIFETIME) || Check(p, TIDENT))
                        ? Consume(p)
                        : Expect(p, TIDENT);
      tparams[tpc++] = strdup(param.val);
      TokFree(&param);
      if (Check(p, TCOLON)) {
        Token col = Consume(p);
        TokFree(&col);
        Token bound = Expect(p, TIDENT);
        TokFree(&bound);
        while (Check(p, TPLUS)) {
          Token pl = Consume(p);
          TokFree(&pl);
          Token b2 = Expect(p, TIDENT);
          TokFree(&b2);
        }
      }
      if (!Check(p, TGT)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token gt = Expect(p, TGT);
    TokFree(&gt);
  }
  Node *fndecl = ParseFnBody(p, line, fname);
  fndecl->fn.tparams = tparams;
  fndecl->fn.tpc = tpc;
  fndecl->fn.isgen = isgen;
  return fndecl;
}

Node *ParseIf(Parser *p) {
  if (p->recursion_depth >= PARSER_MAX_RECURSION_DEPTH) {
    if (!p->suppresserrors) {
      fprintf(stderr, "Syntax error on line %d: 'if' nesting exceeds maximum recursion depth\n", p->cur.line);
      p->error_count++;
    }
    p->err = 1;
    if (!Check(p, TEOF)) {
      Token skip = Consume(p);
      TokFree(&skip);
    }
    return NULL;
  }
  p->recursion_depth++;
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  Node *cond = NULL;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    cond = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  } else {
    cond = ParserExpr(p);
  }
  Node *then = ParseBlock(p);
  Node *els = NULL;
  if (Match(p, TELSE)) {
    if (Check(p, TIF))
      els = ParseIf(p);
    else
      els = ParseBlock(p);
  }
  Node *n = NodeNew(NIF, line);
  n->ifn.cond = cond;
  n->ifn.then = then;
  n->ifn.els = els;
  p->recursion_depth--;
  return n;
}

Node *ParseWhile(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  Node *cond = NULL;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    cond = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  } else {
    cond = ParserExpr(p);
  }
  Node *body = ParseBlock(p);
  Node *n = NodeNew(NWHILE, line);
  n->whilen.cond = cond;
  n->whilen.body = body;
  return n;
}

Node *ParseFor(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  int has_paren = 0;
  if (Check(p, TLPAREN)) {
    has_paren = 1;
    Token lp = Consume(p);
    TokFree(&lp);
  }

  // for destructuring: for (let [a, b] in iter) or for ([a, b] in iter) or for
  // (let {x, y} in iter)
  int is_destruct_arr = 0;
  int is_destruct_obj = 0;
  if (Check(p, TLET)) {
    if (p->peek.type == TLBRACKET || p->peek.type == TLPAREN)
      is_destruct_arr = 1;
    else if (p->peek.type == TLBRACE)
      is_destruct_obj = 1;
  } else if (Check(p, TLBRACKET) || (has_paren && Check(p, TLPAREN))) {
    is_destruct_arr = 1;
  } else if (Check(p, TLBRACE)) {
    is_destruct_obj = 1;
  }

  if (is_destruct_arr || is_destruct_obj) {
    if (Check(p, TLET)) {
      Token lt = Consume(p);
      TokFree(&lt);
    }
    char **names = NULL;
    char **keys = NULL;
    char **aliases = NULL;
    int count = 0, cap = 4;

    if (is_destruct_arr) {
      Token open_tok = Consume(p);
      TType close_type = (open_tok.type == TLPAREN) ? TRPAREN : TRBRACKET;
      TokFree(&open_tok);
      names = malloc(cap * sizeof(char *));
      while (!Check(p, close_type) && !Check(p, TEOF)) {
        if (count == cap) {
          cap *= 2;
          names = realloc(names, cap * sizeof(char *));
        }
        Token nm = Expect(p, TIDENT);
        names[count++] = strdup(nm.val);
        TokFree(&nm);
        if (!Check(p, close_type)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token cl = Expect(p, close_type);
      TokFree(&cl);
    } else {
      Token lb = Expect(p, TLBRACE);
      TokFree(&lb);
      keys = malloc(cap * sizeof(char *));
      aliases = malloc(cap * sizeof(char *));
      while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
        if (count == cap) {
          cap *= 2;
          keys = realloc(keys, cap * sizeof(char *));
          aliases = realloc(aliases, cap * sizeof(char *));
        }
        Token nm = Expect(p, TIDENT);
        keys[count] = strdup(nm.val);
        TokFree(&nm);
        if (Match(p, TCOLON)) {
          Token alias = Expect(p, TIDENT);
          aliases[count] = strdup(alias.val);
          TokFree(&alias);
        } else {
          aliases[count] = strdup(keys[count]);
        }
        count++;
        if (!Check(p, TRBRACE)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rb = Expect(p, TRBRACE);
      TokFree(&rb);
    }

    Token inkw = Expect(p, TIN);
    TokFree(&inkw);
    Node *iter = ParserExpr(p);
    if (has_paren) {
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
    }
    Node *body = ParseBlock(p);

    static int g_forin_id = 0;
    char synth_var[64];
    snprintf(synth_var, sizeof(synth_var), "__iter_item_%d", ++g_forin_id);

    Node *destruct = NULL;
    if (is_destruct_arr) {
      destruct = NodeNew(NDESTRUCTARR, line);
      destruct->destructarr.names = names;
      destruct->destructarr.count = count;
      destruct->destructarr.value = NodeNew(NIDENT, line);
      destruct->destructarr.value->sval = strdup(synth_var);
    } else {
      destruct = NodeNew(NDESTRUCTOBJ, line);
      destruct->destructobj.keys = keys;
      destruct->destructobj.aliases = aliases;
      destruct->destructobj.count = count;
      destruct->destructobj.value = NodeNew(NIDENT, line);
      destruct->destructobj.value->sval = strdup(synth_var);
    }

    if (body->type == NBLOCK) {
      body->block.stmts =
          realloc(body->block.stmts, (body->block.count + 1) * sizeof(Node *));
      memmove(body->block.stmts + 1, body->block.stmts,
              body->block.count * sizeof(Node *));
      body->block.stmts[0] = destruct;
      body->block.count++;
    } else {
      Node *nb = NodeNew(NBLOCK, line);
      nb->block.count = 2;
      nb->block.stmts = malloc(2 * sizeof(Node *));
      nb->block.stmts[0] = destruct;
      nb->block.stmts[1] = body;
      body = nb;
    }

    Node *n = NodeNew(NFORIN, line);
    n->forin.var = strdup(synth_var);
    n->forin.iter = iter;
    n->forin.body = body;
    n->forin.isasync = 0;
    return n;
  }

  // for (item in iterable) or for (let item in iterable) or without parens
  int is_forin = (Check(p, TIDENT) && Check2(p, TIN));
  if (!is_forin && Check(p, TLET) && Check2(p, TIDENT)) {
    Parser saved_forin = ParserSaveState(p);
    Token kw_let = Consume(p);
    TokFree(&kw_let);
    if (Check(p, TIDENT) && Check2(p, TIN)) {
      is_forin = 1;
    }
    ParserRestoreState(p, &saved_forin);
  }
  if (is_forin) {
    char *var = NULL;
    if (Check(p, TLET)) {
      Token kw2 = Consume(p);
      TokFree(&kw2);
    }
    Token vt = Expect(p, TIDENT);
    var = strdup(vt.val);
    TokFree(&vt);
    Token inkw = Expect(p, TIN);
    TokFree(&inkw);
    Node *iter = ParserExpr(p);
    if (has_paren) {
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
    }
    Node *body = ParseBlock(p);
    Node *n = NodeNew(NFORIN, line);
    n->forin.var = var;
    n->forin.iter = iter;
    n->forin.body = body;
    return n;
  }

  Node *init = NULL;
  if (!Check(p, TSEMI)) {
    if (Check(p, TLET))
      init = ParseVar(p, 0);
    else {
      int l2 = p->cur.line;
      Node *e = ParserExpr(p);
      Token sc = Expect(p, TSEMI);
      TokFree(&sc);
      init = NodeNew(NEXPRSTMT, l2);
      init->single.expr = e;
    }
  } else {
    Token sc = Consume(p);
    TokFree(&sc);
  }
  Node *cond = NULL;
  if (!Check(p, TSEMI))
    cond = ParserExpr(p);
  Token sc = Expect(p, TSEMI);
  TokFree(&sc);
  Node *post = NULL;
  if (!Check(p, TRPAREN))
    post = ParserExpr(p);
  Token rp = Expect(p, TRPAREN);
  TokFree(&rp);
  Node **invariants = NULL;
  int inv_count = 0;
  while (Match(p, TINVARIANT)) {
    invariants = realloc(invariants, (inv_count + 1) * sizeof(Node *));
    invariants[inv_count++] = ParserExpr(p);
  }
  Node *body = ParseBlock(p);
  Node *n = NodeNew(NFOR, line);
  n->forn.init = init;
  n->forn.cond = cond;
  n->forn.post = post;
  n->forn.invariants = invariants;
  n->forn.inv_count = inv_count;
  n->forn.body = body;
  return n;
}

Node *ParseStruct(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  Token nm = Expect(p, TIDENT);
  char *sname = strdup(nm.val);
  TokFree(&nm);

  char **tparams = NULL;
  int tpc = 0;
  if (Check(p, TLT)) {
    Token lt = Consume(p);
    TokFree(&lt);
    int tpcap = 4;
    tparams = malloc(tpcap * sizeof(char *));
    while (!Check(p, TGT) && !Check(p, TEOF)) {
      Token tp = Expect(p, TIDENT);
      if (tpc == tpcap) {
        tpcap *= 2;
        tparams = realloc(tparams, tpcap * sizeof(char *));
      }
      tparams[tpc++] = strdup(tp.val);
      TokFree(&tp);
      if (!Check(p, TGT)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token gt = Expect(p, TGT);
    TokFree(&gt);
  }

  char **interfaces = NULL;
  int ic = 0;
  if (Check(p, TIMPLEMENTS)) {
    Token impl = Consume(p);
    TokFree(&impl);
    int icap = 4;
    interfaces = malloc(icap * sizeof(char *));
    while (!Check(p, TLBRACE) && !Check(p, TEOF)) {
      Token it = Expect(p, TIDENT);
      if (ic == icap) {
        icap *= 2;
        interfaces = realloc(interfaces, icap * sizeof(char *));
      }
      interfaces[ic++] = strdup(it.val);
      TokFree(&it);
      if (!Check(p, TLBRACE)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
  }

  char **constraintparams = NULL;
  char **constrainttypes = NULL;
  int constraintcount = 0;
  if (Check(p, TWHERE)) {
    Token wh = Consume(p);
    TokFree(&wh);
    int ccap = 4;
    constraintparams = malloc(ccap * sizeof(char *));
    constrainttypes = malloc(ccap * sizeof(char *));
    while (!Check(p, TLBRACE) && !Check(p, TEOF)) {
      Token param = Expect(p, TIDENT);
      Token col = Expect(p, TCOLON);
      TokFree(&col);
      char *bound = ParseType(p);

      if (constraintcount == ccap) {
        ccap *= 2;
        constraintparams = realloc(constraintparams, ccap * sizeof(char *));
        constrainttypes = realloc(constrainttypes, ccap * sizeof(char *));
      }
      constraintparams[constraintcount] = strdup(param.val);
      constrainttypes[constraintcount] = bound;
      constraintcount++;
      TokFree(&param);

      if (!Check(p, TLBRACE) && Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
      }
    }
  }

  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  int fc = 0, fcap = 4;
  char **fnames = malloc(fcap * sizeof(char *));
  char **ftypes = malloc(fcap * sizeof(char *));
  int mcount = 0, mcap = 4;
  Node **methods = malloc(mcap * sizeof(Node *));
  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (Check(p, TFN)) {
      Token fnkw = Consume(p);
      TokFree(&fnkw);
      Token mname = Expect(p, TIDENT);
      size_t len = strlen(sname) + 1 + strlen(mname.val) + 1;
      char *fullname = malloc(len);
      snprintf(fullname, len, "%s.%s", sname, mname.val);
      TokFree(&mname);
      Node *fndecl = ParseFnBody(p, p->cur.line, fullname);
      if (mcount == mcap) {
        mcap *= 2;
        methods = realloc(methods, mcap * sizeof(Node *));
      }
      methods[mcount++] = fndecl;
      if (Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
      } else if (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
      }
      continue;
    }
    Token fn = Expect(p, TIDENT);
    char *fname = fn.val ? strdup(fn.val) : strdup("");
    TokFree(&fn);
    Token co = Expect(p, TCOLON);
    TokFree(&co);
    char *ftype = ParseType(p);
    if (Check(p, TSEMI)) {
      Token sc = Consume(p);
      TokFree(&sc);
    } else if (Check(p, TCOMMA)) {
      Token cm = Consume(p);
      TokFree(&cm);
    }
    if (fc == fcap) {
      fcap *= 2;
      fnames = realloc(fnames, fcap * sizeof(char *));
      ftypes = realloc(ftypes, fcap * sizeof(char *));
    }
    fnames[fc] = fname;
    ftypes[fc] = ftype;
    fc++;
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  Node *n = NodeNew(NSTRUCTDECL, line);
  n->strct.name = sname;
  n->strct.fnames = fnames;
  n->strct.ftypes = ftypes;
  n->strct.fc = fc;
  n->strct.tparams = tparams;
  n->strct.tpc = tpc;
  n->strct.interfaces = interfaces;
  n->strct.ic = ic;
  n->strct.constraintparams = constraintparams;
  n->strct.constrainttypes = constrainttypes;
  n->strct.constraintcount = constraintcount;

  if (mcount > 0) {
    Node *block = NodeNew(NBLOCK, line);
    block->block.count = 1 + mcount;
    block->block.stmts = malloc((1 + mcount) * sizeof(Node *));
    block->block.stmts[0] = n;
    for (int i = 0; i < mcount; i++) {
      block->block.stmts[1 + i] = methods[i];
    }
    free(methods);
    return block;
  }
  free(methods);
  return n;
}

Node *ParseActor(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  Token nm = Expect(p, TIDENT);
  char *aname = strdup(nm.val);
  TokFree(&nm);

  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  int fc = 0, fcap = 4;
  char **fnames = malloc(fcap * sizeof(char *));
  char **ftypes = malloc(fcap * sizeof(char *));
  Node **fdefaults = malloc(fcap * sizeof(Node *));
  int mcount = 0, mcap = 4;
  Node **methods = malloc(mcap * sizeof(Node *));

  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (Check(p, TFN) || Check(p, TASYNC)) {
      int is_async = 0;
      if (Check(p, TASYNC)) {
        Token as = Consume(p);
        TokFree(&as);
        is_async = 1;
      }
      Token fnkw = Expect(p, TFN);
      TokFree(&fnkw);
      Token mname = Expect(p, TIDENT);
      size_t len = strlen(aname) + 1 + strlen(mname.val) + 1;
      char *fullname = malloc(len);
      snprintf(fullname, len, "%s.%s", aname, mname.val);
      TokFree(&mname);
      Node *fndecl = ParseFnBody(p, p->cur.line, fullname);
      if (is_async)
        fndecl->fn.isasync = 1;
      if (fndecl->fn.pc == 0 || strcmp(fndecl->fn.pnames[0], "self") != 0) {
        char **new_pnames = malloc((fndecl->fn.pc + 1) * sizeof(char *));
        char **new_ptypes = malloc((fndecl->fn.pc + 1) * sizeof(char *));
        Node **new_pdefaults =
            fndecl->fn.pdefaults ? malloc((fndecl->fn.pc + 1) * sizeof(Node *))
                                 : NULL;
        new_pnames[0] = strdup("self");
        new_ptypes[0] = strdup(aname);
        if (new_pdefaults)
          new_pdefaults[0] = NULL;
        for (int k = 0; k < fndecl->fn.pc; k++) {
          new_pnames[k + 1] = fndecl->fn.pnames[k];
          new_ptypes[k + 1] = fndecl->fn.ptypes[k];
          if (new_pdefaults && fndecl->fn.pdefaults)
            new_pdefaults[k + 1] = fndecl->fn.pdefaults[k];
        }
        if (fndecl->fn.pnames)
          free(fndecl->fn.pnames);
        if (fndecl->fn.ptypes)
          free(fndecl->fn.ptypes);
        if (fndecl->fn.pdefaults)
          free(fndecl->fn.pdefaults);
        fndecl->fn.pnames = new_pnames;
        fndecl->fn.ptypes = new_ptypes;
        fndecl->fn.pdefaults = new_pdefaults;
        fndecl->fn.pc++;
      }
      if (mcount == mcap) {
        mcap *= 2;
        methods = realloc(methods, mcap * sizeof(Node *));
      }
      methods[mcount++] = fndecl;
      if (Check(p, TSEMI)) {
        Token sc = Consume(p);
        TokFree(&sc);
      } else if (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
      }
      continue;
    }
    if (Check(p, TLET) || Check(p, TMUT)) {
      Token letkw = Consume(p);
      TokFree(&letkw);
    }
    Token fn = Expect(p, TIDENT);
    char *fname = fn.val ? strdup(fn.val) : strdup("");
    TokFree(&fn);
    char *ftype = strdup("any");
    if (Check(p, TCOLON)) {
      Token co = Consume(p);
      TokFree(&co);
      free(ftype);
      ftype = ParseType(p);
    }
    Node *fdef = NULL;
    if (Check(p, TEQ)) {
      Token eq = Consume(p);
      TokFree(&eq);
      fdef = ParserExpr(p);
    }
    if (Check(p, TSEMI)) {
      Token sc = Consume(p);
      TokFree(&sc);
    } else if (Check(p, TCOMMA)) {
      Token cm = Consume(p);
      TokFree(&cm);
    }
    if (fc == fcap) {
      fcap *= 2;
      fnames = realloc(fnames, fcap * sizeof(char *));
      ftypes = realloc(ftypes, fcap * sizeof(char *));
      fdefaults = realloc(fdefaults, fcap * sizeof(Node *));
    }
    fnames[fc] = fname;
    ftypes[fc] = ftype;
    fdefaults[fc] = fdef;
    fc++;
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);

  Node *n = NodeNew(NACTORDECL, line);
  n->actordecl.name = aname;
  n->actordecl.fnames = fnames;
  n->actordecl.ftypes = ftypes;
  n->actordecl.fdefaults = fdefaults;
  n->actordecl.fc = fc;
  n->actordecl.methods = methods;
  n->actordecl.mc = mcount;
  n->actordecl.visibility = VIS_PUB;
  return n;
}

Node *ParseEffect(Parser *p) {
  int line = p->cur.line;
  Token ekw = Expect(p, TEFFECT);
  TokFree(&ekw);
  Token ename = Expect(p, TIDENT);
  char *eff_name = strdup(ename.val);
  TokFree(&ename);
  if (Check(p, TLT)) {
    Token lt = Consume(p);
    TokFree(&lt);
    Token tp = Expect(p, TIDENT);
    TokFree(&tp);
    Token gt = Expect(p, TGT);
    TokFree(&gt);
  }
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  int opcap = 4, opcount = 0;
  char **opnames = malloc(opcap * sizeof(char *));
  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (Check(p, TFN)) {
      Token fnkw = Consume(p);
      TokFree(&fnkw);
    }
    Token opTok = Expect(p, TIDENT);
    if (opcount == opcap) {
      opcap *= 2;
      opnames = realloc(opnames, opcap * sizeof(char *));
    }
    opnames[opcount++] = strdup(opTok.val);
    TokFree(&opTok);
    if (Check(p, TLPAREN)) {
      Token lp = Consume(p);
      TokFree(&lp);
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        Token pt = Consume(p);
        TokFree(&pt);
      }
      if (Check(p, TRPAREN)) {
        Token rp = Consume(p);
        TokFree(&rp);
      }
    }
    if (Check(p, TARROW) || Check(p, TFATARROW)) {
      Token ar = Consume(p);
      TokFree(&ar);
      if (Check(p, TIDENT) || Check(p, TSTR) || Check(p, TINT) ||
          Check(p, TVOID)) {
        Token rt = Consume(p);
        TokFree(&rt);
      }
    }
    if (Check(p, TSEMI)) {
      Token sc = Consume(p);
      TokFree(&sc);
    }
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  Node *node = NodeNew(NEFFECTDECL, line);
  node->effectdecl.name = eff_name;
  node->effectdecl.opnames = opnames;
  node->effectdecl.opcount = opcount;
  node->effectdecl.opparamnames = NULL;
  node->effectdecl.opparamtypes = NULL;
  node->effectdecl.opparamcounts = NULL;
  return node;
}

Node *ParsePerform(Parser *p) {
  int line = p->cur.line;
  Token pkw = Expect(p, TPERFORM);
  TokFree(&pkw);
  Token firstTok = Expect(p, TIDENT);
  char *effname = NULL;
  char *opname = NULL;
  if (Check(p, TDOT)) {
    Token dot = Consume(p);
    TokFree(&dot);
    effname = strdup(firstTok.val);
    Token secondTok = Expect(p, TIDENT);
    opname = strdup(secondTok.val);
    TokFree(&secondTok);
  } else {
    opname = strdup(firstTok.val);
  }
  TokFree(&firstTok);
  int argcap = 4, argcount = 0;
  Node **args = malloc(argcap * sizeof(Node *));
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
      if (argcount == argcap) {
        argcap *= 2;
        args = realloc(args, argcap * sizeof(Node *));
      }
      args[argcount++] = ParserExpr(p);
      if (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
      } else {
        break;
      }
    }
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  }
  Node *node = NodeNew(NPERFORM, line);
  node->performn.effectname = effname;
  node->performn.opname = opname;
  node->performn.args = args;
  node->performn.argcount = argcount;
  return node;
}

Node *ParseHandle(Parser *p) {
  int line = p->cur.line;
  Token hkw = Expect(p, THANDLE);
  TokFree(&hkw);
  Node *body = NULL;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    body = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  } else {
    body = ParserExpr(p);
  }
  if (Check(p, TIDENT) && strcmp(p->cur.val, "with") == 0) {
    Token wkw = Consume(p);
    TokFree(&wkw);
  }
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  int hcap = 4, hcount = 0;
  char **opnames = malloc(hcap * sizeof(char *));
  Node **handlers = malloc(hcap * sizeof(Node *));
  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    Token opTok = Expect(p, TIDENT);
    char *opname = NULL;
    if (Check(p, TDOT)) {
      Token dot = Consume(p);
      TokFree(&dot);
      Token subTok = Expect(p, TIDENT);
      size_t len = strlen(opTok.val) + 1 + strlen(subTok.val) + 1;
      opname = malloc(len);
      snprintf(opname, len, "%s.%s", opTok.val, subTok.val);
      TokFree(&subTok);
    } else {
      opname = strdup(opTok.val);
    }
    TokFree(&opTok);
    int pcap = 4, pcount = 0;
    char **pnames = malloc(pcap * sizeof(char *));
    char **ptypes = malloc(pcap * sizeof(char *));
    if (Check(p, TLPAREN)) {
      Token lp = Consume(p);
      TokFree(&lp);
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        Token pt = Expect(p, TIDENT);
        if (pcount == pcap) {
          pcap *= 2;
          pnames = realloc(pnames, pcap * sizeof(char *));
          ptypes = realloc(ptypes, pcap * sizeof(char *));
        }
        pnames[pcount] = strdup(pt.val);
        ptypes[pcount] = strdup("any");
        pcount++;
        TokFree(&pt);
        if (Check(p, TCOLON)) {
          Token co = Consume(p);
          TokFree(&co);
          free(ptypes[pcount - 1]);
          ptypes[pcount - 1] = ParseType(p);
        }
        if (Check(p, TCOMMA)) {
          Token cm = Consume(p);
          TokFree(&cm);
        } else {
          break;
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
    }
    if (Check(p, TFATARROW) || Check(p, TARROW)) {
      Token fa = Consume(p);
      TokFree(&fa);
    }
    Node *hbody = NULL;
    if (Check(p, TLBRACE)) {
      hbody = ParseBlock(p);
    } else {
      Node *hexpr = ParserExpr(p);
      if (hexpr && hexpr->type != NRETURN && hexpr->type != NRESUME &&
          hexpr->type != NBLOCK) {
        hbody = NodeNew(NRETURN, line);
        hbody->single.expr = hexpr;
      } else {
        hbody = hexpr;
      }
    }
    static int anonHCount = 0;
    char anonHName[64];
    snprintf(anonHName, sizeof(anonHName), "__anon_handler_%d", anonHCount++);
    Node *handlerfn = NodeNew(NFNDECL, line);
    handlerfn->fn.name = strdup(anonHName);
    handlerfn->fn.pnames = pnames;
    handlerfn->fn.ptypes = ptypes;
    handlerfn->fn.pc = pcount;
    handlerfn->fn.body = hbody;
    handlerfn->fn.isasync = 0;
    handlerfn->fn.ret = NULL;
    handlerfn->fn.effect = NULL;
    handlerfn->fn.pdefaults = NULL;
    handlerfn->fn.requires = NULL;
    handlerfn->fn.req_count = 0;
    handlerfn->fn.ensures = NULL;
    handlerfn->fn.ens_count = 0;
    handlerfn->fn.tpc = 0;
    handlerfn->fn.tparams = NULL;

    if (hcount == hcap) {
      hcap *= 2;
      opnames = realloc(opnames, hcap * sizeof(char *));
      handlers = realloc(handlers, hcap * sizeof(Node *));
    }
    opnames[hcount] = opname;
    handlers[hcount] = handlerfn;
    hcount++;
    if (Check(p, TCOMMA)) {
      Token cm = Consume(p);
      TokFree(&cm);
    }
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  Node *node = NodeNew(NHANDLE, line);
  node->handlen.body = body;
  node->handlen.opnames = opnames;
  node->handlen.handlers = handlers;
  node->handlen.count = hcount;
  return node;
}

Node *ParseResume(Parser *p) {
  int line = p->cur.line;
  Token rkw = Expect(p, TRESUME);
  TokFree(&rkw);
  Node *expr = NULL;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    if (!Check(p, TRPAREN)) {
      expr = ParserExpr(p);
    }
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  } else if (!Check(p, TSEMI) && !Check(p, TRBRACE) && !Check(p, TEOF)) {
    expr = ParserExpr(p);
  }
  Node *node = NodeNew(NRESUME, line);
  node->resumen.expr = expr;
  return node;
}

Node *ParseAtomic(Parser *p) {
  int line = p->cur.line;
  Token akw = Expect(p, TATOMIC);
  TokFree(&akw);
  Node *body = NULL;
  if (Check(p, TLBRACE)) {
    body = ParseBlock(p);
  } else if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    body = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  } else {
    body = ParseStmt(p);
  }
  Node *node = NodeNew(NATOMIC, line);
  node->atomicn.body = body;
  return node;
}

Node *ParsePattern(Parser *p);

static Node *ParsePatternPrimary(Parser *p) {
  int line = p->cur.line;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    Node *first = ParsePattern(p);
    if (Check(p, TCOMMA)) {
      int cap = 4, count = 0;
      Node **patterns = malloc(cap * sizeof(Node *));
      patterns[count++] = first;
      while (Check(p, TCOMMA)) {
        Token cm = Consume(p);
        TokFree(&cm);
        if (Check(p, TRPAREN))
          break;
        if (count == cap) {
          cap *= 2;
          patterns = realloc(patterns, cap * sizeof(Node *));
        }
        patterns[count++] = ParsePattern(p);
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *n = NodeNew(NTUPLEPAT, line);
      n->tuplepat.patterns = patterns;
      n->tuplepat.count = count;
      return n;
    }
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    return first;
  }

  if (Check(p, TASM) || (Check(p, TIDENT) && strcmp(p->cur.val, "asm") == 0)) {
    Token tok = Consume(p);
    TokFree(&tok);
    Token lb = Expect(p, TLBRACE);
    TokFree(&lb);
    Token str = (Check(p, TRAWSTRLIT) ? Consume(p) : Expect(p, TSTRLIT));
    char *code = strdup(str.val);
    TokFree(&str);
    Token rb = Expect(p, TRBRACE);
    TokFree(&rb);
    Node *n = NodeNew(NASM, line);
    n->asmstmt.code = code;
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
  if (Check(p, TBOOL) || Check(p, TBOOLLIT)) {
    Token t = Consume(p);
    Node *n = NodeNew(NBOOL, line);
    n->ival = (strcmp(t.val, "true") == 0) ? 1 : 0;
    TokFree(&t);
    return n;
  }
  if (Check(p, TSTR) || Check(p, TSTRLIT) || Check(p, TRAWSTRLIT)) {
    Token t = Consume(p);
    Node *n = NodeNew(NSTR, line);
    n->sval = strdup(t.val);
    TokFree(&t);
    return n;
  }
  if (Check(p, TNULL)) {
    Token t = Consume(p);
    TokFree(&t);
    return NodeNew(NNULL, line);
  }
  if (Check(p, TACTOR)) {
    Token t = Consume(p);
    Node *n = NodeNew(NIDENT, line);
    n->sval = strdup("actor");
    TokFree(&t);
    return n;
  }
  if (Check(p, TGPU)) {
    Token t = Consume(p);
    Node *n = NodeNew(NIDENT, line);
    n->sval = strdup("gpu");
    TokFree(&t);
    return n;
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
  if (Check(p, TLBRACKET)) {
    Token lb = Consume(p);
    TokFree(&lb);
    int cap = 4, count = 0, hasrest = 0, restidx = -1;
    Node **pats = malloc(cap * sizeof(Node *));
    while (!Check(p, TRBRACKET) && !Check(p, TEOF)) {
      if (count == cap) {
        cap *= 2;
        pats = realloc(pats, cap * sizeof(Node *));
      }
      if (Check(p, TDOTDOT) || Check(p, TDOTDOTDOT)) {
        Token dd = Consume(p);
        TokFree(&dd);
        hasrest = 1;
        restidx = count;
        if (Check(p, TIDENT)) {
          Token rt = Consume(p);
          Node *rn = NodeNew(NIDENT, line);
          rn->sval = strdup(rt.val);
          TokFree(&rt);
          pats[count++] = rn;
        } else {
          Node *rn = NodeNew(NIDENT, line);
          rn->sval = strdup("_");
          pats[count++] = rn;
        }
      } else {
        pats[count++] = ParsePattern(p);
      }
      if (!Check(p, TRBRACKET)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rb = Expect(p, TRBRACKET);
    TokFree(&rb);
    Node *n = NodeNew(NARRPAT, line);
    n->arrpat.patterns = pats;
    n->arrpat.count = count;
    n->arrpat.hasrest = hasrest;
    n->arrpat.restidx = restidx;
    return n;
  }
  if (Check(p, TMOVE)) {
    Token mv = Consume(p);
    TokFree(&mv);
    return ParsePrimary(p);
  }

  if (Check(p, TIDENT)) {
    Token firsttok = Consume(p);
    char *name = strdup(firsttok.val);
    TokFree(&firsttok);

    /* Consume :: path segments: ident::ident::... or ident::* */
    while (Check(p, TCOLONCOLON)) {
      Token cctok = Consume(p); /* consume :: */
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
        /* wildcard: math::* */
        Token star = Consume(p);
        TokFree(&star);
        int newlen = (int)(strlen(name) + 4);
        char *newname = malloc(newlen);
        snprintf(newname, newlen, "%s::*", name);
        free(name);
        name = newname;
        break; /* * must be last segment */
      } else {
        /* bare :: at end, treat as-is */
        break;
      }
    }

    if (Check(p, TDOT)) {
      Token dt = Consume(p);
      TokFree(&dt);
      Token fieldtok = Expect(p, TIDENT);
      char *fieldname = strdup(fieldtok.val);
      TokFree(&fieldtok);

      if (Check(p, TLPAREN)) {
        Token lp = Consume(p);
        TokFree(&lp);
        int cap = 4, count = 0;
        Node **args = malloc(cap * sizeof(Node *));
        while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
          if (count == cap) {
            cap *= 2;
            args = realloc(args, cap * sizeof(Node *));
          }
          args[count++] = ParsePattern(p);
          if (!Check(p, TRPAREN)) {
            Token cm = Expect(p, TCOMMA);
            TokFree(&cm);
          }
        }
        Token rp = Expect(p, TRPAREN);
        TokFree(&rp);

        Node *member = NodeNew(NMEMBER, line);
        member->member.obj = NodeNew(NIDENT, line);
        member->member.obj->sval = name;
        member->member.field = fieldname;

        Node *call = NodeNew(NCALL, line);
        call->call.callee = member;
        call->call.args = args;
        call->call.argc = count;
        return call;
      }

      Node *member = NodeNew(NMEMBER, line);
      member->member.obj = NodeNew(NIDENT, line);
      member->member.obj->sval = name;
      member->member.field = fieldname;
      return member;
    }

    if (Check(p, TLPAREN)) {
      Token lp = Consume(p);
      TokFree(&lp);
      int cap = 4, count = 0;
      Node **args = malloc(cap * sizeof(Node *));
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        if (count == cap) {
          cap *= 2;
          args = realloc(args, cap * sizeof(Node *));
        }
        args[count++] = ParsePattern(p);
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);

      Node *call = NodeNew(NCALL, line);
      call->call.callee = NodeNew(NIDENT, line);
      call->call.callee->sval = name;
      call->call.args = args;
      call->call.argc = count;
      return call;
    }

    if (Check(p, TLBRACE)) {
      Token lb = Consume(p);
      TokFree(&lb);
      int cap = 4, count = 0;
      char **fields = malloc(cap * sizeof(char *));
      Node **patterns = malloc(cap * sizeof(Node *));
      while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
        if (count == cap) {
          cap *= 2;
          fields = realloc(fields, cap * sizeof(char *));
          patterns = realloc(patterns, cap * sizeof(Node *));
        }
        char *fname = NULL;
        if (p->cur.val) {
          Token fld = Consume(p);
          fname = strdup(fld.val);
          TokFree(&fld);
        } else {
          Token fld = Expect(p, TIDENT);
          fname = strdup(fld.val);
          TokFree(&fld);
        }
        fields[count] = fname;

        if (Check(p, TCOLON)) {
          Token cl = Consume(p);
          TokFree(&cl);
          patterns[count] = ParsePattern(p);
        } else {
          patterns[count] = NodeNew(NIDENT, line);
          patterns[count]->sval = strdup(fields[count]);
        }
        count++;
        if (!Check(p, TRBRACE)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rb = Expect(p, TRBRACE);
      TokFree(&rb);

      Node *n = NodeNew(NSTRUCTPAT, line);
      n->structpat.name = name;
      n->structpat.fields = fields;
      n->structpat.patterns = patterns;
      n->structpat.count = count;
      return n;
    }

    Node *n = NodeNew(NIDENT, line);
    n->sval = name;
    return n;
  }

  Token bad = Consume(p);
  Node *n = NodeNew(NIDENT, line);
  n->sval = strdup(bad.val);
  TokFree(&bad);
  return n;
}

Node *ParsePattern(Parser *p) {
  if (p->recursion_depth >= PARSER_MAX_RECURSION_DEPTH) {
    if (!p->suppresserrors) {
      fprintf(stderr, "Syntax error on line %d: pattern nesting exceeds maximum recursion depth\n", p->cur.line);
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
  Node *left = ParsePatternPrimary(p);
  while (Check(p, TPIPE)) {
    Token pipetok = Consume(p);
    TokFree(&pipetok);
    Node *right = ParsePatternPrimary(p);
    Node *parent = NodeNew(NORPAT, left->line);
    parent->orpat.left = left;
    parent->orpat.right = right;
    left = parent;
  }
  p->recursion_depth--;
  return left;
}

static Node *ParseMatchBody(Parser *p);

Node *ParsePatternMatch(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  Node *expr = NULL;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    expr = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
  } else {
    expr = ParserExpr(p);
  }
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);

  int cap = 4;
  Node **patterns = malloc(cap * sizeof(Node *));
  Node **bodies = malloc(cap * sizeof(Node *));
  Node **guards = malloc(cap * sizeof(Node *));
  int count = 0;

  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (count == cap) {
      cap *= 2;
      patterns = realloc(patterns, cap * sizeof(Node *));
      bodies = realloc(bodies, cap * sizeof(Node *));
      guards = realloc(guards, cap * sizeof(Node *));
    }

    int isdefault = 0;
    if (Match(p, TCASE)) {
      // consumed case
    }
    if (Match(p, TDEFAULT) || Match(p, TELSE)) {
      isdefault = 1;
    }

    Node *pat = NULL;
    if (isdefault) {
      pat = NodeNew(NIDENT, p->cur.line);
      pat->sval = strdup("_");
    } else {
      pat = ParsePattern(p);
    }

    Node *guard = NULL;
    if (Match(p, TIF)) {
      guard = ParserExpr(p);
    }

    Node *body = NULL;
    if (Check(p, TFATARROW)) {
      Token arrow = Consume(p);
      TokFree(&arrow);
      body = ParseMatchBody(p);
    } else {
      Token co = Expect(p, TCOLON);
      TokFree(&co);
      body = NodeNew(NBLOCK, p->cur.line);
      int bcap = 4;
      body->block.stmts = malloc(bcap * sizeof(Node *));
      body->block.count = 0;
      while (!Check(p, TCASE) && !Check(p, TDEFAULT) && !Check(p, TRBRACE) &&
             !Check(p, TEOF)) {
        size_t prev_pos = p->lex.pos;
        TType prev_type = p->cur.type;
        int prev_q = p->lex.queued_count;
        Node *s = ParseStmt(p);
        if (!s) {
          if (p->lex.pos == prev_pos && p->cur.type == prev_type &&
              p->lex.queued_count == prev_q) {
            ParseSynchronize(p);
            if (p->lex.pos == prev_pos && p->cur.type == prev_type &&
                p->lex.queued_count == prev_q &&
                !Check(p, TCASE) && !Check(p, TDEFAULT) &&
                !Check(p, TRBRACE) && !Check(p, TEOF)) {
              Token skip = Consume(p);
              TokFree(&skip);
            }
          }
          continue;
        }
        if (body->block.count == bcap) {
          bcap *= 2;
          body->block.stmts = realloc(body->block.stmts, bcap * sizeof(Node *));
        }
        body->block.stmts[body->block.count++] = s;
      }
    }

    patterns[count] = pat;
    guards[count] = guard;
    bodies[count] = body;
    count++;

    if (Check(p, TCOMMA)) {
      Token cm = Consume(p);
      TokFree(&cm);
    }
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);

  Node *n = NodeNew(NMATCH, line);
  n->match.expr = expr;
  n->match.patterns = patterns;
  n->match.bodies = bodies;
  n->match.guards = guards;
  n->match.count = count;
  return n;
}

Node *ParseSwitch(Parser *p) { return ParsePatternMatch(p); }

Node *ParseEnum(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  Token nm = Expect(p, TIDENT);
  char *ename = strdup(nm.val);
  TokFree(&nm);
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);
  int cap = 8, count = 0;
  char **members = malloc(cap * sizeof(char *));
  int64_t *values = malloc(cap * sizeof(int64_t));
  char ***membertypes = calloc(cap, sizeof(char **));
  int *membertypecounts = calloc(cap, sizeof(int));
  int isadt = 0;
  int64_t nextval = 0;
  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (count == cap) {
      cap *= 2;
      members = realloc(members, cap * sizeof(char *));
      values = realloc(values, cap * sizeof(int64_t));
      membertypes = realloc(membertypes, cap * sizeof(char **));
      membertypecounts = realloc(membertypecounts, cap * sizeof(int));
      for (int i = count; i < cap; i++) {
        membertypes[i] = NULL;
        membertypecounts[i] = 0;
      }
    }
    Token mt = Expect(p, TIDENT);
    members[count] = strdup(mt.val);
    TokFree(&mt);

    if (Check(p, TLPAREN)) {
      isadt = 1;
      Token lp = Consume(p);
      TokFree(&lp);
      int mcap = 4;
      char **mtypes = malloc(mcap * sizeof(char *));
      int mcount = 0;
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        char *t = ParseType(p);
        if (mcount == mcap) {
          mcap *= 2;
          mtypes = realloc(mtypes, mcap * sizeof(char *));
        }
        mtypes[mcount++] = t;
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      membertypes[count] = mtypes;
      membertypecounts[count] = mcount;
    } else {
      membertypes[count] = NULL;
      membertypecounts[count] = 0;
    }

    if (Match(p, TEQ)) {
      Token vt = Expect(p, TINTLIT);
      nextval = atoll(vt.val);
      TokFree(&vt);
    }
    values[count++] = nextval++;
    if (!Check(p, TRBRACE)) {
      Token cm = Expect(p, TCOMMA);
      TokFree(&cm);
    }
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  Token sc = Expect(p, TSEMI);
  TokFree(&sc);
  Node *n = NodeNew(NENUMDECL, line);
  n->enumdecl.name = ename;
  n->enumdecl.members = members;
  n->enumdecl.values = values;
  n->enumdecl.count = count;
  n->enumdecl.membertypes = membertypes;
  n->enumdecl.membertypecounts = membertypecounts;
  n->enumdecl.isadt = isadt;
  return n;
}

static Node *ParseMatchBody(Parser *p) {
  int line = p->cur.line;
  if (Check(p, TLBRACE)) {
    return ParseBlock(p);
  }
  if (Check(p, TPRINT)) {
    Token kw = Consume(p);
    TokFree(&kw);
    Token lp = Expect(p, TLPAREN);
    TokFree(&lp);
    Node *e = ParserExpr(p);
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);
    Node *n = NodeNew(NPRINT, line);
    n->single.expr = e;
    return n;
  }
  if (Check(p, TRETURN)) {
    Token kw = Consume(p);
    TokFree(&kw);
    Node *e = NULL;
    if (!Check(p, TCOMMA) && !Check(p, TRBRACE)) {
      e = ParserExpr(p);
    }
    Node *n = NodeNew(NRETURN, line);
    n->single.expr = e;
    return n;
  }
  if (Check(p, TBREAK)) {
    Token kw = Consume(p);
    TokFree(&kw);
    return NodeNew(NBREAK, line);
  }
  if (Check(p, TCONTINUE)) {
    Token kw = Consume(p);
    TokFree(&kw);
    return NodeNew(NCONTINUE, line);
  }
  if (Check(p, TTHROW)) {
    Token kw = Consume(p);
    TokFree(&kw);
    Node *e = ParserExpr(p);
    Node *n = NodeNew(NTHROW, line);
    n->throwstmt.expr = e;
    return n;
  }
  if (Check(p, TYIELD)) {
    Token kw = Consume(p);
    TokFree(&kw);
    Node *e = NULL;
    if (!Check(p, TCOMMA) && !Check(p, TRBRACE)) {
      e = ParserExpr(p);
    }
    Node *n = NodeNew(NYIELD, line);
    n->yieldstmt.expr = e;
    return n;
  }
  Node *e = ParserExpr(p);
  Node *n = NodeNew(NEXPRSTMT, line);
  n->single.expr = e;
  return n;
}

Node *ParseMatch(Parser *p) { return ParsePatternMatch(p); }

Node *ParseInterface(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw); // interface
  Token nm = Expect(p, TIDENT);
  char *iname = strdup(nm.val);
  TokFree(&nm);
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);

  int cap = 4;
  char **fnames = malloc(cap * sizeof(char *));
  char **rettypes = malloc(cap * sizeof(char *));
  char ***paramtypes = malloc(cap * sizeof(char **));
  char ***paramnames = malloc(cap * sizeof(char **));
  int *paramcounts = malloc(cap * sizeof(int));
  int *hasdefault = malloc(cap * sizeof(int));
  Node **defaultbodies = malloc(cap * sizeof(Node *));
  int count = 0;

  int assoccap = 4;
  char **assoctypes = malloc(assoccap * sizeof(char *));
  int assoccount = 0;

  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (Check(p, TTYPE) ||
        (Check(p, TIDENT) && strcmp(p->cur.val, "type") == 0)) {
      Token ty = Consume(p);
      TokFree(&ty);
      Token nmtok = Expect(p, TIDENT);
      if (assoccount == assoccap) {
        assoccap *= 2;
        assoctypes = realloc(assoctypes, assoccap * sizeof(char *));
      }
      assoctypes[assoccount++] = strdup(nmtok.val);
      TokFree(&nmtok);
      Token sc = Expect(p, TSEMI);
      TokFree(&sc);
      continue;
    }

    if (count == cap) {
      cap *= 2;
      fnames = realloc(fnames, cap * sizeof(char *));
      rettypes = realloc(rettypes, cap * sizeof(char *));
      paramtypes = realloc(paramtypes, cap * sizeof(char **));
      paramnames = realloc(paramnames, cap * sizeof(char **));
      paramcounts = realloc(paramcounts, cap * sizeof(int));
      hasdefault = realloc(hasdefault, cap * sizeof(int));
      defaultbodies = realloc(defaultbodies, cap * sizeof(Node *));
    }

    Token fnkw = Expect(p, TFN);
    TokFree(&fnkw);
    Token fn = Expect(p, TIDENT);
    char *fname = fn.val ? strdup(fn.val) : strdup("");
    TokFree(&fn);
    Token lp = Expect(p, TLPAREN);
    TokFree(&lp);

    int pcap = 4;
    char **ptypes = malloc(pcap * sizeof(char *));
    char **pnames = malloc(pcap * sizeof(char *));
    int pcount = 0;

    while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
      Token pn = Expect(p, TIDENT);
      Token co = Expect(p, TCOLON);
      TokFree(&co);
      char *pt = ParseType(p);

      if (pcount == pcap) {
        pcap *= 2;
        ptypes = realloc(ptypes, pcap * sizeof(char *));
        pnames = realloc(pnames, pcap * sizeof(char *));
      }
      pnames[pcount] = strdup(pn.val);
      ptypes[pcount] = pt;
      pcount++;
      TokFree(&pn);

      if (!Check(p, TRPAREN)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token rp = Expect(p, TRPAREN);
    TokFree(&rp);

    char *ret = NULL;
    if (Match(p, TARROW)) {
      ret = ParseType(p);
    } else {
      ret = strdup("void");
    }

    Node *defbody = NULL;
    int hasdef = 0;
    if (Check(p, TLBRACE)) {
      defbody = ParseBlock(p);
      hasdef = 1;
    } else {
      Token sc = Expect(p, TSEMI);
      TokFree(&sc);
    }

    fnames[count] = fname;
    rettypes[count] = ret;
    paramtypes[count] = ptypes;
    paramnames[count] = pnames;
    paramcounts[count] = pcount;
    hasdefault[count] = hasdef;
    defaultbodies[count] = defbody;
    count++;
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);

  Node *n = NodeNew(NINTERFACEDECL, line);
  n->interfacedecl.name = iname;
  n->interfacedecl.fnames = fnames;
  n->interfacedecl.rettypes = rettypes;
  n->interfacedecl.paramtypes = paramtypes;
  n->interfacedecl.paramnames = paramnames;
  n->interfacedecl.paramcounts = paramcounts;
  n->interfacedecl.hasdefault = hasdefault;
  n->interfacedecl.defaultbodies = defaultbodies;
  n->interfacedecl.count = count;
  n->interfacedecl.assoctypes = assoctypes;
  n->interfacedecl.assoccount = assoccount;
  return n;
}

/*
 * Decorator desugaring strategy for functions:
 *
 *   @deco fn f(x) { ... }
 *
 * desugars to:
 *
 *   fn origfnf(x) { ... }      // registered under mangled name
 *   let f = deco(origfnf);     // public 'f' is a let-variable, not a compiled
 * fn
 *
 * Multiple decorators (@a @b fn f)  -  applied bottom-up:
 *   fn origfnf(x) { ... }
 *   let f = b(origfnf);
 *   f = a(f);
 *
 * For struct/interface decorators, we emit annotation calls:
 *   struct S { ... }
 *   deco(S);    // side-effect annotation
 */
Node *ParseDecoratedStmt(Parser *p) {
  int line = p->cur.line;

  /* Collect decorator expressions in order */
  int dcap = 4, dcount = 0;
  Node **decos = malloc(dcap * sizeof(Node *));

  while (p->cur.type == TAT) {
    Token at = Consume(p);
    TokFree(&at);
    /* parse the decorator: @name or @name(args) */
    Node *decoexpr = ParsePrimary(p);
    /* handle @deco(args)  -  turns into a partial-application call */
    while (p->cur.type == TLPAREN) {
      Token lp = Consume(p);
      TokFree(&lp);
      int argc = 0, acap = 4;
      Node **args = malloc(acap * sizeof(Node *));
      int *spreads = malloc(acap * sizeof(int));
      while (!Check(p, TRPAREN) && !Check(p, TEOF)) {
        if (argc == acap) {
          acap *= 2;
          args = realloc(args, acap * sizeof(Node *));
          spreads = realloc(spreads, acap * sizeof(int));
        }
        int isspread = 0;
        if (Check(p, TDOTDOTDOT)) {
          Token sp = Consume(p);
          TokFree(&sp);
          isspread = 1;
        }
        args[argc] = ParserExpr(p);
        spreads[argc] = isspread;
        argc++;
        if (!Check(p, TRPAREN)) {
          Token cm = Expect(p, TCOMMA);
          TokFree(&cm);
        }
      }
      Token rp = Expect(p, TRPAREN);
      TokFree(&rp);
      Node *call = NodeNew(NCALL, decoexpr->line);
      call->call.callee = decoexpr;
      call->call.args = args;
      call->call.argc = argc;
      call->call.isspread = spreads;
      call->call.targs = NULL;
      call->call.tc = 0;
      decoexpr = call;
    }
    if (dcount == dcap) {
      dcap *= 2;
      decos = realloc(decos, dcap * sizeof(Node *));
    }
    decos[dcount++] = decoexpr;
  }

  /* Parse the decorated declaration */
  Node *decl = NULL;
  char *declname = NULL;
  int isfn = 0;

  if (p->cur.type == TFN) {
    decl = ParseFn(p);
    if (decl) {
      declname = decl->fn.name;
      isfn = 1;
    }
  } else if (p->cur.type == TASYNC) {
    Token asynctok = Consume(p);
    TokFree(&asynctok);
    if (!Check(p, TFN)) {
      fprintf(stderr, "Expected 'fn' after 'async'\n");
      free(decos);
      return NULL;
    }
    Token kw2 = Consume(p);
    TokFree(&kw2);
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
    decl = ParseFnBody(p, line, fname);
    decl->fn.isasync = 1;
    declname = decl->fn.name;
    isfn = 1;
  } else if (p->cur.type == TSTRUCT) {
    decl = ParseStruct(p);
    if (decl)
      declname = decl->strct.name;
  } else if (p->cur.type == TINTERFACE) {
    decl = ParseInterface(p);
    if (decl)
      declname = decl->interfacedecl.name;
  } else if (p->cur.type == TLET || p->cur.type == TCONST) {
    decl = ParseVar(p, p->cur.type == TCONST);
    if (decl && (decl->type == NVARDECL || decl->type == NCONSTDECL))
      declname = decl->decl.name;
  } else {
    fprintf(stderr,
            "[line %d] @decorator must precede fn, let, const, struct, or interface\n",
            line);
    for (int i = 0; i < dcount; i++)
      NodeFree(decos[i]);
    free(decos);
    return NULL;
  }

  if (!decl || !declname) {
    for (int i = 0; i < dcount; i++)
      NodeFree(decos[i]);
    free(decos);
    return decl;
  }

  /* Filter out compile-time compiler attributes and attach directly to AST */
  int runtime_dcount = 0;
  for (int i = 0; i < dcount; i++) {
    Node *d = decos[i];
    const char *attr = NULL;
    if (d && d->type == NIDENT)
      attr = d->sval;
    else if (d && d->type == NCALL && d->call.callee &&
             d->call.callee->type == NIDENT)
      attr = d->call.callee->sval;
    if (attr) {
      if ((decl->type == NVARDECL || decl->type == NCONSTDECL) &&
          strcmp(attr, "secret") == 0) {
        decl->decl.is_secret = 1;
        NodeFree(d);
        continue;
      }
      if (decl->type == NSTRUCTDECL && strcmp(attr, "reflect") == 0) {
        decl->strct.is_reflect = 1;
        NodeFree(d);
        continue;
      }
      if (isfn && decl->type == NFNDECL) {
        int handled = 1;
        if (strcmp(attr, "simd") == 0)
          decl->fn.is_simd = 1;
        else if (strcmp(attr, "adaptive") == 0)
          decl->fn.is_adaptive = 1;
        else if (strcmp(attr, "verify") == 0)
          decl->fn.is_verified = 1;
        else if (strcmp(attr, "zkprove") == 0)
          decl->fn.is_zkprove = 1;
        else if (strcmp(attr, "dp") == 0)
          decl->fn.is_dp = 1;
        else if (strcmp(attr, "ephemeral") == 0)
          decl->fn.is_ephemeral = 1;
        else if (strcmp(attr, "realtime") == 0) {
          decl->fn.is_realtime = 1;
          if (d && d->type == NCALL && d->call.argc >= 1 && d->call.args[0] &&
              d->call.args[0]->type == NINT) {
            decl->fn.realtime_budget = d->call.args[0]->ival;
          }
        } else if (strcmp(attr, "intel_cet") == 0)
          decl->fn.sec_flags |= SEC_INTEL_CET;
        else if (strcmp(attr, "arm_pac") == 0)
          decl->fn.sec_flags |= SEC_ARM_PAC;
        else if (strcmp(attr, "enclave") == 0)
          decl->fn.sec_flags |= SEC_ENCLAVE;
        else if (strcmp(attr, "tpm_seal") == 0)
          decl->fn.sec_flags |= SEC_TPM_SEAL;
        else if (strcmp(attr, "stack_protect") == 0)
          decl->fn.sec_flags |= SEC_STACK_PROTECT;
        else if (strcmp(attr, "secret") == 0)
          decl->fn.sec_flags |= SEC_SECRET;
        else if (strcmp(attr, "cap") == 0) {
          decl->fn.has_cap_spec = 1;
          if (d && d->type == NCALL) {
            for (int ci = 0; ci < d->call.argc; ci++) {
              Node *ca = d->call.args ? d->call.args[ci] : NULL;
              const char *cname = (ca && (ca->type == NSTR || ca->type == NIDENT)) ? ca->sval : NULL;
              uint32_t cbit = 0;
              if (!cname || !AksCapFromMaskName(cname, &cbit)) {
                fprintf(stderr, "[line %d] unknown @cap capability '%s'\n", line, cname ? cname : "?");
                p->err = 1; p->error_count++;
              } else { decl->fn.cap_mask |= cbit; }
            }
          }
        } else
          handled = 0;
        if (handled) {
          NodeFree(d);
          continue;
        }
      }
    }
    decos[runtime_dcount++] = d;
  }
  dcount = runtime_dcount;
  if (dcount == 0) {
    free(decos);
    return decl;
  }

  if (isfn) {
    /*
     * Strategy: rename the function to origfn<name> internally, then
     * emit `let <name> = deco[n-1](origfn<name>); <name> = deco[n-2](<name>);
     * ...` This makes <name> a let-variable that always resolves via
     * OPLOADGLOBAL rather than OPPUSHFN, so callers pick up the decorated
     * wrapper.
     */
    char origname[256];
    snprintf(origname, sizeof(origname), "origfn%s", declname);

    /* Rename the fn node to use the mangled name */
    free(decl->fn.name);
    decl->fn.name = strdup(origname);

    /*
     * Build statements:
     *   [0]  fn origfnf(...) { ... }   (already renamed decl)
     *   [1]  let f = deco[last](origfnf)     (NVARDECL)
     *   [2..] f = deco[i](f)                    (NEXPRSTMT(NASSIGN))
     */
    int total =
        1 + 1 + (dcount - 1); /* decl + let + (dcount-1) reassignments */
    if (dcount == 0)
      total = 1; /* no decorators: just the (renamed) fn  -  shouldn't happen */
    Node **stmts = malloc(total * sizeof(Node *));
    stmts[0] = decl;

    if (dcount > 0) {
      /* First: let f = deco[last](origfnf) */
      int last = dcount - 1;
      Node *origref = NodeNew(NIDENT, line);
      origref->sval = strdup(origname);

      Node **c0args = malloc(sizeof(Node *));
      int *c0sp = malloc(sizeof(int));
      c0args[0] = origref;
      c0sp[0] = 0;
      Node *c0 = NodeNew(NCALL, line);
      c0->call.callee = decos[last];
      c0->call.args = c0args;
      c0->call.argc = 1;
      c0->call.isspread = c0sp;
      c0->call.targs = NULL;
      c0->call.tc = 0;

      /* let f = c0  ->  NVARDECL */
      Node *letdecl = NodeNew(NVARDECL, line);
      letdecl->decl.name = strdup(declname);
      letdecl->decl.tname = NULL;
      letdecl->decl.init = c0;
      letdecl->decl.isconst = NULL;
      letdecl->decl.isconstflag = 0;
      stmts[1] = letdecl;

      /* Remaining decorators (bottom-up): f = deco[i](f) */
      for (int i = last - 1; i >= 0; i--) {
        int si = 2 + (last - 1 - i);
        Node *nameref = NodeNew(NIDENT, line);
        nameref->sval = strdup(declname);

        Node **ciargs = malloc(sizeof(Node *));
        int *cisp = malloc(sizeof(int));
        ciargs[0] = nameref;
        cisp[0] = 0;
        Node *ci = NodeNew(NCALL, line);
        ci->call.callee = decos[i];
        ci->call.args = ciargs;
        ci->call.argc = 1;
        ci->call.isspread = cisp;
        ci->call.targs = NULL;
        ci->call.tc = 0;

        Node *lhs = NodeNew(NIDENT, line);
        lhs->sval = strdup(declname);
        Node *asgn = NodeNew(NASSIGN, line);
        asgn->assign.target = lhs;
        asgn->assign.value = ci;

        Node *estmt = NodeNew(NEXPRSTMT, line);
        estmt->single.expr = asgn;
        stmts[si] = estmt;
      }
    }

    free(decos);
    Node *blk = NodeNew(NPROGRAM, line);
    blk->block.stmts = stmts;
    blk->block.count = total;
    return blk;
  } else {
    /*
     * Struct / interface decorator: emit annotation side-effect calls.
     *   struct S { ... }
     *   deco(S);
     * (decorators applied in reverse order so outermost runs last)
     */
    int total = 1 + dcount;
    Node **stmts = malloc(total * sizeof(Node *));
    stmts[0] = decl;

    for (int i = dcount - 1; i >= 0; i--) {
      int si = 1 + (dcount - 1 - i);
      Node *nameref = NodeNew(NIDENT, line);
      nameref->sval = strdup(declname);

      Node **ciargs = malloc(sizeof(Node *));
      int *cisp = malloc(sizeof(int));
      ciargs[0] = nameref;
      cisp[0] = 0;
      Node *ci = NodeNew(NCALL, line);
      ci->call.callee = decos[i];
      ci->call.args = ciargs;
      ci->call.argc = 1;
      ci->call.isspread = cisp;
      ci->call.targs = NULL;
      ci->call.tc = 0;

      Node *estmt = NodeNew(NEXPRSTMT, line);
      estmt->single.expr = ci;
      stmts[si] = estmt;
    }

    free(decos);
    Node *blk = NodeNew(NPROGRAM, line);
    blk->block.stmts = stmts;
    blk->block.count = total;
    return blk;
  }
}

Node *ParseTypeAlias(Parser *p, int isopaque) {
  int line = p->cur.line;
  Token kw = Expect(p, TTYPE);
  TokFree(&kw);
  Token name = Expect(p, TIDENT);
  char *aliasname = strdup(name.val);
  TokFree(&name);
  char **tparams = NULL;
  int tpc = 0;
  if (Check(p, TLT)) {
    Token lt = Consume(p);
    TokFree(&lt);
    int cap = 4;
    tparams = malloc(cap * sizeof(char *));
    while (!Check(p, TGT) && !Check(p, TEOF)) {
      if (tpc == cap) {
        cap *= 2;
        tparams = realloc(tparams, cap * sizeof(char *));
      }
      Token tp = (Check(p, TLIFETIME) || Check(p, TIDENT)) ? Consume(p)
                                                           : Expect(p, TIDENT);
      tparams[tpc++] = strdup(tp.val);
      TokFree(&tp);
      if (!Check(p, TGT)) {
        Token cm = Expect(p, TCOMMA);
        TokFree(&cm);
      }
    }
    Token gt = Expect(p, TGT);
    TokFree(&gt);
  }
  Token eq = Expect(p, TEQ);
  TokFree(&eq);
  char *target = ParseType(p);
  if (Check(p, TWHERE)) {
    Token wh = Consume(p);
    TokFree(&wh);
    Token var = Expect(p, TIDENT);
    char *varname = strdup(var.val);
    TokFree(&var);
    size_t cap = 256;
    char *clause = malloc(cap);
    clause[0] = '\0';
    size_t len = 0;
    int first = 1;
    while (!Check(p, TSEMI) && !Check(p, TEOF)) {
      Token tok = Consume(p);
      size_t vlen = tok.val ? strlen(tok.val) : 0;
      if (clause && len + vlen + 4 >= cap) {
        size_t ncap = (cap * 2 > len + vlen + 4) ? cap * 2 : (len + vlen + 16);
        char *ncl = realloc(clause, ncap);
        if (!ncl) {
          TokFree(&tok);
          break;
        }
        clause = ncl;
        cap = ncap;
      }
      if (clause) {
        if (!first) {
          clause[len++] = ' ';
        }
        if (vlen > 0) {
          memcpy(clause + len, tok.val, vlen);
          len += vlen;
        }
        clause[len] = '\0';
      }
      TokFree(&tok);
      first = 0;
    }
    size_t newlen = strlen(target) + 1 + strlen(varname) + 2 + strlen(varname) +
                    1 + strlen(clause) + 2;
    char *newtarget = malloc(newlen);
    snprintf(newtarget, newlen, "%s{%s: %s %s}", target, varname, varname,
             clause);
    free(target);
    free(clause);
    free(varname);
    target = newtarget;
  }
  Token sc = Expect(p, TSEMI);
  TokFree(&sc);

  Node *n = NodeNew(NTYPEALIAS, line);
  n->typealias.name = aliasname;
  n->typealias.target = target;
  n->typealias.isopaque = isopaque;
  n->typealias.tparams = tparams;
  n->typealias.tpc = tpc;
  return n;
}

Node *ParseSelect(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p); // Tselect
  TokFree(&kw);
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);

  int cap = 4;
  Node **cases = malloc(cap * sizeof(Node *));
  Node **bodies = malloc(cap * sizeof(Node *));
  int count = 0;
  Node *defaultbody = NULL;

  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (count == cap) {
      cap *= 2;
      cases = realloc(cases, cap * sizeof(Node *));
      bodies = realloc(bodies, cap * sizeof(Node *));
    }

    if (Match(p, TDEFAULT)) {
      Token fa = Expect(p, TFATARROW);
      TokFree(&fa);
      defaultbody = ParseBlock(p);
      continue;
    }

    Token ctok = Expect(p, TCASE);
    TokFree(&ctok);
    Node *cnode = NULL;
    if (Check(p, TLET)) {
      int cline = p->cur.line;
      Token lt = Consume(p);
      TokFree(&lt);
      Token nm = Expect(p, TIDENT);
      char *name = strdup(nm.val);
      TokFree(&nm);
      Token eq = Expect(p, TEQ);
      TokFree(&eq);
      Node *init = ParserExpr(p);
      cnode = NodeNew(NVARDECL, cline);
      cnode->decl.name = name;
      cnode->decl.tname = strdup("any");
      cnode->decl.init = init;
      cnode->decl.isconstflag = 0;
    } else {
      cnode = ParserExpr(p);
    }

    Token fa2 = Expect(p, TFATARROW);
    TokFree(&fa2);
    Node *bnode = ParseBlock(p);

    cases[count] = cnode;
    bodies[count] = bnode;
    count++;
  }

  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);

  Node *n = NodeNew(NSELECT, line);
  n->selectn.cases = cases;
  n->selectn.bodies = bodies;
  n->selectn.count = count;
  n->selectn.defaultbody = defaultbody;
  return n;
}

Node *ParseChoreo(Parser *p) {
  int line = p->cur.line;
  Token ckw = Consume(p); /* 'choreo' */
  TokFree(&ckw);

  Token nametok = Expect(p, TIDENT);
  char *cname = strdup(nametok.val ? nametok.val : "Protocol");
  TypeStr ts;
  TypeStrInit(&ts);
  TypeStrAppend(&ts, "choreo ");
  if (nametok.val)
    TypeStrAppend(&ts, nametok.val);
  TokFree(&nametok);

  /* Serialize role parameter list up to '{' */
  while (!Check(p, TLBRACE) && !Check(p, TEOF)) {
    Token tk = Consume(p);
    if (tk.val)
      TypeStrAppend(&ts, tk.val);
    if (tk.type == TCOMMA)
      TypeStrAppend(&ts, " ");
    TokFree(&tk);
  }
  TypeStrAppend(&ts, " {\n");
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);

  int depth = 1;
  int need_space = 0;
  while (depth > 0 && !Check(p, TEOF)) {
    Token tk = Consume(p);
    if (tk.type == TLBRACE) {
      if (need_space)
        TypeStrAppend(&ts, " ");
      TypeStrAppend(&ts, "{\n");
      depth++;
      need_space = 0;
    } else if (tk.type == TRBRACE) {
      depth--;
      TypeStrAppend(&ts, "}\n");
      need_space = 0;
    } else if (tk.type == TARROW) {
      TypeStrAppend(&ts, " -> ");
      need_space = 0;
    } else if (tk.type == TFATARROW) {
      TypeStrAppend(&ts, " => ");
      need_space = 0;
    } else if (tk.type == TCOLON) {
      TypeStrAppend(&ts, " : ");
      need_space = 0;
    } else if (tk.type == TSEMI) {
      TypeStrAppend(&ts, ";\n");
      need_space = 0;
    } else if (tk.type == TCOMMA) {
      TypeStrAppend(&ts, ", ");
      need_space = 0;
    } else if (tk.type == TLPAREN || tk.type == TRPAREN) {
      TypeStrAppend(&ts, tk.val ? tk.val : "");
      need_space = (tk.type == TRPAREN);
    } else {
      if (need_space)
        TypeStrAppend(&ts, " ");
      if (tk.val)
        TypeStrAppend(&ts, tk.val);
      need_space = 1;
    }
    TokFree(&tk);
  }

  Node *n = NodeNew(NCHOREO, line);
  n->choreodecl.name = cname;
  n->choreodecl.choreo_src = ts.buf; /* ownership transferred */
  return n;
}

Node *ParseImpl(Parser *p) {
  int line = p->cur.line;
  Token implkw = Consume(p);
  TokFree(&implkw);
  Token target = Expect(p, TIDENT);
  char *target_type = strdup(target.val);
  TokFree(&target);
  Token lb = Expect(p, TLBRACE);
  TokFree(&lb);

  int cap = 4, count = 0;
  Node **stmts = malloc(cap * sizeof(Node *));

  while (!Check(p, TRBRACE) && !Check(p, TEOF)) {
    if (Check(p, TFN)) {
      Token fnkw = Consume(p);
      TokFree(&fnkw);
      Token mname;
      if (Check(p, TIDENT) || Check(p, TNEW) ||
          (p->cur.val && !Check(p, TLPAREN) && !Check(p, TRBRACE) &&
           !Check(p, TEOF))) {
        mname = Consume(p);
      } else {
        mname = Expect(p, TIDENT);
      }
      size_t len = strlen(target_type) + 1 + strlen(mname.val) + 1;
      char *fullname = malloc(len);
      snprintf(fullname, len, "%s.%s", target_type, mname.val);
      TokFree(&mname);
      Node *fndecl = ParseFnBody(p, p->cur.line, fullname);
      if (count == cap) {
        cap *= 2;
        stmts = realloc(stmts, cap * sizeof(Node *));
      }
      stmts[count++] = fndecl;
    } else {
      Token unk = Consume(p);
      TokFree(&unk);
    }
  }
  Token rb = Expect(p, TRBRACE);
  TokFree(&rb);
  free(target_type);

  Node *block = NodeNew(NBLOCK, line);
  block->block.stmts = stmts;
  block->block.count = count;
  return block;
}

Node *ParseNursery(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  char *nursery_name = NULL;
  int has_paren = 0;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    has_paren = 1;
  }
  if (Check(p, TIDENT)) {
    Token nt = Consume(p);
    nursery_name = strdup(nt.val);
    TokFree(&nt);
  } else {
    nursery_name = strdup("n");
  }
  if (has_paren && Check(p, TRPAREN)) {
    Token rp = Consume(p);
    TokFree(&rp);
  }
  Node *body = ParseBlock(p);
  Node *n = NodeNew(NNURSERY, line);
  n->nursery.name = nursery_name;
  n->nursery.body = body;
  return n;
}

Node *ParseRegion(Parser *p) {
  int line = p->cur.line;
  Token kw = Consume(p);
  TokFree(&kw);
  char *region_name = NULL;
  int has_paren = 0;
  if (Check(p, TLPAREN)) {
    Token lp = Consume(p);
    TokFree(&lp);
    has_paren = 1;
  }
  if (Check(p, TIDENT)) {
    Token rt = Consume(p);
    region_name = strdup(rt.val);
    TokFree(&rt);
  } else {
    region_name = strdup("region");
  }
  if (has_paren && Check(p, TRPAREN)) {
    Token rp = Consume(p);
    TokFree(&rp);
  }
  Node *body = ParseBlock(p);
  Node *n = NodeNew(NREGION, line);
  n->region.name = region_name;
  n->region.body = body;
  return n;
}
