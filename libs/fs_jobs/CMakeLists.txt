# SPDX-License-Identifier: GPL-3.0-or-later
# dc_fs_jobs: long tasks on disc images and files, with progress and cancel. See docs/modules/fs_jobs.md.

dc_add_library(fs_jobs
  SOURCES
    src/checksums.cpp
    src/drive_image.cpp
    src/image_convert.cpp
    src/usb_image.cpp
    src/usb_plan.cpp
    src/usb_write.cpp
  DEPS
    deckcast::base
    deckcast::fs
  TESTS
    tests/checksums_test.cpp
    tests/drive_image_test.cpp
    tests/image_convert_test.cpp
    tests/usb_write_test.cpp
  BENCHMARKS
    bench/fs_jobs_bench.cpp)

# The benchmarks use the scratch folder of the tests.
if(TARGET dc_fs_jobs_bench)
  target_include_directories(dc_fs_jobs_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()

# dc_image_convert: converts a disc image and writes its checksum files. It links only dc_fs_jobs, so it also shows
# that the library needs no disc drive, audio or network library.
add_executable(dc_image_convert tools/image_convert.cpp)
target_link_libraries(dc_image_convert PRIVATE deckcast::fs_jobs)
