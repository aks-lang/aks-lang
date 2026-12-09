# Cryptographic & Verification Subsystem Security Analysis

> [!IMPORTANT]
> Both the ZK-VM trace prover (`src/zkvm_prover.c`) and the BFV Ring-LWE FHE engine (`src/fhe_compute.c`) are **experimental research modules** (`docs/THREAT_MODEL.md`). Neither subsystem has undergone an independent cryptographic audit. Do **not** deploy either module for production confidentiality or zero-knowledge guarantees without independent cryptographic review and parameter hardening.

---

## 1. ZK-VM Execution Prover & Verifier (`AKSZK01`)

- **Implementation:** `src/zkvm_prover.c`, `include/zkvm_prover.h`
- **Classification:** Experimental Fiat-Shamir Merkle execution-integrity commitment log (non-hiding trace openings, **not** a zero-knowledge SNARK/STARK with FRI low-degree testing).

### Verification Complexity Bounds (Separating Correctness vs Performance)

`AksZkVerifyExecProof()` verifies structural integrity and algebraic step consistency, but it is **NOT** $O(1)$ constant-time:

| Phase | Operation | Time Complexity |
| :--- | :--- | :--- |
| Header & geometry validation | Magic (`AKSZK01`), power-of-2 padding check, program digest compare | $O(1)$ |
| Fiat-Shamir challenge & proof binding | Blake2b over commitment roots and boundary rows | $O(1)$ |
| Boundary checks | First (`0`) and last (`raw_steps - 1`) Merkle auth paths + AIR row checks | $O(\log_2 N_{\text{padded}})$ |
| Random query loop | `for (q = 0; q < proof->num_queries; q++)` verifying trace row, next row, and constraint Merkle paths (`VerifyQueryItem`) | **$O(Q \cdot \log_2 N_{\text{padded}})$** |

Where:
- $Q = \text{proof->num\_queries}$ (default $Q = \text{AKS\_ZK\_NUM\_QUERIES} = 16$, yielding $16 + 2 = 18$ total verified trace/boundary queries).
- $N_{\text{padded}} = \text{proof->padded\_steps}$ (next power of two $\ge \text{raw\_steps}$, bounded by $2^{\text{AKS\_ZK\_MAX\_DEPTH}} = 2^{24}$).
- Total Blake2b compression calls in `AksZkVerifyExecProof` scale linearly with $Q \times \text{depth}$ (up to $3 \times (Q + 2) \times \text{depth}$ path hashes plus leaf hashes).

### Proof Layout & Sizes

- `AksZkTraceRow`: `72` bytes (step, fn_id, pc, pc_next, op, flags, sp, 5 Goldilocks $\mathbb{F}_p$ field words).
- `AksZkQuery`: `sizeof(AksZkQuery)` includes `2` trace rows, `depth`, **three** fixed `AKS_ZK_MAX_DEPTH x 32` byte auth paths (`24 * 32 * 3 = 2304` bytes), and `constraint_eval`.
- `AksZkExecProof`: Fixed wire struct embedding `boundary_first`, `boundary_last`, and `AKS_ZK_NUM_QUERIES` (`16`) `AksZkQuery` entries (`> 44 KB` fixed struct size, checked at compile/test time via `sizeof(AksZkExecProof)` in `tests/StaticModeTests.c`).
- Because trace rows are opened directly along queried paths, **witness values along opened steps are NOT hidden** (no zero-knowledge blinding polynomials).
- **Status:** Requires independent cryptographic review of soundness amplification ($Q = 16$ queries over non-FRI AIR constraints) before any formal security claim beyond experimental tamper detection.

---

## 2. BFV Ring-LWE Homomorphic Compute (`src/fhe_compute.c`)

- **Implementation:** `src/fhe_compute.c`, `include/fhe_compute.h`
- **Scheme:** Single-modulus negacyclic NTT BFV over $R_q = \mathbb{Z}_q[x]/(x^N + 1)$ with 3-limb base-$2^{18}$ relinearization.

### Implemented Parameters

| Parameter | Symbol | Implemented Value | Notes |
| :--- | :--- | :--- | :--- |
| Ring dimension | `FHE_RING_N` ($N$) | `1024` | Power of 2 for negacyclic NTT |
| Ciphertext modulus | `FHE_MOD_Q` ($q$) | `9007199254614017` ($2^{53} - 126975$) | $\approx 53.0$ bits, $q \equiv 1 \pmod{2048}$ |
| Plaintext modulus | `FHE_PLAIN_T` ($t$) | `65537` ($F_4$) | $\approx 16.0$ bits, centered signed decoding $[-32768, 32768]$ |
| Secret key | $s$ | Ternary $\{-1, 0, 1\}^N$ | Unbiased rejection sampling via CSPRNG |
| Error distribution | $e$ | Centered binomial $B_2 \in [-2, 2]$ | Standard deviation $\sigma = 1.0$ |
| Relinearization gadget | $B$ | $2^{18}$ across $3$ limbs | Scales `s^2` under $1, 2^{18}, 2^{36}$ |

