// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/akai.hpp"

#include "deckcast/fs/extent_read.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace dc::fs {
namespace {

/// The directory entries and the bytes of one entry. An S900 or S1000 disk has the directory at byte 0, with 64
/// entries. An S3000 disk has it after the FAT, at byte 1400h, with 512 entries.
constexpr usize kEntries = 64;
constexpr usize kS3000Entries = 512;
constexpr usize kS3000DirAt = 0x1400;
constexpr usize kEntryBytes = 24;
/// The system blocks (marked 4000h in the FAT) of an S1000 disk and of an S3000 disk, and the first data block of an
/// S900 disk.
constexpr u32 kS1000SystemBlocks = 5;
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
/// The characters of the S1000 code, from code 0.
constexpr std::string_view kAkaiCode = "0123456789 ABCDEFGHIJKLMNOPQRSTUVWXYZ#+-.";

/// Reads a 16-bit value, least significant byte first.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Tells if the type is a known file type of the family. An S3000 type can have bit 7 set.
bool known_type(AkaiFamily family, u8 type) noexcept {
    constexpr std::string_view kS900 = "SPOD";
    constexpr std::string_view kS1000 = "spdqxtm";
    if (family == AkaiFamily::s900) {
        return kS900.find(static_cast<char>(type)) != std::string_view::npos;
    }
    if (family == AkaiFamily::s3000) {
        type = static_cast<u8>(type & ~kS3000TypeBit);
    }
    return type != 0 && kS1000.find(static_cast<char>(type)) != std::string_view::npos;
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
    std::string name;
    for (const u8 c : code) {
        name += c < kAkaiCode.size() ? kAkaiCode[c] : '_';
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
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
    u32 first_data = kS1000SystemBlocks;
    if (system == kS1000SystemBlocks) {
        volume.info_.family = AkaiFamily::s1000;
    } else if (system == kS3000SystemBlocks) {
        volume.info_.family = AkaiFamily::s3000;
        dir_at = kS3000DirAt;
        entries = kS3000Entries;
        first_data = kS3000SystemBlocks;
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
        e.id = volume.files_.size() + 1;
        volume.files_.push_back(std::move(e));
        volume.types_.push_back(type);
    }
    if (volume.files_.empty()) {
        return fail(ErrorCode::parse, "The Akai directory has no file");
    }
    return volume;
}

/// Gives the files of the root.
Result<std::vector<Entry>> AkaiVolume::list(const Entry& folder) {
    if (!folder.folder || folder.id != 0) {
        return fail(ErrorCode::invalid_argument, "An Akai floppy has only its root folder");
    }
    return files_;
}

/// Copies the bytes from the extents.
Result<usize> AkaiVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    return read_byte_extents(*source_, file, offset, out);
}

/// Gives the type of the file with Entry::id.
Result<u8> AkaiVolume::file_type(const Entry& entry) const {
    if (entry.id == 0 || entry.id > types_.size()) {
        return fail(ErrorCode::not_found, "The entry is not on this Akai disk");
    }
    return types_[static_cast<usize>(entry.id - 1)];
}

/// Compares the names without case.
bool AkaiVolume::names_match(std::string_view entry_name, std::string_view path_part) const {
    return entry_name.size() == path_part.size() &&
           std::equal(entry_name.begin(), entry_name.end(), path_part.begin(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           });
}

}  // namespace dc::fs
