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

/// Fills the block buffer and processes each full block.
void Sha1::update(std::span<const u8> data) noexcept {
    usize used = static_cast<usize>(length_ % 64);
    length_ += data.size();
    usize at = 0;
    if (used > 0) {
        const usize n = std::min(data.size(), 64 - used);
        std::memcpy(buffer_.data() + used, data.data(), n);
        at = n;
        used += n;
        if (used < 64) {
            return;
        }
        sha1_block(state_, buffer_.data());
    }
    for (; at + 64 <= data.size(); at += 64) {
        sha1_block(state_, data.data() + at);
    }
    if (at < data.size()) {
        std::memcpy(buffer_.data(), data.data() + at, data.size() - at);
    }
}

/// Adds the bytes of the text.
void Sha1::update(std::string_view data) noexcept {
    update(std::span<const u8>(reinterpret_cast<const u8*>(data.data()), data.size()));
}

/// Adds 0x80, zeros and the length in bits (big-endian), then gives the state as bytes.
Sha1Digest Sha1::finish() noexcept {
    const u64 bits = length_ * 8U;
    const usize used = static_cast<usize>(length_ % 64);
    std::array<u8, 128> tail{};
    tail[0] = 0x80;
    const usize pad = used < 56 ? 56 - used : 120 - used;
    for (usize i = 0; i < 8; ++i) {
        tail[pad + 7 - i] = static_cast<u8>(bits >> (8U * i));
    }
    const u64 length = length_;
    update(std::span<const u8>(tail.data(), pad + 8));
    length_ = length;
    Sha1Digest out{};
    for (usize i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<u8>(state_[i] >> 24U);
        out[i * 4 + 1] = static_cast<u8>(state_[i] >> 16U);
        out[i * 4 + 2] = static_cast<u8>(state_[i] >> 8U);
        out[i * 4 + 3] = static_cast<u8>(state_[i]);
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
