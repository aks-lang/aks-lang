# Changelog

All notable changes to **AKS (`aks-lang`)** are documented in this file.
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and versioning tracks [`VERSION`](VERSION).

## [Unreleased]

## [1.3.0] - 2026-12-20

### Added — AKS SecretFlow
- **Explicit, Audited Declassification:** Added `SecretDeclassify(val, "reason")` across the compiler (`src/secret_taint.c`, `src/compiler.c`), VM (`src/stdlib_frontier_ext.c`), and AOT (`src/aot_mir.c`). Requires a non-empty, non-whitespace string-literal reason (compile-time `SEC001` rejection otherwise), emits JSON-escaped audit events via `AksCapTraceEvent()` / `aot_trace_cap()` (`--trace-caps` / `AKS_CAP_TRACE`), and returns a non-secret copy while preserving the original secret.
- **Direct String `SecretHash(str)` Parity:** Fixed `SecretHash()` in both VM and AOT to hash direct `VALSTR` inputs with BLAKE2b-256 (matching `SecretHash(vault_handle)` bit-for-bit) instead of coercing strings to vault handle `0`.
- **Real `SEC001` Quick-Fix Edits (`aksls`):** Implemented `LspJsonEsc()` and `LspBuildSecretHashEdit()` in `src/lsp.c` so `SEC001` code actions emit real `WorkspaceEdit` payloads wrapping the flagged identifier in `SecretHash(<var>)` (verified in `tests/TestProtocols.c`).
- **Expanded Positioning & Threat Model:** Updated `README.md` and `docs/ThreatModel.md` around **AKS SecretFlow** with explicit non-guarantees (native C behind FFI, hardware/timing side channels, OS swap, compiler copy wiping, no external audit yet).

### Security & Hardening
- **Indirect, Alias, Callback & FFI Taint Closure:** Hardened `src/secret_taint.c` to fail closed on tainted indirect calls, track `sink_alias` assignments, flag tainted calls through opaque callback parameters (including during summary analysis), expand FFI/raw sinks (`FFILoad`, `FFISym`, `FFIFree`, `RawSyscall`, `Syscall`, `InlineAsm`, `print`), and run `AksSecretVerifyAst` inside `tests/FuzzTargets.c` (`154` compiler/MIR/SecretFlow inputs).
- **Full String/JSON `is_secret` Propagation & Zeroization:** Split `src/stdlib_strings_json.c` (`3,453` -> `2,020` lines) into `src/stdlib_strings_ext.c` (`1,514` lines), propagated `AKSString.is_secret` and `AksCryptoSecureZero()` across `split`, `replace`, `trim`, `trim_start`, `trim_end`, `lines`, `chars`, `repeat`, `Utf8CharAt`, `lower`, `upper`, `RegexSearch`, `RegexReplace`, and `UnicodeNormalize`, and added `StrIfyGrow()` in `src/vm_formats.c` to wipe old buffers before freeing on secret `JsonStringify` growth.
- **Adversarial Tests:** Expanded `tests/TestCoreSecurity.aks` (`39` static + runtime cases including `for-in`, `try`/`throw`, `spawn`, nested closures, structs, indirect/callback/FFI, and declassify reason checks) and VM/AOT parity + JSON-injection trace tests in `test.sh`.

### Fixed
- **macOS ARM64 JIT Hang:** Fixed inverted `CBZ`/`CBNZ` branch polarity in `CompileArm64Trace` `OPJUMPIFFALSE` (`src/jitarm64.c`) to match `jitx64` and VM `guardoutcome` semantics; verified green on `macos-latest` CI.
- **CI & Release Automation:** Added job `timeout-minutes` and a 300s `run_benchmarks.sh` timeout in `.github/workflows/ci.yml`. Switched `build-macos` in `.github/workflows/release.yml` from `macos-14` to `macos-latest` and added `attach-release-assets` to upload Linux `.deb`, `aks-linux-x64`, and macOS ARM64 tarballs directly to GitHub Releases without overwriting existing signed Windows installers.

