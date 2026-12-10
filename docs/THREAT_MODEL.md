# AKS Threat Model & Subsystem Maturity Matrix

This document defines the explicit trust boundaries, attacker models, guarantees, and non-goals of **AKS (`aks-lang`)**, alongside an honest maturity classification of every subsystem in the codebase.

---

## 1. Trust Boundaries

| Boundary | Trusted Inputs / Components | Untrusted Inputs | Enforcement & Guarantees | Non-Goals / Escape Hatches |
| :--- | :--- | :--- | :--- | :--- |
| **B1. Source Compiler (`aks check`, `aks build`, `aks run`)** | Host OS, filesystem permissions on compiler binary and stdlib prelude. | Arbitrary `.aks` source files, malformed syntax, deeply nested expressions, type recursion. | Lexer/parser/typechecker/borrowchecker reject malformed or ill-typed programs cleanly without memory corruption or leaks (verified under ASan + UBSan + libFuzzer targets in `tests/FuzzTargets.c`). | Compiling untrusted code **does not** sandbox `comptime` unless sandbox/capability restrictions are active; compiling a valid `.aks` program and running it without capability restrictions executes with the invoking user's OS privileges. |
| **B2. Precompiled Bytecode (`aks run-bin <.aksb>`)** | Bytecode signed/emitted by a trusted compiler pipeline (`AKSPCC01` / Ed25519 signature when PCC verification is enforced). | Corrupted or craftily mutated `.aksb` files (`magic`, varints, instruction operands, constant indices). | `VMLoad()` (`src/vm_loader.c`) validates headers, version compatibility, string/function bounds, and rejects malformed chunks cleanly. Running untrusted raw bytecode **without** Ed25519 PCC/MIR verification is outside the trusted execution boundary. | Unsigned `.aksb` bytecode bypasses AST-level borrow/secret-taint checks unless verified through `aks pcc-verify` or `aks run` from source. |
| **B3. Capability & Sandbox Execution (`--sandbox`, `Cap*`, `--cap`)** | Host runtime & capability policy (`CAP_NONE`, `PERMIO`, `PERMNET`, `PERMENV`, `PERMEXEC`, `PERMFFI`). | Confined script tasks, nested `CapEvalIsolated` evals, `--sanitize=address,thread` targets. | `src/cap_sandbox.c` & `src/vm_runtime.c` enforce allowlists for FS, network, env, subprocesses, and FFI dispatch (`AKS_CAP_*`). Disallowed builtins raise capability exceptions before OS syscalls execute. | Enabling `PERMFFI` + `AKS_ALLOW_UNSAFE_FFI=1` or inline `asm { ... }` intentionally grants arbitrary native process memory access and exits VM safety guarantees. |
| **B4. Cryptographic Primitives & Secret Taint Vault** | Host OS CSPRNG (`BCryptGenRandom` / `getrandom`), `crypto_custom*.c`, `secret_taint.c`, `mir_pcc_ct.c`. | Caller-supplied keys, ciphertexts, signatures, and `secret`-tainted variables. | Compile-time AST information-flow verifier (`src/secret_taint.c`) rejects `secret` flow into `print`, filesystem/network sinks, secret-dependent branches/array indices, and unsanitized returns. Runtime buffers zeroized via `AksCryptoSecureZero()`. | C11 compiler codegen outside `aks ct-verify --harden` does not provide formal hardware-level side-channel immunity across arbitrary host C compilers; side-channel claims for VM execution are architectural/best-effort unless lowered through branchless MIR checks. |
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
| **Typechecker, Ownership & Regions** | `typer.c`, `inferexpr.c`, `borrowcheck.c`, `shapes.c`, `effects.c`, `verifier.c` | **Stable** | `BorrowCheckerTests` (26/26), `TypeSystemTests` (7/7), conformance negative compile-fail tests under ASan+UBSan+LSan. |
| **Stack & Register Bytecode VM + ARC/Cycle GC** | `vm.c`, `vm_ops.c`, `vm_reg.c`, `vm_tasks.c`, `vm_runtime.c`, `value.c` | **Stable** | Differential VM tests, `TestSanitizers.aks` (mutex/channel contention), 0-leak tracking (`gActiveStrs`/`gactivearrs`/`gactivestructs`) + ASan/UBSan. |
| **Standard Library & Developer CLI/LSP/DAP/Fmt/Lint** | `stdlib_*.c`, `lsp.c`, `dap.c`, `aksfmt.c`, `akslint.c`, `pkg.c`, `pkg_bundle.c` | **Stable** | `StdlibTests` (6/6), `EcosystemTests` (9/9), `TestProtocols`, LSP/DAP suites, package signing & extraction confinement tests. |
| **Static Backends (C99 AOT, LLVM IR, WASM, NoStd)** | `aot.c`, `aot_mir.c`, `staticcodegen.c`, `wasmcodegen.c`, `nostdcodegen.c` | **Beta** | Cross-backend differential oracle (`tests/DiffOracleTests.c`), `StaticModeTests` (103 checks), Node WASM instantiation in CI. |
| **Two-Tier Native JIT (x86-64 / ARM64 SSA)** | `jitx64.c`, `jitx64_method.c`, `jitarm64.c`, `jit_regalloc.c`, `vm_jit.c` | **Beta** | Hot-loop/method JIT tests, UBSan unaligned-write verification on x86-64; ARM64 verified via macOS CI. |
| **Custom Cryptography, TLS & Capability Sandbox** | `crypto_custom*.c`, `cap_sandbox.c`, `vm_sanitizer.c` | **Beta** | `testCrypto.aks` KAT vectors, security/negative capability tests, CSPRNG Ed25519 PCC signing (`src/mir_pcc_ct.c`). |
| **SPIR-V / Vulkan Offload, E-Graph, Autodiff, AutoPar** | `spirvcodegen.c`, `mlircodegen.c`, `mir_egraph.c`, `mir_autodiff.c`, `mir_offload.c`, `mir_autopar.c` | **Beta** | `StaticModeTests` + Vulkan `llvmpipe` dispatch + inverse solver checks. |
| **Frontier Verification Research Modules** | `zkvm_prover.c`, `time_travel.c`, `choreo.c`, `dbsp_zset.c`, `dp_privacy.c`, `ephemeral_epoch.c`, `hot_upgrade.c`, `fhe_compute.c`, `zk_pq_auth.c`, `dst_sim.c`, `task_teleport.c`, `secret_taint.c`, `cegis_synth.c`, `wcet_verify.c`, `causal_repair.c`, `crdt_fabric.c`, `policy_capsule.c`, `media_provenance.c`, `semantic_bridge.c`, `linear_ledger.c` | **Experimental** | Covered by `StaticModeTests`, `TestNextGenBreakthroughs.aks`, `TestRuntimeSystemsSuite.aks`, `TestSecurityAndMeshSuite.aks`; research prototypes under ongoing formalization and hardening. Neither `zkvm_prover.c` nor `fhe_compute.c` has undergone independent cryptographic review (see [`CRYPTO_SECURITY_ANALYSIS.md`](CRYPTO_SECURITY_ANALYSIS.md)). |

---

## 4. Reporting Security Issues

See [`../SECURITY.md`](../SECURITY.md) for responsible vulnerability disclosure instructions.
