// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Floppy images of the NEC PC-98 and PC-88 emulators: D88, FDI (Anex86) and HDM.
///
/// The layouts come from the prose format notes of pc98.org (project/doc/d88.html and hdi.html):
///
/// - D88: a header of 688 bytes (672 bytes in old files): the name (16 bytes and a 0), the write protect byte at
///   1Ah, the media byte at 1Bh (00h 2D, 10h 2DD, 20h 2HD, 30h 1D, 40h 1DD), the size of the disk at 1Ch, and a
///   table of 164 (or 160) track offsets from 20h. An offset of 0 is a track that is not there. Each sector has a
///   header of 16 bytes: C, H, R, N, the sectors of the track (word), the density (00h double, 40h single), the
///   deleted data mark (10h), the status of the controller (00h good), five reserved bytes and the bytes of the data
///   (word), which some tools fill wrongly; the data follows. The sectors are in the order of the read. All values
///   are little-endian. A file can hold more than one disk; only the first is read.
/// - FDI: a header of 32 bytes or more (4096 by default) of little-endian 32-bit values: 0, the drive type (90h 1.2 MB,
///   30h 1.44 MB, 10h 640 KB or 720 KB), the size of the header, the size of the data, the bytes of a sector, the
///   sectors of a track, the heads and the cylinders. The sectors follow in order.
/// - HDM: the sectors of a 1.2 MB PC-98 disk in order: 77 cylinders, 2 heads, 8 sectors of 1024 bytes.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

class BlockSource;

/// The geometry of a floppy with sectors of one size.
struct Pc98Geometry {
    u32 cylinders{77};       ///< The cylinders.
    u32 heads{2};            ///< The sides.
    u32 sectors{8};          ///< The sectors of a track, numbered from 1.
    u32 sector_bytes{1024};  ///< The bytes of a sector.
};

/// The sectors of a PC-98 floppy image in order, and what the image said about them.
struct Pc98Disk {
    Pc98Geometry geometry;        ///< The geometry.
    std::vector<u8> image;        ///< The sectors, cylinder by cylinder, side by side, sector 1 first.
    u32 missing{0};               ///< The sectors of the geometry that the image does not hold (zeros).
    u32 bad{0};                   ///< The sectors that the image marks with a controller error.
    bool write_protected{false};  ///< The image is marked write protected (D88).
    std::string name;             ///< The name of the disk (D88).
};

/// The bytes of an HDM image: 77 × 2 × 8 × 1024.
inline constexpr u64 kHdmBytes = 77ULL * 2 * 8 * 1024;

/// Tells if bytes are a D88 image: a valid size, media byte and first track offset.
[[nodiscard]] bool is_d88(std::span<const u8> file);

/// Tells if bytes are an FDI image: a header and data whose sizes add up to the file, and a whole geometry.
[[nodiscard]] bool is_fdi(std::span<const u8> file);

/// Decodes the first disk of a D88 image. The geometry comes from the sector headers: the most common sector size,
/// the highest sector number, cylinder and head. It fails with parse for a damaged header or track table, and with
/// unsupported for a disk without sectors.
[[nodiscard]] Result<Pc98Disk> decode_d88(std::span<const u8> file);

/// Encodes sectors as a D88 image with a header of 688 bytes, all tracks double density. media is the media byte
/// (for example 20h for 2HD). It fails with invalid_argument when the image does not have the size of the geometry.
[[nodiscard]] Result<std::vector<u8>> encode_d88(std::span<const u8> image, const Pc98Geometry& geometry, u8 media,
                                                 const std::string& name = {});

/// Decodes an FDI image. It fails with parse when the header does not agree with the file.
[[nodiscard]] Result<Pc98Disk> decode_fdi(std::span<const u8> file);

/// Encodes sectors as an FDI image with a header of 4096 bytes. The drive type comes from the geometry: 90h for
/// sectors of 1024 bytes or 15 sectors, 30h for 18 sectors, else 10h. It fails with invalid_argument when the image
/// does not have the size of the geometry.
[[nodiscard]] Result<std::vector<u8>> encode_fdi(std::span<const u8> image, const Pc98Geometry& geometry);

/// Gives the D88 media byte of a geometry: 20h (2HD) for 15 or more sectors of 512 bytes or 8 sectors of 1024 bytes,
/// else 10h (2DD).
[[nodiscard]] u8 d88_media(const Pc98Geometry& geometry) noexcept;

/// Reads the geometry from the BIOS parameter block of a FAT boot sector (bytes per sector, sectors per track, heads
/// and the sectors of the disk). It fails with parse when the values do not give whole cylinders.
[[nodiscard]] Result<Pc98Geometry> pc98_geometry(std::span<const u8> image);

/// Tells if a file is a D88 or FDI image (by its contents) or an HDM image (by its extension and size).
[[nodiscard]] bool is_pc98_image_file(const std::filesystem::path& file);

/// Reads a D88, FDI or HDM file into memory as a block source of its sectors, with blocks of the sector size.
[[nodiscard]] Result<std::unique_ptr<BlockSource>> open_pc98_source(const std::filesystem::path& file);

}  // namespace dc::fs
