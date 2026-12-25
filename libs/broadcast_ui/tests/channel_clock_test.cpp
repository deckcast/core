// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/channel_clock.hpp>
#include <deckcast/broadcast_ui/station_text.hpp>

#include <gtest/gtest.h>

namespace {

using namespace dc::broadcast_ui;
using dc::s64;
using dc::broadcast::TickRate;

/// 2026-12-25 00:00 UTC.
constexpr s64 friday = 1'798'156'800'000;

/// Makes a clock in UTC.
ChannelClock clock(TickRate rate = {}, bool hours_24 = true) {
    return {dc::broadcast::Channel{.name = "A", .time_zone = "UTC"}, rate, hours_24};
}

/// Checks the texts of a radio channel.
TEST(ChannelClock, WritesSeconds) {
    const ChannelClock radio = clock();
    EXPECT_FALSE(radio.frames());
    EXPECT_EQ(radio.start(friday + 50'607'900), "14:03:27");
    EXPECT_EQ(clock({}, false).start(friday + 50'607'000), "2:03:27 PM");
    EXPECT_EQ(radio.length(211'400), "3:31");
    EXPECT_EQ(radio.length(3'600'000), "1:00:00");
    EXPECT_EQ(radio.difference(400), "0");
    EXPECT_EQ(radio.difference(6'000), "+6 s");
    EXPECT_EQ(radio.difference(-84'000), "-1:24");
}

/// Checks the texts of a TV channel.
TEST(ChannelClock, WritesFrames) {
    const ChannelClock tv = clock({25, 1}, false);
    EXPECT_TRUE(tv.frames());
    EXPECT_EQ(tv.start(friday + 50'607'480), "14:03:27:12");
    EXPECT_EQ(tv.length(211'480), "0:03:31:12");
    EXPECT_EQ(tv.difference(120), "+3 f");
    EXPECT_EQ(tv.difference(-2'000), "-2 s");
}

/// Checks that each frame of a day comes back from its text, for all the usual rates.
TEST(ChannelClock, ReadsWhatItWrites) {
    for (const TickRate rate : {TickRate{25, 1}, TickRate{30'000, 1001}, TickRate{24'000, 1001}, TickRate{60, 1}}) {
        const ChannelClock tv = clock(rate);
        const s64 first = rate.to_tick(friday);
        for (s64 tick = 1; tick < rate.ticks(86'000'000); tick += 997) {
            const s64 at = rate.to_ms(first + tick);
            ASSERT_EQ(tv.parse_start(tv.start(at), friday / 86'400'000), at) << tv.start(at);
            const s64 length = rate.to_ms(tick);
            ASSERT_EQ(tv.parse_length(tv.length(length)), length) << tv.length(length);
        }
    }
}

/// Checks the texts that a person can type.
TEST(ChannelClock, ReadsLengths) {
    const ChannelClock radio = clock();
    EXPECT_EQ(radio.parse_length("45"), 45'000);
    EXPECT_EQ(radio.parse_length("3:31"), 211'000);
    EXPECT_EQ(radio.parse_length("90:00"), 5'400'000);
    for (const char* wrong : {"", "0", "3:", ":31", "3:60", "1:2:3:4", "-3", "3,5", "9999999"}) {
        EXPECT_FALSE(radio.parse_length(wrong).has_value()) << wrong;
    }
    EXPECT_FALSE(clock({25, 1}).parse_length("0:00:01:25").has_value());
    EXPECT_FALSE(clock({25, 1}).parse_start("10:00:00:25", 0).has_value());
    EXPECT_EQ(clock({25, 1}).parse_start("10:00", 0), 36'000'000);
}

/// Checks the sentences for the problems of a rundown.
TEST(StationText, WritesTheProblems) {
    using dc::broadcast::RundownProblemKind;
    EXPECT_EQ(problems_text({}, clock()), "");
    EXPECT_EQ(problems_text({{RundownProblemKind::gap, friday, friday + 12'000, {}}}, clock()),
              "00:00:00: nothing is planned for 0:12.");
    EXPECT_EQ(problems_text({{RundownProblemKind::no_media, friday, friday, "Gold"},
                             {RundownProblemKind::repeat, friday, friday, "A"},
                             {RundownProblemKind::no_time, friday, friday, "B"}},
                            clock()),
              "00:00:00: the library has no item for \"Gold\". And 2 more problems.");
}

/// Checks that a title never is empty.
TEST(StationText, NamesAnItem) {
    dc::broadcast::RundownItem item;
    item.kind = dc::broadcast::ItemKind::voice_track;
    EXPECT_EQ(title_of(item), "Voice track");
    item.source = "Studio 1";
    EXPECT_EQ(title_of(item), "Studio 1");
    item.title = "Link";
    item.artist = "Sam";
    EXPECT_EQ(title_of(item), "Link · Sam");
}

}  // namespace
