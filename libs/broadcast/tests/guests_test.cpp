// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/guests.hpp>

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::broadcast;
using dc::ErrorCode;
using dc::s64;

/// Makes a guest.
Guest guest(const char* line, GuestKind kind = GuestKind::audio) {
    Guest g;
    g.kind = kind;
    g.line = line;
    g.name = "Kim";
    return g;
}

/// Adds a guest who is connected and ready.
GuestId add_ready(GuestList& list, const char* line, GuestKind kind = GuestKind::audio) {
    const GuestId id = list.add(guest(line, kind), 0).value();
    EXPECT_TRUE(list.set_connected(id, true, 0).ok());
    EXPECT_TRUE(list.set_ready(id, 0).ok());
    return id;
}

/// A guest connects, speaks to the producer, goes on air and leaves.
TEST(Guests, ToTheAir) {
    GuestList list;
    const GuestId id = list.add(guest("Line 1"), 1).value();
    EXPECT_EQ(list.set_ready(id, 2).error().code, ErrorCode::conflict);  // Not connected.
    ASSERT_TRUE(list.set_connected(id, true, 3).ok());
    ASSERT_TRUE(list.set_connected(id, true, 4).ok());
    EXPECT_EQ(list.guests()[0].state, GuestState::waiting);
    EXPECT_EQ(list.guests()[0].since_ms, 3);
    EXPECT_EQ(list.put_on_air(id, 5, true).error().code, ErrorCode::conflict);  // No producer.
    ASSERT_TRUE(list.set_ready(id, 6).ok());
    EXPECT_FALSE(list.guests()[0].audible());
    ASSERT_TRUE(list.put_on_air(id, 7, false).ok());
    EXPECT_TRUE(list.guests()[0].audible());
    ASSERT_TRUE(list.take_off_air(id, 8).ok());
    EXPECT_EQ(list.guests()[0].state, GuestState::ready);
    EXPECT_EQ(list.take_off_air(id, 9).error().code, ErrorCode::conflict);
    ASSERT_TRUE(list.set_connected(id, false, 10).ok());
    EXPECT_EQ(list.guests()[0].state, GuestState::invited);
    list.remove(id);
    EXPECT_TRUE(list.guests().empty());
    EXPECT_EQ(list.set_connected(id, true, 11).error().code, ErrorCode::not_found);
}

/// A guest who comes back in time stays on air. Then the guest must wait again.
TEST(Guests, LostConnection) {
    GuestList list({6, true, 10'000});
    const GuestId id = add_ready(list, "Line 1");
    ASSERT_TRUE(list.put_on_air(id, 0, false).ok());
    ASSERT_TRUE(list.set_connected(id, false, 1'000).ok());
    EXPECT_FALSE(list.guests()[0].audible());
    EXPECT_TRUE(list.advance(10'999).empty());
    ASSERT_TRUE(list.set_connected(id, true, 10'999).ok());
    EXPECT_TRUE(list.guests()[0].audible());
    EXPECT_TRUE(list.advance(100'000).empty());
    ASSERT_TRUE(list.set_connected(id, false, 100'000).ok());
    EXPECT_EQ(list.advance(110'000), std::vector{id});
    ASSERT_TRUE(list.set_connected(id, true, 111'000).ok());
    EXPECT_EQ(list.guests()[0].state, GuestState::waiting);

    const GuestId other = add_ready(list, "Line 2");
    ASSERT_TRUE(list.put_on_air(other, 0, false).ok());
    ASSERT_TRUE(list.set_connected(other, false, 1).ok());
    ASSERT_TRUE(list.take_off_air(other, 2).ok());
    EXPECT_EQ(list.find_line("Line 2")->state, GuestState::invited);
}

/// A caller needs the delay, and the number of guests on air has a limit.
TEST(Guests, Rules) {
    GuestList list({1, true, 0});
    const GuestId caller = add_ready(list, "Line 1", GuestKind::caller);
    const GuestId second = add_ready(list, "Line 2");
    EXPECT_EQ(list.put_on_air(caller, 0, false).error().code, ErrorCode::conflict);
    ASSERT_TRUE(list.put_on_air(caller, 0, true).ok());
    EXPECT_EQ(list.put_on_air(second, 0, true).error().code, ErrorCode::conflict);
    ASSERT_TRUE(list.take_off_air(caller, 0).ok());
    EXPECT_TRUE(list.put_on_air(second, 0, false).ok());

    GuestList open({6, false, 0});
    EXPECT_TRUE(open.put_on_air(add_ready(open, "Line 1", GuestKind::caller), 0, false).ok());
}

/// A line belongs to one guest.
TEST(Guests, Lines) {
    GuestList list;
    Guest used = guest("Line 1");
    used.state = GuestState::on_air;  // The list does not use it.
    const GuestId id = list.add(used, 0).value();
    EXPECT_EQ(list.guests()[0].state, GuestState::invited);
    EXPECT_EQ(list.add(guest("Line 1"), 0).error().code, ErrorCode::conflict);
    EXPECT_EQ(list.add(guest(""), 0).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(list.find_line("Line 1")->id, id);
    EXPECT_EQ(list.find_line("Line 2"), nullptr);
    list.remove(id);
    EXPECT_NE(list.add(guest("Line 1"), 0).value(), id);
    EXPECT_EQ(name_of(GuestState::on_air), "on air");
}

}  // namespace
