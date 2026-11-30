#!/bin/bash
set -e

echo "Reproducible Empirical Benchmark Suite"
echo ""

echo "Step 1: Compiling native baselines with optimizing compiler..."
ARCH_FLAGS=""
UNAME_M="$(uname -m 2>/dev/null || echo unknown)"
if [ "$UNAME_M" = "x86_64" ] || [ "$UNAME_M" = "amd64" ]; then
    ARCH_FLAGS="-mavx2 -mfma"
fi

if [ -z "${CC:-}" ]; then
    if command -v clang >/dev/null 2>&1; then
        CC=clang
    elif command -v gcc >/dev/null 2>&1; then
        CC=gcc
    else
        CC=cc
    fi
fi

mkdir -p build/tests
$CC -O3 $ARCH_FLAGS -DNDEBUG tests/NativeBenchmarkProof.c -o build/tests/NativeBenchmarkProof -lm 2>/dev/null || $CC -O3 -DNDEBUG tests/NativeBenchmarkProof.c -o build/tests/NativeBenchmarkProof -lm
$CC -O3 $ARCH_FLAGS -DNDEBUG tests/NativePiProof.c -o build/tests/NativePiProof -lm 2>/dev/null || $CC -O3 -DNDEBUG tests/NativePiProof.c -o build/tests/NativePiProof -lm
$CC -O3 $ARCH_FLAGS -DNDEBUG tests/IndustryBenchmarksNative.c -o build/tests/IndustryBenchmarksNative -lm 2>/dev/null || $CC -O3 -DNDEBUG tests/IndustryBenchmarksNative.c -o build/tests/IndustryBenchmarksNative -lm

echo "Step 2: Executing compiled native baseline benchmarks..."
echo ""
./build/tests/NativeBenchmarkProof

echo ""
echo "Step 3: Executing AKS runtime proof suite..."
echo ""
./build/aks run --jit tests/TestSpeedProof.aks

echo ""
echo "Step 4: Executing native billion-value Pi benchmark..."
echo ""
./build/tests/NativePiProof

echo ""
echo "Step 5: Executing AKS billion-value Pi benchmark..."
echo ""
./build/aks run tests/TestPiProof.aks

echo ""
echo "Step 6: Executing industry standard native benchmarks..."
echo ""
./build/tests/IndustryBenchmarksNative

echo ""
echo "Step 7: Executing AKS industry standard benchmarks..."
echo ""
./build/aks run tests/IndustryBenchmarks.aks

echo ""
echo "Reproducible benchmark verification completed successfully."
