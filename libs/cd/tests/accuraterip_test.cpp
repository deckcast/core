// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "cd_test_util.hpp"

#include <deckcast/cd/accuraterip.hpp>

#include <gtest/gtest.h>

#include <vector>

namespace dc::cd {
namespace {

/// Makes audio bytes from 32-bit samples (left in the low 16 bits), little-endian.
std::vector<std::uint8_t> audio(const std::vector<std::uint32_t>& samples) {
    std::vector<std::uint8_t> out;
    for (const std::uint32_t s : samples) {
        for (unsigned b = 0; b < 4; ++b) {
            out.push_back(static_cast<std::uint8_t>(s >> (8U * b)));
        }
    }
    return out;
}

/// Calculates the checksums the slow way, for comparison: sample i (from 1) times i, inside [from, to].
std::pair<std::uint32_t, std::uint32_t> reference(const std::vector<std::uint32_t>& samples, std::uint64_t from,
                                                  std::uint64_t to) {
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    for (std::uint64_t i = 1; i <= samples.size(); ++i) {
        if (i >= from && i <= to) {
            const std::uint64_t p = std::uint64_t{samples[static_cast<std::size_t>(i - 1)]} * i;
            low += static_cast<std::uint32_t>(p);
            high += static_cast<std::uint32_t>(p >> 32U);
        }
    }
    return {low, low + high};
}

/// Makes samples with large values, so that the products overflow 32 bits.
std::vector<std::uint32_t> noise(std::size_t count) {
    std::vector<std::uint32_t> out(count);
    std::uint32_t x = 0x12345678U;
    for (auto& s : out) {
        x = x * 1664525U + 1013904223U;
        s = x;
    }
    return out;
}

/// A middle track counts every sample: v1 is the sum of sample times position.
TEST(AccurateRip, MiddleTrackSmallExample) {
    AccurateRipChecksum sum(3, false, false);
    sum.update(audio({1, 2, 3}));
    EXPECT_EQ(sum.v1(), 1U * 1 + 2U * 2 + 3U * 3);
    EXPECT_EQ(sum.v2(), sum.v1());  // No product is larger than 32 bits.
    EXPECT_EQ(sum.samples(), 3U);
}

/// v2 adds the high 32 bits of each product.
TEST(AccurateRip, V2AddsHighParts) {
    AccurateRipChecksum sum(2, false, false);
    sum.update(audio({0xFFFFFFFFU, 0x80000000U}));
    // 0xFFFFFFFF * 1 = 0x00000000_FFFFFFFF; 0x80000000 * 2 = 0x00000001_00000000.
    EXPECT_EQ(sum.v1(), 0xFFFFFFFFU);
    EXPECT_EQ(sum.v2(), 0xFFFFFFFFU + 1U);
}

/// The first track skips 2939 samples; the last track skips 2940 samples.
TEST(AccurateRip, SkipsTheEdgesOfTheDisc) {
    const auto samples = noise(10000);
    const auto bytes = audio(samples);
    AccurateRipChecksum first(samples.size(), true, false);
    first.update(bytes);
    EXPECT_EQ(std::make_pair(first.v1(), first.v2()), reference(samples, 2940, 10000));
    AccurateRipChecksum last(samples.size(), false, true);
    last.update(bytes);
    EXPECT_EQ(std::make_pair(last.v1(), last.v2()), reference(samples, 1, 10000 - 2940));
    AccurateRipChecksum only(samples.size(), true, true);
    only.update(bytes);
    EXPECT_EQ(std::make_pair(only.v1(), only.v2()), reference(samples, 2940, 10000 - 2940));
}

/// Parts of any size give the same checksums as one part.
TEST(AccurateRip, PartsGiveTheSameChecksums) {
    const auto samples = noise(3000);
    const auto bytes = audio(samples);
    AccurateRipChecksum whole(samples.size(), false, false);
    whole.update(bytes);
    AccurateRipChecksum parts(samples.size(), false, false);
    std::size_t pos = 0;
    std::size_t step = 1;
    while (pos < bytes.size()) {
        const std::size_t n = std::min(step, bytes.size() - pos);
        parts.update(std::span(bytes).subspan(pos, n));
        pos += n;
        step = step % 7 + 1;
    }
    EXPECT_EQ(parts.v1(), whole.v1());
    EXPECT_EQ(parts.v2(), whole.v2());
    EXPECT_EQ(parts.samples(), 3000U);
}

/// The freedb ID of the six-track example disc, calculated by hand:
/// digit sums of 2, 204, 430, 621, 845 and 1073 seconds are 52; the length is 1272 - 2 = 1270 s.
TEST(DiscId, Freedb) {
    EXPECT_EQ(freedb_disc_id(test::six_track_toc()), (52U << 24U) | (1270U << 8U) | 6U);
    EXPECT_EQ(freedb_disc_id(Toc{}), 0U);
}

/// The AccurateRip IDs of the six-track example disc, and its URL.
TEST(DiscId, AccurateRip) {
    const auto id = accuraterip_disc_id(test::six_track_toc());
    ASSERT_TRUE(id.ok());
    const std::uint32_t id1 = 0 + 15213 + 32164 + 46442 + 63264 + 80339 + 95312;
    const std::uint32_t id2 = 1 * 1 + 15213 * 2 + 32164 * 3 + 46442 * 4 + 63264 * 5 + 80339 * 6 + 95312 * 7;
    EXPECT_EQ(id.value().track_count, 6);
    EXPECT_EQ(id.value().id1, id1);
    EXPECT_EQ(id.value().id2, id2);
    EXPECT_EQ(id1, 0x000513BEU);
    EXPECT_EQ(id.value().file_name(), "dBAR-006-000513be-001b2231-3404f606.bin");
    EXPECT_EQ(id.value().url(), "http://www.accuraterip.com/accuraterip/e/b/3/dBAR-006-000513be-001b2231-3404f606.bin");
}

/// An enhanced CD uses only the audio tracks and the audio lead-out; freedb uses every track.
TEST(DiscId, EnhancedCd) {
    Toc toc = test::six_track_toc();
    TocTrack data;
    data.number = 7;
    data.lba = 95312 + 11400;
    data.audio = false;
    data.session = 2;
    toc.tracks.push_back(data);
    toc.leadout = 120000;
    const auto id = accuraterip_disc_id(toc);
    ASSERT_TRUE(id.ok());
    EXPECT_EQ(id.value().track_count, 6);
    EXPECT_EQ(id.value().id1, 0x000513BEU);
    EXPECT_EQ(id.value().freedb & 0xFFU, 7U);
    EXPECT_FALSE(accuraterip_disc_id(Toc{}).ok());
}

/// A database file with two entries is read; checksums match by v1 or v2.
TEST(AccurateRip, ReadsAndMatchesDatabaseFiles) {
    AccurateRipId id;
    id.track_count = 2;
    id.id1 = 0x11111111U;
    id.id2 = 0x22222222U;
    id.freedb = 0x33333333U;
    /// Appends one little-endian 32-bit value.
    const auto put = [](std::vector<std::uint8_t>& out, std::uint32_t v) {
        for (unsigned b = 0; b < 4; ++b) {
            out.push_back(static_cast<std::uint8_t>(v >> (8U * b)));
        }
    };
    std::vector<std::uint8_t> file;
    for (int entry = 0; entry < 2; ++entry) {
        file.push_back(2);
        put(file, id.id1);
        put(file, id.id2);
        put(file, id.freedb);
        for (int t = 0; t < 2; ++t) {
            file.push_back(static_cast<std::uint8_t>(10 * (entry + 1)));
            put(file,
                entry == 0 ? 0xAAAA0000U + static_cast<std::uint32_t>(t) : 0xBBBB0000U + static_cast<std::uint32_t>(t));
            put(file, 0x450);
        }
    }
    const auto entries = parse_accuraterip(file);
    ASSERT_TRUE(entries.ok()) << entries.error().message;
    ASSERT_EQ(entries.value().size(), 2U);
    EXPECT_EQ(entries.value()[1].tracks[1].confidence, 20);
    EXPECT_EQ(entries.value()[0].tracks[0].frame450, 0x450U);

    const auto match = match_accuraterip(entries.value(), id, 1, 0xAAAA0001U, 0xBBBB0001U);
    EXPECT_EQ(match.confidence_v1, 10);
    EXPECT_EQ(match.confidence_v2, 20);
    EXPECT_EQ(match.total, 30);
    EXPECT_TRUE(match.accurate());

    AccurateRipId other = id;
    other.id2 = 0;
    EXPECT_FALSE(match_accuraterip(entries.value(), other, 1, 0xAAAA0001U, 0).accurate());

    file.pop_back();
    EXPECT_FALSE(parse_accuraterip(file).ok());
    EXPECT_TRUE(parse_accuraterip({}).value().empty());
}

}  // namespace
}  // namespace dc::cd
