// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/log.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

/// Puts a recording sink in place for one test, and removes it after the test.
class LogTest : public ::testing::Test {
protected:
    /// Sets a sink that keeps each line, and sets the level to debug.
    void SetUp() override {
        dc::log::set_sink([this](dc::log::Level level, std::string_view text) {
            lines.push_back(std::string(dc::log::to_string(level)) + ": " + std::string(text));
        });
        dc::log::set_level(dc::log::Level::debug);
    }

    /// Puts back the default sink and level.
    void TearDown() override {
        dc::log::set_sink({});
        dc::log::set_level(dc::log::Level::info);
    }

    std::vector<std::string> lines;
};

/// Checks that lines at or above the level reach the sink.
TEST_F(LogTest, SendsLinesToSink) {
    dc::log::debug("one");
    dc::log::warning("two");
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(lines[0], "debug: one");
    EXPECT_EQ(lines[1], "warning: two");
}

/// Checks that lines below the level do not reach the sink.
TEST_F(LogTest, FiltersByLevel) {
    dc::log::set_level(dc::log::Level::error);
    dc::log::info("hidden");
    dc::log::error("shown");
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_EQ(lines[0], "error: shown");
}

/// Checks that the level off stops all lines.
TEST_F(LogTest, OffStopsEverything) {
    dc::log::set_level(dc::log::Level::off);
    dc::log::error("hidden");
    EXPECT_TRUE(lines.empty());
}

}  // namespace
