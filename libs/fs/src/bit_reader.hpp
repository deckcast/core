// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of bit fields, with the most significant bit of each byte first.

#include "le_bytes.hpp"

#include <deckcast/base/types.hpp>

#include <bit>
#include <span>

namespace dc::fs::detail {

/// Reads bits, the most significant bit first. Bits after the end of the data are 0, and overrun() then tells of it.
class MsbBitReader {
public:
    /// Reads from the first bit of data.
    explicit MsbBitReader(std::span<const u8> data) noexcept : data_(data) {}

    /// Gives the next bits (0 to 32) without using them.
    [[nodiscard]] u32 peek(u32 bits) const noexcept {
        return bits == 0 ? 0 : static_cast<u32>(window() >> (64U - bits));
    }
    /// Uses bits.
    void skip(u32 bits) noexcept { pos_ += bits; }

    /// Reads an unsigned field of 0 to 32 bits.
    u32 bits(u32 count) noexcept {
        const u32 value = peek(count);
        skip(count);
        return value;
    }
    /// Reads an unsigned field of 0 to 64 bits.
    u64 wide_bits(u32 count) noexcept {
        const u64 high = count > 32 ? bits(count - 32) : 0;
        return high << 32U | bits(count > 32 ? 32 : count);
    }
    /// Reads a signed field of 1 to 32 bits (two's complement).
    s32 signed_bits(u32 count) noexcept {
        return static_cast<s32>(bits(count) << (32U - count)) >> static_cast<s32>(32U - count);
    }
    /// Reads zero bits up to the next one bit, and the one bit. Gives the number of zero bits.
    u32 unary() noexcept {
        u32 zeros = 0;
        while (!overrun()) {
            // A window at bit 7 of a byte has 57 good bits.
            const u64 next = window() >> 7U << 7U;
            if (next != 0) {
                const auto here = static_cast<u32>(std::countl_zero(next));
                pos_ += here + 1;
                return zeros + here;
            }
            zeros += 57;
            pos_ += 57;
        }
        return zeros;
    }
    /// Moves to the start of the next byte.
    void align() noexcept { pos_ = (pos_ + 7) & ~u64{7}; }

    /// Gives the byte of the next bit.
    [[nodiscard]] usize byte_position() const noexcept { return static_cast<usize>(pos_ >> 3U); }
    /// Tells if the reader went past the end of the data.
    [[nodiscard]] bool overrun() const noexcept { return pos_ > u64{data_.size()} * 8; }

private:
    /// Gives at least the next 57 bits, from bit 63 down.
    [[nodiscard]] u64 window() const noexcept {
        const usize at = byte_position();
        u64 value = 0;
        if (at + 8 <= data_.size()) {
            value = be64(&data_[at]);
        } else {
            for (usize i = 0; i < 8; ++i) {
                value = value << 8U | (at + i < data_.size() ? data_[at + i] : 0U);
            }
        }
        return value << (pos_ & 7U);
    }

    std::span<const u8> data_;
    u64 pos_{0};
};

}  // namespace dc::fs::detail
