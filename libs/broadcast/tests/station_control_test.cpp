// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/station_control.hpp>
#include <deckcast/broadcast/trigger.hpp>

#include "station.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using namespace dc::broadcast::test;
using dc::ErrorCode;
using dc::Result;
using dc::s64;
using enum CommandKind;

/// A player that keeps the log. The derived class tells which program it is.
class TestPlayer : public RundownRunner {
public:
    /// Uses the rate of the program.
    explicit TestPlayer(TickRate rate) : RundownRunner({rate, 10'000, 1'000}) {}

    std::vector<RundownItem> started;  ///< The items that started.
    std::vector<AsRunEntry> entries;   ///< The log.
    std::string broken;                ///< The title of an item that fails.

protected:
    /// Has nothing to load.
    void prepare(const RundownItem& /*item*/) override {}

    /// Keeps the item.
    [[nodiscard]] Result<void> start(const RundownItem& item, const ItemStart& /*how*/) override {
        if (item.title == broken) {
            return dc::fail(ErrorCode::io, "No file.");
        }
        started.push_back(item);
        return {};
    }

    /// Has nothing to stop.
    void stop(const RundownItem& /*item*/, s64 /*at_ms*/, bool /*cut*/) override {}

    /// Keeps the entry.
    void log(const AsRunEntry& entry) override { entries.push_back(entry); }
};

/// Makes a song of a rundown.
RundownItem song(MediaId media, s64 starts_ms, s64 ends_ms, const char* title) {
    RundownItem item;
    item.media = media;
    item.starts_ms = starts_ms;
    item.ends_ms = ends_ms;
    item.title = title;
    return item;
}

/// A program with all the parts.
class TestProgram : public StationControl {
public:
    /// Sets the rate of the program: milliseconds for Air, and frames for Roll.
    explicit TestProgram(TickRate rate) : StationControl({&player, &delay, &guests}), player(rate) {
        player.load({song(1, monday, monday + minute, "Song"), song(2, monday + minute, monday + 2 * minute, "Next")});
        player.advance(monday);
    }

    TestPlayer player;
    DelayControl delay{{8'000, 8'000, 0, 0, {}}};
    GuestList guests;
    s64 removed{0};                      ///< The time of the dumps.
    std::vector<std::string> own_calls;  ///< The markers and the custom actions.

protected:
    /// Has the items of the test station.
    [[nodiscard]] Result<MediaItem> find_media(MediaId media) override {
        for (MediaItem& item : library()) {
            if (item.id == media) {
                return std::move(item);
            }
        }
        return dc::fail(ErrorCode::not_found, "The item does not exist.");
    }

    /// Keeps the time.
    void drop_delayed(s64 removed_ms) override { removed += removed_ms; }

    /// Keeps the marker.
    [[nodiscard]] Result<void> send_marker(const Command& command, s64 /*now_ms*/) override {
        own_calls.push_back("marker " + std::to_string(command.length_ms));
        return {};
    }

    /// Keeps the action.
    [[nodiscard]] Result<void> run_custom(const Command& command, std::string_view person, s64 /*now_ms*/) override {
        own_calls.push_back(command.name + " " + std::string(person));
        return {};
    }
};

/// A program with a library only.
class SmallProgram : public StationControl {
public:
    /// Has no parts.
    SmallProgram() : StationControl({}) {}

protected:
    /// Has no items.
    [[nodiscard]] Result<MediaItem> find_media(MediaId /*media*/) override {
        return dc::fail(ErrorCode::not_found, "The item does not exist.");
    }
};

/// Gives the code of an error, or ErrorCode::internal for no error.
ErrorCode code_of(const Result<void>& result) {
    return result.ok() ? ErrorCode::internal : result.error().code;
}

