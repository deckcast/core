// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/input.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace {

using dc::f32;
using dc::u64;
using dc::usize;
using dc::audio::AudioInput;
using dc::audio::Backend;
using dc::audio::InputConfig;

/// A sink that counts the frames.
class CountingSink final : public dc::audio::AudioSink {
public:
    /// Counts the frames of one block.
    void capture(std::span<const f32> interleaved, usize channels) noexcept override {
        frames_.fetch_add(interleaved.size() / channels, std::memory_order_relaxed);
    }

    /// Gives the number of frames.
    [[nodiscard]] u64 frames() const noexcept { return frames_.load(std::memory_order_relaxed); }

private:
    std::atomic<u64> frames_{0};
};

/// Checks that the null API lists one capture device, and that its id opens it.
TEST(AudioInput, ListsAndOpensNullDevice) {
    auto devices = dc::audio::list_capture_devices(Backend::null);
    ASSERT_TRUE(devices.ok()) << devices.error().message;
    ASSERT_FALSE(devices.value().empty());
    CountingSink sink;
    InputConfig config;
    config.backend = Backend::null;
    config.device_id = devices.value().front().id;
    auto input = AudioInput::open(config, sink);
    ASSERT_TRUE(input.ok()) << input.error().message;
    EXPECT_EQ(input.value()->device_name(), devices.value().front().name);
}

/// Checks that a started input calls capture() of its sink and that stop() stops it.
TEST(AudioInput, NullDeviceCallsSink) {
    CountingSink sink;
    InputConfig config;
    config.backend = Backend::null;
    config.sample_rate = 48000;
    config.channels = 1;
    auto input = AudioInput::open(config, sink);
    ASSERT_TRUE(input.ok()) << input.error().message;
    EXPECT_EQ(input.value()->sample_rate(), 48000U);
    EXPECT_EQ(input.value()->channels(), 1U);
    EXPECT_GT(input.value()->period_frames(), 0U);
    ASSERT_TRUE(input.value()->start().ok());
    EXPECT_TRUE(input.value()->running());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (sink.frames() < 512 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_GE(sink.frames(), 512U);
    ASSERT_TRUE(input.value()->stop().ok());
    const u64 frames = sink.frames();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(sink.frames(), frames);
}

/// Checks that a device id that is not valid gives an error.
TEST(AudioInput, RefusesBadDeviceId) {
    CountingSink sink;
    InputConfig config;
    config.backend = Backend::null;
    config.device_id = "not hex";
    const auto input = AudioInput::open(config, sink);
    ASSERT_FALSE(input.ok());
    EXPECT_EQ(input.error().code, dc::ErrorCode::invalid_argument);
}

}  // namespace
