// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/latin_text.hpp>

#include <deckcast/base/text.hpp>

#include <algorithm>
#include <array>

namespace dc::text {

namespace {

/// The simple forms of U+00A0 to U+017F.
constexpr u32 latin_start = 0xA0;
constexpr std::array<std::string_view, 224> latin_forms = {
    " ",  "",   "",  "",  "",  "",  "",   "",   "",  "(c)", "",   "<<", "",  "-", "(r)", "",  "",  "",   "",  "",  "'",
    "",   "",   "-", "",  "",  "",  ">>", "",   "",  "",    "",   "A",  "A", "A", "A",   "A", "A", "AE", "C", "E", "E",
    "E",  "E",  "I", "I", "I", "I", "D",  "N",  "O", "O",   "O",  "O",  "O", "x", "O",   "U", "U", "U",  "U", "Y", "Th",
    "ss", "a",  "a", "a", "a", "a", "a",  "ae", "c", "e",   "e",  "e",  "e", "i", "i",   "i", "i", "d",  "n", "o", "o",
    "o",  "o",  "o", "",  "o", "u", "u",  "u",  "u", "y",   "th", "y",  "A", "a", "A",   "a", "A", "a",  "C", "c", "C",
    "c",  "C",  "c", "C", "c", "D", "d",  "D",  "d", "E",   "e",  "E",  "e", "E", "e",   "E", "e", "E",  "e", "G", "g",
    "G",  "g",  "G", "g", "G", "g", "H",  "h",  "H", "h",   "I",  "i",  "I", "i", "I",   "i", "I", "i",  "I", "i", "IJ",
    "ij", "J",  "j", "K", "k", "k", "L",  "l",  "L", "l",   "L",  "l",  "L", "l", "L",   "l", "N", "n",  "N", "n", "N",
    "n",  "'n", "N", "n", "O", "o", "O",  "o",  "O", "o",   "OE", "oe", "R", "r", "R",   "r", "R", "r",  "S", "s", "S",
    "s",  "S",  "s", "S", "s", "T", "t",  "T",  "t", "T",   "t",  "U",  "u", "U", "u",   "U", "u", "U",  "u", "U", "u",
    "U",  "u",  "W", "w", "Y", "y", "Y",  "Z",  "z", "Z",   "z",  "Z",  "z", "s"};

/// The characters of the code page 1252 from 0x80 to 0x9F. 0 is a place without a character. The other places have the
/// number of the character.
constexpr std::array<u16, 32> cp1252_high = {0x20ac, 0,      0x201a, 0x192,  0x201e, 0x2026, 0x2020, 0x2021,
                                             0x2c6,  0x2030, 0x160,  0x2039, 0x152,  0,      0x17d,  0,
                                             0,      0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
                                             0x2dc,  0x2122, 0x161,  0x203a, 0x153,  0,      0x17e,  0x178};

/// Changes each character with a function that gives the new bytes, or an empty text.
template <class Change>
SmallText change_all(std::string_view utf8, const Change& change) {
    SmallText out;
    out.text.reserve(utf8.size());
    for (usize i = 0; i < utf8.size();) {
        const u32 cp = next_code_point(utf8, i);
        if (cp < 0x80) {
            out.text += static_cast<char>(cp);
            continue;
        }
        const auto small = change(cp);
        if (small.empty()) {
            out.text += '?';
            ++out.lost;
        }
        out.text += small;
    }
    return out;
}

}  // namespace

/// Looks in the table, and then in the marks of U+2010 to U+2026.
std::string_view ascii_of(u32 code_point) noexcept {
    if (code_point >= latin_start && code_point - latin_start < latin_forms.size()) {
        return latin_forms[code_point - latin_start];
    }
    switch (code_point) {
        case 0x2010:
        case 0x2011:
        case 0x2012:
        case 0x2013:
        case 0x2014:
        case 0x2212: return "-";
        case 0x2018:
        case 0x2019:
        case 0x2032: return "'";
        case 0x201C:
        case 0x201D: return "\"";
        case 0x2026: return "...";
        default: return {};
    }
}

/// Uses only the simple forms.
SmallText to_ascii(std::string_view utf8) {
    return change_all(utf8, ascii_of);
}

/// The characters from U+00A0 to U+00FF have the same number in the code page.
SmallText to_cp1252(std::string_view utf8) {
    return change_all(utf8, [](u32 cp) {
        if (cp >= 0xA0 && cp <= 0xFF) {
            return std::string(1, static_cast<char>(cp));
        }
        const auto* const found = std::find(cp1252_high.begin(), cp1252_high.end(), cp);
        return cp >= 0xA0 && found != cp1252_high.end()
                   ? std::string(1, static_cast<char>(0x80 + (found - cp1252_high.begin())))
                   : std::string(ascii_of(cp));
    });
}

}  // namespace dc::text
