// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/hash.hpp>

#include <deckcast/base/byte_order.hpp>

#include <array>

namespace dc {

namespace {

/// The shift amounts of the 64 MD5 steps (RFC 1321, section 3.4).
constexpr std::array<u32, 64> md5_shift = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                           5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                           4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                           6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

/// The additive constants of the 64 MD5 steps: floor(abs(sin(i + 1)) * 2^32).
constexpr std::array<u32, 64> md5_k = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};

/// Rotates a 32-bit value to the left.
constexpr u32 rotate_left(u32 value, u32 count) noexcept {
    return (value << count) | (value >> (32U - count));
}

}  // namespace

/// Processes one block of 64 bytes.
void Md5::block(const u8* data) noexcept {
    std::array<u32, 16> m{};
    for (usize i = 0; i < 16; ++i) {
        m[i] = endian::le32(data + i * 4);
    }
    u32 a = state_[0];
    u32 b = state_[1];
    u32 c = state_[2];
    u32 d = state_[3];
    for (u32 i = 0; i < 64; ++i) {
        u32 f = 0;
        u32 g = 0;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (5U * i + 1U) % 16U;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3U * i + 5U) % 16U;
        } else {
            f = c ^ (b | ~d);
            g = (7U * i) % 16U;
        }
        const u32 next = d;
        d = c;
        c = b;
        b = b + rotate_left(a + f + md5_k[i] + m[g], md5_shift[i]);
        a = next;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
}

/// Adds the padding with the 64-bit length (little-endian), then gives the state little-endian (RFC 1321, sections
/// 3.1 to 3.5).
Md5Digest Md5::finish() noexcept {
    pad();
    Md5Digest out{};
    for (usize i = 0; i < 4; ++i) {
        endian::put_le32(out.data() + 4 * i, state_[i]);
    }
    return out;
}

}  // namespace dc
