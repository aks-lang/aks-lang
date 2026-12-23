# AKS SecretFlow: Compiler-Enforced Information-Flow Security and Runtime Secret Classification

**Status:** Technical specification and evaluation methodology for AKS `v1.3.1` (component maturity: **Beta** for static taint verification, runtime classification/zeroization, and vault/`SecretAuthFetch`; **Experimental** for constant-time MIR hardening). No independent third-party cryptographic or security audit has been completed.

## 1. Abstract

Accidental disclosure of credentials and sensitive user data—through logging, exception formatting, serialization, indirect callbacks, or misconfigured network calls—remains one of the most frequent application security failures. **AKS SecretFlow** treats confidentiality as a language-level property carried from declaration through compilation and execution. It combines:

1. A flow-sensitive static information-flow verifier (`SEC001`) enforced uniformly before bytecode VM, `--jit=x64`, `compile`, `compile-exe`, and `compile-aot` execution.
2. Runtime string classification (`AKSString.is_secret`), automatic redaction, and `AksCryptoSecureZero()` / `aot_secure_zero()` buffer wiping on owned allocations and grown temporary buffers.
3. Explicit, audited declassification (`SecretDeclassify(val, "literal_reason")`), a CSPRNG XOR-reblinded in-memory vault (`SecretBind`, `SecretVerifyEqual`, `SecretHash`, `SecretDestroy`), and host-scoped TLS authentication (`SecretAuthFetch`).

This paper specifies the model, implementation boundaries, known limitations, and reproducible adversarial test suite.

## 2. Information-Flow Model

SecretFlow enforces a two-point confidentiality lattice:

$$L = \{\text{Public}, \text{Secret}\}, \quad \text{Public} \sqsubseteq \text{Secret}$$

- **Sources:** `@secret` declarations, `Secret`-typed parameters/returns, `SecretBind(...)`, functions returning secret data (including `Secret`-prefixed helpers), and—when `strict_names` is enabled in `SecretVerifyProgram`—identifiers named `secret` or prefixed with `secret_`.
- **Propagation:** Values derived via assignment, arithmetic/concatenation, container literals (`[]`, `{}`, structs, tuples), indexing/member reads, destructuring, `for-in`, slices, JSON/string transforms, recursive function returns, and container mutators (`append`, `set`, `insert`, `unshift`, `push`, `Push`, `MapSet`, `ArraySet`, `extend`, `merge`, `Write`, `Send`, `Extend`, `Merge`, `Update`) join with $\sqcup$ and retain `Secret`.
- **Sinks:** Output, persistence, IPC, execution, exception, and native-boundary operations (`print`, `println`, `LogInfo`, `WriteFile`, `HttpFetch`, `HttpSendRaw`, `DnsResolve`, `SetEnv`, `Evaluate`, `Execute`, `throw`, `FFILoad`, `FFISym`, `FFICall`, `FFIFree`, `RawSyscall`, `InlineAsm`, `perform`). Flowing a `Secret` value into a sink without explicit sanitization or declassification triggers compile-time diagnostic `SEC001`.
- **Fail-Closed Policy:** Missing scope metadata or internal allocation failure during static verification (`cur->alloc_failed`) treats lookups as `Secret` rather than silently allowing flows.

SecretFlow targets **accidental disclosure** and explicit-flow bypasses inside AKS programs. Implicit side channels (CPU timing, cache residency, branch predictors), arbitrary native C code reached via `--allow-ffi` or `asm {}`, and OS-level memory exposure (swap, pagefiles, external crash dumps) are outside the static guarantee.

## 3. Static Taint Verifier Architecture (`src/secret_taint.c`)

`AksSecretVerifyAst()` runs inside `src/compiler_driver.c` prior to backend lowering so every execution mode shares the same compile-time gate:

