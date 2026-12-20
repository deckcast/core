// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The consistency check of a volume, as fsck and chkdsk do it, but read-only: the check never writes, so it is safe
/// on evidence and on a volume that another program uses. It reads the metadata of the file system, checks that its
/// structures agree with each other, and gives a list of findings with the same levels and the same kind of stable
/// codes as the partition report. check_volume() finds the file system and runs its checker.
///
/// Each checker is a subclass of one base class (src/volume_checker.hpp). The base keeps the findings, the counts
/// and an extent ledger: each file system gives the clusters or the blocks that each file uses, and the base finds
/// the clusters that two files use (cross-links) and compares the used clusters with the allocation bitmap of the
/// volume (lost clusters, and clusters in use that the bitmap gives as free).
///
/// The file systems: NTFS, FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS, HFS+ and HFSX. See
/// docs/modules/fs-check.md for the checks of each file system.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/finding.hpp>

#include <atomic>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs {

/// The options of a consistency check.
struct CheckOptions {
    /// Adds the forensic checks of the dates, for example a creation date in $STANDARD_INFORMATION that is earlier
    /// than the date in $FILE_NAME (a sign that a program changed the dates).
    bool forensic{true};
    /// Reads the data of each compressed file and expands each compression unit, to find units that do not expand.
    /// It reads all compressed data, so it is off by default.
    bool deep{false};
    /// The findings of one code that the report keeps. The report counts all of them (ConsistencyReport::counts).
    u32 max_findings_per_code{100};
    /// The largest metadata table that the check reads into memory (for NTFS, $MFT).
    u64 max_metadata_bytes{u64{4} << 30U};
    /// Gives the progress, 0 to 1.
    std::function<void(f64)> progress;
    /// Stops the check when it becomes true. The report then has the findings until that point.
    const std::atomic<bool>* cancel{nullptr};
};

/// The counts of the structures that the check read.
struct CheckStats {
    u64 records{0};          ///< The metadata records (NTFS: MFT records; ext: inodes).
    u64 records_in_use{0};   ///< The records in use.
    u64 files{0};            ///< The files.
    u64 folders{0};          ///< The folders.
    u64 index_entries{0};    ///< The folder entries.
    u64 clusters{0};         ///< The clusters (or blocks) of the volume.
    u64 clusters_marked{0};  ///< The clusters that the allocation bitmap gives as used.
    u64 clusters_found{0};   ///< The clusters that the metadata gives to files.
    u64 cluster_bytes{0};    ///< The bytes of one cluster.
};

/// The result of a consistency check.
struct ConsistencyReport {
    std::string file_system;                          ///< "NTFS" and so on.
    std::string version;                              ///< The version of the file system, for example "3.1".
    std::string label;                                ///< The volume label, or empty.
    std::vector<Finding> findings;                    ///< The findings, the most serious first.
    std::vector<std::pair<std::string, u64>> counts;  ///< The number of findings of each code.
    CheckStats stats;                                 ///< The counts of the structures.
    bool cancelled{false};                            ///< The check stopped before its end.

    /// Tells if the check found no problem (warnings and info can be there).
    [[nodiscard]] bool clean() const noexcept;
    /// Gives the number of findings of a level, with those that the report does not keep.
    [[nodiscard]] u64 count(FindingLevel level) const noexcept;
};

/// Tells if check_volume() has a checker for the file system at the start of a source.
[[nodiscard]] bool can_check_volume(BlockSource& volume);

/// Checks the volume at the start of a source with the checker of its file system. It does not write. It fails with
/// unsupported for a file system without a checker, and with the read errors of the structures that the check must
/// have (for NTFS, the boot sector and $MFT). Damage that the check can go past gives findings, not a failure.
[[nodiscard]] Result<ConsistencyReport> check_volume(BlockSource& volume, const CheckOptions& options = {});

