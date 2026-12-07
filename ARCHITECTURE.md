# AKS Compiler & Runtime Architecture

This document describes the modular C11 architecture of `aks-lang` (`112` source modules in `src/` — every file $\le 3,500$ LOC — paired with `66` headers in `include/` and `1,128` dispatched stdlib/runtime builtins).

## End-to-End Compilation & Execution Pipeline

```mermaid
flowchart LR
    Src[".aks Source / c_header.h"] --> Lex["Lexer & Parser<br/>(lexer.c, parser.c, parser_expr.c)"]
    Lex --> AST["Typed AST, CTFE & Taint Passes<br/>(ast.c, ast_opt.c, ctfe.c, secret_taint.c, linear_ledger.c)"]
    AST --> Check["Types, Ownership, Refinements & WCET<br/>(typer.c, borrowcheck.c, shapes.c, effects.c, wcet_verify.c)"]
    Check --> MIR["aksmir SSA CFG & Proof Optimizer<br/>(aksmir.c, mir_egraph.c, mir_verify_opt.c, mir_telescope.c)"]
    Check --> Bytecode["Bytecode Compiler<br/>(compiler.c, compiler_stmt.c, compiler_expr.c, bytecode_opt.c)"]
    MIR --> Safety["Verification, Synthesis & PCC<br/>(cap_sandbox.c, mir_pcc_ct.c, causal_repair.c, cegis_synth.c)"]
    MIR --> Backends["Static & Accelerator Backends<br/>LLVM: staticcodegen.c · C99: aot.c/aot_mir.c<br/>NoStd: nostdcodegen.c · WASM: wasmcodegen.c<br/>MLIR: mlircodegen.c · SPIR-V: spirvcodegen.c"]
    Bytecode --> VM["Hybrid VM, DST & Two-Tier JIT<br/>(vm.c, vm_ops.c, vm_reg.c, vm_tasks.c, dst_sim.c, task_teleport.c)"]
    VM --> RegAlloc["SSA Linear-Scan & Trace JIT<br/>(jit_regalloc.c, jitx64.c, jitx64_method.c, jitarm64.c)"]
    VM --> Runtime["Stdlib, Mesh & Cryptography<br/>(stdlib_dispatch.c, mir_swarm_net.c, fhe_compute.c, zk_pq_auth.c, crdt_fabric.c)"]
```

## Subsystems & Module Map

### 1. Frontend, Modules, & Static Safety (`src/` & `include/`)
- **Lexing, Parsing & Macros:** `lexer.c`, `parser.c`, `parser_expr.c`, `ast.c`, `ast_opt.c` (CSE, constant propagation, inlining, DCE, escape analysis, macro expansion), `ctfe.c` (compile-time function execution), and `module_loader.c` (DAG resolution and `.akscache/` incremental signature caching).
- **Type System, Ownership & Conservation:** `typer.c` (`SType` interning, union/compound unification, `ref_pred` refinement checking), `inferexpr.c`, `typecheck.c`, `borrowcheck.c` (affine moves and borrow lifetimes), `shapes.c` (dependent array/shape checks), `effects.c` (algebraic effect inference/verification), `verifier.c`, and `linear_ledger.c` (static linear-asset conservation & double-entry ledger verification).
- **Information-Flow & Real-Time Guarantees:** `secret_taint.c` blocks static `secret` taint leaks across `print`, filesystem/network/process sinks, secret-dependent branches/indices, and unsanitized public returns; `wcet_verify.c` enforces `@realtime` zero-allocation, acyclic call graphs, bounded/telescoped loops, and strict worst-case MIR op budgets.
- **C Header Interop:** `bind.c` generates AKS FFI bindings from C headers for `import c "..."` and `aks bind`.

