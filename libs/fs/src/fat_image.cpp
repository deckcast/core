// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Floppy images: the BPB values of the standard IBM PC and DMF formats (public values), a new formatted FAT12 image,
// and FatImage, which changes an image in memory with the FAT editor (fat_editor.cpp) on a memory drive.

#include <deckcast/fs/fat_image.hpp>

#include <deckcast/fs/fat32.hpp>

#include "fat_editor.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>

namespace dc::fs {

namespace {

/// The volume label attribute.
constexpr u8 kVolume = 0x08;

/// The standard formats. The values come from the public BPB tables of the IBM PC floppy formats and of DMF.
constexpr std::array<FloppyFormat, 21> kFormats{{
    {"160 KB", 40, 1, 8, 0xFE, 1, 64, 1},       {"180 KB", 40, 1, 9, 0xFC, 1, 64, 2},
    {"200 KB", 40, 1, 10, 0xF0, 2, 64, 1},      {"205 KB", 41, 1, 10, 0xF0, 2, 64, 1},
    {"320 KB", 40, 2, 8, 0xFF, 2, 112, 1},      {"360 KB", 40, 2, 9, 0xFD, 2, 112, 2},
    {"400 KB", 40, 2, 10, 0xF0, 2, 112, 2},     {"410 KB", 41, 2, 10, 0xF0, 2, 112, 2},
    {"720 KB", 80, 2, 9, 0xF9, 2, 112, 3},      {"800 KB", 80, 2, 10, 0xF0, 2, 112, 3},
    {"820 KB", 82, 2, 10, 0xF0, 2, 112, 3},     {"1.2 MB", 80, 2, 15, 0xF9, 1, 224, 7},
    {"1.44 MB", 80, 2, 18, 0xF0, 1, 224, 9},    {"1.48 MB", 82, 2, 18, 0xF0, 1, 224, 9},
    {"1.6 MB", 80, 2, 20, 0xF0, 1, 224, 10},    {"1.64 MB", 82, 2, 20, 0xF0, 1, 224, 10},
    {"DMF 1.68 MB", 80, 2, 21, 0xF0, 4, 16, 3}, {"DMF 1.68 MB (1 KB clusters)", 80, 2, 21, 0xF0, 2, 16, 5},
    {"1.68 MB", 80, 2, 21, 0xF0, 1, 224, 10},   {"1.72 MB", 82, 2, 21, 0xF0, 1, 224, 10},
    {"2.88 MB", 80, 2, 36, 0xF0, 2, 240, 9},
}};

/// The boot code at byte 3Eh: it prints the message at 7C60h with INT 10h, waits for a key with INT 16h, then
/// gives the boot to the next device with INT 18h.
constexpr std::array<u8, 34> kBootCode{
    0xFA, 0x31, 0xC0, 0x8E, 0xD8, 0x8E, 0xD0, 0xBC, 0x00, 0x7C, 0xFB, 0xBE, 0x60, 0x7C,  // set up, SI = message
    0xAC, 0x08, 0xC0, 0x74, 0x09, 0xB4, 0x0E, 0xBB, 0x07, 0x00, 0xCD, 0x10, 0xEB, 0xF2,  // print loop
    0x30, 0xE4, 0xCD, 0x16, 0xCD, 0x18,                                                  // key, next device
};
/// The message of the boot code, at byte 60h.
constexpr std::string_view kBootMessage = "Not a system disk. Press a key to start from the next device.\r\n";

/// Puts a 16-bit little-endian value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
}

/// Puts a 32-bit little-endian value.
void put32(u8* p, u32 v) noexcept {
    put16(p, v & 0xFFFF);
    put16(p + 2, v >> 16);
}

}  // namespace

/// Gives the table.
std::span<const FloppyFormat> floppy_formats() noexcept {
    return kFormats;
}

/// Compares the size with each format.
const FloppyFormat* find_floppy_format(u64 bytes) noexcept {
    const auto it =
        std::find_if(kFormats.begin(), kFormats.end(), [bytes](const FloppyFormat& f) { return f.bytes() == bytes; });
    return it == kFormats.end() ? nullptr : &*it;
}

/// Compares the name of each format with the name.
const FloppyFormat* find_floppy_format(std::string_view name) noexcept {
    const auto it =
        std::find_if(kFormats.begin(), kFormats.end(), [name](const FloppyFormat& f) { return f.name == name; });
    return it == kFormats.end() ? nullptr : &*it;
}

