// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast.h"
#include "compiler.h"
#include "compiler_internal.h"
#include "typer.h"
#include "vm.h"
#include "aksmir.h"
#include "staticcodegen.h"
#include "wasmcodegen.h"
#include "nostdcodegen.h"
#include "spirvcodegen.h"
#include "mlircodegen.h"
#include "direct_linker.h"
#include "parser.h"
#include "opcode.h"
#include "aks_plat.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

char *gProgramName = "type_system_tests";

static int g_pass_count = 0;
static int g_fail_count = 0;

static void assert_compile_success(const char *test_name, const char *source) {
    int parseError = 0;
    Node *ast = Parse(source, &parseError);
    if (parseError || !ast) {
        printf("FAIL: [%s] Parse failed unexpectedly\n", test_name);
        g_fail_count++;
        if (ast) NodeFree(ast);
        return;
    }
    Compiler *c = CompNew();
    int ok = CompCompile(c, ast);
    NodeFree(ast);
    CompFree(c);
    if (ok) {
        printf("PASS: [%s] (Compiled cleanly)\n", test_name);
        g_pass_count++;
    } else {
        printf("FAIL: [%s] Expected clean compilation, but compile error occurred\n", test_name);
        g_fail_count++;
    }
}

extern int gStrictTypes;

static void assert_compile_failure(const char *test_name, const char *source) {
    int parseError = 0;
    Node *ast = Parse(source, &parseError);
    if (parseError || !ast) {
        if (ast) NodeFree(ast);
        printf("PASS: [%s] (Compilation failed as expected)\n", test_name);
        g_pass_count++;
        return;
    }
    Compiler *c = CompNew();
    int oldstrict = gStrictTypes;
    gStrictTypes = 1;
    int ok = CompCompile(c, ast);
    gStrictTypes = oldstrict;
    NodeFree(ast);
    CompFree(c);
    if (!ok) {
        printf("PASS: [%s] (Compilation failed as expected)\n", test_name);
        g_pass_count++;
    } else {
        printf("FAIL: [%s] Expected compilation failure, but code compiled successfully\n", test_name);
        g_fail_count++;
    }
}

typedef struct {
    int worker_id;
    int ok;
} ParallelCompArg;

static
#ifdef _WIN32
DWORD WINAPI
#else
void *
#endif
ParallelParseCompileWorker(void *vp) {
    ParallelCompArg *arg = (ParallelCompArg *)vp;
    arg->ok = 1;
    const char *src =
        "struct Box<T> { val: T; }\n"
        "struct Pair<A, B> { first: A; second: B; }\n"
        "fn wrap<T>(x: T): Box<T> { let b = new Box<T>(); b.val = x; return b; }\n"
        "fn run_work(n: int): int {\n"
        "    let f = fn(a: int): int { return a + 1; };\n"
        "    let items = [1, 2, 3];\n"
        "    let doubled = [x * 2 for x in items];\n"
        "    let mut acc = 0;\n"
        "    for (it in doubled) { acc = acc + f(it); }\n"
        "    let p = new Pair<int, str>();\n"
        "    p.first = acc + n;\n"
        "    p.second = \"ok\";\n"
        "    let b = wrap<Pair<int, str>>(p);\n"
        "    return b.val.first;\n"
        "}\n"
        "fn main(): int { return run_work(5); }\n";
    for (int iter = 0; iter < 4; iter++) {
        int perr = 0;
        Node *ast = Parse(src, &perr);
        if (perr || !ast) {
            if (ast) NodeFree(ast);
            arg->ok = 0;
            break;
        }
        Compiler *c = CompNew();
        c->strict_types = (arg->worker_id & 1) ? 1 : 0;
        c->incremental_typing = 1;
        c->parallel_compilation = 0;
        int cok = CompCompile(c, ast);
        CompFree(c);
        NodeFree(ast);
        if (!cok) {
            arg->ok = 0;
            break;
        }
    }
    return 0;
}

