// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "compiler_internal.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

static int64_t ReadChunkI64(const uint8_t *p) {
    uint64_t u = 0;
    for (int k = 0; k < 8; k++) {
        u = (u << 8) | (uint64_t)p[k];
    }
    return (int64_t)u;
}

static void WriteChunkI64(uint8_t *p, int64_t v) {
    uint64_t u = (uint64_t)v;
    for (int k = 7; k >= 0; k--) {
        p[k] = (uint8_t)(u & 0xFF);
        u >>= 8;
    }
}

static int GetInstructionSize(uint8_t *code, int count, int ip) {
    if (ip >= count) return 0;
    uint8_t op = code[ip];
    switch (op) {
        case OPHALT:
        case OPPUSHNULL:
        case OPDUP:
        case OPPOP:
        case OPPRINTLN:
        case OPADD:
        case OPSUB:
        case OPMUL:
        case OPDIV:
        case OPMOD:
        case OPEQ:
        case OPNEQ:
        case OPLT:
        case OPGT:
        case OPLTE:
        case OPGTE:
        case OPAND:
        case OPOR:
        case OPNOT:
        case OPNEG:
        case OPRETURN:
        case OPRETURNVAL:
        case OPARRGET:
        case OPARRSET:
        case OPINC:
        case OPDEC:
        case OPTRYPOP:
        case OPTHROW:
        case OPRANGE:
        case OPPRINTREPL:
        case OPTYPEOF:
        case OPAWAIT:
        case OPSHL:
        case OPSHR:
        case OPBITAND:
        case OPBITOR:
        case OPBITXOR:
        case OPBITNOT:
        case OPAPPLY:
        case OPCLONESTRUCT:
        case OPDEREF:
        case OPCASTINT:
        case OPCASTFLOAT:
        case OPCASTBOOL:
        case OPCASTSTR:
        case OP_STATIC_RELEASE:
        case OPISERR:
        case OPUNWRAP:
        case OP_EFFECT_PUSH:
        case OP_EFFECT_POP:
        case OP_EFFECT_RESUME:
        case OPDEFERPOP:
        case OPDEFERRET:
            return 1;

        case OPPUSHBOOL:
        case OPCALLDYNAMIC:
        case OPRESTARGS:
            return 2;

        case OPPUSHSTR:
        case OPLOAD:
        case OPLOADGLOBAL:
        case OPSTORE:
        case OPSTOREGLOBAL:
        case OPINPUTSTR:
        case OPNEWARR:
        case OPNEWSTRUCT:
        case OPGETFIELD:
        case OPSETFIELD:
        case OPPUSHFN:
        case OPNEWTUPLE:
        case OPPUSHREF:
        case OPINVALIDATE:
        case OPASM:
            return 3;

        case OPCALL:
        case OPTAILCALL:
        case OPSPAWN:
        case OP_EFFECT_PERFORM:
            return 4;

        case OPJUMP:
        case OPJUMPIFFALSE:
        case OPJUMPIFNULL:
        case OPTRYPUSH:
        case OPCOALESCE:
        case OPDEFERPUSH:
        case OPERRDEFERPUSH:
            return 5;

        case OPSELECT: {
            if (ip + 3 < count) {
                uint16_t sc = (uint16_t)((code[ip+1] << 8) | code[ip+2]);
                uint8_t has_def = code[ip+3];
                return 4 + sc * 2 + (has_def ? 2 : 0);
            }
            return 1;
        }

        case OPPUSHINT:
        case OPPUSHFLOAT:
            return 9;

        default:
            return 1;
    }
}

