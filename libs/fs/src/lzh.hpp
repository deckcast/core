// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The decoder of the LZH static Huffman format (the format of LHA "-lh5-" to "-lh7-" and of ARJ methods 1 to 3). It is
/// written from the public "Compression Algorithm Specification" of the UEFI specification (chapter 19, "Data Format"),
/// which describes the same block format with other sizes. It also has the decoder of ARJ method 4, whose format came
/// from the output of the arj program. No decoder source code was read.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>

namespace dc::fs::detail {

/// The sizes of an LZH format.
struct LzhParams {
    unsigned position_symbols{17};  ///< The symbols of the Position Set (the largest position has this many bits - 1).
    unsigned position_bits{5};      ///< The bits of the Position Set Code Length Array Size field.
    u32 window{26624};              ///< The largest distance of a match.
};

/// Expands LZH data into out, which must have the size of the original data. It fails with parse for damaged data.
[[nodiscard]] Result<void> lzh_decode(std::span<const u8> in, std::span<u8> out, const LzhParams& params);

/// Expands data of ARJ method 4 (literals and strings with unary-coded lengths and distances, a window of 15872 bytes)
/// into out, which must have the size of the original data. It fails with parse for damaged data.
[[nodiscard]] Result<void> arj_fast_decode(std::span<const u8> in, std::span<u8> out);

}  // namespace dc::fs::detail
