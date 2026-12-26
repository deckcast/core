// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/karaoke_layout.hpp>

#include <gtest/gtest.h>

#include <string_view>

namespace dc::client {
namespace {

/// Each name goes back to its value.
TEST(KaraokeLayout, Names) {
    for (const auto layout : {KaraokeLayout::lyrics_window, KaraokeLayout::video_window, KaraokeLayout::lyrics_band,
                              KaraokeLayout::side_by_side}) {
        EXPECT_EQ(karaoke_layout_from(to_string(layout)), layout);
    }
    for (const auto anchor : {ZoneAnchor::center, ZoneAnchor::top_left, ZoneAnchor::top_right, ZoneAnchor::bottom_left,
                              ZoneAnchor::bottom_right}) {
        EXPECT_EQ(zone_anchor_from(to_string(anchor)), anchor);
    }
    EXPECT_FALSE(karaoke_layout_from("window").has_value());
    EXPECT_FALSE(zone_anchor_from("").has_value());
}

/// All places are inside the screen and fill it when they are alone.
TEST(KaraokeLayout, PlacesAreInside) {
    for (const auto layout : {KaraokeLayout::lyrics_window, KaraokeLayout::video_window, KaraokeLayout::lyrics_band,
                              KaraokeLayout::side_by_side}) {
        for (const f64 width : {-1.0, 0.3, 2.0}) {
            const auto places = karaoke_places({layout, ZoneAnchor::top_left, width, 0.03});
            for (const ZonePlace& p : {places.video, places.lyrics}) {
                EXPECT_TRUE(p.grow);
                EXPECT_GE(p.area.x, 0.0);
                EXPECT_LE(p.area.x + p.area.width, 1.0 + 1e-9);
                EXPECT_LE(p.area.y + p.area.height, 1.0 + 1e-9);
                EXPECT_GE(p.area.width, min_window_width);
            }
        }
    }
}

/// The window is in its corner, and the zone of the window is the last one, so that it is on top.
TEST(KaraokeLayout, Zones) {
    const TextContent video{"video", ""};
    const TextContent lyrics{"lyrics", ""};
    const auto small_lyrics =
        karaoke_zones({KaraokeLayout::lyrics_window, ZoneAnchor::top_right, 0.4, 0.03}, video, lyrics);
    ASSERT_EQ(small_lyrics.size(), 2U);
    EXPECT_EQ(small_lyrics[1].content, ZoneContent(lyrics));
    EXPECT_EQ(small_lyrics[1].place.anchor, ZoneAnchor::top_right);
    EXPECT_DOUBLE_EQ(small_lyrics[1].place.area.x, 0.6);
    EXPECT_DOUBLE_EQ(small_lyrics[1].place.area.y, 0.0);
    EXPECT_EQ(small_lyrics[0].place.area, ZoneArea{});

    const auto small_video = karaoke_zones({KaraokeLayout::video_window}, video, lyrics);
    ASSERT_EQ(small_video.size(), 2U);
    EXPECT_EQ(small_video[1].content, ZoneContent(video));
    EXPECT_EQ(karaoke_zones({}, video, std::nullopt).size(), 1U);
    EXPECT_TRUE(karaoke_zones({}, std::nullopt, std::nullopt).empty());
}

}  // namespace
}  // namespace dc::client
