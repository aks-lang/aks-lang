// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// WebAssembly (WAT/WASM) code generator implementation.
#include "wasmcodegen.h"
#include "aksmir.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static int WasmExprIsFloat(const Node *n) {
    if (!n) return 0;
    if (n->type == NFLOAT) return 1;
    if (n->stype && (n->stype->kind == STYPE_FLOAT ||
        (n->stype->name[0] && (strcmp(n->stype->name, "float") == 0 ||
         strcmp(n->stype->name, "double") == 0 || strcmp(n->stype->name, "f64") == 0))))
        return 1;
    if (n->type == NBINOP) {
        return WasmExprIsFloat(n->binop.left) || WasmExprIsFloat(n->binop.right);
    }
    return 0;
}

typedef struct {
    char **items;
    int count;
    int cap;
    int failed;
} WasmNameVec;

static void WasmNameVecAdd(WasmNameVec *v, const char *name) {
    if (!v || !name || v->failed) return;
    for (int i = 0; i < v->count; i++) {
        if (strcmp(v->items[i], name) == 0) return;
    }
    if (v->count >= v->cap) {
        int nc = v->cap ? v->cap * 2 : 32;
        char **na = (char **)realloc(v->items, (size_t)nc * sizeof(char *));
        if (!na) { v->failed = 1; return; }
        v->items = na;
        v->cap = nc;
    }
    v->items[v->count++] = (char *)name;
}

static void CollectWasmLocalsDyn(Node *n, WasmNameVec *v) {
    if (!n || !v || v->failed) return;
    if ((n->type == NVARDECL || n->type == NCONSTDECL) && n->decl.name) {
        WasmNameVecAdd(v, n->decl.name);
    }
    switch (n->type) {
    case NBLOCK: case NPROGRAM:
        for (int i = 0; i < n->block.count; i++) CollectWasmLocalsDyn(n->block.stmts[i], v);
        break;
    case NIF:
        CollectWasmLocalsDyn(n->ifn.then, v);
        CollectWasmLocalsDyn(n->ifn.els, v);
        break;
    case NFOR:
        CollectWasmLocalsDyn(n->forn.init, v);
        CollectWasmLocalsDyn(n->forn.body, v);
        break;
    case NWHILE:
        CollectWasmLocalsDyn(n->whilen.body, v);
        break;
    case NFORIN:
        if (n->forin.var) WasmNameVecAdd(v, n->forin.var);
        CollectWasmLocalsDyn(n->forin.body, v);
        break;
    case NMATCH:
        for (int i = 0; i < n->match.count; i++) {
            CollectWasmLocalsDyn(n->match.bodies ? n->match.bodies[i] : NULL, v);
        }
        break;
    case NTRYCATCH:
        if (n->trycatch.errvar) WasmNameVecAdd(v, n->trycatch.errvar);
        CollectWasmLocalsDyn(n->trycatch.tryblock, v);
        CollectWasmLocalsDyn(n->trycatch.catchblock, v);
        CollectWasmLocalsDyn(n->trycatch.finallyblock, v);
        break;
    case NUNSAFE:
        CollectWasmLocalsDyn(n->single.expr, v);
        break;
    case NREGION:
        CollectWasmLocalsDyn(n->region.body, v);
        break;
    case NNURSERY:
        CollectWasmLocalsDyn(n->nursery.body, v);
        break;
    case NATOMIC:
        CollectWasmLocalsDyn(n->atomicn.body, v);
        break;
    default:
        break;
    }
}

static void EmitWasmNode(WasmCtx *ctx, Node *node) {
    if (!node) return;
    switch (node->type) {
    case NINT:
        fprintf(ctx->out, "    i64.const %lld\n", (long long)node->ival);
        break;
    case NFLOAT:
        /* AST fallback stack operates on uniform i64 slots; store f64 bit-pattern cleanly */
        fprintf(ctx->out, "    f64.const %g\n    i64.reinterpret_f64\n", node->fval);
        break;
    case NBOOL:
        fprintf(ctx->out, "    i64.const %d\n", node->ival ? 1 : 0);
        break;
    case NIDENT:
        fprintf(ctx->out, "    local.get $%s\n", node->sval ? node->sval : "v");
        break;
    case NVARDECL:
    case NCONSTDECL:
        if (node->decl.init) {
            EmitWasmNode(ctx, node->decl.init);
            fprintf(ctx->out, "    local.set $%s\n", node->decl.name);
        }
        break;
    case NASSIGN:
        if (node->assign.value) {
            EmitWasmNode(ctx, node->assign.value);
            if (node->assign.target && node->assign.target->type == NIDENT) {
                fprintf(ctx->out, "    local.set $%s\n", node->assign.target->sval ? node->assign.target->sval : "v");
            }
        }
        break;
    case NBINOP: {
        int lflt = WasmExprIsFloat(node->binop.left);
        int rflt = WasmExprIsFloat(node->binop.right);
        EmitWasmNode(ctx, node->binop.left);
        EmitWasmNode(ctx, node->binop.right);
        if (lflt || rflt) {
            fprintf(ctx->out, "    local.set $__itmp\n");
            fprintf(ctx->out, "    %s\n", lflt ? "f64.reinterpret_i64" : "f64.convert_i64_s");
            fprintf(ctx->out, "    local.get $__itmp\n");
            fprintf(ctx->out, "    %s\n", rflt ? "f64.reinterpret_i64" : "f64.convert_i64_s");
            if (strcmp(node->binop.op, "+") == 0) fprintf(ctx->out, "    f64.add\n    i64.reinterpret_f64\n");
            else if (strcmp(node->binop.op, "-") == 0) fprintf(ctx->out, "    f64.sub\n    i64.reinterpret_f64\n");
            else if (strcmp(node->binop.op, "*") == 0) fprintf(ctx->out, "    f64.mul\n    i64.reinterpret_f64\n");
            else if (strcmp(node->binop.op, "/") == 0) fprintf(ctx->out, "    f64.div\n    i64.reinterpret_f64\n");
            else if (strcmp(node->binop.op, "<") == 0) fprintf(ctx->out, "    f64.lt\n    i64.extend_i32_u\n");
            else if (strcmp(node->binop.op, ">") == 0) fprintf(ctx->out, "    f64.gt\n    i64.extend_i32_u\n");
            else if (strcmp(node->binop.op, "<=") == 0) fprintf(ctx->out, "    f64.le\n    i64.extend_i32_u\n");
            else if (strcmp(node->binop.op, ">=") == 0) fprintf(ctx->out, "    f64.ge\n    i64.extend_i32_u\n");
            else if (strcmp(node->binop.op, "==") == 0) fprintf(ctx->out, "    f64.eq\n    i64.extend_i32_u\n");
            else if (strcmp(node->binop.op, "!=") == 0) fprintf(ctx->out, "    f64.ne\n    i64.extend_i32_u\n");
            else fprintf(ctx->out, "    drop\n    drop\n    i64.const 0\n");
            break;
        }
        if (strcmp(node->binop.op, "+") == 0) {
            fprintf(ctx->out, "    i64.add\n");
        } else if (strcmp(node->binop.op, "-") == 0) {
            fprintf(ctx->out, "    i64.sub\n");
        } else if (strcmp(node->binop.op, "*") == 0) {
            fprintf(ctx->out, "    i64.mul\n");
        } else if (strcmp(node->binop.op, "/") == 0) {
            fprintf(ctx->out, "    i64.div_s\n");
        } else if (strcmp(node->binop.op, "%") == 0) {
            fprintf(ctx->out, "    i64.rem_s\n");
        } else if (strcmp(node->binop.op, "<") == 0) {
            fprintf(ctx->out, "    i64.lt_s\n    i64.extend_i32_u\n");
        } else if (strcmp(node->binop.op, ">") == 0) {
            fprintf(ctx->out, "    i64.gt_s\n    i64.extend_i32_u\n");
        } else if (strcmp(node->binop.op, "<=") == 0) {
            fprintf(ctx->out, "    i64.le_s\n    i64.extend_i32_u\n");
        } else if (strcmp(node->binop.op, ">=") == 0) {
            fprintf(ctx->out, "    i64.ge_s\n    i64.extend_i32_u\n");
        } else if (strcmp(node->binop.op, "==") == 0) {
            fprintf(ctx->out, "    i64.eq\n    i64.extend_i32_u\n");
        } else if (strcmp(node->binop.op, "!=") == 0) {
            fprintf(ctx->out, "    i64.ne\n    i64.extend_i32_u\n");
        } else if (strcmp(node->binop.op, "&") == 0) {
            fprintf(ctx->out, "    i64.and\n");
        } else if (strcmp(node->binop.op, "|") == 0) {
            fprintf(ctx->out, "    i64.or\n");
        } else if (strcmp(node->binop.op, "^") == 0) {
            fprintf(ctx->out, "    i64.xor\n");
        } else if (strcmp(node->binop.op, "<<") == 0) {
            fprintf(ctx->out, "    i64.shl\n");
        } else if (strcmp(node->binop.op, ">>") == 0) {
            fprintf(ctx->out, "    i64.shr_s\n");
        }
        break;
    }
    case NIF:
        EmitWasmNode(ctx, node->ifn.cond);
        fprintf(ctx->out, "    i64.const 0\n    i64.ne\n    if\n");
        if (node->ifn.then) EmitWasmNode(ctx, node->ifn.then);
        if (node->ifn.els) {
            fprintf(ctx->out, "    else\n");
            EmitWasmNode(ctx, node->ifn.els);
        }
        fprintf(ctx->out, "    end\n");
        break;
    case NWHILE:
        fprintf(ctx->out, "    block\n    loop\n");
        if (node->whilen.cond) {
            EmitWasmNode(ctx, node->whilen.cond);
            fprintf(ctx->out, "      i64.eqz\n      br_if 1\n");
        }
        if (node->whilen.body) EmitWasmNode(ctx, node->whilen.body);
        fprintf(ctx->out, "      br 0\n    end\n    end\n");
        break;
    case NFOR:
        if (node->forn.init) EmitWasmNode(ctx, node->forn.init);
        fprintf(ctx->out, "    block\n    loop\n");
        if (node->forn.cond) {
            EmitWasmNode(ctx, node->forn.cond);
            fprintf(ctx->out, "      i64.eqz\n      br_if 1\n");
        }
        if (node->forn.body) EmitWasmNode(ctx, node->forn.body);
        if (node->forn.post) {
            EmitWasmNode(ctx, node->forn.post);
            fprintf(ctx->out, "      drop\n");
        }
        fprintf(ctx->out, "      br 0\n    end\n    end\n");
        break;
    case NCALL:
        for (int i = 0; i < node->call.argc; i++) {
            EmitWasmNode(ctx, node->call.args[i]);
        }
        if (node->call.callee && node->call.callee->type == NIDENT) {
            fprintf(ctx->out, "    call $%s\n", node->call.callee->sval ? node->call.callee->sval : "fn");
        }
        break;
    case NRETURN:
        if (node->single.expr) EmitWasmNode(ctx, node->single.expr);
        else if (node->binop.left) EmitWasmNode(ctx, node->binop.left);
        else fprintf(ctx->out, "    i64.const 0\n");
        fprintf(ctx->out, "    return\n");
        break;
    case NEXPRSTMT:
        if (node->single.expr) {
            NType et = node->single.expr->type;
            EmitWasmNode(ctx, node->single.expr);
            if (et != NASSIGN && et != NVARDECL && et != NCONSTDECL &&
                et != NIF && et != NWHILE && et != NFOR && et != NBLOCK) {
                fprintf(ctx->out, "    drop\n");
            }
        }
        break;
    case NBLOCK:
    case NPROGRAM:
        for (int i = 0; i < node->block.count; i++) {
            EmitWasmNode(ctx, node->block.stmts[i]);
        }
        break;
    case NFNDECL: {
        fprintf(ctx->out, "  (func $%s (export \"%s\")", node->fn.name, node->fn.name);
        for (int i = 0; i < node->fn.pc; i++) {
            fprintf(ctx->out, " (param $%s i64)", node->fn.pnames[i]);
        }
        fprintf(ctx->out, " (result i64)\n");

        fprintf(ctx->out, "    (local $__itmp i64)\n");
        WasmNameVec locals = {NULL, 0, 0, 0};
        CollectWasmLocalsDyn(node->fn.body, &locals);
        for (int i = 0; i < locals.count; i++) {
            int is_param = 0;
            for (int p = 0; p < node->fn.pc; p++) {
                if (strcmp(node->fn.pnames[p], locals.items[i]) == 0) { is_param = 1; break; }
            }
            if (!is_param) {
                fprintf(ctx->out, "    (local $%s i64)\n", locals.items[i]);
            }
        }
        free(locals.items);
        if (locals.failed) ctx->had_error = 1;
        if (node->fn.body) EmitWasmNode(ctx, node->fn.body);
        fprintf(ctx->out, "    i64.const 0\n  )\n");
        break;
    }
    default:
        break;
    }
}

