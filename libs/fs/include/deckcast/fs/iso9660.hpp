// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader for the ISO 9660 file system of CDs, DVDs and ISO files, with the Joliet extension
/// for long Unicode names. It reads the volume descriptors, the folders and the files, also files
/// of 4 GiB and more in more than one extent. It does not change the source.
///
/// The reader is safe on damaged data: a bad record ends the folder, walk does not read a folder
/// two times, and the depth, the folder size and the number of entries have limits.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>

#include <cstdint>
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
};

/// The facts of the volume, from the primary volume descriptor.
struct VolumeInfo {
    std::string label;               ///< The volume identifier, for example "BACKUP_2026". Joliet gives the long label.
    std::string system;              ///< The system identifier.
    std::string volume_set;          ///< The volume set identifier.
    std::string publisher;           ///< The publisher identifier.
    std::string preparer;            ///< The data preparer identifier, often the program that made the image.
    std::string application;         ///< The application identifier.
    std::string copyright_file;      ///< The name of the copyright file in the root folder.
    std::string abstract_file;       ///< The name of the abstract file in the root folder.
    std::string bibliographic_file;  ///< The name of the bibliographic file in the root folder.
    u64 block_count{0};              ///< The volume space size in blocks.
    u32 block_size{0};               ///< The logical block size, nearly always 2048.
    DateTime created;                ///< The creation date of the volume.
    DateTime modified;               ///< The modification date of the volume.
    DateTime expires;                ///< The date after which the volume is out of date. Not set on most volumes.
    DateTime effective;              ///< The date from which the volume can be used.
    bool joliet{false};              ///< True when the reader uses the Joliet names and identifiers.
    int joliet_level{0};             ///< The Joliet level, 1 to 3, or 0 without Joliet.
    bool rock_ridge{false};          ///< True when the reader uses the Rock Ridge names, modes, links and dates.
};

/// The limits of the reader, against damaged or hostile images.
struct ReadLimits {
    int max_depth{64};                ///< The deepest folder that the reader opens.
    usize max_entries{1'000'000};     ///< The largest number of entries in one folder.
    u64 max_folder_bytes{64u << 20};  ///< The largest folder, in bytes of records.
};

/// Options for open_iso9660.
struct IsoOptions {
    u64 session_start{0};      ///< The first block of the session. The volume descriptors start 16 blocks after it.
    bool prefer_joliet{true};  ///< Use the Joliet names when the volume has them (and no Rock Ridge is used).
    /// Use the Rock Ridge names, modes, symbolic links and dates when the volume has them. They keep the POSIX names
    /// and win over Joliet. The folders that Rock Ridge moved away (deeper than 8 levels) show at their real place.
    bool prefer_rock_ridge{true};
    ReadLimits limits;  ///< The limits of the reader.
};

/// An open ISO 9660 volume. The source must live longer than the volume.
class IsoVolume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const VolumeInfo& info() const noexcept { return info_; }

    /// Gives the root folder.
    [[nodiscard]] const Entry& root() const noexcept { return root_; }

    /// Lists a folder. The list has no "." and ".." entries. A damaged folder gives the entries
    /// before the damage; damaged() then tells that the list is not complete.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder);

    /// Finds an entry from a path such as "/PHOTOS/IMG_0412.JPG". The names must match exactly.
    [[nodiscard]] Result<Entry> find(std::string_view path);

    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result
    /// is the number of bytes read.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out);

    /// Visits all entries below the root, depth first, with the path of each entry such as
    /// "/PHOTOS/IMG_0412.JPG". visit gives false to stop the walk. A folder that the walk saw
    /// already (a loop in a damaged image) and a folder deeper than the limit are not opened.
    [[nodiscard]] Result<void> walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit);

    /// Tells if the last list found damaged records.
    [[nodiscard]] bool damaged() const noexcept { return damaged_; }

private:
    /// Lets open_iso9660 fill the volume.
    friend Result<IsoVolume> open_iso9660(BlockSource& source, const IsoOptions& options);

    /// Keeps the source and the options.
    IsoVolume(BlockSource& source, IsoOptions options) noexcept;

    /// Reads the System Use entries of a record (and their continuation areas) into an entry: the name (NM), the
    /// mode (PX), the link (SL), the modification date (TF) and a moved folder (CL). Gives false for an entry that
    /// Rock Ridge hides (RE: the moved folder at its parking place).
    [[nodiscard]] Result<bool> apply_rock_ridge(std::span<const u8> system_use, Entry& entry);

    BlockSource* source_;
    IsoOptions options_;
    VolumeInfo info_;
    Entry root_;
    bool damaged_{false};
    usize susp_skip_{0};  ///< The bytes to skip at the start of each System Use area (the SP entry of the root).
};

/// Opens the ISO 9660 volume of a source. The source block size must be 2048 bytes. A source
/// without a primary volume descriptor gives ErrorCode::parse.
[[nodiscard]] Result<IsoVolume> open_iso9660(BlockSource& source, const IsoOptions& options = {});

/// Tells if a source has an ISO 9660 volume at a session start: "CD001" in block 16.
[[nodiscard]] bool has_iso9660(BlockSource& source, u64 session_start = 0);

/// Reads the 7-byte date of a directory record. Exposed for the tests.
[[nodiscard]] DateTime parse_record_date(std::span<const u8, 7> bytes) noexcept;

/// Reads the 17-byte text date of a volume descriptor. Exposed for the tests.
[[nodiscard]] DateTime parse_volume_date(std::span<const u8, 17> bytes) noexcept;

/// Converts a Joliet name (UCS-2 or UTF-16, big-endian) to UTF-8. Exposed for the tests.
[[nodiscard]] std::string joliet_to_utf8(std::span<const u8> bytes);

}  // namespace dc::fs
