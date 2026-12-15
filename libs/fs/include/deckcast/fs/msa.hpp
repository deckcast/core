// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Atari ST floppy images: MSA files (Magic Shadow Archiver) and the geometry of a plain ST image. The MSA layout
/// comes from the prose description of Damien Burke (ST-to-MSA 1.0, 1997): a header of five big-endian words (the
/// mark 0x0E0F, the sectors of a track, the sides minus one, the first and the last track), then one block for each
/// track and side, in the order track 0 side 0, track 0 side 1, track 1 side 0, and so on. A block starts with a
/// word that gives its length. A block of a whole track (sectors × 512 bytes) is stored as it is. A shorter block is
/// run-length encoded: the byte 0xE5 starts a run as 0xE5, the byte to repeat and a word with the count; each other
/// byte stands for itself.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace dc::fs {

/// The bytes of a sector of an Atari ST floppy.
inline constexpr u32 kAtariSectorBytes = 512;

/// The geometry and the sectors of a decoded MSA file.
struct MsaDisk {
    u32 sectors_per_track{0};  ///< The sectors on each track side.
    u32 heads{0};              ///< The sides: 1 or 2.
    u32 first_track{0};        ///< The first track that the file holds. The tracks before it are zeros.
    u32 last_track{0};         ///< The last track that the file holds.
    std::vector<u8> image;     ///< The sectors from track 0, side by side, as in a plain ST image.
};

/// Tells if the bytes start with the MSA mark and a header with a valid geometry.
[[nodiscard]] bool is_msa(std::span<const u8> file) noexcept;

/// Tells if a file starts with the MSA mark and a header with a valid geometry.
[[nodiscard]] bool is_msa_file(const std::filesystem::path& file);

/// Decodes an MSA file in memory into a plain image. It fails with parse for a bad header, a block that runs past
/// the end of the file, or a track that does not decode to sectors × 512 bytes.
[[nodiscard]] Result<MsaDisk> decode_msa(std::span<const u8> file);

/// Encodes a plain image of whole tracks (sectors_per_track × heads × 512 bytes for each track) as an MSA file of
/// all its tracks. As ST-to-MSA does, it encodes runs of 4 or more equal bytes and each run of 0xE5 bytes, and it
/// keeps a track as it is when the encoding is not smaller. It fails with invalid_argument for a geometry that MSA
/// cannot hold or an image that is not a whole number of tracks.
[[nodiscard]] Result<std::vector<u8>> encode_msa(std::span<const u8> image, u32 sectors_per_track, u32 heads);

/// Reads the sectors of a track and the sides of an Atari ST or PC boot sector (the BIOS parameter block at
/// bytes 24 and 26), and checks that the image is a whole number of tracks of that geometry. It fails with parse
/// when the boot sector does not give such a geometry.
[[nodiscard]] Result<std::pair<u32, u32>> floppy_geometry(std::span<const u8> image);

/// Tells if a boot sector is an Atari ST boot sector: it starts with a 68000 branch (0x60) or with two zero bytes,
/// and its BIOS parameter block gives 512-byte sectors and a floppy media byte (0xF0 or more).
[[nodiscard]] bool is_atari_boot_sector(std::span<const u8> sector) noexcept;

/// Tells if the 256 big-endian words of an Atari ST boot sector add up to 0x1234: TOS then runs the boot sector.
[[nodiscard]] bool atari_boot_executable(std::span<const u8> sector) noexcept;

/// Reads an MSA file and gives its plain image as a source of 512-byte blocks.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_msa_source(const std::filesystem::path& file);

}  // namespace dc::fs
