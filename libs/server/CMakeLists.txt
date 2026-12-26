# SPDX-License-Identifier: GPL-3.0-or-later
# dc_server: the server side of the connection kit: routes, live connections,
# roles, tokens, pairing and settings. The web server uses Drogon and
# is optional: DC_WITH_SERVER.

if(DC_WITH_SERVER)
  set(_dc_web_server src/drogon_server.cpp)
  set(_dc_web_server_deps Drogon::Drogon)
else()
  set(_dc_web_server src/no_web_server.cpp)
  set(_dc_web_server_deps "")
endif()

dc_add_library(server
  SOURCES
    src/accounts.cpp
    src/certificate.cpp
    src/http.cpp
    src/live.cpp
    src/pairing.cpp
    src/password_sign_in.cpp
    src/roles.cpp
    src/router.cpp
    src/screen_desk.cpp
    src/secrets.cpp
    src/server.cpp
    src/settings.cpp
    src/sign_in.cpp
    src/tokens.cpp
    ${_dc_web_server}
  DEPS
    deckcast::base
    deckcast::client
    deckcast::db
    deckcast::net
  PRIVATE_DEPS
    deckcast::openssl_crypto
    nlohmann_json::nlohmann_json
    ${_dc_web_server_deps}
  TESTS
    tests/accounts_test.cpp
    tests/certificate_test.cpp
    tests/http_test.cpp
    tests/live_test.cpp
    tests/pairing_test.cpp
    tests/password_sign_in_test.cpp
    tests/roles_test.cpp
    tests/router_test.cpp
    tests/screen_desk_test.cpp
    tests/server_test.cpp
    tests/settings_test.cpp
    tests/tokens_test.cpp
    tests/web_server_test.cpp
  TEST_LOCK database_servers
  BENCHMARKS
    bench/server_bench.cpp)

if(WIN32 AND DC_WITH_SERVER)
  target_link_libraries(dc_server PRIVATE ws2_32)  # The test of the port uses sockets.
endif()

# The tests make a certificate with OpenSSL and use the database helpers of dc_db.
foreach(target dc_server_tests dc_server_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/libs/db/tests)
    target_link_libraries(${target} PRIVATE deckcast::openssl_crypto nlohmann_json::nlohmann_json)
  endif()
endforeach()
unset(_dc_web_server)
unset(_dc_web_server_deps)
