// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef COMPILER_INTERNAL_H
#define COMPILER_INTERNAL_H

#include "compiler.h"
#include "aksmir.h"
#include "ast.h"
#include "value.h"
#include "opcode.h"
#include "parser.h"
#include "vm.h"
#include "pkg.h"
#include "bind.h"
#include "diagnostic.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

static inline void CompSafeCopy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static inline void CompSafeCat(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0 || !src) return;
    size_t cur = strnlen(dst, cap);
    if (cur + 1 >= cap) return;
    size_t n = strlen(src);
    size_t avail = cap - cur - 1;
    if (n > avail) n = avail;
    memcpy(dst + cur, src, n);
    dst[cur + n] = '\0';
}

static inline int CompClampPos(int pos, int wrote, size_t cap) {
    if (cap == 0) return 0;
    int limit = (int)(cap - 1);
    if (wrote < 0) return pos;
    if (pos + wrote >= limit) return limit;
    return pos + wrote;
}

static inline void CompBuildFnSig(char *dst, size_t cap, char **ptypes, int pc, const char *ret) {
    CompSafeCopy(dst, cap, "fn(");
    for (int p = 0; p < pc; p++) {
        CompSafeCat(dst, cap, (ptypes && ptypes[p]) ? ptypes[p] : "any");
        if (p + 1 < pc) CompSafeCat(dst, cap, ",");
    }
    CompSafeCat(dst, cap, ")->");
    CompSafeCat(dst, cap, ret ? ret : "any");
}

static inline int CompStructAddMethod(CompilerStruct *s, const char *methodname, const char *sig) {
    if (!s || !methodname || !sig) return 0;
    for (int j = 0; j < s->fc; j++) {
        if (s->fnames[j] && strcmp(s->fnames[j], methodname) == 0) return 1;
    }
    char **nfnames = (char **)realloc(s->fnames, (size_t)(s->fc + 1) * sizeof(char *));
    if (!nfnames) return 0;
    s->fnames = nfnames;
    char **nftypes = (char **)realloc(s->ftypes, (size_t)(s->fc + 1) * sizeof(char *));
    if (!nftypes) return 0;
    s->ftypes = nftypes;
    char *mn = strdup(methodname);
    char *sg = strdup(sig);
    if (!mn || !sg) {
        free(mn);
        free(sg);
        return 0;
    }
    s->fnames[s->fc] = mn;
    s->ftypes[s->fc] = sg;
    s->fc++;
    return 1;
}

#define COMP_ENSURE_CAP(arr, count, cap, elem_type) do { \
    if ((count) >= (cap)) { \
        int _old_cap = (cap); \
        int _new_cap = (_old_cap > 0) ? (_old_cap * 2) : 64; \
        elem_type *_tmp = (elem_type *)realloc((arr), (size_t)_new_cap * sizeof(elem_type)); \
        if (_tmp) { \
            memset(_tmp + _old_cap, 0, (size_t)(_new_cap - _old_cap) * sizeof(elem_type)); \
            (arr) = _tmp; \
            (cap) = _new_cap; \
        } \
    } \
} while (0)

#define COMP_ENSURE_CAP_OR(arr, count, cap, elem_type, on_oom) do { \
    if ((count) >= (cap)) { \
        int _old_cap = (cap); \
        int _new_cap = (_old_cap > 0) ? (_old_cap * 2) : 64; \
        elem_type *_tmp = (elem_type *)realloc((arr), (size_t)_new_cap * sizeof(elem_type)); \
        if (!_tmp) { on_oom; } \
        memset(_tmp + _old_cap, 0, (size_t)(_new_cap - _old_cap) * sizeof(elem_type)); \
        (arr) = _tmp; \
        (cap) = _new_cap; \
    } \
} while (0)

