# SPDX-License-Identifier: GPL-3.0-or-later
# dc_object: a client for the S3 API of object stores (AWS Signature Version 4, objects, multipart
# uploads, lists and presigned URLs), and the credential profiles of a computer.

dc_add_library(object
  SOURCES
    src/credentials.cpp
    src/crypto.cpp
    src/s3.cpp
    src/sigv4.cpp
    src/xml.cpp
  DEPS
    deckcast::base
    deckcast::net
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/crypto_test.cpp
    tests/credentials_test.cpp
    tests/s3_test.cpp
    tests/s3_server_test.cpp
    tests/sigv4_test.cpp
    tests/xml_test.cpp
  BENCHMARKS
    bench/object_bench.cpp)

if(TARGET dc_object_tests)
  target_include_directories(dc_object_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()
