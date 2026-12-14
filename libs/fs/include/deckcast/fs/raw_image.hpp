// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Disc images without a descriptor that dc_fs reads, and containers whose descriptor dc_fs does not read yet.
///
/// - GDI (.gdi): a text file of GD-ROM tracks. Line 1 gives the number of tracks. Each other line gives the track
///   number, the start LBA, the type (0 audio, 4 data), the sector size (2352 or 2048), the file name (in quotes
///   when it has spaces) and a field that is not used. Tracks from LBA 45000 are in the high-density area, which
///   is session 2.
/// - Raw images (.tao, .dao, .raw, .2352, .2448, and .bin or .img without a CUE or CCD file): the sectors of the
///   disc one after the other, 2352 bytes each, or 2448 bytes with the 96 bytes of the sub-channel after each
///   sector. When the image has the sub-channel, the tracks, the indexes and the times come from the Q channel.
///   When it does not, the sync and the header of each data sector give the data tracks, and the other sectors are
///   audio.
/// - Containers with a descriptor that is not published: Pinnacle InstantCopy (.pdi), Global Image (.gi), Easy CD
///   Creator (.cif), Virtual CD (.vc4 and .fcd), Gear (.p01), PlexTools (.pxi), Prassi (.gcd) and Rimage (.rmg), and
///   BlindWrite and WinOnCD files whose tables are not usable (see deckcast/fs/disc_containers.hpp). dc_fs does not
///   read their descriptors. It finds the sectors in the data from the sync and the header of each sector (ECMA-130),
///   or from the ISO 9660 or UDF volume descriptors of a disc of 2048-byte sectors. The layout of such an image has
///   DiscLayout::estimated set. An audio track before the first data track, and a data file that is compressed, are not
///   found.
///
/// The rules come from ECMA-130 and from public descriptions of the GDI text format only. No code, and no
/// reader of another program, was examined.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace dc::fs {

/// The bytes of a raw sector with the sub-channel after it.
inline constexpr u32 kRawSubSectorBytes = 2448;
/// The LBA where the high-density area of a GD-ROM starts.
inline constexpr s32 kGdromHighDensityLba = 45000;
/// The bytes from the start of a file that the scan examines to find the first sector of a container.
inline constexpr u64 kScanWindowBytes = u64{64} << 20U;

/// Opens a GDI image. It fails with not_found for a missing file and with parse for a GDI file without usable
/// tracks.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_gdi_image(const std::filesystem::path& gdi);

/// Opens a raw image of 2352-byte or 2448-byte sectors from LBA 0, or from the LBA of the header of its first data
/// sector. It fails with not_found for a missing file and with parse for a file without a whole sector.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_raw_image(const std::filesystem::path& file);

/// Opens a container whose descriptor dc_fs does not read: it finds the sectors in the data file (for BlindWrite,
/// the .b5i or .b6i file of the same name; for the others, the file itself). The layout has DiscLayout::estimated
/// set. It fails with not_found for a missing file, and with parse when the data has no sector that the scan
/// can find.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_scanned_image(const std::filesystem::path& file);

/// Finds the first raw sector in bytes: the 12-byte sync, a BCD time and mode 1 or 2. It gives the offset of the
/// sync, or nothing. The last 15 bytes cannot start a sector.
[[nodiscard]] std::optional<usize> find_cd_sync(std::span<const u8> bytes) noexcept;

/// Gives the format of 96 bytes of sub-channel whose Q channel (ADR 1) has a correct CRC: packed or raw. It gives
/// nothing when the Q channel is not usable in either format.
[[nodiscard]] std::optional<SubFormat> subchannel_format(std::span<const u8> sub) noexcept;

/// The value that classify_raw_sectors() gives for a sector without a sync and a valid header.
inline constexpr s32 kNoHeader = -0x7FFFFFFF - 1;

/// Examines the raw sectors in bytes, one each stride bytes, and gives for each the LBA of its header in lbas and
/// its mode (1 or 2) in modes, or kNoHeader and 0. lbas and modes must have bytes.size() / stride entries.
void classify_raw_sectors(std::span<const u8> bytes, u32 stride, std::span<s32> lbas, std::span<u8> modes) noexcept;

}  // namespace dc::fs
