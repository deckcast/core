// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The checksums of exFAT that the reader, the resize and the editor share, from the exFAT file system
/// specification that Microsoft published in 2019.

#include <deckcast/base/types.hpp>

#include <span>

namespace dc::fs::detail {

/// Adds one byte to an exFAT 16-bit checksum: the checksum rotated right by one bit, plus the byte.
[[nodiscard]] constexpr u16 exfat_sum_step(u16 sum, u8 byte) noexcept {
    return static_cast<u16>(((sum & 1U) != 0 ? 0x8000U : 0U) + (sum >> 1U) + byte);
}

/// Gives the checksum of an entry set: each byte, except bytes 2 and 3 of the File entry (where the checksum is).
[[nodiscard]] constexpr u16 exfat_set_checksum(std::span<const u8> set) noexcept {
    u16 sum = 0;
    for (usize i = 0; i < set.size(); ++i) {
        if (i != 2 && i != 3) {
            sum = exfat_sum_step(sum, set[i]);
        }
    }
    return sum;
}

}  // namespace dc::fs::detail
