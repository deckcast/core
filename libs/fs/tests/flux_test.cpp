// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/flux.hpp>

#include <deckcast/fs/hfe.hpp>

#include <gtest/gtest.h>

#include <random>
#include <vector>

namespace dc::fs {
namespace {

/// The ticks of one second of a Greaseweazle F7 board.
constexpr u32 kSampleFreq = 72000000;

/// Makes the sectors of a track with a pattern that depends on the track and the sector.
std::vector<std::vector<u8>> track_sectors(u32 count, u32 bytes, u32 seed) {
    std::vector<std::vector<u8>> sectors(count, std::vector<u8>(bytes));
    for (u32 s = 0; s < count; ++s) {
        for (u32 i = 0; i < bytes; ++i) {
            sectors[s][i] = static_cast<u8>((i * 7 + s * 31 + seed) ^ (i >> 3));
        }
    }
    return sectors;
}

/// Decodes intervals, two-byte intervals, spaces and index pulses as the host tools describe them.
TEST(Flux, DecodesAGreaseweazleStream) {
    // 100, then 250 + 0 × 255 + 5 - 1 = 254, then an index 10 ticks later, then a space of 1000 and 20.
    const std::vector<u8> stream{100, 250, 5, 0xFF, 1, 0x15, 0x01, 0x01, 0x01, 0xFF, 2, 0xD1, 0x0F, 0x01, 0x01, 20, 0};
    auto track = decode_gw_flux(stream, kSampleFreq);
    ASSERT_TRUE(track.ok()) << track.error().message;
    EXPECT_EQ(track.value().flux, (std::vector<u32>{100, 254, 1020}));
    EXPECT_EQ(track.value().index, (std::vector<u32>{364}));
    EXPECT_FALSE(decode_gw_flux(std::vector<u8>{100, 250}, kSampleFreq).ok());
    EXPECT_FALSE(decode_gw_flux(std::vector<u8>{0xFF, 7, 1, 1, 1, 1, 0}, kSampleFreq).ok());
    EXPECT_FALSE(decode_gw_flux(std::vector<u8>{250, 0}, kSampleFreq).ok());
}

/// Encodes short, two-byte, long and very long intervals, and decodes them again (the write stream adds the dummy
/// interval and the no-flux areas).
TEST(Flux, EncodesAWriteStream) {
    const std::vector<u32> flux{144, 288, 1000, 1529, 1530, 20000};
    const auto stream = encode_gw_flux(flux, kSampleFreq);
    EXPECT_EQ(stream.back(), 0);
    EXPECT_EQ(stream[0], 144);
    EXPECT_EQ(stream[1], 250);
    EXPECT_EQ(stream[2], 39);
    // A no-flux area (opcode 3) cannot be read back, so check the intervals before it.
    std::vector<u8> head(stream.begin(), stream.begin() + 12);
    head.push_back(0);
    auto back = decode_gw_flux(head, kSampleFreq);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().flux, (std::vector<u32>{144, 288, 1000, 1529}));
}

/// Encodes a 1.44 MB track as MFM, turns it into flux and a Greaseweazle stream, and decodes all 18 sectors again.
TEST(Flux, RoundTripsAnMfmTrack) {
    const auto sectors = track_sectors(18, 512, 3);
    MfmTrackLayout layout;
    layout.cylinder = 5;
    layout.head = 1;
    layout.cells = 200000;
    auto cells = encode_mfm_track(layout, sectors);
    ASSERT_TRUE(cells.ok()) << cells.error().message;
    EXPECT_EQ(cells.value().count / 16 * 16, cells.value().count);
    const auto flux = cells_to_flux(cells.value(), 1.0, kSampleFreq);
    auto decoded = decode_gw_flux(encode_gw_flux(flux, kSampleFreq), kSampleFreq);
    ASSERT_TRUE(decoded.ok());
    const auto back = flux_to_cells(decoded.value(), 1.0, 0);
    const auto found = decode_mfm_track(back.bits);
    ASSERT_EQ(found.size(), 18u);
    for (u32 s = 0; s < 18; ++s) {
        EXPECT_EQ(found[s].cylinder, 5u);
        EXPECT_EQ(found[s].head, 1u);
        EXPECT_EQ(found[s].sector, s + 1);
        EXPECT_TRUE(found[s].header_ok);
        EXPECT_TRUE(found[s].data_ok);
        EXPECT_EQ(found[s].data, sectors[s]);
    }
}

/// Reads a double-density track from a drive that turns 3 % slow, with jitter of ±8 % on each transition.
TEST(Flux, FollowsASlowDriveWithJitter) {
    const auto sectors = track_sectors(9, 512, 9);
    MfmTrackLayout layout;
    auto cells = encode_mfm_track(layout, sectors);
    ASSERT_TRUE(cells.ok());
    auto flux = cells_to_flux(cells.value(), 2.0 * 1.03, kSampleFreq);
    std::mt19937 random(7);
    std::uniform_real_distribution<double> jitter(-0.08, 0.08);
    for (auto& f : flux) {
        f = static_cast<u32>(f * (1.0 + jitter(random) * 144.0 / f));
    }
    FluxTrack track{kSampleFreq, flux, {}};
    const auto back = flux_to_cells(track, 2.0, 1);
    const auto found = decode_mfm_track(back.bits);
    ASSERT_EQ(found.size(), 9u);
    for (const auto& s : found) {
        EXPECT_TRUE(s.data_ok) << s.sector;
    }
}

/// Starts at the first index pulse and stops after one revolution.
TEST(Flux, ConvertsOneRevolutionFromTheIndex) {
    FluxTrack track{kSampleFreq, {144, 144, 144, 288, 144, 144}, {300, 576}};
    const auto cells = flux_to_cells(track, 2.0, 1);
    // From tick 300 to 876: the intervals that end at 432, 720 and 864.
    EXPECT_EQ(cells.count, 1u + 2u + 1u);
}

/// Refuses a sector of the wrong size and sectors that do not fit.
TEST(Flux, RefusesBadTracks) {
    MfmTrackLayout layout;
    EXPECT_FALSE(encode_mfm_track(layout, {std::vector<u8>(100)}).ok());
    layout.sector_bytes = 500;
    EXPECT_FALSE(encode_mfm_track(layout, {std::vector<u8>(500)}).ok());
    layout.sector_bytes = 512;
    EXPECT_FALSE(encode_mfm_track(layout, track_sectors(18, 512, 1)).ok());
}

}  // namespace
}  // namespace dc::fs
