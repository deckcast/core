// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Small writers of the big-endian fields of the SACD structures, for the source files of dc_sacd.

#include <deckcast/base/types.hpp>
#include <deckcast/sacd/project.hpp>

#include <cstring>

namespace dc::sacd {

/// The size of a sector of the structures.
inline constexpr usize kSectorBytes = 2048;

/// Writes a 16-bit big-endian value.
inline void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 8U);
    p[1] = static_cast<u8>(v);
}

/// Writes a 24-bit big-endian value.
inline void put24(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 16U);
    put16(p + 1, v);
}

/// Writes a 32-bit big-endian value.
inline void put32(u8* p, u32 v) noexcept {
    put16(p, v >> 16U);
    put16(p + 2, v);
}

/// Writes a time code of 3 bytes: minutes, seconds and frames. The longest area (255:59:74) fits in it.
inline void put_time(u8* p, u64 frame) noexcept {
    const u64 seconds = frame / kFramesPerSecond;
    p[0] = static_cast<u8>(seconds / 60U);
    p[1] = static_cast<u8>(seconds % 60U);
    p[2] = static_cast<u8>(frame % kFramesPerSecond);
}

/// Writes a signature of 8 characters.
inline void put_signature(u8* p, const char* sig) noexcept {
    std::memcpy(p, sig, 8);
}

/// Gives the sectors that a number of bytes needs.
constexpr usize sectors_for(usize bytes) noexcept {
    return (bytes + kSectorBytes - 1) / kSectorBytes;
}

}  // namespace dc::sacd
