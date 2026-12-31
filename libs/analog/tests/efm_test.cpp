// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/efm.hpp>

#include <gtest/gtest.h>

#include <algorithm>

#include "analog_test_util.hpp"

namespace dc::analog {
namespace {

using namespace test;

/// The sections of the test track.
constexpr u32 kSections = 12;

/// Makes the bytes of a section. The same number gives the same bytes.
std::array<u8, 2352> section_bytes(u32 number) {
    std::minstd_rand random(number + 1);
    std::array<u8, 2352> out{};
    for (u8& value : out) {
        value = static_cast<u8>(random() >> 8U);
    }
    return out;
}

/// Makes a track with random bytes and positions from the disc time 1000.
std::vector<u8> make_track(u8 adr = 1) {
    EfmWriter writer;
    for (u32 i = 0; i < kSections; ++i) {
        writer.add_section(section_bytes(i), make_q(0, adr, 3, 1, 100 + i, 1000 + i));
    }
    writer.flush();
    return std::move(writer.t_values());
}

/// The result of a decode.
struct Decoded {
    std::vector<DigitalSection> sections;
    EfmStatistics statistics;
    u64 blocks{0};
};

/// Decodes T-values in parts of a size.
Decoded decode(const std::vector<u8>& values, usize part = 1000) {
    Decoded out;
    DigitalDecoder decoder([&out](const CircBlock&) { ++out.blocks; },
                           [&out](const DigitalSection& section) { out.sections.push_back(section); });
    for (usize i = 0; i < values.size(); i += part) {
        decoder.feed(std::span(values).subspan(i, std::min(part, values.size() - i)));
    }
    out.statistics = decoder.statistics();
    return out;
}

/// Checks that the decoded sections have the bytes of the track.
/// @param first  The first section to check.
void expect_bytes(const Decoded& decoded, usize first = 0) {
    ASSERT_GE(decoded.sections.size(), kSections);
    for (usize i = first; i < kSections; ++i) {
        EXPECT_EQ(decoded.sections[i].bad_bytes, 0U) << i;
        EXPECT_EQ(decoded.sections[i].data, section_bytes(static_cast<u32>(i))) << i;
    }
}

/// Tests a track without errors, with the T-values in parts of different sizes.
TEST(Efm, DecodesCleanTrack) {
    const auto values = make_track();
    EXPECT_TRUE(std::all_of(values.begin() + 1, values.end(), [](u8 t) { return t >= 3 && t <= 11; }));
    for (const usize part : {usize{1}, usize{37}, values.size()}) {
        const Decoded decoded = decode(values, part);
        expect_bytes(decoded);
        EXPECT_EQ(decoded.statistics.bad_symbols, 0U);
        EXPECT_EQ(decoded.statistics.lost_syncs, 0U);
        EXPECT_EQ(decoded.blocks, decoded.statistics.frames);
        ASSERT_TRUE(decoded.sections[2].position);
        EXPECT_EQ(decoded.sections[2].position->track, 3);
        EXPECT_EQ(decoded.sections[2].position->absolute, 1002U);
        EXPECT_EQ(decoded.sections[2].position->relative, 102U);
    }
}

/// Tests that the high bits of a byte, which can hold a mark, have no effect.
TEST(Efm, IgnoresMarks) {
    auto values = make_track();
    for (usize i = 0; i < values.size(); i += 3) {
        values[i] |= 0xF0;
    }
    expect_bytes(decode(values));
}

/// Tests that wrong T-values all over the track are corrected.
TEST(Efm, CorrectsScatteredErrors) {
    auto values = make_track();
    // Two T-values change together, so the frame keeps its length: one or two symbols are wrong.
    for (usize i = 5000; i + 1 < values.size(); i += 400) {
        if (values[i] < 11 && values[i + 1] > 3) {
            ++values[i];
            --values[i + 1];
        }
    }
    const Decoded decoded = decode(values);
    expect_bytes(decoded);
    EXPECT_GT(decoded.statistics.c1_corrected, 100U);
}

/// Tests that a scratch over some frames is corrected by the second code, also when the T-values have a wrong length.
TEST(Efm, CorrectsBurst) {
    auto values = make_track();
    const auto start = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::fill(start, start + 700, u8{7});  // About eight frames.
    const Decoded decoded = decode(values);
    EXPECT_GT(decoded.statistics.c1_failed, 3U);
    ASSERT_GE(decoded.sections.size(), kSections - 1U);
    usize good = 0;
    for (const DigitalSection& section : decoded.sections) {
        if (section.position && section.bad_bytes == 0) {
            EXPECT_EQ(section.data, section_bytes(section.position->absolute - 1000));
            ++good;
        }
    }
    EXPECT_GE(good, kSections - 3U);
}

/// Tests that an error that is too long is marked and not hidden.
TEST(Efm, MarksLongErrors) {
    auto values = make_track();
    const auto start = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::minstd_rand random(3);
    std::generate(start, start + 6000, [&random] { return static_cast<u8>(3 + random() % 9); });
    const Decoded decoded = decode(values);
    EXPECT_GT(decoded.statistics.c2_failed, 0U);
    u32 marked = 0;
    for (const DigitalSection& section : decoded.sections) {
        if (!section.position || section.position->absolute < 1000 || section.position->absolute >= 1000 + kSections) {
            continue;
        }
        const auto right = section_bytes(section.position->absolute - 1000);
        for (usize i = 0; i < right.size(); ++i) {
            if (section.bad[i] == 0) {
                ASSERT_EQ(section.data[i], right[i]) << "a wrong byte has no mark";
            } else {
                ++marked;
            }
        }
    }
    EXPECT_GT(marked, 0U);
}

/// Tests that noise gives no sections with a position.
TEST(Efm, NoiseHasNoPosition) {
    std::vector<u8> values(200'000);
    std::minstd_rand random(5);
    std::generate(values.begin(), values.end(), [&random] { return static_cast<u8>(3 + random() % 9); });
    EXPECT_EQ(decode(values).statistics.good_q, 0U);
    EXPECT_TRUE(decode({}).sections.empty());
}

/// Tests the positions of NTSC LaserDiscs, which have ADR 4, and the table of contents.
TEST(Efm, SubchannelQ) {
    expect_bytes(decode(make_track(4)));
    EXPECT_TRUE(decode(make_track(4)).sections[0].position);
    auto q = make_q(4, 4, 12, 3, 77, 4511);
    const auto position = decode_position(q);
    ASSERT_TRUE(position);
    EXPECT_EQ(position->control, 4);
    EXPECT_EQ(position->track, 12);
    EXPECT_EQ(position->index, 3);
    EXPECT_EQ(position->absolute, 4511U);
    EXPECT_FALSE(decode_toc_entry(q));
    q[5] ^= 1;
    EXPECT_FALSE(decode_position(q)) << "the CRC is wrong";
    const auto entry = decode_toc_entry(make_q(0, 1, 0, 2, 0, 4511));
    ASSERT_TRUE(entry);
    EXPECT_EQ(entry->point, 2);
    EXPECT_EQ(entry->minute, 1);
    EXPECT_EQ(entry->second, 0);
    EXPECT_EQ(entry->frame, 11);
    EXPECT_FALSE(decode_position(make_q(0, 2, 1, 1, 0, 0)));
}

}  // namespace
}  // namespace dc::analog
