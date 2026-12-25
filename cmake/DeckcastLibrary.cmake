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
