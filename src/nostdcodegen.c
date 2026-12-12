// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// Freestanding no_std bare-metal and firmware C code generator with full AST parity.
#include "nostdcodegen.h"
#include "compiler.h"
#include "aksmir.h"
#include "parser.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct VarTypeEntry {
    char name[64];
    char type[64];
} VarTypeEntry;

typedef struct EmbedAsset {
    char path[260];
    char symbol_name[64];
    size_t size;
    uint8_t *data;
} EmbedAsset;

typedef struct StructTypeEntry {
    char name[64];
    char fnames[32][64];
    char ftypes[32][64];
    int  fc;
} StructTypeEntry;

typedef struct FnSigEntry {
    char name[64];
    char ret_type[64];
} FnSigEntry;

typedef struct NoStdCtx {
    Compiler *comp;
    FILE     *out;
    int       had_error;
    int       indent;
    VarTypeEntry vars[512];
    int          var_count;
    Node        *defer_stack[64];
    int          defer_count;
    int          loop_defer_stack[32];
    int          loop_depth;
    EmbedAsset   embeds[128];
    int          embed_count;
    char         base_dir[512];
    StructTypeEntry structs[128];
    int          struct_count;
    FnSigEntry   fns[256];
    int          fn_count;
    char         current_ret_type[64];
} NoStdCtx;

static void WriteIndent(NoStdCtx *ctx) {
    for (int i = 0; i < ctx->indent; i++) {
        fputs("    ", ctx->out);
    }
}

/* Parse "[ElemType; N]" fixed-size array syntax. Returns 1 if fixed array, 0 otherwise. */
static int ParseFixedArrayType(const char *tname, char *elem_buf, size_t elem_cap, char *len_buf, size_t len_cap) {
    if (!tname) return 0;
    while (*tname == ' ') tname++;
    if (tname[0] != '[') return 0;
    const char *semi = strchr(tname + 1, ';');
    const char *rbrk = strrchr(tname + 1, ']');
    if (!semi || !rbrk || semi >= rbrk) return 0;

    size_t elen = (size_t)(semi - (tname + 1));
    while (elen > 0 && (tname[1] == ' ')) { tname++; elen--; }
    const char *estart = tname + 1;
    while (elen > 0 && estart[elen - 1] == ' ') elen--;
    if (elen >= elem_cap) elen = elem_cap - 1;
    memcpy(elem_buf, estart, elen);
    elem_buf[elen] = '\0';

    const char *lstart = semi + 1;
    while (*lstart == ' ') lstart++;
    size_t llen = (size_t)(rbrk - lstart);
    while (llen > 0 && lstart[llen - 1] == ' ') llen--;
    if (llen >= len_cap) llen = len_cap - 1;
    memcpy(len_buf, lstart, llen);
    len_buf[llen] = '\0';
    return len_buf[0] != '\0';
}

static const char *MapAksTypeToC(const char *tname, char *buf, size_t buflen) {
    if (!tname || !tname[0]) return "int64_t";
    while (*tname == ' ') tname++;

    // Primitives
    if (strcmp(tname, "u8") == 0) return "uint8_t";
    if (strcmp(tname, "u16") == 0) return "uint16_t";
    if (strcmp(tname, "u32") == 0) return "uint32_t";
    if (strcmp(tname, "u64") == 0) return "uint64_t";
    if (strcmp(tname, "usize") == 0) return "uintptr_t";
    if (strcmp(tname, "i8") == 0) return "int8_t";
    if (strcmp(tname, "i16") == 0) return "int16_t";
    if (strcmp(tname, "i32") == 0) return "int32_t";
    if (strcmp(tname, "i64") == 0 || strcmp(tname, "int") == 0) return "int64_t";
    if (strcmp(tname, "isize") == 0) return "intptr_t";
    if (strcmp(tname, "bool") == 0) return "int";
    if (strcmp(tname, "void") == 0) return "void";
    if (strcmp(tname, "float") == 0 || strcmp(tname, "f32") == 0) return "float";
    if (strcmp(tname, "double") == 0 || strcmp(tname, "f64") == 0) return "double";
    if (strcmp(tname, "str") == 0 || strcmp(tname, "string") == 0) return "const char*";

    // Slice / array syntax -> pointer when passed by type name: []T, [T], or [T; N]
    if (tname[0] == '[') {
        char elem_aks[128], len_aks[64], inner_c[128];
        if (ParseFixedArrayType(tname, elem_aks, sizeof(elem_aks), len_aks, sizeof(len_aks))) {
            const char *c_base = MapAksTypeToC(elem_aks, inner_c, sizeof(inner_c));
            snprintf(buf, buflen, "%s*", c_base);
            return buf;
        }
        const char *estart = (tname[1] == ']') ? (tname + 2) : (tname + 1);
        while (*estart == ' ') estart++;
        char tmp_elem[128];
        strncpy(tmp_elem, estart, sizeof(tmp_elem) - 1);
        tmp_elem[sizeof(tmp_elem) - 1] = '\0';
        size_t tl = strlen(tmp_elem);
        if (tl > 0 && tmp_elem[tl - 1] == ']') tmp_elem[tl - 1] = '\0';
        const char *c_base = MapAksTypeToC(tmp_elem, inner_c, sizeof(inner_c));
        snprintf(buf, buflen, "%s*", c_base);
        return buf;
    }

    // Pointers: *mut T, *const T, *T, &mut T, &T
    if (tname[0] == '*' || tname[0] == '&') {
        const char *inner = tname + 1;
        while (*inner == ' ') inner++;
        int is_const = 0;
        if (strncmp(inner, "const", 5) == 0 && (inner[5] == ' ' || inner[5] == '\0')) {
            is_const = 1;
            inner += 5;
            while (*inner == ' ') inner++;
        } else if (strncmp(inner, "mut", 3) == 0 && (inner[3] == ' ' || inner[3] == '\0')) {
            inner += 3;
            while (*inner == ' ') inner++;
        }
        char inner_c[128];
        const char *c_base = MapAksTypeToC(inner, inner_c, sizeof(inner_c));
        if (is_const) {
            snprintf(buf, buflen, "const %s*", c_base);
        } else {
            snprintf(buf, buflen, "%s*", c_base);
        }
        return buf;
    }

    return tname;
}

static void AddVarType(NoStdCtx *ctx, const char *name, const char *type) {
    if (!name || ctx->var_count >= 512) { if (ctx && ctx->var_count >= 512) ctx->had_error = 1; return; }
    for (int i = ctx->var_count - 1; i >= 0; i--) {
        if (strcmp(ctx->vars[i].name, name) == 0) {
            strncpy(ctx->vars[i].type, type ? type : "int64_t", 63);
            ctx->vars[i].type[63] = '\0';
            return;
        }
    }
    strncpy(ctx->vars[ctx->var_count].name, name, 63);
    ctx->vars[ctx->var_count].name[63] = '\0';
    strncpy(ctx->vars[ctx->var_count].type, type ? type : "int64_t", 63);
    ctx->vars[ctx->var_count].type[63] = '\0';
    ctx->var_count++;
}

static const char *GetVarType(NoStdCtx *ctx, const char *name) {
    if (!name) return NULL;
    for (int i = ctx->var_count - 1; i >= 0; i--) {
        if (strcmp(ctx->vars[i].name, name) == 0) {
            return ctx->vars[i].type;
        }
    }
    return NULL;
}

static const StructTypeEntry *FindStructEntry(NoStdCtx *ctx, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < ctx->struct_count; i++) {
        if (strcmp(ctx->structs[i].name, name) == 0) return &ctx->structs[i];
    }
    return NULL;
}

static int IsStructType(NoStdCtx *ctx, const char *name) {
    return FindStructEntry(ctx, name) != NULL;
}

static const char *GetFnRetType(NoStdCtx *ctx, const char *name) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < ctx->fn_count; i++) {
        if (strcmp(ctx->fns[i].name, name) == 0) return ctx->fns[i].ret_type;
    }
    return NULL;
}

static void StripPtrDerefType(const char *t, char *out, size_t outcap) {
    if (!t || !t[0]) { strncpy(out, "int64_t", outcap - 1); out[outcap - 1] = '\0'; return; }
    strncpy(out, t, outcap - 1);
    out[outcap - 1] = '\0';
    size_t len = strlen(out);
    while (len > 0 && out[len - 1] == ' ') out[--len] = '\0';
    if (len > 0 && out[len - 1] == '*') {
        out[--len] = '\0';
        while (len > 0 && out[len - 1] == ' ') out[--len] = '\0';
        /* Strip leading 'const ' if no pointer remains */
        if (strchr(out, '*') == NULL && strncmp(out, "const ", 6) == 0) {
            memmove(out, out + 6, strlen(out + 6) + 1);
        }
    }
}

static void ExtractBaseStructName(const char *t, char *out, size_t outcap) {
    if (!t || !t[0]) { out[0] = '\0'; return; }
    while (*t == ' ') t++;
    if (strncmp(t, "const ", 6) == 0) t += 6;
    if (strncmp(t, "struct ", 7) == 0) t += 7;
    while (*t == ' ') t++;
    strncpy(out, t, outcap - 1);
    out[outcap - 1] = '\0';
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '*' || out[len - 1] == ' ')) out[--len] = '\0';
}

