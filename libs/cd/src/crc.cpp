// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace dc::cd {

namespace {

/// Makes the table of the reflected CRC-32 for one byte at a time.
constexpr std::array<std::uint32_t, 256> make_crc32_table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
        }
        table[i] = c;
    }
    return table;
}

/// Makes the table of the CRC-16 (polynomial 1021h) for one byte at a time.
constexpr std::array<std::uint16_t, 256> make_crc16_table() noexcept {
    std::array<std::uint16_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i << 8U;
        for (int k = 0; k < 8; ++k) {
            c = (c & 0x8000U) != 0 ? (c << 1U) ^ 0x1021U : c << 1U;
        }
        table[i] = static_cast<std::uint16_t>(c);
    }
    return table;
}

constexpr auto crc32_table = make_crc32_table();
constexpr auto crc16_table = make_crc16_table();

}  // namespace

/// Adds bytes to the checksum.
void Crc32::update(std::span<const std::uint8_t> data) noexcept {
    std::uint32_t c = state_;
    for (const std::uint8_t b : data) {
        c = crc32_table[(c ^ b) & 0xFFU] ^ (c >> 8U);
    }
    state_ = c;
}

/// Adds the samples that are not zero.
void Crc32SkipZero::update(std::span<const std::uint8_t> data) noexcept {
    for (std::size_t i = 0; i + 1 < data.size(); i += 2) {
        if (data[i] != 0 || data[i + 1] != 0) {
            crc_.update(data.subspan(i, 2));
        }
    }
}

/// Calculates the CRC-16 of the Q sub-channel and CD-TEXT packs.
std::uint16_t crc16_ccitt(std::span<const std::uint8_t> data) noexcept {
    std::uint32_t c = 0;
    for (const std::uint8_t b : data) {
        c = (c << 8U) ^ crc16_table[((c >> 8U) ^ b) & 0xFFU];
    }
    return static_cast<std::uint16_t>(c);
}

namespace {

/// The shift amounts of the 64 MD5 steps (RFC 1321, section 3.4).
constexpr std::array<std::uint32_t, 64> md5_shift = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                                     5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                                     4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                                     6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

/// The additive constants of the 64 MD5 steps: floor(abs(sin(i + 1)) * 2^32).
constexpr std::array<std::uint32_t, 64> md5_k = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};

/// Rotates a 32-bit value to the left.
constexpr std::uint32_t rotate_left(std::uint32_t value, std::uint32_t count) noexcept {
    return (value << count) | (value >> (32U - count));
}

}  // namespace

/// Processes one block of 64 bytes.
void Md5::block(const std::uint8_t* data) noexcept {
    std::array<std::uint32_t, 16> m{};
    for (std::size_t i = 0; i < 16; ++i) {
        m[i] = std::uint32_t{data[i * 4]} | (std::uint32_t{data[i * 4 + 1]} << 8U) |
               (std::uint32_t{data[i * 4 + 2]} << 16U) | (std::uint32_t{data[i * 4 + 3]} << 24U);
    }
    std::uint32_t a = state_[0];
    std::uint32_t b = state_[1];
    std::uint32_t c = state_[2];
    std::uint32_t d = state_[3];
    for (std::uint32_t i = 0; i < 64; ++i) {
        std::uint32_t f = 0;
        std::uint32_t g = 0;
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
        const std::uint32_t next = d;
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

/// Adds bytes to the digest.
void Md5::update(std::span<const std::uint8_t> data) noexcept {
    std::size_t used = static_cast<std::size_t>(length_ % 64U);
    length_ += data.size();
    std::size_t pos = 0;
    if (used > 0) {
        const std::size_t take = std::min(data.size(), 64 - used);
        std::memcpy(buffer_.data() + used, data.data(), take);
        pos = take;
        used += take;
        if (used < 64) {
            return;
        }
        block(buffer_.data());
    }
    for (; pos + 64 <= data.size(); pos += 64) {
        block(data.data() + pos);
    }
    if (pos < data.size()) {
        std::memcpy(buffer_.data(), data.data() + pos, data.size() - pos);
    }
}

/// Ends the digest and gives its 16 bytes.
std::array<std::uint8_t, 16> Md5::finish() noexcept {
    const std::uint64_t bits = length_ * 8U;
    const std::size_t used = static_cast<std::size_t>(length_ % 64U);
    const std::size_t pad = used < 56 ? 56 - used : 120 - used;
    std::array<std::uint8_t, 72> tail{};
    tail[0] = 0x80;
    for (std::size_t i = 0; i < 8; ++i) {
        tail[pad + i] = static_cast<std::uint8_t>(bits >> (8U * i));
    }
    update(std::span<const std::uint8_t>(tail.data(), pad + 8));
    std::array<std::uint8_t, 16> out{};
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t k = 0; k < 4; ++k) {
            out[i * 4 + k] = static_cast<std::uint8_t>(state_[i] >> (8U * k));
        }
    }
    return out;
}

/// Ends the digest and gives it as hexadecimal digits.
std::string Md5::finish_hex() {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t b : finish()) {
        out += digits[b >> 4U];
        out += digits[b & 0x0FU];
    }
    return out;
}

}  // namespace dc::cd
