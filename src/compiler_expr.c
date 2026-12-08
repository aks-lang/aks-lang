// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "compiler.h"
#include "ast.h"
#include "opcode.h"
#include "parser.h"
#include "vm.h"
#include "pkg.h"
#include "bind.h"
#include "diagnostic.h"
#include "compiler_internal.h"
#include "shapes.h"
#include "effects.h"
#include "verifier.h"
#include "reflect.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
void EmitStructTraitMetadata(Compiler *c, int tmpslot, CompilerStruct *s, int line) {
    if (!c || !s || tmpslot < 0) return;
    Chunk *ch = &c->current->chunk;
    if (s->ic > 0) {
        for (int i = 0; i < s->ic; i++) {
            int sid = AddStr(c, s->interfaces[i]);
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)sid, line);
        }
        ChunkWrite(ch, OPNEWARR, line);
        ChunkWriteU16(ch, (uint16_t)s->ic, line);

        ChunkWrite(ch, OPLOAD, line);
        ChunkWriteU16(ch, (uint16_t)tmpslot, line);

        int fid = AddStr(c, "$interfaces");
        ChunkWrite(ch, OPSETFIELD, line);
        ChunkWriteU16(ch, (uint16_t)fid, line);
        ChunkWrite(ch, OPPOP, line);

        for (int i = 0; i < s->ic; i++) {
            const char *tname = s->interfaces[i];
            int intfidx = -1;
            for (int k = 0; k < c->interfacecount; k++) {
                if (strcmp(c->interfaces[k].name, tname) == 0) {
                    intfidx = k;
                    break;
                }
            }
            if (intfidx < 0) continue;
            CompilerInterface *inf = &c->interfaces[intfidx];
            char vttype[160];
            snprintf(vttype, sizeof(vttype), "$vtable_%s", tname);
            int vtid = AddStr(c, vttype);
            ChunkWrite(ch, OPNEWSTRUCT, line);
            ChunkWriteU16(ch, (uint16_t)vtid, line);
            int vtslot = CompResolveLocal(c, "__vtable_tmp");
            if (vtslot < 0) vtslot = CompAddLocal(c, "__vtable_tmp", 0);
            ChunkWrite(ch, OPSTORE, line);
            ChunkWriteU16(ch, (uint16_t)vtslot, line);

            for (int m = 0; m < inf->count; m++) {
                char fnfull[256];
                snprintf(fnfull, sizeof(fnfull), "%s.%s", s->name, inf->fnames[m]);
                int mfnid = CompResolveGlobal(c, fnfull, 0);
                if (mfnid >= 0) {
                    ChunkWrite(ch, OPPUSHFN, line);
                    ChunkWriteU16(ch, (uint16_t)mfnid, line);
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)vtslot, line);
                    int mfid = AddStr(c, inf->fnames[m]);
                    ChunkWrite(ch, OPSETFIELD, line);
                    ChunkWriteU16(ch, (uint16_t)mfid, line);
                    ChunkWrite(ch, OPPOP, line);
                }
            }
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)vtslot, line);
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, line);
            int vtfid = AddStr(c, vttype);
            ChunkWrite(ch, OPSETFIELD, line);
            ChunkWriteU16(ch, (uint16_t)vtfid, line);
            ChunkWrite(ch, OPPOP, line);
        }
    }

    for (int j = 0; j < s->fc; j++) {
        char defaultfnname[256];
        snprintf(defaultfnname, sizeof(defaultfnname), "%s.%s", s->name, s->fnames[j]);
        int fnid = CompResolveGlobal(c, defaultfnname, 0);
        if (fnid >= 0) {
            ChunkWrite(ch, OPPUSHFN, line);
            ChunkWriteU16(ch, (uint16_t)fnid, line);

            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, line);

            int fid = AddStr(c, s->fnames[j]);
            ChunkWrite(ch, OPSETFIELD, line);
            ChunkWriteU16(ch, (uint16_t)fid, line);
            ChunkWrite(ch, OPPOP, line);
        }
    }
}

