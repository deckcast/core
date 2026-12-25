// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/broadcast/caption.hpp>
#include <deckcast/broadcast/cue_tone.hpp>
#include <deckcast/broadcast/splice.hpp>

#include <gtest/gtest.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace dc::broadcast;
using dc::ErrorCode;
using dc::s64;
using dc::u8;
using dc::usize;

/// Makes an item of a rundown.
RundownItem item(ItemKind kind, s64 starts, s64 ends) {
    RundownItem i;
    i.kind = kind;
    i.starts_ms = starts;
    i.ends_ms = ends;
    return i;
}

/// The adverts in sequence are one break, also with a graphic between them.
TEST(Splice, FindBreaks) {
    using enum ItemKind;
    const std::vector<RundownItem> items{item(advert, 0, 10),   item(song, 10, 20),   item(advert, 20, 30),
                                         item(graphic, 21, 25), item(advert, 30, 45), item(advert, 50, 60)};
    EXPECT_EQ(find_breaks(items), (std::vector<AdBreak>{{0, 10, 1}, {20, 45, 2}, {50, 60, 1}}));
    EXPECT_TRUE(find_breaks({}).empty());
}

/// Reads the example of the SCTE 35 standard (splice_insert with a segmentation of an old system).
TEST(Splice, StandardExample) {
    const auto bytes = dc::from_base64("/DAvAAAAAAAA///wFAVIAACPf+/+c2nALv4AUsz1AAAAAAAKAAhDVUVJAAABNWLbowo=");
    ASSERT_TRUE(bytes.has_value());
    const auto splice = decode_splice(*bytes);
    ASSERT_TRUE(splice.ok()) << splice.error().message;
    EXPECT_EQ(splice.value(), (SpliceInsert{0x4800008F, false, true, 0x07369C02E, 0x00052CCF5, true, 0, 0, 0}));
}

