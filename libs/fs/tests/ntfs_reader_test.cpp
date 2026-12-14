// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/recover.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// Gives byte i of the data of a test file: (i * 31 + seed) mod 256.
u8 data_byte(u64 i, u8 seed) {
    return static_cast<u8>(i * 31 + seed);
}

/// Makes a file node with the test data of a seed.
FatNode file(std::string path, u64 size, u8 seed) {
    FatNode node;
    node.path = std::move(path);
    node.size = size;
    node.modified = DateTime{2026, 12, 14, 10, 30, 42, 0};
    node.read = [seed](u64 offset, std::span<u8> out) -> Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = data_byte(offset + i, seed);
        }
        return {};
    };
    return node;
}

/// Makes a folder node.
FatNode folder(std::string path) {
    FatNode node;
    node.path = std::move(path);
    node.folder = true;
    return node;
}

/// The nodes of the test volume: a small file (in its record), a file of 3 MiB, a Unicode name, and a folder with
/// 600 files, so that its index has INDX blocks in more than one level.
std::vector<FatNode> test_nodes() {
    std::vector<FatNode> nodes{
        file("readme.txt", 300, 1),
        file("Data/big.bin", 3u << 20U, 2),
        file("Data/Unicode \xC3\xA9t\xC3\xA9 \xE2\x82\xAC.txt", 5000, 3),
        folder("Empty"),
        folder("Many"),
    };
    for (int i = 0; i < 600; ++i) {
        nodes.push_back(file("Many/file number " + std::to_string(i) + ".dat", static_cast<u64>(i) * 37, 4));
    }
    return nodes;
}

/// Writes the test volume with the NTFS writer of core.
MemoryDrive written_volume(u32 cluster_bytes, bool small_in_records) {
    MemoryDrive drive(u64{48} << 20U);
    NtfsOptions options;
    options.label = "Dub NTFS";
    options.cluster_bytes = cluster_bytes;
    options.small_files_in_records = small_in_records;
    auto written = write_ntfs(drive, 0, drive.size(), test_nodes(), options);
    EXPECT_TRUE(written.ok()) << written.error().message;
    return drive;
}

/// Checks the data of a file against its seed, in parts of 64 KiB.
void expect_data(NtfsVolume& volume, const Entry& entry, u8 seed) {
    std::vector<u8> buffer(65536);
    for (u64 at = 0; at < entry.size; at += buffer.size()) {
        auto n = volume.read(entry, at, buffer);
        ASSERT_TRUE(n.ok()) << entry.name << ": " << n.error().message;
        ASSERT_EQ(n.value(), std::min<u64>(buffer.size(), entry.size - at));
        for (usize i = 0; i < n.value(); ++i) {
            ASSERT_EQ(buffer[i], data_byte(at + i, seed)) << entry.name << " at " << at + i;
        }
    }
}

