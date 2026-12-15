// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// AEA files: ATRAC1 (SP) sound units with a 2048-byte header. A MiniDisc rip of an SP track can be
/// kept as an AEA file, and FFmpeg decodes it. See dub/clean-room/minidisc-format.md, section 11.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::minidisc {

/// The size of the AEA header.
inline constexpr usize aea_header_size = 2048;

/// The size of one ATRAC1 sound unit (512 samples of one channel).
inline constexpr usize aea_unit_size = 212;

/// The size of the title field of the AEA header.
inline constexpr usize aea_title_size = 256;

/// The fields of an AEA header.
struct AeaHeader {
    std::string title;  ///< The title, without the zero bytes. At most 255 bytes.
    u32 units{0};       ///< The sound units in the file: frames × channels.
    s32 channels{2};    ///< 1 or 2.
};

/// Reads an AEA header. It fails with parse when the data is shorter than 2048 bytes, when the
/// magic is not 00 08 00 00, or when the channel count is not 1 or 2.
[[nodiscard]] Result<AeaHeader> parse_aea_header(std::span<const u8> data);

/// Makes an AEA header. A title longer than 255 bytes is cut. It fails with invalid_argument when
/// the channel count is not 1 or 2.
[[nodiscard]] Result<std::vector<u8>> make_aea_header(const AeaHeader& header);

/// An AEA file in memory.
struct AeaFile {
    AeaHeader header;                   ///< The header.
    std::span<const u8> units;          ///< The sound units, after the header. Its size is a multiple of 212.
    std::vector<std::string> warnings;  ///< Problems that do not stop a reader.
};

/// Reads an AEA file from its bytes. The units span points into data. A count of units in the
/// header that does not agree with the data size gives a warning, and the data size wins.
[[nodiscard]] Result<AeaFile> read_aea(std::span<const u8> data);

/// Makes an AEA file from a title, a channel count and the sound units. It fails with
/// invalid_argument when the unit data is not a multiple of 212 bytes, or not a multiple of the
/// channel count of units.
[[nodiscard]] Result<std::vector<u8>> write_aea(std::string_view title, s32 channels, std::span<const u8> units);

}  // namespace dc::minidisc
