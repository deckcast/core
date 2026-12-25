// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <string>
#include <system_error>
#include <vector>

#include "iso_builder.hpp"

namespace dc::fs {
namespace {

/// Gives bytes 0, 1, 2 and on, so that each offset of a file has a known value.
std::vector<u8> counting(usize n, u8 start = 0) {
    std::vector<u8> v(n);
    std::iota(v.begin(), v.end(), start);
    return v;
}

/// Gives the image that most tests use: a README in the root, a DOCS folder with a Unicode Joliet
/// name, a hidden file, and a file in three extents.
std::vector<u8> sample_image() {
    std::vector<test::TestFile> files;
    files.push_back({"", "README.TXT;1", u"Read me.txt", {'h', 'e', 'l', 'l', 'o'}, 0, false});
    files.push_back({"", "BIG.BIN;1", u"big file.bin", counting(3 * 2048 + 100), 2048, false});
    files.push_back({"DOCS", "NOTES.TXT;1", u"Notes – 2026.txt", counting(5000, 7), 0, false});
    files.push_back({"DOCS", "SECRET.TXT;1", u"secret.txt", {'x'}, 0, true});
    return test::build_iso({{"DOCS", u"Documents ÄÖÜ"}}, files);
}

/// Checks the volume facts and that Joliet is the default.
TEST(Iso9660, ReadsTheVolumeFacts) {
    MemorySource source(sample_image(), 2048);
    EXPECT_TRUE(has_iso9660(source));
    auto volume = open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    const auto& info = volume.value().info();
    EXPECT_TRUE(info.joliet);
    EXPECT_EQ(info.joliet_level, 3);
    EXPECT_EQ(info.label, "Test disc ÄÖ");
    EXPECT_EQ(info.preparer, "DeckCast test");  // The Joliet identifier, with its case.
    EXPECT_EQ(info.block_size, 2048U);
    EXPECT_EQ(info.block_count, source.block_count());
    EXPECT_EQ(info.created, (DateTime{2026, 3, 2, 14, 30, 5, 60}));
}

/// Checks the Joliet names, the folders, the dates and the hidden flag.
TEST(Iso9660, ListsTheJolietNames) {
    MemorySource source(sample_image(), 2048);
    auto volume = open_iso9660(source).value();
    auto root = volume.list(volume.root());
    ASSERT_TRUE(root.ok());
    ASSERT_EQ(root.value().size(), 3U);
    EXPECT_EQ(root.value()[0].name, "Documents ÄÖÜ");
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "Read me.txt");
    EXPECT_EQ(root.value()[1].size, 5U);
    EXPECT_EQ(root.value()[1].modified, (DateTime{2026, 3, 2, 14, 30, 5, 60}));
    EXPECT_EQ(root.value()[2].name, "big file.bin");
    EXPECT_FALSE(volume.damaged());

    auto docs = volume.list(root.value()[0]);
    ASSERT_TRUE(docs.ok());
    ASSERT_EQ(docs.value().size(), 2U);
    EXPECT_EQ(docs.value()[0].name, "Notes – 2026.txt");
    EXPECT_FALSE(docs.value()[0].hidden);
    EXPECT_TRUE(docs.value()[1].hidden);
}

/// Checks the ISO names without Joliet: the version and the dot at the end are removed.
TEST(Iso9660, ListsTheIsoNamesWhenAsked) {
    MemorySource source(sample_image(), 2048);
    IsoOptions options;
    options.prefer_joliet = false;
    auto volume = open_iso9660(source, options).value();
    EXPECT_FALSE(volume.info().joliet);
    EXPECT_EQ(volume.info().label, "TEST_DISC");
    auto file = volume.find("/DOCS/NOTES.TXT");
    ASSERT_TRUE(file.ok()) << file.error().message;
    EXPECT_EQ(file.value().size, 5000U);
}

/// Checks that a file in three extents is one entry, and that a read across the extents gives the right bytes.
TEST(Iso9660, JoinsTheExtentsOfALargeFile) {
    MemorySource source(sample_image(), 2048);
    auto volume = open_iso9660(source).value();
    auto big = volume.find("/big file.bin");
    ASSERT_TRUE(big.ok()) << big.error().message;
    EXPECT_EQ(big.value().extents.size(), 4U);
    EXPECT_EQ(big.value().size, 3U * 2048U + 100U);
    std::vector<u8> out(static_cast<usize>(big.value().size) + 50);
    auto n = volume.read(big.value(), 0, out);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), big.value().size);
    const auto expected = counting(3 * 2048 + 100);
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), out.begin()));
    // A read that starts in the second extent and ends in the fourth.
    std::vector<u8> mid(4000);
    ASSERT_EQ(volume.read(big.value(), 3000, mid).value(), big.value().size - 3000);
    EXPECT_TRUE(std::equal(expected.begin() + 3000, expected.end(), mid.begin()));
}

