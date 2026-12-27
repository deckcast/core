# SPDX-License-Identifier: GPL-3.0-or-later
# Tests the kit rules of Kits.cmake. Usage: cmake -P cmake/tests/kits_test.cmake
cmake_minimum_required(VERSION 3.25)
include(${CMAKE_CURRENT_LIST_DIR}/../Kits.cmake)

# expect_permitted(<library> <used>)
# Fails when the rules do not let <library> use <used>.
function(expect_permitted library used)
  dc_kit_error(${library} ${used} error)
  if(error)
    message(SEND_ERROR "Expected a permitted link: ${error}")
  endif()
endfunction()

# expect_forbidden(<library> <used>)
# Fails when the rules let <library> use <used>.
function(expect_forbidden library used)
  dc_kit_error(${library} ${used} error)
  if(NOT error)
    message(SEND_ERROR "Expected a forbidden link: dc_${library} to dc_${used}")
  endif()
endfunction()

# expect_configure(<library> <used> <succeeds>)
# Configures the kit_links project and fails when its result is not <succeeds>.
function(expect_configure library used succeeds)
  execute_process(
    COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/kit_links -B ${work}/links_${library}_${used}
            -DLIBRARY=${library} -DUSED=${used}
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE output)
  if(succeeds AND NOT result EQUAL 0)
    message(SEND_ERROR "The configure step failed for dc_${library} to dc_${used}:\n${output}")
  elseif(NOT succeeds AND (result EQUAL 0 OR NOT output MATCHES "break the kit rules"))
    message(SEND_ERROR "The configure step did not stop for dc_${library} to dc_${used}:\n${output}")
  endif()
endfunction()

expect_permitted(audio media)
expect_permitted(library tags)
expect_permitted(mastering fx)
expect_permitted(assets client)
expect_permitted(app ui)
expect_permitted(ui base)
expect_permitted(net base)
expect_permitted(visual ui)
expect_permitted(venue_ui venue)
expect_permitted(venue_ui venue_screens)
expect_permitted(venue_screens server)
expect_permitted(venue_ui visual)
expect_permitted(disc_ui app)

expect_forbidden(ui net)           # The GUI kit can use only dc_base.
expect_forbidden(library assets)
expect_forbidden(assets library)
expect_forbidden(fs library)
expect_forbidden(audio cd)
expect_forbidden(venue broadcast)
expect_forbidden(broadcast ui)
expect_forbidden(venue venue_ui)   # A kit does not use its own screens.
expect_forbidden(broadcast_ui venue_ui)
expect_forbidden(ui visual)
expect_forbidden(audio not_a_library)

string(RANDOM LENGTH 8 suffix)
if(DEFINED ENV{TMPDIR})
  set(work $ENV{TMPDIR}/dc_kits_${suffix})
else()
  set(work ${CMAKE_CURRENT_BINARY_DIR}/dc_kits_${suffix})
endif()
expect_configure(audio media TRUE)
expect_configure(audio cd FALSE)

# The include check finds a forbidden header, also with spaces in the line, and ignores tests.
file(WRITE ${work}/tree/libs/audio/src/bad.cpp "#  include <deckcast/cd/toc.hpp>\n#include <deckcast/dsp/fft.hpp>\n")
file(WRITE ${work}/tree/libs/audio/tests/ok_test.cpp "#include <deckcast/cd/toc.hpp>\n")
dc_check_kit_includes(${work}/tree errors)
list(LENGTH errors count)
if(NOT count EQUAL 1 OR NOT errors MATCHES "libs/audio/src/bad.cpp: dc_audio")
  message(SEND_ERROR "The include check gave: ${errors}")
endif()

file(REMOVE_RECURSE ${work})
message(STATUS "The kit rule tests ended.")