static void AdjustJumps(Chunk *ch, int start, int deletecount) {
    int i = 0;
    while (i < ch->count) {
        uint8_t op = ch->code[i];
        int size = GetInstructionSize(ch->code, ch->count, i);
        if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL || 
            op == OPTRYPUSH || op == OPCOALESCE ||
            op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
            int32_t offset = (int32_t)(((uint32_t)ch->code[i+1] << 24) |
                                       ((uint32_t)ch->code[i+2] << 16) |
                                       ((uint32_t)ch->code[i+3] << 8) |
                                       (uint32_t)ch->code[i+4]);
            if (i < start) {
                int old_target = i + 5 + offset;
                if (old_target > start + deletecount) {
                    offset -= deletecount;
                } else if (old_target >= start) {
                    offset = start - (i + 5);
                }
            } else {
                int old_i = i + deletecount;
                int old_target = old_i + 5 + offset;
                if (old_target < start) {
                    offset += deletecount;
                } else if (old_target <= start + deletecount) {
                    offset = start - (i + 5);
                }
            }
            
            ch->code[i+1] = (uint8_t)((offset >> 24) & 0xFF);
            ch->code[i+2] = (uint8_t)((offset >> 16) & 0xFF);
            ch->code[i+3] = (uint8_t)((offset >> 8) & 0xFF);
            ch->code[i+4] = (uint8_t)(offset & 0xFF);
        } else if (op == OPSELECT && i + 3 < ch->count) {
            uint16_t sc = (uint16_t)((ch->code[i+1] << 8) | ch->code[i+2]);
            uint8_t has_def = ch->code[i+3];
            int total_slots = (int)sc + (has_def ? 1 : 0);
            for (int k = 0; k < total_slots; k++) {
                int pos = i + 4 + k * 2;
                if (pos + 1 >= ch->count) break;
                int rel = (int)(uint16_t)((ch->code[pos] << 8) | ch->code[pos+1]);
                if (i < start) {
                    int old_target = pos + 2 + rel;
                    if (old_target > start + deletecount) {
                        rel -= deletecount;
                    } else if (old_target >= start) {
                        rel = start - (pos + 2);
                    }
                } else {
                    int old_pos = pos + deletecount;
                    int old_target = old_pos + 2 + rel;
                    if (old_target < start) {
                        rel += deletecount;
                    } else if (old_target <= start + deletecount) {
                        rel = start - (pos + 2);
                    }
                }
                ch->code[pos] = (uint8_t)((rel >> 8) & 0xFF);
                ch->code[pos+1] = (uint8_t)(rel & 0xFF);
            }
        }
        i += size;
    }
}

static void CompActChunk(Chunk *ch, int start, int deletecount) {
    memmove(ch->code + start, ch->code + start + deletecount, ch->count - start - deletecount);
    if (ch->lines) {
        memmove(ch->lines + start, ch->lines + start + deletecount, (ch->count - start - deletecount) * sizeof(int));
    }
    ch->count -= deletecount;
    AdjustJumps(ch, start, deletecount);
}

static int IsJumpTarget(const Chunk *ch, int target_ip) {
    int i = 0;
    while (i < ch->count) {
        uint8_t op = ch->code[i];
        int size = GetInstructionSize(ch->code, ch->count, i);
        if (op == OPJUMP || op == OPJUMPIFFALSE || op == OPJUMPIFNULL || 
            op == OPTRYPUSH || op == OPCOALESCE ||
            op == OPDEFERPUSH || op == OPERRDEFERPUSH) {
            if (i + 4 < ch->count) {
                int32_t offset = (int32_t)(((uint32_t)ch->code[i+1] << 24) |
                                           ((uint32_t)ch->code[i+2] << 16) |
                                           ((uint32_t)ch->code[i+3] << 8) |
                                           (uint32_t)ch->code[i+4]);
                int target = i + 5 + offset;
                if (target == target_ip) return 1;
            }
        } else if (op == OPSELECT && i + 3 < ch->count) {
            uint16_t sc = (uint16_t)((ch->code[i+1] << 8) | ch->code[i+2]);
            uint8_t has_def = ch->code[i+3];
            int total_slots = (int)sc + (has_def ? 1 : 0);
            for (int k = 0; k < total_slots; k++) {
                int pos = i + 4 + k * 2;
                if (pos + 1 >= ch->count) break;
                int rel = (int)(uint16_t)((ch->code[pos] << 8) | ch->code[pos+1]);
                int target = pos + 2 + rel;
                if (target == target_ip) return 1;
            }
        }
        i += size;
    }
    return 0;
}

