// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/inbox.hpp>
#include <deckcast/broadcast/moderation.hpp>

#include "station.hpp"
#include "station_tables.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::s64;

/// Makes a message with a text.
Message says(const std::string& text) {
    Message m;
    m.sender = "+15550100";
    m.name = "Kim";
    m.text = text;
    m.received_ms = monday;
    return m;
}

/// The rules find full words, also with accents and signs in them.
TEST(Moderator, Words) {
    const Moderator rules({{}, {"Darn", "bad word", "Čert", "слово", "!!"}, true, 0, 0});
    const auto held = [&rules](const std::string& text) {
        return rules.check(says(text), 0) == HoldReason::blocked_word;
    };
    EXPECT_TRUE(held("darn"));
    EXPECT_TRUE(held("Oh DARN!"));
    EXPECT_TRUE(held("a dárn song"));
    EXPECT_TRUE(held("a bad,  WORD."));
    EXPECT_TRUE(held("cert"));
    EXPECT_TRUE(held("одно слово"));
    EXPECT_FALSE(held("darning is fun"));
    EXPECT_FALSE(held("bad. A word"));
    EXPECT_FALSE(held("Hello!!"));
    EXPECT_FALSE(held(""));
    Message m = says("Hello");
    m.name = "Darn";
    EXPECT_EQ(rules.check(m, 0), HoldReason::blocked_word);
}

/// The other rules.
TEST(Moderator, SendersLinksAndNumbers) {
    const Moderator rules({{"Bad@Example.com"}, {}, true, 3, 1000});
    Message m = says("Hello");
    EXPECT_EQ(rules.check(m, 2), HoldReason::none);
    EXPECT_EQ(rules.check(m, 3), HoldReason::too_many);
    m.sender.clear();
    EXPECT_EQ(rules.check(m, 3), HoldReason::none);
    m.sender = "bad@example.COM";
    EXPECT_EQ(rules.check(m, 0), HoldReason::blocked_sender);
    EXPECT_EQ(rules.check(says("see HTTPS://example.com"), 0), HoldReason::link);
    EXPECT_EQ(rules.check(says("see WWW.example.com"), 0), HoldReason::link);
    const Moderator open({{}, {}, false, 0, 0});
    EXPECT_EQ(open.check(says("see https://example.com"), 1000), HoldReason::none);
}

/// Only an approved message goes on air, and then it stays used.
TEST(Moderator, States) {
    using enum MessageState;
    EXPECT_TRUE(can_change(waiting, approved));
    EXPECT_TRUE(can_change(held, approved));
    EXPECT_TRUE(can_change(refused, approved));
    EXPECT_TRUE(can_change(approved, refused));
    EXPECT_TRUE(can_change(approved, used));
    EXPECT_FALSE(can_change(waiting, used));
    EXPECT_FALSE(can_change(held, used));
    EXPECT_FALSE(can_change(refused, used));
    EXPECT_FALSE(can_change(used, refused));
    EXPECT_FALSE(can_change(approved, approved));
    EXPECT_FALSE(can_change(approved, waiting));
}

/// Runs a test on one back end, with a channel.
class Inboxes : public StationTest {
protected:
    /// Opens the inbox and adds a channel.
    void SetUp() override {
        StationTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto inbox = Inbox::open(config_, "air");
        ASSERT_TRUE(inbox.ok()) << inbox.error().message;
        inbox_ = std::move(inbox).value();
        channel_ = add_channel(inbox_->connection());
        ASSERT_NE(channel_, 0);
    }

    /// Receives a message that must not fail.
    Message receive(Message message) {
        message.channel = channel_;
        const auto done = inbox_->receive(message, rules_);
        EXPECT_TRUE(done.ok()) << (done.ok() ? "" : done.error().message);
        return done.value_or(Message{});
    }

    Moderator rules_{{{}, {"darn"}, true, 2, minute}};
    std::unique_ptr<Inbox> inbox_;
    ChannelId channel_{0};
};

/// All the values come back. A person approves the message, and then it goes on air.
TEST_P(Inboxes, FromTheListenerToTheAir) {
    Message m = says("Please play Song 7 é");
    m.kind = MessageKind::web;
    m.outside_id = "abc";
    m.file = "voice/1.opus";
    m.request = 7;
    m.person = "Not from outside";
    Message saved = receive(m);
    EXPECT_NE(saved.id, 0);
    EXPECT_EQ(saved.state, MessageState::waiting);
    EXPECT_EQ(inbox_->messages(channel_, monday, monday + 1).value(), std::vector{saved});
    EXPECT_EQ(receive(m), saved);  // The service sent it again.

    EXPECT_EQ(inbox_->change(saved.id, MessageState::used, "Sam", monday).error().code, ErrorCode::conflict);
    ASSERT_TRUE(inbox_->change(saved.id, MessageState::approved, "Sam", monday + 5).ok());
    ASSERT_TRUE(inbox_->change(saved.id, MessageState::used, "Kim", monday + 6).ok());
    EXPECT_EQ(inbox_->change(saved.id + 1, MessageState::approved, "Sam", 0).error().code, ErrorCode::not_found);
    saved.state = MessageState::used;
    saved.person = "Kim";
    saved.changed_ms = monday + 6;
    EXPECT_EQ(inbox_->messages(channel_, monday, monday + 1, MessageState::used).value(), std::vector{saved});
    EXPECT_TRUE(inbox_->messages(channel_, monday, monday + 1, MessageState::waiting).value().empty());
}

/// The rules hold a message. A word after the end of the column is also found.
TEST_P(Inboxes, Rules) {
    EXPECT_EQ(receive(says(std::string(2500, 'x') + " darn")).reason, HoldReason::blocked_word);
    EXPECT_EQ(receive(says("Hello")).state, MessageState::waiting);
    const Message third = receive(says("Hello again"));
    EXPECT_EQ(third.state, MessageState::held);
    EXPECT_EQ(third.reason, HoldReason::too_many);
    Message later = says("Hello");
    later.received_ms += minute;
    EXPECT_EQ(receive(later).state, MessageState::waiting);
    Message other = says("Hello");
    other.sender = "+15550199";
    EXPECT_EQ(receive(other).state, MessageState::waiting);
    Message nowhere = says("Hello");
    nowhere.channel = channel_ + 1;
    EXPECT_EQ(inbox_->receive(nowhere, rules_).error().code, ErrorCode::not_found);
}

/// Personal data goes away after its time, or when the sender asks for it.
TEST_P(Inboxes, Remove) {
    for (int i = 0; i < 4; ++i) {
        Message m = says("Hello");
        m.received_ms += i * hour;
        m.sender = i == 3 ? "other" : m.sender;
        receive(m);
    }
    EXPECT_EQ(inbox_->remove_before(channel_, monday + hour).value(), 1);
    EXPECT_EQ(inbox_->remove_sender(channel_, "+15550100").value(), 2);
    EXPECT_EQ(inbox_->remove_sender(channel_, "+15550100").value(), 0);
    EXPECT_EQ(inbox_->messages(channel_, monday, monday + day).value().size(), 1U);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Inboxes, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
