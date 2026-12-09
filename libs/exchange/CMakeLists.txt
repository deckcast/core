# SPDX-License-Identifier: GPL-3.0-or-later
# dc_exchange: import and export of the libraries of other programs (playlist files, rekordbox XML
# and Serato) into a dc_library Library.

dc_add_library(exchange
  SOURCES
    src/common.cpp
    src/playlist_file.cpp
    src/rekordbox.cpp
    src/serato.cpp
  DEPS
    deckcast::base
    deckcast::library
  PRIVATE_DEPS
    deckcast::db
    deckcast::pugixml
  TESTS
    tests/playlist_file_test.cpp
    tests/rekordbox_test.cpp
    tests/serato_test.cpp
  BENCHMARKS
    bench/exchange_bench.cpp)

if(TARGET dc_exchange_tests)
  target_include_directories(dc_exchange_tests PRIVATE src)
endif()
if(TARGET dc_exchange_bench)
  target_include_directories(dc_exchange_bench PRIVATE src)
endif()