static void CollectWasmCalls(Node *n, char **calls, int *count, int max) {
    if (!n || *count >= max) return;
    if (n->type == NCALL && n->call.callee) {
        const char *name = NULL;
        if (n->call.callee->type == NIDENT && n->call.callee->decl.name) {
            name = n->call.callee->decl.name;
        } else if (n->call.callee->type == NIDENT && n->call.callee->sval) {
            name = n->call.callee->sval;
        }
        if (name) {
            int exists = 0;
            for (int i = 0; i < *count; i++) {
                if (strcmp(calls[i], name) == 0) { exists = 1; break; }
            }
            if (!exists && *count < max) {
                calls[(*count)++] = (char*)name;
            }
        }
    }
    if (n->type == NBLOCK || n->type == NPROGRAM) {
        for (int i = 0; i < n->block.count; i++) CollectWasmCalls(n->block.stmts[i], calls, count, max);
    } else if (n->type == NIF) {
        CollectWasmCalls(n->ifn.cond, calls, count, max);
        CollectWasmCalls(n->ifn.then, calls, count, max);
        CollectWasmCalls(n->ifn.els, calls, count, max);
    } else if (n->type == NFOR) {
        CollectWasmCalls(n->forn.init, calls, count, max);
        CollectWasmCalls(n->forn.cond, calls, count, max);
        CollectWasmCalls(n->forn.post, calls, count, max);
        CollectWasmCalls(n->forn.body, calls, count, max);
    } else if (n->type == NWHILE) {
        CollectWasmCalls(n->whilen.cond, calls, count, max);
        CollectWasmCalls(n->whilen.body, calls, count, max);
    } else if (n->type == NBINOP) {
        CollectWasmCalls(n->binop.left, calls, count, max);
        CollectWasmCalls(n->binop.right, calls, count, max);
    } else if (n->type == NASSIGN) {
        CollectWasmCalls(n->assign.value, calls, count, max);
    } else if (n->type == NVARDECL || n->type == NCONSTDECL) {
        CollectWasmCalls(n->decl.init, calls, count, max);
    } else if (n->type == NCALL) {
        for (int i = 0; i < n->call.argc; i++) CollectWasmCalls(n->call.args[i], calls, count, max);
    } else if (n->type == NEXPRSTMT || n->type == NRETURN) {
        CollectWasmCalls(n->single.expr, calls, count, max);
    }
}


// Binary WASM Byte Buffer helpers
typedef struct {
    uint8_t *data;
    size_t size;
    size_t capacity;
    int failed;
} WasmBinBuf;

static void WbbInit(WasmBinBuf *b) {
    b->size = 0;
    b->capacity = 256;
    b->data = (uint8_t*)malloc(b->capacity);
    b->failed = (b->data == NULL) ? 1 : 0;
}

static void WbbFree(WasmBinBuf *b) {
    if (b->data) free(b->data);
    b->data = NULL;
    b->size = b->capacity = 0;
    b->failed = 0;
}

static void WbbWriteByte(WasmBinBuf *b, uint8_t byte) {
    if (b->failed) return;
    if (b->size >= b->capacity) {
        size_t ncap = b->capacity ? b->capacity * 2 : 256;
        uint8_t *nd = (uint8_t*)realloc(b->data, ncap);
        if (!nd) { b->failed = 1; return; }
        b->data = nd;
        b->capacity = ncap;
    }
    b->data[b->size++] = byte;
}

static void WbbWriteBytes(WasmBinBuf *b, const uint8_t *bytes, size_t len) {
    for (size_t i = 0; i < len; i++) {
        WbbWriteByte(b, bytes[i]);
    }
}

static void WbbWriteU32(WasmBinBuf *b, uint32_t val) {
    do {
        uint8_t byte = (uint8_t)(val & 0x7F);
        val >>= 7;
        if (val != 0) byte |= 0x80;
        WbbWriteByte(b, byte);
    } while (val != 0);
}

static void WbbWriteI64(WasmBinBuf *b, int64_t val) {
    int more = 1;
    while (more) {
        uint8_t byte = (uint8_t)(val & 0x7F);
        val >>= 7;
        if ((val == 0 && (byte & 0x40) == 0) || (val == -1 && (byte & 0x40) != 0)) {
            more = 0;
        } else {
            byte |= 0x80;
        }
        WbbWriteByte(b, byte);
    }
}

static void WbbWriteI32(WasmBinBuf *b, int32_t val) {
    int more = 1;
    while (more) {
        uint8_t byte = (uint8_t)(val & 0x7F);
        val >>= 7;
        if ((val == 0 && (byte & 0x40) == 0) || (val == -1 && (byte & 0x40) != 0)) {
            more = 0;
        } else {
            byte |= 0x80;
        }
        WbbWriteByte(b, byte);
    }
}

static void WbbWriteF64(WasmBinBuf *b, double val) {
    uint8_t bytes[8];
    memcpy(bytes, &val, 8);
    WbbWriteBytes(b, bytes, 8);
}

