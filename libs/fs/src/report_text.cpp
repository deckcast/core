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

/// Escapes text for a JSON string and adds the quotes.
std::string json_text(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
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
