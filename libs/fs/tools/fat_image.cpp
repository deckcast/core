// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_fat_image: writes a drive image with an MBR and one FAT32 partition (write_fat32()) that holds files in
// its root folder. With --bios, the MBR and the volume get the BIOS boot code that starts \BOOTMGR. CI boots
// the image in QEMU (tools/bios_boot_check.py) to check the boot code.
//
// Usage: dc_fat_image IMAGE MIB [--bios] FILE...
//   IMAGE  the image file to write.
//   MIB    the size of the image in MiB (40 or more). The partition starts at 1 MiB.
//   FILE   a file to put in the root folder, with the same name.

#include <deckcast/fs/fat32.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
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

/// Makes a node for a file of the host, in the root folder.
FatNode host_file(const std::filesystem::path& path) {
    FatNode n;
    n.path = path.filename().string();
    n.size = std::filesystem::file_size(path);
    n.modified = DateTime{2026, 12, 13, 12, 0, 0, 0};
    auto stream = std::make_shared<std::ifstream>(path, std::ios::binary);
    n.read = [stream](u64 offset, std::span<u8> out) -> Result<void> {
        stream->clear();
        stream->seekg(static_cast<std::streamoff>(offset));
        stream->read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        return *stream ? Result<void>{} : fail(ErrorCode::io, "Cannot read a file");
    };
    return n;
}

}  // namespace

/// Writes the image of the command line.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs("Usage: dc_fat_image IMAGE MIB [--bios] FILE...\n", stderr);
        return 2;
    }
    const u64 bytes = std::strtoull(argv[2], nullptr, 10) << 20U;
    bool bios = false;
    std::vector<FatNode> nodes;
    for (int i = 3; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--bios") {
            bios = true;
        } else {
            nodes.push_back(host_file(arg));
        }
    }

    constexpr u64 kFirst = 2048;
    FileDrive drive(argv[1], bytes);
    Fat32Options options;
    options.label = "DECKCAST";
    options.volume_id = 0x44430001;
    options.hidden_sectors = static_cast<u32>(kFirst);
    options.bios_boot = bios;
    auto fat = write_fat32(drive, kFirst * 512, bytes - kFirst * 512, nodes, options);
    if (!fat.ok()) {
        std::fprintf(stderr, "%s\n", fat.error().message.c_str());
        return 1;
    }
    const MbrPartition part{0x0C, true, static_cast<u32>(kFirst), static_cast<u32>(bytes / 512 - kFirst)};
    auto mbr =
        make_mbr(std::span<const MbrPartition>(&part, 1), bios ? bios_mbr_code() : no_bios_boot_code(), 0x44430001);
    if (!mbr.ok()) {
        std::fprintf(stderr, "%s\n", mbr.error().message.c_str());
        return 1;
    }
    if (auto w = drive.write(0, mbr.value()); !w.ok()) {
        std::fprintf(stderr, "%s\n", w.error().message.c_str());
        return 1;
    }
    (void)drive.flush();
    return 0;
}