static void WbbWriteString(WasmBinBuf *b, const char *s) {
    uint32_t len = (uint32_t)strlen(s);
    WbbWriteU32(b, len);
    WbbWriteBytes(b, (const uint8_t*)s, len);
}

static void WbbWriteSection(FILE *f, uint8_t sec_id, WasmBinBuf *payload) {
    fputc(sec_id, f);
    WasmBinBuf len_buf;
    WbbInit(&len_buf);
    WbbWriteU32(&len_buf, (uint32_t)payload->size);
    fwrite(len_buf.data, 1, len_buf.size, f);
    WbbFree(&len_buf);
    if (payload->size > 0) {
        fwrite(payload->data, 1, payload->size, f);
    }
}

typedef struct {
    char name[128];
    int pc;
    char **pnames;
    char **locals;
    int local_count;
    int ftmp_local;
    Node *body;
    int is_main;
} WasmBinFn;

static int WbbFindLocal(WasmBinFn *fn, const char *name) {
    if (!name) return -1;
    for (int i = 0; i < fn->pc; i++) {
        if (strcmp(fn->pnames[i], name) == 0) return i;
    }
    for (int i = 0; i < fn->local_count; i++) {
        if (strcmp(fn->locals[i], name) == 0) return fn->pc + i;
    }
    return -1;
}

static int WbbFindFunc(WasmBinFn *fns, int fn_count, const char *name) {
    if (!name) return -1;
    for (int i = 0; i < fn_count; i++) {
        if (strcmp(fns[i].name, name) == 0) return i;
    }
    return -1;
}

