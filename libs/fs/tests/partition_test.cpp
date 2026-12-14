// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/partition.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Writes a little-endian u32.
void put32(std::vector<u8>& b, usize at, u32 v) {
    for (int i = 0; i < 4; ++i) {
        b[at + static_cast<usize>(i)] = static_cast<u8>(v >> (8 * i));
    }
}

/// Writes a little-endian u64.
void put64(std::vector<u8>& b, usize at, u64 v) {
    put32(b, at, static_cast<u32>(v));
    put32(b, at + 4, static_cast<u32>(v >> 32U));
}

/// Writes a big-endian u16.
void put16be(std::vector<u8>& b, usize at, u16 v) {
    b[at] = static_cast<u8>(v >> 8U);
    b[at + 1] = static_cast<u8>(v);
}

/// Writes a big-endian u32.
void put32be(std::vector<u8>& b, usize at, u32 v) {
    for (int i = 0; i < 4; ++i) {
        b[at + static_cast<usize>(i)] = static_cast<u8>(v >> (24 - 8 * i));
    }
}

/// Writes one 16-byte MBR entry.
void put_entry(std::vector<u8>& b, usize at, u8 type, u32 first, u32 sectors, bool active = false) {
    b[at] = active ? 0x80 : 0x00;
    b[at + 4] = type;
    put32(b, at + 8, first);
    put32(b, at + 12, sectors);
}

/// The text of a GUID as bytes in the disk order (the first three fields little-endian).
std::array<u8, 16> guid_bytes(const std::string& text) {
    std::array<u8, 16> g{};
    auto hex = [&](usize at, usize n) { return static_cast<u32>(std::stoul(text.substr(at, n), nullptr, 16)); };
    const u32 a = hex(0, 8);
    const u32 b = hex(9, 4);
    const u32 c = hex(14, 4);
    for (int i = 0; i < 4; ++i) {
        g[static_cast<usize>(i)] = static_cast<u8>(a >> (8 * i));
    }
    g[4] = static_cast<u8>(b);
    g[5] = static_cast<u8>(b >> 8U);
    g[6] = static_cast<u8>(c);
    g[7] = static_cast<u8>(c >> 8U);
    g[8] = static_cast<u8>(hex(19, 2));
    g[9] = static_cast<u8>(hex(21, 2));
    for (usize i = 0; i < 6; ++i) {
        g[10 + i] = static_cast<u8>(hex(24 + i * 2, 2));
    }
    return g;
}

/// One partition of a test GPT.
struct GptPart {
    std::string type;     ///< The type GUID text.
    u64 first;            ///< The first LBA.
    u64 last;             ///< The last LBA.
    std::u16string name;  ///< The name.
};

/// Writes a GPT header and its entry array at the LBAs, with correct CRCs.
void put_gpt(std::vector<u8>& disk, u32 sector, u64 header_lba, u64 other_lba, u64 entries_lba,
             const std::vector<GptPart>& parts) {
    constexpr u32 kEntries = 128;
    constexpr u32 kEntrySize = 128;
    std::vector<u8> array(kEntries * kEntrySize, 0);
    for (usize i = 0; i < parts.size(); ++i) {
        const usize at = i * kEntrySize;
        const auto type = guid_bytes(parts[i].type);
        std::copy(type.begin(), type.end(), array.begin() + static_cast<std::ptrdiff_t>(at));
        array[at + 16] = static_cast<u8>(i + 1);  // The unique GUID.
        put64(array, at + 32, parts[i].first);
        put64(array, at + 40, parts[i].last);
        for (usize k = 0; k < parts[i].name.size(); ++k) {
            array[at + 56 + k * 2] = static_cast<u8>(parts[i].name[k]);
            array[at + 57 + k * 2] = static_cast<u8>(parts[i].name[k] >> 8U);
        }
    }
    std::copy(array.begin(), array.end(), disk.begin() + static_cast<std::ptrdiff_t>(entries_lba * sector));
    std::vector<u8> h(sector, 0);
    std::memcpy(h.data(), "EFI PART", 8);
    put32(h, 8, 0x00010000);
    put32(h, 12, 92);
    put64(h, 24, header_lba);
    put64(h, 32, other_lba);
    put64(h, 40, 34);
    put64(h, 48, disk.size() / sector - 34);
    h[56] = 0xAB;  // The disk GUID.
    put64(h, 72, entries_lba);
    put32(h, 80, kEntries);
    put32(h, 84, kEntrySize);
    put32(h, 88, gpt_crc32(array));
    put32(h, 16, gpt_crc32(std::span<const u8>(h.data(), 92)));
    std::copy(h.begin(), h.end(), disk.begin() + static_cast<std::ptrdiff_t>(header_lba * sector));
}

