# AKS SecretFlow Guide

**AKS SecretFlow** keeps secret classification attached to data from declaration through execution, logging, serialization, and boundary crossings.

## What SecretFlow Enforces

| Layer | Mechanism | Code |
| :--- | :--- | :--- |
| **Static (`SEC001`)** | Blocks unsanitized flows into prints, logs, throws, FS/net/env/process sinks, indirect calls, sink aliases, callback params, recursive returns, and FFI/raw sinks (`FFILoad`, `FFISym`, `FFICall`, `FFIFree`, `RawSyscall`, `InlineAsm`). | [secret_taint.c](../src/secret_taint.c) |
| **Editor (`aksls`)** | Emits `SEC001` diagnostics and real `WorkspaceEdit` quick-fixes that wrap flagged identifiers with `SecretDeclassify(<var>, "REVIEW_REASON")` (never auto-inserting `SecretHash()`). | [lsp.c](../src/lsp.c) |
| **Explicit Boundary** | `SecretDeclassify(val, "literal_reason")` requires a non-empty, non-whitespace literal reason (enforced statically and at runtime in VM and AOT) and logs a JSON-escaped audit event when `--trace-caps` / `AKS_CAP_TRACE` is set. Unkeyed `SecretHash()` remains tainted until explicitly declassified. | [stdlib_frontier_ext.c](../src/stdlib_frontier_ext.c), [aot_mir.c](../src/aot_mir.c) |
| **Host-Scoped TLS Auth** | `SecretAuthFetch(method, url, vault_handle, header_name, allowed_host [, body])` requires `https://`, strict ASCII hostname/port parsing (rejects `@` userinfo, `\`, `%`, trailing dots, and junk ports), exact `allowed_host` match, a `SecretBind()` vault handle, valid RFC 7230 header names, disabled redirects (`WINHTTP_DISABLE_REDIRECTS` on Windows, non-following HTTP/1.1 on POSIX), baked per-host/port `--allow-net` enforcement across both VM and AOT, `WINHTTP_ACCESS_TYPE_NO_PROXY` on Windows, verified TLS (`WinHttp` on Windows, OpenSSL `SSL_VERIFY_PEER` + `SSL_set1_host` on POSIX), dual-stack `addrinfo` fallback with POSIX private/loopback/link-local DNS resolution blocking for non-literal/non-`localhost` hostnames, and immediate header buffer wiping after send. | [stdlib_net.c](../src/stdlib_net.c), [aot_mir.c](../src/aot_mir.c), [cap_sandbox.c](../src/cap_sandbox.c) |
| **Runtime & Memory** | `AKSString.is_secret` propagates through `+`, `Substring`, `split`, `replace`, `trim*`, `lines`, `chars`, `repeat`, `Utf8CharAt`, `lower`, `upper`, `RegexSearch`, `RegexReplace`, `UnicodeNormalize`, `JSONStringifyC`, and `JsonStringify`. Prints, tuples, and uncaught exceptions (including nested arrays/tuples/structs) redact as `[REDACTED]` / `[REDACTED:secret]`. Owned and grown temporary buffers are wiped with `AksCryptoSecureZero()`. | [value.c](../src/value.c), [stdlib_strings_json.c](../src/stdlib_strings_json.c), [stdlib_strings_ext.c](../src/stdlib_strings_ext.c), [vm_formats.c](../src/vm_formats.c), [vm_ops.c](../src/vm_ops.c) |

## Quick Examples

```aks
// 1. Accidental leaks fail compilation with SEC001
@secret let api_key = "sk-live-example";
// println(api_key); // blocked: SecretTaintError[SEC001]

// 2. Non-reversible fingerprint stays tainted until explicitly declassified
//    (64-char BLAKE2b-256 hex, NOT password hashing; use hmac_sha256 with a protected
//    key for keyed pseudonymization or Argon2id/scrypt/PBKDF2 for low-entropy passwords)
println("fingerprint: " + SecretDeclassify(SecretHash(api_key), "fingerprint_audit"));

// 3. Blinded vault comparison & lifecycle
let vault_h = SecretBind(api_key);
assert(SecretVerifyEqual(vault_h, api_key));
assert(SecretHash(vault_h) == SecretHash(api_key));

// 4. Scoped HTTPS header without putting plaintext into user-space HTTP code
// let resp = SecretAuthFetch("GET", "https://api.example.com/v1/me", vault_h, "Authorization", "api.example.com");

// 5. Explicit audited declassification scoped to the minimum needed operation
let scoped = SecretDeclassify(api_key, "header_len_check");
println("header len: " + str(Length("Bearer " + scoped)));

// Destroys and zeroes the vault slot only (original literal/stack copies may persist)
assert(SecretDestroy(vault_h));
```

Run the included demo with JSONL audit tracing:

```bash
aks --lockdown --allow-net=api.example.com:443 --trace-caps=secretflow_audit.jsonl run examples/SecretFlowDemo.aks
```

## Explicit Non-Guarantees

SecretFlow prevents accidental disclosure inside AKS code and runtime paths; it does **not** guarantee:
- Password-stretching resistance from `SecretHash()` (BLAKE2b-256 is a fast hash/fingerprint, not a password KDF like Argon2id, scrypt, or PBKDF2).
- Complete proof that every copy of an original secret (immutable source/bytecode literals, prior string variables, compiler-generated stack slots, or CPU registers) is erased when `SecretDestroy()` wipes a vault slot.
- Complete OS-level DNS-rebinding IP inspection on Windows WinHTTP (WinHTTP uses `WINHTTP_ACCESS_TYPE_NO_PROXY` to avoid ambient proxies, but does not expose the resolved IP before send).
- Isolation inside arbitrary native C libraries reached through `--allow-ffi` or inline `asm {}`.
- Immunity to hardware/timing side channels across arbitrary host C compilers.
- Erasure of OS swap/pagefiles, kernel buffers, or external crash-reporting tools.
- Completion of an independent third-party cryptographic audit (see [ThreatModel.md](ThreatModel.md) and [SecretFlowReview.md](SecretFlowReview.md)).