/// Each form of the message comes back.
TEST(Splice, RoundTrip) {
    const std::vector<SpliceInsert> splices{
        {1, false, true, 0x1'FFFF'FFFF, 0x1'0000'0001, false, 0xABCD, 2, 3},
        {2, false, true, std::nullopt, to_pts(90'000), true, 1, 0, 0},
        {3, false, false, 5, std::nullopt, false, 1, 0, 0},
        {4, false, false, std::nullopt, std::nullopt, false, 1, 0, 0},
    };
    for (const SpliceInsert& splice : splices) {
        const auto read = decode_splice(encode_splice(splice));
        ASSERT_TRUE(read.ok()) << read.error().message;
        EXPECT_EQ(read.value(), splice);
    }
    SpliceInsert cancel;
    cancel.event_id = 9;
    cancel.cancel = true;
    const auto read = decode_splice(encode_splice(cancel));
    ASSERT_TRUE(read.ok());
    EXPECT_TRUE(read.value().cancel);
    EXPECT_EQ(read.value().event_id, 9U);
}

/// A changed bit or a missing byte gives an error, and never a wrong message.
TEST(Splice, BadData) {
    const std::vector<u8> good = encode_splice({1, false, true, 100, 200, true, 1, 0, 0});
    for (usize size = 0; size < good.size(); ++size) {
        EXPECT_FALSE(decode_splice(std::span(good).first(size)).ok()) << size;
    }
    for (usize bit = 0; bit < good.size() * 8; ++bit) {
        std::vector<u8> bad = good;
        bad[bit / 8] = static_cast<u8>(bad[bit / 8] ^ (1U << (bit % 8)));
        EXPECT_FALSE(decode_splice(bad).ok()) << bit;
    }
    std::vector<u8> longer = good;
    longer.push_back(0xFF);  // The rest of a packet.
    EXPECT_TRUE(decode_splice(longer).ok());
}

/// The clock of the stream has 33 bits.
TEST(Splice, StreamClock) {
    EXPECT_EQ(to_pts(1'000), 90'000U);
    EXPECT_EQ(to_pts(-5), 0U);
    EXPECT_EQ(to_pts(95'443'718), (95'443'718ULL * 90) - (1ULL << 33U));
}

/// The lines end between two words, and the time follows the characters.
TEST(Captions, Split) {
    const auto captions = split_captions("  The mayor opens\nthe new bridge today", 1'000, 5'100, {16, 1});
    ASSERT_EQ(captions.size(), 3U);
    EXPECT_EQ(captions[0].text, "The mayor opens");
    EXPECT_EQ(captions[1].text, "the new bridge");
    EXPECT_EQ(captions[2].text, "today");
    EXPECT_EQ(captions[0].starts_ms, 1'000);
    EXPECT_EQ(captions[1].starts_ms, captions[0].ends_ms);
    EXPECT_EQ(captions[2].ends_ms, 5'100);
    EXPECT_TRUE(split_captions(" \n ", 0, 1'000).empty());
}

/// Two lines are one caption. A long word is divided between two characters, not in the middle of one.
TEST(Captions, LinesAndLongWords) {
    const auto two = split_captions("aaa bbb ccc ddd eee", 0, 1'500, {7, 2});
    ASSERT_EQ(two.size(), 2U);
    EXPECT_EQ(two[0].text, "aaa bbb\nccc ddd");
    EXPECT_EQ(two[1].text, "eee");
    const auto accents = split_captions("éééééééé a", 0, 1'000, {3, 1});
    ASSERT_EQ(accents.size(), 4U);
    EXPECT_EQ(accents[0].text, "ééé");
    EXPECT_EQ(accents[2].text, "éé");
    EXPECT_EQ(accents[3].text, "a");
    EXPECT_EQ(split_captions("ab", 0, 10, {0, 0}).size(), 2U);
}

/// The two file formats have the times after the origin.
TEST(Captions, Files) {
    const std::vector<Caption> captions{
        {0, 500, "Before"}, {500, 2'000, "A < B & C --> D\n\nTwo"}, {3'661'000 + 1'007, 3'663'000, "End"}};
    EXPECT_EQ(to_webvtt(captions, 1'000),
              "WEBVTT\n\n00:00:00.000 --> 00:00:01.000\nA &lt; B &amp; C --&gt; D\nTwo\n\n"
              "01:01:01.007 --> 01:01:02.000\nEnd\n\n");
    EXPECT_EQ(to_srt(captions, 1'000),
              "1\n00:00:00,000 --> 00:00:01,000\nA < B & C --> D\nTwo\n\n"
              "2\n01:01:01,007 --> 01:01:02,000\nEnd\n\n");
}

/// The frequencies are from ITU-T Q.23.
TEST(CueTones, Times) {
    const auto tones = cue_tones("1D#", 50, 30);
    ASSERT_TRUE(tones.ok());
    EXPECT_EQ(tones.value(),
              (std::vector<CueTone>{{'1', 697, 1209, 0, 50}, {'D', 941, 1633, 80, 130}, {'#', 941, 1477, 160, 210}}));
    EXPECT_EQ(cue_tones("12x").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(cue_tones("12", 0).error().code, ErrorCode::invalid_argument);
}

/// A time without a digit ends a sequence.
TEST(CueTones, Reader) {
    CueToneReader reader(500);
    EXPECT_FALSE(reader.advance(0).has_value());
    for (int i = 0; i < 3; ++i) {
        EXPECT_FALSE(reader.add(static_cast<char>('1' + i), i * 100).has_value());
    }
    EXPECT_FALSE(reader.advance(699).has_value());
    EXPECT_EQ(reader.advance(700), "123");
    EXPECT_FALSE(reader.advance(2'000).has_value());
    EXPECT_FALSE(reader.add('4', 3'000).has_value());
    EXPECT_EQ(reader.add('5', 4'000), "4");
    for (int i = 0; i < 100; ++i) {
        EXPECT_FALSE(reader.add('6', 4'000).has_value());
    }
    EXPECT_EQ(reader.advance(5'000)->size(), 32U);
}

}  // namespace
