// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/control/clock.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace {

using dc::control::ClockFollower;
using dc::control::ClockGenerator;
using dc::control::FrameRate;
using dc::control::MessageType;
using dc::control::MidiMessage;
using dc::control::TimeCode;
using dc::control::TimeCodeReader;

constexpr MidiMessage clock_message{MessageType::clock, 0, 0, 0};

/// Gives the pulse interval of a tempo in nanoseconds.
double interval_ns(double tempo) {
    return 60e9 / (tempo * 24.0);
}

/// The follower finds the tempo from pulses with a jitter of up to 1 ms, and follows a change.
TEST(Clock, FollowTempoWithJitter) {
    ClockFollower follower;
    std::mt19937 random(7);
    std::uniform_int_distribution<int> jitter(-1'000'000, 1'000'000);
    double t = 1e9;
    for (int i = 0; i < 5; ++i) {
        follower.process(clock_message, static_cast<std::int64_t>(t));
        t += interval_ns(128.0);
    }
    EXPECT_EQ(follower.tempo(), 0.0);
    for (int i = 0; i < 200; ++i) {
        follower.process(clock_message, static_cast<std::int64_t>(t) + jitter(random));
        t += interval_ns(128.0);
    }
    EXPECT_NEAR(follower.tempo(), 128.0, 0.5);
    for (int i = 0; i < 100; ++i) {
        follower.process(clock_message, static_cast<std::int64_t>(t));
        t += interval_ns(90.0);
    }
    EXPECT_NEAR(follower.tempo(), 90.0, 0.01);
    // A gap of more than one second starts again.
    t += 2e9;
    follower.process(clock_message, static_cast<std::int64_t>(t));
    EXPECT_EQ(follower.tempo(), 0.0);
}

/// Start, stop, continue and song position move the position as MIDI 1.0 specifies.
TEST(Clock, Transport) {
    ClockFollower follower;
    std::int64_t t = 0;
    const auto pulse = [&](int n) {
        for (int i = 0; i < n; ++i) {
            follower.process(clock_message, t += 20'000'000);
        }
    };
    pulse(10);
    EXPECT_FALSE(follower.running());
    EXPECT_EQ(follower.position(), 0);
    follower.process({MessageType::start, 0, 0, 0}, t);
    EXPECT_TRUE(follower.running());
    pulse(1);
    EXPECT_EQ(follower.position(), 0);
    pulse(48);
    EXPECT_EQ(follower.position(), 48);
    EXPECT_DOUBLE_EQ(follower.beats(), 2.0);
    follower.process({MessageType::stop, 0, 0, 0}, t);
    pulse(5);
    EXPECT_EQ(follower.position(), 48);
    follower.process({MessageType::song_position, 0, 16, 0}, t);
    EXPECT_EQ(follower.position(), 96);
    follower.process({MessageType::continue_, 0, 0, 0}, t);
    pulse(7);
    EXPECT_EQ(follower.position(), 102);
    follower.reset();
    EXPECT_FALSE(follower.running());
    EXPECT_EQ(follower.tempo(), 0.0);
}

/// The generator gives pulses at exact times with no drift, also when advance() is called at
/// times that are not pulse times. A follower reads the same tempo.
TEST(Clock, GeneratorAndFollower) {
    ClockGenerator generator(174.0);
    std::vector<ClockGenerator::Timed> out;
    generator.advance(1'000'000'000, out);
    EXPECT_TRUE(out.empty());
    generator.begin(0);
    generator.start(out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].second.type, MessageType::start);
    out.clear();
    for (std::int64_t now = 0; now <= 60'000'000'000; now += 1'234'567) {
        generator.advance(now, out);
    }
    generator.advance(60'000'000'000, out);
    // 174 beats in one minute, 24 pulses each, and the pulse at time 0.
    ASSERT_EQ(out.size(), 174U * 24U + 1U);
    EXPECT_EQ(out.front().first, 0);
    EXPECT_NEAR(static_cast<double>(out.back().first), 60e9, 2.0);
    ClockFollower follower;
    follower.process({MessageType::start, 0, 0, 0}, 0);
    for (const auto& [time, message] : out) {
        follower.process(message, time);
    }
    EXPECT_NEAR(follower.tempo(), 174.0, 1e-4);
    EXPECT_EQ(follower.position(), 174 * 24);
}

/// A tempo change keeps the last pulse. Continue gives a song position. A long pause skips the old
/// pulses.
TEST(Clock, GeneratorTempoContinueAndPause) {
    ClockGenerator generator(120.0);
    std::vector<ClockGenerator::Timed> out;
    generator.begin(0);
    generator.advance(0, out);
    ASSERT_EQ(out.size(), 1U);
    generator.set_tempo(60.0);
    EXPECT_EQ(generator.tempo(), 60.0);
    out.clear();
    generator.advance(static_cast<std::int64_t>(interval_ns(60.0)) + 1, out);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].first, std::llround(interval_ns(60.0)));
    out.clear();
    generator.continue_from(20000, out);
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].second.type, MessageType::song_position);
    EXPECT_EQ(out[0].second.value14(), 16383);
    EXPECT_EQ(out[1].second.type, MessageType::continue_);
    out.clear();
    generator.advance(100'000'000'000, out);
    EXPECT_LE(out.size(), 25U);
    generator.stop(5, out);
    EXPECT_EQ(out.back().second.type, MessageType::stop);
    generator.set_tempo(5000.0);
    EXPECT_EQ(generator.tempo(), 999.0);
}

