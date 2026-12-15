// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Amiga file systems OFS and FFS (AmigaDOS) on ADF floppy images.
///
/// The layout comes from public prose descriptions of AmigaDOS (the AmigaDOS manual and the "ADF format FAQ"):
///
/// - An ADF file holds the 512-byte blocks of the disk in order: 1760 blocks for a double-density disk (901120 bytes:
///   80 cylinders, 2 sides, 11 sectors) and 3520 blocks for a high-density disk (1802240 bytes, 22 sectors).
/// - Blocks 0 and 1 are the boot block: "DOS" and a flags byte (bit 0: FFS, bit 1: international names, bit 2:
///   directory cache), a checksum and the block of the root.
/// - All numbers are big-endian 32-bit values ("longs"). A header block has the type 2 (T_HEADER) at long 0, its
///   checksum at long 5 (the sum of all longs of the block is 0), a hash table of 72 longs from long 6, and the
///   secondary type in the last long: 1 for the root, 2 for a folder, -3 for a file, 3 for a soft link, -4 and 4 for
///   hard links to a file and to a folder.
/// - The root block is in the middle of the disk (block 880 on a double-density disk). The name of an entry is at byte
///   432 (a length byte, then at most 30 characters in ISO 8859-1). The date is at byte 420 (days from 1 January 1978,
///   minutes, ticks of 1/50 s). The next entry with the same hash is at byte 496, the parent at byte 500.
/// - A file header has the size at byte 324, the protection bits at byte 320, the comment at byte 328, the first data
///   blocks in its table (from the last long of the table backwards) and further blocks in extension blocks (type 16,
///   T_LIST) from byte 504.
/// - An FFS data block holds 512 bytes of the file. An OFS data block has a header of 24 bytes (type 8, the file
///   header, the sequence number, the data size, the next data block and the checksum) and 488 bytes of the file.
/// - The bitmap blocks of the root (byte 316) mark the free blocks with a set bit, from block 2.
///
/// The reader gives the same Entry values as the ISO 9660 reader. A hard link to a file reads the data of its target;
/// a hard link to a folder shows as an empty folder. The writer makes new OFS and FFS images with files
/// and folders, for the tests and to make new disks.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bytes of an Amiga block.
inline constexpr u32 kAmigaBlockBytes = 512;
/// The bytes of a double-density ADF image (1760 blocks).
inline constexpr u64 kAdfDoubleDensityBytes = 901120;
/// The bytes of a high-density ADF image (3520 blocks).
inline constexpr u64 kAdfHighDensityBytes = 1802240;

/// The facts of an Amiga volume.
struct AmigaInfo {
    std::string label;          ///< The name of the volume, in UTF-8.
    u8 dos_type{0};             ///< The flags byte after "DOS": 0 to 7.
    bool ffs{false};            ///< The Fast File System (bit 0), else the Old File System.
    bool international{false};  ///< International names (bit 1).
    bool dir_cache{false};      ///< Directory cache blocks (bit 2).
    bool bootable{false};       ///< The boot block has a valid checksum and boot code.
    u32 blocks{0};              ///< The blocks of the volume.
    u32 root_block{0};          ///< The block of the root.
    u32 free_blocks{0};         ///< The free blocks from the bitmap, or 0 when the bitmap is not valid.
    bool bitmap_valid{false};   ///< The bitmap flag of the root is set (-1).
    DateTime created;           ///< The creation date of the volume.
    DateTime modified;          ///< The last change of the volume.
    usize bad_checksums{0};     ///< The header blocks with a bad checksum that the reader skipped or read anyway.
};

/// The Amiga facts of a file or a folder.
struct AmigaFile {
    u32 header{0};        ///< The block of the header.
    s32 type{0};          ///< The secondary type: 2 folder, -3 file, 3 soft link, -4 or 4 hard link.
    u32 protection{0};    ///< The protection bits: bits 0 to 3 are delete, execute, write and read, set to deny.
    std::string comment;  ///< The comment (filenote), in UTF-8.
};

