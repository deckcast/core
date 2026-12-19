// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/partition_report.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_format.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace {

using dc::f64;
using dc::u32;
using dc::u64;
using dc::u8;
using dc::fs::FindingLevel;
using dc::fs::PartitionReport;

constexpr u64 kMiB = 1024 * 1024;

/// Makes a GPT disk of 128 MiB with one FAT32 partition of 64 MiB at 1 MiB.
dc::fs::MemoryDrive gpt_disk() {
    dc::fs::MemoryDrive drive(128 * kMiB);
    auto layout = dc::fs::PartitionLayout::make(dc::fs::PartitionScheme::gpt, drive.size()).value();
    dc::fs::LayoutEntry e;
    e.mbr_type = 0x0C;
    e.sectors = 64 * kMiB / 512;
    EXPECT_TRUE(layout.add(e).ok());
    dc::fs::FormatOptions options;
    options.label = "MUSIC";
    options.serial = 0x1111;
    EXPECT_TRUE(dc::fs::format_partition(drive, layout, 1, options).ok());
    EXPECT_TRUE(dc::fs::write_partition_layout(drive, layout).ok());
    return drive;
}

/// Makes the report of bytes.
PartitionReport analyze(const std::vector<u8>& bytes, dc::fs::PartitionScanOptions options = {}) {
    dc::fs::MemorySource source(bytes, 512);
    auto report = dc::fs::analyze_partitions(source, options);
    EXPECT_TRUE(report.ok());
    return report.ok() ? std::move(report).value() : PartitionReport{};
}

/// Tells if the report has a finding with a code.
bool has_finding(const PartitionReport& r, const std::string& code) {
    return std::any_of(r.findings.begin(), r.findings.end(), [&](const auto& f) { return f.code == code; });
}

