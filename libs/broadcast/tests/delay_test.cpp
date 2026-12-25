// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/delay.hpp>

#include <gtest/gtest.h>

namespace {

using namespace dc::broadcast;
using dc::ErrorCode;
using dc::s64;

/// The delay builds slowly, stays at its target and goes away slowly.
TEST(Delay, BuildAndLeave) {
    DelayControl d({8'000, 4'000, 80'000, 40'000, {}});
    ASSERT_TRUE(check(d.settings()).ok());
    EXPECT_EQ(d.state(0), DelayState::off);
    EXPECT_EQ(d.depth_ms(1'000'000), 0);
    d.start(1'000);
    EXPECT_EQ(d.depth_ms(1'000), 0);
    EXPECT_EQ(d.state(1'000), DelayState::building);
    EXPECT_EQ(d.depth_ms(11'000), 1'000);
    EXPECT_FALSE(d.safe(40'000));
    EXPECT_TRUE(d.safe(41'000));
    d.start(41'000);  // A second press changes nothing.
    EXPECT_EQ(d.depth_ms(80'999), 7'999);
    EXPECT_EQ(d.state(81'000), DelayState::full);
    EXPECT_EQ(d.depth_ms(9'000'000), 8'000);
    d.leave(9'000'000);
    d.leave(9'010'000);
    EXPECT_EQ(d.depth_ms(9'010'000), 6'000);
    EXPECT_EQ(d.state(9'010'000), DelayState::leaving);
    d.start(9'010'000);
    EXPECT_EQ(d.depth_ms(9'020'000), 7'000);
    d.leave(9'020'000);
    EXPECT_EQ(d.state(9'060'000), DelayState::off);
}

/// A dump removes the newest time, and the delay builds again.
TEST(Delay, Dump) {
    DelayControl d({8'000, 5'000, 80'000, 80'000, {}});
    EXPECT_EQ(d.dump(0).error().code, ErrorCode::conflict);
    d.start(0);
    EXPECT_EQ(d.dump(100'000).value(), 5'000);
    EXPECT_EQ(d.depth_ms(100'000), 3'000);
    EXPECT_FALSE(d.safe(100'000));
    EXPECT_EQ(d.dump(100'000).value(), 3'000);  // Only a part is left.
    EXPECT_EQ(d.depth_ms(110'000), 1'000);
    EXPECT_EQ(d.state(200'000), DelayState::full);
    d.leave(200'000);
    EXPECT_EQ(d.dump(210'000).value(), 5'000);
    EXPECT_EQ(d.state(210'000), DelayState::leaving);
    EXPECT_EQ(d.state(230'000), DelayState::off);
}

/// Without times to build and to leave, the change is at once. A clock that goes back does not change the length.
TEST(Delay, AtOnce) {
    DelayControl d({8'000, 8'000, 0, 0, {}});
    d.start(5'000);
    EXPECT_EQ(d.state(5'000), DelayState::full);
    EXPECT_EQ(d.depth_ms(0), 8'000);
    d.leave(6'000);
    EXPECT_EQ(d.state(6'000), DelayState::off);
}

/// The delay of a TV channel is always a full number of frames.
TEST(Delay, Frames) {
    const TickRate ntsc{30'000, 1'001};
    DelayControl d({8'000, 4'000, 80'000, 80'000, ntsc});
    d.start(0);
    s64 last = 0;
    for (s64 at = 0; at <= 90'000; at += 7) {
        const s64 depth = d.depth_ms(at);
        ASSERT_EQ(ntsc.to_ms(ntsc.ticks(depth)), depth);
        ASSERT_GE(depth, last);
        last = depth;
    }
    EXPECT_EQ(d.state(90'000), DelayState::full);
    const s64 removed = d.dump(90'000).value();
    EXPECT_EQ(ntsc.to_ms(ntsc.ticks(removed)), removed);
}

/// Bad settings give an error, and the states have names.
TEST(Delay, CheckAndNames) {
    const auto good = [](s64 target, s64 dump, s64 build, s64 leave, TickRate rate) {
        return check({target, dump, build, leave, rate}).ok();
    };
    EXPECT_TRUE(good(8'000, 8'000, 0, 0, {}));
    EXPECT_FALSE(good(0, 1, 0, 0, {}));
    EXPECT_FALSE(good(600'001, 1, 0, 0, {}));
    EXPECT_FALSE(good(8'000, 0, 0, 0, {}));
    EXPECT_FALSE(good(8'000, 8'001, 0, 0, {}));
    EXPECT_FALSE(good(8'000, 8'000, -1, 0, {}));
    EXPECT_FALSE(good(8'000, 8'000, 0, -1, {}));
    EXPECT_FALSE(good(8'000, 8'000, 0, 0, {0, 1}));
    EXPECT_EQ(name_of(DelayState::building), "building");
}

}  // namespace
