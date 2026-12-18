// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include "vm.h"
#include "jitx64.h"
#include "opcode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define popenpipe _popen
#define pclosepipe _pclose
#else
#include <dlfcn.h>
#define popenpipe popen
#define pclosepipe pclose
#endif

static int GetQBEOpLen(uint8_t op) {
    switch (op) {
        case OPHALT: return 1;
        case OPPUSHINT: return 9;
        case OPPUSHFLOAT: return 9;
        case OPPUSHSTR: return 3;
        case OPPUSHBOOL: return 2;
        case OPPUSHNULL: return 1;
        case OPLOAD: return 3;
        case OPLOADGLOBAL: return 3;
        case OPSTORE: return 3;
        case OPSTOREGLOBAL: return 3;
        case OPDUP: return 1;
        case OPPOP: return 1;
        case OPPRINTLN: return 1;
        case OPINPUTSTR: return 3;
        case OPADD: return 1;
        case OPSUB: return 1;
        case OPMUL: return 1;
        case OPDIV: return 1;
        case OPMOD: return 1;
        case OPEQ: return 1;
        case OPNEQ: return 1;
        case OPLT: return 1;
        case OPGT: return 1;
        case OPLTE: return 1;
        case OPGTE: return 1;
        case OPAND: return 1;
        case OPOR: return 1;
        case OPNOT: return 1;
        case OPNEG: return 1;
        case OPJUMP: return 5;
        case OPJUMPIFFALSE: return 5;
        case OPCALL: return 4;
        case OPRETURN: return 1;
        case OPRETURNVAL: return 1;
        case OPNEWARR: return 3;
        case OPARRGET: return 1;
        case OPARRSET: return 1;
        case OPNEWSTRUCT: return 3;
        case OPGETFIELD: return 3;
        case OPSETFIELD: return 3;
        case OPINC: return 1;
        case OPDEC: return 1;
        case OPPUSHFN: return 3;
        case OPCALLDYNAMIC: return 2;
        case OPTRYPUSH: case OPDEFERPUSH: case OPERRDEFERPUSH: return 5;
        case OPTRYPOP: case OPDEFERPOP: case OPDEFERRET: return 1;
        case OPTHROW: return 1;
        case OPCOALESCE: return 5;
        case OPRANGE: return 1;
        case OPJUMPIFNULL: return 5;
        case OPTAILCALL: return 4;
        case OPPRINTREPL: return 1;
        case OPSPAWN: return 4;
        case OPAWAIT: return 1;
        case OPSHL: return 1;
        case OPSHR: return 1;
        case OPBITAND: return 1;
        case OPBITOR: return 1;
        case OPBITXOR: return 1;
        case OPBITNOT: return 1;
        case OPAPPLY: return 1;
        case OPRESTARGS: return 2;
        case OPTYPEOF: case OPCLONESTRUCT: case OPDEREF:
        case OPCASTINT: case OPCASTFLOAT: case OPCASTBOOL: case OPCASTSTR:
        case OP_STATIC_RELEASE: case OPISERR: case OPUNWRAP:
        case OP_EFFECT_PUSH: case OP_EFFECT_POP: case OP_EFFECT_RESUME: return 1;
        case OPPUSHREF: case OPINVALIDATE: case OPASM: case OPNEWTUPLE: return 3;
        case OP_EFFECT_PERFORM: return 4;
        default: return 1;
    }
}

extern void *GetJITCompiledFn(VM *vm, FnProto *fn, int targetoffset);
extern void *CompileX64Trace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth);
extern void *CompileArm64Trace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth);

static int g_qbe_checked = 0;
static int g_qbe_avail = 0;

static int HasQBEToolchain(void) {
    if (!g_qbe_checked) {
        g_qbe_checked = 1;
#ifdef _WIN32
        g_qbe_avail = (system("where qbe >nul 2>nul && where clang >nul 2>nul") == 0) ? 1 : 0;
#else
        g_qbe_avail = (system("command -v qbe >/dev/null 2>&1 && command -v clang >/dev/null 2>&1") == 0) ? 1 : 0;
#endif
    }
    return g_qbe_avail;
}

