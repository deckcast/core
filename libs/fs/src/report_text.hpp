// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Text helpers that the forensic report and the MBR viewer share: hexadecimal text and JSON strings.

#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>

namespace dc::fs::detail {

/// Gives upper case hexadecimal text of a value with a width.
[[nodiscard]] std::string hex(u64 v, int width);

/// Gives upper case hexadecimal text of bytes.
[[nodiscard]] std::string hex_bytes(std::span<const u8> b);

/// Escapes text for a JSON string and adds the quotes.
[[nodiscard]] std::string json_text(std::string_view text);

}  // namespace dc::fs::detail