static void EmitWasmBinNodeLoop(WasmBinBuf *bb, Node *node, WasmBinFn *cur_fn, WasmBinFn *all_fns, int fn_count, int br_depth, int cont_depth) {
    if (!node || bb->failed) return;
    switch (node->type) {
    case NINT:
        WbbWriteByte(bb, 0x42); // i64.const
        WbbWriteI64(bb, (int64_t)node->ival);
        break;
    case NFLOAT:
        WbbWriteByte(bb, 0x44); // f64.const
        WbbWriteF64(bb, node->fval);
        WbbWriteByte(bb, 0xBD); // i64.reinterpret_f64 (canonical i64 stack slot)
        break;
    case NBOOL:
        WbbWriteByte(bb, 0x42); // i64.const
        WbbWriteI64(bb, node->ival ? 1 : 0);
        break;
    case NSTR:
    case NNULL:
        WbbWriteByte(bb, 0x42);
        WbbWriteI64(bb, 0);
        break;
    case NIDENT: {
        const char *id = node->sval ? node->sval : "v";
        int idx = WbbFindLocal(cur_fn, id);
        if (idx >= 0) {
            WbbWriteByte(bb, 0x20); // local.get
            WbbWriteU32(bb, (uint32_t)idx);
        } else {
            WbbWriteByte(bb, 0x42); // i64.const 0
            WbbWriteI64(bb, 0);
        }
        break;
    }
    case NVARDECL:
    case NCONSTDECL:
        if (node->decl.init) {
            EmitWasmBinNodeLoop(bb, node->decl.init, cur_fn, all_fns, fn_count, br_depth, cont_depth);
            int idx = WbbFindLocal(cur_fn, node->decl.name);
            if (idx >= 0) { WbbWriteByte(bb, 0x21); WbbWriteU32(bb, (uint32_t)idx); }
            else WbbWriteByte(bb, 0x1A);
        }
        break;
    case NASSIGN:
        if (node->assign.value) {
            EmitWasmBinNodeLoop(bb, node->assign.value, cur_fn, all_fns, fn_count, br_depth, cont_depth);
            int stored = 0;
            if (node->assign.target && node->assign.target->type == NIDENT) {
                const char *id = node->assign.target->sval ? node->assign.target->sval : "v";
                int idx = WbbFindLocal(cur_fn, id);
                if (idx >= 0) { WbbWriteByte(bb, 0x21); WbbWriteU32(bb, (uint32_t)idx); stored = 1; }
            }
            if (!stored) WbbWriteByte(bb, 0x1A);
        }
        break;
    case NUNOP:
        if (node->unop.operand) {
            const char *uop = node->unop.op ? node->unop.op : "";
            EmitWasmBinNodeLoop(bb, node->unop.operand, cur_fn, all_fns, fn_count, br_depth, cont_depth);
            if (strcmp(uop, "!") == 0) {
                WbbWriteByte(bb, 0x50); // i64.eqz
                WbbWriteByte(bb, 0xAD); // i64.extend_i32_u
            } else if (strcmp(uop, "-") == 0) {
                if (WasmExprIsFloat(node->unop.operand)) {
                    WbbWriteByte(bb, 0xBF); // f64.reinterpret_i64
                    WbbWriteByte(bb, 0x9A); // f64.neg
                    WbbWriteByte(bb, 0xBD); // i64.reinterpret_f64
                } else {
                    WbbWriteByte(bb, 0x21); WbbWriteU32(bb, (uint32_t)cur_fn->ftmp_local);
                    WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0);
                    WbbWriteByte(bb, 0x20); WbbWriteU32(bb, (uint32_t)cur_fn->ftmp_local);
                    WbbWriteByte(bb, 0x7D); // i64.sub
                }
            } else if (strcmp(uop, "~") == 0) {
                WbbWriteByte(bb, 0x42); WbbWriteI64(bb, -1);
                WbbWriteByte(bb, 0x85); // i64.xor
            }
        } else {
            WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0);
        }
        break;
    case NBINOP: {
        int lflt = WasmExprIsFloat(node->binop.left);
        int rflt = WasmExprIsFloat(node->binop.right);
        EmitWasmBinNodeLoop(bb, node->binop.left, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        EmitWasmBinNodeLoop(bb, node->binop.right, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        if (lflt || rflt) {
            WbbWriteByte(bb, 0x21); WbbWriteU32(bb, (uint32_t)cur_fn->ftmp_local);
            WbbWriteByte(bb, lflt ? 0xBF : 0xB9);
            WbbWriteByte(bb, 0x20); WbbWriteU32(bb, (uint32_t)cur_fn->ftmp_local);
            WbbWriteByte(bb, rflt ? 0xBF : 0xB9);
            if (strcmp(node->binop.op, "+") == 0) { WbbWriteByte(bb, 0xA0); WbbWriteByte(bb, 0xBD); }
            else if (strcmp(node->binop.op, "-") == 0) { WbbWriteByte(bb, 0xA1); WbbWriteByte(bb, 0xBD); }
            else if (strcmp(node->binop.op, "*") == 0) { WbbWriteByte(bb, 0xA2); WbbWriteByte(bb, 0xBD); }
            else if (strcmp(node->binop.op, "/") == 0) { WbbWriteByte(bb, 0xA3); WbbWriteByte(bb, 0xBD); }
            else if (strcmp(node->binop.op, "==") == 0) { WbbWriteByte(bb, 0x61); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "!=") == 0) { WbbWriteByte(bb, 0x62); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "<") == 0) { WbbWriteByte(bb, 0x63); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, ">") == 0) { WbbWriteByte(bb, 0x64); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "<=") == 0) { WbbWriteByte(bb, 0x65); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, ">=") == 0) { WbbWriteByte(bb, 0x66); WbbWriteByte(bb, 0xAD); }
            else { WbbWriteByte(bb, 0x1A); WbbWriteByte(bb, 0x1A); WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0); }
        } else {
            if (strcmp(node->binop.op, "+") == 0) WbbWriteByte(bb, 0x7C);
            else if (strcmp(node->binop.op, "-") == 0) WbbWriteByte(bb, 0x7D);
            else if (strcmp(node->binop.op, "*") == 0) WbbWriteByte(bb, 0x7E);
            else if (strcmp(node->binop.op, "/") == 0) WbbWriteByte(bb, 0x7F);
            else if (strcmp(node->binop.op, "%") == 0) WbbWriteByte(bb, 0x81);
            else if (strcmp(node->binop.op, "<") == 0) { WbbWriteByte(bb, 0x53); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "<=") == 0) { WbbWriteByte(bb, 0x57); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, ">") == 0) { WbbWriteByte(bb, 0x55); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, ">=") == 0) { WbbWriteByte(bb, 0x59); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "==") == 0) { WbbWriteByte(bb, 0x51); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "!=") == 0) { WbbWriteByte(bb, 0x52); WbbWriteByte(bb, 0xAD); }
            else if (strcmp(node->binop.op, "&") == 0) WbbWriteByte(bb, 0x83);
            else if (strcmp(node->binop.op, "|") == 0) WbbWriteByte(bb, 0x84);
            else if (strcmp(node->binop.op, "^") == 0) WbbWriteByte(bb, 0x85);
            else if (strcmp(node->binop.op, "<<") == 0) WbbWriteByte(bb, 0x86);
            else if (strcmp(node->binop.op, ">>") == 0) WbbWriteByte(bb, 0x87);
            else if (strcmp(node->binop.op, "&&") == 0) WbbWriteByte(bb, 0x83);
            else if (strcmp(node->binop.op, "||") == 0) WbbWriteByte(bb, 0x84);
            else { WbbWriteByte(bb, 0x1A); WbbWriteByte(bb, 0x1A); WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0); }
        }
        break;
    }
    case NTERNARY:
        EmitWasmBinNodeLoop(bb, node->ternary.cond, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0);
        WbbWriteByte(bb, 0x52); // i64.ne
        WbbWriteByte(bb, 0x04); WbbWriteByte(bb, 0x7E); // if (result i64)
        EmitWasmBinNodeLoop(bb, node->ternary.tval, cur_fn, all_fns, fn_count, br_depth + 1, cont_depth + 1);
        WbbWriteByte(bb, 0x05);
        EmitWasmBinNodeLoop(bb, node->ternary.fval, cur_fn, all_fns, fn_count, br_depth + 1, cont_depth + 1);
        WbbWriteByte(bb, 0x0B);
        break;
    case NIF:
        EmitWasmBinNodeLoop(bb, node->ifn.cond, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0);
        WbbWriteByte(bb, 0x52); // i64.ne
        WbbWriteByte(bb, 0x04); // if
        WbbWriteByte(bb, 0x40); // void block result (statements never leave values)
        if (node->ifn.then) EmitWasmBinNodeLoop(bb, node->ifn.then, cur_fn, all_fns, fn_count, br_depth + 1, cont_depth + 1);
        if (node->ifn.els) {
            WbbWriteByte(bb, 0x05);
            EmitWasmBinNodeLoop(bb, node->ifn.els, cur_fn, all_fns, fn_count, br_depth + 1, cont_depth + 1);
        }
        WbbWriteByte(bb, 0x0B); // end
        break;
    case NWHILE:
        WbbWriteByte(bb, 0x02); WbbWriteByte(bb, 0x40); // block
        WbbWriteByte(bb, 0x03); WbbWriteByte(bb, 0x40); // loop
        if (node->whilen.cond) {
            EmitWasmBinNodeLoop(bb, node->whilen.cond, cur_fn, all_fns, fn_count, 1, 0);
            WbbWriteByte(bb, 0x50); // i64.eqz
            WbbWriteByte(bb, 0x0D); WbbWriteU32(bb, 1); // br_if 1
        }
        if (node->whilen.body) EmitWasmBinNodeLoop(bb, node->whilen.body, cur_fn, all_fns, fn_count, 1, 0);
        WbbWriteByte(bb, 0x0C); WbbWriteU32(bb, 0); // br 0
        WbbWriteByte(bb, 0x0B); // end loop
        WbbWriteByte(bb, 0x0B); // end block
        break;
    case NFOR:
        if (node->forn.init) EmitWasmBinNodeLoop(bb, node->forn.init, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        WbbWriteByte(bb, 0x02); WbbWriteByte(bb, 0x40); // block
        WbbWriteByte(bb, 0x03); WbbWriteByte(bb, 0x40); // loop
        if (node->forn.cond) {
            EmitWasmBinNodeLoop(bb, node->forn.cond, cur_fn, all_fns, fn_count, 1, 0);
            WbbWriteByte(bb, 0x50); // i64.eqz
            WbbWriteByte(bb, 0x0D); WbbWriteU32(bb, 1); // br_if 1
        }
        if (node->forn.body) EmitWasmBinNodeLoop(bb, node->forn.body, cur_fn, all_fns, fn_count, 1, 0);
        if (node->forn.post) {
            NType pt = node->forn.post->type;
            EmitWasmBinNodeLoop(bb, node->forn.post, cur_fn, all_fns, fn_count, br_depth, cont_depth);
            if (pt != NASSIGN && pt != NVARDECL && pt != NCONSTDECL) {
                WbbWriteByte(bb, 0x1A); // drop
            }
        }
        WbbWriteByte(bb, 0x0C); WbbWriteU32(bb, 0); // br 0
        WbbWriteByte(bb, 0x0B); // end loop
        WbbWriteByte(bb, 0x0B); // end block
        break;
    case NBREAK:
        if (br_depth >= 0) { WbbWriteByte(bb, 0x0C); WbbWriteU32(bb, (uint32_t)br_depth); }
        break;
    case NCONTINUE:
        if (cont_depth >= 0) { WbbWriteByte(bb, 0x0C); WbbWriteU32(bb, (uint32_t)cont_depth); }
        break;
    case NUNSAFE:
        if (node->single.expr) EmitWasmBinNodeLoop(bb, node->single.expr, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        break;
    case NREGION:
        if (node->region.body) EmitWasmBinNodeLoop(bb, node->region.body, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        break;
    case NATOMIC:
        if (node->atomicn.body) EmitWasmBinNodeLoop(bb, node->atomicn.body, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        break;
    case NTHROW:
        WbbWriteByte(bb, 0x00); // unreachable
        break;
    case NCALL: {
        for (int i = 0; i < node->call.argc; i++) {
            EmitWasmBinNodeLoop(bb, node->call.args[i], cur_fn, all_fns, fn_count, br_depth, cont_depth);
        }
        const char *target_name = NULL;
        if (node->call.callee && node->call.callee->type == NIDENT) {
            target_name = node->call.callee->decl.name ? node->call.callee->decl.name : node->call.callee->sval;
        }
        int fidx = WbbFindFunc(all_fns, fn_count, target_name);
        if (fidx >= 0) {
            WbbWriteByte(bb, 0x10); // call
            WbbWriteU32(bb, (uint32_t)fidx);
        } else {
            for (int i = 0; i < node->call.argc; i++) WbbWriteByte(bb, 0x1A);
            WbbWriteByte(bb, 0x42); // i64.const 0
            WbbWriteI64(bb, 0);
        }
        break;
    }
    case NRETURN:
        if (node->single.expr) EmitWasmBinNodeLoop(bb, node->single.expr, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        else if (node->binop.left) EmitWasmBinNodeLoop(bb, node->binop.left, cur_fn, all_fns, fn_count, br_depth, cont_depth);
        else { WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0); }
        WbbWriteByte(bb, 0x0F); // return
        break;
    case NEXPRSTMT:
        if (node->single.expr) {
            NType et = node->single.expr->type;
            EmitWasmBinNodeLoop(bb, node->single.expr, cur_fn, all_fns, fn_count, br_depth, cont_depth);
            if (et != NASSIGN && et != NVARDECL && et != NCONSTDECL &&
                et != NIF && et != NWHILE && et != NFOR && et != NBLOCK &&
                et != NBREAK && et != NCONTINUE && et != NUNSAFE && et != NATOMIC && et != NREGION) {
                WbbWriteByte(bb, 0x1A); // drop
            }
        }
        break;
    case NBLOCK:
    case NPROGRAM:
        for (int i = 0; i < node->block.count; i++) {
            if (node->block.stmts[i] && node->block.stmts[i]->type != NFNDECL) {
                EmitWasmBinNodeLoop(bb, node->block.stmts[i], cur_fn, all_fns, fn_count, br_depth, cont_depth);
            }
        }
        break;
    default:
        break;
    }
}

static void EmitWasmBinNode(WasmBinBuf *bb, Node *node, WasmBinFn *cur_fn, WasmBinFn *all_fns, int fn_count) {
    EmitWasmBinNodeLoop(bb, node, cur_fn, all_fns, fn_count, -1, -1);
}

static int EmitWasmBinaryModule(Compiler *comp, Node *ast_root, const char *out_filepath) {
    (void)comp;
    FILE *f = fopen(out_filepath, "wb");
    if (!f) return 0;

    // Magic number: \0asm
    const uint8_t magic[4] = { 0x00, 0x61, 0x73, 0x6D };
    fwrite(magic, 1, 4, f);
    // Version: 1
    const uint8_t ver[4] = { 0x01, 0x00, 0x00, 0x00 };
    fwrite(ver, 1, 4, f);

    // Collect functions dynamically
    int fn_cap = 32, fn_count = 0, bin_ok = 1;
    WasmBinFn *fns = (WasmBinFn *)calloc((size_t)fn_cap, sizeof(WasmBinFn));
    if (!fns) { fclose(f); return 0; }

    int has_main_stmts = 0;
    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count; i++) {
            if (ast_root->block.stmts[i]->type != NFNDECL) has_main_stmts++;
        }
    }

    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count; i++) {
            Node *st = ast_root->block.stmts[i];
            if (st->type == NFNDECL && st->fn.name) {
                if (fn_count >= fn_cap) {
                    int nc = fn_cap * 2;
                    WasmBinFn *nf = (WasmBinFn *)realloc(fns, (size_t)nc * sizeof(WasmBinFn));
                    if (!nf) { bin_ok = 0; break; }
                    memset(nf + fn_cap, 0, (size_t)(nc - fn_cap) * sizeof(WasmBinFn));
                    fns = nf; fn_cap = nc;
                }
                WasmBinFn *wfn = &fns[fn_count++];
                snprintf(wfn->name, sizeof(wfn->name), "%s", st->fn.name);
                wfn->pc = st->fn.pc;
                wfn->pnames = st->fn.pnames;
                WasmNameVec lv = {NULL, 0, 0, 0};
                CollectWasmLocalsDyn(st->fn.body, &lv);
                wfn->locals = lv.items;
                wfn->local_count = 0;
                for (int l = 0; l < lv.count; l++) {
                    int is_param = 0;
                    for (int p = 0; p < st->fn.pc; p++) {
                        if (strcmp(st->fn.pnames[p], lv.items[l]) == 0) { is_param = 1; break; }
                    }
                    if (!is_param) lv.items[wfn->local_count++] = lv.items[l];
                }
                wfn->ftmp_local = wfn->pc + wfn->local_count;
                wfn->body = st->fn.body;
                wfn->is_main = 0;
                if (lv.failed) bin_ok = 0;
            }
        }
    }

    if (has_main_stmts && bin_ok) {
        if (fn_count >= fn_cap) {
            int nc = fn_cap * 2;
            WasmBinFn *nf = (WasmBinFn *)realloc(fns, (size_t)nc * sizeof(WasmBinFn));
            if (!nf) bin_ok = 0;
            else { memset(nf + fn_cap, 0, (size_t)(nc - fn_cap) * sizeof(WasmBinFn)); fns = nf; fn_cap = nc; }
        }
        if (bin_ok) {
            WasmBinFn *wfn = &fns[fn_count++];
            snprintf(wfn->name, sizeof(wfn->name), "main");
            wfn->pc = 0;
            WasmNameVec lv = {NULL, 0, 0, 0};
            CollectWasmLocalsDyn(ast_root, &lv);
            wfn->locals = lv.items;
            wfn->local_count = lv.count;
            wfn->ftmp_local = lv.count;
            wfn->body = ast_root;
            wfn->is_main = 1;
            if (lv.failed) bin_ok = 0;
        }
    }

    if (!bin_ok) {
        for (int i = 0; i < fn_count; i++) free(fns[i].locals);
        free(fns); fclose(f); return 0;
    }

    // Section 1: Type Section
    WasmBinBuf type_sec;
    WbbInit(&type_sec);
    WbbWriteU32(&type_sec, (uint32_t)fn_count);
    for (int i = 0; i < fn_count; i++) {
        WbbWriteByte(&type_sec, 0x60); // func type
        WbbWriteU32(&type_sec, (uint32_t)fns[i].pc);
        for (int p = 0; p < fns[i].pc; p++) {
            WbbWriteByte(&type_sec, 0x7E); // i64
        }
        WbbWriteU32(&type_sec, 1); // 1 result
        WbbWriteByte(&type_sec, 0x7E); // i64
    }
    if (type_sec.failed) bin_ok = 0;
    WbbWriteSection(f, 1, &type_sec);
    WbbFree(&type_sec);

    // Section 3: Function Section
    WasmBinBuf func_sec;
    WbbInit(&func_sec);
    WbbWriteU32(&func_sec, (uint32_t)fn_count);
    for (int i = 0; i < fn_count; i++) {
        WbbWriteU32(&func_sec, (uint32_t)i); // type index i
    }
    if (func_sec.failed) bin_ok = 0;
    WbbWriteSection(f, 3, &func_sec);
    WbbFree(&func_sec);

    // Section 5: Memory Section
    WasmBinBuf mem_sec;
    WbbInit(&mem_sec);
    WbbWriteU32(&mem_sec, 1); // 1 memory
    WbbWriteByte(&mem_sec, 0x00); // min only
    WbbWriteU32(&mem_sec, 1); // min 1 page
    if (mem_sec.failed) bin_ok = 0;
    WbbWriteSection(f, 5, &mem_sec);
    WbbFree(&mem_sec);

    // Section 7: Export Section
    WasmBinBuf exp_sec;
    WbbInit(&exp_sec);
    WbbWriteU32(&exp_sec, (uint32_t)(fn_count + 1)); // fns + memory
    for (int i = 0; i < fn_count; i++) {
        WbbWriteString(&exp_sec, fns[i].name);
        WbbWriteByte(&exp_sec, 0x00); // func
        WbbWriteU32(&exp_sec, (uint32_t)i);
    }
    WbbWriteString(&exp_sec, "memory");
    WbbWriteByte(&exp_sec, 0x02); // memory
    WbbWriteU32(&exp_sec, 0);
    if (exp_sec.failed) bin_ok = 0;
    WbbWriteSection(f, 7, &exp_sec);
    WbbFree(&exp_sec);

    // Section 10: Code Section
    WasmBinBuf code_sec;
    WbbInit(&code_sec);
    WbbWriteU32(&code_sec, (uint32_t)fn_count);
    for (int i = 0; i < fn_count; i++) {
        WasmBinBuf body;
        WbbInit(&body);
        WbbWriteU32(&body, 1); // 1 i64 local group (locals + $__itmp scratch)
        WbbWriteU32(&body, (uint32_t)(fns[i].local_count + 1));
        WbbWriteByte(&body, 0x7E); // i64
        if (fns[i].body) {
            EmitWasmBinNode(&body, fns[i].body, &fns[i], fns, fn_count);
        }
        WbbWriteByte(&body, 0x42); // i64.const 0
        WbbWriteI64(&body, 0);
        WbbWriteByte(&body, 0x0B); // end
        if (body.failed) bin_ok = 0;
        WbbWriteU32(&code_sec, (uint32_t)body.size);
        WbbWriteBytes(&code_sec, body.data, body.size);
        WbbFree(&body);
    }
    if (code_sec.failed) bin_ok = 0;
    WbbWriteSection(f, 10, &code_sec);
    WbbFree(&code_sec);

    // Section 0: Custom Section for WebAssembly Component Model & WASI Preview 2 WIT Metadata
    WasmBinBuf custom_sec;
    WbbInit(&custom_sec);
    WbbWriteString(&custom_sec, "component-type:wit");
    char wit_desc[1024];
    snprintf(wit_desc, sizeof(wit_desc), "package aks:component@0.2.0;\nworld component-target {\n  import wasi:cli/environment@0.2.0;\n  import wasi:io/streams@0.2.0;\n");
    for (int i = 0; i < fn_count; i++) {
        if (fns[i].name[0] != '\0' && strcmp(fns[i].name, "memory") != 0) {
            char fnbuf[128];
            snprintf(fnbuf, sizeof(fnbuf), "  export %.96s: func() -> s64;\n", fns[i].name);
            strncat(wit_desc, fnbuf, sizeof(wit_desc) - strlen(wit_desc) - 1);
        }
    }
    strncat(wit_desc, "}\n", sizeof(wit_desc) - strlen(wit_desc) - 1);
    WbbWriteBytes(&custom_sec, (const uint8_t *)wit_desc, strlen(wit_desc));
    if (custom_sec.failed) bin_ok = 0;
    WbbWriteSection(f, 0, &custom_sec);
    WbbFree(&custom_sec);

    for (int i = 0; i < fn_count; i++) free(fns[i].locals);
    free(fns);
    if (fclose(f) != 0) bin_ok = 0;
    return bin_ok ? 1 : 0;
}

