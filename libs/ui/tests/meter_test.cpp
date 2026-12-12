// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/ui/meter.hpp>
#include <deckcast/ui/root.hpp>

#include <thread>

#include <gtest/gtest.h>

#include "test_util.hpp"

namespace dc::ui {
namespace {

/// Checks the segment map: 14 green segments to -12 dB, 4 amber to -3 dB, 2 red to 0 dB.
TEST(LevelMeter, SegmentMap) {
    EXPECT_EQ(LevelMeter::lit_segments(-120), 0);
    EXPECT_EQ(LevelMeter::lit_segments(-50), 0);
    EXPECT_EQ(LevelMeter::lit_segments(-47), 1);
    EXPECT_EQ(LevelMeter::lit_segments(-12.5f), 14);
    EXPECT_EQ(LevelMeter::lit_segments(-11.9f), 15);
    EXPECT_EQ(LevelMeter::lit_segments(-3.1f), 18);
    EXPECT_EQ(LevelMeter::lit_segments(-2.9f), 19);
    EXPECT_EQ(LevelMeter::lit_segments(-1.4f), 20);
    EXPECT_EQ(LevelMeter::lit_segments(3), 20);
}

/// Checks that tick shows the peak at once and then lets it fall at 24 dB per second.
TEST(LevelMeter, PeakThenFallOff) {
    Root root(test::floor_dark());
    auto& m = root.set_content(std::make_unique<LevelMeter>(2));
    root.tick(0.0);
    m.set_peak(0, 0.5f);  // About -6 dB.
    EXPECT_TRUE(root.tick(0.0));
    EXPECT_NEAR(m.shown_db(0), -6.02f, 0.01f);
    EXPECT_LE(m.shown_db(1), -119.0f);
    root.tick(0.5);  // Half a second later: 12 dB lower.
    EXPECT_NEAR(m.shown_db(0), -18.02f, 0.01f);
    m.set_peak(0, 1.0f);
    root.tick(0.5);
    EXPECT_NEAR(m.shown_db(0), 0.0f, 0.01f);
    EXPECT_EQ(m.accessible_value(), "0 dB");
}

/// Checks that set_peak keeps the highest value until the UI thread reads it, and ignores bad channels.
TEST(LevelMeter, KeepsHighestPeak) {
    Root root(test::floor_dark());
    auto& m = root.set_content(std::make_unique<LevelMeter>(1));
    m.set_peak(0, 0.25f);
    m.set_peak(0, 1.0f);
    m.set_peak(0, 0.5f);
    m.set_peak(1, 1.0f);  // A mono meter has no channel 1.
    m.set_peak(-1, 1.0f);
    root.tick(0.0);
    EXPECT_NEAR(m.shown_db(0), 0.0f, 0.01f);
    EXPECT_LE(m.shown_db(1), -119.0f);
}

/// Checks that an audio thread can write peaks while the UI thread ticks. TSan checks the data race rules.
TEST(LevelMeter, AudioThreadWrites) {
    Root root(test::floor_dark());
    auto& m = root.set_content(std::make_unique<LevelMeter>(2));
    std::atomic<bool> stop{false};
    std::thread audio([&] {
        f32 v = 0;
        while (!stop.load()) {
            v = v > 1 ? 0 : v + 0.01f;
            m.set_peak(0, v);
            m.set_peak(1, 1 - v);
        }
    });
    for (int i = 0; i < 1000; ++i) {
        root.tick(i / 60.0);
    }
    stop = true;
    audio.join();
    EXPECT_GE(m.shown_db(0), -120.0f);
}

/// Checks the size of the meter: 12 pixels for each channel and a 118-pixel column.
TEST(LevelMeter, Size) {
    Root root(test::floor_dark());
    auto& m = root.set_content(std::make_unique<LevelMeter>(2));
    EXPECT_EQ(m.measure(root.context(), {500, 500}), (Size{27, 118}));
    EXPECT_EQ(m.role(), Role::meter);
}

/// Checks the progress bar: clamping and the value for screen readers.
TEST(ProgressBar, ClampsAndReports) {
    ProgressBar bar(0.64f);
    EXPECT_EQ(bar.accessible_value(), "64%");
    bar.set_progress(2);
    EXPECT_EQ(bar.progress(), 1);
    bar.set_progress(-1);
    EXPECT_EQ(bar.progress(), 0);
}

}  // namespace
}  // namespace dc::ui
