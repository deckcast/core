// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/screens_page.hpp>

#include <deckcast/app/form.hpp>
#include <deckcast/venue_ui/screen_preview.hpp>

#include "db_test_util.hpp"
#include "screens_window.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace {

using namespace dc::venue_ui;
using dc::venue_screens::ScreenShow;
namespace server = dc::server;
namespace ui = dc::ui;

/// The page of the screens in Vox.
class ScreensPageTest : public testing::Test {
protected:
    /// Gives what a picture shows.
    std::string picture(const std::string& name) {
        auto* preview = window.find<ScreenPreview>("Picture on " + name);
        return preview == nullptr ? "no picture" : preview->accessible_value();
    }

    /// Tells if a text is on the window.
    bool shows(const std::string& text) { return window.find<ui::Label>(text) != nullptr; }

    dc::db::test::TempDatabase file{"screens_page"};
    test::ScreensWindow window{file.config(), test::vox_shows(), ui::Theme::make(ui::Product::vox, ui::Mode::dark)};
};

/// A page with no screens tells what to do. The buttons that need a screen are off.
TEST_F(ScreensPageTest, StartsWithNoScreens) {
    EXPECT_TRUE(window.page.view().screens.empty());
    EXPECT_FALSE(window.click("Show the names"));
    EXPECT_FALSE(window.click("Show the message"));
    EXPECT_NE(window.find<ui::Label>("There are no screens yet. Start DeckCast Screen on the computer at the TV, for "
                                     "example a Raspberry Pi. When it shows a code, select \"Add a screen\"."),
              nullptr);
}

/// The staff types the code of a new screen and its name.
TEST_F(ScreensPageTest, AddsAScreen) {
    const server::test::ScreenOffer offer(*window.room.web, window.room.desk, dc::venue_screens::test::code);
    window.tick();
    EXPECT_TRUE(shows("A new screen shows a code. Select \"Add a screen\" to use it."));
    ASSERT_TRUE(window.click("Add a screen"));
    ASSERT_TRUE(window.click("Add the screen"));  // The code is not there, so the dialog stays open.
    auto* dialog = dynamic_cast<dc::app::SaveDialog*>(&window.root.popup(0));
    ASSERT_NE(dialog, nullptr);
    EXPECT_EQ(dialog->problem(), "Type the code that the screen shows.");

    // A wrong code opens the dialog again, with the same values and the reason.
    window.find<ui::TextField>("Code")->set_text("ZZZZ-9999");
    ASSERT_TRUE(window.click("Add the screen"));
    window.find<ui::TextField>("Name")->set_text("Bar");
    ASSERT_TRUE(window.click("Add the screen"));
    ASSERT_EQ(window.root.popup_count(), 1U);
    dialog = dynamic_cast<dc::app::SaveDialog*>(&window.root.popup(0));
    ASSERT_NE(dialog, nullptr);
    EXPECT_TRUE(dialog->problem().starts_with("No screen shows this code.")) << dialog->problem();
    EXPECT_EQ(window.find<ui::TextField>("Name")->text(), "Bar");

    window.find<ui::TextField>("Code")->set_text("aaaa-2222");
    ASSERT_TRUE(window.click("Add the screen"));
    EXPECT_EQ(window.root.popup_count(), 0U);
    EXPECT_FALSE(offer.token().empty());
    EXPECT_EQ(window.page.notice_text(), "The screen \"Bar\" is ready");
    ASSERT_EQ(window.page.view().screens.size(), 1U);
    EXPECT_EQ(picture("Bar"), "Bar");  // The new screen shows its name first.
    window.now += 10'000;
    window.tick();
    EXPECT_EQ(picture("Bar"), "Black");
}

/// Each screen has a list of what it can show, and a dialog with the layout.
TEST_F(ScreensPageTest, ChangesAScreen) {
    window.pair({"Bar", "Stage"});
    EXPECT_NE(window.find<ui::Label>("Live · 1920×1080 · 52 °C"), nullptr);
    auto* list = window.find<ui::Dropdown>("Bar shows");
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->accessible_value(), "Video and lyrics");
    window.root.set_focus(list);
    ui::KeyEvent end;
    end.key = ui::Key::end;
    (void)window.root.dispatch(end);
    window.settle();
    EXPECT_EQ(window.page.view().screens[0].choice.show, ScreenShow::black);
    EXPECT_EQ(window.page.view().screens[1].choice.show, ScreenShow::song);

    ASSERT_TRUE(window.click("Change Stage"));
    window.find<ui::Dropdown>("Layout")->set_selected(3);
    window.find<ui::Dropdown>("Its size")->set_selected(2);
    ASSERT_TRUE(window.click("Save"));
    const auto karaoke = window.page.view().screens[1].choice.karaoke;
    EXPECT_EQ(karaoke.layout, dc::client::KaraokeLayout::side_by_side);
    EXPECT_DOUBLE_EQ(karaoke.window_width, 0.5);

    ASSERT_TRUE(window.click("Show the same on all"));
    window.find<ui::Dropdown>("It shows")->set_selected(1);
    ASSERT_TRUE(window.click("Save"));
    for (const auto& screen : window.page.view().screens) {
        EXPECT_EQ(screen.choice.show, ScreenShow::lyrics);
    }

    ASSERT_TRUE(window.click("Change Bar"));
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(window.page.view().screens.size(), 1U);
    EXPECT_EQ(picture("Bar"), "no picture");
}

