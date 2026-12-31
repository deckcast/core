// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The interface of all file system readers: a volume has a root folder, and the caller can list a folder, find an
/// entry by its path, read a file and walk all entries. Each reader (ISO 9660, UDF, FAT, NTFS, HFS and others)
/// derives from Volume. A caller that does not need the facts of one file system keeps a Volume& or a
/// std::unique_ptr<Volume>.
///
/// Volume gives find() and walk() from list(). A reader overrides them only when its layout needs another rule, for
/// example a flat disk whose names can contain "/".
///
/// A reader of a writable file system can also give its free space and an erase plan (free_space(), erase_plan()).
/// The plan only tells what to write; the reader never writes to its source.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// A date and a time from the file system, in the local time of the writer, with its offset from UTC.
struct DateTime {
    int year{0};            ///< The year, for example 2026. 0 when the date is not set.
    int month{0};           ///< 1 to 12.
    int day{0};             ///< 1 to 31.
    int hour{0};            ///< 0 to 23.
    int minute{0};          ///< 0 to 59.
    int second{0};          ///< 0 to 59.
    int utc_offset_min{0};  ///< The offset from UTC in minutes, from -720 to 780.

    /// Tells if the date is set.
    [[nodiscard]] bool valid() const noexcept { return year != 0; }
    /// Compares all fields.
    friend bool operator==(const DateTime&, const DateTime&) = default;
};

/// A run of blocks that holds data of a file.
struct Extent {
    u64 block{0};   ///< The first block, from the start of the source.
    u64 length{0};  ///< The length in bytes.
};

/// The attribute bits of a file on a CD-ROM XA volume (Entry::xa_attributes).
enum XaAttribute : u16 {
    kXaAttrForm2 = 0x1000,        ///< The file has Mode 2 Form 2 sectors.
    kXaAttrInterleaved = 0x2000,  ///< The sectors of the file are interleaved (sound with video or data).
    kXaAttrCdda = 0x4000,         ///< The file is a part of a CD-DA track.
};

/// A file or a folder.
struct Entry {
    std::string name;             ///< The name in UTF-8, without the ";1" version.
    bool folder{false};           ///< True for a folder.
    bool hidden{false};           ///< The "existence" bit: the writer asked to hide the entry.
    u64 size{0};                  ///< The size in bytes. For a folder, the size of its records.
    DateTime modified;            ///< The date of the record.
    std::vector<Extent> extents;  ///< Where the data is. A file of 4 GiB or more has more than one extent.
    std::vector<u8> data;         ///< The data of a small UDF file that its file entry keeps. Empty for ISO 9660.
    u32 mode{0};                  ///< The POSIX file mode of Rock Ridge (type and permissions), or 0 without it.
    std::string link;             ///< The target of a Rock Ridge symbolic link, for example "../lib/a.so", or empty.
    u64 id{0};                    ///< The node ID of the file system (the HFS catalog node ID), or 0.
    u16 xa_attributes{0};         ///< The XaAttribute bits of a CD-ROM XA record, or 0 without one.
    u8 xa_file{0};                ///< The file number of a CD-ROM XA record.
};

/// A write of bytes at a byte offset of the source of a volume.
struct BytePatch {
    u64 offset{0};          ///< The byte offset in the source.
    std::vector<u8> bytes;  ///< The bytes to write there.
};

/// What a secure erase of a file or a folder writes (Volume::erase_plan()). First the caller writes over each range of
/// data, then it writes the patches.
struct ErasePlan {
    /// The byte ranges of all clusters of the files and the folders, with the slack after the end of each file.
    /// Extent::block is a byte offset in the source. The ranges do not overlap.
    std::vector<Extent> data;
    /// The writes that delete the entries and free their clusters. Empty when the reader cannot delete entries: then
    /// the files stay in their folders with the new data.
    std::vector<BytePatch> remove;
    /// The paths whose data the plan does not reach, each with the reason, for example a small NTFS file that its MFT
    /// record keeps.
    std::vector<std::string> kept;
    u64 files{0};    ///< The files in the plan.
    u64 folders{0};  ///< The folders in the plan, with the folder of the path when it is one.
    u64 bytes{0};    ///< The bytes of the files (their sizes, not their clusters).
};

/// The limits of the reader, against damaged or hostile images.
struct ReadLimits {
    int max_depth{64};                ///< The deepest folder that the reader opens.
    usize max_entries{1'000'000};     ///< The largest number of entries in one folder.
    u64 max_folder_bytes{64u << 20};  ///< The largest folder, in bytes of records.
};
/// The order in which Volume::walk() visits the entries.
enum class WalkOrder : u8 {
    /// Each entry, then the contents of the entry when it is a folder, before the next entry of the same folder.
    depth_first,
    /// All entries of a folder, then the contents of its subfolders, in the order of the folder.
    folder_first,
};

