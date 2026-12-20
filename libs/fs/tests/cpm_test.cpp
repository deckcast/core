// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/cpm.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// A file to put on a test disk.
struct TestFile {
    u32 user{0};            ///< The user number.
    std::string name;       ///< The name, 8 characters or fewer.
    std::string type;       ///< The type, 3 characters or fewer.
    std::vector<u8> data;   ///< The data, a multiple of 128 bytes.
    bool read_only{false};  ///< The read-only attribute.
    bool system{false};     ///< The system attribute.
};

/// Builds CP/M disks for the tests from the format notes: E5h everywhere, the files in blocks after the directory,
/// and one directory entry for each extent.
class DiskBuilder {
public:
    /// Starts an empty disk of a format.
    explicit DiskBuilder(const CpmFormat& f) : f_(f), image_(static_cast<usize>(f.bytes()), 0xE5) {
        next_block_ = (f.directory_entries * 32 + f.block_bytes - 1) / f.block_bytes;
    }

    /// Gives the byte offset of a 128-byte record of the data area, with the skew of the format.
    [[nodiscard]] u64 record_offset(u64 record) const {
        const u32 per_sector = f_.sector_bytes / 128;
        const u64 sector_index = record / per_sector;
        const u64 track = f_.reserved_tracks + sector_index / f_.sectors;
        u32 sector = static_cast<u32>(sector_index % f_.sectors);
        if (!f_.skew.empty()) {
            sector = f_.skew[sector];
        }
        return (track * f_.sectors + sector) * f_.sector_bytes + (record % per_sector) * 128;
    }

    /// Writes a directory entry at an index.
    void put_entry(u32 index, const std::vector<u8>& entry) {
        const u64 rec = (u64{index} * 32) / 128;
        const u64 at = record_offset(rec) + (u64{index} * 32) % 128;
        std::copy(entry.begin(), entry.end(), image_.begin() + static_cast<std::ptrdiff_t>(at));
    }

    /// Adds a file: its blocks and its entries. skip_blocks leaves block slots without storage at the start.
    void add(const TestFile& file, u32 skip_blocks = 0) {
        const bool wide = f_.wide_blocks();
        const u32 slots = wide ? 8 : 16;
        const u32 per_block = f_.block_bytes / 128;
        const u32 exm = f_.extent_mask();
        const auto records = static_cast<u32>(file.data.size() / 128);
        std::vector<u32> blocks(skip_blocks, 0);
        for (u32 r = skip_blocks * per_block; r < records; r += per_block) {
            const u32 b = next_block_++;
            for (u32 k = 0; k < per_block && r + k < records; ++k) {
                const u64 at = record_offset(u64{b} * per_block + k);
                std::copy_n(file.data.begin() + static_cast<std::ptrdiff_t>((r + k) * 128), 128,
                            image_.begin() + static_cast<std::ptrdiff_t>(at));
            }
            blocks.push_back(b);
        }
        const u32 per_entry = slots * per_block;  // records of one entry
        const u32 entries = std::max<u32>(1, (records + per_entry - 1) / per_entry);
        for (u32 n = 0; n < entries; ++n) {
            std::vector<u8> e(32, 0);
            e[0] = static_cast<u8>(file.user);
            for (u32 i = 0; i < 8; ++i) {
                e[1 + i] = static_cast<u8>(i < file.name.size() ? file.name[i] : ' ');
            }
            for (u32 i = 0; i < 3; ++i) {
                e[9 + i] = static_cast<u8>(i < file.type.size() ? file.type[i] : ' ');
            }
            e[9] = static_cast<u8>(e[9] | (file.read_only ? 0x80 : 0));
            e[10] = static_cast<u8>(e[10] | (file.system ? 0x80 : 0));
            const u32 in_entry = std::min(per_entry, records - n * per_entry);
            const u32 logical = n * (exm + 1) + (in_entry == 0 ? 0 : (in_entry - 1) / 128);
            e[12] = static_cast<u8>(logical % 32);
            e[14] = static_cast<u8>(logical / 32);
            e[15] = static_cast<u8>(in_entry - (in_entry == 0 ? 0 : ((in_entry - 1) / 128) * 128));
            for (u32 i = 0; i < slots; ++i) {
                const u32 slot = n * slots + i;
                const u32 b = slot < blocks.size() ? blocks[slot] : 0;
                if (wide && 17 + 2 * i < e.size()) {
                    e[16 + 2 * i] = static_cast<u8>(b);
                    e[17 + 2 * i] = static_cast<u8>(b >> 8U);
                } else if (!wide) {
                    e[16 + i] = static_cast<u8>(b);
                }
            }
            put_entry(next_entry_++, e);
        }
    }

