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

static int GetLLVMOpLen(uint8_t op) {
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

static int g_llvm_clang_checked = 0;
static int g_llvm_clang_avail = 0;

static int HasClangForLLVMJit(void) {
    if (!g_llvm_clang_checked) {
        g_llvm_clang_checked = 1;
#ifdef _WIN32
        g_llvm_clang_avail = (system("where clang >nul 2>nul") == 0) ? 1 : 0;
#else
        g_llvm_clang_avail = (system("command -v clang >/dev/null 2>&1") == 0) ? 1 : 0;
#endif
    }
    return g_llvm_clang_avail;
}

static void *FallbackNativeTraceLLVM(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return CompileArm64Trace(vm, fn, startoffset, trace, stepcount, startdepth);
#else
    return CompileX64Trace(vm, fn, startoffset, trace, stepcount, startdepth);
#endif
}

static int IsLLVMSupportedOp(uint8_t op) {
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

static void EmitLLVMRetainIfHeap(FILE *f, const char *val_var, const char *dst_ptr, int step_idx) {
    fprintf(f, "  %%isheap%d = icmp uge i64 %s, %lld\n", step_idx, val_var, (long long)VAL_PRIMITIVE_LIMIT);
    fprintf(f, "  br i1 %%isheap%d, label %%hret%d, label %%hskip%d\n", step_idx, step_idx, step_idx);
    fprintf(f, "hret%d:\n", step_idx);
    fprintf(f, "  %%cpyfn%d = inttoptr i64 %lld to i64 (i64)*\n", step_idx, (long long)(intptr_t)JITHelperCopyVal);
    fprintf(f, "  %%copied%d = call i64 %%cpyfn%d(i64 %s)\n", step_idx, step_idx, val_var);
    fprintf(f, "  store i64 %%copied%d, i64* %s\n", step_idx, dst_ptr);
    fprintf(f, "  br label %%hdone%d\n", step_idx);
    fprintf(f, "hskip%d:\n", step_idx);
    fprintf(f, "  store i64 %s, i64* %s\n", val_var, dst_ptr);
    fprintf(f, "  br label %%hdone%d\n", step_idx);
    fprintf(f, "hdone%d:\n", step_idx);
}

static void EmitLLVMReleaseIfHeap(FILE *f, const char *val_var, const char *tag_pfx, int step_idx) {
    fprintf(f, "  %%isrel%s%d = icmp uge i64 %s, %lld\n", tag_pfx, step_idx, val_var, (long long)VAL_PRIMITIVE_LIMIT);
    fprintf(f, "  br i1 %%isrel%s%d, label %%rdo%s%d, label %%rdone%s%d\n", tag_pfx, step_idx, tag_pfx, step_idx, tag_pfx, step_idx);
    fprintf(f, "rdo%s%d:\n", tag_pfx, step_idx);
    fprintf(f, "  %%freefn%s%d = inttoptr i64 %lld to void (i64)*\n", tag_pfx, step_idx, (long long)(intptr_t)JITHelperFreeVal);
    fprintf(f, "  call void %%freefn%s%d(i64 %s)\n", tag_pfx, step_idx, val_var);
    fprintf(f, "  br label %%rdone%s%d\n", tag_pfx, step_idx);
    fprintf(f, "rdone%s%d:\n", tag_pfx, step_idx);
}

void *CompileLLVMTrace(VM *vm, FnProto *fn, int startoffset, TraceStep *trace, int stepcount, int startdepth) {
    if (!trace || stepcount <= 0) return NULL;
    for (int i = 0; i < stepcount; i++) {
        if (!IsLLVMSupportedOp(trace[i].op)) {
            return NULL;
        }
    }
    if (!HasClangForLLVMJit()) {
        return FallbackNativeTraceLLVM(vm, fn, startoffset, trace, stepcount, startdepth);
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
    snprintf(compilecmd, sizeof(compilecmd), "clang -x ir -shared -o \"%s\" - 2>nul", dllfile);
#else
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(dllfile, sizeof(dllfile), "%s/aks_jittrace_%d_%d_%d.so", tmp, (int)getpid(), fn->id, startoffset);
    if (vm && vm->jitcacheenabled) {
        void *h = dlopen(dllfile, RTLD_NOW | RTLD_LOCAL);
        if (h) return dlsym(h, "jitfn");
    }
    snprintf(compilecmd, sizeof(compilecmd), "clang -x ir -shared -fPIC -o \"%s\" - 2>/dev/null", dllfile);
#endif

    FILE *f = popenpipe(compilecmd, "w");
    if (!f) return NULL;

    fprintf(f, "; LLVM JIT Trace compilation\n");
    fprintf(f, "define i32 @jitfn(i64* %%stack, i32* %%stacktop, i64* %%locals, i8* %%vm) {\n");
    fprintf(f, "entry:\n");
    fprintf(f, "  %%stackint = ptrtoint i64* %%stack to i64\n");
    fprintf(f, "  %%localsint = ptrtoint i64* %%locals to i64\n");
    fprintf(f, "  %%diff = sub i64 %%localsint, %%stackint\n");
    fprintf(f, "  %%slotsbase = sdiv i64 %%diff, 8\n");
    fprintf(f, "  %%slotsbasei32 = trunc i64 %%slotsbase to i32\n");

    int vtop = startdepth;

    for (int i = 0; i < stepcount; i++) {
        TraceStep *step = &trace[i];
        fprintf(f, "  ; Step %d: Opcode %d\n", i, step->op);
        switch (step->op) {
            case OPPUSHINT:
                fprintf(f, "  %%ptrpush%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  store i64 %lld, i64* %%ptrpush%d\n", (long long)ValInt(step->pushival), i);
                vtop++;
                break;
            case OPPUSHFLOAT:
                fprintf(f, "  %%ptrpush%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  store i64 %lld, i64* %%ptrpush%d\n", (long long)ValFloat(step->pushfval), i);
                vtop++;
                break;
            case OPPUSHBOOL:
                fprintf(f, "  %%ptrpush%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  store i64 %lld, i64* %%ptrpush%d\n", (long long)ValBool((int)step->pushival), i);
                vtop++;
                break;
            case OPPUSHNULL:
                fprintf(f, "  %%ptrpush%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  store i64 %lld, i64* %%ptrpush%d\n", (long long)ValNull(), i);
                vtop++;
                break;
            case OPLOAD: {
                char vname[32], dstname[32];
                snprintf(vname, sizeof(vname), "%%valloc%d", i);
                snprintf(dstname, sizeof(dstname), "%%ptrst%d", i);
                fprintf(f, "  %%ptrloc%d = getelementptr i64, i64* %%locals, i32 %d\n", i, step->slot);
                fprintf(f, "  %%valloc%d = load i64, i64* %%ptrloc%d\n", i, i);
                fprintf(f, "  %%ptrst%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                EmitLLVMRetainIfHeap(f, vname, dstname, i);
                vtop++;
                break;
            }
            case OPSTORE: {
                char oldname[32];
                snprintf(oldname, sizeof(oldname), "%%oldloc%d", i);
                vtop--;
                fprintf(f, "  %%ptrst%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  %%valst%d = load i64, i64* %%ptrst%d\n", i, i);
                fprintf(f, "  %%ptrloc%d = getelementptr i64, i64* %%locals, i32 %d\n", i, step->slot);
                fprintf(f, "  %%oldloc%d = load i64, i64* %%ptrloc%d\n", i, i);
                EmitLLVMReleaseIfHeap(f, oldname, "st", i);
                fprintf(f, "  store i64 %%valst%d, i64* %%ptrloc%d\n", i, i);
                break;
            }
            case OPADD:
            case OPSUB:
            case OPMUL:
            case OPDIV: {
                vtop--;
                int pre_vtop = vtop + 1;
                fprintf(f, "  %%ptra%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop - 1);
                fprintf(f, "  %%vala%d = load i64, i64* %%ptra%d\n", i, i);
                fprintf(f, "  %%ptrb%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  %%valb%d = load i64, i64* %%ptrb%d\n", i, i);

                fprintf(f, "  %%tash%d = lshr i64 %%vala%d, 48\n", i, i);
                fprintf(f, "  %%tbsh%d = lshr i64 %%valb%d, 48\n", i, i);
                fprintf(f, "  %%isinta%d = icmp eq i64 %%tash%d, 65521\n", i, i);
                fprintf(f, "  %%isintb%d = icmp eq i64 %%tbsh%d, 65521\n", i, i);
                fprintf(f, "  %%bothint%d = and i1 %%isinta%d, %%isintb%d\n", i, i, i);
                fprintf(f, "  br i1 %%bothint%d, label %%chk%d, label %%bail%d\n", i, i, i);

                fprintf(f, "chk%d:\n", i);
                fprintf(f, "  %%ashl%d = shl i64 %%vala%d, 16\n", i, i);
                fprintf(f, "  %%araw%d = ashr i64 %%ashl%d, 16\n", i, i);
                fprintf(f, "  %%bshl%d = shl i64 %%valb%d, 16\n", i, i);
                fprintf(f, "  %%braw%d = ashr i64 %%bshl%d, 16\n", i, i);

                if (step->op == OPDIV) {
                    fprintf(f, "  %%bnz%d = icmp ne i64 %%braw%d, 0\n", i, i);
                    fprintf(f, "  %%amin%d = icmp eq i64 %%araw%d, -140737488355328\n", i, i);
                    fprintf(f, "  %%bm1%d = icmp eq i64 %%braw%d, -1\n", i, i);
                    fprintf(f, "  %%isovf%d = and i1 %%amin%d, %%bm1%d\n", i, i, i);
                    fprintf(f, "  %%noovf%d = xor i1 %%isovf%d, true\n", i, i);
                    fprintf(f, "  %%divok%d = and i1 %%bnz%d, %%noovf%d\n", i, i, i);
                    fprintf(f, "  br i1 %%divok%d, label %%doop%d, label %%bail%d\n", i, i, i);
                } else {
                    fprintf(f, "  br label %%doop%d\n", i);
                }

                fprintf(f, "bail%d:\n", i);
                fprintf(f, "  %%bailvtop%d = add i32 %%slotsbasei32, %d\n", i, pre_vtop);
                fprintf(f, "  store i32 %%bailvtop%d, i32* %%stacktop\n", i);
                fprintf(f, "  ret i32 %d\n", step->ipoffset);

                fprintf(f, "doop%d:\n", i);
                if (step->op == OPADD) {
                    fprintf(f, "  %%resraw%d = add i64 %%araw%d, %%braw%d\n", i, i, i);
                } else if (step->op == OPSUB) {
                    fprintf(f, "  %%resraw%d = sub i64 %%araw%d, %%braw%d\n", i, i, i);
                } else if (step->op == OPMUL) {
                    fprintf(f, "  %%resraw%d = mul i64 %%araw%d, %%braw%d\n", i, i, i);
                } else {
                    fprintf(f, "  %%resraw%d = sdiv i64 %%araw%d, %%braw%d\n", i, i, i);
                }

                fprintf(f, "  %%resmasked%d = and i64 %%resraw%d, 281474976710655\n", i, i);
                fprintf(f, "  %%resboxed%d = or i64 %%resmasked%d, -4222124650659840\n", i, i);
                fprintf(f, "  store i64 %%resboxed%d, i64* %%ptra%d\n", i, i);
                break;
            }
            case OPLT:
            case OPGT:
            case OPEQ: {
                vtop--;
                int pre_vtop = vtop + 1;
                fprintf(f, "  %%ptra%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop - 1);
                fprintf(f, "  %%vala%d = load i64, i64* %%ptra%d\n", i, i);
                fprintf(f, "  %%ptrb%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  %%valb%d = load i64, i64* %%ptrb%d\n", i, i);

                fprintf(f, "  %%tash%d = lshr i64 %%vala%d, 48\n", i, i);
                fprintf(f, "  %%tbsh%d = lshr i64 %%valb%d, 48\n", i, i);
                fprintf(f, "  %%isinta%d = icmp eq i64 %%tash%d, 65521\n", i, i);
                fprintf(f, "  %%isintb%d = icmp eq i64 %%tbsh%d, 65521\n", i, i);
                fprintf(f, "  %%bothint%d = and i1 %%isinta%d, %%isintb%d\n", i, i, i);
                fprintf(f, "  br i1 %%bothint%d, label %%doop%d, label %%bail%d\n", i, i, i);

                fprintf(f, "bail%d:\n", i);
                fprintf(f, "  %%bailvtop%d = add i32 %%slotsbasei32, %d\n", i, pre_vtop);
                fprintf(f, "  store i32 %%bailvtop%d, i32* %%stacktop\n", i);
                fprintf(f, "  ret i32 %d\n", step->ipoffset);

                fprintf(f, "doop%d:\n", i);
                fprintf(f, "  %%ashl%d = shl i64 %%vala%d, 16\n", i, i);
                fprintf(f, "  %%araw%d = ashr i64 %%ashl%d, 16\n", i, i);
                fprintf(f, "  %%bshl%d = shl i64 %%valb%d, 16\n", i, i);
                fprintf(f, "  %%braw%d = ashr i64 %%bshl%d, 16\n", i, i);

                if (step->op == OPLT) {
                    fprintf(f, "  %%cmp%d = icmp slt i64 %%araw%d, %%braw%d\n", i, i, i);
                } else if (step->op == OPGT) {
                    fprintf(f, "  %%cmp%d = icmp sgt i64 %%araw%d, %%braw%d\n", i, i, i);
                } else {
                    fprintf(f, "  %%cmp%d = icmp eq i64 %%araw%d, %%braw%d\n", i, i, i);
                }

                fprintf(f, "  %%cmpi64%d = zext i1 %%cmp%d to i64\n", i, i);
                fprintf(f, "  %%resboxed%d = or i64 %%cmpi64%d, -3940649673949184\n", i, i);
                fprintf(f, "  store i64 %%resboxed%d, i64* %%ptra%d\n", i, i);
                break;
            }
            case OPDUP: {
                char vname[32], dstname[32];
                snprintf(vname, sizeof(vname), "%%vald%d", i);
                snprintf(dstname, sizeof(dstname), "%%ptrst%d", i);
                fprintf(f, "  %%ptrd%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop - 1);
                fprintf(f, "  %%vald%d = load i64, i64* %%ptrd%d\n", i, i);
                fprintf(f, "  %%ptrst%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                EmitLLVMRetainIfHeap(f, vname, dstname, i);
                vtop++;
                break;
            }
            case OPPOP: {
                char pname[32];
                snprintf(pname, sizeof(pname), "%%valpop%d", i);
                vtop--;
                fprintf(f, "  %%ptrpop%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  %%valpop%d = load i64, i64* %%ptrpop%d\n", i, i);
                EmitLLVMReleaseIfHeap(f, pname, "pop", i);
                break;
            }
            case OPINC:
            case OPDEC: {
                fprintf(f, "  %%ptri%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop - 1);
                fprintf(f, "  %%vali%d = load i64, i64* %%ptri%d\n", i, i);
                fprintf(f, "  %%tish%d = lshr i64 %%vali%d, 48\n", i, i);
                fprintf(f, "  %%isinti%d = icmp eq i64 %%tish%d, 65521\n", i, i);
                fprintf(f, "  br i1 %%isinti%d, label %%doinc%d, label %%bail%d\n", i, i, i);

                fprintf(f, "bail%d:\n", i);
                fprintf(f, "  %%bailvtop%d = add i32 %%slotsbasei32, %d\n", i, vtop);
                fprintf(f, "  store i32 %%bailvtop%d, i32* %%stacktop\n", i);
                fprintf(f, "  ret i32 %d\n", step->ipoffset);

                fprintf(f, "doinc%d:\n", i);
                fprintf(f, "  %%ishl%d = shl i64 %%vali%d, 16\n", i, i);
                fprintf(f, "  %%iraw%d = ashr i64 %%ishl%d, 16\n", i, i);
                fprintf(f, "  %%resraw%d = %s i64 %%iraw%d, 1\n", i, (step->op == OPINC) ? "add" : "sub", i);
                fprintf(f, "  %%resmasked%d = and i64 %%resraw%d, 281474976710655\n", i, i);
                fprintf(f, "  %%resboxed%d = or i64 %%resmasked%d, -4222124650659840\n", i, i);
                fprintf(f, "  store i64 %%resboxed%d, i64* %%ptri%d\n", i, i);
                break;
            }
            case OPJUMP: {
                int targetoffset = step->ipoffset + 5 + step->jumpoffset;
                void *targetfn = GetJITCompiledFn(vm, fn, targetoffset);
                fprintf(f, "  %%absvtop%d = add i32 %%slotsbasei32, %d\n", i, vtop);
                fprintf(f, "  store i32 %%absvtop%d, i32* %%stacktop\n", i);
                if (targetfn) {
                    fprintf(f, "  %%targetfnptr%d = inttoptr i64 %lld to i32 (i64*, i32*, i64*, i8*)*\n", i, (long long)targetfn);
                    fprintf(f, "  %%res%d = call i32 %%targetfnptr%d(i64* %%stack, i32* %%stacktop, i64* %%locals, i8* %%vm)\n", i, i);
                    fprintf(f, "  ret i32 %%res%d\n", i);
                } else {
                    fprintf(f, "  ret i32 %d\n", targetoffset);
                }
                break;
            }
            case OPJUMPIFFALSE: {
                vtop--;
                fprintf(f, "  %%ptrcond%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  %%valcond%d = load i64, i64* %%ptrcond%d\n", i, i);
                
                fprintf(f, "  %%shifted%d = lshr i64 %%valcond%d, 48\n", i, i);
                fprintf(f, "  %%tag%d = trunc i64 %%shifted%d to i16\n", i, i);
                
                fprintf(f, "  %%isbool%d = icmp eq i16 %%tag%d, 65522\n", i, i);
                fprintf(f, "  %%payload%d = and i64 %%valcond%d, 1\n", i, i);
                fprintf(f, "  %%isfalsebool%d = icmp eq i64 %%payload%d, 0\n", i, i);
                fprintf(f, "  %%condboolf%d = and i1 %%isbool%d, %%isfalsebool%d\n", i, i, i);
                
                fprintf(f, "  %%isint%d = icmp eq i16 %%tag%d, 65521\n", i, i);
                fprintf(f, "  %%payloadint%d = and i64 %%valcond%d, 281474976710655\n", i, i);
                fprintf(f, "  %%iszeroint%d = icmp eq i64 %%payloadint%d, 0\n", i, i);
                fprintf(f, "  %%condintz%d = and i1 %%isint%d, %%iszeroint%d\n", i, i, i);
                
                fprintf(f, "  %%isnull%d = icmp eq i16 %%tag%d, 65523\n", i, i);
                
                fprintf(f, "  %%tmpf%d = or i1 %%condboolf%d, %%condintz%d\n", i, i, i);
                fprintf(f, "  %%falsy%d = or i1 %%tmpf%d, %%isnull%d\n", i, i, i);
                fprintf(f, "  %%truthy%d = xor i1 %%falsy%d, true\n", i, i);
                
                int targetoffset = (step->guardoutcome == 1) ? (step->ipoffset + 5) : (step->ipoffset + 5 + step->jumpoffset);
                void *targetfn = GetJITCompiledFn(vm, fn, targetoffset);
                
                if (step->guardoutcome == 1) {
                    fprintf(f, "  br i1 %%truthy%d, label %%deoptf%d, label %%cont%d\n", i, i, i);
                    fprintf(f, "deoptf%d:\n", i);
                    fprintf(f, "  %%absvtopf%d = add i32 %%slotsbasei32, %d\n", i, vtop);
                    fprintf(f, "  store i32 %%absvtopf%d, i32* %%stacktop\n", i);
                    if (targetfn) {
                        fprintf(f, "  %%targetfnptr%d = inttoptr i64 %lld to i32 (i64*, i32*, i64*, i8*)*\n", i, (long long)targetfn);
                        fprintf(f, "  %%res%d = call i32 %%targetfnptr%d(i64* %%stack, i32* %%stacktop, i64* %%locals, i8* %%vm)\n", i, i);
                        fprintf(f, "  ret i32 %%res%d\n", i);
                    } else {
                        fprintf(f, "  ret i32 %d\n", targetoffset);
                    }
                } else {
                    fprintf(f, "  br i1 %%falsy%d, label %%deoptt%d, label %%cont%d\n", i, i, i);
                    fprintf(f, "deoptt%d:\n", i);
                    fprintf(f, "  %%absvtopt%d = add i32 %%slotsbasei32, %d\n", i, vtop);
                    fprintf(f, "  store i32 %%absvtopt%d, i32* %%stacktop\n", i);
                    if (targetfn) {
                        fprintf(f, "  %%targetfnptr%d = inttoptr i64 %lld to i32 (i64*, i32*, i64*, i8*)*\n", i, (long long)targetfn);
                        fprintf(f, "  %%res%d = call i32 %%targetfnptr%d(i64* %%stack, i32* %%stacktop, i64* %%locals, i8* %%vm)\n", i, i);
                        fprintf(f, "  ret i32 %%res%d\n", i);
                    } else {
                        fprintf(f, "  ret i32 %d\n", targetoffset);
                    }
                }
                fprintf(f, "cont%d:\n", i);
                break;
            }
            case OPRETURNVAL: {
                vtop--;
                fprintf(f, "  %%ptrret%d = getelementptr i64, i64* %%locals, i32 %d\n", i, vtop);
                fprintf(f, "  %%valret%d = load i64, i64* %%ptrret%d\n", i, i);
                fprintf(f, "  %%ptrdest%d = getelementptr i64, i64* %%locals, i32 -1\n", i);
                fprintf(f, "  store i64 %%valret%d, i64* %%ptrdest%d\n", i, i);
                fprintf(f, "  %%clfn%d = inttoptr i64 %lld to void (i64*, i64*, i64)*\n", i, (long long)(intptr_t)JITCleanupFrame);
                fprintf(f, "  call void %%clfn%d(i64* %%stack, i64* %%locals, i64 %d)\n", i, vtop);
                fprintf(f, "  store i32 %%slotsbasei32, i32* %%stacktop\n");
                fprintf(f, "  ret i32 -1\n");
                break;
            }
            case OPRETURN: {
                fprintf(f, "  %%ptrdest%d = getelementptr i64, i64* %%locals, i32 -1\n", i);
                fprintf(f, "  store i64 %lld, i64* %%ptrdest%d\n", (long long)ValNull(), i);
                fprintf(f, "  %%clfn%d = inttoptr i64 %lld to void (i64*, i64*, i64)*\n", i, (long long)(intptr_t)JITCleanupFrame);
                fprintf(f, "  call void %%clfn%d(i64* %%stack, i64* %%locals, i64 %d)\n", i, vtop);
                fprintf(f, "  store i32 %%slotsbasei32, i32* %%stacktop\n");
                fprintf(f, "  ret i32 -1\n");
                break;
            }

            default:
                break;
        }
    }

    int lastoffset = startoffset;
    if (stepcount > 0) {
        lastoffset = trace[stepcount - 1].ipoffset + GetLLVMOpLen(trace[stepcount - 1].op);
    }
    fprintf(f, "  %%absvtopfinal = add i32 %%slotsbasei32, %d\n", vtop);
    fprintf(f, "  store i32 %%absvtopfinal, i32* %%stacktop\n");
    fprintf(f, "  ret i32 %d\n", lastoffset);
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
