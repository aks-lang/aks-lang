# Changelog

All notable changes to **AKS (`aks-lang`)** are documented in this file.
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and versioning tracks [`VERSION`](VERSION).

## [Unreleased]

### Added
- **Deterministic Simulation Testing (`include/dst_sim.h`, `src/dst_sim.c`):** Added `AksDstContext` seeded virtual clock/PRNG and fault schedule hooks across `VM`/`VMTask` (`TimerNowNanos`, `TimerNowMicros`, `TimerNowMillis`, `clock`, `Random`), exposing `DstSweepChaos`, `DstReplaySeed`, `DstRandFloat`, `DstClockNs`, and `DstPacketDeliver` for chaos fault injection and bit-identical replay.
- **Live Mid-Function Task Teleportation (`include/task_teleport.h`, `src/task_teleport.c`):** Added stack-VM execution suspension at `TeleportCheckpoint()` (`OPCALL`, `OPCALLDYNAMIC`, `OPTAILCALL`), live `CallFrame`/PC/stack/global serialization into Ed25519-signed `AKSTEL01` bundles, TCP migration over `AKST01`/`AKST02` frames in `src/mir_swarm_net.c`, `AKS_CAP_NET` enforcement in `src/cap_sandbox.c`, and `TeleportRunAndMigrate`.
- **Secret Taint Verifier & Blinded Encrypted-RAM Vault (`include/secret_taint.h`, `src/secret_taint.c`):** Added `AksSecretVerifyProgram` AST information-flow verifier blocking secret leaks to `print`, FS/net/process sinks, secret-dependent branches/indices, and unsanitized returns, alongside CSPRNG XOR-reblinded vault slots (`SecretBind`, `SecretVerifyEqual`, `SecretHash`, `SecretDestroy`) with constant-time comparison and `AksCryptoSecureZero` cleanup.
- **Offline CEGIS Program Synthesizer (`include/cegis_synth.h`, `src/cegis_synth.c`):** Added `AksCegisSynthesize` (`SynthCegisFn`) combining bottom-up observational-equivalence enumeration, counterexample-guided invariant checking (`SYNTH_INV_NONNEG`, `SYNTH_INV_EVEN`, `SYNTH_INV_COMMUTATIVE`), MIR lowering/safety verification, and `AKSPCC01` Ed25519 certification.
- **Static `@realtime` WCET & Zero-Allocation Verifier (`include/wcet_verify.h`, `src/wcet_verify.c`):** Added `AksWcetVerifyFunction` (`WcetVerifyFn`) verifying zero heap allocations, acyclic call graphs, constant/telescoped loop bounds, and strict worst-case MIR op budgets.
- **BFV RLWE Homomorphic Compute & ZK Post-Quantum Auth (`src/fhe_compute.c`, `src/zk_pq_auth.c`):** Added negacyclic Ring-LWE BFV encrypted addition/subtraction/multiplication/dot products (`Fhe*`) and RLWE-256 KEM + origin-bound Fiat-Shamir Ed25519 zero-knowledge authentication (`ZkPq*`).
- **Linear Asset Conservation, Ledger & CRDT Fabric (`src/linear_ledger.c`, `src/crdt_fabric.c`):** Added AST control-flow linear conservation auditing (`AssetConservationVerify`), Blake2b double-entry ledger verification (`LedgerVerifyTxFlow`), and algebraic CRDT state replication (`Crdt*`, PN-Counter, OR-Set, LWW-Map, `AKSCRT01`).
- **Semantic Schema Bridge & Causal MIR Repair (`src/semantic_bridge.c`, `src/causal_repair.c`):** Added unit-converting schema adapter compilation (`BridgeTransform`) and counterfactual MIR trace differencing with verified PCC-certified hot-patch guards (`CausalDiagnosePatch`).
- **Policy Data Capsules, Media Provenance, Capability Sandbox & Mesh Discovery (`src/policy_capsule.c`, `src/media_provenance.c`, `src/cap_sandbox.c`, `src/mir_swarm_net.c`):** Added `AKSPOL01` burn-after-$N$ data capsules (`Policy*`), `AKSPRV01` verifiable buffer provenance/redaction (`Media*`), Zero-Trust MIR safety gate + task capability leases (`Cap*`), and UDP beacon peer discovery + cluster semantic memoization (`Mesh*`).
- **Build & Test Coverage:** Added `tests/TestRuntimeSystemsSuite.aks`, `tests/TestAdvancedSystemsSuite.aks`, `tests/TestSecurityAndMeshSuite.aks`, and `tests/TestMirRuntimeAdv.aks`, synchronized `build.bat`, `builddebug.bat`, `build.sh`, `Makefile`, `CMakeLists.txt`, `test.bat`, and `test.sh`.

