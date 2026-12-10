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

DEBUG ?= 0
ifeq ($(DEBUG),1)
  CFLAGS ?= -O0 -g -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -DAKS_DEBUG_BUILD -Iinclude -fPIC
else
  CFLAGS ?= -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -DAKS_RELEASE_BUILD -DNDEBUG -Iinclude -fPIC
endif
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

COMMON_SRCS := $(shell grep -v '^\#' build_sources.manifest | grep -v '^[[:space:]]*$$' | tr -d '\r')

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
TEST_BIN_DIR := $(BUILD_DIR)/tests
COMMON_OBJS := $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(COMMON_SRCS))
DEPS := $(COMMON_OBJS:.o=.d)

PREFIX ?= /usr/local
BINDIR = $(PREFIX)/bin
LIBDIR = $(PREFIX)/lib

.PHONY: all clean test install debug

debug:
	$(MAKE) DEBUG=1 all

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

