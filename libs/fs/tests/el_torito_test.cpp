// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// The size of a block.
constexpr usize kBlock = 2048;

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) {
    return p[0] | (static_cast<u32>(p[1]) << 8U);
}

/// Reads a little-endian 32-bit value.
u32 le32(const u8* p) {
    return le16(p) | (le16(p + 2) << 16U);
}

/// Gives n bytes that count up from a start value.
std::vector<u8> counting(usize n, u8 start) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(start + i * 7);
    }
    return v;
}

/// Gives a boot entry of bytes in memory.
BootEntry entry(BootPlatform platform, BootEmulation emulation, std::vector<u8> bytes) {
    BootEntry e;
    e.platform = platform;
    e.emulation = emulation;
    e.size = bytes.size();
    e.read = bytes_reader(std::move(bytes));
    return e;
}

/// Builds a volume with one file and the boot entries, and gives the bytes.
std::vector<u8> build(const std::vector<BootEntry>& boot, bool joliet = true, UdfRevision udf = UdfRevision::none) {
    IsoBuilder b;
    EXPECT_TRUE(b.add_file("/README.TXT", 100, {}, bytes_reader(counting(100, 1))).ok());
    IsoBuildOptions o;
    o.header.label = "BOOT";
    o.boot = boot;
    o.joliet = joliet;
    o.udf = udf;
    MemorySink sink(2048);
    auto r = b.build(sink, o);
    EXPECT_TRUE(r.ok()) << (r.ok() ? "" : r.error().message);
    return sink.take();
}

/// Writes a BIOS entry and a UEFI entry: the boot record, the validation entry, the default entry, the section, and
/// the images. The ISO 9660 and Joliet trees still read.
TEST(ElTorito, BiosAndUefi) {
    BootEntry bios = entry(BootPlatform::x86, BootEmulation::none, counting(2048, 3));
    bios.id = "DeckCast";
    BootEntry uefi = entry(BootPlatform::efi, BootEmulation::none, counting(5000, 9));
    const std::vector<u8> image = build({bios, uefi});

    const u8* record = image.data() + 17 * kBlock;
    EXPECT_EQ(record[0], 0);
    EXPECT_EQ(std::memcmp(record + 1, "CD001", 5), 0);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(record + 7)), "EL TORITO SPECIFICATION");
    EXPECT_EQ(image[18 * kBlock], 2);    // Joliet follows the boot record.
    EXPECT_EQ(image[19 * kBlock], 255);  // The terminator.

    const u32 catalog = le32(record + 71);
    const u8* c = image.data() + catalog * kBlock;
    // The validation entry: header 1, platform x86, the ID, a checksum that makes the sum of the words 0, 55 AA.
    EXPECT_EQ(c[0], 1);
    EXPECT_EQ(c[1], 0);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(c + 4)), "DeckCast");
    u32 sum = 0;
    for (usize i = 0; i < 32; i += 2) {
        sum += le16(c + i);
    }
    EXPECT_EQ(sum & 0xFFFFU, 0U);
    EXPECT_EQ(c[30], 0x55);
    EXPECT_EQ(c[31], 0xAA);
    // The default entry: bootable, no emulation, segment 0 (0x07C0), 4 sectors.
    EXPECT_EQ(c[32], 0x88);
    EXPECT_EQ(c[33], 0);
    EXPECT_EQ(le16(c + 34), 0U);
    EXPECT_EQ(le16(c + 38), 4U);
    const u32 bios_block = le32(c + 40);
    EXPECT_EQ(std::vector<u8>(image.begin() + bios_block * kBlock, image.begin() + bios_block * kBlock + 2048),
              counting(2048, 3));
    // The last section header for UEFI, with one entry that loads the whole image.
    EXPECT_EQ(c[64], 0x91);
    EXPECT_EQ(c[65], 0xEF);
    EXPECT_EQ(le16(c + 66), 1U);
    EXPECT_EQ(c[96], 0x88);
    EXPECT_EQ(le16(c + 102), 10U);
    const u32 uefi_block = le32(c + 104);
    EXPECT_EQ(std::vector<u8>(image.begin() + uefi_block * kBlock, image.begin() + uefi_block * kBlock + 5000),
              counting(5000, 9));
    EXPECT_EQ(c[128], 0);  // No more entries.

    MemorySource source(image, 2048);
    auto volume = open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto readme = volume.value().find("/README.TXT");
    ASSERT_TRUE(readme.ok());
    std::vector<u8> data(100);
    ASSERT_TRUE(volume.value().read(readme.value(), 0, data).ok());
    EXPECT_EQ(data, counting(100, 1));
}

