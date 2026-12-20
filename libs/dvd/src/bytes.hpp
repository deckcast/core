// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Big-endian reads and writes and the MPEG clock fields that the DVD-Video files use. Internal to dc_dvd.

#include <deckcast/base/types.hpp>

#include <vector>

namespace dc::dvd::detail {

/// Writes a 16-bit value, high byte first.
inline void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 8);
    p[1] = static_cast<u8>(v);
}

/// Writes a 32-bit value, high byte first.
inline void put32(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 24);
    p[1] = static_cast<u8>(v >> 16);
    p[2] = static_cast<u8>(v >> 8);
    p[3] = static_cast<u8>(v);
}

/// Reads a 16-bit value, high byte first.
[[nodiscard]] inline u32 get16(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 8) | p[1];
}

/// Reads a 32-bit value, high byte first.
[[nodiscard]] inline u32 get32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3];
}

/// Reads the 33-bit SCR base of an MPEG-2 pack header (the 6 bytes after 00 00 01 BA).
[[nodiscard]] inline s64 get_scr(const u8* p) noexcept {
    const u64 v = (static_cast<u64>(p[0] & 0x38) << 27) | (static_cast<u64>(p[0] & 0x03) << 28) |
                  (static_cast<u64>(p[1]) << 20) | (static_cast<u64>(p[2] & 0xf8) << 12) |
                  (static_cast<u64>(p[2] & 0x03) << 13) | (static_cast<u64>(p[3]) << 5) | (static_cast<u64>(p[4]) >> 3);
    return static_cast<s64>(v);
}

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

/// Writes a BCD time hh:mm:ss:ff of a number of frames, with the frame rate bits (11: 30 fps, 01: 25 fps).
inline void put_bcd_time(u8* p, s64 frames, bool ntsc) noexcept {
    const s64 rate = ntsc ? 30 : 25;
    const s64 f = frames % rate;
    const s64 total = frames / rate;
    const s64 s = total % 60;
    const s64 m = (total / 60) % 60;
    const s64 h = (total / 3600) % 100;
    /// Gives two decimal digits in BCD.
    auto bcd = [](s64 v) { return static_cast<u8>(((v / 10) << 4) | (v % 10)); };
    p[0] = bcd(h);
    p[1] = bcd(m);
    p[2] = bcd(s);
    p[3] = static_cast<u8>((ntsc ? 0xc0 : 0x40) | bcd(f));
}

/// Appends a 16-bit value to a byte list.
inline void append16(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}

/// Appends a 32-bit value to a byte list.
inline void append32(std::vector<u8>& out, u32 v) {
    append16(out, v >> 16);
    append16(out, v & 0xffff);
}

}  // namespace dc::dvd::detail
