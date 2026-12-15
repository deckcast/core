// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/minidisc/utoc.hpp>

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

namespace dc::minidisc {
namespace {

/// Makes a fragment of whole clusters.
Fragment clusters(s32 first, s32 last, u8 mode) {
    Fragment fragment;
    fragment.start = DiscAddress{first, 0, 0};
    fragment.end = DiscAddress{last, sectors_per_cluster - 1, units_per_sector - 1};
    fragment.mode = mode;
    return fragment;
}

/// The 3-byte address keeps 14 bits of cluster, 6 bits of sector and 4 bits of sound unit.
TEST(Utoc, AddressPacking) {
    const DiscAddress address{0x2ABC, 0x2D, 0x9};
    const auto bytes = pack_address(address);
    EXPECT_EQ(bytes[0], 0xAA);
    EXPECT_EQ(bytes[1], 0xF2);
    EXPECT_EQ(bytes[2], 0xD9);
    EXPECT_EQ(unpack_address(bytes), address);
    EXPECT_EQ(address_from_linear(DiscAddress{100, 5, 3}.linear()), (DiscAddress{100, 5, 3}));
    EXPECT_EQ(clusters(0, 0, 0).units(), units_per_cluster);
}

/// Sectors 0, 1 and 2 that make_utoc writes read back the same.
TEST(Utoc, RoundTrip) {
    Utoc utoc;
    utoc.signature = 0x0127;
    constexpr u8 sp = mode_bit::sp | mode_bit::stereo | mode_bit::write_enable | 0x60;
    UtocTrack one;
    one.fragments = {clusters(50, 99, sp)};
    one.title = "First track with a long title";
    one.date = RecordDate{26, 12, 15, 7, 30, 0, 0x014A};
    UtocTrack two;
    two.fragments = {clusters(100, 120, sp), clusters(200, 210, sp)};
    two.title = "Two";
    utoc.tracks = {one, two};
    utoc.free_list = {clusters(121, 199, 0), clusters(211, 2000, 0)};
    utoc.disc_title = "0;Disc//1-2;Group//";
    utoc.disc_date = RecordDate{26, 1, 2, 3, 4, 5, 0x0127};

    auto s0 = make_utoc0(utoc);
    auto s1 = make_utoc1(utoc);
    auto s2 = make_utoc2(utoc);
    ASSERT_TRUE(s0.ok() && s1.ok() && s2.ok());
    ASSERT_EQ(s0.value().size(), utoc_sector_size);
    EXPECT_EQ(s0.value()[0x0F], 2);
    auto read = parse_utoc(s0.value(), s1.value(), s2.value());
    ASSERT_TRUE(read.ok());
    const Utoc& back = read.value();
    EXPECT_TRUE(back.warnings.empty());
    EXPECT_EQ(back.signature, 0x0127);
    ASSERT_EQ(back.tracks.size(), 2U);
    EXPECT_EQ(back.tracks[0].title, one.title);
    EXPECT_EQ(back.tracks[1].title, "Two");
    ASSERT_EQ(back.tracks[1].fragments.size(), 2U);
    EXPECT_EQ(back.tracks[1].fragments[1].start, (DiscAddress{200, 0, 0}));
    EXPECT_EQ(back.tracks[1].units(), 32 * static_cast<s64>(units_per_cluster));
    EXPECT_EQ(back.tracks[0].mode(), sp);
    ASSERT_TRUE(back.tracks[0].date.has_value());
    EXPECT_EQ(back.tracks[0].date->minute, 30);
    EXPECT_EQ(back.tracks[0].date->signature, 0x014A);
    EXPECT_FALSE(back.tracks[1].date.has_value());
    EXPECT_EQ(back.free_list.size(), 2U);
    EXPECT_EQ(back.disc_title, utoc.disc_title);
    ASSERT_TRUE(back.disc_date.has_value());
    EXPECT_EQ(back.disc_date->second, 5);
}

/// The bytes that the format does not describe come from the base sector.
TEST(Utoc, KeepsUnknownBytes) {
    std::vector<u8> base(utoc_sector_size, 0);
    base[0] = 0xE0;
    base[0x10] = 0x55;
    base[0x200] = 0x77;  // An old table entry. It is cleared.
    Utoc utoc;
    auto s0 = make_utoc0(utoc, base);
    ASSERT_TRUE(s0.ok());
    EXPECT_EQ(s0.value()[0], 0xE0);
    EXPECT_EQ(s0.value()[0x10], 0x55);
    EXPECT_EQ(s0.value()[0x200], 0);
}

/// A loop in a chain gives a warning and does not hang.
TEST(Utoc, LoopGivesWarning) {
    std::vector<u8> sector(utoc_sector_size, 0);
    sector[0x0F] = 1;            // One track.
    sector[0x21] = 1;            // Track 1 at slot 1.
    sector[0x120 + 8 + 7] = 2;   // Slot 1 links to slot 2.
    sector[0x120 + 16 + 7] = 1;  // Slot 2 links to slot 1.
    Utoc utoc;
    ASSERT_TRUE(parse_utoc0(sector, utoc).ok());
    EXPECT_EQ(utoc.tracks[0].fragments.size(), 2U);
    EXPECT_EQ(utoc.warnings.size(), 1U);
}

/// Wrong sizes, missing tracks and too many fragments fail.
TEST(Utoc, Failures) {
    Utoc utoc;
    std::vector<u8> small(100, 0);
    EXPECT_FALSE(parse_utoc0(small, utoc).ok());
    std::vector<u8> sector(utoc_sector_size, 0);
    sector[0x0F] = 1;  // A track without a slot.
    EXPECT_FALSE(parse_utoc0(sector, utoc).ok());
    Utoc big;
    for (s32 i = 0; i < 128; ++i) {
        UtocTrack track;
        track.fragments = {clusters(i * 4, i * 4, 0x06), clusters(i * 4 + 2, i * 4 + 2, 0x06)};
        big.tracks.push_back(track);
    }
    EXPECT_FALSE(make_utoc0(big).ok());
    Utoc wide;
    wide.disc_title = "Caf\xC3\xA9";
    EXPECT_FALSE(make_utoc1(wide).ok());
}

}  // namespace
}  // namespace dc::minidisc
