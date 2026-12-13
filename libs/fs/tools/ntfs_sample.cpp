// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_ntfs_sample: writes a fixed VHD file with an MBR and an NTFS volume of sample files (write_ntfs()), and the
// same files in a folder. CI on Windows attaches the VHD, runs chkdsk on the volume and compares the files, so
// Windows itself checks the NTFS writer.
//
// Usage: dc_ntfs_sample VHD FOLDER [--large]
//   --large adds a file of 4 GiB + 1 MiB.
// The tool also writes the $UpCase table of the volume to VHD.upcase (65,536 little-endian 16-bit values).

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace dc;
using namespace dc::fs;

/// A RawDrive on a file, for an image of a drive.
class FileDrive final : public RawDrive {
public:
    /// Makes a file of size bytes.
    FileDrive(const std::filesystem::path& path, u64 size) : size_(size) {
        { std::ofstream make(path, std::ios::binary | std::ios::trunc); }
        std::filesystem::resize_file(path, size);
        file_.open(path, std::ios::binary | std::ios::in | std::ios::out);
    }

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return size_; }
    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return 512; }

    /// Writes bytes at an offset.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        file_.seekp(static_cast<std::streamoff>(offset));
        file_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return file_ ? Result<void>{} : fail(ErrorCode::io, "Cannot write the image");
    }

    /// Reads bytes from an offset.
    Result<void> read(u64 offset, std::span<u8> data) override {
        file_.seekg(static_cast<std::streamoff>(offset));
        file_.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return file_ ? Result<void>{} : fail(ErrorCode::io, "Cannot read the image");
    }

    /// Writes the buffers of the file.
    Result<void> flush() override {
        file_.flush();
        return {};
    }

private:
    u64 size_;           ///< The bytes of the drive.
    std::fstream file_;  ///< The image file.
};

/// Gives the byte of the pattern of a file at an offset.
u8 pattern(u64 offset, u8 seed) noexcept {
    return static_cast<u8>(offset * 31 + seed + (offset >> 20U));
}

/// Makes a file node with a pattern of bytes.
FatNode sample(const std::string& path, u64 size, u8 seed) {
    FatNode n;
    n.path = path;
    n.size = size;
    n.modified = DateTime{2026, 12, 13, 10, 30, 42, 60};
    n.read = [seed](u64 offset, std::span<u8> out) -> Result<void> {
        for (usize i = 0; i < out.size(); ++i) {
            out[i] = pattern(offset + i, seed);
        }
        return {};
    };
    return n;
}

/// Puts a big-endian value of a number of bytes.
void put_be(u8* p, u64 v, usize bytes) noexcept {
    for (usize i = 0; i < bytes; ++i) {
        p[i] = static_cast<u8>(v >> (8 * (bytes - 1 - i)));
    }
}

/// Makes the footer of a fixed VHD of a size (Virtual Hard Disk Image Format Specification): the cookie, the
/// sizes, the CHS geometry, the disk type 2 and the checksum.
std::array<u8, 512> vhd_footer(u64 size) {
    std::array<u8, 512> f{};
    std::copy_n("conectix", 8, f.begin());
    put_be(&f[8], 2, 4);
    put_be(&f[12], 0x00010000, 4);
    put_be(&f[16], ~u64{0}, 8);
    std::copy_n("dc  ", 4, f.begin() + 28);
    put_be(&f[32], 0x00010000, 4);
    std::copy_n("Wi2k", 4, f.begin() + 36);
    put_be(&f[40], size, 8);
    put_be(&f[48], size, 8);
    u64 total = std::min<u64>(size / 512, u64{65535} * 16 * 255);
    u64 spt = 0;
    u64 heads = 0;
    u64 cth = 0;
    if (total >= u64{65535} * 16 * 63) {
        spt = 255;
        heads = 16;
        cth = total / spt;
    } else {
        spt = 17;
        cth = total / spt;
        heads = std::max<u64>(4, (cth + 1023) / 1024);
        if (cth >= heads * 1024 || heads > 16) {
            spt = 31;
            heads = 16;
            cth = total / spt;
        }
        if (cth >= heads * 1024) {
            spt = 63;
            heads = 16;
            cth = total / spt;
        }
    }
    put_be(&f[56], cth / heads, 2);
    f[58] = static_cast<u8>(heads);
    f[59] = static_cast<u8>(spt);
    put_be(&f[60], 2, 4);
    for (usize i = 0; i < 16; ++i) {
        f[68 + i] = static_cast<u8>(0x5A + i * 7);
    }
    u32 sum = 0;
    for (const u8 b : f) {
        sum += b;
    }
    put_be(&f[64], ~sum, 4);
    return f;
}

}  // namespace