/// Reads the volumes of the writer with clusters of 4096 and 512 bytes: the label, the tree, the sizes and the data.
TEST(NtfsReader, ReadsVolumesOfTheWriter) {
    for (const u32 cluster : {4096U, 512U}) {
        for (const bool small_in_records : {true, false}) {
            auto drive = written_volume(cluster, small_in_records);
            MemorySource source(drive.bytes(), 512);
            ASSERT_TRUE(has_ntfs(source));
            auto opened = open_ntfs(source);
            ASSERT_TRUE(opened.ok()) << opened.error().message;
            auto& v = opened.value();
            EXPECT_EQ(v.info().label, "Dub NTFS");
            EXPECT_EQ(v.info().cluster_bytes, cluster);
            EXPECT_EQ(v.info().major, 3);
            EXPECT_EQ(v.info().minor, 1);

            auto root = v.list(v.root());
            ASSERT_TRUE(root.ok()) << root.error().message;
            std::vector<std::string> names;
            for (const auto& e : root.value()) {
                names.push_back(e.name);
            }
            // Folders first; no system files.
            EXPECT_EQ(names, (std::vector<std::string>{"Data", "Empty", "Many", "readme.txt"}));

            std::map<std::string, Entry> all;
            ASSERT_TRUE(v.walk([&](const std::string& path, const Entry& e) {
                             all[path] = e;
                             return true;
                         }).ok());
            EXPECT_EQ(all.size(), 4U + 2U + 600U);
            EXPECT_EQ(all["/Data/big.bin"].size, 3u << 20U);
            EXPECT_EQ(all["/Data/big.bin"].modified.year, 2026);
            EXPECT_TRUE(all.count("/Data/Unicode \xC3\xA9t\xC3\xA9 \xE2\x82\xAC.txt"));
            EXPECT_TRUE(all["/Empty"].folder);
            for (int i = 0; i < 600; ++i) {
                const auto path = "/Many/file number " + std::to_string(i) + ".dat";
                ASSERT_TRUE(all.count(path)) << path;
                EXPECT_EQ(all[path].size, static_cast<u64>(i) * 37) << path;
            }

            expect_data(v, all["/readme.txt"], 1);
            expect_data(v, all["/Data/big.bin"], 2);
            expect_data(v, all["/Data/Unicode \xC3\xA9t\xC3\xA9 \xE2\x82\xAC.txt"], 3);
            expect_data(v, all["/Many/file number 599.dat"], 4);

            auto found = v.find("/MANY/File Number 17.DAT");
            ASSERT_TRUE(found.ok()) << found.error().message;
            EXPECT_EQ(found.value().size, 17U * 37U);
            EXPECT_FALSE(v.find("/Many/none.dat").ok());
            std::vector<u8> one(10);
            EXPECT_FALSE(v.read(all["/Many"], 0, one).ok());
            auto past = v.read(all["/readme.txt"], 300, one);
            ASSERT_TRUE(past.ok());
            EXPECT_EQ(past.value(), 0U);
        }
    }
}

/// Gives the bits of a back reference that keep the offset at a position of a chunk, as lznt1_decompress() does.
unsigned offset_bits(usize pos) {
    unsigned bits = 4;
    for (usize p = pos - 1; p >= 0x10; p >>= 1U) {
        ++bits;
    }
    return bits;
}

/// Compresses data with LZNT1 for the tests: the longest earlier match at each position, chunks of 4096 bytes, and a
/// stored chunk when compression does not make the chunk smaller.
std::vector<u8> lznt1_compress(std::span<const u8> data) {
    std::vector<u8> out;
    for (usize start = 0; start < data.size(); start += 4096) {
        const usize end = std::min(data.size(), start + 4096);
        std::vector<u8> chunk;
        usize pos = 0;
        while (start + pos < end) {
            const usize flag_at = chunk.size();
            chunk.push_back(0);
            for (unsigned bit = 0; bit < 8 && start + pos < end; ++bit) {
                usize best = 0;
                usize best_back = 0;
                if (pos > 0) {
                    const unsigned ob = offset_bits(pos);
                    const usize max_length = (usize{1} << (16 - ob)) + 2;
                    const usize max_back = std::min(pos, usize{1} << ob);
                    for (usize back = 1; back <= max_back; ++back) {
                        usize n = 0;
                        while (n < max_length && start + pos + n < end &&
                               data[start + pos + n] == data[start + pos + n - back]) {
                            ++n;
                        }
                        if (n > best) {
                            best = n;
                            best_back = back;
                        }
                    }
                }
                if (best >= 3) {
                    const unsigned ob = offset_bits(pos);
                    const auto token = static_cast<u16>(((best_back - 1) << (16 - ob)) | (best - 3));
                    chunk.push_back(static_cast<u8>(token & 0xFFU));
                    chunk.push_back(static_cast<u8>(token >> 8U));
                    chunk[flag_at] = static_cast<u8>(chunk[flag_at] | (1U << bit));
                    pos += best;
                } else {
                    chunk.push_back(data[start + pos]);
                    ++pos;
                }
            }
        }
        const bool stored = chunk.size() >= end - start;
        const usize size = stored ? end - start : chunk.size();
        const auto header = static_cast<u16>((size - 1) | 0x3000U | (stored ? 0U : 0x8000U));
        out.push_back(static_cast<u8>(header & 0xFFU));
        out.push_back(static_cast<u8>(header >> 8U));
        if (stored) {
            out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(start),
                       data.begin() + static_cast<std::ptrdiff_t>(end));
        } else {
            out.insert(out.end(), chunk.begin(), chunk.end());
        }
    }
    out.push_back(0);
    out.push_back(0);
    return out;
}

