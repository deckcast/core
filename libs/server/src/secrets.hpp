// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The random texts of the tokens and the sessions, and the time of their last use.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <string>
#include <string_view>

namespace dc::server::detail {

/// The last use changes at most once in this time, so that a busy program does not write for each request.
inline constexpr s64 last_use_step_ms = 60000;

/// Gives the time in ms since 1970.
[[nodiscard]] s64 now_ms() noexcept;

/// Gives random bytes as hexadecimal digits.
[[nodiscard]] Result<std::string> random_hex(usize bytes);

/// Reads the value of the header "Authorization: Bearer <value>". A different scheme gives an empty text.
[[nodiscard]] std::string_view bearer(std::string_view header) noexcept;

}  // namespace dc::server::detail
