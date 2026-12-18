// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Writes an erase plan (Volume::erase_plan()) into the bytes of a test volume, as a caller does on a drive.

#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace dc::fs::test {

/// Fills each data range of the plan with a byte, then writes its patches.
inline void apply_plan(std::vector<u8>& bytes, const ErasePlan& plan, u8 fill) {
    for (const auto& r : plan.data) {
        std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(r.block), static_cast<std::ptrdiff_t>(r.length), fill);
    }
    for (const auto& p : plan.remove) {
        std::copy(p.bytes.begin(), p.bytes.end(), bytes.begin() + static_cast<std::ptrdiff_t>(p.offset));
    }
}

/// Tells if each byte of the plan's data ranges is the fill byte.
inline bool data_is(const std::vector<u8>& bytes, const ErasePlan& plan, u8 fill) {
    return std::all_of(plan.data.begin(), plan.data.end(), [&](const Extent& r) {
        return std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(r.block),
                           bytes.begin() + static_cast<std::ptrdiff_t>(r.block + r.length),
                           [fill](u8 b) { return b == fill; });
    });
}

}  // namespace dc::fs::test