void CompOptBytecode(Chunk *ch) {
    if (!ch || ch->count <= 0) return;

    int changed = 1;
    int pass = 0;

    while (changed && pass < 8) {
        changed = 0;
        pass++;
        int i = 0;

        while (i < ch->count) {
            int size = GetInstructionSize(ch->code, ch->count, i);

            // 1. Dead push / pop elimination
            if (ch->code[i] == OPDUP && i + 1 < ch->count && ch->code[i+1] == OPPOP && !IsJumpTarget(ch, i + 1)) {
                CompActChunk(ch, i, 2);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPPUSHNULL && i + 1 < ch->count && ch->code[i+1] == OPPOP && !IsJumpTarget(ch, i + 1)) {
                CompActChunk(ch, i, 2);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPPUSHBOOL && i + 2 < ch->count && ch->code[i+2] == OPPOP && !IsJumpTarget(ch, i + 2)) {
                CompActChunk(ch, i, 3);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPLOAD && i + 3 < ch->count && ch->code[i+3] == OPPOP && !IsJumpTarget(ch, i + 3)) {
                CompActChunk(ch, i, 4);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPLOADGLOBAL && i + 3 < ch->count && ch->code[i+3] == OPPOP && !IsJumpTarget(ch, i + 3)) {
                CompActChunk(ch, i, 4);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPPUSHSTR && i + 3 < ch->count && ch->code[i+3] == OPPOP && !IsJumpTarget(ch, i + 3)) {
                CompActChunk(ch, i, 4);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPPUSHINT && i + 9 < ch->count && ch->code[i+9] == OPPOP && !IsJumpTarget(ch, i + 9)) {
                CompActChunk(ch, i, 10);
                changed = 1;
                continue;
            }
            if (ch->code[i] == OPPUSHFLOAT && i + 9 < ch->count && ch->code[i+9] == OPPOP && !IsJumpTarget(ch, i + 9)) {
                CompActChunk(ch, i, 10);
                changed = 1;
                continue;
            }

            // 2. Comparison inversion with OPNOT
            if (i + 1 < ch->count && ch->code[i+1] == OPNOT && !IsJumpTarget(ch, i + 1)) {
                uint8_t op = ch->code[i];
                uint8_t inverted = 0;
                /* Only invert == / !=; ordering ops are not NaN-preserving complements */
                if (op == OPEQ) inverted = OPNEQ;
                else if (op == OPNEQ) inverted = OPEQ;

                if (inverted != 0) {
                    ch->code[i] = inverted;
                    CompActChunk(ch, i + 1, 1);
                    changed = 1;
                    continue;
                }
            }

            // 3. Double negation before OPJUMPIFFALSE
            if (ch->code[i] == OPNOT && i + 1 < ch->count && ch->code[i+1] == OPNOT && !IsJumpTarget(ch, i + 1)) {
                if (i + 2 < ch->count && ch->code[i+2] == OPJUMPIFFALSE && !IsJumpTarget(ch, i + 2)) {
                    CompActChunk(ch, i, 2);
                    changed = 1;
                    continue;
                }
            }

            // 4. Boolean constant inversion
            if (ch->code[i] == OPPUSHBOOL && i + 2 < ch->count && ch->code[i+2] == OPNOT && !IsJumpTarget(ch, i + 2)) {
                ch->code[i+1] = ch->code[i+1] ? 0 : 1;
                CompActChunk(ch, i + 2, 1);
                changed = 1;
                continue;
            }

            // 5. Unary operations on integer constants
            if (ch->code[i] == OPPUSHINT && i + 9 < ch->count && !IsJumpTarget(ch, i + 9)) {
                uint8_t next_op = ch->code[i+9];
                if (next_op == OPBITNOT) {
                    int64_t val = ~ReadChunkI64(&ch->code[i + 1]);
                    WriteChunkI64(&ch->code[i + 1], val);
                    CompActChunk(ch, i + 9, 1);
                    changed = 1;
                    continue;
                } else if (next_op == OPNEG) {
                    int64_t val = ReadChunkI64(&ch->code[i + 1]);
                    if (val != INT64_MIN) {
                        WriteChunkI64(&ch->code[i + 1], -val);
                        CompActChunk(ch, i + 9, 1);
                        changed = 1;
                        continue;
                    }
                }
            }

            // 6. Two-integer constant folding (arithmetic, bitwise, comparison)
            if (ch->code[i] == OPPUSHINT && i + 18 < ch->count && ch->code[i+9] == OPPUSHINT &&
                !IsJumpTarget(ch, i + 9) && !IsJumpTarget(ch, i + 18)) {
                uint8_t op = ch->code[i+18];
                int64_t v1 = ReadChunkI64(&ch->code[i + 1]);
                int64_t v2 = ReadChunkI64(&ch->code[i + 10]);
                int64_t res = 0;
                int ok = 0;
                if (op == OPADD) ok = !ChkAddOvf(v1, v2, &res);
                else if (op == OPSUB) ok = !ChkSubOvf(v1, v2, &res);
                else if (op == OPMUL) ok = !ChkMulOvf(v1, v2, &res);
                else if (op == OPDIV) { if (v2 != 0 && !(v1 == INT64_MIN && v2 == -1)) { res = v1 / v2; ok = 1; } }
                else if (op == OPMOD) { if (v2 != 0 && !(v1 == INT64_MIN && v2 == -1)) { res = v1 % v2; ok = 1; } }
                else if (op == OPBITAND) { res = v1 & v2; ok = 1; }
                else if (op == OPBITOR)  { res = v1 | v2; ok = 1; }
                else if (op == OPBITXOR) { res = v1 ^ v2; ok = 1; }
                else if (op == OPSHL) { if (v2 >= 0 && v2 < 64) { res = (int64_t)((uint64_t)v1 << v2); ok = 1; } }
                else if (op == OPSHR) { if (v2 >= 0 && v2 < 64) { res = v1 >> v2; ok = 1; } }

                if (ok) {
                    WriteChunkI64(&ch->code[i + 1], res);
                    CompActChunk(ch, i + 9, 10);
                    changed = 1;
                    continue;
                }

                if (op == OPEQ || op == OPNEQ || op == OPLT || op == OPGT || op == OPLTE || op == OPGTE) {
                    int res_bool = 0;
                    if (op == OPEQ) res_bool = (v1 == v2);
                    else if (op == OPNEQ) res_bool = (v1 != v2);
                    else if (op == OPLT) res_bool = (v1 < v2);
                    else if (op == OPGT) res_bool = (v1 > v2);
                    else if (op == OPLTE) res_bool = (v1 <= v2);
                    else if (op == OPGTE) res_bool = (v1 >= v2);

                    ch->code[i] = OPPUSHBOOL;
                    ch->code[i+1] = res_bool ? 1 : 0;
                    CompActChunk(ch, i + 2, 17);
                    changed = 1;
                    continue;
                }
            }

            /* Note: identity / inc-dec rewrites require static int knowledge and are
               intentionally skipped here so string concat ("x" + 0) & operator overloads remain intact. */

            // 8. Jump to next instruction & jump threading
            if (ch->code[i] == OPJUMP && i + 4 < ch->count) {
                int32_t offset = (int32_t)(((uint32_t)ch->code[i+1] << 24) |
                                           ((uint32_t)ch->code[i+2] << 16) |
                                           ((uint32_t)ch->code[i+3] << 8) |
                                           (uint32_t)ch->code[i+4]);
                if (offset == 0) {
                    CompActChunk(ch, i, 5);
                    changed = 1;
                    continue;
                }
                int target = i + 5 + offset;
                if (target >= 0 && target + 4 < ch->count && ch->code[target] == OPJUMP) {
                    int32_t target_offset = (int32_t)(((uint32_t)ch->code[target+1] << 24) |
                                                      ((uint32_t)ch->code[target+2] << 16) |
                                                      ((uint32_t)ch->code[target+3] << 8) |
                                                      (uint32_t)ch->code[target+4]);
                    int final_target = target + 5 + target_offset;
                    if (final_target != target && final_target != i) {
                        int32_t new_offset = final_target - (i + 5);
                        ch->code[i+1] = (uint8_t)((new_offset >> 24) & 0xFF);
                        ch->code[i+2] = (uint8_t)((new_offset >> 16) & 0xFF);
                        ch->code[i+3] = (uint8_t)((new_offset >> 8) & 0xFF);
                        ch->code[i+4] = (uint8_t)(new_offset & 0xFF);
                        changed = 1;
                    }
                }
            }

            if (ch->code[i] == OPJUMPIFFALSE && i + 4 < ch->count) {
                int32_t offset = (int32_t)(((uint32_t)ch->code[i+1] << 24) |
                                           ((uint32_t)ch->code[i+2] << 16) |
                                           ((uint32_t)ch->code[i+3] << 8) |
                                           (uint32_t)ch->code[i+4]);
                int target = i + 5 + offset;
                if (target >= 0 && target + 4 < ch->count && ch->code[target] == OPJUMP) {
                    int32_t target_offset = (int32_t)(((uint32_t)ch->code[target+1] << 24) |
                                                      ((uint32_t)ch->code[target+2] << 16) |
                                                      ((uint32_t)ch->code[target+3] << 8) |
                                                      (uint32_t)ch->code[target+4]);
                    int final_target = target + 5 + target_offset;
                    if (final_target != target && final_target != i) {
                        int32_t new_offset = final_target - (i + 5);
                        ch->code[i+1] = (uint8_t)((new_offset >> 24) & 0xFF);
                        ch->code[i+2] = (uint8_t)((new_offset >> 16) & 0xFF);
                        ch->code[i+3] = (uint8_t)((new_offset >> 8) & 0xFF);
                        ch->code[i+4] = (uint8_t)(new_offset & 0xFF);
                        changed = 1;
                    }
                }
            }

            // 9. Store-load forwarding
            if (ch->code[i] == OPSTORE && i + 5 < ch->count && ch->code[i+3] == OPLOAD &&
                ch->code[i+1] == ch->code[i+4] && ch->code[i+2] == ch->code[i+5] &&
                !IsJumpTarget(ch, i) && !IsJumpTarget(ch, i + 3)) {
                uint8_t shi = ch->code[i+1];
                uint8_t slo = ch->code[i+2];
                ch->code[i] = OPDUP;
                ch->code[i+1] = OPSTORE;
                ch->code[i+2] = shi;
                ch->code[i+3] = slo;
                CompActChunk(ch, i + 4, 2);
                changed = 1;
                continue;
            }

            if (ch->code[i] == OPSTOREGLOBAL && i + 5 < ch->count && ch->code[i+3] == OPLOADGLOBAL &&
                ch->code[i+1] == ch->code[i+4] && ch->code[i+2] == ch->code[i+5] &&
                !IsJumpTarget(ch, i) && !IsJumpTarget(ch, i + 3)) {
                uint8_t ghi = ch->code[i+1];
                uint8_t glo = ch->code[i+2];
                ch->code[i] = OPDUP;
                ch->code[i+1] = OPSTOREGLOBAL;
                ch->code[i+2] = ghi;
                ch->code[i+3] = glo;
                CompActChunk(ch, i + 4, 2);
                changed = 1;
                continue;
            }

            // 10. Redundant statement store dup-pop elimination: OPDUP + OPSTORE/OPSTOREGLOBAL + OPPOP -> OPSTORE/OPSTOREGLOBAL
            if (ch->code[i] == OPDUP && i + 4 < ch->count && !IsJumpTarget(ch, i) &&
                !IsJumpTarget(ch, i + 1) && !IsJumpTarget(ch, i + 4)) {
                if ((ch->code[i+1] == OPSTORE || ch->code[i+1] == OPSTOREGLOBAL) && ch->code[i+4] == OPPOP) {
                    CompActChunk(ch, i + 4, 1);
                    CompActChunk(ch, i, 1);
                    changed = 1;
                    continue;
                }
            }

            i += size;
        }
    }
}

