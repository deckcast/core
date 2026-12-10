# SPDX-License-Identifier: GPL-3.0-or-later
# dc_mastering: the mastering chain for tracks and albums: filters, EQ, three-band compression,
# loudness normalisation, limiting and dither.

dc_add_library(mastering
  SOURCES
    src/mastering.cpp
  DEPS
    deckcast::base
    deckcast::dsp
    deckcast::formats
  TESTS
    tests/mastering_test.cpp
  BENCHMARKS
    bench/mastering_bench.cpp)
