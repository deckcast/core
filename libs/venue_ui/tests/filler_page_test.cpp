// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/filler_page.hpp>

#include "filler_window.hpp"
#include "test_util.hpp"

#include <gtest/gtest.h>

namespace {

using namespace dc::venue_ui;
using dc::venue_ui::test::FillerWindow;
using dc::venue_ui::test::song;
namespace ui = dc::ui;

/// Checks the sentence for each reason.
TEST(FillerText, TellsTheReason) {
    FillerView view;
    FillerOptions options;
    EXPECT_EQ(filler_text(view, options), "The list has no songs. Select a different list.");
    view.pool_songs = 5;
    EXPECT_EQ(filler_text(view, options), "No filler now. It starts after the singer.");
    view.state = {true, true, false};
    EXPECT_EQ(filler_text(view, options), "Filler starts now.");
    view.song = song(1, "A", "B");
    EXPECT_EQ(filler_text(view, options), "Filler plays full songs, because no singer waits.");
    view.state.nobody = false;
    EXPECT_EQ(filler_text(view, options), "Filler plays between singers.");
    view = {};
    view.pool_songs = 5;
    view.state.nobody = true;
    options.times.when_nobody_waits = false;
    EXPECT_EQ(filler_text(view, options), "No singer waits. Filler does not play then.");
    options.on = false;
    EXPECT_EQ(filler_text(view, options), "Filler is off.");
}

/// Checks the song, the next singer and the button that changes the song.
TEST(FillerPage, ShowsTheSongAndSkips) {
    FillerWindow window(ui::test::floor_dark());
    EXPECT_FALSE(window.click("Next filler song"));
    FillerView view;
    view.song = song(1, "September", "Earth, Wind & Fire");
    view.rest_ms = 45'000;
    view.next_singer = "Dev";
    window.page.show(view);
    EXPECT_NE(window.find<ui::Label>("September · Earth, Wind & Fire  0:45"), nullptr);
    EXPECT_NE(window.find<ui::Label>("Next singer: Dev"), nullptr);
    EXPECT_TRUE(window.click("Next filler song"));
    EXPECT_EQ(window.skips, 1);
}

/// Checks that each change saves at once.
TEST(FillerPage, SavesEachChange) {
    FillerWindow window(ui::test::floor_dark());
    ASSERT_TRUE(window.click("No filler now"));
    EXPECT_FALSE(window.saved.back().on);
    ASSERT_TRUE(window.click("Turn on filler"));
    EXPECT_TRUE(window.saved.back().on);
    ASSERT_TRUE(window.click("Same artist not twice in a row"));
    EXPECT_FALSE(window.saved.back().limits.artist_apart);
    EXPECT_EQ(window.saved.size(), 3U);
}

/// Checks that the notice for the host comes and goes with the state.
TEST(FillerPage, TellsTheHost) {
    FillerWindow window(ui::test::floor_dark());
    FillerView view;
    view.state = {true, true, true};
    window.page.show(view);
    EXPECT_NE(window.page.notice_text().find("No singer is in the list"), std::string::npos);
    view.state.tell_host = false;
    window.page.show(view);
    EXPECT_EQ(window.page.notice_text(), "");
}

/// Checks that the settings keep their values, and that the page keeps a value that is not in its list.
TEST(FillerOptions, KeepTheirValues) {
    FillerOptions options;
    dc::SettingsMap map;
    options.bind(map);
    options.lower_db = 9;
    options.times.after_song_ms = 3000;
    dc::Settings settings;
    map.save(settings);
    map.reset();
    map.load(settings);
    EXPECT_EQ(options.lower_db, 9);
    EXPECT_EQ(options.times.after_song_ms, 3000);

    dc::app::test::PostQueue queue;
    ui::Root root(ui::test::floor_dark());
    auto& column = root.set_content(std::make_unique<ui::Stack>(ui::Axis::vertical));
    const FillerPage page(root, column, queue.post(), options, {.skip = [] {}, .save = [](const FillerOptions&) {}});
    EXPECT_EQ(page.options().lower_db, 9);
}

}  // namespace
