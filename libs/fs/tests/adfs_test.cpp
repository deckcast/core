// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/adfs.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// 3 February 2001 04:05:06.37 UTC in centiseconds from 1 January 1900.
constexpr u64 kDate = 319016190637ULL;

/// Gives bytes of a pattern.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 13 + seed + i / 241);
    }
    return out;
}

/// Gives the files of the test disks: a text file with a "." in its name, a folder with a binary file and an empty
/// file.
std::vector<AdfsNewFile> test_files(usize big) {
    return {
        {"Read.Me", false, {'H', 'e', 'l', 'l', 'o', '\r'}, 0xFFF, kDate},
        {"Games", true, {}, 0xFFD, kDate},
        {"Games/Elite", false, pattern(big, 3), 0xFF8, kDate},
        {"Games/Empty", false, {}, 0xFFD, 0},
    };
}

/// Reads a whole file.
std::vector<u8> read_all(AdfsVolume& v, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    EXPECT_EQ(v.read(e, 0, out).value(), out.size());
    return out;
}

/// Checks the files of test_files() in a volume.
void check_volume(AdfsVolume& v, usize big) {
    auto root = v.list(v.root());
    ASSERT_TRUE(root.ok()) << root.error().message;
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Games");  // Sorted without case.
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "Read.Me");
    const auto text = v.find("/read.me");
    ASSERT_TRUE(text.ok()) << text.error().message;
    EXPECT_EQ(read_all(v, text.value()), (std::vector<u8>{'H', 'e', 'l', 'l', 'o', '\r'}));
    EXPECT_EQ(text.value().modified, (DateTime{2001, 2, 3, 4, 5, 6, 0}));
    const auto facts = v.file_info(text.value()).value();
    EXPECT_TRUE(facts.typed);
    EXPECT_EQ(facts.file_type, 0xFFFU);
    EXPECT_EQ(facts.centiseconds, kDate);
    EXPECT_EQ(facts.access & 3U, 3U);
    const auto elite = v.find("/Games/Elite");
    ASSERT_TRUE(elite.ok()) << elite.error().message;
    EXPECT_EQ(read_all(v, elite.value()), pattern(big, 3));
    std::vector<u8> middle(100);
    EXPECT_EQ(v.read(elite.value(), big - 40, middle).value(), 40U);
    EXPECT_EQ(middle[0], pattern(big, 3)[big - 40]);
    const auto empty = v.find("/Games/Empty");
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(empty.value().size, 0U);
    std::vector<std::string> paths;
    ASSERT_TRUE(v.walk([&](const std::string& p, const Entry&) {
                     paths.push_back(p);
                     return true;
                 }).ok());
    EXPECT_EQ(paths, (std::vector<std::string>{"/Games", "/Games/Elite", "/Games/Empty", "/Read.Me"}));
}

/// Makes old map disks of the formats S, L and D, opens them and reads the files.
TEST(Adfs, MakesAndReadsOldMapDisks) {
    struct Case {
        AdfsFormat format;   ///< The format to make.
        const char* letter;  ///< The format the reader names.
        u64 bytes;           ///< The size of the image.
        u32 dir_bytes;       ///< The bytes of a directory.
    };
    for (const auto& c : {Case{AdfsFormat::s, "S", 163840, 0x500}, Case{AdfsFormat::l, "L", 655360, 0x500},
                          Case{AdfsFormat::d, "D", 819200, 0x800}}) {
        const auto files = test_files(20000);
        auto img = make_adfs_image(c.format, "Arcade", files);
        ASSERT_TRUE(img.ok()) << img.error().message;
        EXPECT_EQ(img.value().size(), c.bytes);
        MemorySource source(img.value(), 256);
        EXPECT_TRUE(has_adfs(source));
        auto v = open_adfs(source);
        ASSERT_TRUE(v.ok()) << c.letter << ": " << v.error().message;
        EXPECT_EQ(v.value().info().format, c.letter);
        EXPECT_FALSE(v.value().info().new_map);
        EXPECT_EQ(v.value().info().label, "Arcade");
        EXPECT_EQ(v.value().info().dir_bytes, c.dir_bytes);
        EXPECT_EQ(v.value().info().disk_bytes, c.bytes);
        check_volume(v.value(), 20000);
    }
}

/// Makes an E format disk (a new map of one zone), opens it and reads the files.
TEST(Adfs, MakesAndReadsAnEFormatDisk) {
    const auto files = test_files(300000);
    auto img = make_adfs_image(AdfsFormat::e, "RiscOS", files);
    ASSERT_TRUE(img.ok()) << img.error().message;
    ASSERT_EQ(img.value().size(), 819200U);
    EXPECT_EQ(std::string(img.value().begin() + 0x801, img.value().begin() + 0x805), "Nick");
    MemorySource source(img.value(), 1024);
    auto v = open_adfs(source);
    ASSERT_TRUE(v.ok()) << v.error().message;
    const auto& info = v.value().info();
    EXPECT_EQ(info.format, "E");
    EXPECT_TRUE(info.new_map);
    EXPECT_EQ(info.zones, 1U);
    EXPECT_EQ(info.id_bits, 15U);
    EXPECT_EQ(info.map_bit_bytes, 128U);
    EXPECT_EQ(info.label, "RiscOS");
    check_volume(v.value(), 300000);
    // A changed map byte breaks the zone check byte.
    img.value()[100] ^= 0x10;
    MemorySource broken(img.value(), 1024);
    EXPECT_FALSE(has_adfs(broken));
}

/// Refuses other data, bad names, full folders and files that do not fit.
TEST(Adfs, RefusesOtherDataAndBadInput) {
    MemorySource zeros(std::vector<u8>(819200, 0), 1024);
    EXPECT_FALSE(has_adfs(zeros));
    EXPECT_EQ(open_adfs(zeros).error().code, ErrorCode::parse);
    const std::vector<AdfsNewFile> bad{{"Bad:Name", false, {1}, 0xFFD, 0}};
    EXPECT_EQ(make_adfs_image(AdfsFormat::l, "", bad).error().code, ErrorCode::invalid_argument);
    const std::vector<AdfsNewFile> longer{{"ElevenChars", false, {1}, 0xFFD, 0}};
    EXPECT_EQ(make_adfs_image(AdfsFormat::l, "", longer).error().code, ErrorCode::invalid_argument);
    std::vector<AdfsNewFile> many;
    for (int i = 0; i < 48; ++i) {
        many.push_back({"F" + std::to_string(i), false, {1}, 0xFFD, 0});
    }
    EXPECT_EQ(make_adfs_image(AdfsFormat::s, "", many).error().code, ErrorCode::invalid_argument);
    many.pop_back();
    EXPECT_TRUE(make_adfs_image(AdfsFormat::s, "", many).ok());
    const std::vector<AdfsNewFile> huge{{"Huge", false, std::vector<u8>(200000, 1), 0xFFD, 0}};
    EXPECT_EQ(make_adfs_image(AdfsFormat::s, "", huge).error().code, ErrorCode::invalid_argument);
    // An S disk without a label is named "$".
    MemorySource unnamed(make_adfs_image(AdfsFormat::s, "", many).value(), 256);
    EXPECT_EQ(open_adfs(unnamed).value().info().label, "$");
}

}  // namespace
}  // namespace dc::fs
