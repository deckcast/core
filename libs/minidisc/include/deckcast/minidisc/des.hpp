// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DES (FIPS 46-3) and the DES retail MAC (ISO/IEC 9797-1, MAC algorithm 3). The NetMD download
/// uses them. DES is not a safe cipher for new designs; use it only for NetMD.

#include <deckcast/base/types.hpp>

#include <array>
#include <span>

namespace dc::minidisc {

/// One DES block or key: 8 bytes.
using DesBlock = std::array<u8, 8>;

/// A DES key with its 16 round keys.
class Des {
public:
    /// Makes the round keys of an 8-byte key. The parity bits are ignored.
    explicit Des(std::span<const u8, 8> key) noexcept;

    /// Encrypts one block.
    [[nodiscard]] DesBlock encrypt(std::span<const u8, 8> block) const noexcept;

    /// Decrypts one block.
    [[nodiscard]] DesBlock decrypt(std::span<const u8, 8> block) const noexcept;

    /// Encrypts data in CBC mode in place. The size of data must be a multiple of 8.
    /// iv is the start value, and it gets the last cipher block, so that a next call continues the chain.
    void encrypt_cbc(std::span<u8> data, DesBlock& iv) const noexcept;

    /// Decrypts data in CBC mode in place. The size of data must be a multiple of 8.
    /// iv is the start value, and it gets the last cipher block of the input.
    void decrypt_cbc(std::span<u8> data, DesBlock& iv) const noexcept;

private:
    /// Runs the 16 rounds on a block, with the round keys in order (encrypt) or reversed (decrypt).
    [[nodiscard]] DesBlock crypt(std::span<const u8, 8> block, bool decrypt) const noexcept;

    std::array<u64, 16> round_keys_{};  ///< The 48-bit round keys, in 8 groups of 6 bits.
};

/// Calculates the DES retail MAC (ISO/IEC 9797-1, MAC algorithm 3, padding method 1) of data with
/// a 16-byte key: DES-CBC with the first half of the key and a zero IV over all blocks, then the last
/// block is decrypted with the second half and encrypted with the first half. Data that is not a
/// multiple of 8 bytes is padded with zero bytes. iv is the start value of the chain.
[[nodiscard]] DesBlock retail_mac(std::span<const u8, 16> key, std::span<const u8> data,
                                  const DesBlock& iv = {}) noexcept;

}  // namespace dc::minidisc
