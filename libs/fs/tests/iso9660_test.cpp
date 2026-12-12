// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/iso9660.hpp>

#include <gtest/gtest.h>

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
std::vector<std::uint8_t> counting(std::size_t n, std::uint8_t start = 0) {
    std::vector<std::uint8_t> v(n);
    std::iota(v.begin(), v.end(), start);
    return v;
}

/// Gives the image that most tests use: a README in the root, a DOCS folder with a Unicode Joliet
/// name, a hidden file, and a file in three extents.
std::vector<std::uint8_t> sample_image() {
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
    std::vector<std::uint8_t> out(static_cast<std::size_t>(big.value().size) + 50);
    auto n = volume.read(big.value(), 0, out);
    ASSERT_TRUE(n.ok());
    EXPECT_EQ(n.value(), big.value().size);
    const auto expected = counting(3 * 2048 + 100);
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), out.begin()));
    // A read that starts in the second extent and ends in the fourth.
    std::vector<std::uint8_t> mid(4000);
    ASSERT_EQ(volume.read(big.value(), 3000, mid).value(), big.value().size - 3000);
    EXPECT_TRUE(std::equal(expected.begin() + 3000, expected.end(), mid.begin()));
}

/// Checks a read from an offset inside a file and a read past the end.
TEST(Iso9660, ReadsFromAnOffset) {
    MemorySource source(sample_image(), 2048);
    auto volume = open_iso9660(source).value();
    auto notes = volume.find("/Documents ÄÖÜ/Notes – 2026.txt").value();
    std::vector<std::uint8_t> out(10);
    ASSERT_EQ(volume.read(notes, 4995, out).value(), 5U);
    for (std::size_t i = 0; i < 5; ++i) {
        EXPECT_EQ(out[i], static_cast<std::uint8_t>(7 + 4995 + i));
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
    const auto root_block = static_cast<std::uint32_t>(volume.root().extents.front().block);
    // Point the DOCS record of the Joliet root at the Joliet root itself.
    const std::size_t at = static_cast<std::size_t>(root_block) * 2048;
    for (std::size_t pos = at; pos < at + 2048 && image[pos] != 0; pos += image[pos]) {
        if (image[pos + 2] == static_cast<std::uint8_t>(docs.extents.front().block)) {
            test::both32(&image[pos + 2], root_block);
        }
    }
    MemorySource source(image, 2048);
    auto looped = open_iso9660(source).value();
    int visits = 0;
    ASSERT_TRUE(looped.walk([&](const std::string&, const Entry&) { return ++visits < 1000; }).ok());
    EXPECT_LT(visits, 10);
}

/// Checks that a source without a volume descriptor and a source with other blocks give errors.
TEST(Iso9660, RefusesOtherData) {
    MemorySource empty(std::vector<std::uint8_t>(40 * 2048, 0), 2048);
    EXPECT_FALSE(has_iso9660(empty));
    auto none = open_iso9660(empty);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::parse);
    MemorySource disk(sample_image(), 512);
    EXPECT_EQ(open_iso9660(disk).error().code, ErrorCode::unsupported);
}

/// Checks the two date formats, a date that is not set, and the offset from UTC.
TEST(Iso9660, ParsesTheDates) {
    const std::array<std::uint8_t, 7> record{99, 12, 31, 23, 59, 58, static_cast<std::uint8_t>(-20)};
    EXPECT_EQ(parse_record_date(record), (DateTime{1999, 12, 31, 23, 59, 58, -300}));
    const std::array<std::uint8_t, 7> zero{};
    EXPECT_FALSE(parse_record_date(zero).valid());
    std::array<std::uint8_t, 17> text{};
    std::memcpy(text.data(), "0000000000000000", 16);
    EXPECT_FALSE(parse_volume_date(text).valid());
}

/// Checks UCS-2 names with characters outside Latin-1 and a surrogate pair.
TEST(Iso9660, ConvertsJolietNames) {
    const std::vector<std::uint8_t> name{0x00, 'A', 0x20, 0x13, 0xD8, 0x3D, 0xDE, 0x00, 0xD8, 0x00};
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
    std::vector<std::uint8_t> block(2048);
    EXPECT_FALSE(source.value()->read(source.value()->block_count(), 1, block).ok());

    RangeSource range(*source.value(), 16, 3);
    EXPECT_EQ(range.block_count(), 3U);
    ASSERT_TRUE(range.read(0, 1, block).ok());
    EXPECT_EQ(block[0], 1);
    EXPECT_FALSE(range.read(3, 1, block).ok());
    std::vector<std::uint8_t> bytes(6);
    ASSERT_TRUE(range.read_bytes(2048 + 1, bytes).ok());
    EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 5), "CD001");
    source.value().reset();
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

}  // namespace
}  // namespace dc::fs
