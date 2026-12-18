// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/file_drive.hpp>
#include <deckcast/fs/hfsplus.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_format.hpp>
#include <deckcast/fs/volume_resize.hpp>

#include <gtest/gtest.h>

#include "erase_plan_apply.hpp"
#include "exfat_image.hpp"
#include "hfsplus_image.hpp"
#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

using detail::le16;
using detail::le32;
using detail::le64;
using detail::put_le32;
using detail::put_le64;

/// Gives size bytes that do not repeat (a linear congruential generator from a seed).
std::vector<u8> pattern(usize size, u32 seed) {
    std::vector<u8> out(size);
    u32 x = seed * 2654435761U + 1;
    for (auto& b : out) {
        x = x * 1664525U + 1013904223U;
        b = static_cast<u8>(x >> 24U);
    }
    return out;
}

/// Makes the nodes of a writer from paths and data. A path that ends with "/" is a folder.
std::vector<FatNode> make_nodes(const std::vector<std::pair<std::string, std::vector<u8>>>& files) {
    std::vector<FatNode> nodes;
    for (const auto& [path, data] : files) {
        FatNode n;
        if (path.ends_with('/')) {
            n.path = path.substr(0, path.size() - 1);
            n.folder = true;
            nodes.push_back(std::move(n));
            continue;
        }
        n.path = path;
        n.size = data.size();
        const auto* d = &data;
        n.read = [d](u64 offset, std::span<u8> out) {
            std::copy_n(d->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return Result<void>{};
        };
        nodes.push_back(std::move(n));
    }
    return nodes;
}

/// Gives the data of each file of a volume by its path.
std::map<std::string, std::vector<u8>> all_files(Volume& v) {
    std::map<std::string, std::vector<u8>> out;
    EXPECT_TRUE(v.walk([&](const std::string& p, const Entry& e) {
                     if (!e.folder) {
                         std::vector<u8> data(static_cast<usize>(e.size));
                         auto n = v.read(e, 0, data);
                         EXPECT_TRUE(n.ok()) << p << ": " << (n.ok() ? "" : n.error().message);
                         out[p] = std::move(data);
                     }
                     return true;
                 }).ok());
    return out;
}

/// Gives the data of each file of the FAT, exFAT or NTFS volume at the start of a drive.
std::map<std::string, std::vector<u8>> files_of(const std::vector<u8>& bytes, u64 size) {
    std::vector<u8> copy(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(size));
    MemorySource source(copy, 512);
    if (auto fat = open_fat(source); fat.ok()) {
        return all_files(fat.value());
    }
    if (auto exfat = open_exfat(source); exfat.ok()) {
        return all_files(exfat.value());
    }
    auto ntfs = open_ntfs(source);
    EXPECT_TRUE(ntfs.ok()) << (ntfs.ok() ? "" : ntfs.error().message);
    return ntfs.ok() ? all_files(ntfs.value()) : std::map<std::string, std::vector<u8>>{};
}

/// Gives the value of an environment variable, or nothing when it is not set.
std::optional<std::string> env(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read by one test thread.
    return value == nullptr ? std::nullopt : std::optional<std::string>(value);
#endif
}

/// Writes the bytes of a volume to a file in the folder of DC_KEEP_RESIZE, when it is set, for a check with fsck.
void keep(const std::vector<u8>& bytes, u64 size, const std::string& name) {
    const auto folder = env("DC_KEEP_RESIZE");
    if (!folder) {
        return;
    }
    std::ofstream out(*folder + "/" + name, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(size));
}

/// A FAT32 volume with a large file at the start: the file is erased, then a shrink moves the other files from the
/// end to the free start. A grow past the size of the FAT makes the FAT larger and moves the data area.
TEST(VolumeResize, ShrinksAndGrowsFat32) {
    constexpr u64 kMiB = u64{1} << 20U;
    MemoryDrive drive(128 * kMiB);
    const std::vector<std::pair<std::string, std::vector<u8>>> files{
        {"filler.bin", pattern(40 * kMiB, 1)},
        {"keep.bin", pattern(300000, 2)},
        {"Folder/", {}},
        {"Folder/inner.txt", pattern(5000, 3)},
        {"Folder/Sub/A long name.dat", pattern(700000, 4)},
    };
    Fat32Options options;
    options.cluster_bytes = 512;
    auto written = write_fat32(drive, 0, 64 * kMiB, make_nodes(files), options);
    ASSERT_TRUE(written.ok()) << written.error().message;
    {
        MemorySource source(drive.bytes(), 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        auto plan = v.value().erase_plan("/filler.bin");
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        test::apply_plan(drive.bytes(), plan.value(), 0);
    }
    auto before = files_of(drive.bytes(), 64 * kMiB);
    ASSERT_EQ(before.size(), 3U);
    ASSERT_GT(written.value().files[1].offset, 40 * kMiB);

    auto limits = volume_resize_limits(drive, 0, 64 * kMiB);
    ASSERT_TRUE(limits.ok()) << limits.error().message;
    EXPECT_EQ(limits.value().file_system, "FAT32");
    EXPECT_EQ(limits.value().bytes, 64 * kMiB);
    EXPECT_LT(limits.value().min_bytes, 40 * kMiB);
    EXPECT_GT(limits.value().max_bytes, 128 * kMiB);

    std::vector<f64> steps;
    auto shrunk = resize_volume(drive, 0, 64 * kMiB, 40 * kMiB, [&](f64 p) { steps.push_back(p); });
    ASSERT_TRUE(shrunk.ok()) << shrunk.error().message;
    EXPECT_GT(shrunk.value().moved_bytes, 1000000U);
    EXPECT_EQ(shrunk.value().new_bytes, 40 * kMiB);
    ASSERT_FALSE(steps.empty());
    EXPECT_EQ(steps.back(), 1.0);
    keep(drive.bytes(), 40 * kMiB, "fat32-shrunk.img");
    EXPECT_EQ(files_of(drive.bytes(), 40 * kMiB), before);
    {
        MemorySource source(drive.bytes(), 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        EXPECT_LE(v.value().info().sectors, 40 * kMiB / 512);
    }

    auto grown = resize_volume(drive, 0, 40 * kMiB, 120 * kMiB);
    ASSERT_TRUE(grown.ok()) << grown.error().message;
    keep(drive.bytes(), 120 * kMiB, "fat32-grown.img");
    EXPECT_EQ(files_of(drive.bytes(), 120 * kMiB), before);
    {
        MemorySource source(drive.bytes(), 512);
        auto v = open_fat(source);
        ASSERT_TRUE(v.ok());
        auto free = v.value().free_space();
        ASSERT_TRUE(free.ok());
        u64 n = 0;
        for (const auto& e : free.value()) {
            n += e.length;
        }
        EXPECT_GT(n, 110 * kMiB);
        EXPECT_EQ(n, grown.value().free_bytes);
    }
}

/// A FAT12 floppy: a shrink moves files from the end, and a grow to more clusters than the FAT holds moves the root
/// folder and the data area after a larger FAT.
TEST(VolumeResize, ShrinksAndGrowsFat12) {
    const FloppyFormat* format = find_floppy_format(1474560);
    ASSERT_NE(format, nullptr);
    auto made = make_floppy_image(*format);
    ASSERT_TRUE(made.ok());
    auto image = FatImage::open(std::move(made.value()));
    ASSERT_TRUE(image.ok());
    FatImage& fat = image.value();
    ASSERT_TRUE(fat.add_file("FILLER.BIN", pattern(1100000, 5)).ok());
    ASSERT_TRUE(fat.make_folder("DOCS").ok());
    ASSERT_TRUE(fat.add_file("DOCS/LETTER.TXT", pattern(40000, 6)).ok());
    ASSERT_TRUE(fat.add_file("Song with a long name.wav", pattern(150000, 7)).ok());
    ASSERT_TRUE(fat.remove("FILLER.BIN").ok());
    MemoryDrive drive(4U << 20U);
    std::copy(fat.bytes().begin(), fat.bytes().end(), drive.bytes().begin());
    const auto before = files_of(drive.bytes(), 1474560);
    ASSERT_EQ(before.size(), 2U);

    auto shrunk = resize_volume(drive, 0, 1474560, 600 * 1024);
    ASSERT_TRUE(shrunk.ok()) << shrunk.error().message;
    EXPECT_EQ(shrunk.value().file_system, "FAT12");
    EXPECT_GT(shrunk.value().moved_bytes, 0U);
    keep(drive.bytes(), 600 * 1024, "fat12-shrunk.img");
    EXPECT_EQ(files_of(drive.bytes(), 600 * 1024), before);

    auto grown = resize_volume(drive, 0, 600 * 1024, 2 * 1024 * 1024);
    ASSERT_TRUE(grown.ok()) << grown.error().message;
    keep(drive.bytes(), 2 * 1024 * 1024, "fat12-grown.img");
    EXPECT_EQ(files_of(drive.bytes(), 2 * 1024 * 1024), before);
    EXPECT_GT(le16(drive.bytes().data() + 22), 9U);  // A larger FAT.

    // More clusters than FAT12 allows would change the type.
    auto limits = volume_resize_limits(drive, 0, 2 * 1024 * 1024);
    ASSERT_TRUE(limits.ok());
    EXPECT_FALSE(resize_volume(drive, 0, 2 * 1024 * 1024, limits.value().max_bytes + 512 * 1024).ok());
}

/// Adds a file of an entry set and its data to an exFAT volume of format_volume() with clusters 4 KiB: the data
/// goes to the clusters from first (one after the other, or every second cluster with a FAT chain).
struct ExfatBuilder {
    std::vector<u8>& bytes;
    u64 heap{0};
    u64 fat{0};
    u32 root{0};
    usize bitmap{0};
    usize slot{0};

    /// Reads the places of the volume and finds the bitmap and the first free slot of the root folder.
    explicit ExfatBuilder(std::vector<u8>& b) : bytes(b) {
        heap = u64{le32(bytes.data() + 88)} * 512;
        fat = u64{le32(bytes.data() + 80)} * 512;
        root = le32(bytes.data() + 96);
        for (usize at = cluster_at(root); bytes[at] != 0; at += 32) {
            if (bytes[at] == 0x81) {
                bitmap = cluster_at(le32(bytes.data() + at + 20));
            }
            slot = at + 32;
        }
    }

    /// Gives the byte offset of a cluster.
    [[nodiscard]] usize cluster_at(u64 c) const { return static_cast<usize>(heap + (c - 2) * 4096); }

    /// Puts the data at the clusters and marks them, with a FAT chain when gap is not 1.
    std::vector<u32> place(const std::vector<u8>& data, u32 first, u32 gap) {
        std::vector<u32> list;
        const usize count = std::max<usize>(1, (data.size() + 4095) / 4096);
        for (usize i = 0; i < count; ++i) {
            const u32 c = first + static_cast<u32>(i) * gap;
            list.push_back(c);
            bytes[bitmap + (c - 2) / 8] |= static_cast<u8>(1U << ((c - 2) % 8));
            const usize n = std::min<usize>(4096, data.size() - std::min(data.size(), i * 4096));
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(i * 4096), n,
                        bytes.begin() + static_cast<std::ptrdiff_t>(cluster_at(c)));
        }
        if (gap != 1) {
            for (usize i = 0; i < list.size(); ++i) {
                put_le32(bytes.data() + fat + u64{list[i]} * 4, i + 1 < list.size() ? list[i + 1] : 0xFFFFFFFFU);
            }
        }
        return list;
    }

    /// Writes an entry set at a byte offset.
    void add(usize at, const std::u16string& name, u16 attributes, u32 first, u64 size, bool contiguous) {
        const auto set = test::ExfatImage::entry_set(name, attributes, first, size, size, contiguous);
        std::copy(set.begin(), set.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at));
    }

    /// Writes an entry set in the root folder.
    void add_root(const std::u16string& name, u16 attributes, u32 first, u64 size, bool contiguous) {
        add(slot, name, attributes, first, size, contiguous);
        slot += test::ExfatImage::entry_set(name, attributes, first, size, size, contiguous).size();
    }
};

/// An exFAT volume with a contiguous file, a file with a FAT chain and a folder near the end: the shrink moves them
/// and keeps their data, and the grow makes the FAT larger.
TEST(VolumeResize, ShrinksAndGrowsExfat) {
    constexpr u64 kMiB = u64{1} << 20U;
    MemoryDrive drive(96 * kMiB);
    FormatOptions options;
    options.kind = VolumeKind::exfat;
    options.cluster_bytes = 4096;
    ASSERT_TRUE(format_volume(drive, 0, 32 * kMiB, options).ok());
    ExfatBuilder b(drive.bytes());
    const auto contiguous = pattern(50000, 8);
    const auto chained = pattern(30000, 9);
    const auto inner = pattern(9000, 10);
    b.place(contiguous, 7000, 1);
    b.place(chained, 7100, 2);
    b.place(inner, 7300, 1);
    const auto folder = b.place(std::vector<u8>(4096, 0), 7400, 1);
    b.add(b.cluster_at(folder[0]), u"inner.bin", 0x20, 7300, inner.size(), true);
    b.add_root(u"big.bin", 0x20, 7000, contiguous.size(), true);
    b.add_root(u"chain.bin", 0x20, 7100, chained.size(), false);
    b.add_root(u"Folder", 0x10, folder[0], 4096, true);
    const auto before = files_of(drive.bytes(), 32 * kMiB);
    ASSERT_EQ(before.size(), 3U);
    EXPECT_EQ(before.at("/chain.bin"), chained);

    auto shrunk = resize_volume(drive, 0, 32 * kMiB, 16 * kMiB);
    ASSERT_TRUE(shrunk.ok()) << shrunk.error().message;
    EXPECT_EQ(shrunk.value().file_system, "exFAT");
    EXPECT_GE(shrunk.value().moved_bytes, 4096U * 25);
    keep(drive.bytes(), 16 * kMiB, "exfat-shrunk.img");
    EXPECT_EQ(files_of(drive.bytes(), 16 * kMiB), before);
    EXPECT_EQ(le64(drive.bytes().data() + 72), 16 * kMiB / 512);

    const u32 fat_before = le32(drive.bytes().data() + 84);
    auto grown = resize_volume(drive, 0, 16 * kMiB, 90 * kMiB);
    ASSERT_TRUE(grown.ok()) << grown.error().message;
    keep(drive.bytes(), 90 * kMiB, "exfat-grown.img");
    EXPECT_EQ(files_of(drive.bytes(), 90 * kMiB), before);
    EXPECT_GT(le32(drive.bytes().data() + 84), fat_before);
    // The backup boot region is a copy of the main one.
    EXPECT_TRUE(std::equal(drive.bytes().begin(), drive.bytes().begin() + 12 * 512, drive.bytes().begin() + 12 * 512));
}

/// Moves the data of a file of one run to another cluster: the run list of its record, its data and the bits of
/// $Bitmap change, as a file system that moved it would do.
void move_ntfs_file(std::vector<u8>& bytes, u64 record, u64 to) {
    constexpr u64 kCluster = 4096;
    const u64 mft = le64(bytes.data() + 0x30) * kCluster;
    const auto rec_at = [&](u64 n) { return static_cast<usize>(mft + n * 1024); };
    /// Gives the record after its fixups.
    const auto read_record = [&](u64 n) {
        std::vector<u8> r(bytes.begin() + static_cast<std::ptrdiff_t>(rec_at(n)),
                          bytes.begin() + static_cast<std::ptrdiff_t>(rec_at(n) + 1024));
        EXPECT_TRUE(detail::apply_ntfs_fixups(r, "FILE").ok());
        return r;
    };
    /// Gives the offset of the first non-resident $DATA attribute.
    const auto data_attribute = [](const std::vector<u8>& r) {
        usize at = le16(r.data() + 0x14);
        while (le32(r.data() + at) != 0x80) {
            at += le32(r.data() + at + 4);
        }
        return at;
    };
    auto r = read_record(record);
    const usize at = data_attribute(r);
    const usize runs_at = at + le16(r.data() + at + 0x20);
    auto runs = detail::decode_ntfs_runs(std::span<const u8>(r).subspan(runs_at, 16), 0, 1U << 30U, 4096);
    ASSERT_TRUE(runs.ok());
    ASSERT_EQ(runs.value().size(), 1U);
    const u64 from = runs.value()[0].lcn;
    const u64 count = runs.value()[0].length;
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(from * kCluster), count * kCluster,
                bytes.begin() + static_cast<std::ptrdiff_t>(to * kCluster));
    const std::vector<detail::NtfsRunSpec> spec{{to, count}};
    const auto list = detail::encode_ntfs_runs(spec);
    ASSERT_LE(list.size(), le32(r.data() + at + 4) - le16(r.data() + at + 0x20));
    std::copy(list.begin(), list.end(), r.begin() + static_cast<std::ptrdiff_t>(runs_at));
    detail::protect_ntfs_block(r, le16(r.data() + 4), 2);
    std::copy(r.begin(), r.end(), bytes.begin() + static_cast<std::ptrdiff_t>(rec_at(record)));
    // $Bitmap: clear the old bits, set the new bits.
    auto bitmap = read_record(6);
    const usize b = data_attribute(bitmap);
    auto bruns = detail::decode_ntfs_runs(std::span<const u8>(bitmap).subspan(b + le16(bitmap.data() + b + 0x20), 16),
                                          0, 1U << 30U, 4096);
    ASSERT_TRUE(bruns.ok());
    const usize bits = static_cast<usize>(bruns.value()[0].lcn * kCluster);
    for (u64 i = 0; i < count; ++i) {
        bytes[bits + static_cast<usize>((from + i) / 8)] &= static_cast<u8>(~(1U << ((from + i) % 8)));
        bytes[bits + static_cast<usize>((to + i) / 8)] |= static_cast<u8>(1U << ((to + i) % 8));
    }
}

