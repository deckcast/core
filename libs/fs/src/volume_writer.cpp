// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/volume_writer.hpp>

#include "exfat_editor.hpp"
#include "fat_editor.hpp"
#include "ntfs_editor.hpp"

#include <algorithm>
#include <cstring>

namespace dc::fs {

namespace {

/// The kinds of volume that a writer knows, from the boot sector.
enum class Kind { none, fat, exfat, ntfs };

/// Finds the kind of a volume from its boot sector: the OEM name of exFAT and NTFS, else a FAT BPB.
Kind kind_of(std::span<const u8> boot) {
    if (boot.size() < 512 || boot[510] != 0x55 || boot[511] != 0xAA) {
        return Kind::none;
    }
    if (std::memcmp(&boot[3], "EXFAT   ", 8) == 0) {
        return Kind::exfat;
    }
    if (std::memcmp(&boot[3], "NTFS    ", 8) == 0) {
        return Kind::ntfs;
    }
    const u32 sector = u32{boot[11]} | (u32{boot[12]} << 8U);
    const u32 cluster = boot[13];
    if (sector >= 512 && sector <= 4096 && (sector & (sector - 1)) == 0 && cluster != 0 &&
        (cluster & (cluster - 1)) == 0 && boot[16] != 0) {
        return Kind::fat;
    }
    return Kind::none;
}

/// Reads the first sector of the volume (512 bytes or more).
Result<std::vector<u8>> read_boot(RawDrive& drive, u64 offset) {
    std::vector<u8> boot(std::max<u32>(drive.sector_size(), 512));
    if (auto r = drive.read(offset, boot); !r.ok()) {
        return r.error();
    }
    return boot;
}

/// Opens an editor and gives it as a VolumeWriter.
template <class Editor>
Result<std::unique_ptr<VolumeWriter>> open_as(RawDrive& drive, u64 offset, u64 bytes) {
    auto e = Editor::open(drive, offset, bytes);
    if (!e.ok()) {
        return e.error();
    }
    return std::unique_ptr<VolumeWriter>(std::move(e).value());
}

}  // namespace

/// Gives the data from memory to the writer.
Result<void> VolumeWriter::add_file(std::string_view path, std::span<const u8> data, const AddFileOptions& options) {
    return add_file(
        path, data.size(),
        [data](u64 offset, std::span<u8> out) -> Result<void> {
            std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return {};
        },
        options);
}

/// Reads the boot sector and opens the editor of its kind.
Result<std::unique_ptr<VolumeWriter>> open_volume_writer(RawDrive& drive, u64 offset, u64 bytes) {
    auto boot = read_boot(drive, offset);
    if (!boot.ok()) {
        return boot.error();
    }
    switch (kind_of(boot.value())) {
        case Kind::fat: return open_as<detail::FatEditor>(drive, offset, bytes);
        case Kind::exfat: return open_as<detail::ExfatEditor>(drive, offset, bytes);
        case Kind::ntfs: return open_as<detail::NtfsEditor>(drive, offset, bytes);
        default:
            return fail(ErrorCode::unsupported, "Dub can write only to FAT12, FAT16, FAT32, exFAT and NTFS volumes");
    }
}

/// Reads the boot sector; only NTFS has a check before writes.
Result<bool> volume_needs_check(RawDrive& drive, u64 offset, u64 bytes) {
    auto boot = read_boot(drive, offset);
    if (!boot.ok()) {
        return boot.error();
    }
    if (kind_of(boot.value()) != Kind::ntfs) {
        return false;
    }
    auto clean = detail::NtfsEditor::clean(drive, offset, bytes);
    if (!clean.ok()) {
        return clean.error();
    }
    return !clean.value();
}

/// Reads the boot sector only.
bool can_write_volume(RawDrive& drive, u64 offset) {
    auto boot = read_boot(drive, offset);
    return boot.ok() && kind_of(boot.value()) != Kind::none;
}

}  // namespace dc::fs
