// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Musical keys: names in the standard, Camelot and Open Key notations, and the rules of
/// harmonic mixing.

#include <deckcast/base/types.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace dc::analysis {

/// The mode of a key.
enum class Mode { major, minor };

/// A musical key: a tonic pitch class and a mode.
struct Key {
    int tonic{0};            ///< The pitch class of the tonic: 0 is C, 1 is C sharp, ... 11 is B.
    Mode mode{Mode::major};  ///< Major or minor.

    /// Tells if two keys are the same.
    friend bool operator==(const Key&, const Key&) = default;
};

/// The notations of key names.
enum class KeyNotation {
    standard,  ///< For example "C", "Am", "F#m" or "Bb".
    camelot,   ///< For example "8B" (C major) or "8A" (A minor).
    open_key,  ///< For example "1d" (C major) or "1m" (A minor).
};

/// Gives the name of a key in a notation. The standard names use the spelling of DJ software:
/// Db, Eb, F#, Ab and Bb for major keys, and C#m, Ebm, F#m, G#m and Bbm for minor keys.
[[nodiscard]] std::string key_name(Key key, KeyNotation notation = KeyNotation::standard);

/// Reads a key name in any of the notations, for example "Am", "A minor", "a min", "C#m", "Dbm",
/// "Bbmaj", "8A" or "1m". Sharp and flat signs ("♯", "♭") are permitted. Case and spaces are
/// ignored, except that "m" alone means minor and "M" alone means major. It gives no value for
/// text that is not a key.
[[nodiscard]] std::optional<Key> parse_key(std::string_view text);

/// Gives the Camelot number of a key: 1 to 12. Keys with the same number are relative keys.
[[nodiscard]] int camelot_number(Key key) noexcept;

/// Gives the key with the tonic moved by a count of semitones. The mode does not change.
[[nodiscard]] Key transpose(Key key, int semitones) noexcept;

/// Gives the key of a track that plays at a speed ratio without key lock, for example 1.06 for
/// +6 %. The key moves by the nearest whole count of semitones.
[[nodiscard]] Key key_at_speed(Key key, f64 speed_ratio) noexcept;

/// How two keys relate on the Camelot wheel.
enum class KeyRelation {
    same,        ///< The same key.
    fifth_up,    ///< One step clockwise: the dominant (8A to 9A).
    fifth_down,  ///< One step anticlockwise: the subdominant (8A to 7A).
    relative,    ///< The same number, the other mode (8A to 8B).
    other,       ///< None of these.
};

/// Gives how a second key relates to a first key.
[[nodiscard]] KeyRelation key_relation(Key from, Key to) noexcept;

/// Tells if two keys mix harmonically: the same key, one step on the wheel, or the relative key.
[[nodiscard]] bool harmonic_match(Key a, Key b) noexcept;

}  // namespace dc::analysis
