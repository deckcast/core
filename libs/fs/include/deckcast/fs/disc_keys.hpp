// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The keys of encrypted game discs (Wii, Wii U and PlayStation 3). DeckCast has no keys and does not search for them:
/// the user gives the keys. Do not write a key to a log or to an error message.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace dc::fs {

/// An AES-128 key.
using DiscKey = std::array<u8, 16>;

/// Reads a key of 32 hexadecimal digits, with an optional "0x" and spaces around it. Other text gives no key.
[[nodiscard]] std::optional<DiscKey> parse_disc_key(std::string_view text);

/// Reads the keys of a file. The file has the 16 bytes of one key, or text with one key on each line. A line can have a
/// name before the key ("name = key"), and a comment that starts with "#" or ";". It fails with not_found for a missing
/// file and with parse for a file without a key.
[[nodiscard]] Result<std::vector<DiscKey>> read_disc_keys(const std::filesystem::path& file);

/// Tells if this build can decrypt discs (it has OpenSSL).
[[nodiscard]] bool disc_decryption_available() noexcept;

}  // namespace dc::fs
