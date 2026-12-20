// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "checksum.hpp"

#include <array>

namespace dc::fs::detail {

namespace {

/// Makes the table of the reflected CRC-16 with polynomial A001h (8005h with the low bit first).
constexpr std::array<u16, 256> make_crc16_arc_table() noexcept {
    std::array<u16, 256> t{};
    for (u32 i = 0; i < 256; ++i) {
        u32 c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? (c >> 1U) ^ 0xA001U : c >> 1U;
        }
        t[i] = static_cast<u16>(c);
    }
    return t;
}

/// The table of the ARC CRC-16.
constexpr auto kCrc16ArcTable = make_crc16_arc_table();

}  // namespace

/// Adds the bytes one at a time with the table.
u16 crc16_arc(std::span<const u8> bytes, u16 crc) noexcept {
    for (const u8 b : bytes) {
        crc = static_cast<u16>((crc >> 8U) ^ kCrc16ArcTable[(crc ^ b) & 0xFFU]);
    }
    return crc;
}

}  // namespace dc::fs::detail
