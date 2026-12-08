// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/player.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>

#include "audio_test_util.hpp"

namespace {

using dc::audio::Player;
using dc::audio::PlayerConfig;
using dc::audio::test::counter_reader;
using dc::audio::test::settle;

constexpr std::uint32_t rate = 48000;

/// Checks that frames [first, first + count) of stereo output are the counter audio from frame start.
void expect_counter(const std::vector<float>& out, std::size_t first, std::size_t count, std::int64_t start) {
    for (std::size_t f = 0; f < count; ++f) {
        const auto expected = static_cast<float>(start + static_cast<std::int64_t>(f));
        ASSERT_EQ(out[(first + f) * 2], expected) << "frame " << first + f;
        ASSERT_EQ(out[(first + f) * 2 + 1], expected + 0.25F) << "frame " << first + f;
    }
}

/// Checks that the player plays the audio in order from frame 0.
TEST(Player, PlaysFromStart) {
    Player player(PlayerConfig{rate, 2, 8192});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, 20000)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    EXPECT_EQ(player.length(), 20000);
    EXPECT_EQ(player.position(), 0);

    player.play();
    std::vector<float> out(1000 * 2);
    player.render(out, 2);
    expect_counter(out, 0, 1000, 0);
    EXPECT_EQ(player.position(), 1000);
    EXPECT_EQ(player.underruns(), 0U);
}

/// Checks that a paused player gives silence and does not move.
TEST(Player, PauseGivesSilence) {
    Player player(PlayerConfig{rate, 2, 8192});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, 20000)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));

    std::vector<float> out(256 * 2, 1.0F);
    player.render(out, 2);
    for (float v : out) {
        ASSERT_EQ(v, 0.0F);
    }
    EXPECT_EQ(player.position(), 0);

    player.play();
    player.render(out, 2);
    player.pause();
    player.render(out, 2);
    EXPECT_EQ(player.position(), 256);
    player.play();
    player.render(out, 2);
    expect_counter(out, 0, 256, 256);
}

/// Checks that playback after a seek starts exactly at the target frame.
TEST(Player, SeekIsFrameExact) {
    Player player(PlayerConfig{rate, 2, 4096});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, 100000)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));

    player.seek(54321);
    EXPECT_EQ(player.position(), 54321);
    ASSERT_TRUE(settle(player));

    player.play();
    std::vector<float> out(512 * 2);
    player.render(out, 2);
    expect_counter(out, 0, 512, 54321);
    EXPECT_EQ(player.position(), 54321 + 512);
}

/// Checks that the player gives silence after the end and tells that it ended.
TEST(Player, EndsAfterLastFrame) {
    Player player(PlayerConfig{rate, 2, 8192});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, 300)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    EXPECT_FALSE(player.ended());

    player.play();
    std::vector<float> out(1000 * 2, 1.0F);
    player.render(out, 2);
    expect_counter(out, 0, 300, 0);
    for (std::size_t i = 300 * 2; i < out.size(); ++i) {
        ASSERT_EQ(out[i], 0.0F);
    }
    EXPECT_TRUE(player.ended());
    EXPECT_EQ(player.position(), 300);
    EXPECT_EQ(player.underruns(), 0U);

    player.seek(0);
    EXPECT_FALSE(player.ended());
}

/// Checks that all frames arrive in order while the loader refills a small buffer.
TEST(Player, StreamsThroughSmallBuffer) {
    constexpr std::size_t total = 50000;
    Player player(PlayerConfig{rate, 2, 2048});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, total)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    player.play();

    std::vector<float> out(512 * 2);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!player.ended() && std::chrono::steady_clock::now() < deadline) {
        const std::int64_t before = player.position();
        player.render(out, 2);
        const std::int64_t after = player.position();
        expect_counter(out, 0, static_cast<std::size_t>(after - before), before);
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    EXPECT_TRUE(player.ended());
    EXPECT_EQ(player.position(), static_cast<std::int64_t>(total));
}

/// Checks that a mono reader plays on both channels.
TEST(Player, MonoPlaysOnAllChannels) {
    Player player(PlayerConfig{rate, 2, 4096});
    ASSERT_TRUE(player.load(counter_reader(rate, 1, 1000)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    player.play();
    std::vector<float> out(100 * 2);
    player.render(out, 2);
    for (std::size_t f = 0; f < 100; ++f) {
        ASSERT_EQ(out[f * 2], static_cast<float>(f));
        ASSERT_EQ(out[f * 2 + 1], static_cast<float>(f));
    }
}

/// Checks that load() refuses a reader with a different sample rate.
TEST(Player, RefusesOtherSampleRate) {
    Player player(PlayerConfig{rate, 2, 4096});
    auto loaded = player.load(counter_reader(44100, 2, 1000));
    ASSERT_FALSE(loaded.ok());
    EXPECT_EQ(loaded.error().code, dc::ErrorCode::invalid_argument);
    EXPECT_FALSE(player.load(nullptr).ok());
}

/// Checks that set_gain(0) ramps the output to silence.
TEST(Player, GainRampsToSilence) {
    Player player(PlayerConfig{rate, 2, 8192});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, 20000)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    player.play();
    player.set_gain(0.0F);
    std::vector<float> out(256 * 2);
    player.render(out, 2);
    EXPECT_GT(out[2], 0.0F);
    for (std::size_t i = 128 * 2; i < out.size(); ++i) {
        ASSERT_EQ(out[i], 0.0F);
    }
}

/// Checks that a new load() replaces the audio and starts at frame 0.
TEST(Player, LoadReplacesAudio) {
    Player player(PlayerConfig{rate, 2, 4096});
    ASSERT_TRUE(player.load(counter_reader(rate, 2, 20000)).ok());
    ASSERT_TRUE(player.wait_until_buffered(std::chrono::seconds(5)));
    player.play();
    std::vector<float> out(300 * 2);
    player.render(out, 2);

    ASSERT_TRUE(player.load(counter_reader(rate, 2, 5000)).ok());
    EXPECT_FALSE(player.playing());
    EXPECT_EQ(player.length(), 5000);
    ASSERT_TRUE(settle(player));
    player.play();
    player.render(out, 2);
    expect_counter(out, 0, 300, 0);

    player.unload();
    player.render(out, 2);
    for (float v : out) {
        ASSERT_EQ(v, 0.0F);
    }
    EXPECT_FALSE(player.length().has_value());
}

}  // namespace