/// A file system: a tree of folders and files that starts at a root folder. One Volume must be used by one thread
/// at a time.
class Volume {
public:
    /// The function that walk() calls for each entry, with the path from the root ("/a/b.txt"). It gives false to
    /// stop the walk.
    using Visitor = std::function<bool(const std::string& path, const Entry& entry)>;

    /// Releases the volume.
    virtual ~Volume();

    /// Gives the root folder.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }

    /// Gives the entries of a folder of this volume. It fails with invalid_argument for an entry that is not a
    /// folder.
    [[nodiscard]] virtual Result<std::vector<Entry>> list(const Entry& folder) = 0;

    /// Reads bytes of a file from a byte offset into out. It gives the number of bytes that it read: fewer than
    /// out.size() only at the end of the file.
    [[nodiscard]] virtual Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) = 0;

    /// Finds an entry by its path from the root, for example "/docs/a.txt". The empty path and "/" give the root.
    /// The default compares each part of the path with names_match() and fails with not_found when a part is not in
    /// its folder, or when the path is deeper than max_depth().
    [[nodiscard]] virtual Result<Entry> find(std::string_view path);

    /// Calls visit for each entry of the volume, in the order of walk_order(). It does not open a folder two times
    /// (see folder_key()) and does not go deeper than max_depth(). A failed list() stops the walk and gives its
    /// error.
    [[nodiscard]] virtual Result<void> walk(const Visitor& visit);

    /// Gives the byte ranges of the free clusters, joined where they follow each other. Extent::block is a byte offset
    /// in the source. The default fails with unsupported.
    [[nodiscard]] virtual Result<std::vector<Extent>> free_space();

    /// Gives what a secure erase of files and folders writes: the ranges of their data and of the data below each
    /// folder, and the patches that delete them. One plan for all paths keeps the changes of a shared FAT sector or
    /// bitmap sector together. No path, or the root folder, gives invalid_argument; a path that is not there gives
    /// not_found. A file system without erase plans gives unsupported.
    [[nodiscard]] Result<ErasePlan> erase_plan(const std::vector<std::string>& paths);
    /// Gives the erase plan of one file or folder (see the list form).
    [[nodiscard]] Result<ErasePlan> erase_plan(std::string_view path);

protected:
    /// Makes a volume with an empty root. The reader sets root_ when it opens the file system.
    Volume() = default;
    /// Copies a volume. Only a derived reader copies, so that a copy does not cut a reader to its base.
    Volume(const Volume&) = default;
    /// Moves a volume.
    Volume(Volume&&) noexcept = default;
    /// Copies a volume.
    Volume& operator=(const Volume&) = default;
    /// Moves a volume.
    Volume& operator=(Volume&&) noexcept = default;

    /// Tells if a name in a path agrees with the name of an entry. The default compares the bytes. A reader of a
    /// file system that ignores case overrides it.
    [[nodiscard]] virtual bool names_match(std::string_view entry_name, std::string_view path_part) const;

    /// Gives the deepest folder level that find() and walk() open. The default is 64.
    [[nodiscard]] virtual int max_depth() const noexcept;

    /// Gives the order of walk(). The default is WalkOrder::depth_first.
    [[nodiscard]] virtual WalkOrder walk_order() const noexcept;

    /// Tells if walk() opens a folder entry. The default gives entry.folder.
    [[nodiscard]] virtual bool can_open(const Entry& entry) const noexcept;

    /// Gives the key that walk() uses to open a folder only one time, or no key to open the folder always. The
    /// default gives entry.id.
    [[nodiscard]] virtual std::optional<u64> folder_key(const Entry& entry) const noexcept;

    /// Tells walk() what to do with a folder deeper than max_depth(). The default skips the folder and gives
    /// success. A reader that treats a deep folder as damage gives an error, and the walk stops with it.
    [[nodiscard]] virtual Result<void> too_deep(const Entry& folder);

    /// Makes the erase plan of erase_plan() for paths that are not the root. The caller joins the data ranges. The
    /// default fails with unsupported.
    [[nodiscard]] virtual Result<ErasePlan> plan_erase(const std::vector<std::string>& paths);

    Entry root_;  ///< The root folder. The reader sets it when it opens the file system.

private:
    /// Walks the volume with WalkOrder::depth_first.
    [[nodiscard]] Result<void> walk_depth_first(const Visitor& visit);
    /// Walks the volume with WalkOrder::folder_first.
    [[nodiscard]] Result<void> walk_folder_first(const Visitor& visit);
};

}  // namespace dc::fs
