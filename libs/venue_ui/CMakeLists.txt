# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue_ui: the screens of the venue kit, which Floor and Vox share. Layer 5: it uses dc_venue and dc_app.

dc_add_library(venue_ui
  SOURCES
    src/filler_page.cpp
    src/guest_mode_page.cpp
    src/guest_page.cpp
    src/id_table.cpp
    src/night_link.cpp
    src/night_page.cpp
    src/night_text.cpp
    src/night_timeline.cpp
    src/setting_fields.cpp
  DEPS
    deckcast::app
    deckcast::base
    deckcast::db
    deckcast::library
    deckcast::ui
    deckcast::venue
  TESTS
    tests/filler_page_test.cpp
    tests/golden_test.cpp
    tests/guest_mode_page_test.cpp
    tests/guest_page_test.cpp
    tests/night_link_test.cpp
    tests/night_page_test.cpp
    tests/night_text_test.cpp
    tests/night_timeline_test.cpp
  BENCHMARKS
    bench/venue_ui_bench.cpp)

# The tests and the benchmarks use the test window of dc_app. The tests also use the helpers of dc_ui and dc_db.
foreach(target dc_venue_ui_tests dc_venue_ui_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/libs/app/tests)
  endif()
endforeach()
if(TARGET dc_venue_ui_tests)
  target_include_directories(dc_venue_ui_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/libs/ui/tests ${PROJECT_SOURCE_DIR}/libs/db/tests)
  target_compile_definitions(dc_venue_ui_tests PRIVATE
    DC_VENUE_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
endif()