1. **Function Summaries & Inter-Procedural Tracking:** `CollectFnDecls()` gathers `NFNDECL` declarations (including actor methods and nested functions). Fixed-point summaries record which parameters flow to sinks (`param_sinks`, `extra_param_sink`) or to returns, catching multi-hop reverse-order wrappers and recursive returns.
2. **Flow-Sensitive Control-Flow Merging:** Conditional branches, loops, `match` arms, `try`/`catch`/`finally` blocks, `defer`/`errdefer`, and `select` cases/defaults clone `TaintScope` and merge via `TaintScopeMergeUnion()`. Overwriting a previously tainted variable with a clean literal inside any branch, loop, `try`, `catch`, `defer`, or `select` cannot untaint it.
3. **Sink-Alias & Indirect Call Tracking:** `ExprMayBeSinkAlias()` tracks direct aliases (`let w = WriteFile;`), wrapper functions, anonymous functions, `GetFunction("WriteFile")`, and container-held sinks across `NARRLIT`, `NMAPLIT`, `NSTRUCTINIT`, `NINDEX`, and `NMEMBER`. Assigning a sink into a struct field or indexed slot (`o.f = WriteFile;`) marks the container root as a `sink_alias` so `o.f("x", secret_key)` is blocked. Callback parameters passed tainted arguments are conservatively rejected.
4. **Anti-Shadowing & Conservative Sanitizer Policy:** Direct calls to sanitizers (`SecretVerifyEqual`, `SecretDestroy`, `PolicySeal`), `SecretDeclassify`, and `SecretAuthFetch` only receive special treatment when not shadowed by a user-defined function summary (`SecretFnFindSummary`), a parameter (`TaintIsParamName`), or a lexical binding (`TaintHasBinding`). Unkeyed `SecretHash()` and unimplemented `SecretMac` are **not** in `IsSanitizerFn()`: `SecretHash()` remains `Secret` because an unkeyed hash of low-entropy input enables offline dictionary guessing; intentional disclosure requires `SecretDeclassify(SecretHash(val), "reason")`. Member-call spoofing (such as `S.SecretHash(v)`) is never treated as a sanitizer.
5. **Strict `SecretAuthFetch` Literal Scope Check:** `IsValidAuthFetchCall()` requires 5 or 6 non-spread arguments, no tainted arguments outside slot 2 (the vault handle), a non-empty literal `allowed_host` free of whitespace/control bytes/`@`/`/`/`?`/`#`/`\`/`%`, and—when the URL is a string literal—an `https://` scheme whose parsed authority host matches `allowed_host` case-insensitively with valid IPv6 brackets and no `@`, `\`, or `%`.

## 4. Enforcement Across VM, JIT, AOT, and LSP

| Layer | Implementation | Guarantee |
| :--- | :--- | :--- |
| **Compiler Front-End** | `src/compiler_driver.c`, `src/secret_taint.c` | Identical `SEC001` rejection before VM, `--jit=x64`, `compile`, `compile-exe`, and `compile-aot`. |
| **Language Server (`aksls`)** | `src/lsp.c` | Reports `SEC001` diagnostics and emits concrete `WorkspaceEdit` quick-fixes wrapping flagged identifiers in `SecretDeclassify(<var>, "REVIEW_REASON")` (never auto-inserting `SecretHash()`). |
| **Stack & Register VM** | `src/value.c`, `src/vm_reg.c`, `src/vm_runtime.c`, `src/vm_ops.c`, `src/stdlib_strings_*.c` | Propagates `AKSString.is_secret` across string concatenation, `Substring`, `slice`, `VALSTR[Range]`, `VALSTR[VALINT]`, `split`, `replace`, `trim*`, `lines`, `chars`, `repeat`, `Utf8CharAt`, `lower`, `upper`, `RegexSearch`, `RegexReplace`, `UnicodeNormalize`, and JSON serialization. Redacts prints and recursively redacts uncaught exceptions (`[REDACTED:secret]`). |
| **C99 AOT (`compile-aot`)** | `src/aot.c`, `src/aot_mir.c`, `src/aot_secret.c`, `src/aot_cache.c` | Propagates `is_secret` through AOT concat, `substr`/`Substring`, `slice`, `trim`, `lower`, `split`, `VALSTR[Range]`, `VALSTR[VALINT]`, `JSONStringifyC`/`JsonStringify` (overflow/OOM-safe `aot_jbuf_ensure()`, `\b`/`\f` and non-finite float parity, skipping `$vtable_*`), and `SecretBind`/`SecretVerifyEqual` (preserving embedded NUL lengths via `valtostrptr(sv)->len`). Rejects whitespace-only reasons in `SecretDeclassify`. Redacts uncaught exceptions containing nested secrets via `aot_val_has_secret()` as `[REDACTED:secret]` (matching VM `vm_ops.c`). |
| **Blinded Vault & Auth Fetch** | `src/secret_taint.c`, `src/aot_secret.c`, `src/stdlib_net.c` | Stores bound secrets XOR-blinded under CSPRNG pads (`BCryptGenRandom` / `getrandom` on VM; `SystemFunction036` / `/dev/urandom` on AOT). Enforces constant-time comparison in `SecretVerifyEqual`, BLAKE2b-256 fingerprinting in `SecretHash`, disabled redirects, baked `--allow-net` rules, and header wiping immediately post-send. |