    /// Gives the image.
    [[nodiscard]] const std::vector<u8>& image() const noexcept { return image_; }

private:
    const CpmFormat& f_;
    std::vector<u8> image_;
    u32 next_block_{0};
    u32 next_entry_{0};
};

/// Makes data of a number of records with a pattern.
std::vector<u8> data(u32 records, u8 seed) {
    std::vector<u8> out(usize{records} * 128);
    for (usize i = 0; i < out.size(); ++i) {
        out[i] = static_cast<u8>(i * 3 + seed + i / 128);
    }
    return out;
}

/// Reads a whole file of a volume.
std::vector<u8> read_all(CpmVolume& v, const std::string& path) {
    auto e = v.find(path);
    EXPECT_TRUE(e.ok()) << path;
    if (!e.ok()) {
        return {};
    }
    std::vector<u8> out(static_cast<usize>(e.value().size));
    auto n = v.read(e.value(), 0, out);
    EXPECT_TRUE(n.ok());
    return out;
}

/// Gives the parameters of the Amstrad table: DSM, EXM and the width of the block numbers.
TEST(Cpm, GivesTheFormatParameters) {
    EXPECT_EQ(find_cpm_format("Amstrad PCW 180 KB")->blocks() - 1, 0xAEU);
    EXPECT_EQ(find_cpm_format("Amstrad CPC system")->blocks() - 1, 0xAAU);
    EXPECT_EQ(find_cpm_format("Amstrad CPC data")->blocks() - 1, 0xB3U);
    const auto* pcw720 = find_cpm_format("amstrad pcw 720 kb");
    ASSERT_NE(pcw720, nullptr);
    EXPECT_EQ(pcw720->blocks() - 1, 0x164U);
    EXPECT_TRUE(pcw720->wide_blocks());
    EXPECT_EQ(pcw720->extent_mask(), 0U);
    EXPECT_EQ(find_cpm_format("Amstrad PCW16 1.44 MB")->extent_mask(), 1U);
    EXPECT_EQ(find_cpm_format("IBM 8-inch single density")->blocks() - 1, 242U);
    EXPECT_EQ(find_cpm_format("Apple II"), nullptr);
}

/// Reads files of users 0 and 3 on a CPC data disk, with a file of more than one extent and the attributes.
TEST(Cpm, ReadsAnAmstradDisk) {
    const auto& f = *find_cpm_format("Amstrad CPC data");
    DiskBuilder disk(f);
    const auto big = data(300, 1);  // 37.5 KiB: three entries
    disk.add({0, "BIG", "DAT", big});
    disk.add({0, "STAT", "COM", data(3, 2), true, true});
    disk.add({3, "GAME", "BAS", data(10, 3)});
    MemorySource source(disk.image(), 512);

    auto found = detect_cpm_format(source);
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value()->name, "Amstrad CPC data");
    auto v = open_cpm(source, f);
    ASSERT_TRUE(v.ok()) << v.error().message;
    auto root = v.value().list(v.value().root());
    ASSERT_TRUE(root.ok());
    ASSERT_EQ(root.value().size(), 3U);
    EXPECT_EQ(root.value()[0].name, "USER 3");
    EXPECT_TRUE(root.value()[0].folder);
    EXPECT_EQ(root.value()[1].name, "BIG.DAT");
    EXPECT_EQ(root.value()[1].size, big.size());
    EXPECT_EQ(root.value()[2].name, "STAT.COM");
    EXPECT_TRUE(root.value()[2].hidden);
    EXPECT_EQ(read_all(v.value(), "/big.dat"), big);
    EXPECT_EQ(read_all(v.value(), "/USER 3/GAME.BAS"), data(10, 3));
    auto info = v.value().file_info(v.value().find("/STAT.COM").value());
    ASSERT_TRUE(info.ok());
    EXPECT_TRUE(info.value().read_only);
    EXPECT_TRUE(info.value().system);
    EXPECT_EQ(info.value().records, 3U);

    std::vector<std::string> paths;
    ASSERT_TRUE(v.value()
                    .walk(  /// Keeps each path.
                        [&paths](const std::string& p, const Entry&) {
                            paths.push_back(p);
                            return true;
                        })
                    .ok());
    EXPECT_EQ(paths, (std::vector<std::string>{"/BIG.DAT", "/STAT.COM", "/USER 3/GAME.BAS"}));
    EXPECT_EQ(v.value().find("/NOPE.TXT").error().code, ErrorCode::not_found);
}