/// An NTFS volume of write_ntfs(), with one file moved near the end: the shrink moves it back, changes its runs,
/// and the backup boot sector goes to the new last sector. A grow gives $Bitmap and $Bad the new size.
TEST(VolumeResize, ShrinksAndGrowsNtfs) {
    constexpr u64 kMiB = u64{1} << 20U;
    MemoryDrive drive(128 * kMiB);
    const std::vector<std::pair<std::string, std::vector<u8>>> files{
        {"keep.bin", pattern(300000, 11)},
        {"Folder/", {}},
        {"Folder/inner.txt", pattern(50000, 12)},
        {"small.txt", pattern(40, 13)},
    };
    NtfsOptions options;
    auto written = write_ntfs(drive, 0, 64 * kMiB, make_nodes(files), options);
    ASSERT_TRUE(written.ok()) << written.error().message;
    const auto& placed = written.value().files;
    const auto inner =
        std::find_if(placed.begin(), placed.end(), [](const NtfsPlacement& p) { return p.path == "Folder/inner.txt"; });
    ASSERT_NE(inner, placed.end());
    keep(drive.bytes(), 64 * kMiB, "ntfs-written.img");
    move_ntfs_file(drive.bytes(), inner->record, (60 * kMiB) / 4096);
    keep(drive.bytes(), 64 * kMiB, "ntfs-before.img");
    const auto before = files_of(drive.bytes(), 64 * kMiB);
    ASSERT_EQ(before.size(), 3U);
    ASSERT_EQ(before.at("/Folder/inner.txt"), files[2].second);

    auto shrunk = resize_volume(drive, 0, 64 * kMiB, 20 * kMiB);
    ASSERT_TRUE(shrunk.ok()) << shrunk.error().message;
    EXPECT_EQ(shrunk.value().file_system, "NTFS");
    EXPECT_GE(shrunk.value().moved_bytes, 13 * 4096U);
    keep(drive.bytes(), 20 * kMiB, "ntfs-shrunk.img");
    EXPECT_EQ(files_of(drive.bytes(), 20 * kMiB), before);
    // The backup boot sector is at the last sector.
    EXPECT_TRUE(std::equal(drive.bytes().begin(), drive.bytes().begin() + 512,
                           drive.bytes().begin() + static_cast<std::ptrdiff_t>(20 * kMiB - 512)));
    EXPECT_EQ(le64(drive.bytes().data() + 0x28), 20 * kMiB / 512 - 1);

    auto grown = resize_volume(drive, 0, 20 * kMiB, 100 * kMiB);
    ASSERT_TRUE(grown.ok()) << grown.error().message;
    keep(drive.bytes(), 100 * kMiB, "ntfs-grown.img");
    EXPECT_EQ(files_of(drive.bytes(), 100 * kMiB), before);
    std::vector<u8> copy(drive.bytes().begin(), drive.bytes().begin() + static_cast<std::ptrdiff_t>(100 * kMiB));
    MemorySource source(copy, 512);
    auto v = open_ntfs(source);
    ASSERT_TRUE(v.ok());
    auto free = v.value().free_space();
    ASSERT_TRUE(free.ok());
    u64 n = 0;
    for (const auto& e : free.value()) {
        n += e.length;
    }
    EXPECT_EQ(n, grown.value().free_bytes);
}