static const char *InferExprType(NoStdCtx *ctx, Node *expr, char *buf, size_t buflen) {
    if (!expr) return NULL;
    switch (expr->type) {
    case NINT:
        strncpy(buf, "int64_t", buflen - 1); buf[buflen - 1] = '\0';
        return buf;
    case NFLOAT:
        strncpy(buf, "double", buflen - 1); buf[buflen - 1] = '\0';
        return buf;
    case NBOOL:
        strncpy(buf, "int", buflen - 1); buf[buflen - 1] = '\0';
        return buf;
    case NSTR:
        strncpy(buf, "int64_t", buflen - 1); buf[buflen - 1] = '\0';
        return buf;
    case NSTRUCTINIT:
        if (expr->structinit.typename) {
            strncpy(buf, expr->structinit.typename, buflen - 1); buf[buflen - 1] = '\0';
            return buf;
        }
        return NULL;
    case NCALL:
        if (expr->call.callee && expr->call.callee->type == NIDENT && expr->call.callee->decl.name) {
            const char *fn = expr->call.callee->decl.name;
            if (strcmp(fn, "@embedFile") == 0 || strcmp(fn, "embed_file") == 0 || strcmp(fn, "EmbedFile") == 0) {
                strncpy(buf, "const uint8_t*", buflen - 1); buf[buflen - 1] = '\0';
                return buf;
            }
            if (strcmp(fn, "@embedFileSize") == 0 || strcmp(fn, "embed_file_size") == 0 || strcmp(fn, "EmbedFileSize") == 0) {
                strncpy(buf, "uint64_t", buflen - 1); buf[buflen - 1] = '\0';
                return buf;
            }
            const char *rt = GetFnRetType(ctx, fn);
            if (rt) {
                strncpy(buf, rt, buflen - 1); buf[buflen - 1] = '\0';
                return buf;
            }
        }
        return NULL;
    case NIDENT:
        if (expr->decl.name) {
            const char *vt = GetVarType(ctx, expr->decl.name);
            if (vt) { strncpy(buf, vt, buflen - 1); buf[buflen - 1] = '\0'; return buf; }
        }
        return NULL;
    case NCAST:
        if (expr->cast.targettype) {
            char tmp[128];
            const char *ct = MapAksTypeToC(expr->cast.targettype, tmp, sizeof(tmp));
            strncpy(buf, ct, buflen - 1); buf[buflen - 1] = '\0';
            return buf;
        }
        return NULL;
    case NREF:
    case NMUTREF: {
        char inner[128];
        const char *it = InferExprType(ctx, expr->refnode.expr, inner, sizeof(inner));
        snprintf(buf, buflen, "%s*", it ? it : "int64_t");
        return buf;
    }
    case NUNOP:
        if (expr->unop.op && strcmp(expr->unop.op, "!") == 0) {
            strncpy(buf, "int", buflen - 1); buf[buflen - 1] = '\0';
            return buf;
        }
        if (expr->unop.op && strcmp(expr->unop.op, "*") == 0) {
            char inner[128];
            const char *it = InferExprType(ctx, expr->unop.operand, inner, sizeof(inner));
            StripPtrDerefType(it, buf, buflen);
            return buf;
        }
        return InferExprType(ctx, expr->unop.operand, buf, buflen);
    case NINDEX: {
        char arrt[128];
        const char *at = InferExprType(ctx, expr->index.arr, arrt, sizeof(arrt));
        if (at && strchr(at, '*') != NULL) {
            StripPtrDerefType(at, buf, buflen);
            return buf;
        }
        return NULL;
    }
    case NMEMBER: {
        char objt[128], sname[64];
        const char *ot = InferExprType(ctx, expr->member.obj, objt, sizeof(objt));
        if (ot && expr->member.field) {
            ExtractBaseStructName(ot, sname, sizeof(sname));
            const StructTypeEntry *st = FindStructEntry(ctx, sname);
            if (st) {
                for (int i = 0; i < st->fc; i++) {
                    if (strcmp(st->fnames[i], expr->member.field) == 0) {
                        strncpy(buf, st->ftypes[i], buflen - 1); buf[buflen - 1] = '\0';
                        return buf;
                    }
                }
            }
        }
        return NULL;
    }
    case NARRLIT: {
        char etype[128];
        const char *et = (expr->arrlit.count > 0) ? InferExprType(ctx, expr->arrlit.elems[0], etype, sizeof(etype)) : "int64_t";
        snprintf(buf, buflen, "%s*", et ? et : "int64_t");
        return buf;
    }
    case NTERNARY:
        return InferExprType(ctx, expr->ternary.tval, buf, buflen);
    case NBINOP:
        if (expr->binop.op && (!strcmp(expr->binop.op, "==") || !strcmp(expr->binop.op, "!=") ||
            !strcmp(expr->binop.op, "<") || !strcmp(expr->binop.op, ">") ||
            !strcmp(expr->binop.op, "<=") || !strcmp(expr->binop.op, ">=") ||
            !strcmp(expr->binop.op, "&&") || !strcmp(expr->binop.op, "||"))) {
            strncpy(buf, "int", buflen - 1); buf[buflen - 1] = '\0';
            return buf;
        }
        return InferExprType(ctx, expr->binop.left, buf, buflen);
    default: {
        const char *akst = CompInferExprType(NULL, expr);
        if (akst && strcmp(akst, "any") != 0 && strcmp(akst, "unknown") != 0) {
            char tmp[128];
            const char *ct = MapAksTypeToC(akst, tmp, sizeof(tmp));
            strncpy(buf, ct, buflen - 1);
            buf[buflen - 1] = '\0';
            return buf;
        }
        return NULL;
    }
    }
}

static int StmtEndsWithReturn(Node *stmt) {
    if (!stmt) return 0;
    if (stmt->type == NRETURN) return 1;
    if (stmt->type == NBLOCK || stmt->type == NPROGRAM) {
        if (stmt->block.count > 0) {
            return StmtEndsWithReturn(stmt->block.stmts[stmt->block.count - 1]);
        }
    }
    return 0;
}

static int IsPointerExpr(NoStdCtx *ctx, Node *expr) {
    if (!expr) return 0;
    if (expr->type == NREF || expr->type == NMUTREF) return 1;
    char tbuf[128];
    const char *t = InferExprType(ctx, expr, tbuf, sizeof(tbuf));
    if (t && strchr(t, '*') != NULL) return 1;
    return 0;
}

static int RegisterEmbedAsset(NoStdCtx *ctx, const char *path) {
    if (!path || !path[0]) return -1;
    for (int i = 0; i < ctx->embed_count; i++) {
        if (strcmp(ctx->embeds[i].path, path) == 0) return i;
    }
    if (ctx->embed_count >= 128) return -1;
    int idx = ctx->embed_count++;
    strncpy(ctx->embeds[idx].path, path, 259);
    ctx->embeds[idx].path[259] = '\0';
    snprintf(ctx->embeds[idx].symbol_name, 63, "s_embed_asset_%d", idx);

    char fullpath[1024];
    if (ctx->base_dir[0] && path[0] != '/' && path[0] != '\\' && (strlen(path) < 2 || path[1] != ':')) {
        snprintf(fullpath, sizeof(fullpath), "%s/%s", ctx->base_dir, path);
    } else {
        strncpy(fullpath, path, sizeof(fullpath) - 1);
        fullpath[sizeof(fullpath) - 1] = '\0';
    }
    FILE *f = fopen(fullpath, "rb");
    if (!f) {
        f = fopen(path, "rb");
    }
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            ctx->embeds[idx].data = (uint8_t*)malloc((size_t)sz);
            if (ctx->embeds[idx].data) {
                ctx->embeds[idx].size = fread(ctx->embeds[idx].data, 1, (size_t)sz, f);
            } else {
                ctx->embeds[idx].size = 0;
            }
        }
        fclose(f);
    } else {
        fprintf(stderr, "nostdcodegen error: could not open embedded asset '%s'\n", path);
        ctx->had_error = 1;
        ctx->embeds[idx].size = 0;
        ctx->embeds[idx].data = NULL;
    }
    return idx;
}

static void PreScanEmbeds(NoStdCtx *ctx, Node *node) {
    if (!node) return;
    switch (node->type) {
    case NCALL: {
        const char *fnname = (node->call.callee && node->call.callee->type == NIDENT) ? node->call.callee->decl.name : "";
        if ((strcmp(fnname, "@embedFile") == 0 || strcmp(fnname, "embed_file") == 0 || strcmp(fnname, "EmbedFile") == 0 ||
             strcmp(fnname, "@embedFileSize") == 0 || strcmp(fnname, "embed_file_size") == 0 || strcmp(fnname, "EmbedFileSize") == 0) &&
            node->call.argc >= 1 && node->call.args[0] && node->call.args[0]->type == NSTR) {
            RegisterEmbedAsset(ctx, node->call.args[0]->sval);
        }
        for (int i = 0; i < node->call.argc; i++) PreScanEmbeds(ctx, node->call.args[i]);
        break;
    }
    case NBINOP:
        PreScanEmbeds(ctx, node->binop.left);
        PreScanEmbeds(ctx, node->binop.right);
        break;
    case NUNOP:
        PreScanEmbeds(ctx, node->unop.operand);
        break;
    case NREF:
    case NMUTREF:
        PreScanEmbeds(ctx, node->refnode.expr);
        break;
    case NVARDECL:
    case NCONSTDECL:
        PreScanEmbeds(ctx, node->decl.init);
        break;
    case NASSIGN:
        PreScanEmbeds(ctx, node->assign.target);
        PreScanEmbeds(ctx, node->assign.value);
        break;
    case NEXPRSTMT:
    case NRETURN:
    case NDEFER:
    case NERRDEFER:
    case NUNSAFE:
    case NMODULE:
        PreScanEmbeds(ctx, node->single.expr);
        break;
    case NIF:
        PreScanEmbeds(ctx, node->ifn.cond);
        PreScanEmbeds(ctx, node->ifn.then);
        PreScanEmbeds(ctx, node->ifn.els);
        break;
    case NTERNARY:
        PreScanEmbeds(ctx, node->ternary.cond);
        PreScanEmbeds(ctx, node->ternary.tval);
        PreScanEmbeds(ctx, node->ternary.fval);
        break;
    case NWHILE:
        PreScanEmbeds(ctx, node->whilen.cond);
        PreScanEmbeds(ctx, node->whilen.body);
        break;
    case NFOR:
        PreScanEmbeds(ctx, node->forn.init);
        PreScanEmbeds(ctx, node->forn.cond);
        PreScanEmbeds(ctx, node->forn.post);
        PreScanEmbeds(ctx, node->forn.body);
        break;
    case NARRLIT:
        for (int i = 0; i < node->arrlit.count; i++) PreScanEmbeds(ctx, node->arrlit.elems[i]);
        break;
    case NBLOCK:
    case NPROGRAM:
        for (int i = 0; i < node->block.count; i++) PreScanEmbeds(ctx, node->block.stmts[i]);
        break;
    case NFNDECL:
        PreScanEmbeds(ctx, node->fn.body);
        break;
    case NCAST:
        PreScanEmbeds(ctx, node->cast.expr);
        break;
    case NINDEX:
        PreScanEmbeds(ctx, node->index.arr);
        PreScanEmbeds(ctx, node->index.idx);
        break;
    case NMEMBER:
        PreScanEmbeds(ctx, node->member.obj);
        break;
    case NSTRUCTINIT:
        PreScanEmbeds(ctx, node->structinit.spread);
        for (int i = 0; i < node->structinit.fc; i++) PreScanEmbeds(ctx, node->structinit.fvals[i]);
        break;
    case NMATCH:
        PreScanEmbeds(ctx, node->match.expr);
        for (int i = 0; i < node->match.count; i++) {
            PreScanEmbeds(ctx, node->match.patterns ? node->match.patterns[i] : NULL);
            PreScanEmbeds(ctx, node->match.guards ? node->match.guards[i] : NULL);
            PreScanEmbeds(ctx, node->match.bodies ? node->match.bodies[i] : NULL);
        }
        break;
    case NTUPLE:
        for (int i = 0; i < node->tuple.count; i++) PreScanEmbeds(ctx, node->tuple.elems[i]);
        break;
    case NMAPLIT:
        for (int i = 0; i < node->maplit.count; i++) PreScanEmbeds(ctx, node->maplit.vals[i]);
        break;
    case NFORIN:
        PreScanEmbeds(ctx, node->forin.iter);
        PreScanEmbeds(ctx, node->forin.body);
        break;
    case NTRYCATCH:
        PreScanEmbeds(ctx, node->trycatch.tryblock);
        PreScanEmbeds(ctx, node->trycatch.catchblock);
        PreScanEmbeds(ctx, node->trycatch.finallyblock);
        break;
    case NREGION:
        PreScanEmbeds(ctx, node->region.body);
        break;
    case NNURSERY:
        PreScanEmbeds(ctx, node->nursery.body);
        break;
    case NATOMIC:
        PreScanEmbeds(ctx, node->atomicn.body);
        break;
    default:
        break;
    }
}

static void EmitNoStdExpr(NoStdCtx *ctx, Node *node);
static void EmitNoStdStmt(NoStdCtx *ctx, Node *node);

