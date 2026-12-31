// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A writer of bit fields for the test files, with the most significant bit of each byte first.

#include <deckcast/base/types.hpp>

#include <vector>

namespace dc::fs::test {

/// Writes bits to bytes, the most significant bit first.
class BitWriter {
public:
    /// Writes the low bits of a value.
    BitWriter& bits(u64 value, u32 count) {
        for (u32 i = count; i-- > 0;) {
            if (used_ == 0) {
                bytes_.push_back(0);
            }
            bytes_.back() = static_cast<u8>(bytes_.back() | ((value >> i & 1U) << (7 - used_)));
            used_ = (used_ + 1) % 8;
        }
        return *this;
    }
    /// Fills the last byte with zero bits.
    BitWriter& align() {
        used_ = 0;
        return *this;
    }
    /// Gives the bytes.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }

private:
    std::vector<u8> bytes_;
    u32 used_{0};
};

}  // namespace dc::fs::test
