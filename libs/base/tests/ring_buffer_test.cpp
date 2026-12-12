// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/ring_buffer.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <thread>

using dc::f32;
using dc::u32;

namespace {

/// Checks that the capacity is rounded up to a power of two.
TEST(RingBuffer, RoundsCapacityUp) {
    const dc::RingBuffer<f32> rb(100);
    EXPECT_EQ(rb.capacity(), 128U);
    EXPECT_EQ(rb.size(), 0U);
    EXPECT_EQ(rb.free_space(), 128U);
}

/// Checks that items come out in the order they went in.
TEST(RingBuffer, KeepsOrder) {
    dc::RingBuffer<int> rb(4);
    EXPECT_TRUE(rb.push(1));
    EXPECT_TRUE(rb.push(2));
    int value = 0;
    EXPECT_TRUE(rb.pop(value));
    EXPECT_EQ(value, 1);
    EXPECT_TRUE(rb.pop(value));
    EXPECT_EQ(value, 2);
    EXPECT_FALSE(rb.pop(value));
}

/// Checks that a full buffer refuses more items, and that the index wraps.
TEST(RingBuffer, StopsWhenFullAndWraps) {
    dc::RingBuffer<int> rb(4);
    const std::array<int, 6> in{1, 2, 3, 4, 5, 6};
    EXPECT_EQ(rb.write(in), 4U);
    std::array<int, 2> out{};
    EXPECT_EQ(rb.read(out), 2U);
    EXPECT_EQ(out[0], 1);
    EXPECT_EQ(rb.write(std::span<const int>(in).subspan(4)), 2U);
    std::array<int, 4> rest{};
    EXPECT_EQ(rb.read(rest), 4U);
    EXPECT_EQ(rest, (std::array<int, 4>{3, 4, 5, 6}));
}

/// Checks that one producer thread and one consumer thread move every item in order.
TEST(RingBuffer, TwoThreads) {
    constexpr u32 count = 200000;
    dc::RingBuffer<u32> rb(256);
    std::thread producer([&rb] {
        for (u32 i = 0; i < count;) {
            if (rb.push(i)) {
                ++i;
            }
        }
    });
    u32 expected = 0;
    bool in_order = true;
    while (expected < count) {
        u32 value = 0;
        if (rb.pop(value)) {
            in_order = in_order && value == expected;
            ++expected;
        }
    }
    producer.join();
    EXPECT_TRUE(in_order);
    EXPECT_EQ(rb.size(), 0U);
}

}  // namespace
