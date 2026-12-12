// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SHA-256 (FIPS 180-4), to check the downloaded model files.

#include <deckcast/base/types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace dc::stems::detail {

/// Calculates SHA-256 of data that comes in parts.
class Sha256 {
public:
    /// Starts a new hash.
    Sha256() noexcept;

    /// Adds data to the hash.
    void add(std::span<const std::byte> data) noexcept;

    /// Gives the hash in lowercase hexadecimal. Call it once, after the last add().
    [[nodiscard]] std::string finish_hex();

private:
    /// Processes one block of 64 bytes.
    void block(const u8* data) noexcept;

    std::array<u32, 8> state_{};
    std::array<u8, 64> buffer_{};
    usize buffered_{0};
    u64 total_{0};
};

}  // namespace dc::stems::detail