/// Groups the sections by platform: two UEFI entries share one header, and the header before the last has 0x90.
TEST(ElTorito, Sections) {
    std::vector<BootEntry> boot{entry(BootPlatform::x86, BootEmulation::none, counting(512, 0)),
                                entry(BootPlatform::efi, BootEmulation::none, counting(512, 1)),
                                entry(BootPlatform::efi, BootEmulation::none, counting(512, 2)),
                                entry(BootPlatform::mac, BootEmulation::none, counting(512, 3))};
    boot[0].sectors = 8;
    boot[0].load_segment = 0x1000;
    const std::vector<u8> image = build(boot, false);
    EXPECT_EQ(image[18 * kBlock], 255);  // No Joliet: the terminator follows the boot record.
    const u8* c = image.data() + le32(image.data() + 17 * kBlock + 71) * kBlock;
    EXPECT_EQ(le16(c + 34), 0x1000U);
    EXPECT_EQ(le16(c + 38), 8U);
    EXPECT_EQ(c[64], 0x90);
    EXPECT_EQ(c[65], 0xEF);
    EXPECT_EQ(le16(c + 66), 2U);
    EXPECT_EQ(c[160], 0x91);
    EXPECT_EQ(c[161], 0x02);
    EXPECT_EQ(le16(c + 162), 1U);
}

/// Writes the boot information table: the primary descriptor, the block, the size and the sum from byte 64.
TEST(ElTorito, InfoTable) {
    std::vector<u8> loader = counting(4096, 5);
    BootEntry e = entry(BootPlatform::x86, BootEmulation::none, loader);
    e.info_table = true;
    const std::vector<u8> image = build({e});
    const u8* c = image.data() + le32(image.data() + 17 * kBlock + 71) * kBlock;
    const u32 block = le32(c + 40);
    const u8* p = image.data() + block * kBlock;
    EXPECT_EQ(le32(p + 8), 16U);
    EXPECT_EQ(le32(p + 12), block);
    EXPECT_EQ(le32(p + 16), 4096U);
    u32 sum = 0;
    for (usize i = 64; i < loader.size(); i += 4) {
        sum += le32(loader.data() + i);
    }
    EXPECT_EQ(le32(p + 20), sum);
    EXPECT_EQ(std::memcmp(p, loader.data(), 8), 0);
    EXPECT_EQ(std::memcmp(p + 64, loader.data() + 64, loader.size() - 64), 0);
}

/// Writes a floppy and a hard disk entry: the sector count is 1, and the system type of the hard disk is the type of
/// its first partition.
TEST(ElTorito, EmulatedDisks) {
    std::vector<u8> disk(64 * 512, 0);
    disk[0x1BE + 4] = 0x0C;
    disk[510] = 0x55;
    disk[511] = 0xAA;
    const std::vector<u8> image = build({entry(BootPlatform::x86, BootEmulation::floppy_1_44, std::vector<u8>(1474560)),
                                         entry(BootPlatform::x86, BootEmulation::hard_disk, disk)});
    const u8* c = image.data() + le32(image.data() + 17 * kBlock + 71) * kBlock;
    EXPECT_EQ(c[33], 2);
    EXPECT_EQ(le16(c + 38), 1U);
    EXPECT_EQ(c[64], 0x91);
    EXPECT_EQ(c[97], 4);
    EXPECT_EQ(c[100], 0x0C);
    EXPECT_EQ(le16(c + 102), 1U);
}

/// A bridge volume with UDF keeps its UDF descriptors, and the boot record follows the primary descriptor.
TEST(ElTorito, WithUdf) {
    const std::vector<u8> image =
        build({entry(BootPlatform::efi, BootEmulation::none, counting(3000, 4))}, true, UdfRevision::r1_02);
    EXPECT_EQ(image[17 * kBlock], 0);
    EXPECT_EQ(std::memcmp(image.data() + 20 * kBlock + 1, "BEA01", 5), 0);
    EXPECT_EQ(image[256 * kBlock], 2);
    const u8* c = image.data() + le32(image.data() + 17 * kBlock + 71) * kBlock;
    EXPECT_EQ(c[1], 0xEF);
    EXPECT_EQ(le16(c + 38), 6U);
}

/// Refuses a floppy image of the wrong size, more than 8 entries, a table without room, and a disc without ISO 9660.
TEST(ElTorito, Errors) {
    IsoBuilder b;
    MemorySink sink(2048);
    IsoBuildOptions o;
    o.boot = {entry(BootPlatform::x86, BootEmulation::floppy_1_44, std::vector<u8>(1000))};
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
    o.boot.assign(9, entry(BootPlatform::x86, BootEmulation::none, counting(512, 0)));
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
    o.boot = {entry(BootPlatform::x86, BootEmulation::none, counting(32, 0))};
    o.boot[0].info_table = true;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
    o.boot = {entry(BootPlatform::x86, BootEmulation::none, counting(512, 0))};
    o.iso9660 = false;
    o.udf = UdfRevision::r2_01;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
    o.boot = {BootEntry{}};
    o.iso9660 = true;
    EXPECT_EQ(b.build(sink, o).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::fs
