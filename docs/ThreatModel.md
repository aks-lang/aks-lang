# AKS Threat Model & Subsystem Maturity Matrix

This document defines the explicit trust boundaries, attacker models, guarantees, and non-goals of **AKS (`aks-lang`)**, alongside an honest maturity classification of every subsystem in the codebase.

---

## 1. Trust Boundaries

| Boundary | Trusted Inputs / Components | Untrusted Inputs | Enforcement & Guarantees | Non-Goals / Escape Hatches |
| :--- | :--- | :--- | :--- | :--- |
| **B1. Source Compiler (`aks check`, `aks build`, `aks run`)** | Host OS, filesystem permissions on compiler binary and stdlib prelude. | Arbitrary `.aks` source files, malformed syntax, deeply nested expressions, type recursion. | Lexer/parser/typechecker/borrowchecker reject malformed or ill-typed programs cleanly without memory corruption or leaks (verified under ASan + UBSan + libFuzzer targets in `tests/FuzzTargets.c`). | Compiling untrusted code **does not** sandbox `comptime` unless sandbox/capability restrictions are active; compiling a valid `.aks` program and running it without capability restrictions executes with the invoking user's OS privileges. |
| **B2. Precompiled Bytecode (`aks run-bin <.aksb>`)** | Bytecode signed with `AKSBSEC1` / `AKSROE01` Ed25519 keys (`--verify-key` / `--require-signed`) or `AKSPCC01`. | Corrupted or craftily mutated `.aksb` files (`magic`, varints, instruction operands, signature/ROE trailers). | `VMLoad()` and `VMLoadBuffer()` (`src/vm_loader.c`, `src/cap_sandbox.c`) validate headers, bounds, and Ed25519 signatures/ROE scopes cleanly. Running unsigned `.aksb` bytecode **without** signature verification is outside the trusted execution boundary. | Unsigned `.aksb` bytecode bypasses AST-level borrow/secret-taint checks unless verified via `aks pcc-verify`, `--require-signed`, or compiled from source. |
| **B3. Capability & Sandbox Execution (`--sandbox`, `Cap*`, `--cap`)** | Host runtime & capability policy (`CAP_NONE`, `PERMIO`, `PERMNET`, `PERMENV`, `PERMEXEC`, `PERMFFI`). | Confined script tasks, nested `CapEvalIsolated` evals, `--sanitize=address,thread` targets. | `src/cap_sandbox.c` & `src/vm_runtime.c` enforce allowlists for FS, network, env, subprocesses, and FFI dispatch (`AKS_CAP_*`). Disallowed builtins raise capability exceptions before OS syscalls execute. | Enabling `PERMFFI` + `AKS_ALLOW_UNSAFE_FFI=1` or inline `asm { ... }` intentionally grants arbitrary native process memory access and exits VM safety guarantees. |
| **B4. AKS SecretFlow (Static Taint, Vault & Zeroization)** | Host OS CSPRNG (`BCryptGenRandom` / `getrandom`), `crypto_custom*.c`, `secret_taint.c`, `cap_sandbox.c`, `mir_pcc_ct.c`. | Caller-supplied keys, tokens, signatures, and `@secret`-tainted variables. | Compile-time AST verifier (`src/secret_taint.c`, `SEC001`) enforces flow checking across `run`, `--jit=x64`, `compile`, `compile-exe`, and `compile-aot`—covering branches, loops, closures, containers, indirect calls, sink aliases, callback params, recursive returns, and FFI/raw sinks (`FFILoad`/`FFISym`/`FFICall`/`FFIFree`/`RawSyscall`/`InlineAsm`). `SecretDeclassify(val, "literal_reason")` requires a non-empty literal reason and logs JSON-escaped entries via `--trace-caps` / `AKS_CAP_TRACE`. Runtime `AKSString.is_secret` propagates through string/JSON transforms (with grown buffer zero-on-realloc in `AksJsonBufEnsure()` and `StrIfyGrow()`), redacts prints/coredumps as `[REDACTED]`, supports blinded `SecretBind`/`SecretVerifyEqual`/`SecretHash(handle\|str)`/`SecretDestroy`, and wipes owned buffers with `AksCryptoSecureZero()`. `aksls` emits `WorkspaceEdit` quick-fixes for `SEC001`. | Does **not** guarantee password-hashing resistance from `SecretHash()` (BLAKE2b-256 is a fast fingerprint; use Argon2id/scrypt/PBKDF2 for low-entropy passwords), full erasure of original literal/stack/register copies when `SecretDestroy()` wipes a vault slot, OS-level DNS-rebinding or proxy isolation on Windows WinHTTP (`WINHTTP_ACCESS_TYPE_DEFAULT_PROXY`), per-host `--allow-net` allowlists inside AOT binaries (AOT enforces `AKS_CAP_NET` + `allowed_host`), isolation inside arbitrary native C libraries behind FFI, hardware/timing side-channel immunity across arbitrary host compilers, or OS swap/pagefile/core-dump erasure. No independent third-party security audit has been completed. |
| **B5. Distributed Worker Mesh & Task Teleportation** | Nodes sharing explicit cluster authentication / Ed25519 keys. | Arbitrary network packets on worker ports (`AKSW01` / `AKSTEL01`). | Worker mesh (`src/mir_swarm_net.c`) and task teleportation (`src/task_teleport.c`) require capability permissions (`AKS_CAP_NET`) and verify SHA-512 / Ed25519 frames before execution. | Worker nodes are designed for authenticated cluster topologies, not hostile unauthenticated public Internet exposure without TLS/firewalling. |