## 5. Declassification Policy

Disclosure across a trust boundary requires explicit programmer intent:

- `SecretDeclassify(val, "literal_reason")` rejects empty, whitespace-only, or non-literal reasons at compile time (`SEC001`). At runtime, both VM (`AksCapTraceEvent`) and AOT (`aot_trace_cap`) emit JSON-escaped audit records when `--trace-caps` or `AKS_CAP_TRACE` is configured.
- `SecretHash(val)` computes a 64-character hex BLAKE2b-256 digest over either a string or a vault handle. Because unkeyed digests allow guessing on low-entropy inputs, `SecretHash(val)` **stays tainted** statically; disclosing a fingerprint requires explicit `SecretDeclassify(SecretHash(val), "reason")`. Keyed pseudonymization should use `hmac_sha256` with a separately protected key, and low-entropy passwords require a memory-hard KDF (Argon2id, scrypt, or PBKDF2).
- `SecretAuthFetch(method, url, vault_handle, header_name, allowed_host [, body])` injects the credential header inside native runtime code without returning plaintext to user variables, rejects insecure schemes, userinfo (`@`), trailing dots, malformed ports (such as `+443`), CRLF injection, and `Host` header overrides, and wipes the header buffer after send.

## 6. Secret Memory Lifecycle & Honest Limitations

Owned secret buffers are zeroed using volatile-pointer loops (`AksCryptoSecureZero()` on VM, `aot_secure_zero()` in AOT):

- `ValFree()` (`src/value.c`) and `valfreefunc()` (`src/aot.c`) wipe `data` across `(size_t)len + 1` bytes (including the NUL terminator, even for empty secret strings) when reference counts reach zero.
- Reallocations in `AksJsonBufEnsure()` and `StrIfyGrow()` zero old buffers before release; `VALSTR[Range]` and `VALSTR[VALINT]` in AOT wipe temporary stack/heap copies (`sub`, `charstr`) after creating the secret result.
- `aot_secret_unblind_copy()` and `SecretAuthFetch` wipe unblinded secret and header buffers immediately after use.

**Known Lifecycle and Platform Limits:**

1. **`SecretDestroy(handle)` scope:** Destroying a vault handle zeroes only the blinded vault slot. It does **not** retroactively erase immutable source/bytecode string literals, earlier user-space string copies, compiler stack frames, or CPU registers.
2. **Windows DNS Rebinding:** On Windows, WinHTTP uses `WINHTTP_ACCESS_TYPE_NO_PROXY` to avoid ambient proxies and disables redirects, but does not expose resolved IP addresses before sending. POSIX OpenSSL checks resolved addresses against private/loopback/link-local ranges for non-literal/non-`localhost` hosts.
3. **FFI / Inline Assembly / Side Channels:** Enabling `PERMFFI` (`--allow-ffi` + `AKS_ALLOW_UNSAFE_FFI=1`) or `asm {}` exits VM/SecretFlow safety guarantees. `mir_pcc_ct.c` constant-time hardening remains **Experimental** and does not formally prove side-channel absence across arbitrary host C compilers.
4. **OS Artifacts:** Swap space, pagefiles, hibernation images, and external kernel crash dumps are outside user-space zeroization guarantees.
5. **Independent Review:** Neither SecretFlow nor the underlying custom crypto primitives have undergone an independent third-party security audit.

## 7. Maturity Classification

Following [`docs/ThreatModel.md`](ThreatModel.md), SecretFlow is intentionally split rather than labeled uniformly `Stable`:

- **Beta:** Static taint verifier (`src/secret_taint.c`, `SEC001`, `aksls` quick-fix), runtime `is_secret` classification/redaction/zeroization, and blinded vault + `SecretAuthFetch`.
- **Experimental:** Constant-time MIR hardening (`src/mir_pcc_ct.c`).

## 8. Reproducible Adversarial Evaluation Methodology

External researchers can reproduce every claim using the following suites:

