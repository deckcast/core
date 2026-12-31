// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/opera.hpp>

#include "disc_text.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dc::fs {

using detail::be32;

namespace {

/// The bytes of one block.
constexpr u32 kBlock = 2048;
/// The bytes of the volume label that the reader uses.
constexpr usize kLabelBytes = 0x84;
/// The bytes of the header of a folder block.
constexpr usize kFolderHeader = 20;
/// The bytes of an entry before its avatars.
constexpr usize kEntryHead = 0x44;
/// The next block of the last block of a folder.
constexpr u32 kNoBlock = 0xFFFFFFFF;
/// The flag of the last entry of a folder block.
constexpr u32 kLastInBlock = 0x40000000;
/// The flag of the last entry of a folder.
constexpr u32 kLastInFolder = 0x80000000;
/// The low byte of the flags of a folder entry.
constexpr u32 kFolderType = 7;
/// The largest number of avatars of one entry.
constexpr u32 kMaxAvatars = 256;
/// The most entries that the reader keeps.
constexpr usize kMaxEntries = 1'000'000;

/// Tells if bytes are the start of an Opera volume label of 2048-byte blocks.
bool is_label(std::span<const u8, kLabelBytes> b) {
    return b[0] == 1 && std::all_of(b.begin() + 1, b.begin() + 6, [](u8 x) { return x == 0x5A; }) &&
           be32(&b[0x4C]) == kBlock;
}

/// A folder that the reader must open: its first block and its ID.
struct PendingFolder {
    u32 block{0};
    u64 id{0};
};

}  // namespace

/// Follows the chain of blocks. The next block of a header counts from the first block of the folder. A damaged block
/// ends the folder.
Result<void> OperaVolume::read_folder(u32 first_block, u64 folder) {
    std::vector<u8> data(kBlock);
    std::unordered_set<u32> seen;
    for (u32 index = 0; index != kNoBlock;) {
        const u64 block = u64{first_block} + index;
        if (block >= source_->block_count() || !seen.insert(index).second) {
            info_.damaged = true;
            return {};
        }
        if (auto r = source_->read(block, 1, data); !r.ok()) {
            return r.error();
        }
        const usize used = std::min<usize>(be32(&data[12]), kBlock);
        usize at = be32(&data[16]);
        if (at < kFolderHeader) {
            info_.damaged = true;
            return {};
        }
        while (at + kEntryHead + 4 <= used) {
            const u8* p = &data[at];
            const u32 flags = be32(p);
            const u32 last_avatar = be32(p + 0x40);
            const usize bytes = kEntryHead + (usize{std::min(last_avatar, kMaxAvatars)} + 1) * 4;
            if (last_avatar >= kMaxAvatars || at + bytes > used || records_.size() >= kMaxEntries) {
                info_.damaged = true;
                return {};
            }
            Record rec;
            rec.file.type = detail::field_text({p + 8, 4});
            rec.file.unique_id = be32(p + 4);
            rec.file.copies = last_avatar + 1;
            rec.entry.name = detail::file_name_text({p + 0x20, 32});
            rec.entry.folder = (flags & 0xFFU) == kFolderType;
            rec.entry.size = be32(p + 0x10);
            rec.entry.extents.push_back({u64{be32(p + kEntryHead)} * kBlock, rec.entry.size});
            add_record(folder, std::move(rec));
            if ((flags & kLastInFolder) != 0) {
                return {};
            }
            if ((flags & kLastInBlock) != 0) {
                break;
            }
            at += bytes;
        }
        index = be32(data.data());
    }
    return {};
}

/// Reads block 0 and checks the label.
bool has_opera(BlockSource& source) {
    std::array<u8, kLabelBytes> label{};
    return source.block_size() == kBlock && source.block_count() > 0 && source.read_bytes(0, label).ok() &&
           is_label(label);
}

/// Reads the label, then opens each folder one time. Two folders with the same first block are a loop or damage.
Result<OperaVolume> open_opera(BlockSource& source) {
    std::array<u8, kLabelBytes> label{};
    if (source.block_size() != kBlock || source.block_count() == 0) {
        return fail(ErrorCode::parse, "The source has no Opera (3DO) volume");
    }
    if (auto r = source.read_bytes(0, label); !r.ok()) {
        return r.error();
    }
    if (!is_label(label)) {
        return fail(ErrorCode::parse, "The source has no Opera (3DO) volume");
    }
    OperaVolume volume(source);
    volume.info_.comment = detail::field_text({&label[0x08], 32});
    volume.info_.label = detail::field_text({&label[0x28], 32});
    volume.info_.id = be32(&label[0x48]);
    volume.info_.blocks = be32(&label[0x50]);
    volume.root_.folder = true;

    std::unordered_set<u32> opened;
    std::vector<PendingFolder> pending{{be32(&label[0x64]), 0}};
    while (!pending.empty()) {
        const PendingFolder next = pending.back();
        pending.pop_back();
        if (!opened.insert(next.block).second) {
            volume.info_.damaged = true;
            continue;
        }
        const usize first_new = volume.records_.size();
        if (auto r = volume.read_folder(next.block, next.id); !r.ok()) {
            return r.error();
        }
        for (usize i = first_new; i < volume.records_.size(); ++i) {
            const Entry& e = volume.records_[i].entry;
            if (e.folder) {
                pending.push_back({static_cast<u32>(e.extents.front().block / kBlock), e.id});
            }
        }
    }
    return volume;
}

}  // namespace dc::fs
