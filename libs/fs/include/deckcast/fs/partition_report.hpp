// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The forensic report of the partitions of a disk: all facts of the MBR, of the extended boot records and of both
/// GPT copies (with their stored and computed CRC-32 values), each partition with the file system in it, a map of the
/// disk with the unallocated ranges, volumes that the free space holds (for example a deleted partition), and a list
/// of findings: damage, differences between the copies, partitions that overlap or end after the disk, type and file
/// system that do not agree, slack after a volume, and a missing backup boot sector. analyze_partitions() only reads
/// the disk. partition_report_text() and partition_report_json() give the report for a person and for a program.
///
/// probe_volume() finds the file system at the start of a range from its signature: FAT12, FAT16, FAT32, exFAT,
/// NTFS, HFS+, HFSX, APFS, ext2, ext3, ext4, XFS, Btrfs, ISO 9660, Linux swap, LUKS and BitLocker. The places of the
/// signatures come from the public specifications of each format.

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/partition.hpp>

#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::fs {

/// The bytes that probe_volume() needs to find each file system: 64 KiB + 512 (Btrfs has its superblock at 64 KiB).
inline constexpr usize kProbeBytes = 65536 + 512;

/// A file system that probe_volume() found.
struct VolumeSignature {
    std::string file_system;  ///< The name, for example "FAT32", "NTFS" or "ext4".
    u64 bytes{0};             ///< The size of the volume that its header gives, or 0 when it gives none.
    std::string label;        ///< The volume label, when the header has one.
    std::string serial;       ///< The serial number or UUID, as text, when the header has one.
};

/// Finds the file system at the start of the bytes (the first bytes of a partition or a volume). Fewer bytes than
/// kProbeBytes find only the file systems whose signature is in them. Bytes without a known signature give nothing.
[[nodiscard]] std::optional<VolumeSignature> probe_volume(std::span<const u8> start);

/// How serious a finding is.
enum class FindingLevel : u8 {
    info,     ///< A fact to know, for example a partition that is not aligned to 1 MiB.
    warning,  ///< A sign of a change or of a hidden volume, for example a volume in the free space.
    problem,  ///< Damage, for example a GPT header with a bad CRC-32 or two partitions that overlap.
};

/// Gives the name of a level: "info", "warning" or "problem".
[[nodiscard]] const char* to_string(FindingLevel level) noexcept;

/// One finding of the report.
struct PartitionFinding {
    FindingLevel level{FindingLevel::info};  ///< How serious it is.
    std::string code;                        ///< A short stable key, for example "gpt-backup-crc".
    std::string text;                        ///< The sentence for a person.
    u64 offset{0};                           ///< The byte offset on the disk that the finding is about.
};

/// The facts of one entry of an MBR or of an extended boot record.
struct MbrEntryFacts {
    u8 slot{0};                     ///< The slot, 0 to 3.
    u8 status{0};                   ///< The status byte: 80h is active, 00h is not.
    u8 type{0};                     ///< The type byte.
    std::array<u8, 3> chs_first{};  ///< The CHS address of the first sector, as stored.
    std::array<u8, 3> chs_last{};   ///< The CHS address of the last sector, as stored.
    u32 first_lba{0};               ///< The first sector (relative to the record for a logical entry).
    u32 sectors{0};                 ///< The number of sectors.
    bool chs_agrees{true};          ///< The CHS addresses agree with the LBA values (255 heads, 63 sectors), or are
                                    ///< the FEh FFh FFh value after the CHS limit.
};

/// The facts of an MBR or of an extended boot record.
struct MbrFacts {
    u64 lba{0};                          ///< The sector of the record.
    bool signature{false};               ///< The record ends with 55h AAh.
    u32 disk_signature{0};               ///< MBR: the disk signature at byte 440.
    u16 reserved{0};                     ///< MBR: the two bytes at 444 (0000h, or 5A5Ah for a copy-protected disk).
    bool boot_code{false};               ///< MBR: the first 440 bytes are not all zeros.
    Sha256Digest boot_code_sha256{};     ///< MBR: the SHA-256 of the first 440 bytes, to compare known boot code.
    std::string boot_code_name;          ///< MBR: the name of known boot code (see identify_boot_code()), or empty.
    std::vector<MbrEntryFacts> entries;  ///< The entries that have a type.
};

