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

## Sample Measured Baseline (WSL2 Linux x86_64)

Measured on `Linux 6.18.58.1-microsoft-standard-WSL2 x86_64` (5 runs + 1 warmup via `./build/aks run benchmarks/run_benchmarks.aks`):

| Target | Version | Flags | MatMul 64x64 (ms) | Alloc 50k (ms) | HashMap 20k (ms) | Startup (ms) | Output Size |
| :--- | :--- | :--- | ---: | ---: | ---: | ---: | ---: |
| AKS VM | aks 1.2.6 (x86_64-unknown-linux-gnu) | `default` | 148.21 +/- 31.41 | 54.12 +/- 13.80 | 1437.07 +/- 425.15 | 1099.75 +/- 413.98 ms | 3,234,784 B |
| AKS --jit | aks 1.2.6 (x86_64-unknown-linux-gnu) | `--jit` | 237.56 +/- 14.79 | 70.29 +/- 7.46 | 1319.16 +/- 66.29 | 909.77 +/- 75.53 ms | 3,234,784 B |
| AKS AOT | aks 1.2.6 (x86_64-unknown-linux-gnu) | `compile-aot` | 128.90 +/- 8.29 | 48.71 +/- 2.64 | 1180.29 +/- 58.98 | n/a | 4,124,934 B |
| C (gcc) | gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-O3` | 0.11 +/- 0.04 | 0.30 +/- 0.01 | 2.60 +/- 0.19 | 6.30 +/- 0.10 ms | 16,224 B |
| C++ (g++) | g++ (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-std=c++17 -O3` | 0.08 +/- 0.00 | 0.01 +/- 0.00 | 1.03 +/- 0.07 | 4.89 +/- 0.34 ms | 21,840 B |
| Rust | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Go | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Zig | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Python | Python 3.14.4 | `CPython default` | 17.39 +/- 0.60 | 9.11 +/- 0.41 | 5.35 +/- 0.30 | n/a | n/a (script) |

> **What this exposes transparently:** Right now C, C++, and Python beat pure-AKS VM/script loops on these workloads (notably `HashMap()` is currently implemented in pure-AKS prelude structs rather than a native C table, and cold `aks run` startup re-parses the full prelude). Closing these exact bottlenecks—precompiled prelude caching, native `HashMap` dispatch, and MIR scalar lowering for aggregate loops—is a core reliability/performance target.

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
