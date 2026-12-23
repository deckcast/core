# SPDX-License-Identifier: GPL-3.0-or-later
# dc_broadcast: the rules and the data of a station, which Air, Roll and Backline share.

dc_add_library(broadcast
  SOURCES
    src/local_plan_store.cpp
    src/plan_store.cpp
    src/schedule.cpp
    src/schema.cpp
  DEPS
    deckcast::base
    deckcast::db
  TESTS
    tests/plan_store_test.cpp
    tests/schedule_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/broadcast_bench.cpp)

if(TARGET dc_broadcast_tests)
  # The store tests use the server settings of the dc_db tests.
  target_include_directories(dc_broadcast_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
