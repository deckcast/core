// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// IsoBuster images. A managed image is two files with the same base name:
///
/// - The IBP file (the project) has a plain prefix with the signature "IBP file", a header block of 0xE8 bytes that
///   is XORed with a key byte, one record of 100 bytes for each track, the CD-TEXT, and a bitmap of the sectors that
///   are missing from the data.
/// - The IBQ file has the sectors: sector k (LBA k) at byte k × the block size (2048, or 2352 for raw sectors). It
///   can be split into parts: name.ibq, name.ibq01, name.ibq02, ...
///
/// A debug dump is also two files: an .ibdat file with the blocks that IsoBuster read from a drive, and an .ibadr
/// file with the LBA of each block.
///
/// The layouts come from the format description of the IsoBuster reference (dub-re-buster, IBP_IBQ_FORMAT.md). No
/// file that IsoBuster made was compared with them yet.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace dc::fs {

/// One track record of an IBP file.
struct IbpTrack {
    u32 number{1};       ///< The track number.
    u32 session{1};      ///< The session number.
    u64 start{0};        ///< The first sector (LBA), after the shift of a version 5 file is undone.
    u64 length{0};       ///< The sectors.
    u8 mode_code{0xF0};  ///< The data mode code: F0h audio or unknown, 00h data, 01h Mode 1, 02h Mode 2, 32h Mode 2
                         ///< XA, A0h DVD or BD data.
    u8 adr_control{0};   ///< The ADR (high 4 bits) and control (low 4 bits) of the track. Bit 2 is set for data.
};

/// The facts of an IBP file.
struct IbpInfo {
    u32 version{0};        ///< The version: 2, 3 (64-bit bitmap size), 4 (managed clone) or 5 (first track moved).
    u32 sub_version{0};    ///< The sub-version (5 in current files).
    u32 block_bytes{0};    ///< The bytes of each sector in the IBQ file: 2048, 2336, 2352 or 2448.
    u32 read_mode{0};      ///< 2 for user data, 3 for raw sectors.
    u64 sectors{0};        ///< The length of the disc in sectors.
    u32 sessions{0};       ///< The sessions.
    u32 disc_variant{0};   ///< 0 CD, 1 DVD, 2 BD, 3 HD DVD.
    u8 session_format{0};  ///< The disc type of point A0h: 00h, 10h CD-i or 20h CD-ROM XA.
    u8 disc_status{0};     ///< 0 empty, 1 appendable, 2 complete, 3 other.
    u8 layers{0};          ///< The layers.
    bool generic_device{false};    ///< A hard disk, a flash drive or another block device, without tracks.
    u32 clone_device{0};           ///< The IsoBuster id of the destination drive of a managed clone (version 4), or 0.
    u64 scan_range{0};             ///< The sectors from the start that IsoBuster processed.
    u32 sectors_per_bit{1};        ///< The sectors of one bit of the bitmap.
    u64 unreadable{0};             ///< The missing sectors below the scan range: IsoBuster could not read them.
    u64 not_read{0};               ///< The sectors of the disc at or after the scan range or after the end of the IBQ.
    std::vector<IbpTrack> tracks;  ///< The track records, in disc order.
    std::vector<u8> cd_text;       ///< The CD-TEXT packs (18 bytes each), or empty.
    std::vector<std::filesystem::path> data_files;  ///< The IBQ file and its parts, in order. Empty for a clone.
};

/// Reads the IBP file of an image (from the path of the IBP file or of its IBQ file), finds the IBQ file and its
/// parts, and counts the missing sectors. It fails with not_found for a missing file and with parse for a file that
/// is not an IBP file or has a damaged header.
[[nodiscard]] Result<IbpInfo> read_ibp(const std::filesystem::path& file);

/// Opens an IsoBuster managed image as a disc image. A missing sector reads as zeros. A generic block device opens
/// as one Mode 1 track of 2048-byte sectors (four 512-byte sectors each). It fails with the errors of read_ibp(), with
/// not_found for a managed clone without an IBQ file (its data is on the destination drive), and with unsupported
/// for a block size that is not 512, 2048, 2336, 2352 or 2448.
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_ibp(const std::filesystem::path& file);