/// Makes a GPT disk of 4 MiB with a protective MBR, an EFI system partition and a basic data partition.
std::vector<u8> gpt_disk(u32 sector) {
    std::vector<u8> disk(4U << 20U, 0);
    const u64 sectors = disk.size() / sector;
    put_entry(disk, 446, 0xEE, 1, static_cast<u32>(sectors - 1));
    disk[510] = 0x55;
    disk[511] = 0xAA;
    const std::vector<GptPart> parts{
        {"C12A7328-F81F-11D2-BA4B-00A0C93EC93B", 64, 127, u"EFI system partition"},
        {"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", 128, sectors - 40, u"Daten ä"},
    };
    put_gpt(disk, sector, 1, sectors - 1, 2, parts);
    put_gpt(disk, sector, sectors - 1, 1, sectors - 33, parts);
    return disk;
}

/// Reads the table of bytes.
PartitionTable table_of(std::vector<u8> bytes) {
    MemorySource source(std::move(bytes), 512);
    auto table = read_partitions(source);
    EXPECT_TRUE(table.ok()) << table.error().message;
    return table.ok() ? std::move(table).value() : PartitionTable{};
}

/// An MBR with two primary partitions and an extended partition with two logical partitions.
TEST(Partition, ReadsAnMbrWithLogicalPartitions) {
    std::vector<u8> disk(8U << 20U, 0);
    const std::array<MbrPartition, 3> primary{{
        {0x0C, true, 2048, 4096},
        {0x07, false, 6144, 2048},
        {0x0F, false, 8192, 8000},
    }};
    auto mbr = make_mbr(primary, no_bios_boot_code(), 0x12345678);
    ASSERT_TRUE(mbr.ok());
    std::copy(mbr.value().begin(), mbr.value().end(), disk.begin());
    // EBR 1 at 8192: logical at +63 for 1000 sectors, link to +2000. EBR 2 at 10192: logical at +63 for 500.
    put_entry(disk, 8192 * 512 + 446, 0x83, 63, 1000);
    put_entry(disk, 8192 * 512 + 462, 0x05, 2000, 600);
    disk[8192 * 512 + 510] = 0x55;
    disk[8192 * 512 + 511] = 0xAA;
    put_entry(disk, 10192 * 512 + 446, 0x06, 63, 500);
    disk[10192 * 512 + 510] = 0x55;
    disk[10192 * 512 + 511] = 0xAA;

    const auto t = table_of(disk);
    EXPECT_EQ(t.scheme, PartitionScheme::mbr);
    EXPECT_EQ(t.disk_signature, 0x12345678U);
    ASSERT_EQ(t.partitions.size(), 4U);
    EXPECT_EQ(t.partitions[0].number, 1U);
    EXPECT_TRUE(t.partitions[0].bootable);
    EXPECT_EQ(t.partitions[0].offset, 2048U * 512);
    EXPECT_EQ(t.partitions[0].bytes, 4096U * 512);
    EXPECT_EQ(t.partitions[0].type, "FAT32 (LBA)");
    EXPECT_EQ(t.partitions[1].mbr_type, 0x07);
    EXPECT_EQ(t.partitions[2].number, 5U);
    EXPECT_EQ(t.partitions[2].offset, (8192U + 63) * 512);
    EXPECT_EQ(t.partitions[2].type, "Linux");
    EXPECT_EQ(t.partitions[3].number, 6U);
    EXPECT_EQ(t.partitions[3].offset, (10192U + 63) * 512);
    EXPECT_EQ(t.partitions[3].bytes, 500U * 512);
    EXPECT_STREQ(to_string(t.scheme), "MBR");
}

