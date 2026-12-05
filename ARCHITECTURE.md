# AKS Compiler & Runtime Architecture

This document summarizes the modular architecture of `aks-lang` (`84` C source modules in `src/` totaling ~134.7 KLOC, paired with `40` headers in `include/` totaling ~4.9 KLOC).

## End-to-End Compilation & Execution Pipeline

```mermaid
flowchart LR
    Src[".aks Source / c_header.h"] --> Lex["Lexer & Parser<br/>(lexer.c, parser.c, parser_expr.c)"]
    Lex --> AST["Typed AST & Passes<br/>(ast.c, ast_opt.c, ctfe.c, module_loader.c)"]
    AST --> Check["Type, Ownership, Refinement & Effect Checks<br/>(typer.c, inferexpr.c, borrowcheck.c, shapes.c, effects.c, verifier.c)"]
    Check --> MIR["aksmir SSA CFG<br/>(aksmir.c: mem2reg, phis, idoms, LICM, GVN, DCE, inline)"]
    Check --> Bytecode["Bytecode Compiler<br/>(compiler.c, compiler_stmt.c, compiler_expr.c, bytecode_opt.c)"]
    MIR --> Backends["Static / Native Backends<br/>LLVM: staticcodegen.c · C99: aot.c/aot_mir.c<br/>NoStd: nostdcodegen.c · WASM: wasmcodegen.c<br/>MLIR: mlircodegen.c · SPIR-V: spirvcodegen.c"]
    Bytecode --> VM["Hybrid VM & Two-Tier JIT<br/>(vm.c, vm_ops.c, vm_reg.c, vm_tasks.c, vm_jit.c)"]
    VM --> RegAlloc["SSA Linear-Scan & Trace JIT<br/>(jit_regalloc.c, jitx64.c, jitx64_method.c, jitarm64.c)"]
    VM --> Runtime["Runtime, Stdlib & Hybrid GC<br/>(value.c, vm_runtime.c, stdlib_dispatch.c, stdlib_*.c)"]
```

## Subsystems & Module Map

### 1. Frontend, Modules, & Static Safety (`src/` & `include/`)
- **Lexing, Parsing & Macros:** `lexer.c`, `parser.c`, `parser_expr.c`, `ast.c`, `ast_opt.c` (CSE, constant propagation, inlining, DCE, escape analysis, macro expansion), `ctfe.c` (compile-time function execution), `module_loader.c` (DAG resolution and `.akscache/` incremental signature caching).
- **Type System & Verification:** `typer.c` (`SType` interning, union/compound unification, first-class `ref_pred` AST refinement checking), `inferexpr.c`, `typecheck.c`, `borrowcheck.c` (affine moves and borrow lifetimes), `shapes.c` (dependent array/shape checks), `effects.c` (algebraic effect inference/verification), and `verifier.c`.
- **C Header Interop:** `bind.c` generates AKS FFI bindings from C headers cleanly for `import c "..."` and `aks bind`.

### 2. Mid-Level SSA IR (`aksmir`) & Backends
- **Core IR & Optimizer:** [aksmir.c](src/aksmir.c) / [include/aksmir.h](include/aksmir.h) implements SSA construction (`MIRPromoteMemToReg`, `MIRInsertPhis`), dominator analysis (`MIRComputeIdoms`), LICM (`MIRLoopInvariantHoist`), loop vectorization tagging (`MIRVectorizeLoops`), GVN (`MIRGvn`), equality-saturation E-Graph rewriting ([mir_egraph.c](src/mir_egraph.c)), path-sensitive `MIR_ASSUME` interval/proof folding ([mir_verify_opt.c](src/mir_verify_opt.c)), strength reduction (`MIRStrengthReduce`), small leaf inlining (`MIRInlineSmallLeafFuncs`), DCE (`MIRConstFoldAndDCE`), and structural verification (`MIRVerify`).
- **Differentiable IR, Offload & Parallelism:** [mir_autodiff.c](src/mir_autodiff.c) synthesizes reverse-mode SSA adjoints (`MIRBuildAdjointFunc`) and solves inverse problems (`MIRSolveInverse`); [mir_offload.c](src/mir_offload.c) scores loop arithmetic intensity and dynamically probes Vulkan compute devices alongside SPIR-V emission; [mir_autopar.c](src/mir_autopar.c) analyzes loop disjointness (`MIRAnalyzeLoopParallelism`) and schedules reductions across worker threads (`AksAutoParExecute`).
- **Deterministic Replay & Diagnostics:** [effect_replay.c](src/effect_replay.c) records binary `.akscap` event logs, deterministic cursor replay, and counterfactual timeline forks integrated with [dap.c](src/dap.c).
- **AOT & Target Backends:**
  - **LLVM IR:** [staticcodegen.c](src/staticcodegen.c) emits typed SSA LLVM IR (`compile-llvm`, `static build`).
  - **C99 AOT:** [aot.c](src/aot.c) + [aot_mir.c](src/aot_mir.c) lower MIR SSA functions (`aot_mir_*`) and bytecode fallbacks to standalone C executables (`compile-aot`, `compile-exe`, `build`).
  - **Freestanding C99:** [nostdcodegen.c](src/nostdcodegen.c) targets bare-metal/OS environments without hosted libc (`compile-nostd`).
  - **WebAssembly:** [wasmcodegen.c](src/wasmcodegen.c) emits WAT and standalone Wasm/WASI binary modules with WIT metadata ([include/aks_component.wit](include/aks_component.wit)).
  - **Accelerator Dialects:** [mlircodegen.c](src/mlircodegen.c) lowers `aksmir` to MLIR `func`/`arith`/`cf`/`vector`/`gpu` dialects; [spirvcodegen.c](src/spirvcodegen.c) emits text and binary SPIR-V compute shaders.

