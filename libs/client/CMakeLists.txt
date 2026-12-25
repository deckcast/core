# SPDX-License-Identifier: GPL-3.0-or-later
# dc_client: the client side of the connection kit: the link of a program to a DeckCast server, and the error form
# that the servers and the clients share.

dc_add_library(client
  SOURCES
    src/api_error.cpp
    src/server_link.cpp
  DEPS
    deckcast::base
    deckcast::net
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/api_error_test.cpp
    tests/server_link_test.cpp)
