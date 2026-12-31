// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/nintendo_disc.hpp>

#include "disc_text.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace dc::fs {

using detail::be24;
using detail::be32;

namespace {

/// The bytes of the disc header ("boot.bin").
constexpr usize kHeaderBytes = 0x440;
/// The bytes of the second header ("bi2.bin"), which follows the first.
constexpr u64 kSecondHeaderBytes = 0x2000;
/// The place of the apploader.
constexpr u64 kApploader = 0x2440;
/// The bytes of the header of the apploader.
constexpr usize kApploaderHead = 0x20;
/// The magic number of a Wii disc, at byte 18h.
constexpr u32 kWiiMagic = 0x5D1C9EA3;
/// The magic number of a GameCube disc, at byte 1Ch.
constexpr u32 kGameCubeMagic = 0xC2339F3D;
/// The place of the magic number at the end of the system area of a full Wii disc.
constexpr u64 kWiiSystemMagicAt = 0x4FFFC;
/// The magic number at the end of the system area of a full Wii disc.
constexpr u32 kWiiSystemMagic = 0xC3F81A8E;
/// The bytes of an entry of the file table.
constexpr usize kFstEntry = 12;
/// The largest file table that the reader takes.
constexpr u64 kMaxFst = 64U << 20U;
/// The bytes of the header of a DOL program, and its number of sections.
constexpr usize kDolHeader = 0x100;
constexpr usize kDolSections = 18;

using Header = std::array<u8, kHeaderBytes>;

/// Gives the size of a source in bytes.
u64 bytes_of(BlockSource& source) {
    return source.block_count() * source.block_size();
}

/// Reads the facts of a header, or gives nothing when it has no magic number.
std::optional<NintendoDiscInfo> parse_header(const Header& h) {
    NintendoDiscInfo info;
    if (be32(&h[0x18]) == kWiiMagic) {
        info.kind = NintendoDiscKind::wii;
    } else if (be32(&h[0x1C]) != kGameCubeMagic) {
        return std::nullopt;
    }
    info.game_id = detail::field_text({h.data(), 6});
    info.disc_number = h[6];
    info.version = h[7];
    info.title = detail::field_text({&h[0x20], 0x60});
    return info;
}

/// Gives the size of a DOL program from its header: the end of the last of its 18 sections. The header has the offsets
/// of the sections at byte 0 and their sizes at byte 90h.
u64 dol_bytes(const std::array<u8, kDolHeader>& h) {
    u64 end = kDolHeader;
    for (usize i = 0; i < kDolSections; ++i) {
        const u32 size = be32(&h[0x90 + i * 4]);
        if (size != 0) {
            end = std::max(end, u64{be32(&h[i * 4])} + size);
        }
    }
    return end;
}

}  // namespace

/// Adds the record when all its bytes are in the source.
void NintendoVolume::add_file(u64 folder, std::string name, u64 offset, u64 bytes) {
    const u64 size = bytes_of(*source_);
    if (offset > size || bytes > size - offset) {
        info_.damaged = true;
        return;
    }
    Record rec;
    rec.entry.name = std::move(name);
    rec.entry.size = bytes;
    rec.entry.extents.push_back({offset, bytes});
    add_record(folder, std::move(rec));
}

/// Adds a record without extents.
u64 NintendoVolume::add_folder(u64 parent, std::string name) {
    Record rec;
    rec.entry.name = std::move(name);
    rec.entry.folder = true;
    return add_record(parent, std::move(rec));
}

/// Reads the sizes of the apploader and the program from their own headers.
Result<void> NintendoVolume::add_system_files(u64 dol_offset, u64 fst_offset, u64 fst_bytes) {
    const u64 sys = add_folder(0, "sys");
    add_file(sys, "boot.bin", 0, kHeaderBytes);
    add_file(sys, "bi2.bin", kHeaderBytes, kSecondHeaderBytes);
    std::array<u8, kApploaderHead> apploader{};
    if (auto r = source_->read_bytes(kApploader, apploader); !r.ok()) {
        return r.error();
    }
    // The code and the trailer follow the header.
    add_file(sys, "apploader.img", kApploader,
             kApploaderHead + u64{be32(&apploader[0x14])} + u64{be32(&apploader[0x18])});
    if (dol_offset != 0 && dol_offset + kDolHeader <= bytes_of(*source_)) {
        std::array<u8, kDolHeader> dol{};
        if (auto r = source_->read_bytes(dol_offset, dol); !r.ok()) {
            return r.error();
        }
        add_file(sys, "main.dol", dol_offset, dol_bytes(dol));
    }
    add_file(sys, "fst.bin", fst_offset, fst_bytes);
    return {};
}

