// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The shared read of a file whose extents hold byte offsets in a block source. The floppy readers (Akai, Ensoniq,
/// E-mu, Amiga, Apple II, ADFS, CP/M, Commodore) keep the data of a file as a list of byte extents, and use this
/// function for Volume::read.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/volume.hpp>

#include <span>

namespace dc::fs {

/// The Extent::block of a hole: the bytes of the extent are zeros and are not on the source.
inline constexpr u64 kHoleExtent = ~u64{0};

/// Reads bytes of a file from a byte offset. Extent::block of each extent is a byte offset in the source,
/// or kHoleExtent for zeros. The read
/// stops at the end of the file. It fails with invalid_argument for a folder.
[[nodiscard]] Result<usize> read_byte_extents(BlockSource& source, const Entry& file, u64 offset, std::span<u8> out);

}  // namespace dc::fs
