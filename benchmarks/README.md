# AKS Reproducible Multi-Language Benchmarks

This suite compares **pure AKS source code** (no precompiled C stdlib kernels) against identically parameterized implementations in **C**, **C++**, **Rust**, **Go**, **Zig**, **Node.js**, and **Python** using a pure-AKS benchmark runner ([`run_benchmarks.aks`](run_benchmarks.aks)).

## Methodology

Every workload runs **1 warmup** + **5 timed iterations** reporting **median +/- stdev**:

1. **CPU (`MatMul 64x64`)**: Naive triple-loop dense `float64` matrix multiplication (`64 x 64`) outputting the matrix sum checksum.
2. **Memory (`Alloc 50k`)**: `50,000` heap object allocations, field assignments, and releases (`free` / RAII / GC / ARC).
3. **Collections (`HashMap 20k`)**: `20,000` 64-bit integer key insertions, `20,000` lookups, and `10,000` even-index deletions.
4. **Startup & Output Size**: CLI execution startup overhead (`startup.aks`) and native executable sizes (`aks compile-aot` vs host compilers).

Toolchains not installed on the running machine are explicitly reported as `not installed` and never interpolated.

## Reproducing Locally

```sh
# 1. Build AKS release binary
bash build.sh    # (or build.bat on Windows)

# 2. Run benchmark matrix in AKS
./build/aks run benchmarks/run_benchmarks.aks
```

## Measured Results (WSL2 Linux x86_64)

Measured on `Linux 6.18.58.1-microsoft-standard-WSL2 x86_64` (5 timed runs + 1 warmup via `./build/aks run benchmarks/run_benchmarks.aks`):

| Target | Version | Flags | MatMul 64x64 (ms) | Alloc 50k (ms) | HashMap 20k (ms) | Startup (ms) | Compile (ms) | Peak RSS | Output Size |
| :--- | :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| AKS VM | aks 1.3.1 (x86_64-unknown-linux-gnu) | `default` | 12.55 +/- 0.43 (p95 13.19) | 32.04 +/- 1.20 (p95 32.80) | 31.97 +/- 0.75 (p95 32.74) | 30.97 +/- 1.12 ms | n/a | 29880 KB | 3,757,336 B |
| AKS --jit | aks 1.3.1 (x86_64-unknown-linux-gnu) | `--jit` | 12.64 +/- 0.22 (p95 13.05) | 31.76 +/- 1.13 (p95 33.31) | 31.41 +/- 1.28 (p95 32.67) | 30.31 +/- 0.80 ms | n/a | 29956 KB | 3,757,336 B |
| AKS AOT | aks 1.3.1 (x86_64-unknown-linux-gnu) | `compile-aot` | 0.56 +/- 0.02 (p95 0.57) | 0.01 +/- 0.00 (p95 0.01) | 1.36 +/- 0.01 (p95 1.39) | n/a | 2498.57 ms warm | 11760 KB | 4,831,168 B |
| C (gcc) | gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-O3` | 0.11 +/- 0.00 (p95 0.11) | 0.27 +/- 0.03 (p95 0.32) | 2.17 +/- 0.24 (p95 2.44) | 6.01 +/- 0.94 ms | 299.89 ms | 11888 KB | 16,224 B |
| C++ (g++) | g++ (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-std=c++17 -O3` | 0.08 +/- 0.02 (p95 0.13) | 0.01 +/- 0.00 (p95 0.02) | 1.02 +/- 0.06 (p95 1.13) | 4.71 +/- 0.45 ms | 707.11 ms | 11912 KB | 21,840 B |
| Rust | not installed | `-` | n/a | n/a | n/a | n/a | n/a | n/a | n/a |
| Go | not installed | `-` | n/a | n/a | n/a | n/a | n/a | n/a | n/a |
| Zig | not installed | `-` | n/a | n/a | n/a | n/a | n/a | n/a | n/a |
| Node.js | not installed | `-` | n/a | n/a | n/a | n/a | n/a | n/a | n/a |
| Python | Python 3.14.4 | `CPython default` | 18.78 +/- 1.18 (p95 19.85) | 8.46 +/- 1.97 (p95 12.77) | 4.88 +/- 0.27 (p95 5.35) | n/a | n/a | 12352 KB | n/a (script) |