/// Gives the 8 quarter frame messages of a position.
std::vector<MidiMessage> quarter_frames(const TimeCode& code) {
    const int values[8] = {code.frames & 0x0F,  code.frames >> 4,
                           code.seconds & 0x0F, code.seconds >> 4,
                           code.minutes & 0x0F, code.minutes >> 4,
                           code.hours & 0x0F,   (code.hours >> 4) | (static_cast<int>(code.rate) << 1)};
    std::vector<MidiMessage> out;
    for (int i = 0; i < 8; ++i) {
        out.push_back({MessageType::time_code, 0, static_cast<std::uint8_t>((i << 4) | values[i]), 0});
    }
    return out;
}

/// Quarter frames give the position two frames after the first piece, with the carry. A
/// sequence that does not start at piece 0, or that goes back, gives nothing.
TEST(Clock, TimeCodeQuarterFrames) {
    TimeCodeReader reader;
    const TimeCode code{1, 2, 3, 23, FrameRate::fps25};
    std::optional<TimeCode> result;
    for (const auto& m : quarter_frames(code)) {
        EXPECT_FALSE(result);
        result = reader.quarter_frame(m);
    }
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, (TimeCode{1, 2, 4, 0, FrameRate::fps25}));
    auto frames = quarter_frames(code);
    for (std::size_t i = 3; i < frames.size(); ++i) {
        EXPECT_FALSE(reader.quarter_frame(frames[i]));
    }
    std::reverse(frames.begin(), frames.end());
    for (const auto& m : frames) {
        EXPECT_FALSE(reader.quarter_frame(m));
    }
    EXPECT_FALSE(reader.quarter_frame(clock_message));
    // Drop frame: 00:00:59;28 plus two frames is 00:01:00;02, because frames 0 and 1 do not exist.
    result.reset();
    for (const auto& m : quarter_frames({0, 0, 59, 28, FrameRate::fps30_drop})) {
        result = reader.quarter_frame(m);
    }
    ASSERT_TRUE(result);
    EXPECT_EQ(*result, (TimeCode{0, 1, 0, 2, FrameRate::fps30_drop}));
}

/// A full frame message gives its position. Other data gives nothing.
TEST(Clock, TimeCodeFullFrame) {
    TimeCodeReader reader;
    const std::vector<std::uint8_t> full = {0x7F, 0x7F, 0x01, 0x01, static_cast<std::uint8_t>((1U << 5U) | 10U),
                                            20,   30,   12};
    const auto code = reader.full_frame(full);
    ASSERT_TRUE(code);
    EXPECT_EQ(*code, (TimeCode{10, 20, 30, 12, FrameRate::fps25}));
    EXPECT_FALSE(reader.full_frame(std::vector<std::uint8_t>{0x7E, 0x7F, 0x01, 0x01, 0, 0, 0, 0}));
    EXPECT_FALSE(reader.full_frame(std::vector<std::uint8_t>{0x7F, 0x7F, 0x01, 0x01, 24, 0, 0, 0}));
}

/// The time of a position in seconds, also for drop frame.
TEST(Clock, TimeCodeSeconds) {
    EXPECT_DOUBLE_EQ(dc::control::time_code_seconds({1, 0, 0, 12, FrameRate::fps24}), 3600.5);
    EXPECT_DOUBLE_EQ(dc::control::time_code_seconds({0, 0, 1, 15, FrameRate::fps30}), 1.5);
    // Ten minutes of drop frame time code are 17982 frames of 1001/30000 s: exactly 600 s minus 0.6 ms.
    EXPECT_NEAR(dc::control::time_code_seconds({0, 10, 0, 0, FrameRate::fps30_drop}), 17982.0 * 1001.0 / 30000.0, 1e-9);
    EXPECT_NEAR(dc::control::time_code_seconds({0, 10, 0, 0, FrameRate::fps30_drop}), 600.0, 0.001);
}

}  // namespace
