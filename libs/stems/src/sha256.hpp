// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// SHA-256 (FIPS 180-4), to check the downloaded model files.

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
    void block(const std::uint8_t* data) noexcept;

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t buffered_{0};
    std::uint64_t total_{0};
};

}  // namespace dc::stems::detail