/// Makes text that compresses well, with random bytes in its last part that do not compress.
std::vector<u8> mixed_data(usize size) {
    std::vector<u8> data(size);
    const std::string text = "The quick brown fox jumps over the lazy dog. ";
    std::mt19937 random(7);
    for (usize i = 0; i < size; ++i) {
        data[i] = i < size * 3 / 4
                      ? static_cast<u8>(static_cast<usize>(static_cast<u8>(text[i % text.size()])) + i / 9000)
                      : static_cast<u8>(random());
    }
    return data;
}

/// Expands LZNT1 data of the test compressor: long matches, short ones, stored chunks; and refuses bad data.
TEST(NtfsReader, ExpandsLznt1) {
    const auto data = mixed_data(40000);
    const auto packed = lznt1_compress(data);
    EXPECT_LT(packed.size(), data.size());
    std::vector<u8> out(data.size());
    auto n = lznt1_decompress(packed, out);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value(), data.size());
    EXPECT_EQ(out, data);

    // A run of one byte is a back reference that overlaps its own output.
    const std::vector<u8> same(4096, 'A');
    const auto packed_same = lznt1_compress(same);
    EXPECT_LT(packed_same.size(), 40U);
    std::vector<u8> out_same(4096);
    ASSERT_TRUE(lznt1_decompress(packed_same, out_same).ok());
    EXPECT_EQ(out_same, same);

    // A back reference at the first byte of a chunk, and a chunk past the end of the data.
    const std::vector<u8> bad{0x02, 0xB0, 0x01, 0x00, 0x00};
    EXPECT_FALSE(lznt1_decompress(bad, out).ok());
    const std::vector<u8> cut{0xFF, 0xBF, 0x00, 0x41};
    EXPECT_FALSE(lznt1_decompress(cut, out).ok());
}

/// Reads a compressed stream of three units (compressed, sparse, stored) and a sparse stream with an initialized
/// size, from runs on a source.
TEST(NtfsReader, ReadsCompressedAndSparseStreams) {
    constexpr u32 kCluster = 4096;
    const auto data = mixed_data(3 * 16 * kCluster);
    const auto unit0 = std::span<const u8>(data).first(16 * kCluster);
    const auto unit2 = std::span<const u8>(data).subspan(32 * kCluster, 16 * kCluster);
    // Unit 0 compresses to fewer than 16 clusters; unit 1 is zeros (no clusters); unit 2 is stored.
    auto packed = lznt1_compress(std::vector<u8>(unit0.begin(), unit0.end()));
    const u64 packed_clusters = (packed.size() + kCluster - 1) / kCluster;
    ASSERT_LT(packed_clusters, 16U);
    std::vector<u8> disk(64 * kCluster);
    std::copy(packed.begin(), packed.end(), disk.begin() + static_cast<std::ptrdiff_t>(4 * kCluster));
    std::copy(unit2.begin(), unit2.end(), disk.begin() + static_cast<std::ptrdiff_t>(30 * kCluster));
    MemorySource source(disk, 512);

    NtfsStream s;
    s.size = data.size() - 100;  // The stream ends 100 bytes before the end of unit 2.
    s.initialized = s.size;
    s.compressed = true;
    s.compression_unit = 16;
    s.runs = {{0, 4, packed_clusters, false},
              {packed_clusters, 0, 16 - packed_clusters, true},
              {16, 0, 16, true},
              {32, 30, 16, false}};
    std::vector<u8> expect(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(s.size));
    std::fill(expect.begin() + static_cast<std::ptrdiff_t>(16 * kCluster),
              expect.begin() + static_cast<std::ptrdiff_t>(32 * kCluster), u8{0});

    u64 unit = ~u64{0};
    std::vector<u8> cache;
    std::vector<u8> got(expect.size());
    for (usize at = 0; at < got.size(); at += 10000) {
        auto n = read_ntfs_stream(source, kCluster, s, at,
                                  std::span<u8>(got).subspan(at, std::min<usize>(10000, got.size() - at)), unit, cache);
        ASSERT_TRUE(n.ok()) << n.error().message;
    }
    EXPECT_EQ(got, expect);

    // A plain stream with a sparse run and bytes after the initialized size.
    NtfsStream plain;
    plain.size = 5 * kCluster;
    plain.initialized = 3 * kCluster + 10;
    plain.runs = {{0, 30, 1, false}, {1, 0, 1, true}, {2, 31, 3, false}};
    std::vector<u8> out(static_cast<usize>(plain.size));
    auto n = read_ntfs_stream(source, kCluster, plain, 0, out, unit, cache);
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(n.value(), plain.size);
    EXPECT_TRUE(std::equal(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(kCluster),
                           disk.begin() + static_cast<std::ptrdiff_t>(30 * kCluster)));
    EXPECT_TRUE(std::all_of(out.begin() + static_cast<std::ptrdiff_t>(kCluster),
                            out.begin() + static_cast<std::ptrdiff_t>(2 * kCluster), [](u8 b) { return b == 0; }));
    EXPECT_TRUE(std::equal(out.begin() + static_cast<std::ptrdiff_t>(2 * kCluster),
                           out.begin() + static_cast<std::ptrdiff_t>(3 * kCluster + 10),
                           disk.begin() + static_cast<std::ptrdiff_t>(31 * kCluster)));
    EXPECT_TRUE(std::all_of(out.begin() + static_cast<std::ptrdiff_t>(3 * kCluster + 10), out.end(),
                            [](u8 b) { return b == 0; }));

    // An encrypted stream is not read.
    plain.encrypted = true;
    EXPECT_EQ(read_ntfs_stream(source, kCluster, plain, 0, out, unit, cache).error().code, ErrorCode::unsupported);
}

