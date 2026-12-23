// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The packs of CD+G karaoke graphics, and their parity. A .cdg file holds the packs in order, 24 bytes
/// each, with the 6 bits of each symbol in bits 5 to 0.
///
/// A pack has Reed-Solomon parity over GF(64) (x^6 + x + 1): Q parity in symbols 2 and 3 over symbols 0
/// to 3, and P parity in symbols 20 to 23 over the whole pack. A pack with command 9 (bits 5 to 0 of
/// symbol 0) is a CD+G graphics pack. deckcast/cd/cdg.hpp gets the packs from the data of a drive.

#include <deckcast/base/types.hpp>

#include <span>

namespace dc::formats {

/// The number of symbols (bytes in a .cdg file) in one pack.
inline constexpr usize cdg_pack_bytes = 24;

/// The command (bits 5 to 0 of symbol 0) of a CD+G graphics pack.
inline constexpr u8 cdg_command = 9;

/// Tells if the Q and P parity of a pack of 24 symbols are good. The function accepts both symbol
/// orders of the parity weights, because the sources do not agree on it.
[[nodiscard]] bool cdg_parity_ok(std::span<const u8> pack) noexcept;

/// Tells if a pack is a CD+G graphics pack: command 9.
[[nodiscard]] inline bool is_cdg_pack(std::span<const u8> pack) noexcept {
    return !pack.empty() && (pack[0] & 0x3FU) == cdg_command;
}

/// Sets the Q parity (symbols 2 and 3) and the P parity (symbols 20 to 23) of a pack of 24 symbols,
/// so that cdg_parity_ok() is true. Bits 7 and 6 of each symbol are cleared.
void cdg_add_parity(std::span<u8> pack) noexcept;

}  // namespace dc::formats