/// A loop in the extended partition chain ends; a partition past the end is cut.
TEST(Partition, StopsAtALoopAndCutsAtTheEnd) {
    std::vector<u8> disk(1U << 20U, 0);  // 2048 sectors.
    const std::array<MbrPartition, 2> primary{{{0x83, false, 1600, 4000}, {0x05, false, 1000, 500}}};
    auto mbr = make_mbr(primary, no_bios_boot_code(), 1);
    ASSERT_TRUE(mbr.ok());
    std::copy(mbr.value().begin(), mbr.value().end(), disk.begin());
    put_entry(disk, 1000 * 512 + 446, 0x83, 10, 20);
    put_entry(disk, 1000 * 512 + 462, 0x05, 100, 100);
    disk[1000 * 512 + 510] = 0x55;
    disk[1000 * 512 + 511] = 0xAA;
    put_entry(disk, 1100 * 512 + 446, 0x83, 10, 20);
    put_entry(disk, 1100 * 512 + 462, 0x05, 100, 100);  // A link to itself.
    disk[1100 * 512 + 510] = 0x55;
    disk[1100 * 512 + 511] = 0xAA;
    const auto t = table_of(disk);
    ASSERT_EQ(t.scheme, PartitionScheme::mbr);
    ASSERT_EQ(t.partitions.size(), 3U);
    EXPECT_EQ(t.partitions[0].bytes, (2048U - 1600) * 512);
}

/// A GPT with 512-byte sectors: the type names, the names and the protective MBR.
TEST(Partition, ReadsAGpt) {
    const auto t = table_of(gpt_disk(512));
    ASSERT_EQ(t.scheme, PartitionScheme::gpt);
    EXPECT_FALSE(t.backup_gpt);
    EXPECT_EQ(t.sector_bytes, 512U);
    ASSERT_EQ(t.partitions.size(), 2U);
    EXPECT_EQ(t.partitions[0].type, "EFI system");
    EXPECT_EQ(t.partitions[0].name, "EFI system partition");
    EXPECT_EQ(t.partitions[0].offset, 64U * 512);
    EXPECT_EQ(t.partitions[0].bytes, 64U * 512);
    EXPECT_EQ(t.partitions[1].type, "Microsoft basic data");
    EXPECT_EQ(t.partitions[1].name, "Daten \xc3\xa4");
    EXPECT_EQ(t.partitions[1].number, 2U);
    EXPECT_EQ(guid_text(t.partitions[1].type_guid), "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7");
}

/// A damaged primary GPT header gives the backup table.
TEST(Partition, ReadsTheBackupGpt) {
    auto disk = gpt_disk(512);
    disk[512 + 30] ^= 0xFF;
    const auto t = table_of(disk);
    ASSERT_EQ(t.scheme, PartitionScheme::gpt);
    EXPECT_TRUE(t.backup_gpt);
    EXPECT_EQ(t.partitions.size(), 2U);
}

/// A GPT with 4096-byte sectors.
TEST(Partition, ReadsAGptWith4096ByteSectors) {
    const auto t = table_of(gpt_disk(4096));
    ASSERT_EQ(t.scheme, PartitionScheme::gpt);
    EXPECT_EQ(t.sector_bytes, 4096U);
    ASSERT_EQ(t.partitions.size(), 2U);
    EXPECT_EQ(t.partitions[0].offset, 64U * 4096);
}

/// An Apple partition map with a free entry, which is left out.
TEST(Partition, ReadsAnApplePartitionMap) {
    std::vector<u8> disk(2U << 20U, 0);
    disk[0] = 'E';
    disk[1] = 'R';
    put16be(disk, 2, 512);
    auto entry = [&](u32 index, u32 start, u32 count, const char* name, const char* type) {
        const usize at = index * 512;
        put16be(disk, at, 0x504D);
        put32be(disk, at + 4, 3);
        put32be(disk, at + 8, start);
        put32be(disk, at + 12, count);
        std::memcpy(disk.data() + at + 16, name, std::strlen(name));
        std::memcpy(disk.data() + at + 48, type, std::strlen(type));
    };
    entry(1, 1, 63, "Apple", "Apple_partition_map");
    entry(2, 64, 2000, "Macintosh HD", "Apple_HFS");
    entry(3, 2064, 1000, "Extra", "Apple_Free");
    const auto t = table_of(disk);
    ASSERT_EQ(t.scheme, PartitionScheme::apple);
    ASSERT_EQ(t.partitions.size(), 2U);
    EXPECT_EQ(t.partitions[1].name, "Macintosh HD");
    EXPECT_EQ(t.partitions[1].type, "Apple_HFS");
    EXPECT_EQ(t.partitions[1].offset, 64U * 512);
}

