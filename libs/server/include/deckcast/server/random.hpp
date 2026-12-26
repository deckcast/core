// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Random texts that nobody can guess, for tokens, sessions and the keys of phones.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <string>

namespace dc::server {

/// Gives random bytes as hexadecimal digits, two for each byte.
[[nodiscard]] Result<std::string> random_hex(usize bytes);

}  // namespace dc::server