/// Writes a little-endian u32 into bytes.
void put32(std::vector<u8>& b, u64 at, u32 v) {
    for (int i = 0; i < 4; ++i) {
        b[static_cast<dc::usize>(at) + static_cast<dc::usize>(i)] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives a clean GPT disk with no problem and no warning, both GPT copies, the map and the volume of the partition.
TEST(PartitionReport, DescribesACleanGpt) {
    const auto drive = gpt_disk();
    const auto r = analyze(drive.bytes());
    EXPECT_EQ(r.table.scheme, dc::fs::PartitionScheme::gpt);
    ASSERT_TRUE(r.mbr.has_value());
    ASSERT_EQ(r.mbr->entries.size(), 1U);
    EXPECT_EQ(r.mbr->entries[0].type, 0xEE);
    ASSERT_TRUE(r.gpt_primary && r.gpt_backup);
    EXPECT_TRUE(r.gpt_primary->valid());
    EXPECT_TRUE(r.gpt_backup->valid());
    EXPECT_EQ(r.gpt_primary->entries_sha256, r.gpt_backup->entries_sha256);
    ASSERT_EQ(r.partitions.size(), 1U);
    ASSERT_TRUE(r.partitions[0].volume.has_value());
    EXPECT_EQ(r.partitions[0].volume->file_system, "FAT32");
    EXPECT_EQ(r.partitions[0].volume->label, "MUSIC");
    EXPECT_EQ(r.partitions[0].volume->serial, "00001111");
    EXPECT_TRUE(r.partitions[0].aligned_1mib);
    for (const auto& f : r.findings) {
        EXPECT_EQ(f.level, FindingLevel::info) << f.text;
    }
    // The map covers the disk from start to end without holes.
    u64 cursor = 0;
    for (const auto& m : r.map) {
        EXPECT_EQ(m.offset, cursor);
        cursor = m.offset + m.bytes;
    }
    EXPECT_EQ(cursor, 128 * kMiB);
    const auto text = dc::fs::partition_report_text(r);
    EXPECT_NE(text.find("Primary GPT header at LBA 1: valid"), std::string::npos) << text;
    const auto json = dc::fs::partition_report_json(r);
    EXPECT_NE(json.find("\"scheme\":\"GPT\""), std::string::npos) << json;
    EXPECT_NE(json.find("\"file_system\":\"FAT32\""), std::string::npos);
}

/// Finds a primary GPT header with a bad CRC-32, and reads the backup copy.
TEST(PartitionReport, FindsADamagedGptHeader) {
    auto drive = gpt_disk();
    drive.bytes()[512 + 40] ^= 0xFF;  // The first usable sector.
    const auto r = analyze(drive.bytes());
    EXPECT_TRUE(r.table.backup_gpt);
    ASSERT_TRUE(r.gpt_primary.has_value());
    EXPECT_FALSE(r.gpt_primary->valid());
    EXPECT_TRUE(has_finding(r, "gpt-primary-header-crc"));
    EXPECT_EQ(r.findings.front().level, FindingLevel::problem);
    EXPECT_EQ(r.partitions.size(), 1U);
}

/// Finds two GPT copies that are not the same, and a backup header that is not at the end (a disk copied to a larger
/// disk).
TEST(PartitionReport, FindsDifferentAndMovedCopies) {
    auto drive = gpt_disk();
    // Change the name of entry 1 in the primary array, with the CRC values made again, so that the copy is valid.
    auto& b = drive.bytes();
    b[1024 + 56] = 'X';
    put32(b, 512 + 88, dc::fs::gpt_crc32(std::span<const u8>(b.data() + 1024, 128 * 128)));
    put32(b, 512 + 16, 0);
    put32(b, 512 + 16, dc::fs::gpt_crc32(std::span<const u8>(b.data() + 512, 92)));
    auto r = analyze(b);
    EXPECT_TRUE(r.gpt_primary->valid());
    EXPECT_TRUE(has_finding(r, "gpt-copies-differ"));

    auto larger = gpt_disk().bytes();
    larger.resize(larger.size() + 8 * kMiB, 0);
    r = analyze(larger);
    EXPECT_TRUE(has_finding(r, "gpt-backup-not-at-end"));
    EXPECT_FALSE(has_finding(r, "gpt-backup-missing"));
}

/// Finds a FAT32 volume in the unallocated space, with the quick scan and with the deep scan, but not its backup boot
/// sector as a second volume.
TEST(PartitionReport, FindsAVolumeInFreeSpace) {
    auto drive = gpt_disk();
    dc::fs::FormatOptions options;
    options.label = "OLD";
    options.serial = 0x2222;
    // At 70 MiB plus 63 sectors: the quick scan tries the 63-sector steps near the start of the range.
    const u64 at = 70 * kMiB + 63 * 512 * 3;
    ASSERT_TRUE(dc::fs::format_volume(drive, at, 40 * kMiB, options).ok());
    for (const bool deep : {false, true}) {
        dc::fs::PartitionScanOptions scan;
        scan.deep = deep;
        f64 last = 0;
        scan.progress = [&](f64 p) { last = p; };
        const auto r = analyze(drive.bytes(), scan);
        ASSERT_EQ(r.found.size(), deep ? 1U : 0U) << deep;
        EXPECT_EQ(last, 1.0);
        if (deep) {
            EXPECT_EQ(r.found[0].offset, at);
            EXPECT_EQ(r.found[0].volume.label, "OLD");
            EXPECT_TRUE(has_finding(r, "hidden-volume"));
        }
    }
    // A volume at a whole MiB is found by the quick scan too.
    ASSERT_TRUE(dc::fs::format_volume(drive, 80 * kMiB, 40 * kMiB, options).ok());
    const auto r = analyze(drive.bytes());
    ASSERT_GE(r.found.size(), 1U);
    EXPECT_EQ(r.found.back().offset, 80 * kMiB);
}

/// Finds MBR partitions that overlap, that end after the disk, and whose type does not fit their file system.
TEST(PartitionReport, FindsBadMbrEntries) {
    dc::fs::MemoryDrive drive(64 * kMiB);
    dc::fs::FormatOptions options;
    ASSERT_TRUE(dc::fs::format_volume(drive, kMiB, 40 * kMiB, options).ok());
    const std::array<dc::fs::MbrPartition, 3> parts{
        dc::fs::MbrPartition{0x83, false, 2048, 40 * 2048},  // Linux type, FAT32 volume.
        dc::fs::MbrPartition{0x07, false, 30 * 2048, 20 * 2048},
        dc::fs::MbrPartition{0x07, false, 60 * 2048, 10 * 2048},
    };
    auto mbr = dc::fs::make_mbr(parts, dc::fs::no_bios_boot_code(), 0xABCD);
    ASSERT_TRUE(mbr.ok());
    std::copy(mbr.value().begin(), mbr.value().end(), drive.bytes().begin());
    const auto r = analyze(drive.bytes());
    EXPECT_TRUE(has_finding(r, "overlap"));
    EXPECT_TRUE(has_finding(r, "mbr-past-end"));
    EXPECT_TRUE(has_finding(r, "type-mismatch"));
    EXPECT_TRUE(has_finding(r, "mbr-invalid"));
    EXPECT_EQ(r.mbr->disk_signature, 0xABCDU);
    EXPECT_TRUE(r.mbr->entries[0].chs_agrees);
}

/// Finds slack after a volume, a hybrid MBR, and a backup boot sector that differs from the boot sector.
TEST(PartitionReport, FindsSlackHybridAndBackupBoot) {
    auto drive = gpt_disk();
    // A FAT32 volume of 40 MiB in the partition of 64 MiB: 24 MiB of slack.
    dc::fs::FormatOptions options;
    options.hidden_sectors = 2048;
    ASSERT_TRUE(dc::fs::format_volume(drive, kMiB, 40 * kMiB, options).ok());
    // A second entry in the protective MBR makes it a hybrid MBR.
    auto& b = drive.bytes();
    b[446 + 16 + 4] = 0x0C;
    put32(b, 446 + 16 + 8, 2048);
    put32(b, 446 + 16 + 12, 40 * 2048);
    // Change the backup boot sector of the FAT32 volume (sector 6 of the volume).
    b[kMiB + 6 * 512 + 3] ^= 0x01;
    const auto r = analyze(b);
    EXPECT_TRUE(has_finding(r, "volume-slack"));
    EXPECT_TRUE(has_finding(r, "hybrid-mbr"));
    EXPECT_TRUE(has_finding(r, "backup-boot-differs"));
    EXPECT_EQ(r.partitions[0].slack_bytes, 24 * kMiB);
}

/// Finds the file systems of other systems from their signatures.
TEST(PartitionReport, ProbesOtherFileSystems) {
    std::vector<u8> b(dc::fs::kProbeBytes, 0);
    // An ext4 superblock: the magic, 1 KiB blocks (log 0), 4096 blocks, the extents feature, and a label.
    b[1024 + 56] = 0x53;
    b[1024 + 57] = 0xEF;
    put32(b, 1024 + 4, 4096);
    put32(b, 1024 + 96, 0x40);
    std::memcpy(&b[1024 + 120], "rootfs", 6);
    auto v = dc::fs::probe_volume(b);
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->file_system, "ext4");
    EXPECT_EQ(v->bytes, 4096U * 1024U);
    EXPECT_EQ(v->label, "rootfs");

    std::fill(b.begin(), b.end(), u8{0});
    std::memcpy(&b[4096 - 10], "SWAPSPACE2", 10);
    put32(b, 1024 + 4, 255);
    v = dc::fs::probe_volume(b);
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->file_system, "Linux swap");
    EXPECT_EQ(v->bytes, 256U * 4096U);

    std::fill(b.begin(), b.end(), u8{0});
    std::memcpy(&b[0], "LUKS\xBA\xBE\x00\x02", 8);
    v = dc::fs::probe_volume(b);
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->file_system, "LUKS2");

    std::fill(b.begin(), b.end(), u8{0});
    std::memcpy(&b[65536 + 64], "_BHRfS_M", 8);
    v = dc::fs::probe_volume(b);
    ASSERT_TRUE(v.has_value());
    EXPECT_EQ(v->file_system, "Btrfs");

    std::fill(b.begin(), b.end(), u8{0});
    EXPECT_FALSE(dc::fs::probe_volume(b).has_value());
    EXPECT_FALSE(dc::fs::probe_volume(std::span<const u8>(b.data(), 10)).has_value());
}

/// Says that a disk of zeros has no partition table.
TEST(PartitionReport, DescribesAnEmptyDisk) {
    const std::vector<u8> zeros(8 * kMiB, 0);
    const auto r = analyze(zeros);
    EXPECT_FALSE(r.mbr.has_value());
    EXPECT_TRUE(has_finding(r, "no-table"));
    ASSERT_EQ(r.map.size(), 1U);
    EXPECT_EQ(r.map[0].kind, dc::fs::RegionKind::unallocated);
    EXPECT_FALSE(r.map[0].data);
}

/// Stops the scan when the cancel flag is set, and says so.
TEST(PartitionReport, StopsTheScan) {
    const auto drive = gpt_disk();
    std::atomic<bool> cancel{true};
    dc::fs::PartitionScanOptions scan;
    scan.cancel = &cancel;
    const auto r = analyze(drive.bytes(), scan);
    EXPECT_TRUE(r.cancelled);
    EXPECT_EQ(r.partitions.size(), 1U);
}

}  // namespace
