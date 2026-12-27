# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue_screens: what the screens of a venue show, and the server that sends it to them. Floor and Vox share it.

dc_add_library(venue_screens
  SOURCES
    src/room_screens.cpp
    src/screen_service.cpp
    src/screen_show.cpp
    src/screen_store.cpp
  DEPS
    deckcast::base
    deckcast::client
    deckcast::db
    deckcast::net
    deckcast::server
  TESTS
    tests/room_screens_test.cpp
    tests/screen_service_test.cpp
    tests/screen_show_test.cpp
    tests/screen_store_test.cpp
  BENCHMARKS
    bench/venue_screens_bench.cpp)

# The tests and the benchmarks use the fake connections of dc_server and the helpers of dc_db.
foreach(target dc_venue_screens_tests dc_venue_screens_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/libs/server/tests ${PROJECT_SOURCE_DIR}/libs/db/tests)
  endif()
endforeach()
