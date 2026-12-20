// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <algorithm>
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
        w[i] = endian::be32(block + i * 4);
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

/// Processes one block of 64 bytes.
void Sha1::block(const u8* data) noexcept {
    sha1_block(state_, data);
}

/// Adds the padding, then gives the state big-endian.
Sha1Digest Sha1::finish() noexcept {
    pad();
    Sha1Digest out{};
    for (usize i = 0; i < 5; ++i) {
        endian::put_be32(out.data() + 4 * i, state_[i]);
    }
    return out;
}

/// Calculates the SHA-1 digest of bytes.
Sha1Digest sha1(std::string_view data) noexcept {
    Sha1 digest;
    digest.update(data);
    return digest.finish();
}

}  // namespace dc
