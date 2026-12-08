// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/verify.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "emulated_disc.hpp"

namespace {

using dc::ErrorCode;
using dc::Result;
using dc::cd::BurnSource;
using dc::cd::BurnTrack;
using dc::cd::DiscLayout;
using dc::cd::verify_disc;
using dc::cd::VerifyOptions;
using dc::cd::test::EmulatedDisc;
using dc::cd::test::EmulatedReader;

/// Makes a layout of two tracks: 1000 sectors, then a 150-sector pregap and 800 sectors.
DiscLayout two_tracks() {
    DiscLayout layout;
    BurnTrack one;
    one.sectors = 1000;
    BurnTrack two;
    two.pregap = 150;
    two.sectors = 800;
    layout.tracks = {one, two};
    return layout;
}

/// Makes the emulated disc of two_tracks(): index 1 at LBA 0 and 1150, lead-out at 1950.
EmulatedDisc two_track_disc() {
    return EmulatedDisc({0, 1150}, 1950);
}

/// Makes a source whose byte b is the disc byte b + 4 * shift, so that the disc audio is shift
/// samples later than the source. Bytes before start_silence * 4 are zero.
BurnSource shifted_source(const EmulatedDisc& disc, int shift, std::int64_t start_silence = 0) {
    auto position = std::make_shared<std::int64_t>(0);
    return [&disc, shift, start_silence, position](std::span<std::uint8_t> out) -> Result<void> {
        for (auto& byte : out) {
            const std::int64_t b = (*position)++;
            byte = b < start_silence * 4 ? std::uint8_t{0} : disc.byte_at(b + std::int64_t{4} * shift);
        }
        return {};
    };
}

/// A reader of an emulated disc whose first samples are silence.
class SilentStartReader final : public dc::cd::SectorReader {
public:
    /// Makes a reader whose first silent_samples samples are zero.
    SilentStartReader(EmulatedDisc& disc, std::int64_t silent_samples)
        : reader_(disc, false), silent_(silent_samples) {}

    /// Reads the sectors and sets the silent samples to zero.
    Result<void> read(std::int32_t lba, std::uint32_t count, std::span<std::uint8_t> audio,
                      std::span<std::uint8_t> c2) override {
        if (auto r = reader_.read(lba, count, audio, c2); !r) {
            return r;
        }
        const std::int64_t first = std::int64_t{lba} * std::int64_t{dc::cd::sector_bytes};
        for (std::size_t i = 0; i < audio.size(); ++i) {
            if (first + static_cast<std::int64_t>(i) < silent_ * 4) {
                audio[i] = 0;
            }
        }
        return {};
    }

    /// Tells that the reader gives no C2 pointers.
    bool has_c2() const noexcept override { return false; }

private:
    EmulatedReader reader_;
    std::int64_t silent_;
};

/// A disc with the correct offsets is the same as the source.
TEST(VerifyDisc, MatchesTheSource) {
    auto disc = two_track_disc();
    EmulatedReader reader(disc, false);
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 0));
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_TRUE(report.value().ok());
    EXPECT_TRUE(report.value().shift_found);
    EXPECT_EQ(report.value().shift, 0);
    ASSERT_EQ(report.value().tracks.size(), 2U);
    EXPECT_EQ(report.value().tracks[0].first_lba, 0);
    EXPECT_EQ(report.value().tracks[0].sectors, 1150);
    EXPECT_EQ(report.value().tracks[1].first_lba, 1150);
    EXPECT_EQ(report.value().tracks[1].sectors, 800);
    for (const auto& track : report.value().tracks) {
        EXPECT_EQ(track.source_crc32, track.disc_crc32);
        EXPECT_TRUE(track.different_sectors.empty());
    }
    EXPECT_EQ(report.value().read_retries, 0);
}

/// The verification finds a shift between the disc and the source, also across sectors.
TEST(VerifyDisc, FindsTheShift) {
    for (const int shift : {30, -30, 700, -1300}) {
        auto disc = two_track_disc();
        EmulatedReader reader(disc, false);
        auto report = verify_disc(reader, two_tracks(), shifted_source(disc, shift));
        ASSERT_TRUE(report) << report.error().message;
        EXPECT_TRUE(report.value().shift_found) << shift;
        EXPECT_EQ(report.value().shift, shift);
        EXPECT_TRUE(report.value().ok()) << shift;
    }
}

/// The read offset correction is applied before the comparison.
TEST(VerifyDisc, UsesTheReadOffset) {
    auto disc = two_track_disc();
    EmulatedReader reader(disc, false);
    VerifyOptions options;
    options.read_offset = 48;
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 48), options);
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_EQ(report.value().shift, 0);
    EXPECT_TRUE(report.value().ok());
}

/// Silence at the start of the source does not stop the shift search.
TEST(VerifyDisc, SkipsSilenceAtTheStart) {
    auto disc = two_track_disc();
    SilentStartReader reader(disc, 3012);
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 12, 3000));
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_TRUE(report.value().shift_found);
    EXPECT_EQ(report.value().shift, 12);
    EXPECT_TRUE(report.value().ok());
}

/// A sector that reads wrong once is read again and is then good.
TEST(VerifyDisc, ReadsABadSectorAgain) {
    auto disc = two_track_disc();
    disc.faults[1200].bad_reads = 1;
    EmulatedReader reader(disc, false);
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 0));
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_TRUE(report.value().ok());
    EXPECT_EQ(report.value().read_retries, 1);
    EXPECT_EQ(reader.cache_defeats, 1);
}

/// A sector that always reads wrong is reported with its track, its LBA and its samples.
TEST(VerifyDisc, ReportsADifferentSector) {
    auto disc = two_track_disc();
    disc.faults[1300].bad_reads = 10;
    disc.faults[1300].same_bad = true;
    EmulatedReader reader(disc, false);
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 0));
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_FALSE(report.value().ok());
    EXPECT_TRUE(report.value().tracks[0].ok());
    ASSERT_FALSE(report.value().tracks[1].ok());
    EXPECT_EQ(report.value().tracks[1].different_sectors, std::vector<std::int32_t>{1300});
    EXPECT_EQ(report.value().tracks[1].different_samples, 25);  // Bytes 100 to 199 of the sector.
    EXPECT_NE(report.value().tracks[1].source_crc32, report.value().tracks[1].disc_crc32);
    EXPECT_EQ(report.value().read_retries, 2);
}

/// A source that is not on the disc gives no shift and a failed verification.
TEST(VerifyDisc, ReportsNoShiftForOtherAudio) {
    auto disc = two_track_disc();
    EmulatedReader reader(disc, false);
    VerifyOptions options;
    options.max_shift = 100;
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 50000), options);
    ASSERT_TRUE(report) << report.error().message;
    EXPECT_FALSE(report.value().shift_found);
    EXPECT_FALSE(report.value().ok());
}

/// The progress callback can cancel the verification.
TEST(VerifyDisc, CanBeCancelled) {
    auto disc = two_track_disc();
    EmulatedReader reader(disc, false);
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 0), {}, [](double) { return false; });
    ASSERT_FALSE(report);
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
}

/// Bad options and a bad layout are refused.
TEST(VerifyDisc, RefusesBadArguments) {
    auto disc = two_track_disc();
    EmulatedReader reader(disc, false);
    VerifyOptions options;
    options.batch_sectors = 0;
    auto report = verify_disc(reader, two_tracks(), shifted_source(disc, 0), options);
    ASSERT_FALSE(report);
    EXPECT_EQ(report.error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(verify_disc(reader, DiscLayout{}, shifted_source(disc, 0)));
}

}  // namespace