void CompEmitExpr(Compiler *c, Node *n) {
    if(!n) return;
    Chunk *ch=&c->current->chunk;
    switch(n->type){
        case NINT:
            ChunkWrite(ch,OPPUSHINT,n->line);
            ChunkWriteI64(ch,n->ival,n->line);
            break;
        case NFLOAT:
            ChunkWrite(ch,OPPUSHFLOAT,n->line);
            ChunkWriteF64(ch,n->fval,n->line);
            break;
        case NSTR: {
            int sid=AddStr(c,n->sval);
            ChunkWrite(ch,OPPUSHSTR,n->line);
            ChunkWriteU16(ch,(uint16_t)sid,n->line);
            break;
        }
        case NBOOL:
            ChunkWrite(ch,OPPUSHBOOL,n->line);
            ChunkWrite(ch,strcmp(n->sval,"true")==0?1:0,n->line);
            break;
        case NNULL:
            ChunkWrite(ch,OPPUSHNULL,n->line);
            break;
        case NINPUT: {
            uint16_t flags = 0;
            if (n->single.expr) {
                CompEmitExpr(c, n->single.expr);
                flags |= 1;
            }
            ChunkWrite(ch, OPINPUTSTR, n->line);
            ChunkWriteU16(ch, flags, n->line);
            break;
        }
        case NCAST: {
            CompEmitExpr(c, n->cast.expr);
            if (!n->cast.targettype || strcmp(n->cast.targettype, "int") == 0) {
                ChunkWrite(ch, OPCASTINT, n->line);
            } else if (strcmp(n->cast.targettype, "float") == 0) {
                ChunkWrite(ch, OPCASTFLOAT, n->line);
            } else if (strcmp(n->cast.targettype, "bool") == 0) {
                ChunkWrite(ch, OPCASTBOOL, n->line);
            } else if (strcmp(n->cast.targettype, "string") == 0 || strcmp(n->cast.targettype, "str") == 0) {
                ChunkWrite(ch, OPCASTSTR, n->line);
            } else if (strncmp(n->cast.targettype, "dyn", 3) == 0 ||
                       (n->cast.targettype[0] >= 'A' && n->cast.targettype[0] <= 'Z') ||
                       strcmp(n->cast.targettype, "any") == 0) {
                // Trait object / interface / struct upcast: keep object on stack
            } else {
                ChunkWrite(ch, OPCASTINT, n->line);
            }
            break;
        }
        case NREF:
        case NMUTREF: {
            Node *operand = n->refnode.expr;
            if (operand && operand->type == NIDENT) {
                int slot = CompResolveLocal(c, operand->sval);
                if (slot >= 0) {
                    ChunkWrite(ch, OPPUSHREF, n->line);
                    ChunkWriteU16(ch, (uint16_t)slot, n->line);
                } else {
                    CompEmitExpr(c, operand);
                }
            } else {
                CompEmitExpr(c, operand);
            }
            break;
        }
        case NIDENT: {
            int slot=CompResolveLocal(c,n->sval);
            if(slot>=0){
                if (c->borrow_checker_enabled && c->current->locals[slot].ismoved) {
                    Diagnostic diag;
                    char dmsg[256];
                    snprintf(dmsg, sizeof(dmsg), "use of moved value: `%s`", n->sval);
                    DiagnosticInit(&diag, DIAG_ERROR, "E0382", dmsg);
                    const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                    if (srcfile[0] != '\0' && n->line > 0) {
                        DiagnosticAddSpan(&diag, srcfile, n->line, 1, (int)strlen(n->sval), "value used here after move", 1);
                    }
                    DiagnosticSetNote(&diag, "value was moved because it does not implement the `Copy` trait");
                    DiagnosticSetHelp(&diag, "consider cloning the value or borrowing it with `&` instead of transferring ownership");
                    DiagnosticEmit(&diag);

                    char buf[256];
                    snprintf(buf, sizeof(buf), "UseOfMovedValueError: use of moved value '%s'", n->sval);
                    CompError(c, n->line, buf);
                }
                ChunkWrite(ch,OPLOAD,n->line);
                ChunkWriteU16(ch,(uint16_t)slot,n->line);
            } else if (strcmp(n->sval, "None") == 0) {
                int none_fnid = CompResolveGlobal(c, "Option.None", n->line);
                if (none_fnid >= 0 && c->fns[none_fnid]->paramcount == 0) {
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)none_fnid, n->line);
                    ChunkWrite(ch, 0, n->line);
                } else {
                    ChunkWrite(ch,OPLOADGLOBAL,n->line);
                    int gsid=AddStr(c,n->sval);
                    ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                }
            } else {
                int fnid = CompResolveGlobal(c, n->sval, n->line);
                if (fnid >= 0) {
                    if (c->fns[fnid]->paramcount == 0 && (strstr(n->sval, "::") || strchr(n->sval, '.'))) {
                        ChunkWrite(ch, OPCALL, n->line);
                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                        ChunkWrite(ch, 0, n->line);
                    } else {
                        ChunkWrite(ch, OPPUSHFN, n->line);
                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                    }
                } else {
                    const char *sep = strstr(n->sval, "::");
                    if (!sep) sep = strchr(n->sval, '.');
                    int is_enum_val = 0;
                    if (sep) {
                        char pre[128];
                        size_t plen = (size_t)(sep - n->sval);
                        if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                        strncpy(pre, n->sval, plen);
                        pre[plen] = '\0';
                        const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                        for (int i = 0; i < c->enumcount; i++) {
                            if (strcmp(c->enums[i].name, pre) == 0 && !c->enums[i].isadt) {
                                for (int m = 0; m < c->enums[i].count; m++) {
                                    if (strcmp(c->enums[i].members[m], post) == 0) {
                                        int64_t val = c->enums[i].values[m];
                                        ChunkWrite(ch, OPPUSHINT, n->line);
                                        ChunkWriteI64(ch, val, n->line);
                                        is_enum_val = 1;
                                        break;
                                    }
                                }
                                if (is_enum_val) break;
                            }
                        }
                    }
                    if (is_enum_val) {
                        break;
                    }
                    int is_const_folded = 0;
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], n->sval) == 0 && c->const_vals[gi].kind != 0) {
                            switch (c->const_vals[gi].kind) {
                                case 1: // int
                                    ChunkWrite(ch, OPPUSHINT, n->line);
                                    ChunkWriteI64(ch, c->const_vals[gi].ival, n->line);
                                    is_const_folded = 1;
                                    break;
                                case 2: // float
                                    ChunkWrite(ch, OPPUSHFLOAT, n->line);
                                    ChunkWriteF64(ch, c->const_vals[gi].fval, n->line);
                                    is_const_folded = 1;
                                    break;
                                case 3: { // str
                                    int sid = AddStr(c, c->const_vals[gi].sval);
                                    ChunkWrite(ch, OPPUSHSTR, n->line);
                                    ChunkWriteU16(ch, (uint16_t)sid, n->line);
                                    is_const_folded = 1;
                                    break;
                                }
                                case 4: // bool
                                    ChunkWrite(ch, OPPUSHBOOL, n->line);
                                    ChunkWrite(ch, c->const_vals[gi].ival ? 1 : 0, n->line);
                                    is_const_folded = 1;
                                    break;
                                case 5: // null
                                    ChunkWrite(ch, OPPUSHNULL, n->line);
                                    is_const_folded = 1;
                                    break;
                                default:
                                    break;
                            }
                            if (is_const_folded) break;
                        }
                    }
                    if (!is_const_folded) {
                        // resolve as global variable
                        ChunkWrite(ch,OPLOADGLOBAL,n->line);
                        int gsid=AddStr(c,n->sval);
                        ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                    }
                }
            }
            break;
        }
        case NBINOP: {
            const char *op=n->binop.op;
            if (op && !strcmp(op, "as")) {
                CompEmitExpr(c, n->binop.left);
                const char *tt = "int";
                if (n->binop.right && n->binop.right->sval) {
                    tt = n->binop.right->sval;
                }
                if (!strcmp(tt, "int")) ChunkWrite(ch, OPCASTINT, n->line);
                else if (!strcmp(tt, "float")) ChunkWrite(ch, OPCASTFLOAT, n->line);
                else if (!strcmp(tt, "bool")) ChunkWrite(ch, OPCASTBOOL, n->line);
                else if (!strcmp(tt, "string") || !strcmp(tt, "str")) ChunkWrite(ch, OPCASTSTR, n->line);
                else ChunkWrite(ch, OPCASTINT, n->line);
                break;
            }
            CompEmitExpr(c,n->binop.left);
            CompEmitExpr(c,n->binop.right);
            if(!strcmp(op,"+"))  ChunkWrite(ch,OPADD,n->line);
            else if(!strcmp(op,"-"))  ChunkWrite(ch,OPSUB,n->line);
            else if(!strcmp(op,"*"))  ChunkWrite(ch,OPMUL,n->line);
            else if(!strcmp(op,"/"))  ChunkWrite(ch,OPDIV,n->line);
            else if(!strcmp(op,"%"))  ChunkWrite(ch,OPMOD,n->line);
            else if(!strcmp(op,"==")) ChunkWrite(ch,OPEQ,n->line);
            else if(!strcmp(op,"!=")) ChunkWrite(ch,OPNEQ,n->line);
            else if(!strcmp(op,"<"))  ChunkWrite(ch,OPLT,n->line);
            else if(!strcmp(op,">"))  ChunkWrite(ch,OPGT,n->line);
            else if(!strcmp(op,"<=")) ChunkWrite(ch,OPLTE,n->line);
            else if(!strcmp(op,">=")) ChunkWrite(ch,OPGTE,n->line);
            else if(!strcmp(op,"&&")) ChunkWrite(ch,OPAND,n->line);
            else if(!strcmp(op,"||")) ChunkWrite(ch,OPOR,n->line);
            else if(!strcmp(op,"<<")) ChunkWrite(ch,OPSHL,n->line);
            else if(!strcmp(op,">>")) ChunkWrite(ch,OPSHR,n->line);
            else if(!strcmp(op,"&"))  ChunkWrite(ch,OPBITAND,n->line);
            else if(!strcmp(op,"|"))  ChunkWrite(ch,OPBITOR,n->line);
            else if(!strcmp(op,"^"))  ChunkWrite(ch,OPBITXOR,n->line);
            else if(!strcmp(op,"@")) {
                int fnid = CompResolveGlobal(c, "MatMul", 0);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                    ChunkWrite(ch, 2, n->line);
                } else {
                    int gsid = AddStr(c, "MatMul");
                    ChunkWrite(ch, OPLOADGLOBAL, n->line);
                    ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                    ChunkWrite(ch, OPCALLDYNAMIC, n->line);
                    ChunkWrite(ch, 2, n->line);
                }
            }
            break;
        }
        case NTRYPROPAGATE: {
            CompEmitExpr(c, n->single.expr);
            ChunkWrite(ch, OPDUP, n->line);
            ChunkWrite(ch, OPISERR, n->line);
            ChunkWrite(ch, OPNOT, n->line);
            int errjump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);

            // Success path: unwrap field0 if Ok/Some, then jump past error return
            ChunkWrite(ch, OPUNWRAP, n->line);
            int successjump = ChunkEmitJump(ch, OPJUMP, n->line);

            // Error branch (Result.Err, Option.None, or null):
            ChunkPatchJump(ch, errjump);
            for (int i = c->current->errdefer_count - 1; i >= 0; i--) {
                CompEmitNode(c, c->current->errdefers[i]);
            }
            for (int i = c->current->defer_count - 1; i >= 0; i--) {
                CompEmitNode(c, c->current->defers[i]);
            }
            for (int d = c->current->scopedepth; d >= 0; d--) {
                for (int i = c->current->localcount - 1; i >= 0; i--) {
                    Local *l = &c->current->locals[i];
                    if (l->depth == d && !l->ismoved) {
                        int fnid = ResolveDropFn(c, l->typename);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPLOAD, n->line);
                            ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 1, n->line);
                            ChunkWrite(ch, OPPOP, n->line);
                        }
                    }
                }
            }
            ChunkWrite(ch, OPRETURNVAL, n->line);
            ChunkWrite(ch, OPPUSHNULL, n->line);

            ChunkPatchJump(ch, successjump);
            break;
        }
        case NUNSAFE: {
            int prev_unsafe = c->is_unsafe_block;
            c->is_unsafe_block = 1;
            int prev_borrow = c->borrow_checker_enabled;
            c->borrow_checker_enabled = 0;
            CompEmitExpr(c, n->single.expr);
            c->borrow_checker_enabled = prev_borrow;
            c->is_unsafe_block = prev_unsafe;
            break;
        }
        case NUNOP: {
            if (!strcmp(n->unop.op, "&") || !strcmp(n->unop.op, "&mut")) {
                CompEmitExpr(c, n->unop.operand);
            } else {
                CompEmitExpr(c, n->unop.operand);
                if(!strcmp(n->unop.op,"!")) ChunkWrite(ch,OPNOT,n->line);
                else if(!strcmp(n->unop.op,"-")) ChunkWrite(ch,OPNEG,n->line);
                else if(!strcmp(n->unop.op,"~")) ChunkWrite(ch,OPBITNOT,n->line);
            }
            break;
        }
        case NASSIGN: {
            Node *target=n->assign.target;
            if (target->type == NARRLIT || target->type == NMAPLIT) {
                if (target->type == NARRLIT) {
                    CompEmitExpr(c, n->assign.value);
                    ChunkWrite(ch, OPDUP, n->line);
                    
                    char tmpvar[64];
                    snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
                    int tmpslot = CompAddLocal(c, tmpvar, 0);
                    strcpy(c->current->locals[tmpslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    
                    for (int i = 0; i < target->arrlit.count; i++) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        ChunkWrite(ch, OPPUSHINT, n->line);
                        ChunkWriteI64(ch, i, n->line);
                        ChunkWrite(ch, OPARRGET, n->line);
                        EmitDestructureStore(c, target->arrlit.elems[i], n->line);
                    }
                } else {
                    CompEmitExpr(c, n->assign.value);
                    ChunkWrite(ch, OPDUP, n->line);
                    
                    char tmpvar[64];
                    snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
                    int tmpslot = CompAddLocal(c, tmpvar, 0);
                    strcpy(c->current->locals[tmpslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    
                    for (int i = 0; i < target->maplit.count; i++) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        int fid = AddStr(c, target->maplit.keys[i]);
                        ChunkWrite(ch, OPGETFIELD, n->line);
                        ChunkWriteU16(ch, (uint16_t)fid, n->line);
                        EmitDestructureStore(c, target->maplit.vals[i], n->line);
                    }
                }
                break;
            }
            if(target->type==NIDENT){
                int slot=CompResolveLocal(c,target->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "ConstError: cannot assign to immutable variable '%s'", target->sval);
                        CompError(c, n->line, buf);
                    }
                    const char *expectedtype = c->current->locals[slot].typename;
                    const char *actualtype = CompInferExprType(c, n->assign.value);
                    if (strcmp(expectedtype, "any") == 0 && strcmp(actualtype, "any") != 0 && strcmp(actualtype, "null") != 0) {
                        strncpy(c->current->locals[slot].typename, actualtype, 63);
                        expectedtype = c->current->locals[slot].typename;
                    }
                    if (c->type_checking_enabled) {
                        if (!CompTypesCompatible(c, expectedtype, actualtype)) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "TypeError: cannot assign type '%s' to variable of type '%s'", actualtype, expectedtype);
                            CompAppendUnionDetails(buf, sizeof(buf), expectedtype);
                            CompError(c, n->line, buf);
                        } else if (CompIsRefType(c, expectedtype)) {
                            CompChkRefConst(c, expectedtype, n->line, n->assign.value);
                        }
                    }
                    c->current->locals[slot].ismoved = 0;
                }
            }
            CompEmitExpr(c,n->assign.value);
            if (target->type == NIDENT) {
                int slot = CompResolveLocal(c, target->sval);
                if (slot >= 0) {
                    const char *expectedtype = c->current->locals[slot].typename;
                    SType *expst = StypeResolve(c, expectedtype);
                    if (expst && expst->kind == STYPE_REFINEMENT) {
                        if (strncmp(expst->ref_var, "_narrow_", 8) == 0 && expst->inner && expst->inner->name[0]) {
                            CompSafeCopy(c->current->locals[slot].typename,
                                         sizeof(c->current->locals[slot].typename),
                                         expst->inner->name);
                            expectedtype = c->current->locals[slot].typename;
                            expst = StypeResolve(c, expectedtype);
                        }
                        if (expst && expst->kind == STYPE_REFINEMENT) {
                            CompEmitRefCheck(c, expectedtype, n->line, n->assign.value);
                        }
                    }
                    if (strchr(expectedtype, '&')) {
                        int tid = AddStr(c, expectedtype);
                        ChunkWrite(ch, OPPUSHSTR, n->line);
                        ChunkWriteU16(ch, (uint16_t)tid, n->line);
                        int fnid = CompResolveGlobal(c, "CheckIntersect", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                    }
                }
            }
            if (n->assign.value->type == NIDENT) {
                int rslot = CompResolveLocal(c, n->assign.value->sval);
                if (rslot >= 0) {
                    const char *type = c->current->locals[rslot].typename;
                    if (CompIsNonPrimitiveType(type)) {
                        c->current->locals[rslot].ismoved = 1;
                    }
                }
            }
            if(target->type==NIDENT){
                int slot=CompResolveLocal(c,target->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", target->sval);
                        CompError(c, n->line, buf);
                    }
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPSTORE,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                } else {
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], target->sval) == 0) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", target->sval);
                            CompError(c, n->line, buf);
                            break;
                        }
                    }
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPSTOREGLOBAL,n->line);
                    int gsid=AddStr(c,target->sval);
                    ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                }
            } else if(target->type==NINDEX){
                CompEmitExpr(c,target->index.arr);
                CompEmitExpr(c,target->index.idx);
                ChunkWrite(ch,OPARRSET,n->line);
            } else if(target->type==NMEMBER){
                CompEmitExpr(c,target->member.obj);
                int fid=AddStr(c,target->member.field);
                ChunkWrite(ch,OPSETFIELD,n->line);
                ChunkWriteU16(ch,(uint16_t)fid,n->line);
            }
            break;
        }
        case NCALL: {
            if (n->call.callee && n->call.callee->type == NIDENT && n->call.callee->sval &&
                n->call.callee->sval[0] == '@' && n->call.argc == 1) {
                const char *intrinsic = n->call.callee->sval;
                if (strcmp(intrinsic, "@toJson") == 0 || strcmp(intrinsic, "@toBytes") == 0 ||
                    strcmp(intrinsic, "@hash") == 0 || strcmp(intrinsic, "@debugStr") == 0) {
                    const char *rt = (strcmp(intrinsic, "@toJson") == 0) ? "ReflectToJson"
                                   : (strcmp(intrinsic, "@toBytes") == 0) ? "ReflectToBytes"
                                   : (strcmp(intrinsic, "@hash") == 0) ? "ReflectHash"
                                   : "ReflectDebugStr";
                    CompEmitExpr(c, n->call.args[0]);
                    int fid = CompResolveGlobal(c, rt, n->line);
                    if (fid < 0) fid = CompNewFn(c, rt)->id;
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)fid, n->line);
                    ChunkWrite(ch, 1, n->line);
                    break;
                }
                if (strcmp(intrinsic, "@fields") == 0 || strcmp(intrinsic, "@typeInfo") == 0) {
                    const char *sname = (n->call.args[0] && n->call.args[0]->type == NIDENT) ? n->call.args[0]->sval : "";
                    CompilerStruct *st = NULL;
                    for (int si = 0; si < c->structcount; si++) {
                        if (strcmp(c->structs[si].name, sname) == 0) { st = &c->structs[si]; break; }
                    }
                    if (strcmp(intrinsic, "@fields") == 0) {
                        int fc = st ? st->fc : 0;
                        for (int fi = 0; fi < fc; fi++) {
                            int sid = AddStr(c, st->fnames[fi]);
                            ChunkWrite(ch, OPPUSHSTR, n->line);
                            ChunkWriteU16(ch, (uint16_t)sid, n->line);
                        }
                        ChunkWrite(ch, OPNEWARR, n->line);
                        ChunkWriteU16(ch, (uint16_t)fc, n->line);
                    } else {
                        char info[512];
                        snprintf(info, sizeof(info), "struct %s (%d fields, reflect=%d)",
                                 sname, st ? st->fc : 0, st ? st->is_reflect : 0);
                        int sid = AddStr(c, info);
                        ChunkWrite(ch, OPPUSHSTR, n->line);
                        ChunkWriteU16(ch, (uint16_t)sid, n->line);
                    }
                    break;
                }
            }
            if (n->call.callee->type == NIDENT && strcmp(n->call.callee->sval, "ctfe") == 0) {
                if (n->call.argc != 1) {
                    CompError(c, n->line, "ctfe() expects exactly 1 argument");
                    break;
                }
                CompRunCTFE(c, n->call.args[0], n->line);
                break;
            }
            if (n->call.callee->type == NIDENT) {
                int fnid = CompResolveGlobal(c, n->call.callee->sval, n->line);
                if (fnid >= 0) {
                    FnProto *fn = c->fns[fnid];
                    if (c->type_checking_enabled) {
                        for (int i = 0; i < n->call.argc && i < fn->paramcount; i++) {
                            const char *expected = fn->paramtypes[i];
                            const char *actual = CompInferExprType(c, n->call.args[i]);
                            if (!CompTypesCompatible(c, expected, actual)) {
                                char buf[256];
                                snprintf(buf, sizeof(buf), "TypeError: argument %d of call to '%s' expects type '%s', got '%s'", i + 1, fn->name, expected, actual);
                                CompAppendUnionDetails(buf, sizeof(buf), expected);
                                CompError(c, n->line, buf);
                            } else if (CompIsRefType(c, expected)) {
                                CompChkRefConst(c, expected, n->line, n->call.args[i]);
                            }
                        }
                    }
                }
            }
            int hasspread = 0;
            if (n->call.isspread) {
                for (int i = 0; i < n->call.argc; i++) {
                    if (n->call.isspread[i]) { hasspread = 1; break; }
                }
            }
            if (hasspread) {
                char tmpvar[64];
                snprintf(tmpvar, sizeof(tmpvar), "argstmp%d", c->current->localcount);
                int tmpslot = CompAddLocal(c, tmpvar, 0);
                strcpy(c->current->locals[tmpslot].typename, "any");
                
                ChunkWrite(ch, OPNEWARR, n->line);
                ChunkWriteU16(ch, 0, n->line);
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                for (int i = 0; i < n->call.argc; i++) {
                    if (n->call.isspread[i]) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->call.args[i]);
                        int fnid = CompResolveGlobal(c, "Concatenate", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "Concatenate");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPSTORE, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    } else {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->call.args[i]);
                        int fnid = CompResolveGlobal(c, "append", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "append");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPPOP, n->line);
                    }
                }
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                CompEmitExpr(c, n->call.callee);
                ChunkWrite(ch, OPAPPLY, n->line);
            } else {
                for(int i=0;i<n->call.argc;i++) CompEmitExpr(c,n->call.args[i]);
                int fnid = -1;
                if (n->call.callee->type == NIDENT) {
                    fnid = CompResolveGlobal(c, n->call.callee->sval, n->line);
                }
                for (int i = 0; i < n->call.argc; i++) {
                    if (n->call.args[i]->type == NIDENT) {
                        int rslot = CompResolveLocal(c, n->call.args[i]->sval);
                        if (rslot >= 0) {
                            const char *type = c->current->locals[rslot].typename;
                            if (CompIsNonPrimitiveType(type)) {
                                int shouldmove = 0;
                                if (fnid >= 0 && i < c->fns[fnid]->paramcount) {
                                    const char *ptype = c->fns[fnid]->paramtypes[i];
                                    if (ptype && ptype[0] != '\0' && ptype[0] != '&' && strcmp(ptype, "any") != 0) {
                                        shouldmove = 1;
                                    }
                                }
                                if (shouldmove) {
                                    c->current->locals[rslot].ismoved = 1;
                                }
                            }
                        }
                    }
                }
                int isadtcall = 0;
                if (n->call.callee->type == NMEMBER && n->call.callee->member.obj->type == NIDENT) {
                    for (int i = 0; i < c->enumcount; i++) {
                        if (strcmp(c->enums[i].name, n->call.callee->member.obj->sval) == 0) {
                            char constructorname[256];
                            snprintf(constructorname, sizeof(constructorname), "%s.%s", c->enums[i].name, n->call.callee->member.field);
                            int fnid = CompResolveGlobal(c, constructorname, n->line);
                            if (fnid >= 0) {
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, (uint8_t)n->call.argc, n->line);
                                isadtcall = 1;
                            }
                            break;
                        }
                    }
                    if (!isadtcall) {
                        const char *objname = n->call.callee->member.obj->sval;
                        int slot = CompResolveLocal(c, objname);
                        const char *tname = (slot >= 0) ? c->current->locals[slot].typename : objname;
                        if (slot >= 0 && (strcmp(tname, "any") == 0 || strcmp(tname, "") == 0) && strcmp(objname, "self") == 0 && c->current && strchr(c->current->name, '.')) {
                            static char self_type_buf[128];
                            const char *dot = strchr(c->current->name, '.');
                            size_t tlen = (size_t)(dot - c->current->name);
                            if (tlen < sizeof(self_type_buf)) {
                                strncpy(self_type_buf, c->current->name, tlen);
                                self_type_buf[tlen] = '\0';
                                tname = self_type_buf;
                            }
                        }
                        char fullname[512];
                        snprintf(fullname, sizeof(fullname), "%s.%s", tname, n->call.callee->member.field);
                        int fnid = CompResolveGlobal(c, fullname, n->line);
                        if (fnid < 0) {
                            const char *seps[] = { ".", "<", "::", "_" };
                            for (int si = 0; si < 4 && fnid < 0; si++) {
                                const char *sep = strstr(tname, seps[si]);
                                if (sep && sep > tname) {
                                    char basetname[128];
                                    size_t blen = (size_t)(sep - tname);
                                    if (blen < sizeof(basetname)) {
                                        memcpy(basetname, tname, blen);
                                        basetname[blen] = '\0';
                                        snprintf(fullname, sizeof(fullname), "%s.%s", basetname, n->call.callee->member.field);
                                        fnid = CompResolveGlobal(c, fullname, n->line);
                                    }
                                }
                            }
                        }
                        if (fnid >= 0) {
                            if (slot >= 0 && c->fns[fnid]->paramcount == n->call.argc + 1) {
                                CompEmitExpr(c, n->call.callee->member.obj);
                                for (int a = 0; a < n->call.argc; a++) {
                                    CompEmitExpr(c, n->call.args[a]);
                                }
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, (uint8_t)(n->call.argc + 1), n->line);
                            } else {
                                for (int a = 0; a < n->call.argc; a++) {
                                    CompEmitExpr(c, n->call.args[a]);
                                }
                                ChunkWrite(ch, OPCALL, n->line);
                                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                ChunkWrite(ch, (uint8_t)n->call.argc, n->line);
                            }
                            isadtcall = 1;
                        }
                    }
                }
                if (isadtcall) {
                } else if(n->call.callee->type==NIDENT){
                    int slot=CompResolveLocal(c,n->call.callee->sval);
                    if(slot>=0){
                        ChunkWrite(ch,OPLOAD,n->line);
                        ChunkWriteU16(ch,(uint16_t)slot,n->line);
                        ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                        ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                    } else if (strcmp(n->call.callee->sval, "None") == 0) {
                        int fnid = CompResolveGlobal(c, "Option.None", n->line);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, (uint8_t)n->call.argc, n->line);
                        } else {
                            ChunkWrite(ch,OPLOADGLOBAL,n->line);
                            int gsid=AddStr(c,n->call.callee->sval);
                            ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                            ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                            ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                        }
                    } else {
                        int fnid=CompResolveGlobal(c, n->call.callee->sval, n->line);
                        if(fnid >= 0){
                            ChunkWrite(ch,OPCALL,n->line);
                            ChunkWriteU16(ch,(uint16_t)fnid,n->line);
                            ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                        } else {
                            ChunkWrite(ch,OPLOADGLOBAL,n->line);
                            int gsid=AddStr(c,n->call.callee->sval);
                            ChunkWriteU16(ch,(uint16_t)gsid,n->line);
                            ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                            ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                        }
                    }
                } else {
                    CompEmitExpr(c,n->call.callee);
                    ChunkWrite(ch,OPCALLDYNAMIC,n->line);
                    ChunkWrite(ch,(uint8_t)n->call.argc,n->line);
                }
            }
            break;
        }
        case NMACROCALL: {
            if (n->call.callee->type != NIDENT) {
                CompError(c, n->line, "Macro callee must be an identifier");
                break;
            }
            
            if (strcmp(n->call.callee->sval, "proc_macro") == 0) {
                if (n->call.argc != 2) {
                    CompError(c, n->line, "proc_macro() expects exactly 2 arguments");
                    break;
                }
                Node *fn_ident = n->call.args[0];
                Node *input_expr = n->call.args[1];
                if (fn_ident->type != NIDENT) {
                    CompError(c, n->line, "First argument to proc_macro() must be a function identifier");
                    break;
                }
                
                Compiler *tmpc = CompNew();
                for (int i = 0; i < c->strcount; i++) {
                    AddStr(tmpc, c->strpool[i]);
                }
                CompCloneFns(tmpc, c->fns, c->fncount);
                CompEmitExpr(tmpc, input_expr);
                ChunkWrite(&tmpc->fns[0]->chunk, OPHALT, input_expr->line);
                VM *tmpvm = VMNew();
                VMSync(tmpvm, tmpc, 0);
                VMRun(tmpvm);
                
                AKSValue input_val = ValNull();
                if (tmpvm->maintask && tmpvm->maintask->stacktop > 0) {
                    input_val = ValCopy(tmpvm->maintask->stack[tmpvm->maintask->stacktop - 1]);
                }
                VMFree(tmpvm);
                CompFree(tmpc);
                
                if (ValKind(input_val) != VALSTR) {
                    CompError(c, n->line, "Second argument to proc_macro() must evaluate to a string");
                    ValFree(&input_val);
                    break;
                }
                
                tmpc = CompNew();
                for (int i = 0; i < c->strcount; i++) AddStr(tmpc, c->strpool[i]);
                CompCloneFns(tmpc, c->fns, c->fncount);
                
                Node *macro_call = NodeNew(NCALL, n->line);
                macro_call->call.callee = NodeCopy(fn_ident);
                macro_call->call.argc = 1;
                macro_call->call.args = malloc(sizeof(Node *));
                macro_call->call.args[0] = CompValToNode(input_val, n->line);
                macro_call->call.isspread = calloc(1, sizeof(int));
                macro_call->call.targs = NULL;
                macro_call->call.tc = 0;
                
                CompEmitExpr(tmpc, macro_call);
                ChunkWrite(&tmpc->fns[0]->chunk, OPHALT, n->line);
                
                tmpvm = VMNew();
                VMSync(tmpvm, tmpc, 0);
                VMRun(tmpvm);
                
                AKSValue macro_res = ValNull();
                if (tmpvm->maintask && tmpvm->maintask->stacktop > 0) {
                    macro_res = ValCopy(tmpvm->maintask->stack[tmpvm->maintask->stacktop - 1]);
                }
                
                NodeFree(macro_call);
                ValFree(&input_val);
                VMFree(tmpvm);
                CompFree(tmpc);
                
                if (ValKind(macro_res) != VALSTR) {
                    CompError(c, n->line, "Procedural macro function must return a string of code");
                    ValFree(&macro_res);
                    break;
                }
                
                const char *code_str = ValToStrPtr(macro_res)->data;
                int parser_err = 0;
                extern Node *Parse(const char *source, int *haderror);
                Node *parsed_ast = Parse(code_str, &parser_err);
                ValFree(&macro_res);
                if (parser_err || !parsed_ast) {
                    CompError(c, n->line, "Failed to parse code generated by procedural macro");
                    break;
                }
                
                CompEmitNode(c, parsed_ast);
                NodeFree(parsed_ast);
                break;
            }
            
            int found = -1;
            for (int i = 0; i < c->macrocount; i++) {
                if (strcmp(c->macros[i].name, n->call.callee->sval) == 0 && c->macros[i].pc == n->call.argc) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Macro '%s' with %d arguments not found", n->call.callee->sval, n->call.argc);
                CompError(c, n->line, buf);
                break;
            }
            MacroDecl *macro = &c->macros[found];
            Node *expanded = ASTMacroExpand(macro->body, macro->pnames, n->call.args, macro->pc);
            CompEmitExpr(c, expanded);
            NodeFree(expanded);
            break;
        }
        case NTEMPLATECALL: {
            if (n->call.callee->type != NIDENT) {
                CompError(c, n->line, "Template callee must be an identifier");
                break;
            }
            int found = -1;
            for (int i = 0; i < c->templatecount; i++) {
                if (strcmp(c->templates[i].name, n->call.callee->sval) == 0) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Template function '%s' not found", n->call.callee->sval);
                CompError(c, n->line, buf);
                break;
            }
            TemplateDecl *tmpl = &c->templates[found];
            if (n->call.tc != tmpl->ast->fn.tpc) {
                char buf[256];
                snprintf(buf, sizeof(buf), "Template function '%s' expects %d type arguments, got %d",
                         tmpl->name, tmpl->ast->fn.tpc, n->call.tc);
                CompError(c, n->line, buf);
                break;
            }
            char mangledname[256];
            snprintf(mangledname, sizeof(mangledname), "%s", tmpl->name);
            for (int i = 0; i < n->call.tc; i++) {
                char cleantarg[64];
                snprintf(cleantarg, sizeof(cleantarg), "_%s", n->call.targs[i]);
                strncat(mangledname, cleantarg, sizeof(mangledname) - strlen(mangledname) - 1);
            }
            int fnid = CompResolveGlobal(c, mangledname, n->line);
            if (fnid < 0) {
                Node *inst = NodeCopy(tmpl->ast);
                free(inst->fn.name);
                inst->fn.name = strdup(mangledname);
                TypeSubstitute(inst, tmpl->ast->fn.tparams, n->call.targs, n->call.tc);
                if (inst->fn.tparams) {
                    for (int i = 0; i < tmpl->ast->fn.tpc; i++) free(inst->fn.tparams[i]);
                    free(inst->fn.tparams);
                    inst->fn.tparams = NULL;
                }
                inst->fn.tpc = 0;
                CompPreregisterFns(c, inst);
                CompEmitNode(c, inst);
                NodeFree(inst);
            }
            Node *oldcallee = n->call.callee;
            n->call.callee = NodeNew(NIDENT, n->line);
            n->call.callee->sval = strdup(mangledname);
            n->type = NCALL;
            CompEmitExpr(c, n);
            NodeFree(n->call.callee);
            n->call.callee = oldcallee;
            n->type = NTEMPLATECALL;
            break;
        }
        case NTUPLE: {
            for(int i=0;i<n->tuple.count;i++) CompEmitExpr(c,n->tuple.elems[i]);
            ChunkWrite(ch,OPNEWTUPLE,n->line);
            uint16_t countval = (uint16_t)n->tuple.count;
            if (n->isstack) countval |= 0x8000;
            ChunkWriteU16(ch,countval,n->line);
            break;
        }
        case NARRLIT: {
            int hasspread = 0;
            if (n->arrlit.isspread) {
                for (int i = 0; i < n->arrlit.count; i++) {
                    if (n->arrlit.isspread[i]) { hasspread = 1; break; }
                }
            }
            if (!hasspread) {
                for(int i=0;i<n->arrlit.count;i++) CompEmitExpr(c,n->arrlit.elems[i]);
                ChunkWrite(ch,OPNEWARR,n->line);
                uint16_t countval = (uint16_t)n->arrlit.count;
                if (n->isstack) countval |= 0x8000;
                ChunkWriteU16(ch,countval,n->line);
            } else {
                char tmpvar[64];
                snprintf(tmpvar, sizeof(tmpvar), "arrtmp%d", c->current->localcount);
                int tmpslot = CompAddLocal(c, tmpvar, 0);
                strcpy(c->current->locals[tmpslot].typename, "any");
                
                ChunkWrite(ch, OPNEWARR, n->line);
                uint16_t countval = 0;
                if (n->isstack) countval |= 0x8000;
                ChunkWriteU16(ch, countval, n->line);
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                for (int i = 0; i < n->arrlit.count; i++) {
                    if (n->arrlit.isspread[i]) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->arrlit.elems[i]);
                        int fnid = CompResolveGlobal(c, "Concatenate", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "Concatenate");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPSTORE, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    } else {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                        CompEmitExpr(c, n->arrlit.elems[i]);
                        int fnid = CompResolveGlobal(c, "append", 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                            ChunkWrite(ch, 2, n->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, n->line);
                            int gsid = AddStr(c, "append");
                            ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                            ChunkWrite(ch, OPCALL, n->line);
                            ChunkWriteU16(ch, 65535, n->line);
                            ChunkWrite(ch, 2, n->line);
                        }
                        ChunkWrite(ch, OPPOP, n->line);
                    }
                }
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            }
            break;
        }
        case NMAPLIT: {
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "maptmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);
            strcpy(c->current->locals[tmpslot].typename, "any");
            
            int tid = AddStr(c, "Object");
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            uint16_t structval = (uint16_t)tid;
            if (n->isstack) structval |= 0x8000;
            ChunkWriteU16(ch, structval, n->line);
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            for (int i = 0; i < n->maplit.count; i++) {
                CompEmitExpr(c, n->maplit.vals[i]);
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                int fid = AddStr(c, n->maplit.keys[i]);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            ChunkWrite(ch, OPLOAD, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            break;
        }
        case NINDEX: {
            if (n->index.idx->type == NRANGE) {
                CompEmitExpr(c, n->index.arr);
                if (n->index.idx->range.start) {
                    CompEmitExpr(c, n->index.idx->range.start);
                } else {
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 0, n->line);
                }
                if (n->index.idx->range.end) {
                    CompEmitExpr(c, n->index.idx->range.end);
                } else {
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 2147483647LL, n->line);
                }
                int fnid = CompResolveGlobal(c, "slice", 0);
                if (fnid < 0) {
                    fnid = CompNewFn(c, "slice")->id;
                }
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                ChunkWrite(ch, 3, n->line);
            } else {
                CompEmitExpr(c,n->index.arr);
                CompEmitExpr(c,n->index.idx);
                ChunkWrite(ch,OPARRGET,n->line);
            }
            break;
        }
        case NMEMBER: {
            int isenum = 0;
            if (n->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, n->member.obj->sval) == 0) {
                        isenum = 1;
                        int varidx = -1;
                        for (int v = 0; v < c->enums[i].count; v++) {
                            if (strcmp(c->enums[i].members[v], n->member.field) == 0) {
                                varidx = v;
                                break;
                            }
                        }
                        if (varidx >= 0) {
                            if (c->enums[i].isadt) {
                                char variantfullname[256];
                                snprintf(variantfullname, sizeof(variantfullname), "%s.%s", c->enums[i].name, c->enums[i].members[varidx]);
                                int fnid = CompResolveGlobal(c, variantfullname, 0);
                                if (fnid >= 0) {
                                    if (c->fns[fnid]->paramcount == 0) {
                                        ChunkWrite(ch, OPCALL, n->line);
                                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                        ChunkWrite(ch, 0, n->line);
                                    } else {
                                        ChunkWrite(ch, OPPUSHFN, n->line);
                                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                                    }
                                } else {
                                    CompError(c, n->line, "Could not resolve ADT variant constructor");
                                }
                            } else {
                                int64_t val = c->enums[i].values[varidx];
                                ChunkWrite(ch, OPPUSHINT, n->line);
                                ChunkWriteI64(ch, val, n->line);
                            }
                        } else {
                            CompError(c, n->line, "Enum does not contain variant");
                        }
                        break;
                    }
                }
            }
            int isglobalfn = 0;
            if (!isenum && n->member.obj->type == NIDENT) {
                char fullname[512];
                snprintf(fullname, sizeof(fullname), "%s.%s", n->member.obj->sval, n->member.field);
                int fnid = CompResolveGlobal(c, fullname, n->line);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPPUSHFN, n->line);
                    ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                    isglobalfn = 1;
                }
            }
            if (!isenum && !isglobalfn) {
                CompEmitExpr(c,n->member.obj);
                int fid=AddStr(c,n->member.field);
                ChunkWrite(ch,OPGETFIELD,n->line);
                ChunkWriteU16(ch,(uint16_t)fid,n->line);
            }
            break;
        }
        case NINC: {
            if(n->incdec.expr->type==NIDENT){
                int slot=CompResolveLocal(c,n->incdec.expr->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                        CompError(c, n->line, buf);
                    }
                    ChunkWrite(ch,OPLOAD,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPINC,n->line);
                    ChunkWrite(ch,OPSTORE,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                } else {
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], n->incdec.expr->sval) == 0) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                            CompError(c, n->line, buf);
                            break;
                        }
                    }
                }
            }
            break;
        }
        case NDEC: {
            if(n->incdec.expr->type==NIDENT){
                int slot=CompResolveLocal(c,n->incdec.expr->sval);
                if(slot>=0){
                    if (c->current->locals[slot].isconst) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                        CompError(c, n->line, buf);
                    }
                    ChunkWrite(ch,OPLOAD,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                    ChunkWrite(ch,OPDUP,n->line);
                    ChunkWrite(ch,OPDEC,n->line);
                    ChunkWrite(ch,OPSTORE,n->line);
                    ChunkWriteU16(ch,(uint16_t)slot,n->line);
                } else {
                    for (int gi = 0; gi < c->const_global_count; gi++) {
                        if (strcmp(c->const_globals[gi], n->incdec.expr->sval) == 0) {
                            char buf[256];
                            snprintf(buf, sizeof(buf), "cannot assign to const variable '%s'", n->incdec.expr->sval);
                            CompError(c, n->line, buf);
                            break;
                        }
                    }
                }
            }
            break;
        }
        case NNEW: {
            char mangledname[256];
            if (n->newobj.tc > 0) {
                int len = CompClampPos(0, snprintf(mangledname, sizeof(mangledname), "%s", n->newobj.name), sizeof(mangledname));
                for (int i = 0; i < n->newobj.tc; i++) {
                    char argmangled[128];
                    CompMangleTypeName(n->newobj.targs[i], argmangled, sizeof(argmangled));
                    int w = snprintf(mangledname + len, sizeof(mangledname) - (size_t)len, "_%s", argmangled);
                    len = CompClampPos(len, w, sizeof(mangledname));
                }
                
                int templateidx = -1;
                for (int i = 0; i < c->templatecount; i++) {
                    if (strcmp(c->templates[i].name, n->newobj.name) == 0) {
                        templateidx = i;
                        break;
                    }
                }
                
                if (templateidx >= 0) {
                    int instcount = 0;
                    size_t tmpllen = strlen(c->templates[templateidx].name);
                    for (int i = 0; i < c->structcount; i++) {
                        if (strncmp(c->structs[i].name, c->templates[templateidx].name, tmpllen) == 0 &&
                            c->structs[i].name[tmpllen] == '_') {
                            instcount++;
                        }
                    }
                    if (instcount >= 16) {
                        char buf[256];
                        snprintf(buf, sizeof(buf), "Warning: template '%s' instantiated with more than 16 different type arguments", c->templates[templateidx].name);
                        CompWarning(c, n->line, buf);
                    }

                    int alreadycompiled = 0;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, mangledname) == 0) {
                            alreadycompiled = 1;
                            break;
                        }
                    }
                    
                    if (!alreadycompiled) {
                        Node *templateast = c->templates[templateidx].ast;
                        
                        for (int i = 0; i < c->templates[templateidx].constraintcount; i++) {
                            const char *paramname = c->templates[templateidx].constraintparams[i];
                            const char *boundtype = c->templates[templateidx].constrainttypes[i];
                            
                            int targidx = -1;
                            for (int j = 0; j < templateast->strct.tpc; j++) {
                                if (strcmp(templateast->strct.tparams[j], paramname) == 0) {
                                    targidx = j;
                                    break;
                                }
                            }
                            if (targidx >= 0 && targidx < n->newobj.tc) {
                                const char *targtype = n->newobj.targs[targidx];
                                char *boundsubstituted = strdup(boundtype);
                                SubstituteTypes(&boundsubstituted, templateast->strct.tparams, templateast->strct.tpc, n->newobj.targs, n->newobj.tc);
                                
                                if (!CompTypesCompatible(c, boundsubstituted, targtype)) {
                                    char buf[512];
                                    snprintf(buf, sizeof(buf), "TypeError: type '%s' does not satisfy constraint '%s' for parameter '%s'", targtype, boundsubstituted, paramname);
                                    CompError(c, n->line, buf);
                                }
                                free(boundsubstituted);
                            }
                        }

                        Node *concrete = NodeCopy(templateast);
                        
                        free(concrete->strct.name);
                        concrete->strct.name = strdup(mangledname);
                        concrete->strct.tpc = 0;
                        if (concrete->strct.tparams) {
                            for (int i = 0; i < templateast->strct.tpc; i++) {
                                free(concrete->strct.tparams[i]);
                            }
                            free(concrete->strct.tparams);
                            concrete->strct.tparams = NULL;
                        }
                        
                        for (int j = 0; j < concrete->strct.fc; j++) {
                            SubstituteTypes(&concrete->strct.ftypes[j], templateast->strct.tparams, templateast->strct.tpc, n->newobj.targs, n->newobj.tc);
                        }
                        
                        CompEmitNode(c, concrete);
                        NodeFree(concrete);
                    }
                }
            } else {
                strncpy(mangledname, n->newobj.name, sizeof(mangledname) - 1);
                mangledname[sizeof(mangledname) - 1] = '\0';
            }
            
            int tid = AddStr(c, mangledname);
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            uint16_t structval = (uint16_t)tid;
            if (n->isstack) structval |= 0x8000;
            ChunkWriteU16(ch, structval, n->line);
            
            int structidx = -1;
            for (int i = 0; i < c->structcount; i++) {
                if (strcmp(c->structs[i].name, mangledname) == 0) {
                    structidx = i;
                    break;
                }
            }
            if (structidx >= 0) {
                CompilerStruct *s = &c->structs[structidx];
                if (s->ic > 0 || s->fc > 0) {
                    int tmpslot = CompResolveLocal(c, "newstructtmp");
                    if (tmpslot < 0) {
                        tmpslot = CompAddLocal(c, "newstructtmp", 0);
                    }
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                    EmitStructTraitMetadata(c, tmpslot, s, n->line);
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                }
            }
            break;
        }
        case NCOALESCE: {
            CompEmitExpr(c, n->coalesce.left);
            int jumpoffset = ChunkEmitJump(ch, OPCOALESCE, n->line);
            CompEmitExpr(c, n->coalesce.right);
            ChunkPatchJump(ch, jumpoffset);
            break;
        }
        case NOPTCHAIN: {
            CompEmitExpr(c, n->optchain.obj);
            int nulljump = ChunkEmitJump(ch, OPJUMPIFNULL, n->line);
            if (n->optchain.field) {
                int fid = AddStr(c, n->optchain.field);
                ChunkWrite(ch, OPGETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
            } else {
                CompEmitExpr(c, n->optchain.idx);
                ChunkWrite(ch, OPARRGET, n->line);
            }
            ChunkPatchJump(ch, nulljump);
            break;
        }
        case NRANGE: {
            CompEmitExpr(c, n->range.start);
            CompEmitExpr(c, n->range.end);
            ChunkWrite(ch, OPRANGE, n->line);
            break;
        }
        case NAWAIT: {
            CompEmitExpr(c, n->awaitn.expr);
            if (n->awaitn.timeout) {
                CompEmitExpr(c, n->awaitn.timeout);
            } else {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            ChunkWrite(ch, OPAWAIT, n->line);
            break;
        }
        case NSPAWN: {
            Node *call = n->spawnn.expr;
            if (call->type == NCALL) {
                if (c->borrow_checker_enabled) {
                    for (int i = 0; i < call->call.argc; i++) {
                        Node *arg = call->call.args[i];
                        if (arg->type == NUNOP && (!strcmp(arg->unop.op, "&mut") || !strcmp(arg->unop.op, "&"))) {
                            Diagnostic diag;
                            char dmsg[256];
                            snprintf(dmsg, sizeof(dmsg), "cannot pass reference across task boundary: task boundaries require Send types");
                            DiagnosticInit(&diag, DIAG_ERROR, "E0277", dmsg);
                            const char *srcfile = (c && c->currentfilepath[0]) ? c->currentfilepath : "";
                            if (srcfile[0] != '\0' && arg->line > 0) {
                                DiagnosticAddSpan(&diag, srcfile, arg->line, 1, 4, "reference passed across spawn", 1);
                            }
                            DiagnosticSetNote(&diag, "references cannot cross task boundaries; use clone() or pass owned data");
                            DiagnosticSetHelp(&diag, "consider cloning the value or communicating through channels");
                            DiagnosticEmit(&diag);
                            CompError(c, arg->line, "BorrowError: cannot pass reference across task boundary; task boundaries require Send types");
                        }
                    }
                }
                for (int i = 0; i < call->call.argc; i++) CompEmitExpr(c, call->call.args[i]);
                if (call->call.callee->type == NIDENT) {
                    int slot = CompResolveLocal(c, call->call.callee->sval);
                    if (slot >= 0) {
                        ChunkWrite(ch, OPLOAD, call->line);
                        ChunkWriteU16(ch, (uint16_t)slot, call->line);
                        ChunkWrite(ch, OPSPAWN, call->line);
                        ChunkWriteU16(ch, 65535, call->line);
                        ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                    } else {
                        int fnid = CompResolveGlobal(c, call->call.callee->sval, 0);
                        if (fnid >= 0) {
                            ChunkWrite(ch, OPSPAWN, call->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, call->line);
                            int gsid = AddStr(c, call->call.callee->sval);
                            ChunkWriteU16(ch, (uint16_t)gsid, call->line);
                            ChunkWrite(ch, OPSPAWN, call->line);
                            ChunkWriteU16(ch, 65535, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        }
                    }
                } else {
                    CompEmitExpr(c, call->call.callee);
                    ChunkWrite(ch, OPSPAWN, call->line);
                    ChunkWriteU16(ch, 65535, call->line);
                    ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                }
            } else {
                CompError(c, n->line, "spawn must be followed by a function call");
            }
            break;
        }
        case NPERFORM: {
            char full_op[256];
            if (n->performn.effectname) {
                snprintf(full_op, sizeof(full_op), "%s.%s", n->performn.effectname, n->performn.opname);
            } else {
                snprintf(full_op, sizeof(full_op), "%s", n->performn.opname);
            }
            int strid = AddStr(c, full_op);
            for (int i = 0; i < n->performn.argcount; i++) {
                CompEmitExpr(c, n->performn.args[i]);
            }
            ChunkWrite(ch, OP_EFFECT_PERFORM, n->line);
            ChunkWriteU16(ch, (uint16_t)strid, n->line);
            ChunkWrite(ch, (uint8_t)n->performn.argcount, n->line);
            break;
        }
        case NHANDLE: {
            char hmap_var[64];
            snprintf(hmap_var, sizeof(hmap_var), "__hmap_%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, hmap_var, 0);

            int map_sid = AddStr(c, "EffectHandlerMap");
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            ChunkWriteU16(ch, (uint16_t)map_sid, n->line);
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);

            for (int i = 0; i < n->handlen.count; i++) {
                int fsid = AddStr(c, n->handlen.opnames[i]);
                CompEmitExpr(c, n->handlen.handlers[i]);
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fsid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }

            ChunkWrite(ch, OPLOAD, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            ChunkWrite(ch, OP_EFFECT_PUSH, n->line);
            CompEmitExpr(c, n->handlen.body);
            ChunkWrite(ch, OP_EFFECT_POP, n->line);
            break;
        }
        case NRESUME: {
            if (n->resumen.expr) {
                CompEmitExpr(c, n->resumen.expr);
            } else {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            ChunkWrite(ch, OP_EFFECT_RESUME, n->line);
            break;
        }
        case NATOMIC: {
            int retry_label = ch->count;
            int fn_begin = CompResolveGlobal(c, "AtomicBegin", 0);
            if (fn_begin >= 0) {
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)fn_begin, n->line);
                ChunkWrite(ch, 0, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            if (n->atomicn.body && n->atomicn.body->type == NBLOCK) {
                CompEmitNode(c, n->atomicn.body);
            } else if (n->atomicn.body) {
                CompEmitExpr(c, n->atomicn.body);
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            int fn_commit = CompResolveGlobal(c, "AtomicCommit", 0);
            if (fn_commit >= 0) {
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)fn_commit, n->line);
                ChunkWrite(ch, 0, n->line);
            } else {
                ChunkWrite(ch, OPPUSHBOOL, n->line);
                ChunkWrite(ch, 1, n->line);
            }
            
            int commit_ok_jump = ChunkEmitJump(ch, OPJUMP, n->line);
            (void)ChunkEmitJump(ch, OPJUMP, n->line);
            
            // Rewrite retry logic: if commit returns false, jump back to retry_label
            ChunkPatchJump(ch, commit_ok_jump);
            // check top of stack bool
            int pass_jump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            // If commit was true: jump over backward jump
            int done_jump = ChunkEmitJump(ch, OPJUMP, n->line);
            
            // If commit was false: loop back
            ChunkPatchJump(ch, pass_jump);
            ChunkWrite(ch, OPJUMP, n->line);
            int32_t back = (int32_t)(retry_label - ch->count - 4);
            ChunkWriteI32(ch, back, n->line);
            
            ChunkPatchJump(ch, done_jump);
            ChunkWrite(ch, OPPUSHNULL, n->line);
            break;
        }
        case NMACRODECL: {
            int m_idx = -1;
            for (int i = 0; i < c->macrocount; i++) {
                if (strcmp(c->macros[i].name, n->fn.name) == 0 && c->macros[i].pc == n->fn.pc) {
                    m_idx = i;
                    break;
                }
            }
            MacroDecl *m;
            if (m_idx >= 0) {
                m = &c->macros[m_idx];
                NodeFree(m->body);
                for (int p = 0; p < m->pc; p++) free(m->pnames[p]);
                free(m->pnames);
            } else {
                if (c->macrocount >= 128) {
                    CompError(c, n->line, "Too many macros registered");
                    break;
                }
                COMP_ENSURE_CAP(c->macros, c->macrocount, c->macrocap, MacroDecl); m = &c->macros[c->macrocount++];
            }
            strncpy(m->name, n->fn.name, 127);
            m->body = NodeCopy(n->fn.body);
            m->pc = n->fn.pc;
            m->pnames = malloc(n->fn.pc * sizeof(char*));
            for (int i = 0; i < n->fn.pc; i++) {
                m->pnames[i] = strdup(n->fn.pnames[i]);
            }
            break;
        }
        case NFNDECL: {
            if (n->fn.isgen) {
                DesugArgEn(c, n);
            }
            if (n->fn.tpc > 0) {
                if (c->templatecount >= 128) {
                    CompError(c, n->line, "Too many templates registered");
                    break;
                }
                COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                strncpy(t->name, n->fn.name, 127);
                t->ast = NodeCopy(n);
                break;
            }
            VerifyFnContracts(c, n);
            if (!n->fn.name) {
                static int anonFnCount = 0;
                char anonName[64];
                snprintf(anonName, sizeof(anonName), "__anon_fn_%d", anonFnCount++);
                n->fn.name = strdup(anonName);
            }
            FnProto *parent = c->current;
            FnProto *fn = NULL;
            for (int i = 0; i < c->fncount; i++) {
                if (c->fns[i] && c->fns[i]->name[0] && strcmp(c->fns[i]->name, n->fn.name) == 0) {
                    fn = c->fns[i];
                    break;
                }
            }
            if (!fn) fn = CompNewFn(c, n->fn.name);
            if (!fn) break;
            CompSetFnAst(fn, n);
            fn->paramcount = n->fn.pc;
            fn->isasync = n->fn.isasync;
            fn->is_simd = n->fn.is_simd;
            fn->is_adaptive = n->fn.is_adaptive;
            fn->sec_flags = n->fn.sec_flags;
            fn->is_zkprove = n->fn.is_zkprove;
            fn->is_dp = n->fn.is_dp;
            fn->is_ephemeral = n->fn.is_ephemeral;
            fn->is_realtime = n->fn.is_realtime;
            fn->realtime_budget = n->fn.realtime_budget;
            if (n->fn.ret) strncpy(fn->rettype, n->fn.ret, 63);
            else strcpy(fn->rettype, "any");
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.ptypes[i]) strncpy(fn->paramtypes[i], n->fn.ptypes[i], 63);
                else strcpy(fn->paramtypes[i], "any");
            }
            if (c->type_checking_enabled) {
                ChkStaticRecUrsion(c, n->fn.body, n->fn.name, 0);
            }
            c->current = fn;
            fn->scopedepth = 0;
            for (int i = 0; i < n->fn.pc; i++) {
                int slot = CompAddLocal(c, n->fn.pnames[i], 0);
                if (slot >= 0) {
                    strncpy(c->current->locals[slot].typename, fn->paramtypes[i], 63);
                }
            }
            CompCheckBorrows(c, n->fn.body, n->fn.body);
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.pdefaults && n->fn.pdefaults[i]) {
                    int slot = CompResolveLocal(c, n->fn.pnames[i]);
                    if (slot >= 0) {
                        ChunkWrite(&fn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)slot, n->line);
                        ChunkWrite(&fn->chunk, OPPUSHNULL, n->line);
                        ChunkWrite(&fn->chunk, OPEQ, n->line);
                        
                        int jumpoffset = ChunkEmitJump(&fn->chunk, OPJUMPIFFALSE, n->line);
                        CompEmitExpr(c, n->fn.pdefaults[i]);
                        ChunkWrite(&fn->chunk, OPSTORE, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)slot, n->line);
                        
                        ChunkPatchJump(&fn->chunk, jumpoffset);
                    }
                }
            }
            if (n->fn.req_count > 0) {
                for (int i = 0; i < n->fn.req_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PreconditionViolated: %s failed", n->fn.name ? n->fn.name : "fn");
                    CompileContractCheck(c, n->fn.requires[i], err_msg, n->line);
                }
            }
            if (n->fn.ens_count > 0) {
                CompAddLocal(c, "result", 0);
            }
            if (n->fn.isvariadic) {
                ChunkWrite(&fn->chunk, OPRESTARGS, n->line);
                ChunkWrite(&fn->chunk, (uint8_t)(fn->paramcount - 1), n->line);
            }
            CompEmitNode(c, n->fn.body);
            if (n->fn.ens_count > 0) {
                int res_slot = CompResolveLocal(c, "result");
                if (res_slot >= 0) {
                    ChunkWrite(&fn->chunk, OPPUSHNULL, n->line);
                    ChunkWrite(&fn->chunk, OPSTORE, n->line);
                    ChunkWriteU16(&fn->chunk, (uint16_t)res_slot, n->line);
                }
                for (int i = 0; i < n->fn.ens_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PostconditionViolated: %s failed", n->fn.name ? n->fn.name : "fn");
                    CompileContractCheck(c, n->fn.ensures[i], err_msg, n->line);
                }
            }
            ChunkWrite(&fn->chunk, OPRETURN, n->line);
            c->current = parent;

            ChunkWrite(ch, OPPUSHFN, n->line);
            ChunkWriteU16(ch, (uint16_t)fn->id, n->line);
            break;
        }
        case NBLOCK: {
            c->current->scopedepth++;
            for (int i = 0; i < n->block.count; i++) {
                if (i == n->block.count - 1) {
                    if (n->block.stmts[i]->type == NRETURN) {
                        Node *retstmt = n->block.stmts[i];
                        if (retstmt->single.expr) {
                            CompEmitExpr(c, retstmt->single.expr);
                        } else {
                            ChunkWrite(ch, OPPUSHNULL, n->line);
                        }
                    } else if (n->block.stmts[i]->type == NEXPRSTMT) {
                        CompEmitExpr(c, n->block.stmts[i]->single.expr);
                    } else {
                        CompEmitNode(c, n->block.stmts[i]);
                        ChunkWrite(ch, OPPUSHNULL, n->line);
                    }
                } else {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            if (n->block.count == 0) {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            c->current->scopedepth--;
            break;
        }
        case NSTRUCTINIT: {
            /* Struct initializer / spread update.
               { ...base, field1: v1, field2: v2 }  -> clone base then set fields
               TypeName { field1: v1, ... }          -> OPNEWSTRUCT then set fields */
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "__si_tmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);

            if (n->structinit.spread) {
                /* Evaluate the spread (base) expression, clone it */
                CompEmitExpr(c, n->structinit.spread);
                ChunkWrite(ch, OPCLONESTRUCT, n->line);
            } else {
                /* Create a fresh struct */
                const char *tname = n->structinit.typename ? n->structinit.typename : "Object";
                int tid = AddStr(c, tname);
                ChunkWrite(ch, OPNEWSTRUCT, n->line);
                uint16_t structval = (uint16_t)tid;
                if (n->isstack) structval |= 0x8000;
                ChunkWriteU16(ch, structval, n->line);
            }
            /* Store clone/new struct in temp slot */
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);

            if (!n->structinit.spread && n->structinit.typename) {
                for (int si = 0; si < c->structcount; si++) {
                    if (strcmp(c->structs[si].name, n->structinit.typename) == 0) {
                        EmitStructTraitMetadata(c, tmpslot, &c->structs[si], n->line);
                        break;
                    }
                }
            }

            /* Override / add each field */
            for (int i = 0; i < n->structinit.fc; i++) {
                CompEmitExpr(c, n->structinit.fvals[i]);
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                int fid = AddStr(c, n->structinit.fnames[i]);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            /* Leave the struct on the stack */
            ChunkWrite(ch, OPLOAD, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            break;
        }
        case NCHAINEDCMP: {
            /* Chained comparison: a < b < c  =>  (a < b) && (b < c)
               To avoid double-evaluating intermediate expressions we store each
               in a fresh temp local after first use. */
            int cnt = n->chainedcmp.count; /* number of expressions (ops = cnt-1) */
            if (cnt < 2) {
                /* degenerate - emit first expr as bool */
                CompEmitExpr(c, n->chainedcmp.exprs[0]);
                break;
            }

            /* Allocate temp slots for expressions [1 .. cnt-2] (the middle ones). */
            int *slots = malloc((cnt) * sizeof(int));
            slots[0] = -1; /* left-most expr evaluated fresh each time */
            for (int i = 1; i < cnt - 1; i++) {
                char sv[64];
                snprintf(sv, sizeof(sv), "__cmp_t%d_%d", n->line, i);
                slots[i] = CompAddLocal(c, sv, 0);
            }
            slots[cnt - 1] = -1;

            /* Jump list to short-circuit on false */
            int *falsejumps = malloc((cnt - 1) * sizeof(int));
            int falsejumpcnt = 0;

            for (int i = 0; i < cnt - 1; i++) {
                /* Emit left operand */
                if (i == 0) {
                    CompEmitExpr(c, n->chainedcmp.exprs[0]);
                } else {
                    /* Already stored in temp slot i */
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)slots[i], n->line);
                }
                /* Emit right operand */
                CompEmitExpr(c, n->chainedcmp.exprs[i + 1]);
                /* If it's a middle expr, store a copy in its slot */
                if (i + 1 < cnt - 1) {
                    ChunkWrite(ch, OPDUP, n->line);
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)slots[i + 1], n->line);
                }
                /* Emit comparison binary op */
                const char *op = n->chainedcmp.ops[i];
                if      (strcmp(op, "<")  == 0) ChunkWrite(ch, OPLT,  n->line);
                else if (strcmp(op, ">")  == 0) ChunkWrite(ch, OPGT,  n->line);
                else if (strcmp(op, "<=") == 0) ChunkWrite(ch, OPLTE, n->line);
                else if (strcmp(op, ">=") == 0) ChunkWrite(ch, OPGTE, n->line);
                else ChunkWrite(ch, OPLT, n->line); /* fallback */

                /* Short-circuit: if false jump over remaining comparisons */
                if (i < cnt - 2) {
                    falsejumps[falsejumpcnt++] = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
                }
            }

            /* All comparisons true - result is already on stack */
            int endjump = ChunkEmitJump(ch, OPJUMP, n->line);

            /* Patch false jumps to here: push false */
            for (int i = 0; i < falsejumpcnt; i++) {
                ChunkPatchJump(ch, falsejumps[i]);
            }
            /* Pop the leftover comparison result from short-circuited path */
            /* (OPJUMPIFFALSE pops, so nothing to pop here) */
            ChunkWrite(ch, OPPUSHBOOL, n->line);
            ChunkWrite(ch, 0, n->line); /* false */

            ChunkPatchJump(ch, endjump);

            free(slots);
            free(falsejumps);
            break;
        }
        case NNURSERY:
        case NREGION:
        case NMATCH:
            CompEmitNode(c, n);
            break;
        case NTERNARY: {
            CompEmitExpr(c, n->ternary.cond);
            int else_jump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            CompEmitExpr(c, n->ternary.tval);
            int end_jump = ChunkEmitJump(ch, OPJUMP, n->line);
            ChunkPatchJump(ch, else_jump);
            CompEmitExpr(c, n->ternary.fval);
            ChunkPatchJump(ch, end_jump);
            break;
        }
        case NCONST_EVAL: {
            CompRunCTFE(c, n->single.expr, n->line);
            break;
        }
        case NASM: {
            int strid = AddStr(c, n->asmstmt.code ? n->asmstmt.code : "");
            ChunkWrite(ch, OPASM, n->line);
            ChunkWriteU16(ch, (uint16_t)strid, n->line);
            break;
        }
        default:
            fprintf(stderr, "[emitexpr] unknown node type: %d\n", n->type);
            CompError(c,n->line,"Unknown expression node");
    }
}

