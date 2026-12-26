# SPDX-License-Identifier: GPL-3.0-or-later
# dc_audio: playback devices, capture devices, the player and the mixer.

# miniaudio is third-party code: compile it alone, without the project warning flags.
add_library(dc_miniaudio_impl OBJECT src/miniaudio_impl.cpp)
target_link_libraries(dc_miniaudio_impl PRIVATE deckcast::miniaudio)
target_compile_features(dc_miniaudio_impl PRIVATE cxx_std_20)
set_target_properties(dc_miniaudio_impl PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(audio_sources
  src/device.cpp
  src/frame_reader.cpp
  src/input.cpp
  src/input_buffer.cpp
  src/mixer.cpp
  src/output.cpp
  src/player.cpp)
set(audio_tests
  tests/frame_reader_test.cpp
  tests/input_buffer_test.cpp
  tests/input_test.cpp
  tests/mixer_test.cpp
  tests/output_test.cpp
  tests/player_test.cpp
  tests/realtime_test.cpp)
set(audio_deps deckcast::base deckcast::dsp deckcast::formats)
if(TARGET dc_media)
  list(APPEND audio_sources src/file_reader.cpp)
  list(APPEND audio_tests tests/file_reader_test.cpp)
  list(APPEND audio_deps deckcast::media)
endif()

dc_add_library(audio
  SOURCES
    ${audio_sources}
    $<TARGET_OBJECTS:dc_miniaudio_impl>
  DEPS
    ${audio_deps}
  PRIVATE_DEPS
    deckcast::miniaudio
  TESTS
    ${audio_tests}
  TEST_DEPS
    deckcast::testing
  BENCHMARKS
    bench/audio_bench.cpp)

if(TARGET dc_media)
  target_compile_definitions(dc_audio PUBLIC DC_AUDIO_WITH_MEDIA=1)
endif()