/// A FAT32 volume without a table (its boot sector also ends with 55h AAh) has no partition, and neither has a
/// source of zeros or of a pattern.
TEST(Partition, FindsNoTableInAVolume) {
    std::vector<u8> boot(512, 0);
    boot[0] = 0xEB;
    boot[1] = 0x58;
    boot[2] = 0x90;
    std::memcpy(boot.data() + 3, "MSDOS5.0", 8);
    boot[11] = 0x00;
    boot[12] = 0x02;
    boot[13] = 8;
    std::memcpy(boot.data() + 82, "FAT32   ", 8);
    for (usize i = 90; i < 510; ++i) {
        boot[i] = static_cast<u8>(i * 37U);
    }
    boot[510] = 0x55;
    boot[511] = 0xAA;
    boot.resize(1U << 20U, 0);
    EXPECT_EQ(table_of(boot).scheme, PartitionScheme::none);
    EXPECT_EQ(table_of(std::vector<u8>(4096, 0)).scheme, PartitionScheme::none);
    EXPECT_EQ(table_of(std::vector<u8>(100, 1)).scheme, PartitionScheme::none);
}

/// Random bytes in the tables do not crash the reader or make it loop.
TEST(Partition, SurvivesDamagedTables) {
    u32 x = 12345;
    for (int round = 0; round < 200; ++round) {
        auto disk = gpt_disk(512);
        if (round % 2 == 1) {
            disk.assign(disk.size(), 0);
            const std::array<MbrPartition, 1> ext{{{0x05, false, 64, 2000}}};
            auto mbr = make_mbr(ext, no_bios_boot_code(), 1);
            std::copy(mbr.value().begin(), mbr.value().end(), disk.begin());
            disk[64 * 512 + 510] = 0x55;
            disk[64 * 512 + 511] = 0xAA;
        }
        for (int k = 0; k < 64; ++k) {
            x = x * 1664525U + 1013904223U;
            const usize at = (round % 2 == 1 ? 64 * 512 + 446 : 512) + (x >> 8U) % 2048;
            disk[at] = static_cast<u8>(x >> 24U);
        }
        MemorySource source(std::move(disk), 512);
        auto t = read_partitions(source);
        ASSERT_TRUE(t.ok());
        for (const auto& p : t.value().partitions) {
            EXPECT_LE(p.offset + p.bytes, 4ULL << 20U);
        }
    }
}

/// The source of a partition reads its bytes, and the last block is filled with zeros.
TEST(Partition, GivesTheSourceOfAPartition) {
    std::vector<u8> disk(64 * 1024);
    for (usize i = 0; i < disk.size(); ++i) {
        disk[i] = static_cast<u8>(i / 512);
    }
    MemorySource parent(std::move(disk), 2048);
    Partition p;
    p.offset = 3 * 512;
    p.bytes = 2 * 512 + 100;
    auto source = partition_source(parent, p);
    EXPECT_EQ(source->block_size(), 512U);
    EXPECT_EQ(source->block_count(), 3U);
    std::vector<u8> out(3 * 512);
    ASSERT_TRUE(source->read(0, 3, out).ok());
    EXPECT_EQ(out[0], 3);
    EXPECT_EQ(out[512], 4);
    EXPECT_EQ(out[1024 + 99], 5);
    EXPECT_EQ(out[1024 + 100], 0);
    EXPECT_FALSE(source->read(2, 2, out).ok());
}

/// The CRC-32 of "123456789" is CBF43926h.
TEST(Partition, ComputesTheCrc32) {
    const std::string text = "123456789";
    EXPECT_EQ(gpt_crc32(std::span<const u8>(reinterpret_cast<const u8*>(text.data()), text.size())), 0xCBF43926U);
}

}  // namespace
}  // namespace dc::fs
