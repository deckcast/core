// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/amiga.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives bytes of a pattern.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 7 + seed + i / 251);
    }
    return out;
}

/// Writes a big-endian long at a byte offset.
void put_be(std::vector<u8>& img, usize at, u32 v) {
    img[at] = static_cast<u8>(v >> 24U);
    img[at + 1] = static_cast<u8>(v >> 16U);
    img[at + 2] = static_cast<u8>(v >> 8U);
    img[at + 3] = static_cast<u8>(v);
}

/// Sets the checksum (long 5) of a block so that the sum of its longs is 0.
void seal(std::vector<u8>& img, u32 block) {
    const usize base = usize{block} * 512;
    put_be(img, base + 20, 0);
    u32 sum = 0;
    for (usize i = 0; i < 512; i += 4) {
        sum += (u32{img[base + i]} << 24U) | (u32{img[base + i + 1]} << 16U) | (u32{img[base + i + 2]} << 8U) |
               u32{img[base + i + 3]};
    }
    put_be(img, base + 20, 0U - sum);
}

/// Reads all bytes of a file of a volume.
std::vector<u8> read_all(AmigaVolume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    EXPECT_EQ(v.read(e, 0, out).value(), out.size());
    return out;
}

/// Reads a disk made by hand from the byte offsets of the format description: an OFS disk with the file "A" of 5
/// bytes in hash slot 6 of the root.
TEST(Amiga, ReadsAHandMadeDisk) {
    std::vector<u8> img(kAdfDoubleDensityBytes, 0);
    img[0] = 'D';
    img[1] = 'O';
    img[2] = 'S';
    const usize root = 880 * 512;
    put_be(img, root, 2);
    put_be(img, root + 12, 72);
    // hash("A") = (1 * 13 + 'A') & 0x7FF = 78; 78 % 72 = 6.
    put_be(img, root + 24 + 6 * 4, 882);
    img[root + 432] = 4;
    std::copy_n("Work", 4, img.begin() + static_cast<std::ptrdiff_t>(root + 433));
    put_be(img, root + 508, 1);
    seal(img, 880);
    const usize h = 882 * 512;
    put_be(img, h, 2);
    put_be(img, h + 4, 882);
    put_be(img, h + 8, 1);
    put_be(img, h + 16, 883);
    put_be(img, h + 308, 883);   // The first data block is the last long of the table.
    put_be(img, h + 320, 0x05);  // Deny write and delete.
    put_be(img, h + 324, 5);
    img[h + 328] = 2;
    std::copy_n("hi", 2, img.begin() + static_cast<std::ptrdiff_t>(h + 329));
    put_be(img, h + 420, 3287);  // 1 January 1987.
    put_be(img, h + 424, 754);   // 12:34.
    put_be(img, h + 428, 150);   // 3 seconds.
    img[h + 432] = 1;
    img[h + 433] = 'A';
    put_be(img, h + 500, 880);
    put_be(img, h + 508, static_cast<u32>(-3));
    seal(img, 882);
    const usize d = 883 * 512;
    put_be(img, d, 8);
    put_be(img, d + 4, 882);
    put_be(img, d + 8, 1);
    put_be(img, d + 12, 5);
    std::copy_n("HELLO", 5, img.begin() + static_cast<std::ptrdiff_t>(d + 24));
    seal(img, 883);

    MemorySource source(img, 512);
    EXPECT_TRUE(has_amiga(source));
    auto v = open_amiga(source);
    ASSERT_TRUE(v.ok()) << v.error().message;
    EXPECT_EQ(v.value().info().label, "Work");
    EXPECT_FALSE(v.value().info().ffs);
    EXPECT_EQ(v.value().info().root_block, 880U);
    EXPECT_EQ(v.value().info().bad_checksums, 0U);
    auto e = v.value().find("/a");
    ASSERT_TRUE(e.ok()) << e.error().message;
    EXPECT_EQ(e.value().size, 5U);
    const auto bytes = read_all(v.value(), e.value());
    EXPECT_EQ(std::string(bytes.begin(), bytes.end()), "HELLO");
    EXPECT_EQ(e.value().modified.year, 1987);
    EXPECT_EQ(e.value().modified.month, 1);
    EXPECT_EQ(e.value().modified.day, 1);
    EXPECT_EQ(e.value().modified.hour, 12);
    EXPECT_EQ(e.value().modified.minute, 34);
    EXPECT_EQ(e.value().modified.second, 3);
    auto facts = v.value().file_info(e.value());
    ASSERT_TRUE(facts.ok());
    EXPECT_EQ(facts.value().comment, "hi");
    EXPECT_EQ(amiga_protection_text(facts.value().protection), "----r-e-");
}

