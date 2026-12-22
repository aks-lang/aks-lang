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
| AKS VM | aks 1.3.1 (x86_64-unknown-linux-gnu) | `default` | 12.46 +/- 2.58 | 28.90 +/- 1.49 | 32.17 +/- 1.41 | 40.44 +/- 202.05 ms (warm) | 3,683,080 B |
| AKS --jit | aks 1.3.1 (x86_64-unknown-linux-gnu) | `--jit` | 12.22 +/- 1.35 | 30.82 +/- 4.03 | 31.89 +/- 1.25 | 38.54 +/- 1.36 ms | 3,683,080 B |
| AKS AOT | aks 1.3.1 (x86_64-unknown-linux-gnu) | `compile-aot` | 9.85 +/- 0.13 | 6.04 +/- 0.29 | 4.67 +/- 0.47 | n/a | 4,671,112 B |
| C (gcc) | gcc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-O3` | 0.17 +/- 0.06 | 0.29 +/- 0.17 | 2.33 +/- 1.48 | 6.81 +/- 1.24 ms | 16,224 B |
| C++ (g++) | g++ (Ubuntu 15.2.0-16ubuntu1) 15.2.0 | `-std=c++17 -O3` | 0.09 +/- 0.01 | 0.01 +/- 0.00 | 1.03 +/- 0.06 | 6.09 +/- 0.15 ms | 21,840 B |
| Rust | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Go | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Zig | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Node.js | not installed | `-` | n/a | n/a | n/a | n/a | n/a |
| Python | Python 3.14.4 | `CPython default` | 15.42 +/- 0.71 | 7.62 +/- 0.50 | 4.40 +/- 0.23 | n/a | n/a (script) |

> **Transparent assessment:** Supporting `OP_STATIC_RELEASE` in the x86-64 trace JIT, adding a negative cache for unsupported hot loops, running `JitPropagateValTypes` optimistically before SSA optimization, and fusing zero-RC `OPLOAD arr + OPLOAD idx + OPARRGET` dropped `MatMul 64x64` from `132.24 ms` (`129.89 ms` `--jit`) to **`12.46 ms` (`12.22 ms` `--jit`)** — ~10.6x faster and ahead of CPython 3.14.4 (`15.42 ms`) on the same machine. `Alloc 50k` dropped from `50.17 ms` to `28.90 ms`, `HashMap 20k` from `38.74 ms` to `32.17 ms`, and warm startup from `88.34 ms` to `40.44 ms`. `C -O3` and `C++ -std=c++17 -O3` remain far faster across all three workloads, and CPython still leads on `Alloc 50k` and `HashMap 20k` due to `AKSValue` boxing/RC overhead. Note that `rustc`, `go`, `zig`, and `node` are not installed on this WSL2 machine, and ARM64 JIT hardware execution is exercised on `macos-latest` CI (no local `aarch64` hardware or emulator).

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
