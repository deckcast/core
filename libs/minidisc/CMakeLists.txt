# SPDX-License-Identifier: GPL-3.0-or-later
# dc_minidisc: MiniDisc mastering and ripping: titles and groups, the UTOC, the track layout of a disc,
# AEA (ATRAC1) files and the NetMD USB protocol.

dc_add_library(minidisc
  SOURCES
    src/aea.cpp
    src/layout.cpp
    src/netmd.cpp
    src/titles.cpp
    src/utoc.cpp
  DEPS
    deckcast::base
  TESTS
    tests/aea_test.cpp
    tests/layout_test.cpp
    tests/netmd_test.cpp
    tests/titles_test.cpp
    tests/utoc_test.cpp
  BENCHMARKS
    bench/minidisc_bench.cpp)
