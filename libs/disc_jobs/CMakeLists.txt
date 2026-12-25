# SPDX-License-Identifier: GPL-3.0-or-later
# dc_disc_jobs: long tasks on the disc in a drive: identify a disc, rip an album, write discs and copy a CD. See docs/modules/disc_jobs.md.

dc_add_library(disc_jobs
  SOURCES
    src/accuraterip_db.cpp
    src/album.cpp
    src/burn_job.cpp
    src/cd_copy.cpp
    src/cover_art.cpp
    src/ctdb.cpp
    src/cue_burn.cpp
    src/cue_plan.cpp
    src/cue_sheet.cpp
    src/cue_stream.cpp
    src/data_burn.cpp
    src/data_verify.cpp
    src/demo_disc.cpp
    src/disc.cpp
    src/disc_verify.cpp
    src/drive_offset.cpp
    src/dvd_layer_break.cpp
    src/gap_plan.cpp
    src/hdcd_scan.cpp
    src/image_burn.cpp
    src/karaoke.cpp
    src/rip_files.cpp
    src/rip_log_lines.cpp
    src/rip_repair.cpp
    src/rip_session.cpp
    src/track_encoder.cpp
    src/wav_writer.cpp
  DEPS
    deckcast::base
    deckcast::cd
    deckcast::dsp
    deckcast::dvd
    deckcast::formats
    deckcast::fs
    deckcast::media
    deckcast::net
    deckcast::tags
  TESTS
    tests/album_test.cpp
    tests/burn_job_test.cpp
    tests/cd_copy_test.cpp
    tests/cover_art_test.cpp
    tests/ctdb_test.cpp
    tests/cue_burn_test.cpp
    tests/cue_sheet_test.cpp
    tests/data_burn_test.cpp
    tests/disc_test.cpp
    tests/disc_verify_test.cpp
    tests/drive_offset_test.cpp
    tests/gap_plan_test.cpp
    tests/hdcd_scan_test.cpp
    tests/image_burn_test.cpp
    tests/karaoke_test.cpp
    tests/rip_session_test.cpp
    tests/wav_writer_test.cpp
  BENCHMARKS
    bench/burn_bench.cpp
    bench/disc_jobs_bench.cpp)

# The tests and benchmarks use the emulated disc of dc_cd and the scratch folder of dc_fs_jobs.
foreach(target dc_disc_jobs_tests dc_disc_jobs_bench)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests
      ${PROJECT_SOURCE_DIR}/libs/cd/tests ${PROJECT_SOURCE_DIR}/libs/fs_jobs/tests)
  endif()
endforeach()
