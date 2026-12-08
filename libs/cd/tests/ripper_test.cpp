// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "emulated_disc.hpp"

#include <deckcast/cd/accuraterip.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/cd/ripper.hpp>

#include <gtest/gtest.h>

namespace dc::cd {
namespace {

using test::EmulatedDisc;
using test::EmulatedReader;
using test::SectorFault;

/// A three-track disc of 100, 150 and 120 sectors.
EmulatedDisc small_disc() {
    return EmulatedDisc({0, 100, 250}, 370);
}

/// Rips a track and gives the result and the audio.
std::pair<Result<TrackRip>, std::vector<std::uint8_t>> rip(SectorReader& reader, const Toc& toc, std::size_t index,
                                                           const RipOptions& options) {
    std::vector<std::uint8_t> audio;
    auto result = rip_track(reader, toc, index, options, [&](std::span<const std::uint8_t> part) -> Result<void> {
        audio.insert(audio.end(), part.begin(), part.end());
        return {};
    });
    return {std::move(result), std::move(audio)};
}

/// Settings with small batches, so that the tests cross batch boundaries.
RipOptions options_with_offset(int offset) {
    RipOptions options;
    options.read_offset = offset;
    options.batch_sectors = 7;
    return options;
}

/// A clean disc gives the exact audio, the CRC and the AccurateRip checksums, with no extra reads.
TEST(Ripper, RipsACleanTrack) {
    EmulatedDisc disc = small_disc();
    EmulatedReader reader(disc, false);
    auto [result, audio] = rip(reader, disc.toc, 1, options_with_offset(0));
    ASSERT_TRUE(result.ok()) << result.error().message;
    const auto expected = disc.bytes(100LL * 2352, 150LL * 2352);
    EXPECT_EQ(audio, expected);
    const TrackRip& r = result.value();
    EXPECT_EQ(r.number, 2);
    EXPECT_EQ(r.samples, 150U * 588U);
    EXPECT_TRUE(r.suspicious.empty());
    EXPECT_EQ(r.extra_reads, 0);
    Crc32 crc;
    crc.update(expected);
    EXPECT_EQ(r.crc32, crc.value());
    AccurateRipChecksum sum(150U * 588U, false, false);
    sum.update(expected);
    EXPECT_EQ(r.accuraterip_v1, sum.v1());
    EXPECT_EQ(r.accuraterip_v2, sum.v2());
    EXPECT_GT(r.peak, 0.9);
    EXPECT_EQ(disc.reads[100], 2);        // Two matching reads of each sector.
    EXPECT_EQ(reader.cache_defeats, 22);  // One before the second read of each of the 22 batches.
}

/// A positive offset starts the rip later; a negative offset earlier.
TEST(Ripper, CorrectsTheReadOffset) {
    for (const int offset : {30, -30, 667, -1200}) {
        EmulatedDisc disc = small_disc();
        EmulatedReader reader(disc, false);
        auto [result, audio] = rip(reader, disc.toc, 1, options_with_offset(offset));
        ASSERT_TRUE(result.ok());
        EXPECT_EQ(audio, disc.bytes(100LL * 2352 + offset * 4, 150LL * 2352)) << offset;
    }
}

/// At the edges of the disc, the offset gives silence and the drive is not asked for sectors outside it.
TEST(Ripper, GivesSilenceOutsideTheDisc) {
    EmulatedDisc disc = small_disc();
    EmulatedReader reader(disc, false);
    auto [first, first_audio] = rip(reader, disc.toc, 0, options_with_offset(-100));
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(std::vector<std::uint8_t>(first_audio.begin(), first_audio.begin() + 400),
              std::vector<std::uint8_t>(400, 0));
    EXPECT_EQ(first_audio, disc.bytes(-400, 100LL * 2352));
    auto [last, last_audio] = rip(reader, disc.toc, 2, options_with_offset(100));
    ASSERT_TRUE(last.ok());
    EXPECT_EQ(last_audio, disc.bytes(250LL * 2352 + 400, 120LL * 2352));
    EXPECT_EQ(std::vector<std::uint8_t>(last_audio.end() - 400, last_audio.end()), std::vector<std::uint8_t>(400, 0));
    EXPECT_EQ(disc.reads.count(-1), 0U);
    EXPECT_EQ(disc.reads.count(370), 0U);
}

/// Bad reads that differ each time are read again until two reads agree.
TEST(Ripper, RereadsUntilTwoReadsAgree) {
    EmulatedDisc disc = small_disc();
    disc.faults[120] = SectorFault{3, false, false, 0};
    EmulatedReader reader(disc, false);
    auto [result, audio] = rip(reader, disc.toc, 1, options_with_offset(0));
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(audio, disc.bytes(100LL * 2352, 150LL * 2352));
    EXPECT_TRUE(result.value().suspicious.empty());
    EXPECT_GT(result.value().extra_reads, 0);
    EXPECT_EQ(disc.reads[120], 5);  // Three different bad reads, then two good reads.
}

/// Reads with C2 errors do not count, even when they agree.
TEST(Ripper, IgnoresReadsWithC2Errors) {
    EmulatedDisc disc = small_disc();
    disc.faults[130] = SectorFault{4, true, true, 0};
    EmulatedReader reader(disc, true);
    auto [result, audio] = rip(reader, disc.toc, 1, options_with_offset(0));
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(audio, disc.bytes(100LL * 2352, 150LL * 2352));
    EXPECT_TRUE(result.value().suspicious.empty());

    // Without C2, the two equal bad reads are accepted: this is why C2 helps.
    EmulatedDisc blind = small_disc();
    blind.faults[130] = SectorFault{4, true, true, 0};
    EmulatedReader no_c2(blind, false);
    auto [wrong, wrong_audio] = rip(no_c2, blind.toc, 1, options_with_offset(0));
    ASSERT_TRUE(wrong.ok());
    EXPECT_NE(wrong_audio, blind.bytes(100LL * 2352, 150LL * 2352));
}

/// A sector that never gives two equal reads is suspicious, and the rip goes on.
TEST(Ripper, MarksSectorsThatNeverAgree) {
    EmulatedDisc disc = small_disc();
    disc.faults[140] = SectorFault{1000, false, false, 0};
    EmulatedReader reader(disc, false);
    RipOptions options = options_with_offset(0);
    options.max_reads = 6;
    auto [result, audio] = rip(reader, disc.toc, 1, options);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().suspicious, std::vector<std::int32_t>{140});
    EXPECT_EQ(disc.reads[140], 6);
    EXPECT_EQ(audio.size(), 150U * 2352U);
}

/// A failed batch read is done again sector by sector; a sector that fails twice is read later.
TEST(Ripper, RecoversFromReadFailures) {
    EmulatedDisc disc = small_disc();
    disc.faults[160] = SectorFault{0, false, false, 2};
    EmulatedReader reader(disc, false);
    auto [result, audio] = rip(reader, disc.toc, 1, options_with_offset(0));
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(audio, disc.bytes(100LL * 2352, 150LL * 2352));
    EXPECT_TRUE(result.value().suspicious.empty());
}

/// A sector that always fails is silence and suspicious.
TEST(Ripper, SectorsThatAlwaysFailAreSilence) {
    EmulatedDisc disc = small_disc();
    disc.faults[110] = SectorFault{0, false, false, 1000};
    EmulatedReader reader(disc, false);
    RipOptions options = options_with_offset(0);
    options.max_reads = 4;
    auto [result, audio] = rip(reader, disc.toc, 1, options);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().suspicious, std::vector<std::int32_t>{110});
    const std::size_t start = 10 * 2352;
    EXPECT_EQ(std::vector<std::uint8_t>(audio.begin() + static_cast<std::ptrdiff_t>(start),
                                        audio.begin() + static_cast<std::ptrdiff_t>(start + 2352)),
              std::vector<std::uint8_t>(2352, 0));
}