1. **Core Regression Suite (`tests/TestCoreSecurity.aks`):** Verifies baseline static leak blocking (branches, loops, closures, containers, destructuring, indirect calls, FFI sinks, declassification reason checks, `SecretAuthFetch` literal rules) and runtime lifecycle behavior.
2. **Adversarial Bypass & Differential Suites (`tests/TestSecretFlowAdversarial.aks`, `tests/TestSecretFlowParity.aks`):** `TestSecretFlowAdversarial.aks` covers 54 checks across user-function/variable/parameter shadowing of `PolicySeal`, `SecretHash`, `SecretDeclassify`, `SecretAuthFetch`, and `Secret`-prefixed helpers (`SecretExfil`); raw `SecretHash()` print and return leaks; nested-arg leaks (`SecretBind(LogInfo(secret_key))`); control-flow untaint via `try`/`catch`/`finally`, `defer`/`errdefer`, and `select`; indirect sinks through map/array/struct literals and member assignments; container mutators (`push`, `insert`, `Push`, `MapSet`, `Merge`, `Write`); `SecretAuthFetch` host mismatch, userinfo, backslash, percent-encoding, and IPv6 bracket rejections; empty-secret lifecycle; and identical VM / `--jit=x64` output. `TestSecretFlowParity.aks` isolates runtime checks (no compiler parser dependency) covering string transforms (`trim`, `lower`, `split`, `Substring`, `slice`, Range slice, char index), nested JSON serialization (`JSONStringifyC` and `JsonStringify`), `\b`/`\f`/quote/backslash/newline control escapes, multi-realloc grown buffers (>600 bytes), caught nested secret exceptions, empty secret lifecycle, post-destroy `SecretAuthFetch` denial, and 8 runtime URL/header rejections across VM (`aks run`), x86-64 JIT (`aks run --jit=x64`), and C99 AOT (`aks compile-aot`). Uncaught nested secret exception redaction (`[REDACTED:secret]`, no canary plaintext) is additionally verified across all three backends (`docs/SecretFlowReview.md`).
3. **Realistic Application Demos (all run on VM and AOT with identical stdout):**
   - [`examples/SecretFlowApiAuth.aks`](../examples/SecretFlowApiAuth.aks) — API authentication with vault handles, pre-flight TLS checks, and audited length validation.
   - [`examples/SecretFlowDbConfig.aks`](../examples/SecretFlowDbConfig.aks) — Database credential/DSN handling, redacted JSON taint preservation, explicit length declassification, and rotation checks.
   - [`examples/SecretFlowDataPipeline.aks`](../examples/SecretFlowDataPipeline.aks) — Delimited sensitive record processing, pseudonymization via BLAKE2b-256, and narrowly scoped routing metadata declassification.
4. **Fuzzing (`tests/FuzzTargets.c`):** Exercises 182 compiler/parser/MIR/SecretFlow inputs, 57 malformed `.aksb` payloads, and 81 URL authority cases for crashes, UB, and memory leaks.

### Reproduction Commands

```bash
# Windows (MSVC /W3 /WX)
cmd /c build.bat
.\build\aks.exe run tests\TestCoreSecurity.aks
.\build\aks.exe run tests\TestSecretFlowAdversarial.aks
.\build\aks.exe run --jit=x64 tests\TestSecretFlowAdversarial.aks
.\build\aks.exe run tests\TestSecretFlowParity.aks
.\build\aks.exe run --jit=x64 tests\TestSecretFlowParity.aks
.\build\aks.exe compile-aot tests\TestSecretFlowParity.aks -o sf_parity.exe && .\sf_parity.exe
.\build\aks.exe run examples\SecretFlowApiAuth.aks
.\build\aks.exe run examples\SecretFlowDbConfig.aks
.\build\aks.exe run examples\SecretFlowDataPipeline.aks

# Linux / WSL2 (GCC/Clang -O2 -Wall -Wextra -Werror)
bash build.sh && bash test.sh
./build/aks run tests/TestSecretFlowAdversarial.aks
./build/aks run --jit=x64 tests/TestSecretFlowAdversarial.aks
./build/aks run tests/TestSecretFlowParity.aks
./build/aks run --jit=x64 tests/TestSecretFlowParity.aks
./build/aks compile-aot tests/TestSecretFlowParity.aks -o /tmp/sf_parity && /tmp/sf_parity
```

## 9. Related Documentation

- [`docs/SecretFlow.md`](SecretFlow.md) — Concise developer guide and non-guarantees.
- [`docs/SecretFlowReview.md`](SecretFlowReview.md) — Independent security review packet, fast reproduction commands, and 10 adversarial challenge vectors.
- [`docs/ThreatModel.md`](ThreatModel.md) — Trust boundaries (`B1`–`B5`) and subsystem maturity matrix.
- [`docs/CryptoSecurityAnalysis.md`](CryptoSecurityAnalysis.md) — Cryptographic complexity and review status for experimental modules.