/// Deletes files of a volume of the writer by hand, as Windows does: the in-use flag of the MFT record is cleared,
/// and the bits of its clusters in $Bitmap when free_clusters is true. The writer puts $MFT in one run.
void delete_record(std::vector<u8>& bytes, NtfsVolume& v, u64 record, bool free_clusters) {
    const u64 mft_lcn = static_cast<u64>(bytes[0x30]) | (static_cast<u64>(bytes[0x31]) << 8U) |
                        (static_cast<u64>(bytes[0x32]) << 16U) | (static_cast<u64>(bytes[0x33]) << 24U);
    const usize at = static_cast<usize>(mft_lcn * v.info().cluster_bytes + record * v.info().record_bytes);
    ASSERT_EQ(std::string(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                          bytes.begin() + static_cast<std::ptrdiff_t>(at + 4)),
              "FILE");
    bytes[at + 0x16] &= 0xFE;
    if (!free_clusters) {
        return;
    }
    auto stream = v.data_stream(record);
    auto bitmap = v.data_stream(6);
    ASSERT_TRUE(stream.ok() && bitmap.ok());
    ASSERT_EQ(bitmap.value().runs.size(), 1U);
    const u64 bitmap_at = bitmap.value().runs[0].lcn * v.info().cluster_bytes;
    for (const auto& run : stream.value().runs) {
        for (u64 c = run.lcn; c < run.lcn + run.length; ++c) {
            bytes[static_cast<usize>(bitmap_at + c / 8)] &= static_cast<u8>(~(1U << (c % 8)));
        }
    }
}

