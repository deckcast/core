// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/d64.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives the byte offset of a sector.
usize at(u32 track, u32 sector) {
    return static_cast<usize>(d64_sector_offset(track, sector).value());
}

/// Gives bytes of a pattern.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 7 + seed);
    }
    return out;
}

/// Writes a file as a sector chain through the sectors, and gives nothing.
void write_chain(std::vector<u8>& img, const std::vector<std::pair<u32, u32>>& sectors, const std::vector<u8>& data) {
    usize done = 0;
    for (usize i = 0; i < sectors.size(); ++i) {
        const usize s = at(sectors[i].first, sectors[i].second);
        const usize n = std::min<usize>(254, data.size() - done);
        std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(done), n,
                    img.begin() + static_cast<std::ptrdiff_t>(s + 2));
        done += n;
        if (i + 1 < sectors.size()) {
            img[s] = static_cast<u8>(sectors[i + 1].first);
            img[s + 1] = static_cast<u8>(sectors[i + 1].second);
        } else {
            img[s] = 0;
            img[s + 1] = static_cast<u8>(n + 1);
        }
    }
}

/// Writes a directory entry: the type, the first sector, the name and the blocks.
void put_entry(std::vector<u8>& img, u32 sector, usize index, u8 type, u32 track, u32 first, const std::string& name,
               u16 blocks) {
    const usize p = at(18, sector) + index * 32;
    img[p + 2] = type;
    img[p + 3] = static_cast<u8>(track);
    img[p + 4] = static_cast<u8>(first);
    for (usize i = 0; i < 16; ++i) {
        img[p + 5 + i] = i < name.size() ? static_cast<u8>(name[i]) : u8{0xA0};
    }
    img[p + 0x1E] = static_cast<u8>(blocks);
    img[p + 0x1F] = static_cast<u8>(blocks >> 8U);
}

/// The test disk: a PRG file of three sectors with interleave, a SEQ file in one sector, a scratched entry, and a
/// second directory sector with a locked USR file.
struct TestDisk {
    std::vector<u8> image = std::vector<u8>(174848, 0);
    std::vector<u8> game = pattern(600, 1);
    std::vector<u8> notes = pattern(40, 2);
    std::vector<u8> tool = pattern(254, 3);

    /// Builds the disk.
    TestDisk() {
        const usize bam = at(18, 0);
        image[bam] = 18;
        image[bam + 1] = 1;
        image[bam + 2] = 0x41;
        for (u32 t = 1; t <= 35; ++t) {
            image[bam + 4 * t] = static_cast<u8>(d64_sectors_in_track(t));
        }
        for (usize i = 0; i < 27; ++i) {
            image[bam + 0x90 + i] = 0xA0;
        }
        std::copy_n("MY DISK", 7, image.begin() + static_cast<std::ptrdiff_t>(bam + 0x90));
        image[bam + 0xA2] = 'A';
        image[bam + 0xA3] = 'B';
        image[bam + 0xA5] = '2';
        image[bam + 0xA6] = 'A';
        image[at(18, 1)] = 18;
        image[at(18, 1) + 1] = 4;
        put_entry(image, 1, 0, 0x82, 17, 0, "GAME", 3);
        put_entry(image, 1, 1, 0x81, 19, 0, "NOTES", 1);
        put_entry(image, 1, 2, 0x00, 17, 5, "OLD", 1);
        image[at(18, 4)] = 0;
        image[at(18, 4) + 1] = 0xFF;
        put_entry(image, 4, 0, 0xC3, 1, 0, "TOOL", 1);
        write_chain(image, {{17, 0}, {17, 10}, {17, 20}}, game);
        write_chain(image, {{19, 0}}, notes);
        write_chain(image, {{1, 0}}, tool);
    }
};

/// Reads all bytes of a file.
std::vector<u8> read_all(D64Volume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto n = v.read(e, 0, out);
    EXPECT_TRUE(n.ok());
    out.resize(n.ok() ? n.value() : 0);
    return out;
}

/// The sector offsets follow the zones of the 1541.
TEST(D64, GivesSectorOffsets) {
    EXPECT_EQ(d64_sectors_in_track(1), 21U);
    EXPECT_EQ(d64_sectors_in_track(18), 19U);
    EXPECT_EQ(d64_sectors_in_track(25), 18U);
    EXPECT_EQ(d64_sectors_in_track(40), 17U);
    EXPECT_EQ(d64_sectors_in_track(41), 0U);
    EXPECT_EQ(d64_sector_offset(18, 0).value(), 0x16500U);
    EXPECT_EQ(d64_sector_offset(35, 16).value(), 174848U - 256U);
    EXPECT_FALSE(d64_sector_offset(1, 21).ok());
    EXPECT_FALSE(d64_sector_offset(0, 0).ok());
}

