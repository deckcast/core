// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader of XDVDFS, the file system of Xbox and Xbox 360 game discs. The layout comes from the public description
/// "XDVDFS v0.2" of Andrew de Quincey (2002). All numbers are little-endian and the sectors have 2048 bytes.
///
/// Sector 32 of the game partition has the volume descriptor: a signature of 20 characters at each end, the sector and
/// the size of the root folder, and the date. A folder is a table of entries that make a binary tree by name: each
/// entry has the place of its left and its right entry in the table, the first sector, the size, the attributes and the
/// name.
///
/// A full disc image has a small video partition first and the game partition after it, at one of the places of
/// kXdvdfsPartitions. An image of the game partition alone (an "XISO") has the volume at byte 0.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/record_volume.hpp>

#include <array>
#include <optional>

namespace dc::fs {

/// The byte offsets where a game partition can start: the game partition alone, an Xbox 360 disc of the third layout
/// (XGD3), an Xbox 360 disc of the second layout (XGD2), and an Xbox disc (XGD1).
inline constexpr std::array<u64, 4> kXdvdfsPartitions{0, 0x02080000, 0x0FD90000, 0x18300000};

/// The facts of an XDVDFS volume.
struct XdvdfsInfo {
    u64 partition{0};     ///< The byte offset of the game partition in the source.
    DateTime created;     ///< The date of the volume (UTC).
    bool damaged{false};  ///< The reader left out a damaged folder or entry.
};

/// The facts that XDVDFS keeps for an entry.
struct XdvdfsFile {
    u8 attributes{0};  ///< The FAT attributes: 01h read only, 02h hidden, 04h system, 10h folder, 20h archive.
};

/// An open XDVDFS volume. The source must live longer than the volume.
class XdvdfsVolume final : public RecordVolume<XdvdfsFile> {
public:
    /// Gives the facts of the volume.
    [[nodiscard]] const XdvdfsInfo& info() const noexcept { return info_; }

private:
    /// Lets open_xdvdfs fill the volume.
    friend Result<XdvdfsVolume> open_xdvdfs(BlockSource& source);

    /// Keeps the source.
    explicit XdvdfsVolume(BlockSource& source) noexcept : RecordVolume(source) {}

    /// Reads the table of a folder at a byte offset and adds its entries, in the order of their names, to the folder
    /// with the ID.
    [[nodiscard]] Result<void> read_folder(u64 offset, u64 bytes, u64 folder);

    XdvdfsInfo info_;
};

/// Gives the byte offset of the game partition of a source, or nothing when it has no XDVDFS volume.
[[nodiscard]] std::optional<u64> find_xdvdfs(BlockSource& source);

/// Opens the XDVDFS volume of a source and reads all its folders. It fails with parse for a source without one and with
/// the errors of the source.
[[nodiscard]] Result<XdvdfsVolume> open_xdvdfs(BlockSource& source);

}  // namespace dc::fs