/// One trigger starts the same kind of item in Air and in Roll.
TEST(StationControl, OneTriggerInTwoPrograms) {
    Trigger trigger;
    trigger.input = "Mixer 1";
    trigger.command = {play_media, 5000, "", 0};
    TriggerMap map({trigger});
    const auto commands = map.update(TriggerSource::contact, "Mixer 1", true, monday + 10'000);
    ASSERT_EQ(commands.size(), 1U);

    TestProgram air({1'000, 1});
    TestProgram roll({30'000, 1'001});
    for (TestProgram* program : {&air, &roll}) {
        ASSERT_TRUE(program->run(commands[0], "Sam", monday + 10'000).ok());
        const RundownItem* const item = program->player.current();
        ASSERT_NE(item, nullptr);
        EXPECT_EQ(item->kind, ItemKind::jingle);
        EXPECT_EQ(item->title, "Jingle 0");
        EXPECT_EQ(item->starts_ms, monday + 10'000);
        // The song ended early, and the rundown continues after the jingle.
        ASSERT_EQ(program->player.entries.size(), 1U);
        EXPECT_EQ(program->player.entries[0].state, AsRunState::cut);
        EXPECT_EQ(program->player.entries[0].person, "Sam");
        program->player.advance(monday + 18'100);
        EXPECT_EQ(program->player.current()->title, "Next");
        EXPECT_EQ(program->player.entries[1].planned_ms, 0);
    }
    EXPECT_NEAR(static_cast<double>(air.player.entries[1].ends_ms), static_cast<double>(roll.player.entries[1].ends_ms),
                34.0);
}

/// A trigger does not remove the waiting items when the program loads the rundown again.
TEST(StationControl, ReloadAfterTrigger) {
    TestProgram p({});
    ASSERT_TRUE(p.run({play_media, 5000, "", 0}, "", monday + 90'000).ok());
    p.player.load({song(2, monday + minute, monday + 2 * minute, "Next")});
    EXPECT_EQ(p.player.waiting().size(), 1U);
}

/// A live source stays on air until the next item. A graphic shows over it.
TEST(StationControl, SourceGraphicAndNext) {
    TestProgram p({});
    ASSERT_TRUE(p.run({play_source, 0, "Studio 2", 0}, "Sam", monday + 1'000).ok());
    p.player.advance(monday + 3'600'000);
    EXPECT_EQ(p.player.current()->kind, ItemKind::live);
    EXPECT_EQ(p.player.current()->source, "Studio 2");

    ASSERT_TRUE(p.run({show_graphic, 0, "Name", 5'000}, "Kim", monday + 3'600'000).ok());
    ASSERT_TRUE(p.run({show_graphic, 0, "Logo", 0}, "", monday + 3'600'000).ok());
    EXPECT_EQ(p.player.started.back().source, "Logo");
    EXPECT_EQ(p.player.current()->source, "Studio 2");
    p.player.entries.clear();
    p.player.advance(monday + 3'605'010);
    ASSERT_EQ(p.player.entries.size(), 1U);
    EXPECT_EQ(p.player.entries[0].kind, ItemKind::graphic);
    EXPECT_EQ(p.player.entries[0].person, "Kim");
    EXPECT_EQ(p.player.entries[0].planned_ms, 0);
    EXPECT_EQ(p.player.entries[0].ends_ms, monday + 3'605'000);

    ASSERT_TRUE(p.run({next, 0, "", 0}, "Sam", monday + 3'606'000).ok());
    EXPECT_EQ(p.player.current()->title, "Next");
    ASSERT_EQ(p.player.entries.size(), 3U);  // The logo and the source.
    EXPECT_EQ(code_of(p.run({next, 0, "", 0}, "Sam", monday + 3'607'000)), ErrorCode::conflict);
    EXPECT_EQ(p.player.current()->title, "Next");
}

/// The errors of the parts come back.
TEST(StationControl, Errors) {
    TestProgram p({});
    EXPECT_EQ(code_of(p.run({play_media, 0, "", 0}, "", monday)), ErrorCode::invalid_argument);
    EXPECT_EQ(code_of(p.run({play_media, 99'999, "", 0}, "", monday)), ErrorCode::not_found);
    EXPECT_EQ(p.player.current()->title, "Song");
    p.player.broken = "Studio 2";
    EXPECT_EQ(code_of(p.run({show_graphic, 0, "Studio 2", 0}, "", monday)), ErrorCode::io);
    EXPECT_EQ(code_of(p.run({play_source, 0, "Studio 2", 0}, "", monday)), ErrorCode::io);
    EXPECT_EQ(p.player.entries.back().state, AsRunState::failed);
    EXPECT_EQ(code_of(p.run({show_graphic, 0, "Logo", 0}, "", monday)), ErrorCode::conflict);  // Nothing is on air.
    EXPECT_EQ(p.player.show_graphic({}, monday, "").error().code, ErrorCode::invalid_argument);
}

/// The delay and the guests work together: a caller goes on air only with the delay.
TEST(StationControl, DelayAndGuests) {
    TestProgram p({});
    Guest guest;
    guest.line = "Line 1";
    const GuestId id = p.guests.add(guest, 0).value();
    ASSERT_TRUE(p.guests.set_connected(id, true, 0).ok());
    ASSERT_TRUE(p.guests.set_ready(id, 0).ok());
    const Command on{guest_on_air, 0, "Line 1", 0};
    EXPECT_EQ(code_of(p.run(on, "", 0)), ErrorCode::conflict);
    EXPECT_EQ(code_of(p.run({dump_delay, 0, "", 0}, "", 0)), ErrorCode::conflict);
    ASSERT_TRUE(p.run({start_delay, 0, "", 0}, "", 0).ok());
    ASSERT_TRUE(p.run(on, "", 0).ok());
    EXPECT_TRUE(p.guests.guests()[0].audible());
    ASSERT_TRUE(p.run({dump_delay, 0, "", 0}, "", 0).ok());
    EXPECT_EQ(p.removed, 8'000);
    ASSERT_TRUE(p.run({guest_off_air, 0, "Line 1", 0}, "", 0).ok());
    EXPECT_EQ(code_of(p.run({guest_off_air, 0, "Line 9", 0}, "", 0)), ErrorCode::not_found);
    ASSERT_TRUE(p.run({leave_delay, 0, "", 0}, "", 0).ok());
    EXPECT_EQ(p.delay.state(0), DelayState::off);
}

/// The program does its own actions. A program without a part does not support its commands.
TEST(StationControl, OwnActions) {
    TestProgram p({});
    ASSERT_TRUE(p.run({break_start, 0, "", 90'000}, "Sam", 0).ok());
    ASSERT_TRUE(p.run({custom, 0, "camera 2", 0}, "Sam", 0).ok());
    EXPECT_EQ(p.own_calls, (std::vector<std::string>{"marker 90000", "camera 2 Sam"}));

    SmallProgram small;
    for (const Command& command :
         {Command{next, 0, "", 0}, Command{start_delay, 0, "", 0}, Command{guest_on_air, 0, "Line 1", 0},
          Command{break_end, 0, "", 0}, Command{custom, 0, "camera 2", 0}}) {
        EXPECT_EQ(code_of(small.run(command, "", 0)), ErrorCode::unsupported) << info_of(command.kind).name;
    }
}

}  // namespace
