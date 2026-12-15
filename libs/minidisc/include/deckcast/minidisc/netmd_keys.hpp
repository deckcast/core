// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The keys of the NetMD download. They are not in the source tree. The build reads them from the
/// key file that DC_NETMD_KEY_FILE names (CI gets the file from the NETMD_KEYS secret). A build
/// without the key file has no keys, and the NetMD download is not available in it.

#include <deckcast/base/types.hpp>

#include <span>
#include <string_view>

namespace dc::minidisc {

/// Gives the bytes of a key, or an empty span when the build has no key with this name.
[[nodiscard]] std::span<const u8> netmd_key(std::string_view name) noexcept;

}  // namespace dc::minidisc
