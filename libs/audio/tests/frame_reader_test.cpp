// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/audio/frame_reader.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <vector>

#include "audio_test_util.hpp"

using dc::f32;

namespace {

using dc::audio::PcmReader;
using dc::audio::test::make_counter;

/// Checks that a PcmReader gives its audio in order and then 0 frames.
TEST(PcmReader, ReadsInOrder) {
    PcmReader reader(make_counter(44100, 2, 10));
    EXPECT_EQ(reader.sample_rate(), 44100U);
    EXPECT_EQ(reader.channels(), 2U);
    EXPECT_EQ(reader.length(), 10);

    std::vector<f32> buffer(8 * 2);
    auto first = reader.read(buffer);
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(first.value(), 8U);
    EXPECT_FLOAT_EQ(buffer[14], 7.0F);
    EXPECT_FLOAT_EQ(buffer[15], 7.25F);

    auto second = reader.read(buffer);
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.value(), 2U);
    EXPECT_FLOAT_EQ(buffer[0], 8.0F);

    auto end = reader.read(buffer);
    ASSERT_TRUE(end.ok());
    EXPECT_EQ(end.value(), 0U);
}

/// Checks that seek() moves the next read, clamps to the end and refuses negative frames.
TEST(PcmReader, Seeks) {
    PcmReader reader(make_counter(48000, 1, 100));
    std::vector<f32> buffer(4);
    ASSERT_TRUE(reader.seek(50).ok());
    ASSERT_EQ(reader.read(buffer).value(), 4U);
    EXPECT_FLOAT_EQ(buffer[0], 50.0F);

    ASSERT_TRUE(reader.seek(1000).ok());
    EXPECT_EQ(reader.read(buffer).value(), 0U);

    EXPECT_FALSE(reader.seek(-1).ok());
}

}  // namespace
