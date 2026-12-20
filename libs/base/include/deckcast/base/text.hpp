// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Text helpers for all the libraries: UTF-8 and UTF-16 conversion, ASCII case change and name compare, and the
/// removal of spaces at the two ends of text, hexadecimal digits, and XML entities. A library must not make its own
/// copy of these helpers. The case functions change only the ASCII letters and do not use the C locale.

#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::text {

/// The code point that replaces a bad sequence or a surrogate without its pair.
inline constexpr u32 kReplacementChar = 0xFFFD;

/// Adds a code point to UTF-8 text: one to four bytes.
inline void put_utf8(std::string& out, u32 cp) {
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

/// Reads the next code point of UTF-8 text from byte i, and moves i past it. A bad sequence, a surrogate or a value
/// above U+10FFFF gives U+FFFD and moves one byte.
[[nodiscard]] u32 next_code_point(std::string_view s, usize& i) noexcept;

/// Reads the next code point of count UTF-16 units from unit i, and moves i past it. unit(k) gives unit k. A high
/// surrogate and a low surrogate after it give one code point. A surrogate without its pair gives lone.
template <class UnitAt>
[[nodiscard]] u32 next_utf16(usize count, const UnitAt& unit, usize& i, u32 lone = kReplacementChar) {
    const u32 c = unit(i++);
    if (c < 0xD800U || c >= 0xE000U) {
        return c;
    }
    if (c < 0xDC00U && i < count) {
        const u32 low = unit(i);
        if (low >= 0xDC00U && low < 0xE000U) {
            ++i;
            return 0x10000U + ((c - 0xD800U) << 10U) + (low - 0xDC00U);
        }
    }
    return lone;
}

/// Makes UTF-8 text of count UTF-16 units. unit(k) gives unit k. A surrogate without its pair gives lone.
template <class UnitAt>
[[nodiscard]] std::string utf16_to_utf8(usize count, const UnitAt& unit, u32 lone = kReplacementChar) {
    std::string out;
    out.reserve(count);
    for (usize i = 0; i < count;) {
        put_utf8(out, next_utf16(count, unit, i, lone));
    }
    return out;
}

/// Makes UTF-8 text of UTF-16 units. A surrogate without its pair gives U+FFFD.
[[nodiscard]] std::string utf16_to_utf8(std::u16string_view units);

/// Makes UTF-8 text of UTF-16 units. A surrogate without its pair gives U+FFFD.
[[nodiscard]] std::string utf16_to_utf8(std::span<const u16> units);

/// Makes UTF-8 text of UTF-16 bytes: big-endian units when big is true, else little-endian. With stop_at_nul, the
/// text ends before the first unit that is zero. An odd last byte is ignored. A surrogate without its pair gives
/// U+FFFD.
[[nodiscard]] std::string utf16_bytes_to_utf8(std::span<const u8> bytes, bool big, bool stop_at_nul = false);

/// Calls put(unit) for each UTF-16 unit of UTF-8 text. A bad sequence gives U+FFFD.
template <class PutUnit>
void for_each_utf16_unit(std::string_view text, const PutUnit& put) {
    for (usize i = 0; i < text.size();) {
        const u32 cp = next_code_point(text, i);
        if (cp >= 0x10000U) {
            const u32 v = cp - 0x10000U;
            put(0xD800U + (v >> 10U));
            put(0xDC00U + (v & 0x3FFU));
        } else {
            put(cp);
        }
    }
}

/// Converts UTF-8 to UTF-16 units. A bad sequence gives U+FFFD.
[[nodiscard]] std::u16string utf8_to_utf16(std::string_view text);

/// Converts UTF-8 to UTF-16 little-endian bytes. A bad sequence gives U+FFFD.
[[nodiscard]] std::vector<u8> utf8_to_utf16le(std::string_view text);

/// Gives an ASCII letter in lower case; other characters stay as they are.
[[nodiscard]] constexpr char ascii_lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Gives an ASCII letter in upper case; other characters stay as they are.
[[nodiscard]] constexpr char ascii_upper(char c) noexcept {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

/// Gives text with its ASCII letters in lower case: the key of a compare that ignores case.
[[nodiscard]] std::string ascii_lower(std::string_view text);

/// Gives text with its ASCII letters in upper case.
[[nodiscard]] std::string ascii_upper(std::string_view text);

/// Tells if two names are equal when the case of ASCII letters is ignored.
[[nodiscard]] bool same_name_ascii(std::string_view a, std::string_view b) noexcept;

/// Gives text without the characters of chars at its two ends. The default removes spaces, tabs and line ends.
[[nodiscard]] constexpr std::string_view trim(std::string_view text, std::string_view chars = " \t\r\n") noexcept {
    const usize first = text.find_first_not_of(chars);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(chars) - first + 1);
}

/// Gives the value of a hexadecimal digit (0 to 9, a to f, A to F), or -1 for another character.
[[nodiscard]] constexpr int hex_digit_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// Gives text with the five XML special characters (& < > " ') as entities, for element text and attribute values.
[[nodiscard]] std::string xml_escape(std::string_view text);

/// Replaces the five named XML entities and the numeric entities (&#nnn; and &#xhhh;) with their characters. An
/// unknown entity, an entity that is not a code point and a "&" without its ";" in the next 10 characters stay as
/// they are.
[[nodiscard]] std::string xml_unescape(std::string_view text);

}  // namespace dc::text
