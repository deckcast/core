// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue_ui/message_rota.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace dc::venue_ui;
using dc::s64;
using dc::venue::GuestMessage;
using dc::venue::TextState;

/// Makes a message.
GuestMessage message(s64 id, TextState state, s64 changed_ms) {
    GuestMessage m;
    m.id = id;
    m.text = std::to_string(id);
    m.state = state;
    m.changed_ms = changed_ms;
    return m;
}

/// A rota that records what it does.
class MessageRotaTest : public ::testing::Test {
protected:
    /// Gives a list of the night 1.
    static GuestInbox inbox(std::vector<GuestMessage> messages) { return {1, std::move(messages)}; }

    std::vector<std::string> log_;
    MessageRota rota_{
        [this](const GuestMessage& m, s64 ends_ms) { log_.push_back(m.text + "@" + std::to_string(ends_ms)); },
        [this] { log_.emplace_back("hide"); }};
};

/// The messages show one after the other in the order of the approvals, and a message shows one time only.
TEST_F(MessageRotaTest, ShowsOneAfterTheOther) {
    rota_.update(inbox({}), 0);
    const GuestInbox two =
        inbox({message(1, TextState::shown, 20), message(2, TextState::shown, 10), message(3, TextState::waiting, 0)});
    rota_.update(two, 100);
    rota_.update(two, 200);
    rota_.tick(20'099);
    EXPECT_EQ(log_, std::vector<std::string>{"2@20100"});
    rota_.tick(20'100);
    rota_.tick(90'000);
    rota_.update(two, 90'000);
    EXPECT_EQ(log_, (std::vector<std::string>{"2@20100", "1@40100"}));
}

/// A message that the quiz interrupts shows again later with its full time.
TEST_F(MessageRotaTest, WaitsForTheQuiz) {
    rota_.update(inbox({}), 0);
    const GuestInbox two = inbox({message(1, TextState::shown, 10), message(2, TextState::shown, 20)});
    rota_.update(two, 100);
    rota_.set_held(true, 5000);
    rota_.set_held(true, 6000);
    rota_.tick(50'000);
    rota_.update(two, 60'000);
    EXPECT_EQ(log_, (std::vector<std::string>{"1@20100", "hide"}));
    rota_.set_held(false, 70'000);
    rota_.tick(90'000);
    EXPECT_EQ(log_, (std::vector<std::string>{"1@20100", "hide", "1@90000", "2@110000"}));
}

/// A program that starts again does not show the old messages.
TEST_F(MessageRotaTest, IgnoresOldMessages) {
    rota_.update(inbox({message(1, TextState::shown, 10)}), 100);
    EXPECT_TRUE(log_.empty());
    rota_.update({2, {message(5, TextState::shown, 10)}}, 200);
    EXPECT_TRUE(log_.empty());
}

/// A message that the staff takes off goes away, and one that waits does not show.
TEST_F(MessageRotaTest, RemovesAMessage) {
    rota_.update(inbox({}), 0);
    rota_.update(
        inbox({message(1, TextState::shown, 10), message(2, TextState::shown, 20), message(3, TextState::shown, 30)}),
        100);
    rota_.update(inbox({message(1, TextState::shown, 10), message(3, TextState::shown, 30)}), 200);
    rota_.update(inbox({message(3, TextState::shown, 30)}), 300);
    EXPECT_EQ(log_, (std::vector<std::string>{"1@20100", "hide", "3@20300"}));
    // The time of the message is over, so the screens show something different.
    rota_.update(inbox({}), 30'000);
    EXPECT_EQ(log_.size(), 3U);
}

}  // namespace
