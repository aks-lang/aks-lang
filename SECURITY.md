# Security Policy

## Supported Versions

Security fixes are applied to the latest release on the `main` branch (`VERSION`: **1.2.6**).

## Built-in Security & Verification Architecture

AKS enforces defense-in-depth across static analysis, MIR proof verification, runtime memory protection, and post-quantum / homomorphic cryptography:

- **Static Language & Verification Gates:**
  - Affine borrow checker ([`src/borrowcheck.c`](src/borrowcheck.c)), bounds checks, strict overflow checks (`--strict-overflow`), effect permissions ([`src/effects.c`](src/effects.c)), and `requires` / `ensures` contracts.
  - Zero-Trust MIR safety gate & capability sandbox ([`src/cap_sandbox.c`](src/cap_sandbox.c)) enforcing least-privilege task capability leases (`CapDrop`, `CapMintLease`, `CapEvalIsolated`, `AKS_CAP_*`).
  - Ed25519-signed Proof-Carrying Code (`AKSPCC01`) & constant-time branchless hardening (`AksCtVerifyModule`, `MIRConstantTimeHarden` in [`src/mir_pcc_ct.c`](src/mir_pcc_ct.c)).
  - Information-flow secret taint verifier and CSPRNG XOR-reblinded RAM vault (`SecretVerifyProgram`, `SecretBind`, `SecretVerifyEqual`, `SecretHash`, `SecretDestroy` in [`src/secret_taint.c`](src/secret_taint.c)).
  - Static `@realtime` WCET & zero-allocation verification (`WcetVerifyFn` in [`src/wcet_verify.c`](src/wcet_verify.c)) and linear asset conservation verification (`AssetConservationVerify` in [`src/linear_ledger.c`](src/linear_ledger.c)).
- **Cryptographic Compute, Authentication & Provenance:**
  - Primitives implemented in [`src/crypto_custom.c`](src/crypto_custom.c) and [`src/crypto_custom_ext.c`](src/crypto_custom_ext.c) (BLAKE2b, SHA-256/SHA-3, Ed25519, X25519, XChaCha20-Poly1305, AES-256, Argon2id, constant-time comparisons, and `AksCryptoSecureZero`).
  - Negacyclic Ring-LWE BFV homomorphic encryption ([`src/fhe_compute.c`](src/fhe_compute.c)), RLWE-256 + origin-bound Fiat-Shamir Ed25519 authentication ([`src/zk_pq_auth.c`](src/zk_pq_auth.c)), burn-after-$N$ policy data capsules ([`src/policy_capsule.c`](src/policy_capsule.c)), and `AKSPRV01` verifiable redaction provenance ([`src/media_provenance.c`](src/media_provenance.c)).
- **Runtime Sanitizers, DST & Supply Chain:**
  - Built-in address and thread sanitizer instrumentation (`--sanitize=address,thread` in [`src/vm_sanitizer.c`](src/vm_sanitizer.c)), coverage-guided fuzzing (`aks fuzz`), deterministic chaos fault simulation (`DstSweepChaos`), and CycloneDX 1.4 SBOM export (`aks sbom`).

## Formal Threat Model & Maturity Classification

For trust boundaries (`source`, `.aksb` bytecode, capability sandboxes, crypto/taint, worker mesh), explicit non-goals, and an honest breakdown of **Stable**, **Beta**, and **Experimental** subsystems, see [`docs/THREAT_MODEL.md`](docs/THREAT_MODEL.md).

## Reporting a Vulnerability

Please **do not open public GitHub issues** for suspected security vulnerabilities (including memory corruption in the VM/JIT, sandbox escapes, compiler code-execution bugs, or cryptographic defects).

Instead, report vulnerabilities privately via GitHub Security Advisories (**Security -> Advisories -> Report a vulnerability**) on this repository with:
1. Affected version (`aks --version`) and platform/architecture.
2. Minimal `.aks` script, input payload, or compiler flags reproducing the issue.
3. Expected vs. observed behavior and impact assessment.

Maintainers will acknowledge receipt promptly and coordinate remediation before public disclosure.
