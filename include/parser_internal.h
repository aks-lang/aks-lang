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
  ts->buf[0] = '\0';
  ts->len = 0;
  ts->cap = 16;
}

static inline void TypeStrAppend(TypeStr *ts, const char *s) {
  size_t slen = strlen(s);
  if (ts->len + slen + 1 > ts->cap) {
    while (ts->len + slen + 1 > ts->cap)
      ts->cap *= 2;
    ts->buf = (char *)realloc(ts->buf, ts->cap);
  }
  memcpy(ts->buf + ts->len, s, slen + 1);
  ts->len += slen;
}

static inline void TypeStrFree(TypeStr *ts) { free(ts->buf); }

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
