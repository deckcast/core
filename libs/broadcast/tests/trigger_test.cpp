// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/trigger.hpp>
#include <deckcast/broadcast/trigger_store.hpp>

#include "db_test_util.hpp"
#include "server_env.hpp"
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
using enum TriggerSource;

/// Makes a trigger that starts the next item.
Trigger button(TriggerSource source, const char* input, CommandKind kind = CommandKind::next) {
    Trigger t;
    t.source = source;
    t.input = input;
    t.command.kind = kind;
    return t;
}

/// The names are for logs and messages.
TEST(Triggers, Names) {
    EXPECT_EQ(name_of(contact), "contact");
    EXPECT_EQ(name_of(network), "network");
    EXPECT_EQ(name_of(static_cast<TriggerSource>(99)), "unknown");
    EXPECT_EQ(info_of(CommandKind::custom).name, "custom action");
    EXPECT_EQ(info_of(static_cast<CommandKind>(99)).name, "unknown");
}

/// A trigger and its command must have the values that they need.
TEST(Triggers, Check) {
    const auto code = [](const Trigger& t) {
        const auto checked = check(t);
        return checked.ok() ? ErrorCode::internal : checked.error().code;
    };
    Trigger t = button(contact, "Mixer 1");
    EXPECT_TRUE(check(t).ok());
    t.command.kind = CommandKind::play_media;
    EXPECT_EQ(code(t), ErrorCode::invalid_argument);
    t.command.media = 7;
    EXPECT_TRUE(check(t).ok());
    t.command.length_ms = -1;
    EXPECT_EQ(code(t), ErrorCode::invalid_argument);
    EXPECT_EQ(code(button(contact, "Mixer 1", CommandKind::guest_on_air)), ErrorCode::invalid_argument);
    EXPECT_EQ(code(button(contact, "Mixer 1", static_cast<CommandKind>(99))), ErrorCode::invalid_argument);
    EXPECT_EQ(code(button(static_cast<TriggerSource>(99), "Mixer 1")), ErrorCode::invalid_argument);
    EXPECT_EQ(code(button(contact, "")), ErrorCode::invalid_argument);
    EXPECT_EQ(code(button(contact, std::string(201, 'x').c_str())), ErrorCode::invalid_argument);
    t = button(cue_tone, "123*");
    t.on_release = true;
    EXPECT_EQ(code(t), ErrorCode::invalid_argument);
    t = button(contact, "Mixer 1");
    t.guard_ms = -1;
    EXPECT_EQ(code(t), ErrorCode::invalid_argument);
    t = button(contact, "Mixer 1", CommandKind::custom);
    t.command.name = std::string(201, 'x');
    EXPECT_EQ(code(t), ErrorCode::invalid_argument);
}

/// A contact starts its command one time for each press. The bounce of the contact does nothing.
TEST(Triggers, PressAndBounce) {
    TriggerMap map({button(contact, "1")});
    EXPECT_EQ(map.update(contact, "1", true, 1'000).size(), 1U);
    EXPECT_TRUE(map.update(contact, "1", true, 5'000).empty());  // The driver reports the level again.
    EXPECT_TRUE(map.update(contact, "1", false, 6'000).empty());
    EXPECT_EQ(map.update(contact, "1", true, 7'000).size(), 1U);
    EXPECT_TRUE(map.update(contact, "1", false, 7'010).empty());
    EXPECT_TRUE(map.update(contact, "1", true, 7'020).empty());
    EXPECT_TRUE(map.update(contact, "1", false, 7'100).empty());
    EXPECT_EQ(map.update(contact, "1", true, 0).size(), 1U);  // The clock went back.
    EXPECT_TRUE(map.update(contact, "2", true, 9'000).empty());
    EXPECT_TRUE(map.update(key, "1", true, 9'000).empty());
}

/// One input can have a command for each direction and more than one command.
TEST(Triggers, ReleaseAndOrder) {
    Trigger release = button(contact, "Fader", CommandKind::guest_off_air);
    release.on_release = true;
    release.command.name = "Line 1";
    Trigger off = button(contact, "Fader");
    off.enabled = false;
    TriggerMap map({button(contact, "Fader", CommandKind::start_delay), release, off,
                    button(contact, "Fader", CommandKind::break_start)});
    const auto pressed = map.update(contact, "Fader", true, 0);
    ASSERT_EQ(pressed.size(), 2U);
    EXPECT_EQ(pressed[0].kind, CommandKind::start_delay);
    EXPECT_EQ(pressed[1].kind, CommandKind::break_start);
    EXPECT_EQ(map.update(contact, "Fader", false, 10), std::vector{release.command});
}

/// A contact that is closed when the program starts does nothing. A new list of triggers keeps the levels.
TEST(Triggers, Levels) {
    TriggerMap map({button(contact, "1")});
    map.set_level(contact, "1", true);
    EXPECT_TRUE(map.update(contact, "1", true, 0).empty());
    map.load({button(contact, "1"), button(contact, "1")});
    EXPECT_TRUE(map.update(contact, "1", true, 10).empty());
    EXPECT_TRUE(map.update(contact, "1", false, 20).empty());
    EXPECT_EQ(map.update(contact, "1", true, 30).size(), 2U);
}

/// A cue tone has no level, so each one starts the command after the guard time.
TEST(Triggers, CueTone) {
    TriggerMap map({button(cue_tone, "123*", CommandKind::break_start)});
    EXPECT_EQ(map.update(cue_tone, "123*", true, 0).size(), 1U);
    EXPECT_TRUE(map.update(cue_tone, "123*", false, 200).empty());
    EXPECT_EQ(map.update(cue_tone, "123*", false, 250).size(), 1U);
}

/// Runs a test on one back end, with a channel.
class TriggerStores : public StationTest {
protected:
    /// Opens the store and adds a channel.
    void SetUp() override {
        StationTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto store = TriggerStore::open(config_, "air");
        ASSERT_TRUE(store.ok()) << store.error().message;
        store_ = std::move(store).value();
        channel_ = add_channel(store_->connection());
        ASSERT_NE(channel_, 0);
    }

    std::unique_ptr<TriggerStore> store_;
    ChannelId channel_{0};
};

/// All the values come back, and a trigger can change and go away.
TEST_P(TriggerStores, SaveChangeRemove) {
    Trigger t{0, channel_, control, "deck.play é", true, 100, false, {CommandKind::play_media, 7, "Name", 5'000}};
    t.id = test::key(store_->save(t));
    Trigger second = button(contact, "Mixer 1");
    second.channel = channel_;
    second.id = test::key(store_->save(second));
    EXPECT_EQ(store_->triggers(channel_).value(), (std::vector{t, second}));

    t.enabled = true;
    t.input = "deck.stop";
    t.command = {CommandKind::play_source, 0, "Studio 2", 0};
    EXPECT_EQ(test::key(store_->save(t)), t.id);
    ASSERT_TRUE(store_->remove(second.id).ok());
    EXPECT_EQ(store_->remove(second.id).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->triggers(channel_).value(), std::vector{t});
    EXPECT_TRUE(store_->triggers(channel_ + 1).value().empty());
}

/// A trigger needs a channel and good values.
TEST_P(TriggerStores, Errors) {
    Trigger t = button(contact, "Mixer 1");
    t.channel = channel_ + 1;
    EXPECT_EQ(store_->save(t).error().code, ErrorCode::not_found);
    t.channel = channel_;
    t.id = 99;
    EXPECT_EQ(store_->save(t).error().code, ErrorCode::not_found);
    t.input.clear();
    EXPECT_EQ(store_->save(t).error().code, ErrorCode::invalid_argument);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, TriggerStores, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