/// Sizes outside the limits, another file system and a cancel fail, and leave the volume as it was.
TEST(VolumeResize, RefusesWhatItCannotDo) {
    constexpr u64 kMiB = u64{1} << 20U;
    MemoryDrive drive(64 * kMiB);
    ASSERT_TRUE(write_fat32(drive, 0, 40 * kMiB, make_nodes({{"a.bin", pattern(4 * kMiB, 14)}}), {}).ok());
    const std::vector<u8> before = drive.bytes();
    auto limits = volume_resize_limits(drive, 0, 40 * kMiB);
    ASSERT_TRUE(limits.ok());
    EXPECT_FALSE(resize_volume(drive, 0, 40 * kMiB, limits.value().min_bytes - 512).ok());
    EXPECT_FALSE(resize_volume(drive, 0, 40 * kMiB, 100 * kMiB).ok());  // Past the end of the drive.
    EXPECT_FALSE(resize_volume(drive, 0, 40 * kMiB, 40 * kMiB + 100).ok());
    EXPECT_EQ(drive.bytes(), before);

    MemoryDrive empty(8 * kMiB);
    auto none = volume_resize_limits(empty, 0, 8 * kMiB);
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::unsupported);
    EXPECT_FALSE(can_resize_volume(empty, 0));
    EXPECT_TRUE(can_resize_volume(drive, 0));
}

