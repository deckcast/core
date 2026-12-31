// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/rf_source.hpp>
#include <deckcast/media/encoder.hpp>

#include <gtest/gtest.h>

#include "analog_test_util.hpp"

namespace dc::analog {
namespace {

/// Tests the packed form with 10 bits for each sample: 4 samples in 5 bytes, the highest bit first.
TEST(RfSourceTest, ReadsPackedSamples) {
    const test::ScratchFolder folder;
    // 0, 512, 1023 and 256.
    const std::array<u8, 5> group = {0x00, 0x20, 0x0F, 0xFD, 0x00};
    std::vector<u8> bytes;
    for (int i = 0; i < 3; ++i) {
        bytes.insert(bytes.end(), group.begin(), group.end());
    }
    test::write_bytes(folder / "a.lds", bytes);
    const auto source = open_rf_source(folder / "a.lds");
    ASSERT_TRUE(source.ok()) << source.error().message;
    EXPECT_EQ(source.value()->samples(), 12U);
    EXPECT_EQ(source.value()->sample_rate(), kUsualRfRate);
    std::array<f32, 5> out{};
    ASSERT_EQ(source.value()->read(out).value(), 5U);
    EXPECT_NEAR(out[0], -1.0F, 0.003F);
    EXPECT_NEAR(out[1], 0.0F, 0.003F);
    EXPECT_NEAR(out[2], 1.0F, 0.003F);
    EXPECT_NEAR(out[3], -0.5F, 0.003F);
    EXPECT_EQ(out[4], out[0]);
    // A place in the middle of a group.
    ASSERT_TRUE(source.value()->seek(10).ok());
    ASSERT_EQ(source.value()->read(out).value(), 2U);
    EXPECT_NEAR(out[0], 1.0F, 0.003F);
    EXPECT_NEAR(out[1], -0.5F, 0.003F);
    EXPECT_EQ(source.value()->read(out).value(), 0U);
}

/// Tests the plain samples.
TEST(RfSourceTest, ReadsPlainSamples) {
    const test::ScratchFolder folder;
    test::write_samples(folder / "a.s16", {0x0000, 0x4000, 0xC000});
    test::write_samples(folder / "a.u16", {0x8000, 0xC000, 0x4000});
    test::write_bytes(folder / "a.s8", std::array<u8, 3>{0x00, 0x40, 0xC0});
    test::write_bytes(folder / "a.u8", std::array<u8, 3>{0x80, 0xC0, 0x40});
    for (const char* name : {"a.s16", "a.u16", "a.s8", "a.u8"}) {
        const auto source = open_rf_source(folder / name, 28.6e6);
        ASSERT_TRUE(source.ok()) << name;
        EXPECT_EQ(source.value()->sample_rate(), 28.6e6);
        std::array<f32, 4> out{};
        ASSERT_EQ(source.value()->read(out).value(), 3U) << name;
        EXPECT_NEAR(out[0], 0.0F, 0.001F) << name;
        EXPECT_NEAR(out[1], 0.5F, 0.001F) << name;
        EXPECT_NEAR(out[2], -0.5F, 0.001F) << name;
    }
}

/// Tests the errors and the names of raw captures.
TEST(RfSourceTest, RefusesOtherFiles) {
    const test::ScratchFolder folder;
    test::write_bytes(folder / "a.txt", std::array<u8, 3>{1, 2, 3});
    EXPECT_EQ(open_rf_source(folder / "a.txt").error().code, ErrorCode::unsupported);
    EXPECT_FALSE(open_rf_source(folder / "no.lds").ok());
    EXPECT_FALSE(open_rf_source(folder / "no.ldf").ok());
    test::write_samples(folder / "a.s16", {0});
    EXPECT_EQ(open_rf_source(folder / "a.s16", 1.0e6).error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(is_rf_file("disc.LDF"));
    EXPECT_TRUE(is_rf_file("disc.lds"));
    EXPECT_FALSE(is_rf_file("song.flac"));
}

}  // namespace
}  // namespace dc::analog
