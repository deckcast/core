// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The checksums of exFAT that the reader, the resize and the editor share, from the exFAT file system
/// specification that Microsoft published in 2019.

#include <deckcast/base/types.hpp>

#include <span>
#include <vector>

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

/// Adds one byte to an exFAT 32-bit checksum (the boot region and the up-case table): the checksum rotated right by
/// one bit, plus the byte.
[[nodiscard]] constexpr u32 exfat_sum32_step(u32 sum, u8 byte) noexcept {
    return ((sum & 1U) != 0 ? 0x80000000U : 0U) + (sum >> 1U) + byte;
}

/// Expands a stored up-case table of an exFAT volume to 65536 entries. The table is a list of little-endian UTF-16
/// units; FFFFh followed by a count stands for that many code points that map to themselves. Code points that the
/// table does not reach map to themselves.
[[nodiscard]] inline std::vector<u16> exfat_expand_upcase(std::span<const u8> table) {
    std::vector<u16> upper(65536);
    for (u32 i = 0; i < 65536; ++i) {
        upper[i] = static_cast<u16>(i);
    }
    u32 code = 0;
    for (usize i = 0; i + 1 < table.size() && code < 65536; i += 2) {
        const u16 v = static_cast<u16>(table[i] | (table[i + 1] << 8U));
        if (v == 0xFFFF && i + 3 < table.size()) {
            i += 2;
            code += static_cast<u32>(table[i] | (table[i + 1] << 8U));
            continue;
        }
        upper[code++] = v;
    }
    return upper;
}

}  // namespace dc::fs::detail
