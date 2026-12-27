# SPDX-License-Identifier: GPL-3.0-or-later
# dc_venue_web: the web page for the phones of the guests, with the rules of dc_venue and the server of dc_server.

# The files of the page go into the library, so that a program has no folder with web files.
set(_dc_page_sources "")
foreach(_dc_part IN ITEMS html css js)
  set(_dc_input ${CMAKE_CURRENT_SOURCE_DIR}/page/guest.${_dc_part})
  set(_dc_output ${CMAKE_CURRENT_BINARY_DIR}/guest_${_dc_part}.cpp)
  add_custom_command(
    OUTPUT ${_dc_output}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${_dc_input} -DOUTPUT=${_dc_output}
            -DNAMESPACE=dc::venue_web::detail -DSYMBOL=guest_${_dc_part} -P ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
    DEPENDS ${_dc_input} ${PROJECT_SOURCE_DIR}/cmake/EmbedFile.cmake
    COMMENT "Embedding guest.${_dc_part} in dc_venue_web"
    VERBATIM)
  list(APPEND _dc_page_sources ${_dc_output})
endforeach()

dc_add_library(venue_web
  SOURCES
    src/guest_service.cpp
    src/guest_site.cpp
    ${_dc_page_sources}
  DEPS
    deckcast::base
    deckcast::client
    deckcast::db
    deckcast::library
    deckcast::server
    deckcast::venue
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/guest_service_test.cpp
    tests/guest_site_test.cpp
  TEST_DEPS
    deckcast::net
    nlohmann_json::nlohmann_json
  BENCHMARKS
    bench/guest_site_bench.cpp)

foreach(target dc_venue_web_tests dc_venue_web_bench)
  if(TARGET ${target})
    # The tests use the database helpers of dc_db, and the synthetic nights and songs of dc_venue.
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests ${PROJECT_SOURCE_DIR}/libs/venue/tests)
  endif()
endforeach()
unset(_dc_page_sources)
unset(_dc_input)
unset(_dc_output)