### Parameter-Security Analysis vs Standard BFV Implementations

Under the **Homomorphic Encryption Security Standard (v1.1)** (*Albrecht et al.*) and standard parameter choices used in **Microsoft SEAL**, **OpenFHE**, and **Lattigo**:

| Library / Standard | Ring Dimension $N$ | Max $\log_2(q)$ for 128-bit Security | Error Distribution | Status vs AKS (`N=1024, log2(q)=53`) |
| :--- | :--- | :--- | :--- | :--- |
| **HomomorphicEncryption.org (128-bit, ternary $s$)** | `1024` | **$\le 27$–$29$ bits** | Ternary + $\sigma \approx 3.19$ | **AKS exceeds $\log_2(q)$ by ~24–26 bits** |
| **Microsoft SEAL / OpenFHE / Lattigo** | `2048` | $\le 54$ bits | Rounded Gaussian ($\sigma \approx 3.2$) | Matches AKS's 53-bit `q`, requires $2\times$ larger $N$ |
| **Microsoft SEAL / OpenFHE / Lattigo** | `4096` | $\le 109$ bits | Rounded Gaussian ($\sigma \approx 3.2$) | Typical minimum for practical multi-depth BFV |
| **AKS (`src/fhe_compute.c` current default)** | **`1024`** | **`53` bits (`FHE_MOD_Q`)** | Centered binomial $B_2$ ($\sigma = 1.0$) | **Prototype ONLY — NOT 128-bit secure** |

> [!WARNING]
> At $N = 1024$ and $\log_2(q) = 53$ with binomial error $\sigma = 1.0$, lattice-reduction attacks (e.g., BKZ dual/primal estimates) place security strictly **below** 128 bits (~60–75 bit research estimate). Do **not** advertise or deploy `FHE_RING_N = 1024, FHE_MOD_Q ~ 2^53` as 128-bit secure or production confidential compute. Moving to production requires raising parameters to at least **$N \ge 2048$** (preferably $N = 4096$ with RNS moduli and $\sigma \approx 3.2$) and independent cryptographic review.

### Noise Growth & Empirical Multiplication Depth

- Encoding scales plaintext $m \in \mathbb{Z}_t$ by $\Delta = \lfloor q / t \rfloor \approx 1.374 \times 10^{11}$. Correct decryption requires total invariant noise $\|e\|_\infty < \frac{q}{2t} \approx 6.87 \times 10^{10}$ ($\approx 35.9$ noise bits).
- **Additive chains (`AksFheAdd` / `AksFheSub`):** Noise grows linearly with add count ($O(k \cdot \|e_0\|_\infty)$), supporting hundreds of chained ciphertext additions cleanly (`StaticModeTests.c` exercises 64 chained additions).
- **Multiplicative depth (`AksFheMul`):** Each BFV ciphertext multiplication amplifies invariant noise by $O(t \cdot \sqrt{N})$ plus 3-limb base-$2^{18}$ relinearization key-switching noise ($O(3 \cdot N \cdot B)$ with $B = 2^{18}$). Because $\log_2(q) = 53$ only leaves ~`35.9` bits above $t = 65537$, and each multiplication consumes roughly `16..20` noise bits, `N=1024, q=53-bit, t=65537` supports **multiplicative depth 1 reliably** (e.g. `(12 + 7) * 5` and dot products of depth-1 terms), whereas **depth 2 (`(a * b) * c`) and depth 3 overflow the ~35.9-bit noise budget** for non-trivial plaintexts (tested explicitly in `tests/StaticModeTests.c`).
- Supporting multiplicative depth $\ge 2$ without noise wrap requires switching to RNS multi-modulus BFV ($\log_2(Q) \ge 109$ bits with $N \ge 4096$) or smaller $t$ plus independent review.

---

## 3. Audit Checklist Status

- [x] Complexities, proof sizes, and query counts documented (`O(Q log N)` verifier).
- [x] BFV parameter-security gap (`N=1024, log2(q)=53` vs 128-bit standard) published openly.
- [x] Additive noise growth and multiplication-depth boundary regression tests in `tests/StaticModeTests.c`.
- [ ] **Open:** Independent third-party cryptographic review of `zkvm_prover.c`, `fhe_compute.c`, and `zk_pq_auth.c`.