### 2. Mid-Level SSA IR (`aksmir`), Synthesis & Accelerator Backends
- **Core IR & Optimizer:** [aksmir.c](src/aksmir.c) / [include/aksmir.h](include/aksmir.h) implements SSA construction (`MIRPromoteMemToReg`, `MIRInsertPhis`), dominator analysis (`MIRComputeIdoms`), LICM (`MIRLoopInvariantHoist`), loop vectorization tagging (`MIRVectorizeLoops`), GVN (`MIRGvn`), Superblock equality-saturation E-Graph rewriting ([mir_egraph.c](src/mir_egraph.c)), affine difference-bound `MIR_ASSUME` folding ([mir_verify_opt.c](src/mir_verify_opt.c)), closed-form polynomial/XOR loop telescoping + SHA-512 semantic hashing ([mir_telescope.c](src/mir_telescope.c)), and structural verification (`MIRVerify`).
- **Differentiable IR, Hybrid Inversion, Offload & Parallelism:** [mir_autodiff.c](src/mir_autodiff.c) synthesizes reverse-mode SSA adjoints (`MIRBuildAdjointFunc`) and solves nonlinear inverse problems (`MIRSolveInverse`); [mir_hybrid_inv.c](src/mir_hybrid_inv.c) combines 0-iteration analytical inversion (`MIRHybridSolveInverse`) with CFG sensitivity blame (`MIRReverseBlame`); [mir_offload.c](src/mir_offload.c) scores loop intensity and dispatches Vulkan compute pipelines via binary SPIR-V (`AksVulkanDispatchI32`); [mir_autopar.c](src/mir_autopar.c) and [mir_liquid.c](src/mir_liquid.c) provide borrow-proven multi-thread reductions, adaptive Scalar-to-AutoPar tier handoff, and Energy-Delay Product (`WattSchedule`) scheduling.
- **Verification, Causal Repair & Program Synthesis:** [mir_pcc_ct.c](src/mir_pcc_ct.c) produces/verifies Ed25519-signed Proof-Carrying Code (`AKSPCC01`) and branchless constant-time lowering (`MIRConstantTimeHarden`); [cap_sandbox.c](src/cap_sandbox.c) enforces Zero-Trust MIR safety gates and runtime capability masks; [causal_repair.c](src/causal_repair.c) localizes faults via trace differencing and synthesizes PCC-certified hot-patches; [cegis_synth.c](src/cegis_synth.c) synthesizes verified, invariant-checked MIR programs from I/O examples via bottom-up observational equivalence + CEGIS.
- **AOT & Target Backends:**
  - **LLVM IR:** [staticcodegen.c](src/staticcodegen.c) emits typed SSA LLVM IR (`compile-llvm`, `static build`).
  - **C99 AOT:** [aot.c](src/aot.c) + [aot_mir.c](src/aot_mir.c) lower MIR SSA functions (`aot_mir_*`) and bytecode fallbacks to standalone executables (`compile-aot`, `compile-exe`, `build`).
  - **Freestanding C99:** [nostdcodegen.c](src/nostdcodegen.c) targets bare-metal/OS environments without hosted libc (`compile-nostd`).
  - **WebAssembly:** [wasmcodegen.c](src/wasmcodegen.c) emits WAT and standalone Wasm/WASI binary modules with WIT metadata ([include/aks_component.wit](include/aks_component.wit)).
  - **Accelerator Dialects:** [mlircodegen.c](src/mlircodegen.c) lowers `aksmir` to MLIR dialects; [spirvcodegen.c](src/spirvcodegen.c) emits text and binary SPIR-V compute shaders.