/// The facts of one GPT header and its entry array.
struct GptFacts {
    u64 lba{0};                      ///< The sector of the header.
    bool signature{false};           ///< The header starts with "EFI PART".
    u32 revision{0};                 ///< The revision, 00010000h for 1.0.
    u32 header_bytes{0};             ///< The size of the header.
    u32 header_crc{0};               ///< The CRC-32 that the header stores.
    u32 header_crc_computed{0};      ///< The CRC-32 of the header.
    u64 my_lba{0};                   ///< The sector that the header gives for itself.
    u64 alternate_lba{0};            ///< The sector of the other header.
    u64 first_usable{0};             ///< The first usable sector.
    u64 last_usable{0};              ///< The last usable sector.
    std::array<u8, 16> disk_guid{};  ///< The disk GUID.
    u64 entries_lba{0};              ///< The first sector of the entry array.
    u32 entry_count{0};              ///< The number of entries.
    u32 entry_bytes{0};              ///< The size of an entry.
    u32 entries_crc{0};              ///< The CRC-32 of the array that the header stores.
    u32 entries_crc_computed{0};     ///< The CRC-32 of the array.
    Sha256Digest entries_sha256{};   ///< The SHA-256 of the array, to compare both copies.

    /// Tells if the signature, the CRC-32 of the header and the CRC-32 of the array are good.
    [[nodiscard]] bool valid() const noexcept {
        return signature && header_crc == header_crc_computed && entries_crc == entries_crc_computed;
    }
};

/// One partition of the table, with the file system in it.
struct PartitionDetail {
    Partition partition;                    ///< The partition, as read_partitions() gives it.
    std::optional<VolumeSignature> volume;  ///< The file system at its start.
    bool aligned_1mib{false};               ///< The start is a multiple of 1 MiB.
    bool aligned_4k{false};                 ///< The start is a multiple of 4096 bytes.
    u64 slack_bytes{0};                     ///< The bytes of the partition after the end of the volume.
};

/// The kind of a range of the disk map.
enum class RegionKind : u8 {
    table,        ///< The MBR, an extended boot record, or a GPT header and array.
    partition,    ///< A partition of the table.
    unallocated,  ///< Space that no partition and no table uses.
};

/// One range of the disk map.
struct DiskRegion {
    RegionKind kind{RegionKind::unallocated};  ///< The kind.
    u64 offset{0};                             ///< The byte offset.
    u64 bytes{0};                              ///< The size in bytes.
    u32 partition{0};                          ///< The number of a partition range.
    bool data{false};                          ///< An unallocated range has bytes other than zeros at a place that
                                               ///< the scan read.
};

/// A volume that the scan of the unallocated space found.
struct FoundVolume {
    u64 offset{0};           ///< The byte offset on the disk.
    VolumeSignature volume;  ///< The file system.
};

/// The options of analyze_partitions().
struct PartitionScanOptions {
    /// Look for volumes in the unallocated space: at each 1 MiB boundary, at each multiple of 63 sectors in the first
    /// 64 MiB of a range (the old cylinder alignment), and at the start of each range.
    bool scan_free_space{true};
    /// Look at each sector of the unallocated space, not only at the boundaries. It reads all of the free space.
    bool deep{false};
    /// Gives the progress, 0 to 1, of the scan.
    std::function<void(f64)> progress;
    /// Stops the scan when it becomes true. The report then has the facts that the scan found before.
    const std::atomic<bool>* cancel{nullptr};
};

/// The forensic report of the partitions of a disk.
struct PartitionReport {
    u64 disk_bytes{0};                        ///< The size of the disk.
    u32 sector_bytes{512};                    ///< The sector size of the table.
    PartitionTable table;                     ///< The table that read_partitions() gives.
    std::optional<MbrFacts> mbr;              ///< The MBR in sector 0, when it has the 55h AAh signature.
    std::vector<MbrFacts> extended;           ///< The extended boot records, in the order of the chain.
    std::optional<GptFacts> gpt_primary;      ///< The primary GPT header at LBA 1, when it has the signature.
    std::optional<GptFacts> gpt_backup;       ///< The backup GPT header, when it has the signature.
    std::vector<PartitionDetail> partitions;  ///< The partitions with their file systems.
    std::vector<DiskRegion> map;              ///< The disk from start to end.
    std::vector<FoundVolume> found;           ///< The volumes in the unallocated space.
    std::vector<PartitionFinding> findings;   ///< The findings, the most serious first.
    bool cancelled{false};                    ///< The scan stopped before its end.
};

/// Reads the tables, the partitions and the free space of a disk and makes the report. It does not write. It fails
/// only with the read errors of the table sectors; a partition that cannot be read gives a finding.
[[nodiscard]] Result<PartitionReport> analyze_partitions(BlockSource& disk, const PartitionScanOptions& options = {});

/// Gives the report as text for a person: the tables, the partitions, the map and the findings.
[[nodiscard]] std::string partition_report_text(const PartitionReport& report);

/// Gives the report as JSON for a program, with the same facts as the text. The GUIDs are text, and the digests and
/// the CRC-32 values are hexadecimal.
[[nodiscard]] std::string partition_report_json(const PartitionReport& report);

}  // namespace dc::fs
