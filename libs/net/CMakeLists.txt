# SPDX-License-Identifier: GPL-3.0-or-later
# dc_net: HTTP with libcurl, rate limits and retries, and metadata lookups:
# MusicBrainz, the Cover Art Archive, Discogs and LRCLIB.

dc_add_library(net
  SOURCES
    src/curl_client.cpp
    src/discogs.cpp
    src/http.cpp
    src/lyrics.cpp
    src/metadata.cpp
    src/musicbrainz.cpp
    src/service.cpp
    src/sha1.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    CURL::libcurl
    nlohmann_json::nlohmann_json
  TESTS
    tests/curl_client_test.cpp
    tests/discogs_test.cpp
    tests/http_test.cpp
    tests/lyrics_test.cpp
    tests/metadata_test.cpp
    tests/musicbrainz_test.cpp
  BENCHMARKS
    bench/net_bench.cpp)
