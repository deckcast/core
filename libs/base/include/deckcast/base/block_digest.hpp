// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The shared part of the digests that process blocks of a fixed size and end with a Merkle-Damgard padding: MD4,
/// MD5, SHA-1, SHA-256 and SHA-512. The mixin keeps the partial block, calls the block function of the digest for
/// each full block, and adds the padding and the message length at the end. A digest gives only its block function
/// and the bytes of its state.

#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

namespace dc {

/// Gives bytes as lower-case hexadecimal digits.
[[nodiscard]] std::string to_hex(std::span<const u8> data);

namespace detail {

/// The buffer and the padding of a block digest. Derived must have a function block(const u8*) that processes
/// BlockBytes bytes, and must make this class a friend when that function is private. The message length is added in
/// bits, BlockBytes / 8 bytes wide: big-endian when BigEndianLength is true, else little-endian.
template <class Derived, usize BlockBytes, bool BigEndianLength>
class BlockDigest {
public:
    /// Adds bytes to the digest.
    void update(std::span<const u8> data) noexcept {
        const u8* p = data.data();
        usize n = data.size();
        usize used = static_cast<usize>(length_ % BlockBytes);
        length_ += n;
        if (used > 0) {
            const usize take = std::min(n, BlockBytes - used);
            std::memcpy(buffer_.data() + used, p, take);
            p += take;
            n -= take;
            used += take;
            if (used < BlockBytes) {
                return;
            }
            self().block(buffer_.data());
        }
        for (; n >= BlockBytes; p += BlockBytes, n -= BlockBytes) {
            self().block(p);
        }
        if (n > 0) {
            std::memcpy(buffer_.data(), p, n);
        }
    }

    /// Adds the bytes of text to the digest.
    void update(std::string_view data) noexcept {
        update(std::span<const u8>(reinterpret_cast<const u8*>(data.data()), data.size()));
    }

    /// Ends the digest and gives it as lower-case hexadecimal digits. Call it one time, after the last update().
    [[nodiscard]] std::string finish_hex() { return to_hex(self().finish()); }

protected:
    /// Adds the 80h byte, the zero bytes and the message length in bits, and processes the last blocks. After it,
    /// the state of the digest is its result.
    void pad() noexcept {
        constexpr usize kLengthBytes = BlockBytes / 8;
        constexpr usize kLengthAt = BlockBytes - kLengthBytes;
        const u64 bits = length_ * 8U;
        usize used = static_cast<usize>(length_ % BlockBytes);
        buffer_[used++] = 0x80;
        if (used > kLengthAt) {
            std::fill(buffer_.begin() + static_cast<ssize>(used), buffer_.end(), u8{0});
            self().block(buffer_.data());
            used = 0;
        }
        std::fill(buffer_.begin() + static_cast<ssize>(used), buffer_.end(), u8{0});
        if constexpr (BigEndianLength) {
            endian::put_be64(buffer_.data() + BlockBytes - 8, bits);
            if constexpr (kLengthBytes > 8) {
                buffer_[BlockBytes - 9] = static_cast<u8>(length_ >> 61U);
            }
        } else {
            endian::put_le64(buffer_.data() + kLengthAt, bits);
        }
        self().block(buffer_.data());
    }

private:
    /// Gives the digest that derives from this class.
    Derived& self() noexcept { return static_cast<Derived&>(*this); }

    std::array<u8, BlockBytes> buffer_{};
    u64 length_{0};
};

}  // namespace detail

}  // namespace dc
