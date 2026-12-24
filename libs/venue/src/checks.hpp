// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The checks of the values that the stores write. Internal to dc_venue.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <initializer_list>
#include <string_view>

namespace dc::venue::detail {

/// The longest text of a title or a name, in bytes. The columns hold 200 characters.
inline constexpr usize max_text = 200;

/// The longest name of a program, in bytes.
inline constexpr usize max_app = 100;

/// The longest name of a time zone, in bytes.
inline constexpr usize max_zone = 100;

/// The longest repeat rule, in bytes.
inline constexpr usize max_rule = 500;

/// Refuses a text that is longer than its column.
[[nodiscard]] inline Result<void> check_text(std::initializer_list<std::string_view> texts, std::string_view app = {}) {
    for (const std::string_view text : texts) {
        if (text.size() > max_text) {
            return fail(ErrorCode::invalid_argument, "A text is longer than 200 bytes.");
        }
    }
    if (app.size() > max_app) {
        return fail(ErrorCode::invalid_argument, "The program name is longer than 100 bytes.");
    }
    return {};
}

}  // namespace dc::venue::detail
