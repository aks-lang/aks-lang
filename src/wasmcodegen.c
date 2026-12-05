// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
// WebAssembly (WAT/WASM) code generator implementation.
#include "wasmcodegen.h"
#include "aksmir.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void CollectWasmLocals(Node *n, char **locals, int *count, int max) {
    if (!n || *count >= max) return;
    if ((n->type == NVARDECL || n->type == NCONSTDECL) && n->decl.name) {
        int exists = 0;
        for (int i = 0; i < *count; i++) {
            if (strcmp(locals[i], n->decl.name) == 0) { exists = 1; break; }
        }
        if (!exists && *count < max) {
            locals[(*count)++] = n->decl.name;
        }
    }
    if (n->type == NBLOCK || n->type == NPROGRAM) {
        for (int i = 0; i < n->block.count; i++) CollectWasmLocals(n->block.stmts[i], locals, count, max);
    } else if (n->type == NIF) {
        CollectWasmLocals(n->ifn.then, locals, count, max);
        CollectWasmLocals(n->ifn.els, locals, count, max);
    } else if (n->type == NFOR) {
        CollectWasmLocals(n->forn.init, locals, count, max);
        CollectWasmLocals(n->forn.body, locals, count, max);
    } else if (n->type == NWHILE) {
        CollectWasmLocals(n->whilen.body, locals, count, max);
    }
}