## [1.2.9] - 2026-12-20

### Security
- **Secret Taint & Runtime Zeroization:** Enforced `AksSecretVerifyAst` across `run`, `--jit=x64`, `compile`, `compile-exe`, and `compile-aot` whenever `@secret` or `SecretBind` is present. Added inter-procedural parameter taint summaries, `taint_epoch` re-verification, `while`/`for`/`for-in`/`match` scope union-merging, and expanded sink coverage (`println`, `throw`, `HttpFetch`, `SetEnv`, member callees, map literals, destructuring, index assignment). Added `AKSString.is_secret` runtime redaction (`[REDACTED]`), depth-bounded recursive `ValMarkSecretRec()`, secret-safe tuple `ValToStr()`, and `AksCryptoSecureZero()` wiping on free.
- **Derived String & JSON Secret Propagation:** Propagated `is_secret` and zeroized temporary buffers in `Substring()`, `JSONStringifyC()` (including grown buffers in `AksJsonBufEnsure()`), `JsonStringify()`, and AOT `substr` (`src/stdlib_strings_json.c`, `src/aot_mir.c`).
- **AOT & Sandbox Parity:** Fixed AOT `FFILoad`/`FFICall`/`FFIFree` capability mask enforcement (`AKS_CAP_FFI`), baked compile-time `--lockdown`/`--sandbox` masks into AOT `callstdlib()`, added `--sandbox` parity in `compile-exe`, fixed unsigned `AKSROE01` enforcement in `VMLoadBuffer()`, propagated `JitMethodCallFn()` errors via `VMTakeJitPendingError()`, fixed `FFILoad` stack-top double-free on denied returns, and added self-contained AOT CSPRNG + RFC 7693 BLAKE2b-256 + blinded XOR-pad `Secret*` vault parity (`SecretBind`, `SecretVerifyEqual`, `SecretHash`, `SecretDestroy`).
- **Audit/Crash JSON Escaping:** Added `aot_json_esc_raw()` in `aot_trace_cap()` and `VmWriteJsonEscaped()` in `akscoredump.json` to prevent JSON log/dump injection.

### Fixed
- **LSP & MIR Hardening:** Fixed `PathToUri()` `realpath()` allocator mismatch (`free` vs custom debug allocator), validated LSP `Content-Length` against negative/oversized values, surfaced `SEC001` secret-taint diagnostics with `SecretHash()` quick-fix actions in `aksls`, hardened `MIRVerify` register bounds / pass-2 def-use / CFG bounds, and fixed `do_regopthrow` `ValFree(&err)` leak.
- **Tests:** Added `tests/TestCoreSecurity.aks`, VM/JIT/AOT/compile-exe parity checks in `test.sh`, `SEC001` LSP protocol test in `tests/TestProtocols.c`, and isolated `PkgInit` in `tests/EcosystemTests.c`.

## [1.2.8] - 2026-12-19

### Performance
- **AOT C Codegen Fix & Runtime Speedups:** Fixed an unterminated `#if defined(__AVX2__) || defined(_M_X64)` in `src/aot.c` that caused `aks compile-aot` to silently fall back to the VM bundler. Added inline `AKSStruct` (`in_names`/`in_vals`, `tn_in[32]`) and `AKSBoundMethod` (`recv_in`, `name_in[64]`) storage, a 32-slot thread-local `AKSStruct` freelist, O(1) FNV-1a method lookup, `OPGETFIELD` + `OPCALLDYNAMIC` fusion via `aot_call_method()` (direct inline `HashMap` dispatch), `VALINT` hash/find fast paths, and `append()` fast path in `callstdlib()`. WSL2 AOT results (`gcc -O3`): `MatMul 64x64` 133.88ms → **6.21ms**, `Alloc 50k` 50.98ms → **4.97ms**, `HashMap 20k` 40.00ms → **3.73ms** (0 leaks).

