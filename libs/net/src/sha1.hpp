// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SHA-1 (FIPS 180-4) and Base64 (RFC 4648), for the MusicBrainz disc ID. SHA-1 is not used for security.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace dc::net::detail {

/// Calculates the SHA-1 digest of bytes.
[[nodiscard]] std::array<std::uint8_t, 20> sha1(std::string_view data);

/// Encodes bytes as Base64 with the standard alphabet and "=" padding.
[[nodiscard]] std::string base64(const std::uint8_t* data, std::size_t size);

}  // namespace dc::net::detail
