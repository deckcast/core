// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/mixer.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

#include "audio_test_util.hpp"

using dc::f32;
using dc::usize;

namespace {

using dc::audio::Mixer;
using dc::audio::test::ConstantSource;

/// Checks that the mixer adds its sources and gives silence with no sources.
TEST(Mixer, AddsSources) {
    Mixer mixer;
    ConstantSource a(0.25F);
    ConstantSource b(0.5F);
    std::vector<f32> out(64 * 2, 9.0F);

    mixer.render(out, 2);
    for (f32 v : out) {
        ASSERT_EQ(v, 0.0F);
    }

    EXPECT_TRUE(mixer.add(a));
    EXPECT_TRUE(mixer.add(b));
    EXPECT_FALSE(mixer.add(a));
    EXPECT_EQ(mixer.size(), 2U);
    mixer.render(out, 2);
    for (f32 v : out) {
        ASSERT_EQ(v, 0.75F);
    }

    EXPECT_TRUE(mixer.remove(a));
    EXPECT_FALSE(mixer.remove(a));
    mixer.render(out, 2);
    for (f32 v : out) {
        ASSERT_EQ(v, 0.5F);
    }
}

/// Checks that a render() larger than the work buffer is done in parts.
TEST(Mixer, RendersInParts) {
    Mixer mixer(256);
    ConstantSource a(1.0F);
    ASSERT_TRUE(mixer.add(a));
    std::vector<f32> out(4096 * 2);
    mixer.render(out, 2);
    for (f32 v : out) {
        ASSERT_EQ(v, 1.0F);
    }
    EXPECT_EQ(a.calls(), 4096U * 2U / 256U);
}

/// Checks that the mixer refuses more than max_sources sources.
TEST(Mixer, LimitsSources) {
    Mixer mixer;
    std::vector<std::unique_ptr<ConstantSource>> sources;
    for (usize i = 0; i <= Mixer::max_sources; ++i) {
        sources.push_back(std::make_unique<ConstantSource>(0.0F));
    }
    for (usize i = 0; i < Mixer::max_sources; ++i) {
        EXPECT_TRUE(mixer.add(*sources[i]));
    }
    EXPECT_FALSE(mixer.add(*sources.back()));
}

/// Checks that remove() is safe while another thread renders.
TEST(Mixer, RemoveWhileRendering) {
    Mixer mixer;
    std::atomic<bool> stop{false};
    std::thread audio([&] {
        std::vector<f32> out(128 * 2);
        while (!stop.load()) {
            mixer.render(out, 2);
        }
    });
    for (int i = 0; i < 200; ++i) {
        auto source = std::make_unique<ConstantSource>(0.1F);
        ASSERT_TRUE(mixer.add(*source));
        std::this_thread::yield();
        ASSERT_TRUE(mixer.remove(*source));
        source.reset();  // The audio thread must not use it now.
    }
    stop.store(true);
    audio.join();
}

}  // namespace
