// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/key.hpp>

#include <deckcast/base/types.hpp>

#include <cctype>
#include <cmath>
#include <string>

namespace dc::analysis {

namespace {

/// The standard names of the major keys, by tonic.
constexpr const char* major_names[12] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};

/// The standard names of the minor keys, by tonic.
constexpr const char* minor_names[12] = {"Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};

/// Gives a value modulo 12, from 0 to 11.
int mod12(int value) noexcept {
    return ((value % 12) + 12) % 12;
}

/// Gives the major key with a Camelot number, or the minor key when minor is true.
Key from_camelot(int number, bool minor) noexcept {
    const int major_tonic = mod12((number - 8) * 7);
    return minor ? Key{mod12(major_tonic - 3), Mode::minor} : Key{major_tonic, Mode::major};
}

/// Reads a number of one or two digits from 1 to 12 at the start of text. Gives 0 when there is none.
int leading_number(std::string_view text, usize& used) noexcept {
    int value = 0;
    used = 0;
    while (used < text.size() && used < 2 && std::isdigit(static_cast<unsigned char>(text[used])) != 0) {
        value = value * 10 + (text[used] - '0');
        ++used;
    }
    return (value >= 1 && value <= 12) ? value : 0;
}

/// Gives the text without spaces, with "♯" as '#' and "♭" as 'b'.
std::string compact(std::string_view text) {
    std::string out;
    for (usize i = 0; i < text.size(); ++i) {
        const std::string_view rest = text.substr(i);
        if (rest.starts_with("\xE2\x99\xAF")) {  // U+266F MUSIC SHARP SIGN
            out += '#';
            i += 2;
        } else if (rest.starts_with("\xE2\x99\xAD")) {  // U+266D MUSIC FLAT SIGN
            out += 'b';
            i += 2;
        } else if (std::isspace(static_cast<unsigned char>(text[i])) == 0) {
            out += text[i];
        }
    }
    return out;
}

/// Gives the text in lower case.
std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

}  // namespace

/// Gives the name of a key in a notation.
std::string key_name(Key key, KeyNotation notation) {
    const int tonic = mod12(key.tonic);
    const bool minor = key.mode == Mode::minor;
    const int camelot = camelot_number(key);
    switch (notation) {
        case KeyNotation::camelot: return std::to_string(camelot) + (minor ? "A" : "B");
        case KeyNotation::open_key: return std::to_string(mod12(camelot - 8) + 1) + (minor ? "m" : "d");
        case KeyNotation::standard: break;
    }
    return minor ? minor_names[tonic] : major_names[tonic];
}

/// Reads a key name in any notation.
std::optional<Key> parse_key(std::string_view text) {
    const std::string s = compact(text);
    if (s.empty()) {
        return std::nullopt;
    }
    // Camelot ("8A") or Open Key ("1m").
    usize used = 0;
    if (const int number = leading_number(s, used); number != 0 && used + 1 == s.size()) {
        switch (s[used]) {
            case 'A':
            case 'a': return from_camelot(number, true);
            case 'B':
            case 'b': return from_camelot(number, false);
            case 'm':
            case 'M': return from_camelot(mod12(number - 1 + 7) + 1, true);
            case 'd':
            case 'D': return from_camelot(mod12(number - 1 + 7) + 1, false);
            default: return std::nullopt;
        }
    }
    // A note name: a letter, then sharps or flats, then the mode.
    static constexpr int letter_pitch[7] = {9, 11, 0, 2, 4, 5, 7};  // A to G.
    const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    if (letter < 'A' || letter > 'G') {
        return std::nullopt;
    }
    int tonic = letter_pitch[letter - 'A'];
    usize i = 1;
    for (; i < s.size(); ++i) {
        if (s[i] == '#') {
            ++tonic;
        } else if (s[i] == 'b') {
            --tonic;
        } else {
            break;
        }
    }
    const std::string_view mode_text = std::string_view(s).substr(i);
    Mode mode = Mode::major;
    if (mode_text == "m") {
        mode = Mode::minor;
    } else if (mode_text.empty() || mode_text == "M") {
        mode = Mode::major;
    } else {
        const std::string word = lower(mode_text);
        if (word == "min" || word == "minor") {
            mode = Mode::minor;
        } else if (word == "maj" || word == "major") {
            mode = Mode::major;
        } else {
            return std::nullopt;
        }
    }
    return Key{mod12(tonic), mode};
}

/// Gives the Camelot number of a key.
int camelot_number(Key key) noexcept {
    const int major_tonic = key.mode == Mode::minor ? key.tonic + 3 : key.tonic;
    return mod12(major_tonic * 7 + 7) + 1;
}

/// Gives the key with the tonic moved by a count of semitones.
Key transpose(Key key, int semitones) noexcept {
    return Key{mod12(key.tonic + semitones), key.mode};
}

/// Gives the key of a track that plays at a speed ratio.
Key key_at_speed(Key key, f64 speed_ratio) noexcept {
    if (!(speed_ratio > 0.0)) {
        return key;
    }
    return transpose(key, static_cast<int>(std::lround(12.0 * std::log2(speed_ratio))));
}

/// Gives how a second key relates to a first key.
KeyRelation key_relation(Key from, Key to) noexcept {
    const int a = camelot_number(from);
    const int b = camelot_number(to);
    if (from.mode != to.mode) {
        return a == b ? KeyRelation::relative : KeyRelation::other;
    }
    if (a == b) {
        return KeyRelation::same;
    }
    if (mod12(b - a) == 1) {
        return KeyRelation::fifth_up;
    }
    if (mod12(a - b) == 1) {
        return KeyRelation::fifth_down;
    }
    return KeyRelation::other;
}

/// Tells if two keys mix harmonically.
bool harmonic_match(Key a, Key b) noexcept {
    return key_relation(a, b) != KeyRelation::other;
}

}  // namespace dc::analysis
