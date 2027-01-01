# SPDX-License-Identifier: GPL-3.0-or-later
# Helper that adds one DeckCast core library and its tests.

# How long a new test program can take to list its tests, in seconds. The usual 5 seconds are not always sufficient
# on a busy Windows computer, and then the build fails.
set(DC_TEST_DISCOVERY_TIMEOUT 60)

# dc_add_library(<name> SOURCES <files...> [DEPS <targets...>] [PRIVATE_DEPS <targets...>]
#                [TESTS <files...>] [TEST_DEPS <targets...>] [TEST_LOCK <name>]
#                [BENCHMARKS <files...>] [BENCH_DEPS <targets...>])
# Makes the target dc_<name>, the alias deckcast::<name>, when DC_BUILD_TESTS is ON
# the test executable dc_<name>_tests, and when DC_BUILD_BENCHMARKS is ON the
# Google Benchmark executable dc_<name>_bench. TEST_LOCK names a ctest resource lock: tests with
# the same lock do not run at the same time, for example tests that use the same database server.
function(dc_add_library name)
  cmake_parse_arguments(ARG "" "TEST_LOCK" "SOURCES;DEPS;PRIVATE_DEPS;TESTS;TEST_DEPS;BENCHMARKS;BENCH_DEPS" ${ARGN})
  set(target dc_${name})

  add_library(${target} ${ARG_SOURCES})
  add_library(deckcast::${name} ALIAS ${target})
  set_property(GLOBAL APPEND PROPERTY DC_CORE_LIBRARIES ${name})  # dc_check_kit_links() reads the list.
  target_include_directories(${target}
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<INSTALL_INTERFACE:include>
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_features(${target} PUBLIC cxx_std_20)
  target_link_libraries(${target} PUBLIC ${ARG_DEPS} PRIVATE ${ARG_PRIVATE_DEPS})
  dc_set_warnings(${target})

  if(DC_BUILD_TESTS AND ARG_TESTS)
    add_executable(${target}_tests ${ARG_TESTS})
    target_link_libraries(${target}_tests PRIVATE ${target} ${ARG_TEST_DEPS} GTest::gtest_main)
    dc_set_warnings(${target}_tests)
    set(test_properties LABELS unit)
    if(ARG_TEST_LOCK)
      list(APPEND test_properties RESOURCE_LOCK ${ARG_TEST_LOCK})
    endif()
    if(CMAKE_CXX_FLAGS MATCHES "sanitize=thread")
      # Known races in third-party code that are correct by design. See tools/tsan.supp.
      list(APPEND test_properties ENVIRONMENT "TSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tools/tsan.supp")
    endif()
    gtest_discover_tests(${target}_tests DISCOVERY_TIMEOUT ${DC_TEST_DISCOVERY_TIMEOUT} PROPERTIES ${test_properties})
  endif()

  if(DC_BUILD_BENCHMARKS AND ARG_BENCHMARKS)
    add_executable(${target}_bench ${ARG_BENCHMARKS})
    target_link_libraries(${target}_bench PRIVATE ${target} ${ARG_BENCH_DEPS} benchmark::benchmark_main)
    dc_set_warnings(${target}_bench)
    set_property(GLOBAL APPEND PROPERTY DC_BENCHMARK_TARGETS ${target}_bench)
  endif()
endfunction()

# dc_add_cpu_versions(<target> DEFINE <name> [BASE <files...>] [AVX2 <files...>] [AVX512 <files...>])
# Adds files with the same code for different vector instructions to a target. The program selects a version with
# dc::cpu_level(). AVX2 and AVX512 are for x86-64 only. When the build has them, the target gets the private
# definition DEFINE. No version joins a multiplication and an addition, so all versions give the same numbers.
# The code of these files must not use inline functions of other headers. See libs/analog/src/rf/kernels.inl.
function(dc_add_cpu_versions target)
  cmake_parse_arguments(ARG "" "DEFINE" "BASE;AVX2;AVX512" ${ARGN})
  include(CheckCXXSourceCompiles)
  # A macOS build for two processors does not pass this test, because one of them is Arm.
  check_cxx_source_compiles("
    #if !defined(__x86_64__) && !defined(_M_X64)
    #error Not x86-64
    #endif
    int main() { return 0; }" DC_TARGET_IS_X86_64)

  if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" AND NOT MSVC)
    set(exact -ffp-contract=off -fno-trapping-math -fno-math-errno)
    set(avx2 -mavx2 -mfma)
    set(avx512 -mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma -mprefer-vector-width=512)
  else()
    set(exact "")
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      set(exact /clang:-ffp-contract=off)
    endif()
    set(avx2 /arch:AVX2)
    set(avx512 /arch:AVX512)
  endif()

  target_sources(${target} PRIVATE ${ARG_BASE})
  set_source_files_properties(${ARG_BASE} PROPERTIES COMPILE_OPTIONS "${exact}")
  if(DC_TARGET_IS_X86_64)
    target_sources(${target} PRIVATE ${ARG_AVX2} ${ARG_AVX512})
    set_source_files_properties(${ARG_AVX2} PROPERTIES COMPILE_OPTIONS "${exact};${avx2}")
    set_source_files_properties(${ARG_AVX512} PROPERTIES COMPILE_OPTIONS "${exact};${avx512}")
    target_compile_definitions(${target} PRIVATE ${ARG_DEFINE}=1)
  endif()
endfunction()
