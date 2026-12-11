# SPDX-License-Identifier: GPL-3.0-or-later
# dc_control: MIDI and HID controllers. MIDI 1.0 messages, HID report fields, mapping presets, the
# mapper (layers, soft takeover, 14-bit controls, NRPN, encoders and jog counters), MIDI learn, the
# lights of a controller, the MIDI and HID devices of each operating system, the controller hub
# and the importers of rekordbox mapping files and Serato MIDI presets.

dc_add_library(control
  SOURCES
    src/clock.cpp
    src/device.cpp
    src/hid.cpp
    src/hub.cpp
    src/learn.cpp
    src/mapper.cpp
    src/midi.cpp
    src/preset.cpp
    src/rekordbox_import.cpp
    src/serato_import.cpp
  DEPS
    deckcast::base
    Threads::Threads
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
    deckcast::pugixml
  TESTS
    tests/clock_test.cpp
    tests/hid_test.cpp
    tests/hub_test.cpp
    tests/learn_test.cpp
    tests/mapper_test.cpp
    tests/midi_test.cpp
    tests/preset_test.cpp
    tests/rekordbox_import_test.cpp
    tests/serato_import_test.cpp
  BENCHMARKS
    bench/control_bench.cpp)

# The MIDI and HID back ends of each operating system. Linux uses the raw MIDI and hidraw device
# files of the kernel and needs no library.
if(WIN32)
  target_sources(dc_control PRIVATE src/platform/windows/winmm.cpp src/platform/windows/winhid.cpp)
  target_link_libraries(dc_control PRIVATE winmm hid setupapi)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_control PRIVATE src/platform/linux/rawmidi.cpp src/platform/linux/hidraw.cpp)
  if(TARGET dc_control_tests)
    target_sources(dc_control_tests PRIVATE tests/rawmidi_test.cpp tests/hidraw_test.cpp)
    target_include_directories(dc_control_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  endif()
elseif(APPLE)
  target_sources(dc_control PRIVATE src/platform/macos/coremidi.cpp src/platform/macos/iokit_hid.cpp)
  target_link_libraries(dc_control PRIVATE "-framework CoreFoundation" "-framework CoreMIDI" "-framework IOKit")
else()
  target_sources(dc_control PRIVATE src/platform/other/no_midi.cpp src/platform/other/no_hid.cpp)
endif()