/// A Linux swap area of 64 MiB shrinks to 16 MiB and grows to 32 MiB: only the last page of the header changes, and
/// bad pages after the new end leave the list.
TEST(VolumeResize, ResizesALinuxSwapArea) {
    constexpr u64 kMiB = u64{1} << 20U;
    MemoryDrive drive(64 * kMiB);
    std::vector<u8> header(4096, 0);
    put_le32(&header[1024], 1);
    put_le32(&header[1028], static_cast<u32>(64 * kMiB / 4096 - 1));
    put_le32(&header[1032], 2);
    put_le32(&header[1536], 100);
    put_le32(&header[1540], 10000);
    std::memcpy(&header[4086], "SWAPSPACE2", 10);
    ASSERT_TRUE(drive.write(0, header).ok());
    ASSERT_TRUE(can_resize_volume(drive, 0));
    auto limits = volume_resize_limits(drive, 0, 64 * kMiB);
    ASSERT_TRUE(limits.ok()) << limits.error().message;
    EXPECT_EQ(limits.value().file_system, "Linux swap");
    EXPECT_EQ(limits.value().min_bytes, 10U * 4096U);
    auto r = resize_volume(drive, 0, 64 * kMiB, 16 * kMiB);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(le32(&drive.bytes()[1028]), 16 * kMiB / 4096 - 1);
    EXPECT_EQ(le32(&drive.bytes()[1032]), 1U);
    EXPECT_EQ(le32(&drive.bytes()[1536]), 100U);
    EXPECT_EQ(le32(&drive.bytes()[1540]), 0U);
    ASSERT_TRUE(resize_volume(drive, 0, 16 * kMiB, 32 * kMiB).ok());
    EXPECT_EQ(le32(&drive.bytes()[1028]), 32 * kMiB / 4096 - 1);
}

