// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of ImageDisk files (.imd), the floppy images of the ImageDisk program. The layout comes from a study of
/// public images of the same disks as IMD files and as raw images: the two gave the same bytes. No program source was
/// read.
///
/// The layout:
/// - A text line that starts with "IMD " and holds the version and the date, then a comment, then the byte 1Ah.
/// - One record for each track side: the mode (0 to 2 is FM, 3 to 5 is MFM), the cylinder, the head, the count of the
///   sectors and the size code (a sector has 128 << code bytes). Bit 7 of the head means that a map of the cylinder
///   numbers follows the map of the sector numbers. Bit 6 means that a map of the head numbers follows.
/// - The map of the sector numbers: one byte for each sector. Then the optional maps.
/// - The sectors, in the order of the map. Each one starts with a type byte: 0 has no data, an odd number has all the
///   bytes, and an even number has one byte that fills the sector. The types 3, 4, 7 and 8 have the deleted data mark.
///   The types 5 to 8 had a data error when the disk was read.
///
/// The reader gives the sectors as a flat image, which the other readers of dc_fs open.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The sectors of an IMD file as a flat disk image.
struct ImdDisk {
    std::string comment;       ///< The first line and the comment, without the 1Ah byte.
    bool fm{false};            ///< The first track is FM (single density).
    u32 cylinders{0};          ///< The cylinders of the image.
    u32 heads{0};              ///< The sides of the image.
    u32 first_sector{0};       ///< The lowest sector number of side 0.
    u32 sectors_per_track{0};  ///< The sectors on each track side.
    u32 sector_size{0};        ///< The bytes of each sector (the most common size).
    u32 missing{0};            ///< The sectors of the geometry that the file does not hold.
    u32 errors{0};             ///< The sectors that had a data error. The image holds their data.
    std::vector<u8> image;     ///< The sectors, cylinder by cylinder, side by side, lowest sector first.
};

/// Tells if a file starts with the text of an IMD file.
[[nodiscard]] bool is_imd_file(const std::filesystem::path& file);

/// Decodes an IMD file in memory into a flat image. It fails with parse for a file that is not an IMD file, that ends
/// too early, or that has no sector.
[[nodiscard]] Result<ImdDisk> decode_imd(std::span<const u8> file);

/// Reads an IMD file and gives its flat image as a source of 512-byte blocks (or of its sector size).
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_imd_source(const std::filesystem::path& file);

}  // namespace dc::fs