### Hardening & Fixes
- **Core, Beta & Experimental Subsystems:** Hardened borrow checker (`str` moves, ref aliasing, branch/match/try move merging), typer/typecheck (`[`/`]` bracket depth for nested union/intersection arrays, `NTRYPROPAGATE` payload unwrapping), package manager (`spawn`/`execvp`, lockfile hash verification, bounds checks), capability sandbox, crypto primitives, JIT/AOT/WASM backends, and experimental research modules (FHE ctx isolation, ZK-VM strpool digest, RLWE KEM FO transform, MIR PCC/telescope hashing).
- **Docs:** Renamed `docs/CRYPTO_SECURITY_ANALYSIS.md`, `docs/SECURITY_COOKBOOK.md`, and `docs/THREAT_MODEL.md` to PascalCase and updated references.

## [1.2.7] - 2026-12-14

### Added
- **Cybersecurity & Binary Triage Suite:** Added `--lockdown`, `@cap(...)` monotonic frame narrowing, `@secret` compile-time taint tracking with `--strict-secrets` & SARIF 2.1.0 output (`aks check --format=sarif`), Ed25519-signed bytecode envelopes (`AKSBSEC1`), scoped `--allow-read`/`--allow-write`/`--allow-net` + JSONL `--trace-caps` audit logs, `SecBin`/`SecPcap`/`SecTls`/`SecJwt`/`SecCrypto`/`SecNet` security workbench builtins, and coverage-guided `aks fuzz`.
- **VS Code Extension v1.2.7:** Updated brand PNG icon, toolchain auto-detection and GitHub Release installer (`aks.installToolchain`), `aksfmt` formatting provider, save-time secret-taint diagnostics, and OIDC Trusted Publishing CI.

## [1.2.6] - 2026-12-08

### Added
- **Native ZK-VM Execution Prover (`include/zkvm_prover.h`, `src/zkvm_prover.c`):** Added Goldilocks $\mathbb{F}_p$ ($2^{64} - 2^{32} + 1$) field arithmetic, live VM instruction trace capture (`vm->zk_trace`), AIR transition constraints, Blake2b Merkle trace/quotient commitments (`AKSZK01`), Fiat-Shamir queries, constant-check verifier (`AksZkVerifyExecProof`), native `@zkprove fn` determinacy checks + `ZkProveCall`, `aks prove <file.aks>`, and `Zk*` builtins.
- **Reversible Time-Travel & Counterfactual Forking VM (`include/time_travel.h`, `src/time_travel.c`):** Added step-granular local/global undo deltas (`TT_DELTA_LOCAL`/`TT_DELTA_GLOBAL`) and restartable VM snapshots (`AksTtRewindTo`, `AksTtStepBack`, `AksTtWhoChanged`, `AksTtGetVarAtCursor`, `AksTtForkCounterfactual`), `aks timetravel <file.aks> [--fork var=val]`, and `TimeTravel*` builtins.
- **Multiparty Session-Typed Choreographies (`include/choreo.h`, `src/choreo.c`):** Added global `choreo` protocol parsing (both `.choreo` / `aks choreo-check` and native top-level `choreo Name(...) { ... }` declarations), Knowledge-of-Choice validation, Endpoint Projection (`CH_ACT_SEND`/`RECV`/`SELECT`/`BRANCH`/`END`), symbolic deadlock freedom verification, runtime typestate execution/rejection, and `ChoreoVerifyAndRun`.
- **DBSP $\mathbb{Z}$-Set Incremental Computation Engine (`include/dbsp_zset.h`, `src/dbsp_zset.c`):** Added algebraic `AksZSet` tables with positive weights and negative retractions, hash-indexed $O(|\Delta|)$ bilinear equi-join ($\Delta A \bowtie B + A \bowtie \Delta B + \Delta A \bowtie \Delta B$), and bit-exact parity verification (`DbspJoinNew`, `DbspJoinStep`, `DbspJoinFree`).
- **Compiler-Verified $(\varepsilon, \delta)$-Differential Privacy (`include/dp_privacy.h`, `src/dp_privacy.c`):** Added native `@dp` function sensitivity flow verification (compile-time rejection of raw un-noised `priv_` returns/prints), Blake2b-chained privacy budget ledger (`DpBudgetNew`/`DpBudgetFree`), and calibrated CSPRNG Laplace noise release (`DpRelease`).
- **Cryptographic "Right-to-Be-Forgotten" Ephemeral Epochs (`include/ephemeral_epoch.h`, `src/ephemeral_epoch.c`):** Added native `@ephemeral` escape checks at compile time, XOR + Blake2b-MAC encrypted RAM epoch vaults, $O(1)$ root-key destruction (`EpochObliterate`), post-erase read blocking, and Ed25519 `AKSEPH01` erasure attestations.
- **Zero-Downtime Proof-Carrying Live Hot Code Upgrade (`include/hot_upgrade.h`, `src/hot_upgrade.c`):** Added MIR safety-gated live bytecode swap with string/fnid remapping, canonical struct State-Lens migration (rename + typed defaults), post-probe verification with automatic rollback to V1 (`HotUpgradeSimulate`), and `src/stdlib_frontier_next.c` exposing `26` new builtins.
- **Native Language Decorators & Test Coverage:** Wired native `@zkprove`, `@dp`, `@ephemeral`, `@realtime[(budget)]`, and `choreo` AST verification into `src/parser.c`, `src/parser_expr.c`, and `src/compiler_stmt.c`, plus extended `tests/StaticModeTests.c` (`92` checks) and `tests/TestNextGenBreakthroughs.aks`.

