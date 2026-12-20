// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// CP/M 2.2 and CP/M 3 file systems on floppy disk images.
///
/// The layout comes from the public format notes of John Elliott (seasip.info: "CP/M 2.2 disc format", "CP/M 3.1
/// disc format", "Amstrad disc formats" and "Sector skewing"):
///
/// - A disk has reserved tracks (OFF), then the data blocks of 1, 2, 4, 8 or 16 KiB. The directory takes the first
///   blocks. The disk does not store its parameters: each format comes from a table.
/// - A directory entry has 32 bytes: the user number (0 to 15; E5h is a deleted entry; 20h a disk label; 21h date
///   stamps; 16 to 31 passwords), the name (8 bytes) and the type (3 bytes) in 7-bit ASCII (the top bit of the first
///   type byte marks a read-only file, of the second a system file), EX, S1, S2, RC and 16 bytes of block numbers:
///   16 numbers of 8 bits when the disk has fewer than 256 blocks, else 8 numbers of 16 bits (low byte first).
/// - The extent mask EXM is the block size / 1 KiB − 1 with 8-bit numbers, else the block size / 2 KiB − 1. An entry
///   holds the extent number ((32 × S2) + EX) / (EXM + 1); its last records are (EX & EXM) × 128 + RC. A file length
///   is a multiple of 128 bytes. A block number 0 is a part of the file without storage.
/// - Software skew: a format can list the physical sector of each logical sector of a track.
///
/// The image is the sectors in order: cylinder by cylinder, side by side, as decode_hfe(), decode_d88() and the raw
/// image files give them. A double-sided format numbers its tracks side by side (cylinder 0 head 0, cylinder 0 head 1,
/// and so on).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/volume.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The parameters of a CP/M disk format.
struct CpmFormat {
    std::string_view name;      ///< The name, for example "Amstrad CPC data".
    u32 cylinders{40};          ///< The cylinders.
    u32 heads{1};               ///< The sides.
    u32 sectors{9};             ///< The sectors of a track.
    u32 sector_bytes{512};      ///< The bytes of a sector.
    u32 reserved_tracks{0};     ///< The tracks before the data (OFF).
    u32 block_bytes{1024};      ///< The bytes of a block: 1024 to 16384.
    u32 directory_entries{64};  ///< The entries of the directory (DRM + 1).
    std::span<const u8> skew;   ///< The physical sector (from 0) of each logical sector of a track, or empty.

    /// Gives the bytes of the disk.
    [[nodiscard]] u64 bytes() const noexcept { return u64{cylinders} * heads * sectors * sector_bytes; }
    /// Gives the blocks of the data area (DSM + 1).
    [[nodiscard]] u32 blocks() const noexcept;
    /// Tells if block numbers have 16 bits.
    [[nodiscard]] bool wide_blocks() const noexcept { return blocks() > 256; }
    /// Gives the extent mask EXM.
    [[nodiscard]] u32 extent_mask() const noexcept;
};

/// Gives the known formats: the IBM 8-inch single-density disk (the reference format of CP/M), the Amstrad CPC
/// system and data formats, the Amstrad PCW and Spectrum +3 formats of 180 KB and 720 KB, and the PCW16 format of
/// 1.44 MB.
[[nodiscard]] std::span<const CpmFormat> cpm_formats() noexcept;

/// Finds a known format by its name. It gives nullptr for an unknown name.
[[nodiscard]] const CpmFormat* find_cpm_format(std::string_view name) noexcept;

/// The CP/M facts of a file.
struct CpmFile {
    u32 user{0};            ///< The user number: 0 to 15.
    std::string name;       ///< The name and the type, for example "STAT.COM".
    bool read_only{false};  ///< The read-only attribute.
    bool system{false};     ///< The system (hidden) attribute.
    bool archived{false};   ///< The archive attribute of CP/M 3.
    u32 records{0};         ///< The 128-byte records of the file.
};

/// An open CP/M volume. The source must live longer than the volume. User 0 files are in the root folder; the files
/// of user n are in the folder "USER n".
class CpmVolume final : public Volume {
public:
    /// Gives the format of the volume.
    [[nodiscard]] const CpmFormat& format() const noexcept { return *format_; }
    /// Gives the label of a CP/M 3 disk, or an empty text.
    [[nodiscard]] const std::string& label() const noexcept { return label_; }
    /// Lists a folder: the user folders first, then the files sorted by name.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;
    /// Finds the entry of a path such as "/USER 3/GAME.COM". Case is ignored.
    [[nodiscard]] Result<Entry> find(std::string_view path) override;
    /// Reads bytes of a file from a byte offset. A part without storage reads as zeros.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;
    /// Gives the CP/M facts of a file.
    [[nodiscard]] Result<CpmFile> file_info(const Entry& file) const;
    /// Calls visit for each file with its path. visit returns false to stop.
    [[nodiscard]] Result<void> walk(const Visitor& visit) override;

private:
    /// Lets open_cpm fill the volume.
    friend Result<CpmVolume> open_cpm(BlockSource& source, const CpmFormat& format);

    /// One file of the directory.
    struct Record {
        Entry entry;   ///< The entry, with the extents of its data (byte offsets in the image).
        CpmFile file;  ///< The CP/M facts.
    };

    /// Keeps the source and the format.
    CpmVolume(BlockSource& source, const CpmFormat& format) noexcept : source_(&source), format_(&format) {}

    BlockSource* source_;
    const CpmFormat* format_;
    std::string label_;
    std::vector<Record> records_;  ///< The files, by Entry::id - 1.
};

/// Opens the CP/M volume of a source with a format. It fails with invalid_argument when the source is smaller than
/// the format, and with parse when the directory has entries that are not valid.
[[nodiscard]] Result<CpmVolume> open_cpm(BlockSource& source, const CpmFormat& format);

/// Finds the format of a CP/M disk among the known formats of its size: the format whose directory has valid entries
/// and the most files. It fails with not_found when no format fits.
[[nodiscard]] Result<const CpmFormat*> detect_cpm_format(BlockSource& source);

/// A file to put on a new CP/M image.
struct CpmNewFile {
    u32 user{0};            ///< The user number: 0 to 15.
    std::string name;       ///< The name and the type, for example "STAT.COM": 1 to 8 and 0 to 3 characters.
    bool read_only{false};  ///< The read-only attribute.
    bool system{false};     ///< The system (hidden) attribute.
    std::vector<u8> data;   ///< The bytes. The last record is filled to 128 bytes with 1Ah (CTRL-Z).
};

/// Makes a CP/M image of a format with the files, and a CP/M 3 disk label when the label is not empty. The image is
/// E5h (a formatted disk) apart from the directory and the data. The reserved tracks hold no system, so the disk does
/// not start the computer. Names become capitals. It fails with invalid_argument for a bad format, a bad user number,
/// a bad name or label (a character that is not printable ASCII, or one of < > . , ; : = ? * [ ] / and space), two
/// files with the same user and name, too many directory entries, or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_cpm_image(const CpmFormat& format, std::span<const CpmNewFile> files,
                                                     std::string_view label = {});

}  // namespace dc::fs
