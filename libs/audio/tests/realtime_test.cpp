// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/mixer.hpp>
#include <deckcast/audio/player.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <vector>

#include "audio_test_util.hpp"

using dc::f32;

namespace {

using dc::audio::Mixer;
using dc::audio::Player;
using dc::audio::PlayerConfig;
using dc::audio::test::counter_reader;

/// Checks that the audio-thread functions of Player and Mixer do not allocate.
TEST(AudioRealtime, NoAllocationInRender) {
    Player a(PlayerConfig{48000, 2, 8192});
    Player b(PlayerConfig{48000, 2, 8192});
    ASSERT_TRUE(a.load(counter_reader(48000, 2, 100000)).ok());
    ASSERT_TRUE(b.load(counter_reader(48000, 1, 100000)).ok());
    ASSERT_TRUE(a.wait_until_buffered(std::chrono::seconds(5)));
    ASSERT_TRUE(b.wait_until_buffered(std::chrono::seconds(5)));
    Mixer mixer(1024);
    ASSERT_TRUE(mixer.add(a));
    ASSERT_TRUE(mixer.add(b));
    std::vector<f32> out(512 * 2);

    const dc::testing::AllocGuard guard;
    a.play();
    b.play();
    for (int i = 0; i < 8; ++i) {
        a.set_gain(i % 2 == 0 ? 0.5F : 1.0F);
        mixer.render(out, 2);
        static_cast<void>(a.position());
        static_cast<void>(a.ended());
    }
    a.seek(1000);
    mixer.render(out, 2);
    a.pause();
    mixer.render(out, 2);
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
