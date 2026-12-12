// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fx/effects.hpp>
#include <deckcast/fx/unit.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "fx_test_util.hpp"

using dc::f32;
using dc::usize;

namespace {

using dc::fx::test::rate;
using dc::fx::test::sine;

/// The process settings of the unit tests.
const dc::fx::ProcessSpec spec{rate, 256, 2};

/// Checks that an empty unit, and a unit with all effects off, do not change the audio.
TEST(FxUnit, OffPassesAudio) {
    dc::fx::FxUnit unit;
    ASSERT_TRUE(unit.prepare(spec).ok());
    auto audio = sine(440.0, 4096, 2);
    const auto original = audio;
    unit.process(audio, 2);
    EXPECT_EQ(audio, original);
    ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Bitcrusher>()).ok());
    ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Reverb>()).ok());
    unit.process(audio, 2);
    EXPECT_EQ(audio, original);
}

/// Checks that add refuses a null effect and a fifth effect.
TEST(FxUnit, AddLimits) {
    dc::fx::FxUnit unit;
    EXPECT_FALSE(unit.add(nullptr).ok());
    for (usize i = 0; i < dc::fx::FxUnit::max_slots; ++i) {
        auto r = unit.add(std::make_unique<dc::fx::Filter>());
        ASSERT_TRUE(r.ok());
        EXPECT_EQ(r.value(), i);
    }
    EXPECT_FALSE(unit.add(std::make_unique<dc::fx::Filter>()).ok());
    EXPECT_EQ(unit.size(), dc::fx::FxUnit::max_slots);
    EXPECT_EQ(unit.effect(9), nullptr);
}

/// Checks that an effect that is switched on gives, after the crossfade, the same output as the
/// effect alone.
TEST(FxUnit, EnabledEffectMatchesTheEffectAlone) {
    dc::fx::FxUnit unit;
    ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Bitcrusher>()).ok());
    ASSERT_TRUE(unit.prepare(spec).ok());
    unit.set_enabled(0, true);
    EXPECT_TRUE(unit.enabled(0));
    dc::fx::Bitcrusher alone;
    ASSERT_TRUE(alone.prepare(spec).ok());
    auto a = sine(440.0, 4096, 2);
    auto b = a;
    unit.process(a, 2);
    dc::fx::test::run(alone, b, 2, 256);
    for (usize i = 480 * 2; i < a.size(); ++i) {
        ASSERT_FLOAT_EQ(a[i], b[i]) << i;
    }
    EXPECT_NE(a[100], b[100]);  // Inside the crossfade.
}

/// Checks that the unit mix at 0 gives the dry audio.
TEST(FxUnit, MixZeroIsDry) {
    dc::fx::FxUnit unit;
    ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Bitcrusher>()).ok());
    ASSERT_TRUE(unit.prepare(spec).ok());
    unit.set_enabled(0, true);
    unit.set_mix(0.0F);
    unit.reset();
    auto audio = sine(440.0, 2048, 2);
    const auto original = audio;
    unit.process(audio, 2);
    EXPECT_EQ(audio, original);
    EXPECT_FLOAT_EQ(unit.mix(), 0.0F);
}

/// Checks that an effect that was switched off starts clean: no old echoes.
TEST(FxUnit, OffClearsTheEffect) {
    dc::fx::FxUnit unit;
    auto echo = std::make_unique<dc::fx::Echo>();
    echo->set_param(dc::fx::Echo::beats, 0.25F);
    ASSERT_TRUE(unit.add(std::move(echo)).ok());
    ASSERT_TRUE(unit.prepare(spec).ok());
    unit.set_tempo(120.0);
    unit.set_enabled(0, true);
    unit.reset();
    std::vector<f32> audio(512 * 2, 0.0F);
    audio[0] = 1.0F;
    unit.process(audio, 2);
    unit.set_enabled(0, false);
    std::vector<f32> silence(2048 * 2, 0.0F);
    unit.process(silence, 2);
    unit.set_enabled(0, true);
    std::vector<f32> later(8000 * 2, 0.0F);
    unit.process(later, 2);
    for (const f32 s : later) {
        ASSERT_EQ(s, 0.0F);
    }
}

/// Checks that one large block gives the same output as many small blocks.
TEST(FxUnit, LargeBlocksAreSplit) {
    std::vector<f32> outputs[2];
    for (int pass = 0; pass < 2; ++pass) {
        dc::fx::FxUnit unit;
        ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Flanger>()).ok());
        ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Echo>()).ok());
        ASSERT_TRUE(unit.prepare(spec).ok());
        unit.set_enabled(0, true);
        unit.set_enabled(1, true);
        auto audio = sine(330.0, 4096, 2);
        if (pass == 0) {
            unit.process(audio, 2);
        } else {
            for (usize start = 0; start < audio.size(); start += 128 * 2) {
                unit.process(std::span<f32>(audio).subspan(start, 128 * 2), 2);
            }
        }
        outputs[pass] = audio;
    }
    EXPECT_EQ(outputs[0], outputs[1]);
}

/// Checks that add after prepare prepares the effect, and that the tempo reaches all effects.
TEST(FxUnit, AddAfterPrepareAndTempo) {
    dc::fx::FxUnit unit;
    ASSERT_TRUE(unit.prepare(spec).ok());
    unit.set_tempo(128.0);
    ASSERT_TRUE(unit.add(std::make_unique<dc::fx::Gate>()).ok());
    ASSERT_NE(unit.effect(0), nullptr);
    EXPECT_TRUE(unit.effect(0)->prepared());
    EXPECT_DOUBLE_EQ(unit.effect(0)->clock().bpm(), 128.0);
    unit.sync_beat(16.0);
    EXPECT_DOUBLE_EQ(unit.effect(0)->clock().beat(), 16.0);
    std::vector<f32> audio(256 * 2, 0.0F);
    unit.process(audio, 2);  // The gate is off, so only its clock moves.
    EXPECT_GT(unit.effect(0)->clock().beat(), 16.0);
}

/// Checks that prepare refuses settings that are not valid.
TEST(FxUnit, PrepareRefusesBadSettings) {
    dc::fx::FxUnit unit;
    EXPECT_FALSE(unit.prepare({rate, 256, 4}).ok());
    EXPECT_FALSE(unit.prepare({1.0, 256, 2}).ok());
}

}  // namespace
