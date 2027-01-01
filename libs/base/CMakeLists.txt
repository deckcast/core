# SPDX-License-Identifier: GPL-3.0-or-later
# dc_base: About data, error type, logging, paths, program folders, settings, mounted drives, threads and
# lock-free buffers.

# The time zones come from the C++ library (std::chrono::locate_zone) when it has them, else from Core Foundation on
# macOS. With no source, only UTC and fixed offsets are available.
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS "${CMAKE_CXX_FLAGS}")
check_cxx_source_compiles([[
#include <chrono>
int main() {
    const auto* zone = std::chrono::locate_zone("UTC");
    return zone->get_info(std::chrono::sys_seconds{}).offset.count() == 0 ? 0 : 1;
}]] DC_HAVE_TZDB)
unset(CMAKE_REQUIRED_FLAGS)
if(DC_HAVE_TZDB)
  set(dc_base_zone_source tzdb)
elseif(APPLE)
  set(dc_base_zone_source macos)
else()
  set(dc_base_zone_source none)
endif()

dc_add_library(base
  SOURCES
    src/about.cpp
    src/background_worker.cpp
    src/byte_range.cpp
    src/clock.cpp
    src/cron.cpp
    src/cpu.cpp
    src/crypto.cpp
    src/csv.cpp
    src/drives.cpp
    src/file_bytes.cpp
    src/file_types.cpp
    src/folders.cpp
    src/hash.cpp
    src/job.cpp
    src/latin_text.cpp
    src/log.cpp
    src/md5.cpp
    src/output_files.cpp
    src/path.cpp
    src/platform/${dc_base_zone_source}/system_zone.cpp
    src/process.cpp
    src/qr_code.cpp
    src/registry.cpp
    src/repeat_rule.cpp
    src/report.cpp
    src/report_pdf.cpp
    src/result.cpp
    src/settings.cpp
    src/settings_map.cpp
    src/sha1.cpp
    src/text.cpp
    src/text_format.cpp
    src/thread_pool.cpp
    src/time_zone.cpp
    src/word_filter.cpp
  DEPS
    Threads::Threads
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
    deckcast::xxhash
  TESTS
    tests/about_test.cpp
    tests/background_worker_test.cpp
    tests/byte_order_test.cpp
    tests/byte_range_test.cpp
    tests/cancel_test.cpp
    tests/civil_test.cpp
    tests/clock_test.cpp
    tests/cpu_test.cpp
    tests/cron_test.cpp
    tests/crypto_test.cpp
    tests/drives_test.cpp
    tests/file_bytes_test.cpp
    tests/file_types_test.cpp
    tests/folders_test.cpp
    tests/hash_test.cpp
    tests/job_test.cpp
    tests/log_test.cpp
    tests/object_pool_test.cpp
    tests/output_files_test.cpp
    tests/path_test.cpp
    tests/process_test.cpp
    tests/qr_code_test.cpp
    tests/repeat_rule_test.cpp
    tests/report_test.cpp
    tests/result_test.cpp
    tests/ring_buffer_test.cpp
    tests/settings_map_test.cpp
    tests/settings_test.cpp
    tests/text_format_test.cpp
    tests/text_test.cpp
    tests/thread_pool_test.cpp
    tests/time_zone_test.cpp
    tests/types_test.cpp
    tests/word_filter_test.cpp
  BENCHMARKS
    bench/crypto_bench.cpp
    bench/drives_bench.cpp
    bench/file_bytes_bench.cpp
    bench/job_bench.cpp
    bench/qr_code_bench.cpp
    bench/report_bench.cpp
    bench/ring_buffer_bench.cpp
    bench/schedule_bench.cpp)

target_include_directories(dc_base PRIVATE src)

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

if(TARGET dc_base_tests)
  # The file types of a test program. See cmake/FileTypes.cmake.
  dc_add_file_types(dc_base_tests
    FUNCTION dc::test::file_types_fixture
    PRODUCT test
    COMMENT "The test program of dc_base"
    CONSOLE
    FILE "${CMAKE_CURRENT_SOURCE_DIR}/tests/file_types_fixture.json")
endif()

# restart_elevated() and the file types use shell32. process_is_elevated() and the registry use advapi32.
if(WIN32)
  target_link_libraries(dc_base PRIVATE shell32 advapi32)
endif()

# The drive list of each operating system (drives.hpp). The time zones of macOS also use Core Foundation.
if(WIN32)
  target_sources(dc_base PRIVATE src/platform/windows/drives.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_base PRIVATE src/platform/linux/drives.cpp)
elseif(APPLE)
  target_sources(dc_base PRIVATE src/platform/macos/drives.cpp)
  target_link_libraries(dc_base PRIVATE "-framework CoreFoundation" "-framework CoreServices"
                                        "-framework DiskArbitration")
else()
  target_sources(dc_base PRIVATE src/platform/other/drives.cpp)
endif()
