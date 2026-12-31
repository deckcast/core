// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "disc_text.hpp"

#include "text_codec.hpp"

namespace dc::fs::detail {

/// Copies the printable characters and keeps one space of each run.
std::string field_text(std::span<const u8> field) {
    std::string out;
    for (const u8 b : field) {
        if (b == 0) {
            break;
        }
        if (b == ' ' && (out.empty() || out.back() == ' ')) {
            continue;
        }
        out.push_back(b >= 0x20 && b < 0x7F ? static_cast<char>(b) : '_');
    }
    if (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

/// Changes each byte to one code point.
std::string file_name_text(std::span<const u8> field) {
    std::string out;
    for (const u8 b : field) {
        if (b == 0) {
            break;
        }
        put_utf8(out, b < 0x20 || b == 0x7F || b == '/' ? u32{'_'} : u32{b});
    }
    return out;
}

}  // namespace dc::fs::detail
