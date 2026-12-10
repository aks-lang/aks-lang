#!/usr/bin/env bash
# Cross-platform POSIX build script for AKS Programming Language (Linux & macOS)
set -euo pipefail

UNAME_S="$(uname -s)"
UNAME_M="$(uname -m)"

if [ -z "${CC:-}" ]; then
    if [ "$UNAME_S" = "Darwin" ]; then
        CC="clang"
    else
        CC="gcc"
    fi
fi

# Compile baseline runtime for minimum x86-64/ARM64 CPU; isolate AVX2/FMA/SSE4.2 to src/simd_avx2.c
AVX2_SRC_FLAGS=""
if [ "$UNAME_M" = "x86_64" ] || [ "$UNAME_M" = "amd64" ]; then
    if $CC -mavx2 -x c -E /dev/null >/dev/null 2>&1; then
        AVX2_SRC_FLAGS="-mavx2 -mfma -msse4.2"
    fi
    if $CC -mbmi2 -x c -E /dev/null >/dev/null 2>&1; then
        AVX2_SRC_FLAGS="$AVX2_SRC_FLAGS -mbmi2"
    fi
fi

CFLAGS="-O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -DAKS_RELEASE_BUILD -DNDEBUG -Iinclude -fPIC"
if [ "${DEBUG:-0}" = "1" ]; then
    CFLAGS="-O0 -g -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -DAKS_DEBUG_BUILD -Iinclude -fPIC"
fi
LIBS="-lm -lpthread -ldl"
if [ "$UNAME_S" = "Linux" ]; then
    if $CC -x c -E - -include liburing.h </dev/null >/dev/null 2>&1; then
        LIBS="$LIBS -luring"
    fi
fi
SHLIB_EXT="so"
SHLIB_FLAG="-shared"
if [ "$UNAME_S" = "Darwin" ]; then
    SHLIB_EXT="dylib"
    SHLIB_FLAG="-dynamiclib -Wl,-install_name,@rpath/libaks.dylib"
fi

JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
mkdir -p build/obj build/tests

COMMON_SRCS=()
while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    case "$line" in
        ""|\#*) continue ;;
    esac
    COMMON_SRCS+=("$line")
done < build_sources.manifest

COMMON_OBJS=()
PIDS=()
echo "Compiling shared runtime objects ($CC, $UNAME_S/$UNAME_M, -j$JOBS)..."
for src in "${COMMON_SRCS[@]}"; do
    base="$(basename "$src" .c)"
    obj="build/obj/${base}.o"
    extra_flags=""
    if [ "$base" = "simd_avx2" ]; then
        extra_flags="$AVX2_SRC_FLAGS"
    fi
    $CC $CFLAGS $extra_flags -c "$src" -o "$obj" &
    PIDS+=($!)
    COMMON_OBJS+=("$obj")
    if [ "${#PIDS[@]}" -ge "$JOBS" ]; then
        for pid in "${PIDS[@]}"; do
            wait "$pid"
        done
        PIDS=()
    fi
done
if [ "${#PIDS[@]}" -gt 0 ]; then
    for pid in "${PIDS[@]}"; do
        wait "$pid"
    done
fi

echo "Linking build/aks..."
$CC $CFLAGS src/main.c src/cli_commands.c "${COMMON_OBJS[@]}" $LIBS -o build/aks

echo "Linking build/aksls..."
$CC $CFLAGS src/lsp.c "${COMMON_OBJS[@]}" $LIBS -o build/aksls

echo "Building build/aksfmt..."
$CC $CFLAGS src/aksfmt.c $LIBS -o build/aksfmt

echo "Building build/akslint..."
$CC $CFLAGS src/akslint.c $LIBS -o build/akslint

echo "Linking build/libaks.${SHLIB_EXT}..."
$CC $CFLAGS $SHLIB_FLAG -DAKS_BUILD_DLL src/aks.c "${COMMON_OBJS[@]}" $LIBS -o "build/libaks.${SHLIB_EXT}"

echo "Building test helpers..."
$CC $CFLAGS tests/TestProtocols.c $LIBS -o build/tests/TestProtocols
if [ -n "$AVX2_SRC_FLAGS" ]; then
    $CC $CFLAGS $AVX2_SRC_FLAGS tests/NativeBenchmarkProof.c $LIBS -o build/tests/NativeBenchmarkProof
    $CC $CFLAGS $AVX2_SRC_FLAGS tests/NativePiProof.c $LIBS -o build/tests/NativePiProof
    $CC $CFLAGS $AVX2_SRC_FLAGS tests/IndustryBenchmarksNative.c $LIBS -o build/tests/IndustryBenchmarksNative
fi

echo "Linking test suites..."
for suite in BorrowCheckerTests TypeSystemTests StdlibTests EcosystemTests UniqueFeaturesTests StaticModeTests PerformanceTests DiffOracleTests FuzzTargets; do
    $CC $CFLAGS "tests/${suite}.c" "${COMMON_OBJS[@]}" $LIBS -o "build/tests/${suite}"
done

echo "POSIX build completed successfully."

