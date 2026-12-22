// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The optional lists of an SACD area TOC, for the image writer: the track text, the index list and the access list.
/// Each builder gives whole sectors, or no bytes when the area does not have the list.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/sacd/project.hpp>

#include <span>
#include <vector>

namespace dc::sacd {

/// The sectors of the access list.
inline constexpr u32 kAccessListSectors = 32;

/// Builds the track text (SACDTTxt): the positions of the text of each track in each channel, and the text items in
/// the order of their types. It fails with unsupported for text that the character set of its channel cannot hold,
/// and with invalid_argument when the text needs more than 32 sectors.
[[nodiscard]] Result<std::vector<u8>> build_track_text(std::span<const TextChannel> channels, const Area& area);

/// Builds the index list (SACD_Ind): the times of index 2 and higher of each track, from the start of the area. It
/// fails with invalid_argument when the list needs more than 10 sectors.
[[nodiscard]] Result<std::vector<u8>> build_index_list(const Area& area);

/// Builds the access list (SACD_ACC) of a DST area. frame_starts holds the disc sector where each frame starts, and
/// last_sector is the last audio sector of the area. The list has the start of each step of frames and the largest
/// error of a linear estimate in the step. It has no detailed lists, which the format does not need.
[[nodiscard]] std::vector<u8> build_access_list(std::span<const u32> frame_starts, u32 last_sector);

/// Gives the highest byte rate of a DST area, in bytes each second: the highest average of 15 frames.
[[nodiscard]] u32 dst_byte_rate(std::span<const u32> frame_starts) noexcept;

}  // namespace dc::sacd
