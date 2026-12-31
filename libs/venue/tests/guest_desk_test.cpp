// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/guest_desk.hpp>

#include "pool_test_util.hpp"
#include "venue_db_test.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace {

using namespace dc::venue;
using dc::s64;
using dc::library::RequestStore;
using dc::venue::test::at;
using dc::venue::test::minute;
using dc::venue::test::open_store;
using enum GuestAnswer;

/// The page of a night with 20 songs, in a SQLite file.
class GuestDeskTest : public ::testing::Test {
protected:
    /// Opens the stores and the page.
    void SetUp() override {
        dc::db::Config config;
        config.file = file_.path();
        nights_ = open_store<NightStore>(config, "vox");
        guests_ = open_store<GuestStore>(config, "vox");
        singers_ = open_store<SingerStore>(config, "vox");
        quiz_ = open_store<QuizStore>(config, "vox");
        requests_ = std::move(RequestStore::open(config, "floor", "vox")).value();
        ASSERT_TRUE(nights_ && guests_ && singers_ && quiz_ && requests_);
        night_ = nights_->add_night(dc::venue::test::sample_night()).value_or(0);
        GuestRules rules;
        rules.blocked_words = {"darn"};
        desk_.emplace(night_, GuestDesk::Sources{*guests_, *requests_, *singers_, *quiz_, pool_, pool_}, rules);
    }

    /// Gives a phone with a name.
    GuestPhone phone(const std::string& key) {
        auto found = desk_->visit(key);
        EXPECT_TRUE(found.ok()) << (found.ok() ? "" : found.error().message);
        if (found.value().name.empty()) {
            EXPECT_EQ(answer(desk_->set_name(found.value(), "Name " + key)), done);
        }
        return desk_->visit(key).value();
    }

    /// Gives the answer, and fails the test for an error.
    static GuestAnswer answer(const dc::Result<GuestReply>& reply) {
        EXPECT_TRUE(reply.ok()) << (reply.ok() ? "" : reply.error().message);
        return reply.ok() ? reply.value().answer : closed;
    }

    dc::db::test::TempDatabase file_{"guest_desk"};
    SongPool pool_{dc::venue::test::random_songs(20)};
    std::unique_ptr<NightStore> nights_;
    std::unique_ptr<GuestStore> guests_;
    std::unique_ptr<SingerStore> singers_;
    std::unique_ptr<QuizStore> quiz_;
    std::unique_ptr<RequestStore> requests_;
    std::optional<GuestDesk> desk_;
    NightId night_{0};
};

/// Checks the hours, the block and the name for each part.
TEST_F(GuestDeskTest, EachPartHasTheSameTests) {
    GuestPhone p = desk_->visit("a").value();
    ASSERT_EQ(desk_->parts().size(), 4U);
    for (GuestPart* part : desk_->parts()) {
        EXPECT_FALSE(part->name().empty());
        EXPECT_EQ(part->admits(p, at(0)), name_needed);
        GuestPhone named = p;
        named.name = "Maya";
        EXPECT_EQ(part->admits(named, at(0)), done);
        part->hours().opens_ms = at(10);
        part->hours().closes_ms = at(20);
        EXPECT_EQ(part->admits(named, at(9)), closed);
        EXPECT_EQ(part->admits(named, at(10)), done);
        EXPECT_EQ(part->admits(named, at(20)), closed);
        named.blocked = true;
        EXPECT_EQ(part->admits(named, at(10)), blocked);
        part->hours() = {.on = false};
        EXPECT_EQ(part->admits(p, at(10)), closed);
    }
    GuestRules rules;
    rules.ask_name = false;
    desk_->set_rules(rules);
    desk_->songs.hours() = {};
    EXPECT_EQ(answer(desk_->songs.ask(p, 1, at(0))), done);
}

/// Checks the names that the page refuses.
TEST_F(GuestDeskTest, Names) {
    const GuestPhone p = desk_->visit("a").value();
    for (const char* name : {"", "  ", "Darn it", "www.example.com"}) {
        EXPECT_EQ(answer(desk_->set_name(p, name)), bad_name) << name;
    }
    EXPECT_EQ(answer(desk_->set_name(p, std::string(101, 'x'))), bad_name);
    EXPECT_EQ(answer(desk_->set_name(p, "  Maya ")), done);
    EXPECT_EQ(desk_->visit("a").value().name, "Maya");
}