### Fixed
- **Whole-Language Audit, Arithmetic Parity, Thread Safety & Buffer Hardening:**
  - Added `AKS_INT48_MIN / -1` and `% -1` guards and aligned stack vs register `OPSHL`/`OPSHR`/`regopmod` semantics (`include/value.h`, `src/vm.c`, `src/vm_reg.c`).
  - Added checked `AksStructAppendField` / `CompStructAddMethod` / `CompBuildFnSig` / `CompSafeCat` / `CompClampPos`, fixed `+= snprintf` and stack `strcat`/`sprintf` hazards across `compiler*.c`, `ctfe.c`, `inferexpr.c`, `staticcodegen.c`, `learning.c`, `lsp.c`, `dap.c`, `vm_ops.c`, `vm_formats.c`, and `vm_runtime.c`.
  - Moved `emit_depth` into `Compiler`, made `hyg_counter` & SMT query filenames thread-safe, added `FrontierExtLock` mutex protection around frontier handle pools, and aligned `"value.h"`/`"vm_stdlib.h"` include ordering across all `COMMON_SRCS`, embedding, and tool translation units for ASLR debug consistency.
  - Hardened stack and register VM dispatch (`VMFormatUnhandledBuiltin`, `RAISE_UNHANDLED_BUILTIN`, unknown-opcode failure propagation), fixed `TranslateToRegister`/`CloneFnProto` local and chunk bounds, reduced compiler AST stack usage with 16 MiB worker stacks, resolved ASan/UBSan signed-shift and zero-length copy findings, and isolated BMI2 intrinsics (`_pext_u64`/`_pdep_u64`/`_bzhi_u64`) into `src/simd_avx2.c` behind runtime `AksCpuHasBmi2()` CPUID dispatch in `src/simd_dispatch.c` so baseline GCC builds cleanly even on `x86-64-v3` toolchains (`ubuntu-26.04`).

### Verified
- `BorrowCheckerTests` (`18 Passed, 0 Failed`), `StaticModeTests` (`92 Passed, 0 Failed`), `TestNextGenBreakthroughs.aks`, `TestFastBmi2.aks`, full `test.bat` & `test.sh`, `aksdebug.exe` ASLR stress & leak checks (`0 leaks`), Linux GCC `-Wall -Wextra -Werror` (including `-march=x86-64-v3`), GCC ASan/UBSan (`10/10` runs clean), and `objdump -d` baseline ISA isolation.

### Included Feature Foundations (Since 1.2.5)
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
