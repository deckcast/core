// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Secrets: a key that is slow to make from a short secret, for example a password or a pairing code, and random texts.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <string>
#include <string_view>

namespace dc::client {

/// The work of scrypt (RFC 7914). The default needs 32 MiB of memory and about 0.1 s.
struct SlowKeyCost {
    u32 log_n{15};  ///< The memory and the time double with each step.
    u32 r{8};       ///< The size of a block.
    u32 p{1};       ///< The number of times.
};

/// Makes a key with scrypt. The same secret and salt give the same key. Do not call it on the UI thread.
/// Gives ErrorCode::invalid_argument for an empty salt, or for a cost that needs more than 256 MiB.
[[nodiscard]] Result<std::array<u8, 32>> slow_key(std::string_view secret, std::string_view salt,
                                                  SlowKeyCost cost = {});

/// Compares two secret texts in a time that does not depend on their contents.
[[nodiscard]] bool same_secret(std::string_view a, std::string_view b) noexcept;

/// Gives random bytes as hexadecimal digits, for example for a token.
[[nodiscard]] Result<std::string> random_hex(usize bytes);

}  // namespace dc::client
