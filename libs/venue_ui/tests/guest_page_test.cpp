// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/guest_page.hpp>

#include "db_test_util.hpp"
#include "guest_page_window.hpp"
#include "test_util.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using dc::venue::TextProblem;
using dc::venue::TextState;
using dc::venue_ui::test::GuestPageWindow;
namespace ui = dc::ui;

/// The page of Floor with an empty list of messages.
class GuestPageTest : public testing::Test {
protected:
    /// Gives the configuration of the database file.
    dc::db::Config config() {
        dc::db::Config result;
        result.file = file_.path();
        return result;
    }

private:
    dc::db::test::TempDatabase file_{"guest_page"};

protected:
    GuestPageWindow window{config(), ui::test::floor_dark()};
};

/// Checks that a message comes to the page, and that only a click puts it on the screens.
TEST_F(GuestPageTest, ShowsAMessageAfterApproval) {
    EXPECT_NE(window.find<ui::Label>("No message waits."), nullptr);
    EXPECT_FALSE(window.click("Show"));
    window.send("a", "Maya", "Happy 30th Rosa!");
    window.tick();
    ASSERT_EQ(window.table().row_count(), 1U);
    EXPECT_FALSE(window.click("Show"));
    window.select(0);
    EXPECT_NE(window.find<ui::Label>("“Happy 30th Rosa!”"), nullptr);
    EXPECT_TRUE(window.stored(TextState::shown).empty());
    ASSERT_TRUE(window.click("Show"));
    EXPECT_EQ(window.stored(TextState::shown).size(), 1U);
    EXPECT_EQ(window.table().model().cell(0, 3), "On the screens");
    EXPECT_FALSE(window.click("Show"));
    ASSERT_TRUE(window.click("Take off the screens"));
    EXPECT_EQ(window.stored(TextState::declined).size(), 1U);
    EXPECT_EQ(window.table().row_count(), 0U);
}

/// Checks that the text and the name of a blocked word are hidden, and that the staff must read them before a show.
TEST_F(GuestPageTest, HidesABlockedWord) {
    window.send("a", "darn", "a darn text", TextProblem::blocked_word);
    window.tick();
    const auto& model = window.table().model();
    EXPECT_EQ(model.cell(0, 1), "Hidden");
    EXPECT_EQ(model.cell(0, 2), "Hidden");
    window.select(0);
    EXPECT_EQ(window.find<ui::Label>("“a darn text”"), nullptr);
    EXPECT_FALSE(window.click("Show"));
    ASSERT_TRUE(window.click("Read it"));
    EXPECT_NE(window.find<ui::Label>("“a darn text”"), nullptr);
    EXPECT_EQ(window.find<ui::Button>("Read it"), nullptr);
    EXPECT_TRUE(window.click("Decline"));
    EXPECT_EQ(window.stored(TextState::declined).size(), 1U);
}

/// Checks that the selection stays on the message when a message above it goes away.
TEST_F(GuestPageTest, KeepsTheSelectedMessage) {
    const auto first = window.send("a", "Ana", "One");
    window.send("b", "Ben", "Two");
    window.tick();
    window.select(1);
    ASSERT_TRUE(window.server.guests->set_state(window.night, first.id, TextState::declined, window.now).ok());
    window.tick();
    ASSERT_TRUE(window.click("Show"));
    const auto shown = window.stored(TextState::shown);
    ASSERT_EQ(shown.size(), 1U);
    EXPECT_EQ(shown[0].text, "Two");
}

/// Checks that a message that a different person declined first does not go on the screens.
TEST_F(GuestPageTest, ObeysTheFirstAnswer) {
    const auto message = window.send("a", "Ana", "One");
    window.tick();
    window.select(0);
    ASSERT_TRUE(window.server.guests->set_state(window.night, message.id, TextState::declined, window.now).ok());
    ASSERT_TRUE(window.click("Show"));
    EXPECT_TRUE(window.stored(TextState::shown).empty());
    EXPECT_NE(window.page.notice_text().find("A different person answered it first."), std::string::npos);
    EXPECT_EQ(window.table().row_count(), 0U);
}

/// Checks that a block needs a second click, and removes the messages and the requests of this phone only.
TEST_F(GuestPageTest, BlocksAPhone) {
    window.send("a", "Ana", "One");
    window.send("a", "Ana", "Two");
    window.send("b", "Ben", "Three");
    for (const char* key : {"a", "b"}) {
        dc::library::SongRequest request;
        request.title = std::string("Song ") + key;
        request.guest = key;
        request.at_ms = window.now;
        ASSERT_TRUE(window.server.requests->request(request, {}).ok());
    }
    window.tick();
    window.select(0);
    ASSERT_TRUE(window.click("Block phone"));
    ASSERT_TRUE(window.click("Cancel"));
    EXPECT_EQ(window.table().row_count(), 3U);
    ASSERT_TRUE(window.click("Block phone"));
    ASSERT_TRUE(window.click("Block"));
    ASSERT_EQ(window.table().row_count(), 1U);
    EXPECT_EQ(window.table().model().cell(0, 1), "Ben");
    const auto open = window.server.requests->open_requests();
    ASSERT_TRUE(open.ok());
    ASSERT_EQ(open.value().size(), 1U);
    EXPECT_EQ(open.value()[0].title, "Song b");
    EXPECT_TRUE(window.server.guests->visit(window.night, "a").value().blocked);
}

/// Checks that a switch and the words save at once.
TEST_F(GuestPageTest, SavesTheSettings) {
    ASSERT_TRUE(window.click("Sign up to sing"));
    ASSERT_EQ(window.saved.size(), 1U);
    EXPECT_FALSE(window.saved.back().singing_on);
    ASSERT_TRUE(window.click("Add blocked words"));
    window.find<ui::TextArea>("Blocked words")->set_text("darn\n\n  heck \r\nlast");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(window.saved.back().rules.blocked_words, (std::vector<std::string>{"darn", "heck", "last"}));
    EXPECT_NE(window.find<ui::Button>("Edit 3 blocked words"), nullptr);
}

/// Checks the code, the address and the number of phones, and that no address shows that the page is off.
TEST_F(GuestPageTest, ShowsTheAddress) {
    EXPECT_NE(window.find<ui::Label>("The guest page is off"), nullptr);
    window.page.show_address("http://192.168.1.20:8080/tonight");
    window.page.show_phones(1);
    EXPECT_NE(window.find<ui::Label>("192.168.1.20:8080/tonight"), nullptr);
    EXPECT_NE(window.find<ui::Label>("1 phone on the page now"), nullptr);
    EXPECT_EQ(window.find<ui::QrView>("QR code of the address")->text(), "http://192.168.1.20:8080/tonight");
}

/// Checks that no night shows no message.
TEST_F(GuestPageTest, ShowsNoNight) {
    window.send("a", "Ana", "One");
    window.tick();
    EXPECT_EQ(window.table().row_count(), 1U);
    window.page.show_night(0);
    window.settle();
    EXPECT_EQ(window.table().row_count(), 0U);
    EXPECT_NE(window.find<ui::Label>("There is no night now."), nullptr);
}

}  // namespace