/// Checks an NTFS volume: the boot sector and its backup, each MFT record (signature, update sequence array, header
/// and attributes), $MFTMirr, the bitmap of $MFT, the runs of each attribute and the clusters that they use, $Bitmap,
/// the attribute lists and extension records, the $I30 index of each folder (blocks, order, depth, index bitmap and
/// each entry), the names of each record in their folders, the link counts, $Volume, $LogFile and $UpCase. It fails
/// with parse for a source without NTFS.
[[nodiscard]] Result<ConsistencyReport> check_ntfs(BlockSource& volume, const CheckOptions& options = {});

/// Checks a FAT12, FAT16 or FAT32 volume: the boot sector, its backup and FSInfo (FAT32), the copies of the FAT and
/// its values, each folder from the root (the "." and ".." records, the long name records and their checksums, the
/// short names, duplicate names, the volume label), the cluster chain of each file and folder against its size, and
/// the clusters that no file uses. It fails with parse for a source without FAT.
[[nodiscard]] Result<ConsistencyReport> check_fat(BlockSource& volume, const CheckOptions& options = {});

/// Checks an exFAT volume: the main and backup boot regions and their checksums, the FAT, the allocation bitmap and
/// the up-case table (with its checksum), each entry set of each folder from the root (the set checksum, the name
/// hash, duplicate names, the sizes), the cluster chain or run of each stream, and the clusters against the
/// allocation bitmap. It fails with parse for a source without exFAT.
[[nodiscard]] Result<ConsistencyReport> check_exfat(BlockSource& volume, const CheckOptions& options = {});

/// Checks an ext2, ext3 or ext4 volume with the passes of e2fsck: the superblock, the group descriptors and their
/// checksums, the bitmaps, each inode (checksum, mode, extent tree or block pointers, i_blocks, extended attribute
/// block), the journal superblock, each directory block (checksum, entries, ".", "..", names), the folder tree from
/// the root, the link counts, and the blocks and counts against the bitmaps. It fails with parse for a source without
/// ext, and with unsupported for bigalloc and meta_bg.
[[nodiscard]] Result<ConsistencyReport> check_ext(BlockSource& volume, const CheckOptions& options = {});

/// Tells if a source has the magic number of an ext superblock at byte 1080.
[[nodiscard]] bool has_ext(BlockSource& volume);

/// Checks an HFS+ or HFSX volume with the phases of fsck_hfs: the volume header, its backup and the journal header,
/// the extents overflow file, the catalog file (each B-tree node, the key order, the records and the forks of each
/// file), the hard links, the catalog hierarchy (threads, parents, folder valences, counts), the attributes file and
/// the allocation file against the blocks of all forks. It fails with parse for a source without HFS+.
[[nodiscard]] Result<ConsistencyReport> check_hfsplus(BlockSource& volume, const CheckOptions& options = {});

/// Tells if a source has the signature of an HFS+ or HFSX volume header at byte 1024.
[[nodiscard]] bool has_hfsplus_volume(BlockSource& volume);

/// Checks an HFS (Mac OS Standard) volume with the phases of fsck_hfs: the master directory block and its backup,
/// the extents overflow file, the catalog file, the catalog hierarchy and the volume bitmap. For an HFS wrapper with
/// an HFS+ volume in it, it checks the HFS+ volume. It fails with parse for a source without HFS.
[[nodiscard]] Result<ConsistencyReport> check_hfs(BlockSource& volume, const CheckOptions& options = {});

/// Tells if a source has the signature of an HFS master directory block at byte 1024.
[[nodiscard]] bool has_hfs_volume(BlockSource& volume);

/// Gives the report as text for a person: the file system, the counts and the findings.
[[nodiscard]] std::string consistency_report_text(const ConsistencyReport& report);

/// Gives the report as JSON for a program, with the same facts as the text.
[[nodiscard]] std::string consistency_report_json(const ConsistencyReport& report);

}  // namespace dc::fs