/// Checks a read from an offset inside a file and a read past the end.
TEST(Iso9660, ReadsFromAnOffset) {
    MemorySource source(sample_image(), 2048);
    auto volume = open_iso9660(source).value();
    auto notes = volume.find("/Documents ÄÖÜ/Notes – 2026.txt").value();
    std::vector<u8> out(10);
    ASSERT_EQ(volume.read(notes, 4995, out).value(), 5U);
    for (usize i = 0; i < 5; ++i) {
        EXPECT_EQ(out[i], static_cast<u8>(7 + 4995 + i));
    }
    EXPECT_EQ(volume.read(notes, 6000, out).value(), 0U);
    EXPECT_FALSE(volume.find("/Documents ÄÖÜ/missing").ok());
    EXPECT_FALSE(volume.find("/Read me.txt/below").ok());
}

/// Checks that the walk visits each entry once, with its path.
TEST(Iso9660, WalksAllEntries) {
    MemorySource source(sample_image(), 2048);
    auto volume = open_iso9660(source).value();
    std::vector<std::string> paths;
    ASSERT_TRUE(volume
                    .walk([&](const std::string& path, const Entry&) {
                        paths.push_back(path);
                        return true;
                    })
                    .ok());
    const std::vector<std::string> expected{"/Documents ÄÖÜ", "/Read me.txt", "/big file.bin",
                                            "/Documents ÄÖÜ/Notes – 2026.txt", "/Documents ÄÖÜ/secret.txt"};
    EXPECT_EQ(paths, expected);
}

/// Checks that a folder that points back to the root does not make the walk loop.
TEST(Iso9660, StopsALoopInADamagedImage) {
    auto image = sample_image();
    MemorySource first(image, 2048);
    auto volume = open_iso9660(first).value();
    const auto docs = volume.find("/Documents ÄÖÜ").value();
    const auto root_block = static_cast<u32>(volume.root().extents.front().block);
    // Point the DOCS record of the Joliet root at the Joliet root itself.
    const usize at = static_cast<usize>(root_block) * 2048;
    for (usize pos = at; pos < at + 2048 && image[pos] != 0; pos += image[pos]) {
        if (image[pos + 2] == static_cast<u8>(docs.extents.front().block)) {
            test::both32(&image[pos + 2], root_block);
        }
    }
    MemorySource source(image, 2048);
    auto looped = open_iso9660(source).value();
    int visits = 0;
    ASSERT_TRUE(looped.walk([&](const std::string&, const Entry&) { return ++visits < 1000; }).ok());
    EXPECT_LT(visits, 10);
}

