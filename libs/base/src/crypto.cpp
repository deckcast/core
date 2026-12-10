// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>

#include <algorithm>
#include <cstring>

namespace dc {

namespace {

/// The round constants of SHA-256.
constexpr std::array<std::uint32_t, 64> round_constants{
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U};

/// Rotates a 32-bit value to the right.
constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) noexcept {
    return (x >> n) | (x << (32U - n));
}

/// Gives the bytes of text as a span.
std::span<const std::uint8_t> bytes_of(std::string_view text) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

}  // namespace

/// Processes one block of 64 bytes into the state.
void Sha256::block(const std::uint8_t* data) noexcept {
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
        w[i] = (std::uint32_t{data[i * 4]} << 24U) | (std::uint32_t{data[i * 4 + 1]} << 16U) |
               (std::uint32_t{data[i * 4 + 2]} << 8U) | std::uint32_t{data[i * 4 + 3]};
    }
    for (std::size_t i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    auto v = state_;
    for (std::size_t i = 0; i < 64; ++i) {
        const std::uint32_t s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
        const std::uint32_t choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
        const std::uint32_t t1 = v[7] + s1 + choose + round_constants[i] + w[i];
        const std::uint32_t s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
        const std::uint32_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        const std::uint32_t t2 = s0 + majority;
        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
    }
    for (std::size_t i = 0; i < 8; ++i) {
        state_[i] += v[i];
    }
}

/// Adds bytes to the digest.
void Sha256::update(std::span<const std::uint8_t> data) noexcept {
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

/// Adds the bytes of text to the digest.
void Sha256::update(std::string_view data) noexcept {
    update(bytes_of(data));
}

/// Ends the digest and gives its 32 bytes.
Sha256Digest Sha256::finish() noexcept {
    const std::uint64_t bits = length_ * 8U;
    const std::uint8_t one = 0x80;
    update(std::span<const std::uint8_t>(&one, 1));
    const std::uint8_t zero = 0;
    while (length_ % 64U != 56U) {
        update(std::span<const std::uint8_t>(&zero, 1));
    }
    std::array<std::uint8_t, 8> size{};
    for (std::size_t i = 0; i < 8; ++i) {
        size[i] = static_cast<std::uint8_t>(bits >> (56U - 8U * i));
    }
    update(size);
    Sha256Digest out{};
    for (std::size_t i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<std::uint8_t>(state_[i] >> 24U);
        out[i * 4 + 1] = static_cast<std::uint8_t>(state_[i] >> 16U);
        out[i * 4 + 2] = static_cast<std::uint8_t>(state_[i] >> 8U);
        out[i * 4 + 3] = static_cast<std::uint8_t>(state_[i]);
    }
    return out;
}

/// Gives the SHA-256 digest of bytes.
Sha256Digest sha256(std::string_view data) noexcept {
    Sha256 hash;
    hash.update(data);
    return hash.finish();
}

/// Gives the HMAC-SHA-256 of data with a key.
Sha256Digest hmac_sha256(std::span<const std::uint8_t> key, std::string_view data) noexcept {
    std::array<std::uint8_t, 64> block{};
    if (key.size() > block.size()) {
        Sha256 short_key;
        short_key.update(key);
        const auto digest = short_key.finish();
        std::memcpy(block.data(), digest.data(), digest.size());
    } else if (!key.empty()) {
        std::memcpy(block.data(), key.data(), key.size());
    }
    std::array<std::uint8_t, 64> inner_pad{};
    std::array<std::uint8_t, 64> outer_pad{};
    for (std::size_t i = 0; i < block.size(); ++i) {
        inner_pad[i] = static_cast<std::uint8_t>(block[i] ^ 0x36U);
        outer_pad[i] = static_cast<std::uint8_t>(block[i] ^ 0x5cU);
    }
    Sha256 inner;
    inner.update(inner_pad);
    inner.update(data);
    const auto inner_digest = inner.finish();
    Sha256 outer;
    outer.update(outer_pad);
    outer.update(inner_digest);
    return outer.finish();
}

/// Gives the HMAC-SHA-256 of data with a key that is text.
Sha256Digest hmac_sha256(std::string_view key, std::string_view data) noexcept {
    return hmac_sha256(bytes_of(key), data);
}

/// Gives bytes as lower-case hexadecimal digits.
std::string to_hex(std::span<const std::uint8_t> data) {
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
std::string to_base64(std::span<const std::uint8_t> data) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 3 <= data.size(); i += 3) {
        const std::uint32_t v = (std::uint32_t{data[i]} << 16U) | (std::uint32_t{data[i + 1]} << 8U) | data[i + 2];
        out += alphabet[(v >> 18U) & 63U];
        out += alphabet[(v >> 12U) & 63U];
        out += alphabet[(v >> 6U) & 63U];
        out += alphabet[v & 63U];
    }
    const std::size_t rest = data.size() - i;
    if (rest == 1) {
        const std::uint32_t v = std::uint32_t{data[i]} << 16U;
        out += alphabet[(v >> 18U) & 63U];
        out += alphabet[(v >> 12U) & 63U];
        out += "==";
    } else if (rest == 2) {
        const std::uint32_t v = (std::uint32_t{data[i]} << 16U) | (std::uint32_t{data[i + 1]} << 8U);
        out += alphabet[(v >> 18U) & 63U];
        out += alphabet[(v >> 12U) & 63U];
        out += alphabet[(v >> 6U) & 63U];
        out += '=';
    }
    return out;
}

/// Reads Base64 text with the standard alphabet and "=" padding.
std::optional<std::vector<std::uint8_t>> from_base64(std::string_view text) {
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
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const bool last = i + 4 == text.size();
        int pad = 0;
        if (last && text[i + 3] == '=') {
            pad = text[i + 2] == '=' ? 2 : 1;
        }
        std::uint32_t v = 0;
        for (std::size_t j = 0; j < 4; ++j) {
            int d = 0;
            if (j < 4U - static_cast<std::size_t>(pad)) {
                d = value_of(text[i + j]);
                if (d < 0) {
                    return std::nullopt;
                }
            }
            v = (v << 6U) | static_cast<std::uint32_t>(d);
        }
        out.push_back(static_cast<std::uint8_t>(v >> 16U));
        if (pad < 2) {
            out.push_back(static_cast<std::uint8_t>(v >> 8U));
        }
        if (pad < 1) {
            out.push_back(static_cast<std::uint8_t>(v));
        }
        // The bits after the data must be 0 (RFC 4648, 3.5), so that each text is the only one for its bytes.
        if ((pad == 1 && (v & 0xffU) != 0) || (pad == 2 && (v & 0xffffU) != 0)) {
            return std::nullopt;
        }
    }
    return out;
}

}  // namespace dc
