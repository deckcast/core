// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <gtest/gtest.h>

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>

#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives bytes of a pattern.
std::vector<u8> pattern(usize n, u8 seed) {
    std::vector<u8> out(n);
    for (usize i = 0; i < n; ++i) {
        out[i] = static_cast<u8>(i * 7 + seed);
    }
    return out;
}

/// Reads a whole file of an image through open_fat().
std::vector<u8> read_back(const std::vector<u8>& image, const std::string& path) {
    MemorySource source(image, 512);
    auto volume = open_fat(source);
    if (!volume.ok()) {
        return {};
    }
    auto entry = volume.value().find(path);
    if (!entry.ok()) {
        return {};
    }
    std::vector<u8> out(static_cast<usize>(entry.value().size));
    auto n = volume.value().read(entry.value(), 0, out);
    return n.ok() ? out : std::vector<u8>{};
}

/// Lists the names of a folder of an image through open_fat().
std::vector<std::string> names(const std::vector<u8>& image, const std::string& path) {
    MemorySource source(image, 512);
    auto volume = open_fat(source);
    if (!volume.ok()) {
        return {};
    }
    auto folder = path == "/" ? Result<Entry>(volume.value().root()) : volume.value().find(path);
    if (!folder.ok()) {
        return {};
    }
    auto list = volume.value().list(folder.value());
    std::vector<std::string> out;
    for (const auto& e : list.value()) {
        out.push_back(e.name);
    }
    return out;
}

/// Each format of the table has the size and a FAT that holds its clusters, and each one formats and opens.
TEST(FatImage, FormatsEachFloppyFormat) {
    ASSERT_EQ(floppy_formats().size(), 21U);
    ASSERT_NE(find_floppy_format("DMF 1.68 MB (1 KB clusters)"), nullptr);
    EXPECT_EQ(find_floppy_format(u64{1720320})->name, "DMF 1.68 MB");
    EXPECT_EQ(find_floppy_format(std::string_view("5 MB")), nullptr);
    for (const auto& f : floppy_formats()) {
        auto img = make_floppy_image(f, {"DISK", 0x1234, "MSDOS5.0"});
        ASSERT_TRUE(img.ok()) << f.name;
        EXPECT_EQ(img.value().size(), f.bytes()) << f.name;
        EXPECT_EQ(find_floppy_format(f.name), &f) << f.name;
        EXPECT_EQ(find_floppy_format(f.bytes())->bytes(), f.bytes()) << f.name;
        MemorySource source(img.value(), 512);
        auto volume = open_fat(source);
        ASSERT_TRUE(volume.ok()) << f.name << ": " << volume.error().message;
        EXPECT_EQ(volume.value().info().type, FatType::fat12) << f.name;
        EXPECT_EQ(volume.value().info().label, "DISK") << f.name;
        auto edit = FatImage::open(img.value());
        ASSERT_TRUE(edit.ok()) << f.name;
        EXPECT_TRUE(edit.value().fat12());
    }
    EXPECT_EQ(find_floppy_format(1474560)->name, "1.44 MB");
    EXPECT_EQ(find_floppy_format(1000), nullptr);
}

