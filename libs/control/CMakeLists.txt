# SPDX-License-Identifier: GPL-3.0-or-later
# dc_control: MIDI controllers. MIDI 1.0 messages, mapping presets, the mapper (layers, soft
# takeover, 14-bit controls, NRPN and encoders), MIDI learn, the lights of a controller, the MIDI
# devices of each operating system, the controller hub and the importer of rekordbox mapping files.

dc_add_library(control
  SOURCES
    src/clock.cpp
    src/device.cpp
    src/hub.cpp
    src/learn.cpp
    src/mapper.cpp
    src/midi.cpp
    src/preset.cpp
    src/rekordbox_import.cpp
  DEPS
    deckcast::base
    Threads::Threads
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/clock_test.cpp
    tests/hub_test.cpp
    tests/learn_test.cpp
    tests/mapper_test.cpp
    tests/midi_test.cpp
    tests/preset_test.cpp
    tests/rekordbox_import_test.cpp
  BENCHMARKS
    bench/control_bench.cpp)

# The MIDI back end of each operating system. Linux uses the raw MIDI device files of the kernel
# and needs no library.
if(WIN32)
  target_sources(dc_control PRIVATE src/platform/windows/winmm.cpp)
  target_link_libraries(dc_control PRIVATE winmm)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_control PRIVATE src/platform/linux/rawmidi.cpp)
  if(TARGET dc_control_tests)
    target_sources(dc_control_tests PRIVATE tests/rawmidi_test.cpp)
    target_include_directories(dc_control_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  endif()
elseif(APPLE)
  target_sources(dc_control PRIVATE src/platform/macos/coremidi.cpp)
  target_link_libraries(dc_control PRIVATE "-framework CoreFoundation" "-framework CoreMIDI")
else()
  target_sources(dc_control PRIVATE src/platform/other/no_midi.cpp)
endif()