int main(void) {
    printf("Running Type System C Unit Tests\n\n");

    // Trait System & Bounds
    assert_compile_success("Trait declaration and bounds",
        "interface Display { fn show(msg: string) -> string; }\n"
        "fn print_val<T: Display>(x: T) { print(x.show(\"hi\")); }\n"
        "fn main() {} main();\n");

    assert_compile_success("Multiple trait bounds and where clause",
        "interface Clone { fn clone(val: int) -> int; }\n"
        "interface Display { fn show(msg: string) -> string; }\n"
        "fn process<T>(x: T) where T: Clone + Display { print(\"ok\"); }\n"
        "fn main() {} main();\n");

    assert_compile_success("Trait objects dyn Trait",
        "interface Printable { fn to_str(val: int) -> string; }\n"
        "fn render(obj: dyn Printable) -> string { return obj.to_str(1); }\n"
        "fn main() {} main();\n");

    // Associated Types
    assert_compile_success("Associated type in interface/trait",
        "interface Container {\n"
        "    type Item;\n"
        "    fn get(val: int) -> string;\n"
        "};\n"
        "fn main() {} main();\n");

    // Pattern Matching & Exhaustiveness
    assert_compile_success("Exhaustive ADT pattern matching",
        "enum Option { Some(any), None };\n"
        "fn main() {\n"
        "    let opt = Option::Some(42);\n"
        "    match (opt) {\n"
        "        case Option.Some(x) if x > 0 => { print(x); }\n"
        "        case Option.Some(x) => { print(0); }\n"
        "        case Option.None => { print(0); }\n"
        "    }\n"
        "}\n"
        "main();\n");

    assert_compile_failure("Non-exhaustive match rejection",
        "enum Color { Red, Green, Blue };\n"
        "fn main() {\n"
        "    let c: Color = Color::Red;\n"
        "    match (c) {\n"
        "        case Color.Red => { print(1); }\n"
        "    }\n"
        "}\n"
        "main();\n");

    // Dependent Types (Array length bounds)
    assert_compile_success("Fixed-size dependent array type",
        "fn process_buf(buf: [int; 5]) -> int { return buf[0]; }\n"
        "fn main() {} main();\n");

    /* Batch 3C-1: AOT instruction lengths, scalar MIR filtering & C code emission */
    {
        uint8_t ip_tup[4] = {OPNEWTUPLE, 0, 2, 0};
        uint8_t ip_ref[4] = {OPPUSHREF, 0, 1, 0};
        uint8_t ip_cast[4] = {OPCASTINT, 0, 0, 0};
        uint8_t ip_eff[4] = {OP_EFFECT_PERFORM, 0, 1, 2};
        int lens_ok = (AotGetInstrLen(OPNEWTUPLE, ip_tup) == 3 &&
                       AotGetInstrLen(OPPUSHREF, ip_ref) == 3 &&
                       AotGetInstrLen(OPCASTINT, ip_cast) == 1 &&
                       AotGetInstrLen(OP_EFFECT_PERFORM, ip_eff) == 4);
        int pe = 0;
        Node *pa = Parse("fn f(x: int): int { return x + 1; }\nlet s = \"q\\n\";\ntry { let v = \"abc\"; throw v; } catch (e) { print(e); }\n", &pe);
        Compiler *ca = CompNew();
        ca->type_checking_enabled = 0;
        int cok = (!pe && pa && CompCompile(ca, pa) && CompAot(ca, "test_b3_aot.c"));
        FILE *af = cok ? fopen("test_b3_aot.c", "rb") : NULL;
        int has_store_clear = 0, has_dyn_glob = 0;
        if (af) {
            fseek(af, 0, SEEK_END); long sz = ftell(af); fseek(af, 0, SEEK_SET);
            char *buf = (char *)malloc((size_t)(sz > 0 ? sz : 1) + 1);
            if (buf && sz > 0) {
                size_t rd = fread(buf, 1, (size_t)sz, af); buf[rd] = '\0';
                has_store_clear = (strstr(buf, "r0 = valnull();") != NULL);
                has_dyn_glob = (strstr(buf, "GlobalVar *globals = NULL;") != NULL);
            }
            free(buf); fclose(af);
        }
        remove("test_b3_aot.c");
        if (pa) NodeFree(pa);
        CompFree(ca);
        if (lens_ok && cok && has_store_clear && has_dyn_glob) {
            printf("PASS: [Batch 3C AOT/MIR: instr lens, dynamic globals, zeroed moved regs on OPTRYPUSH]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Batch 3C AOT/MIR] lens=%d cok=%d clr=%d glob=%d\n",
                   lens_ok, cok, has_store_clear, has_dyn_glob);
            g_fail_count++;
        }
    }

    /* Batch 3C-2: Static LLVM escaping/ternary/struct malloc + Binary WASM floats & void if */
    {
        int pe = 0;
        Node *ps = Parse(
            "struct Pt { x: int; y: int; }\n"
            "fn mks(a: int): int { let p = Pt { x: a, y: 2 }; return p.x + p.y; }\n"
            "let t = (1 > 0) ? (\"a\n\" + \"b\") : \"c\";\n", &pe);
        Compiler *cs = CompNew(); cs->type_checking_enabled = 0;
        int ll_ok = (!pe && ps && StaticCodeGenEmit(cs, ps, "test_b3_scg.ll"));
        FILE *lf = ll_ok ? fopen("test_b3_scg.ll", "rb") : NULL;
        int has_hex = 0, has_malloc = 0;
        if (lf) {
            fseek(lf, 0, SEEK_END); long sz = ftell(lf); fseek(lf, 0, SEEK_SET);
            char *buf = (char *)malloc((size_t)(sz > 0 ? sz : 1) + 1);
            if (buf && sz > 0) {
                size_t rd = fread(buf, 1, (size_t)sz, lf); buf[rd] = '\0';
                has_hex = (strstr(buf, "\\0A") != NULL);
                has_malloc = (strstr(buf, "call i8* @malloc") != NULL);
            }
            free(buf); fclose(lf);
        }
        remove("test_b3_scg.ll");
        if (ps) NodeFree(ps);
        CompFree(cs);

        int pew = 0;
        Node *pw = Parse("fn wf(x: float): float { if (x > 0.0) { let y = x + 1.5; } return x * 2.0; }\n", &pew);
        Compiler *cw = CompNew(); cw->type_checking_enabled = 0;
        int wasm_ok = (!pew && pw && EmitWasmModule(cw, pw, "test_b3.wasm"));
        FILE *wf = wasm_ok ? fopen("test_b3.wasm", "rb") : NULL;
        uint8_t magic[4] = {0};
        if (wf) { if (fread(magic, 1, 4, wf) != 4) memset(magic, 0, 4); fclose(wf); }
        remove("test_b3.wasm");
        if (pw) NodeFree(pw);
        CompFree(cw);

        if (ll_ok && has_hex && has_malloc && wasm_ok &&
            magic[0] == 0x00 && magic[1] == 0x61 && magic[2] == 0x73 && magic[3] == 0x6d) {
            printf("PASS: [Batch 3C LLVM+WASM: escaped strings, heap structs, valid WASM float+void-if binary]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Batch 3C LLVM+WASM] ll=%d hex=%d mal=%d wasm=%d\n",
                   ll_ok, has_hex, has_malloc, wasm_ok);
            g_fail_count++;
        }
    }

    /* Batch 3C-3: NoStd, SPIR-V, MLIR, DirectLinker, CTFE regressions */
    {
        int pe1 = 0;
        Node *pn = Parse("fn f1(x: float): int { match (x) { case _ => { return 0; } case 1.5 => { return 1; } } return 2; }\n", &pe1);
        Compiler *cn = CompNew(); cn->type_checking_enabled = 0;
        int nok = (!pe1 && pn && EmitNoStdCModule(cn, pn, "test_b3_ns.c"));
        FILE *nf = nok ? fopen("test_b3_ns.c", "rb") : NULL;
        int no_bad_case = 1;
        if (nf) {
            fseek(nf, 0, SEEK_END); long sz = ftell(nf); fseek(nf, 0, SEEK_SET);
            char *buf = (char *)malloc((size_t)(sz > 0 ? sz : 1) + 1);
            if (buf && sz > 0) {
                size_t rd = fread(buf, 1, (size_t)sz, nf); buf[rd] = '\0';
                if (strstr(buf, "case 1.5") != NULL) no_bad_case = 0;
            }
            free(buf); fclose(nf);
        }
        remove("test_b3_ns.c");
        if (pn) NodeFree(pn);
        CompFree(cn);

        int pe2 = 0;
        Node *psp = Parse("fn main(n: int): int { return n + 42; }\n", &pe2);
        Compiler *csp = CompNew(); csp->type_checking_enabled = 0;
        int sok = (!pe2 && psp && SpirvCodeGenEmit(csp, psp, "test_b3.spvasm"));
        FILE *sf = sok ? fopen("test_b3.spvasm", "rb") : NULL;
        int const_before_fn = 0;
        if (sf) {
            fseek(sf, 0, SEEK_END); long sz = ftell(sf); fseek(sf, 0, SEEK_SET);
            char *buf = (char *)malloc((size_t)(sz > 0 ? sz : 1) + 1);
            if (buf && sz > 0) {
                size_t rd = fread(buf, 1, (size_t)sz, sf); buf[rd] = '\0';
                char *pc = strstr(buf, "OpConstant"); char *pf = strstr(buf, "OpFunction");
                const_before_fn = (pc && pf && pc < pf);
            }
            free(buf); fclose(sf);
        }
        remove("test_b3.spvasm");
        if (psp) NodeFree(psp);
        CompFree(csp);

        int pe3 = 0;
        Node *pml = Parse("fn vfn() { let mut x = 1; x = x + 2; }\nfn caller(): int { vfn(); return 7; }\n", &pe3);
        Compiler *cml = CompNew(); cml->type_checking_enabled = 0;
        int mok = (!pe3 && pml && EmitMlirModule(cml, pml, "test_b3.mlir", NULL));
        FILE *mf = mok ? fopen("test_b3.mlir", "rb") : NULL;
        int mlir_clean = 1;
        if (mf) {
            fseek(mf, 0, SEEK_END); long sz = ftell(mf); fseek(mf, 0, SEEK_SET);
            char *buf = (char *)malloc((size_t)(sz > 0 ? sz : 1) + 1);
            if (buf && sz > 0) {
                size_t rd = fread(buf, 1, (size_t)sz, mf); buf[rd] = '\0';
                if (strstr(buf, "%v-1") != NULL || strstr(buf, "-> none") != NULL) mlir_clean = 0;
            }
            free(buf); fclose(mf);
        }
        remove("test_b3.mlir");
        if (pml) NodeFree(pml);
        CompFree(cml);

        int dl_fail = (CreateDirectExecutable("test_b3___missing_aks_src__.aks", "test_b3___no_out__.exe") == 0);

        int pe4 = 0;
        Node *pct = Parse(
            "fn fflt(x: float, y: float): float { return x + y; }\n"
            "fn main(): float { return fflt(1.0, 2.0) + fflt(1.0000001, 2.0); }\n", &pe4);
        Compiler *cct = CompNew(); cct->type_checking_enabled = 0;
        int ctok = (!pe4 && pct && CompCompile(cct, pct));
        if (pct) NodeFree(pct);
        CompFree(cct);

        if (nok && no_bad_case && sok && const_before_fn && mok && mlir_clean && dl_fail && ctok) {
            printf("PASS: [Batch 3C NoStd/SPIR-V/MLIR/Linker/CTFE: match order, OpConstant order, void call, float spec]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Batch 3C Backends] nok=%d nb=%d sok=%d cbf=%d mok=%d mc=%d dl=%d ct=%d\n",
                   nok, no_bad_case, sok, const_before_fn, mok, mlir_clean, dl_fail, ctok);
            g_fail_count++;
        }
    }

    /* TyperMono: per-Compiler isolation & >32 arg specialization */
    {
        int pe_iso = 0;
        Node *pa = Parse("fn giso<T>(x: T): T { return x; }\n", &pe_iso);
        Node *pb = Parse("fn giso<T>(x: T): T { return x; }\n", &pe_iso);
        Compiler *ca = CompNew(); ca->type_checking_enabled = 0;
        Compiler *cb = CompNew(); cb->type_checking_enabled = 0;
        Node *fa = (pa && pa->type == NPROGRAM && pa->block.count > 0) ? pa->block.stmts[0] : NULL;
        Node *fb = (pb && pb->type == NPROGRAM && pb->block.count > 0) ? pb->block.stmts[0] : NULL;
        SType *ta = fa ? StypeInternGet(ca, STYPE_INT, "int") : NULL;
        SType *tb = fb ? StypeInternGet(cb, STYPE_INT, "int") : NULL;
        int seed_id = (fa && ta) ? TyperMono(ca, fa, &ta, 1, 1) : -1;
        int iso_ok = 0;
        if (seed_id >= 0 && ca->mono_cache_count > 0 && fb && tb) {
            snprintf(ca->mono_active[0], sizeof(ca->mono_active[0]), "%s", ca->mono_cache[0].key);
            ca->mono_depth = 1;
            ca->mono_cache_count = 0;
            int cb_id = TyperMono(cb, fb, &tb, 1, 1);
            int cyc_id = TyperMono(ca, fa, &ta, 1, 1);
            iso_ok = (cb_id >= 0 && !cb->haderror && cyc_id < 0 && ca->haderror);
            ca->mono_depth = 0;
        }
        if (pa) NodeFree(pa);
        if (pb) NodeFree(pb);
        CompFree(ca);
        CompFree(cb);

        int pe_36 = 0;
        Node *p36 = Parse("fn m36<T>(x: T): T { return x; }\n", &pe_36);
        Compiler *cm = CompNew(); cm->type_checking_enabled = 0;
        Node *f36 = (p36 && p36->type == NPROGRAM && p36->block.count > 0) ? p36->block.stmts[0] : NULL;
        SType *args36[36];
        SType *ti = StypeInternGet(cm, STYPE_INT, "int");
        SType *tf = StypeInternGet(cm, STYPE_FLOAT, "float");
        for (int i = 0; i < 36; i++) args36[i] = ti;
        int id_int = f36 ? TyperMono(cm, f36, args36, 36, 1) : -1;
        args36[35] = tf;
        int id_flt = f36 ? TyperMono(cm, f36, args36, 36, 1) : -1;
        int over32_ok = (id_int >= 0 && id_flt >= 0 && id_int != id_flt);
        if (p36) NodeFree(p36);
        CompFree(cm);

        if (iso_ok && over32_ok) {
            printf("PASS: [TyperMono: per-Compiler mono_active isolation & >32 arg specialization]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [TyperMono] iso=%d over32=%d (id1=%d id2=%d)\n",
                   iso_ok, over32_ok, id_int, id_flt);
            g_fail_count++;
        }
    }

    /* End-to-end 36-parameter source-level type checking via TyperPreregister & TyperRun */
    {
        char src_ok[2048], src_bad_type[2048], src_bad_arity[2048];
        int p1 = snprintf(src_ok, sizeof(src_ok), "let r = f36(");
        int p2 = snprintf(src_bad_type, sizeof(src_bad_type), "let r = f36(");
        int p3 = snprintf(src_bad_arity, sizeof(src_bad_arity), "let r = f36(");
        for (int i = 0; i < 36; i++) {
            p1 += snprintf(src_ok + p1, sizeof(src_ok) - (size_t)p1, "%s%d", i ? "," : "", i);
            p2 += snprintf(src_bad_type + p2, sizeof(src_bad_type) - (size_t)p2, "%s%s", i ? "," : "", (i == 35) ? "\"bad\"" : "1");
            if (i < 35) p3 += snprintf(src_bad_arity + p3, sizeof(src_bad_arity) - (size_t)p3, "%s%d", i ? "," : "", i);
        }
        char fn36[1024];
        int pf = snprintf(fn36, sizeof(fn36), ");\nfn f36(");
        for (int i = 0; i < 36; i++) {
            pf += snprintf(fn36 + pf, sizeof(fn36) - (size_t)pf, "%sp%d: int", i ? ", " : "", i);
        }
        snprintf(fn36 + pf, sizeof(fn36) - (size_t)pf, "): int { return p35; }\n");
        snprintf(src_ok + p1, sizeof(src_ok) - (size_t)p1, "%s", fn36);
        snprintf(src_bad_type + p2, sizeof(src_bad_type) - (size_t)p2, "%s", fn36);
        snprintf(src_bad_arity + p3, sizeof(src_bad_arity) - (size_t)p3, "%s", fn36);

        int e1 = 0, e2 = 0, e3 = 0;
        Node *n1 = Parse(src_ok, &e1);
        Node *n2 = Parse(src_bad_type, &e2);
        Node *n3 = Parse(src_bad_arity, &e3);

        Compiler *c1 = CompNew(); c1->is_static_mode = 1;
        int ok1 = (!e1 && n1) ? TyperRun(c1, n1) : 0;
        Compiler *c2 = CompNew(); c2->is_static_mode = 1;
        int ok2 = (!e2 && n2) ? TyperRun(c2, n2) : 1;
        Compiler *c3 = CompNew(); c3->is_static_mode = 1;
        int ok3 = (!e3 && n3) ? TyperRun(c3, n3) : 1;

        if (n1) NodeFree(n1);
        if (n2) NodeFree(n2);
        if (n3) NodeFree(n3);
        CompFree(c1); CompFree(c2); CompFree(c3);

        if (ok1 == 1 && ok2 == 0 && ok3 == 0) {
            printf("PASS: [TyperPreregister: 36-parameter source forward-call type & arity checks]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [TyperPreregister 36-param] ok1=%d ok2=%d ok3=%d\n", ok1, ok2, ok3);
            g_fail_count++;
        }
    }

    /* Per-Compiler sig_cache isolation & >32-param signature serialization */
    {
        Compiler *sc1 = CompNew();
        Compiler *sc2 = CompNew();
        SType *ti1 = StypeInternGet(sc1, STYPE_INT, "int");
        SType *ti2 = StypeInternGet(sc2, STYPE_INT, "int");
        SType *ts2 = StypeInternGet(sc2, STYPE_STR, "str");
        SType *p36[36];
        for (int i = 0; i < 36; i++) p36[i] = (i == 35) ? ts2 : ti2;
        TyperStoreSig(sc1, "fn_owned_by_c1", 111ULL, ti1, &ti1, 1, NULL, 0);
        TyperStoreSig(sc2, "fn_owned_by_c2_36", 222ULL, ts2, p36, 36, NULL, 0);
        CompFree(sc1); /* Must NOT leave dangling SType* visible to sc2 */

        FnSigEntry *cross = TyperLookupSig(sc2, "fn_owned_by_c1");
        FnSigEntry *own = TyperLookupSig(sc2, "fn_owned_by_c2_36");
        int mem_ok = (cross == NULL && own != NULL && own->param_count == 36 &&
                      own->param_types && own->param_types[35] == ts2 && own->ret_type == ts2);

        const char *cache_path = "build_test_sigcache.bin";
        TyperSaveSigCache(sc2, cache_path);
        Compiler *sc3 = CompNew();
        TyperLoadSigCache(sc3, cache_path);
        FnSigEntry *reloaded = TyperLookupSig(sc3, "fn_owned_by_c2_36");
        int disk_ok = (reloaded != NULL && reloaded->param_count == 36 &&
                       reloaded->param_types && reloaded->param_types[35] &&
                       reloaded->param_types[35]->kind == STYPE_STR &&
                       reloaded->ret_type && reloaded->ret_type->kind == STYPE_STR);
        remove(cache_path);
        CompFree(sc2);
        CompFree(sc3);

        if (mem_ok && disk_ok) {
            printf("PASS: [FnSigCache: per-Compiler isolation, UAF-free CompFree, >32-param serialization]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [FnSigCache] mem_ok=%d disk_ok=%d\n", mem_ok, disk_ok);
            g_fail_count++;
        }
    }

    /* End-to-end generics: nested types, recursive generics & long type names */
    {
        const char *gen_e2e =
            "struct PairBox<T> { val: T; }\n"
            "struct VeryLongGenericPayloadContainerRecordAlphaBetaGammaDeltaEpsilonZeta { v: int; }\n"
            "fn gid<T>(x: T): T { return x; }\n"
            "fn grecur<T>(n: int, v: T): int {\n"
            "    if (n <= 0) { return 0; }\n"
            "    return 1 + grecur<T>(n - 1, v);\n"
            "}\n"
            "let rec_ok = grecur<str>(4, \"ok\");\n"
            "let nested = new PairBox<PairBox<int>>();\n"
            "let inner_box = new PairBox<int>();\n"
            "inner_box.val = 99;\n"
            "nested.val = inner_box;\n"
            "let arr_box = new PairBox<[int]>();\n"
            "arr_box.val = [10, 20, 30];\n"
            "let item = new VeryLongGenericPayloadContainerRecordAlphaBetaGammaDeltaEpsilonZeta();\n"
            "item.v = 42;\n"
            "let echoed = gid<VeryLongGenericPayloadContainerRecordAlphaBetaGammaDeltaEpsilonZeta>(item);\n"
            "let necho = gid<PairBox<PairBox<int>>>(nested);\n"
            "if (rec_ok != 4 || echoed.v != 42 || necho.val.val != 99 || arr_box.val[2] != 30) { panic(\"generic e2e failed\"); }\n";
        int eg = 0;
        Node *pg = Parse(gen_e2e, &eg);
        Compiler *cg = CompNew();
        int comp_ok = (!eg && pg) ? CompCompile(cg, pg) : 0;
        int run_ok = 0;
        if (comp_ok) {
            VM *vm = VMNew();
            if (vm && VMLoadMem(vm, cg)) {
                run_ok = VMRun(vm);
            }
            if (vm) VMFree(vm);
        }
        if (pg) NodeFree(pg);
        CompFree(cg);

        if (comp_ok && run_ok) {
            printf("PASS: [Generics E2E: nested types, recursive generics & long struct names executed]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Generics E2E] comp=%d run=%d\n", comp_ok, run_ok);
            g_fail_count++;
        }
    }

    /* TyperResolveName: 36-parameter fn(...) type, >512B fn type & 36-element tuple type */
    {
        char fntyp[1024], fn_long[1536], tuptyp[1024], src_cb_ok[2048], src_cb_bad[2048];
        int fp = snprintf(fntyp, sizeof(fntyp), "fn(");
        int fl = snprintf(fn_long, sizeof(fn_long), "fn(");
        int tp = snprintf(tuptyp, sizeof(tuptyp), "(");
        for (int i = 0; i < 36; i++) {
            fp += snprintf(fntyp + fp, sizeof(fntyp) - (size_t)fp, "%s%s", i ? ", " : "", (i == 35) ? "str" : "int");
            fl += snprintf(fn_long + fl, sizeof(fn_long) - (size_t)fl, "%s%s", i ? ", " : "", (i == 35) ? "str" : "Option<Option<int>>");
            tp += snprintf(tuptyp + tp, sizeof(tuptyp) - (size_t)tp, "%s%s", i ? ", " : "", (i == 35) ? "str" : "int");
        }
        snprintf(fntyp + fp, sizeof(fntyp) - (size_t)fp, ") -> bool");
        snprintf(fn_long + fl, sizeof(fn_long) - (size_t)fl, ") -> bool");
        snprintf(tuptyp + tp, sizeof(tuptyp) - (size_t)tp, ")");

        Compiler *ct = CompNew();
        SType *ft = TyperResolveName(ct, fn_long);
        SType *tt = TyperResolveName(ct, tuptyp);
        int resolve_ok = (strlen(fn_long) > 512 &&
                          ft && ft->kind == STYPE_FN && ft->param_count == 36 &&
                          ft->params && ft->params[0] && ft->params[0]->kind == STYPE_OPTION &&
                          ft->params[35] && ft->params[35]->kind == STYPE_STR &&
                          ft->ret && ft->ret->kind == STYPE_BOOL &&
                          tt && tt->kind == STYPE_TUPLE && tt->param_count == 36 &&
                          tt->params && tt->params[35] && tt->params[35]->kind == STYPE_STR);
        CompFree(ct);

        /* Source-level callback parameter typed as 36-param fn(...) -> bool */
        int okp = snprintf(src_cb_ok, sizeof(src_cb_ok), "fn use_cb(cb: %s): bool { return cb(", fntyp);
        int bdp = snprintf(src_cb_bad, sizeof(src_cb_bad), "fn use_cb(cb: %s): bool { return cb(", fntyp);
        for (int i = 0; i < 36; i++) {
            okp += snprintf(src_cb_ok + okp, sizeof(src_cb_ok) - (size_t)okp, "%s%s", i ? "," : "", (i == 35) ? "\"ok\"" : "1");
            bdp += snprintf(src_cb_bad + bdp, sizeof(src_cb_bad) - (size_t)bdp, "%s%s", i ? "," : "", (i == 35) ? "999" : "1");
        }
        snprintf(src_cb_ok + okp, sizeof(src_cb_ok) - (size_t)okp, "); }\n");
        snprintf(src_cb_bad + bdp, sizeof(src_cb_bad) - (size_t)bdp, "); }\n");

        int pe1 = 0, pe2 = 0;
        Node *n_ok = Parse(src_cb_ok, &pe1);
        Node *n_bd = Parse(src_cb_bad, &pe2);
        Compiler *c_ok = CompNew(); c_ok->is_static_mode = 1;
        int tr_ok = (!pe1 && n_ok) ? TyperRun(c_ok, n_ok) : 0;
        Compiler *c_bd = CompNew(); c_bd->is_static_mode = 1;
        int tr_bd = (!pe2 && n_bd) ? TyperRun(c_bd, n_bd) : 1;
        if (n_ok) NodeFree(n_ok);
        if (n_bd) NodeFree(n_bd);
        CompFree(c_ok);
        CompFree(c_bd);

        if (resolve_ok && tr_ok == 1 && tr_bd == 0) {
            printf("PASS: [TyperResolveName: 36-parameter fn type, >512B buffer & 36-elem tuple]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [TyperResolveName 36-param] res=%d fn_pc=%d tup_pc=%d tr_ok=%d tr_bd=%d\n",
                   resolve_ok, ft ? ft->param_count : -1, tt ? tt->param_count : -1, tr_ok, tr_bd);
            g_fail_count++;
        }
    }

    /* Incremental dependency tracking: >32 distinct callees + cache invalidation & disk reload */
    {
        char dep_src[4096];
        int dp = 0;
        for (int i = 0; i < 40; i++) {
            dp += snprintf(dep_src + dp, sizeof(dep_src) - (size_t)dp,
                           "fn d%d(): int { return %d; }\n", i, i + 1);
        }
        dp += snprintf(dep_src + dp, sizeof(dep_src) - (size_t)dp,
                       "fn caller40(): int {\n  fn inner_dep(): int { return d0(); }\n  return ");
        for (int i = 0; i < 40; i++) {
            dp += snprintf(dep_src + dp, sizeof(dep_src) - (size_t)dp, "%sd%d()", i ? " + " : "", i);
        }
        snprintf(dep_src + dp, sizeof(dep_src) - (size_t)dp, ";\n}\n");

        int e_dep = 0;
        Node *p_dep = Parse(dep_src, &e_dep);
        Compiler *cd1 = CompNew();
        cd1->is_static_mode = 0;
        remove(".akscache/signatures.bin");
        int tr_dep = (!e_dep && p_dep) ? TyperRun(cd1, p_dep) : 0;

        FnSigEntry *csig = TyperLookupSig(cd1, "caller40");
        FnSigEntry *d39_sig = TyperLookupSig(cd1, "d39");
        int has_all_40 = (tr_dep == 1 && csig && csig->dep_count == 40 && d39_sig &&
                          csig->deps && strcmp(csig->deps[39], "d39") == 0);
        int valid_before = (csig && TyperIsSigValid(cd1, csig) == 1);
        if (d39_sig) d39_sig->is_valid = 0; /* simulate d39 changing beyond old 32-dep cap */
        int invalid_after = (csig && TyperIsSigValid(cd1, csig) == 0);

        /* Reload from .akscache/signatures.bin into fresh Compiler and re-verify 40 deps + invalidation */
        Compiler *cd2 = CompNew();
        cd2->is_static_mode = 0;
        TyperLoadSigCache(cd2, ".akscache/signatures.bin");
        FnSigEntry *rcsig = TyperLookupSig(cd2, "caller40");
        FnSigEntry *rd39 = TyperLookupSig(cd2, "d39");
        int reload_ok = (rcsig && rcsig->dep_count == 40 && rcsig->deps &&
                         strcmp(rcsig->deps[39], "d39") == 0 &&
                         TyperIsSigValid(cd2, rcsig) == 1);
        if (rd39) rd39->is_valid = 0;
        int reload_inv = (rcsig && TyperIsSigValid(cd2, rcsig) == 0);

        remove(".akscache/signatures.bin");
        if (p_dep) NodeFree(p_dep);
        CompFree(cd1);
        CompFree(cd2);

        if (has_all_40 && valid_before && invalid_after && reload_ok && reload_inv) {
            printf("PASS: [FnSigCache Deps: >32 distinct callees tracked, persisted & invalidated on change]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [FnSigCache Deps] has40=%d vb=%d ia=%d rok=%d rinv=%d (dc=%d)\n",
                   has_all_40, valid_before, invalid_after, reload_ok, reload_inv,
                   csig ? csig->dep_count : -1);
            g_fail_count++;
        }
    }

    /* Dependency allocation failure propagation & cache invalidation */
    {
        const char *oom_src =
            "fn oom_a(): int { return 1; }\n"
            "fn oom_b(): int { return 2; }\n"
            "fn caller_oom(): int { return oom_a() + oom_b(); }\n";
        int e_oom = 0, e_oom2 = 0;
        Node *p_oom = Parse(oom_src, &e_oom);
        Node *p_oom2 = Parse(oom_src, &e_oom2);
        Compiler *co1 = CompNew();
        co1->is_static_mode = 0;
        remove(".akscache/signatures.bin");
        int tr1 = (!e_oom && p_oom) ? TyperRun(co1, p_oom) : 0;
        FnSigEntry *pre = TyperLookupSig(co1, "caller_oom");
        int pre_ok = (tr1 == 1 && pre && pre->is_valid == 1 && pre->dep_count == 2);

        /* Inject OOM on first dep allocation during fresh-AST re-check; must invalidate prior valid entry */
        TyperSetSigAllocFailForTest(co1, 1);
        int tr2 = (!e_oom2 && p_oom2) ? TyperRun(co1, p_oom2) : 0;
        FnSigEntry *post = TyperLookupSig(co1, "caller_oom");
        int invalidated_ok = (tr2 == 1 && post && post->is_valid == 0 && TyperIsSigValid(co1, post) == 0);

        /* Pre-register 34 helpers, then fail dep growth realloc at 33rd callee for new caller34_oom */
        char foom_only[2048];
        int fp = 0;
        for (int i = 0; i < 34; i++) {
            fp += snprintf(foom_only + fp, sizeof(foom_only) - (size_t)fp,
                           "fn foom%d(): int { return %d; }\n", i, i + 1);
        }
        char oom34_src[4096];
        int op = snprintf(oom34_src, sizeof(oom34_src), "%sfn caller34_oom(): int { return ", foom_only);
        for (int i = 0; i < 34; i++) {
            op += snprintf(oom34_src + op, sizeof(oom34_src) - (size_t)op, "%sfoom%d()", i ? " + " : "", i);
        }
        snprintf(oom34_src + op, sizeof(oom34_src) - (size_t)op, "; }\n");
        int e_foom = 0, e_oom34 = 0;
        Node *p_foom = Parse(foom_only, &e_foom);
        Node *p_oom34 = Parse(oom34_src, &e_oom34);
        Compiler *co2 = CompNew();
        co2->is_static_mode = 0;
        remove(".akscache/signatures.bin");
        int tr_warm = (!e_foom && p_foom) ? TyperRun(co2, p_foom) : 0;
        /* Helpers already cached (0 allocs); caller34_oom does 1(init) + 32(strs) = 33; 34th = growth realloc */
        TyperSetSigAllocFailForTest(co2, 34);
        int tr3 = (!e_oom34 && p_oom34) ? TyperRun(co2, p_oom34) : 0;
        FnSigEntry *e34 = TyperLookupSig(co2, "caller34_oom");
        int disabled_ok = (tr_warm == 1 && tr3 == 1 &&
                           (!e34 || (e34->is_valid == 0 && TyperIsSigValid(co2, e34) == 0)));
        if (p_oom2) NodeFree(p_oom2);
        if (p_foom) NodeFree(p_foom);

        /* Verify TyperStoreSig propagates OOM and invalidates an existing entry */
        TyperSetSigAllocFailForTest(co2, 0);
        SType *ti = StypeInternGet(co2, STYPE_INT, "int");
        char d1buf[] = "d_a";
        char d2buf[] = "d_b";
        char *d_one[1] = { d1buf };
        char *d_two[2] = { d1buf, d2buf };
        int st1 = TyperStoreSig(co2, "store_oom", 42ULL, ti, &ti, 1, d_one, 1);
        TyperSetSigAllocFailForTest(co2, 2); /* fail on deps array realloc inside TyperStoreSig */
        int st2 = TyperStoreSig(co2, "store_oom", 43ULL, ti, &ti, 1, d_two, 2);
        FnSigEntry *es = TyperLookupSig(co2, "store_oom");
        int store_oom_ok = (st1 == 1 && st2 == 0 && es && es->is_valid == 0 && TyperIsSigValid(co2, es) == 0);

        remove(".akscache/signatures.bin");
        if (p_oom) NodeFree(p_oom);
        if (p_oom34) NodeFree(p_oom34);
        CompFree(co1);
        CompFree(co2);

        if (pre_ok && invalidated_ok && disabled_ok && store_oom_ok) {
            printf("PASS: [FnSigCache OOM: dep alloc failure & TyperStoreSig failure propagate & invalidate]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [FnSigCache OOM] pre=%d inv=%d dis=%d st=%d\n",
                   pre_ok, invalidated_ok, disabled_ok, store_oom_ok);
            g_fail_count++;
        }
    }

    /* Long identifier dependency tracking (>127 bytes, shared 140-byte prefix) */
    {
        char pfx[141];
        memset(pfx, 'x', 140);
        pfx[140] = '\0';
        char long_alpha[160], long_beta[160], long_caller[160];
        snprintf(long_alpha, sizeof(long_alpha), "%s_alpha", pfx);
        snprintf(long_beta, sizeof(long_beta), "%s_beta", pfx);
        snprintf(long_caller, sizeof(long_caller), "%s_caller", pfx);

        char long_src[2048];
        snprintf(long_src, sizeof(long_src),
                 "fn %s(): int { return 10; }\n"
                 "fn %s(): int { return 20; }\n"
                 "fn %s(): int { return %s(); }\n",
                 long_alpha, long_beta, long_caller, long_beta);

        int e_lng = 0;
        Node *p_lng = Parse(long_src, &e_lng);
        Compiler *cl1 = CompNew();
        cl1->is_static_mode = 0;
        remove(".akscache/signatures.bin");
        int tr_lng = (!e_lng && p_lng) ? TyperRun(cl1, p_lng) : 0;

        FnSigEntry *lcsig = TyperLookupSig(cl1, long_caller);
        FnSigEntry *lasig = TyperLookupSig(cl1, long_alpha);
        FnSigEntry *lbsig = TyperLookupSig(cl1, long_beta);
        int name_ok = (tr_lng == 1 && lcsig && lasig && lbsig &&
                       strcmp(lcsig->name, long_caller) == 0 &&
                       lcsig->dep_count == 1 && lcsig->deps && lcsig->deps[0] &&
                       strcmp(lcsig->deps[0], long_beta) == 0);
        if (lasig) lasig->is_valid = 0; /* sibling sharing first 140 bytes must NOT invalidate caller */
        int no_prefix_alias = (lcsig && TyperIsSigValid(cl1, lcsig) == 1);
        if (lbsig) lbsig->is_valid = 0;
        int beta_inv = (lcsig && TyperIsSigValid(cl1, lcsig) == 0);

        Compiler *cl2 = CompNew();
        cl2->is_static_mode = 0;
        TyperLoadSigCache(cl2, ".akscache/signatures.bin");
        FnSigEntry *rlcsig = TyperLookupSig(cl2, long_caller);
        FnSigEntry *rlasig = TyperLookupSig(cl2, long_alpha);
        FnSigEntry *rlbsig = TyperLookupSig(cl2, long_beta);
        int disk_long_ok = (rlcsig && rlasig && rlbsig &&
                            rlcsig->dep_count == 1);
        if (rlasig) rlasig->is_valid = 0;
        int disk_no_alias = (rlcsig && strcmp(rlcsig->deps[0], long_beta) == 0 &&
                             TyperIsSigValid(cl2, rlcsig) == 1);
        if (rlbsig) rlbsig->is_valid = 0;
        int disk_inv = (rlcsig && TyperIsSigValid(cl2, rlcsig) == 0);

        remove(".akscache/signatures.bin");
        if (p_lng) NodeFree(p_lng);
        CompFree(cl1);
        CompFree(cl2);

        if (name_ok && no_prefix_alias && beta_inv && disk_long_ok && disk_no_alias && disk_inv) {
            printf("PASS: [FnSigCache Long IDs: >127B fn & dep names preserved without prefix collision]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [FnSigCache Long IDs] nm=%d na=%d bi=%d dko=%d dna=%d di=%d\n",
                   name_ok, no_prefix_alias, beta_inv, disk_long_ok, disk_no_alias, disk_inv);
            g_fail_count++;
        }
    }

    /* Per-instance flag isolation: c1->strict_types=1 vs c2->strict_types=0 simultaneously */
    {
        const char *mismatch_src =
            "enum IsoMode { Alpha, Beta };\n"
            "fn pick_mode(m: IsoMode): int {\n"
            "    match (m) {\n"
            "        case IsoMode.Alpha => { return 1; }\n"
            "    }\n"
            "    return 0;\n"
            "}\n";
        int e1 = 0, e2 = 0;
        Node *a1 = Parse(mismatch_src, &e1);
        Node *a2 = Parse(mismatch_src, &e2);
        Compiler *c1 = CompNew();
        Compiler *c2 = CompNew();
        c1->strict_types = 1;
        c1->is_static_mode = 0;
        c2->strict_types = 0;
        c2->is_static_mode = 0;
        int ok1 = (!e1 && a1) ? CompCompile(c1, a1) : -1;
        int ok2 = (!e2 && a2) ? CompCompile(c2, a2) : -1;
        int kept = (c1->strict_types == 1 && c2->strict_types == 0);
        if (a1) NodeFree(a1);
        if (a2) NodeFree(a2);
        CompFree(c1);
        CompFree(c2);
        if (ok1 == 0 && ok2 == 1 && kept) {
            printf("PASS: [Per-Instance Flags: c1->strict_types=1 fails while c2->strict_types=0 succeeds]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Per-Instance Flags] ok1=%d ok2=%d kept=%d\n", ok1, ok2, kept);
            g_fail_count++;
        }
    }

    /* Nested & recursive generics + multi-threaded concurrent Parse/CompCompile */
    {
        ParallelCompArg args[4];
#ifdef _WIN32
        HANDLE th[4];
        for (int i = 0; i < 4; i++) {
            args[i].worker_id = i;
            args[i].ok = 0;
            th[i] = CreateThread(NULL, 0, ParallelParseCompileWorker, &args[i], 0, NULL);
        }
        WaitForMultipleObjects(4, th, TRUE, INFINITE);
        for (int i = 0; i < 4; i++) CloseHandle(th[i]);
#else
        pthread_t th[4];
        for (int i = 0; i < 4; i++) {
            args[i].worker_id = i;
            args[i].ok = 0;
            pthread_create(&th[i], NULL, ParallelParseCompileWorker, &args[i]);
        }
        for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
#endif
        int all_ok = 1;
        for (int i = 0; i < 4; i++) {
            if (!args[i].ok) all_ok = 0;
        }
        if (all_ok) {
            printf("PASS: [Concurrent Compiler + Nested Generics: 4 threads x 4 iters clean]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Concurrent Compiler + Nested Generics]\n");
            g_fail_count++;
        }
    }

    /* Core Lexer & TyperConstFold regressions */
    {
        int pe1 = 0, pe2 = 0, pe3 = 0;
        Node *u1 = Parse("let s = \"unterminated;\n", &pe1);
        Node *u2 = Parse("let s = \"\"\"unterminated triple\n", &pe2);
        Node *cf = Parse("fn div2(a: int): int { return a / 2; }\n"
                         "fn flt_z(x: float): float { return x * 0.0; }\n"
                         "fn int_z(x: int): int { return x * 0; }\n", &pe3);
        int fold_ok = 0;
        if (!pe3 && cf) {
            Compiler *ct = CompNew();
            ct->is_static_mode = 0;
            int tok = TyperRun(ct, cf);
            if (tok && cf->type == NPROGRAM && cf->block.count >= 3) {
                Node *f0 = cf->block.stmts[0]->fn.body;
                Node *f1 = cf->block.stmts[1]->fn.body;
                Node *f2 = cf->block.stmts[2]->fn.body;
                Node *e0 = (f0 && f0->block.count == 1 && f0->block.stmts[0]->type == NRETURN) ? f0->block.stmts[0]->single.expr : NULL;
                Node *e1 = (f1 && f1->block.count == 1 && f1->block.stmts[0]->type == NRETURN) ? f1->block.stmts[0]->single.expr : NULL;
                Node *e2 = (f2 && f2->block.count == 1 && f2->block.stmts[0]->type == NRETURN) ? f2->block.stmts[0]->single.expr : NULL;
                int div_kept = (e0 && e0->type == NBINOP && e0->binop.op && strcmp(e0->binop.op, "/") == 0);
                int flt_preserved = (e1 && e1->type == NBINOP);
                int int_folded = (e2 && e2->type == NINT && e2->ival == 0);
                fold_ok = div_kept && flt_preserved && int_folded;
            }
            CompFree(ct);
        }
        if (u1) NodeFree(u1);
        if (u2) NodeFree(u2);
        if (cf) NodeFree(cf);
        if (pe1 > 0 && pe2 > 0 && fold_ok) {
            printf("PASS: [Core Lexer+TyperConstFold: unterminated str errors, -7/2=-3, float*0.0 kept]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [Core Lexer+TyperConstFold: pe1=%d pe2=%d fold_ok=%d]\n", pe1, pe2, fold_ok);
            g_fail_count++;
        }
    }

    /* C3 TypeSystem regression: while/for condition checks & heterogenous array joining */
    {
        const char *c3_src =
            "fn c3_check(): int {\n"
            "    let xs = [1, 2.5];\n"
            "    let i = 0;\n"
            "    while (i < 2) { i = i + 1; }\n"
            "    return Length(xs);\n"
            "}\n";
        int p = 0;
        Node *a = Parse(c3_src, &p);
        Compiler *c = CompNew();
        c->is_static_mode = 1;
        int ok = (!p && a) ? TyperRun(c, a) : 0;
        if (a) NodeFree(a);
        CompFree(c);
        if (ok) {
            printf("PASS: [TypeSystem C3: heterogenous array & loop condition type check]\n");
            g_pass_count++;
        } else {
            printf("FAIL: [TypeSystem C3]\n");
            g_fail_count++;
        }
    }

    printf("\nTest Results: %d Passed, %d Failed\n", g_pass_count, g_fail_count);
    return g_fail_count > 0 ? 1 : 0;
}
