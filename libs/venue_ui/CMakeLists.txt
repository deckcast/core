# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue_ui: the screens of the venue kit, which Floor and Vox share. Layer 5: it uses dc_venue and dc_app.

# The page of the screens and the frame of the programs need dc_venue_screens and dc_venue_web, which are not there
# without the network.
if(DC_LIB_venue_screens)
  set(_dc_screens_sources src/quiz_screen.cpp src/screen_preview.cpp src/screens_link.cpp src/screens_page.cpp
    src/venue_program.cpp)
  set(_dc_screens_deps deckcast::net deckcast::venue_screens deckcast::venue_web)
  set(_dc_screens_tests tests/quiz_screen_test.cpp tests/screen_preview_test.cpp tests/screens_golden_test.cpp tests/screens_page_test.cpp
    tests/venue_program_test.cpp)
  set(_dc_screens_benchmarks bench/screens_page_bench.cpp)
else()
  set(_dc_screens_sources "")
  set(_dc_screens_deps "")
  set(_dc_screens_tests "")
  set(_dc_screens_benchmarks "")
endif()

dc_add_library(venue_ui
  SOURCES
    src/filler_page.cpp
    src/guest_mode_page.cpp
    src/guest_page.cpp
    src/id_table.cpp
    src/message_rota.cpp
    src/night_link.cpp
    src/night_page.cpp
    src/night_text.cpp
    src/night_timeline.cpp
    src/quiz_link.cpp
    src/quiz_page.cpp
    src/quiz_picture.cpp
    src/setting_fields.cpp
    ${_dc_screens_sources}
  DEPS
    deckcast::app
    deckcast::base
    deckcast::db
    deckcast::library
    deckcast::ui
    deckcast::venue
    ${_dc_screens_deps}
  TESTS
    tests/filler_page_test.cpp
    tests/golden_test.cpp
    tests/guest_mode_page_test.cpp
    tests/guest_page_test.cpp
    tests/message_rota_test.cpp
    tests/night_link_test.cpp
    tests/night_page_test.cpp
    tests/night_text_test.cpp
    tests/night_timeline_test.cpp
    tests/quiz_page_test.cpp
    tests/quiz_picture_test.cpp
    ${_dc_screens_tests}
  BENCHMARKS
    bench/quiz_page_bench.cpp
    bench/venue_ui_bench.cpp
    ${_dc_screens_benchmarks})

# The tests and the benchmarks use the test window of dc_app. They also use the helpers of dc_db, dc_server and
# dc_venue_screens, and the tests use those of dc_ui.
foreach(target dc_venue_ui_tests dc_venue_ui_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/libs/app/tests
      ${PROJECT_SOURCE_DIR}/libs/db/tests ${PROJECT_SOURCE_DIR}/libs/server/tests
      ${PROJECT_SOURCE_DIR}/libs/venue_screens/tests)
  endif()
endforeach()
if(TARGET dc_venue_ui_tests)
  target_include_directories(dc_venue_ui_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/libs/ui/tests ${PROJECT_SOURCE_DIR}/libs/ui/src)
  target_compile_definitions(dc_venue_ui_tests PRIVATE
    DC_VENUE_UI_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden")
endif()
foreach(name sources deps tests benchmarks)
  unset(_dc_screens_${name})
endforeach()
