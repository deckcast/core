// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/script.hpp>
#include <deckcast/broadcast/script_store.hpp>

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

/// Words, numbers and characters without spaces have a time. Notes have only their own time.
TEST(ReadTime, Words) {
    EXPECT_EQ(reading_size("").words, 0);
    EXPECT_EQ(reading_size("The mayor's plan - it's new.").words, 5);
    EXPECT_EQ(reading_size("Übermut tut selten gut").words, 4);
    EXPECT_EQ(reading_size("In 2027, 5 cats").words, 5);  // "In", two for 2027, one for 5, and "cats".
    EXPECT_EQ(reading_size("“Yes” … he said").words, 3);
    EXPECT_EQ(reading_size("日本語です").words, 3);
    EXPECT_EQ(reading_size("Новости дня").words, 2);
}

/// A note adds its time.
TEST(ReadTime, Notes) {
    const ReadingSize size = reading_size("Hello [smile] and [Clip of the mayor 1:05] goodbye [0:10 ][x 9:99][:30]");
    EXPECT_EQ(size.words, 3);
    EXPECT_EQ(size.inserts_ms, 75'000);
    EXPECT_EQ(reading_size("a [b c").words, 3);
    EXPECT_EQ(read_time_ms("one two three", 180), 1000);
    EXPECT_EQ(read_time_ms("one two three", 0), 1000);
    EXPECT_EQ(read_time_ms("one two three [0:30]", 60), 33'000);
}

/// The script has the start of each story and the time that is too much.
TEST(ScriptTimes, StartsAndTotal) {
    Story a;
    a.id = 1;
    a.text = "one two three";
    a.state = StoryState::approved;
    Story b;
    b.id = 2;
    b.text = "[0:30]";
    Script script;
    script.stories = {2, 1, 9, 1};
    script.length_ms = 31'000;
    const ScriptTimes times = script_times(script, std::vector{a, b});
    EXPECT_EQ(times.offsets_ms, (std::vector<s64>{0, 30'000, 31'000, 31'000}));
    EXPECT_EQ(times.total_ms, 32'000);
    EXPECT_EQ(times.over_ms, 1000);
    EXPECT_EQ(times.not_approved, 2U);
    script.length_ms = 0;
    EXPECT_EQ(script_times(script, {}).over_ms, 0);
}

/// Runs a test on one back end, with a channel.
class Scripts : public StationTest {
protected:
    /// Opens the store and adds a channel.
    void SetUp() override {
        StationTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        auto store = ScriptStore::open(config_, "air");
        ASSERT_TRUE(store.ok()) << store.error().message;
        store_ = std::move(store).value();
        channel_ = add_channel(store_->connection());
        ASSERT_NE(channel_, 0);
    }

    /// Saves a new story that must not fail.
    Story add(const std::string& title, std::string text, s64 at_ms) {
        const auto saved = store_->save(Story{0, channel_, title, "Sam", std::move(text), StoryState::draft, at_ms, 0});
        EXPECT_TRUE(saved.ok()) << (saved.ok() ? "" : saved.error().message);
        return saved.value_or(Story{});
    }

    std::unique_ptr<ScriptStore> store_;
    ChannelId channel_{0};
};

/// A long text comes back in full, and the second person to write gets an error.
TEST_P(Scripts, Stories) {
    std::string text;
    for (int i = 0; i < 1500; ++i) {
        text += "né " + std::to_string(i) + (i % 7 == 0 ? "\n" : " ");
    }
    Story story = add("Budget", text, monday);
    EXPECT_EQ(story.revision, 1);
    EXPECT_EQ(store_->story(story.id).value(), story);

    Story mine = story;
    mine.text = "Short";
    mine.state = StoryState::ready;
    mine.changed_ms = monday + 1;
    const auto saved = store_->save(mine);
    ASSERT_TRUE(saved.ok()) << saved.error().message;
    EXPECT_EQ(saved.value().revision, 2);
    EXPECT_EQ(store_->save(story).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->story(story.id).value(), saved.value());

    const Story empty = add("Weather", "", monday + 5);
    EXPECT_EQ(store_->stories(channel_, monday).value(), (std::vector{empty, saved.value()}));
    EXPECT_EQ(store_->stories(channel_, monday + 5).value(), std::vector{empty});
    EXPECT_EQ(store_->story(999).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(Story{}).error().code, ErrorCode::invalid_argument);
    story.id = 999;
    EXPECT_EQ(store_->save(story).error().code, ErrorCode::not_found);
}

/// A script keeps the order of its stories. A story that goes away also leaves the scripts.
TEST_P(Scripts, Lists) {
    const Story a = add("A", "a", monday);
    const Story b = add("B", "b", monday);
    const Story c = add("C", "c", monday);
    Script script{0, channel_, "News at 18", monday + 18 * hour, 3 * minute, 170, {c.id, a.id, b.id, a.id}};
    script.id = key(store_->save(script));
    EXPECT_EQ(store_->scripts(channel_, monday, monday + day).value(), std::vector{script});
    EXPECT_TRUE(store_->scripts(channel_, monday, monday + 18 * hour).value().empty());
    EXPECT_EQ(store_->stories_of(script.id).value(), (std::vector{c, a, b}));

    ASSERT_TRUE(store_->remove_story(a.id).ok());
    EXPECT_EQ(store_->remove_story(a.id).error().code, ErrorCode::not_found);
    script.stories = {c.id, b.id};
    EXPECT_EQ(store_->scripts(channel_, monday, monday + day).value(), std::vector{script});
    script.title = "News";
    script.stories = {b.id};
    EXPECT_EQ(key(store_->save(script)), script.id);
    EXPECT_EQ(store_->scripts(channel_, monday, monday + day).value(), std::vector{script});
    ASSERT_TRUE(store_->remove_script(script.id).ok());
    EXPECT_EQ(store_->remove_script(script.id).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->save(script).error().code, ErrorCode::not_found);
    EXPECT_TRUE(store_->story(b.id).ok());
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Scripts, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