/// The buttons for all the screens go on and off.
TEST_F(ScreensPageTest, UsesAllTheScreens) {
    window.pair({"Bar"});
    ASSERT_TRUE(window.click("Test the lyrics"));
    EXPECT_EQ(picture("Bar"), "Lyrics");
    ASSERT_TRUE(window.click("Black on all"));
    EXPECT_EQ(picture("Bar"), "Black");
    ASSERT_TRUE(window.click("End black"));
    ASSERT_TRUE(window.click("End the test"));
    ASSERT_TRUE(window.click("Show the names"));
    EXPECT_EQ(picture("Bar"), "Bar");
    window.now += 10'000;
    window.tick();
    EXPECT_EQ(picture("Bar"), "Black");  // The venue has no name yet.
}

/// A message goes to one screen or to all of them, and ends at its time.
TEST_F(ScreensPageTest, SendsMessages) {
    window.pair({"Bar", "Stage"});
    ASSERT_TRUE(window.click("Show the message"));
    EXPECT_EQ(window.page.notice_text(), "Type a message first");
    auto* ready = window.find<ui::Dropdown>("Ready text");
    window.root.set_focus(ready);
    ui::KeyEvent down;
    down.key = ui::Key::down;
    (void)window.root.dispatch(down);
    EXPECT_EQ(window.find<ui::TextField>("Message")->text(), "Last orders!");
    window.find<ui::Dropdown>("On")->set_selected(1);
    ASSERT_TRUE(window.click("Show the message"));
    EXPECT_EQ(window.page.notice_text(), "");
    EXPECT_EQ(picture("Bar"), "Last orders!");
    EXPECT_EQ(picture("Stage"), "Black");
    window.now += 20'000;
    window.tick();
    EXPECT_EQ(picture("Bar"), "Black");
    EXPECT_FALSE(window.click("Remove the message"));
    window.find<ui::Dropdown>("On")->set_selected(0);
    window.find<ui::Dropdown>("For")->set_selected(3);
    ASSERT_TRUE(window.click("Show the message"));
    EXPECT_EQ(picture("Stage"), "Last orders!");
    ASSERT_TRUE(window.click("Remove the message"));
    EXPECT_EQ(picture("Stage"), "Black");
}

/// The venue name and the videos are for all the screens. A video that cannot open gives its reason.
TEST_F(ScreensPageTest, SavesTheRoom) {
    window.pair({"Bar"});
    window.find<ui::TextField>("Venue name")->set_text("The Blue Note");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(picture("Bar"), "The Blue Note");
    window.find<ui::TextField>("Video")->set_text("/no/such/file.mp4");
    window.tick();  // A new view does not change the text that a person types.
    EXPECT_EQ(window.find<ui::TextField>("Video")->text(), "/no/such/file.mp4");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_FALSE(window.page.view().problem.empty());
    EXPECT_TRUE(shows(window.page.view().problem));
    window.find<ui::TextField>("Video")->set_text("udp://239.1.1.1:5000");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(picture("Bar"), "Video");
}

/// A program with no songs has no layouts and no test song.
TEST(ScreensPageOfFloor, HasNoLyrics) {
    const dc::db::test::TempDatabase file{"screens_page"};
    test::ScreensWindow window(file.config(), test::floor_shows(),
                               ui::Theme::make(ui::Product::floor, ui::Mode::light));
    window.pair({"Bar"});
    EXPECT_EQ(window.find<ui::Pressable>("Test the lyrics"), nullptr);
    EXPECT_EQ(window.find<ui::Dropdown>("Bar shows")->options().size(), 3U);
    ASSERT_TRUE(window.click("Change Bar"));
    EXPECT_EQ(window.find<ui::Dropdown>("Layout"), nullptr);
}

/// The state is one short line.
TEST(ScreenState, HasWords) {
    server::ScreenInfo screen;
    EXPECT_EQ(state_text(screen), "Not connected yet");
    screen.last_seen_ms = 5;
    EXPECT_EQ(state_text(screen), "Off or not in the network");
    screen.online = true;
    EXPECT_EQ(state_text(screen), "Loads the picture");
    screen.current = true;
    EXPECT_EQ(state_text(screen), "Live");
}

}  // namespace