/// The reader gives the BAM facts, lists the files in directory order with their type as the extension, and reads
/// the sector chains.
TEST(D64, ListsAndReadsFiles) {
    const TestDisk disk;
    MemorySource source(disk.image, 1);
    ASSERT_TRUE(has_d64(source));
    auto volume = open_d64(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto& v = volume.value();
    EXPECT_EQ(v.info().label, "MY DISK");
    EXPECT_EQ(v.info().id, "AB");
    EXPECT_EQ(v.info().dos_type, "2A");
    EXPECT_EQ(v.info().tracks, 35U);
    EXPECT_FALSE(v.info().has_error_bytes);
    EXPECT_EQ(v.info().free_blocks, 664U);
    EXPECT_EQ(v.info().deleted, 1U);
    auto files = v.list(v.root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 3U);
    EXPECT_EQ(files.value()[0].name, "GAME.prg");
    EXPECT_EQ(files.value()[1].name, "NOTES.seq");
    EXPECT_EQ(files.value()[2].name, "TOOL.usr");
    EXPECT_EQ(files.value()[0].size, 600U);
    EXPECT_EQ(read_all(v, files.value()[0]), disk.game);
    EXPECT_EQ(read_all(v, v.find("/notes.seq").value()), disk.notes);
    auto tool = v.find("TOOL.usr");
    ASSERT_TRUE(tool.ok());
    EXPECT_EQ(read_all(v, tool.value()), disk.tool);
    auto facts = v.file_info(tool.value());
    ASSERT_TRUE(facts.ok());
    EXPECT_TRUE(facts.value().locked);
    EXPECT_TRUE(facts.value().closed);
    EXPECT_STREQ(d64_type_name(facts.value().type), "USR");

    std::vector<u8> part(100);
    auto n = v.read(files.value()[0], 200, part);
    ASSERT_TRUE(n.ok());
    ASSERT_EQ(n.value(), 100U);
    EXPECT_TRUE(std::equal(part.begin(), part.end(), disk.game.begin() + 200));

    std::array<u8, kD64SectorBytes> raw{};
    ASSERT_TRUE(v.read_sector(17, 10, raw).ok());
    EXPECT_EQ(raw[0], 17);
    EXPECT_EQ(raw[1], 20);
    EXPECT_EQ(v.error_byte(1, 0).value(), 1);
}

/// An image with error bytes gives them, and a 40-track image is read.
TEST(D64, ReadsErrorBytesAndFortyTracks) {
    TestDisk disk;
    auto with_errors = disk.image;
    with_errors.resize(175531, 1);
    with_errors[174848 + 5] = 5;
    MemorySource a(with_errors, 1);
    auto v = open_d64(a);
    ASSERT_TRUE(v.ok());
    EXPECT_TRUE(v.value().info().has_error_bytes);
    EXPECT_EQ(v.value().error_byte(1, 5).value(), 5);
    EXPECT_EQ(v.value().error_byte(1, 6).value(), 1);

    auto forty = disk.image;
    forty.resize(196608, 0);
    MemorySource b(forty, 1);
    auto w = open_d64(b);
    ASSERT_TRUE(w.ok());
    EXPECT_EQ(w.value().info().tracks, 40U);
    std::array<u8, kD64SectorBytes> raw{};
    EXPECT_TRUE(w.value().read_sector(40, 16, raw).ok());
    EXPECT_FALSE(open_d64(a).value().read_sector(40, 16, raw).ok());
}

/// A loop in a file chain gives an empty file and leaves the other files; other sources are refused.
TEST(D64, HandlesDamage) {
    TestDisk disk;
    const usize s = at(17, 20);
    disk.image[s] = 17;
    disk.image[s + 1] = 0;  // Back to the first sector.
    MemorySource source(disk.image, 1);
    auto v = open_d64(source);
    ASSERT_TRUE(v.ok());
    auto files = v.value().list(v.value().root()).value();
    ASSERT_EQ(files.size(), 3U);
    EXPECT_EQ(files[0].size, 0U);
    EXPECT_EQ(files[1].size, 40U);

    MemorySource zeros(std::vector<u8>(174848, 0), 1);
    EXPECT_FALSE(has_d64(zeros));
    MemorySource small(std::vector<u8>(1000, 0), 1);
    EXPECT_FALSE(open_d64(small).ok());
}

}  // namespace
}  // namespace dc::fs