/// Lists each folder tree of a volume, also a second Joliet descriptor and an ISO 9660:1999 descriptor, and opens each
/// one. All trees point to the same file data.
TEST(Iso9660, OpensEachFolderTree) {
    MemorySource source(test::build_iso_with_four_trees(), 2048);
    auto volume = open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value().info().tree, 1U);  // The first Joliet tree is the default.

    struct Case {
        IsoTreeKind kind;
        int joliet_level;
        const char* name;
        const char* label;
    };
    const std::vector<Case> cases{{IsoTreeKind::iso9660, 0, "README.TXT", "TEST_DISC"},
                                  {IsoTreeKind::joliet, 3, "A long name of the file.txt", "Test disc ÄÖ"},
                                  {IsoTreeKind::joliet, 1, "Readme.txt", "Test disc ÄÖ"},
                                  {IsoTreeKind::enhanced, 0, "README.TXT", "TEST_DISC"}};
    const auto trees = volume.value().info().trees;
    ASSERT_EQ(trees.size(), cases.size());
    std::optional<u64> data;
    for (usize i = 0; i < cases.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(trees[i].kind, cases[i].kind);
        EXPECT_EQ(trees[i].joliet_level, cases[i].joliet_level);
        EXPECT_EQ(trees[i].descriptor, 16 + i);
        IsoOptions options;
        options.tree = i;
        auto tree = open_iso9660(source, options);
        ASSERT_TRUE(tree.ok()) << tree.error().message;
        EXPECT_EQ(tree.value().info().tree, i);
        EXPECT_EQ(tree.value().info().label, cases[i].label);
        auto items = tree.value().list(tree.value().root());
        ASSERT_TRUE(items.ok()) << items.error().message;
        ASSERT_EQ(items.value().size(), 1U);
        EXPECT_EQ(items.value()[0].name, cases[i].name);
        const u64 block = items.value()[0].extents.front().block;
        EXPECT_EQ(block, data.value_or(block));
        data = block;
    }
    IsoOptions none;
    none.tree = cases.size();
    EXPECT_EQ(open_iso9660(source, none).error().code, ErrorCode::not_found);
}

/// Checks that a source without a volume descriptor and a source with other blocks give errors.
TEST(Iso9660, RefusesOtherData) {
    MemorySource empty(std::vector<u8>(40 * 2048, 0), 2048);
    EXPECT_FALSE(has_iso9660(empty));
    auto none = open_iso9660(empty);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::parse);
    MemorySource disk(sample_image(), 512);
    EXPECT_EQ(open_iso9660(disk).error().code, ErrorCode::unsupported);
}

/// Checks the two date formats, a date that is not set, and the offset from UTC.
TEST(Iso9660, ParsesTheDates) {
    const std::array<u8, 7> record{99, 12, 31, 23, 59, 58, static_cast<u8>(-20)};
    EXPECT_EQ(parse_record_date(record), (DateTime{1999, 12, 31, 23, 59, 58, -300}));
    const std::array<u8, 7> zero{};
    EXPECT_FALSE(parse_record_date(zero).valid());
    std::array<u8, 17> text{};
    std::memcpy(text.data(), "0000000000000000", 16);
    EXPECT_FALSE(parse_volume_date(text).valid());
}

/// Checks UCS-2 names with characters outside Latin-1 and a surrogate pair.
TEST(Iso9660, ConvertsJolietNames) {
    const std::vector<u8> name{0x00, 'A', 0x20, 0x13, 0xD8, 0x3D, 0xDE, 0x00, 0xD8, 0x00};
    EXPECT_EQ(joliet_to_utf8(name), "A–😀\xEF\xBF\xBD");
}

/// Checks the file source and the range source against the memory source.
TEST(BlockSource, ReadsFilesAndRanges) {
    const auto image = sample_image();
    const auto file = std::filesystem::temp_directory_path() / "dc_fs_test.iso";
    {
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    }
    auto source = FileSource::open(file, 2048);
    ASSERT_TRUE(source.ok()) << source.error().message;
    auto volume = open_iso9660(*source.value());
    ASSERT_TRUE(volume.ok());
    EXPECT_EQ(volume.value().find("/Read me.txt").value().size, 5U);
    std::vector<u8> block(2048);
    EXPECT_FALSE(source.value()->read(source.value()->block_count(), 1, block).ok());

    RangeSource range(*source.value(), 16, 3);
    EXPECT_EQ(range.block_count(), 3U);
    ASSERT_TRUE(range.read(0, 1, block).ok());
    EXPECT_EQ(block[0], 1);
    EXPECT_FALSE(range.read(3, 1, block).ok());
    std::vector<u8> bytes(6);
    ASSERT_TRUE(range.read_bytes(2048 + 1, bytes).ok());
    EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 5), "CD001");
    source.value().reset();
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

/// Gives one SUSP entry: the signature, the length, version 1, and the data.
std::vector<u8> susp(const char* sig, std::vector<u8> data) {
    std::vector<u8> e{static_cast<u8>(sig[0]), static_cast<u8>(sig[1]), static_cast<u8>(4 + data.size()), 1};
    e.insert(e.end(), data.begin(), data.end());
    return e;
}