### Verified
- `StaticModeTests` (`82 Passed, 0 Failed`, `0 leaks`) plus all runtime verification `.aks` suites passing with `0 leaks` under both Windows MSVC (`/W3 /WX`) and Linux GCC (`-Wall -Wextra -Werror`).

## [1.2.6] - 2026-12-07

### Added
- **Closed-Form Loop Telescoping & Canonical E-Graph Semantic Hashing (`src/mir_telescope.c`):** Added `MIRLoopTelescope`, `aks telescope`, and `TelescopeRun` to fold constant, linear arithmetic, quadratic Faulhaber (`i*i`), and XOR induction loops into $O(1)$ MIR, alongside `AksMirSemanticHash` (`SHA-512` alpha-canonicalized E-Graph MIR digests) and a thread-safe semantic memo cache (`SemanticMemoEval`).
- **Ed25519-Signed Proof-Carrying Code & Constant-Time MIR Verification (`src/mir_pcc_ct.c`):** Added `AksPccCertifyModule` / `AksPccVerifyCertificate` (`aks pcc-emit`, `aks pcc-verify`, `PccCertify`, `PccVerifyFile`) for `AKSPCC01` MIR certificates, plus `AksCtVerifyModule` and `MIRConstantTimeHarden` (`aks ct-verify [--harden]`, `CtVerify`, `CtHarden`) to flag secret-tainted branches/indices/divisions and lower secret `if/else` diamonds to branchless bitwise masks.
- **Symbolic + Adjoint Hybrid Inversion & Sensitivity Blame (`src/mir_hybrid_inv.c`, `src/dap.c`):** Added `MIRHybridSolveInverse` (`HybridInverseSolve`, upgraded `aks inverse`) to solve degree-1/2 MIR DAGs analytically in `0` iterations before falling back to CFG adjoint optimization, and `MIRReverseBlame` (`ReverseBlame`, DAP `aks/reverseBlame`) to rank parameter and capsule-event sensitivities.
- **Adaptive Scalar/AutoPar Dispatch & Energy-Delay Scheduler (`src/mir_liquid.c`, `src/mir_autopar.c`):** Added `AksWattScheduleKernel` (`WattSchedule`, `aks offload --power-budget=<W>`) for Energy-Delay Product (`Watts * Time^2`) scheduling and `AksLiquidExecuteI64` (`LiquidDispatch`) for timed Scalar pilot `[0..512)` calibration with in-flight handoff to `AksAutoParExecutePlanSliceI64`.
- **Capsule Replay Recovery, MIR Fault-Guard Patching, & Speculative Workers (`src/mir_multiverse.c`):** Added `AksMultiverseRecover` (`MultiverseRecover`) with nested sub-VM isolation (`is_nested_subvm`), `AksVaccineSynthesizeAndApply` / `AksVaccineApplyPacket` (`VaccineHealAndPatch`, `AKSVAX01`), and `AksGhostPredictLaunch` / `AksGhostResolve` (`GhostPredict`, `GhostResolve`).
- **Authenticated TCP Distributed Compute Offload (`src/mir_swarm_net.c`):** Added `aks worker`, `AksWorkerServe`, `AksRemoteOffloadExec`, `WorkerLoopbackStart`, `WorkerLoopbackJoin`, and `RemoteOffload` implementing the `AKSW01`/`AKSR01` SHA-512-verified wire protocol.
- **Affine Difference-Bound Symbolic Prover & Proof-Erased Verification (`MIR_ASSUME`):** Added `src/mir_verify_opt.c` (`MIRPropagateProofsAndElide` with offset-aware `lhs + off <op> rhs` affine decomposition and 1-hop transitive difference-bound reasoning across blocks + `MIR_STORE` invalidation) and `JitRangeFoldSSA` in `src/jit_regalloc.c` to fold proven checks/branches and prune dead blocks.
- **Superblock E-Graph Optimizer & Auto-Evolving JIT:** Added `src/mir_egraph.c` (`MIREGraphOptimize`) with `CompactLinearSuperblocks` across fallthrough `MIR_BR` edges, multi-window `i64`/`f64` congruence closure, cancellation identities (`(a-b)+b`, `(a+b)-b`, `(a^b)^b`, `--x`), and automatic `VMJitTryEvolveMethod` threshold (`exec_count == 5000`) in `src/vm_jit.c`.
- **CFG Loop & Branch Reverse-Mode Autodiff & Inverse Solver:** Added `src/mir_autodiff.c` (`MIRBuildAdjointFunc`, `MIRBuildAdjointPartial`, dynamic Wengert tape `MIREvalFuncWithGradCFG` shared with `MIREvalFuncF64` for `MIR_CONDBR`, `MIR_PHI`, `while` loops, and mutable locals, and `MIRSolveInverse`), runtime builtin `MirInverseSolve`, and CLI command `aks inverse`.
- **Vulkan Compute Pipeline Execution, CLI `--exec`, & `GpuDispatch`:** Added `src/mir_offload.c` (`MIRAnalyzeOffloadKernel`, `MIRMaterializeOffloadKernel`, `AksProbeVulkanRuntime`, and end-to-end storage buffer/descriptor/compute pipeline dispatch `AksVulkanDispatchI32`) with Vulkan 1.0+ binary SPIR-V emission in `src/spirvcodegen.c`, `GpuDispatch` builtin, and `aks offload --exec [--buf ...]` execution.
- **Live VM Time-Travel Effect Replay & DAP Integration:** Added `src/effect_replay.c` (`.akscap` binary capsules, `AksCapsuleForkAt`, `AksCapsuleCompare`, `AksTaskReplay*`/`AksTaskRecord*`), wired `VMTask` capsule hooks across `Random()`, `clock()`, `TimerNow*`, `ReadFile()`, `EnvGet()`, `WinHttpGetC()`, and `OP_EFFECT_RESUME`, and bound `src/dap.c` capsule/replay commands to `GActiveVm->maintask`.
- **Transparent Multi-Thread AutoPar & Continuous `--watch`:** Extended `src/mir_autopar.c` (`AksAutoParTryBuildPlan`, `AksAutoParExecutePlanI64`) and `src/vm.c` to automatically run eligible `while (i < n)` integer reduction loops across worker threads (`n >= 4096`) alongside `AutoParBench`/`AutoParDispatch`, and implemented `stat()` mtime polling in `ExecuteWatch` (`src/cli_commands.c`).
- **General Non-Self Calls in SSA Method JIT (`JIR_CALL_FN`):** Extended CFG SSA Method JIT (`include/jit_regalloc.h`, `src/jit_regalloc.c`, `src/jitx64_method.c`, `src/jitarm64.c`) to lower and execute arbitrary `OPCALL` targets via `JitMethodCallFn` across native stdlib fast paths, JITted callee frames, and register-safe VM slice fallbacks.
- **SPIR-V SSA `OpPhi` & Shared MIR Helpers:** Upgraded `src/spirvcodegen.c` with `MIRInsertPhis` + `MIRGvn` optimization, entry-hoisted `OpConstant` pre-assignment, true `OpPhi` instructions, and shared `MIRIsStandardBackendOp` / `MIRValidateBackendFunc` / `MIRForEachPhiCopyOnEdge` helpers across `staticcodegen.c`, `nostdcodegen.c`, `wasmcodegen.c`, and `aot_mir.c`.

