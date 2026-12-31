// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/akai.hpp"

#include "deckcast/fs/extent_read.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"

#include <deckcast/formats/akai_text.hpp>

#include <algorithm>
#include <array>

namespace dc::fs {

using detail::le16;
using detail::put_le;
using detail::put_le16;
using detail::same_name_ascii;

namespace {

/// The directory entries and the bytes of one entry. An S900 or S1000 disk has the directory at byte 0, with 64
/// entries. An S3000 disk has it after the FAT, at byte 1400h, with 512 entries.
constexpr usize kEntries = 64;
constexpr usize kS3000Entries = 512;
constexpr usize kS3000DirAt = 0x1400;
constexpr usize kEntryBytes = 24;
/// The system blocks (marked 4000h in the FAT) of an S1000 disk of double and of high density, and of an S3000 disk,
/// and the first data block of an S900 disk.
constexpr u32 kS1000DoubleDensitySystem = 4;
constexpr u32 kS1000HighDensitySystem = 5;
constexpr u32 kS3000SystemBlocks = 17;
constexpr u32 kS900FirstBlock = 4;
/// The bit that the S3000 sets in its file types.
constexpr u8 kS3000TypeBit = 0x80;
/// The byte offset of the file allocation table.
constexpr usize kFatAt = 0x600;
/// The end marks of a file and the mark of a system block.
constexpr u16 kS900End = 0x8000;
constexpr u16 kS1000End = 0xC000;
constexpr u16 kS1000System = 0x4000;
/// The blocks of a double density and a high density floppy.
constexpr u64 kDoubleDensityBlocks = 800;
constexpr u64 kHighDensityBlocks = 1600;

/// Tells if the type is a known file type of the family. An S3000 type can have bit 7 set.
bool known_type(AkaiFamily family, u8 type) noexcept {
    constexpr std::string_view kS900 = "SPODF";
    constexpr std::string_view kS1000 = "spdqxtmc";
    if (family == AkaiFamily::s900) {
        return kS900.find(static_cast<char>(type)) != std::string_view::npos;
    }
    if (family == AkaiFamily::s3000) {
        type = static_cast<u8>(type & ~kS3000TypeBit);
    }
    return type != 0 && kS1000.find(static_cast<char>(type)) != std::string_view::npos;
}

/// Gives the system blocks of an S1000 disk.
u32 s1000_system_blocks(bool high_density) noexcept {
    return high_density ? kS1000HighDensitySystem : kS1000DoubleDensitySystem;
}

/// Counts the blocks at the start of the FAT that are marked as system blocks.
u32 system_blocks(const std::vector<u8>& head) noexcept {
    u32 n = 0;
    while (kFatAt + usize{n} * 2 + 2 <= head.size() && le16(&head[kFatAt + usize{n} * 2]) == kS1000System) {
        ++n;
    }
    return n;
}

/// Gives the S900 name: up to 10 ASCII characters, without the spaces and zeros at the end. A byte that is not
/// printable gives "_".
std::string s900_name(const u8* p) {
    std::string name;
    for (usize i = 0; i < 10; ++i) {
        const u8 c = p[i];
        name += c >= 0x20 && c < 0x7F && c != '/' ? static_cast<char>(c) : (c == 0 ? ' ' : '_');
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return name;
}

/// Reads the system blocks: the directory and the FAT (5 blocks), or the FAT and the directory of an S3000 disk (17
/// blocks).
Result<std::vector<u8>> read_head(BlockSource& source) {
    std::vector<u8> head(kS3000SystemBlocks * kAkaiBlockBytes);
    if (auto r = source.read_bytes(0, head); !r.ok()) {
        return r.error();
    }
    return head;
}

/// Gives the size of the source in Akai blocks.
u64 akai_blocks(const BlockSource& source) noexcept {
    return source.block_count() * source.block_size() / kAkaiBlockBytes;
}

}  // namespace

/// Maps each code to its character.
std::string akai_name(std::span<const u8> code) {
    std::string name = formats::akai_text(code);
    name.erase(name.find_last_not_of(' ') + 1);
    return name.empty() ? std::string("_") : name;
}

/// Checks the size, then opens the disk and asks for one file.
bool has_akai(BlockSource& source) {
    const u64 blocks = akai_blocks(source);
    if (blocks != kDoubleDensityBlocks && blocks != kHighDensityBlocks) {
        return false;
    }
    // open_akai fails for a directory without a file.
    return open_akai(source).ok();
}

/// Finds the family from the FAT, then reads each directory entry and the chain of its blocks.
Result<AkaiVolume> open_akai(BlockSource& source) {
    const u64 blocks = akai_blocks(source);
    if (blocks != kDoubleDensityBlocks && blocks != kHighDensityBlocks) {
        return fail(ErrorCode::parse, "The source does not have the size of an Akai floppy");
    }
    auto head = read_head(source);
    if (!head.ok()) {
        return head.error();
    }
    const auto& h = head.value();
    AkaiVolume volume(source);
    volume.info_.blocks = static_cast<u32>(blocks);
    const u32 system = system_blocks(h);
    usize dir_at = 0;
    usize entries = kEntries;
    u32 first_data = system;
    if (system == s1000_system_blocks(blocks == kHighDensityBlocks) || system == kS1000HighDensitySystem) {
        volume.info_.family = AkaiFamily::s1000;
    } else if (system == kS3000SystemBlocks) {
        volume.info_.family = AkaiFamily::s3000;
        dir_at = kS3000DirAt;
        entries = kS3000Entries;
    } else if (system == 0 && le16(&h[kFatAt]) == 0) {
        volume.info_.family = AkaiFamily::s900;
        first_data = kS900FirstBlock;
    } else {
        return fail(ErrorCode::parse, "The FAT does not start as on an Akai floppy");
    }
    const bool s1000 = volume.info_.family != AkaiFamily::s900;
    const u16 end_mark = s1000 ? kS1000End : kS900End;
    /// Gives the FAT entry of a block, or the end mark for a block outside the table.
    const auto fat = [&](u32 block) -> u16 {
        const usize at = kFatAt + usize{block} * 2;
        return at + 2 <= h.size() ? le16(&h[at]) : end_mark;
    };
    volume.root_.name = "/";
    volume.root_.folder = true;
    volume.root_.id = 0;
    for (usize i = 0; i < entries; ++i) {
        const u8* p = h.data() + dir_at + i * kEntryBytes;
        const u8 type = p[16];
        if (type == 0 || !known_type(volume.info_.family, type)) {
            continue;
        }
        Entry e;
        e.name = s1000 ? akai_name(std::span<const u8>(p, 12)) : s900_name(p);
        e.size = p[17] | (u32{p[18]} << 8U) | (u32{p[19]} << 16U);
        // Follow the chain until the size is complete.
        u32 block = le16(p + 20);
        u64 have = 0;
        bool good = true;
        while (have < e.size) {
            if (block < first_data || block >= blocks) {
                good = false;
                break;
            }
            const u64 at = u64{block} * kAkaiBlockBytes;
            if (!e.extents.empty() && e.extents.back().block + e.extents.back().length == at) {
                e.extents.back().length += kAkaiBlockBytes;
            } else {
                e.extents.push_back({at, kAkaiBlockBytes});
            }
            have += kAkaiBlockBytes;
            const u16 next = fat(block);
            if (have < e.size && (next == end_mark || next == 0 || next == kS1000System)) {
                good = false;
                break;
            }
            block = next;
        }
        if (!good) {
            continue;  // A damaged entry does not hide the others.
        }
        e.id = volume.records_.size() + 1;
        volume.records_.push_back({std::move(e), type, {}});
    }
    if (volume.records_.empty()) {
        return fail(ErrorCode::parse, "The Akai directory has no file");
    }
    return volume;
}

/// Gives the files of the root.
Result<std::vector<Entry>> AkaiVolume::list(const Entry& folder) {
    if (!folder.folder || folder.id != 0) {
        return fail(ErrorCode::invalid_argument, "An Akai floppy has only its root folder");
    }
    return all_entries();
}

namespace {

/// What is different between the families for a new disk.
struct AkaiLayout {
    u32 system;                     ///< The system blocks.
    usize dir_at;                   ///< The byte offset of the directory.
    usize entries;                  ///< The entries of the directory.
    u16 end_mark;                   ///< The FAT value of the last block of a file.
    std::span<const u8> label_end;  ///< The bytes after the label, or none for a disk without a label.
    std::array<u8, 2> version;      ///< Bytes 22 and 23 of an entry: the version of the system.
};

/// The bytes after the label: the version of the system, then settings that all the disks of the study share.
constexpr std::array<u8, 8> kS1000LabelEnd{0x00, 0x00, 0x28, 0x04, 0x00, 0x01, 0x01, 0x00};
constexpr std::array<u8, 14> kS3000LabelEnd{0x00, 0x00, 0x32, 0x0B, 0x00, 0x01, 0x01,
                                            0x00, 0x00, 0x00, 0x32, 0x09, 0x0C, 0xFF};

/// Gives the layout of a family.
AkaiLayout layout_of(AkaiFamily family, bool high_density) noexcept {
    switch (family) {
        case AkaiFamily::s1000:
            return {s1000_system_blocks(high_density), 0, kEntries, kS1000End, kS1000LabelEnd, {0x28, 0x04}};
        case AkaiFamily::s3000:
            return {kS3000SystemBlocks, kS3000DirAt, kS3000Entries, kS1000End, kS3000LabelEnd, {0x32, 0x0B}};
        case AkaiFamily::s900: break;
    }
    return {kS900FirstBlock, 0, kEntries, kS900End, {}, {0, 0}};
}

/// Writes the directory entry of a file without its first block.
void put_entry(u8* p, const AkaiNewFile& file, AkaiFamily family, const AkaiLayout& layout) {
    if (family == AkaiFamily::s900) {
        const std::string name = formats::akai_ascii_name(file.name);
        std::copy(name.begin(), name.end(), p);
    } else {
        const auto name = formats::akai_code(file.name);
        std::copy(name.begin(), name.end(), p);
    }
    if (family == AkaiFamily::s1000) {
        std::fill_n(p + 12, 4, u8{' '});
    }
    p[16] = file.type;
    put_le(p + 17, file.data.size(), 3);
    std::copy(layout.version.begin(), layout.version.end(), p + 22);
}

}  // namespace

/// Writes the FAT marks and the label, then each file with its entry and its chain.
Result<std::vector<u8>> make_akai_image(AkaiFamily family, bool high_density, std::span<const AkaiNewFile> files,
                                        std::string_view label) {
    const AkaiLayout layout = layout_of(family, high_density);
    if (files.size() > layout.entries) {
        return fail(ErrorCode::invalid_argument,
                    "An Akai disk of this kind has at most " + std::to_string(layout.entries) + " files");
    }
    const usize blocks = static_cast<usize>(high_density ? kHighDensityBlocks : kDoubleDensityBlocks);
    std::vector<u8> image(blocks * kAkaiBlockBytes, 0);
    /// Writes the FAT entry of a block.
    const auto set_fat = [&image](usize block, u32 value) { put_le16(&image[kFatAt + block * 2], value); };
    if (!layout.label_end.empty()) {
        for (usize b = 0; b < layout.system; ++b) {
            set_fat(b, kS1000System);
        }
        const auto name = formats::akai_code(label.empty() ? std::string_view("NOT NAMED") : label);
        u8* p = &image[kFatAt + blocks * 2];
        std::copy(layout.label_end.begin(), layout.label_end.end(), std::copy(name.begin(), name.end(), p));
    }
    usize next = layout.system;
    u8* const directory = &image[layout.dir_at];
    for (usize i = 0; i < files.size(); ++i) {
        const auto& file = files[i];
        const usize count = (file.data.size() + kAkaiBlockBytes - 1) / kAkaiBlockBytes;
        if (!known_type(family, file.type) || file.data.empty()) {
            return fail(ErrorCode::invalid_argument, "The file \"" + file.name + "\" cannot be on this Akai disk");
        }
        if (count > blocks - next) {
            return fail(ErrorCode::invalid_argument, "The files do not fit on the disk");
        }
        u8* entry = directory + i * kEntryBytes;
        put_entry(entry, file, family, layout);
        for (usize k = 0; k < i; ++k) {
            const u8* other = directory + k * kEntryBytes;
            if (other[16] == file.type && std::equal(other, other + 12, entry)) {
                return fail(ErrorCode::invalid_argument,
                            "Two files have the name \"" + file.name + "\" on the Akai disk");
            }
        }
        put_le16(entry + 20, static_cast<u32>(next));
        std::copy(file.data.begin(), file.data.end(),
                  image.begin() + static_cast<std::ptrdiff_t>(next * kAkaiBlockBytes));
        for (usize k = 0; k + 1 < count; ++k) {
            set_fat(next + k, static_cast<u32>(next + k + 1));
        }
        next += count;
        set_fat(next - 1, layout.end_mark);
    }
    return image;
}

}  // namespace dc::fs
