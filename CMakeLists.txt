cmake_minimum_required(VERSION 3.16)
project(aks LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(AKS_BUILD_DIR "${CMAKE_SOURCE_DIR}/build")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}")
foreach(OUTPUTCONFIG ${CMAKE_CONFIGURATION_TYPES})
  string(TOUPPER "${OUTPUTCONFIG}" OUTPUTCONFIG_UPPER)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${OUTPUTCONFIG_UPPER} "${AKS_BUILD_DIR}")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${OUTPUTCONFIG_UPPER} "${AKS_BUILD_DIR}")
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${OUTPUTCONFIG_UPPER} "${AKS_BUILD_DIR}")
endforeach()

include(CheckCCompilerFlag)

add_compile_definitions(AKS_RELEASE_BUILD NDEBUG)
if(NOT MSVC)
  # Baseline minimum CPU build (x86-64 / ARM64); AVX2 kernels are isolated in src/simd_avx2.c
  add_compile_options(-O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function)
else()
  add_compile_options(/O2 /W3 /WX)
endif()

set(AKS_COMMON_SRCS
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

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  if(MSVC)
    set_source_files_properties(src/simd_avx2.c PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
  else()
    check_c_compiler_flag("-mavx2" COMPILER_SUPPORTS_AVX2)
    check_c_compiler_flag("-mbmi2" COMPILER_SUPPORTS_BMI2)
    set(AKS_SIMD_FLAGS "")
    if(COMPILER_SUPPORTS_AVX2)
      list(APPEND AKS_SIMD_FLAGS -mavx2 -mfma -msse4.2)
    endif()
    if(COMPILER_SUPPORTS_BMI2)
      list(APPEND AKS_SIMD_FLAGS -mbmi2)
    endif()
    if(AKS_SIMD_FLAGS)
      set_source_files_properties(src/simd_avx2.c PROPERTIES COMPILE_OPTIONS "${AKS_SIMD_FLAGS}")
    endif()
  endif()
endif()

add_library(aks_common OBJECT ${AKS_COMMON_SRCS})
target_include_directories(aks_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
set_target_properties(aks_common PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(WIN32)
  set(AKS_SYS_LIBS
    user32 gdi32 shell32 ws2_32 bcrypt crypt32 dbghelp
    cabinet psapi rpcrt4 advapi32 iphlpapi winmm dnsapi pdh winhttp
  )
else()
  find_package(Threads REQUIRED)
  set(AKS_SYS_LIBS m Threads::Threads ${CMAKE_DL_LIBS})
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_library(URING_LIB uring)
    if(URING_LIB)
      list(APPEND AKS_SYS_LIBS ${URING_LIB})
    endif()
  endif()
endif()

add_executable(aks src/main.c src/cli_commands.c $<TARGET_OBJECTS:aks_common>)
target_include_directories(aks PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(aks PRIVATE ${AKS_SYS_LIBS})

add_executable(aksls src/lsp.c $<TARGET_OBJECTS:aks_common>)
target_include_directories(aksls PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(aksls PRIVATE ${AKS_SYS_LIBS})

add_executable(aksfmt src/aksfmt.c)
target_include_directories(aksfmt PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(aksfmt PRIVATE ${AKS_SYS_LIBS})

add_executable(akslint src/akslint.c)
target_include_directories(akslint PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(akslint PRIVATE ${AKS_SYS_LIBS})

add_library(aks_shared SHARED src/aks.c $<TARGET_OBJECTS:aks_common>)
target_include_directories(aks_shared PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_definitions(aks_shared PRIVATE AKS_BUILD_DLL)
set_target_properties(aks_shared PROPERTIES OUTPUT_NAME aks)
target_link_libraries(aks_shared PRIVATE ${AKS_SYS_LIBS})

add_executable(TestProtocols tests/TestProtocols.c)
target_include_directories(TestProtocols PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(TestProtocols PRIVATE ${AKS_SYS_LIBS})
set_target_properties(TestProtocols PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}/tests"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AKS_BUILD_DIR}/tests"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AKS_BUILD_DIR}/tests"
)

foreach(TEST_SUITE BorrowCheckerTests TypeSystemTests StdlibTests EcosystemTests UniqueFeaturesTests StaticModeTests DiffOracleTests FuzzTargets)
  add_executable(${TEST_SUITE} tests/${TEST_SUITE}.c $<TARGET_OBJECTS:aks_common>)
  target_include_directories(${TEST_SUITE} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(${TEST_SUITE} PRIVATE ${AKS_SYS_LIBS})
  set_target_properties(${TEST_SUITE} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AKS_BUILD_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AKS_BUILD_DIR}/tests"
  )
endforeach()

enable_testing()
add_test(NAME TestGenerics COMMAND aks test "${CMAKE_CURRENT_SOURCE_DIR}/tests/TestGenerics.aks")
add_test(NAME TestDynTraits COMMAND aks test "${CMAKE_CURRENT_SOURCE_DIR}/tests/TestDynTraits.aks")
add_test(NAME TestCrypto COMMAND aks run "${CMAKE_CURRENT_SOURCE_DIR}/tests/testCrypto.aks")
add_test(NAME ConformanceSuite COMMAND aks run "${CMAKE_CURRENT_SOURCE_DIR}/tests/ConformanceSuite.aks" WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME TestProtocols COMMAND TestProtocols WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME BorrowCheckerTests COMMAND BorrowCheckerTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME TypeSystemTests COMMAND TypeSystemTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME StaticModeTests COMMAND StaticModeTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME DiffOracleTests COMMAND DiffOracleTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME FuzzTargets COMMAND FuzzTargets WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

