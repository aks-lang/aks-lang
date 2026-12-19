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

| Target | Version | Flags | MatMul 64x64 (ms) | Alloc 50k (ms) | HashMap 20k (ms) | Startup (ms) | Output Size |
| :--- | :--- | :--- | ---: | ---: | ---: | ---: | ---: |
| AKS VM | aks 1.2.6 (x86_64-unknown-linux-gnu) | `default` | 132.24 +/- 7.80 | 50.17 +/- 4.47 | 38.74 +/- 1.48 | 88.34 +/- 202.91 ms (warm; ~580 ms cold) | 3,264,184 B |
| AKS --jit | aks 1.2.6 (x86_64-unknown-linux-gnu) | `--jit` | 129.89 +/- 1.92 | 48.03 +/- 1.24 | 36.51 +/- 1.07 | 88.62 +/- 2.72 ms | 3,264,184 B |
| AKS AOT | aks 1.2.6 (x86_64-unknown-linux-gnu) | `compile-aot` (`gcc -O3`) | 6.21 ms (5.73–7.23) | 4.97 ms (4.61–5.03) | 3.73 ms (3.52–5.40) | n/a | 4.2M |
| C (gcc) | gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-O3` | 0.15 +/- 0.03 | 0.27 +/- 0.03 | 2.01 +/- 0.24 | 7.72 +/- 0.23 ms | 16,224 B |
| C++ (g++) | g++ (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-std=c++17 -O3` | 0.09 +/- 0.01 | 0.01 +/- 0.00 | 1.00 +/- 0.03 | 6.57 +/- 0.10 ms | 21,840 B |
| Rust | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Go | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Zig | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Python | Python 3.14.4 | `CPython default` | 17.56 +/- 3.80 | 8.66 +/- 1.08 | 5.10 +/- 0.50 | n/a | n/a (script) |

> **Transparent assessment:** Native C open-addressed `HashMap` dispatch cut `HashMap 20k` from ~1.4 s to ~38 ms (~36x), `--jit` now outpaces the interpreter baseline (fixing Register VM + JIT parity from ~237 ms to ~130 ms), and `.aks_cache` + `is_prelude_compile` lowered startup from ~1.1 s to ~88 ms warm (~580 ms cold uncached). C `-O3`, C++ `-std=c++17 -O3`, and CPython still outperform AKS on untyped/boxed dense array loops because `AKSValue` NaN-boxing/RC overhead remains in `MatMul 64x64` (`workloads.aks`) unless scalar MIR lowering applies directly to array indexing.

All workload sources live side-by-side in `benchmarks/`:
- [`run_benchmarks.aks`](run_benchmarks.aks) — Benchmark orchestrator
- [`workloads.aks`](workloads.aks) / [`startup.aks`](startup.aks)
- [`workloads.c`](workloads.c)
- [`workloads.cpp`](workloads.cpp)
- [`workloads.rs`](workloads.rs)
- [`workloads.go`](workloads.go)
- [`workloads.zig`](workloads.zig)
- [`workloads.js`](workloads.js)
- [`workloads.py`](workloads.py)