/* Core compiler helpers (src/compiler.c) */
void CompError(Compiler *c, int line, const char *msg);
void CompWarning(Compiler *c, int line, const char *msg);
int  CompAddLocal(Compiler *c, const char *name, int isconst);
int  CompResolveLocal(Compiler *c, const char *name);
int  CompResolveGlobal(Compiler *c, const char *name, int line);
FnProto *CompNewFn(Compiler *c, const char *name);
void CompEmitExpr(Compiler *c, Node *n);
void CompEmitNode(Compiler *c, Node *n);
void CompEmitNodeInternal(Compiler *c, Node *n);
void CompEmitMatchNodeEx(Compiler *c, Node *n, int as_expr);
void CompSubstituteVarWithConst(Node *node, const char *varname, Node *valnode);
void CompPreregisterFns(Compiler *c, Node *n);
void CompPreregisterTypes(Compiler *c, Node *n);
void CompCopyProtoMeta(FnProto *dst, const FnProto *src);
void CompSetFnAst(FnProto *fn, Node *n);
void CompAppendNs(char *dst, size_t cap, const char *sub);

/* Module loader & incremental cache (src/module_loader.c) */
char *CompReadFile(const char *path);
int   CompIsCHeaderPath(const char *path);
char *CompLoadImportSource(const Node *import_node, const char *finalpath);
char *CompResolveImportSource(Compiler *c, const Node *import_node, char *out_finalpath, size_t out_sz);
void  CompRegisterSymbol(Compiler *c, const char *name, int visibility, const char *source_file, const char *ns);
void  CompCheckSymbolVisibility(Compiler *c, const char *name, int line);
char *CompMangleName(Compiler *c, const char *name);
void  CompRegisterUseAlias(Compiler *c, const char *alias, const char *target, int visibility, const char *source_file);
void  CompRegisterAliasHelper(Compiler *c, const char *alias, const char *target, int visibility, const char *source_file);
void  CompPreregisterAllUses(Compiler *c, Node *n);
void  CompRegisterUseNode(Compiler *c, Node *n);
const char *CompResolveAlias(Compiler *c, const char *name);
void  CompLoadLazyModule(Compiler *c, const char *filepath);
Module *CompilerFindModule(Compiler *c, const char *name);
Module *CompilerAddModule(Compiler *c, const char *name, const char *path, Node *ast);

/* Compile-time evaluation & specialization (src/ctfe.c) */
Node *CompValToNode(AKSValue val, int line);
void  CompRunCTFE(Compiler *c, Node *expr, int line);
void  CompASTSpecialize(Compiler *c, Node *program, Node *n);

/* Expression type inference & compatibility (src/inferexpr.c) */
SType *CompInferExprSType(Compiler *c, Node *expr);
const char *CompInferExprType(Compiler *c, Node *expr);
const char *CompCanonicalPrimitiveType(const char *t);
int  CompIsNonPrimitiveType(const char *type);
void CompMangleTypeName(const char *type, char *dest, size_t destsize);
int  CompIsRefType(Compiler *c, const char *typename);
const char *CompRefBaseType(Compiler *c, const char *typename, char *buf, size_t bufsize);
int  CompParseRefParts(const char *typename, char *basetype, char *varname, char *condstr);
void CompEmitRefCheck(Compiler *c, const char *typename, int line, Node *valnode);
const char *CompResolveType(Compiler *c, const char *typename);
int  CompTypeNameMatches(const char *t1, const char *t2);
int  CompTypesCompatible(Compiler *c, const char *expected, const char *actual);
int  CompTypesCompatibleSType(Compiler *c, SType *expected, SType *actual);
void CompAppendUnionDetails(char *buf, size_t bufsize, const char *expected);
void CompChkRefConst(Compiler *c, const char *typename, int line, Node *valnode);
void CompGetNodeStr(Node *n, char *buf, size_t bufsize);
const char *CompGetPayLoadType(Compiler *c, const char *type);
char *CompReplAceTypeParam(const char *src, const char *param, const char *arg);
int  CompMatchClosingDelim(const char *s, size_t open_pos, char open_ch, char close_ch);
int  CompExtractTypeParamBinding(const char *pattern, const char *concrete, const char *param, char *out, size_t out_cap);
SType *TyperAllocSType(Compiler *c, STypeKind kind);
unsigned int TyperHashSType(STypeKind kind, const char *name);
int  StypePredNodeEq(const Node *a, const char *va, const Node *b, const char *vb);
int  ChunkEmitJump(Chunk *ch, uint8_t op, int line);
void ChunkPatchJump(Chunk *ch, int offset);

/* Borrow checker (src/borrowcheck.c) */
int  CompIsCopyTypeName(const char *typename);
void CompCheckBorrows(Compiler *c, Node *n, Node *root);
void CompResetBorrowState(Compiler *c);
void CompFreeOwnershipState(Compiler *c);