static void *FallbackNativeTraceQBE(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return CompileArm64Trace(vm, fn, startoffset, trace, stepcount, startdepth);
#else
    return CompileX64Trace(vm, fn, startoffset, trace, stepcount, startdepth);
#endif
}

static int IsQBESupportedOp(uint8_t op) {
    switch (op) {
        case OPPUSHINT: case OPPUSHFLOAT: case OPPUSHBOOL: case OPPUSHNULL:
        case OPLOAD: case OPSTORE:
        case OPADD: case OPSUB: case OPMUL: case OPDIV:
        case OPLT: case OPGT: case OPEQ:
        case OPDUP: case OPPOP: case OPINC: case OPDEC:
        case OPJUMP: case OPJUMPIFFALSE: case OPRETURNVAL: case OPRETURN:
            return 1;
        default:
            return 0;
    }
}

static void EmitQBERetainIfHeap(FILE *f, const char *val_var, const char *dst_addr, int step_idx) {
    fprintf(f, "  %%isheap%d =w cugel %s, %lld\n", step_idx, val_var, (long long)VAL_PRIMITIVE_LIMIT);
    fprintf(f, "  jnz %%isheap%d, @hret%d, @hskip%d\n", step_idx, step_idx, step_idx);
    fprintf(f, "@hret%d\n", step_idx);
    fprintf(f, "  %%cpyfn%d =l copy %lld\n", step_idx, (long long)(intptr_t)JITHelperCopyVal);
    fprintf(f, "  %%copied%d =l call %%cpyfn%d(l %s)\n", step_idx, step_idx, val_var);
    fprintf(f, "  storel %%copied%d, %s\n", step_idx, dst_addr);
    fprintf(f, "  jmp @hdone%d\n", step_idx);
    fprintf(f, "@hskip%d\n", step_idx);
    fprintf(f, "  storel %s, %s\n", val_var, dst_addr);
    fprintf(f, "@hdone%d\n", step_idx);
}

static void EmitQBEReleaseIfHeap(FILE *f, const char *val_var, const char *tag_pfx, int step_idx) {
    fprintf(f, "  %%isrel%s%d =w cugel %s, %lld\n", tag_pfx, step_idx, val_var, (long long)VAL_PRIMITIVE_LIMIT);
    fprintf(f, "  jnz %%isrel%s%d, @rdo%s%d, @rdone%s%d\n", tag_pfx, step_idx, tag_pfx, step_idx, tag_pfx, step_idx);
    fprintf(f, "@rdo%s%d\n", tag_pfx, step_idx);
    fprintf(f, "  %%freefn%s%d =l copy %lld\n", tag_pfx, step_idx, (long long)(intptr_t)JITHelperFreeVal);
    fprintf(f, "  call %%freefn%s%d(l %s)\n", tag_pfx, step_idx, val_var);
    fprintf(f, "@rdone%s%d\n", tag_pfx, step_idx);
}

void *CompileQBETrace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
    if (!trace || stepcount <= 0) return NULL;
    for (int i = 0; i < stepcount; i++) {
        if (!IsQBESupportedOp(trace[i].op)) {
            return NULL;
        }
    }
    if (!HasQBEToolchain()) {
        return FallbackNativeTraceQBE(vm, fn, startoffset, trace, stepcount, startdepth);
    }
    char dllfile[512];
    char compilecmd[1024];
#ifdef _WIN32
    char tempdir[MAX_PATH];
    DWORD tlen = GetTempPathA(sizeof(tempdir), tempdir);
    if (tlen == 0 || tlen >= sizeof(tempdir)) {
        strcpy(tempdir, ".");
    } else {
        if (tempdir[tlen - 1] == '\\' || tempdir[tlen - 1] == '/')
            tempdir[tlen - 1] = '\0';
    }
    snprintf(dllfile, sizeof(dllfile), "%s\\aks_jittrace_%lu_%d_%d.dll", tempdir, (unsigned long)GetCurrentProcessId(), fn->id, startoffset);
    if (vm && vm->jitcacheenabled && GetFileAttributesA(dllfile) != INVALID_FILE_ATTRIBUTES) {
        HMODULE h = LoadLibraryA(dllfile);
        if (h) return (void *)GetProcAddress(h, "jitfn");
    }
    snprintf(compilecmd, sizeof(compilecmd), "qbe | clang -x assembler -shared -o \"%s\" - 2>nul", dllfile);
