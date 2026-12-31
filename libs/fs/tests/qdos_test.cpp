// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/qdos.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string_view>

namespace dc::fs {
namespace {

/// The bytes of a voice file.
constexpr usize kVoice = 21888;

/// Gives a pattern of n bytes that starts at seed.
std::vector<u8> pattern(usize n, u8 seed) {
    std::vector<u8> v(n);
    for (usize i = 0; i < n; ++i) {
        v[i] = static_cast<u8>(seed + i * 13 + i / 128);
    }
    return v;
}

/// Reads a whole file of a volume.
std::vector<u8> read_all(QdosVolume& volume, const Entry& e) {
    std::vector<u8> out(static_cast<usize>(e.size));
    auto r = volume.read(e, 0, out);
    EXPECT_TRUE(r.ok());
    out.resize(r.ok() ? r.value() : 0);
    return out;
}

/// Gives the 10 characters of a name and a suffix.
std::array<u8, 10> name_key(std::string_view name, std::string_view suffix) {
    std::array<u8, 10> key{};
    key.fill(' ');
    std::copy(name.begin(), name.end(), key.begin());
    std::copy(suffix.begin(), suffix.end(), key.begin() + 8);
    return key;
}

/// A made disk gives its ID, its files by name and their bytes.
TEST(Qdos, ReadsAMadeDisk) {
    const auto a = pattern(kVoice, 1);
    const auto b = pattern(300, 9);
    QdosDiskOptions options;
    options.label = "DRUMS";
    options.user = "TEST USER";
    auto image = make_qdos_image(std::vector<QdosNewFile>{{"snare1", "vc", 0, a}, {"KICK", "CO", 0, b}}, options);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value().size(), kQdosDoubleSidedBytes);
    MemorySource src(image.value(), 128);
    ASSERT_TRUE(has_qdos(src));
    auto volume = open_qdos(src);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    auto& v = volume.value();
    EXPECT_EQ(v.info().label, "DRUMS");
    EXPECT_EQ(v.info().user, "TEST USER");
    EXPECT_EQ(v.info().date, "010180");
    EXPECT_EQ(v.info().sectors, 4004U);
    // 1001 clusters: 6 for the system, 43 for the voice and its RIB, and 1 for the other file.
    EXPECT_EQ(v.info().free_clusters, 1001U - 6 - 43 - 1);
    auto files = v.list(v.root());
    ASSERT_TRUE(files.ok());
    ASSERT_EQ(files.value().size(), 2U);
    EXPECT_EQ(files.value()[0].name, "KICK.CO");
    EXPECT_EQ(files.value()[1].name, "SNARE1.VC");
    EXPECT_EQ(files.value()[0].size, 384U);
    auto kick = read_all(v, files.value()[0]);
    kick.resize(300);
    EXPECT_EQ(kick, b);
    EXPECT_EQ(read_all(v, files.value()[1]), a);
    EXPECT_EQ(v.file_info(files.value()[1]).value().attributes, kQdosContiguous);
    EXPECT_TRUE(v.find("/snare1.vc").ok());
}

/// A voice has the segments that the CMI makes: 32 clusters and 11 clusters, then the last sector 170.
TEST(Qdos, WritesTheSegmentsOfAVoice) {
    auto image = make_qdos_image(std::vector<QdosNewFile>{{"A", "VC", 0, pattern(kVoice, 3)}});
    ASSERT_TRUE(image.ok());
    const u8* rib = &image.value()[6 * 512];
    const std::array<u8, 6> expected{0x7C, 0x06, 0x28, 0x26, 0x80, 0xAA};
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), rib));
    // The table of the clusters: 6 + 43 = 49 bits.
    const u8* table = &image.value()[128];
    EXPECT_EQ(table[5], 0xFF);
    EXPECT_EQ(table[6], 0x80);
    EXPECT_EQ(table[0x7D], 0x7F);
    EXPECT_EQ(table[0x7F], 0xFF);
}