#if !defined(_WIN32)
/// Runs a command of the shell and tells if it ended with status 0.
bool run(const std::string& command) {
    return std::system(command.c_str()) == 0;  // NOLINT(concurrency-mt-unsafe,cert-env33-c): a test of the tools.
}

/// Reads a whole file.
std::vector<u8> file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    std::vector<u8> out(static_cast<usize>(std::max<std::streamoff>(in.tellg(), 0)));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return out;
}
#endif

/// Makes ext images with mkfs.ext4 (ext4 with 1 KiB and 4 KiB blocks, without METADATA_CSUM, ext3 and ext2), puts
/// files and a directory in the last groups with debugfs, shrinks each one to its smallest size and grows it again.
/// e2fsck must find no problem, and debugfs must read the same files. The test needs e2fsprogs; without them it is
/// skipped.
TEST(VolumeResize, ShrinksAndGrowsExtWithE2fsprogs) {
#if defined(_WIN32)
    GTEST_SKIP() << "e2fsprogs are not on Windows";
#else
    if (!run("mkfs.ext4 -V >/dev/null 2>&1") || !run("debugfs -V >/dev/null 2>&1") ||
        !run("e2fsck -V >/dev/null 2>&1")) {
        GTEST_SKIP() << "mkfs.ext4, debugfs or e2fsck is not installed";
    }
    constexpr u64 kMiB = u64{1} << 20U;
    const std::string dir = ::testing::TempDir() + "dc_ext_resize";
    ASSERT_TRUE(run("rm -rf '" + dir + "' && mkdir -p '" + dir + "'"));
    std::vector<std::vector<u8>> files;
    for (u32 i = 0; i < 24; ++i) {
        files.push_back(pattern(static_cast<usize>(i * 37000 + 1), i));
        std::ofstream(dir + "/f" + std::to_string(i), std::ios::binary)
            .write(reinterpret_cast<const char*>(files.back().data()),
                   static_cast<std::streamsize>(files.back().size()));
    }
    const std::vector<std::string> kinds{"-t ext4 -N 2048", "-t ext4 -b 1024 -N 2048",
                                         "-t ext4 -O ^metadata_csum,uninit_bg", "-t ext3", "-t ext2"};
    for (const auto& kind : kinds) {
        SCOPED_TRACE(kind);
        const std::string img = dir + "/img";
        ASSERT_TRUE(run("rm -f '" + img + "' && mkfs.ext4 -q -F " + kind + " '" + img + "' 64M >/dev/null 2>&1"));
        // Fill the first inodes and blocks for a moment, so that the files go to the last groups.
        u64 blocks = 0;
        {
            auto probe = FileDrive::open(img, DriveAccess::read_only);
            ASSERT_TRUE(probe.ok());
            auto l = volume_resize_limits(*probe.value(), 0, 64 * kMiB);
            ASSERT_TRUE(l.ok()) << l.error().message;
            blocks = 64 * kMiB / l.value().cluster_bytes;
        }
        const std::string fill = "1 " + std::to_string(blocks * 3 / 4);
        std::ofstream cmds(dir + "/cmds");
        cmds << "seti <12> 1200\nsetb " << fill << "\nmkdir late\n";
        for (u32 i = 0; i < files.size(); ++i) {
            cmds << "write " << dir << "/f" << i << " late/f" << i << "\n";
        }
        cmds << "freei <12> 1200\nfreeb " << fill << "\n";
        cmds.close();
        ASSERT_TRUE(run("debugfs -w -f '" + dir + "/cmds' '" + img + "' >/dev/null 2>&1"));
        run("e2fsck -fy '" + img + "' >/dev/null 2>&1");
        ASSERT_TRUE(run("e2fsck -fn '" + img + "' >/dev/null 2>&1"));

        auto drive = FileDrive::open(img, DriveAccess::read_write);
        ASSERT_TRUE(drive.ok()) << drive.error().message;
        auto limits = volume_resize_limits(*drive.value(), 0, 64 * kMiB);
        ASSERT_TRUE(limits.ok()) << limits.error().message;
        EXPECT_EQ(limits.value().file_system, kind.find("ext3") != std::string::npos   ? "ext3"
                                              : kind.find("ext2") != std::string::npos ? "ext2"
                                                                                       : "ext4");
        const u64 small = limits.value().min_bytes;
        EXPECT_LT(small, 32 * kMiB);
        auto shrunk = resize_volume(*drive.value(), 0, 64 * kMiB, small);
        ASSERT_TRUE(shrunk.ok()) << shrunk.error().message;
        EXPECT_GT(shrunk.value().moved_bytes, 0U);
        drive.value().reset();
        ASSERT_TRUE(run("truncate -s " + std::to_string(small) + " '" + img + "'"));
        EXPECT_TRUE(run("e2fsck -fn '" + img + "' >/dev/null 2>&1"));

        ASSERT_TRUE(run("truncate -s 96M '" + img + "'"));
        drive = FileDrive::open(img, DriveAccess::read_write);
        ASSERT_TRUE(drive.ok());
        auto grown = resize_volume(*drive.value(), 0, small, 96 * kMiB);
        ASSERT_TRUE(grown.ok()) << grown.error().message;
        drive.value().reset();
        EXPECT_TRUE(run("e2fsck -fn '" + img + "' >/dev/null 2>&1"));
        for (u32 i = 0; i < files.size(); i += 5) {
            ASSERT_TRUE(run("debugfs -R 'dump /late/f" + std::to_string(i) + " " + dir + "/out' '" + img +
                            "' >/dev/null 2>&1"));
            EXPECT_EQ(file_bytes(dir + "/out"), files[i]) << "f" << i;
        }
    }
#endif
}

