// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/hash.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace dc::fs {
namespace {

/// A folder for the files of one test, removed at the end.
class Folder {
public:
    /// Makes an empty folder with a name.
    explicit Folder(const std::string& name) : path_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    /// Removes the folder.
    ~Folder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    /// Gives the path of a file in the folder.
    [[nodiscard]] std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

/// Reads all bytes of a file.
std::vector<u8> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Gives a disk of 512-byte sectors in parts of 64 KiB: text, random bytes and zeros.
std::vector<u8> disk_bytes(usize bytes, u32 seed) {
    std::vector<u8> d(bytes, 0);
    std::mt19937 random(seed);
    for (usize part = 0; part * 65536 < bytes; ++part) {
        const usize end = std::min(bytes, (part + 1) * 65536);
        for (usize i = part * 65536; i < end; ++i) {
            switch (part % 4) {
                case 0: d[i] = static_cast<u8>('a' + (i / 512 + seed) % 26); break;
                case 1: d[i] = static_cast<u8>(random()); break;
                default: break;
            }
        }
    }
    return d;
}

/// Reads all bytes of a source.
std::vector<u8> read_all(BlockSource& source, u64 size) {
    std::vector<u8> out(static_cast<usize>(source.block_count() * source.block_size()));
    EXPECT_TRUE(source.read(0, static_cast<u32>(source.block_count()), out).ok());
    out.resize(static_cast<usize>(size));
    return out;
}

/// Gives the options of a format.
VirtualDiskOptions disk(VirtualDiskFormat format, bool fixed = false, bool compressed = false, u32 block = 0) {
    VirtualDiskOptions o;
    o.format = format;
    o.fixed = fixed;
    o.compressed = compressed;
    o.block_bytes = block;
    return o;
}

/// The formats and options that the library writes.
class DiskRoundTrip : public ::testing::TestWithParam<VirtualDiskOptions> {};

/// Writes an image as each virtual disk format and reads it back.
TEST_P(DiskRoundTrip, WritesAndReadsBack) {
    Folder folder("dc_vdisk_round_trip");
    // 9 MiB and 3 sectors: more than one block of each format, and a last block that is not full.
    auto bytes = disk_bytes(9 * 1024 * 1024 + 3 * 512, 4);
    std::fill(bytes.begin() + 2 * 1024 * 1024, bytes.begin() + 6 * 1024 * 1024, u8{0});  // Whole blocks of zeros.
    MemorySource source(bytes, 512);
    const VirtualDiskOptions o = GetParam();
    const auto file = folder / (std::string("disk.") + to_string(o.format));
    auto w = write_virtual_disk(file, source, o);
    ASSERT_TRUE(w.ok()) << w.error().message;
    EXPECT_EQ(detect_virtual_disk(file), o.format);
    auto opened = open_virtual_disk(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    const VirtualDiskInfo* info = virtual_disk_info(*opened.value());
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->format, o.format);
    ASSERT_GE(info->size, bytes.size());
    auto all = read_all(*opened.value(), info->size);
    EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), all.begin()));
    EXPECT_TRUE(
        std::all_of(all.begin() + static_cast<std::ptrdiff_t>(bytes.size()), all.end(), [](u8 b) { return b == 0; }));
    // Random reads that cross blocks.
    std::mt19937 random(8);
    for (int i = 0; i < 50; ++i) {
        const u64 at = random() % (bytes.size() - 70000);
        std::vector<u8> part(1 + random() % 70000);
        ASSERT_TRUE(opened.value()->read_bytes(at, part).ok());
        EXPECT_TRUE(std::equal(part.begin(), part.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at)));
    }
    // A dynamic disk leaves out the zeros: it is smaller than the disk. VHDX has 4 MiB of metadata before its blocks.
    if (!o.fixed && o.format != VirtualDiskFormat::vhdx) {
        EXPECT_LT(std::filesystem::file_size(file), bytes.size());
    }
    // As a disc image.
    auto disc = open_virtual_disk_image(file);
    ASSERT_TRUE(disc.ok());
    EXPECT_EQ(disc.value()->layout().tracks.size(), 1U);
}

/// Gives the formats and options of the round trip.
std::vector<VirtualDiskOptions> disk_cases() {
    return {disk(VirtualDiskFormat::vhd),
            disk(VirtualDiskFormat::vhd, true),
            disk(VirtualDiskFormat::vhd, false, false, 65536),
            disk(VirtualDiskFormat::vhdx),
            disk(VirtualDiskFormat::vmdk),
            disk(VirtualDiskFormat::vmdk, false, true),
            disk(VirtualDiskFormat::vmdk, true),
            disk(VirtualDiskFormat::vdi),
            disk(VirtualDiskFormat::vdi, true),
            disk(VirtualDiskFormat::qcow2),
            disk(VirtualDiskFormat::qcow2, false, true),
            disk(VirtualDiskFormat::qcow2, false, false, 4096)};
}

INSTANTIATE_TEST_SUITE_P(Formats, DiskRoundTrip, ::testing::ValuesIn(disk_cases()));

