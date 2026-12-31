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
    src/rf/bit_detector.cpp
    src/rf/digital_slicer.cpp
    src/rf/field_finder.cpp
    src/rf/field_renderer.cpp
    src/rf/kernels.cpp
    src/rf/rf_decode.cpp
    src/rf/rf_demodulator.cpp
    src/rf/rf_source.cpp
    src/rf/rf_standard.cpp
    src/rf/sound_renderer.cpp
    src/rf/tape_colour.cpp
    src/rf/tbc_writer.cpp
    src/sound.cpp
  DEPS
    deckcast::base
    deckcast::fs
    deckcast::media
  PRIVATE_DEPS
    deckcast::db
    deckcast::dsp
    deckcast::formats
    nlohmann_json::nlohmann_json
  TESTS
    tests/capture_test.cpp
    tests/colour_test.cpp
    tests/efm_test.cpp
    tests/export_test.cpp
    tests/rf_decode_test.cpp
    tests/rf_parts_test.cpp
    tests/rf_source_test.cpp
  TEST_DEPS
    deckcast::db
    deckcast::dsp
    deckcast::formats
  BENCHMARKS
    bench/analog_bench.cpp
  BENCH_DEPS
    deckcast::db
    deckcast::dsp)

dc_add_cpu_versions(dc_analog
  DEFINE DC_ANALOG_X86_KERNELS
  BASE src/rf/kernels_base.cpp
  AVX2 src/rf/kernels_avx2.cpp
  AVX512 src/rf/kernels_avx512.cpp)

# The tests and benchmarks use the generators of the tests and the table of EFM patterns.
foreach(target dc_analog_tests dc_analog_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()