#else
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(dllfile, sizeof(dllfile), "%s/aks_jittrace_%d_%d_%d.so", tmp, (int)getpid(), fn->id, startoffset);
    if (vm && vm->jitcacheenabled) {
        void *h = dlopen(dllfile, RTLD_NOW | RTLD_LOCAL);
        if (h) return dlsym(h, "jitfn");
    }
    snprintf(compilecmd, sizeof(compilecmd), "qbe | clang -x assembler -shared -fPIC -o \"%s\" - 2>/dev/null", dllfile);
#endif

    FILE *f = popenpipe(compilecmd, "w");
    if (!f) return NULL;

    fprintf(f, "export function w $jitfn(l %%stack, l %%stacktop, l %%locals, l %%vm) {\n");
    fprintf(f, "@start\n");
    fprintf(f, "  %%diff =l sub %%locals, %%stack\n");
    fprintf(f, "  %%slotsbase =l sar %%diff, 3\n");

    int vtop = startdepth;

    for (int i = 0; i < stepcount; i++) {
        TraceStep *step = &trace[i];
        fprintf(f, "  # Step %d: Opcode %d\n", i, step->op);
        switch (step->op) {
            case OPPUSHINT:
                fprintf(f, "  %%offpush%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrpush%d =l add %%locals, %%offpush%d\n", i, i);
                fprintf(f, "  storel %lld, %%addrpush%d\n", (long long)ValInt(step->pushival), i);
                vtop++;
                break;
            case OPPUSHFLOAT:
                fprintf(f, "  %%offpush%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrpush%d =l add %%locals, %%offpush%d\n", i, i);
                fprintf(f, "  storel %lld, %%addrpush%d\n", (long long)ValFloat(step->pushfval), i);
                vtop++;
                break;
            case OPPUSHBOOL:
                fprintf(f, "  %%offpush%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrpush%d =l add %%locals, %%offpush%d\n", i, i);
                fprintf(f, "  storel %lld, %%addrpush%d\n", (long long)ValBool((int)step->pushival), i);
                vtop++;
                break;
            case OPPUSHNULL:
                fprintf(f, "  %%offpush%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrpush%d =l add %%locals, %%offpush%d\n", i, i);
                fprintf(f, "  storel %lld, %%addrpush%d\n", (long long)ValNull(), i);
                vtop++;
                break;
            case OPLOAD: {
                char vname[32], daddr[32];
                snprintf(vname, sizeof(vname), "%%valloc%d", i);
                snprintf(daddr, sizeof(daddr), "%%addrst%d", i);
                fprintf(f, "  %%offloc%d =l copy %d\n", i, step->slot * 8);
                fprintf(f, "  %%addrloc%d =l add %%locals, %%offloc%d\n", i, i);
                fprintf(f, "  %%valloc%d =l loadl %%addrloc%d\n", i, i);
                fprintf(f, "  %%offst%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrst%d =l add %%locals, %%offst%d\n", i, i);
                EmitQBERetainIfHeap(f, vname, daddr, i);
                vtop++;
                break;
            }
            case OPSTORE: {
                char oname[32];
                snprintf(oname, sizeof(oname), "%%oldloc%d", i);
                vtop--;
                fprintf(f, "  %%offst%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrst%d =l add %%locals, %%offst%d\n", i, i);
                fprintf(f, "  %%valst%d =l loadl %%addrst%d\n", i, i);
                fprintf(f, "  %%offloc%d =l copy %d\n", i, step->slot * 8);
                fprintf(f, "  %%addrloc%d =l add %%locals, %%offloc%d\n", i, i);
                fprintf(f, "  %%oldloc%d =l loadl %%addrloc%d\n", i, i);
                EmitQBEReleaseIfHeap(f, oname, "st", i);
                fprintf(f, "  storel %%valst%d, %%addrloc%d\n", i, i);
                break;
            }
            case OPADD:
            case OPSUB:
            case OPMUL:
            case OPDIV: {
                vtop--;
                int pre_vtop = vtop + 1;
                fprintf(f, "  %%offa%d =l copy %d\n", i, (vtop - 1) * 8);
                fprintf(f, "  %%addra%d =l add %%locals, %%offa%d\n", i, i);
                fprintf(f, "  %%vala%d =l loadl %%addra%d\n", i, i);

                fprintf(f, "  %%offb%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrb%d =l add %%locals, %%offb%d\n", i, i);
                fprintf(f, "  %%valb%d =l loadl %%addrb%d\n", i, i);

                fprintf(f, "  %%tash%d =l shr %%vala%d, 48\n", i, i);
                fprintf(f, "  %%tbsh%d =l shr %%valb%d, 48\n", i, i);
                fprintf(f, "  %%isinta%d =w ceql %%tash%d, 65521\n", i, i);
                fprintf(f, "  %%isintb%d =w ceql %%tbsh%d, 65521\n", i, i);
                fprintf(f, "  %%bothint%d =w and %%isinta%d, %%isintb%d\n", i, i, i);
                fprintf(f, "  jnz %%bothint%d, @chk%d, @bail%d\n", i, i, i);

                fprintf(f, "@chk%d\n", i);
                fprintf(f, "  %%ashl%d =l shl %%vala%d, 16\n", i, i);
                fprintf(f, "  %%araw%d =l sar %%ashl%d, 16\n", i, i);
                fprintf(f, "  %%bshl%d =l shl %%valb%d, 16\n", i, i);
                fprintf(f, "  %%braw%d =l sar %%bshl%d, 16\n", i, i);

                if (step->op == OPDIV) {
                    fprintf(f, "  %%bnz%d =w cnel %%braw%d, 0\n", i, i);
                    fprintf(f, "  %%amin%d =w ceql %%araw%d, -140737488355328\n", i, i);
                    fprintf(f, "  %%bm1%d =w ceql %%braw%d, -1\n", i, i);
                    fprintf(f, "  %%isovf%d =w and %%amin%d, %%bm1%d\n", i, i, i);
                    fprintf(f, "  %%noovf%d =w xor %%isovf%d, 1\n", i, i);
                    fprintf(f, "  %%divok%d =w and %%bnz%d, %%noovf%d\n", i, i, i);
                    fprintf(f, "  jnz %%divok%d, @doop%d, @bail%d\n", i, i, i);
                } else {
                    fprintf(f, "  jmp @doop%d\n", i);
                }

                fprintf(f, "@bail%d\n", i);
                fprintf(f, "  %%bailvtop%d =l add %%slotsbase, %d\n", i, pre_vtop);
                fprintf(f, "  storew %%bailvtop%d, %%stacktop\n", i);
                fprintf(f, "  ret %d\n", step->ipoffset);

                fprintf(f, "@doop%d\n", i);
                if (step->op == OPADD) {
                    fprintf(f, "  %%resraw%d =l add %%araw%d, %%braw%d\n", i, i, i);
                } else if (step->op == OPSUB) {
                    fprintf(f, "  %%resraw%d =l sub %%araw%d, %%braw%d\n", i, i, i);
                } else if (step->op == OPMUL) {
                    fprintf(f, "  %%resraw%d =l mul %%araw%d, %%braw%d\n", i, i, i);
                } else {
                    fprintf(f, "  %%resraw%d =l div %%araw%d, %%braw%d\n", i, i, i);
                }

                fprintf(f, "  %%resmasked%d =l and %%resraw%d, 281474976710655\n", i, i);
                fprintf(f, "  %%resboxed%d =l or %%resmasked%d, -4222124650659840\n", i, i);
                fprintf(f, "  storel %%resboxed%d, %%addra%d\n", i, i);
                break;
            }
            case OPLT:
            case OPGT:
            case OPEQ: {
                vtop--;
                int pre_vtop = vtop + 1;
                fprintf(f, "  %%offa%d =l copy %d\n", i, (vtop - 1) * 8);
                fprintf(f, "  %%addra%d =l add %%locals, %%offa%d\n", i, i);
                fprintf(f, "  %%vala%d =l loadl %%addra%d\n", i, i);

                fprintf(f, "  %%offb%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrb%d =l add %%locals, %%offb%d\n", i, i);
                fprintf(f, "  %%valb%d =l loadl %%addrb%d\n", i, i);

                fprintf(f, "  %%tash%d =l shr %%vala%d, 48\n", i, i);
                fprintf(f, "  %%tbsh%d =l shr %%valb%d, 48\n", i, i);
                fprintf(f, "  %%isinta%d =w ceql %%tash%d, 65521\n", i, i);
                fprintf(f, "  %%isintb%d =w ceql %%tbsh%d, 65521\n", i, i);
                fprintf(f, "  %%bothint%d =w and %%isinta%d, %%isintb%d\n", i, i, i);
                fprintf(f, "  jnz %%bothint%d, @doop%d, @bail%d\n", i, i, i);

                fprintf(f, "@bail%d\n", i);
                fprintf(f, "  %%bailvtop%d =l add %%slotsbase, %d\n", i, pre_vtop);
                fprintf(f, "  storew %%bailvtop%d, %%stacktop\n", i);
                fprintf(f, "  ret %d\n", step->ipoffset);

                fprintf(f, "@doop%d\n", i);
                fprintf(f, "  %%ashl%d =l shl %%vala%d, 16\n", i, i);
                fprintf(f, "  %%araw%d =l sar %%ashl%d, 16\n", i, i);
                fprintf(f, "  %%bshl%d =l shl %%valb%d, 16\n", i, i);
                fprintf(f, "  %%braw%d =l sar %%bshl%d, 16\n", i, i);

                if (step->op == OPLT) {
                    fprintf(f, "  %%cmp%d =w csltl %%araw%d, %%braw%d\n", i, i, i);
                } else if (step->op == OPGT) {
                    fprintf(f, "  %%cmp%d =w csgtl %%araw%d, %%braw%d\n", i, i, i);
                } else {
                    fprintf(f, "  %%cmp%d =w ceql %%araw%d, %%braw%d\n", i, i, i);
                }

                fprintf(f, "  %%cmpl%d =l extub %%cmp%d\n", i, i);
                fprintf(f, "  %%resboxed%d =l or %%cmpl%d, -3940649673949184\n", i, i);
                fprintf(f, "  storel %%resboxed%d, %%addra%d\n", i, i);
                break;
            }
            case OPDUP: {
                char vname[32], daddr[32];
                snprintf(vname, sizeof(vname), "%%vald%d", i);
                snprintf(daddr, sizeof(daddr), "%%addrst%d", i);
                fprintf(f, "  %%offd%d =l copy %d\n", i, (vtop - 1) * 8);
                fprintf(f, "  %%addrd%d =l add %%locals, %%offd%d\n", i, i);
                fprintf(f, "  %%vald%d =l loadl %%addrd%d\n", i, i);
                fprintf(f, "  %%offst%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrst%d =l add %%locals, %%offst%d\n", i, i);
                EmitQBERetainIfHeap(f, vname, daddr, i);
                vtop++;
                break;
            }
            case OPPOP: {
                char pname[32];
                snprintf(pname, sizeof(pname), "%%valpop%d", i);
                vtop--;
                fprintf(f, "  %%offpop%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrpop%d =l add %%locals, %%offpop%d\n", i, i);
                fprintf(f, "  %%valpop%d =l loadl %%addrpop%d\n", i, i);
                EmitQBEReleaseIfHeap(f, pname, "pop", i);
                break;
            }
            case OPINC:
            case OPDEC: {
                fprintf(f, "  %%offi%d =l copy %d\n", i, (vtop - 1) * 8);
                fprintf(f, "  %%addri%d =l add %%locals, %%offi%d\n", i, i);
                fprintf(f, "  %%vali%d =l loadl %%addri%d\n", i, i);
                fprintf(f, "  %%tish%d =l shr %%vali%d, 48\n", i, i);
                fprintf(f, "  %%isinti%d =w ceql %%tish%d, 65521\n", i, i);
                fprintf(f, "  jnz %%isinti%d, @doinc%d, @bail%d\n", i, i, i);

                fprintf(f, "@bail%d\n", i);
                fprintf(f, "  %%bailvtop%d =l add %%slotsbase, %d\n", i, vtop);
                fprintf(f, "  storew %%bailvtop%d, %%stacktop\n", i);
                fprintf(f, "  ret %d\n", step->ipoffset);

                fprintf(f, "@doinc%d\n", i);
                fprintf(f, "  %%ishl%d =l shl %%vali%d, 16\n", i, i);
                fprintf(f, "  %%iraw%d =l sar %%ishl%d, 16\n", i, i);
                fprintf(f, "  %%resraw%d =l %s %%iraw%d, 1\n", i, (step->op == OPINC) ? "add" : "sub", i);
                fprintf(f, "  %%resmasked%d =l and %%resraw%d, 281474976710655\n", i, i);
                fprintf(f, "  %%resboxed%d =l or %%resmasked%d, -4222124650659840\n", i, i);
                fprintf(f, "  storel %%resboxed%d, %%addri%d\n", i, i);
                break;
            }
            case OPJUMP: {
                int targetoffset = step->ipoffset + 5 + step->jumpoffset;
                void *targetfn = GetJITCompiledFn(vm, fn, targetoffset);
                fprintf(f, "  %%absvtop%d =l add %%slotsbase, %d\n", i, vtop);
                fprintf(f, "  storew %%absvtop%d, %%stacktop\n", i);
                if (targetfn) {
                    fprintf(f, "  %%fnptr%d =l copy %lld\n", i, (long long)targetfn);
                    fprintf(f, "  %%res%d =w call %%fnptr%d(l %%stack, l %%stacktop, l %%locals, l %%vm)\n", i, i);
                    fprintf(f, "  ret %%res%d\n", i);
                } else {
                    fprintf(f, "  ret %d\n", targetoffset);
                }
                break;
            }
            case OPJUMPIFFALSE: {
                vtop--;
                fprintf(f, "  %%offcond%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrcond%d =l add %%locals, %%offcond%d\n", i, i);
                fprintf(f, "  %%valcond%d =l loadl %%addrcond%d\n", i, i);
                
                fprintf(f, "  %%shifted%d =l shr %%valcond%d, 48\n", i, i);
                fprintf(f, "  %%tag%d =w and %%shifted%d, 65535\n", i, i);
                
                fprintf(f, "  %%isbool%d =w ceqw %%tag%d, 65522\n", i, i);
                fprintf(f, "  %%payload%d =l and %%valcond%d, 1\n", i, i);
                fprintf(f, "  %%isfalsebool%d =w ceql %%payload%d, 0\n", i, i);
                fprintf(f, "  %%condboolf%d =w and %%isbool%d, %%isfalsebool%d\n", i, i, i);
                
                fprintf(f, "  %%isint%d =w ceqw %%tag%d, 65521\n", i, i);
                fprintf(f, "  %%payloadint%d =l and %%valcond%d, 281474976710655\n", i, i);
                fprintf(f, "  %%iszeroint%d =w ceql %%payloadint%d, 0\n", i, i);
                fprintf(f, "  %%condintz%d =w and %%isint%d, %%iszeroint%d\n", i, i, i);
                
                fprintf(f, "  %%isnull%d =w ceqw %%tag%d, 65523\n", i, i);
                
                fprintf(f, "  %%tmpf%d =w or %%condboolf%d, %%condintz%d\n", i, i, i);
                fprintf(f, "  %%falsy%d =w or %%tmpf%d, %%isnull%d\n", i, i, i);
                fprintf(f, "  %%truthy%d =w xor %%falsy%d, 1\n", i, i);
                
                int targetoffset = (step->guardoutcome == 1) ? (step->ipoffset + 5) : (step->ipoffset + 5 + step->jumpoffset);
                void *targetfn = GetJITCompiledFn(vm, fn, targetoffset);
                
                if (step->guardoutcome == 1) {
                    fprintf(f, "  jnz %%truthy%d, @deoptf%d, @cont%d\n", i, i, i);
                    fprintf(f, "@deoptf%d\n", i);
                    fprintf(f, "  %%absvtopf%d =l add %%slotsbase, %d\n", i, vtop);
                    fprintf(f, "  storew %%absvtopf%d, %%stacktop\n", i);
                    if (targetfn) {
                        fprintf(f, "  %%fnptr%d =l copy %lld\n", i, (long long)targetfn);
                        fprintf(f, "  %%res%d =w call %%fnptr%d(l %%stack, l %%stacktop, l %%locals, l %%vm)\n", i, i);
                        fprintf(f, "  ret %%res%d\n", i);
                    } else {
                        fprintf(f, "  ret %d\n", targetoffset);
                    }
                } else {
                    fprintf(f, "  jnz %%falsy%d, @deoptt%d, @cont%d\n", i, i, i);
                    fprintf(f, "@deoptt%d\n", i);
                    fprintf(f, "  %%absvtopt%d =l add %%slotsbase, %d\n", i, vtop);
                    fprintf(f, "  storew %%absvtopt%d, %%stacktop\n", i);
                    if (targetfn) {
                        fprintf(f, "  %%fnptr%d =l copy %lld\n", i, (long long)targetfn);
                        fprintf(f, "  %%res%d =w call %%fnptr%d(l %%stack, l %%stacktop, l %%locals, l %%vm)\n", i, i);
                        fprintf(f, "  ret %%res%d\n", i);
                    } else {
                        fprintf(f, "  ret %d\n", targetoffset);
                    }
                }
                fprintf(f, "@cont%d\n", i);
                break;
            }
            case OPRETURNVAL: {
                vtop--;
                fprintf(f, "  %%offret%d =l copy %d\n", i, vtop * 8);
                fprintf(f, "  %%addrret%d =l add %%locals, %%offret%d\n", i, i);
                fprintf(f, "  %%valret%d =l loadl %%addrret%d\n", i, i);
                fprintf(f, "  %%ptrdest%d =l add %%locals, -8\n", i);
                fprintf(f, "  storel %%valret%d, %%ptrdest%d\n", i, i);
                fprintf(f, "  %%clfn%d =l copy %lld\n", i, (long long)(intptr_t)JITCleanupFrame);
                fprintf(f, "  call %%clfn%d(l %%stack, l %%locals, l %d)\n", i, vtop);
                fprintf(f, "  storew %%slotsbase, %%stacktop\n");
                fprintf(f, "  ret -1\n");
                break;
            }
            case OPRETURN: {
                fprintf(f, "  %%ptrdest%d =l add %%locals, -8\n", i);
                fprintf(f, "  storel %lld, %%ptrdest%d\n", (long long)ValNull(), i);
                fprintf(f, "  %%clfn%d =l copy %lld\n", i, (long long)(intptr_t)JITCleanupFrame);
                fprintf(f, "  call %%clfn%d(l %%stack, l %%locals, l %d)\n", i, vtop);
                fprintf(f, "  storew %%slotsbase, %%stacktop\n");
                fprintf(f, "  ret -1\n");
                break;
            }

            default:
                break;
        }
    }

    int lastoffset = startoffset;
    if (stepcount > 0) {
        lastoffset = trace[stepcount - 1].ipoffset + GetQBEOpLen(trace[stepcount - 1].op);
    }
    fprintf(f, "  %%absvtopfinal =l add %%slotsbase, %d\n", vtop);
    fprintf(f, "  storew %%absvtopfinal, %%stacktop\n");
    fprintf(f, "  ret %d\n", lastoffset);
    fprintf(f, "}\n");

    int res = pclosepipe(f);

    if (res == 0) {
#ifdef _WIN32
        void *lib = LoadLibraryA(dllfile);
        if (lib) {
            void *func = GetProcAddress((HMODULE)lib, "jitfn");
            return func;
        }
#else
        void *lib = dlopen(dllfile, RTLD_NOW);
        if (lib) {
            void *func = dlsym(lib, "jitfn");
            return func;
        }
#endif
    }
    return NULL;
}