---

## 2. Explicit Non-Goals (What AKS Does NOT Claim)

1. **Arbitrary C FFI or `asm {}` Safety:** Once a program is explicitly granted `PERMFFI` (`--allow-ffi` + `AKS_ALLOW_UNSAFE_FFI=1`) or native `asm {}` privileges, host C UB cannot be prevented by the VM.
2. **Untrusted GPU Driver Isolation:** Vulkan Compute dispatch (`src/mir_offload.c`) delegates SPIR-V shader compilation and execution to the host ICD (e.g., Mesa `llvmpipe` or vendor GPU drivers).
3. **Production Certification of Experimental Modules:** Several advanced research subsystems in `src/` are active verification prototypes, not audited cryptographic or aerospace standards.

---

## 3. Honest Subsystem Maturity Matrix

Every subsystem is classified strictly by current verification depth:

| Subsystem | Source Files | Maturity | Verification Coverage |
| :--- | :--- | :--- | :--- |
| **Core Lexer, Parser & AST** | `lexer.c`, `parser.c`, `parser_expr.c`, `ast.c`, `ast_opt.c` | **Stable** | Positive/negative conformance suite, MSVC + GCC/Clang `-Werror`, ASan+UBSan+LSan, `tests/FuzzTargets.c`. |
| **Typechecker, Ownership & Regions** | `typer.c`, `inferexpr.c`, `borrowcheck.c`, `shapes.c`, `effects.c`, `verifier.c` | **Stable** | `BorrowCheckerTests` (28/28), `TypeSystemTests` (20/20 including per-instance isolation & 4-thread parallel compile), negative compile-fail suites under ASan+UBSan+LSan. |
| **Stack & Register Bytecode VM + ARC/Cycle GC** | `vm.c`, `vm_ops.c`, `vm_reg.c`, `vm_tasks.c`, `vm_runtime.c`, `value.c` | **Stable** | `DiffOracleTests` (10/10 cross-backend checks), `TestSanitizers.aks` (mutex/channel contention), 0-leak tracking (`gActiveStrs`/`gactivearrs`/`gactivestructs`) + ASan/UBSan. |
| **Standard Library & Developer CLI/LSP/DAP/Fmt/Lint** | `stdlib_*.c`, `lsp.c`, `dap.c`, `aksfmt.c`, `akslint.c`, `pkg.c`, `pkg_bundle.c` | **Stable** | `StdlibTests` (10/10 compile + runtime checks), `EcosystemTests` (21/21), `TestProtocols`, LSP/DAP suites, package signing & extraction confinement tests. |
| **Static Backends (C99 AOT, LLVM IR, WASM, NoStd)** | `aot.c`, `aot_mir.c`, `staticcodegen.c`, `wasmcodegen.c`, `nostdcodegen.c` | **Beta** | Cross-backend differential oracle (`tests/DiffOracleTests.c`, 10/10), `StaticModeTests` (113/113), Node WASM instantiation in CI. |
| **Two-Tier Native JIT (x86-64 / ARM64 SSA)** | `jitx64.c`, `jitx64_method.c`, `jitarm64.c`, `jit_regalloc.c`, `vm_jit.c` | **Beta** | Differential parity in `DiffOracleTests`, hot-loop/method JIT tests, UBSan unaligned-write verification on x86-64; ARM64 verified via macOS CI. |
| **Cryptography, Capability Sandbox, Signed ROE & Binary Tooling** | `crypto_custom*.c`, `cap_sandbox.c`, `vm_sanitizer.c`, `sec_workbench.c`, `sec_re.c`, `sec_proto.c` | **Beta** | `testCrypto.aks` KAT vectors, `EcosystemTests` (21/21 covering `AKSBSEC1`/`AKSROE01`, JSONL audit, `SecBin`/`SecAsm`/`SecHttp`/`SecNet`), `FuzzTargets` (`154` compiler/MIR/SecretFlow + `57` `.aksb` payloads). |
| **SPIR-V / Vulkan Offload, E-Graph, Autodiff, AutoPar** | `spirvcodegen.c`, `mlircodegen.c`, `mir_egraph.c`, `mir_autodiff.c`, `mir_offload.c`, `mir_autopar.c` | **Beta** | `StaticModeTests` + Vulkan `llvmpipe` dispatch + inverse solver checks. |
| **Frontier Verification Research Modules** | `zkvm_prover.c`, `time_travel.c`, `choreo.c`, `dbsp_zset.c`, `dp_privacy.c`, `ephemeral_epoch.c`, `hot_upgrade.c`, `fhe_compute.c`, `zk_pq_auth.c`, `dst_sim.c`, `task_teleport.c`, `secret_taint.c`, `cegis_synth.c`, `wcet_verify.c`, `causal_repair.c`, `crdt_fabric.c`, `policy_capsule.c`, `media_provenance.c`, `semantic_bridge.c`, `linear_ledger.c` | **Experimental** | Covered by `StaticModeTests`, `TestNextGenBreakthroughs.aks`, `TestRuntimeSystemsSuite.aks`, `TestSecurityAndMeshSuite.aks`; strictly isolated from Priority 1–3 core compiler/VM stability guarantees. Neither `zkvm_prover.c` nor `fhe_compute.c` has undergone independent cryptographic review (see [`CryptoSecurityAnalysis.md`](CryptoSecurityAnalysis.md)). |

---

## 4. Reporting Security Issues

See [`../SECURITY.md`](../SECURITY.md) for responsible vulnerability disclosure instructions.
