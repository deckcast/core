# SPDX-License-Identifier: GPL-3.0-or-later
# dc_mastering: the mastering chain for tracks and albums: filters, EQ, three-band compression,
# loudness normalisation, limiting and dither, and the export of an album to a DDP master.

dc_add_library(mastering
  SOURCES
    src/disc.cpp
    src/mastering.cpp
  DEPS
    deckcast::base
    deckcast::cd
    deckcast::dsp
    deckcast::formats
  TESTS
    tests/disc_test.cpp
    tests/mastering_test.cpp
  BENCHMARKS
    bench/mastering_bench.cpp)
