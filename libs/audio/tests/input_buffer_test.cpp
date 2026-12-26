// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/input_buffer.hpp>
#include <deckcast/testing/alloc_guard.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

using dc::f32;
using dc::f64;
using dc::usize;
using dc::audio::InputBuffer;
using dc::audio::InputBufferConfig;

/// Makes a sine that continues from block to block.
class Tone {
public:
    /// Fills one channel of a block.
    void fill(std::vector<f32>& block, usize channels, usize channel) {
        for (usize i = channel; i < block.size(); i += channels) {
            block[i] = 0.5F * static_cast<f32>(std::sin(phase_));
            phase_ += 2.0 * std::numbers::pi * 440.0 / 48000.0;
        }
    }

private:
    f64 phase_{0.0};
};

/// Runs an input and an output with different clocks, and gives the largest step between two output samples.
/// @param drift    The speed of the input, compared with the output.
/// @param seconds  The time to run.
f32 run_drift(InputBuffer& buffer, f64 drift, usize seconds) {
    constexpr usize in_block = 480;
    constexpr usize out_block = 512;
    Tone tone;
    std::vector<f32> in(in_block);
    std::vector<f32> out(out_block * 2);
    f64 due = 0.0;
    f32 last = 0.0F;
    f32 largest = 0.0F;
    for (usize done = 0; done < seconds * 48000; done += out_block) {
        for (due += static_cast<f64>(out_block) * drift; due >= static_cast<f64>(in_block); due -= in_block) {
            tone.fill(in, 1, 0);
            buffer.capture(in, 1);
        }
        buffer.render(out, 2);
        for (usize f = 0; f < out_block; ++f) {
            largest = std::max(largest, std::abs(out[f * 2] - last));
            last = out[f * 2];
        }
    }
    return largest;
}

/// Checks that the buffer follows a faster and a slower input clock, with no gap and no click.
TEST(InputBuffer, FollowsTheClock) {
    for (const f64 drift : {1.0, 1.0005, 0.9995}) {
        InputBuffer buffer(InputBufferConfig{});
        const f32 step = run_drift(buffer, drift, 60);
        EXPECT_EQ(buffer.underruns(), 0U) << drift;
        EXPECT_EQ(buffer.overruns(), 0U) << drift;
        EXPECT_NEAR(buffer.speed(), drift, 0.0004) << drift;
        EXPECT_LT(step, 0.032F) << drift;  // The largest step of the sine is 0.0288.
    }
}

/// Checks that the buffer takes the correct channel, and that a channel that is not there is silent.
TEST(InputBuffer, TakesItsChannel) {
    InputBufferConfig config;
    config.first_channel = 2;
    config.channels = 2;
    config.target_frames = 256;
    InputBuffer buffer(config);
    std::vector<f32> in(512 * 4, 0.0F);
    for (usize f = 0; f < 512; ++f) {
        in[f * 4 + 2] = 0.25F;
        in[f * 4 + 3] = -0.5F;
    }
    buffer.capture(in, 4);
    std::vector<f32> out(200 * 2);
    buffer.render(out, 2);
    EXPECT_NEAR(out[199 * 2], 0.25F, 0.001F);
    EXPECT_NEAR(out[199 * 2 + 1], -0.5F, 0.001F);
    buffer.capture(std::vector<f32>(512, 1.0F), 1);
    for (int i = 0; i < 2; ++i) {
        buffer.render(out, 2);
    }
    EXPECT_NEAR(out[199 * 2], 0.0F, 0.001F);
}

/// Checks that an input that stops gives silence, and that the audio comes back when the buffer is full again.
TEST(InputBuffer, StopsAndStartsAgain) {
    InputBufferConfig config;
    config.target_frames = 512;
    InputBuffer buffer(config);
    std::vector<f32> out(256);
    buffer.render(out, 1);
    EXPECT_EQ(out[255], 0.0F);
    EXPECT_EQ(buffer.underruns(), 0U);
    buffer.capture(std::vector<f32>(512, 0.5F), 1);
    for (int i = 0; i < 4; ++i) {
        buffer.render(out, 1);
    }
    EXPECT_EQ(buffer.underruns(), 1U);
    EXPECT_EQ(out[255], 0.0F);
    buffer.capture(std::vector<f32>(512, 0.5F), 1);
    buffer.render(out, 1);
    EXPECT_NEAR(out[255], 0.5F, 0.001F);
}

/// Checks that too much audio does not make the latency longer for all time.
TEST(InputBuffer, RemovesOldAudio) {
    InputBufferConfig config;
    config.target_frames = 256;
    InputBuffer buffer(config);
    std::vector<f32> out(64);
    buffer.capture(std::vector<f32>(256, 0.5F), 1);
    buffer.render(out, 1);
    buffer.capture(std::vector<f32>(1500, 0.5F), 1);
    buffer.render(out, 1);
    EXPECT_EQ(buffer.overruns(), 1U);
}

/// Checks that the two audio threads do not allocate.
TEST(InputBuffer, DoesNotAllocate) {
    InputBuffer buffer(InputBufferConfig{});
    const std::vector<f32> in(1024, 0.1F);
    std::vector<f32> out(2048);
    const dc::testing::AllocGuard guard;
    for (int i = 0; i < 16; ++i) {
        buffer.capture(in, 1);
        buffer.render(out, 2);
    }
    EXPECT_EQ(guard.count(), 0U);
}

}  // namespace