/// Makes XFS images with mkfs.xfs (version 5 with all B+trees, version 4, 1 KiB blocks, 4 KiB sectors, version 5
/// without the optional B+trees), each with a short last allocation group and some files. Each one grows first
/// inside its last group, then to 16 groups or more. xfs_repair must find no problem. A shrink and a volume with a
/// log that is not clean are refused. The test needs xfsprogs; without them it is skipped.
TEST(VolumeResize, GrowsXfsWithXfsprogs) {
#if defined(_WIN32)
    GTEST_SKIP() << "xfsprogs are not on Windows";
#else
    if (!run("mkfs.xfs -V >/dev/null 2>&1") || !run("xfs_repair -V >/dev/null 2>&1")) {
        GTEST_SKIP() << "mkfs.xfs or xfs_repair is not installed";
    }
    constexpr u64 kMiB = u64{1} << 20U;
    const std::string dir = ::testing::TempDir() + "dc_xfs_resize";
    ASSERT_TRUE(run("rm -rf '" + dir + "' && mkdir -p '" + dir + "'"));
    {
        std::ofstream proto(dir + "/proto");
        proto << "boot\n0 0\nd--755 0 0\n";
        for (u32 i = 0; i < 12; ++i) {
            const auto data = pattern(static_cast<usize>(i * 91000 + 1), i);
            std::ofstream(dir + "/f" + std::to_string(i), std::ios::binary)
                .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
            proto << "f" << i << " ---644 0 0 " << dir << "/f" << i << "\n";
        }
        proto << "$\n";
    }
    const std::vector<std::string> kinds{"", "-m crc=0", "-b size=1024", "-s size=4096",
                                         "-m finobt=0,rmapbt=0,reflink=0"};
    const std::string img = dir + "/img";
    for (const auto& kind : kinds) {
        SCOPED_TRACE(kind);
        // mkfs.xfs refuses less than 300 MB, except for the test runs of xfstests.
        ASSERT_TRUE(run("rm -f '" + img + "' && truncate -s 1G '" + img +
                        "' && TEST_DIR=1 TEST_DEV=1 QA_CHECK_FS=1 mkfs.xfs -q -f " + kind + " -p '" + dir +
                        "/proto' -d size=151003k '" + img + "' >/dev/null 2>&1"));
        ASSERT_TRUE(run("xfs_repair -n '" + img + "' >/dev/null 2>&1"));
        auto drive = FileDrive::open(img, DriveAccess::read_write);
        ASSERT_TRUE(drive.ok()) << drive.error().message;
        auto limits = volume_resize_limits(*drive.value(), 0, 1024 * kMiB);
        ASSERT_TRUE(limits.ok()) << limits.error().message;
        const u64 old_bytes = limits.value().bytes;
        EXPECT_EQ(limits.value().file_system, "XFS");
        EXPECT_EQ(limits.value().min_bytes, old_bytes);
        EXPECT_GE(limits.value().max_bytes, 1024 * kMiB);
        EXPECT_FALSE(resize_volume(*drive.value(), 0, old_bytes, old_bytes - 65536).ok());

        const u64 bs = limits.value().cluster_bytes;
        const u64 inside = (old_bytes + 2 * bs) / 4096 * 4096;
        auto grown = resize_volume(*drive.value(), 0, old_bytes, inside);
        ASSERT_TRUE(grown.ok()) << grown.error().message;
        EXPECT_EQ(grown.value().new_bytes, inside);
        drive.value().reset();
        EXPECT_TRUE(run("xfs_repair -n '" + img + "' >/dev/null 2>&1"));

        drive = FileDrive::open(img, DriveAccess::read_write);
        ASSERT_TRUE(drive.ok());
        grown = resize_volume(*drive.value(), 0, inside, 1024 * kMiB);
        ASSERT_TRUE(grown.ok()) << grown.error().message;
        EXPECT_GT(grown.value().free_bytes, 800 * kMiB);
        auto after = volume_resize_limits(*drive.value(), 0, 1024 * kMiB);
        ASSERT_TRUE(after.ok()) << after.error().message;
        EXPECT_EQ(after.value().bytes, 1024 * kMiB);
        drive.value().reset();
        EXPECT_TRUE(run("xfs_repair -n '" + img + "' >/dev/null 2>&1"));
    }

    // Take the unmount flag off the last log record: the log is not clean then.
    ASSERT_TRUE(run("rm -f '" + img + "' && truncate -s 400M '" + img +
                    "' && TEST_DIR=1 TEST_DEV=1 QA_CHECK_FS=1 mkfs.xfs -q -f -d size=151003k '" + img +
                    "' >/dev/null 2>&1"));
    {
        std::fstream f(img, std::ios::binary | std::ios::in | std::ios::out);
        std::vector<u8> sb(512);
        f.read(reinterpret_cast<char*>(sb.data()), 512);
        const u64 logstart = detail::be64(&sb[48]);
        const u64 agblklog = sb[124];
        const u64 block = (logstart >> agblklog) * detail::be32(&sb[84]) + (logstart & ((u64{1} << agblklog) - 1));
        const auto flags = static_cast<std::streamoff>(block * detail::be32(&sb[4]) + 512 + 9);
        f.seekp(flags);
        f.put(0);
    }
    auto drive = FileDrive::open(img, DriveAccess::read_only);
    ASSERT_TRUE(drive.ok());
    auto dirty = volume_resize_limits(*drive.value(), 0, 400 * kMiB);
    ASSERT_FALSE(dirty.ok());
    EXPECT_EQ(dirty.error().code, ErrorCode::unsupported);
#endif
}

#if !defined(_WIN32)
/// Compares two catalog names as HFS+ does for ASCII names (a NUL unit sorts last, letters without case), or as
/// HFSX with binary compare does.
bool hfs_name_less(const std::vector<u8>& a, const std::vector<u8>& b, bool binary) {
    const auto unit = [&](const std::vector<u8>& k, usize i) {
        u32 u = detail::be16(&k[8 + 2 * i]);
        if (!binary) {
            u = u == 0 ? 0xFFFF : (u >= 'A' && u <= 'Z' ? u + 32 : u);
        }
        return u;
    };
    const u32 pa = detail::be32(&a[2]);
    const u32 pb = detail::be32(&b[2]);
    if (pa != pb) {
        return pa < pb;
    }
    const usize na = detail::be16(&a[6]);
    const usize nb = detail::be16(&b[6]);
    for (usize i = 0; i < std::min(na, nb); ++i) {
        if (unit(a, i) != unit(b, i)) {
            return unit(a, i) < unit(b, i);
        }
    }
    return na < nb;
}