/// Checks the requests and the votes.
TEST_F(GuestDeskTest, RequestsAndVotes) {
    const GuestPhone a = phone("a");
    const GuestPhone b = phone("b");
    const auto first = desk_->songs.ask(a, 3, at(0));
    EXPECT_EQ(answer(first), done);
    EXPECT_EQ(requests_->find(first.value().id).value().name, "Name a");
    EXPECT_EQ(answer(desk_->songs.ask(a, 4, at(1))), too_many);
    EXPECT_EQ(answer(desk_->songs.ask(a, 99, at(1))), not_in_list);
    EXPECT_EQ(answer(desk_->songs.ask(b, 3, at(1))), voted);
    EXPECT_EQ(answer(desk_->songs.vote(b, first.value().id, at(1))), already);
    const GuestPhone unnamed = desk_->visit("c").value();
    EXPECT_EQ(answer(desk_->songs.vote(unnamed, first.value().id, at(1))), voted);
    EXPECT_EQ(answer(desk_->songs.vote(b, first.value().id + 9, at(1))), not_in_list);
    ASSERT_TRUE(requests_->track_played(3, at(2)).value());
    EXPECT_EQ(answer(desk_->songs.vote(b, first.value().id, at(3))), not_in_list);
    EXPECT_EQ(answer(desk_->songs.ask(b, 3, at(3))), played_recently);
}

/// Checks the sign-up, the limit, the turns and the withdrawal.
TEST_F(GuestDeskTest, SignsUpToSing) {
    const auto one = desk_->singing.sign_up(phone("a"), 1, at(0));
    ASSERT_EQ(answer(one), done);
    ASSERT_EQ(answer(desk_->singing.sign_up(phone("b"), 2, at(1))), done);
    EXPECT_EQ(answer(desk_->singing.sign_up(phone("a"), 1, at(2))), already);
    ASSERT_EQ(answer(desk_->singing.sign_up(phone("a"), 3, at(2))), done);
    EXPECT_EQ(answer(desk_->singing.sign_up(phone("a"), 4, at(3))), too_many);
    EXPECT_EQ(answer(desk_->singing.sign_up(phone("a"), 99, at(3))), not_in_list);

    const SingerList list = singers_->list(night_).value();
    ASSERT_EQ(list.singers.size(), 2U);
    EXPECT_EQ(list.singers[0].name, "Name a");
    const auto turns = GuestSinging::turns_of(list, phone("a").singer, at(4));
    ASSERT_EQ(turns.size(), 2U);
    EXPECT_EQ(turns[0].place, 1);
    EXPECT_EQ(turns[1].place, 3);
    EXPECT_GT(turns[1].wait_ms, turns[0].wait_ms);

    EXPECT_EQ(answer(desk_->singing.withdraw(phone("b"), one.value().id)), not_in_list);
    EXPECT_EQ(answer(desk_->singing.withdraw(desk_->visit("c").value(), one.value().id)), not_in_list);
    EXPECT_EQ(answer(desk_->singing.withdraw(phone("a"), one.value().id)), done);
    EXPECT_EQ(singers_->list(night_).value().songs.size(), 2U);

    // The host removes the singer. The next sign-up adds the guest again.
    ASSERT_TRUE(singers_->remove_singer(night_, phone("a").singer).ok());
    EXPECT_EQ(answer(desk_->singing.sign_up(phone("a"), 5, at(5))), done);
    EXPECT_EQ(singers_->list(night_).value().singers.size(), 2U);
}

/// Checks that each message waits, and that the filter tells the staff and not the guest.
TEST_F(GuestDeskTest, Messages) {
    const GuestPhone p = phone("a");
    EXPECT_EQ(answer(desk_->messages.send(p, "  Happy 30th Rosa! ", at(0))), done);
    EXPECT_EQ(answer(desk_->messages.send(p, "oh darn", at(1))), done);
    EXPECT_EQ(answer(desk_->messages.send(p, " ", at(2))), bad_text);
    EXPECT_EQ(answer(desk_->messages.send(p, "see www.example.com", at(2))), done);
    EXPECT_EQ(answer(desk_->messages.send(p, "four", at(3))), too_many);
    EXPECT_EQ(answer(desk_->messages.send(p, "four", at(11))), done);
    const auto waiting = guests_->messages(night_, TextState::waiting).value();
    ASSERT_EQ(waiting.size(), 4U);
    EXPECT_EQ(waiting[0].text, "Happy 30th Rosa!");
    EXPECT_EQ(waiting[0].problem, TextProblem::none);
    EXPECT_EQ(waiting[1].problem, TextProblem::blocked_word);
    EXPECT_EQ(waiting[2].problem, TextProblem::link);
    EXPECT_TRUE(guests_->messages(night_, TextState::shown).value().empty());
}

