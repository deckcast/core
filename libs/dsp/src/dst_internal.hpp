// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The parts of DST that the decoder and the encoder share: the bit helpers, the lookup tables of a prediction
/// filter, the prediction of one bit and the split of the range of the arithmetic code. Private to dc_dsp.

#include <deckcast/base/types.hpp>

#include <array>

namespace dc::dsp::dst_detail {

/// The groups of 8 history bits in a filter lookup: 16 groups for the 128 bits.
inline constexpr u32 kLookupGroups = 16;
/// The entries of the lookup of one group.
inline constexpr u32 kLookupEntries = 256;
/// The starting history of each channel in each frame.
inline constexpr u64 kStartHistory = 0xAAAAAAAAAAAAAAAAULL;
/// The starting range of the arithmetic code.
inline constexpr u32 kStartRange = 4095;
/// The arithmetic code shifts in a new bit while the range is below this value.
inline constexpr u32 kRenormalizeBelow = 2048;

/// Gives the number of binary digits of x: the smallest y with 2^y > x.
inline u32 bit_length(u32 x) noexcept {
    u32 n = 0;
    while (x != 0) {
        ++n;
        x >>= 1U;
    }
    return n;
}

/// Reverses the order of the seven low bits.
inline u32 reverse7(u32 v) noexcept {
    u32 r = 0;
    for (u32 i = 0; i < 7; ++i) {
        r |= ((v >> i) & 1U) << (6U - i);
    }
    return r;
}

/// Fills the lookup of a filter (kLookupGroups × kLookupEntries values): entry v of group g is the sum of the
/// coefficients 8g to 8g + 7, each added when its bit of v is 1 and subtracted when it is 0.
inline void build_lookup(const std::array<s32, 128>& a, u32 order, s16* t) noexcept {
    const u32 groups = (order + 7) / 8;
    for (u32 g = 0; g < kLookupGroups; ++g) {
        for (u32 v = 0; v < kLookupEntries; ++v) {
            s32 sum = 0;
            if (g < groups) {
                for (u32 l = 0; l < 8; ++l) {
                    sum += ((v >> l) & 1U) != 0 ? a[8 * g + l] : -a[8 * g + l];
                }
            }
            t[g * kLookupEntries + v] = static_cast<s16>(sum);
        }
    }
}

/// Gives the prediction of the next bit from the history (low: the last 64 bits, newest in bit 0; high: the 64
/// bits before them). A positive sum predicts a 1.
inline s32 predict(const s16* t, u64 low, u64 high) noexcept {
    s32 sum = 0;
    for (u32 g = 0; g < 8; ++g) {
        sum += t[g * kLookupEntries + ((low >> (8U * g)) & 0xFFU)];
        sum += t[(g + 8) * kLookupEntries + ((high >> (8U * g)) & 0xFFU)];
    }
    return sum == 32768 ? -32768 : sum;
}

/// Gives the part of the range for the symbol 0, for a probability p (1 to 128) of the symbol 0 in 256.
inline u32 zero_width(u32 range, u32 p) noexcept {
    const u32 q = (range >> 8U) | ((range >> 7U) & 1U);
    return q * p;
}

}  // namespace dc::dsp::dst_detail
