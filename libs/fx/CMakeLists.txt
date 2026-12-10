# SPDX-License-Identifier: GPL-3.0-or-later
# dc_fx: DJ effects (filter, echo, reverb, flanger, phaser, gate, bitcrusher, beat roll) and the effect unit.

dc_add_library(fx
  SOURCES
    src/beat_roll.cpp
    src/echo.cpp
    src/effect.cpp
    src/filter.cpp
    src/gate.cpp
    src/modulation.cpp
    src/reverb.cpp
    src/unit.cpp
  DEPS
    deckcast::base
  TESTS
    tests/effect_test.cpp
    tests/effects_test.cpp
    tests/unit_test.cpp
    tests/realtime_test.cpp
  TEST_DEPS
    deckcast::testing
  BENCHMARKS
    bench/fx_bench.cpp)
