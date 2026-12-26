// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/screen_lyrics.hpp>

#include <gtest/gtest.h>

namespace dc::client {
namespace {

/// Word times, equal times and pauses go to the lines of the screen.
TEST(ScreenLyrics, ReadsLrc) {
    const auto lines = lyrics_from_lrc(
                           "[00:01.00]<00:01.00>Sing <00:02.00>along<00:03.00>\n[00:04.00]One two\n[00:05.00]\n"
                           "[00:20.00]Last line\n")
                           .lines;
    ASSERT_EQ(lines.size(), 3U);
    EXPECT_EQ(lines[0].words, (std::vector<ScreenWord>{{"Sing", 1.0}, {"along", 2.0}}));
    EXPECT_DOUBLE_EQ(lines[0].end, 3.0);
    EXPECT_DOUBLE_EQ(lines[1].words.at(1).start, 4.5);
    EXPECT_DOUBLE_EQ(lines[1].end, 5.0) << "the empty line is a pause";
    EXPECT_DOUBLE_EQ(lines[2].end, 28.0);
    EXPECT_TRUE(lyrics_from_lrc("no times").lines.empty());
}

/// Word times that go back in a damaged file do not make a message that a screen refuses.
TEST(ScreenLyrics, TimesGoUp) {
    const auto lyrics =
        lyrics_from_lrc("[00:05.00]<00:09.00>a <00:01.00>b\n[00:06.00]<00:02.00>c\n[00:06.00]d\n[offset:9000]\n");
    ASSERT_FALSE(lyrics.lines.empty());
    EXPECT_TRUE(read_screen_message(to_message(ScreenLayout{1, {{{}, lyrics}}})).ok());
}

}  // namespace
}  // namespace dc::client
