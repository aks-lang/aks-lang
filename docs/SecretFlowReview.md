# AKS SecretFlow Independent Security Review Packet

This document is prepared for external compiler and security engineers reviewing **AKS SecretFlow** (`v1.3.1`). No independent third-party audit has been completed yet. All test suites listed below were authored within the AKS repository and should be treated as baseline regression coverage rather than independent proof.

## 1. Review Scope & Maturity Tiers

| Component | Primary Files | Maturity | In Scope for Review |
| :--- | :--- | :--- | :--- |
| Static taint verifier (`SEC001`) | `src/secret_taint.c`, `include/secret_taint.h`, `src/compiler_driver.c`, `src/lsp.c` | **Beta** | Explicit flow tracking, inter-procedural summaries, sink-alias resolution, anti-shadowing, `SecretDeclassify` literal-reason enforcement, `SecretAuthFetch` scope checks, LSP `WorkspaceEdit` quick-fix |
| Runtime classification & zeroization | `include/value.h`, `src/value.c`, `src/stdlib_strings_json.c`, `src/stdlib_strings_ext.c`, `src/vm_reg.c`, `src/vm_runtime.c`, `src/vm_ops.c`, `src/aot.c`, `src/aot_mir.c`, `src/aot_secret.c`, `src/aot_cache.c` | **Beta** | `is_secret` propagation through strings/JSON/slices/containers, `[REDACTED:secret]` exception parity, NUL-inclusive `AksCryptoSecureZero()` / `aot_secure_zero()`, realloc zeroing in `AksJsonBufEnsure()`/`StrIfyGrow()`/`aot_jbuf_ensure()` |
| Blinded vault & `SecretAuthFetch` | `src/secret_taint.c`, `src/aot_secret.c`, `src/stdlib_net.c`, `src/stdlib_frontier_ext.c`, `src/cap_sandbox.c` | **Beta** | CSPRNG XOR-pad vault, constant-time verify, `SecretHash` taint retention, disabled redirects, baked `--allow-net`, header buffer wiping |
| Constant-time MIR hardening | `src/mir_pcc_ct.c` | **Experimental** | Known non-goal for host-compiler side-channel proofs |

**Out of scope / frozen:** `ZK-VM`, `FHE`, distributed task teleportation, arbitrary C libraries behind `--allow-ffi` (`PERMFFI`), `asm {}`, OS swap/pagefiles, and external crash-reporting tools.

## 2. Fast Reproducible Commands (No Full-Suite Timeout)

Reviewers can build only `build/aks` (instead of all C test binaries) and run the SecretFlow verification matrix quickly:

```bash
# Linux / macOS (POSIX)
bash build.sh
./build/aks run tests/TestCoreSecurity.aks
./build/aks run tests/TestSecretFlowAdversarial.aks
./build/aks run --jit=x64 tests/TestSecretFlowAdversarial.aks
./build/aks run tests/TestSecretFlowParity.aks
./build/aks run --jit=x64 tests/TestSecretFlowParity.aks
./build/aks compile-aot tests/TestSecretFlowParity.aks -o /tmp/sf_parity && /tmp/sf_parity

# Verify uncaught nested secret exception redaction (exit != 0, no plaintext leaked)
# Uses SecretProtectVal() to exercise runtime redaction past compile-time SEC001.
printf 'let s = SecretProtectVal("canary_991"); throw { "leak": [s] };\n' > /tmp/sf_exc.aks
./build/aks run /tmp/sf_exc.aks 2>&1 | grep -F '[REDACTED:secret]'
./build/aks run --jit=x64 /tmp/sf_exc.aks 2>&1 | grep -F '[REDACTED:secret]'
./build/aks compile-aot /tmp/sf_exc.aks -o /tmp/sf_exc && /tmp/sf_exc 2>&1 | grep -F '[REDACTED:secret]'
```

On Windows (MSVC `/W3 /WX`): run `build.bat` (or compile only `aks.exe` / `aksls.exe`) and execute the same `.aks` files with `.\build\aks.exe`.

## 3. Core Invariants to Challenge

