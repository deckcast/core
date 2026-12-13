# SPDX-License-Identifier: GPL-3.0-or-later
# dc_analysis: track analysis: loudness, ReplayGain, waveform data, tempo, beat grid, key, vocals,
# structure, beat matching, and suggested cue points and loops.

dc_add_library(analysis
  SOURCES
    src/beat_match.cpp
    src/cue_points.cpp
    src/fingerprint.cpp
    src/key.cpp
    src/key_detection.cpp
    src/loop_points.cpp
    src/replaygain.cpp
    src/structure.cpp
    src/tempo.cpp
    src/track.cpp
    src/vocals.cpp
    src/waveform.cpp
  DEPS
    deckcast::base
    deckcast::dsp
    deckcast::formats
  TESTS
    tests/beat_match_test.cpp
    tests/cue_points_test.cpp
    tests/fingerprint_test.cpp
    tests/key_detection_test.cpp
    tests/key_test.cpp
    tests/loop_points_test.cpp
    tests/replaygain_test.cpp
    tests/structure_test.cpp
    tests/tempo_test.cpp
    tests/track_test.cpp
    tests/vocals_test.cpp
    tests/waveform_test.cpp
  BENCHMARKS
    bench/analysis_bench.cpp
    bench/suggestions_bench.cpp)

# File analysis decodes through dc_media, when the build has it.
if(TARGET dc_media)
  target_link_libraries(dc_analysis PRIVATE deckcast::media)
  target_compile_definitions(dc_analysis PRIVATE DC_ANALYSIS_HAS_MEDIA)
  if(TARGET dc_analysis_tests)
    target_link_libraries(dc_analysis_tests PRIVATE deckcast::media)
    target_compile_definitions(dc_analysis_tests PRIVATE DC_ANALYSIS_HAS_MEDIA)
  endif()
endif()

# Acoustic fingerprints with Chromaprint, when the build has it (DC_WITH_CHROMAPRINT).
if(TARGET dc_chromaprint)
  target_link_libraries(dc_analysis PRIVATE deckcast::chromaprint)
  target_compile_definitions(dc_analysis PRIVATE DC_ANALYSIS_HAS_CHROMAPRINT)
  if(TARGET dc_analysis_tests)
    target_compile_definitions(dc_analysis_tests PRIVATE DC_ANALYSIS_HAS_CHROMAPRINT)
  endif()
endif()