void EmitPatternCheck(Compiler *c, Node *pat, int valslot, int *failjumps, int *failcount) {
    Chunk *ch = &c->current->chunk;
    int line = pat->line;
    
    switch (pat->type) {
        case NIDENT: {
            if (strcmp(pat->sval, "_") == 0) {
                break;
            }
            int is_zero_variant = 0;
            int is_scalar_variant = 0;
            int64_t scalar_variant_val = 0;
            char z_enumname[128] = "";
            char z_variantname[256] = "";
            const char *sep = strstr(pat->sval, "::");
            if (!sep) sep = strchr(pat->sval, '.');
            if (sep) {
                char pre[128];
                size_t plen = (size_t)(sep - pat->sval);
                if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                strncpy(pre, pat->sval, plen);
                pre[plen] = '\0';
                const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pre) == 0) {
                        for (int m = 0; m < c->enums[i].count; m++) {
                            if (strcmp(c->enums[i].members[m], post) == 0) {
                                if (c->enums[i].isadt) {
                                    char checkname[256];
                                    snprintf(checkname, sizeof(checkname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    int fnid = CompResolveGlobal(c, checkname, 0);
                                    if (fnid >= 0 && c->fns[fnid]->paramcount == 0) {
                                        is_zero_variant = 1;
                                        snprintf(z_enumname, sizeof(z_enumname), "%s", c->enums[i].name);
                                        snprintf(z_variantname, sizeof(z_variantname), "%s", checkname);
                                    }
                                } else {
                                    is_scalar_variant = 1;
                                    scalar_variant_val = c->enums[i].values[m];
                                }
                                break;
                            }
                        }
                        break;
                    }
                }
            } else if (strcmp(pat->sval, "None") == 0) {
                int fnid = CompResolveGlobal(c, "Option.None", 0);
                if (fnid >= 0 && c->fns[fnid]->paramcount == 0) {
                    is_zero_variant = 1;
                    strcpy(z_enumname, "Option");
                    strcpy(z_variantname, "Option.None");
                }
            } else {
                for (int i = 0; i < c->enumcount; i++) {
                    for (int m = 0; m < c->enums[i].count; m++) {
                        if (strcmp(c->enums[i].members[m], pat->sval) == 0) {
                            if (c->enums[i].isadt) {
                                char checkname[256];
                                snprintf(checkname, sizeof(checkname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                int fnid = CompResolveGlobal(c, checkname, 0);
                                if (fnid >= 0 && c->fns[fnid]->paramcount == 0) {
                                    is_zero_variant = 1;
                                    snprintf(z_enumname, sizeof(z_enumname), "%s", c->enums[i].name);
                                    snprintf(z_variantname, sizeof(z_variantname), "%s", checkname);
                                    break;
                                }
                            } else {
                                is_scalar_variant = 1;
                                scalar_variant_val = c->enums[i].values[m];
                                break;
                            }
                        }
                    }
                    if (is_zero_variant || is_scalar_variant) break;
                }
            }
            if (is_zero_variant) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int enumstr = AddStr(c, z_enumname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)enumstr, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int tagfid = AddStr(c, "$tag");
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)tagfid, line);
                
                int varstrid = AddStr(c, z_variantname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)varstrid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                break;
            }
            if (is_scalar_variant) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPPUSHINT, line);
                ChunkWriteI64(ch, scalar_variant_val, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                break;
            }
            int slot = CompAddLocal(c, pat->sval, 0);
            if (slot >= 0) {
                strcpy(c->current->locals[slot].typename, "any");
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPSTORE, line);
                ChunkWriteU16(ch, (uint16_t)slot, line);
            }
            break;
        }
        case NINT:
        case NFLOAT:
        case NSTR:
        case NBOOL:
        case NNULL: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            CompEmitExpr(c, pat);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            break;
        }
        case NORPAT: {
            int leftfails[256];
            int leftfailcount = 0;
            EmitPatternCheck(c, pat->orpat.left, valslot, leftfails, &leftfailcount);
            int successjump = ChunkEmitJump(ch, OPJUMP, line);
            for (int j = 0; j < leftfailcount; j++) {
                ChunkPatchJump(ch, leftfails[j]);
            }
            EmitPatternCheck(c, pat->orpat.right, valslot, failjumps, failcount);
            ChunkPatchJump(ch, successjump);
            break;
        }
        case NSTRUCTPAT: {
            if (pat->structpat.name) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int strid = AddStr(c, pat->structpat.name);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)strid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            }
            for (int i = 0; i < pat->structpat.count; i++) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int fid = AddStr(c, pat->structpat.fields[i]);
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)fid, line);
                
                char fieldtmp[64];
                snprintf(fieldtmp, sizeof(fieldtmp), "fldtmp%d", c->current->localcount);
                int fieldslot = CompAddLocal(c, fieldtmp, 0);
                if (fieldslot >= 0) {
                    strcpy(c->current->locals[fieldslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, line);
                    ChunkWriteU16(ch, (uint16_t)fieldslot, line);
                    EmitPatternCheck(c, pat->structpat.patterns[i], fieldslot, failjumps, failcount);
                }
            }
            break;
        }
        case NTUPLEPAT: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            ChunkWrite(ch, OPTYPEOF, line);
            int strid = AddStr(c, "tuple");
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)strid, line);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            int lenfn = CompResolveGlobal(c, "Length", 0);
            if (lenfn >= 0) {
                ChunkWrite(ch, OPCALL, line);
                ChunkWriteU16(ch, (uint16_t)lenfn, line);
                ChunkWrite(ch, 1, line);
            } else {
                ChunkWrite(ch, OPLOADGLOBAL, line);
                int lensid = AddStr(c, "Length");
                ChunkWriteU16(ch, (uint16_t)lensid, line);
                ChunkWrite(ch, OPCALLDYNAMIC, line);
                ChunkWrite(ch, 1, line);
            }
            ChunkWrite(ch, OPPUSHINT, line);
            ChunkWriteI64(ch, pat->tuplepat.count, line);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            for (int i = 0; i < pat->tuplepat.count; i++) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPPUSHINT, line);
                ChunkWriteI64(ch, i, line);
                ChunkWrite(ch, OPARRGET, line);
                
                char elemtmp[64];
                snprintf(elemtmp, sizeof(elemtmp), "tupletmp%d", c->current->localcount);
                int elemslot = CompAddLocal(c, elemtmp, 0);
                if (elemslot >= 0) {
                    strcpy(c->current->locals[elemslot].typename, "any");
                    ChunkWrite(ch, OPSTORE, line);
                    ChunkWriteU16(ch, (uint16_t)elemslot, line);
                    EmitPatternCheck(c, pat->tuplepat.patterns[i], elemslot, failjumps, failcount);
                }
            }
            break;
        }
        case NARRPAT: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            ChunkWrite(ch, OPTYPEOF, line);
            int strid = AddStr(c, "array");
            ChunkWrite(ch, OPPUSHSTR, line);
            ChunkWriteU16(ch, (uint16_t)strid, line);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            int lenfn = CompResolveGlobal(c, "Length", 0);
            if (lenfn >= 0) {
                ChunkWrite(ch, OPCALL, line);
                ChunkWriteU16(ch, (uint16_t)lenfn, line);
                ChunkWrite(ch, 1, line);
            } else {
                ChunkWrite(ch, OPLOADGLOBAL, line);
                int lensid = AddStr(c, "Length");
                ChunkWriteU16(ch, (uint16_t)lensid, line);
                ChunkWrite(ch, OPCALLDYNAMIC, line);
                ChunkWrite(ch, 1, line);
            }
            int mincount = pat->arrpat.hasrest ? (pat->arrpat.count - 1) : pat->arrpat.count;
            ChunkWrite(ch, OPPUSHINT, line);
            ChunkWriteI64(ch, mincount, line);
            if (pat->arrpat.hasrest) {
                ChunkWrite(ch, OPGTE, line);
            } else {
                ChunkWrite(ch, OPEQ, line);
            }
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            
            int restidx = pat->arrpat.hasrest ? pat->arrpat.restidx : -1;
            for (int i = 0; i < pat->arrpat.count; i++) {
                if (i == restidx) {
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    ChunkWrite(ch, OPPUSHINT, line);
                    ChunkWriteI64(ch, restidx, line);
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    if (lenfn >= 0) {
                        ChunkWrite(ch, OPCALL, line);
                        ChunkWriteU16(ch, (uint16_t)lenfn, line);
                        ChunkWrite(ch, 1, line);
                    } else {
                        ChunkWrite(ch, OPLOADGLOBAL, line);
                        int lensid = AddStr(c, "Length");
                        ChunkWriteU16(ch, (uint16_t)lensid, line);
                        ChunkWrite(ch, OPCALLDYNAMIC, line);
                        ChunkWrite(ch, 1, line);
                    }
                    int slicefn = CompResolveGlobal(c, "slice", 0);
                    if (slicefn >= 0) {
                        ChunkWrite(ch, OPCALL, line);
                        ChunkWriteU16(ch, (uint16_t)slicefn, line);
                        ChunkWrite(ch, 3, line);
                    } else {
                        int slcid = AddStr(c, "slice");
                        ChunkWrite(ch, OPLOADGLOBAL, line);
                        ChunkWriteU16(ch, (uint16_t)slcid, line);
                        ChunkWrite(ch, OPCALLDYNAMIC, line);
                        ChunkWrite(ch, 3, line);
                    }
                    char resttmp[64];
                    snprintf(resttmp, sizeof(resttmp), "arrresttmp%d", c->current->localcount);
                    int restslot = CompAddLocal(c, resttmp, 0);
                    if (restslot >= 0) {
                        strcpy(c->current->locals[restslot].typename, "any");
                        ChunkWrite(ch, OPSTORE, line);
                        ChunkWriteU16(ch, (uint16_t)restslot, line);
                        EmitPatternCheck(c, pat->arrpat.patterns[i], restslot, failjumps, failcount);
                    }
                } else {
                    int elem_idx = (restidx >= 0 && i > restidx) ? i - 1 : i;
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    ChunkWrite(ch, OPPUSHINT, line);
                    ChunkWriteI64(ch, elem_idx, line);
                    ChunkWrite(ch, OPARRGET, line);
                    
                    char elemtmp[64];
                    snprintf(elemtmp, sizeof(elemtmp), "arrelemtmp%d", c->current->localcount);
                    int elemslot = CompAddLocal(c, elemtmp, 0);
                    if (elemslot >= 0) {
                        strcpy(c->current->locals[elemslot].typename, "any");
                        ChunkWrite(ch, OPSTORE, line);
                        ChunkWriteU16(ch, (uint16_t)elemslot, line);
                        EmitPatternCheck(c, pat->arrpat.patterns[i], elemslot, failjumps, failcount);
                    }
                }
            }
            break;
        }
        case NMEMBER: {
            int isadt = 0;
            if (pat->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pat->member.obj->sval) == 0) {
                        if (c->enums[i].isadt) {
                            isadt = 1;
                        }
                        break;
                    }
                }
            }
            if (isadt) {
                char variantname[256];
                snprintf(variantname, sizeof(variantname), "%s.%s", pat->member.obj->sval, pat->member.field);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int enumstr = AddStr(c, pat->member.obj->sval);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)enumstr, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int tagfid = AddStr(c, "$tag");
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)tagfid, line);
                
                int varstrid = AddStr(c, variantname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)varstrid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            } else {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                CompEmitExpr(c, pat);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            }
            break;
        }
        case NCALL: {
            int isadt = 0;
            char enumname[128] = "";
            char variantname[256] = "";
            if (pat->call.callee->type == NMEMBER && pat->call.callee->member.obj->type == NIDENT) {
                for (int i = 0; i < c->enumcount; i++) {
                    if (strcmp(c->enums[i].name, pat->call.callee->member.obj->sval) == 0) {
                        if (c->enums[i].isadt) {
                            for (int m = 0; m < c->enums[i].count; m++) {
                                if (strcmp(c->enums[i].members[m], pat->call.callee->member.field) == 0) {
                                    isadt = 1;
                                    snprintf(enumname, sizeof(enumname), "%s", c->enums[i].name);
                                    snprintf(variantname, sizeof(variantname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    break;
                                }
                            }
                        }
                        break;
                    }
                }
            } else if (pat->call.callee->type == NIDENT) {
                const char *csval = pat->call.callee->sval;
                const char *sep = strstr(csval, "::");
                if (!sep) sep = strchr(csval, '.');
                if (sep) {
                    char pre[128];
                    size_t plen = (size_t)(sep - csval);
                    if (plen >= sizeof(pre)) plen = sizeof(pre) - 1;
                    strncpy(pre, csval, plen);
                    pre[plen] = '\0';
                    const char *post = (*sep == ':') ? (sep + 2) : (sep + 1);
                    for (int i = 0; i < c->enumcount; i++) {
                        if (strcmp(c->enums[i].name, pre) == 0 && c->enums[i].isadt) {
                            for (int m = 0; m < c->enums[i].count; m++) {
                                if (strcmp(c->enums[i].members[m], post) == 0) {
                                    isadt = 1;
                                    snprintf(enumname, sizeof(enumname), "%s", c->enums[i].name);
                                    snprintf(variantname, sizeof(variantname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    break;
                                }
                            }
                            if (isadt) break;
                        }
                    }
                } else if (strcmp(csval, "Some") == 0) {
                    isadt = 1;
                    strcpy(enumname, "Option");
                    strcpy(variantname, "Option.Some");
                } else {
                    for (int i = 0; i < c->enumcount; i++) {
                        if (c->enums[i].isadt) {
                            for (int m = 0; m < c->enums[i].count; m++) {
                                if (strcmp(c->enums[i].members[m], csval) == 0) {
                                    isadt = 1;
                                    snprintf(enumname, sizeof(enumname), "%s", c->enums[i].name);
                                    snprintf(variantname, sizeof(variantname), "%s.%s", c->enums[i].name, c->enums[i].members[m]);
                                    break;
                                }
                            }
                            if (isadt) break;
                        }
                    }
                }
            }
            if (isadt) {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                ChunkWrite(ch, OPTYPEOF, line);
                int enumstr = AddStr(c, enumname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)enumstr, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                int tagfid = AddStr(c, "$tag");
                ChunkWrite(ch, OPGETFIELD, line);
                ChunkWriteU16(ch, (uint16_t)tagfid, line);
                
                int varstrid = AddStr(c, variantname);
                ChunkWrite(ch, OPPUSHSTR, line);
                ChunkWriteU16(ch, (uint16_t)varstrid, line);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
                
                for (int i = 0; i < pat->call.argc; i++) {
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)valslot, line);
                    
                    char fieldname[32];
                    snprintf(fieldname, sizeof(fieldname), "field%d", i);
                    int fid = AddStr(c, fieldname);
                    ChunkWrite(ch, OPGETFIELD, line);
                    ChunkWriteU16(ch, (uint16_t)fid, line);
                    
                    char fieldtmp[64];
                    snprintf(fieldtmp, sizeof(fieldtmp), "adtfieldtmp%d", c->current->localcount);
                    int fieldslot = CompAddLocal(c, fieldtmp, 0);
                    if (fieldslot >= 0) {
                        strcpy(c->current->locals[fieldslot].typename, "any");
                        ChunkWrite(ch, OPSTORE, line);
                        ChunkWriteU16(ch, (uint16_t)fieldslot, line);
                        EmitPatternCheck(c, pat->call.args[i], fieldslot, failjumps, failcount);
                    }
                }
            } else {
                ChunkWrite(ch, OPLOAD, line);
                ChunkWriteU16(ch, (uint16_t)valslot, line);
                CompEmitExpr(c, pat);
                ChunkWrite(ch, OPEQ, line);
                failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            }
            break;
        }
        default: {
            ChunkWrite(ch, OPLOAD, line);
            ChunkWriteU16(ch, (uint16_t)valslot, line);
            CompEmitExpr(c, pat);
            ChunkWrite(ch, OPEQ, line);
            failjumps[(*failcount)++] = ChunkEmitJump(ch, OPJUMPIFFALSE, line);
            break;
        }
    }
}
void EmitStructMetadata(Compiler *c, Node *n) {
    /* Safe stub: no bytecode emitted.
     * Derive macro metadata is available at runtime via the reflection
     * API (fields(), has(), get(), set()) which already works without
     * any extra bytecode here.  The previous implementation generated
     * malformed append() call sequences that corrupted the VM stack.
     * A proper implementation should be added later using array-literal
     * opcodes (OPNEWARR with inline element count) once the exact
     * operand contract of OPNEWARR is confirmed. */
    (void)c; (void)n;
}

