// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The 33-bit time stamps (PTS and DTS, 90 kHz) of MPEG program streams. A time stamp has 5 bytes: a 4-bit prefix, the
/// 33 bits in three parts, and a marker bit after each part (ISO/IEC 11172-1 and 13818-1).

#include <deckcast/base/types.hpp>

namespace dc::mpeg {

/// The clock of the time stamps: 90000 ticks for each second.
inline constexpr s64 kTicksPerSecond = 90000;

/// Reads a 33-bit PTS or DTS (5 bytes with marker bits).
[[nodiscard]] inline s64 get_pts(const u8* p) noexcept {
    const u64 v = (static_cast<u64>(p[0] & 0x0e) << 29) | (static_cast<u64>(p[1]) << 22) |
                  (static_cast<u64>(p[2] & 0xfe) << 14) | (static_cast<u64>(p[3]) << 7) | (static_cast<u64>(p[4]) >> 1);
    return static_cast<s64>(v);
}

/// Writes a 33-bit PTS with the prefix bits (0010 for a PTS alone).
inline void put_pts(u8* p, s64 pts, u8 prefix = 0x2) noexcept {
    const u64 v = static_cast<u64>(pts) & 0x1ffffffffULL;
    p[0] = static_cast<u8>((static_cast<u64>(prefix) << 4) | ((v >> 29) & 0x0e) | 1);
    p[1] = static_cast<u8>(v >> 22);
    p[2] = static_cast<u8>(((v >> 14) & 0xfe) | 1);
    p[3] = static_cast<u8>(v >> 7);
    p[4] = static_cast<u8>(((v << 1) & 0xfe) | 1);
}

}  // namespace dc::mpeg
