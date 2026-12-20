// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/text.hpp>

#include <deckcast/base/byte_order.hpp>

#include <algorithm>

namespace dc::text {

/// Reads the lead byte, then the continuation bytes, then rejects the surrogates and the values above U+10FFFF.
u32 next_code_point(std::string_view s, usize& i) noexcept {
    const auto b0 = static_cast<u8>(s[i]);
    usize n = 0;
    u32 cp = 0;
    if (b0 < 0x80U) {
        ++i;
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0U) {
        n = 1;
        cp = b0 & 0x1FU;
    } else if ((b0 & 0xF0U) == 0xE0U) {
        n = 2;
        cp = b0 & 0x0FU;
    } else if ((b0 & 0xF8U) == 0xF0U) {
        n = 3;
        cp = b0 & 0x07U;
    } else {
        ++i;
        return kReplacementChar;
    }
    if (i + n >= s.size()) {
        ++i;
        return kReplacementChar;
    }
    for (usize k = 1; k <= n; ++k) {
        const auto b = static_cast<u8>(s[i + k]);
        if ((b & 0xC0U) != 0x80U) {
            ++i;
            return kReplacementChar;
        }
        cp = (cp << 6U) | (b & 0x3FU);
    }
    i += n + 1;
    if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        return kReplacementChar;
    }
    return cp;
}

/// Reads the units of a char16_t view.
std::string utf16_to_utf8(std::u16string_view units) {
    return utf16_to_utf8(units.size(), [units](usize k) { return u32{units[k]}; });
}

/// Reads the units of a u16 span.
std::string utf16_to_utf8(std::span<const u16> units) {
    return utf16_to_utf8(units.size(), [units](usize k) { return u32{units[k]}; });
}

/// Finds the count of units (up to the first zero unit with stop_at_nul), then reads each unit from two bytes in the
/// given byte order.
std::string utf16_bytes_to_utf8(std::span<const u8> bytes, bool big, bool stop_at_nul) {
    const u8* p = bytes.data();
    usize count = bytes.size() / 2;
    if (stop_at_nul) {
        for (usize k = 0; k < count; ++k) {
            if (p[2 * k] == 0 && p[2 * k + 1] == 0) {
                count = k;
                break;
            }
        }
    }
    if (big) {
        return utf16_to_utf8(count, [p](usize k) { return u32{endian::be16(p + 2 * k)}; });
    }
    return utf16_to_utf8(count, [p](usize k) { return u32{endian::le16(p + 2 * k)}; });
}

/// Puts each unit at the end of a char16_t string.
std::u16string utf8_to_utf16(std::string_view text) {
    std::u16string out;
    out.reserve(text.size());
    for_each_utf16_unit(text, [&out](u32 unit) { out.push_back(static_cast<char16_t>(unit)); });
    return out;
}

/// Puts each unit at the end of the bytes, low byte first.
std::vector<u8> utf8_to_utf16le(std::string_view text) {
    std::vector<u8> out;
    out.reserve(text.size() * 2);
    for_each_utf16_unit(text, [&out](u32 unit) { endian::append_le(out, unit, 2); });
    return out;
}

/// Changes each ASCII capital to its small letter.
std::string ascii_lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        c = ascii_lower(c);
    }
    return out;
}

/// Changes each ASCII small letter to its capital.
std::string ascii_upper(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        c = ascii_upper(c);
    }
    return out;
}

/// Compares the sizes, then each character after ascii_lower().
bool same_name_ascii(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
}

}  // namespace dc::text
