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

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build (Debug Release RelWithDebInfo MinSizeRel)" FORCE)
endif()

add_compile_definitions(
  $<$<CONFIG:Debug>:AKS_DEBUG_BUILD>
  $<$<NOT:$<CONFIG:Debug>>:AKS_RELEASE_BUILD>
  $<$<NOT:$<CONFIG:Debug>>:NDEBUG>
)
if(NOT MSVC)
  # Baseline minimum CPU build (x86-64 / ARM64); AVX2 kernels are isolated in src/simd_avx2.c
  add_compile_options(
    $<$<CONFIG:Debug>:-O0>
    $<$<CONFIG:Debug>:-g>
    $<$<NOT:$<CONFIG:Debug>>:-O2>
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function
  )
else()
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
  add_compile_options(
    $<$<CONFIG:Debug>:/Od>
    $<$<NOT:$<CONFIG:Debug>>:/O2>
    /W3 /WX /utf-8 /fp:precise
  )
  add_link_options(/STACK:16777216)
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/build_sources.manifest" AKS_MANIFEST_LINES ENCODING UTF-8)
set(AKS_COMMON_SRCS "")
foreach(LINE ${AKS_MANIFEST_LINES})
  string(STRIP "${LINE}" CLEAN_LINE)
  if(CLEAN_LINE AND NOT CLEAN_LINE MATCHES "^#")
    list(APPEND AKS_COMMON_SRCS "${CLEAN_LINE}")
  endif()
endforeach()
if(NOT AKS_COMMON_SRCS)
  message(FATAL_ERROR "build_sources.manifest produced an empty AKS_COMMON_SRCS list")
endif()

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

foreach(TEST_SUITE BorrowCheckerTests TypeSystemTests StdlibTests EcosystemTests UniqueFeaturesTests StaticModeTests PerformanceTests DiffOracleTests FuzzTargets)
  add_executable(${TEST_SUITE} tests/${TEST_SUITE}.c $<TARGET_OBJECTS:aks_common>)
  target_include_directories(${TEST_SUITE} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
  target_link_libraries(${TEST_SUITE} PRIVATE ${AKS_SYS_LIBS})
  set_target_properties(${TEST_SUITE} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AKS_BUILD_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AKS_BUILD_DIR}/tests"
  )
endforeach()

add_executable(TestEmbed tests/TestEmbed.c)
target_include_directories(TestEmbed PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(TestEmbed PRIVATE aks_shared ${AKS_SYS_LIBS})
set_target_properties(TestEmbed PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${AKS_BUILD_DIR}/tests"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AKS_BUILD_DIR}/tests"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AKS_BUILD_DIR}/tests"
)
if(WIN32)
  add_custom_command(TARGET TestEmbed POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:aks_shared> $<TARGET_FILE_DIR:TestEmbed>
  )
endif()

enable_testing()
add_test(NAME TestGenerics COMMAND aks test "${CMAKE_CURRENT_SOURCE_DIR}/tests/TestGenerics.aks")
add_test(NAME TestDynTraits COMMAND aks test "${CMAKE_CURRENT_SOURCE_DIR}/tests/TestDynTraits.aks")
add_test(NAME TestCrypto COMMAND aks run "${CMAKE_CURRENT_SOURCE_DIR}/tests/testCrypto.aks" WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ConformanceSuite COMMAND aks run "${CMAKE_CURRENT_SOURCE_DIR}/tests/ConformanceSuite.aks" WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME TestProtocols COMMAND TestProtocols WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME BorrowCheckerTests COMMAND BorrowCheckerTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME TypeSystemTests COMMAND TypeSystemTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME StdlibTests COMMAND StdlibTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME EcosystemTests COMMAND EcosystemTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME UniqueFeaturesTests COMMAND UniqueFeaturesTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME StaticModeTests COMMAND StaticModeTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME PerformanceTests COMMAND PerformanceTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME DiffOracleTests COMMAND DiffOracleTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME FuzzTargets COMMAND FuzzTargets WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME TestEmbed COMMAND TestEmbed WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