/// Reads a skewed 8-inch disk, a disk with 16-bit block numbers and a file part without storage.
TEST(Cpm, ReadsSkewAndWideBlocks) {
    const auto& ibm = *find_cpm_format("IBM 8-inch single density");
    DiskBuilder eight(ibm);
    eight.add({0, "ASM", "COM", data(70, 9)});
    MemorySource s8(eight.image(), 128);
    auto v8 = open_cpm(s8, ibm);
    ASSERT_TRUE(v8.ok()) << v8.error().message;
    EXPECT_EQ(read_all(v8.value(), "/ASM.COM"), data(70, 9));
    EXPECT_EQ(detect_cpm_format(s8).value()->name, "IBM 8-inch single density");

    const auto& pcw = *find_cpm_format("Amstrad PCW 720 KB");
    DiskBuilder wide(pcw);
    auto sparse = data(200, 4);
    std::fill(sparse.begin(), sparse.begin() + 2048, u8{0});
    wide.add({0, "SPARSE", "DAT", sparse}, 1);
    wide.add({5, "LONG", "TXT", data(260, 5)});
    MemorySource sw(wide.image(), 512);
    auto vw = open_cpm(sw, pcw);
    ASSERT_TRUE(vw.ok()) << vw.error().message;
    EXPECT_EQ(read_all(vw.value(), "/SPARSE.DAT"), sparse);
    EXPECT_EQ(read_all(vw.value(), "/USER 5/LONG.TXT"), data(260, 5));
}

/// Refuses a disk that is not CP/M, and a source smaller than the format.
TEST(Cpm, RefusesOtherDisks) {
    std::vector<u8> fat(184320, 0);
    fat[0] = 0xEB;
    fat[1] = 0x3C;
    fat[2] = 0x90;
    MemorySource source(fat, 512);
    EXPECT_EQ(detect_cpm_format(source).error().code, ErrorCode::not_found);
    EXPECT_EQ(open_cpm(source, *find_cpm_format("Amstrad CPC data")).error().code, ErrorCode::parse);
    MemorySource small(std::vector<u8>(1024, 0xE5), 512);
    EXPECT_EQ(open_cpm(small, *find_cpm_format("Amstrad CPC data")).error().code, ErrorCode::invalid_argument);
}

