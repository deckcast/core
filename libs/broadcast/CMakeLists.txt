# SPDX-License-Identifier: GPL-3.0-or-later
# dc_broadcast: the rules and the data of a station, which Air, Roll and Backline share.

dc_add_library(broadcast
  SOURCES
    src/alarm.cpp
    src/alarm_log.cpp
    src/campaign.cpp
    src/campaign_store.cpp
    src/clockwheel.cpp
    src/day_log.cpp
    src/day_summary.cpp
    src/inbox.cpp
    src/local_plan_store.cpp
    src/moderation.cpp
    src/plan_store.cpp
    src/recording_index.cpp
    src/reports.cpp
    src/rotation.cpp
    src/rundown.cpp
    src/rundown_edit.cpp
    src/runner.cpp
    src/schedule.cpp
    src/schema.cpp
    src/script.cpp
    src/script_store.cpp
    src/segment_timer.cpp
  DEPS
    deckcast::base
    deckcast::db
  TESTS
    tests/alarm_test.cpp
    tests/campaign_test.cpp
    tests/day_log_test.cpp
    tests/day_summary_test.cpp
    tests/inbox_test.cpp
    tests/plan_store_test.cpp
    tests/recording_index_test.cpp
    tests/reports_test.cpp
    tests/rotation_test.cpp
    tests/rundown_edit_test.cpp
    tests/rundown_test.cpp
    tests/runner_test.cpp
    tests/schedule_test.cpp
    tests/script_test.cpp
    tests/segment_timer_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/broadcast_bench.cpp)

if(TARGET dc_broadcast_tests)
  # The store tests use the server settings of the dc_db tests.
  target_include_directories(dc_broadcast_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
endif()