/// The options of write_ibp().
struct IbpWriteOptions {
    u64 part_bytes{0};  ///< The bytes of each part of the IBQ file, or 0 for one file. At most 3FFFF800h.
};

/// Writes a disc image as an IsoBuster managed image: the IBP file, and the IBQ file (and its parts) next to it
/// with the extension .ibq. The IBQ file has 2048-byte sectors when all tracks are Mode 1, else raw 2352-byte
/// sectors, from LBA 0 to the end of the disc. The sectors of each track from its pregap are stored; the other
/// sectors (the lead-out and lead-in between sessions) are marked missing. The track records keep the numbers, the
/// sessions, the modes and the control bits; the IBP file keeps the CD-TEXT. Indexes after index 1, ISRCs and the
/// catalogue number are not kept. The files are written under temporary names and renamed at the end. The progress
/// gives 0 to 1. It fails with invalid_argument for an image without a valid layout or whose first track starts
/// before LBA 0, with the errors of the image, with io, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> write_ibp(const std::filesystem::path& ibp, DiscImage& image,
                                     const IbpWriteOptions& options = {}, const std::function<void(f64)>& progress = {},
                                     const std::atomic<bool>* cancel = nullptr);

/// The facts of an IsoBuster debug dump.
struct IbDumpInfo {
    u32 version{0};        ///< 1 (32-bit addresses) or 2 (64-bit addresses).
    u32 block_bytes{0};    ///< The bytes of each stored block: 512, 1024, 2048, 2336, 2352 or 4096.
    u32 raw_bytes{0};      ///< The raw block size of the drive, for example 2352.
    u32 device_type{0};    ///< The device type byte of the drive.
    u64 medium_blocks{0};  ///< The blocks of the medium, or 0 when the dump does not give it.
    u64 blocks{0};         ///< The stored blocks.
    u64 distinct{0};       ///< The different LBAs of the stored blocks.
};

/// Reads the headers of a debug dump (from the path of the .ibdat or the .ibadr file). It fails with not_found for a
/// missing file and with parse for files without the signatures, of version 3 or later, or with lengths that do
/// not agree.
[[nodiscard]] Result<IbDumpInfo> read_ib_dump(const std::filesystem::path& file);

/// Opens an IsoBuster debug dump as a disc image: blocks of 2048 bytes or of a disk (512, 1024, 4096) give one Mode 1
/// track of 2048-byte sectors; blocks of 2336 bytes give one Mode 2 track; blocks of 2352 bytes give one track whose
/// mode comes from the first stored sector. The track ends at the size of the medium, or after the last stored LBA.
/// A block that the dump does not hold reads as zeros. When an LBA is stored more than once, the first block wins.
/// It fails with the errors of read_ib_dump().
[[nodiscard]] Result<std::unique_ptr<DiscImage>> open_ib_dump(const std::filesystem::path& file);

/// Writes the 2048-byte user data of the first Mode 1 or Mode 2 track of an image as a debug dump (version 2): each
/// sector once, in order, as IsoBuster dumps a drive. The .ibadr file goes next to the .ibdat file. The files are
/// written under temporary names and renamed at the end. The progress gives 0 to 1. It fails with invalid_argument
/// for an image without a data track, with the errors of the image, with io, and with conflict when cancel becomes
/// true.
[[nodiscard]] Result<void> write_ib_dump(const std::filesystem::path& ibdat, DiscImage& image,
                                         const std::function<void(f64)>& progress = {},
                                         const std::atomic<bool>* cancel = nullptr);

/// Gives the IBP checksum of a plain header block: a CRC-32 table (the reflected table of 04C11DB7h) used shifting
/// left, from the seed 22Bh.
[[nodiscard]] u32 ibp_checksum(std::span<const u8> block) noexcept;

}  // namespace dc::fs
