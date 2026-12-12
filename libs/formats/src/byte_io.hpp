// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal helpers that read and write little-endian and big-endian values in byte buffers,
/// and read and write whole files.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace dc::formats::detail {

/// Reads an unsigned little-endian integer of N bytes. The caller checks the bounds.
template <usize N>
[[nodiscard]] u64 read_le(const std::byte* p) noexcept {
    u64 v = 0;
    for (usize i = 0; i < N; ++i) {
        v |= static_cast<u64>(std::to_integer<u8>(p[i])) << (8 * i);
    }
    return v;
}

/// Reads an unsigned big-endian integer of N bytes. The caller checks the bounds.
template <usize N>
[[nodiscard]] u64 read_be(const std::byte* p) noexcept {
    u64 v = 0;
    for (usize i = 0; i < N; ++i) {
        v = (v << 8) | std::to_integer<u8>(p[i]);
    }
    return v;
}

/// Extends the sign of a value that has the given number of bits.
[[nodiscard]] inline s32 sign_extend(u64 v, unsigned bits) noexcept {
    const u64 sign = u64{1} << (bits - 1);
    const u64 masked = v & ((sign << 1) - 1);
    return static_cast<s32>(static_cast<s64>(masked ^ sign) - static_cast<s64>(sign));
}

/// Appends an unsigned little-endian integer of N bytes.
template <usize N>
void write_le(std::vector<std::byte>& out, u64 v) {
    for (usize i = 0; i < N; ++i) {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFU));
    }
}

/// Appends an unsigned big-endian integer of N bytes.
template <usize N>
void write_be(std::vector<std::byte>& out, u64 v) {
    for (usize i = N; i > 0; --i) {
        out.push_back(static_cast<std::byte>((v >> (8 * (i - 1))) & 0xFFU));
    }
}

/// Appends the bytes of a four-character code.
inline void write_fourcc(std::vector<std::byte>& out, std::string_view code) {
    for (const char c : code.substr(0, 4)) {
        out.push_back(static_cast<std::byte>(c));
    }
}

/// Tells if the four bytes at p are the four-character code.
[[nodiscard]] inline bool is_fourcc(const std::byte* p, std::string_view code) noexcept {
    return code.size() == 4 && std::memcmp(p, code.data(), 4) == 0;
}

/// Gives the bits of a float as an integer.
[[nodiscard]] inline u32 float_bits(f32 f) noexcept {
    u32 v = 0;
    std::memcpy(&v, &f, sizeof v);
    return v;
}

/// Gives the float that has the bits.
[[nodiscard]] inline f32 bits_float(u32 v) noexcept {
    f32 f = 0.0F;
    std::memcpy(&f, &v, sizeof f);
    return f;
}

/// Gives the double that has the bits.
[[nodiscard]] inline f64 bits_double(u64 v) noexcept {
    f64 d = 0.0;
    std::memcpy(&d, &v, sizeof d);
    return d;
}

/// Gives the bits of a double as an integer.
[[nodiscard]] inline u64 double_bits(f64 d) noexcept {
    u64 v = 0;
    std::memcpy(&v, &d, sizeof v);
    return v;
}

/// Reads a whole file into memory.
[[nodiscard]] Result<std::vector<std::byte>> read_file(const std::filesystem::path& file);

/// Writes bytes to a file. It writes a temporary file first, then renames it, so a failure
/// does not leave a part-written file.
[[nodiscard]] Result<void> write_file(const std::filesystem::path& file, std::span<const std::byte> bytes);

}  // namespace dc::formats::detail
