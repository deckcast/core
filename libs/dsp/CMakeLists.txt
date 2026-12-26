# SPDX-License-Identifier: GPL-3.0-or-later
# dc_dsp: gain, fades, DSD to PCM, DST and HDCD decoding, crossfader, biquad filters, equaliser, linear-phase FIR filters, meters, loudness, FFT, dynamics, dither and a delay with a variable length.

dc_add_library(dsp
  SOURCES
    src/biquad.cpp
    src/denormal.cpp
    src/dither.cpp
    src/dsd.cpp
    src/dsd_edit.cpp
    src/dst.cpp
    src/dst_encoder.cpp
    src/dynamics.cpp
    src/eq.cpp
    src/fade.cpp
    src/fft.cpp
    src/gain.cpp
    src/hdcd.cpp
    src/linear_phase.cpp
    src/loudness.cpp
    src/meter.cpp
    src/stretch_delay.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    deckcast::ebur128
    deckcast::pffft
  TESTS
    tests/biquad_test.cpp
    tests/denormal_test.cpp
    tests/dither_test.cpp
    tests/dsd_edit_test.cpp
    tests/dsd_test.cpp
    tests/dst_encoder_test.cpp
    tests/dst_test.cpp
    tests/dynamics_test.cpp
    tests/eq_test.cpp
    tests/fade_test.cpp
    tests/fft_test.cpp
    tests/gain_test.cpp
    tests/hdcd_test.cpp
    tests/linear_phase_test.cpp
    tests/pcm_to_dsd_test.cpp
    tests/processor_test.cpp
    tests/loudness_test.cpp
    tests/meter_test.cpp
    tests/realtime_test.cpp
    tests/stretch_delay_test.cpp
  TEST_DEPS
    deckcast::testing
  BENCHMARKS
    bench/dsp_bench.cpp)

# The DST test vectors.
if(DC_BUILD_TESTS)
  target_compile_definitions(dc_dsp_tests PRIVATE DC_DST_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/dst")
endif()
if(TARGET dc_dsp_bench)
  target_compile_definitions(dc_dsp_bench PRIVATE DC_DST_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/dst")
endif()

# Golden tests: compare the output with reference files from tools/make_dsp_golden.py.
if(DC_BUILD_TESTS)
  add_executable(dc_dsp_golden_tests tests/golden_test.cpp)
  target_link_libraries(dc_dsp_golden_tests PRIVATE dc_dsp deckcast::formats GTest::gtest_main)
  target_compile_definitions(dc_dsp_golden_tests PRIVATE DC_DSP_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
  dc_set_warnings(dc_dsp_golden_tests)
  gtest_discover_tests(dc_dsp_golden_tests DISCOVERY_TIMEOUT ${DC_TEST_DISCOVERY_TIMEOUT} PROPERTIES LABELS golden)
endif()