/// Writes the boot sector, the first FAT entries of both FATs and the label entry.
Result<std::vector<u8>> make_floppy_image(const FloppyFormat& format, const FloppyOptions& options) {
    if (format.sectors() == 0 || format.sectors_per_cluster == 0 || format.root_entries == 0 ||
        format.fat_sectors == 0 || format.root_entries % 16 != 0) {
        return fail(ErrorCode::invalid_argument, "The floppy format is not valid");
    }
    std::vector<u8> img(static_cast<usize>(format.bytes()), 0);
    u8* b = img.data();
    b[0] = 0xEB;
    b[1] = 0x3C;
    b[2] = 0x90;
    std::string oem = options.oem.substr(0, 8);
    oem.resize(8, ' ');
    std::memcpy(b + 3, oem.data(), 8);
    put16(b + 11, 512);
    b[13] = format.sectors_per_cluster;
    put16(b + 14, 1);
    b[16] = 2;
    put16(b + 17, format.root_entries);
    put16(b + 19, format.sectors());
    b[21] = format.media;
    put16(b + 22, format.fat_sectors);
    put16(b + 24, format.sectors_per_track);
    put16(b + 26, format.heads);
    put32(b + 28, 0);
    put32(b + 32, 0);
    b[36] = 0x00;
    b[38] = 0x29;
    put32(b + 39, options.volume_id);
    const auto label = detail::fat_label_field(options.label.empty() ? std::string_view("NO NAME") : options.label);
    std::memcpy(b + 43, label.data(), 11);
    std::memcpy(b + 54, "FAT12   ", 8);
    std::copy(kBootCode.begin(), kBootCode.end(), b + 0x3E);
    std::copy(kBootMessage.begin(), kBootMessage.end(), b + 0x60);
    b[510] = 0x55;
    b[511] = 0xAA;
    for (u32 f = 0; f < 2; ++f) {
        u8* fat = b + 512 + usize{f} * format.fat_sectors * 512;
        fat[0] = format.media;
        fat[1] = 0xFF;
        fat[2] = 0xFF;
    }
    if (!options.label.empty()) {
        u8* root = b + 512 + usize{2} * format.fat_sectors * 512;
        std::memcpy(root, label.data(), 11);
        root[11] = kVolume;
    }
    return img;
}

/// Puts the bytes in a memory drive and opens the editor on it.
Result<FatImage> FatImage::open(std::vector<u8> bytes) {
    if (bytes.size() < 512 || bytes.size() % 512 != 0) {
        return fail(ErrorCode::parse, "The image is too small for a FAT volume, or not whole sectors");
    }
    FatImage img;
    img.drive_ = std::make_unique<MemoryDrive>(bytes.size());
    img.drive_->bytes() = std::move(bytes);
    auto editor = detail::FatEditor::open(*img.drive_, 0, img.drive_->size());
    if (!editor.ok()) {
        return editor.error();
    }
    img.editor_ = std::move(editor).value();
    return img;
}

/// Makes an empty image.
FatImage::FatImage() = default;
/// Moves the drive and the editor.
FatImage::FatImage(FatImage&&) noexcept = default;
/// Moves the drive and the editor.
FatImage& FatImage::operator=(FatImage&&) noexcept = default;
/// Frees the editor before the drive.
FatImage::~FatImage() = default;

/// Gives the bytes of the memory drive.
const std::vector<u8>& FatImage::bytes() const noexcept {
    return drive_->bytes();
}

/// Moves the bytes out of the memory drive.
std::vector<u8> FatImage::take() noexcept {
    return std::move(drive_->bytes());
}

/// Asks the editor for the FAT width.
bool FatImage::fat12() const noexcept {
    return editor_->fat_bits() == 12;
}

/// Asks the editor for the free space.
u64 FatImage::free_bytes() const {
    return editor_->free_bytes();
}

/// Adds the file through the editor.
Result<void> FatImage::add_file(std::string_view path, std::span<const u8> data, const DateTime& modified,
                                bool replace) {
    AddFileOptions options;
    options.modified = modified;
    options.replace = replace;
    return editor_->add_file(path, data, options);
}

/// Makes the folder through the editor.
Result<void> FatImage::make_folder(std::string_view path, const DateTime& modified, bool parents) {
    return editor_->make_folder(path, modified, parents);
}

/// Deletes through the editor.
Result<void> FatImage::remove(std::string_view path) {
    return editor_->remove(path);
}

/// Renames through the editor.
Result<void> FatImage::rename(std::string_view path, std::string_view new_name) {
    return editor_->rename(path, new_name);
}

/// Sets the label through the editor.
Result<void> FatImage::set_label(std::string_view label) {
    return editor_->set_label(label);
}

/// Sets the boot code through the editor.
Result<void> FatImage::set_boot_sector(std::span<const u8> sector) {
    return editor_->set_boot_sector(sector);
}

}  // namespace dc::fs