/// Gives the data of an NM entry: flags 0, then the name.
std::vector<u8> nm(const std::string& name) {
    std::vector<u8> d{0};
    d.insert(d.end(), name.begin(), name.end());
    return d;
}

/// Gives a both-endian 32-bit value as 8 bytes.
std::vector<u8> both(u32 v) {
    std::vector<u8> d(8);
    test::both32(d.data(), v);
    return d;
}

/// Writes one directory record with a System Use area at p and gives its length.
usize rr_record(u8* p, u32 block, u32 length, u8 flags, const std::string& name, const std::vector<u8>& su) {
    const usize base = test::record(p, block, length, flags, name);
    std::memcpy(p + base, su.data(), su.size());
    p[0] = static_cast<u8>(base + su.size() + ((base + su.size()) % 2));
    return p[0];
}

/// Joins SUSP entries.
std::vector<u8> join(std::initializer_list<std::vector<u8>> parts) {
    std::vector<u8> out;
    for (const auto& p : parts) {
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

/// Builds a Rock Ridge image: a long name with a mode and a date, a symbolic link, a folder that Rock Ridge moved
/// to rr_moved (CL and RE), and a name in a continuation area (CE).
std::vector<u8> rock_ridge_image() {
    std::vector<u8> img(23 * 2048, 0);
    const auto blk = [&](u32 b) { return &img[static_cast<usize>(b) * 2048]; };
    u8* pvd = blk(16);
    pvd[0] = 1;
    std::memcpy(&pvd[1], "CD001", 5);
    pvd[6] = 1;
    test::both32(&pvd[80], 23);
    test::both16(&pvd[128], 2048);
    test::record(&pvd[156], 18, 2048, 0x02, std::string(1, '\0'));
    u8* term = blk(17);
    term[0] = 255;
    std::memcpy(&term[1], "CD001", 5);
    term[6] = 1;

    // The root folder: "." with SP, "..", then the entries.
    u8* root = blk(18);
    usize at = rr_record(root, 18, 2048, 0x02, std::string(1, '\0'), susp("SP", {0xBE, 0xEF, 0}));
    at += test::record(root + at, 18, 2048, 0x02, std::string(1, '\1'));
    const std::vector<u8> tf_date{126, 12, 13, 10, 20, 30, 0};  // 2026-12-13 10:20:30 UTC.
    std::vector<u8> tf{0x02};
    tf.insert(tf.end(), tf_date.begin(), tf_date.end());
    std::vector<u8> px = join({both(0100644), both(1), both(0), both(0)});
    at += rr_record(root + at, 22, 5, 0, "LONGFI~1.TXT;1",
                    join({susp("NM", nm("a long file name.txt")), susp("PX", px), susp("TF", tf)}));
    std::vector<u8> sl{0, 0x08, 0, 0, 3, 'u', 's', 'r', 0, 3, 'l', 'i', 'b'};
    std::vector<u8> link_px = join({both(0120777), both(1), both(0), both(0)});
    at += rr_record(root + at, 0, 0, 0, "LINK.;1", join({susp("NM", nm("link")), susp("SL", sl), susp("PX", link_px)}));
    at += rr_record(root + at, 0, 0, 0, "DEEP.;1", join({susp("NM", nm("deep folder")), susp("CL", both(20))}));
    at += rr_record(root + at, 19, 2048, 0x02, "RR_MOVED", susp("NM", nm("rr_moved")));
    at += rr_record(root + at, 22, 5, 0, "CEFILE.TXT;1", susp("CE", join({both(21), both(100), both(26)})));
    // The continuation area: an NM entry with the long name.
    const auto continued = susp("NM", nm("continued name.txt"));
    std::memcpy(blk(21) + 100, continued.data(), continued.size());
    test::both32(&root[10], 2048);

    // rr_moved: the parking place of the moved folder, with RE.
    u8* moved = blk(19);
    usize m = test::record(moved, 19, 2048, 0x02, std::string(1, '\0'));
    m += test::record(moved + m, 18, 2048, 0x02, std::string(1, '\1'));
    rr_record(moved + m, 20, 2048, 0x02, "DEEP", join({susp("NM", nm("deep folder")), susp("RE", {})}));

    // The moved folder.
    u8* deep = blk(20);
    usize d = test::record(deep, 20, 2048, 0x02, std::string(1, '\0'));
    d += test::record(deep + d, 19, 2048, 0x02, std::string(1, '\1'));
    rr_record(deep + d, 22, 5, 0, "INNER.TXT;1", susp("NM", nm("inner.txt")));

    std::memcpy(blk(22), "hello", 5);
    return img;
}

/// Reads the Rock Ridge names, the mode, the date, a symbolic link, a moved folder and a continuation area.
TEST(Iso9660, ReadsRockRidge) {
    MemorySource source(rock_ridge_image(), 2048);
    auto volume = open_iso9660(source);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_TRUE(volume.value().info().rock_ridge);
    EXPECT_FALSE(volume.value().info().joliet);
    auto root = volume.value().list(volume.value().root());
    ASSERT_TRUE(root.ok()) << root.error().message;
    EXPECT_FALSE(volume.value().damaged());
    const auto& items = root.value();
    ASSERT_EQ(items.size(), 5U);
    EXPECT_EQ(items[0].name, "a long file name.txt");
    EXPECT_EQ(items[0].mode, 0100644U);
    EXPECT_EQ(items[0].modified.year, 2026);
    EXPECT_EQ(items[0].modified.month, 12);
    EXPECT_EQ(items[0].modified.second, 30);
    EXPECT_EQ(items[1].name, "link");
    EXPECT_EQ(items[1].link, "/usr/lib");
    EXPECT_EQ(items[1].mode, 0120777U);
    EXPECT_EQ(items[2].name, "deep folder");
    EXPECT_TRUE(items[2].folder);
    EXPECT_EQ(items[3].name, "rr_moved");
    EXPECT_EQ(items[4].name, "continued name.txt");

    // The moved folder is at its real place and not in rr_moved.
    EXPECT_TRUE(volume.value().list(items[3]).value().empty());
    auto inner = volume.value().find("/deep folder/inner.txt");
    ASSERT_TRUE(inner.ok()) << inner.error().message;
    std::vector<u8> text(5);
    EXPECT_EQ(volume.value().read(inner.value(), 0, text).value(), 5U);
    EXPECT_EQ(std::string(text.begin(), text.end()), "hello");
    std::vector<std::string> paths;
    ASSERT_TRUE(volume.value()
                    .walk([&](const std::string& path, const Entry&) {
                        paths.push_back(path);
                        return true;
                    })
                    .ok());
    EXPECT_EQ(std::count(paths.begin(), paths.end(), "/deep folder/inner.txt"), 1);

    // The volume lists the ISO 9660 names and the Rock Ridge names of the same folders.
    ASSERT_EQ(volume.value().info().trees.size(), 2U);
    EXPECT_EQ(volume.value().info().trees[0].kind, IsoTreeKind::iso9660);
    EXPECT_EQ(volume.value().info().trees[1].kind, IsoTreeKind::rock_ridge);
    EXPECT_EQ(volume.value().info().tree, 1U);

    // Without Rock Ridge, the ISO 9660 names come back.
    IsoOptions plain;
    plain.prefer_rock_ridge = false;
    auto iso = open_iso9660(source, plain);
    ASSERT_TRUE(iso.ok());
    EXPECT_FALSE(iso.value().info().rock_ridge);
    EXPECT_EQ(iso.value().list(iso.value().root()).value()[0].name, "LONGFI~1.TXT");
}

/// A continuation area outside the volume marks the folder as damaged and keeps the ISO 9660 name.
TEST(Iso9660, RefusesABadContinuationArea) {
    auto image = rock_ridge_image();
    // Point the CE entry of the last root record at block 999.
    u8* root = &image[18 * 2048];
    for (usize i = 0; i + 4 < 2048; ++i) {
        if (root[i] == 'C' && root[i + 1] == 'E' && root[i + 2] == 28) {
            test::both32(&root[i + 4], 999);
        }
    }
    MemorySource source(std::move(image), 2048);
    auto volume = open_iso9660(source);
    ASSERT_TRUE(volume.ok());
    auto items = volume.value().list(volume.value().root());
    ASSERT_TRUE(items.ok());
    EXPECT_TRUE(volume.value().damaged());
    EXPECT_EQ(items.value().back().name, "CEFILE.TXT");
}

}  // namespace
}  // namespace dc::fs