/// Checks that a file keeps all the settings, and that a file with no settings gives the defaults.
TEST(GuestSettingsFile, KeepsTheWords) {
    GuestSettings settings;
    settings.messages_on = false;
    settings.quiz_on = false;
    settings.messages.messages = 5;
    settings.rules.ask_name = false;
    settings.rules.blocked_words = {"heck", "two words"};
    dc::Settings file;
    settings.write(file, "guests");
    const GuestSettings again = GuestSettings::read(file, "guests");
    EXPECT_FALSE(again.messages_on);
    EXPECT_FALSE(again.quiz_on);
    EXPECT_TRUE(again.songs_on);
    EXPECT_EQ(again.messages.messages, 5);
    EXPECT_FALSE(again.rules.ask_name);
    EXPECT_EQ(again.rules.blocked_words, settings.rules.blocked_words);
    EXPECT_TRUE(GuestSettings::read({}, "guests").rules.blocked_words.empty());
    EXPECT_EQ(dc::venue::words_of("one\r\n\n  two \nthree"), (std::vector<std::string>{"one", "two", "three"}));
}

/// Checks that the settings of the staff go to each part, and that the hours of the plan stay.
TEST_F(GuestDeskTest, AppliesTheSettings) {
    GuestSettings settings;
    dc::SettingsMap map;
    settings.bind(map, "guests");
    settings.singing_on = false;
    settings.songs.songs = 2;
    settings.most_waiting = 5;
    settings.messages.messages = 1;
    dc::Settings file;
    map.save(file);
    map.reset();
    EXPECT_TRUE(settings.singing_on);
    map.load(file);
    settings.rules.blocked_words = {"heck"};
    desk_->songs.hours().closes_ms = at(30);
    settings.apply(*desk_);
    const GuestPhone p = phone("a");
    EXPECT_EQ(answer(desk_->singing.sign_up(p, 1, at(1))), closed);
    EXPECT_EQ(answer(desk_->songs.ask(p, 1, at(1))), done);
    EXPECT_EQ(answer(desk_->songs.ask(p, 2, at(1))), done);
    EXPECT_EQ(answer(desk_->songs.ask(p, 3, at(1))), too_many);
    EXPECT_EQ(answer(desk_->songs.ask(p, 3, at(30))), closed);
    EXPECT_EQ(answer(desk_->messages.send(p, "Hi", at(1))), done);
    EXPECT_EQ(answer(desk_->messages.send(p, "Hi", at(1))), too_many);
    EXPECT_EQ(answer(desk_->set_name(p, "Heck")), bad_name);
    EXPECT_EQ(desk_->singing.most_waiting, 5);
}

/// Checks that a blocked phone leaves no request and no message.
TEST_F(GuestDeskTest, BlocksAPhone) {
    const GuestPhone p = phone("a");
    ASSERT_EQ(answer(desk_->songs.ask(p, 1, at(0))), done);
    ASSERT_EQ(answer(desk_->messages.send(p, "Hello", at(0))), done);
    ASSERT_TRUE(desk_->block(p.id, at(1)).ok());
    EXPECT_TRUE(requests_->open_requests().value().empty());
    EXPECT_TRUE(guests_->messages(night_, TextState::waiting).value().empty());
    const GuestPhone now = desk_->visit("a").value();
    EXPECT_EQ(answer(desk_->songs.ask(now, 2, at(20))), blocked);
    EXPECT_EQ(answer(desk_->set_name(now, "New")), blocked);
    EXPECT_FALSE(desk_->block(p.id + 100, at(1)).ok());
}

/// Checks that the switches go into the settings.
TEST(GuestRules, Settings) {
    GuestRules rules;
    dc::SettingsMap map;
    rules.bind(map, "guests");
    rules.ask_name = false;
    dc::Settings settings;
    map.save(settings);
    map.reset();
    EXPECT_TRUE(rules.ask_name);
    map.load(settings);
    EXPECT_FALSE(rules.ask_name);
}

}  // namespace
