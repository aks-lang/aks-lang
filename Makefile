CC ?= gcc
UNAME_S := $(shell uname -s)
UNAME_M := $(shell uname -m)

SIMD_AVX2_FLAGS :=
ifeq ($(filter x86_64 amd64,$(UNAME_M)),$(UNAME_M))
  AVX2_OK := $(shell $(CC) -mavx2 -x c -E /dev/null >/dev/null 2>&1 && echo 1)
  ifeq ($(AVX2_OK),1)
    SIMD_AVX2_FLAGS := -mavx2 -mfma -msse4.2
  endif
  BMI2_OK := $(shell $(CC) -mbmi2 -x c -E /dev/null >/dev/null 2>&1 && echo 1)
  ifeq ($(BMI2_OK),1)
    SIMD_AVX2_FLAGS += -mbmi2
  endif
endif

CFLAGS ?= -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -DAKS_RELEASE_BUILD -DNDEBUG -Iinclude -fPIC
DEPFLAGS = -MMD -MP
LIBS = -lm -lpthread -ldl
ifeq ($(UNAME_S),Linux)
  HAS_URING := $(shell $(CC) -x c -E - -include liburing.h </dev/null >/dev/null 2>&1 && echo 1)
  ifeq ($(HAS_URING),1)
    LIBS += -luring
  endif
endif

ifeq ($(UNAME_S),Darwin)
  SHLIB_EXT = dylib
  SHLIB_FLAG = -dynamiclib -Wl,-install_name,@rpath/libaks.dylib
else
  SHLIB_EXT = so
  SHLIB_FLAG = -shared
endif

COMMON_SRCS := \
	src/prelude.c \
	src/prelude_core.c \
	src/prelude_collections.c \
	src/prelude_math.c \
	src/prelude_os.c \
	src/bind.c \
	src/dap.c \
	src/aot.c \
	src/aot_mir.c \
	src/ast.c \
	src/ast_opt.c \
	src/aksmir.c \
	src/compiler.c \
	src/compiler_stmt.c \
	src/compiler_expr.c \
	src/compiler_driver.c \
	src/ctfe.c \
	src/module_loader.c \
	src/inferexpr.c \
	src/bytecode_opt.c \
	src/borrowcheck.c \
	src/typecheck.c \
	src/shapes.c \
	src/effects.c \
	src/verifier.c \
	src/reflect.c \
	src/spirvcodegen.c \
	src/mlircodegen.c \
	src/cross.c \
	src/crypto_custom.c \
	src/crypto_custom_ext.c \
	src/jitllvm.c \
	src/jitqbe.c \
	src/jitx64.c \
	src/jitx64_method.c \
	src/jitarm64.c \
	src/jit_regalloc.c \
	src/learning.c \
	src/lexer.c \
	src/parser.c \
	src/parser_expr.c \
	src/pkg.c \
	src/value.c \
	src/vm.c \
	src/vm_ops.c \
	src/vm_reg.c \
	src/vm_runtime.c \
	src/vm_formats.c \
	src/vm_loader.c \
	src/vm_tasks.c \
	src/vm_jit.c \
	src/vm_sanitizer.c \
	src/stdlib_core.c \
	src/stdlib_collections.c \
	src/stdlib_strings_json.c \
	src/stdlib_math_simd.c \
	src/stdlib_linalg_ode.c \
	src/stdlib_crypto_db.c \
	src/stdlib_db.c \
	src/stdlib_autodiff.c \
	src/stdlib_os.c \
	src/stdlib_os_sys.c \
	src/stdlib_os_ipc.c \
	src/stdlib_os_ext.c \
	src/stdlib_os_ext2.c \
	src/stdlib_net.c \
	src/stdlib_dispatch.c \
	src/typer.c \
	src/staticcodegen.c \
	src/wasmcodegen.c \
	src/nostdcodegen.c \
	src/bench.c \
	src/direct_linker.c \
	src/diagnostic.c \
	src/mir_verify_opt.c \
	src/mir_egraph.c \
	src/mir_autodiff.c \
	src/mir_offload.c \
	src/effect_replay.c \
	src/mir_autopar.c \
	src/mir_telescope.c \
	src/mir_pcc_ct.c \
	src/mir_hybrid_inv.c \
	src/mir_liquid.c \
	src/mir_multiverse.c \
	src/mir_swarm_net.c \
	src/policy_capsule.c \
	src/media_provenance.c \
	src/cap_sandbox.c \
	src/fhe_compute.c \
	src/zk_pq_auth.c \
	src/linear_ledger.c \
	src/crdt_fabric.c \
	src/semantic_bridge.c \
	src/causal_repair.c \
	src/dst_sim.c \
	src/task_teleport.c \
	src/secret_taint.c \
	src/cegis_synth.c \
	src/wcet_verify.c \
	src/stdlib_frontier.c \
	src/stdlib_frontier_ext.c \
	src/zkvm_prover.c \
	src/time_travel.c \
	src/choreo.c \
	src/dbsp_zset.c \
	src/dp_privacy.c \
	src/ephemeral_epoch.c \
	src/hot_upgrade.c \
	src/stdlib_frontier_next.c \
	src/simd_dispatch.c \
	src/simd_avx2.c

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
TEST_BIN_DIR := $(BUILD_DIR)/tests
COMMON_OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(COMMON_SRCS))
DEPS := $(COMMON_OBJS:.o=.d)

