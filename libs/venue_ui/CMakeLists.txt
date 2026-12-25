# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue_ui: the screens of the venue kit, which Floor and Vox share. Layer 5: it uses dc_venue and dc_app.

dc_add_library(venue_ui
  SOURCES
    src/night_link.cpp
    src/night_page.cpp
    src/night_text.cpp
    src/night_timeline.cpp
  DEPS
    deckcast::app
    deckcast::base
    deckcast::db
    deckcast::ui
    deckcast::venue
  TESTS
    tests/golden_test.cpp
    tests/night_link_test.cpp
    tests/night_page_test.cpp
    tests/night_text_test.cpp
    tests/night_timeline_test.cpp
  BENCHMARKS
    bench/venue_ui_bench.cpp)

if(TARGET dc_venue_ui_tests)
  # The tests use the helpers of the dc_ui and dc_db tests.
  target_include_directories(dc_venue_ui_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/libs/ui/tests ${PROJECT_SOURCE_DIR}/libs/db/tests)
  target_compile_definitions(dc_venue_ui_tests PRIVATE
    DC_VENUE_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
endif()
