// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <cstring>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/types.hpp>

namespace dc {

namespace {

/// Rotates a 32-bit value to the left.
constexpr u32 rotl(u32 x, unsigned n) noexcept {
    return (x << n) | (x >> (32U - n));
}

/// Processes one 64-byte block into the hash state.
void sha1_block(std::array<u32, 5>& h, const u8* block) noexcept {
    std::array<u32, 80> w{};
    for (usize i = 0; i < 16; ++i) {
        w[i] = (u32{block[i * 4]} << 24U) | (u32{block[i * 4 + 1]} << 16U) | (u32{block[i * 4 + 2]} << 8U) |
               u32{block[i * 4 + 3]};
    }
    for (usize i = 16; i < 80; ++i) {
        w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    u32 a = h[0];
    u32 b = h[1];
    u32 c = h[2];
    u32 d = h[3];
    u32 e = h[4];
    for (usize i = 0; i < 80; ++i) {
        u32 f = 0;
        u32 k = 0;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999U;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }
        const u32 t = rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl(b, 30);
        b = a;
        a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

}  // namespace

/// Calculates the SHA-1 digest of bytes.
Sha1Digest sha1(std::string_view data) noexcept {
    std::array<u32, 5> h{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
    const auto* bytes = reinterpret_cast<const u8*>(data.data());
    usize full = data.size() / 64 * 64;
    for (usize i = 0; i < full; i += 64) {
        sha1_block(h, bytes + i);
    }
    // The last blocks: the remaining bytes, 0x80, zeros, and the length in bits (big-endian).
    std::array<u8, 128> tail{};
    const usize rest = data.size() - full;
    if (rest > 0) {
        std::memcpy(tail.data(), bytes + full, rest);
    }
    tail[rest] = 0x80;
    const usize tail_size = rest < 56 ? 64 : 128;
    const u64 bits = static_cast<u64>(data.size()) * 8U;
    for (usize i = 0; i < 8; ++i) {
        tail[tail_size - 1 - i] = static_cast<u8>(bits >> (8U * i));
    }
    for (usize i = 0; i < tail_size; i += 64) {
        sha1_block(h, tail.data() + i);
    }
    Sha1Digest out{};
    for (usize i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<u8>(h[i] >> 24U);
        out[i * 4 + 1] = static_cast<u8>(h[i] >> 16U);
        out[i * 4 + 2] = static_cast<u8>(h[i] >> 8U);
        out[i * 4 + 3] = static_cast<u8>(h[i]);
    }
    return out;
}

}  // namespace dc
