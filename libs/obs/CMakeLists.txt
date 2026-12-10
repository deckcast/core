# SPDX-License-Identifier: GPL-3.0-or-later
# dc_obs: a client of the OBS Studio WebSocket server (obs-websocket 5) over its own WebSocket
# client (RFC 6455, ws:// only). It contains no OBS code.

dc_add_library(obs
  SOURCES
    src/client.cpp
    src/frame.cpp
    src/socket.cpp
    src/websocket.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/client_test.cpp
    tests/frame_test.cpp
    tests/websocket_test.cpp
  TEST_DEPS
    nlohmann_json::nlohmann_json)

if(WIN32)
  target_link_libraries(dc_obs PRIVATE ws2_32)
endif()
if(TARGET dc_obs_tests)
  target_include_directories(dc_obs_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
