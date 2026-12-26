# SPDX-License-Identifier: GPL-3.0-or-later
# dc_client: the client side of the connection kit: the links of a program to a DeckCast server, the pairing of
# a screen, the shared clock, and the error form that the servers and the clients share.

dc_add_library(client
  SOURCES
    src/address.cpp
    src/api_error.cpp
    src/karaoke_layout.cpp
    src/live_link.cpp
    src/pairing.cpp
    src/program_search.cpp
    src/reconnecting.cpp
    src/screen_link.cpp
    src/screen_lyrics.cpp
    src/screen_message.cpp
    src/server_link.cpp
    src/shared_clock.cpp
    src/slow_key.cpp
  DEPS
    deckcast::base
    deckcast::net
  PRIVATE_DEPS
    deckcast::openssl_crypto
    nlohmann_json::nlohmann_json
  TESTS
    tests/api_error_test.cpp
    tests/karaoke_layout_test.cpp
    tests/live_link_test.cpp
    tests/pairing_test.cpp
    tests/screen_link_test.cpp
    tests/screen_lyrics_test.cpp
    tests/screen_message_test.cpp
    tests/server_link_test.cpp
    tests/shared_clock_test.cpp
  BENCHMARKS
    bench/screen_message_bench.cpp)

# The test of the addresses uses a private header.
if(TARGET dc_client_tests)
  target_include_directories(dc_client_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
