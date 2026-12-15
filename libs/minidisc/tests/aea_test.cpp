// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/aea.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

/// A written AEA file reads back with the same header and units.
TEST(Aea, RoundTrip) {
    std::vector<u8> units(aea_unit_size * 4);
    for (usize i = 0; i < units.size(); ++i) {
        units[i] = static_cast<u8>(i * 7);
    }
    auto file = write_aea("My track", 2, units);
    ASSERT_TRUE(file.ok());
    const std::vector<u8>& bytes = file.value();
    ASSERT_EQ(bytes.size(), aea_header_size + units.size());
    EXPECT_EQ(bytes[0], 0x00);
    EXPECT_EQ(bytes[1], 0x08);
    EXPECT_EQ(bytes[260], 4);
    EXPECT_EQ(bytes[264], 2);
    auto read = read_aea(bytes);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().header.title, "My track");
    EXPECT_EQ(read.value().header.units, 4U);
    EXPECT_EQ(read.value().header.channels, 2);
    EXPECT_TRUE(read.value().warnings.empty());
    EXPECT_TRUE(std::equal(units.begin(), units.end(), read.value().units.begin(), read.value().units.end()));
}

/// A wrong magic, a wrong channel count and a short file fail. A short tail gives a warning.
TEST(Aea, BadFiles) {
    std::vector<u8> data(aea_header_size + aea_unit_size, 0);
    EXPECT_FALSE(read_aea(data).ok());
    data[1] = 0x08;
    data[264] = 3;
    EXPECT_FALSE(read_aea(data).ok());
    data[264] = 1;
    data.push_back(0);
    auto read = read_aea(data);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().header.units, 1U);
    EXPECT_EQ(read.value().warnings.size(), 2U);
    EXPECT_FALSE(read_aea(std::vector<u8>(100, 0)).ok());
    EXPECT_FALSE(write_aea("x", 2, std::vector<u8>(aea_unit_size, 0)).ok());
    EXPECT_FALSE(write_aea("x", 1, std::vector<u8>(10, 0)).ok());
}

/// A long title is cut to 255 bytes.
TEST(Aea, LongTitle) {
    AeaHeader header;
    header.title = std::string(400, 'a');
    auto bytes = make_aea_header(header);
    ASSERT_TRUE(bytes.ok());
    auto back = parse_aea_header(bytes.value());
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value().title.size(), 255U);
}

}  // namespace
}  // namespace dc::minidisc
