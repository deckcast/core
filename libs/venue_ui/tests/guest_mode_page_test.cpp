// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/guest_mode_page.hpp>

#include "filler_window.hpp"
#include "test_util.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::s64;
using dc::venue::PickAnswer;
using dc::venue_ui::test::GuestModeWindow;
using dc::venue_ui::test::GuestWindow;
using dc::venue_ui::test::song;
namespace ui = dc::ui;

/// Checks that guest mode needs a PIN and songs.
TEST(GuestModePage, NeedsAPinAndSongs) {
    GuestModeWindow window(ui::test::floor_dark());
    EXPECT_FALSE(window.click("Start guest mode"));
    window.page.show({}, false, 10);
    EXPECT_FALSE(window.click("Start guest mode"));
    EXPECT_TRUE(window.click("Set the PIN"));
    EXPECT_EQ(window.pins, 1);
    window.page.show({}, true, 10);
    EXPECT_NE(window.find<ui::Label>("The guests can select from 10 songs."), nullptr);
    EXPECT_TRUE(window.click("Start guest mode"));
    EXPECT_EQ(window.starts, 1);
}

/// Checks that the button removes the selected song, also after the list changed.
TEST(GuestModePage, RemovesASong) {
    GuestModeWindow window(ui::test::floor_dark());
    const dc::venue::GuestPick first{"ana", song(1, "A", "X"), 0};
    const dc::venue::GuestPick second{"ben", song(2, "B", "Y"), 0};
    window.page.show({first, second}, true, 10);
    EXPECT_FALSE(window.click("Remove the song"));
    auto* table = window.find<ui::Table>("Songs of the guests");
    table->select(window.root.context(), 1);
    window.page.show({second}, true, 10);
    ASSERT_TRUE(window.click("Remove the song"));
    EXPECT_EQ(window.removed, (std::vector<s64>{2}));
    window.page.show({first}, true, 10);
    EXPECT_FALSE(window.click("Remove the song"));
}

/// Checks that a change saves at once, and that the settings keep their values.
TEST(GuestModePage, SavesTheLimits) {
    GuestModeWindow window(ui::test::floor_dark());
    ASSERT_TRUE(window.click("Play songs from the list when nobody selects one"));
    GuestModeOptions options = window.saved.back();
    EXPECT_FALSE(options.guest.fill);
    EXPECT_EQ(options.limits.longest_ms, 420'000);
    dc::SettingsMap map;
    options.bind(map);
    options.max_volume = 85;
    dc::Settings settings;
    map.save(settings);
    map.reset();
    map.load(settings);
    EXPECT_EQ(options.max_volume, 85);
}

/// Checks that each answer has a sentence.
TEST(GuestScreen, AnswersEachGuest) {
    for (int i = 0; i <= static_cast<int>(PickAnswer::played_recently); ++i) {
        EXPECT_STRNE(answer_text(static_cast<PickAnswer>(i)), "") << i;
    }
}

/// Checks that a guest finds a song with words of the title and the artist, and adds it.
TEST(GuestScreen, FindsAndAddsASong) {
    GuestWindow window(ui::test::floor_dark());
    auto* table = window.find<ui::Table>("Songs");
    EXPECT_EQ(table->row_count(), 6U);
    EXPECT_FALSE(window.click("Add the song to the list"));
    window.screen.search("  LUMEN ferry ");
    ASSERT_EQ(table->row_count(), 1U);
    window.select(0);
    ASSERT_TRUE(window.click("Add the song to the list"));
    ASSERT_EQ(window.source.waiting().size(), 1U);
    EXPECT_EQ(window.source.waiting()[0].song.track, 1);
    EXPECT_EQ(table->row_count(), 6U);
    EXPECT_NE(window.screen.notice_text().find("Your song is in the list."), std::string::npos);
    EXPECT_NE(window.find<ui::Label>("You can pick 2 songs"), nullptr);
    EXPECT_NE(window.find<ui::Label>("Next: Night Ferry · Lumen Coast"), nullptr);
    window.screen.search("no such song");
    EXPECT_EQ(table->row_count(), 0U);
}

/// Checks that a song twice gives a reason, and that the button is off after the last song of the guest.
TEST(GuestScreen, ObeysTheLimits) {
    GuestWindow window(ui::test::floor_dark());
    for (const dc::usize row : {0U, 0U, 1U, 2U}) {
        window.select(row);
        ASSERT_TRUE(window.click("Add the song to the list")) << row;
    }
    EXPECT_EQ(window.source.waiting().size(), 3U);
    window.select(3);
    EXPECT_FALSE(window.click("Add the song to the list"));
    EXPECT_NE(window.find<ui::Label>("Wait some minutes for the next song"), nullptr);
    window.now = 1'800'000;
    window.screen.show(song(9, "Paper Moons", ""));
    EXPECT_NE(window.find<ui::Label>("Now: Paper Moons"), nullptr);
    EXPECT_TRUE(window.click("Add the song to the list"));
}

}  // namespace
