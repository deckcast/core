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
///
/// repair_volume() also writes: it runs the checker of the file system in its repair mode, which plans a change for
/// each finding that it can fix, writes the changes, and checks again until the volume is clean. A repair can delete
/// damaged files and folders, so an application must show repair_warning_text() and get a confirmation first. The
/// file systems with a repair: FAT12, FAT16, FAT32, exFAT, ext2, ext3, ext4, HFS+, HFSX and NTFS. See
/// docs/modules/fs-repair.md.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/finding.hpp>

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::fs {

class RawDrive;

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

/// One change that a repair made, or that a dry run would make.
struct RepairAction {
    std::string code;  ///< The code of the finding that the change fixes, for example "chain-short".
    std::string text;  ///< What the change does, for a person.
    u64 offset{0};     ///< The byte offset in the volume of the structure that the change writes.
};

/// The options of a repair.
struct RepairOptions {
    CheckOptions check;  ///< The options of the checks that the repair runs.
    /// Plans the changes of the first pass and gives them, but writes nothing.
    bool dry_run{false};
    /// The most passes of check and repair. A change can show a new finding (for example, a chain that is cut gives
    /// a file size to fix), so the repair checks again after each pass that writes.
    u32 max_passes{8};
};

/// The result of a repair.
struct RepairReport {
    ConsistencyReport before;  ///< The findings of the first pass, before a change.
    ConsistencyReport after;   ///< The findings of the check after the last pass (the same as before in a dry run).
    std::vector<RepairAction> actions;  ///< The changes, in the order of the passes.
    u32 passes{0};                      ///< The passes that planned changes.
    u64 sectors_written{0};             ///< The sectors that the repair wrote.
    bool dry_run{false};                ///< The repair wrote nothing.

    /// Tells if the volume has no problem after the repair.
    [[nodiscard]] bool repaired() const noexcept { return after.clean(); }
};

/// Gives the text that an application must show, and that the person must accept, before a repair.
[[nodiscard]] std::string_view repair_warning_text() noexcept;

/// Tells if repair_volume() has a repair for the file system at the start of a source.
[[nodiscard]] bool can_repair_volume(BlockSource& volume);

/// Repairs the volume of bytes at a byte offset of a drive (both multiples of the sector size), as fsck -a does: each
/// pass checks the volume, plans a change for each finding that it can fix, and writes the changes; it stops when a
/// pass plans no change or after max_passes. Then it checks the volume again. The repairs follow fsck.fat and
/// fsck.exfat: it cuts a cluster chain at a link that is not valid, a loop or a cluster that another file uses, sets
/// the size of a file to its chain, frees lost clusters, deletes long name records without a file and entries that
/// are not valid, renames a duplicate name, writes the FAT copies, the allocation bitmap, the checksums and the
/// backup boot sectors again, and clears the dirty flag. The ext repair follows e2fsck, and the NTFS repair follows
/// chkdsk: it corrects or frees the damaged MFT records, makes the damaged indexes again and puts lost files in the
/// folder found.000. Damaged files can lose data or be deleted: see
/// repair_warning_text(). The volume must not be mounted. It fails with unsupported for a file system without a
/// repair and for an NTFS volume of a hibernated Windows, with the errors of the checker, and with the write errors of
/// the drive.
[[nodiscard]] Result<RepairReport> repair_volume(RawDrive& drive, u64 offset, u64 bytes,
                                                 const RepairOptions& options = {});

/// Gives the report of a repair as text for a person: the changes, then the report of the check after the repair.
[[nodiscard]] std::string repair_report_text(const RepairReport& report);

/// Gives the report of a repair as JSON for a program: the changes, and the reports before and after.
[[nodiscard]] std::string repair_report_json(const RepairReport& report);

}  // namespace dc::fs