### 3. Virtual Machine, DST, Live Teleportation & Two-Tier JIT
- **Execution & Deterministic Simulation:** [vm.c](src/vm.c) + [vm_ops.c](src/vm_ops.c) (stack VM, channels/select, exceptions), [vm_reg.c](src/vm_reg.c) (register-bytecode loop with GC safepoints), [vm_tasks.c](src/vm_tasks.c) (fibers/actors/structured concurrency), [vm_runtime.c](src/vm_runtime.c) (`io_uring` / IOCP async completion), [effect_replay.c](src/effect_replay.c) (`.akscap` time-travel capsules & forks), [mir_multiverse.c](src/mir_multiverse.c) (`AKSVAX01` fault recovery & speculative futures), and [dst_sim.c](src/dst_sim.c) (`AksDstContext` seeded virtual clock/PRNG chaos sweeps and bit-identical replay).
- **Live Mid-Function Task Teleportation:** [task_teleport.c](src/task_teleport.c) freezes live `VMTask` execution at `TeleportCheckpoint()`, serializes frames, bytecode PC offsets, canary-guarded stack slots, and globals into Ed25519-signed `AKSTEL01` bundles, and resumes execution mid-loop on remote worker VMs over `AKST01`/`AKST02` TCP sockets.
- **Two-Tier Native JIT:** Profile-driven hot-function and hot-loop promotion ([vm_jit.c](src/vm_jit.c)) paired with Cytron SSA CFG linear-scan allocation ([jit_regalloc.c](src/jit_regalloc.c)), native code emitters ([jitx64.c](src/jitx64.c), [jitx64_method.c](src/jitx64_method.c), [jitarm64.c](src/jitarm64.c)), and optional LLVM/QBE JIT bridges ([jitllvm.c](src/jitllvm.c), [jitqbe.c](src/jitqbe.c)).
- **Memory Management:** NaN-boxed 64-bit `AKSValue` ([include/value.h](include/value.h)) with thread-safe atomic refcounting, scoped region arenas, incremental Bacon-Rajan cycle collection ([value.c](src/value.c)), and ASan/TSan quarantine checks ([vm_sanitizer.c](src/vm_sanitizer.c)).

### 4. Cryptography, Distributed Mesh & Data Substrates
- **Cryptographic Compute & Provenance:** [crypto_custom.c](src/crypto_custom.c) + [crypto_custom_ext.c](src/crypto_custom_ext.c) (BLAKE2b, SHA-256/SHA-3, Ed25519, X25519, XChaCha20-Poly1305, AES, Argon2id), [fhe_compute.c](src/fhe_compute.c) (negacyclic Ring-LWE BFV encrypted arithmetic/dot-products), [zk_pq_auth.c](src/zk_pq_auth.c) (RLWE-256 KEM + Fiat-Shamir Ed25519 origin-bound auth), [secret_taint.c](src/secret_taint.c) (re-blinded encrypted-RAM secret slots), [policy_capsule.c](src/policy_capsule.c) (`AKSPOL01` burn-after-$N$ data capsules), and [media_provenance.c](src/media_provenance.c) (`AKSPRV01` verifiable buffer provenance/redaction).
- **Distributed Mesh, CRDTs & Schema Bridges:** [mir_swarm_net.c](src/mir_swarm_net.c) (UDP peer discovery, `AKSW01`/`AKSM01`/`AKST01` TCP worker mesh, cluster semantic caching), [crdt_fabric.c](src/crdt_fabric.c) (PN-Counter, Add-Wins OR-Set, LWW-Map, `AKSCRT01` sync, order-independent Blake2b root), and [semantic_bridge.c](src/semantic_bridge.c) (automated unit-converting schema translation).

### 5. Standard Library & Developer Tooling
- **Dispatched Runtime Library:** [stdlib_dispatch.c](src/stdlib_dispatch.c) routes all `1,128` builtins via a compact one-time FNV-1a table across `stdlib_core.c`, `stdlib_collections.c`, `stdlib_strings_json.c`, `stdlib_math_simd.c`, `stdlib_linalg_ode.c`, `stdlib_crypto_db.c`, `stdlib_db.c`, `stdlib_autodiff.c`, `stdlib_os.c`, `stdlib_os_sys.c`, `stdlib_os_ipc.c`, `stdlib_os_ext.c`, `stdlib_os_ext2.c`, `stdlib_net.c`, `stdlib_frontier.c`, and `stdlib_frontier_ext.c`.
- **Toolchain & Onboarding:** Integrated CLI driver (`main.c`, `cli_commands.c`), onboarding (`learning.c`), LSP (`lsp.c`), DAP (`dap.c`), formatter (`aksfmt.c`), linter (`akslint.c`), package manager (`pkg.c`), benchmark engine (`bench.c`), diagnostics (`diagnostic.c`), direct linker (`direct_linker.c`), and editor grammars (`editors/vscode/`, `editors/neovim/`, `tree-sitter-aks/`).
