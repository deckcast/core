// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "report_text.hpp"

#include <array>
#include <cstdio>

namespace dc::fs::detail {

/// Gives upper case hexadecimal text of a value with a width.
std::string hex(u64 v, int width) {
    std::array<char, 24> t{};
    std::snprintf(t.data(), t.size(), "%0*llX", width, static_cast<unsigned long long>(v));
    return t.data();
}

/// Gives upper case hexadecimal text of bytes.
std::string hex_bytes(std::span<const u8> b) {
    static constexpr char kDigits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(b.size() * 2);
    for (const u8 x : b) {
        out += kDigits[x >> 4U];
        out += kDigits[x & 0x0FU];
    }
    return out;
}

namespace {

/// Gives the bytes of the valid UTF-8 sequence at a place of text (2 to 4), or 0 when the bytes are not valid UTF-8:
/// no overlong form, no surrogate and nothing past U+10FFFF.
usize utf8_length(std::string_view text, usize at) noexcept {
    const auto byte = [&](usize i) { return at + i < text.size() ? static_cast<u8>(text[at + i]) : u8{0}; };
    const u8 lead = byte(0);
    const auto tail = [&](usize i) { return (byte(i) & 0xC0U) == 0x80U; };
    if (lead >= 0xC2 && lead <= 0xDF) {
        return tail(1) ? 2 : 0;
    }
    if (lead >= 0xE0 && lead <= 0xEF) {
        const u8 b1 = byte(1);
        const bool ok = tail(1) && tail(2) && !(lead == 0xE0 && b1 < 0xA0) && !(lead == 0xED && b1 >= 0xA0);
        return ok ? 3 : 0;
    }
    if (lead >= 0xF0 && lead <= 0xF4) {
        const u8 b1 = byte(1);
        const bool ok = tail(1) && tail(2) && tail(3) && !(lead == 0xF0 && b1 < 0x90) && !(lead == 0xF4 && b1 >= 0x90);
        return ok ? 4 : 0;
    }
    return 0;
}

}  // namespace

/// Escapes text for a JSON string and adds the quotes. A byte that is not part of valid UTF-8 (a damaged name)
/// becomes U+FFFD, so that the JSON stays valid.
std::string json_text(std::string_view text) {
    std::string out = "\"";
    for (usize i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (static_cast<u8>(c) >= 0x80) {
            if (const usize n = utf8_length(text, i); n != 0) {
                out.append(text.substr(i, n));
                i += n - 1;
            } else {
                out += "\xEF\xBF\xBD";
            }
            continue;
        }
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<u8>(c) < 0x20) {
                    out += "\\u00" + hex(static_cast<u8>(c), 2);
                } else {
                    out += c;
                }
        }
    }
    return out + "\"";
}

}  // namespace dc::fs::detail
