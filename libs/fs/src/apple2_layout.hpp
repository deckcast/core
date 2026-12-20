// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Internal facts of the Apple II disk layout that the reader and the image makers share: the sector interleaves of the
/// DOS 3.3 and ProDOS orders (from the DOS 3.3 and ProDOS technical reference manuals).

#include <deckcast/base/types.hpp>

#include <array>

namespace dc::fs::detail {

/// The sectors of a 5.25-inch track.
inline constexpr u32 kApple2SectorsPerTrack = 16;

/// The physical sector of each DOS 3.3 logical sector.
inline constexpr std::array<u8, 16> kDosToPhysical{0, 13, 11, 9, 7, 5, 3, 1, 14, 12, 10, 8, 6, 4, 2, 15};
/// The physical sector of each ProDOS logical sector (half block).
inline constexpr std::array<u8, 16> kProdosToPhysical{0, 2, 4, 6, 8, 10, 12, 14, 1, 3, 5, 7, 9, 11, 13, 15};

/// Gives the inverse of a sector table.
constexpr std::array<u8, 16> inverse_sectors(const std::array<u8, 16>& table) noexcept {
    std::array<u8, 16> out{};
    for (u8 i = 0; i < 16; ++i) {
        out[table[i]] = i;
    }
    return out;
}

/// The DOS 3.3 logical sector of each physical sector.
inline constexpr std::array<u8, 16> kPhysicalToDos = inverse_sectors(kDosToPhysical);
/// The ProDOS logical sector of each physical sector.
inline constexpr std::array<u8, 16> kPhysicalToProdos = inverse_sectors(kProdosToPhysical);

}  // namespace dc::fs::detail
