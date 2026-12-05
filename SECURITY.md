# Security Policy

## Supported Versions

Security fixes are applied to the latest release on the `main` branch (`VERSION`: **1.2.5**).

## Built-in Security & Safety Guarantees

AKS provides layered compile-time and runtime hardening features out of the box:

- **Compiler Static Safety:** Affine borrow checker (`borrowcheck.c`), bounds checking, strict overflow detection (`--strict-overflow`), effect permissions (`effects.c`), and contract assertions (`requires` / `ensures`).
- **Runtime Sanitizers & Fuzzing:** Built-in address and thread sanitizer instrumentation (`--sanitize=address,thread` in `src/vm_sanitizer.c`) plus coverage-guided fuzzing (`aks fuzz`).
- **Capability Sandbox:** Host execution restrictions via `--sandbox`.
- **Supply Chain Integrity:** Built-in CycloneDX 1.4 Software Bill of Materials generation (`aks sbom`) and package lockfile verification (`aks pkg`).
- **Memory Hygiene:** Constant-time comparison (`CryptoTimingSafeEqual`), zeroization helpers (`AksCryptoSecureZero`), and cryptographic primitives implemented in `src/crypto_custom.c` / `src/crypto_custom_ext.c`.

## Reporting a Vulnerability

Please **do not open public GitHub issues** for suspected security vulnerabilities (including memory corruption in the VM/JIT, sandbox escapes, compiler code-execution bugs, or cryptographic defects).

Instead, report vulnerabilities privately via GitHub Security Advisories (**Security -> Advisories -> Report a vulnerability**) on this repository with:
1. Affected version (`aks --version`) and platform/architecture.
2. Minimal `.aks` script, input payload, or compiler flags reproducing the issue.
3. Expected vs. observed behavior and impact assessment.

Maintainers will acknowledge receipt promptly and coordinate remediation before public disclosure.