/// Adds files with short and long names to the root and to folders, and reads them back.
TEST(FatImage, AddsFilesAndFolders) {
    auto img = make_floppy_image(*find_floppy_format(1474560));
    ASSERT_TRUE(img.ok());
    auto edit = FatImage::open(std::move(img).value());
    ASSERT_TRUE(edit.ok());
    auto& e = edit.value();
    const u64 free = e.free_bytes();
    const auto big = pattern(70000, 3);
    DateTime when{2024, 5, 6, 7, 8, 10, 0};
    ASSERT_TRUE(e.add_file("README.TXT", pattern(100, 1), when).ok());
    ASSERT_TRUE(e.make_folder("/Samples/Drums", when, true).ok());
    ASSERT_TRUE(e.add_file("/Samples/Drums/Kick drum long name.wav", big, when).ok());
    ASSERT_TRUE(e.add_file("/Samples/empty", {}, when).ok());
    EXPECT_EQ(e.free_bytes(), free - 512 - 2 * 512 - 137 * 512);
    const auto image = e.bytes();
    EXPECT_EQ(read_back(image, "/README.TXT"), pattern(100, 1));
    EXPECT_EQ(read_back(image, "/samples/drums/KICK DRUM LONG NAME.WAV"), big);
    EXPECT_EQ(names(image, "/"), (std::vector<std::string>{"Samples", "README.TXT"}));
    EXPECT_EQ(names(image, "/Samples"), (std::vector<std::string>{"Drums", "empty"}));
    EXPECT_EQ(e.add_file("readme.txt", pattern(5, 1)).error().code, ErrorCode::conflict);
    EXPECT_TRUE(e.add_file("readme.txt", pattern(5, 2), when, true).ok());
    EXPECT_EQ(read_back(e.bytes(), "/README.TXT"), pattern(5, 2));
    EXPECT_EQ(e.add_file("/Missing/a.txt", pattern(5, 1)).error().code, ErrorCode::not_found);
    EXPECT_EQ(e.add_file("bad?name", pattern(5, 1)).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(e.add_file("huge.bin", pattern(1500000, 1)).error().code, ErrorCode::io);
    // A name that differs from a valid 8.3 name only in case keeps that short name, without a "~1" tail.
    ASSERT_TRUE(e.add_file("notes.txt", pattern(5, 3)).ok());
    const std::string raw(e.bytes().begin(), e.bytes().end());
    EXPECT_NE(raw.find("NOTES   TXT"), std::string::npos);
    EXPECT_EQ(raw.find("NOTES~1 TXT"), std::string::npos);
    EXPECT_EQ(read_back(e.bytes(), "/notes.txt"), pattern(5, 3));
}

/// Fills a subfolder past one cluster, so that it grows, and fills the fixed root folder.
TEST(FatImage, GrowsSubfoldersAndStopsAtAFullRoot) {
    auto img = make_floppy_image(*find_floppy_format(368640));
    ASSERT_TRUE(img.ok());
    auto edit = FatImage::open(std::move(img).value());
    ASSERT_TRUE(edit.ok());
    auto& e = edit.value();
    ASSERT_TRUE(e.make_folder("SUB").ok());
    for (int i = 0; i < 70; ++i) {
        ASSERT_TRUE(e.add_file("SUB/F" + std::to_string(i) + ".BIN", pattern(10, static_cast<u8>(i))).ok()) << i;
    }
    EXPECT_EQ(names(e.bytes(), "/SUB").size(), 70U);
    EXPECT_EQ(read_back(e.bytes(), "/SUB/F69.BIN"), pattern(10, 69));
    int added = 1;
    while (e.add_file("R" + std::to_string(added) + ".TXT", pattern(1, 0)).ok()) {
        ++added;
    }
    EXPECT_EQ(added, 112);
    EXPECT_EQ(e.add_file("LAST.TXT", pattern(1, 0)).error().code, ErrorCode::io);
}

/// Deletes a file and a folder with its files, and frees their clusters.
TEST(FatImage, DeletesFilesAndFolders) {
    auto img = make_floppy_image(*find_floppy_format(737280));
    ASSERT_TRUE(img.ok());
    auto edit = FatImage::open(std::move(img).value());
    ASSERT_TRUE(edit.ok());
    auto& e = edit.value();
    const u64 free = e.free_bytes();
    ASSERT_TRUE(e.make_folder("A/B", {}, true).ok());
    ASSERT_TRUE(e.add_file("A/B/one file.bin", pattern(5000, 1)).ok());
    ASSERT_TRUE(e.add_file("A/two.bin", pattern(3000, 1)).ok());
    ASSERT_TRUE(e.add_file("keep.bin", pattern(10, 1)).ok());
    ASSERT_TRUE(e.remove("A").ok());
    EXPECT_EQ(names(e.bytes(), "/"), (std::vector<std::string>{"keep.bin"}));
    EXPECT_EQ(e.free_bytes(), free - 1024);
    ASSERT_TRUE(e.remove("/keep.bin").ok());
    EXPECT_EQ(e.free_bytes(), free);
    EXPECT_EQ(e.remove("keep.bin").error().code, ErrorCode::not_found);
    EXPECT_EQ(e.remove("/").error().code, ErrorCode::invalid_argument);
}

/// Renames a file and a folder, keeps their data, and refuses a name in use.
TEST(FatImage, RenamesFilesAndFolders) {
    auto img = make_floppy_image(*find_floppy_format(1474560));
    ASSERT_TRUE(img.ok());
    auto edit = FatImage::open(std::move(img).value());
    ASSERT_TRUE(edit.ok());
    auto& e = edit.value();
    ASSERT_TRUE(e.make_folder("DIR").ok());
    ASSERT_TRUE(e.add_file("DIR/A.TXT", pattern(700, 4)).ok());
    ASSERT_TRUE(e.add_file("B.TXT", pattern(10, 4)).ok());
    ASSERT_TRUE(e.rename("DIR/A.TXT", "A much longer name.txt").ok());
    ASSERT_TRUE(e.rename("DIR", "Folder").ok());
    EXPECT_EQ(read_back(e.bytes(), "/Folder/A much longer name.txt"), pattern(700, 4));
    EXPECT_EQ(e.rename("B.TXT", "folder").error().code, ErrorCode::conflict);
    EXPECT_TRUE(e.rename("B.TXT", "b.txt").ok());
    EXPECT_EQ(names(e.bytes(), "/"), (std::vector<std::string>{"Folder", "b.txt"}));
}

/// Changes the label and the boot code, and keeps the BIOS parameter block.
TEST(FatImage, SetsTheLabelAndTheBootCode) {
    auto img = make_floppy_image(*find_floppy_format(1474560), {"OLD", 1, "MSDOS5.0"});
    ASSERT_TRUE(img.ok());
    auto edit = FatImage::open(std::move(img).value());
    ASSERT_TRUE(edit.ok());
    auto& e = edit.value();
    ASSERT_TRUE(e.set_label("new label").ok());
    MemorySource source(e.bytes(), 512);
    EXPECT_EQ(open_fat(source).value().info().label, "NEW LABEL");
    std::vector<u8> boot(512, 0x90);
    boot[510] = 0x55;
    boot[511] = 0xAA;
    const std::vector<u8> bpb(e.bytes().begin() + 3, e.bytes().begin() + 62);
    ASSERT_TRUE(e.set_boot_sector(boot).ok());
    EXPECT_EQ(e.bytes()[0], 0x90);
    EXPECT_EQ(e.bytes()[100], 0x90);
    EXPECT_EQ(std::vector<u8>(e.bytes().begin() + 3, e.bytes().begin() + 62), bpb);
    boot[511] = 0;
    EXPECT_EQ(e.set_boot_sector(boot).error().code, ErrorCode::invalid_argument);
}

/// Refuses bytes that are not a FAT12 or FAT16 volume.
TEST(FatImage, RefusesOtherBytes) {
    EXPECT_EQ(FatImage::open(std::vector<u8>(100, 0)).error().code, ErrorCode::parse);
    EXPECT_EQ(FatImage::open(std::vector<u8>(4096, 0)).error().code, ErrorCode::parse);
    auto img = make_floppy_image(*find_floppy_format(1474560));
    ASSERT_TRUE(img.ok());
    img.value().resize(100000);
    EXPECT_EQ(FatImage::open(std::move(img).value()).error().code, ErrorCode::parse);
}

}  // namespace
}  // namespace dc::fs
