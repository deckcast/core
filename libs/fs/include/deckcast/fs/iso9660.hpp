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
#include <deckcast/fs/volume.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The kinds of folder tree that an ISO 9660 volume can have.
enum class IsoTreeKind {
    iso9660,        ///< The tree of the primary volume descriptor, with the ISO 9660 names.
    rock_ridge,     ///< The tree of the primary volume descriptor, with the Rock Ridge names, modes and links.
    joliet,         ///< The tree of a Joliet descriptor (Unicode names).
    enhanced,       ///< The tree of an enhanced volume descriptor (ISO 9660:1999, names up to 207 characters).
    supplementary,  ///< The tree of a supplementary volume descriptor with another character set.
};

/// One folder tree of an ISO 9660 volume. The trees of a volume usually point to the same file data.
struct IsoTree {
    IsoTreeKind kind{IsoTreeKind::iso9660};  ///< The kind of the tree.
    int joliet_level{0};                     ///< The Joliet level, 1 to 3, or 0 for another kind.
    u64 descriptor{0};                       ///< The block of the volume descriptor of the tree.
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
    /// All folder trees of the volume, in the order of their descriptors. Two descriptors of the same kind give two
    /// trees, also when they point to the same folders.
    std::vector<IsoTree> trees;
    usize tree{0};  ///< The tree that the reader uses: an index into trees.
};

/// Options for open_iso9660.
struct IsoOptions {
    u64 session_start{0};      ///< The first block of the session. The volume descriptors start 16 blocks after it.
    bool prefer_joliet{true};  ///< Use the Joliet names when the volume has them (and no Rock Ridge is used).
    /// Use the Rock Ridge names, modes, symbolic links and dates when the volume has them. They keep the POSIX names
    /// and win over Joliet. The folders that Rock Ridge moved away (deeper than 8 levels) show at their real place.
    bool prefer_rock_ridge{true};
    /// The tree to open: an index into VolumeInfo::trees. When it is set, the reader ignores the two preferences.
    std::optional<usize> tree;
    ReadLimits limits;  ///< The limits of the reader.
};

/// An open ISO 9660 volume. The source must live longer than the volume.
class IsoVolume final : public Volume {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const VolumeInfo& info() const noexcept { return info_; }

    /// Lists a folder. The list has no "." and ".." entries. A damaged folder gives the entries
    /// before the damage; damaged() then tells that the list is not complete.
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;

    /// Reads bytes of a file from a byte offset. The read stops at the end of the file; the result
    /// is the number of bytes read.
    [[nodiscard]] Result<usize> read(const Entry& file, u64 offset, std::span<u8> out) override;

    /// Tells if the last list found damaged records.
    [[nodiscard]] bool damaged() const noexcept { return damaged_; }

protected:
    /// Gives the depth limit of the read limits.
    [[nodiscard]] int max_depth() const noexcept override;
    /// Gives WalkOrder::folder_first: all entries of a folder, then its subfolders.
    [[nodiscard]] WalkOrder walk_order() const noexcept override;
    /// Opens a folder that has an extent.
    [[nodiscard]] bool can_open(const Entry& entry) const noexcept override;
    /// Gives the first block of the folder, so that a folder that points to itself is not opened again.
    [[nodiscard]] std::optional<u64> folder_key(const Entry& entry) const noexcept override;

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
    bool damaged_{false};
    usize susp_skip_{0};  ///< The bytes to skip at the start of each System Use area (the SP entry of the root).
};

/// Opens the ISO 9660 volume of a source. The source block size must be 2048 bytes. A source
/// without a primary volume descriptor gives ErrorCode::parse, and a tree that the volume does not have
/// gives ErrorCode::not_found.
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
