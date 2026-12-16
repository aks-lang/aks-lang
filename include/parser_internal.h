// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef PARSER_INTERNAL_H
#define PARSER_INTERNAL_H

#include "ast.h"
#include "diagnostic.h"
#include "lexer.h"
#include "parser.h"
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern char g_current_file[512];

#define PARSER_MAX_RECURSION_DEPTH 512

typedef struct {
  int line;
  int col;
  char type;
} DelimSpan;

typedef struct {
  Lexer lex;
  Token cur, peek;
  int err;
  int suppresserrors;
  int recursion_depth;
  int error_count;
  DelimSpan delim_stack[512];
  int delim_depth;
  int next_forin_id;
  int next_anon_handler_id;
  int next_lambda_id;
  int next_anon_id;
  int next_listcomp_id;
} Parser;

typedef struct {
  char *buf;
  size_t len;
  size_t cap;
} TypeStr;

static inline int Check(Parser *p, TType t) { return p->cur.type == t; }
static inline int Check2(Parser *p, TType t) { return p->peek.type == t; }

Token Consume(Parser *p);
Token Expect(Parser *p, TType t);

static inline int Match(Parser *p, TType t) {
  if (!Check(p, t))
    return 0;
  Token old = Consume(p);
  TokFree(&old);
  return 1;
}

static inline void TypeStrInit(TypeStr *ts) {
  ts->buf = (char *)malloc(16);
  if (ts->buf) {
    ts->buf[0] = '\0';
    ts->cap = 16;
  } else {
    ts->cap = 0;
  }
  ts->len = 0;
}

static inline void TypeStrAppend(TypeStr *ts, const char *s) {
  if (!ts || !s || !ts->buf) return;
  size_t slen = strlen(s);
  if (ts->len + slen + 1 > ts->cap) {
    size_t ncap = ts->cap ? ts->cap : 16;
    while (ts->len + slen + 1 > ncap)
      ncap *= 2;
    char *nb = (char *)realloc(ts->buf, ncap);
    if (!nb) return;
    ts->buf = nb;
    ts->cap = ncap;
  }
  memcpy(ts->buf + ts->len, s, slen + 1);
  ts->len += slen;
}

static inline void TypeStrFree(TypeStr *ts) { free(ts->buf); }

static inline int ParserTokenIsIdentStart(const Token *t) {
  if (!t || !t->val || !t->val[0]) return 0;
  unsigned char c = (unsigned char)t->val[0];
  return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$');
}

static inline int ParserIsIdentLike(const Token *t) {
  if (!t) return 0;
  TType tt = t->type;
  if (tt == TIDENT) return 1;
  if (tt == TEOF || tt == TERROR || tt == TINTLIT || tt == TFLOATLIT ||
      tt == TSTRLIT || tt == TRAWSTRLIT || tt == TTRUE || tt == TFALSE ||
      tt == TNULL || tt == TLET || tt == TCONST || tt == TFN ||
      tt == TRETURN || tt == TIF || tt == TELSE || tt == TWHILE ||
      tt == TFOR || tt == TBREAK || tt == TCONTINUE || tt == TSTRUCT ||
      tt == TENUM || tt == TTRY || tt == TCATCH || tt == TTHROW ||
      tt == TNEW || tt == TIMPORT) {
    return 0;
  }
  return ParserTokenIsIdentStart(t);
}

static inline int ParserIsMemberIdentLike(const Token *t) {
  if (!t) return 0;
  TType tt = t->type;
  if (tt == TIDENT) return 1;
  if (tt == TEOF || tt == TERROR || tt == TINTLIT || tt == TFLOATLIT ||
      tt == TSTRLIT || tt == TRAWSTRLIT || tt == TTRUE || tt == TFALSE ||
      tt == TNULL) {
    return 0;
  }
  return ParserTokenIsIdentStart(t);
}

static inline int ParserCheckGT(const Parser *p) {
  return p->cur.type == TGT || p->cur.type == TSHR;
}

static inline Token ParserConsumeGT(Parser *p) {
  if (p->cur.type == TSHR) {
    Token second_gt;
    second_gt.type = TGT;
    second_gt.val = strdup(">");
    second_gt.line = p->cur.line;
    second_gt.col = p->cur.col + 1;
    second_gt.end_line = p->cur.end_line;
    second_gt.end_col = p->cur.end_col;
    (void)LexPushFront(&p->lex, p->peek);
    p->peek = second_gt;
    p->cur.type = TGT;
    free(p->cur.val);
    p->cur.val = strdup(">");
    p->cur.end_col = p->cur.col + 1;
    return Consume(p);
  }
  return Expect(p, TGT);
}

void ParseSynchronize(Parser *p);
char *ParseType(Parser *p);
Parser ParserSaveState(const Parser *p);
void ParserFreeSavedState(Parser *saved);
void ParserRestoreState(Parser *p, Parser *saved);
Node *ParseInterpolatedStr(const char *str, int line);
Node *ParseBlock(Parser *p);
Node *ParseVar(Parser *p, int isconst);
Node *ParseFn(Parser *p);
Node *ParseIf(Parser *p);
Node *ParseWhile(Parser *p);
Node *ParseFor(Parser *p);
Node *ParseStruct(Parser *p);
Node *ParseActor(Parser *p);
Node *ParseEffect(Parser *p);
Node *ParsePerform(Parser *p);
Node *ParseHandle(Parser *p);
Node *ParseResume(Parser *p);
Node *ParseAtomic(Parser *p);
Node *ParsePattern(Parser *p);
Node *ParsePatternMatch(Parser *p);
Node *ParseSwitch(Parser *p);
Node *ParseEnum(Parser *p);
Node *ParseInterface(Parser *p);
Node *ParseDecoratedStmt(Parser *p);
Node *ParseTypeAlias(Parser *p, int isopaque);
Node *ParseSelect(Parser *p);
Node *ParseImpl(Parser *p);
Node *ParseNursery(Parser *p);
Node *ParseRegion(Parser *p);
Node *ParseStmt(Parser *p);
Node *ParserExpr(Parser *p);
Node *ParsePrimary(Parser *p);
void EmitUnclosedDelimiterDiagnostic(const Parser *p);
Node *ParseFnBody(Parser *p, int line, char *fname);
Node *ParseMatch(Parser *p);
Node *ParseChoreo(Parser *p);

#endif
