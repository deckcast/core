# SPDX-License-Identifier: GPL-3.0-or-later
# dc_library: the music library (tracks, playlists, crates, history and search) in a dc_db database.

dc_add_library(library
  SOURCES
    src/guest_drive.cpp
    src/library.cpp
    src/schema_sqlite.cpp
    src/schema_servers.cpp
    src/track_match.cpp
  DEPS
    deckcast::base
    deckcast::db
  PRIVATE_DEPS
    deckcast::tags
  TESTS
    tests/guest_drive_test.cpp
    tests/library_test.cpp
    tests/playlist_test.cpp
    tests/search_test.cpp
    tests/track_match_test.cpp
  TEST_DEPS
    deckcast::formats
    deckcast::tags
  TEST_LOCK database_servers
  BENCHMARKS
    bench/library_bench.cpp
  BENCH_DEPS
    deckcast::formats
    deckcast::tags)

if(TARGET dc_library_tests)
  # The server tests use the server settings of the dc_db tests. The migration test uses the
  # internal schema header.
  target_include_directories(dc_library_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests src)
endif()
