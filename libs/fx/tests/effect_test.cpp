// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fx/effect.hpp>
#include <deckcast/fx/effects.hpp>

#include <gtest/gtest.h>

#include <limits>

#include <set>
#include <string>
#include <vector>

#include "fx_test_util.hpp"

using dc::f32;
using dc::usize;

namespace {

using dc::fx::EffectKind;

/// The effect kinds, in enum order.
const std::vector<EffectKind> all_kinds{EffectKind::filter,     EffectKind::echo,     EffectKind::reverb,
                                        EffectKind::flanger,    EffectKind::phaser,   EffectKind::gate,
                                        EffectKind::bitcrusher, EffectKind::beat_roll};

/// Checks that the beat clock moves by the tempo and clamps the tempo.
TEST(BeatClock, AdvancesAndClamps) {
    dc::fx::BeatClock clock;
    clock.set_sample_rate(48000.0);
    clock.set_tempo(120.0);
    clock.advance(24000);
    EXPECT_DOUBLE_EQ(clock.beat(), 1.0);
    EXPECT_DOUBLE_EQ(clock.frames_for(0.5), 12000.0);
    clock.sync(8.0);
    EXPECT_DOUBLE_EQ(clock.beat(), 8.0);
    clock.set_tempo(5000.0);
    EXPECT_DOUBLE_EQ(clock.bpm(), 999.0);
    clock.set_tempo(1.0);
    EXPECT_DOUBLE_EQ(clock.bpm(), 20.0);
}

/// Checks that make_effect gives each kind, and that the identifiers go both ways.
TEST(Effect, FactoryAndNames) {
    for (const EffectKind kind : all_kinds) {
        auto effect = dc::fx::make_effect(kind);
        ASSERT_NE(effect, nullptr);
        EXPECT_EQ(effect->kind(), kind);
        const auto id = dc::fx::to_string(kind);
        EXPECT_FALSE(id.empty());
        EXPECT_EQ(dc::fx::parse_effect_kind(id), kind);
    }
    EXPECT_FALSE(dc::fx::parse_effect_kind("chorus").has_value());
}

/// Checks that each parameter list is valid: unique identifiers, ranges that hold the initial
/// value, and a new effect that has the initial values.
TEST(Effect, ParameterListsAreValid) {
    for (const EffectKind kind : all_kinds) {
        auto effect = dc::fx::make_effect(kind);
        const auto params = effect->params();
        ASSERT_LE(params.size(), dc::fx::Effect::max_params);
        std::set<std::string> ids;
        for (usize i = 0; i < params.size(); ++i) {
            EXPECT_TRUE(ids.insert(std::string(params[i].id)).second) << params[i].id;
            EXPECT_LE(params[i].min, params[i].initial);
            EXPECT_LE(params[i].initial, params[i].max);
            EXPECT_FLOAT_EQ(effect->param(i), params[i].initial);
            EXPECT_EQ(effect->find_param(params[i].id), i);
        }
        EXPECT_FALSE(effect->find_param("no_such_param").has_value());
    }
}

/// Checks that set_param clamps, rounds integers and ignores bad indexes and values.
TEST(Effect, SetParamClampsAndRounds) {
    dc::fx::Bitcrusher crusher;
    crusher.set_param(dc::fx::Bitcrusher::bits, 99.0F);
    EXPECT_FLOAT_EQ(crusher.param(dc::fx::Bitcrusher::bits), 24.0F);
    crusher.set_param(dc::fx::Bitcrusher::bits, 6.4F);
    EXPECT_FLOAT_EQ(crusher.param(dc::fx::Bitcrusher::bits), 6.0F);
    crusher.set_param(dc::fx::Bitcrusher::mix, -1.0F);
    EXPECT_FLOAT_EQ(crusher.param(dc::fx::Bitcrusher::mix), 0.0F);
    crusher.set_param(dc::fx::Bitcrusher::mix, std::numeric_limits<f32>::quiet_NaN());
    EXPECT_FLOAT_EQ(crusher.param(dc::fx::Bitcrusher::mix), 0.0F);
    crusher.set_param(77, 1.0F);
    EXPECT_FLOAT_EQ(crusher.param(77), 0.0F);
}

/// Checks that prepare refuses settings that are not valid.
TEST(Effect, PrepareRefusesBadSettings) {
    dc::fx::Filter filter;
    EXPECT_FALSE(filter.prepare({0.0, 512, 2}).ok());
    EXPECT_FALSE(filter.prepare({48000.0, 0, 2}).ok());
    EXPECT_FALSE(filter.prepare({48000.0, 512, 3}).ok());
    EXPECT_FALSE(filter.prepared());
    EXPECT_TRUE(filter.prepare({48000.0, 512, 2}).ok());
    EXPECT_TRUE(filter.prepared());
}

/// Checks that an effect does not change audio before prepare, or audio with another channel count.
TEST(Effect, PassesAudioItCannotProcess) {
    dc::fx::Bitcrusher crusher;
    auto audio = dc::fx::test::sine(1000.0, 256, 2);
    const auto original = audio;
    crusher.process(audio, 2);
    EXPECT_EQ(audio, original);
    dc::fx::test::prepare(crusher, 1);
    crusher.process(audio, 2);
    EXPECT_EQ(audio, original);
}

/// Checks that processing and skip move the beat clock.
TEST(Effect, ProcessMovesTheClock) {
    dc::fx::Gate gate;
    dc::fx::test::prepare(gate, 2);
    gate.set_tempo(120.0);
    std::vector<f32> audio(24000 * 2, 0.0F);
    gate.process(audio, 2);
    EXPECT_DOUBLE_EQ(gate.clock().beat(), 1.0);
    gate.skip(12000);
    EXPECT_DOUBLE_EQ(gate.clock().beat(), 1.5);
    gate.sync_beat(4.0);
    EXPECT_DOUBLE_EQ(gate.clock().beat(), 4.0);
}

}  // namespace