static void EmitNoStdExpr(NoStdCtx *ctx, Node *node) {
    if (!node) return;
    switch (node->type) {
    case NINT:
        fprintf(ctx->out, "%lldLL", (long long)node->ival);
        break;
    case NFLOAT:
        fprintf(ctx->out, "%g", node->fval);
        break;
    case NBOOL:
        fprintf(ctx->out, "%d", node->ival ? 1 : 0);
        break;
    case NNULL:
        fprintf(ctx->out, "0");
        break;
    case NIDENT:
        fprintf(ctx->out, "%s", node->decl.name ? node->decl.name : "v");
        break;
    case NSTR: {
        fprintf(ctx->out, "((int64_t)(uintptr_t)\"");
        if (node->sval) {
            for (const char *p = node->sval; *p; p++) {
                if (*p == '"') fputs("\\\"", ctx->out);
                else if (*p == '\\') fputs("\\\\", ctx->out);
                else if (*p == '\n') fputs("\\n", ctx->out);
                else if (*p == '\r') fputs("\\r", ctx->out);
                else if (*p == '\t') fputs("\\t", ctx->out);
                else fputc(*p, ctx->out);
            }
        }
        fprintf(ctx->out, "\")");
        break;
    }
    case NBINOP:
        fprintf(ctx->out, "(");
        EmitNoStdExpr(ctx, node->binop.left);
        fprintf(ctx->out, " %s ", node->binop.op ? node->binop.op : "+");
        EmitNoStdExpr(ctx, node->binop.right);
        fprintf(ctx->out, ")");
        break;
    case NUNOP: {
        const char *op = node->unop.op ? node->unop.op : "";
        fprintf(ctx->out, "(%s(", op);
        EmitNoStdExpr(ctx, node->unop.operand);
        fprintf(ctx->out, "))");
        break;
    }
    case NINC:
        fprintf(ctx->out, "((");
        EmitNoStdExpr(ctx, node->incdec.expr);
        fprintf(ctx->out, ")++)");
        break;
    case NDEC:
        fprintf(ctx->out, "((");
        EmitNoStdExpr(ctx, node->incdec.expr);
        fprintf(ctx->out, ")--)");
        break;
    case NTERNARY:
        fprintf(ctx->out, "((");
        EmitNoStdExpr(ctx, node->ternary.cond);
        fprintf(ctx->out, ") ? (");
        EmitNoStdExpr(ctx, node->ternary.tval);
        fprintf(ctx->out, ") : (");
        EmitNoStdExpr(ctx, node->ternary.fval);
        fprintf(ctx->out, "))");
        break;
    case NARRLIT: {
        char elem_buf[128];
        const char *etype = "int64_t";
        if (node->arrlit.count > 0) {
            const char *inferred = InferExprType(ctx, node->arrlit.elems[0], elem_buf, sizeof(elem_buf));
            if (inferred) etype = inferred;
        }
        fprintf(ctx->out, "((%s[]){", etype);
        for (int i = 0; i < node->arrlit.count; i++) {
            if (i > 0) fprintf(ctx->out, ", ");
            EmitNoStdExpr(ctx, node->arrlit.elems[i]);
        }
        if (node->arrlit.count == 0) fprintf(ctx->out, "0");
        fprintf(ctx->out, "})");
        break;
    }
    case NCAST: {
        char type_buf[128], src_buf[128];
        const char *ctype = MapAksTypeToC(node->cast.targettype, type_buf, sizeof(type_buf));
        const char *srct = InferExprType(ctx, node->cast.expr, src_buf, sizeof(src_buf));
        int dst_is_ptr = (strchr(ctype, '*') != NULL);
        int src_is_ptr = (srct && strchr(srct, '*') != NULL);
        if ((dst_is_ptr && !src_is_ptr) || (!dst_is_ptr && src_is_ptr && strcmp(ctype, "uintptr_t") != 0 && strcmp(ctype, "intptr_t") != 0)) {
            fprintf(ctx->out, "((%s)(uintptr_t)(", ctype);
        } else {
            fprintf(ctx->out, "((%s)(", ctype);
        }
        EmitNoStdExpr(ctx, node->cast.expr);
        fprintf(ctx->out, "))");
        break;
    }
    case NINDEX:
        fprintf(ctx->out, "(");
        EmitNoStdExpr(ctx, node->index.arr);
        fprintf(ctx->out, ")[");
        EmitNoStdExpr(ctx, node->index.idx);
        fprintf(ctx->out, "]");
        break;
    case NMEMBER:
        fprintf(ctx->out, "(");
        EmitNoStdExpr(ctx, node->member.obj);
        if (IsPointerExpr(ctx, node->member.obj)) {
            fprintf(ctx->out, ")->%s", node->member.field ? node->member.field : "f");
        } else {
            fprintf(ctx->out, ").%s", node->member.field ? node->member.field : "f");
        }
        break;
    case NSTRUCTINIT: {
        fprintf(ctx->out, "((struct %s){", node->structinit.typename ? node->structinit.typename : "");
        for (int i = 0; i < node->structinit.fc; i++) {
            if (i > 0) fprintf(ctx->out, ", ");
            fprintf(ctx->out, ".%s = ", node->structinit.fnames[i]);
            EmitNoStdExpr(ctx, node->structinit.fvals[i]);
        }
        fprintf(ctx->out, "})");
        break;
    }
    case NREF:
    case NMUTREF:
        fprintf(ctx->out, "(&(");
        EmitNoStdExpr(ctx, node->refnode.expr);
        fprintf(ctx->out, "))");
        break;
    case NCALL: {
        const char *fnname = (node->call.callee && node->call.callee->type == NIDENT) ? node->call.callee->decl.name : "";
        if ((strcmp(fnname, "@embedFile") == 0 || strcmp(fnname, "embed_file") == 0 || strcmp(fnname, "EmbedFile") == 0) && node->call.argc >= 1) {
            const char *fpath = (node->call.args[0] && node->call.args[0]->type == NSTR) ? node->call.args[0]->sval : "";
            int asset_idx = RegisterEmbedAsset(ctx, fpath);
            fprintf(ctx->out, "s_embed_asset_%d", asset_idx >= 0 ? asset_idx : 0);
        } else if ((strcmp(fnname, "@embedFileSize") == 0 || strcmp(fnname, "embed_file_size") == 0 || strcmp(fnname, "EmbedFileSize") == 0) && node->call.argc >= 1) {
            const char *fpath = (node->call.args[0] && node->call.args[0]->type == NSTR) ? node->call.args[0]->sval : "";
            int asset_idx = RegisterEmbedAsset(ctx, fpath);
            size_t sz = (asset_idx >= 0 && asset_idx < ctx->embed_count) ? ctx->embeds[asset_idx].size : 0;
            fprintf(ctx->out, "%lluULL", (unsigned long long)sz);
        } else if (strcmp(fnname, "MmioRead8") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "MMIO8(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ")");
        } else if (strcmp(fnname, "MmioWrite8") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "(MMIO8(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ") = (uint8_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "MmioRead16") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "MMIO16(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ")");
        } else if (strcmp(fnname, "MmioWrite16") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "(MMIO16(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ") = (uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "MmioRead32") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "MMIO32(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ")");
        } else if (strcmp(fnname, "MmioWrite32") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "(MMIO32(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ") = (uint32_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "MmioRead64") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "MMIO64(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ")");
        } else if (strcmp(fnname, "MmioWrite64") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "(MMIO64(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ") = (uint64_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "FreestandingMemSet") == 0 && node->call.argc >= 3) {
            fprintf(ctx->out, "nostd_memset((void*)(uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (int)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "), (size_t)(");
            EmitNoStdExpr(ctx, node->call.args[2]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "FreestandingMemCopy") == 0 && node->call.argc >= 3) {
            fprintf(ctx->out, "nostd_memcpy((void*)(uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (const void*)(uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "), (size_t)(");
            EmitNoStdExpr(ctx, node->call.args[2]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "FreestandingAlloc") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "((int64_t)(uintptr_t)nostd_alloc((size_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, ")))");
        } else if (strcmp(fnname, "FreestandingFree") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "nostd_free((void*)(uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "CpuNop") == 0) {
            fprintf(ctx->out, "cpu_nop()");
        } else if (strcmp(fnname, "CpuPause") == 0) {
            fprintf(ctx->out, "cpu_pause()");
        } else if (strcmp(fnname, "CpuHalt") == 0) {
            fprintf(ctx->out, "cpu_halt()");
        } else if (strcmp(fnname, "InPort8") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "in_port8((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "InPort16") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "in_port16((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "InPort32") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "in_port32((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "OutPort8") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "out_port8((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (uint8_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "OutPort16") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "out_port16((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "OutPort32") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "out_port32((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (uint32_t)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "CpuCli") == 0) {
            fprintf(ctx->out, "cpu_cli()");
        } else if (strcmp(fnname, "CpuSti") == 0) {
            fprintf(ctx->out, "cpu_sti()");
        } else if (strcmp(fnname, "CpuLidt") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "cpu_lidt((uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "CpuLgdt") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "cpu_lgdt((uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "CpuReadCr3") == 0) {
            fprintf(ctx->out, "cpu_read_cr3()");
        } else if (strcmp(fnname, "CpuWriteCr3") == 0 && node->call.argc >= 1) {
            fprintf(ctx->out, "cpu_write_cr3((uintptr_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "VgaPrintChar") == 0 && node->call.argc >= 4) {
            fprintf(ctx->out, "vga_print_char((char)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (int)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "), (int)(");
            EmitNoStdExpr(ctx, node->call.args[2]);
            fprintf(ctx->out, "), (uint8_t)(");
            EmitNoStdExpr(ctx, node->call.args[3]);
            fprintf(ctx->out, "))");
        } else if (strcmp(fnname, "SerialWrite") == 0 && node->call.argc >= 2) {
            fprintf(ctx->out, "serial_write((uint16_t)(");
            EmitNoStdExpr(ctx, node->call.args[0]);
            fprintf(ctx->out, "), (char)(");
            EmitNoStdExpr(ctx, node->call.args[1]);
            fprintf(ctx->out, "))");
        } else {
            fprintf(ctx->out, "%s(", fnname);
            for (int i = 0; i < node->call.argc; i++) {
                if (i > 0) fprintf(ctx->out, ", ");
                EmitNoStdExpr(ctx, node->call.args[i]);
            }
            fprintf(ctx->out, ")");
        }
        break;
    }
    case NASSIGN:
        EmitNoStdExpr(ctx, node->assign.target);
        fprintf(ctx->out, " = ");
        EmitNoStdExpr(ctx, node->assign.value);
        break;
    default:
        break;
    }
}

static void EmitNoStdDefersRange(NoStdCtx *ctx, int top_idx, int bottom_idx) {
    for (int di = top_idx; di >= bottom_idx; di--) {
        Node *d = ctx->defer_stack[di];
        if (!d) continue;
        if (d->type == NBLOCK || d->type == NPROGRAM) {
            WriteIndent(ctx);
            fprintf(ctx->out, "{\n");
            ctx->indent++;
            EmitNoStdStmt(ctx, d);
            ctx->indent--;
            WriteIndent(ctx);
            fprintf(ctx->out, "}\n");
        } else {
            EmitNoStdStmt(ctx, d);
        }
    }
}

static void EmitNoStdVarDeclCore(NoStdCtx *ctx, Node *node, int is_const) {
    char elem_aks[128], len_aks[64], type_buf[128], infer_buf[128];
    const char *vname = node->decl.name ? node->decl.name : "temp";
    const char *tname = node->decl.tname;

    if (tname && ParseFixedArrayType(tname, elem_aks, sizeof(elem_aks), len_aks, sizeof(len_aks))) {
        const char *ebase = MapAksTypeToC(elem_aks, type_buf, sizeof(type_buf));
        char ptr_type[128];
        snprintf(ptr_type, sizeof(ptr_type), "%s*", ebase);
        AddVarType(ctx, vname, ptr_type);
        fprintf(ctx->out, "%s%s %s[%s]", is_const ? "const " : "", ebase, vname, len_aks);
        if (node->decl.init && node->decl.init->type == NARRLIT) {
            fprintf(ctx->out, " = {");
            for (int i = 0; i < node->decl.init->arrlit.count; i++) {
                if (i > 0) fprintf(ctx->out, ", ");
                EmitNoStdExpr(ctx, node->decl.init->arrlit.elems[i]);
            }
            if (node->decl.init->arrlit.count == 0) fprintf(ctx->out, "0");
            fprintf(ctx->out, "}");
        } else if (node->decl.init) {
            fprintf(ctx->out, " = ");
            EmitNoStdExpr(ctx, node->decl.init);
        }
        return;
    }

    if ((!tname || !tname[0]) && node->decl.init && node->decl.init->type == NARRLIT) {
        const char *ebase = "int64_t";
        if (node->decl.init->arrlit.count > 0) {
            const char *inf = InferExprType(ctx, node->decl.init->arrlit.elems[0], infer_buf, sizeof(infer_buf));
            if (inf) ebase = inf;
        }
        char ptr_type[128];
        snprintf(ptr_type, sizeof(ptr_type), "%s*", ebase);
        AddVarType(ctx, vname, ptr_type);
        fprintf(ctx->out, "%s%s %s[] = {", is_const ? "const " : "", ebase, vname);
        for (int i = 0; i < node->decl.init->arrlit.count; i++) {
            if (i > 0) fprintf(ctx->out, ", ");
            EmitNoStdExpr(ctx, node->decl.init->arrlit.elems[i]);
        }
        if (node->decl.init->arrlit.count == 0) fprintf(ctx->out, "0");
        fprintf(ctx->out, "}");
        return;
    }

    if (!tname || !tname[0]) {
        tname = InferExprType(ctx, node->decl.init, infer_buf, sizeof(infer_buf));
    }
    const char *ctype = MapAksTypeToC(tname, type_buf, sizeof(type_buf));
    AddVarType(ctx, vname, ctype);
    if (is_const && strncmp(ctype, "const ", 6) != 0) {
        fprintf(ctx->out, "const %s %s", ctype, vname);
    } else {
        fprintf(ctx->out, "%s %s", ctype, vname);
    }
    if (node->decl.init) {
        fprintf(ctx->out, " = ");
        EmitNoStdExpr(ctx, node->decl.init);
    }
}

static void EmitNoStdStmt(NoStdCtx *ctx, Node *node) {
    if (!node) return;
    switch (node->type) {
    case NVARDECL:
    case NCONSTDECL:
        WriteIndent(ctx);
        EmitNoStdVarDeclCore(ctx, node, node->type == NCONSTDECL);
        fprintf(ctx->out, ";\n");
        if (node->decl.name && strncmp(node->decl.name, "mut_", 4) == 0) {
            WriteIndent(ctx);
            fprintf(ctx->out, "(void)%s;\n", node->decl.name);
        }
        break;
    case NASSIGN:
    case NINC:
    case NDEC:
        WriteIndent(ctx);
        EmitNoStdExpr(ctx, node);
        fprintf(ctx->out, ";\n");
        break;
    case NEXPRSTMT:
        if (node->single.expr) {
            WriteIndent(ctx);
            EmitNoStdExpr(ctx, node->single.expr);
            fprintf(ctx->out, ";\n");
        }
        break;
    case NASM:
        WriteIndent(ctx);
        if (node->asmstmt.code) {
            fprintf(ctx->out, "__asm__ __volatile__(\"");
            for (const char *p = node->asmstmt.code; *p; p++) {
                if (*p == '"') fputs("\\\"", ctx->out);
                else if (*p == '\\') fputs("\\\\", ctx->out);
                else if (*p == '\n') fputs("\\n\\t", ctx->out);
                else if (*p == '\r') continue;
                else fputc(*p, ctx->out);
            }
            fprintf(ctx->out, "\" : : : \"memory\");\n");
        }
        break;
    case NUNSAFE:
        if (node->single.expr) EmitNoStdStmt(ctx, node->single.expr);
        break;
    case NDEFER:
    case NERRDEFER:
        if (ctx->defer_count < 64 && node->single.expr) {
            ctx->defer_stack[ctx->defer_count++] = node->single.expr;
        }
        break;
    case NBREAK:
        if (ctx->loop_depth > 0 && ctx->defer_count > ctx->loop_defer_stack[ctx->loop_depth - 1]) {
            EmitNoStdDefersRange(ctx, ctx->defer_count - 1, ctx->loop_defer_stack[ctx->loop_depth - 1]);
        }
        WriteIndent(ctx);
        fprintf(ctx->out, "break;\n");
        break;
    case NCONTINUE:
        if (ctx->loop_depth > 0 && ctx->defer_count > ctx->loop_defer_stack[ctx->loop_depth - 1]) {
            EmitNoStdDefersRange(ctx, ctx->defer_count - 1, ctx->loop_defer_stack[ctx->loop_depth - 1]);
        }
        WriteIndent(ctx);
        fprintf(ctx->out, "continue;\n");
        break;
    case NRETURN:
        WriteIndent(ctx);
        if (ctx->defer_count > 0) {
            Node *val_node = node->single.expr ? node->single.expr : node->binop.left;
            const char *rt = ctx->current_ret_type[0] ? ctx->current_ret_type : "int64_t";
            fprintf(ctx->out, "{\n");
            ctx->indent++;
            if (val_node && strcmp(rt, "void") != 0) {
                WriteIndent(ctx);
                fprintf(ctx->out, "%s __ret_tmp = ", rt);
                EmitNoStdExpr(ctx, val_node);
                fprintf(ctx->out, ";\n");
                EmitNoStdDefersRange(ctx, ctx->defer_count - 1, 0);
                WriteIndent(ctx);
                fprintf(ctx->out, "return __ret_tmp;\n");
            } else {
                EmitNoStdDefersRange(ctx, ctx->defer_count - 1, 0);
                WriteIndent(ctx);
                if (strcmp(rt, "void") == 0) {
                    fprintf(ctx->out, "return;\n");
                } else if (IsStructType(ctx, rt)) {
                    fprintf(ctx->out, "return (%s){0};\n", rt);
                } else {
                    fprintf(ctx->out, "return 0;\n");
                }
            }
            ctx->indent--;
            WriteIndent(ctx);
            fprintf(ctx->out, "}\n");
        } else {
            fprintf(ctx->out, "return");
            if (node->single.expr) {
                fprintf(ctx->out, " ");
                EmitNoStdExpr(ctx, node->single.expr);
            } else if (node->binop.left) {
                fprintf(ctx->out, " ");
                EmitNoStdExpr(ctx, node->binop.left);
            }
            fprintf(ctx->out, ";\n");
        }
        break;
    case NIF:
        WriteIndent(ctx);
        fprintf(ctx->out, "if (");
        EmitNoStdExpr(ctx, node->ifn.cond);
        fprintf(ctx->out, ") {\n");
        ctx->indent++;
        EmitNoStdStmt(ctx, node->ifn.then);
        ctx->indent--;
        if (node->ifn.els) {
            WriteIndent(ctx);
            fprintf(ctx->out, "} else {\n");
            ctx->indent++;
            EmitNoStdStmt(ctx, node->ifn.els);
            ctx->indent--;
        }
        WriteIndent(ctx);
        fprintf(ctx->out, "}\n");
        break;
    case NMATCH: {
        /* switch/match: use C switch for integer literal patterns, else if-chain for others */
        int all_int = 1;
        int has_default = 0;
        int default_idx = -1;
        for (int i = 0; i < node->match.count; i++) {
            Node *pat = node->match.patterns[i];
            if (!pat) { all_int = 0; break; }
            if (pat->type == NIDENT && pat->sval && strcmp(pat->sval, "_") == 0) {
                has_default = 1; default_idx = i;
                continue;
            }
            if (pat->type != NINT) {
                all_int = 0;
            }
        }
        if (all_int) {
            WriteIndent(ctx);
            fprintf(ctx->out, "switch ((int64_t)(");
            EmitNoStdExpr(ctx, node->match.expr);
            fprintf(ctx->out, ")) {\n");
            for (int i = 0; i < node->match.count; i++) {
                Node *pat = node->match.patterns[i];
                if (!pat) continue;
                if (pat->type == NIDENT && pat->sval && strcmp(pat->sval, "_") == 0) continue;
                WriteIndent(ctx);
                fprintf(ctx->out, "case ");
                EmitNoStdExpr(ctx, pat);
                fprintf(ctx->out, ": {\n");
                ctx->indent++;
                if (node->match.bodies && node->match.bodies[i])
                    EmitNoStdStmt(ctx, node->match.bodies[i]);
                WriteIndent(ctx);
                fprintf(ctx->out, "break;\n");
                ctx->indent--;
                WriteIndent(ctx);
                fprintf(ctx->out, "}\n");
            }
            if (has_default && default_idx >= 0) {
                WriteIndent(ctx);
                fprintf(ctx->out, "default: {\n");
                ctx->indent++;
                if (node->match.bodies && node->match.bodies[default_idx])
                    EmitNoStdStmt(ctx, node->match.bodies[default_idx]);
                WriteIndent(ctx);
                fprintf(ctx->out, "break;\n");
                ctx->indent--;
                WriteIndent(ctx);
                fprintf(ctx->out, "}\n");
            }
            WriteIndent(ctx);
            fprintf(ctx->out, "}\n");
        } else {
            /* Emit properly chained if / else-if / else */
            int first_branch = 1;
            int wild_idx = -1;
            for (int i = 0; i < node->match.count; i++) {
                Node *pat = node->match.patterns[i];
                if (!pat) continue;
                if (pat->type == NIDENT && pat->sval && strcmp(pat->sval, "_") == 0) {
                    if (wild_idx < 0) wild_idx = i;
                    continue;
                }
                WriteIndent(ctx);
                fprintf(ctx->out, "%s (", first_branch ? "if" : "else if");
                EmitNoStdExpr(ctx, node->match.expr);
                fprintf(ctx->out, " == ");
                EmitNoStdExpr(ctx, pat);
                fprintf(ctx->out, ") {\n");
                first_branch = 0;
                ctx->indent++;
                if (node->match.bodies && node->match.bodies[i])
                    EmitNoStdStmt(ctx, node->match.bodies[i]);
                ctx->indent--;
                WriteIndent(ctx);
                fprintf(ctx->out, "}\n");
            }
            if (wild_idx >= 0) {
                WriteIndent(ctx);
                fprintf(ctx->out, "%s{\n", first_branch ? "" : "else ");
                ctx->indent++;
                if (node->match.bodies && node->match.bodies[wild_idx])
                    EmitNoStdStmt(ctx, node->match.bodies[wild_idx]);
                ctx->indent--;
                WriteIndent(ctx);
                fprintf(ctx->out, "}\n");
            }
        }
        break;
    }
    case NWHILE:
        WriteIndent(ctx);
        fprintf(ctx->out, "while (");
        EmitNoStdExpr(ctx, node->whilen.cond);
        fprintf(ctx->out, ") {\n");
        ctx->indent++;
        if (ctx->loop_depth < 32) ctx->loop_defer_stack[ctx->loop_depth++] = ctx->defer_count;
        EmitNoStdStmt(ctx, node->whilen.body);
        if (ctx->loop_depth > 0) ctx->loop_depth--;
        ctx->indent--;
        WriteIndent(ctx);
        fprintf(ctx->out, "}\n");
        break;
    case NFOR:
        WriteIndent(ctx);
        fprintf(ctx->out, "for (");
        if (node->forn.init) {
            if (node->forn.init->type == NVARDECL || node->forn.init->type == NCONSTDECL) {
                EmitNoStdVarDeclCore(ctx, node->forn.init, node->forn.init->type == NCONSTDECL);
            } else {
                EmitNoStdExpr(ctx, node->forn.init);
            }
        }
        fprintf(ctx->out, "; ");
        if (node->forn.cond) EmitNoStdExpr(ctx, node->forn.cond);
        fprintf(ctx->out, "; ");
        if (node->forn.post) EmitNoStdExpr(ctx, node->forn.post);
        fprintf(ctx->out, ") {\n");
        ctx->indent++;
        if (ctx->loop_depth < 32) ctx->loop_defer_stack[ctx->loop_depth++] = ctx->defer_count;
        EmitNoStdStmt(ctx, node->forn.body);
        if (ctx->loop_depth > 0) ctx->loop_depth--;
        ctx->indent--;
        WriteIndent(ctx);
        fprintf(ctx->out, "}\n");
        break;
    case NBLOCK:
    case NPROGRAM: {
        int saved_defers = ctx->defer_count;
        int saved_vars = ctx->var_count;
        for (int i = 0; i < node->block.count; i++) {
            EmitNoStdStmt(ctx, node->block.stmts[i]);
        }
        if (ctx->defer_count > saved_defers) {
            EmitNoStdDefersRange(ctx, ctx->defer_count - 1, saved_defers);
        }
        ctx->defer_count = saved_defers;
        ctx->var_count = saved_vars;
        break;
    }
    case NFNDECL: {
        char ret_buf[128];
        const char *ret_type = MapAksTypeToC(node->fn.ret, ret_buf, sizeof(ret_buf));
        strncpy(ctx->current_ret_type, ret_type, sizeof(ctx->current_ret_type) - 1);
        ctx->current_ret_type[sizeof(ctx->current_ret_type) - 1] = '\0';
        if (node->fn.sec_flags & SEC_INTEL_CET) {
            fprintf(ctx->out, "\n#if defined(__GNUC__) || defined(__clang__)\n__attribute__((cf_check))\n#endif");
        }
        if (node->fn.sec_flags & SEC_ARM_PAC) {
            fprintf(ctx->out, "\n#if defined(__aarch64__)\n__attribute__((target(\"branch-protection=pac-ret\")))\n#endif");
        }
        if (node->fn.sec_flags & (SEC_STACK_PROTECT | SEC_ENCLAVE)) {
            fprintf(ctx->out, "\n#if defined(__GNUC__) || defined(__clang__)\n__attribute__((stack_protect))\n#endif");
        }
        if (node->fn.is_simd) {
            fprintf(ctx->out, "\n/* @simd auto-vectorized kernel */");
        }
        int fn_saved_vars = ctx->var_count;
        fprintf(ctx->out, "\n%s %s(", ret_type, node->fn.name ? node->fn.name : "unnamed");
        for (int i = 0; i < node->fn.pc; i++) {
            if (i > 0) fprintf(ctx->out, ", ");
            char param_buf[128];
            const char *ptype = "int64_t";
            if (node->fn.ptypes && node->fn.ptypes[i]) {
                ptype = MapAksTypeToC(node->fn.ptypes[i], param_buf, sizeof(param_buf));
            }
            AddVarType(ctx, node->fn.pnames[i], ptype);
            fprintf(ctx->out, "%s %s", ptype, node->fn.pnames[i]);
        }
        fprintf(ctx->out, ") {\n");
        ctx->indent++;
        ctx->defer_count = 0;
        ctx->loop_depth = 0;
        if (node->fn.body) EmitNoStdStmt(ctx, node->fn.body);
        ctx->var_count = fn_saved_vars;
        if (strcmp(ret_type, "void") != 0) {
            if (!StmtEndsWithReturn(node->fn.body)) {
                WriteIndent(ctx);
                if (IsStructType(ctx, ret_type)) {
                    fprintf(ctx->out, "return (%s){0};\n", ret_type);
                } else {
                    fprintf(ctx->out, "return 0;\n");
                }
            }
        }
        ctx->indent--;
        fprintf(ctx->out, "}\n");
        break;
    }
    case NSTRUCTDECL:
    case NENUMDECL:
        break;
    default:
        break;
    }
}

typedef struct AstCollector {
    Node **nodes;
    int    count;
    int    capacity;
    char   visited_files[128][512];
    int    visited_count;
    Node  *imported_asts[128];
    int    imported_count;
    int    had_error;
} AstCollector;

static void NormalizePath(char *p) {
    if (!p) return;
    for (char *q = p; *q; q++) {
        if (*q == '\\') *q = '/';
    }
    /* Collapse '.' and '..' segments in-place */
    char out[512];
    char *segs[64];
    int nseg = 0;
    int abs_leading = (p[0] == '/');
    char tmp[512];
    strncpy(tmp, p, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    char *cur = tmp;
    while (*cur) {
        while (*cur == '/') cur++;
        if (!*cur) break;
        char *next = cur;
        while (*next && *next != '/') next++;
        if (*next) *next++ = '\0';
        if (strcmp(cur, ".") == 0) {
            /* skip */
        } else if (strcmp(cur, "..") == 0) {
            if (nseg > 0 && strcmp(segs[nseg - 1], "..") != 0 &&
                !(strlen(segs[nseg - 1]) == 2 && segs[nseg - 1][1] == ':')) {
                nseg--;
            } else if (!abs_leading) {
                segs[nseg++] = cur;
            }
        } else if (nseg < 64) {
            segs[nseg++] = cur;
        }
        cur = next;
    }
    size_t pos = 0;
    if (abs_leading && pos < sizeof(out) - 1) out[pos++] = '/';
    for (int i = 0; i < nseg; i++) {
        if (i > 0 && pos < sizeof(out) - 1) out[pos++] = '/';
        size_t sl = strlen(segs[i]);
        if (pos + sl >= sizeof(out)) sl = sizeof(out) - pos - 1;
        memcpy(out + pos, segs[i], sl);
        pos += sl;
    }
    out[pos] = '\0';
    if (pos == 0) strncpy(out, abs_leading ? "/" : ".", sizeof(out));
    strncpy(p, out, 511);
    p[511] = '\0';
}

static char *ReadFileContent(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char *buf = (char*)malloc(sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t nread = fread(buf, 1, (size_t)sz, f);
    buf[nread] = '\0';
    fclose(f);
    return buf;
}

static void CollectAst(AstCollector *col, Node *node, const char *cur_file_dir) {
    if (!node) return;
    if (node->type == NPROGRAM || node->type == NBLOCK) {
        for (int i = 0; i < node->block.count; i++) {
            Node *s = node->block.stmts[i];
            if (s && s->type == NIMPORT && s->single.var) {
                char resolved[512];
                if (cur_file_dir && cur_file_dir[0] && s->single.var[0] != '/' && s->single.var[0] != '\\' &&
                    (strlen(s->single.var) < 2 || s->single.var[1] != ':')) {
                    snprintf(resolved, sizeof(resolved), "%s/%s", cur_file_dir, s->single.var);
                } else {
                    strncpy(resolved, s->single.var, sizeof(resolved)-1);
                    resolved[sizeof(resolved)-1] = '\0';
                }
                NormalizePath(resolved);

                int already_visited = 0;
                for (int v = 0; v < col->visited_count; v++) {
                    if (strcmp(col->visited_files[v], resolved) == 0) {
                        already_visited = 1;
                        break;
                    }
                }
                if (!already_visited && col->visited_count < 128) {
                    snprintf(col->visited_files[col->visited_count], sizeof(col->visited_files[col->visited_count]), "%s", resolved);
                    col->visited_count++;
                    char *sub_src = ReadFileContent(resolved);
                    if (!sub_src) {
                        fprintf(stderr, "nostdcodegen error: could not open imported module '%s'\n", resolved);
                        col->had_error = 1;
                    } else {
                        char sub_dir[512] = "";
                        char *last_slash = strrchr(resolved, '/');
                        if (last_slash) {
                            size_t dlen = (size_t)(last_slash - resolved);
                            if (dlen < sizeof(sub_dir)) {
                                strncpy(sub_dir, resolved, dlen);
                                sub_dir[dlen] = '\0';
                            }
                        }
                        int parse_err = 0;
                        Node *sub_ast = Parse(sub_src, &parse_err);
                        free(sub_src);
                        if (!sub_ast || parse_err) {
                            fprintf(stderr, "nostdcodegen error: syntax error in imported module '%s'\n", resolved);
                            if (sub_ast) NodeFree(sub_ast);
                            col->had_error = 1;
                        } else {
                            CollectAst(col, sub_ast, sub_dir);
                            if (col->imported_count < 128) {
                                col->imported_asts[col->imported_count++] = sub_ast;
                            }
                        }
                    }
                }
            } else if (s && s->type == NMODULE && s->single.expr) {
                CollectAst(col, s->single.expr, cur_file_dir);
            } else if (s) {
                if (col->count >= col->capacity) {
                    int nc = col->capacity ? col->capacity * 2 : 64;
                    Node **na = (Node**)realloc(col->nodes, (size_t)nc * sizeof(Node*));
                    if (!na) return;
                    col->nodes = na;
                    col->capacity = nc;
                }
                col->nodes[col->count++] = s;
            }
        }
    } else {
        if (col->count >= col->capacity) {
            int nc = col->capacity ? col->capacity * 2 : 64;
            Node **na = (Node**)realloc(col->nodes, (size_t)nc * sizeof(Node*));
            if (!na) return;
            col->nodes = na;
            col->capacity = nc;
        }
        col->nodes[col->count++] = node;
    }
}

static int IsNoStdCompileTimeConst(Node *n) {
    if (!n) return 1;
    if (n->type == NINT || n->type == NFLOAT || n->type == NBOOL || n->type == NSTR || n->type == NNULL) return 1;
    if (n->type == NUNOP) return IsNoStdCompileTimeConst(n->unop.operand);
    if (n->type == NCAST) return IsNoStdCompileTimeConst(n->cast.expr);
    if (n->type == NCALL && n->call.callee && n->call.callee->type == NIDENT && n->call.callee->decl.name) {
        const char *fn = n->call.callee->decl.name;
        if (!strcmp(fn, "@embedFile") || !strcmp(fn, "embed_file") || !strcmp(fn, "EmbedFile") ||
            !strcmp(fn, "@embedFileSize") || !strcmp(fn, "embed_file_size") || !strcmp(fn, "EmbedFileSize")) {
            return 1;
        }
    }
    return 0;
}

static const MIRFunc *NostdFindMIRFunc(const MIRModule *mir, const char *name) {
    if (!mir || !name) return NULL;
    for (int i = 0; i < mir->func_count; i++) {
        if (mir->funcs[i].name && strcmp(mir->funcs[i].name, name) == 0) {
            return &mir->funcs[i];
        }
    }
    return NULL;
}

static const char *NostdCTyFromMIR(MIRTypeKind k) {
    switch (k) {
        case MIR_TY_VOID:   return "void";
        case MIR_TY_I1:     return "int";
        case MIR_TY_I32:    return "int32_t";
        case MIR_TY_F64:    return "double";
        case MIR_TY_STR:    return "const char*";
        case MIR_TY_PTR:
        case MIR_TY_ARRAY:
        case MIR_TY_STRUCT: return "uintptr_t";
        default:            return "int64_t";
    }
}

static int NostdIsSupportedMIRTy(MIRTypeKind k, int allow_void) {
    if (k == MIR_TY_VOID) return allow_void;
    return k == MIR_TY_I1 || k == MIR_TY_I32 || k == MIR_TY_I64 || k == MIR_TY_F64 ||
           k == MIR_TY_STR || k == MIR_TY_PTR || k == MIR_TY_ARRAY || k == MIR_TY_STRUCT;
}

static int NostdHasFnSig(const NoStdCtx *ctx, const char *name) {
    if (!ctx || !name) return 0;
    for (int i = 0; i < ctx->fn_count; i++) {
        if (strcmp(ctx->fns[i].name, name) == 0) return 1;
    }
    return 0;
}

static int NostdCanEmitMIRFunc(NoStdCtx *ctx, const MIRFunc *mfn, const Node *ast_fn) {
    if (!ctx || !mfn || !ast_fn || ast_fn->type != NFNDECL) return 0;
    if (ast_fn->fn.isvariadic || mfn->unsupported_nodes || mfn->block_count <= 0) return 0;
    if (!NostdIsSupportedMIRTy(mfn->ret_ty.kind, 1)) return 0;
    if (mfn->ret_ty.kind == MIR_TY_STRUCT) return 0; /* struct value returns keep C AST lowering */
    if (mfn->param_count != ast_fn->fn.pc) return 0;

    char ret_buf[128];
    const char *ast_ret = MapAksTypeToC(ast_fn->fn.ret, ret_buf, sizeof(ret_buf));
    const char *mir_ret = NostdCTyFromMIR(mfn->ret_ty.kind);
    if (strcmp(ast_ret, mir_ret) != 0) {
        int compat = ((strcmp(ast_ret, "uint8_t") == 0 && mfn->ret_ty.kind == MIR_TY_I1) ||
                      (strcmp(ast_ret, "void") == 0 && mfn->ret_ty.kind == MIR_TY_VOID) ||
                      (strchr(ast_ret, '*') && (mfn->ret_ty.kind == MIR_TY_PTR || mfn->ret_ty.kind == MIR_TY_ARRAY || mfn->ret_ty.kind == MIR_TY_STR)));
        if (!compat) return 0;
    }
    for (int p = 0; p < mfn->param_count && p < mfn->local_count; p++) {
        if (!NostdIsSupportedMIRTy(mfn->locals[p].ty.kind, 0)) return 0;
        if (mfn->locals[p].ty.kind == MIR_TY_STRUCT) return 0;
        if (ast_fn->fn.ptypes && ast_fn->fn.ptypes[p]) {
            char pbuf[128];
            const char *ap = MapAksTypeToC(ast_fn->fn.ptypes[p], pbuf, sizeof(pbuf));
            const char *mp = NostdCTyFromMIR(mfn->locals[p].ty.kind);
            int pcompat = (strcmp(ap, mp) == 0 ||
                           (strcmp(ap, "uint8_t") == 0 && mfn->locals[p].ty.kind == MIR_TY_I1) ||
                           (strchr(ap, '*') && (mfn->locals[p].ty.kind == MIR_TY_PTR || mfn->locals[p].ty.kind == MIR_TY_ARRAY || mfn->locals[p].ty.kind == MIR_TY_STR)));
            if (!pcompat) return 0;
        }
    }
    if (!MIRValidateBackendFunc(mfn)) return 0;
    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (!NostdIsSupportedMIRTy(in->ty.kind, 1)) return 0;
            if (in->op == MIR_CALL && !in->sval) return 0;
        }
    }
    return 1;
}

typedef struct {
    FILE *f;
} NostdPhiEmitCtx;

static void NostdEmitPhiCb(void *raw, MIRTypeKind ty, int dst, int src) {
    NostdPhiEmitCtx *pc = (NostdPhiEmitCtx *)raw;
    fprintf(pc->f, "    v%d = (%s)v%d;\n", dst, NostdCTyFromMIR(ty), src);
}

static void NostdEmitMIRPhiCopies(FILE *f, const MIRFunc *mfn, int from_bb, int to_bb) {
    NostdPhiEmitCtx pc = { f };
    MIRForEachPhiCopyOnEdge(mfn, from_bb, to_bb, NostdEmitPhiCb, &pc);
}

static void NostdEmitMIRFunc(NoStdCtx *ctx, const MIRFunc *mfn, const Node *ast_fn) {
    FILE *f = ctx->out;
    char ret_buf[128];
    const char *ast_ret = MapAksTypeToC(ast_fn->fn.ret, ret_buf, sizeof(ret_buf));
    if (ast_fn->fn.is_simd) {
        fprintf(f, "\n/* @simd auto-vectorized kernel (aksmir lowered) */");
    } else {
        fprintf(f, "\n/* aksmir-lowered function */");
    }
    fprintf(f, "\n%s %s(", ast_ret, ast_fn->fn.name ? ast_fn->fn.name : "unnamed");
    for (int p = 0; p < ast_fn->fn.pc; p++) {
        if (p > 0) fprintf(f, ", ");
        char pbuf[128];
        const char *ptype = "int64_t";
        if (ast_fn->fn.ptypes && ast_fn->fn.ptypes[p]) {
            ptype = MapAksTypeToC(ast_fn->fn.ptypes[p], pbuf, sizeof(pbuf));
        }
        fprintf(f, "%s %s", ptype, ast_fn->fn.pnames[p]);
    }
    fprintf(f, ") {\n");

    int nv = mfn->next_vreg > 0 ? mfn->next_vreg : 1;
    MIRTypeKind *vty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    MIRTypeKind *alloc_ty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    if (!vty || !alloc_ty) { free(vty); free(alloc_ty); return; }
    for (int v = 0; v < nv; v++) { vty[v] = MIR_TY_I64; alloc_ty[v] = MIR_TY_I64; }

    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
                MIRTypeKind k = (in->ty.kind == MIR_TY_VOID) ? MIR_TY_I64 : in->ty.kind;
                vty[in->dst] = k;
                if (in->op == MIR_ALLOCA) alloc_ty[in->dst] = k;
            }
        }
    }

    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP || in->dst < 0 || in->dst >= nv) continue;
            if (in->op == MIR_ALLOCA) {
                fprintf(f, "    %s m%d = 0;\n", NostdCTyFromMIR(alloc_ty[in->dst]), in->dst);
            } else {
                fprintf(f, "    %s v%d = 0;\n", NostdCTyFromMIR(vty[in->dst]), in->dst);
                if (in->op == MIR_STRUCT_INIT) {
                    int fc = in->argc > 0 ? in->argc : 1;
                    fprintf(f, "    int64_t sbuf_%d[%d];\n", in->dst, fc);
                } else if (in->op == MIR_ARRAY_INIT) {
                    int ac = in->argc > 0 ? in->argc : 1;
                    fprintf(f, "    int64_t abuf_%d[%d];\n", in->dst, ac);
                }
            }
        }
    }

    for (int b = 0; b < mfn->block_count; b++) {
        const MIRBlock *bb = &mfn->blocks[b];
        fprintf(f, "bb%d:\n", bb->id);
        int param_idx = 0;
        int has_term = 0;
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP || in->op == MIR_PHI) continue;
            switch (in->op) {
                case MIR_CONST_INT:
                    fprintf(f, "    v%d = (%s)%lldLL;\n", in->dst, NostdCTyFromMIR(vty[in->dst]), (long long)in->ival);
                    break;
                case MIR_CONST_FLOAT:
                    fprintf(f, "    v%d = %.17g;\n", in->dst, in->fval);
                    break;
                case MIR_CONST_BOOL:
                    fprintf(f, "    v%d = %d;\n", in->dst, in->ival ? 1 : 0);
                    break;
                case MIR_CONST_STR:
                    if (in->dst < 0 || in->dst >= nv) break;
                    fprintf(f, "    v%d = \"", in->dst);
                    if (in->sval) {
                        for (const unsigned char *p = (const unsigned char *)in->sval; *p; p++) {
                            if (*p == '"') fputs("\\\"", f);
                            else if (*p == '\\') fputs("\\\\", f);
                            else if (*p == '\n') fputs("\\n", f);
                            else if (*p == '\r') fputs("\\r", f);
                            else if (*p == '\t') fputs("\\t", f);
                            else if (*p < 32 || *p >= 127) fprintf(f, "\\x%02x", *p);
                            else fputc(*p, f);
                        }
                    }
                    fprintf(f, "\";\n");
                    break;
                case MIR_CONST_NULL:
                    fprintf(f, "    v%d = 0;\n", in->dst);
                    break;
                case MIR_ALLOCA:
                    if (b == 0 && param_idx < ast_fn->fn.pc && ast_fn->fn.pnames && ast_fn->fn.pnames[param_idx]) {
                        fprintf(f, "    m%d = (%s)%s;\n",
                                in->dst, NostdCTyFromMIR(alloc_ty[in->dst]), ast_fn->fn.pnames[param_idx]);
                        param_idx++;
                    }
                    break;
                case MIR_LOAD:
                    fprintf(f, "    v%d = m%d;\n", in->dst, in->lhs);
                    break;
                case MIR_STORE:
                    fprintf(f, "    m%d = (%s)v%d;\n", in->lhs, NostdCTyFromMIR(alloc_ty[in->lhs]), in->rhs);
                    break;
                case MIR_ADDR_OF:
                    fprintf(f, "    v%d = (uintptr_t)&m%d;\n", in->dst, in->lhs);
                    break;
                case MIR_PTR_LOAD:
                    fprintf(f, "    v%d = *(%s *)(uintptr_t)v%d;\n",
                            in->dst, NostdCTyFromMIR(vty[in->dst]), in->lhs);
                    break;
                case MIR_PTR_STORE:
                    fprintf(f, "    *(%s *)(uintptr_t)v%d = v%d;\n",
                            NostdCTyFromMIR((in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64),
                            in->lhs, in->rhs);
                    break;
                case MIR_STRUCT_INIT:
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(f, "    sbuf_%d[%d] = (int64_t)v%d;\n", in->dst, a, in->args[a]);
                    }
                    fprintf(f, "    v%d = (uintptr_t)sbuf_%d;\n", in->dst, in->dst);
                    break;
                case MIR_ARRAY_INIT:
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(f, "    abuf_%d[%d] = (int64_t)v%d;\n", in->dst, a, in->args[a]);
                    }
                    fprintf(f, "    v%d = (uintptr_t)abuf_%d;\n", in->dst, in->dst);
                    break;
                case MIR_GEP_FIELD:
                    fprintf(f, "    v%d = (%s)((int64_t *)(uintptr_t)v%d)[%lld];\n",
                            in->dst, NostdCTyFromMIR(vty[in->dst]), in->lhs, (long long)in->ival);
                    break;
                case MIR_FIELD_STORE:
                    fprintf(f, "    ((int64_t *)(uintptr_t)v%d)[%lld] = (int64_t)v%d;\n",
                            in->lhs, (long long)in->ival, in->rhs);
                    break;
                case MIR_GEP_INDEX:
                    fprintf(f, "    v%d = (%s)((int64_t *)(uintptr_t)v%d)[v%d];\n",
                            in->dst, NostdCTyFromMIR(vty[in->dst]), in->lhs, in->rhs);
                    break;
                case MIR_INDEX_STORE:
                    fprintf(f, "    ((int64_t *)(uintptr_t)v%d)[v%d] = (int64_t)v%d;\n",
                            in->lhs, in->rhs, in->val);
                    break;
                case MIR_CLOSURE:
                    fprintf(f, "    v%d = (%s)(uintptr_t)&%s;\n",
                            in->dst, NostdCTyFromMIR(vty[in->dst]), in->sval ? in->sval : "0");
                    break;
                case MIR_CALL_INDIRECT: {
                    MIRTypeKind rkind = (in->dst >= 0 && in->dst < nv) ? vty[in->dst] : MIR_TY_VOID;
                    const char *rt = NostdCTyFromMIR(rkind);
                    if (in->dst >= 0 && in->dst < nv && in->ty.kind != MIR_TY_VOID) {
                        fprintf(f, "    v%d = ((%s (*)(", in->dst, rt);
                    } else {
                        fprintf(f, "    ((void (*)(");
                    }
                    for (int a = 0; a < in->argc; a++) {
                        MIRTypeKind ak = (in->args[a] >= 0 && in->args[a] < nv) ? vty[in->args[a]] : MIR_TY_I64;
                        fprintf(f, "%s%s", a ? ", " : "", NostdCTyFromMIR(ak));
                    }
                    if (in->argc == 0) fprintf(f, "void");
                    fprintf(f, "))(uintptr_t)v%d)(", in->lhs);
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(f, "%sv%d", a ? ", " : "", in->args[a]);
                    }
                    fprintf(f, ");\n");
                    break;
                }
                case MIR_PRINT:
                case MIR_ASSUME:
                case MIR_HANDLE:
                case MIR_SPAWN:
                case MIR_AWAIT:
                case MIR_PERFORM:
                case MIR_RESUME:
                    if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
                        if (in->op == MIR_RESUME && in->lhs >= 0) {
                            fprintf(f, "    v%d = (%s)v%d;\n", in->dst, NostdCTyFromMIR(vty[in->dst]), in->lhs);
                        } else {
                            fprintf(f, "    v%d = 0;\n", in->dst);
                        }
                    }
                    break;
                case MIR_THROW:
                    fprintf(f, "    return%s;\n", strcmp(ast_ret, "void") == 0 ? "" : " 0");
                    has_term = 1;
                    break;
                case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD:
                case MIR_SHL: case MIR_SHR: case MIR_AND: case MIR_OR: case MIR_XOR:
                case MIR_EQ:  case MIR_NEQ: case MIR_LT:  case MIR_GT:  case MIR_LTE: case MIR_GTE:
                case MIR_LOG_AND: case MIR_LOG_OR: {
                    const char *op = "+";
                    switch (in->op) {
                        case MIR_ADD: op = "+"; break; case MIR_SUB: op = "-"; break;
                        case MIR_MUL: op = "*"; break; case MIR_DIV: op = "/"; break;
                        case MIR_MOD: op = "%"; break; case MIR_SHL: op = "<<"; break;
                        case MIR_SHR: op = ">>"; break; case MIR_AND: op = "&"; break;
                        case MIR_OR:  op = "|"; break; case MIR_XOR: op = "^"; break;
                        case MIR_EQ:  op = "=="; break; case MIR_NEQ: op = "!="; break;
                        case MIR_LT:  op = "<"; break; case MIR_GT:  op = ">"; break;
                        case MIR_LTE: op = "<="; break; case MIR_GTE: op = ">="; break;
                        case MIR_LOG_AND: op = "&&"; break; case MIR_LOG_OR: op = "||"; break;
                        default: break;
                    }
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    if (in->op == MIR_MOD && (lk == MIR_TY_F64 || rk == MIR_TY_F64)) {
                        fprintf(f, "    v%d = ((double)v%d - (double)((int64_t)((double)v%d / (double)v%d)) * (double)v%d);\n",
                                in->dst, in->lhs, in->lhs, in->rhs, in->rhs);
                    } else if ((in->op == MIR_SHL || in->op == MIR_SHR || in->op == MIR_AND ||
                                in->op == MIR_OR || in->op == MIR_XOR) &&
                               (lk == MIR_TY_F64 || rk == MIR_TY_F64)) {
                        fprintf(f, "    v%d = ((int64_t)v%d %s (int64_t)v%d);\n", in->dst, in->lhs, op, in->rhs);
                    } else {
                        fprintf(f, "    v%d = (v%d %s v%d);\n", in->dst, in->lhs, op, in->rhs);
                    }
                    break;
                }
                case MIR_NEG:
                    fprintf(f, "    v%d = -v%d;\n", in->dst, in->lhs);
                    break;
                case MIR_NOT:
                    fprintf(f, "    v%d = !v%d;\n", in->dst, in->lhs);
                    break;
                case MIR_BITNOT:
                    fprintf(f, "    v%d = ~(int64_t)v%d;\n", in->dst, in->lhs);
                    break;
                case MIR_CAST:
                    fprintf(f, "    v%d = (%s)v%d;\n", in->dst, NostdCTyFromMIR(vty[in->dst]), in->lhs);
                    break;
                case MIR_CALL:
                    if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
                        fprintf(f, "    v%d = (%s)%s(", in->dst, NostdCTyFromMIR(vty[in->dst]), in->sval);
                    } else {
                        fprintf(f, "    %s(", in->sval);
                    }
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(f, "%sv%d", a ? ", " : "", in->args[a]);
                    }
                    fprintf(f, ");\n");
                    break;
                case MIR_BR:
                    NostdEmitMIRPhiCopies(f, mfn, b, in->target_bb);
                    fprintf(f, "    goto bb%d;\n", in->target_bb);
                    has_term = 1;
                    break;
                case MIR_CONDBR:
                    fprintf(f, "    if (v%d) {\n", in->cond);
                    NostdEmitMIRPhiCopies(f, mfn, b, in->target_bb);
                    fprintf(f, "        goto bb%d;\n    } else {\n", in->target_bb);
                    NostdEmitMIRPhiCopies(f, mfn, b, in->else_bb);
                    fprintf(f, "        goto bb%d;\n    }\n", in->else_bb);
                    has_term = 1;
                    break;
                case MIR_RET:
                    if (strcmp(ast_ret, "void") == 0 || in->lhs < 0) {
                        fprintf(f, "    return%s;\n", strcmp(ast_ret, "void") == 0 ? "" : " 0");
                    } else {
                        fprintf(f, "    return (%s)v%d;\n", ast_ret, in->lhs);
                    }
                    has_term = 1;
                    break;
                default:
                    break;
            }
        }
        if (!has_term) {
            if (strcmp(ast_ret, "void") == 0) fprintf(f, "    return;\n");
            else fprintf(f, "    return 0;\n");
        }
    }

    free(vty);
    free(alloc_ty);
    fprintf(f, "}\n");
}

