# SPDX-License-Identifier: GPL-3.0-or-later
# dc_analysis: track analysis: loudness, ReplayGain, waveform data, tempo, beat grid and key.

dc_add_library(analysis
  SOURCES
    src/key.cpp
    src/key_detection.cpp
    src/replaygain.cpp
    src/tempo.cpp
    src/track.cpp
    src/waveform.cpp
  DEPS
    deckcast::base
    deckcast::dsp
    deckcast::formats
  TESTS
    tests/key_detection_test.cpp
    tests/key_test.cpp
    tests/replaygain_test.cpp
    tests/tempo_test.cpp
    tests/track_test.cpp
    tests/waveform_test.cpp
  BENCHMARKS
    bench/analysis_bench.cpp)

# File analysis decodes through dc_media, when the build has it.
if(TARGET dc_media)
  target_link_libraries(dc_analysis PRIVATE deckcast::media)
  target_compile_definitions(dc_analysis PRIVATE DC_ANALYSIS_HAS_MEDIA)
  if(TARGET dc_analysis_tests)
    target_link_libraries(dc_analysis_tests PRIVATE deckcast::media)
    target_compile_definitions(dc_analysis_tests PRIVATE DC_ANALYSIS_HAS_MEDIA)
  endif()
endif()
