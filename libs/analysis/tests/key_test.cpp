// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/key.hpp>

#include <gtest/gtest.h>

namespace {

using dc::analysis::harmonic_match;
using dc::analysis::Key;
using dc::analysis::key_at_speed;
using dc::analysis::key_name;
using dc::analysis::key_relation;
using dc::analysis::KeyNotation;
using dc::analysis::KeyRelation;
using dc::analysis::Mode;
using dc::analysis::parse_key;
using dc::analysis::transpose;

constexpr Key c_major{0, Mode::major};
constexpr Key a_minor{9, Mode::minor};

/// The Camelot wheel: each key has its published number and letter.
TEST(Key, CamelotWheel) {
    const char* majors[12] = {"8B", "3B", "10B", "5B", "12B", "7B", "2B", "9B", "4B", "11B", "6B", "1B"};
    const char* minors[12] = {"5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"};
    for (int tonic = 0; tonic < 12; ++tonic) {
        EXPECT_EQ(key_name({tonic, Mode::major}, KeyNotation::camelot), majors[tonic]) << tonic;
        EXPECT_EQ(key_name({tonic, Mode::minor}, KeyNotation::camelot), minors[tonic]) << tonic;
    }
}

/// Open Key numbers start at C major (1d) and A minor (1m).
TEST(Key, OpenKey) {
    EXPECT_EQ(key_name(c_major, KeyNotation::open_key), "1d");
    EXPECT_EQ(key_name(a_minor, KeyNotation::open_key), "1m");
    EXPECT_EQ(key_name({7, Mode::major}, KeyNotation::open_key), "2d");   // G major
    EXPECT_EQ(key_name({5, Mode::major}, KeyNotation::open_key), "12d");  // F major
    EXPECT_EQ(key_name({2, Mode::minor}, KeyNotation::open_key), "12m");  // D minor
}

/// The standard names use the DJ spelling.
TEST(Key, StandardNames) {
    EXPECT_EQ(key_name(c_major), "C");
    EXPECT_EQ(key_name(a_minor), "Am");
    EXPECT_EQ(key_name({1, Mode::major}), "Db");
    EXPECT_EQ(key_name({6, Mode::major}), "F#");
    EXPECT_EQ(key_name({1, Mode::minor}), "C#m");
    EXPECT_EQ(key_name({3, Mode::minor}), "Ebm");
    EXPECT_EQ(key_name({10, Mode::minor}), "Bbm");
    EXPECT_EQ(key_name({-3, Mode::minor}), "Am");  // The tonic is taken modulo 12.
}

/// Every name in every notation reads back as the same key.
TEST(Key, ParseRoundTrip) {
    for (int tonic = 0; tonic < 12; ++tonic) {
        for (const Mode mode : {Mode::major, Mode::minor}) {
            const Key key{tonic, mode};
            for (const auto notation : {KeyNotation::standard, KeyNotation::camelot, KeyNotation::open_key}) {
                const auto back = parse_key(key_name(key, notation));
                ASSERT_TRUE(back.has_value()) << key_name(key, notation);
                EXPECT_EQ(*back, key) << key_name(key, notation);
            }
        }
    }
}

/// parse_key() reads the other common spellings.
TEST(Key, ParseSpellings) {
    EXPECT_EQ(parse_key("A minor"), a_minor);
    EXPECT_EQ(parse_key("a min"), a_minor);
    EXPECT_EQ(parse_key(" Am "), a_minor);
    EXPECT_EQ(parse_key("8a"), a_minor);
    EXPECT_EQ(parse_key("C major"), c_major);
    EXPECT_EQ(parse_key("CM"), c_major);
    EXPECT_EQ(parse_key("Cmaj"), c_major);
    EXPECT_EQ(parse_key("Dbm"), (Key{1, Mode::minor}));
    EXPECT_EQ(parse_key("D#m"), (Key{3, Mode::minor}));
    EXPECT_EQ(parse_key("Bb"), (Key{10, Mode::major}));
    EXPECT_EQ(parse_key("bbm"), (Key{10, Mode::minor}));
    EXPECT_EQ(parse_key("Cb"), (Key{11, Mode::major}));
    EXPECT_EQ(parse_key("F\xE2\x99\xAF m"), (Key{6, Mode::minor}));  // F♯ m
    EXPECT_EQ(parse_key("E\xE2\x99\xAD"), (Key{3, Mode::major}));    // E♭
    EXPECT_EQ(parse_key("12m"), (Key{2, Mode::minor}));
    EXPECT_FALSE(parse_key("").has_value());
    EXPECT_FALSE(parse_key("H").has_value());
    EXPECT_FALSE(parse_key("13A").has_value());
    EXPECT_FALSE(parse_key("0B").has_value());
    EXPECT_FALSE(parse_key("8C").has_value());
    EXPECT_FALSE(parse_key("Am7").has_value());
    EXPECT_FALSE(parse_key("o").has_value());
}

/// Transpose and play speed move the tonic.
TEST(Key, TransposeAndSpeed) {
    EXPECT_EQ(transpose(c_major, 2), (Key{2, Mode::major}));
    EXPECT_EQ(transpose(a_minor, -10), (Key{11, Mode::minor}));
    EXPECT_EQ(key_at_speed(a_minor, 1.06), (Key{10, Mode::minor}));  // +6 %: about +1 semitone.
    EXPECT_EQ(key_at_speed(a_minor, 1.02), a_minor);                 // +2 %: less than half a semitone.
    EXPECT_EQ(key_at_speed(a_minor, 0.94), (Key{8, Mode::minor}));
    EXPECT_EQ(key_at_speed(a_minor, 0.0), a_minor);
}

/// The relations of harmonic mixing on the Camelot wheel.
TEST(Key, Relations) {
    EXPECT_EQ(key_relation(a_minor, a_minor), KeyRelation::same);
    EXPECT_EQ(key_relation(a_minor, Key{4, Mode::minor}), KeyRelation::fifth_up);                 // 8A to 9A
    EXPECT_EQ(key_relation(a_minor, Key{2, Mode::minor}), KeyRelation::fifth_down);               // 8A to 7A
    EXPECT_EQ(key_relation(a_minor, c_major), KeyRelation::relative);                             // 8A to 8B
    EXPECT_EQ(key_relation(a_minor, Key{7, Mode::major}), KeyRelation::other);                    // 8A to 9B
    EXPECT_EQ(key_relation(Key{11, Mode::major}, Key{5, Mode::major}), KeyRelation::other);       // 1B to 7B
    EXPECT_EQ(key_relation(Key{5, Mode::major}, Key{7, Mode::major}), KeyRelation::other);        // 7B to 9B
    EXPECT_EQ(key_relation(Key{11, Mode::major}, Key{4, Mode::major}), KeyRelation::fifth_down);  // 1B to 12B
    EXPECT_TRUE(harmonic_match(a_minor, c_major));
    EXPECT_FALSE(harmonic_match(a_minor, Key{3, Mode::major}));
}

}  // namespace
