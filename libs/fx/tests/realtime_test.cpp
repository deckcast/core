// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fx/effects.hpp>
#include <deckcast/fx/unit.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "fx_test_util.hpp"

using dc::f64;
using dc::usize;

namespace {

/// Checks that the audio-thread functions of dc_fx do not allocate.
TEST(FxRealtime, NoAllocationInProcess) {
    const dc::fx::ProcessSpec spec{dc::fx::test::rate, 512, 2};
    std::vector<std::unique_ptr<dc::fx::Effect>> effects;
    for (int k = 0; k <= static_cast<int>(dc::fx::EffectKind::beat_roll); ++k) {
        effects.push_back(dc::fx::make_effect(static_cast<dc::fx::EffectKind>(k)));
        ASSERT_TRUE(effects.back()->prepare(spec).ok());
    }
    dc::fx::FxUnit unit;
    ASSERT_TRUE(unit.add(dc::fx::make_effect(dc::fx::EffectKind::echo)).ok());
    ASSERT_TRUE(unit.add(dc::fx::make_effect(dc::fx::EffectKind::filter)).ok());
    ASSERT_TRUE(unit.prepare(spec).ok());
    auto audio = dc::fx::test::sine(440.0, 512, 2);

    const dc::testing::AllocGuard guard;
    for (int i = 0; i < 16; ++i) {
        for (auto& effect : effects) {
            effect->set_tempo(120.0 + i);
            effect->sync_beat(static_cast<f64>(i));
            for (usize p = 0; p < effect->params().size(); ++p) {
                const auto& info = effect->params()[p];
                effect->set_param(p, i % 2 == 0 ? info.max : info.min);
            }
            effect->process(audio, 2);
            if (i == 8) {
                effect->reset();
            }
        }
        unit.set_enabled(0, i % 3 != 0);
        unit.set_enabled(1, i % 2 == 0);
        unit.set_mix(i % 4 == 0 ? 0.5F : 1.0F);
        unit.set_tempo(124.0);
        unit.sync_beat(static_cast<f64>(i));
        unit.process(audio, 2);
    }
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