/// Makes FFS and OFS disks with folders and files (one with extension blocks) and reads them back.
TEST(Amiga, MakesAndReadsDisks) {
    for (const bool ffs : {true, false}) {
        for (const bool hd : {false, true}) {
            const auto big = pattern(60000, 3);  // More than 72 data blocks: it needs an extension block.
            const auto small = pattern(700, 9);
            const std::vector<AmigaNewFile> files{
                {"S", true, {}, ""},
                {"S/Startup-Sequence", false, {'e', 'c', 'h', 'o', '\n'}, "boot"},
                {"Samples", true, {}, ""},
                {"Samples/Kick.raw", false, big, ""},
                {"Samples/Snare.raw", false, small, "Ä note"},
                {"Empty", false, {}, ""},
            };
            AdfOptions o;
            o.label = "Drums";
            o.ffs = ffs;
            o.high_density = hd;
            o.date = DateTime{2026, 12, 15, 10, 20, 30, 0};
            auto img = make_adf_image(o, files);
            ASSERT_TRUE(img.ok()) << img.error().message;
            ASSERT_EQ(img.value().size(), hd ? kAdfHighDensityBytes : kAdfDoubleDensityBytes);
            MemorySource source(img.value(), 512);
            ASSERT_TRUE(has_amiga(source));
            auto v = open_amiga(source);
            ASSERT_TRUE(v.ok()) << v.error().message;
            const auto& info = v.value().info();
            EXPECT_EQ(info.label, "Drums");
            EXPECT_EQ(info.ffs, ffs);
            EXPECT_EQ(info.root_block, hd ? 1760U : 880U);
            EXPECT_TRUE(info.bitmap_valid);
            EXPECT_EQ(info.bad_checksums, 0U);
            EXPECT_EQ(info.created, o.date);
            const u32 per = ffs ? 512 : 488;
            /// Gives the data blocks of a file of a size.
            const auto data_blocks = [per](usize n) { return static_cast<u32>((n + per - 1) / per); };
            const u32 used = 2 + 6 + data_blocks(5) + data_blocks(big.size()) + 1 + data_blocks(small.size());
            EXPECT_EQ(info.free_blocks, (hd ? 3520U : 1760U) - 2 - used);  // The bitmap starts at block 2.

            auto root = v.value().list(v.value().root());
            ASSERT_TRUE(root.ok());
            ASSERT_EQ(root.value().size(), 3U);
            EXPECT_EQ(root.value()[0].name, "Empty");
            EXPECT_EQ(root.value()[1].name, "S");
            EXPECT_TRUE(root.value()[1].folder);
            auto kick = v.value().find("/samples/KICK.RAW");
            ASSERT_TRUE(kick.ok()) << kick.error().message;
            EXPECT_EQ(read_all(v.value(), kick.value()), big);
            std::vector<u8> part(1000);
            ASSERT_EQ(v.value().read(kick.value(), 59500, part).value(), 500U);
            EXPECT_TRUE(std::equal(part.begin(), part.begin() + 500, big.begin() + 59500));
            auto snare = v.value().find("Samples/Snare.raw");
            ASSERT_TRUE(snare.ok());
            EXPECT_EQ(read_all(v.value(), snare.value()), small);
            EXPECT_EQ(v.value().file_info(snare.value()).value().comment, "Ä note");
            EXPECT_EQ(snare.value().modified, o.date);
            EXPECT_EQ(v.value().find("/Empty").value().size, 0U);

            std::vector<std::string> paths;
            ASSERT_TRUE(v.value()
                            .walk(  /// Keeps each path.
                                [&paths](const std::string& path, const Entry&) {
                                    paths.push_back(path);
                                    return true;
                                })
                            .ok());
            const std::vector<std::string> want{
                "/Empty", "/S", "/S/Startup-Sequence", "/Samples", "/Samples/Kick.raw", "/Samples/Snare.raw"};
            EXPECT_EQ(paths, want);
        }
    }
}

/// Refuses sources without an OFS or FFS volume, and bad input of the writer.
TEST(Amiga, Refuses) {
    std::vector<u8> zeros(kAdfDoubleDensityBytes, 0);
    MemorySource none(zeros, 512);
    EXPECT_FALSE(has_amiga(none));
    EXPECT_EQ(open_amiga(none).error().code, ErrorCode::parse);

    auto img = make_adf_image({}, {}).value();
    img[3] = 7;
    MemorySource long_names(img, 512);
    EXPECT_EQ(open_amiga(long_names).error().code, ErrorCode::unsupported);
    img[3] = 1;
    img[880 * 512 + 100] ^= 0xFFU;  // A bad root checksum.
    MemorySource bad_root(img, 512);
    EXPECT_FALSE(has_amiga(bad_root));

    const std::vector<AmigaNewFile> orphan{{"Nope/File", false, {1}, ""}};
    EXPECT_EQ(make_adf_image({}, orphan).error().code, ErrorCode::invalid_argument);
    const std::vector<AmigaNewFile> bad_name{{"a:b", false, {1}, ""}};
    EXPECT_FALSE(make_adf_image({}, bad_name).ok());
    const std::vector<AmigaNewFile> too_big{{"Big", false, std::vector<u8>(kAdfDoubleDensityBytes), ""}};
    EXPECT_EQ(make_adf_image({}, too_big).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(amiga_protection_text(0), "----rwed");
    EXPECT_EQ(amiga_protection_text(0x4F), "-s------");
}

}  // namespace
}  // namespace dc::fs
