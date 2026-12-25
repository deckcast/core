// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes a text fit in a column of the database.

#include <deckcast/base/types.hpp>

#include <string>
#include <string_view>

namespace dc::broadcast::detail {

/// Gives a text of at most max_text bytes. Most of the columns have 200. It does not cut a UTF-8 character.
inline std::string fit(std::string_view text, usize max_text = 200) {
    usize size = text.size();
    if (size > max_text) {
        size = max_text;
        while (size > 0 && (static_cast<u8>(text[size]) & 0xC0U) == 0x80U) {
            --size;
        }
    }
    return std::string(text.substr(0, size));
}

}  // namespace dc::broadcast::detail