static int MatchStrMatchesVariant(const char *name, const char *variant) {
    if (!name || !variant) return 0;
    if (strcmp(name, variant) == 0) return 1;
    size_t nlen = strlen(name);
    size_t vlen = strlen(variant);
    if (nlen > vlen + 1 && strcmp(name + (nlen - vlen), variant) == 0) {
        if (name[nlen - vlen - 1] == '.' ||
            (nlen > vlen + 2 && name[nlen - vlen - 1] == ':' && name[nlen - vlen - 2] == ':')) {
            return 1;
        }
    }
    return 0;
}

int MatchPatternMatchesVariant(Node *pat, const char *variant) {
    if (!pat) return 0;
    if (pat->type == NCALL) {
        if (pat->call.callee->type == NMEMBER) return MatchStrMatchesVariant(pat->call.callee->member.field, variant);
        if (pat->call.callee->type == NIDENT) return MatchStrMatchesVariant(pat->call.callee->sval, variant);
    } else if (pat->type == NMEMBER) {
        return MatchStrMatchesVariant(pat->member.field, variant);
    } else if (pat->type == NIDENT) {
        return MatchStrMatchesVariant(pat->sval, variant);
    } else if (pat->type == NSTRUCTPAT) {
        if (pat->structpat.name) return MatchStrMatchesVariant(pat->structpat.name, variant);
    } else if (pat->type == NORPAT) {
        return MatchPatternMatchesVariant(pat->orpat.left, variant) || MatchPatternMatchesVariant(pat->orpat.right, variant);
    }
    return 0;
}

