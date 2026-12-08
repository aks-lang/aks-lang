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

COMMON_SRCS=(
    src/prelude.c
    src/prelude_core.c
    src/prelude_collections.c
    src/prelude_math.c
    src/prelude_os.c
    src/bind.c
    src/dap.c
    src/aot.c
    src/aot_mir.c
    src/ast.c
    src/ast_opt.c
    src/aksmir.c
    src/compiler.c
    src/compiler_stmt.c
    src/compiler_expr.c
    src/compiler_driver.c
    src/ctfe.c
    src/module_loader.c
    src/inferexpr.c
    src/bytecode_opt.c
    src/borrowcheck.c
    src/typecheck.c
    src/shapes.c
    src/effects.c
    src/verifier.c
    src/reflect.c
    src/spirvcodegen.c
    src/mlircodegen.c
    src/cross.c
    src/crypto_custom.c
    src/crypto_custom_ext.c
    src/jitllvm.c
    src/jitqbe.c
    src/jitx64.c
    src/jitx64_method.c
    src/jitarm64.c
    src/jit_regalloc.c
    src/learning.c
    src/lexer.c
    src/parser.c
    src/parser_expr.c
    src/pkg.c
    src/value.c
    src/vm.c
    src/vm_ops.c
    src/vm_reg.c
    src/vm_runtime.c
    src/vm_formats.c
    src/vm_loader.c
    src/vm_tasks.c
    src/vm_jit.c
    src/vm_sanitizer.c
    src/stdlib_core.c
    src/stdlib_collections.c
    src/stdlib_strings_json.c
    src/stdlib_math_simd.c
    src/stdlib_linalg_ode.c
    src/stdlib_crypto_db.c
    src/stdlib_db.c
    src/stdlib_autodiff.c
    src/stdlib_os.c
    src/stdlib_os_sys.c
    src/stdlib_os_ipc.c
    src/stdlib_os_ext.c
    src/stdlib_os_ext2.c
    src/stdlib_net.c
    src/stdlib_dispatch.c
    src/typer.c
    src/staticcodegen.c
    src/wasmcodegen.c
    src/nostdcodegen.c
    src/bench.c
    src/direct_linker.c
    src/diagnostic.c
    src/mir_verify_opt.c
    src/mir_egraph.c
    src/mir_autodiff.c
    src/mir_offload.c
    src/effect_replay.c
    src/mir_autopar.c
    src/mir_telescope.c
    src/mir_pcc_ct.c
    src/mir_hybrid_inv.c
    src/mir_liquid.c
    src/mir_multiverse.c
    src/mir_swarm_net.c
    src/policy_capsule.c
    src/media_provenance.c
    src/cap_sandbox.c
    src/fhe_compute.c
    src/zk_pq_auth.c
    src/linear_ledger.c
    src/crdt_fabric.c
    src/semantic_bridge.c
    src/causal_repair.c
    src/dst_sim.c
    src/task_teleport.c
    src/secret_taint.c
    src/cegis_synth.c
    src/wcet_verify.c
    src/stdlib_frontier.c
    src/stdlib_frontier_ext.c
    src/zkvm_prover.c
    src/time_travel.c
    src/choreo.c
    src/dbsp_zset.c
    src/dp_privacy.c
    src/ephemeral_epoch.c
    src/hot_upgrade.c
    src/stdlib_frontier_next.c
    src/simd_dispatch.c
    src/simd_avx2.c
)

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

