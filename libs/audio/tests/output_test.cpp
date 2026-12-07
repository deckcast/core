// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/output.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <thread>

#include "audio_test_util.hpp"

namespace {

using dc::audio::AudioOutput;
using dc::audio::Backend;
using dc::audio::OutputConfig;
using dc::audio::test::ConstantSource;

/// Checks that the null API lists one device.
TEST(AudioOutput, ListsNullDevice) {
    auto devices = dc::audio::list_playback_devices(Backend::null);
    ASSERT_TRUE(devices.ok()) << devices.error().message;
    ASSERT_FALSE(devices.value().empty());
    EXPECT_FALSE(devices.value().front().name.empty());
    EXPECT_FALSE(devices.value().front().id.empty());
}

/// Checks that a started output calls render() of its source and that stop() stops it.
TEST(AudioOutput, NullDeviceCallsSource) {
    ConstantSource source(0.0F);
    OutputConfig config;
    config.backend = Backend::null;
    config.sample_rate = 48000;
    config.channels = 2;
    config.period_frames = 256;
    auto output = AudioOutput::open(config, source);
    ASSERT_TRUE(output.ok()) << output.error().message;
    EXPECT_EQ(output.value()->sample_rate(), 48000U);
    EXPECT_EQ(output.value()->channels(), 2U);
    EXPECT_GT(output.value()->period_frames(), 0U);
    EXPECT_FALSE(output.value()->backend_name().empty());
    EXPECT_FALSE(output.value()->running());

    ASSERT_TRUE(output.value()->start().ok());
    EXPECT_TRUE(output.value()->running());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (source.calls() < 3 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_GE(source.calls(), 3U);

    ASSERT_TRUE(output.value()->stop().ok());
    EXPECT_FALSE(output.value()->running());
    const auto calls = source.calls();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(source.calls(), calls);
}

/// Checks that a device id that is not valid gives an error.
TEST(AudioOutput, RefusesBadDeviceId) {
    ConstantSource source(0.0F);
    OutputConfig config;
    config.backend = Backend::null;
    config.device_id = "not hex";
    auto output = AudioOutput::open(config, source);
    ASSERT_FALSE(output.ok());
    EXPECT_EQ(output.error().code, dc::ErrorCode::invalid_argument);
}

/// Checks that an id from list_playback_devices() opens that device.
TEST(AudioOutput, OpensListedDevice) {
    auto devices = dc::audio::list_playback_devices(Backend::null);
    ASSERT_TRUE(devices.ok());
    ConstantSource source(0.0F);
    OutputConfig config;
    config.backend = Backend::null;
    config.device_id = devices.value().front().id;
    auto output = AudioOutput::open(config, source);
    ASSERT_TRUE(output.ok()) << output.error().message;
    EXPECT_EQ(output.value()->device_name(), devices.value().front().name);
}

}  // namespace
