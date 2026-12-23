# SPDX-License-Identifier: GPL-3.0-or-later
# dc_base: About data, error type, logging, paths, program folders, settings, mounted drives, schedules, threads and
# lock-free buffers.

dc_add_library(base
  SOURCES
    src/about.cpp
    src/clock.cpp
    src/crypto.cpp
    src/drives.cpp
    src/file_bytes.cpp
    src/folders.cpp
    src/hash.cpp
    src/log.cpp
    src/md5.cpp
    src/path.cpp
    src/process.cpp
    src/result.cpp
    src/schedule.cpp
    src/settings.cpp
    src/sha1.cpp
    src/text.cpp
    src/thread_pool.cpp
  DEPS
    Threads::Threads
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
    deckcast::xxhash
  TESTS
    tests/about_test.cpp
    tests/byte_order_test.cpp
    tests/cancel_test.cpp
    tests/civil_test.cpp
    tests/clock_test.cpp
    tests/crypto_test.cpp
    tests/drives_test.cpp
    tests/file_bytes_test.cpp
    tests/folders_test.cpp
    tests/hash_test.cpp
    tests/log_test.cpp
    tests/path_test.cpp
    tests/process_test.cpp
    tests/result_test.cpp
    tests/ring_buffer_test.cpp
    tests/schedule_test.cpp
    tests/settings_test.cpp
    tests/text_test.cpp
    tests/thread_pool_test.cpp
    tests/types_test.cpp
  BENCHMARKS
    bench/crypto_bench.cpp
    bench/drives_bench.cpp
    bench/file_bytes_bench.cpp
    bench/ring_buffer_bench.cpp
    bench/schedule_bench.cpp)

if(TARGET dc_base_tests)
  # The About data of the tests comes from a fake vcpkg share folder, so that the tests do not depend on the
  # packages of the build. See cmake/About.cmake.
  dc_about_add_component(NAME test-model KIND model VERSION 3 LICENSE CC-BY-4.0
                         LICENSE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/about_fixture/model-licence.txt")
  dc_add_about(dc_base_tests
    FUNCTION dc::test::about_fixture
    PRODUCT "DeckCast Test"
    VERSION 1.2.3
    DESCRIPTION "The test program of dc_base"
    REPOSITORY https://github.com/deckcast/core
    LICENSE GPL-3.0-or-later
    LICENSE_FILE "${PROJECT_SOURCE_DIR}/LICENSE"
    VCPKG_SHARE "${CMAKE_CURRENT_SOURCE_DIR}/tests/about_fixture/share")
endif()

# restart_elevated() uses ShellExecuteExW (shell32) and process_is_elevated() the token functions (advapi32).
if(WIN32)
  target_link_libraries(dc_base PRIVATE shell32 advapi32)
endif()

# The drive list of each operating system (drives.hpp).
if(WIN32)
  target_sources(dc_base PRIVATE src/platform/windows/drives.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_base PRIVATE src/platform/linux/drives.cpp)
elseif(APPLE)
  target_sources(dc_base PRIVATE src/platform/macos/drives.cpp)
  target_link_libraries(dc_base PRIVATE "-framework CoreFoundation" "-framework DiskArbitration")
else()
  target_sources(dc_base PRIVATE src/platform/other/drives.cpp)
endif()

# The IANA time zones of C++20 (std::chrono::locate_zone). Some standard libraries do not have them
# yet; then only UTC and fixed offsets are available.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "${CMAKE_CXX_FLAGS}")
check_cxx_source_compiles([[
#include <chrono>
int main() {
    const auto* zone = std::chrono::locate_zone("UTC");
    return zone->get_info(std::chrono::sys_seconds{}).offset.count() == 0 ? 0 : 1;
}]] DC_HAVE_TZDB)
target_compile_definitions(dc_base PRIVATE $<$<BOOL:${DC_HAVE_TZDB}>:DC_BASE_HAVE_TZDB=1>)
