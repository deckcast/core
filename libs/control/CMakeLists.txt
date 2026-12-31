# SPDX-License-Identifier: GPL-3.0-or-later
# dc_control: MIDI and HID controllers. MIDI 1.0 messages, HID report fields, mapping presets, the
# mapper (layers, soft takeover, 14-bit controls, NRPN, encoders and jog counters), MIDI learn, the
# lights of a controller, the MIDI and HID devices of each operating system, the controller hub,
# the output of light values (DMX512) with USB interfaces and Art-Net, serial ports, and
# the importers of rekordbox mapping files and Serato MIDI presets.

dc_add_library(control
  SOURCES
    src/art_net.cpp
    src/clock.cpp
    src/device.cpp
    src/dmx.cpp
    src/hid.cpp
    src/hub.cpp
    src/learn.cpp
    src/mapper.cpp
    src/midi.cpp
    src/preset.cpp
    src/rekordbox_import.cpp
    src/serato_import.cpp
    src/serial.cpp
    src/usb_dmx.cpp
  DEPS
    deckcast::base
    Threads::Threads
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
    deckcast::pugixml
  TESTS
    tests/art_net_test.cpp
    tests/clock_test.cpp
    tests/dmx_test.cpp
    tests/hid_test.cpp
    tests/hub_test.cpp
    tests/learn_test.cpp
    tests/mapper_test.cpp
    tests/midi_test.cpp
    tests/preset_test.cpp
    tests/rekordbox_import_test.cpp
    tests/serato_import_test.cpp
    tests/usb_dmx_test.cpp
  BENCHMARKS
    bench/control_bench.cpp)

# Art-Net uses the UDP sockets of dc_net when the build has it.
if(TARGET dc_net)
  target_sources(dc_control PRIVATE src/art_net_port.cpp)
  target_link_libraries(dc_control PRIVATE deckcast::net)
  target_compile_definitions(dc_control PRIVATE DC_CONTROL_HAS_NET)
  if(TARGET dc_control_tests)
    target_link_libraries(dc_control_tests PRIVATE deckcast::net)
    target_compile_definitions(dc_control_tests PRIVATE DC_CONTROL_HAS_NET)
  endif()
endif()

# The MIDI, HID and serial back ends of each operating system. Linux uses the raw MIDI, hidraw and tty device
# files of the kernel and needs no library.
target_include_directories(dc_control PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(WIN32)
  target_sources(dc_control PRIVATE src/platform/windows/winmm.cpp src/platform/windows/winhid.cpp
    src/platform/windows/win_serial.cpp)
  target_link_libraries(dc_control PRIVATE winmm hid setupapi)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(dc_control PRIVATE src/platform/linux/rawmidi.cpp src/platform/linux/hidraw.cpp
    src/platform/linux/tty_serial.cpp src/platform/posix/posix_serial.cpp)
  if(TARGET dc_control_tests)
    target_sources(dc_control_tests PRIVATE tests/rawmidi_test.cpp tests/hidraw_test.cpp tests/tty_serial_test.cpp)
    target_include_directories(dc_control_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  endif()
elseif(APPLE)
  target_sources(dc_control PRIVATE src/platform/macos/coremidi.cpp src/platform/macos/iokit_hid.cpp
    src/platform/macos/iokit_serial.cpp src/platform/posix/posix_serial.cpp)
  target_link_libraries(dc_control PRIVATE "-framework CoreFoundation" "-framework CoreMIDI" "-framework IOKit")
else()
  target_sources(dc_control PRIVATE src/platform/other/no_midi.cpp src/platform/other/no_hid.cpp
    src/platform/other/no_serial.cpp)
endif()
