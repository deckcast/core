// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/sacd/project.hpp>

#include <gtest/gtest.h>

namespace dc::sacd {
namespace {

/// A new project has one hybrid disc with a stereo area, one text channel and the title.
TEST(SacdProject, MakesANewProject) {
    const auto p = new_project("Album");
    ASSERT_EQ(p.discs.size(), 1U);
    EXPECT_TRUE(p.discs[0].stereo.has_value());
    EXPECT_FALSE(p.discs[0].multichannel.has_value());
    ASSERT_EQ(p.channels.size(), 1U);
    EXPECT_EQ(text_of(p.texts, 0, TextType::title), "Album");
    EXPECT_GT(p.next_id, p.discs[0].id);
}

/// Clips follow each other, each clip gets a track, and tracks_from_clips keeps the text of the tracks.
TEST(SacdProject, AddsClipsAndTracks) {
    auto p = new_project("Album");
    auto& area = *p.discs[0].stereo;
    const u64 a = add_clip(p, area, "a.dsf", 0, 750);
    const u64 b = add_clip(p, area, "b.dsf", 75, 300);
    EXPECT_EQ(area_length(area), 1050U);
    EXPECT_EQ(clip_start(area, a), 0U);
    EXPECT_EQ(clip_start(area, b), 750U);
    EXPECT_FALSE(clip_start(area, 999).has_value());
    ASSERT_EQ(area.tracks.size(), 2U);
    EXPECT_EQ(area.tracks[1].start, 750U);
    EXPECT_EQ(area.tracks[1].length, 300U);

    set_text(area.tracks[0].texts, 0, TextType::title, "One");
    area.tracks[0].indexes.push_back(100);
    area.clips[0].length = 600;
    add_clip(p, area, "c.wav", 0, 150, false);
    tracks_from_clips(p, area);
    ASSERT_EQ(area.tracks.size(), 3U);
    EXPECT_EQ(text_of(area.tracks[0].texts, 0, TextType::title), "One");
    EXPECT_TRUE(area.tracks[0].indexes.empty());
    EXPECT_EQ(area.tracks[1].start, 600U);
    EXPECT_EQ(area.tracks[2].start, 900U);
    EXPECT_EQ(area.tracks[2].length, 150U);
}

/// set_text adds, changes and removes the first item of a type; text_of reads it.
TEST(SacdProject, SetsText) {
    Texts texts;
    set_text(texts, 2, TextType::performer, "Band");
    ASSERT_EQ(texts.size(), 3U);
    EXPECT_EQ(text_of(texts, 2, TextType::performer), "Band");
    set_text(texts, 2, TextType::performer, "Other");
    EXPECT_EQ(texts[2].size(), 1U);
    EXPECT_EQ(text_of(texts, 2, TextType::performer), "Other");
    set_text(texts, 2, TextType::performer, "");
    EXPECT_TRUE(texts[2].empty());
    EXPECT_EQ(text_of(texts, 7, TextType::title), "");
}

/// Time codes go both ways, and bad text gives no value.
TEST(SacdProject, FormatsAndParsesTimecodes) {
    EXPECT_EQ(format_timecode(0), "000:00:00");
    EXPECT_EQ(format_timecode(15'015), "003:20:15");
    EXPECT_EQ(format_timecode(kMaxAreaFrames), "255:59:74");
    EXPECT_EQ(parse_timecode("003:20:15"), 15'015U);
    EXPECT_EQ(parse_timecode("3:20:15"), 15'015U);
    EXPECT_EQ(parse_timecode("20:15"), 1515U);
    EXPECT_EQ(parse_timecode("255:59:74"), kMaxAreaFrames);
    EXPECT_FALSE(parse_timecode("").has_value());
    EXPECT_FALSE(parse_timecode("12").has_value());
    EXPECT_FALSE(parse_timecode("1:60:00").has_value());
    EXPECT_FALSE(parse_timecode("1:00:75").has_value());
    EXPECT_FALSE(parse_timecode("1::00").has_value());
    EXPECT_FALSE(parse_timecode("1:00:").has_value());
    EXPECT_FALSE(parse_timecode("a:00:00").has_value());
}

/// The channel counts and groups of the area kinds.
TEST(SacdProject, GivesAreaChannels) {
    EXPECT_EQ(area_channels(AreaKind::stereo), 2U);
    EXPECT_EQ(area_channels(AreaKind::stereo_extra), 2U);
    EXPECT_EQ(area_channels(AreaKind::five), 5U);
    EXPECT_EQ(area_channels(AreaKind::six), 6U);
    EXPECT_FALSE(is_multichannel(AreaKind::stereo));
    EXPECT_TRUE(is_multichannel(AreaKind::six));
    EXPECT_EQ(area_groups(AreaKind::five), (ChannelGroups{true, true, true, false}));
}

}  // namespace
}  // namespace dc::sacd
