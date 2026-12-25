# SPDX-License-Identifier: GPL-3.0-or-later
# deckcast::testing: helpers for test executables only. It replaces the global
# operator new to count allocations, so never link it into a product.

add_library(dc_testing STATIC src/alloc_guard.cpp)
add_library(deckcast::testing ALIAS dc_testing)
target_include_directories(dc_testing PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(dc_testing PUBLIC cxx_std_20)
# The short number types of deckcast/base/types.hpp.
target_link_libraries(dc_testing PUBLIC deckcast::base)
dc_set_warnings(dc_testing)

add_executable(dc_testing_tests tests/alloc_guard_test.cpp)
target_link_libraries(dc_testing_tests PRIVATE dc_testing GTest::gtest_main)
dc_set_warnings(dc_testing_tests)
gtest_discover_tests(dc_testing_tests DISCOVERY_TIMEOUT ${DC_TEST_DISCOVERY_TIMEOUT} PROPERTIES LABELS unit)
