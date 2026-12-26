# SPDX-License-Identifier: GPL-3.0-or-later
# dc_net: HTTP with libcurl, rate limits and retries, a WebSocket client (RFC 6455), the search
# for programs on the local network (multicast DNS), and metadata lookups:
# MusicBrainz, the Cover Art Archive, Discogs, LRCLIB and AcoustID.

# The application key of AcoustID comes from the environment variable DECKCAST_ACOUSTID_API_KEY when
# CMake configures the build (the release jobs set it from the secret of the organization). It goes to a
# generated source file in the build folder, never to the cache or the source tree. Without it, the
# program has no key, and the online lookup is off until a setting gives one.
set(DC_ACOUSTID_APP_KEY "$ENV{DECKCAST_ACOUSTID_API_KEY}")
if(NOT DC_ACOUSTID_APP_KEY MATCHES "^[A-Za-z0-9_-]*$")
  message(WARNING "DECKCAST_ACOUSTID_API_KEY has characters that an AcoustID key cannot have. The build has no key.")
  set(DC_ACOUSTID_APP_KEY "")
endif()
if(DC_ACOUSTID_APP_KEY STREQUAL "")
  message(STATUS "dc_net: no AcoustID application key (DECKCAST_ACOUSTID_API_KEY is not set)")
else()
  message(STATUS "dc_net: the build has an AcoustID application key")
endif()
set(_dc_acoustid_key_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/acoustid_key.cpp")
configure_file(src/acoustid_key.cpp.in "${_dc_acoustid_key_cpp}" @ONLY)
unset(DC_ACOUSTID_APP_KEY)

# The encrypted WebSocket connections need OpenSSL. Without it, connect_websocket() refuses them.
if(TARGET deckcast::openssl_ssl)
  set(_dc_net_tls src/tls.cpp)
  set(_dc_net_tls_deps deckcast::openssl_ssl)
else()
  set(_dc_net_tls src/no_tls.cpp)
  set(_dc_net_tls_deps "")
endif()

dc_add_library(net
  SOURCES
    ${_dc_acoustid_key_cpp}
    src/acoustid.cpp
    src/curl_client.cpp
    src/datagram_socket.cpp
    src/discogs.cpp
    src/dns_message.cpp
    src/http.cpp
    src/local_service.cpp
    src/lyrics.cpp
    src/metadata.cpp
    src/musicbrainz.cpp
    src/service.cpp
    src/service_records.cpp
    src/socket.cpp
    ${_dc_net_tls}
    src/websocket.cpp
    src/websocket_frame.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    CURL::libcurl
    ${_dc_net_tls_deps}
    nlohmann_json::nlohmann_json
  TESTS
    tests/acoustid_test.cpp
    tests/curl_client_test.cpp
    tests/discogs_test.cpp
    tests/dns_message_test.cpp
    tests/http_test.cpp
    tests/local_service_test.cpp
    tests/lyrics_test.cpp
    tests/metadata_test.cpp
    tests/musicbrainz_test.cpp
    tests/websocket_frame_test.cpp
    tests/websocket_test.cpp
  BENCHMARKS
    bench/net_bench.cpp)
unset(_dc_net_tls)
unset(_dc_net_tls_deps)

if(WIN32)
  target_link_libraries(dc_net PRIVATE ws2_32 iphlpapi)
endif()
# The tests and the benchmarks use the private frames, sockets and DNS messages.
foreach(target dc_net_tests dc_net_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  endif()
endforeach()
