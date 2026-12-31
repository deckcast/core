# SPDX-License-Identifier: GPL-3.0-or-later
# dc_analog: LaserDisc and tape captures that a software decoder made: the reader of the file sets, the colour decoder, the
# decoder of the digital track and the exports. See docs/modules/analog.md.

dc_add_library(analog
  SOURCES
    src/capture.cpp
    src/colour.cpp
    src/disc_codes.cpp
    src/digital_image.cpp
    src/efm.cpp
    src/export.cpp
    src/metadata.cpp
    src/sample_file.cpp
    src/sound.cpp
  DEPS
    deckcast::base
    deckcast::fs
    deckcast::media
  PRIVATE_DEPS
    deckcast::db
    deckcast::formats
    nlohmann_json::nlohmann_json
  TESTS
    tests/capture_test.cpp
    tests/colour_test.cpp
    tests/efm_test.cpp
    tests/export_test.cpp
  TEST_DEPS
    deckcast::db
    deckcast::formats
  BENCHMARKS
    bench/analog_bench.cpp
  BENCH_DEPS
    deckcast::db)

# The tests and benchmarks use the generators of the tests and the table of EFM patterns.
foreach(target dc_analog_tests dc_analog_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()

