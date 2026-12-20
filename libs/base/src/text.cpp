// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/text.hpp>

#include <deckcast/base/byte_order.hpp>

#include <algorithm>
#include <charconv>
#include <system_error>
#include <utility>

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

/// Writes the units into a buffer of one unit for each byte (the most that the text can need), then cuts it.
std::u16string utf8_to_utf16(std::string_view text) {
    std::u16string out(text.size(), u'\0');
    char16_t* q = out.data();
    for_each_utf16_unit(text, [&q](u32 unit) { *q++ = static_cast<char16_t>(unit); });
    out.resize(static_cast<usize>(q - out.data()));
    return out;
}

/// Writes the units into a buffer of two bytes for each byte of the text, low byte first, then cuts it.
std::vector<u8> utf8_to_utf16le(std::string_view text) {
    std::vector<u8> out(text.size() * 2);
    u8* q = out.data();
    for_each_utf16_unit(text, [&q](u32 unit) {
        endian::put_le16(q, unit);
        q += 2;
    });
    out.resize(static_cast<usize>(q - out.data()));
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

/// Copies the text, and puts an entity in place of each special character.
std::string xml_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c; break;
        }
    }
    return out;
}

/// Copies the text, and decodes each entity that ends with ";" in the next 10 characters.
std::string xml_unescape(std::string_view text) {
    static constexpr std::pair<std::string_view, char> kNamed[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
    std::string out;
    out.reserve(text.size());
    for (usize i = 0; i < text.size(); ++i) {
        const usize end = text[i] == '&' ? text.find(';', i) : std::string_view::npos;
        if (end == std::string_view::npos || end - i > 10) {
            out += text[i];
            continue;
        }
        const std::string_view entity = text.substr(i + 1, end - i - 1);
        bool decoded = false;
        for (const auto& [name, c] : kNamed) {
            if (entity == name) {
                out += c;
                decoded = true;
                break;
            }
        }
        if (!decoded && entity.size() > 1 && entity[0] == '#') {
            const bool hex = entity[1] == 'x' || entity[1] == 'X';
            const std::string_view digits = entity.substr(hex ? 2 : 1);
            u32 cp = 0;
            const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
            if (!digits.empty() && ec == std::errc{} && ptr == digits.data() + digits.size() && cp <= 0x10FFFFU &&
                (cp < 0xD800U || cp >= 0xE000U)) {
                put_utf8(out, cp);
                decoded = true;
            }
        }
        if (!decoded) {
            out += text.substr(i, end - i + 1);
        }
        i = end;
    }
    return out;
}

}  // namespace dc::text
