// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ndi/metadata.hpp>

#include <gtest/gtest.h>

namespace {

using dc::ndi::NowPlaying;

/// The XML has the element and the escaped values.
TEST(NdiMetadata, WritesTheElement) {
    NowPlaying track;
    track.title = "Rock & \"Roll\"";
    track.artist = "<A>";
    track.duration_ms = 215000;
    track.position_ms = 1000;
    EXPECT_EQ(dc::ndi::now_playing_xml(track),
              "<deckcast_now_playing title=\"Rock &amp; &quot;Roll&quot;\" artist=\"&lt;A&gt;\" "
              "duration_ms=\"215000\" position_ms=\"1000\"/>");
}

/// Writing and reading give the same track.
TEST(NdiMetadata, RoundTrip) {
    NowPlaying track;
    track.title = "Café 'Noir'";
    track.artist = "DJ & MC";
    track.album = "Live > Studio";
    track.duration_ms = 123456;
    track.position_ms = 789;
    track.artwork_url = "https://example.com/a?b=1&c=2";
    const auto back = dc::ndi::parse_now_playing(dc::ndi::now_playing_xml(track));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->title, track.title);
    EXPECT_EQ(back->artist, track.artist);
    EXPECT_EQ(back->album, track.album);
    EXPECT_EQ(back->duration_ms, track.duration_ms);
    EXPECT_EQ(back->position_ms, track.position_ms);
    EXPECT_EQ(back->artwork_url, track.artwork_url);
}

/// The element can be inside other XML, with single quotes and numeric entities.
TEST(NdiMetadata, ReadsInsideAGroup) {
    const auto track = dc::ndi::parse_now_playing(
        "<ndi_metadata_group><other/><deckcast_now_playing  title = 'A&#233;&#x42;' artist=\"B\"/>"
        "</ndi_metadata_group>");
    ASSERT_TRUE(track.has_value());
    EXPECT_EQ(track->title, "A\xC3\xA9"
                            "B");
    EXPECT_EQ(track->artist, "B");
}

/// Other XML gives nothing, and an element with a longer name does not match.
TEST(NdiMetadata, IgnoresOtherElements) {
    EXPECT_FALSE(dc::ndi::parse_now_playing("<ndi_tally on_program=\"true\"/>").has_value());
    EXPECT_FALSE(dc::ndi::parse_now_playing("<deckcast_now_playing_x title=\"A\"/>").has_value());
    EXPECT_FALSE(dc::ndi::parse_now_playing("").has_value());
}

/// A broken element gives the attributes before the break.
TEST(NdiMetadata, StopsAtBrokenAttributes) {
    const auto track = dc::ndi::parse_now_playing("<deckcast_now_playing title=\"A\" artist=\"B");
    ASSERT_TRUE(track.has_value());
    EXPECT_EQ(track->title, "A");
    EXPECT_TRUE(track->artist.empty());
}

/// An unknown entity stays as it is, and a bad number gives 0.
TEST(NdiMetadata, KeepsUnknownEntities) {
    const auto track = dc::ndi::parse_now_playing("<deckcast_now_playing title=\"&nbsp;x\" duration_ms=\"abc\"/>");
    ASSERT_TRUE(track.has_value());
    EXPECT_EQ(track->title, "&nbsp;x");
    EXPECT_EQ(track->duration_ms, 0);
}

}  // namespace
