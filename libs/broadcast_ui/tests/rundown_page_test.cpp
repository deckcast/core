// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "station_test.hpp"

#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
using dc::usize;
namespace ui = dc::ui;

/// The rundown page with the short items of save_items(). It is 14:20, thus Z and A are over, and B just started.
class RundownPageTest : public StationPageTest<RundownPage> {
protected:
    /// Saves the items.
    void SetUp() override {
        save_items();
        window.now = friday + 14 * hour + 21 * minute;
        window.tick();
    }

    /// Gives the first letters of the titles in the table.
    std::string titles() {
        std::string out;
        const auto* table = window.find<StateTable>("Rundown");
        for (usize row = 0; row < table->row_count(); ++row) {
            const std::string& title = table->text(row, 2);
            out += title.starts_with(" ") ? '+' : title[0];
        }
        return out;
    }

    /// Gives a cell of the table.
    std::string cell(usize row, usize column) { return window.find<StateTable>("Rundown")->text(row, column); }
};

/// Checks the cells and the mark of the present item, which moves with the time.
TEST_F(RundownPageTest, ShowsTheItems) {
    EXPECT_EQ(titles(), "ZABC+DE");
    EXPECT_EQ(cell(0, 0), "14:10:00");
    EXPECT_EQ(cell(0, 1), "5:00");
    EXPECT_EQ(cell(3, 4), "Hard");
    EXPECT_EQ(cell(4, 0), "+0:00");
    EXPECT_EQ(cell(2, 5), "On air");
    window.now += 5 * minute;
    window.tick();
    EXPECT_EQ(cell(2, 5), "");
    EXPECT_EQ(cell(3, 5), "On air");
    window.page.set_on_air(window.page.view().rundown[5].starts_ms);
    EXPECT_EQ(cell(5, 5), "On air");
}

/// Checks that the states come from the log.
TEST_F(RundownPageTest, ShowsWhatPlayed) {
    dc::broadcast::AsRunEntry entry;
    entry.planned_ms = entry.starts_ms = friday + 14 * hour + 10 * minute;
    entry.ends_ms = entry.starts_ms + minute;
    entry.state = dc::broadcast::AsRunState::cut;
    ASSERT_TRUE(other->log->append(channel, {&entry, 1}).ok());
    window.tick();
    EXPECT_EQ(cell(0, 5), "Cut");
}

/// Checks that the buttons do nothing for an item that started.
TEST_F(RundownPageTest, ProtectsTheItemsThatStarted) {
    window.select("Rundown", 2);
    EXPECT_FALSE(window.click("Remove"));
    window.page.move_selected(1);
    window.settle();
    EXPECT_NE(window.page.notice_text().find("started before the change"), std::string::npos);
    EXPECT_EQ(titles(), "ZABC+DE");
    window.page.edit_item(2);
    EXPECT_EQ(window.root.popup_count(), 0U);
    // C has no free time before it, so D would get no time.
    window.select("Rundown", 5);
    ASSERT_TRUE(window.click("Move up"));
    EXPECT_NE(window.page.notice_text().find("no free time"), std::string::npos);
    EXPECT_EQ(titles(), "ZABC+DE");
}

/// Checks a move, and that the selection goes with the item.
TEST_F(RundownPageTest, MovesAnItem) {
    window.select("Rundown", 5);
    ASSERT_TRUE(window.click("Move down"));
    EXPECT_EQ(titles(), "ZABC+ED");
    EXPECT_EQ(window.find<StateTable>("Rundown")->row(), 6U);
    EXPECT_EQ(cell(6, 0), "14:35:00");
}

/// Checks that Remove takes the graphics away too.
TEST_F(RundownPageTest, RemovesAnItem) {
    window.select("Rundown", 3);
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(titles(), "ZABDE");
    EXPECT_EQ(cell(3, 0), "14:25:00");
}

/// Checks the dialog that inserts an item of the library.
TEST_F(RundownPageTest, InsertsFromTheLibrary) {
    window.select("Rundown", 5);
    ASSERT_TRUE(window.click("Insert from the library"));
    window.find<ItemPicker>("Insert from the library")->search("news");
    ASSERT_TRUE(window.click("Insert"));
    EXPECT_EQ(titles(), "ZABC+DNE");
    EXPECT_EQ(cell(6, 1), "3:00");
    EXPECT_EQ(items()[6].media, 30'000);
}

/// Checks the dialog that inserts a live source at a time.
TEST_F(RundownPageTest, InsertsALiveItem) {
    window.page.insert_live();
    window.settle();
    window.type("Title", "Guest");
    ASSERT_TRUE(window.click("Insert"));
    EXPECT_NE(window.find<ui::TextField>("Source"), nullptr) << "The source is necessary.";
    window.type("Source", "Studio 2");
    window.type("Length", "7:00");
    window.choose("Start", 1);
    window.type("Time", "14:33");
    ASSERT_TRUE(window.click("Insert"));
    EXPECT_EQ(titles(), "ZABC+DGE");
    EXPECT_EQ(cell(5, 1), "3:00") << "The hard start cuts D.";
    EXPECT_EQ(cell(7, 0), "14:40:00");
}

/// Checks a graphic: it belongs to the selected item.
TEST_F(RundownPageTest, InsertsAGraphic) {
    window.select("Rundown", 6);
    window.page.insert_live();
    window.settle();
    window.choose("Kind", 1);
    window.type("Source", "Logo");
    window.type("Length", "0:10");
    ASSERT_TRUE(window.click("Insert"));
    EXPECT_EQ(titles(), "ZABC+DE+");
    EXPECT_EQ(cell(7, 1), "0:10");
}

/// Checks that a new hard time moves the item, and that an item becomes soft again.
TEST_F(RundownPageTest, ChangesTheStart) {
    window.select("Rundown", 3);
    ASSERT_TRUE(window.click("Change the item"));
    window.type("Time", "14:10");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_NE(window.find<ui::TextField>("Time"), nullptr) << "This time is over.";
    window.type("Time", "14:28");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(cell(3, 0), "14:28:00");
    EXPECT_EQ(cell(5, 0), "14:33:00");
    EXPECT_NE(window.find<ui::Label>("14:25:00: nothing is planned for 3:00."), nullptr);

    ASSERT_TRUE(window.click("Change the item"));
    window.choose("Start", 0);
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(cell(3, 0), "14:25:00");
    EXPECT_EQ(cell(3, 4), "Soft");
}

/// Checks that a page with old keys does not change the wrong item.
TEST_F(RundownPageTest, SeesAChangeOfAnotherProgram) {
    window.select("Rundown", 5);
    auto changed = items();
    changed[5].title = "X";
    ASSERT_TRUE(other->log->save(channel, {friday, friday + 24 * hour, changed, {}}).ok());
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_NE(window.page.notice_text().find("changed at the same time"), std::string::npos);
    EXPECT_EQ(titles(), "ZABC+XE");
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(titles(), "ZABC+E");
}

}  // namespace
