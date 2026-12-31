# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue: the rules and the data of a night in a venue and its singers, which Floor and Vox share.

dc_add_library(venue
  SOURCES
    src/guest_desk.cpp
    src/guest_store.cpp
    src/mix_player.cpp
    src/night.cpp
    src/night_series.cpp
    src/night_series_store.cpp
    src/night_store.cpp
    src/quiz.cpp
    src/quiz_host.cpp
    src/quiz_source.cpp
    src/quiz_store.cpp
    src/schema.cpp
    src/singer_player.cpp
    src/singer_store.cpp
    src/singers.cpp
    src/song_pool.cpp
    src/song_search.cpp
    src/song_source.cpp
    src/venue_player.cpp
    src/venue_store.cpp
  DEPS
    deckcast::base
    deckcast::db
    deckcast::library
  TESTS
    tests/guest_desk_test.cpp
    tests/guest_store_test.cpp
    tests/mix_player_test.cpp
    tests/night_test.cpp
    tests/night_series_store_test.cpp
    tests/night_series_test.cpp
    tests/night_store_test.cpp
    tests/quiz_host_test.cpp
    tests/quiz_source_test.cpp
    tests/quiz_store_test.cpp
    tests/quiz_test.cpp
    tests/singer_player_test.cpp
    tests/singer_store_test.cpp
    tests/singers_test.cpp
    tests/song_pool_test.cpp
    tests/song_search_test.cpp
    tests/song_source_test.cpp
    tests/venue_player_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/venue_bench.cpp)

if(TARGET dc_venue_tests)
  # The store tests use the server settings of the dc_db tests.
  target_include_directories(dc_venue_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()

if(TARGET dc_venue_bench)
  # The benchmarks use the synthetic songs of the tests, and the database file of the dc_db tests.
  target_include_directories(dc_venue_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