/// The hash gives the values of a separate model of the routine, which agrees with all 3871 files of the real disks.
TEST(Qdos, HashesNames) {
    EXPECT_EQ(qdos_directory_sector(name_key("STRINGS", "VC")), 9U);
    EXPECT_EQ(qdos_directory_sector(name_key("KICK", "VC")), 15U);
    EXPECT_EQ(qdos_directory_sector(name_key("PIANO", "CO")), 0U);
    EXPECT_EQ(qdos_directory_sector(name_key("ZZZZZZZZ", "ZZ")), 19U);
    EXPECT_EQ(qdos_directory_sector(name_key("ORCH5", "VC")), 8U);
    EXPECT_EQ(qdos_directory_sector(name_key("HUMANS1", "IN")), 12U);
}

/// Files with the same hash sector go to the next entries, and the reader finds all of them. The directory takes 160
/// files.
TEST(Qdos, FillsTheDirectory) {
    std::vector<QdosNewFile> files;
    for (int i = 0; i < 160; ++i) {
        files.push_back({"F" + std::to_string(i), "VC", 0, pattern(200, static_cast<u8>(i))});
    }
    auto image = make_qdos_image(files);
    ASSERT_TRUE(image.ok()) << image.error().message;
    MemorySource src(image.value(), 128);
    auto volume = open_qdos(src);
    ASSERT_TRUE(volume.ok());
    EXPECT_EQ(volume.value().list(volume.value().root()).value().size(), 160U);
    files.push_back({"MORE", "VC", 0, pattern(200, 1)});
    EXPECT_FALSE(make_qdos_image(files).ok());
}

/// A one-sided disk holds 11 voices. One more does not fit. An empty disk opens too.
TEST(Qdos, MakesAOneSidedDisk) {
    QdosDiskOptions options;
    options.double_sided = false;
    std::vector<QdosNewFile> files;
    auto empty = make_qdos_image(files, options);
    ASSERT_TRUE(empty.ok());
    MemorySource empty_src(empty.value(), 512);  // 256256 bytes are 500.5 blocks of 512 bytes.
    EXPECT_TRUE(has_qdos(empty_src));
    for (int i = 0; i < 11; ++i) {
        files.push_back({"V" + std::to_string(i), "VC", 0, pattern(kVoice, static_cast<u8>(i))});
    }
    auto image = make_qdos_image(files, options);
    ASSERT_TRUE(image.ok()) << image.error().message;
    EXPECT_EQ(image.value().size(), kQdosSingleSidedBytes);
    MemorySource src(image.value(), 128);
    auto volume = open_qdos(src);
    ASSERT_TRUE(volume.ok());
    EXPECT_EQ(volume.value().info().sectors, 2002U);
    EXPECT_EQ(volume.value().info().free_clusters, 500U - 6 - 11 * 43);
    files.push_back({"V11", "VC", 0, pattern(kVoice, 1)});
    EXPECT_FALSE(make_qdos_image(files, options).ok());
}

/// Some real disks do not have the clusters of the system in the table. Their files show that they are QDOS disks.
TEST(Qdos, ReadsADiskWithoutTheSystemClustersInTheTable) {
    auto image = make_qdos_image(std::vector<QdosNewFile>{{"A", "VC", 0, pattern(kVoice, 3)}});
    ASSERT_TRUE(image.ok());
    auto bytes = image.value();
    bytes[128] = 0x03;
    MemorySource src(bytes, 128);
    EXPECT_TRUE(has_qdos(src));
    auto empty = make_qdos_image({});
    ASSERT_TRUE(empty.ok());
    auto empty_bytes = empty.value();
    empty_bytes[128] = 0x03;
    MemorySource empty_src(empty_bytes, 128);
    EXPECT_FALSE(has_qdos(empty_src));
}