/// The first and last tracks use the AccurateRip skips.
TEST(Ripper, UsesTheDiscEdgesForAccurateRip) {
    EmulatedDisc disc = small_disc();
    EmulatedReader reader(disc, false);
    auto [first, first_audio] = rip(reader, disc.toc, 0, options_with_offset(0));
    ASSERT_TRUE(first.ok());
    AccurateRipChecksum sum(100U * 588U, true, false);
    sum.update(first_audio);
    EXPECT_EQ(first.value().accuraterip_v2, sum.v2());
}

/// Progress can cancel; a sink failure stops the rip; a data track is refused.
TEST(Ripper, CancelsAndRefuses) {
    EmulatedDisc disc = small_disc();
    EmulatedReader reader(disc, false);
    const auto ignore = [](std::span<const std::uint8_t>) -> Result<void> { return {}; };
    int calls = 0;
    const auto cancelled = rip_track(reader, disc.toc, 0, RipOptions{}, ignore, [&](double fraction) {
        ++calls;
        EXPECT_GT(fraction, 0.0);
        return calls < 2;
    });
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);

    const auto sink_failed =
        rip_track(reader, disc.toc, 0, RipOptions{},
                  [](std::span<const std::uint8_t>) -> Result<void> { return fail(ErrorCode::io, "disk full"); });
    ASSERT_FALSE(sink_failed.ok());
    EXPECT_EQ(sink_failed.error().message, "disk full");

    disc.toc.tracks[2].audio = false;
    disc.toc.tracks[2].session = 2;
    EXPECT_EQ(rip_track(reader, disc.toc, 2, RipOptions{}, ignore).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(rip_track(reader, disc.toc, 9, RipOptions{}, ignore).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::cd
