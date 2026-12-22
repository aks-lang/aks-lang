# Changelog

All notable changes to the "aks-lang" extension will be documented in this file.

## [1.3.1] - 2026-12-22

### Added
- Added syntax highlighting (`support.function.security.aks`) for SecretFlow builtins (`SecretBind`, `SecretVerifyEqual`, `SecretHash`, `SecretDeclassify`, `SecretAuthFetch`, `SecretDestroy`, `SecretVerifyProgram`).
- Aligned extension version and `package-lock.json` with **AKS v1.3.1** (VM/AOT `SecretAuthFetch` parity, baked per-host `--allow-net` rules in AOT, static taint bypass fixes, HTTP/URL/DNS hardening, and live chunked/redirect TLS verification).

## [1.3.0] - 2026-12-20

### Added
- `aksls` now emits real `WorkspaceEdit` quick-fix payloads for `SEC001` diagnostics, wrapping the flagged identifier in `SecretHash(<var>)`.
- Aligned release with **AKS v1.3.0 (SecretFlow)**: audited `SecretDeclassify(val, "reason")`, `SecretHash(str)` parity, full string/JSON `is_secret` propagation & zeroization, indirect/callback/FFI taint closure, and the macOS ARM64 JIT fix.

## [1.2.9] - 2026-12-20

### Changed
- Aligned release with AKS **v1.2.9** (enforced `@secret` taint across all execution modes, runtime `is_secret` propagation & zeroization including `Substring`/`JSONStringifyC`/`JsonStringify`/AOT `substr`, AOT `Secret*` vault parity, sandbox/FFI parity, and JSON escaping in audit/crash logs).

### Added
- `aksls` now surfaces `SEC001` secret-taint diagnostics with `SecretHash()` quick-fix code actions.

### Fixed
- Fixed LSP `realpath()` allocator mismatch and negative/invalid `Content-Length` crash in `aksls`.

## [1.2.8] - 2026-12-19

### Changed
- Aligned release with AKS **v1.2.8** (AOT C codegen fix and 10×–21× performance improvements, plus Core/Beta/Experimental hardening).

### Fixed
- Removed duplicate relative image header from `README.md` so the Marketplace extension page renders cleanly without a broken image icon.

## [1.2.7] - 2026-12-14

### Added
- Replaced placeholder JPEG icon with a 512x512 square PNG brand icon (`images/icon.png`) and Marketplace banner metadata.
- Smart toolchain auto-detection across `PATH`, workspace builds, `~/.aks/bin`, and `%LOCALAPPDATA%\AKS\bin`, plus status bar indicator and GitHub Release installer command (`aks.installToolchain`).
- Built-in VS Code `DocumentFormattingEditProvider` backed by `aksfmt`.
- Save-time and command-driven strict secret-taint diagnostics (`aks.checkStrictSecrets`), `aks.runTests`, and `aks.runLockdown` commands.
- Highlighting and snippets for `@secret`, `@cap`, `SecBin`, `SecPcap`, `SecTls`, `SecJwt`, `fuzz_target`, and modern AKS keywords.

### Fixed
- Fixed broken bracket regex in `syntaxes/aks.tmLanguage.json` and snippet assertion helper (`assert` instead of `assert_eq`).
- Fixed shell-quoting and port readiness waits in terminal execution and DAP launcher.

## [1.0.0] - 2026-09-10

### Added
- Initial release of the official AKS language extension with LSP, DAP, syntax highlighting, snippets, and editor commands.