/// Makes an image of each known format and reads it back: user areas, attributes, a label, an empty file, a file
/// that is not a multiple of 128 bytes, and a file with many directory entries.
TEST(Cpm, MakesImages) {
    for (const auto& f : cpm_formats()) {
        std::vector<CpmNewFile> files(4);
        files[0].name = "stat.com";
        files[0].read_only = true;
        files[0].data = data(9, 1);
        files[1].user = 3;
        files[1].name = "GAME.BAS";
        files[1].system = true;
        files[1].data = data(3, 2);
        files[1].data.resize(300);
        files[2].name = "EMPTY";
        // More than two entries on each format: 40 KiB.
        files[3].name = "BIG.DAT";
        files[3].data = data(320, 4);
        auto img = make_cpm_image(f, files, "WORK");
        ASSERT_TRUE(img.ok()) << f.name << ": " << img.error().message;
        ASSERT_EQ(img.value().size(), f.bytes());
        MemorySource source(img.value(), 1);
        auto v = open_cpm(source, f);
        ASSERT_TRUE(v.ok()) << f.name << ": " << v.error().message;
        EXPECT_EQ(v.value().label(), "WORK") << f.name;
        auto found = detect_cpm_format(source);
        ASSERT_TRUE(found.ok()) << f.name;
        EXPECT_EQ(found.value()->blocks(), f.blocks()) << f.name;
        EXPECT_EQ(read_all(v.value(), "/STAT.COM"), files[0].data) << f.name;
        auto game = read_all(v.value(), "/USER 3/GAME.BAS");
        ASSERT_EQ(game.size(), 384U) << f.name;
        EXPECT_TRUE(std::equal(files[1].data.begin(), files[1].data.end(), game.begin())) << f.name;
        EXPECT_TRUE(std::all_of(game.begin() + 300, game.end(), [](u8 b) { return b == 0x1A; }))  /// Is CTRL-Z.
            << f.name;
        EXPECT_TRUE(read_all(v.value(), "/EMPTY").empty()) << f.name;
        EXPECT_EQ(read_all(v.value(), "/BIG.DAT"), files[3].data) << f.name;
        const auto stat = v.value().file_info(v.value().find("/STAT.COM").value()).value();
        EXPECT_TRUE(stat.read_only);
        EXPECT_FALSE(stat.system);
        const auto info = v.value().file_info(v.value().find("/USER 3/GAME.BAS").value()).value();
        EXPECT_TRUE(info.system);
        EXPECT_EQ(info.user, 3U);
    }
}

/// Fills a disk to the last block, and refuses one more record, a full directory and bad names.
TEST(Cpm, RefusesBadNewImages) {
    const CpmFormat& f = *find_cpm_format("Amstrad CPC data");
    const u32 free_bytes = (f.blocks() - 2) * f.block_bytes;
    std::vector<CpmNewFile> one(1);
    one[0].name = "FULL.BIN";
    one[0].data = std::vector<u8>(free_bytes, 7);
    auto full = make_cpm_image(f, one);
    ASSERT_TRUE(full.ok()) << full.error().message;
    MemorySource source(full.value(), 1);
    auto v = open_cpm(source, f);
    ASSERT_TRUE(v.ok());
    EXPECT_EQ(read_all(v.value(), "/FULL.BIN"), one[0].data);
    one[0].data.push_back(7);
    EXPECT_EQ(make_cpm_image(f, one).error().code, ErrorCode::invalid_argument);
    one[0].data.clear();
    for (const char* name : {"", "TOOLONGNAME.COM", "A.LONG", "A B.COM", "A*.COM", ".COM", "A,B"}) {
        one[0].name = name;
        EXPECT_EQ(make_cpm_image(f, one).error().code, ErrorCode::invalid_argument) << name;
    }
    one[0].name = "OK";
    one[0].user = 16;
    EXPECT_EQ(make_cpm_image(f, one).error().code, ErrorCode::invalid_argument);
    std::vector<CpmNewFile> two(2);
    two[0].name = "same.txt";
    two[1].name = "SAME.TXT";
    EXPECT_EQ(make_cpm_image(f, two).error().code, ErrorCode::invalid_argument);
    two[1].user = 1;
    EXPECT_TRUE(make_cpm_image(f, two).ok());
    std::vector<CpmNewFile> many(f.directory_entries + 1);
    for (usize i = 0; i < many.size(); ++i) {
        many[i].name = "F" + std::to_string(i);
    }
    EXPECT_EQ(make_cpm_image(f, many).error().code, ErrorCode::invalid_argument);
    many.pop_back();
    EXPECT_TRUE(make_cpm_image(f, many).ok());
    EXPECT_EQ(make_cpm_image(f, many, "LABEL").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(make_cpm_image(f, {}, "BAD LABEL").error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::fs