/// Reads the entries in order. A stack keeps the open folders, each with the number of the entry after its contents.
Result<void> NintendoVolume::read_file_table(u64 offset, u64 bytes, u32 offset_shift, u64 folder) {
    std::vector<u8> table(static_cast<usize>(bytes));
    if (auto r = source_->read_bytes(offset, table); !r.ok()) {
        return r.error();
    }
    const u64 count = be32(&table[8]);
    if (table[0] != 1 || count == 0 || count > bytes / kFstEntry) {
        return fail(ErrorCode::parse, "The file table of the disc is damaged");
    }
    const usize names = static_cast<usize>(count) * kFstEntry;
    struct Open {
        u64 id;   ///< The ID of the folder.
        u64 end;  ///< The number of the entry after its contents.
    };
    std::vector<Open> open{{folder, count}};
    for (u64 i = 1; i < count; ++i) {
        while (i >= open.back().end) {
            open.pop_back();
        }
        const u8* p = &table[static_cast<usize>(i) * kFstEntry];
        const usize name_at = names + be24(p + 1);
        if (name_at >= table.size()) {
            info_.damaged = true;
            continue;
        }
        std::string name = detail::file_name_text(std::span<const u8>(table).subspan(name_at));
        if (p[0] == 0) {
            add_file(open.back().id, std::move(name), u64{be32(p + 4)} << offset_shift, be32(p + 8));
            continue;
        }
        // The contents of a folder end at or before the end of its parent. The root stays open to the last entry.
        const u64 end = be32(p + 8);
        if (end <= i || end > open.back().end) {
            info_.damaged = true;
            continue;
        }
        open.push_back({add_folder(open.back().id, std::move(name)), end});
    }
    return {};
}

/// Reads the header at the start of the source.
std::optional<NintendoDiscInfo> read_nintendo_header(BlockSource& source) {
    Header header{};
    if (bytes_of(source) < header.size() || !source.read_bytes(0, header).ok()) {
        return std::nullopt;
    }
    return parse_header(header);
}

/// The magic number at the end of the system area tells a full disc from the data of a partition.
bool has_wii_partitions(BlockSource& source) {
    const auto header = read_nintendo_header(source);
    std::array<u8, 4> magic{};
    return header && header->kind == NintendoDiscKind::wii && bytes_of(source) >= kWiiSystemMagicAt + magic.size() &&
           source.read_bytes(kWiiSystemMagicAt, magic).ok() && be32(magic.data()) == kWiiSystemMagic;
}

/// Reads the header, then the system files and the file table. A Wii partition has no partition table inside it.
Result<NintendoVolume> open_nintendo_disc(BlockSource& source) {
    Header header{};
    const u64 size = bytes_of(source);
    if (size < kApploader + kApploaderHead) {
        return fail(ErrorCode::parse, "The source has no GameCube or Wii disc");
    }
    if (auto r = source.read_bytes(0, header); !r.ok()) {
        return r.error();
    }
    const auto info = parse_header(header);
    if (!info) {
        return fail(ErrorCode::parse, "The source has no GameCube or Wii disc");
    }
    if (has_wii_partitions(source)) {
        return fail(ErrorCode::unsupported, "The partitions of a Wii disc are encrypted: open them with its keys");
    }
    const u32 shift = info->kind == NintendoDiscKind::wii ? 2 : 0;
    const u64 dol = u64{be32(&header[0x420])} << shift;
    const u64 fst = u64{be32(&header[0x424])} << shift;
    const u64 fst_bytes = u64{be32(&header[0x428])} << shift;
    if (fst_bytes < kFstEntry || fst_bytes > kMaxFst || fst > size || fst_bytes > size - fst) {
        return fail(ErrorCode::parse, "The file table of the disc is not in the image");
    }
    NintendoVolume volume(source);
    volume.info_ = *info;
    volume.root_.folder = true;
    if (auto r = volume.add_system_files(dol, fst, fst_bytes); !r.ok()) {
        return r.error();
    }
    if (auto r = volume.read_file_table(fst, fst_bytes, shift, volume.add_folder(0, "files")); !r.ok()) {
        return r.error();
    }
    return volume;
}

}  // namespace dc::fs
