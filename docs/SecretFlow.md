# AKS SecretFlow Guide

**AKS SecretFlow** keeps secret classification attached to data from declaration through execution, logging, serialization, and boundary crossings.

## What SecretFlow Enforces

| Layer | Mechanism | Code |
| :--- | :--- | :--- |
| **Static (`SEC001`)** | Blocks unsanitized flows into prints, logs, throws, FS/net/env/process sinks, indirect calls, sink aliases, callback params, recursive returns, and FFI/raw sinks (`FFILoad`, `FFISym`, `FFICall`, `FFIFree`, `RawSyscall`, `InlineAsm`). | [secret_taint.c](../src/secret_taint.c) |
| **Editor (`aksls`)** | Emits `SEC001` diagnostics and real `WorkspaceEdit` quick-fixes that wrap flagged identifiers with `SecretHash(<var>)`. | [lsp.c](../src/lsp.c) |
| **Explicit Boundary** | `SecretDeclassify(val, "literal_reason")` requires a non-empty literal reason and logs a JSON-escaped audit event when `--trace-caps` / `AKS_CAP_TRACE` is set. | [stdlib_frontier_ext.c](../src/stdlib_frontier_ext.c), [aot_mir.c](../src/aot_mir.c) |
| **Host-Scoped TLS Auth** | `SecretAuthFetch(method, url, vault_handle, header_name, allowed_host [, body])` requires `https://`, an exact host match, a `SecretBind()` vault handle, valid RFC 7230 header names, no redirects, `--allow-net` enforcement, verified TLS (`WinHttp` on Windows, OpenSSL `SSL_VERIFY_PEER` + `SSL_set1_host` on POSIX), and immediately zeroes header buffers after send. | [stdlib_net.c](../src/stdlib_net.c) |
| **Runtime & Memory** | `AKSString.is_secret` propagates through `+`, `Substring`, `split`, `replace`, `trim*`, `lines`, `chars`, `repeat`, `Utf8CharAt`, `lower`, `upper`, `RegexSearch`, `RegexReplace`, `UnicodeNormalize`, `JSONStringifyC`, and `JsonStringify`. Prints, tuples, and uncaught exceptions (including nested arrays/tuples/structs) redact as `[REDACTED]` / `[REDACTED:secret]`. Owned and grown temporary buffers are wiped with `AksCryptoSecureZero()`. | [value.c](../src/value.c), [stdlib_strings_json.c](../src/stdlib_strings_json.c), [stdlib_strings_ext.c](../src/stdlib_strings_ext.c), [vm_formats.c](../src/vm_formats.c), [vm_ops.c](../src/vm_ops.c) |

## Quick Examples

```aks
// 1. Accidental leaks fail compilation with SEC001
@secret let api_key = "sk-live-example";
// println(api_key); // blocked: SecretTaintError[SEC001]

// 2. Hash safely (64-char BLAKE2b-256 hex, works on strings and vault handles)
println("fingerprint: " + SecretHash(api_key));

// 3. Blinded vault comparison & lifecycle
let vault_h = SecretBind(api_key);
assert(SecretVerifyEqual(vault_h, api_key));
assert(SecretHash(vault_h) == SecretHash(api_key));

// 4. Scoped HTTPS header without putting plaintext into user-space HTTP code
// let resp = SecretAuthFetch("GET", "https://api.example.com/v1/me", handle, "Authorization", "api.example.com");

// 5. Explicit audited declassification when a boundary truly needs plaintext
let hdr = SecretDeclassify(api_key, "tls_auth_header");

assert(SecretDestroy(vault_h));
```

Run the included demo with JSONL audit tracing:

```bash
aks --lockdown --allow-net=api.example.com:443 --trace-caps=secretflow_audit.jsonl run examples/SecretFlowDemo.aks
```

## Explicit Non-Guarantees

SecretFlow prevents accidental disclosure inside AKS code and runtime paths; it does **not** guarantee:
- Isolation inside arbitrary native C libraries reached through `--allow-ffi` or inline `asm {}`.
- Immunity to hardware/timing side channels across arbitrary host C compilers.
- Erasure of OS swap/pagefiles, kernel buffers, or external crash-reporting tools.
- Wiping of every compiler-generated stack slot or CPU register copy.
- Completion of an independent third-party cryptographic audit (see [ThreatModel.md](ThreatModel.md)).
