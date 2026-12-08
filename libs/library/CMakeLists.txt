# SPDX-License-Identifier: GPL-3.0-or-later
# dc_library: the music library (tracks, playlists, crates, history and search) in a dc_db database.

dc_add_library(library
  SOURCES
    src/library.cpp
    src/schema_sqlite.cpp
  DEPS
    deckcast::base
    deckcast::db
  PRIVATE_DEPS
    deckcast::tags
  TESTS
    tests/library_test.cpp
    tests/playlist_test.cpp
    tests/search_test.cpp
  TEST_DEPS
    deckcast::formats
    deckcast::tags
  BENCHMARKS
    bench/library_bench.cpp)
