// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Makes Akai S900 and S1000 sample files for the tests and the benchmarks, in the layout that akai_sample.hpp
/// describes.

#include <deckcast/base/types.hpp>

#include <string>
#include <vector>

namespace dc::formats::test {

/// Writes a value of n bytes, least significant byte first.
inline void akai_put(std::vector<u8>& b, usize at, u32 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Makes an S900 sample file from 12-bit values (an even count). mode is 'O', 'L' or 'A'.
inline std::vector<u8> make_s900_sample(const std::string& name, const std::vector<s32>& values, u32 rate, char mode,
                                        u32 end, u32 loop_length) {
    const usize n = values.size();
    const usize h = n / 2;
    std::vector<u8> f(60 + n * 3 / 2, 0);
    for (usize i = 0; i < 10 && i < name.size(); ++i) {
        f[i] = static_cast<u8>(name[i]);
    }
    akai_put(f, 0x10, static_cast<u32>(n), 4);
    akai_put(f, 0x14, rate, 2);
    akai_put(f, 0x16, 960, 2);
    f[0x1A] = static_cast<u8>(mode);
    akai_put(f, 0x1C, end, 4);
    akai_put(f, 0x24, loop_length, 4);
    u8* p = f.data() + 60;
    for (usize i = 0; i < h; ++i) {
        const auto a = static_cast<u32>(values[i]) & 0xFFFU;
        const auto b = static_cast<u32>(values[h + i]) & 0xFFFU;
        p[2 * i + 1] = static_cast<u8>(a >> 4U);
        p[2 * i] = static_cast<u8>(((a & 15U) << 4U) | (b & 15U));
        p[2 * h + i] = static_cast<u8>(b >> 4U);
    }
    return f;
}

/// Gives the Akai code of a capital letter, a digit or a space.
inline u8 akai_char(char c) {
    if (c >= '0' && c <= '9') {
        return static_cast<u8>(c - '0');
    }
    return c >= 'A' && c <= 'Z' ? static_cast<u8>(11 + c - 'A') : u8{10};
}

/// Makes an S1000 sample file (or an S3000 file, with a header of 192 bytes) from 16-bit values, with one loop when
/// loop_length is not 0.
inline std::vector<u8> make_s1000_sample(const std::string& name, const std::vector<s16>& values, u32 rate, u8 key,
                                         u32 loop_at, u32 loop_length, bool s3000 = false) {
    const usize n = values.size();
    const usize header = s3000 ? 192 : 150;
    std::vector<u8> f(header + n * 2, 0);
    f[0] = 3;
    f[2] = key;
    for (usize i = 0; i < 12; ++i) {
        f[3 + i] = akai_char(i < name.size() ? name[i] : ' ');
    }
    f[16] = loop_length == 0 ? 0 : 1;
    akai_put(f, 26, static_cast<u32>(n), 4);
    akai_put(f, 34, static_cast<u32>(n), 4);
    akai_put(f, 38, loop_at, 4);
    akai_put(f, 44, loop_length, 4);
    akai_put(f, 138, rate, 2);
    for (usize i = 0; i < n; ++i) {
        akai_put(f, header + 2 * i, static_cast<u16>(values[i]), 2);
    }
    return f;
}

}  // namespace dc::formats::test