static const MIRFunc *WasmFindMIRFunc(const MIRModule *mir, const char *name) {
    if (!mir || !name) return NULL;
    for (int i = 0; i < mir->func_count; i++) {
        if (mir->funcs[i].name && strcmp(mir->funcs[i].name, name) == 0) {
            return &mir->funcs[i];
        }
    }
    return NULL;
}

static int WasmIsSupportedMIRTy(MIRTypeKind k, int allow_void) {
    if (k == MIR_TY_VOID) return allow_void;
    return k == MIR_TY_I1 || k == MIR_TY_I32 || k == MIR_TY_I64 || k == MIR_TY_F64 ||
           k == MIR_TY_STR || k == MIR_TY_PTR || k == MIR_TY_ARRAY || k == MIR_TY_STRUCT;
}

static const char *WasmTyFromMIR(MIRTypeKind k) {
    return (k == MIR_TY_F64) ? "f64" : "i64";
}

static int WasmCanEmitMIRFunc(const MIRFunc *fn) {
    if (!fn || fn->unsupported_nodes || fn->block_count <= 0) return 0;
    if (!WasmIsSupportedMIRTy(fn->ret_ty.kind, 1)) return 0;
    for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
        if (!WasmIsSupportedMIRTy(fn->locals[p].ty.kind, 0)) return 0;
    }
    if (!MIRValidateBackendFunc(fn)) return 0;
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (!WasmIsSupportedMIRTy(in->ty.kind, 1)) return 0;
            if (in->op == MIR_HANDLE || in->op == MIR_SPAWN ||
                in->op == MIR_AWAIT || in->op == MIR_PERFORM ||
                in->op == MIR_RESUME ||
                (in->op == MIR_CLOSURE && in->argc > 0) ||
                (in->op == MIR_CALL_INDIRECT && in->argc > 4)) {
                return 0;
            }
        }
    }
    return 1;
}