static void EmitWasmNode(WasmCtx *ctx, Node *node) {
    if (!node) return;
    switch (node->type) {
    case NINT:
        fprintf(ctx->out, "    i64.const %lld\n", (long long)node->ival);
        break;
    case NFLOAT:
        fprintf(ctx->out, "    f64.const %g\n", node->fval);
        break;
    case NBOOL:
        fprintf(ctx->out, "    i32.const %d\n", node->ival ? 1 : 0);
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
    case NBINOP:
        EmitWasmNode(ctx, node->binop.left);
        EmitWasmNode(ctx, node->binop.right);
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
            fprintf(ctx->out, "    i64.lt_s\n");
        } else if (strcmp(node->binop.op, ">") == 0) {
            fprintf(ctx->out, "    i64.gt_s\n");
        } else if (strcmp(node->binop.op, "<=") == 0) {
            fprintf(ctx->out, "    i64.le_s\n");
        } else if (strcmp(node->binop.op, ">=") == 0) {
            fprintf(ctx->out, "    i64.ge_s\n");
        } else if (strcmp(node->binop.op, "==") == 0) {
            fprintf(ctx->out, "    i64.eq\n");
        } else if (strcmp(node->binop.op, "!=") == 0) {
            fprintf(ctx->out, "    i64.ne\n");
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
    case NIF:
        EmitWasmNode(ctx, node->ifn.cond);
        fprintf(ctx->out, "    if (result i64)\n");
        if (node->ifn.then) EmitWasmNode(ctx, node->ifn.then);
        if (node->ifn.els) {
            fprintf(ctx->out, "    else\n");
            EmitWasmNode(ctx, node->ifn.els);
        } else {
            fprintf(ctx->out, "      i64.const 0\n");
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
            fprintf(ctx->out, "    call $%s\n", node->call.callee->decl.name);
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
            EmitWasmNode(ctx, node->single.expr);
            fprintf(ctx->out, "    drop\n");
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

        char *locals[64];
        int lcount = 0;
        CollectWasmLocals(node->fn.body, locals, &lcount, 64);
        for (int i = 0; i < lcount; i++) {
            int is_param = 0;
            for (int p = 0; p < node->fn.pc; p++) {
                if (strcmp(node->fn.pnames[p], locals[i]) == 0) { is_param = 1; break; }
            }
            if (!is_param) {
                fprintf(ctx->out, "    (local $%s i64)\n", locals[i]);
            }
        }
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
} WasmBinBuf;

static void WbbInit(WasmBinBuf *b) {
    b->size = 0;
    b->capacity = 256;
    b->data = (uint8_t*)malloc(b->capacity);
}

static void WbbFree(WasmBinBuf *b) {
    if (b->data) free(b->data);
    b->data = NULL;
    b->size = b->capacity = 0;
}

static void WbbWriteByte(WasmBinBuf *b, uint8_t byte) {
    if (b->size >= b->capacity) {
        b->capacity = b->capacity ? b->capacity * 2 : 256;
        b->data = (uint8_t*)realloc(b->data, b->capacity);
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
    char pnames[32][64];
    char locals[64][64];
    int local_count;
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

static void EmitWasmBinNode(WasmBinBuf *bb, Node *node, WasmBinFn *cur_fn, WasmBinFn *all_fns, int fn_count) {
    if (!node) return;
    switch (node->type) {
    case NINT:
        WbbWriteByte(bb, 0x42); // i64.const
        WbbWriteI64(bb, (int64_t)node->ival);
        break;
    case NFLOAT:
        WbbWriteByte(bb, 0x44); // f64.const
        WbbWriteF64(bb, node->fval);
        break;
    case NBOOL:
        WbbWriteByte(bb, 0x41); // i32.const
        WbbWriteI32(bb, node->ival ? 1 : 0);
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
            EmitWasmBinNode(bb, node->decl.init, cur_fn, all_fns, fn_count);
            int idx = WbbFindLocal(cur_fn, node->decl.name);
            if (idx >= 0) {
                WbbWriteByte(bb, 0x21); // local.set
                WbbWriteU32(bb, (uint32_t)idx);
            }
        }
        break;
    case NASSIGN:
        if (node->assign.value) {
            EmitWasmBinNode(bb, node->assign.value, cur_fn, all_fns, fn_count);
            if (node->assign.target && node->assign.target->type == NIDENT) {
                const char *id = node->assign.target->sval ? node->assign.target->sval : "v";
                int idx = WbbFindLocal(cur_fn, id);
                if (idx >= 0) {
                    WbbWriteByte(bb, 0x21); // local.set
                    WbbWriteU32(bb, (uint32_t)idx);
                }
            }
        }
        break;
    case NBINOP:
        EmitWasmBinNode(bb, node->binop.left, cur_fn, all_fns, fn_count);
        EmitWasmBinNode(bb, node->binop.right, cur_fn, all_fns, fn_count);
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
        break;
    case NIF:
        EmitWasmBinNode(bb, node->ifn.cond, cur_fn, all_fns, fn_count);
        WbbWriteByte(bb, 0x42); WbbWriteI64(bb, 0); // i64.const 0
        WbbWriteByte(bb, 0x52); // i64.ne (produces i32 bool)
        WbbWriteByte(bb, 0x04); // if
        WbbWriteByte(bb, 0x7E); // result i64
        if (node->ifn.then) EmitWasmBinNode(bb, node->ifn.then, cur_fn, all_fns, fn_count);
        WbbWriteByte(bb, 0x05); // else
        if (node->ifn.els) {
            EmitWasmBinNode(bb, node->ifn.els, cur_fn, all_fns, fn_count);
        } else {
            WbbWriteByte(bb, 0x42); // i64.const 0
            WbbWriteI64(bb, 0);
        }
        WbbWriteByte(bb, 0x0B); // end
        break;
    case NWHILE:
        WbbWriteByte(bb, 0x02); WbbWriteByte(bb, 0x40); // block
        WbbWriteByte(bb, 0x03); WbbWriteByte(bb, 0x40); // loop
        if (node->whilen.cond) {
            EmitWasmBinNode(bb, node->whilen.cond, cur_fn, all_fns, fn_count);
            WbbWriteByte(bb, 0x50); // i64.eqz
            WbbWriteByte(bb, 0x0D); WbbWriteU32(bb, 1); // br_if 1
        }
        if (node->whilen.body) EmitWasmBinNode(bb, node->whilen.body, cur_fn, all_fns, fn_count);
        WbbWriteByte(bb, 0x0C); WbbWriteU32(bb, 0); // br 0
        WbbWriteByte(bb, 0x0B); // end loop
        WbbWriteByte(bb, 0x0B); // end block
        break;
    case NFOR:
        if (node->forn.init) EmitWasmBinNode(bb, node->forn.init, cur_fn, all_fns, fn_count);
        WbbWriteByte(bb, 0x02); WbbWriteByte(bb, 0x40); // block
        WbbWriteByte(bb, 0x03); WbbWriteByte(bb, 0x40); // loop
        if (node->forn.cond) {
            EmitWasmBinNode(bb, node->forn.cond, cur_fn, all_fns, fn_count);
            WbbWriteByte(bb, 0x50); // i64.eqz
            WbbWriteByte(bb, 0x0D); WbbWriteU32(bb, 1); // br_if 1
        }
        if (node->forn.body) EmitWasmBinNode(bb, node->forn.body, cur_fn, all_fns, fn_count);
        if (node->forn.post) {
            EmitWasmBinNode(bb, node->forn.post, cur_fn, all_fns, fn_count);
            if (node->forn.post->type != NASSIGN && node->forn.post->type != NVARDECL) {
                WbbWriteByte(bb, 0x1A); // drop
            }
        }
        WbbWriteByte(bb, 0x0C); WbbWriteU32(bb, 0); // br 0
        WbbWriteByte(bb, 0x0B); // end loop
        WbbWriteByte(bb, 0x0B); // end block
        break;
    case NCALL: {
        for (int i = 0; i < node->call.argc; i++) {
            EmitWasmBinNode(bb, node->call.args[i], cur_fn, all_fns, fn_count);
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
            WbbWriteByte(bb, 0x42); // i64.const 0
            WbbWriteI64(bb, 0);
        }
        break;
    }
    case NRETURN:
        if (node->single.expr) EmitWasmBinNode(bb, node->single.expr, cur_fn, all_fns, fn_count);
        else if (node->binop.left) EmitWasmBinNode(bb, node->binop.left, cur_fn, all_fns, fn_count);
        else {
            WbbWriteByte(bb, 0x42); // i64.const 0
            WbbWriteI64(bb, 0);
        }
        WbbWriteByte(bb, 0x0F); // return
        break;
    case NEXPRSTMT:
        if (node->single.expr) {
            EmitWasmBinNode(bb, node->single.expr, cur_fn, all_fns, fn_count);
            if (node->single.expr->type != NASSIGN && node->single.expr->type != NVARDECL && node->single.expr->type != NCONSTDECL) {
                WbbWriteByte(bb, 0x1A); // drop
            }
        }
        break;
    case NBLOCK:
    case NPROGRAM:
        for (int i = 0; i < node->block.count; i++) {
            if (node->block.stmts[i]->type != NFNDECL) {
                EmitWasmBinNode(bb, node->block.stmts[i], cur_fn, all_fns, fn_count);
            }
        }
        break;
    default:
        break;
    }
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

    // Collect functions
    static WasmBinFn fns[128];
    int fn_count = 0;
    memset(fns, 0, sizeof(fns));

    int has_main_stmts = 0;
    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count; i++) {
            if (ast_root->block.stmts[i]->type != NFNDECL) {
                has_main_stmts++;
            }
        }
    }

    if (ast_root && (ast_root->type == NPROGRAM || ast_root->type == NBLOCK)) {
        for (int i = 0; i < ast_root->block.count && fn_count < 120; i++) {
            Node *st = ast_root->block.stmts[i];
            if (st->type == NFNDECL && st->fn.name) {
                WasmBinFn *wfn = &fns[fn_count++];
                snprintf(wfn->name, sizeof(wfn->name), "%s", st->fn.name);
                wfn->pc = st->fn.pc;
                for (int p = 0; p < st->fn.pc && p < 32; p++) {
                    snprintf(wfn->pnames[p], sizeof(wfn->pnames[p]), "%s", st->fn.pnames[p]);
                }
                char *raw_locals[64];
                int lcount = 0;
                CollectWasmLocals(st->fn.body, raw_locals, &lcount, 64);
                wfn->local_count = 0;
                for (int l = 0; l < lcount && wfn->local_count < 64; l++) {
                    int is_param = 0;
                    for (int p = 0; p < st->fn.pc; p++) {
                        if (strcmp(st->fn.pnames[p], raw_locals[l]) == 0) { is_param = 1; break; }
                    }
                    if (!is_param) {
                        snprintf(wfn->locals[wfn->local_count++], 64, "%s", raw_locals[l]);
                    }
                }
                wfn->body = st->fn.body;
                wfn->is_main = 0;
            }
        }
    }

    if (has_main_stmts && fn_count < 128) {
        WasmBinFn *wfn = &fns[fn_count++];
        snprintf(wfn->name, sizeof(wfn->name), "main");
        wfn->pc = 0;
        char *raw_locals[64];
        int lcount = 0;
        CollectWasmLocals(ast_root, raw_locals, &lcount, 64);
        wfn->local_count = 0;
        for (int l = 0; l < lcount && wfn->local_count < 64; l++) {
            snprintf(wfn->locals[wfn->local_count++], 64, "%s", raw_locals[l]);
        }
        wfn->body = ast_root;
        wfn->is_main = 1;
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
    WbbWriteSection(f, 1, &type_sec);
    WbbFree(&type_sec);

    // Section 3: Function Section
    WasmBinBuf func_sec;
    WbbInit(&func_sec);
    WbbWriteU32(&func_sec, (uint32_t)fn_count);
    for (int i = 0; i < fn_count; i++) {
        WbbWriteU32(&func_sec, (uint32_t)i); // type index i
    }
    WbbWriteSection(f, 3, &func_sec);
    WbbFree(&func_sec);

    // Section 5: Memory Section
    WasmBinBuf mem_sec;
    WbbInit(&mem_sec);
    WbbWriteU32(&mem_sec, 1); // 1 memory
    WbbWriteByte(&mem_sec, 0x00); // min only
    WbbWriteU32(&mem_sec, 1); // min 1 page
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
    WbbWriteSection(f, 7, &exp_sec);
    WbbFree(&exp_sec);

    // Section 10: Code Section
    WasmBinBuf code_sec;
    WbbInit(&code_sec);
    WbbWriteU32(&code_sec, (uint32_t)fn_count);
    for (int i = 0; i < fn_count; i++) {
        WasmBinBuf body;
        WbbInit(&body);
        if (fns[i].local_count > 0) {
            WbbWriteU32(&body, 1); // 1 local group
            WbbWriteU32(&body, (uint32_t)fns[i].local_count);
            WbbWriteByte(&body, 0x7E); // i64
        } else {
            WbbWriteU32(&body, 0);
        }
        if (fns[i].body) {
            EmitWasmBinNode(&body, fns[i].body, &fns[i], fns, fn_count);
        }
        // Ensure stack has return value
        WbbWriteByte(&body, 0x42); // i64.const 0
        WbbWriteI64(&body, 0);
        WbbWriteByte(&body, 0x0B); // end

        // Write func size + body into code_sec
        WbbWriteU32(&code_sec, (uint32_t)body.size);
        WbbWriteBytes(&code_sec, body.data, body.size);
        WbbFree(&body);
    }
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
    WbbWriteSection(f, 0, &custom_sec);
    WbbFree(&custom_sec);

    fclose(f);
    return 1;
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
    for (int b = 0; b < fn->block_count; b++) {
        const MIRBlock *bb = &fn->blocks[b];
        for (int i = 0; i < bb->inst_count; i++) {
            const MIRInst *in = &bb->insts[i];
            if (!WasmIsSupportedMIRTy(in->ty.kind, 1)) return 0;
            switch (in->op) {
                case MIR_NOP: case MIR_CONST_INT: case MIR_CONST_FLOAT: case MIR_CONST_BOOL:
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
                case MIR_CAST: case MIR_PHI: case MIR_BR: case MIR_CONDBR: case MIR_RET:
                case MIR_CALL: case MIR_UNREACHABLE:
                    break;
                default:
                    return 0;
            }
        }
    }
    return 1;
}

static void EmitWasmMIRPhiCopies(FILE *f, const MIRFunc *fn, int from_bb, int to_bb) {
    if (!fn || to_bb < 0 || to_bb >= fn->block_count) return;
    const MIRBlock *tbb = &fn->blocks[to_bb];
    int pred_idx = -1;
    for (int p = 0; p < tbb->pred_count; p++) {
        if (tbb->preds[p] == from_bb) { pred_idx = p; break; }
    }
    for (int i = 0; i < tbb->inst_count; i++) {
        const MIRInst *in = &tbb->insts[i];
        if (in->op == MIR_NOP) continue;
        if (in->op != MIR_PHI) break;
        if (in->dst >= 0 && in->argc > 0) {
            int arg_v = (pred_idx >= 0 && pred_idx < in->argc) ? in->args[pred_idx] : in->args[0];
            fprintf(f, "      local.get $v%d\n      local.set $v%d\n", arg_v, in->dst);
        }
    }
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
                        fprintf(f, "      local.get $__ptr\n");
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
                    fprintf(f, "      local.get $v%d\n      local.get $v%d\n      %s\n      local.set $v%d\n",
                            in->lhs, in->rhs, (in->op == MIR_LOG_AND) ? "i64.and" : "i64.or", in->dst);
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
                case MIR_PRINT:
                case MIR_HANDLE:
                case MIR_SPAWN:
                case MIR_AWAIT:
                case MIR_PERFORM:
                case MIR_RESUME:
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
        char *locals[64];
        int lcount = 0;
        CollectWasmLocals(ast_root, locals, &lcount, 64);
        for (int i = 0; i < lcount; i++) {
            fprintf(ctx.out, "    (local $%s i64)\n", locals[i]);
        }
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