/// Gives the protection bits as AmigaDOS shows them, for example "----rwed" (a set flag of bits 4 to 7, and a clear
/// deny bit of bits 0 to 3, gives its letter).
[[nodiscard]] std::string amiga_protection_text(u32 protection);

/// An open Amiga volume. The source must live longer than the volume.
class AmigaVolume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const AmigaInfo& info() const noexcept { return info_; }
    /// Gives the root folder.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }
    /// Lists a folder, sorted by name (case is ignored).
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) const;
    /// Finds the entry of a path such as "/C/Dir". Case is ignored.
    [[nodiscard]] Result<Entry> find(std::string_view path) const;
    /// Reads bytes of a file from a byte offset. The read stops at the end of the file.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);
    /// Gives the Amiga facts of an entry.
    [[nodiscard]] Result<AmigaFile> file_info(const Entry& entry) const;
    /// Calls visit for each file and folder with its path, folders before their contents. visit returns false to stop.
    [[nodiscard]] Result<void> walk(
        const std::function<bool(const std::string& path, const Entry& entry)>& visit) const;

private:
    /// Lets open_amiga fill the volume.
    friend Result<AmigaVolume> open_amiga(BlockSource& source);

    /// One file or folder.
    struct Record {
        Entry entry;            ///< The entry, with the extents of its data (byte offsets in the image).
        AmigaFile file;         ///< The Amiga facts.
        u64 parent{0};          ///< The Entry::id of the parent folder (0 is the root).
        std::vector<u64> kids;  ///< The Entry::id values of the contents of a folder.
    };

    /// Keeps the source.
    explicit AmigaVolume(BlockSource& source) noexcept : source_(&source) {}

    /// Reads the entries of the hash table of a folder header, and their contents.
    [[nodiscard]] Result<void> read_folder(u32 block, u64 id, u32 depth);
    /// Gives the contents of a folder by its Entry::id.
    [[nodiscard]] const std::vector<u64>& kids_of(u64 id) const noexcept;

    BlockSource* source_;
    AmigaInfo info_;
    Entry root_;
    std::vector<u64> root_kids_;
    std::vector<Record> records_;  ///< The entries, by Entry::id - 1.
    std::vector<bool> seen_;       ///< The header blocks that the reader read already.
};

/// Tells if a source holds an Amiga volume: blocks 0 and 1 start with "DOS" and a flags byte from 0 to 5, and the
/// root block has the right types and checksum. Give a source with blocks of 1 or 512 bytes.
[[nodiscard]] bool has_amiga(BlockSource& source);

/// Opens the Amiga volume of a source. It reads the root and all folders. It fails with parse for a source without
/// an OFS or FFS volume, and with unsupported for the long-name types DOS\6 and DOS\7.
[[nodiscard]] Result<AmigaVolume> open_amiga(BlockSource& source);

/// A file or folder for make_adf_image().
struct AmigaNewFile {
    std::string path;      ///< The path in the volume, for example "S/Startup-Sequence". Folders end without a slash.
    bool folder{false};    ///< True for a folder.
    std::vector<u8> data;  ///< The bytes of a file.
    std::string comment;   ///< The comment, at most 79 characters.
};

/// The settings of a new ADF image.
struct AdfOptions {
    std::string label{"Empty"};  ///< The name of the volume, at most 30 characters.
    bool ffs{true};              ///< FFS (DOS\1), else OFS (DOS\0).
    bool international{false};   ///< Set the international flag.
    bool high_density{false};    ///< 3520 blocks, else 1760.
    DateTime date;               ///< The date of the volume and of the entries. Not set: 1 January 1978.
};

/// Makes a new ADF image with files and folders. The parent folder of a path must come before it in files. It fails
/// with invalid_argument for a bad name, a missing parent or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_adf_image(const AdfOptions& options, std::span<const AmigaNewFile> files);

}  // namespace dc::fs
