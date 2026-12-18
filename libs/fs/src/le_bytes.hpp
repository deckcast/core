// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads and writes of little-endian and big-endian integers in a byte buffer, for the readers and the writers of
/// on-disk structures (partition tables, boot sectors). Each function works on a raw pointer, which must point to
/// enough bytes.

#include <deckcast/base/types.hpp>

namespace dc::fs::detail {

/// Reads a little-endian u16.
[[nodiscard]] inline u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Reads a little-endian u32.
[[nodiscard]] inline u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U) | (static_cast<u32>(p[2]) << 16U) |
           (static_cast<u32>(p[3]) << 24U);
}

/// Reads a little-endian u64.
[[nodiscard]] inline u64 le64(const u8* p) noexcept {
    return static_cast<u64>(le32(p)) | (static_cast<u64>(le32(p + 4)) << 32U);
}

/// Reads a big-endian u16.
[[nodiscard]] inline u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8U) | p[1]);
}

/// Reads a big-endian u32.
[[nodiscard]] inline u32 be32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24U) | (static_cast<u32>(p[1]) << 16U) | (static_cast<u32>(p[2]) << 8U) |
           static_cast<u32>(p[3]);
}

/// Reads a big-endian u64.
[[nodiscard]] inline u64 be64(const u8* p) noexcept {
    return (static_cast<u64>(be32(p)) << 32U) | be32(p + 4);
}

/// Writes a little-endian u16.
inline void put_le16(u8* p, u16 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian u32.
inline void put_le32(u8* p, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8U * static_cast<u32>(i)));
    }
}

/// Writes a little-endian u64.
inline void put_le64(u8* p, u64 v) noexcept {
    put_le32(p, static_cast<u32>(v));
    put_le32(p + 4, static_cast<u32>(v >> 32U));
}

/// Writes a big-endian u16.
inline void put_be16(u8* p, u16 v) noexcept {
    p[0] = static_cast<u8>(v >> 8U);
    p[1] = static_cast<u8>(v);
}

/// Writes a big-endian u32.
inline void put_be32(u8* p, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(v >> (8U * static_cast<u32>(3 - i)));
    }
}

/// Writes a big-endian u64.
inline void put_be64(u8* p, u64 v) noexcept {
    put_be32(p, static_cast<u32>(v >> 32U));
    put_be32(p + 4, static_cast<u32>(v));
}

}  // namespace dc::fs::detail
