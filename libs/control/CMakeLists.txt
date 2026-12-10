# SPDX-License-Identifier: GPL-3.0-or-later
# dc_control: MIDI controllers. MIDI 1.0 messages, mapping presets, the mapper (layers, soft
# takeover, 14-bit controls, NRPN and encoders), MIDI learn and the lights of a controller.

dc_add_library(control
  SOURCES
    src/learn.cpp
    src/mapper.cpp
    src/midi.cpp
    src/preset.cpp
  DEPS
    deckcast::base
  PRIVATE_DEPS
    nlohmann_json::nlohmann_json
  TESTS
    tests/learn_test.cpp
    tests/mapper_test.cpp
    tests/midi_test.cpp
    tests/preset_test.cpp
  BENCHMARKS
    bench/control_bench.cpp)