typedef struct {
    Compiler *c;
    int start;
    int end;
} ParallelBytecodeTask;

#ifdef _WIN32
static DWORD WINAPI ParallelBytecodeWorker(LPVOID param) {
    ParallelBytecodeTask *task = (ParallelBytecodeTask *)param;
    for (int i = task->start; i < task->end; i++) {
        if (task->c && task->c->fns[i]) {
            CompOptBytecode(&task->c->fns[i]->chunk);
        }
    }
    return 0;
}
#else
static void *ParallelBytecodeWorkerPOSIX(void *param) {
    ParallelBytecodeTask *task = (ParallelBytecodeTask *)param;
    for (int i = task->start; i < task->end; i++) {
        if (task->c && task->c->fns[i]) {
            CompOptBytecode(&task->c->fns[i]->chunk);
        }
    }
    return NULL;
}
#endif

void CompilerParallelOptimizeBytecode(Compiler *c) {
    if (!c || c->fncount <= 0) return;
    int first_fn = 0;
    if (c->prelude_fncount > 0) {
        if (c->fns[0] && c->prelude_fn0_end >= 0 &&
            c->fns[0]->chunk.count > c->prelude_fn0_end) {
            Chunk *ch = &c->fns[0]->chunk;
            int off = c->prelude_fn0_end;
            int ulen = ch->count - off;
            Chunk u;
            memset(&u, 0, sizeof(u));
            u.code = (uint8_t *)malloc((size_t)ulen);
            if (u.code) {
                memcpy(u.code, ch->code + off, (size_t)ulen);
                if (ch->lines) {
                    u.lines = (int *)malloc((size_t)ulen * sizeof(int));
                    if (u.lines)
                        memcpy(u.lines, ch->lines + off, (size_t)ulen * sizeof(int));
                }
                u.count = ulen;
                u.cap = ulen;
                CompOptBytecode(&u);
                if (u.count <= ulen) {
                    memcpy(ch->code + off, u.code, (size_t)u.count);
                    if (ch->lines && u.lines)
                        memcpy(ch->lines + off, u.lines, (size_t)u.count * sizeof(int));
                    ch->count = off + u.count;
                }
                free(u.code);
                free(u.lines);
            }
        }
        first_fn = c->prelude_fncount;
    }
    int num_fns = c->fncount - first_fn;
    if (num_fns <= 0) return;
    int pcomp = c->parallel_compilation > 0 ? c->parallel_compilation : gParallelCompilation;
    if (num_fns < 4 || pcomp <= 1) {
        for (int i = first_fn; i < c->fncount; i++) {
            if (c->fns[i]) CompOptBytecode(&c->fns[i]->chunk);
        }
        return;
    }

    int nthreads = pcomp > 0 ? pcomp : 4;
    if (nthreads > 16) nthreads = 16;
    if (nthreads > num_fns) nthreads = num_fns;

#ifdef _WIN32
    ParallelBytecodeTask tasks[16];
    HANDLE threads[16];
    int chunk_size = (num_fns + nthreads - 1) / nthreads;
    int spawned = 0;

    for (int t = 0; t < nthreads; t++) {
        int start = first_fn + t * chunk_size;
        int end = start + chunk_size;
        if (end > c->fncount) end = c->fncount;
        if (start >= end) break;

        tasks[t].c = c;
        tasks[t].start = start;
        tasks[t].end = end;
        threads[t] = CreateThread(NULL, 0, ParallelBytecodeWorker, &tasks[t], 0, NULL);
        if (threads[t]) spawned++;
    }
    if (spawned > 0) {
        WaitForMultipleObjects(spawned, threads, TRUE, INFINITE);
        for (int t = 0; t < spawned; t++) {
            CloseHandle(threads[t]);
        }
    }
#else
    ParallelBytecodeTask tasks[16];
    pthread_t threads[16];
    int chunk_size = (num_fns + nthreads - 1) / nthreads;
    int spawned = 0;

    for (int t = 0; t < nthreads; t++) {
        int start = first_fn + t * chunk_size;
        int end = start + chunk_size;
        if (end > c->fncount) end = c->fncount;
        if (start >= end) break;

        tasks[t].c = c;
        tasks[t].start = start;
        tasks[t].end = end;
        if (pthread_create(&threads[t], NULL, ParallelBytecodeWorkerPOSIX, &tasks[t]) == 0) {
            spawned++;
        }
    }
    for (int t = 0; t < spawned; t++) {
        pthread_join(threads[t], NULL);
    }
#endif
}

