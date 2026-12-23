// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the size and time texts.

#include <deckcast/base/text_format.hpp>

#include <gtest/gtest.h>

#include <limits>

namespace dc {
namespace {

/// Checks the decimal units and their limits.
TEST(TextFormat, DecimalSizes) {
    EXPECT_EQ(format_size(0), "0 bytes");
    EXPECT_EQ(format_size(1), "1 byte");
    EXPECT_EQ(format_size(999), "999 bytes");
    EXPECT_EQ(format_size(1000), "1.0 KB");
    EXPECT_EQ(format_size(4'200'000), "4.2 MB");
    EXPECT_EQ(format_size(999'949), "999.9 KB");
    EXPECT_EQ(format_size(999'999), "1.0 MB");
    EXPECT_EQ(format_size(4'700'000'000), "4.7 GB");
    EXPECT_EQ(format_size(std::numeric_limits<u64>::max()), "18446744.1 TB");
}

/// Checks the binary units and their limits.
TEST(TextFormat, BinarySizes) {
    EXPECT_EQ(format_size(1023, SizeUnits::binary), "1023 bytes");
    EXPECT_EQ(format_size(1024, SizeUnits::binary), "1.0 KiB");
    EXPECT_EQ(format_size(1'572'864, SizeUnits::binary), "1.5 MiB");
    EXPECT_EQ(format_size(1'048'575, SizeUnits::binary), "1.0 MiB");
}

/// Checks lengths with and without hours, and negative lengths.
TEST(TextFormat, Durations) {
    EXPECT_EQ(format_duration(0), "0:00");
    EXPECT_EQ(format_duration(187'999), "3:07");
    EXPECT_EQ(format_duration(3'753'000), "1:02:33");
    EXPECT_EQ(format_duration(-61'000), "-1:01");
    EXPECT_EQ(format_duration(-500), "0:00");
    EXPECT_EQ(format_duration(std::numeric_limits<s64>::min()), "-2562047788015:12:55");
}

}  // namespace
}  // namespace dc
