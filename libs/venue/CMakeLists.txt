# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue: the rules and the data of a night in a venue and its singers, which Floor and Vox share.

dc_add_library(venue
  SOURCES
    src/night.cpp
    src/night_series.cpp
    src/night_series_store.cpp
    src/night_store.cpp
    src/schema.cpp
    src/singer_player.cpp
    src/singer_store.cpp
    src/singers.cpp
    src/venue_player.cpp
    src/venue_store.cpp
  DEPS
    deckcast::base
    deckcast::db
  TESTS
    tests/night_test.cpp
    tests/night_series_store_test.cpp
    tests/night_series_test.cpp
    tests/night_store_test.cpp
    tests/singer_player_test.cpp
    tests/singer_store_test.cpp
    tests/singers_test.cpp
    tests/venue_player_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/venue_bench.cpp)

if(TARGET dc_venue_tests)
  # The store tests use the server settings of the dc_db tests.
  target_include_directories(dc_venue_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
