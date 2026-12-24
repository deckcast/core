// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>

namespace dc {

namespace {

/// The round constants of SHA-256.
constexpr std::array<u32, 64> round_constants{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U};

/// Rotates a 32-bit value to the right.
constexpr u32 rotr(u32 x, unsigned n) noexcept {
    return (x >> n) | (x << (32U - n));
}

/// Gives the bytes of text as a span.
std::span<const u8> bytes_of(std::string_view text) noexcept {
    return {reinterpret_cast<const u8*>(text.data()), text.size()};
}

}  // namespace

/// Processes one block of 64 bytes into the state.
void Sha256::block(const u8* data) noexcept {
    std::array<u32, 64> w{};
    for (usize i = 0; i < 16; ++i) {
        w[i] = endian::be32(data + i * 4);
    }
    for (usize i = 16; i < 64; ++i) {
        const u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
        const u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    auto v = state_;
    for (usize i = 0; i < 64; ++i) {
        const u32 s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
        const u32 choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
        const u32 t1 = v[7] + s1 + choose + round_constants[i] + w[i];
        const u32 s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
        const u32 majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        const u32 t2 = s0 + majority;
        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
    }
    for (usize i = 0; i < 8; ++i) {
        state_[i] += v[i];
    }
}

/// Adds the padding, then gives the state big-endian.
Sha256Digest Sha256::finish() noexcept {
    pad();
    Sha256Digest out{};
    for (usize i = 0; i < 8; ++i) {
        endian::put_be32(out.data() + 4 * i, state_[i]);
    }
    return out;
}

/// Gives the SHA-256 digest of bytes.
Sha256Digest sha256(std::string_view data) noexcept {
    Sha256 hash;
    hash.update(data);
    return hash.finish();
}

namespace {

/// The key of an HMAC-SHA-256. It keeps the two digests after the key, so that many messages with one key are faster.
class HmacKey {
public:
    /// Starts the inner and the outer digest with the key. A key that is longer than a block becomes its digest.
    explicit HmacKey(std::span<const u8> key) noexcept {
        std::array<u8, 64> block{};
        if (key.size() > block.size()) {
            Sha256 short_key;
            short_key.update(key);
            const auto digest = short_key.finish();
            std::memcpy(block.data(), digest.data(), digest.size());
        } else if (!key.empty()) {
            std::memcpy(block.data(), key.data(), key.size());
        }
        std::array<u8, 64> inner_pad{};
        std::array<u8, 64> outer_pad{};
        for (usize i = 0; i < block.size(); ++i) {
            inner_pad[i] = static_cast<u8>(block[i] ^ 0x36U);
            outer_pad[i] = static_cast<u8>(block[i] ^ 0x5cU);
        }
        inner_.update(inner_pad);
        outer_.update(outer_pad);
    }

    /// Gives the HMAC of a message.
    template <class Data>
    [[nodiscard]] Sha256Digest digest(const Data& data) const noexcept {
        Sha256 inner = inner_;
        inner.update(data);
        Sha256 outer = outer_;
        outer.update(inner.finish());
        return outer.finish();
    }

private:
    Sha256 inner_;
    Sha256 outer_;
};

}  // namespace

/// Gives the HMAC-SHA-256 of data with a key.
Sha256Digest hmac_sha256(std::span<const u8> key, std::string_view data) noexcept {
    return HmacKey(key).digest(data);
}

/// Gives the HMAC-SHA-256 of data with a key that is text.
Sha256Digest hmac_sha256(std::string_view key, std::string_view data) noexcept {
    return hmac_sha256(bytes_of(key), data);
}

/// The first block of the key is the exclusive or of all iterations. Its number, 1, comes after the salt.
Sha256Digest pbkdf2_sha256(std::string_view password, std::string_view salt, u32 iterations) {
    using namespace std::string_view_literals;
    const HmacKey key(bytes_of(password));
    Sha256Digest step = key.digest(std::string_view(std::string(salt).append("\0\0\0\1"sv)));
    Sha256Digest out = step;
    for (u32 i = 1; i < iterations; ++i) {
        step = key.digest(step);
        for (usize k = 0; k < out.size(); ++k) {
            out[k] ^= step[k];
        }
    }
    return out;
}

/// Gives bytes as lower-case hexadecimal digits.
std::string to_hex(std::span<const u8> data) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (const auto byte : data) {
        out += digits[byte >> 4U];
        out += digits[byte & 15U];
    }
    return out;
}

/// Gives bytes as Base64 text with the standard alphabet and "=" padding.
std::string to_base64(std::span<const u8> data) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    usize i = 0;
    for (; i + 3 <= data.size(); i += 3) {
        const u32 v = (u32{data[i]} << 16U) | (u32{data[i + 1]} << 8U) | data[i + 2];
        out += alphabet[(v >> 18U) & 63U];
        out += alphabet[(v >> 12U) & 63U];
        out += alphabet[(v >> 6U) & 63U];
        out += alphabet[v & 63U];
    }
    const usize rest = data.size() - i;
    if (rest == 1) {
        const u32 v = u32{data[i]} << 16U;
        out += alphabet[(v >> 18U) & 63U];
        out += alphabet[(v >> 12U) & 63U];
        out += "==";
    } else if (rest == 2) {
        const u32 v = (u32{data[i]} << 16U) | (u32{data[i + 1]} << 8U);
        out += alphabet[(v >> 18U) & 63U];
        out += alphabet[(v >> 12U) & 63U];
        out += alphabet[(v >> 6U) & 63U];
        out += '=';
    }
    return out;
}

/// Reads Base64 text with the standard alphabet and "=" padding.
std::optional<std::vector<u8>> from_base64(std::string_view text) {
    if (text.size() % 4 != 0) {
        return std::nullopt;
    }
    /// Gives the 6-bit value of a Base64 character, or -1.
    const auto value_of = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') {
            return c - 'A';
        }
        if (c >= 'a' && c <= 'z') {
            return c - 'a' + 26;
        }
        if (c >= '0' && c <= '9') {
            return c - '0' + 52;
        }
        if (c == '+') {
            return 62;
        }
        if (c == '/') {
            return 63;
        }
        return -1;
    };
    std::vector<u8> out;
    out.reserve(text.size() / 4 * 3);
    for (usize i = 0; i < text.size(); i += 4) {
        const bool last = i + 4 == text.size();
        int pad = 0;
        if (last && text[i + 3] == '=') {
            pad = text[i + 2] == '=' ? 2 : 1;
        }
        u32 v = 0;
        for (usize j = 0; j < 4; ++j) {
            int d = 0;
            if (j < 4U - static_cast<usize>(pad)) {
                d = value_of(text[i + j]);
                if (d < 0) {
                    return std::nullopt;
                }
            }
            v = (v << 6U) | static_cast<u32>(d);
        }
        out.push_back(static_cast<u8>(v >> 16U));
        if (pad < 2) {
            out.push_back(static_cast<u8>(v >> 8U));
        }
        if (pad < 1) {
            out.push_back(static_cast<u8>(v));
        }
        // The bits after the data must be 0 (RFC 4648, 3.5), so that each text is the only one for its bytes.
        if ((pad == 1 && (v & 0xffU) != 0) || (pad == 2 && (v & 0xffffU) != 0)) {
            return std::nullopt;
        }
    }
    return out;
}

}  // namespace dc