/// Refuses bad write options and files that are not virtual disks.
TEST(VirtualDisk, RefusesBadOptionsAndUnknownFiles) {
    Folder folder("dc_vdisk_refuse");
    MemorySource source(disk_bytes(65536, 1), 512);
    EXPECT_EQ(write_virtual_disk(folder / "x", source, disk(VirtualDiskFormat::qcow)).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(
        write_virtual_disk(folder / "x.vhdx", source, disk(VirtualDiskFormat::vhdx, false, false, 4096)).error().code,
        ErrorCode::invalid_argument);
    EXPECT_FALSE(std::filesystem::exists(folder / "x.vhdx"));
    write_file(folder / "plain.bin", std::vector<u8>(4096, 7));
    EXPECT_EQ(detect_virtual_disk(folder / "plain.bin"), VirtualDiskFormat::unknown);
    EXPECT_FALSE(open_virtual_disk(folder / "plain.bin").ok());
    EXPECT_EQ(open_virtual_disk(folder / "missing.vhd").error().code, ErrorCode::not_found);
}

/// Puts a big-endian value.
void put_be(std::vector<u8>& b, usize at, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + n - 1 - i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives a big-endian value.
u64 get_be(const std::vector<u8>& b, usize at, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v = (v << 8U) | b[at + i];
    }
    return v;
}

/// Makes a differencing VHD from a dynamic one, as the specification describes it: the disk type 4, the parent name
/// in the dynamic header, and a bitmap in each block in which the odd sectors come from the parent.
TEST(VirtualDisk, ReadsADifferencingVhdWithItsBitmaps) {
    Folder folder("dc_vdisk_vhd_diff");
    const usize size = 1024 * 1024;
    const auto parent_bytes = disk_bytes(size, 2);
    auto child_bytes = disk_bytes(size, 3);
    // Child blocks of zeros: not in the child, so from the parent.
    std::fill(child_bytes.begin() + 3 * 65536, child_bytes.begin() + 4 * 65536, u8{0});
    MemorySource parent(parent_bytes, 512);
    MemorySource child(child_bytes, 512);
    ASSERT_TRUE(write_virtual_disk(folder / "parent.vhd", parent, disk(VirtualDiskFormat::vhd, true)).ok());
    ASSERT_TRUE(
        write_virtual_disk(folder / "child.vhd", child, disk(VirtualDiskFormat::vhd, false, false, 65536)).ok());
    auto c = read_file(folder / "child.vhd");
    const usize footer_end = c.size() - 512;
    put_be(c, 60, 4, 4);
    put_be(c, footer_end + 60, 4, 4);
    // The parent name, UTF-16BE.
    const std::string name = "parent.vhd";
    for (usize i = 0; i < name.size(); ++i) {
        c[512 + 64 + i * 2 + 1] = static_cast<u8>(name[i]);
    }
    const u64 table = get_be(c, 512 + 16, 8);
    const u64 entries = get_be(c, 512 + 28, 4);
    std::vector<u8> expected(size);
    for (u64 b = 0; b < entries && b * 65536 < size; ++b) {
        const u64 sector = get_be(c, static_cast<usize>(table + b * 4), 4);
        for (usize s = 0; s < 128; ++s) {
            const usize at = static_cast<usize>(b * 65536 + s * 512);
            const bool from_child = sector != 0xFFFFFFFFU && s % 2 == 0;
            std::memcpy(&expected[at], (from_child ? child_bytes : parent_bytes).data() + at, 512);
            if (sector != 0xFFFFFFFFU && s % 2 == 1) {
                c[static_cast<usize>(sector * 512 + s / 8)] &= static_cast<u8>(~(0x80U >> (s % 8)));
            }
        }
    }
    write_file(folder / "child.vhd", c);
    auto opened = open_virtual_disk(folder / "child.vhd");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    const auto* info = virtual_disk_info(*opened.value());
    EXPECT_EQ(info->kind, "differencing");
    ASSERT_TRUE(info->parent.has_value());
    EXPECT_EQ(info->parent->filename(), "parent.vhd");
    EXPECT_EQ(read_all(*opened.value(), size), expected);
    // Without the parent, the open fails with not_found. Close the chain first: Windows does not remove an open file.
    opened.value().reset();
    std::filesystem::remove(folder / "parent.vhd");
    EXPECT_EQ(open_virtual_disk(folder / "child.vhd").error().code, ErrorCode::not_found);
}

/// Puts a little-endian value.
void put_le(std::vector<u8>& b, usize at, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives the CRC-32C of bytes.
u32 crc32c(std::span<const u8> bytes) {
    Crc32c c;
    c.update(bytes);
    return c.value();
}

/// Adds a log entry to a VHDX file, as [MS-VHDX] 2.3 describes it, that writes the BAT page with the first payload
/// block in the state PAYLOAD_BLOCK_ZERO. The reader must replay it: the first block then reads as zeros.
TEST(VirtualDisk, ReplaysTheVhdxLog) {
    Folder folder("dc_vdisk_vhdx_log");
    const auto bytes = disk_bytes(4 * 1024 * 1024, 5);
    MemorySource source(bytes, 512);
    ASSERT_TRUE(write_virtual_disk(folder / "d.vhdx", source, disk(VirtualDiskFormat::vhdx)).ok());
    auto f = read_file(folder / "d.vhdx");
    const usize log_at = 1024 * 1024;
    const usize bat_at = 3 * 1024 * 1024;
    std::vector<u8> page(f.begin() + bat_at, f.begin() + bat_at + 4096);
    put_le(page, 0, 2, 8);  // Block 0: PAYLOAD_BLOCK_ZERO.
    const std::array<u8, 16> guid{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::vector<u8> entry(8192, 0);
    std::memcpy(entry.data(), "loge", 4);
    put_le(entry, 8, 8192, 4);
    put_le(entry, 12, 0, 4);
    put_le(entry, 16, 1, 8);
    put_le(entry, 24, 1, 4);
    std::memcpy(&entry[32], guid.data(), 16);
    put_le(entry, 48, 0, 8);
    put_le(entry, 56, f.size(), 8);
    std::memcpy(&entry[64], "desc", 4);
    std::memcpy(&entry[68], &page[4092], 4);
    std::memcpy(&entry[72], &page[0], 8);
    put_le(entry, 80, bat_at, 8);
    put_le(entry, 88, 1, 8);
    std::memcpy(&entry[4096], "data", 4);
    put_le(entry, 4100, 0, 4);
    std::memcpy(&entry[4104], &page[8], 4084);
    put_le(entry, 8188, 1, 4);
    put_le(entry, 4, crc32c(entry), 4);
    std::memcpy(&f[log_at], entry.data(), entry.size());
    // The log GUID in both headers, with new checksums.
    for (usize h : {usize{64 * 1024}, usize{128 * 1024}}) {
        std::memcpy(&f[h + 48], guid.data(), 16);
        put_le(f, h + 4, 0, 4);
        put_le(f, h + 4, crc32c(std::span<const u8>(f).subspan(h, 4096)), 4);
    }
    write_file(folder / "d.vhdx", f);
    auto opened = open_virtual_disk(folder / "d.vhdx");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    auto all = read_all(*opened.value(), bytes.size());
    EXPECT_TRUE(std::all_of(all.begin(), all.begin() + 2 * 1024 * 1024, [](u8 b) { return b == 0; }));
    EXPECT_TRUE(std::equal(all.begin() + 2 * 1024 * 1024, all.end(), bytes.begin() + 2 * 1024 * 1024));
    // A damaged entry leaves no valid sequence: the open fails.
    f[log_at + 5000] ^= 1;
    write_file(folder / "d.vhdx", f);
    EXPECT_EQ(open_virtual_disk(folder / "d.vhdx").error().code, ErrorCode::parse);
}

/// Refuses damaged and cut virtual disks without a crash.
TEST(VirtualDisk, SurvivesDamagedFiles) {
    Folder folder("dc_vdisk_damage");
    const auto bytes = disk_bytes(2 * 1024 * 1024, 6);
    MemorySource source(bytes, 512);
    std::mt19937 random(12);
    for (const auto& o : {disk(VirtualDiskFormat::vhd), disk(VirtualDiskFormat::vhdx), disk(VirtualDiskFormat::vmdk),
                          disk(VirtualDiskFormat::vmdk, false, true), disk(VirtualDiskFormat::vdi),
                          disk(VirtualDiskFormat::qcow2), disk(VirtualDiskFormat::qcow2, false, true)}) {
        const auto file = folder / "d";
        ASSERT_TRUE(write_virtual_disk(file, source, o).ok());
        const auto good = read_file(file);
        for (int i = 0; i < 25; ++i) {
            auto bad = good;
            // Damage in the first 64 KiB (the headers and tables) and anywhere.
            for (int k = 0; k < 6; ++k) {
                const usize at = k % 2 == 0 ? random() % std::min<usize>(65536, bad.size()) : random() % bad.size();
                bad[at] ^= static_cast<u8>(1U + random() % 255);
            }
            if (i % 6 == 0) {
                bad.resize(random() % bad.size());
            }
            write_file(file, bad);
            auto opened = open_virtual_disk(file);
            if (opened.ok() && opened.value()->block_count() < 65536) {
                std::vector<u8> out(opened.value()->block_size());
                for (u64 b = 0; b < opened.value()->block_count(); b += 7) {
                    (void)opened.value()->read(b, 1, out);
                }
            }
        }
    }
}

/// Writes the data track of a disc image as a VDI file.
TEST(VirtualDisk, WritesTheFirstDataTrackOfADiscImage) {
    Folder folder("dc_vdisk_disc");
    const auto bytes = disk_bytes(128 * 2048, 9);
    write_file(folder / "in.iso", bytes);
    auto disc = open_disc_image(folder / "in.iso");
    ASSERT_TRUE(disc.ok());
    ASSERT_TRUE(write_virtual_disk(folder / "out.vdi", *disc.value(), disk(VirtualDiskFormat::vdi)).ok());
    auto back = open_virtual_disk(folder / "out.vdi");
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(read_all(*back.value(), bytes.size()), bytes);
}

}  // namespace
}  // namespace dc::fs