typedef struct {
    FILE *f;
} WasmPhiEmitCtx;

static void WasmEmitPhiCb(void *raw, MIRTypeKind ty, int dst, int src) {
    (void)ty;
    WasmPhiEmitCtx *pc = (WasmPhiEmitCtx *)raw;
    fprintf(pc->f, "      local.get $v%d\n      local.set $v%d\n", src, dst);
}

static void EmitWasmMIRPhiCopies(FILE *f, const MIRFunc *fn, int from_bb, int to_bb) {
    WasmPhiEmitCtx pc = { f };
    MIRForEachPhiCopyOnEdge(fn, from_bb, to_bb, WasmEmitPhiCb, &pc);
}

static void EmitWasmMIRCastVal(FILE *f, int vreg, MIRTypeKind from_k, MIRTypeKind to_k) {
    fprintf(f, "      local.get $v%d\n", vreg);
    if (from_k == MIR_TY_F64 && to_k != MIR_TY_F64) {
        fprintf(f, "      i64.trunc_f64_s\n");
    } else if (from_k != MIR_TY_F64 && to_k == MIR_TY_F64) {
        fprintf(f, "      f64.convert_i64_s\n");
    }
}

static void EmitWasmMIRFunc(FILE *f, const MIRFunc *fn, char **table_fns, int table_count) {
    int nv = fn->next_vreg > 0 ? fn->next_vreg : 1;
    MIRTypeKind *vty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    MIRTypeKind *alloc_ty = (MIRTypeKind *)calloc((size_t)nv, sizeof(MIRTypeKind));
    uint8_t *is_addr = (uint8_t *)calloc((size_t)nv, sizeof(uint8_t));
    if (!vty || !alloc_ty || !is_addr) { free(vty); free(alloc_ty); free(is_addr); return; }
    for (int v = 0; v < nv; v++) { vty[v] = MIR_TY_I64; alloc_ty[v] = MIR_TY_I64; }
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op != MIR_NOP && in->dst >= 0 && in->dst < nv) {
                MIRTypeKind k = (in->ty.kind == MIR_TY_VOID) ? MIR_TY_I64 : in->ty.kind;
                vty[in->dst] = k;
                if (in->op == MIR_ALLOCA) alloc_ty[in->dst] = k;
            }
            if (in->op == MIR_ADDR_OF && in->lhs >= 0 && in->lhs < nv) {
                is_addr[in->lhs] = 1;
            }
        }
    }

    fprintf(f, "  ;; aksmir-lowered function\n");
    fprintf(f, "  (func $%s (export \"%s\")", fn->name, fn->name);
    for (int p = 0; p < fn->param_count && p < fn->local_count; p++) {
        fprintf(f, " (param $p%d %s)", p, WasmTyFromMIR(fn->locals[p].ty.kind));
    }
    const char *ret_wt = (fn->ret_ty.kind == MIR_TY_F64) ? "f64" :
                         (fn->ret_ty.kind == MIR_TY_VOID) ? NULL : "i64";
    if (ret_wt) fprintf(f, " (result %s)\n", ret_wt);
    else fprintf(f, "\n");

    if (fn->block_count > 1) {
        fprintf(f, "    (local $__pc i32)\n");
    }
    fprintf(f, "    (local $__ptr i64)\n");
    for (int v = 0; v < fn->next_vreg; v++) {
        fprintf(f, "    (local $v%d %s)\n", v, WasmTyFromMIR(vty[v]));
    }

    int multi = (fn->block_count > 1);
    if (multi) {
        fprintf(f, "    i32.const 0\n    local.set $__pc\n");
        fprintf(f, "    (block $__exit\n      (loop $__disp\n");
        for (int b = fn->block_count - 1; b >= 0; b--) {
            fprintf(f, "        (block $__bb%d\n", b);
        }
        fprintf(f, "          local.get $__pc\n          br_table");
        for (int b = 0; b < fn->block_count; b++) fprintf(f, " $__bb%d", b);
        fprintf(f, " $__exit\n");
    }

    int param_idx = 0;
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        if (multi) fprintf(f, "        ) ;; bb%d\n", b);
        int has_term = 0;
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (in->op == MIR_NOP || in->op == MIR_PHI) continue;
            MIRTypeKind dk = (in->dst >= 0 && in->dst < nv) ? vty[in->dst] : MIR_TY_I64;
            switch (in->op) {
                case MIR_CONST_INT:
                    if (dk == MIR_TY_F64) {
                        fprintf(f, "      f64.const %g\n      local.set $v%d\n", (double)in->ival, in->dst);
                    } else {
                        fprintf(f, "      i64.const %lld\n      local.set $v%d\n", (long long)in->ival, in->dst);
                    }
                    break;
                case MIR_CONST_FLOAT:
                    fprintf(f, "      f64.const %.17g\n      local.set $v%d\n", in->fval, in->dst);
                    break;
                case MIR_CONST_BOOL:
                    fprintf(f, "      i64.const %d\n      local.set $v%d\n", in->ival ? 1 : 0, in->dst);
                    break;
                case MIR_CONST_STR:
                case MIR_CONST_NULL:
                    fprintf(f, "      i64.const 0\n      local.set $v%d\n", in->dst);
                    break;
                case MIR_ALLOCA:
                    if (is_addr[in->dst]) {
                        fprintf(f, "      global.get $__aks_hp\n      local.tee $v%d\n      i64.const 8\n      i64.add\n      global.set $__aks_hp\n",
                                in->dst);
                        if (b == 0 && param_idx < fn->param_count) {
                            fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n      local.get $p%d\n      i64.store\n",
                                    in->dst, param_idx);
                            param_idx++;
                        }
                    } else if (b == 0 && param_idx < fn->param_count) {
                        fprintf(f, "      local.get $p%d\n      local.set $v%d\n", param_idx, in->dst);
                        param_idx++;
                    }
                    break;
                case MIR_LOAD:
                    if (in->lhs >= 0 && in->lhs < nv && is_addr[in->lhs]) {
                        fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n", in->lhs);
                        if (dk == MIR_TY_F64) fprintf(f, "      f64.load\n      local.set $v%d\n", in->dst);
                        else fprintf(f, "      i64.load\n      local.set $v%d\n", in->dst);
                    } else {
                        fprintf(f, "      local.get $v%d\n      local.set $v%d\n", in->lhs, in->dst);
                    }
                    break;
                case MIR_STORE:
                    if (in->lhs >= 0 && in->lhs < nv && is_addr[in->lhs]) {
                        fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n", in->lhs);
                        EmitWasmMIRCastVal(f, in->rhs, (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64,
                                           alloc_ty[in->lhs]);
                        if (alloc_ty[in->lhs] == MIR_TY_F64) fprintf(f, "      f64.store\n");
                        else fprintf(f, "      i64.store\n");
                    } else {
                        EmitWasmMIRCastVal(f, in->rhs, (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64,
                                           alloc_ty[in->lhs]);
                        fprintf(f, "      local.set $v%d\n", in->lhs);
                    }
                    break;
                case MIR_ADDR_OF:
                    fprintf(f, "      local.get $v%d\n      local.set $v%d\n", in->lhs, in->dst);
                    break;
                case MIR_PTR_LOAD:
                    fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n", in->lhs);
                    if (dk == MIR_TY_F64) fprintf(f, "      f64.load\n      local.set $v%d\n", in->dst);
                    else fprintf(f, "      i64.load\n      local.set $v%d\n", in->dst);
                    break;
                case MIR_PTR_STORE: {
                    MIRTypeKind vk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n      local.get $v%d\n", in->lhs, in->rhs);
                    if (vk == MIR_TY_F64) fprintf(f, "      f64.store\n");
                    else fprintf(f, "      i64.store\n");
                    break;
                }
                case MIR_STRUCT_INIT:
                case MIR_ARRAY_INIT: {
                    int nslots = in->argc > 0 ? in->argc : 1;
                    fprintf(f, "      global.get $__aks_hp\n      local.tee $__ptr\n      i64.const %d\n      i64.add\n      global.set $__aks_hp\n",
                            nslots * 8);
                    for (int a = 0; a < in->argc; a++) {
                        int av = in->args[a];
                        MIRTypeKind ak = (av >= 0 && av < nv) ? vty[av] : MIR_TY_I64;
                        fprintf(f, "      local.get $__ptr\n      i32.wrap_i64\n");
                        if (ak == MIR_TY_F64) {
                            fprintf(f, "      local.get $v%d\n      f64.store offset=%d\n", av, a * 8);
                        } else {
                            fprintf(f, "      local.get $v%d\n      i64.store offset=%d\n", av, a * 8);
                        }
                    }
                    fprintf(f, "      local.get $__ptr\n      local.set $v%d\n", in->dst);
                    break;
                }
                case MIR_GEP_FIELD:
                    fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n", in->lhs);
                    if (dk == MIR_TY_F64) {
                        fprintf(f, "      f64.load offset=%lld\n      local.set $v%d\n", (long long)in->ival * 8LL, in->dst);
                    } else {
                        fprintf(f, "      i64.load offset=%lld\n      local.set $v%d\n", (long long)in->ival * 8LL, in->dst);
                    }
                    break;
                case MIR_FIELD_STORE: {
                    MIRTypeKind vk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n      local.get $v%d\n", in->lhs, in->rhs);
                    if (vk == MIR_TY_F64) {
                        fprintf(f, "      f64.store offset=%lld\n", (long long)in->ival * 8LL);
                    } else {
                        fprintf(f, "      i64.store offset=%lld\n", (long long)in->ival * 8LL);
                    }
                    break;
                }
                case MIR_GEP_INDEX:
                    fprintf(f, "      local.get $v%d\n      local.get $v%d\n      i64.const 8\n      i64.mul\n      i64.add\n      i32.wrap_i64\n",
                            in->lhs, in->rhs);
                    if (dk == MIR_TY_F64) {
                        fprintf(f, "      f64.load\n      local.set $v%d\n", in->dst);
                    } else {
                        fprintf(f, "      i64.load\n      local.set $v%d\n", in->dst);
                    }
                    break;
                case MIR_INDEX_STORE: {
                    MIRTypeKind vk = (in->val >= 0 && in->val < nv) ? vty[in->val] : MIR_TY_I64;
                    fprintf(f, "      local.get $v%d\n      local.get $v%d\n      i64.const 8\n      i64.mul\n      i64.add\n      i32.wrap_i64\n      local.get $v%d\n",
                            in->lhs, in->rhs, in->val);
                    if (vk == MIR_TY_F64) fprintf(f, "      f64.store\n");
                    else fprintf(f, "      i64.store\n");
                    break;
                }
                case MIR_ADD: case MIR_SUB: case MIR_MUL: case MIR_DIV: case MIR_MOD: {
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    int is_fp = (dk == MIR_TY_F64 || lk == MIR_TY_F64 || rk == MIR_TY_F64);
                    if (is_fp && in->op != MIR_MOD) {
                        const char *fop = (in->op == MIR_ADD) ? "f64.add" :
                                          (in->op == MIR_SUB) ? "f64.sub" :
                                          (in->op == MIR_MUL) ? "f64.mul" : "f64.div";
                        EmitWasmMIRCastVal(f, in->lhs, lk, MIR_TY_F64);
                        EmitWasmMIRCastVal(f, in->rhs, rk, MIR_TY_F64);
                        fprintf(f, "      %s\n", fop);
                        if (dk != MIR_TY_F64) fprintf(f, "      i64.trunc_f64_s\n");
                        fprintf(f, "      local.set $v%d\n", in->dst);
                    } else {
                        const char *wop = (in->op == MIR_ADD) ? "i64.add" :
                                          (in->op == MIR_SUB) ? "i64.sub" :
                                          (in->op == MIR_MUL) ? "i64.mul" :
                                          (in->op == MIR_DIV) ? "i64.div_s" : "i64.rem_s";
                        EmitWasmMIRCastVal(f, in->lhs, lk, MIR_TY_I64);
                        EmitWasmMIRCastVal(f, in->rhs, rk, MIR_TY_I64);
                        fprintf(f, "      %s\n      local.set $v%d\n", wop, in->dst);
                    }
                    break;
                }
                case MIR_SHL: case MIR_SHR: case MIR_AND: case MIR_OR: case MIR_XOR: {
                    const char *bop = (in->op == MIR_SHL) ? "i64.shl" : (in->op == MIR_SHR) ? "i64.shr_s" :
                                      (in->op == MIR_AND) ? "i64.and" : (in->op == MIR_OR) ? "i64.or" : "i64.xor";
                    fprintf(f, "      local.get $v%d\n      local.get $v%d\n      %s\n      local.set $v%d\n",
                            in->lhs, in->rhs, bop, in->dst);
                    break;
                }
                case MIR_LOG_AND: case MIR_LOG_OR:
                    fprintf(f, "      local.get $v%d\n      i64.const 0\n      i64.ne\n"
                               "      local.get $v%d\n      i64.const 0\n      i64.ne\n"
                               "      %s\n      i64.extend_i32_u\n      local.set $v%d\n",
                            in->lhs, in->rhs, (in->op == MIR_LOG_AND) ? "i32.and" : "i32.or", in->dst);
                    break;
                case MIR_NEG:
                    if (dk == MIR_TY_F64) {
                        fprintf(f, "      local.get $v%d\n      f64.neg\n      local.set $v%d\n", in->lhs, in->dst);
                    } else {
                        fprintf(f, "      i64.const 0\n      local.get $v%d\n      i64.sub\n      local.set $v%d\n",
                                in->lhs, in->dst);
                    }
                    break;
                case MIR_NOT:
                    fprintf(f, "      local.get $v%d\n      i64.eqz\n      i64.extend_i32_u\n      local.set $v%d\n",
                            in->lhs, in->dst);
                    break;
                case MIR_BITNOT:
                    fprintf(f, "      local.get $v%d\n      i64.const -1\n      i64.xor\n      local.set $v%d\n",
                            in->lhs, in->dst);
                    break;
                case MIR_EQ: case MIR_NEQ: case MIR_LT: case MIR_GT: case MIR_LTE: case MIR_GTE: {
                    MIRTypeKind lk = (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64;
                    MIRTypeKind rk = (in->rhs >= 0 && in->rhs < nv) ? vty[in->rhs] : MIR_TY_I64;
                    if (lk == MIR_TY_F64 || rk == MIR_TY_F64) {
                        const char *fcop = (in->op == MIR_EQ) ? "f64.eq" : (in->op == MIR_NEQ) ? "f64.ne" :
                                           (in->op == MIR_LT) ? "f64.lt" : (in->op == MIR_GT) ? "f64.gt" :
                                           (in->op == MIR_LTE) ? "f64.le" : "f64.ge";
                        EmitWasmMIRCastVal(f, in->lhs, lk, MIR_TY_F64);
                        EmitWasmMIRCastVal(f, in->rhs, rk, MIR_TY_F64);
                        fprintf(f, "      %s\n      i64.extend_i32_u\n      local.set $v%d\n", fcop, in->dst);
                    } else {
                        const char *icop = (in->op == MIR_EQ) ? "i64.eq" : (in->op == MIR_NEQ) ? "i64.ne" :
                                           (in->op == MIR_LT) ? "i64.lt_s" : (in->op == MIR_GT) ? "i64.gt_s" :
                                           (in->op == MIR_LTE) ? "i64.le_s" : "i64.ge_s";
                        fprintf(f, "      local.get $v%d\n      local.get $v%d\n      %s\n      i64.extend_i32_u\n      local.set $v%d\n",
                                in->lhs, in->rhs, icop, in->dst);
                    }
                    break;
                }
                case MIR_CAST:
                    EmitWasmMIRCastVal(f, in->lhs, (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64, dk);
                    fprintf(f, "      local.set $v%d\n", in->dst);
                    break;
                case MIR_CLOSURE: {
                    int tidx = 0;
                    if (in->sval && table_fns) {
                        for (int t = 0; t < table_count; t++) {
                            if (table_fns[t] && strcmp(table_fns[t], in->sval) == 0) { tidx = t; break; }
                        }
                    }
                    fprintf(f, "      i64.const %d\n      local.set $v%d\n", tidx, in->dst);
                    break;
                }
                case MIR_CALL_INDIRECT: {
                    int ac = in->argc <= 4 ? in->argc : 4;
                    for (int a = 0; a < ac; a++) {
                        fprintf(f, "      local.get $v%d\n", in->args[a]);
                    }
                    fprintf(f, "      local.get $v%d\n      i32.wrap_i64\n      call_indirect (type $mir_fn_%d)\n",
                            in->lhs, ac);
                    if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
                        fprintf(f, "      local.set $v%d\n", in->dst);
                    } else {
                        fprintf(f, "      drop\n");
                    }
                    break;
                }
                case MIR_ASSUME:
                    break;
                case MIR_PRINT:
                case MIR_HANDLE:
                case MIR_SPAWN:
                case MIR_AWAIT:
                case MIR_PERFORM:
                case MIR_RESUME:
                    if (in->op != MIR_PRINT) {
                        fprintf(stderr, "WASM error: unsupported runtime op %d in '%s'\n",
                                (int)in->op, fn->name ? fn->name : "fn");
                    }
                    if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
                        if (in->op == MIR_RESUME && in->lhs >= 0) {
                            fprintf(f, "      local.get $v%d\n      local.set $v%d\n", in->lhs, in->dst);
                        } else {
                            fprintf(f, "      i64.const 0\n      local.set $v%d\n", in->dst);
                        }
                    }
                    break;
                case MIR_THROW:
                    fprintf(f, "      unreachable\n");
                    has_term = 1;
                    break;
                case MIR_CALL:
                    for (int a = 0; a < in->argc; a++) {
                        fprintf(f, "      local.get $v%d\n", in->args[a]);
                    }
                    fprintf(f, "      call $%s\n", in->sval ? in->sval : "anon");
                    if (in->dst >= 0 && in->ty.kind != MIR_TY_VOID) {
                        fprintf(f, "      local.set $v%d\n", in->dst);
                    } else if (in->ty.kind != MIR_TY_VOID) {
                        fprintf(f, "      drop\n");
                    }
                    break;
                case MIR_BR:
                    if (multi) {
                        EmitWasmMIRPhiCopies(f, fn, b, in->target_bb);
                        fprintf(f, "      i32.const %d\n      local.set $__pc\n      br $__disp\n", in->target_bb);
                    }
                    has_term = 1;
                    break;
                case MIR_CONDBR:
                    if (multi) {
                        fprintf(f, "      local.get $v%d\n      i64.const 0\n      i64.ne\n      if\n", in->cond);
                        EmitWasmMIRPhiCopies(f, fn, b, in->target_bb);
                        fprintf(f, "        i32.const %d\n        local.set $__pc\n        br $__disp\n      else\n", in->target_bb);
                        EmitWasmMIRPhiCopies(f, fn, b, in->else_bb);
                        fprintf(f, "        i32.const %d\n        local.set $__pc\n        br $__disp\n      end\n", in->else_bb);
                    }
                    has_term = 1;
                    break;
                case MIR_RET:
                    if (ret_wt) {
                        if (in->lhs >= 0) {
                            EmitWasmMIRCastVal(f, in->lhs, (in->lhs >= 0 && in->lhs < nv) ? vty[in->lhs] : MIR_TY_I64, fn->ret_ty.kind);
                        } else {
                            fprintf(f, "      %s.const 0\n", ret_wt);
                        }
                    }
                    fprintf(f, "      return\n");
                    has_term = 1;
                    break;
                default:
                    break;
            }
        }
        if (multi && !has_term) {
            if (b + 1 < fn->block_count) {
                fprintf(f, "      i32.const %d\n      local.set $__pc\n      br $__disp\n", b + 1);
            } else {
                if (ret_wt) fprintf(f, "      %s.const 0\n", ret_wt);
                fprintf(f, "      return\n");
            }
        }
    }
    if (multi) {
        fprintf(f, "      )\n    )\n");
    }
    if (ret_wt) fprintf(f, "    %s.const 0\n", ret_wt);
    fprintf(f, "  )\n");
    free(vty);
    free(alloc_ty);
    free(is_addr);
}

