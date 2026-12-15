# SPDX-License-Identifier: GPL-3.0-or-later
# dc_mastering: the mastering chain for tracks and albums: filters, EQ, three-band compression,
# loudness normalisation, limiting and dither, and the export of an album to a DDP master.

dc_add_library(mastering
  SOURCES
    src/disc.cpp
    src/mastering.cpp
    src/timecode.cpp
    src/timeline.cpp
    src/timeline_render.cpp
  DEPS
    deckcast::base
    deckcast::cd
    deckcast::dsp
    deckcast::formats
    deckcast::fx
  TESTS
    tests/disc_test.cpp
    tests/mastering_test.cpp
    tests/timecode_test.cpp
    tests/timeline_test.cpp
    tests/timeline_render_test.cpp
  TEST_DEPS
    deckcast::testing
  BENCHMARKS
    bench/mastering_bench.cpp
    bench/timeline_bench.cpp
    bench/timeline_render_bench.cpp)