### Fixed
- **Debug Build Synchronization:** Updated `builddebug.bat` to mirror `COMMON_SRCS` and Windows libraries identically to `build.bat` with `/W3 /WX`.
- **Register-VM Loop GC Safepoints & Thread-Safe Error State:** Added `AksGcCollectIfReady()` backedge safepoints in `src/vm_reg.c` (`do_regopjmp`, `do_regopjmpiffalse`) and replaced mutable global `gStdlibErrorMessage` with per-`VMTask` `stdlib_error_message` (`include/vm.h`, `src/vm.c`, `src/vm_reg.c`, `src/vm_ops.c`, `src/stdlib_core.c`).
- **Expression-Position Effect Handling in `aksmir`:** Added `MIRLowerHandle` shared helper and `case NHANDLE:` / `case NRESUME:` expression lowering in `src/aksmir.c`.

### Verified
- `StaticModeTests` (`55 Passed, 0 Failed`) and `tests/TestMirPasses.aks` on Windows MSVC (`/WX`) and Linux GCC (`-Werror`), plus full Windows/Linux test suites, benchmarks (`0 leaks`), Clang builds, and `-D__aarch64__ -Werror` syntax validation.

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
- **Repository Cleanup:** Removed temporary/scratch artifacts and consolidated test runners.

### Verified
- `StaticModeTests` (`38 Passed, 0 Failed`) on Windows MSVC (`/WX`) and Linux GCC (`-Werror`), full test suites across Windows x64, Linux Ubuntu x64, and macOS ARM64.
