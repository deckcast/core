# SPDX-License-Identifier: GPL-3.0-or-later
# dc_broadcast_ui: the screens of the broadcast kit, which Air and Roll share. Layer 5: it uses dc_broadcast and dc_app.

dc_add_library(broadcast_ui
  SOURCES
    src/channel_clock.cpp
    src/clockwheel_page.cpp
    src/day_log_page.cpp
    src/drift_chart.cpp
    src/hour_strip.cpp
    src/rundown_page.cpp
    src/schedule_page.cpp
    src/state_table.cpp
    src/station_fields.cpp
    src/station_link.cpp
    src/station_page.cpp
    src/station_text.cpp
  DEPS
    deckcast::app
    deckcast::base
    deckcast::broadcast
    deckcast::db
    deckcast::ui
  TESTS
    tests/channel_clock_test.cpp
    tests/clockwheel_page_test.cpp
    tests/day_log_page_test.cpp
    tests/golden_test.cpp
    tests/rundown_page_test.cpp
    tests/schedule_page_test.cpp
    tests/station_link_test.cpp
    tests/station_page_test.cpp
  BENCHMARKS
    bench/broadcast_ui_bench.cpp)

# The tests and the benchmarks use the test window of dc_app and the database file of dc_db. The tests also use the
# pictures of dc_ui.
foreach(target dc_broadcast_ui_tests dc_broadcast_ui_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE
      ${PROJECT_SOURCE_DIR}/libs/app/tests ${PROJECT_SOURCE_DIR}/libs/db/tests)
  endif()
endforeach()
if(TARGET dc_broadcast_ui_tests)
  target_include_directories(dc_broadcast_ui_tests PRIVATE ${PROJECT_SOURCE_DIR}/libs/ui/tests)
  target_compile_definitions(dc_broadcast_ui_tests PRIVATE
    DC_BROADCAST_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
endif()
