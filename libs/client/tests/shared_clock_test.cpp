// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/client/shared_clock.hpp>

#include <gtest/gtest.h>

#include <cstdlib>

namespace dc::client {
namespace {

constexpr s64 ms = 1'000'000;
constexpr s64 second = 1000 * ms;

/// Makes a comparison: the server is offset ahead, and the two ways through the network take there and back.
ClockSample sample(s64 local, s64 offset, s64 there, s64 back) {
    const s64 arrived = local + there + offset;
    return {local, arrived, arrived + ms, local + there + ms + back};
}

/// A request and its reply go through the text form.
TEST(SharedClock, Messages) {
    const std::string request = clock_request(-5);
    EXPECT_TRUE(is_clock_message(request));
    const auto reply = clock_reply(request, 100, 200);
    ASSERT_TRUE(reply.has_value());
    const auto read = read_clock_reply(*reply, 7);
    ASSERT_TRUE(read.has_value());
    EXPECT_EQ(read->sent, -5);
    EXPECT_EQ(read->received, 100);
    EXPECT_EQ(read->answered, 200);
    EXPECT_EQ(read->reply_local, 7);
    for (const char* wrong : {"", "clock ", "clock x", "clock 1 2", "clock 1 ", "{\"type\":\"clock\"}"}) {
        EXPECT_FALSE(clock_reply(wrong, 1, 2).has_value()) << wrong;
        EXPECT_FALSE(read_clock_reply(wrong, 1).has_value()) << wrong;
    }
}

/// The first comparison sets the clock. The error is not larger than the reported accuracy.
TEST(SharedClock, FirstComparison) {
    SharedClock clock;
    EXPECT_FALSE(clock.ready());
    EXPECT_EQ(clock.server_time(5), 5);
    clock.add(sample(0, 50 * second, 3 * ms, ms));
    EXPECT_TRUE(clock.ready());
    EXPECT_EQ(clock.accuracy(), 2 * ms);
    EXPECT_LE(std::abs(clock.server_time(second) - 51 * second), clock.accuracy());
}

/// The comparison with the shortest way wins, and one slow message does not move the clock.
TEST(SharedClock, BestComparison) {
    SharedClock clock;
    clock.add(sample(0, second, ms, ms));
    clock.add(sample(second, second, 80 * ms, ms));
    EXPECT_EQ(clock.server_time(10 * second), 11 * second);
}

/// A correction moves the clock slowly, and the time never goes back.
TEST(SharedClock, MovesSlowly) {
    SharedClock clock;
    clock.add(sample(0, second, ms, ms));
    const s64 start = 3 * ms;  // The reply arrived.
    clock.restart();
    clock.add({start, start + second - 10 * ms, start + second - 10 * ms, start});
    EXPECT_EQ(clock.server_time(start), start + second);
    EXPECT_EQ(clock.server_time(start + second), start + 2 * second - ms);
    s64 last = 0;
    for (s64 t = start; t < start + 20 * second; t += second / 10) {
        const s64 now = clock.server_time(t);
        EXPECT_GT(now, last);
        last = now;
    }
    EXPECT_EQ(clock.server_time(start + 20 * second), start + 21 * second - 10 * ms);
}

/// A server that started again has a new clock, and the screen takes it at once.
TEST(SharedClock, NewServer) {
    SharedClock clock;
    clock.add(sample(0, 100 * second, ms, ms));
    clock.add(sample(second, 5 * second, ms, ms));
    EXPECT_EQ(clock.server_time(2 * second), 7 * second);
}

}  // namespace
}  // namespace dc::client
