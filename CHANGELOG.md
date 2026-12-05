# Changelog

All notable changes to **AKS (`aks-lang`)** are documented in this file.
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and versioning tracks [`VERSION`](VERSION).

## [Unreleased]

### Added
- **Proof-Erased Verification & SSA Range Folding (`MIR_ASSUME`):** Added `src/mir_verify_opt.c` (`MIRPropagateProofsAndElide`) and `JitRangeFoldSSA` in `src/jit_regalloc.c` to lower `requires` contracts into zero-cost `MIR_ASSUME` facts, propagate path-sensitive intervals across locals/SSA edges, fold proven checks/branches, and prune unreachable blocks.
- **Equality Saturation E-Graph Optimizer & Profile-Guided Method JIT Evolution:** Added `src/mir_egraph.c` (`MIREGraphOptimize`) for hash-consed congruence closure, algebraic/bitwise rewrites, distributivity factoring, and cost extraction, plus `VMJitTryEvolveMethod` in `src/vm_jit.c` for native micro-benchmarked candidate hot-swapping.
- **Reverse-Mode SSA Autodiff & Inverse Solver:** Added `src/mir_autodiff.c` (`MIRBuildAdjointFunc`, `MIRBuildAdjointPartial`, `MIREvalFuncF64`, `MIRSolveInverse`), runtime builtin `MirInverseSolve`, and CLI command `aks inverse`.
- **Roofline Accelerator Offload & Dynamic Vulkan Probing:** Added `src/mir_offload.c` (`MIRAnalyzeOffloadKernel`, `MIRMaterializeOffloadKernel`, `AksProbeVulkanRuntime`) and CLI command `aks offload` for arithmetic-intensity analysis, SPIR-V compute emission, and runtime Vulkan device enumeration.
- **Deterministic Effect Replay & Counterfactual Forking:** Added `src/effect_replay.c` (`.akscap` binary capsules, deterministic rewind/replay, `AksCapsuleForkAt`, `AksCapsuleCompare`), DAP commands (`aks/capsuleRecord`, `aks/timelineFork`, `aks/exportCapsule`), and runtime builtin `CapsuleForkCompare`.
- **Loop Dependence Analysis & Multi-Threaded Execution:** Added `src/mir_autopar.c` (`MIRAnalyzeLoopParallelism`, `AksAutoParExecute`) and runtime builtin `AutoParBench`.
- **General Non-Self Calls in SSA Method JIT (`JIR_CALL_FN`):** Extended CFG SSA Method JIT (`include/jit_regalloc.h`, `src/jit_regalloc.c`, `src/jitx64_method.c`, `src/jitarm64.c`) to lower and execute arbitrary `OPCALL` targets via `JitMethodCallFn` across native stdlib fast paths, JITted callee frames, and register-safe VM slice fallbacks.
- **SPIR-V SSA `OpPhi` & Extended Lowering:** Upgraded `src/spirvcodegen.c` with `MIRInsertPhis` + `MIRGvn` optimization, entry-hoisted `OpConstant` pre-assignment, true `OpPhi` instructions, and extended ALU/bitwise/compare/cast opcodes without losing loops.
- **Shared Backend MIR Validation & Phi-Edge Iteration:** Added `MIRIsStandardBackendOp`, `MIRValidateBackendFunc`, and `MIRForEachPhiCopyOnEdge` in `include/aksmir.h` / `src/aksmir.c` and adopted them across `staticcodegen.c`, `nostdcodegen.c`, `wasmcodegen.c`, and `aot_mir.c`.

### Fixed
- **Register-VM Loop GC Safepoints & Thread-Safe Error State:** Added `AksGcCollectIfReady()` backedge safepoints in `src/vm_reg.c` (`do_regopjmp`, `do_regopjmpiffalse`) and replaced mutable global `gStdlibErrorMessage` with per-`VMTask` `stdlib_error_message` (`include/vm.h`, `src/vm.c`, `src/vm_reg.c`, `src/vm_ops.c`, `src/stdlib_core.c`).
- **Expression-Position Effect Handling in `aksmir`:** Added `MIRLowerHandle` shared helper and `case NHANDLE:` / `case NRESUME:` expression lowering in `src/aksmir.c`.

