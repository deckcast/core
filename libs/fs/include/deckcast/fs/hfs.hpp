// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// An HFS reader (the Mac OS Standard file system), from "Inside Macintosh: Files", chapter 2 (Apple, 1992): the
/// master directory block, the catalog B-tree and the extents overflow B-tree. It reads HFS volumes on Mac CDs, on
/// hybrid ISO 9660 and HFS CDs (inside an Apple partition map) and in floppy and disk images. It reads the data fork
/// of each file; the resource fork and the Finder type and creator are in HfsFile. It does not read HFS+ (an HFS
/// volume that wraps an HFS+ volume fails with unsupported; hfsplus.hpp reads it). The reader gives the same Entry
/// values as the ISO 9660 reader, so that the image browser can use it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The facts of an HFS volume, from its master directory block.
struct HfsInfo {
    std::string label;  ///< The volume name in UTF-8, for example "Mac CD".
    u64 offset{0};      ///< The byte offset of the volume in the source (the start of its partition).
    u32 block_size{0};  ///< The allocation block size in bytes.
    u32 blocks{0};      ///< The allocation blocks of the volume.
    u32 files{0};       ///< The files of the volume.
    u32 folders{0};     ///< The folders of the volume, without the root folder.
    DateTime created;   ///< The creation date (local time of the Mac that made the volume).
    DateTime modified;  ///< The date of the last change.
};

/// The Mac facts of a file: the Finder type and creator, and the size of the resource fork.
struct HfsFile {
    std::string type;      ///< The Finder file type, for example "TEXT" (4 Mac Roman characters).
    std::string creator;   ///< The Finder creator, for example "ttxt".
    u64 resource_size{0};  ///< The bytes of the resource fork.
};

/// An open HFS volume. The source must live longer than the volume. For HFS, Extent::block of an Entry is a byte
/// offset in the source, not a block number, because an allocation block does not always start at a source block.
class HfsVolume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const HfsInfo& info() const noexcept { return info_; }
    /// Gives the root folder.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }
    /// Lists a folder by name. A "/" in an HFS name becomes ":" (as the Finder shows it), so that each name is one
    /// part of a path.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder);
    /// Finds an entry from a path such as "/System Folder/Finder". The names must match exactly.
    [[nodiscard]] Result<Entry> find(std::string_view path);
    /// Reads bytes of the data fork of a file from a byte offset. The read stops at the end of the fork; the result
    /// is the number of bytes read.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);
    /// Reads bytes of the resource fork of a file, as read() does for the data fork.
    [[nodiscard]] Result<usize> read_resource(const Entry& file, u64 offset, std::span<u8> out);
    /// Gives the Mac facts of a file (an entry from list() or find()).
    [[nodiscard]] Result<HfsFile> file_info(const Entry& file) const;
    /// Visits all entries below the root, depth first, with the path of each entry. visit gives false to stop.
    [[nodiscard]] Result<void> walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit);

    /// One catalog record of a file or a folder.
    struct Record {
        u32 parent{0};             ///< The catalog node ID of the parent folder.
        u32 id{0};                 ///< The catalog node ID of the file or the folder.
        Entry entry;               ///< The entry, with the extents of the data fork.
        std::vector<Extent> rsrc;  ///< The extents of the resource fork (byte offsets).
        HfsFile mac;               ///< The Finder facts of a file.
    };

private:
    /// Lets open_hfs fill the volume.
    friend Result<HfsVolume> open_hfs(BlockSource& source, const ReadLimits& limits);

    /// Keeps the source and the limits.
    HfsVolume(BlockSource& source, ReadLimits limits) noexcept;

    /// Reads bytes at a byte offset of the source.
    [[nodiscard]] Result<void> read_bytes(u64 offset, std::span<u8> out) const;
    /// Reads bytes of a fork from its extents.
    [[nodiscard]] Result<usize> read_fork(const std::vector<Extent>& extents, u64 size, u64 offset,
                                          std::span<u8> out) const;
    /// Finds the record of an entry from its catalog node ID (Entry::id).
    [[nodiscard]] Result<const Record*> record_of(const Entry& entry) const;

    BlockSource* source_;
    ReadLimits limits_;
    HfsInfo info_;
    Entry root_;
    std::vector<Record> records_;         // All files and folders, from the catalog.
    std::multimap<u32, usize> children_;  // Parent ID to the index in records_.
    std::map<u32, usize> ids_;            // Catalog node ID to the index in records_.
};

/// Opens the HFS volume of a source: at byte 1024 (the master directory block), or in the first "Apple_HFS"
/// partition of an Apple partition map. It reads the whole catalog. It fails with parse for a source without HFS,
/// and with unsupported for an HFS volume that wraps HFS+.
[[nodiscard]] Result<HfsVolume> open_hfs(BlockSource& source, const ReadLimits& limits = {});

/// Tells if a source has an HFS volume (at byte 1024 or in an Apple partition map).
[[nodiscard]] bool has_hfs(BlockSource& source);

/// Gives the UTF-8 text of Mac Roman bytes.
[[nodiscard]] std::string mac_roman_to_utf8(std::span<const u8> bytes);

}  // namespace dc::fs
