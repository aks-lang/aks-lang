// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#include "zkvm_prover.h"
#include "dp_privacy.h"
#include "ephemeral_epoch.h"
#include "wcet_verify.h"
#include "choreo.h"

#ifdef _MSC_VER
#define COMP_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define COMP_NOINLINE __attribute__((noinline))
#else
#define COMP_NOINLINE
#endif

static COMP_NOINLINE void CompEmitMatchNode(Compiler *c, Node *n);
static COMP_NOINLINE void CompEmitImportNode(Compiler *c, Node *n);

void CompEmitNodeInternal(Compiler *c, Node *n) {
    if(!n) return;
    Chunk *ch=&c->current->chunk;
    switch(n->type){
        case NSELECT: {
            int count = n->selectn.count;
            int has_default = n->selectn.defaultbody != NULL;
            
            for (int i = 0; i < count; i++) {
                Node *cnode = n->selectn.cases[i];
                if (cnode->type == NVARDECL) {
                    Node *init = cnode->decl.init;
                    CompEmitExpr(c, init->call.args[0]);
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 0, n->line);
                } else if (cnode->type == NCALL && cnode->call.callee->type == NIDENT && !strcmp(cnode->call.callee->sval, "Receive")) {
                    CompEmitExpr(c, cnode->call.args[0]);
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 0, n->line);
                } else if (cnode->type == NCALL && cnode->call.callee->type == NIDENT && !strcmp(cnode->call.callee->sval, "send")) {
                    CompEmitExpr(c, cnode->call.args[0]);
                    CompEmitExpr(c, cnode->call.args[1]);
                    ChunkWrite(ch, OPPUSHINT, n->line);
                    ChunkWriteI64(ch, 1, n->line);
                } else {
                    CompError(c, n->line, "select case must be a channel send or recv operation");
                }
            }
            
            ChunkWrite(ch, OPSELECT, n->line);
            ChunkWriteU16(ch, (uint16_t)count, n->line);
            ChunkWrite(ch, (uint8_t)has_default, n->line);
            
            int *jump_offsets = malloc(count * sizeof(int));
            for (int i = 0; i < count; i++) {
                jump_offsets[i] = ch->count;
                ChunkWriteU16(ch, 0, n->line);
            }
            int default_jump_offset = -1;
            if (has_default) {
                default_jump_offset = ch->count;
                ChunkWriteU16(ch, 0, n->line);
            }
            
            int end_jumps_cap = 16, end_jumps_count = 0;
            int *end_jumps = malloc(end_jumps_cap * sizeof(int));
            
            for (int i = 0; i < count; i++) {
                int case_pc = ch->count;
                int rel_jump = case_pc - (jump_offsets[i] + 2);
                ch->code[jump_offsets[i]] = (rel_jump >> 8) & 0xFF;
                ch->code[jump_offsets[i] + 1] = rel_jump & 0xFF;
                
                Node *cnode = n->selectn.cases[i];
                if (cnode->type == NVARDECL) {
                    int slot = CompAddLocal(c, cnode->decl.name, 0);
                    strcpy(c->current->locals[slot].typename, "any");
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)slot, n->line);
                } else {
                    ChunkWrite(ch, OPPOP, n->line);
                }
                
                CompEmitNode(c, n->selectn.bodies[i]);
                
                if (end_jumps_count == end_jumps_cap) {
                    end_jumps_cap *= 2;
                    end_jumps = realloc(end_jumps, end_jumps_cap * sizeof(int));
                }
                end_jumps[end_jumps_count++] = ChunkEmitJump(ch, OPJUMP, n->line);
            }
            
            if (has_default) {
                int def_pc = ch->count;
                int rel_jump = def_pc - (default_jump_offset + 2);
                ch->code[default_jump_offset] = (rel_jump >> 8) & 0xFF;
                ch->code[default_jump_offset + 1] = rel_jump & 0xFF;
                
                ChunkWrite(ch, OPPOP, n->line);
                CompEmitNode(c, n->selectn.defaultbody);
                
                if (end_jumps_count == end_jumps_cap) {
                    end_jumps_cap *= 2;
                    end_jumps = realloc(end_jumps, end_jumps_cap * sizeof(int));
                }
                end_jumps[end_jumps_count++] = ChunkEmitJump(ch, OPJUMP, n->line);
            }
            
            for (int j = 0; j < end_jumps_count; j++) {
                ChunkPatchJump(ch, end_jumps[j]);
            }
            
            free(jump_offsets);
            free(end_jumps);
            break;
        }
        case NMATCH:
            CompEmitMatchNode(c, n);
            break;
        case NNURSERY: {
            const char *nvar = (n->nursery.name && strlen(n->nursery.name) > 0) ? n->nursery.name : "n";
            int nslot = CompAddLocal(c, nvar, 0);
            if (nslot >= 0) strcpy(c->current->locals[nslot].typename, "Nursery");
            
            int newfn = CompResolveGlobal(c, "NurseryNew", 0);
            if (newfn >= 0) {
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)newfn, n->line);
                ChunkWrite(ch, 0, n->line);
            } else {
                int tid = AddStr(c, "Nursery");
                ChunkWrite(ch, OPNEWSTRUCT, n->line);
                ChunkWriteU16(ch, (uint16_t)tid, n->line);
            }
            if (nslot >= 0) {
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)nslot, n->line);
            } else {
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            if (n->nursery.body) {
                CompEmitNode(c, n->nursery.body);
            }
            if (nslot >= 0) {
                int waitfn = CompResolveGlobal(c, "NurseryWaitAll", 0);
                if (waitfn >= 0) {
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)nslot, n->line);
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)waitfn, n->line);
                    ChunkWrite(ch, 1, n->line);
                    ChunkWrite(ch, OPPOP, n->line);
                }
            }
            break;
        }
        case NREGION: {
            const char *rvar = (n->region.name && strlen(n->region.name) > 0) ? n->region.name : "region";
            int rslot = CompAddLocal(c, rvar, 0);
            if (rslot >= 0) strcpy(c->current->locals[rslot].typename, "RegionScope");
            
            int newfn = CompResolveGlobal(c, "RegionNew", 0);
            if (newfn >= 0) {
                int strid = AddStr(c, rvar);
                ChunkWrite(ch, OPPUSHSTR, n->line);
                ChunkWriteU16(ch, (uint16_t)strid, n->line);
                ChunkWrite(ch, OPCALL, n->line);
                ChunkWriteU16(ch, (uint16_t)newfn, n->line);
                ChunkWrite(ch, 1, n->line);
            } else {
                int tid = AddStr(c, "RegionScope");
                ChunkWrite(ch, OPNEWSTRUCT, n->line);
                ChunkWriteU16(ch, (uint16_t)tid, n->line);
            }
            if (rslot >= 0) {
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)rslot, n->line);
            } else {
                ChunkWrite(ch, OPPOP, n->line);
            }
            
            if (n->region.body) {
                CompEmitNode(c, n->region.body);
            }
            if (rslot >= 0) {
                int exitfn = CompResolveGlobal(c, "RegionExit", 0);
                if (exitfn >= 0) {
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)rslot, n->line);
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch, (uint16_t)exitfn, n->line);
                    ChunkWrite(ch, 1, n->line);
                    ChunkWrite(ch, OPPOP, n->line);
                }
            }
            break;
        }
        case NUNSAFE: {
            int prev_unsafe = c->is_unsafe_block;
            c->is_unsafe_block = 1;
            int prev_borrow = c->borrow_checker_enabled;
            c->borrow_checker_enabled = 0;
            CompEmitNode(c, n->single.expr);
            c->borrow_checker_enabled = prev_borrow;
            c->is_unsafe_block = prev_unsafe;
            break;
        }
        case NEXPRSTMT:
            CompEmitExpr(c,n->single.expr);
            if (c->isrepl && c->current->scopedepth == 0) {
                ChunkWrite(ch,OPPRINTREPL,n->line);
            } else {
                if (c->is_static_mode ||
                    (n->single.expr && (n->single.expr->type == NINT || n->single.expr->type == NFLOAT ||
                                        n->single.expr->type == NBOOL))) {
                    ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
                } else {
                    ChunkWrite(ch,OPPOP,n->line);
                }
            }
            break;
        case NPRINT:
            CompEmitExpr(c,n->single.expr);
            ChunkWrite(ch,OPPRINTLN,n->line);
            break;
        case NINPUT: {
            uint16_t flags = 0;
            if (n->single.expr) {
                CompEmitExpr(c, n->single.expr);
                flags |= 1;
            }
            ChunkWrite(ch, OPINPUTSTR, n->line);
            ChunkWriteU16(ch, flags, n->line);

            if (n->single.var) {
                int slot = CompResolveLocal(c, n->single.var);
                if (slot >= 0) {
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)slot, n->line);
                } else {
                    int sid = AddStr(c, n->single.var);
                    ChunkWrite(ch, OPSTOREGLOBAL, n->line);
                    ChunkWriteU16(ch, (uint16_t)sid, n->line);
                }
            } else {
                ChunkWrite(ch, OPPOP, n->line);
            }
            break;
        }
        case NDESTRUCTARR: {
            CompEmitExpr(c, n->destructarr.value);
            
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);
            strcpy(c->current->locals[tmpslot].typename, "any");
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            for (int i = 0; i < n->destructarr.count; i++) {
                int varslot = CompAddLocal(c, n->destructarr.names[i], 0);
                strcpy(c->current->locals[varslot].typename, "any");
                
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                ChunkWrite(ch, OPPUSHINT, n->line);
                ChunkWriteI64(ch, i, n->line);
                
                ChunkWrite(ch, OPARRGET, n->line);
                
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)varslot, n->line);
            }
            break;
        }
        case NDESTRUCTOBJ: {
            CompEmitExpr(c, n->destructobj.value);
            
            char tmpvar[64];
            snprintf(tmpvar, sizeof(tmpvar), "destructtmp%d", c->current->localcount);
            int tmpslot = CompAddLocal(c, tmpvar, 0);
            strcpy(c->current->locals[tmpslot].typename, "any");
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
            
            for (int i = 0; i < n->destructobj.count; i++) {
                int varslot = CompAddLocal(c, n->destructobj.aliases[i], 0);
                strcpy(c->current->locals[varslot].typename, "any");
                
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);
                
                int fid = AddStr(c, n->destructobj.keys[i]);
                ChunkWrite(ch, OPGETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fid, n->line);
                
                ChunkWrite(ch, OPSTORE, n->line);
                ChunkWriteU16(ch, (uint16_t)varslot, n->line);
            }
            break;
        }
        case NVARDECL:
        case NCONSTDECL: {
            int isconst = n->decl.isconstflag;
            if (n->type == NVARDECL && gImmutableByDefault) {
                isconst = 1;
            }
            if (isconst && n->decl.name && c->const_global_count < 512) {
                int cgi = c->const_global_count;
                strncpy(c->const_globals[cgi], n->decl.name, 127);
                c->const_globals[cgi][127] = '\0';
                c->const_vals[cgi].kind = 0;
                c->const_vals[cgi].ival = 0;
                c->const_vals[cgi].fval = 0.0;
                c->const_vals[cgi].sval[0] = '\0';
                if (n->decl.init) {
                    if (n->decl.init->type == NINT) {
                        c->const_vals[cgi].kind = 1;
                        c->const_vals[cgi].ival = n->decl.init->ival;
                    } else if (n->decl.init->type == NFLOAT) {
                        c->const_vals[cgi].kind = 2;
                        c->const_vals[cgi].fval = n->decl.init->fval;
                    } else if (n->decl.init->type == NSTR && n->decl.init->sval) {
                        c->const_vals[cgi].kind = 3;
                        strncpy(c->const_vals[cgi].sval, n->decl.init->sval, 127);
                        c->const_vals[cgi].sval[127] = '\0';
                    } else if (n->decl.init->type == NBOOL && n->decl.init->sval) {
                        c->const_vals[cgi].kind = 4;
                        c->const_vals[cgi].ival = (strcmp(n->decl.init->sval, "true") == 0) ? 1 : 0;
                    } else if (n->decl.init->type == NNULL) {
                        c->const_vals[cgi].kind = 5;
                    }
                }
                c->const_global_count++;
            }
            const char *expectedtype = (n->decl.tname && n->decl.tname[0]) ? n->decl.tname : "any";
            const char *actualtype = "null";
            if (n->decl.init) {
                actualtype = CompInferExprType(c, n->decl.init);
            }
            if (strcmp(expectedtype, "any") == 0 && strcmp(actualtype, "any") != 0 && strcmp(actualtype, "null") != 0) {
                expectedtype = actualtype;
            }
            if (c->type_checking_enabled && !CompTypesCompatible(c, expectedtype, actualtype)) {
                char buf[256];
                snprintf(buf, sizeof(buf), "TypeError: declared type '%s' does not match initializer type '%s'", expectedtype, actualtype);
                CompAppendUnionDetails(buf, sizeof(buf), expectedtype);
                CompError(c, n->line, buf);
            } else if (CompIsRefType(c, expectedtype)) {
                CompChkRefConst(c, expectedtype, n->line, n->decl.init);
            }
            int slot = CompAddLocal(c, n->decl.name, isconst);
            if (slot >= 0) {
                if (n->decl.init && n->decl.init->type == NSTRUCTINIT && n->decl.init->structinit.typename) {
                    strncpy(c->current->locals[slot].typename, n->decl.init->structinit.typename, 63);
                } else {
                    strncpy(c->current->locals[slot].typename, expectedtype, 63);
                }
            }
            if(n->decl.init) CompEmitExpr(c,n->decl.init);
            else ChunkWrite(ch,OPPUSHNULL,n->line);
            if (CompIsRefType(c, expectedtype)) {
                CompEmitRefCheck(c, expectedtype, n->line, n->decl.init);
            }
            if (strchr(expectedtype, '&')) {
                int tid = AddStr(c, expectedtype);
                ChunkWrite(ch, OPPUSHSTR, n->line);
                ChunkWriteU16(ch, (uint16_t)tid, n->line);
                int fnid = CompResolveGlobal(c, "CheckIntersect", 0);
                if (fnid >= 0) {
                    ChunkWrite(ch, OPCALL, n->line);
                    ChunkWriteU16(ch,(uint16_t)fnid,n->line);
                    ChunkWrite(ch, 2, n->line);
                }
            }
            if (n->decl.init && n->decl.init->type == NIDENT) {
                int rslot = CompResolveLocal(c, n->decl.init->sval);
                if (rslot >= 0) {
                    const char *type = c->current->locals[rslot].typename;
                    if (CompIsNonPrimitiveType(type)) {
                        c->current->locals[rslot].ismoved = 1;
                    }
                }
            }
            ChunkWrite(ch,OPSTORE,n->line);
            ChunkWriteU16(ch,(uint16_t)slot,n->line);
            if (c->current == c->fns[0] && c->current->scopedepth == 0 && n->decl.name) {
                ChunkWrite(ch, OPLOAD, n->line);
                ChunkWriteU16(ch, (uint16_t)slot, n->line);
                ChunkWrite(ch, OPSTOREGLOBAL, n->line);
                int gsid = AddStr(c, n->decl.name);
                ChunkWriteU16(ch, (uint16_t)gsid, n->line);
            }
            break;
        }
        case NASSIGN:
            CompEmitExpr(c,n);     // pop result since assign is an expression
            ChunkWrite(ch,OPPOP,n->line);
            break;
        case NIF: {
            CompEmitExpr(c,n->ifn.cond);
            int elsejump=ChunkEmitJump(ch,OPJUMPIFFALSE,n->line);
            
            int narrowedslot = -1;
            char originaltype[64] = "";
            if (n->ifn.cond->type == NBINOP) {
                Node *left = n->ifn.cond->binop.left;
                Node *right = n->ifn.cond->binop.right;
                const char *op = n->ifn.cond->binop.op;
                
                if (left->type == NIDENT) {
                    int slot = CompResolveLocal(c, left->sval);
                    if (slot >= 0) {
                        char rstr[128];
                        CompGetNodeStr(right, rstr, sizeof(rstr));
                        if (strcmp(rstr, "?") != 0) {
                            narrowedslot = slot;
                            CompSafeCopy(originaltype, sizeof(originaltype), c->current->locals[slot].typename);
                            
                            char baseclean[64];
                            CompRefBaseType(c, originaltype, baseclean, sizeof(baseclean));
                            
                            char narrowed[512];
                            snprintf(narrowed, sizeof(narrowed),
                                     "%s{_narrow_%.63s: _narrow_%.63s %.16s %s}",
                                     baseclean, left->sval, left->sval, op, rstr);
                            CompSafeCopy(c->current->locals[slot].typename,
                                         sizeof(c->current->locals[slot].typename),
                                         narrowed);
                        }
                    }
                } else if (right->type == NIDENT) {
                    int slot = CompResolveLocal(c, right->sval);
                    if (slot >= 0) {
                        char lstr[128];
                        CompGetNodeStr(left, lstr, sizeof(lstr));
                        if (strcmp(lstr, "?") != 0) {
                            narrowedslot = slot;
                            CompSafeCopy(originaltype, sizeof(originaltype), c->current->locals[slot].typename);
                            
                            char baseclean[64];
                            CompRefBaseType(c, originaltype, baseclean, sizeof(baseclean));
                            
                            char narrowed[512];
                            snprintf(narrowed, sizeof(narrowed),
                                     "%s{_narrow_%.63s: %s %.16s _narrow_%.63s}",
                                     baseclean, right->sval, lstr, op, right->sval);
                            CompSafeCopy(c->current->locals[slot].typename,
                                         sizeof(c->current->locals[slot].typename),
                                         narrowed);
                        }
                    }
                }
            }
            
            CompEmitNode(c,n->ifn.then);
            
            if (narrowedslot >= 0) {
                CompSafeCopy(c->current->locals[narrowedslot].typename,
                             sizeof(c->current->locals[narrowedslot].typename),
                             originaltype);
            }
            if(n->ifn.els){
                int endjump=ChunkEmitJump(ch,OPJUMP,n->line);
                ChunkPatchJump(ch,elsejump);
                CompEmitNode(c,n->ifn.els);
                ChunkPatchJump(ch,endjump);
            } else {
                ChunkPatchJump(ch,elsejump);
            }
            break;
        }
        case NWHILE: {
            COMP_ENSURE_CAP(c->loops, c->loopdepth, c->loopcap, CompLoopFrame);
            int l_idx = c->loopdepth++;
            c->loops[l_idx].start = ch->count;
            c->loops[l_idx].breakcount = 0;
            c->loops[l_idx].continuecount = 0;
            c->loops[l_idx].scope = c->current->scopedepth;
            
            int loopstart = ch->count;
            if (n->whilen.inv_count > 0) {
                for (int i = 0; i < n->whilen.inv_count; i++) {
                    CompileContractCheck(c, n->whilen.invariants[i], "InvariantViolated", n->line);
                }
            }
            CompEmitExpr(c, n->whilen.cond);
            int exitjump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            CompEmitNode(c, n->whilen.body);
            
            ChunkWrite(ch, OPJUMP, n->line);
            int32_t back = (int32_t)(loopstart - ch->count - 4);
            ChunkWriteI32(ch, back, n->line);
            
            ChunkPatchJump(ch, exitjump);
            
            for (int i = 0; i < c->loops[l_idx].continuecount; i++) {
                int offset = c->loops[l_idx].continues[i];
                int32_t diff = (int32_t)(loopstart - offset - 4);
                ch->code[offset  ] = (uint8_t)((diff >> 24) & 0xFF);
                ch->code[offset+1] = (uint8_t)((diff >> 16) & 0xFF);
                ch->code[offset+2] = (uint8_t)((diff >> 8) & 0xFF);
                ch->code[offset+3] = (uint8_t)(diff & 0xFF);
            }
            for (int i = 0; i < c->loops[l_idx].breakcount; i++) {
                ChunkPatchJump(ch, c->loops[l_idx].breaks[i]);
            }
            c->loopdepth--;
            break;
        }
        case NFOR: {
            c->current->scopedepth++;
            if (n->forn.init) CompEmitNode(c, n->forn.init);
            
            COMP_ENSURE_CAP(c->loops, c->loopdepth, c->loopcap, CompLoopFrame);
            int l_idx = c->loopdepth++;
            c->loops[l_idx].start = ch->count;
            c->loops[l_idx].breakcount = 0;
            c->loops[l_idx].continuecount = 0;
            c->loops[l_idx].scope = c->current->scopedepth;
            
            int loopstart = ch->count;
            if (n->forn.inv_count > 0) {
                for (int i = 0; i < n->forn.inv_count; i++) {
                    CompileContractCheck(c, n->forn.invariants[i], "InvariantViolated", n->line);
                }
            }
            int exitjump = -1;
            if (n->forn.cond) {
                CompEmitExpr(c, n->forn.cond);
                exitjump = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            }
            CompEmitNode(c, n->forn.body);
            
            int continue_target = ch->count;
            if (n->forn.post) {
                CompEmitExpr(c, n->forn.post);
                ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
            }
            
            ChunkWrite(ch, OPJUMP, n->line);
            int32_t back = (int32_t)(loopstart - ch->count - 4);
            ChunkWriteI32(ch, back, n->line);
            
            if (exitjump >= 0) ChunkPatchJump(ch, exitjump);
            
            for (int i = 0; i < c->loops[l_idx].continuecount; i++) {
                int offset = c->loops[l_idx].continues[i];
                int32_t diff = (int32_t)(continue_target - offset - 4);
                ch->code[offset  ] = (uint8_t)((diff >> 24) & 0xFF);
                ch->code[offset+1] = (uint8_t)((diff >> 16) & 0xFF);
                ch->code[offset+2] = (uint8_t)((diff >> 8) & 0xFF);
                ch->code[offset+3] = (uint8_t)(diff & 0xFF);
            }
            for (int i = 0; i < c->loops[l_idx].breakcount; i++) {
                ChunkPatchJump(ch, c->loops[l_idx].breaks[i]);
            }
            c->loopdepth--;
            c->current->scopedepth--;
            break;
        }
        case NBREAK: {
            if (c->loopdepth > 0) {
                int l_idx = c->loopdepth - 1;
                CompLoopFrame *lf = &c->loops[l_idx];
                int loop_scope = lf->scope;
                for (int d = c->current->scopedepth; d > loop_scope; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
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
                int offset = ChunkEmitJump(ch, OPJUMP, n->line);
                COMP_ENSURE_CAP(lf->breaks, lf->breakcount, lf->breakcap, int);
                lf->breaks[lf->breakcount++] = offset;
            } else {
                CompError(c, n->line, "break statement outside of loop");
            }
            break;
        }
        case NCONTINUE: {
            if (c->loopdepth > 0) {
                int l_idx = c->loopdepth - 1;
                CompLoopFrame *lf = &c->loops[l_idx];
                int loop_scope = lf->scope;
                for (int d = c->current->scopedepth; d > loop_scope; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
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
                int offset = ChunkEmitJump(ch, OPJUMP, n->line);
                COMP_ENSURE_CAP(lf->continues, lf->continuecount, lf->continuecap, int);
                lf->continues[lf->continuecount++] = offset;
            } else {
                CompError(c, n->line, "continue statement outside of loop");
            }
            break;
        }
        case NRETURN: {
            Node *fn_ast = c->current->ast;
            if (fn_ast && fn_ast->type == NFNDECL && fn_ast->fn.ens_count > 0) {
                if (n->single.expr) {
                    CompEmitExpr(c, n->single.expr);
                } else {
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                }
                int res_slot = CompResolveLocal(c, "result");
                if (res_slot >= 0) {
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)res_slot, n->line);
                } else {
                    ChunkWrite(ch, OPPOP, n->line);
                }
                for (int i = 0; i < fn_ast->fn.ens_count; i++) {
                    char err_msg[512];
                    snprintf(err_msg, sizeof(err_msg), "PostconditionViolated: %s failed", fn_ast->fn.name);
                    CompileContractCheck(c, fn_ast->fn.ensures[i], err_msg, n->line);
                }
                if (res_slot >= 0) {
                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)res_slot, n->line);
                } else {
                    ChunkWrite(ch, OPPUSHNULL, n->line);
                }
                for (int d = c->current->scopedepth; d >= 0; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved && strcmp(l->name, "result") != 0) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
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
                break;
            }


            if (c->type_checking_enabled && strcmp(c->current->name, "__main__") != 0) {
                const char *expected = c->current->rettype;
                const char *actual = "void";
                if (n->single.expr) {
                    actual = CompInferExprType(c, n->single.expr);
                }
                if (!CompTypesCompatible(c, expected, actual)) {
                    char buf[256];
                    snprintf(buf, sizeof(buf), "TypeError: function '%s' expects return type '%s', got '%s'", c->current->name, expected, actual);
                    CompAppendUnionDetails(buf, sizeof(buf), expected);
                    CompError(c, n->line, buf);
                } else if (CompIsRefType(c, expected)) {
                    CompChkRefConst(c, expected, n->line, n->single.expr);
                }
            }

            if(n->single.expr && n->single.expr->type == NCALL && !CompIsRefType(c, c->current->rettype) && c->current->defer_count == 0 && c->current->errdefer_count == 0) {
                Node *call = n->single.expr;
                for(int i=0; i<call->call.argc; i++) CompEmitExpr(c, call->call.args[i]);
                
                for (int d = c->current->scopedepth; d >= 0; d--) {
                    for (int i = 0; i < c->current->localcount; i++) {
                        Local *l = &c->current->locals[i];
                        if (l->depth == d && !l->ismoved) {
                            char dropname[256];
                            snprintf(dropname, sizeof(dropname), "%s.drop", l->typename);
                            int fnid = CompResolveGlobal(c, dropname, 0);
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

                if(call->call.callee->type == NIDENT) {
                    int slot = CompResolveLocal(c, call->call.callee->sval);
                    if(slot >= 0) {
                        ChunkWrite(ch, OPLOAD, call->line);
                        ChunkWriteU16(ch, (uint16_t)slot, call->line);
                        ChunkWrite(ch, OPTAILCALL, call->line);
                        ChunkWriteU16(ch, 65535, call->line);
                        ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                    } else {
                        int fnid = CompResolveGlobal(c, call->call.callee->sval, 0);
                        if(fnid >= 0) {
                            ChunkWrite(ch, OPTAILCALL, call->line);
                            ChunkWriteU16(ch, (uint16_t)fnid, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        } else {
                            ChunkWrite(ch, OPLOADGLOBAL, call->line);
                            int gsid = AddStr(c, call->call.callee->sval);
                            ChunkWriteU16(ch, (uint16_t)gsid, call->line);
                            ChunkWrite(ch, OPTAILCALL, call->line);
                            ChunkWriteU16(ch, 65535, call->line);
                            ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                        }
                    }
                } else {
                    CompEmitExpr(c, call->call.callee);
                    ChunkWrite(ch, OPTAILCALL, call->line);
                    ChunkWriteU16(ch, 65535, call->line);
                    ChunkWrite(ch, (uint8_t)call->call.argc, call->line);
                }
            } else if(n->single.expr){
                CompEmitExpr(c,n->single.expr);
                if (n->single.expr && n->single.expr->type == NIDENT) {
                    int rslot = CompResolveLocal(c, n->single.expr->sval);
                    if (rslot >= 0) {
                        const char *type = c->current->locals[rslot].typename;
                        if (CompIsNonPrimitiveType(type)) {
                            c->current->locals[rslot].ismoved = 1;
                        }
                    }
                }
                if (CompIsRefType(c, c->current->rettype)) {
                    CompEmitRefCheck(c, c->current->rettype, n->line, n->single.expr);
                }

                int has_defer = (c->current->defer_count > 0 || c->current->errdefer_count > 0);
                if (has_defer) {
                    int ret_slot = c->current->localcount;
                    if (FnEnsureLocals(c->current, ret_slot + 1)) {
                        c->current->locals[ret_slot].slot = ret_slot;
                        snprintf(c->current->locals[ret_slot].name, 64, "$ret_def_%d", n->line);
                        c->current->locals[ret_slot].depth = c->current->scopedepth;
                        c->current->localcount++;
                    }
                    ChunkWrite(ch, OPSTORE, n->line);
                    ChunkWriteU16(ch, (uint16_t)ret_slot, n->line);

                    if (c->current->errdefer_count > 0) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)ret_slot, n->line);
                        ChunkWrite(ch, OPISERR, n->line);
                        int skip_err = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
                        for (int i = c->current->errdefer_count - 1; i >= 0; i--) {
                            CompEmitNode(c, c->current->errdefers[i]);
                        }
                        ChunkPatchJump(ch, skip_err);
                    }

                    for (int i = c->current->defer_count - 1; i >= 0; i--) {
                        CompEmitNode(c, c->current->defers[i]);
                    }

                    ChunkWrite(ch, OPLOAD, n->line);
                    ChunkWriteU16(ch, (uint16_t)ret_slot, n->line);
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
                                l->ismoved = 1;
                            }
                        }
                    }
                }

                ChunkWrite(ch,OPRETURNVAL,n->line);
            } else {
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
                                l->ismoved = 1;
                            }
                        }
                    }
                }

                ChunkWrite(ch,OPRETURN,n->line);
            }
            break;
        }
        case NRESUME: {
            if (n->resumen.expr) {
                CompEmitExpr(c, n->resumen.expr);
                ChunkWrite(ch, OPRETURNVAL, n->line);
            } else {
                ChunkWrite(ch, OPPUSHNULL, n->line);
                ChunkWrite(ch, OPRETURNVAL, n->line);
            }
            break;
        }
        case NBLOCK: {
            c->current->scopedepth++;
            for(int i=0;i<n->block.count;i++) CompEmitNode(c,n->block.stmts[i]);
            while (c->current->defer_count > 0 && c->current->defer_depths[c->current->defer_count - 1] == c->current->scopedepth) {
                c->current->defer_count--;
                CompEmitNode(c, c->current->defers[c->current->defer_count]);
            }
            for (int i = c->current->localcount - 1; i >= 0; i--) {
                Local *l = &c->current->locals[i];
                if (l->depth == c->current->scopedepth && !l->ismoved) {
                    int fnid = ResolveDropFn(c, l->typename);
                    if (fnid >= 0) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                        ChunkWrite(ch, OPCALL, n->line);
                        ChunkWriteU16(ch, (uint16_t)fnid, n->line);
                        ChunkWrite(ch, 1, n->line);
                        ChunkWrite(ch, OPPOP, n->line);
                        l->ismoved = 1;
                    } else if (c->is_static_mode) {
                        ChunkWrite(ch, OPLOAD, n->line);
                        ChunkWriteU16(ch, (uint16_t)l->slot, n->line);
                        ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
                        l->ismoved = 1;
                    }
                }
            }
            while (c->current->errdefer_count > 0 && c->current->errdefer_depths[c->current->errdefer_count - 1] == c->current->scopedepth) {
                c->current->errdefer_count--;
            }
            c->current->scopedepth--;
            break;
        }
        case NDEFER: {
            if (c->current && c->current->defer_count < 64) {
                c->current->defers[c->current->defer_count] = n->single.expr;
                c->current->defer_depths[c->current->defer_count] = c->current->scopedepth;
                c->current->defer_count++;
            }
            break;
        }
        case NERRDEFER: {
            if (c->current && c->current->errdefer_count < 64) {
                c->current->errdefers[c->current->errdefer_count] = n->single.expr;
                c->current->errdefer_depths[c->current->errdefer_count] = c->current->scopedepth;
                c->current->errdefer_count++;
            }
            break;
        }
        case NMACRODECL: {
            CompEmitExpr(c, n);
            break;
        }
        case NFNDECL: {
            if (n->fn.isgen) {
                DesugArgEn(c, n);
            }
            char *dot = strchr(n->fn.name, '.');
            if (dot) {
                int structnamelen = (int)(dot - n->fn.name);
                char structname[128];
                if (structnamelen < 127) {
                    strncpy(structname, n->fn.name, structnamelen);
                    structname[structnamelen] = '\0';
                    int structidx = -1;
                    for (int i = 0; i < c->structcount; i++) {
                        if (strcmp(c->structs[i].name, structname) == 0) {
                            structidx = i;
                            break;
                        }
                    }
                    if (structidx >= 0) {
                        CompilerStruct *s = &c->structs[structidx];
                        char *methodname = dot + 1;
                        int exists = 0;
                        for (int j = 0; j < s->fc; j++) {
                            if (strcmp(s->fnames[j], methodname) == 0) {
                                exists = 1;
                                break;
                            }
                        }
                        if (!exists) {
                            char sig[512];
                            CompBuildFnSig(sig, sizeof(sig), n->fn.ptypes, n->fn.pc, n->fn.ret);
                            if (!CompStructAddMethod(s, methodname, sig)) {
                                CompError(c, n->line, "Out of memory registering struct method");
                            }
                        }
                    }
                }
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
            FnProto *parent=c->current;
            /* Apply namespace mangling */
            char *mangled = CompMangleName(c, n->fn.name);
            const char *fn_reg_name = mangled ? mangled : n->fn.name;
            /* Determine effective visibility for registration */
            int fn_vis = n->fn.visibility;
            if (fn_vis == VIS_DEFAULT) {
                fn_vis = (c->current_namespace[0] != '\0') ? VIS_PRIVATE : VIS_PUB;
            }
            CompRegisterSymbol(c, fn_reg_name, fn_vis, c->currentfilepath, c->current_namespace);
            FnProto *fn = NULL;
            for (int i = 0; i < c->fncount; i++) {
                if (c->fns[i] && strcmp(c->fns[i]->name, fn_reg_name) == 0) {
                    fn = c->fns[i];
                    break;
                }
            }
            if(!fn) {
                fn=CompNewFn(c, fn_reg_name);
            }
            if (mangled) {
                free(mangled);
            }
            if(!fn) {
                break;
            }
            CompSetFnAst(fn, n);
            fn->paramcount=n->fn.pc;
            fn->isasync=n->fn.isasync;
            fn->is_simd=n->fn.is_simd;
            fn->is_adaptive=n->fn.is_adaptive;
            fn->sec_flags=n->fn.sec_flags;
            fn->is_zkprove=n->fn.is_zkprove;
            fn->is_dp=n->fn.is_dp;
            fn->is_ephemeral=n->fn.is_ephemeral;
            fn->is_realtime=n->fn.is_realtime;
            fn->realtime_budget=n->fn.realtime_budget;
            if (n->fn.is_zkprove) {
                char zk_reason[256] = {0};
                if (!AksZkCheckAstNode(n, zk_reason, sizeof(zk_reason))) {
                    CompError(c, n->line, zk_reason[0] ? zk_reason : "@zkprove verification failed");
                }
            }
            if (n->fn.is_dp) {
                AksDpAnalyzeReport drep;
                if (!AksDpAnalyzeAstNode(n, &drep)) {
                    CompError(c, drep.first_leak_line > 0 ? drep.first_leak_line : n->line,
                              drep.first_leak_reason[0] ? drep.first_leak_reason : "@dp sensitivity check failed");
                }
            }
            if (n->fn.is_ephemeral) {
                AksEpochVerifyReport erep;
                if (!AksEpochVerifyAstNode(n, &erep)) {
                    CompError(c, erep.first_violation_line > 0 ? erep.first_violation_line : n->line,
                              erep.first_violation[0] ? erep.first_violation : "@ephemeral escape check failed");
                }
            }
            if (n->fn.is_realtime) {
                AksWcetReport wrep;
                if (!AksWcetVerifyAstNode(n, n->fn.realtime_budget, &wrep)) {
                    CompError(c, n->line,
                              wrep.first_violation[0] ? wrep.first_violation : "@realtime WCET verification failed");
                }
            }
            if (n->fn.ret) strncpy(fn->rettype, n->fn.ret, 63);
            else strcpy(fn->rettype, "any");
            for (int i = 0; i < n->fn.pc; i++) {
                if (n->fn.ptypes[i]) strncpy(fn->paramtypes[i], n->fn.ptypes[i], 63);
                else if (i == 0 && strcmp(n->fn.pnames[i], "self") == 0 && strchr(n->fn.name, '.')) {
                    const char *dot = strchr(n->fn.name, '.');
                    size_t tlen = (size_t)(dot - n->fn.name);
                    if (tlen < 63) {
                        strncpy(fn->paramtypes[0], n->fn.name, tlen);
                        fn->paramtypes[0][tlen] = '\0';
                    } else {
                        strcpy(fn->paramtypes[0], "any");
                    }
                }
                else strcpy(fn->paramtypes[i], "any");
            }
            if (c->type_checking_enabled) {
                ChkStaticRecUrsion(c, n->fn.body, n->fn.name, 0);
                ChkEffects(c, n->fn.body, n->fn.effect);
            }
            c->current=fn;
            fn->scopedepth=0;
            // register params as local slots
            for(int i=0;i<n->fn.pc;i++) {
                int slot = CompAddLocal(c,n->fn.pnames[i],0);
                if (slot >= 0) {
                    strncpy(c->current->locals[slot].typename, fn->paramtypes[i], 63);
                }
            }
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
            for (int i = 0; i < fn->paramcount; i++) {
                if (CompIsRefType(c, fn->paramtypes[i])) {
                    ChunkWrite(&fn->chunk, OPLOAD, n->line);
                    ChunkWriteU16(&fn->chunk, (uint16_t)i, n->line);
                    CompEmitRefCheck(c, fn->paramtypes[i], n->line, NULL);
                    ChunkWrite(&fn->chunk, OPPOP, n->line);
                }
            }
            CompEmitNode(c,n->fn.body);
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
            fn->errdefer_count = 0;
            while (fn->defer_count > 0) {
                fn->defer_count--;
                CompEmitNode(c, fn->defers[fn->defer_count]);
            }
            // make sure we always return
            ChunkWrite(&fn->chunk,OPRETURN,n->line);
            c->current=parent;
            break;
        }
        case NTYPEALIAS: {
            char *mangled = CompMangleName(c, n->typealias.name);
            const char *alias_reg_name = mangled ? mangled : n->typealias.name;
            int found = 0;
            for (int i = 0; i < c->aliascount; i++) {
                if (strcmp(c->aliases[i].name, alias_reg_name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->aliascount >= 512) {
                    CompError(c, n->line, "Too many type aliases registered");
                    if (mangled) free(mangled);
                    break;
                }
                COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                strncpy(a->name, alias_reg_name, 127);
                strncpy(a->target, n->typealias.target, 255);
                a->isopaque = n->typealias.isopaque;
                a->tpc = n->typealias.tpc;
                if (n->typealias.tpc > 0) {
                    a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                    for (int i = 0; i < n->typealias.tpc; i++) {
                        a->tparams[i] = strdup(n->typealias.tparams[i]);
                    }
                } else {
                    a->tparams = NULL;
                }
            }
            if (mangled) {
                int unfound = 0;
                for (int i = 0; i < c->aliascount; i++) {
                    if (strcmp(c->aliases[i].name, n->typealias.name) == 0) {
                        unfound = 1;
                        break;
                    }
                }
                if (!unfound && c->aliascount < 512) {
                    COMP_ENSURE_CAP(c->aliases, c->aliascount, c->aliascap, CompilerTypeAlias); CompilerTypeAlias *a = &c->aliases[c->aliascount++];
                    strncpy(a->name, n->typealias.name, 127);
                    strncpy(a->target, n->typealias.target, 255);
                    a->isopaque = n->typealias.isopaque;
                    a->tpc = n->typealias.tpc;
                    if (n->typealias.tpc > 0) {
                        a->tparams = malloc(n->typealias.tpc * sizeof(char *));
                        for (int i = 0; i < n->typealias.tpc; i++) {
                            a->tparams[i] = strdup(n->typealias.tparams[i]);
                        }
                    } else {
                        a->tparams = NULL;
                    }
                }
                free(mangled);
            }
            break;
        }
        case NSTRUCTDECL: {
            char *mangled = CompMangleName(c, n->strct.name);
            const char *struct_reg_name = mangled ? mangled : n->strct.name;
            if (n->strct.tpc > 0) {
                int found = 0;
                for (int i = 0; i < c->templatecount; i++) {
                    if (strcmp(c->templates[i].name, struct_reg_name) == 0) {
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    if (c->templatecount >= 512) {
                        CompError(c, n->line, "Too many struct templates registered");
                        if (mangled) free(mangled);
                        break;
                    }
                    COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                    strncpy(t->name, struct_reg_name, 127);
                    t->ast = NodeCopy(n);
                    t->constraintcount = n->strct.constraintcount;
                    if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                        t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                        t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                        for (int j = 0; j < t->constraintcount; j++) {
                            t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                            t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                        }
                    } else {
                        t->constraintparams = NULL;
                        t->constrainttypes = NULL;
                    }
                }
                if (mangled) {
                    int unfound = 0;
                    for (int i = 0; i < c->templatecount; i++) {
                        if (strcmp(c->templates[i].name, n->strct.name) == 0) {
                            unfound = 1;
                            break;
                        }
                    }
                    if (!unfound && c->templatecount < 512) {
                        COMP_ENSURE_CAP(c->templates, c->templatecount, c->templatecap, TemplateDecl); TemplateDecl *t = &c->templates[c->templatecount++];
                        strncpy(t->name, n->strct.name, 127);
                        t->ast = NodeCopy(n);
                        t->constraintcount = n->strct.constraintcount;
                        if (t->constraintcount > 0 && n->strct.constraintparams && n->strct.constrainttypes) {
                            t->constraintparams = malloc(t->constraintcount * sizeof(char *));
                            t->constrainttypes = malloc(t->constraintcount * sizeof(char *));
                            for (int j = 0; j < t->constraintcount; j++) {
                                t->constraintparams[j] = strdup(n->strct.constraintparams[j]);
                                t->constrainttypes[j] = strdup(n->strct.constrainttypes[j]);
                            }
                        } else {
                            t->constraintparams = NULL;
                            t->constrainttypes = NULL;
                        }
                    }
                    free(mangled);
                }
            } else {
                int structidx = -1;
                for (int i = 0; i < c->structcount; i++) {
                    if (strcmp(c->structs[i].name, n->strct.name) == 0) {
                        structidx = i;
                        break;
                    }
                }
                CompilerStruct *s;
                if (structidx < 0) {
                    if (c->structcount >= 512) {
                        CompError(c, n->line, "Too many structs registered");
                        break;
                    }
                    COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); s = &c->structs[c->structcount++];
                    strncpy(s->name, n->strct.name, 127);
                    s->fc = n->strct.fc;
                    s->is_reflect = n->strct.is_reflect;
                    s->fnames = malloc(s->fc * sizeof(char*));
                    s->ftypes = malloc(s->fc * sizeof(char*));
                    for (int i = 0; i < s->fc; i++) {
                        s->fnames[i] = strdup(n->strct.fnames[i]);
                        s->ftypes[i] = strdup(n->strct.ftypes[i]);
                    }
                    s->ic = n->strct.ic;
                    if (s->ic > 0) {
                        s->interfaces = malloc(s->ic * sizeof(char*));
                        for (int i = 0; i < s->ic; i++) {
                            s->interfaces[i] = strdup(n->strct.interfaces[i]);
                        }
                    } else {
                        s->interfaces = NULL;
                    }
                } else {
                    s = &c->structs[structidx];
                }
                if (s->ic > 0) {
                    for (int i = 0; i < s->ic; i++) {
                        int intfidx = -1;
                        for (int k = 0; k < c->interfacecount; k++) {
                            if (strcmp(c->interfaces[k].name, s->interfaces[i]) == 0) {
                                intfidx = k; break;
                            }
                        }
                        if (intfidx >= 0) {
                            CompilerInterface *inf = &c->interfaces[intfidx];
                            for (int j = 0; j < inf->count; j++) {
                                int foundinstruct = 0;
                                for (int f = 0; f < s->fc; f++) {
                                    if (strcmp(s->fnames[f], inf->fnames[j]) == 0) {
                                        foundinstruct = 1; break;
                                    }
                                }
                                if (!foundinstruct && inf->hasdefault && inf->hasdefault[j] && inf->defaultbodies && inf->defaultbodies[j]) {
                                    char defaultfnname[256];
                                    snprintf(defaultfnname, sizeof(defaultfnname), "%s.%s", s->name, inf->fnames[j]);
                                    FnProto *fn = CompNewFn(c, defaultfnname);
                                    if (fn) {
                                        fn->paramcount = inf->paramcounts[j];
                                        fn->isasync = 0;
                                        strncpy(fn->rettype, inf->rettypes[j], 63);
                                        for (int k = 0; k < fn->paramcount; k++) {
                                            strncpy(fn->paramtypes[k], inf->paramtypes[j][k], 63);
                                        }
                                        FnProto *parent = c->current;
                                        c->current = fn;
                                        fn->scopedepth = 0;
                                        for (int k = 0; k < fn->paramcount; k++) {
                                            int slot = CompAddLocal(c, inf->paramnames[j][k], 0);
                                            if (slot >= 0) {
                                                strncpy(c->current->locals[slot].typename, fn->paramtypes[k], 63);
                                            }
                                        }
                                        CompEmitNode(c, inf->defaultbodies[j]);
                                        ChunkWrite(&fn->chunk, OPRETURN, n->line);
                                        c->current = parent;
                                    }
                                    
                                    char sig[512];
                                    CompBuildFnSig(sig, sizeof(sig), inf->paramtypes[j], inf->paramcounts[j], inf->rettypes[j]);
                                    if (!CompStructAddMethod(s, inf->fnames[j], sig)) {
                                        CompError(c, n->line, "Out of memory registering default trait method");
                                    }
                                } else if (!foundinstruct) {
                                    char implfn[256];
                                    snprintf(implfn, sizeof(implfn), "%s.%s", s->name, inf->fnames[j]);
                                    if (CompResolveGlobal(c, implfn, 0) < 0 && gStrictTypes) {
                                        char msg[512];
                                        snprintf(msg, sizeof(msg), "TypeError: struct '%s' does not implement required method '%s' of trait '%s'",
                                                 s->name, inf->fnames[j], inf->name);
                                        CompError(c, n->line, msg);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case NACTORDECL: {
            int structidx = -1;
            for (int i = 0; i < c->structcount; i++) {
                if (strcmp(c->structs[i].name, n->actordecl.name) == 0) {
                    structidx = i;
                    break;
                }
            }
            CompilerStruct *s = NULL;
            if (structidx < 0) {
                if (c->structcount < 512) {
                    COMP_ENSURE_CAP(c->structs, c->structcount, c->structcap, CompilerStruct); s = &c->structs[c->structcount++];
                    strncpy(s->name, n->actordecl.name, 127);
                    s->fc = n->actordecl.fc;
                    s->fnames = malloc(s->fc * sizeof(char*));
                    s->ftypes = malloc(s->fc * sizeof(char*));
                    for (int i = 0; i < s->fc; i++) {
                        s->fnames[i] = strdup(n->actordecl.fnames[i]);
                        s->ftypes[i] = strdup(n->actordecl.ftypes[i] ? n->actordecl.ftypes[i] : "any");
                    }
                    s->ic = 0;
                    s->interfaces = NULL;
                } else {
                    CompError(c, n->line, "Too many structs registered (limit 512)");
                    break;
                }
            }
            for (int i = 0; i < n->actordecl.mc; i++) {
                CompEmitNode(c, n->actordecl.methods[i]);
            }
            FnProto *fn = CompNewFn(c, n->actordecl.name);
            fn->paramcount = n->actordecl.fc;
            for (int i = 0; i < n->actordecl.fc; i++) {
                if (n->actordecl.ftypes && n->actordecl.ftypes[i]) strncpy(fn->paramtypes[i], n->actordecl.ftypes[i], 63);
                else strcpy(fn->paramtypes[i], "any");
            }
            FnProto *parent = c->current;
            c->current = fn;
            fn->scopedepth = 0;
            for (int i = 0; i < n->actordecl.fc; i++) {
                int slot = CompAddLocal(c, n->actordecl.fnames[i], 0);
                if (slot >= 0) {
                    strncpy(c->current->locals[slot].typename, fn->paramtypes[i], 63);
                }
            }

            ChunkWrite(&fn->chunk, OPNEWSTRUCT, n->line);
            int tid = AddStr(c, n->actordecl.name);
            ChunkWriteU16(&fn->chunk, (uint16_t)tid, n->line);
            for (int i = 0; i < n->actordecl.fc; i++) {
                ChunkWrite(&fn->chunk, OPLOAD, n->line);
                ChunkWriteU16(&fn->chunk, (uint16_t)i, n->line);
                ChunkWrite(&fn->chunk, OPSETFIELD, n->line);
                int fid = AddStr(c, n->actordecl.fnames[i]);
                ChunkWriteU16(&fn->chunk, (uint16_t)fid, n->line);
            }
            int fn_hmap_slot = CompAddLocal(c, "fn_hmap", 0);
            int obj_tid = AddStr(c, "Object");
            ChunkWrite(&fn->chunk, OPNEWSTRUCT, n->line);
            ChunkWriteU16(&fn->chunk, (uint16_t)obj_tid, n->line);
            ChunkWrite(&fn->chunk, OPSTORE, n->line);
            ChunkWriteU16(&fn->chunk, (uint16_t)fn_hmap_slot, n->line);
            for (int i = 0; i < n->actordecl.mc; i++) {
                Node *m = n->actordecl.methods[i];
                if (m && m->type == NFNDECL) {
                    char *mname = m->fn.name;
                    char *dot = strchr(mname, '.');
                    const char *shortname = dot ? (dot + 1) : mname;
                    int m_fnid = CompResolveGlobal(c, mname, 0);
                    if (m_fnid >= 0) {
                        ChunkWrite(&fn->chunk, OPPUSHFN, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)m_fnid, n->line);
                        ChunkWrite(&fn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)fn_hmap_slot, n->line);
                        int fid = AddStr(c, shortname);
                        ChunkWrite(&fn->chunk, OPSETFIELD, n->line);
                        ChunkWriteU16(&fn->chunk, (uint16_t)fid, n->line);
                        ChunkWrite(&fn->chunk, OPPOP, n->line);
                    }
                }
            }
            ChunkWrite(&fn->chunk, OPLOAD, n->line);
            ChunkWriteU16(&fn->chunk, (uint16_t)fn_hmap_slot, n->line);

            int spawn_fn = CompResolveGlobal(c, "ActorSpawn", 0);
            if (spawn_fn >= 0) {
                ChunkWrite(&fn->chunk, OPCALL, n->line);
                ChunkWriteU16(&fn->chunk, (uint16_t)spawn_fn, n->line);
                ChunkWrite(&fn->chunk, 2, n->line);
            }
            ChunkWrite(&fn->chunk, OPRETURNVAL, n->line);

            /* Also generate Actor.Spawn(initial_state) wrapper */
            char spawn_name[256];
            snprintf(spawn_name, sizeof(spawn_name), "%s.Spawn", n->actordecl.name);
            FnProto *sfn = CompNewFn(c, spawn_name);
            sfn->paramcount = 1;
            strcpy(sfn->paramtypes[0], "any");
            c->current = sfn;
            sfn->scopedepth = 0;
            CompAddLocal(c, "state", 0);
            ChunkWrite(&sfn->chunk, OPLOAD, n->line);
            ChunkWriteU16(&sfn->chunk, 0, n->line);

            int sfn_hmap_slot = CompAddLocal(c, "sfn_hmap", 0);
            ChunkWrite(&sfn->chunk, OPNEWSTRUCT, n->line);
            ChunkWriteU16(&sfn->chunk, (uint16_t)obj_tid, n->line);
            ChunkWrite(&sfn->chunk, OPSTORE, n->line);
            ChunkWriteU16(&sfn->chunk, (uint16_t)sfn_hmap_slot, n->line);
            for (int i = 0; i < n->actordecl.mc; i++) {
                Node *m = n->actordecl.methods[i];
                if (m && m->type == NFNDECL) {
                    char *mname = m->fn.name;
                    char *dot = strchr(mname, '.');
                    const char *shortname = dot ? (dot + 1) : mname;
                    int m_fnid = CompResolveGlobal(c, mname, 0);
                    if (m_fnid >= 0) {
                        ChunkWrite(&sfn->chunk, OPPUSHFN, n->line);
                        ChunkWriteU16(&sfn->chunk, (uint16_t)m_fnid, n->line);
                        ChunkWrite(&sfn->chunk, OPLOAD, n->line);
                        ChunkWriteU16(&sfn->chunk, (uint16_t)sfn_hmap_slot, n->line);
                        int fid = AddStr(c, shortname);
                        ChunkWrite(&sfn->chunk, OPSETFIELD, n->line);
                        ChunkWriteU16(&sfn->chunk, (uint16_t)fid, n->line);
                        ChunkWrite(&sfn->chunk, OPPOP, n->line);
                    }
                }
            }
            ChunkWrite(&sfn->chunk, OPLOAD, n->line);
            ChunkWriteU16(&sfn->chunk, (uint16_t)sfn_hmap_slot, n->line);

            if (spawn_fn >= 0) {
                ChunkWrite(&sfn->chunk, OPCALL, n->line);
                ChunkWriteU16(&sfn->chunk, (uint16_t)spawn_fn, n->line);
                ChunkWrite(&sfn->chunk, 2, n->line);
            }
            ChunkWrite(&sfn->chunk, OPRETURNVAL, n->line);

            c->current = parent;
            break;
        }
        case NINTERFACEDECL: {
            int found = 0;
            for (int i = 0; i < c->interfacecount; i++) {
                if (strcmp(c->interfaces[i].name, n->interfacedecl.name) == 0) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                if (c->interfacecount >= 512) {
                    CompError(c, n->line, "Too many interfaces registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->interfaces, c->interfacecount, c->interfacecap, CompilerInterface); CompilerInterface *inf = &c->interfaces[c->interfacecount++];
                strncpy(inf->name, n->interfacedecl.name, 127);
                inf->count = n->interfacedecl.count;
                inf->fnames = malloc(inf->count * sizeof(char*));
                inf->rettypes = malloc(inf->count * sizeof(char*));
                inf->paramtypes = malloc(inf->count * sizeof(char**));
                inf->paramnames = malloc(inf->count * sizeof(char**));
                inf->paramcounts = malloc(inf->count * sizeof(int));
                inf->hasdefault = malloc(inf->count * sizeof(int));
                inf->defaultbodies = malloc(inf->count * sizeof(Node*));
                for (int i = 0; i < inf->count; i++) {
                    inf->fnames[i] = strdup(n->interfacedecl.fnames[i]);
                    inf->rettypes[i] = strdup(n->interfacedecl.rettypes[i]);
                    inf->paramcounts[i] = n->interfacedecl.paramcounts[i];
                    inf->hasdefault[i] = n->interfacedecl.hasdefault ? n->interfacedecl.hasdefault[i] : 0;
                    inf->defaultbodies[i] = (n->interfacedecl.hasdefault && n->interfacedecl.hasdefault[i]) ? NodeCopy(n->interfacedecl.defaultbodies[i]) : NULL;
                    int pc = inf->paramcounts[i];
                    if (pc > 0) {
                        inf->paramtypes[i] = malloc(pc * sizeof(char*));
                        inf->paramnames[i] = malloc(pc * sizeof(char*));
                        for (int j = 0; j < pc; j++) {
                            inf->paramtypes[i][j] = strdup(n->interfacedecl.paramtypes[i][j]);
                            inf->paramnames[i][j] = strdup(n->interfacedecl.paramnames[i][j]);
                        }
                    } else {
                        inf->paramtypes[i] = NULL;
                        inf->paramnames[i] = NULL;
                    }
                }
                inf->assoccount = n->interfacedecl.assoccount;
                if (inf->assoccount > 0) {
                    inf->assoctypes = malloc(inf->assoccount * sizeof(char*));
                    for (int i = 0; i < inf->assoccount; i++) {
                        inf->assoctypes[i] = strdup(n->interfacedecl.assoctypes[i]);
                    }
                } else {
                    inf->assoctypes = NULL;
                }
            }
            break;
        }
        case NENUMDECL: {
            int enumidx = -1;
            for (int i = 0; i < c->enumcount; i++) {
                if (strcmp(c->enums[i].name, n->enumdecl.name) == 0) {
                    enumidx = i;
                    break;
                }
            }
            CompilerEnum *en;
            if (enumidx < 0) {
                if (c->enumcount >= 512) {
                    CompError(c, n->line, "Too many enums registered (limit 512)");
                    break;
                }
                COMP_ENSURE_CAP(c->enums, c->enumcount, c->enumcap, CompilerEnum); en = &c->enums[c->enumcount++];
                strncpy(en->name, n->enumdecl.name, 127);
                en->count = n->enumdecl.count;
                en->isadt = n->enumdecl.isadt;
                en->members = malloc(en->count * sizeof(char*));
                en->values = malloc(en->count * sizeof(int64_t));
                for (int i = 0; i < en->count; i++) {
                    en->members[i] = strdup(n->enumdecl.members[i]);
                    en->values[i] = n->enumdecl.values[i];
                }
            } else {
                en = &c->enums[enumidx];
            }
            
            if (en->isadt) {
                // generate ADT constructor helper
                for (int i = 0; i < en->count; i++) {
                    char constructorname[256];
                    snprintf(constructorname, sizeof(constructorname), "%s.%s", en->name, en->members[i]);
                    
                    int paramcount = n->enumdecl.membertypecounts[i];
                    FnProto *fn = CompNewFn(c, constructorname);
                    if (!fn) continue;
                    fn->paramcount = paramcount;
                    fn->localcount = paramcount + 1; // arg slots 0..N-1, slot N is struct
                    FnEnsureLocals(fn, fn->localcount);
                    CompSafeCopy(fn->rettype, sizeof(fn->rettype), en->name);
                    for (int p = 0; p < paramcount; p++) {
                        if (n->enumdecl.membertypes[i][p]) {
                            CompSafeCopy(fn->paramtypes[p], sizeof(fn->paramtypes[p]), n->enumdecl.membertypes[i][p]);
                        } else {
                            CompSafeCopy(fn->paramtypes[p], sizeof(fn->paramtypes[p]), "any");
                        }
                    }
                    
                    Chunk *ch = &fn->chunk;
                    int line = n->line;
                    
                    // create variant struct
                    int variantnameid = AddStr(c, constructorname);
                    ChunkWrite(ch, OPNEWSTRUCT, line);
                    ChunkWriteU16(ch, (uint16_t)variantnameid, line);
                    
                    // store struct in local slot
                    ChunkWrite(ch, OPSTORE, line);
                    ChunkWriteU16(ch, (uint16_t)paramcount, line);
                    
                    // set struct tag
                    int tagid = AddStr(c, "$tag");
                    ChunkWrite(ch, OPPUSHSTR, line);
                    ChunkWriteU16(ch, (uint16_t)variantnameid, line);
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)paramcount, line);
                    ChunkWrite(ch, OPSETFIELD, line);
                    ChunkWriteU16(ch, (uint16_t)tagid, line);
                    ChunkWrite(ch, OPPOP, line); // pop setfield value
                    
                    // populate fields
                    for (int p = 0; p < paramcount; p++) {
                        char fieldname[32];
                        snprintf(fieldname, sizeof(fieldname), "field%d", p);
                        int fid = AddStr(c, fieldname);
                        
                        ChunkWrite(ch, OPLOAD, line);
                        ChunkWriteU16(ch, (uint16_t)p, line); // push parameter value
                        ChunkWrite(ch, OPLOAD, line);
                        ChunkWriteU16(ch, (uint16_t)paramcount, line); // push struct
                        ChunkWrite(ch, OPSETFIELD, line);
                        ChunkWriteU16(ch, (uint16_t)fid, line);
                        ChunkWrite(ch, OPPOP, line); // pop setfield value
                    }
                    
                    // load and return
                    ChunkWrite(ch, OPLOAD, line);
                    ChunkWriteU16(ch, (uint16_t)paramcount, line);
                    ChunkWrite(ch, OPRETURNVAL, line);
                }
                
                // generate toString method
                char tostrname[256];
                snprintf(tostrname, sizeof(tostrname), "%s.ToString", en->name);
                FnProto *fntostr = CompNewFn(c, tostrname);
                if (fntostr) {
                    fntostr->paramcount = 1;
                    fntostr->localcount = 1;
                    FnEnsureLocals(fntostr, 1);
                    strncpy(fntostr->rettype, "string", 63);
                    strcpy(fntostr->paramtypes[0], en->name);
                    
                    Chunk *chtostr = &fntostr->chunk;
                    int line = n->line;
                    int tagid = AddStr(c, "$tag");
                    int strfnid = CompResolveGlobal(c, "String", 0);
                    
                    for (int i = 0; i < en->count; i++) {
                        char constructorname[256];
                        snprintf(constructorname, sizeof(constructorname), "%s.%s", en->name, en->members[i]);
                        int variantnameid = AddStr(c, constructorname);
                        
                        ChunkWrite(chtostr, OPLOAD, line);
                        ChunkWriteU16(chtostr, 0, line);
                        ChunkWrite(chtostr, OPGETFIELD, line);
                        ChunkWriteU16(chtostr, (uint16_t)tagid, line);
                        
                        ChunkWrite(chtostr, OPPUSHSTR, line);
                        ChunkWriteU16(chtostr, (uint16_t)variantnameid, line);
                        
                        ChunkWrite(chtostr, OPEQ, line);
                        int jumpiffalse = ChunkEmitJump(chtostr, OPJUMPIFFALSE, line);
                        
                        int membernameid = AddStr(c, en->members[i]);
                        ChunkWrite(chtostr, OPPUSHSTR, line);
                        ChunkWriteU16(chtostr, (uint16_t)membernameid, line);
                        
                        int paramcount = n->enumdecl.membertypecounts[i];
                        if (paramcount > 0) {
                            int openparenid = AddStr(c, "(");
                            ChunkWrite(chtostr, OPPUSHSTR, line);
                            ChunkWriteU16(chtostr, (uint16_t)openparenid, line);
                            ChunkWrite(chtostr, OPADD, line);
                            
                            for (int p = 0; p < paramcount; p++) {
                                char fieldname[32];
                                snprintf(fieldname, sizeof(fieldname), "field%d", p);
                                int fid = AddStr(c, fieldname);
                                
                                ChunkWrite(chtostr, OPLOAD, line);
                                ChunkWriteU16(chtostr, 0, line);
                                ChunkWrite(chtostr, OPGETFIELD, line);
                                ChunkWriteU16(chtostr, (uint16_t)fid, line);
                                
                                if (strfnid >= 0) {
                                    ChunkWrite(chtostr, OPCALL, line);
                                    ChunkWriteU16(chtostr, (uint16_t)strfnid, line);
                                    ChunkWrite(chtostr, 1, line);
                                }
                                
                                ChunkWrite(chtostr, OPADD, line);
                                
                                if (p + 1 < paramcount) {
                                    int commaid = AddStr(c, ", ");
                                    ChunkWrite(chtostr, OPPUSHSTR, line);
                                    ChunkWriteU16(chtostr, (uint16_t)commaid, line);
                                    ChunkWrite(chtostr, OPADD, line);
                                }
                            }
                            
                            int closeparenid = AddStr(c, ")");
                            ChunkWrite(chtostr, OPPUSHSTR, line);
                            ChunkWriteU16(chtostr, (uint16_t)closeparenid, line);
                            ChunkWrite(chtostr, OPADD, line);
                        }
                        
                        ChunkWrite(chtostr, OPRETURNVAL, line);
                        ChunkPatchJump(chtostr, jumpiffalse);
                    }
                    
                    int unknownid = AddStr(c, "Unknown ADT");
                    ChunkWrite(chtostr, OPPUSHSTR, line);
                    ChunkWriteU16(chtostr, (uint16_t)unknownid, line);
                    ChunkWrite(chtostr, OPRETURNVAL, line);
                }
                
                // generate eq method
                char eqname[256];
                snprintf(eqname, sizeof(eqname), "%s.Eq", en->name);
                FnProto *fneq = CompNewFn(c, eqname);
                if (fneq) {
                    fneq->paramcount = 2;
                    fneq->localcount = 2;
                    FnEnsureLocals(fneq, 2);
                    strncpy(fneq->rettype, "bool", 63);
                    strcpy(fneq->paramtypes[0], en->name);
                    strcpy(fneq->paramtypes[1], en->name);
                    
                    Chunk *cheq = &fneq->chunk;
                    int line = n->line;
                    int tagid = AddStr(c, "$tag");
                    
                    ChunkWrite(cheq, OPLOAD, line);
                    ChunkWriteU16(cheq, 0, line);
                    ChunkWrite(cheq, OPGETFIELD, line);
                    ChunkWriteU16(cheq, (uint16_t)tagid, line);
                    
                    ChunkWrite(cheq, OPLOAD, line);
                    ChunkWriteU16(cheq, 1, line);
                    ChunkWrite(cheq, OPGETFIELD, line);
                    ChunkWriteU16(cheq, (uint16_t)tagid, line);
                    
                    ChunkWrite(cheq, OPEQ, line);
                    int sametagjump = ChunkEmitJump(cheq, OPJUMPIFFALSE, line);
                    
                    for (int i = 0; i < en->count; i++) {
                        char constructorname[256];
                        snprintf(constructorname, sizeof(constructorname), "%s.%s", en->name, en->members[i]);
                        int variantnameid = AddStr(c, constructorname);
                        
                        ChunkWrite(cheq, OPLOAD, line);
                        ChunkWriteU16(cheq, 0, line);
                        ChunkWrite(cheq, OPGETFIELD, line);
                        ChunkWriteU16(cheq, (uint16_t)tagid, line);
                        
                        ChunkWrite(cheq, OPPUSHSTR, line);
                        ChunkWriteU16(cheq, (uint16_t)variantnameid, line);
                        
                        ChunkWrite(cheq, OPEQ, line);
                        int variantmismatchjump = ChunkEmitJump(cheq, OPJUMPIFFALSE, line);
                        
                        int paramcount = n->enumdecl.membertypecounts[i];
                        int fieldmismatchjumps[128];
                        int mismatchcount = 0;
                        
                        for (int p = 0; p < paramcount; p++) {
                            char fieldname[32];
                            snprintf(fieldname, sizeof(fieldname), "field%d", p);
                            int fid = AddStr(c, fieldname);
                            
                            ChunkWrite(cheq, OPLOAD, line);
                            ChunkWriteU16(cheq, 0, line);
                            ChunkWrite(cheq, OPGETFIELD, line);
                            ChunkWriteU16(cheq, (uint16_t)fid, line);
                            
                            ChunkWrite(cheq, OPLOAD, line);
                            ChunkWriteU16(cheq, 1, line);
                            ChunkWrite(cheq, OPGETFIELD, line);
                            ChunkWriteU16(cheq, (uint16_t)fid, line);
                            
                            ChunkWrite(cheq, OPEQ, line);
                            fieldmismatchjumps[mismatchcount++] = ChunkEmitJump(cheq, OPJUMPIFFALSE, line);
                        }
                        
                        ChunkWrite(cheq, OPPUSHBOOL, line);
                        ChunkWrite(cheq, 1, line);
                        ChunkWrite(cheq, OPRETURNVAL, line);
                        
                        for (int m = 0; m < mismatchcount; m++) {
                            ChunkPatchJump(cheq, fieldmismatchjumps[m]);
                        }
                        
                        ChunkPatchJump(cheq, variantmismatchjump);
                    }
                    
                    ChunkWrite(cheq, OPPUSHBOOL, line);
                    ChunkWrite(cheq, 0, line);
                    ChunkWrite(cheq, OPRETURNVAL, line);
                    
                    ChunkPatchJump(cheq, sametagjump);
                    ChunkWrite(cheq, OPPUSHBOOL, line);
                    ChunkWrite(cheq, 0, line);
                    ChunkWrite(cheq, OPRETURNVAL, line);
                }
            }
            break;
        }
        case NMODULE: {
            /* Save current namespace, build new nested namespace */
            char saved_ns[512];
            CompSafeCopy(saved_ns, sizeof(saved_ns), c->current_namespace);
            CompAppendNs(c->current_namespace, sizeof(c->current_namespace), n->single.var);
            /* Compile the module body with the new namespace active */
            if (n->single.expr) CompEmitNode(c, n->single.expr);
            /* Restore namespace */
            CompSafeCopy(c->current_namespace, sizeof(c->current_namespace), saved_ns);
            break;
        }
        case NUSE: {
            /* [pub] use path::item  OR  use path::* */
            const char *target = n->decl.tname;
            if (!target) break;
            int vis = n->decl.visibility;
            /* Wildcard: use math::*  -  import all pub symbols from that namespace */
            size_t tlen = strlen(target);
            if (tlen >= 3 && strcmp(target + tlen - 3, "::*") == 0) {
                /* Extract namespace prefix */
                char ns_prefix[256];
                size_t pcopy = (tlen - 3 < sizeof(ns_prefix) - 1) ? (tlen - 3) : (sizeof(ns_prefix) - 1);
                memcpy(ns_prefix, target, pcopy);
                ns_prefix[pcopy] = '\0';
                /* Scan all known functions and register aliases for public ones in that ns */
                size_t pfx_len = strlen(ns_prefix);
                for (int fi = 0; fi < c->fncount; fi++) {
                    const char *fname = c->fns[fi]->name;
                    if (strncmp(fname, ns_prefix, pfx_len) == 0 && fname[pfx_len] == ':' && fname[pfx_len+1] == ':') {
                        const char *basename = fname + pfx_len + 2;
                        /* Check visibility in symbol table */
                        int sym_vis = VIS_PUB;
                        for (int si = 0; si < c->mod_symbol_count; si++) {
                            if (strcmp(c->mod_symbols[si].name, fname) == 0) {
                                sym_vis = c->mod_symbols[si].visibility;
                                break;
                            }
                        }
                        if (sym_vis == VIS_PUB || sym_vis == VIS_DEFAULT) {
                            CompRegisterAliasHelper(c, basename, fname, vis, c->currentfilepath);
                        }
                    }
                }
            } else {
                /* Specific: use math::add  -> alias "add" -> "math::add" */
                const char *last_sep = strrchr(target, ':');
                if (last_sep && last_sep > target && *(last_sep-1) == ':') {
                    const char *basename = last_sep + 1;
                    CompRegisterAliasHelper(c, basename, target, vis, c->currentfilepath);
                    /* Also register full path as itself (for use math::add; then math::add(...) ) */
                    CompRegisterAliasHelper(c, target, target, vis, c->currentfilepath);
                } else {
                    /* No separator  -  plain "use foo;" just register as itself */
                    CompRegisterAliasHelper(c, target, target, vis, c->currentfilepath);
                }
            }
            break;
        }
        case NIMPORT:
            CompEmitImportNode(c, n);
            break;
        case NFORIN: {
            if (n->forin.isasync) {
                char itervar[64];
                char itemvar[64];
                snprintf(itervar, sizeof(itervar), "__iter_tmp_%d", c->current->localcount);
                snprintf(itemvar, sizeof(itemvar), "%s", n->forin.var);

                Node *iterdecl = NodeNew(NVARDECL, n->line);
                iterdecl->decl.name = strdup(itervar);
                iterdecl->decl.tname = strdup("any");
                iterdecl->decl.isconstflag = 0;
                iterdecl->decl.init = NodeCopy(n->forin.iter);

                Node *cond = NodeNew(NBOOL, n->line);
                cond->sval = strdup("true");

                Node *whilebody = NodeNew(NBLOCK, n->line);
                whilebody->block.count = 3;
                whilebody->block.stmts = malloc(3 * sizeof(Node*));

                Node *itemdecl = NodeNew(NVARDECL, n->line);
                itemdecl->decl.name = strdup(itemvar);
                itemdecl->decl.tname = strdup("any");
                itemdecl->decl.isconstflag = 0;
                itemdecl->decl.init = NodeNew(NNULL, n->line);
                
                Node *typecall = NodeNew(NCALL, n->line);
                typecall->call.callee = NodeNew(NIDENT, n->line);
                typecall->call.callee->sval = strdup("type");
                typecall->call.argc = 1;
                typecall->call.args = malloc(sizeof(Node*));
                typecall->call.args[0] = NodeNew(NIDENT, n->line);
                typecall->call.args[0]->sval = strdup(itervar);
                typecall->call.isspread = calloc(1, sizeof(int));
                
                Node *chanstr = NodeNew(NSTR, n->line);
                chanstr->sval = strdup("channel");
                
                Node *ischanop = NodeNew(NBINOP, n->line);
                ischanop->binop.op = strdup("==");
                ischanop->binop.left = typecall;
                ischanop->binop.right = chanstr;

                Node *thenblock = NodeNew(NBLOCK, n->line);
                thenblock->block.count = 1;
                thenblock->block.stmts = malloc(sizeof(Node*));
                
                Node *recvcall = NodeNew(NCALL, n->line);
                recvcall->call.callee = NodeNew(NIDENT, n->line);
                recvcall->call.callee->sval = strdup("Receive");
                recvcall->call.argc = 1;
                recvcall->call.args = malloc(sizeof(Node*));
                recvcall->call.args[0] = NodeNew(NIDENT, n->line);
                recvcall->call.args[0]->sval = strdup(itervar);
                recvcall->call.isspread = calloc(1, sizeof(int));

                Node *thenassign = NodeNew(NASSIGN, n->line);
                thenassign->assign.target = NodeNew(NIDENT, n->line);
                thenassign->assign.target->sval = strdup(itemvar);
                thenassign->assign.value = recvcall;

                Node *thenstmt = NodeNew(NEXPRSTMT, n->line);
                thenstmt->single.expr = thenassign;
                thenblock->block.stmts[0] = thenstmt;

                Node *elseblock = NodeNew(NBLOCK, n->line);
                elseblock->block.count = 1;
                elseblock->block.stmts = malloc(sizeof(Node*));

                Node *nextmember = NodeNew(NMEMBER, n->line);
                nextmember->member.obj = NodeNew(NIDENT, n->line);
                nextmember->member.obj->sval = strdup(itervar);
                nextmember->member.field = strdup("next");

                Node *nextcall = NodeNew(NCALL, n->line);
                nextcall->call.callee = nextmember;
                nextcall->call.argc = 0;
                nextcall->call.args = NULL;
                nextcall->call.isspread = NULL;

                Node *awaitexpr = NodeNew(NAWAIT, n->line);
                awaitexpr->awaitn.expr = nextcall;
                awaitexpr->awaitn.timeout = NULL;

                Node *elseassign = NodeNew(NASSIGN, n->line);
                elseassign->assign.target = NodeNew(NIDENT, n->line);
                elseassign->assign.target->sval = strdup(itemvar);
                elseassign->assign.value = awaitexpr;

                Node *elsestmt = NodeNew(NEXPRSTMT, n->line);
                elsestmt->single.expr = elseassign;
                elseblock->block.stmts[0] = elsestmt;

                Node *ifstmt = NodeNew(NIF, n->line);
                ifstmt->ifn.cond = ischanop;
                ifstmt->ifn.then = thenblock;
                ifstmt->ifn.els = elseblock;

                Node *nullval = NodeNew(NNULL, n->line);
                Node *isnullop = NodeNew(NBINOP, n->line);
                isnullop->binop.op = strdup("==");
                isnullop->binop.left = NodeNew(NIDENT, n->line);
                isnullop->binop.left->sval = strdup(itemvar);
                isnullop->binop.right = nullval;

                Node *breakthen = NodeNew(NBLOCK, n->line);
                breakthen->block.count = 1;
                breakthen->block.stmts = malloc(sizeof(Node*));
                breakthen->block.stmts[0] = NodeNew(NBREAK, n->line);

                Node *breakif = NodeNew(NIF, n->line);
                breakif->ifn.cond = isnullop;
                breakif->ifn.then = breakthen;
                breakif->ifn.els = NULL;

                Node *userbody = NodeCopy(n->forin.body);

                Node *initblock = NodeNew(NBLOCK, n->line);
                initblock->block.count = 2;
                initblock->block.stmts = malloc(2 * sizeof(Node*));
                initblock->block.stmts[0] = itemdecl;
                initblock->block.stmts[1] = ifstmt;

                whilebody->block.stmts[0] = initblock;
                whilebody->block.stmts[1] = breakif;
                whilebody->block.stmts[2] = userbody;

                Node *whilestmt = NodeNew(NWHILE, n->line);
                whilestmt->whilen.cond = cond;
                whilestmt->whilen.body = whilebody;

                Node *outerblock = NodeNew(NBLOCK, n->line);
                outerblock->block.count = 2;
                outerblock->block.stmts = malloc(2 * sizeof(Node*));
                outerblock->block.stmts[0] = iterdecl;
                outerblock->block.stmts[1] = whilestmt;

                CompEmitNode(c, outerblock);
                NodeFree(outerblock);
                break;
            }
            char itervar[64];
            char ivar[64];
            snprintf(itervar, sizeof(itervar), "__iter_tmp_%d", c->current->localcount);
            snprintf(ivar, sizeof(ivar), "__i_tmp_%d", c->current->localcount + 1);
            
            Node *iterdecl = NodeNew(NVARDECL, n->line);
            iterdecl->decl.name = strdup(itervar);
            iterdecl->decl.tname = strdup("any");
            iterdecl->decl.isconstflag = 0;
            iterdecl->decl.init = NodeCopy(n->forin.iter);
            
            // 1. Array loop
            Node *idecl = NodeNew(NVARDECL, n->line);
            idecl->decl.name = strdup(ivar);
            idecl->decl.tname = strdup("int");
            idecl->decl.isconstflag = 0;
            idecl->decl.init = NodeNew(NINT, n->line);
            idecl->decl.init->ival = 0;
            
            Node *cond = NodeNew(NBINOP, n->line);
            cond->binop.op = strdup("<");
            cond->binop.left = NodeNew(NIDENT, n->line);
            cond->binop.left->sval = strdup(ivar);
            
            Node *lencall = NodeNew(NCALL, n->line);
            lencall->call.callee = NodeNew(NIDENT, n->line);
            lencall->call.callee->sval = strdup("Length");
            lencall->call.argc = 1;
            lencall->call.args = malloc(sizeof(Node*));
            lencall->call.args[0] = NodeNew(NIDENT, n->line);
            lencall->call.args[0]->sval = strdup(itervar);
            lencall->call.isspread = calloc(1, sizeof(int));
            lencall->call.tc = 0;
            lencall->call.targs = NULL;
            cond->binop.right = lencall;
            
            Node *whilebody = NodeNew(NBLOCK, n->line);
            whilebody->block.count = 3;
            whilebody->block.stmts = malloc(3 * sizeof(Node*));
            
            Node *vardecl = NodeNew(NVARDECL, n->line);
            vardecl->decl.name = strdup(n->forin.var);
            vardecl->decl.tname = strdup("any");
            vardecl->decl.isconstflag = 0;
            Node *idxexpr = NodeNew(NINDEX, n->line);
            idxexpr->index.arr = NodeNew(NIDENT, n->line);
            idxexpr->index.arr->sval = strdup(itervar);
            idxexpr->index.idx = NodeNew(NIDENT, n->line);
            idxexpr->index.idx->sval = strdup(ivar);
            vardecl->decl.init = idxexpr;
            whilebody->block.stmts[0] = vardecl;
            
            whilebody->block.stmts[1] = NodeCopy(n->forin.body);
            
            Node *incassign = NodeNew(NASSIGN, n->line);
            incassign->assign.target = NodeNew(NIDENT, n->line);
            incassign->assign.target->sval = strdup(ivar);
            Node *addop = NodeNew(NBINOP, n->line);
            addop->binop.op = strdup("+");
            addop->binop.left = NodeNew(NIDENT, n->line);
            addop->binop.left->sval = strdup(ivar);
            addop->binop.right = NodeNew(NINT, n->line);
            addop->binop.right->ival = 1;
            incassign->assign.value = addop;
            
            Node *incstmt = NodeNew(NEXPRSTMT, n->line);
            incstmt->single.expr = incassign;
            incstmt->single.var = NULL;
            whilebody->block.stmts[2] = incstmt;
            
            Node *whilestmt = NodeNew(NWHILE, n->line);
            whilestmt->whilen.cond = cond;
            whilestmt->whilen.body = whilebody;

            Node *thenblock = NodeNew(NBLOCK, n->line);
            thenblock->block.count = 2;
            thenblock->block.stmts = malloc(2 * sizeof(Node*));
            thenblock->block.stmts[0] = idecl;
            thenblock->block.stmts[1] = whilestmt;

            // 2. Generic Iterator protocol loop
            char itobjvar[64];
            snprintf(itobjvar, sizeof(itobjvar), "__it_obj_%d", c->current->localcount + 2);
            Node *itcall = NodeNew(NCALL, n->line);
            itcall->call.callee = NodeNew(NIDENT, n->line);
            itcall->call.callee->sval = strdup("iter");
            itcall->call.argc = 1;
            itcall->call.args = malloc(sizeof(Node*));
            itcall->call.args[0] = NodeNew(NIDENT, n->line);
            itcall->call.args[0]->sval = strdup(itervar);
            itcall->call.isspread = calloc(1, sizeof(int));
            itcall->call.tc = 0;
            itcall->call.targs = NULL;

            Node *itdecl = NodeNew(NVARDECL, n->line);
            itdecl->decl.name = strdup(itobjvar);
            itdecl->decl.tname = strdup("any");
            itdecl->decl.isconstflag = 0;
            itdecl->decl.init = itcall;

            char stepvar[64];
            snprintf(stepvar, sizeof(stepvar), "__step_tmp_%d", c->current->localcount + 3);

            Node *stepcall = NodeNew(NCALL, n->line);
            stepcall->call.callee = NodeNew(NIDENT, n->line);
            stepcall->call.callee->sval = strdup("__aks_iter_step");
            stepcall->call.argc = 1;
            stepcall->call.args = malloc(sizeof(Node*));
            stepcall->call.args[0] = NodeNew(NIDENT, n->line);
            stepcall->call.args[0]->sval = strdup(itobjvar);
            stepcall->call.isspread = calloc(1, sizeof(int));
            stepcall->call.tc = 0;
            stepcall->call.targs = NULL;

            Node *stepdecl = NodeNew(NVARDECL, n->line);
            stepdecl->decl.name = strdup(stepvar);
            stepdecl->decl.tname = strdup("any");
            stepdecl->decl.isconstflag = 0;
            stepdecl->decl.init = stepcall;

            Node *doneidx = NodeNew(NINDEX, n->line);
            doneidx->index.arr = NodeNew(NIDENT, n->line);
            doneidx->index.arr->sval = strdup(stepvar);
            doneidx->index.idx = NodeNew(NINT, n->line);
            doneidx->index.idx->ival = 0;

            Node *breakbody = NodeNew(NBLOCK, n->line);
            breakbody->block.count = 1;
            breakbody->block.stmts = malloc(sizeof(Node*));
            breakbody->block.stmts[0] = NodeNew(NBREAK, n->line);

            Node *ifdone = NodeNew(NIF, n->line);
            ifdone->ifn.cond = doneidx;
            ifdone->ifn.then = breakbody;
            ifdone->ifn.els = NULL;

            Node *validx = NodeNew(NINDEX, n->line);
            validx->index.arr = NodeNew(NIDENT, n->line);
            validx->index.arr->sval = strdup(stepvar);
            validx->index.idx = NodeNew(NINT, n->line);
            validx->index.idx->ival = 1;

            Node *uservardecl = NodeNew(NVARDECL, n->line);
            uservardecl->decl.name = strdup(n->forin.var);
            uservardecl->decl.tname = strdup("any");
            uservardecl->decl.isconstflag = 0;
            uservardecl->decl.init = validx;

            Node *iterwhilebody = NodeNew(NBLOCK, n->line);
            iterwhilebody->block.count = 4;
            iterwhilebody->block.stmts = malloc(4 * sizeof(Node*));
            iterwhilebody->block.stmts[0] = stepdecl;
            iterwhilebody->block.stmts[1] = ifdone;
            iterwhilebody->block.stmts[2] = uservardecl;
            iterwhilebody->block.stmts[3] = NodeCopy(n->forin.body);

            Node *truecond = NodeNew(NBOOL, n->line);
            truecond->sval = strdup("true");

            Node *iterwhilestmt = NodeNew(NWHILE, n->line);
            iterwhilestmt->whilen.cond = truecond;
            iterwhilestmt->whilen.body = iterwhilebody;

            Node *elseblock = NodeNew(NBLOCK, n->line);
            elseblock->block.count = 2;
            elseblock->block.stmts = malloc(2 * sizeof(Node*));
            elseblock->block.stmts[0] = itdecl;
            elseblock->block.stmts[1] = iterwhilestmt;

            // 3. Condition check: type(__iter_tmp) == "array"
            Node *typecall = NodeNew(NCALL, n->line);
            typecall->call.callee = NodeNew(NIDENT, n->line);
            typecall->call.callee->sval = strdup("type");
            typecall->call.argc = 1;
            typecall->call.args = malloc(sizeof(Node*));
            typecall->call.args[0] = NodeNew(NIDENT, n->line);
            typecall->call.args[0]->sval = strdup(itervar);
            typecall->call.isspread = calloc(1, sizeof(int));
            typecall->call.tc = 0;
            typecall->call.targs = NULL;
            
            Node *arrstr = NodeNew(NSTR, n->line);
            arrstr->sval = strdup("array");
            
            Node *isarrayop = NodeNew(NBINOP, n->line);
            isarrayop->binop.op = strdup("==");
            isarrayop->binop.left = typecall;
            isarrayop->binop.right = arrstr;

            Node *dispatchif = NodeNew(NIF, n->line);
            dispatchif->ifn.cond = isarrayop;
            dispatchif->ifn.then = thenblock;
            dispatchif->ifn.els = elseblock;

            Node *outerblock = NodeNew(NBLOCK, n->line);
            outerblock->block.count = 2;
            outerblock->block.stmts = malloc(2 * sizeof(Node*));
            outerblock->block.stmts[0] = iterdecl;
            outerblock->block.stmts[1] = dispatchif;
            
            CompEmitNode(c, outerblock);
            NodeFree(outerblock);
            break;
        }
        case NTRYCATCH: {
            c->trydepth++;
            int trypushoffset = ChunkEmitJump(ch, OPTRYPUSH, n->line);
            CompEmitNode(c, n->trycatch.tryblock);
            c->trydepth--;
            ChunkWrite(ch, OPTRYPOP, n->line);
            int skipcatchjump = ChunkEmitJump(ch, OPJUMP, n->line);
            ChunkPatchJump(ch, trypushoffset);
            c->current->scopedepth++;
            int errslot = CompAddLocal(c, n->trycatch.errvar, 0);
            ChunkWrite(ch, OPSTORE, n->line);
            ChunkWriteU16(ch, (uint16_t)errslot, n->line);
            CompEmitNode(c, n->trycatch.catchblock);
            c->current->scopedepth--;
            ChunkPatchJump(ch, skipcatchjump);
            break;
        }
        case NTHROW: {
            if (c->current) {
                for (int i = c->current->errdefer_count - 1; i >= 0; i--) {
                    CompEmitNode(c, c->current->errdefers[i]);
                }
                for (int i = c->current->defer_count - 1; i >= 0; i--) {
                    CompEmitNode(c, c->current->defers[i]);
                }
            }
            CompEmitExpr(c, n->throwstmt.expr);
            ChunkWrite(ch, OPTHROW, n->line);
            break;
        }
        case NPROGRAM: {
            /* Pass 0: Recursively register all use-aliases (including pub use
             * re-exports inside module blocks) so they are available when
             * compiling function bodies in Pass 2. */
            for (int i = 0; i < n->block.count; i++) {
                CompPreregisterAllUses(c, n->block.stmts[i]);
            }
            /* Pass 1: Emit all type, struct, actor, interface, enum, and macro declarations first. */
            for (int i = 0; i < n->block.count; i++) {
                if (!n->block.stmts[i]) continue;
                NType t = n->block.stmts[i]->type;
                if (t == NSTRUCTDECL || t == NENUMDECL || t == NTYPEALIAS || t == NMACRODECL || t == NACTORDECL || t == NINTERFACEDECL) {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            /* Pass 2: Emit all function declarations so they are fully compiled
             * and available for compile-time function execution (CTFE). */
            for (int i = 0; i < n->block.count; i++) {
                if (n->block.stmts[i] && n->block.stmts[i]->type == NFNDECL) {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            /* Pass 3: Emit all other statements (main execution code) */
            int last_non_fn_idx = -1;
            for (int i = 0; i < n->block.count; i++) {
                if (!n->block.stmts[i]) continue;
                NType t = n->block.stmts[i]->type;
                if (t != NSTRUCTDECL && t != NENUMDECL && t != NTYPEALIAS && t != NMACRODECL && t != NACTORDECL && t != NINTERFACEDECL && t != NFNDECL) {
                    last_non_fn_idx = i;
                }
            }
            for (int i = 0; i < n->block.count; i++) {
                if (!n->block.stmts[i]) continue;
                NType t = n->block.stmts[i]->type;
                if (t == NSTRUCTDECL || t == NENUMDECL || t == NTYPEALIAS || t == NMACRODECL || t == NACTORDECL || t == NINTERFACEDECL || t == NFNDECL) continue;

                if (i == last_non_fn_idx && c->iseval) {
                    if (n->block.stmts[i]->type == NEXPRSTMT) {
                        CompEmitExpr(c, n->block.stmts[i]->single.expr);
                    } else if (n->block.stmts[i]->type == NRETURN) {
                        Node *retstmt = n->block.stmts[i];
                        if (retstmt->single.expr) {
                            CompEmitExpr(c, retstmt->single.expr);
                        } else {
                            ChunkWrite(ch, OPPUSHNULL, n->line);
                        }
                    } else {
                        CompEmitNode(c, n->block.stmts[i]);
                        ChunkWrite(ch, OPPUSHNULL, n->line);
                    }
                } else {
                    CompEmitNode(c, n->block.stmts[i]);
                }
            }
            if (c->iseval && last_non_fn_idx == -1) {
                ChunkWrite(ch, OPPUSHNULL, n->line);
            }
            break;
        }
        case NASM: {
            int strid = AddStr(c, n->asmstmt.code ? n->asmstmt.code : "");
            ChunkWrite(ch, OPASM, n->line);
            ChunkWriteU16(ch, (uint16_t)strid, n->line);
            ChunkWrite(ch, OPPOP, n->line);
            break;
        }
        case NEFFECTDECL: {
            int sid = AddStr(c, n->effectdecl.name);
            ChunkWrite(ch, OPNEWSTRUCT, n->line);
            ChunkWriteU16(ch, (uint16_t)sid, n->line);
            ChunkWrite(ch, OPSTOREGLOBAL, n->line);
            ChunkWriteU16(ch, (uint16_t)sid, n->line);
            for (int i = 0; i < n->effectdecl.opcount; i++) {
                int fsid = AddStr(c, n->effectdecl.opnames[i]);
                int full_op_len = (int)strlen(n->effectdecl.name) + 1 + (int)strlen(n->effectdecl.opnames[i]) + 1;
                char *full_op = malloc(full_op_len);
                snprintf(full_op, full_op_len, "%s.%s", n->effectdecl.name, n->effectdecl.opnames[i]);
                int val_sid = AddStr(c, full_op);
                free(full_op);
                ChunkWrite(ch, OPPUSHSTR, n->line);
                ChunkWriteU16(ch, (uint16_t)val_sid, n->line);
                ChunkWrite(ch, OPLOADGLOBAL, n->line);
                ChunkWriteU16(ch, (uint16_t)sid, n->line);
                ChunkWrite(ch, OPSETFIELD, n->line);
                ChunkWriteU16(ch, (uint16_t)fsid, n->line);
                ChunkWrite(ch, OPPOP, n->line);
            }
            break;
        }
        case NCONST_EVAL: {
            if (n->single.expr) {
                CompRunCTFE(c, n->single.expr, n->line);
                ChunkWrite(ch, OP_STATIC_RELEASE, n->line);
            }
            break;
        }
        case NATOMIC: {
            CompEmitExpr(c, n);
            ChunkWrite(ch, OPPOP, n->line);
            break;
        }
        case NCHOREO: {
            if (n->choreodecl.choreo_src) {
                AksChoreoReport crep;
                memset(&crep, 0, sizeof(crep));
                if (!AksChoreoCompile(n->choreodecl.choreo_src, &crep)) {
                    CompError(c, n->line,
                              crep.error_msg[0] ? crep.error_msg : "Choreography verification failed");
                }
                if (n->choreodecl.name) {
                    int val_sid = AddStr(c, n->choreodecl.choreo_src);
                    int slot = CompAddLocal(c, n->choreodecl.name, 1);
                    if (slot >= 0) {
                        CompSafeCopy(c->current->locals[slot].typename,
                                     sizeof(c->current->locals[slot].typename), "string");
                        ChunkWrite(ch, OPPUSHSTR, n->line);
                        ChunkWriteU16(ch, (uint16_t)val_sid, n->line);
                        ChunkWrite(ch, OPSTORE, n->line);
                        ChunkWriteU16(ch, (uint16_t)slot, n->line);
                    }
                    if (c->current->scopedepth == 0) {
                        int gsid = AddStr(c, n->choreodecl.name);
                        ChunkWrite(ch, OPPUSHSTR, n->line);
                        ChunkWriteU16(ch, (uint16_t)val_sid, n->line);
                        ChunkWrite(ch, OPSTOREGLOBAL, n->line);
                        ChunkWriteU16(ch, (uint16_t)gsid, n->line);
                    }
                }
            }
            break;
        }
        default:
            // expression statement
            CompEmitExpr(c,n);
            ChunkWrite(ch,OPPOP,n->line);
            break;
    }
}

static COMP_NOINLINE void CompEmitMatchNode(Compiler *c, Node *n) {
    Chunk *ch = &c->current->chunk;
    const char *exprtype = CompInferExprType(c, n->match.expr);
    int enumidx = -1;
    for (int i = 0; i < c->enumcount; i++) {
        if (strcmp(c->enums[i].name, exprtype) == 0) {
            enumidx = i; break;
        }
    }
    if (enumidx >= 0) {
        CompilerEnum *en = &c->enums[enumidx];
        int haswildcard = 0;
        for (int i = 0; i < n->match.count; i++) {
            Node *pat = n->match.patterns[i];
            if (pat && pat->type == NIDENT &&
                (strcmp(pat->sval, "_") == 0 || strcmp(pat->sval, "default") == 0 || strcmp(pat->sval, "else") == 0)) {
                haswildcard = 1; break;
            }
        }
        if (!haswildcard) {
            char missingbuf[512] = "";
            int missingcount = 0;
            for (int m = 0; m < en->count; m++) {
                int matched = 0;
                for (int i = 0; i < n->match.count; i++) {
                    if (MatchPatternMatchesVariant(n->match.patterns[i], en->members[m])) {
                        matched = 1; break;
                    }
                }
                if (!matched) {
                    if (missingcount > 0) {
                        CompSafeCat(missingbuf, sizeof(missingbuf), ", ");
                    }
                    CompSafeCat(missingbuf, sizeof(missingbuf), en->members[m]);
                    missingcount++;
                }
            }
            if (missingcount > 0) {
                char warnmsg[1024];
                snprintf(warnmsg, sizeof(warnmsg), "Non-exhaustive match on '%s': missing variants: %s", en->name, missingbuf);
                if (gStrictTypes) {
                    CompError(c, n->line, warnmsg);
                } else {
                    CompWarning(c, n->line, warnmsg);
                }
            }
        }
    }

    CompEmitExpr(c, n->match.expr);
    int tmpslot = CompAddLocal(c, "matchtmp", 0);
    if (tmpslot < 0) return;
    strcpy(c->current->locals[tmpslot].typename, "any");
    ChunkWrite(ch, OPSTORE, n->line);
    ChunkWriteU16(ch, (uint16_t)tmpslot, n->line);

    int *endjumps = (n->match.count > 0) ? malloc((size_t)n->match.count * sizeof(int)) : NULL;
    if (n->match.count > 0 && !endjumps) return;
    int endjumpcount = 0;

    for (int i = 0; i < n->match.count; i++) {
        c->current->scopedepth++;
        int localstart = c->current->localcount;

        int armfails[256];
        int armfailcount = 0;

        EmitPatternCheck(c, n->match.patterns[i], tmpslot, armfails, &armfailcount);

        if (n->match.guards[i]) {
            CompEmitExpr(c, n->match.guards[i]);
            if (armfailcount < 256) {
                armfails[armfailcount++] = ChunkEmitJump(ch, OPJUMPIFFALSE, n->line);
            }
        }

        Node *bnode = n->match.bodies[i];
        if (bnode->type == NEXPRSTMT) {
            CompEmitExpr(c, bnode->single.expr);
        } else {
            CompEmitNode(c, bnode);
        }

        endjumps[endjumpcount++] = ChunkEmitJump(ch, OPJUMP, n->line);

        for (int j = 0; j < armfailcount; j++) {
            ChunkPatchJump(ch, armfails[j]);
        }

        c->current->scopedepth--;
        c->current->localcount = localstart;
    }

    for (int j = 0; j < endjumpcount; j++) {
        ChunkPatchJump(ch, endjumps[j]);
    }
    free(endjumps);

    c->current->localcount--;
}

static COMP_NOINLINE void CompEmitImportNode(Compiler *c, Node *n) {
    /* Lazy imports are compiled on first use via load_lazy_module */
    if (n->decl.isconstflag) return;
    const char *path = n->single.var;
    char *resolved = PkgResolveImport(path, c->currentfilepath);
    char finalpath_buf[512];
    strncpy(finalpath_buf, resolved ? resolved : path, 511);
    finalpath_buf[511] = '\0';
    if (resolved) { free(resolved); resolved = NULL; }
    const char *finalpath = finalpath_buf;

    for (int ci = 0; ci < c->import_depth; ci++) {
        if (strcmp(c->active_imports[ci], finalpath) == 0) {
            char chain[2048] = "";
            for (int ci2 = 0; ci2 < c->import_depth; ci2++) {
                if (chain[0]) strncat(chain, " -> ", sizeof(chain)-strlen(chain)-1);
                strncat(chain, c->active_imports[ci2], sizeof(chain)-strlen(chain)-1);
            }
            strncat(chain, " -> ", sizeof(chain)-strlen(chain)-1);
            strncat(chain, finalpath, sizeof(chain)-strlen(chain)-1);
            strncat(chain, " (cycle!)", sizeof(chain)-strlen(chain)-1);
            char errbuf2[2200];
            snprintf(errbuf2, sizeof(errbuf2),
                     "CircularImportError: circular import detected:\n  %s", chain);
            CompError(c, n->line, errbuf2);
            return;
        }
    }

    for (int di = 0; di < c->compiled_file_count; di++) {
        if (strcmp(c->compiled_files[di], finalpath) == 0) {
            return;
        }
    }

    Module *existing_mod = CompilerFindModule(c, finalpath);
    if (!existing_mod) existing_mod = CompilerFindModule(c, path);
    Node *importedast = (existing_mod && existing_mod->ast) ? existing_mod->ast : NULL;
    if (!importedast) {
        char *src = CompLoadImportSource(n, finalpath);
        if (!src) {
            char errbuf3[600];
            snprintf(errbuf3, sizeof(errbuf3),
                     "Could not open imported module file: %s", finalpath);
            CompError(c, n->line, errbuf3);
            return;
        }
        int parseerr = 0;
        importedast = Parse(src, &parseerr);
        free(src);
        if (parseerr || !importedast) {
            char errbuf4[600];
            snprintf(errbuf4, sizeof(errbuf4),
                     "Failed to parse imported module: %s", finalpath);
            CompError(c, n->line, errbuf4);
            if (importedast) NodeFree(importedast);
            return;
        }
    }
    if (c->import_depth < 64) {
        CompSafeCopy(c->active_imports[c->import_depth],
                     sizeof(c->active_imports[c->import_depth]), finalpath);
        c->import_depth++;
    }
    char savedpath[512];
    CompSafeCopy(savedpath, sizeof(savedpath), c->currentfilepath);
    CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), finalpath);
    CompEmitNode(c, importedast);
    CompSafeCopy(c->currentfilepath, sizeof(c->currentfilepath), savedpath);
    if (c->import_depth > 0) c->import_depth--;
    if (c->compiled_file_count < 256) {
        CompSafeCopy(c->compiled_files[c->compiled_file_count],
                     sizeof(c->compiled_files[c->compiled_file_count]), finalpath);
        c->compiled_file_count++;
    }
    CompilerAddModule(c, path, finalpath, importedast);
    if (savedpath[0] != '\0') {
        Module *parent_mod = CompilerFindModule(c, savedpath);
        if (!parent_mod) parent_mod = CompilerAddModule(c, savedpath, savedpath, NULL);
        if (parent_mod && parent_mod->dep_count < 32) {
            int exists = 0;
            for (int di = 0; di < parent_mod->dep_count; di++) {
                if (strcmp(parent_mod->dependencies[di], path) == 0) { exists = 1; break; }
            }
            if (!exists) {
                strncpy(parent_mod->dependencies[parent_mod->dep_count++], path, 255);
            }
        }
    }
    if (c->imported_ast_count < 1024) {
        int already_tracked = 0;
        for (int ai = 0; ai < c->imported_ast_count; ai++) {
            if (c->imported_asts[ai] == importedast) { already_tracked = 1; break; }
        }
        if (!already_tracked) {
            c->imported_asts[c->imported_ast_count++] = importedast;
        }
    } else {
        NodeFree(importedast);
    }
}
