// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/bin_cue.hpp>

#include <gtest/gtest.h>

namespace dc::fs {
namespace {

/// Gives a track with a number, a session and its sectors.
ImageTrack track(int number, int session, TrackMode mode, s32 pregap, s32 start, s32 end) {
    ImageTrack t;
    t.number = static_cast<decltype(t.number)>(number);
    t.session = static_cast<decltype(t.session)>(session);
    t.mode = mode;
    t.pregap = pregap;
    t.start = start;
    t.end = end;
    return t;
}

/// The sheet has the flags, the ISRC, the pregap, the indexes and the catalogue number.
TEST(BinCue, WritesAllPartsOfATrack) {
    DiscLayout layout;
    layout.catalog = "0123456789012";
    layout.sessions.push_back({1, 850, 0});
    layout.tracks.push_back(track(1, 1, TrackMode::mode1, 0, 0, 300));
    layout.tracks.push_back(track(2, 1, TrackMode::audio, 300, 450, 850));
    layout.tracks[1].control = kControlCopy | kControlPreEmphasis;
    layout.tracks[1].isrc = "USABC2600001";
    layout.tracks[1].indexes = {600};
    EXPECT_EQ(format_bin_cue(layout, "disc.bin"),
              "CATALOG 0123456789012\r\nFILE \"disc.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n"
              "  TRACK 02 AUDIO\r\n    FLAGS DCP PRE\r\n    ISRC USABC2600001\r\n    INDEX 00 00:04:00\r\n"
              "    INDEX 01 00:06:00\r\n    INDEX 02 00:08:00\r\n");
}

/// The positions of a later session do not count the gap or the 150 sectors that a CUE reader adds.
TEST(BinCue, NamesTheSessions) {
    DiscLayout layout;
    layout.sessions.push_back({1, 400, 0});
    layout.sessions.push_back({2, 11900, 0});
    layout.tracks.push_back(track(1, 1, TrackMode::audio, 0, 0, 400));
    layout.tracks.push_back(track(2, 2, TrackMode::mode2, 11650, 11800, 11900));
    EXPECT_EQ(format_bin_cue(layout, "a.bin"),
              "REM SESSION 01\r\nFILE \"a.bin\" BINARY\r\n  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
              "REM SESSION 02\r\n  TRACK 02 MODE2/2352\r\n    INDEX 01 00:05:25\r\n");
}

}  // namespace
}  // namespace dc::fs