/// Adds files to the root folder of a new HFS+ volume of mkfs.hfsplus (its catalog is one leaf node): a file record
/// and a thread record for each, the data in two extents with a free block between them, from the end of the volume
/// back. The allocation file, the folder valence and the counts of the volume header change too.
void add_hfsplus_files(std::vector<u8>& img, const std::vector<std::vector<u8>>& files) {
    using detail::be16;
    using detail::be32;
    using test::hfsp_put;
    const usize vh = 1024;
    const bool binary = detail::be16(&img[vh]) == 0x4858;
    const u32 bs = be32(&img[vh + 40]);
    const u32 total = be32(&img[vh + 44]);
    const usize alloc = usize{be32(&img[vh + 112 + 16])} * bs;
    const usize cat = usize{be32(&img[vh + 112 + 160 + 16])} * bs;
    const usize ns = be16(&img[cat + 32]);
    ASSERT_EQ(be16(&img[cat + 14]), 1U);
    const usize node = cat + be32(&img[cat + 24]) * ns;
    std::vector<std::pair<std::vector<u8>, std::vector<u8>>> recs;
    const usize count = be16(&img[node + 10]);
    for (usize r = 0; r < count; ++r) {
        const usize at = node + be16(&img[node + ns - 2 * (r + 1)]);
        const usize next = node + be16(&img[node + ns - 2 * (r + 2)]);
        const usize data = at + 2 + be16(&img[at]);
        recs.emplace_back(std::vector<u8>(img.begin() + static_cast<std::ptrdiff_t>(at),
                                          img.begin() + static_cast<std::ptrdiff_t>(data)),
                          std::vector<u8>(img.begin() + static_cast<std::ptrdiff_t>(data),
                                          img.begin() + static_cast<std::ptrdiff_t>(next)));
    }
    u32 id = be32(&img[vh + 64]);
    u64 cursor = total - 2;
    u64 used = 0;
    for (usize i = 0; i < files.size(); ++i) {
        const auto& bytes = files[i];
        const u64 blocks = (bytes.size() + bs - 1) / bs;
        const u64 half = blocks / 2;
        const u64 start = cursor - blocks - 1;
        cursor = start - 1;
        std::vector<u8> rec(248, 0);
        hfsp_put(rec, 0, 2, 2);
        hfsp_put(rec, 2, 2, 2);
        hfsp_put(rec, 8, id, 4);
        hfsp_put(rec, 32 + 10, 0100644, 2);
        hfsp_put(rec, 88, bytes.size(), 8);
        hfsp_put(rec, 88 + 12, blocks, 4);
        hfsp_put(rec, 88 + 16, start, 4);
        hfsp_put(rec, 88 + 20, half, 4);
        hfsp_put(rec, 88 + 24, start + half + 1, 4);
        hfsp_put(rec, 88 + 28, blocks - half, 4);
        const std::u16string name = u"f" + std::u16string(1, static_cast<char16_t>(u'0' + i));
        std::vector<u8> thread(10 + 2 * name.size(), 0);
        hfsp_put(thread, 0, 4, 2);
        hfsp_put(thread, 4, 2, 4);
        hfsp_put(thread, 8, name.size(), 2);
        for (usize k = 0; k < name.size(); ++k) {
            hfsp_put(thread, 10 + 2 * k, name[k], 2);
        }
        recs.emplace_back(test::hfsp_key(2, name), rec);
        recs.emplace_back(test::hfsp_key(id, u""), thread);
        for (u64 b = 0; b < blocks; ++b) {
            const u64 at = b < half ? start + b : start + 1 + b;
            const usize bit = alloc + static_cast<usize>(at / 8);
            img[bit] = static_cast<u8>(img[bit] | (0x80U >> (at % 8)));
            const usize from = static_cast<usize>(b * bs);
            const usize n = std::min<usize>(bs, bytes.size() - from);
            std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(from), n,
                        img.begin() + static_cast<std::ptrdiff_t>(at * bs));
        }
        used += blocks;
        ++id;
    }
    std::sort(recs.begin(), recs.end(),
              [&](const auto& a, const auto& b) { return hfs_name_less(a.first, b.first, binary); });
    std::fill(img.begin() + static_cast<std::ptrdiff_t>(node + 14),
              img.begin() + static_cast<std::ptrdiff_t>(node + ns), u8{0});
    usize at = 14;
    for (usize r = 0; r < recs.size(); ++r) {
        hfsp_put(img, node + ns - 2 * (r + 1), at, 2);
        for (const auto* part : {&recs[r].first, &recs[r].second}) {
            std::copy(part->begin(), part->end(), img.begin() + static_cast<std::ptrdiff_t>(node + at));
            at += part->size();
        }
        if (recs[r].first == test::hfsp_key(1, u"untitled")) {
            hfsp_put(img, node + at - recs[r].second.size() + 4, detail::be32(&recs[r].second[4]) + files.size(), 4);
        }
    }
    ASSERT_LT(at + 2 * (recs.size() + 1), ns);
    hfsp_put(img, node + ns - 2 * (recs.size() + 1), at, 2);
    hfsp_put(img, node + 10, recs.size(), 2);
    hfsp_put(img, cat + 14 + 6, recs.size(), 4);
    hfsp_put(img, vh + 32, be32(&img[vh + 32]) + files.size(), 4);
    hfsp_put(img, vh + 48, be32(&img[vh + 48]) - used, 4);
    hfsp_put(img, vh + 64, id, 4);
    std::copy_n(img.begin() + static_cast<std::ptrdiff_t>(vh), 512, img.end() - 1024);
}
#endif