/// A file in two parts that do not follow each other, next to a deleted file. The segments are written by hand: the
/// first cluster stays, and the next clusters move to cluster 100.
TEST(Qdos, ReadsAFileInParts) {
    constexpr usize kCluster = 512;
    const auto data = pattern(kCluster * 3, 5);
    auto image = make_qdos_image(std::vector<QdosNewFile>{{"PARTS", "VC", 0, data}, {"OLD", "VC", 0, pattern(10, 1)}});
    ASSERT_TRUE(image.ok());
    auto bytes = image.value();
    std::copy_n(bytes.begin() + 7 * kCluster, 3 * kCluster, bytes.begin() + 100 * kCluster);
    std::fill_n(bytes.begin() + 7 * kCluster, 3 * kCluster, u8{0xAA});
    // Cluster 6 alone, then 3 clusters from 100, then the last sector: 12 sectors of data after the RIB.
    const std::array<u8, 6> segments{0x00, 0x06, 0x08, 0x64, 0x80, 0x0B};
    std::copy(segments.begin(), segments.end(), bytes.begin() + 6 * kCluster);
    // Delete the other file: FFh in the first byte of its entry.
    const std::string old = "OLD     VC";
    const auto entry = std::search(bytes.begin(), bytes.end(), old.begin(), old.end());
    ASSERT_NE(entry, bytes.end());
    *entry = 0xFF;
    MemorySource src(bytes, 128);
    auto volume = open_qdos(src);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    const auto files = volume.value().list(volume.value().root()).value();
    ASSERT_EQ(files.size(), 1U);
    EXPECT_EQ(files[0].name, "PARTS.VC");
    EXPECT_EQ(read_all(volume.value(), files[0]), data);
}

/// Bad names, the same name two times and a file without data are refused.
TEST(Qdos, RefusesBadFiles) {
    const auto data = pattern(100, 1);
    using Files = std::vector<QdosNewFile>;
    EXPECT_FALSE(make_qdos_image(Files{{"", "VC", 0, data}}).ok());
    EXPECT_FALSE(make_qdos_image(Files{{"TOOLONGNAME", "VC", 0, data}}).ok());
    EXPECT_FALSE(make_qdos_image(Files{{"1ST", "VC", 0, data}}).ok());
    EXPECT_FALSE(make_qdos_image(Files{{"A B", "VC", 0, data}}).ok());
    EXPECT_FALSE(make_qdos_image(Files{{"A", "VCX", 0, data}}).ok());
    EXPECT_FALSE(make_qdos_image(Files{{"A", "VC", 0, {}}}).ok());
    EXPECT_FALSE(make_qdos_image(Files{{"A", "VC", 0, data}, {"a", "vc", 0, data}}).ok());
    QdosDiskOptions options;
    options.label = "TOO LONG LABEL";
    EXPECT_FALSE(make_qdos_image({}, options).ok());
}

/// A CP/M disk of the same size, an image of zeros and another size are not QDOS disks. A damaged RIB hides only its
/// own file.
TEST(Qdos, RefusesOtherDisks) {
    MemorySource zeros(std::vector<u8>(kQdosDoubleSidedBytes, 0), 128);
    EXPECT_FALSE(has_qdos(zeros));
    MemorySource blank(std::vector<u8>(kQdosSingleSidedBytes, 0xE5), 128);
    EXPECT_FALSE(has_qdos(blank));
    MemorySource ones(std::vector<u8>(kQdosSingleSidedBytes, 0xFF), 128);
    EXPECT_FALSE(has_qdos(ones));
    MemorySource small(std::vector<u8>(kQdosSingleSidedBytes / 2, 0), 128);
    EXPECT_FALSE(has_qdos(small));
    EXPECT_FALSE(open_qdos(small).ok());
    for (const auto& format : cpm_formats()) {
        if (format.bytes() == kQdosSingleSidedBytes) {
            auto cpm = make_cpm_image(format, std::vector<CpmNewFile>{{0, "A.COM", false, false, pattern(900, 2)}});
            ASSERT_TRUE(cpm.ok());
            MemorySource src(cpm.value(), 128);
            EXPECT_FALSE(has_qdos(src));
        }
    }
    auto image = make_qdos_image(
        std::vector<QdosNewFile>{{"BAD", "VC", 0, pattern(500, 1)}, {"GOOD", "VC", 0, pattern(500, 2)}});
    ASSERT_TRUE(image.ok());
    auto bytes = image.value();
    bytes[6 * 512] = 0x7F;
    bytes[6 * 512 + 1] = 0xFF;
    MemorySource src(bytes, 128);
    auto volume = open_qdos(src);
    ASSERT_TRUE(volume.ok());
    auto files = volume.value().list(volume.value().root()).value();
    ASSERT_EQ(files.size(), 1U);
    EXPECT_EQ(files[0].name, "GOOD.VC");
}

}  // namespace
}  // namespace dc::fs