/// Writes the VHD and the folder.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: dc_ntfs_sample VHD FOLDER [--large]\n");
        return 2;
    }
    const bool large = argc > 3 && std::string(argv[3]) == "--large";
    std::vector<FatNode> nodes{
        sample("EFI/BOOT/BOOTX64.EFI", 100000, 1),
        sample("readme.txt", 150, 2),
        sample("Folder With A Long Name/data.bin", 70000, 3),
        sample("empty", 0, 4),
        sample("a.txt", 5, 5),
        sample("B.TXT", 5, 6),
        sample("Tr\xC3\xA8s long nom de fichier avec accents.txt", 10, 7),
        sample("sources/install.wim", u64{64} << 20, 9),
        sample("deep/1/2/3/4/5/6/7/8/leaf.txt", 1234, 10),
    };
    for (int i = 0; i < 2000; ++i) {
        nodes.push_back(sample("many/file number " + std::to_string(i) + ".dat", 100 + static_cast<u64>(i) * 13, 8));
    }
    if (large) {
        nodes.push_back(sample("sources/big.bin", (u64{4} << 30) + (u64{1} << 20), 11));
    }
    u64 file_bytes = 0;
    for (const auto& n : nodes) {
        file_bytes += n.size;
    }
    const u64 volume = (file_bytes + (u64{256} << 20)) / (u64{1} << 20) * (u64{1} << 20);
    const u64 disk = volume + (u64{1} << 20);
    const std::filesystem::path vhd = argv[1];
    {
        FileDrive drive(vhd, disk + 512);
        NtfsOptions options;
        options.label = "DeckCast NTFS";
        options.serial = 0x1234ABCD5678EF01ULL;
        options.hidden_sectors = 2048;
        options.formatted = DateTime{2026, 12, 13, 9, 0, 0, 0};
        auto written = write_ntfs(drive, u64{1} << 20, volume, nodes, options);
        if (!written.ok()) {
            std::fprintf(stderr, "write_ntfs: %s\n", written.error().message.c_str());
            return 1;
        }
        const MbrPartition part{0x07, true, 2048, static_cast<u32>(volume / 512)};
        auto mbr = make_mbr(std::span<const MbrPartition>(&part, 1), no_bios_boot_code(), 0x44434E54);
        if (!mbr.ok()) {
            return 1;
        }
        (void)drive.write(0, mbr.value());
        const auto footer = vhd_footer(disk);
        (void)drive.write(disk, footer);
        (void)drive.flush();
    }
    {
        const auto upcase = ntfs_upcase_table();
        std::ofstream out(std::filesystem::path(vhd).concat(".upcase"), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(upcase.data()), static_cast<std::streamsize>(upcase.size() * 2));
    }
    const std::filesystem::path folder = argv[2];
    std::vector<u8> buffer(u64{4} << 20);
    for (const auto& n : nodes) {
        const auto path = folder / std::filesystem::path(
                                       std::u8string(reinterpret_cast<const char8_t*>(n.path.data()), n.path.size()));
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        for (u64 at = 0; at < n.size; at += buffer.size()) {
            const u64 part = std::min<u64>(buffer.size(), n.size - at);
            (void)n.read(at, std::span<u8>(buffer).first(static_cast<usize>(part)));
            out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(part));
        }
    }
    std::printf("%s: %zu files, NTFS volume of %llu bytes\n", vhd.string().c_str(), nodes.size(),
                static_cast<unsigned long long>(volume));
    return 0;
}