1. **No implicit disclosure via `SecretHash()`:** Unkeyed BLAKE2b-256 remains tainted statically so low-entropy secrets cannot be exposed without explicit `SecretDeclassify(SecretHash(x), "reason")`. `aksls` defaults its `SEC001` quick-fix to `SecretDeclassify(<var>, "REVIEW_REASON")`, never `SecretHash()`.
2. **No bypass via shadowing or naming:** User-defined functions (including `Secret*`-prefixed names), local variables, closures, or parameters named `SecretHash`, `PolicySeal`, `SecretDeclassify`, or `SecretAuthFetch` cannot skip argument/sink checks or suppress taint.
3. **Control-flow monotonicity:** `try`/`catch`/`finally`, `if`/`else`, loops, `match`, `defer`/`errdefer`, and `select` merge scopes via union so clean overwrites cannot untaint previously tainted variables.
4. **Indirect sink resolution:** Sinks stored in arrays, maps, structs, struct fields, indexed slots, wrapper functions, anonymous functions, or `GetFunction(...)` still trigger `SEC001` when given tainted data.
5. **Cross-backend runtime parity:** `VM`, `--jit=x64`, and C99 `AOT` preserve `is_secret` across string transforms, nested JSON (including `\b`, `\f`, `\n`, `\r`, `\t`, `"`, `\`, and multi-realloc grown buffers), caught nested exceptions, and `[REDACTED:secret]` uncaught exception output.
6. **Memory wiping:** Owned secret string buffers are wiped across `(size_t)len + 1` bytes on free; temporary grown JSON buffers and AOT slice/index temp buffers are zeroed before release.
7. **Vault & fetch boundaries:** `SecretBind`/`SecretVerifyEqual` honor `VALSTR->len` (preserving embedded NULs); `SecretDeclassify` rejects empty and whitespace-only reasons across both static and runtime layers (VM and AOT); `SecretAuthFetch` enforces `https://`, literal host match, disabled redirects, and header zeroing after send.

## 4. Ten Adversarial Challenge Vectors for External Reviewers

1. **Multi-step indirect call evasion:** Store a sink or taint-laundering helper across two hops of closures, module namespaces, or `for-in` iteration over function arrays.
2. **Compound mutation / aliasing:** Mutate a container through an alias or method name outside the mutator whitelist in `src/secret_taint.c` and print the original binding.
3. **Parser / AST desugaring gaps:** Test syntactic forms (default params, optional chaining, spread args, tuple destructuring, async/await, effect handlers, macros, comptime) for dropped taint edges.
4. **Static vs runtime `SecretAuthFetch` drift:** Supply dynamically assembled URLs, mixed-case/punycode/IPv6/decimal-IP hosts, duplicate headers, or redirects.
5. **AOT JSON edge cases:** Test deeply nested (>32 levels), cyclic containers, `NaN`/`Inf`, `$vtable_*` structs, embedded NUL bytes, and forced OOM during `aot_jbuf_ensure()`.
6. **Exception & stack-trace leaks:** Throw nested containers containing secrets deeper than 64 stack slots or 512 traversal steps, or embed secret strings in caught/rethrown chains.
7. **String interning & copy persistence:** Measure where immutable literals, interned public-to-secret conversions, register spills, and `SecretDestroy()` leave recoverable plaintext copies in process memory.
8. **Low-entropy fingerprinting:** Test whether any diagnostic, demo, or stdlib helper still treats unkeyed `SecretHash()` as safe to disclose without explicit declassification.
9. **Concurrency & races:** Share vault handles or secret strings across concurrent `spawn` tasks and verify locking/re-blinding/refcount teardown under TSan/ASan.
10. **Fuzzing beyond the built-in corpus:** Feed coverage-guided libFuzzer/AFL++ mutations into `AksSecretVerifyProgram()`, `JSONStringifyC`, and `.aksb` loaders.

## 5. Known Limitations & Planned Follow-Up

- **Keyed vault-backed MAC (`SecretMac`):** Currently not implemented as a runtime builtin (and removed from the static sanitizer whitelist so nothing unimplemented is trusted). Applications needing keyed pseudonymization should use `hmac_sha256` with a separately protected key; password hashing requires Argon2id, scrypt, or PBKDF2.
- **Copy erasure:** `SecretDestroy()` zeroes only the blinded vault slot; original source literals, prior string copies, stack frames, and CPU registers may persist.
- **Windows WinHTTP DNS inspection:** Uses `WINHTTP_ACCESS_TYPE_NO_PROXY` and disables redirects, but does not expose resolved IP addresses before send.
- **Traversal bound in `aot_val_has_secret()` / `vm_ops.c`:** Bounded at 64 stack slots and 512 steps to guarantee termination; graphs exceeding that bound should be treated as a known DoS/redaction review target.
- **Third-party audit:** Pending. Security reports should follow [`../SECURITY.md`](../SECURITY.md).