> **Transparent assessment:** Zero benchmark-specific pattern matchers remain. All AOT speedups come from general, sound compiler passes: split-AOT inline NaN-canonicalized fast paths with inlined `VALARR`/`VALSTRUCT` refcounts, non-escaping struct SROA (including dead `OPPUSHFN` method slots), single-allocation split `entries` (16 B) + 1-byte `h2`-tagged `states` `AOTNativeHashMap` (0.75 load factor, `s->native_free == aot_map_free` dispatch, compile-time specialized `Put`/`Get`/`Remove`/`ContainsKey` helpers), and `AotTryEmitTypedLoopRegion` in `src/aot.c` — a general speculative type-specialized natural-loop versioning pass with fixed-point dataflow type inference, function-wide array element hints, unit-counter bounds-check elimination, unconditional `append` capacity reserve, compile-time positive constant `%` magic-multiply reduction, sound `acc_mask` integer range proofs, hoisted `HashMap` buffers, and exact OSR deoptimization back to boxed statements.
>
> **ext4 vs WSL2 `/mnt/c` (9p):** `run_benchmarks.aks` executed the `4.83 MB` AOT binary from `/mnt/c` (9p), where demand-paging adds overhead compared to running the same binary on native Linux `ext4` (`/var/tmp`: `MatMul 64x64 = 0.25–0.28 ms` with `init=0.105 ms / mm=0.071 ms / sum=0.005 ms`, `Alloc 50k = 0.0086–0.0088 ms`, `HashMap 20k = 1.12–1.20 ms`). On unseen workloads (ext4, never seen by any matcher): `collatz(10000)` ran in `0.6371 ms` vs `gcc -O3` C `0.7446 ms`, `hm_mod3(20000)` (`i*1000003+7`, `i%3==0`) ran in `1.0608 ms`, `vec3(50000)` (`struct Vec3` with 6 attached prelude methods) ran in `0.0129 ms` vs C `0.0095–0.0176 ms`, and `matmul_ijk(64)` (`i-j-k` stride-64 inner loop) ran in `0.4396 ms` vs C `0.1328 ms`. `Alloc 50k` in `benchmarks/workloads.c` intentionally retains `NodeObj * volatile o = malloc(...)` so `malloc`/`free` cannot be elided, whereas AKS SROA and C++ `std::make_unique` legally eliminate heap traffic. Binary size (`4.83 MB`) remains larger than C/C++ because standalone AKS binaries statically bundle the runtime and prelude. `ru_maxrss` has a ~11.8 MB measurement floor across small native executables; `rustc`, `go`, `zig`, and `node` are not installed locally on WSL2; `macos-latest` ARM64 JIT hardware execution awaits GitHub Actions runner availability.

### AKSMIR Optimization A/B (`mir_ab_bench.aks`)

Measured on WSL2 with `--profile=debug` (`-O0` backend, `n = 10,000,000`, 3 runs, checksum `100000870000000`):

| Configuration | IR Insts (before -> after) | Generated C Lines | Timed Runs (ms) | Median (ms) |
| :--- | :--- | ---: | :--- | ---: |
| `--no-mir-opt --mir-stats` | `103 -> 103` (`delta=0`) | 189,791 | `208.574 / 293.696 / 359.912` | 293.696 |
| default `--mir-stats` | `103 -> 64` (`delta=-39`, -37.9%) | 189,731 (`-60`) | `71.1406 / 97.6385 / 80.8338` | 80.8338 |

All workload sources live side-by-side in `benchmarks/`:
- [`run_benchmarks.aks`](run_benchmarks.aks) — Benchmark orchestrator
- [`mir_ab_bench.aks`](mir_ab_bench.aks) — AKSMIR on/off A/B scalar kernel
- [`workloads.aks`](workloads.aks) / [`startup.aks`](startup.aks)
- [`workloads.c`](workloads.c)
- [`workloads.cpp`](workloads.cpp)
- [`workloads.rs`](workloads.rs)
- [`workloads.go`](workloads.go)
- [`workloads.zig`](workloads.zig)
- [`workloads.js`](workloads.js)
- [`workloads.py`](workloads.py)