static int WasmIsDeclNode(const Node *st) {
    if (!st) return 1;
    switch (st->type) {
        case NFNDECL: case NGPUFN: case NSTRUCTDECL: case NENUMDECL:
        case NEFFECTDECL: case NINTERFACEDECL: case NTYPEALIAS:
        case NACTORDECL: case NMACRODECL: case NIMPORT: case NSTATIC_ATTR:
            return 1;
        default:
            return 0;
    }
}

int EmitWasmModule(Compiler *comp, Node *ast_root, const char *out_filepath) {
    if (!out_filepath) return 0;
    size_t outlen = strlen(out_filepath);
    if (outlen >= 5 && (strcmp(out_filepath + outlen - 5, ".wasm") == 0 ||
                        strcmp(out_filepath + outlen - 5, ".WASM") == 0)) {
        return EmitWasmBinaryModule(comp, ast_root, out_filepath);
    }
    FILE *f = fopen(out_filepath, "w");
    if (!f) return 0;

    WasmCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.comp = comp;
    ctx.out = f;

    MIRModule *mir = MIRLowerProgram(ast_root, NULL);
    MIRInlineSmallLeafFuncs(mir);
    MIRPromoteMemToReg(mir);
    MIRLoopInvariantHoist(mir);
    MIRGvn(mir);
    MIRStrengthReduce(mir);
    MIRConstFoldAndDCE(mir);
    MIRVerify(mir, stderr);
    fprintf(f, ";; WebAssembly Text Format (WAT) emitted by AKS WebAssembly Backend\n");
    fprintf(f, ";; aksmir SSA pre-pass: %d function(s)\n", mir ? mir->func_count : 0);
    fprintf(f, "(module\n");
    fprintf(f, "  (memory (export \"memory\") 1)\n");
    fprintf(f, "  (global $__aks_hp (mut i64) (i64.const 1024))\n");

    int has_main_stmts = 0;
    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count; i++) {
            if (!WasmIsDeclNode(ast_root->block.stmts[i])) {
                has_main_stmts++;
            }
        }
    }

    char *reachable_fns[128];
    int reachable_count = 0;

    if (has_main_stmts > 0 && ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        // Collect calls from top-level main statements
        for (int i = 0; i < ast_root->block.count; i++) {
            if (!WasmIsDeclNode(ast_root->block.stmts[i])) {
                CollectWasmCalls(ast_root->block.stmts[i], reachable_fns, &reachable_count, 128);
            }
        }

        // Transitive closure: reach all functions called directly or indirectly
        int changed = 1;
        while (changed) {
            changed = 0;
            int prev_count = reachable_count;
            for (int i = 0; i < ast_root->block.count; i++) {
                Node *st = ast_root->block.stmts[i];
                if (st->type == NFNDECL && st->fn.name) {
                    int is_reach = 0;
                    for (int r = 0; r < reachable_count; r++) {
                        if (strcmp(reachable_fns[r], st->fn.name) == 0) {
                            is_reach = 1;
                            break;
                        }
                    }
                    if (is_reach) {
                        CollectWasmCalls(st->fn.body, reachable_fns, &reachable_count, 128);
                        if (reachable_count > prev_count) {
                            changed = 1;
                            prev_count = reachable_count;
                        }
                    }
                }
            }
        }
    }

    char *table_fns[128];
    int table_count = 0;
    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count && table_count < 128; i++) {
            if (ast_root->block.stmts[i]->type == NFNDECL) {
                Node *fn = ast_root->block.stmts[i];
                if (has_main_stmts > 0 && fn->fn.name) {
                    int is_reach = (strcmp(fn->fn.name, "main") == 0);
                    for (int r = 0; r < reachable_count && !is_reach; r++) {
                        if (strcmp(reachable_fns[r], fn->fn.name) == 0) is_reach = 1;
                    }
                    if (!is_reach) continue;
                }
                if (fn->fn.name) table_fns[table_count++] = fn->fn.name;
            }
        }
    }
    if (table_count > 0) {
        for (int a = 0; a <= 4; a++) {
            fprintf(f, "  (type $mir_fn_%d (func", a);
            for (int p = 0; p < a; p++) fprintf(f, " (param i64)");
            fprintf(f, " (result i64)))\n");
        }
        fprintf(f, "  (table %d funcref)\n  (elem (i32.const 0)", table_count);
        for (int t = 0; t < table_count; t++) {
            fprintf(f, " $%s", table_fns[t]);
        }
        fprintf(f, ")\n");
    }

    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count; i++) {
            if (ast_root->block.stmts[i]->type == NFNDECL) {
                Node *fn = ast_root->block.stmts[i];
                if (has_main_stmts > 0 && fn->fn.name) {
                    int is_reach = 0;
                    if (strcmp(fn->fn.name, "main") == 0) is_reach = 1;
                    for (int r = 0; r < reachable_count; r++) {
                        if (strcmp(reachable_fns[r], fn->fn.name) == 0) {
                            is_reach = 1;
                            break;
                        }
                    }
                    if (!is_reach) {
                        // Tree-shaken: dead function eliminated
                        continue;
                    }
                }
                const MIRFunc *mfn = WasmFindMIRFunc(mir, fn->fn.name);
                if (WasmCanEmitMIRFunc(mfn)) {
                    EmitWasmMIRFunc(f, mfn, table_fns, table_count);
                } else {
                    EmitWasmNode(&ctx, fn);
                }
            }
        }
    }

    if (has_main_stmts) {
        fprintf(ctx.out, "  (func $main (export \"main\") (result i64)\n");
        fprintf(ctx.out, "    (local $__itmp i64)\n");
        WasmNameVec mlocals = {NULL, 0, 0, 0};
        CollectWasmLocalsDyn(ast_root, &mlocals);
        for (int i = 0; i < mlocals.count; i++) {
            fprintf(ctx.out, "    (local $%s i64)\n", mlocals.items[i]);
        }
        free(mlocals.items);
        if (mlocals.failed) ctx.had_error = 1;
        for (int i = 0; i < ast_root->block.count; i++) {
            if (!WasmIsDeclNode(ast_root->block.stmts[i])) {
                EmitWasmNode(&ctx, ast_root->block.stmts[i]);
            }
        }
        fprintf(ctx.out, "    i64.const 0\n  )\n");
    }

    fprintf(f, ")\n");
    MIRFreeModule(mir);
    fclose(f);
    return ctx.had_error ? 0 : 1;
}
