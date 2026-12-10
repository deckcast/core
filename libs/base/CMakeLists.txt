# SPDX-License-Identifier: GPL-3.0-or-later
# dc_base: error type, logging, paths, program folders, settings, threads and lock-free buffers.

dc_add_library(base
  SOURCES
    src/clock.cpp
    src/crypto.cpp
    src/folders.cpp
    src/log.cpp
    src/path.cpp
    src/result.cpp
    src/settings.cpp
    src/sha1.cpp
    src/thread_pool.cpp
  DEPS
    Threads::Threads
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/clock_test.cpp
    tests/crypto_test.cpp
    tests/folders_test.cpp
    tests/log_test.cpp
    tests/path_test.cpp
    tests/result_test.cpp
    tests/ring_buffer_test.cpp
    tests/settings_test.cpp
    tests/thread_pool_test.cpp
  BENCHMARKS
    bench/ring_buffer_bench.cpp)
