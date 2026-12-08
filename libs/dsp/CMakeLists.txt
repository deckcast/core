# SPDX-License-Identifier: GPL-3.0-or-later
# dc_dsp: gain, fades, crossfader, biquad filters, equaliser and meters.

dc_add_library(dsp
  SOURCES
    src/biquad.cpp
    src/denormal.cpp
    src/eq.cpp
    src/fade.cpp
    src/gain.cpp
    src/meter.cpp
  DEPS
    deckcast::base
  TESTS
    tests/biquad_test.cpp
    tests/denormal_test.cpp
    tests/eq_test.cpp
    tests/fade_test.cpp
    tests/gain_test.cpp
    tests/meter_test.cpp
    tests/realtime_test.cpp
  TEST_DEPS
    deckcast::testing
  BENCHMARKS
    bench/dsp_bench.cpp)
