// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_ntfs_sample: writes a fixed VHD file with an MBR and an NTFS volume of sample files (write_ntfs()), then
// changes the volume with the NTFS VolumeWriter (adds, renames, replaces and deletes files and folders), and writes
// the same files in a folder. CI on Windows attaches the VHD, runs chkdsk on the volume and compares the files, so
// Windows itself checks the NTFS writer and the NTFS editor.
//
// Usage: dc_ntfs_sample VHD FOLDER [--large | --small]
//   --large adds a file of 4 GiB + 1 MiB. --small makes a volume of less than 100 MiB, for a test with many copies.
// The tool also writes the $UpCase table of the volume to VHD.upcase (65,536 little-endian 16-bit values).

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/file_drive.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_writer.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace dc;
using namespace dc::fs;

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

/// The files of the volume after the changes, by path.
using Files = std::map<std::string, FatNode>;

/// Adds a file to the volume and to the list.
bool add(VolumeWriter& w, Files& files, FatNode node, bool replace = false) {
    AddFileOptions options;
    options.modified = node.modified;
    options.replace = replace;
    if (auto r = w.add_file(node.path, node.size, node.read, options); !r.ok()) {
        std::fprintf(stderr, "add_file %s: %s\n", node.path.c_str(), r.error().message.c_str());
        return false;
    }
    files[node.path] = std::move(node);
    return true;
}

/// Gives the files of the list a new start of their paths: the files of a renamed or deleted folder.
void move_paths(Files& files, const std::string& from, const std::string& to, bool drop) {
    Files out;
    for (auto& [path, node] : files) {
        if (path == from || path.starts_with(from + "/")) {
            if (drop) {
                continue;
            }
            node.path = to + path.substr(from.size());
            out[node.path] = std::move(node);
        } else {
            out[path] = std::move(node);
        }
    }
    files = std::move(out);
}

/// Changes the volume with the VolumeWriter: 300 new files in the large folder (the $MFT and the index grow), a new
/// folder tree, a rename of a file and of a folder, a replaced file and deletes of files and of a folder tree.
bool edit(RawDrive& drive, u64 offset, u64 bytes, Files& files) {
    auto writer = open_volume_writer(drive, offset, bytes);
    if (!writer.ok()) {
        std::fprintf(stderr, "open_volume_writer: %s\n", writer.error().message.c_str());
        return false;
    }
    VolumeWriter& w = *writer.value();
    for (int i = 0; i < 300; ++i) {
        if (!add(w, files,
                 sample("many/added by the editor " + std::to_string(i) + ".dat", 50 + static_cast<u64>(i) * 37, 12))) {
            return false;
        }
    }
    if (auto r = w.make_folder("New folder/inner", DateTime{2026, 12, 14, 8, 0, 0, 0}, true); !r.ok()) {
        std::fprintf(stderr, "make_folder: %s\n", r.error().message.c_str());
        return false;
    }
    if (!add(w, files, sample("New folder/inner/song.flac", u64{3} << 20, 13)) ||
        !add(w, files, sample("New folder/tiny.txt", 20, 14)) || !add(w, files, sample("a.txt", 3000, 15), true)) {
        return false;
    }
    const auto check = [](const Result<void>& r, const char* what) {
        if (!r.ok()) {
            std::fprintf(stderr, "%s: %s\n", what, r.error().message.c_str());
        }
        return r.ok();
    };
    if (!check(w.rename("readme.txt", "Read me.txt"), "rename readme.txt") ||
        !check(w.rename("deep/1", "one"), "rename deep/1") ||
        !check(w.remove("many/file number 7.dat"), "remove a file") ||
        !check(w.remove("many/file number 1500.dat"), "remove a file") || !check(w.remove("EFI"), "remove EFI") ||
        !check(w.flush(), "flush")) {
        return false;
    }
    move_paths(files, "readme.txt", "Read me.txt", false);
    move_paths(files, "deep/1", "deep/one", false);
    move_paths(files, "many/file number 7.dat", "", true);
    move_paths(files, "many/file number 1500.dat", "", true);
    move_paths(files, "EFI", "", true);
    return true;
}

}  // namespace

/// Writes the VHD, changes it and writes the folder.
int main(int argc, char** argv) {
    if (argc == 4 && std::string(argv[1]) == "--chkdsk") {
        // The Windows CI job checks check_removable_volume() on the attached VHD: dc_ntfs_sample --chkdsk DISK OFFSET.
        auto report = check_removable_volume(argv[2], std::stoull(argv[3]));
        if (!report.ok()) {
            std::fprintf(stderr, "check_removable_volume: %s\n", report.error().message.c_str());
            return 1;
        }
        std::printf("%s\nchkdsk %s exit code %d\n", report.value().output.c_str(), report.value().volume.c_str(),
                    report.value().exit_code);
        return report.value().repaired() ? 0 : 1;
    }
    if (argc < 3) {
        std::fprintf(stderr,
                     "Usage: dc_ntfs_sample VHD FOLDER [--large | --small] | dc_ntfs_sample --chkdsk DISK OFFSET\n");
        return 2;
    }
    const std::string size = argc > 3 ? argv[3] : "";
    const bool large = size == "--large";
    const bool small = size == "--small";
    std::vector<FatNode> nodes{
        sample("EFI/BOOT/BOOTX64.EFI", 100000, 1),
        sample("readme.txt", 150, 2),
        sample("Folder With A Long Name/data.bin", 70000, 3),
        sample("empty", 0, 4),
        sample("a.txt", 5, 5),
        sample("B.TXT", 5, 6),
        sample("Tr\xC3\xA8s long nom de fichier avec accents.txt", 10, 7),
        sample("sources/install.wim", small ? u64{1} << 20 : u64{64} << 20, 9),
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
    const u64 volume = (file_bytes + (small ? u64{32} << 20 : u64{256} << 20)) / (u64{1} << 20) * (u64{1} << 20);
    const u64 disk = volume + (u64{1} << 20);
    const std::filesystem::path vhd = argv[1];
    {
        auto created = FileDrive::create(vhd, disk + 512);
        if (!created.ok()) {
            std::fprintf(stderr, "%s\n", created.error().message.c_str());
            return 1;
        }
        FileDrive& drive = *created.value();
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
        Files files;
        for (const auto& n : nodes) {
            files[n.path] = n;
        }
        if (!edit(drive, u64{1} << 20, volume, files)) {
            return 1;
        }
        nodes.clear();
        for (auto& [path, node] : files) {
            nodes.push_back(std::move(node));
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
