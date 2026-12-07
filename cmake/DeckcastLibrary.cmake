# SPDX-License-Identifier: GPL-3.0-or-later
# Helper that adds one DeckCast core library and its tests.

# dc_add_library(<name> SOURCES <files...> [DEPS <targets...>] [PRIVATE_DEPS <targets...>]
#                [TESTS <files...>] [TEST_DEPS <targets...>])
# Makes the target dc_<name>, the alias deckcast::<name>, and, when
# DC_BUILD_TESTS is ON, the test executable dc_<name>_tests.
function(dc_add_library name)
  cmake_parse_arguments(ARG "" "" "SOURCES;DEPS;PRIVATE_DEPS;TESTS;TEST_DEPS" ${ARGN})
  set(target dc_${name})

  add_library(${target} ${ARG_SOURCES})
  add_library(deckcast::${name} ALIAS ${target})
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
    gtest_discover_tests(${target}_tests PROPERTIES LABELS unit)
  endif()
endfunction()
