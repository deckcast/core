// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A writer of simple FLAC frames (RFC 9639) for the tests and the benchmarks.

#include "bit_writer.hpp"

#include <deckcast/base/types.hpp>

#include <vector>

namespace dc::fs::test {

/// Writes a frame header of FLAC for 16-bit stereo sound.
inline void flac_header(BitWriter& out, u32 samples, u32 channels) {
    out.bits(0x7FFC, 15).bits(0, 1).bits(7, 4).bits(9, 4).bits(channels, 4).bits(4, 3).bits(0, 1);
    out.bits(0xC2, 8).bits(0x80, 8).bits(samples - 1, 16).bits(0, 8);
}

/// Writes a residual with one partition and Rice codes.
inline void flac_residual(BitWriter& out, const std::vector<s32>& values, u32 parameter) {
    out.bits(0, 2).bits(0, 4).bits(parameter, 4);
    for (const s32 v : values) {
        const u32 folded = v < 0 ? static_cast<u32>(-v) * 2 - 1 : static_cast<u32>(v) * 2;
        out.bits(0, folded >> parameter).bits(1, 1).bits(folded & ((1U << parameter) - 1), parameter);
    }
}

/// Writes a subframe with the fixed predictor of order 2.
inline void flac_fixed(BitWriter& out, const std::vector<s32>& v, u32 bits) {
    out.bits(0, 1).bits(8 + 2, 6).bits(0, 1);
    out.bits(static_cast<u32>(v[0]) & ((1U << bits) - 1), bits).bits(static_cast<u32>(v[1]) & ((1U << bits) - 1), bits);
    std::vector<s32> residual;
    for (usize i = 2; i < v.size(); ++i) {
        residual.push_back(v[i] - 2 * v[i - 1] + v[i - 2]);
    }
    flac_residual(out, residual, 5);
}

}  // namespace dc::fs::test