/* Bytecode optimizer (src/bytecode_opt.c) */
void CompOptBytecode(Chunk *ch);


/* Shared compiler module helpers */
char *CompSubstTypeParams(const char *src, char **tparams, int tpc, char **targs, int tc);
void SubstituteTypes(char **typeptr, char **tparams, int tpc, char **targs, int tc);
void CompileContractCheck(Compiler *c, Node *cond, const char *err_msg, int line);
void VerifyFnContracts(Compiler *c, Node *n);
void ChkEffects(Compiler *c, Node *n, const char *eff);
void DesugArgEn(Compiler *c, Node *n);
void EmitDestructureStore(Compiler *c, Node *target, int line);
int ResolveDropFn(Compiler *c, const char *typename);
void ChkStaticRecUrsion(Compiler *c, Node *node, const char *fnname, int incond);
void TypeSubstitute(Node *n, char **tparams, char **targs, int tc);
void EmitStructTraitMetadata(Compiler *c, int tmpslot, CompilerStruct *s, int line);
typedef struct {
    int *jumps;
    int count;
    int cap;
    int failed;
} CompJumpVec;
int CompJumpVecPush(CompJumpVec *v, int offset);
void CompJumpVecPatchAll(Chunk *ch, CompJumpVec *v);
void CompJumpVecFree(CompJumpVec *v);
void CompEmitScopeDrops(Compiler *c, int min_depth, int max_depth, int skip_slot, int mark_moved, int line);
void CompEmitBlockCleanup(Compiler *c, int depth, int line);
int CompAddConstGlobal(Compiler *c, const char *name, Node *init);
void EmitPatternCheck(Compiler *c, Node *pat, int valslot, CompJumpVec *failjumps);
void EmitStructMetadata(Compiler *c, Node *n);
int MatchPatternMatchesVariant(Node *pat, const char *variant);

/* AOT MIR & runtime helper emission (src/aot_mir.c) */
int AotGetInstrLen(uint8_t op, uint8_t *ip);
int AotGetStackEffect(uint8_t op, uint8_t *ip);
const char *AotCTypeFromMIR(MIRTypeKind k);
void AotEmitStdlibHelpers(FILE *f);
void AotEmitStdlibArenaAndTasks(FILE *f);
void AotEmitStdlibTailAndCall(FILE *f);
void AotEmitStdlibTailAndCallEx(FILE *f, int split_mode);
void AotEmitStdlibBenchmarks(FILE *f);
void AotEmitSecretRuntime(FILE *f);
void AotEmitSecretRuntimeEx(FILE *f, int split_mode);
void AotEmitRuntimeHeader(FILE *f, int has_threads, int has_channels);
const MIRFunc *AotFindMIRFunc(const MIRModule *mir, const char *name);
int AotFindFnIndex(Compiler *c, const char *name);
int AotCanLowerFuncScalarMIR(const FnProto *fn, const MIRFunc *mfn);
void AotEmitMIRFuncPair(FILE *f, Compiler *c, const FnProto *fn, const MIRFunc *mfn);
void AotEmitCastHelpers(FILE *f);
void AotEmitExtraRuntimeHelpers(FILE *f);
void AotEmitExtraRuntimeHelpersEx(FILE *f, int split_mode);
void AotEmitDeferDispatcher(FILE *f, FnProto *fn);
void AotEmitDeferDispatcherRange(FILE *f, FnProto *fn, int start_ip, int end_ip, const char *cleanup_label);
void AotEmitEntryPoint(FILE *f, Compiler *c, const char *outputpath);
void AotEmitStrPoolAndEntry(FILE *f, Compiler *c, const char *outputpath);
void AotEmitCoreValueDefs(FILE *f);
void AotEmitFnBody(FILE *f, FnProto *fn, int start_ip, int end_ip, const char *c_name, int is_static, int split_fn0_mode);
int CompAotSplit(Compiler *c, const char *rt_c_path, const char *user_c_path, int emit_rt, const char *outputpath);
int AotCacheCompileBinary(Compiler *c, const char *sourcepath, const char *outputpath,
                          const char *optflag, const char *dbgflag, const char *sanflag,
                          const char *ltoflags, const char *targetflags, const char *vcvars);

#endif
