// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "akai_disk_writer.hpp"

#include <deckcast/fs/akai.hpp>

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace dc::fs {
namespace {

/// Gives a pattern of n bytes that starts at seed.
std::vector<u8> pattern(usize n, u8 seed) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(seed + i * 13);
    }
    return v;
}

/// Reads a whole file of a volume.
std::vector<u8> read_all(AkaiVolume& volume, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto r = volume.read(e, 0, out);
    EXPECT_TRUE(r.ok());
    out.resize(r.ok() ? r.value() : 0);
    return out;
}

/// An S900 disk lists its files with ASCII names and their types, and reads each chain through the FAT.
TEST(Akai, ReadsAnS900Disk) {
    const auto a = pattern(3000, 1);
    const auto b = pattern(500, 9);
    MemorySource src(test::make_akai_disk(false, {{"KICK 1", 'S', a}, {"DRUMS", 'P', b}}), 1024);
    ASSERT_TRUE(has_akai(src));
    auto volume = open_akai(src);
    ASSERT_TRUE(volume.ok());
    auto& v = volume.value();
    EXPECT_EQ(v.info().family, AkaiFamily::s900);
    EXPECT_EQ(v.info().blocks, 800U);
    auto files = v.list(v.root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 2U);
    EXPECT_EQ(files.value()[0].name, "KICK 1");
    EXPECT_EQ(files.value()[1].name, "DRUMS");
    EXPECT_EQ(v.file_type(files.value()[0]).value(), 'S');
    EXPECT_EQ(read_all(v, files.value()[0]), a);
    EXPECT_EQ(read_all(v, files.value()[1]), b);
    auto found = v.find("/kick 1");
    ASSERT_TRUE(found.ok());
    EXPECT_EQ(found.value().size, 3000U);
}

/// An S1000 disk decodes the names from the Akai code and reads from an offset in the middle of a chain.
TEST(Akai, ReadsAnS1000Disk) {
    const auto a = pattern(5000, 3);
    MemorySource src(test::make_akai_disk(true, {{"PIANO C3", 's', a}}, true), 1024);
    ASSERT_TRUE(has_akai(src));
    auto volume = open_akai(src);
    ASSERT_TRUE(volume.ok());
    auto& v = volume.value();
    EXPECT_EQ(v.info().family, AkaiFamily::s1000);
    EXPECT_EQ(v.info().blocks, 1600U);
    auto files = v.list(v.root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 1U);
    EXPECT_EQ(files.value()[0].name, "PIANO C3");
    EXPECT_EQ(v.file_type(files.value()[0]).value(), 's');
    std::array<u8, 100> part{};
    auto r = v.read(files.value()[0], 2000, part);
    ASSERT_TRUE(r.ok());
    ASSERT_EQ(r.value(), part.size());
    EXPECT_TRUE(std::equal(part.begin(), part.end(), a.begin() + 2000));
}

/// An S3000 disk has 17 system blocks and its directory at 1400h; its types have bit 7 set.
TEST(Akai, ReadsAnS3000Disk) {
    const auto a = pattern(4000, 5);
    const auto b = pattern(700, 2);
    MemorySource src(
        test::make_akai_disk(test::AkaiTestLayout::s3000,
                             {{"BASS G1", static_cast<char>(0xF3), a}, {"BASS", static_cast<char>(0xF0), b}}, true),
        1024);
    ASSERT_TRUE(has_akai(src));
    auto volume = open_akai(src);
    ASSERT_TRUE(volume.ok());
    auto& v = volume.value();
    EXPECT_EQ(v.info().family, AkaiFamily::s3000);
    auto files = v.list(v.root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 2U);
    EXPECT_EQ(files.value()[0].name, "BASS G1");
    EXPECT_EQ(v.file_type(files.value()[0]).value(), 0xF3);
    EXPECT_EQ(v.file_type(files.value()[1]).value(), 0xF0);
    EXPECT_EQ(read_all(v, files.value()[0]), a);
    EXPECT_EQ(read_all(v, files.value()[1]), b);
}

/// The Akai code maps digits, the space, letters and the signs; other codes give "_".
TEST(Akai, DecodesTheAkaiCode) {
    const std::array<u8, 6> code{11, 1, 37, 40, 99, 10};
    EXPECT_EQ(akai_name(code), "A1#._");
    const std::array<u8, 2> spaces{10, 10};
    EXPECT_EQ(akai_name(spaces), "_");
}

/// A source of the wrong size, a disk without files, and a bad FAT are not Akai disks. A chain that leaves the disk
/// hides only its own entry.
TEST(Akai, RefusesOtherDisks) {
    MemorySource small(std::vector<u8>(720 * 1024, 0), 1024);
    EXPECT_FALSE(has_akai(small));
    MemorySource empty(test::make_akai_disk(false, {}), 1024);
    EXPECT_FALSE(has_akai(empty));
    auto img = test::make_akai_disk(false, {{"A", 'S', pattern(100, 1)}});
    test::akai_put16(img, 0x600, 0x1234);
    MemorySource bad_fat(img, 1024);
    EXPECT_FALSE(has_akai(bad_fat));
    auto two = test::make_akai_disk(false, {{"GOOD", 'S', pattern(100, 1)}, {"BAD", 'S', pattern(2000, 2)}});
    test::akai_put16(two, 24 + 20, 900);
    MemorySource damaged(two, 1024);
    auto volume = open_akai(damaged);
    ASSERT_TRUE(volume.ok());
    auto files = volume.value().list(volume.value().root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 1U);
    EXPECT_EQ(files.value()[0].name, "GOOD");
}

}  // namespace
}  // namespace dc::fs