/// Finds deleted files: a file in its record (74 bytes), files in runs, a deleted folder with a deleted file, and not a
/// file whose clusters are still in use.
TEST(NtfsReader, FindsDeletedFiles) {
    auto drive = written_volume(4096, true);
    auto bytes = drive.bytes();
    std::map<std::string, u64> records;
    {
        MemorySource source(bytes, 512);
        auto opened = open_ntfs(source);
        ASSERT_TRUE(opened.ok()) << opened.error().message;
        ASSERT_TRUE(opened.value()
                        .walk([&](const std::string& path, const Entry& e) {
                            records[path] = e.id;
                            return true;
                        })
                        .ok());
        auto& v = opened.value();
        delete_record(bytes, v, records["/readme.txt"], true);
        delete_record(bytes, v, records["/Data/big.bin"], true);
        delete_record(bytes, v, records["/Data/Unicode \xC3\xA9t\xC3\xA9 \xE2\x82\xAC.txt"], false);
        delete_record(bytes, v, records["/Many/file number 2.dat"], true);
        delete_record(bytes, v, records["/Many"], false);
    }
    MemorySource source(bytes, 512);
    auto opened = open_ntfs(source);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto found = opened.value().deleted();
    ASSERT_TRUE(found.ok()) << found.error().message;
    const auto& items = found.value();
    std::vector<std::string> paths;
    for (const auto& item : items) {
        paths.push_back(item.path + " " + to_string(item.confidence));
    }
    ASSERT_EQ(paths, (std::vector<std::string>{"/Data/big.bin high", "/Many medium", "/Many/file number 2.dat high",
                                               "/readme.txt high"}));
    /// Checks all of a recovered file against the data of its seed.
    const auto check = [&](const RecoveredFile& item, u64 size, u8 seed) {
        ASSERT_EQ(item.entry.size, size);
        std::vector<u8> buffer(65536);
        for (u64 at = 0; at < size; at += buffer.size()) {
            auto n = read_recovered(source, item, at, buffer);
            ASSERT_TRUE(n.ok()) << n.error().message;
            for (usize i = 0; i < n.value(); ++i) {
                ASSERT_EQ(buffer[i], data_byte(at + i, seed)) << item.path << " at " << at + i;
            }
        }
    };
    check(items[0], 3u << 20U, 2);
    EXPECT_FALSE(items[0].entry.extents.empty());
    EXPECT_TRUE(items[1].entry.folder);
    check(items[2], 2 * 37, 4);
    EXPECT_TRUE(items[2].entry.extents.empty());
    check(items[3], 300, 1);
    EXPECT_EQ(items[3].entry.modified.year, 2026);

    // A volume with nothing deleted.
    auto plain = written_volume(512, false);
    MemorySource plain_source(plain.bytes(), 512);
    auto plain_volume = open_ntfs(plain_source);
    ASSERT_TRUE(plain_volume.ok());
    auto none = plain_volume.value().deleted();
    ASSERT_TRUE(none.ok()) << none.error().message;
    EXPECT_TRUE(none.value().empty());
}

/// Refuses a FAT32 volume and an empty source.
TEST(NtfsReader, RefusesOtherVolumes) {
    MemoryDrive drive(u64{40} << 20U);
    ASSERT_TRUE(write_fat32(drive, 0, drive.size(), {file("a.txt", 10, 1)}).ok());
    MemorySource fat(drive.bytes(), 512);
    EXPECT_FALSE(has_ntfs(fat));
    EXPECT_EQ(open_ntfs(fat).error().code, ErrorCode::parse);
    const std::vector<u8> zeros(1u << 20U);
    MemorySource empty(zeros, 512);
    EXPECT_FALSE(has_ntfs(empty));
    EXPECT_FALSE(open_ntfs(empty).ok());
}

/// Changes random bytes of the MFT and the indexes; the reader gives errors, but does not crash or loop.
TEST(NtfsReader, SurvivesDamagedVolumes) {
    const auto good = written_volume(4096, true);
    MemorySource clean(good.bytes(), 512);
    auto opened = open_ntfs(clean);
    ASSERT_TRUE(opened.ok());
    std::mt19937 random(2026);
    for (int round = 0; round < 30; ++round) {
        auto bytes = good.bytes();
        for (int i = 0; i < 40; ++i) {
            // Most changes go to the first 4 MiB, where the writer puts $MFT and the indexes.
            const usize at = random() % (round % 3 == 0 ? bytes.size() : (usize{4} << 20U));
            bytes[at] = static_cast<u8>(random());
        }
        MemorySource source(bytes, 512);
        auto v = open_ntfs(source);
        if (!v.ok()) {
            continue;
        }
        std::vector<u8> buffer(65536);
        (void)v.value().walk([&](const std::string&, const Entry& e) {
            if (!e.folder) {
                (void)v.value().read(e, 0, buffer);
            }
            return true;
        });
        (void)v.value().deleted();
    }
}

}  // namespace
}  // namespace dc::fs