### Verified
- `StaticModeTests` (`47 Passed, 0 Failed`) and `tests/TestMirPasses.aks` on Windows MSVC (`/WX`) and Linux GCC (`-Werror`), plus full Windows/Linux test suites, benchmarks (`0 leaks`), Clang builds, and `-D__aarch64__ -Werror` syntax validation.

## [1.2.5] - 2026-12-05

### Added
- **Incremental Suspect-Root Cycle Collector:** Added Bacon-Rajan 4-phase suspect-subgraph cycle collection (`AksGcRecordSuspect`, `AksGcCollectIfReady`, `AksCollectCycles`) in `src/value.c` with `OPJUMP` loop backedge safepoints in `src/vm.c`.
- **CFG SSA Optimization Passes for Method JIT:** Added `JitOptimizeMethodSSA` in `src/jit_regalloc.c` performing copy propagation, trivial `JIR_PHI` folding, constant folding/algebraic identities, dominator-based GVN, multi-pass DCE, and NOP compaction prior to type propagation and linear-scan allocation.
- **Unified `aksmir` Lowering & Backend Coverage:** Extended `src/aksmir.c`, `src/staticcodegen.c`, `src/nostdcodegen.c`, `src/wasmcodegen.c`, and `src/aot_mir.c` to lower and emit array `for-in` loops, `region`/`nursery`/`atomic`, `try/catch`, casts, closures/indirect calls (`MIR_CLOSURE`, `MIR_CALL_INDIRECT`), and algebraic effect operations (`MIR_HANDLE`, `MIR_PERFORM`, `MIR_RESUME`, `MIR_THROW`).
- **Repository Governance & Tooling Documentation:** Added `ARCHITECTURE.md`, `CONTRIBUTING.md`, `SECURITY.md`, `CODE_OF_CONDUCT.md`, `.editorconfig`, GitHub issue/PR templates, `CODEOWNERS`, and fixed multi-stage Docker builds (`Dockerfile`, `deploy/Dockerfile`).

### Changed
- **Modular Source Architecture ($\le 3,500$ LOC per C module):**
  - Compacted `src/stdlib_dispatch.c` from sparse 4096-slot literal padding to thread-safe one-time route initialization (`AksStdlibInitRoutes`) from dense route definitions (~1,100 LOC).
  - Decomposed oversized C modules into focused units: `src/aot_mir.c`, `src/ast_opt.c`, `src/crypto_custom_ext.c`, `src/jitx64_method.c`, `src/stdlib_db.c`, `src/stdlib_os_ext2.c`, `src/stdlib_os_ipc.c`, and `src/vm_ops.c` (with `include/crypto_internal.h`), synchronized across `build.bat`, `build.sh`, `Makefile`, `CMakeLists.txt`, and `builddebug.bat`.
- **ARM64 & POSIX Compatibility:** Resolved LP64 `uint64_t *` signature alignment in `src/crypto_custom.c`, added `jitarm64.h` integration for Apple Silicon method JIT, and made `tests/StaticModeTests.c` temporary LLVM IR paths portable across Windows and Unix.
- **Repository Cleanup:** Removed duplicate/scratch artifacts (`RunAllTests.aks` at root, `build_test.bat`, `tests/TestPipeScratch.aks`, `tests/TestTemp.aks`, `tests/TestDbgCast.aks`, `tests/TestDbgInput.aks`, `tests/sample.aks`).

### Verified
- `StaticModeTests` (`38 Passed, 0 Failed`) on Windows MSVC (`/WX`) and Linux GCC (`-Werror`).
- Full Windows MSVC (`test.bat`, `run_benchmarks.bat`), POSIX (`build.sh`, `test.sh`, `Makefile`), Clang `-D__aarch64__ -Werror` syntax checks, and GitHub Actions CI matrix across Windows x64, Linux Ubuntu x64, and macOS ARM64.
