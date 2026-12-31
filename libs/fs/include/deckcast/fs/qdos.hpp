// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A reader and a maker of the 8-inch floppies of the Fairlight CMI Series I, II and IIx (the QDOS system). QDOS keeps
/// its files as Motorola MDOS does. The layout comes from chapter 24 and appendix G of the public "MDOS 3.0 User's
/// Guide" of Motorola. It was checked against 129 public images of CMI disks. No program source was read.
///
/// The layout (all the values are most significant byte first):
/// - The disk has 77 cylinders with 26 sectors of 128 bytes on each side: 2002 sectors on one side, or 4004 on two. A
///   cluster is 4 sectors.
/// - Sector 0 holds the ID of the disk: the name (bytes 0 to 7), the version (8 and 9), the revision (10 and 11), the
///   date (12 to 17) and the name of the user (18 to 37).
/// - Sector 1 is the cluster allocation table: one bit for each cluster, bit 7 of byte 0 first. 1 is a cluster in use,
///   and the bits past the end of the disk are 1. Sector 2 is a table with the clusters that must not be used.
/// - Sectors 3 to 22 are the directory: 8 entries of 16 bytes in each sector. An entry has the name (8 characters), the
///   suffix (2 characters), the first sector of the file, the attributes, and 2 zero bytes. An entry that was never
///   used starts with 0, and a deleted one with FFh. The place of a name comes from a hash (see
///   qdos_directory_sector()): the system starts to look there and stops at the first entry that was never used.
/// - The first sector of a file is its retrieval information block (RIB): up to 57 segments of 16 bits. Bits 0 to 9
///   are the first cluster, and bits 10 to 14 are the count of clusters - 1. A word with bit 15 set ends the list and
///   holds the number of the last sector of the data, from 0. The data starts in the sector after the RIB.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/record_volume.hpp>
#include <deckcast/fs/volume.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

/// The bytes of a QDOS sector.
inline constexpr u32 kQdosSectorBytes = 128;
/// The bytes of the image of a disk with data on one side, and on two sides.
inline constexpr u64 kQdosSingleSidedBytes = u64{77} * 26 * kQdosSectorBytes;
inline constexpr u64 kQdosDoubleSidedBytes = kQdosSingleSidedBytes * 2;
/// The attribute of a file whose clusters follow each other. The CMI sets it on each file that it saves.
inline constexpr u16 kQdosContiguous = 0x1000;
/// The attributes that keep a file from being deleted and from being written.
inline constexpr u16 kQdosDeleteProtect = 0x4000;
inline constexpr u16 kQdosWriteProtect = 0x8000;

/// The facts of a QDOS disk.
struct QdosInfo {
    std::string label;     ///< The name of the disk.
    std::string date;      ///< The date as it is on the disk (month, day and year, 2 digits each).
    std::string user;      ///< The name of the user.
    u32 sectors{0};        ///< The sectors of the disk.
    u32 free_clusters{0};  ///< The clusters that no file uses, from the cluster allocation table.
};

/// The QDOS facts of a file.
struct QdosFile {
    u16 attributes{0};    ///< The attributes (kQdosContiguous and others). Bits 8 to 10 are the file format.
    u32 first_sector{0};  ///< The sector of the RIB.
};

/// An open QDOS disk. All files are in the root folder, with the name "NAME.SX". The source must live longer than the
/// volume.
class QdosVolume final : public RecordVolume<QdosFile> {
public:
    /// Gives the facts of the disk.
    [[nodiscard]] const QdosInfo& info() const noexcept { return info_; }
    /// Lists the root folder, by name (the order of the directory comes from a hash).
    [[nodiscard]] Result<std::vector<Entry>> list(const Entry& folder) override;

private:
    /// Lets open_qdos fill the volume.
    friend Result<QdosVolume> open_qdos(BlockSource& source);

    /// Keeps the source.
    explicit QdosVolume(BlockSource& source) noexcept : RecordVolume(source) {}

    QdosInfo info_;
};

/// Tells if a source holds a QDOS disk: the size of a disk, a name that starts with a printable character, a cluster
/// allocation table with 1 bits past the end of the disk, and a directory where each used entry has a name of printable
/// characters. A disk without files must have its system clusters in use.
[[nodiscard]] bool has_qdos(BlockSource& source);

/// Opens the QDOS disk of a source. It fails with parse for a source without a QDOS disk. A file with a damaged RIB is
/// left out.
[[nodiscard]] Result<QdosVolume> open_qdos(BlockSource& source);

/// Gives the directory sector (0 to 19) where QDOS starts to look for a file: a hash of the 8 characters of the name
/// and the 2 characters of the suffix, each filled with spaces.
[[nodiscard]] u32 qdos_directory_sector(std::span<const u8, 10> name) noexcept;

/// A file to put on a new QDOS image.
struct QdosNewFile {
    std::string name;      ///< The name: 1 to 8 letters and digits. The first character is a letter.
    std::string suffix;    ///< The suffix: 1 or 2 letters and digits, for example "VC" for a voice.
    u16 attributes{0};     ///< More attributes. kQdosContiguous is always set.
    std::vector<u8> data;  ///< The bytes. The last sector is filled with zeros.
};

/// The options of make_qdos_image().
struct QdosDiskOptions {
    std::string label{"DECKCAST"};  ///< The name of the disk: at most 8 characters.
    std::string user;               ///< The name of the user: at most 20 characters.
    std::string date{"010180"};     ///< The date: month, day and year.
    bool double_sided{true};        ///< Make a disk with data on two sides.
};

/// Makes the image of a QDOS disk with the files, one after the other. The disk has no system, so the CMI cannot start
/// from it: put it in the second drive. Names become capitals. It fails with invalid_argument for a bad name, two
/// files with the same name, more than 160 files, a file without data, or files that do not fit.
[[nodiscard]] Result<std::vector<u8>> make_qdos_image(std::span<const QdosNewFile> files,
                                                      const QdosDiskOptions& options = {});

}  // namespace dc::fs
