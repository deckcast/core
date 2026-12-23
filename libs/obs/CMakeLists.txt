# SPDX-License-Identifier: GPL-3.0-or-later
# dc_obs: a client of the OBS Studio WebSocket server (obs-websocket 5) over the WebSocket client of
# dc_net. It contains no OBS code.

dc_add_library(obs
  SOURCES
    src/client.cpp
  DEPS
    deckcast::base
    deckcast::net
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/client_test.cpp
  TEST_DEPS
    nlohmann_json::nlohmann_json)