PREFIX ?= /usr/local
BINDIR = $(PREFIX)/bin
LIBDIR = $(PREFIX)/lib

.PHONY: all clean test install

TEST_BINS := $(TEST_BIN_DIR)/TestProtocols $(TEST_BIN_DIR)/BorrowCheckerTests $(TEST_BIN_DIR)/TypeSystemTests $(TEST_BIN_DIR)/StdlibTests $(TEST_BIN_DIR)/EcosystemTests $(TEST_BIN_DIR)/UniqueFeaturesTests $(TEST_BIN_DIR)/StaticModeTests $(TEST_BIN_DIR)/PerformanceTests $(TEST_BIN_DIR)/DiffOracleTests $(TEST_BIN_DIR)/FuzzTargets
ifneq ($(strip $(SIMD_AVX2_FLAGS)),)
TEST_BINS += $(TEST_BIN_DIR)/NativeBenchmarkProof $(TEST_BIN_DIR)/NativePiProof $(TEST_BIN_DIR)/IndustryBenchmarksNative
endif

all: $(BUILD_DIR)/aks $(BUILD_DIR)/aksls $(BUILD_DIR)/aksfmt $(BUILD_DIR)/akslint $(BUILD_DIR)/libaks.$(SHLIB_EXT) $(TEST_BINS)

$(OBJ_DIR)/simd_avx2.o: src/simd_avx2.c
	@mkdir -p $(OBJ_DIR) $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $(SIMD_AVX2_FLAGS) $(DEPFLAGS) -c $< -o $@

$(OBJ_DIR)/%.o: src/%.c
	@mkdir -p $(OBJ_DIR) $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(BUILD_DIR)/aks: src/main.c src/cli_commands.c $(COMMON_OBJS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) src/main.c src/cli_commands.c $(COMMON_OBJS) $(LIBS) -o $@

$(BUILD_DIR)/aksls: src/lsp.c $(COMMON_OBJS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) src/lsp.c $(COMMON_OBJS) $(LIBS) -o $@

$(BUILD_DIR)/aksfmt: src/aksfmt.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< $(LIBS) -o $@

$(BUILD_DIR)/akslint: src/akslint.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< $(LIBS) -o $@

$(BUILD_DIR)/libaks.$(SHLIB_EXT): src/aks.c $(COMMON_OBJS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SHLIB_FLAG) -DAKS_BUILD_DLL src/aks.c $(COMMON_OBJS) $(LIBS) -o $@

$(TEST_BIN_DIR)/TestProtocols: tests/TestProtocols.c
	@mkdir -p $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $< $(LIBS) -o $@

$(TEST_BIN_DIR)/NativeBenchmarkProof: tests/NativeBenchmarkProof.c
	@mkdir -p $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $(SIMD_AVX2_FLAGS) $< $(LIBS) -o $@

$(TEST_BIN_DIR)/NativePiProof: tests/NativePiProof.c
	@mkdir -p $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $(SIMD_AVX2_FLAGS) $< $(LIBS) -o $@

$(TEST_BIN_DIR)/IndustryBenchmarksNative: tests/IndustryBenchmarksNative.c
	@mkdir -p $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $(SIMD_AVX2_FLAGS) $< $(LIBS) -o $@

$(TEST_BIN_DIR)/%: tests/%.c $(COMMON_OBJS)
	@mkdir -p $(TEST_BIN_DIR)
	$(CC) $(CFLAGS) $< $(COMMON_OBJS) $(LIBS) -o $@

test: all
	bash test.sh

install: all
	install -d $(DESTDIR)$(BINDIR) $(DESTDIR)$(LIBDIR)
	install -m 755 $(BUILD_DIR)/aks $(BUILD_DIR)/aksls $(BUILD_DIR)/aksfmt $(BUILD_DIR)/akslint $(DESTDIR)$(BINDIR)/
	install -m 755 $(BUILD_DIR)/libaks.$(SHLIB_EXT) $(DESTDIR)$(LIBDIR)/

clean:
	rm -rf $(BUILD_DIR) obj aks aksls aksfmt akslint libaks.so libaks.dylib tests/TestProtocols

-include $(DEPS)

