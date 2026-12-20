// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads and writes of little-endian and big-endian integers in a byte buffer, for the readers and the writers of
/// on-disk structures. This file is the only place in the library for these helpers: a reader or a writer must not
/// make its own copy. Each function works on a raw pointer, which must point to enough bytes. The compilers change
/// each fixed-width read and write into one load or store (with a byte swap where necessary).

#include <deckcast/base/types.hpp>

#include <vector>

namespace dc::fs::detail {

/// Reads a little-endian u16.
[[nodiscard]] inline u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Reads a little-endian 24-bit value.
[[nodiscard]] inline u32 le24(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U) | (static_cast<u32>(p[2]) << 16U);
}

/// Reads a little-endian u32.
[[nodiscard]] inline u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U) | (static_cast<u32>(p[2]) << 16U) |
           (static_cast<u32>(p[3]) << 24U);
}

/// Reads a little-endian s32.
[[nodiscard]] inline s32 les32(const u8* p) noexcept {
    return static_cast<s32>(le32(p));
}

/// Reads a little-endian u64.
[[nodiscard]] inline u64 le64(const u8* p) noexcept {
    return static_cast<u64>(le32(p)) | (static_cast<u64>(le32(p + 4)) << 32U);
}

/// Reads a big-endian u16.
[[nodiscard]] inline u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8U) | p[1]);
}

/// Reads a big-endian 24-bit value.
[[nodiscard]] inline u32 be24(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 16U) | (static_cast<u32>(p[1]) << 8U) | static_cast<u32>(p[2]);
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

/// Reads a little-endian value of n bytes (n is 0 to 8).
[[nodiscard]] inline u64 get_le(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = n; i > 0; --i) {
        v = (v << 8U) | p[i - 1];
    }
    return v;
}

/// Reads a big-endian value of n bytes (n is 0 to 8).
[[nodiscard]] inline u64 get_be(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Writes the low 16 bits of a value, little-endian.
inline void put_le16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian u32.
inline void put_le32(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
    p[2] = static_cast<u8>(v >> 16U);
    p[3] = static_cast<u8>(v >> 24U);
}

/// Writes a little-endian u64.
inline void put_le64(u8* p, u64 v) noexcept {
    put_le32(p, static_cast<u32>(v));
    put_le32(p + 4, static_cast<u32>(v >> 32U));
}

/// Writes the low 16 bits of a value, big-endian.
inline void put_be16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 8U);
    p[1] = static_cast<u8>(v);
}

/// Writes a big-endian u32.
inline void put_be32(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v >> 24U);
    p[1] = static_cast<u8>(v >> 16U);
    p[2] = static_cast<u8>(v >> 8U);
    p[3] = static_cast<u8>(v);
}

/// Writes a big-endian u64.
inline void put_be64(u8* p, u64 v) noexcept {
    put_be32(p, static_cast<u32>(v >> 32U));
    put_be32(p + 4, static_cast<u32>(v));
}

/// Writes the low n bytes of a value, little-endian (n is 0 to 8).
inline void put_le(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[i] = static_cast<u8>(v >> (8U * i));
    }
}

/// Writes the low n bytes of a value, big-endian (n is 0 to 8).
inline void put_be(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[n - 1 - i] = static_cast<u8>(v >> (8U * i));
    }
}

/// Adds the low n bytes of a value, little-endian, at the end of a buffer (n is 0 to 8).
inline void append_le(std::vector<u8>& out, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(v >> (8U * i)));
    }
}

/// Adds the low n bytes of a value, big-endian, at the end of a buffer (n is 0 to 8).
inline void append_be(std::vector<u8>& out, u64 v, usize n) {
    for (usize i = n; i > 0; --i) {
        out.push_back(static_cast<u8>(v >> (8U * (i - 1))));
    }
}

}  // namespace dc::fs::detail