int EmitNoStdCModule(Compiler *comp, Node *ast_root, const char *out_filepath) {
    FILE *f = fopen(out_filepath, "w");
    if (!f) return 0;

    NoStdCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.comp = comp;
    ctx.out = f;
    ctx.indent = 0;

    AstCollector col;
    memset(&col, 0, sizeof(col));

    if (comp && comp->currentfilepath[0]) {
        char path_copy[512];
        strncpy(path_copy, comp->currentfilepath, sizeof(path_copy)-1);
        path_copy[sizeof(path_copy)-1] = '\0';
        NormalizePath(path_copy);
        if (col.visited_count < 128) {
            snprintf(col.visited_files[col.visited_count], sizeof(col.visited_files[col.visited_count]), "%s", path_copy);
            col.visited_count++;
        }
        char *last_slash = strrchr(path_copy, '/');
        if (last_slash) {
            size_t dlen = (size_t)(last_slash - path_copy);
            if (dlen < sizeof(ctx.base_dir)) {
                strncpy(ctx.base_dir, path_copy, dlen);
                ctx.base_dir[dlen] = '\0';
            }
        }
    }

    /* Collect all AST statements, resolving any multi-file imports */
    CollectAst(&col, ast_root, ctx.base_dir);
    if (col.had_error) ctx.had_error = 1;

    /* Pre-scan all nodes to register static embedded assets */
    for (int i = 0; i < col.count; i++) {
        PreScanEmbeds(&ctx, col.nodes[i]);
    }

    /* Pre-populate struct types (+ field types) and function signatures */
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NSTRUCTDECL && n->strct.name) {
            if (ctx.struct_count < 128) {
                StructTypeEntry *se = &ctx.structs[ctx.struct_count++];
                strncpy(se->name, n->strct.name, 63);
                se->fc = 0;
                for (int fi = 0; fi < n->strct.fc && fi < 32; fi++) {
                    char ftype_buf[128];
                    const char *fctype = "int64_t";
                    if (n->strct.ftypes && n->strct.ftypes[fi]) {
                        fctype = MapAksTypeToC(n->strct.ftypes[fi], ftype_buf, sizeof(ftype_buf));
                    }
                    strncpy(se->fnames[se->fc], n->strct.fnames[fi] ? n->strct.fnames[fi] : "f", 63);
                    strncpy(se->ftypes[se->fc], fctype, 63);
                    se->fc++;
                }
            }
        } else if (n && n->type == NFNDECL && n->fn.name) {
            if (ctx.fn_count < 256) {
                char ret_buf[128];
                const char *rt = MapAksTypeToC(n->fn.ret, ret_buf, sizeof(ret_buf));
                strncpy(ctx.fns[ctx.fn_count].name, n->fn.name, 63);
                strncpy(ctx.fns[ctx.fn_count].ret_type, rt, 63);
                ctx.fn_count++;
            }
        }
    }

    /* Freestanding header definitions */
    fprintf(f, "/* Freestanding bare metal and microcontroller firmware generated by AKS */\n");
    fprintf(f, "#include <stdint.h>\n");
    fprintf(f, "#include <stddef.h>\n\n");

    fprintf(f, "#define MMIO8(addr)  (*(volatile uint8_t*)(uintptr_t)(addr))\n");
    fprintf(f, "#define MMIO16(addr) (*(volatile uint16_t*)(uintptr_t)(addr))\n");
    fprintf(f, "#define MMIO32(addr) (*(volatile uint32_t*)(uintptr_t)(addr))\n");
    fprintf(f, "#define MMIO64(addr) (*(volatile uint64_t*)(uintptr_t)(addr))\n\n");

    fprintf(f, "static inline void nostd_memset(void *dest, int val, size_t count) {\n");
    fprintf(f, "    volatile uint8_t *d = (volatile uint8_t *)dest;\n");
    fprintf(f, "    for (size_t i = 0; i < count; i++) d[i] = (uint8_t)val;\n");
    fprintf(f, "}\n\n");

    fprintf(f, "static inline void nostd_memcpy(void *dest, const void *src, size_t count) {\n");
    fprintf(f, "    volatile uint8_t *d = (volatile uint8_t *)dest;\n");
    fprintf(f, "    const volatile uint8_t *s = (const volatile uint8_t *)src;\n");
    fprintf(f, "    for (size_t i = 0; i < count; i++) d[i] = s[i];\n");
    fprintf(f, "}\n\n");

    fprintf(f, "static uint8_t s_nostd_pool[65536];\n");
    fprintf(f, "static size_t s_nostd_pool_idx = 0;\n");
    fprintf(f, "static inline void* nostd_alloc(size_t sz) {\n");
    fprintf(f, "    if (s_nostd_pool_idx + sz > sizeof(s_nostd_pool)) return 0;\n");
    fprintf(f, "    void *p = &s_nostd_pool[s_nostd_pool_idx];\n");
    fprintf(f, "    s_nostd_pool_idx = (s_nostd_pool_idx + sz + 7) & ~7;\n");
    fprintf(f, "    return p;\n");
    fprintf(f, "}\n\n");
    fprintf(f, "static inline void nostd_free(void *p) { (void)p; }\n\n");

    fprintf(f, "static inline void cpu_nop(void) {\n");
    fprintf(f, "#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))\n");
    fprintf(f, "    __nop();\n");
    fprintf(f, "#elif defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"nop\");\n");
    fprintf(f, "#endif\n");
    fprintf(f, "}\n\n");

    fprintf(f, "static inline void cpu_pause(void) {\n");
    fprintf(f, "#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))\n");
    fprintf(f, "    _mm_pause();\n");
    fprintf(f, "#elif defined(_MSC_VER) && (defined(_M_ARM64) || defined(_M_ARM))\n");
    fprintf(f, "    __yield();\n");
    fprintf(f, "#elif defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "# if defined(__x86_64__) || defined(__i386__)\n");
    fprintf(f, "    __asm__ __volatile__(\"pause\");\n");
    fprintf(f, "# elif defined(__aarch64__) || defined(__arm64__) || defined(__arm__)\n");
    fprintf(f, "    __asm__ __volatile__(\"yield\");\n");
    fprintf(f, "# endif\n");
    fprintf(f, "#endif\n");
    fprintf(f, "}\n\n");

    fprintf(f, "static inline void cpu_halt(void) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "# if defined(__x86_64__) || defined(__i386__)\n");
    fprintf(f, "    __asm__ __volatile__(\"hlt\");\n");
    fprintf(f, "# elif defined(__aarch64__) || defined(__arm64__) || defined(__arm__)\n");
    fprintf(f, "    __asm__ __volatile__(\"wfi\");\n");
    fprintf(f, "# endif\n");
    fprintf(f, "#elif defined(_MSC_VER)\n");
    fprintf(f, "    __halt();\n");
    fprintf(f, "#endif\n");
    fprintf(f, "}\n\n");

    fprintf(f, "static inline uint8_t in_port8(uint16_t port) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    uint8_t ret;\n");
    fprintf(f, "    __asm__ __volatile__(\"inb %%1, %%0\" : \"=a\"(ret) : \"Nd\"(port));\n");
    fprintf(f, "    return ret;\n");
    fprintf(f, "#else\n    (void)port; return 0;\n#endif\n}\n\n");

    fprintf(f, "static inline uint16_t in_port16(uint16_t port) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    uint16_t ret;\n");
    fprintf(f, "    __asm__ __volatile__(\"inw %%1, %%0\" : \"=a\"(ret) : \"Nd\"(port));\n");
    fprintf(f, "    return ret;\n");
    fprintf(f, "#else\n    (void)port; return 0;\n#endif\n}\n\n");

    fprintf(f, "static inline uint32_t in_port32(uint16_t port) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    uint32_t ret;\n");
    fprintf(f, "    __asm__ __volatile__(\"inl %%1, %%0\" : \"=a\"(ret) : \"Nd\"(port));\n");
    fprintf(f, "    return ret;\n");
    fprintf(f, "#else\n    (void)port; return 0;\n#endif\n}\n\n");

    fprintf(f, "static inline void out_port8(uint16_t port, uint8_t val) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"outb %%0, %%1\" : : \"a\"(val), \"Nd\"(port));\n");
    fprintf(f, "#else\n    (void)port; (void)val;\n#endif\n}\n\n");

    fprintf(f, "static inline void out_port16(uint16_t port, uint16_t val) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"outw %%0, %%1\" : : \"a\"(val), \"Nd\"(port));\n");
    fprintf(f, "#else\n    (void)port; (void)val;\n#endif\n}\n\n");

    fprintf(f, "static inline void out_port32(uint16_t port, uint32_t val) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"outl %%0, %%1\" : : \"a\"(val), \"Nd\"(port));\n");
    fprintf(f, "#else\n    (void)port; (void)val;\n#endif\n}\n\n");

    fprintf(f, "static inline void cpu_cli(void) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"cli\" : : : \"memory\");\n");
    fprintf(f, "#endif\n}\n\n");

    fprintf(f, "static inline void cpu_sti(void) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"sti\" : : : \"memory\");\n");
    fprintf(f, "#endif\n}\n\n");

    fprintf(f, "static inline void cpu_lidt(uintptr_t addr) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"lidt (%%0)\" : : \"r\"(addr) : \"memory\");\n");
    fprintf(f, "#else\n    (void)addr;\n#endif\n}\n\n");

    fprintf(f, "static inline void cpu_lgdt(uintptr_t addr) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"lgdt (%%0)\" : : \"r\"(addr) : \"memory\");\n");
    fprintf(f, "#else\n    (void)addr;\n#endif\n}\n\n");

    fprintf(f, "static inline uintptr_t cpu_read_cr3(void) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    uintptr_t val;\n");
    fprintf(f, "    __asm__ __volatile__(\"mov %%%%cr3, %%0\" : \"=r\"(val));\n");
    fprintf(f, "    return val;\n");
    fprintf(f, "#else\n    return 0;\n#endif\n}\n\n");

    fprintf(f, "static inline void cpu_write_cr3(uintptr_t val) {\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "    __asm__ __volatile__(\"mov %%0, %%%%cr3\" : : \"r\"(val) : \"memory\");\n");
    fprintf(f, "#else\n    (void)val;\n#endif\n}\n\n");

    fprintf(f, "static inline void vga_print_char(char c, int x, int y, uint8_t color) {\n");
    fprintf(f, "    volatile uint16_t *vga = (volatile uint16_t*)0xB8000;\n");
    fprintf(f, "    if (x >= 0 && x < 80 && y >= 0 && y < 25) {\n");
    fprintf(f, "        vga[y * 80 + x] = (uint16_t)(uint8_t)c | ((uint16_t)color << 8);\n");
    fprintf(f, "    }\n}\n\n");

    fprintf(f, "static inline void serial_write(uint16_t port, char c) {\n");
    fprintf(f, "    out_port8(port, (uint8_t)c);\n");
    fprintf(f, "}\n\n");

    fprintf(f, "/* Multiboot2 Header for GRUB & QEMU direct kernel boot */\n");
    fprintf(f, "#if defined(__GNUC__) || defined(__clang__)\n");
    fprintf(f, "__attribute__((section(\".multiboot2\"), aligned(8)))\n");
    fprintf(f, "const struct {\n");
    fprintf(f, "    uint32_t magic; uint32_t architecture; uint32_t header_length; uint32_t checksum;\n");
    fprintf(f, "    uint16_t end_type; uint16_t end_flags; uint32_t end_size;\n");
    fprintf(f, "} multiboot2_header = { 0xE85250D6, 0, 24, -(0xE85250D6 + 0 + 24), 0, 0, 8 };\n");
    fprintf(f, "#endif\n\n");

    /* Static Embedded Assets */
    for (int i = 0; i < ctx.embed_count; i++) {
        fprintf(f, "static const uint8_t %s[%llu] = {\n", ctx.embeds[i].symbol_name, (unsigned long long)(ctx.embeds[i].size > 0 ? ctx.embeds[i].size : 1));
        if (ctx.embeds[i].data && ctx.embeds[i].size > 0) {
            for (size_t b = 0; b < ctx.embeds[i].size; b++) {
                if (b % 16 == 0) fprintf(f, "    ");
                fprintf(f, "0x%02x, ", ctx.embeds[i].data[b]);
                if (b % 16 == 15 || b + 1 == ctx.embeds[i].size) fprintf(f, "\n");
            }
        } else {
            fprintf(f, "    0x00\n");
        }
        fprintf(f, "};\n\n");
    }

    /* Emit enum declarations */
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NENUMDECL && n->enumdecl.name) {
            fprintf(f, "typedef enum %s {\n", n->enumdecl.name);
            for (int mi = 0; mi < n->enumdecl.count; mi++) {
                fprintf(f, "    %s_%s", n->enumdecl.name, n->enumdecl.members[mi]);
                if (n->enumdecl.values) {
                    fprintf(f, " = %lld", (long long)n->enumdecl.values[mi]);
                }
                fprintf(f, "%s\n", (mi + 1 < n->enumdecl.count) ? "," : "");
            }
            fprintf(f, "} %s;\n\n", n->enumdecl.name);
        }
    }

    /* Forward typedefs for all structs (supports mutual/self pointers) */
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NSTRUCTDECL && n->strct.name) {
            fprintf(f, "typedef struct %s %s;\n", n->strct.name, n->strct.name);
        }
    }
    if (ctx.struct_count > 0) fprintf(f, "\n");

    /* Emit full struct definitions */
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NSTRUCTDECL && n->strct.name) {
            fprintf(f, "struct %s {\n", n->strct.name);
            for (int fi = 0; fi < n->strct.fc; fi++) {
                char elem_aks[128], len_aks[64], ftype_buf[128];
                if (n->strct.ftypes && n->strct.ftypes[fi] &&
                    ParseFixedArrayType(n->strct.ftypes[fi], elem_aks, sizeof(elem_aks), len_aks, sizeof(len_aks))) {
                    const char *ebase = MapAksTypeToC(elem_aks, ftype_buf, sizeof(ftype_buf));
                    fprintf(f, "    %s %s[%s];\n", ebase, n->strct.fnames[fi], len_aks);
                } else {
                    const char *fctype = "int64_t";
                    if (n->strct.ftypes && n->strct.ftypes[fi]) {
                        fctype = MapAksTypeToC(n->strct.ftypes[fi], ftype_buf, sizeof(ftype_buf));
                    }
                    fprintf(f, "    %s %s;\n", fctype, n->strct.fnames[fi]);
                }
            }
            fprintf(f, "};\n\n");
        }
    }

    /* Forward declarations for functions */
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NFNDECL && n->fn.name) {
            char ret_buf[128];
            const char *ret_type = MapAksTypeToC(n->fn.ret, ret_buf, sizeof(ret_buf));
            fprintf(f, "%s %s(", ret_type, n->fn.name);
            for (int p = 0; p < n->fn.pc; p++) {
                if (p > 0) fprintf(f, ", ");
                char param_buf[128];
                const char *ptype = "int64_t";
                if (n->fn.ptypes && n->fn.ptypes[p]) {
                    ptype = MapAksTypeToC(n->fn.ptypes[p], param_buf, sizeof(param_buf));
                }
                fprintf(f, "%s %s", ptype, n->fn.pnames[p]);
            }
            fprintf(f, ");\n");
        }
    }

    /* File-scope compile-time constants (available to all functions) */
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NCONSTDECL && IsNoStdCompileTimeConst(n->decl.init)) {
            fprintf(f, "static ");
            EmitNoStdVarDeclCore(&ctx, n, 1);
            fprintf(f, ";\n");
        }
    }

    /* Lower program into aksmir and run SSA optimization passes */
    Node mir_prog;
    memset(&mir_prog, 0, sizeof(mir_prog));
    mir_prog.type = NPROGRAM;
    mir_prog.block.stmts = col.nodes;
    mir_prog.block.count = col.count;
    MIRModule *mir = MIRLowerProgram(&mir_prog, NULL);
    MIRRunStandardPasses(mir);
    MIRVerify(mir, stderr);
    fprintf(f, "/* aksmir SSA pipeline: %d function(s) analyzed */\n\n", mir ? mir->func_count : 0);

    /* Emit functions */
    int has_main_stmts = 0;
    for (int i = 0; i < col.count; i++) {
        Node *n = col.nodes[i];
        if (n && n->type == NFNDECL) {
            const MIRFunc *mfn = NostdFindMIRFunc(mir, n->fn.name);
            if (NostdCanEmitMIRFunc(&ctx, mfn, n)) {
                NostdEmitMIRFunc(&ctx, mfn, n);
            } else {
                EmitNoStdStmt(&ctx, n);
            }
        } else if (n && n->type != NSTRUCTDECL && n->type != NENUMDECL &&
                   !(n->type == NCONSTDECL && IsNoStdCompileTimeConst(n->decl.init))) {
            has_main_stmts++;
        }
    }

    /* Emit entrypoint */
    fprintf(f, "\nint main(void) {\n");
    ctx.indent = 1;
    if (has_main_stmts) {
        for (int i = 0; i < col.count; i++) {
            Node *n = col.nodes[i];
            if (n && n->type != NFNDECL && n->type != NSTRUCTDECL && n->type != NENUMDECL &&
                !(n->type == NCONSTDECL && IsNoStdCompileTimeConst(n->decl.init))) {
                EmitNoStdStmt(&ctx, n);
            }
        }
    }
    fprintf(f, "    return 0;\n");
    fprintf(f, "}\n");

    if (mir) MIRFreeModule(mir);

    /* Free collector and imported module ASTs */
    for (int i = 0; i < col.imported_count; i++) {
        if (col.imported_asts[i]) NodeFree(col.imported_asts[i]);
    }
    if (col.nodes) free(col.nodes);

    /* Free embed assets data */
    for (int i = 0; i < ctx.embed_count; i++) {
        if (ctx.embeds[i].data) free(ctx.embeds[i].data);
    }

    fclose(f);
    return ctx.had_error ? 0 : 1;
}
