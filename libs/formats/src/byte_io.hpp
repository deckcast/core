// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal helpers that read and write little-endian and big-endian values in byte buffers,
/// and read and write whole files.

#include <deckcast/base/result.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace dc::formats::detail {

/// Reads an unsigned little-endian integer of N bytes. The caller checks the bounds.
template <std::size_t N>
[[nodiscard]] std::uint64_t read_le(const std::byte* p) noexcept {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < N; ++i) {
        v |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(p[i])) << (8 * i);
    }
    return v;
}

/// Reads an unsigned big-endian integer of N bytes. The caller checks the bounds.
template <std::size_t N>
[[nodiscard]] std::uint64_t read_be(const std::byte* p) noexcept {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < N; ++i) {
        v = (v << 8) | std::to_integer<std::uint8_t>(p[i]);
    }
    return v;
}

/// Extends the sign of a value that has the given number of bits.
[[nodiscard]] inline std::int32_t sign_extend(std::uint64_t v, unsigned bits) noexcept {
    const std::uint64_t sign = std::uint64_t{1} << (bits - 1);
    const std::uint64_t masked = v & ((sign << 1) - 1);
    return static_cast<std::int32_t>(static_cast<std::int64_t>(masked ^ sign) - static_cast<std::int64_t>(sign));
}

/// Appends an unsigned little-endian integer of N bytes.
template <std::size_t N>
void write_le(std::vector<std::byte>& out, std::uint64_t v) {
    for (std::size_t i = 0; i < N; ++i) {
        out.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFU));
    }
}

/// Appends an unsigned big-endian integer of N bytes.
template <std::size_t N>
void write_be(std::vector<std::byte>& out, std::uint64_t v) {
    for (std::size_t i = N; i > 0; --i) {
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
[[nodiscard]] inline std::uint32_t float_bits(float f) noexcept {
    std::uint32_t v = 0;
    std::memcpy(&v, &f, sizeof v);
    return v;
}

/// Gives the float that has the bits.
[[nodiscard]] inline float bits_float(std::uint32_t v) noexcept {
    float f = 0.0F;
    std::memcpy(&f, &v, sizeof f);
    return f;
}

/// Gives the double that has the bits.
[[nodiscard]] inline double bits_double(std::uint64_t v) noexcept {
    double d = 0.0;
    std::memcpy(&d, &v, sizeof d);
    return d;
}

/// Gives the bits of a double as an integer.
[[nodiscard]] inline std::uint64_t double_bits(double d) noexcept {
    std::uint64_t v = 0;
    std::memcpy(&v, &d, sizeof v);
    return v;
}

/// Reads a whole file into memory.
[[nodiscard]] Result<std::vector<std::byte>> read_file(const std::filesystem::path& file);

/// Writes bytes to a file. It writes a temporary file first, then renames it, so a failure
/// does not leave a part-written file.
[[nodiscard]] Result<void> write_file(const std::filesystem::path& file, std::span<const std::byte> bytes);

}  // namespace dc::formats::detail
