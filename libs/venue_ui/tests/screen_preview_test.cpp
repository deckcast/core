// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/screen_preview.hpp>

#include <deckcast/client/karaoke_layout.hpp>
#include <deckcast/venue_screens/screen_show.hpp>

#include <gtest/gtest.h>

#include <optional>

namespace {

using namespace dc::venue_ui;
namespace client = dc::client;
namespace ui = dc::ui;

/// Compares two rectangles with a small tolerance.
void expect_rect(const ui::Rect& got, const ui::Rect& expected) {
    EXPECT_NEAR(got.x, expected.x, 0.01F);
    EXPECT_NEAR(got.y, expected.y, 0.01F);
    EXPECT_NEAR(got.width, expected.width, 0.01F);
    EXPECT_NEAR(got.height, expected.height, 0.01F);
}

/// Each layout puts its zones at the same places as the screen player.
TEST(ScreenPreview, PlacesTheZones) {
    const ui::Rect screen{100, 50, 1600, 900};
    client::KaraokeSettings settings;
    settings.window_width = 0.5;
    settings.margin = 0.1;
    const auto window = zone_rect(client::karaoke_places(settings).lyrics, screen, false);
    // The window is in the bottom right corner, 90 pixels from each edge.
    EXPECT_NEAR(window.right(), 1610, 0.01F);
    EXPECT_NEAR(window.bottom(), 860, 0.01F);
    settings.corner = client::ZoneAnchor::top_left;
    const auto moved = zone_rect(client::karaoke_places(settings).lyrics, screen, false);
    expect_rect(moved, {190, 140, window.width, window.height});
    expect_rect(zone_rect(client::karaoke_places(settings).lyrics, screen, true), screen);

    settings.layout = client::KaraokeLayout::side_by_side;
    const auto places = client::karaoke_places(settings);
    const auto left = zone_rect(places.video, screen, false);
    const auto right = zone_rect(places.lyrics, screen, false);
    EXPECT_NEAR(left.right(), right.x, 0.01F);
    EXPECT_NEAR(right.right(), screen.right(), 0.01F);

    client::ZonePlace square;
    square.shape = 1.0;
    expect_rect(zone_rect(square, screen, true), {450, 50, 900, 900});
}

/// A screen reader tells what the screen shows.
TEST(ScreenPreview, TellsTheContent) {
    ScreenPreview preview;
    EXPECT_EQ(preview.accessible_value(), "Black");
    const client::VideoContent video{{client::MediaPlace::stream, "udp://239.1.1.1:5000"}, {}};
    preview.set_zones(client::karaoke_zones({}, video, dc::venue_screens::test_lyrics()));
    EXPECT_EQ(preview.accessible_value(), "Video, Lyrics");
    preview.set_zones({{{}, client::TextContent{"Last orders", ""}}});
    EXPECT_EQ(preview.accessible_value(), "Last orders");
    preview.set_zones({{{}, client::SongFileContent{{client::MediaPlace::program, "1.cdg"}}}});
    EXPECT_EQ(preview.accessible_value(), "Karaoke file");
    preview.set_zones({{{}, client::QuestionContent{"Question 1", "Name it", {"A", "B"}}}});
    EXPECT_EQ(preview.accessible_value(), "Quiz: Name it");
}

}  // namespace