/// Makes HFS+ images with mkfs.hfsplus (journaled, HFSX, without a journal, 8 KiB blocks), adds files near the end,
/// shrinks each one to its smallest size and grows it again. fsck.hfsplus must find no problem, and the reader of
/// dc_fs must read the same files. The test needs hfsprogs; without them it is skipped.
TEST(VolumeResize, ShrinksAndGrowsHfsPlusWithHfsprogs) {
#if defined(_WIN32)
    GTEST_SKIP() << "hfsprogs are not on Windows";
#else
    if (!run("command -v mkfs.hfsplus >/dev/null 2>&1") || !run("command -v fsck.hfsplus >/dev/null 2>&1")) {
        GTEST_SKIP() << "mkfs.hfsplus or fsck.hfsplus is not installed";
    }
    constexpr u64 kMiB = u64{1} << 20U;
    const std::string dir = ::testing::TempDir() + "dc_hfsplus_resize";
    ASSERT_TRUE(run("rm -rf '" + dir + "' && mkdir -p '" + dir + "'"));
    std::vector<std::vector<u8>> files;
    for (u32 i = 0; i < 8; ++i) {
        files.push_back(pattern(static_cast<usize>((i + 1) * 150000 + 7), i + 40));
    }
    const std::vector<std::string> kinds{"-J", "-J -s", "", "-b 8192"};
    const std::string img = dir + "/img";
    for (const auto& kind : kinds) {
        SCOPED_TRACE(kind);
        ASSERT_TRUE(run("rm -f '" + img + "' && truncate -s 64M '" + img + "' && mkfs.hfsplus " + kind + " '" + img +
                        "' >/dev/null 2>&1"));
        auto bytes = file_bytes(img);
        add_hfsplus_files(bytes, files);
        std::ofstream(img, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(run("fsck.hfsplus -fn '" + img + "' >/dev/null 2>&1"));

        auto drive = FileDrive::open(img, DriveAccess::read_write);
        ASSERT_TRUE(drive.ok()) << drive.error().message;
        auto limits = volume_resize_limits(*drive.value(), 0, 64 * kMiB);
        ASSERT_TRUE(limits.ok()) << limits.error().message;
        EXPECT_EQ(limits.value().file_system, kind.find("-s") != std::string::npos ? "HFSX" : "HFS+");
        const u64 small = limits.value().min_bytes;
        EXPECT_LT(small, 12 * kMiB);
        auto shrunk = resize_volume(*drive.value(), 0, 64 * kMiB, small);
        ASSERT_TRUE(shrunk.ok()) << shrunk.error().message;
        EXPECT_GT(shrunk.value().moved_bytes, 4 * kMiB);
        drive.value().reset();
        ASSERT_TRUE(run("truncate -s " + std::to_string(small) + " '" + img + "'"));
        EXPECT_TRUE(run("fsck.hfsplus -fn '" + img + "' >/dev/null 2>&1"));

        ASSERT_TRUE(run("truncate -s 96M '" + img + "'"));
        drive = FileDrive::open(img, DriveAccess::read_write);
        ASSERT_TRUE(drive.ok());
        auto grown = resize_volume(*drive.value(), 0, small, 96 * kMiB);
        ASSERT_TRUE(grown.ok()) << grown.error().message;
        drive.value().reset();
        EXPECT_TRUE(run("fsck.hfsplus -fn '" + img + "' >/dev/null 2>&1"));

        auto source = FileSource::open(img, 512);
        ASSERT_TRUE(source.ok());
        auto volume = open_hfsplus(*source.value());
        ASSERT_TRUE(volume.ok()) << volume.error().message;
        for (u32 i = 0; i < files.size(); ++i) {
            auto entry = volume.value().find("/f" + std::to_string(i));
            ASSERT_TRUE(entry.ok()) << i;
            std::vector<u8> out(files[i].size() + 1);
            auto n = volume.value().read(entry.value(), 0, out);
            ASSERT_TRUE(n.ok());
            out.resize(n.value());
            EXPECT_EQ(out, files[i]) << "f" << i;
        }
    }

    // A volume that was not unmounted cleanly is refused.
    {
        std::fstream f(img, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(1024 + 6);
        f.put(0);
    }
    auto drive = FileDrive::open(img, DriveAccess::read_only);
    ASSERT_TRUE(drive.ok());
    auto dirty = volume_resize_limits(*drive.value(), 0, 96 * kMiB);
    ASSERT_FALSE(dirty.ok());
    EXPECT_EQ(dirty.error().code, ErrorCode::unsupported);
#endif
}

/// Resizes the volume of an image file: DC_RESIZE_IMAGE (the file), DC_RESIZE_FROM and DC_RESIZE_TO (the sizes in
/// bytes; "min" for the smallest size). It is for a check of volumes that other tools made (mkfs.vfat, mkfs.exfat,
/// mkntfs); without the variables it does nothing.
TEST(VolumeResize, ResizesAnImageFile) {
    const auto file = env("DC_RESIZE_IMAGE");
    const auto from = env("DC_RESIZE_FROM");
    const auto to = env("DC_RESIZE_TO");
    if (!file || !from || !to) {
        GTEST_SKIP() << "DC_RESIZE_IMAGE, DC_RESIZE_FROM and DC_RESIZE_TO are not set";
    }
    auto drive = FileDrive::open(*file, DriveAccess::read_write);
    ASSERT_TRUE(drive.ok()) << drive.error().message;
    u64 target = 0;
    if (*to == "min") {
        auto limits = volume_resize_limits(*drive.value(), 0, std::stoull(*from));
        ASSERT_TRUE(limits.ok()) << limits.error().message;
        target = limits.value().min_bytes;
        std::printf("smallest size: %llu bytes\n", static_cast<unsigned long long>(target));
    } else {
        target = std::stoull(*to);
    }
    auto r = resize_volume(*drive.value(), 0, std::stoull(*from), target);
    ASSERT_TRUE(r.ok()) << r.error().message;
    std::printf("%s: %llu to %llu bytes, %llu bytes moved\n", r.value().file_system.c_str(),
                static_cast<unsigned long long>(r.value().old_bytes),
                static_cast<unsigned long long>(r.value().new_bytes),
                static_cast<unsigned long long>(r.value().moved_bytes));
}

}  // namespace
}  // namespace dc::fs