### 3. Virtual Machine, Two-Tier JIT, & Memory Model
- **Execution Engines:** [vm.c](src/vm.c) + [vm_ops.c](src/vm_ops.c) (stack VM + channels/select/exceptions), [vm_reg.c](src/vm_reg.c) (register-bytecode loop), [vm_tasks.c](src/vm_tasks.c) (fibers/actors/structured concurrency), and [vm_runtime.c](src/vm_runtime.c) (VM lifecycle, `io_uring` / IOCP async completion polling).
- **Two-Tier Native JIT:**
  - **Profile-driven tiering:** [vm_jit.c](src/vm_jit.c) (`DetectHotFunction`, `DetectHotLoop`, `VMTriggerJIT`, `VMTriggerMethodJIT`) promotes hot functions and loop backedges.
  - **CFG SSA Register Allocation:** [jit_regalloc.c](src/jit_regalloc.c) constructs Cytron SSA IR, optimizes via `JitOptimizeMethodSSA`, and performs linear-scan allocation (`JitCompileMethodSSA`) consumed by [jitx64_method.c](src/jitx64_method.c) (`CompileX64Method`) and [jitarm64.c](src/jitarm64.c) (`CompileArm64Method`). Hot-loop trace JITs live in [jitx64.c](src/jitx64.c) and [jitarm64.c](src/jitarm64.c), alongside optional LLVM/QBE JIT bridges ([jitllvm.c](src/jitllvm.c), [jitqbe.c](src/jitqbe.c)).
- **Memory Management:** NaN-boxed 64-bit `AKSValue` ([include/value.h](include/value.h)) with thread-safe `AtomicIncrement` / `AtomicDecrement` reference counting, scoped region arenas, and an incremental Bacon-Rajan suspect-root cycle collector (`AksGcRecordSuspect`, `AksGcCollectIfReady`, `AksCollectCycles`) in [value.c](src/value.c), plus ASan/TSan quarantine tracking ([vm_sanitizer.c](src/vm_sanitizer.c)).

### 4. Standard Library & Developer Tooling
- **Dispatched Runtime Library:** [stdlib_dispatch.c](src/stdlib_dispatch.c) initializes a 4096-slot FNV-1a open-addressed routing table over `stdlib_core.c`, `stdlib_collections.c`, `stdlib_strings_json.c`, `stdlib_math_simd.c`, `stdlib_linalg_ode.c`, `stdlib_crypto_db.c`, `stdlib_db.c`, `stdlib_autodiff.c`, `stdlib_os.c`, `stdlib_os_sys.c`, `stdlib_os_ipc.c`, `stdlib_os_ext.c`, `stdlib_os_ext2.c`, and `stdlib_net.c`. Custom cross-platform crypto lives in [crypto_custom.c](src/crypto_custom.c) + [crypto_custom_ext.c](src/crypto_custom_ext.c).
- **Toolchain & Onboarding:** Built-in CLI (`main.c`, `cli_commands.c`), interactive onboarding (`learning.c`), LSP (`lsp.c`), DAP (`dap.c`), formatter (`aksfmt.c`), linter (`akslint.c`), package manager (`pkg.c`), benchmarking (`bench.c`), diagnostics (`diagnostic.c`), direct linker (`direct_linker.c`), and editor grammars (`editors/vscode/`, `editors/neovim/`, `tree-sitter-aks/`).
