// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/guest_store.hpp>

#include "venue_db_test.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::venue::test::at;
using dc::venue::test::open_store;

/// Runs a test on one back end with a night and one phone. Two programs have the store open.
class Guests : public dc::venue::test::VenueTest {
protected:
    /// Opens the stores and adds the phone.
    void SetUp() override {
        VenueTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        nights_ = open_store<NightStore>(config_, "vox");
        store_ = open_store<GuestStore>(config_, "vox");
        floor_ = open_store<GuestStore>(config_, "floor");
        ASSERT_TRUE(nights_ && store_ && floor_);
        night_ = nights_->add_night(dc::venue::test::sample_night()).value_or(0);
        ASSERT_NE(night_, 0);
        auto phone = store_->visit(night_, "key-1");
        ASSERT_TRUE(phone.ok()) << phone.error().message;
        phone_ = phone.value().id;
    }

    /// Sends a message of the phone, and gives its ID.
    GuestMessageId send(const char* text, dc::s64 at_ms) {
        GuestMessage m;
        m.night = night_;
        m.phone = phone_;
        m.name = "Maya";
        m.text = text;
        m.at_ms = at_ms;
        m.state = TextState::shown;  // The store must not use it.
        auto id = store_->add_message(m);
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.value_or(0);
    }

    /// Gives the texts of the messages with a state.
    std::string texts(TextState state) {
        std::string all;
        auto found = floor_->messages(night_, state);
        EXPECT_TRUE(found.ok()) << (found.ok() ? "" : found.error().message);
        for (const GuestMessage& m : found.value()) {
            EXPECT_EQ(m.can_show(), state == TextState::shown);
            all += m.text + " ";
        }
        return all;
    }

    std::unique_ptr<NightStore> nights_;
    std::unique_ptr<GuestStore> store_;
    std::unique_ptr<GuestStore> floor_;
    NightId night_{0};
    PhoneId phone_{0};
};

/// Checks that a phone keeps its data, and that two visits at the same time add one phone.
TEST_P(Guests, APhoneComesBack) {
    ASSERT_TRUE(store_->set_name(night_, phone_, "Zoë 🎤").ok());
    ASSERT_TRUE(store_->set_singer(night_, phone_, 12).ok());
    const auto again = floor_->visit(night_, "key-1");
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value().id, phone_);
    EXPECT_EQ(again.value().name, "Zoë 🎤");
    EXPECT_EQ(again.value().singer, 12);
    EXPECT_FALSE(again.value().blocked);
    EXPECT_NE(store_->visit(night_, "key-2").value().id, phone_);
    EXPECT_EQ(store_->find(night_, "key-1").value()->id, phone_);
    EXPECT_FALSE(store_->find(night_, "key-9").value().has_value());
    EXPECT_EQ(store_->visit(night_, "").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->visit(night_ + 100, "key-1").error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->phone(night_ + 100, phone_).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->set_name(night_, phone_ + 100, "x").error().code, ErrorCode::not_found);
    for (int round = 0; round < 5; ++round) {
        const std::string key = "new-" + std::to_string(round);
        EXPECT_EQ(
            dc::db::test::count_winners(*store_, *floor_, [&](GuestStore& s) { return s.visit(night_, key).ok(); }), 2);
    }
}

/// Checks that no message shows before a person approves it.
TEST_P(Guests, AMessageWaitsForAPerson) {
    const GuestMessageId first = send("one", at(1));
    send("two", at(2));
    EXPECT_EQ(texts(TextState::waiting), "one two ");
    EXPECT_EQ(texts(TextState::shown), "");
    ASSERT_TRUE(floor_->set_state(night_, first, TextState::shown, at(3)).ok());
    EXPECT_EQ(store_->set_state(night_, first, TextState::shown, at(3)).error().code, ErrorCode::conflict);
    EXPECT_EQ(texts(TextState::shown), "one ");
    EXPECT_EQ(floor_->messages(night_, TextState::shown).value().front().changed_ms, at(3));
    ASSERT_TRUE(store_->set_state(night_, first, TextState::declined, at(4)).ok());
    EXPECT_EQ(store_->set_state(night_, first, TextState::waiting, at(5)).error().code, ErrorCode::conflict);
    EXPECT_EQ(texts(TextState::declined), "one ");
    EXPECT_EQ(store_->set_state(night_, first + 100, TextState::shown, at(4)).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->messages_since(phone_, at(1)).value(), 2);
    EXPECT_EQ(store_->messages_since(phone_, at(2)).value(), 1);
}

/// Checks that a blocked phone has no message on a screen, and can send none.
TEST_P(Guests, ABlockedPhone) {
    ASSERT_TRUE(store_->set_state(night_, send("shown", at(1)), TextState::shown, at(1)).ok());
    send("waiting", at(2));
    ASSERT_TRUE(floor_->set_blocked(night_, phone_, true, at(3)).ok());
    EXPECT_EQ(texts(TextState::declined), "shown waiting ");
    EXPECT_TRUE(store_->visit(night_, "key-1").value().blocked);
    GuestMessage m;
    m.night = night_;
    m.phone = phone_;
    m.text = "again";
    EXPECT_EQ(store_->add_message(m).error().code, ErrorCode::conflict);
    ASSERT_TRUE(store_->set_blocked(night_, phone_, false, at(4)).ok());
    EXPECT_TRUE(store_->add_message(m).ok());
    m.text.assign(201, 'x');
    EXPECT_EQ(store_->add_message(m).error().code, ErrorCode::invalid_argument);
    m.text.clear();
    EXPECT_EQ(store_->add_message(m).error().code, ErrorCode::invalid_argument);
}

/// Checks that the personal data goes away, also with the night.
TEST_P(Guests, Forgets) {
    send("one", at(1));
    ASSERT_TRUE(store_->forget(night_).ok());
    EXPECT_EQ(texts(TextState::waiting), "");
    EXPECT_EQ(store_->phone(night_, phone_).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->forget(night_ + 100).error().code, ErrorCode::not_found);
    phone_ = store_->visit(night_, "key-1").value().id;
    send("two", at(2));
    ASSERT_TRUE(nights_->remove_night(night_).ok());
    EXPECT_EQ(texts(TextState::waiting), "");
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Guests, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
