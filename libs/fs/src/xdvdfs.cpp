// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/fs/xdvdfs.hpp>

#include "date_time.hpp"
#include "disc_text.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dc::fs {

using detail::le16;
using detail::le32;
using detail::le64;

namespace {

/// The bytes of one sector.
constexpr u64 kSector = 2048;
/// The sector of the volume descriptor in the game partition.
constexpr u64 kDescriptorSector = 32;
/// The signature at the start and at the end of the volume descriptor.
constexpr std::string_view kSignature = "MICROSOFT*XBOX*MEDIA";
/// The byte of the second signature.
constexpr usize kSecondSignature = 0x7EC;
/// The bytes of an entry before its name.
constexpr usize kEntryHead = 14;
/// The attribute of a folder.
constexpr u8 kFolderAttribute = 0x10;
/// The attribute of a hidden entry.
constexpr u8 kHiddenAttribute = 0x02;
/// The largest table of a folder: a link of 16 bits counts units of 4 bytes.
constexpr u64 kMaxTable = 65536 * 4;
/// The most entries that the reader keeps.
constexpr usize kMaxEntries = 1'000'000;

using Descriptor = std::array<u8, kSector>;

/// Reads the descriptor of a game partition and checks the two signatures.
bool read_descriptor(BlockSource& source, u64 partition, Descriptor& out) {
    const u64 at = partition + kDescriptorSector * kSector;
    const u64 size = source.block_count() * source.block_size();
    return at + kSector <= size && source.read_bytes(at, out).ok() &&
           std::memcmp(out.data(), kSignature.data(), kSignature.size()) == 0 &&
           std::memcmp(out.data() + kSecondSignature, kSignature.data(), kSignature.size()) == 0;
}

/// Gives the date of a Windows FILETIME: units of 100 ns since 1601-01-01. 0 gives no date.
DateTime date_from_filetime(u64 value) {
    constexpr u64 kUnitsPerSecond = 10'000'000;
    constexpr s64 kSecondsTo1970 = 11'644'473'600;
    // A value past the year 9999 is not a date.
    constexpr u64 kLast = 2'650'467'744'000'000'000;
    if (value == 0 || value >= kLast) {
        return {};
    }
    return detail::date_of_seconds(static_cast<s64>(value / kUnitsPerSecond) - kSecondsTo1970);
}

}  // namespace

/// Walks the tree of the table without recursion, so that a damaged table cannot use up the stack. A link to a place
/// that the walk visited is damage.
Result<void> XdvdfsVolume::read_folder(u64 offset, u64 bytes, u64 folder) {
    const u64 size = source_->block_count() * source_->block_size();
    if (bytes > kMaxTable || offset > size || bytes > size - offset) {
        info_.damaged = true;
        return {};
    }
    std::vector<u8> table(static_cast<usize>(bytes));
    if (auto r = source_->read_bytes(offset, table); !r.ok()) {
        return r.error();
    }
    std::vector<usize> pending{0};
    std::unordered_set<usize> seen;
    std::vector<Record> found;
    while (!pending.empty()) {
        const usize at = pending.back();
        pending.pop_back();
        if (at + kEntryHead > table.size() || !seen.insert(at).second ||
            records_.size() + found.size() >= kMaxEntries) {
            info_.damaged = true;
            continue;
        }
        const u8* p = &table[at];
        const usize left = le16(p);
        const usize right = le16(p + 2);
        const usize name_bytes = p[13];
        // FFFFh is the fill of an empty table.
        if (left == 0xFFFF || name_bytes == 0) {
            continue;
        }
        if (at + kEntryHead + name_bytes > table.size()) {
            info_.damaged = true;
            continue;
        }
        Record rec;
        rec.file.attributes = p[12];
        rec.entry.name = detail::file_name_text({p + kEntryHead, name_bytes});
        rec.entry.folder = (p[12] & kFolderAttribute) != 0;
        rec.entry.hidden = (p[12] & kHiddenAttribute) != 0;
        rec.entry.size = le32(p + 8);
        rec.entry.modified = info_.created;
        rec.entry.extents.push_back({info_.partition + u64{le32(p + 4)} * kSector, rec.entry.size});
        found.push_back(std::move(rec));
        for (const usize link : {left, right}) {
            if (link != 0 && link != 0xFFFF) {
                pending.push_back(link * 4);
            }
        }
    }
    std::sort(found.begin(), found.end(), [](const Record& a, const Record& b) { return a.entry.name < b.entry.name; });
    for (auto& rec : found) {
        add_record(folder, std::move(rec));
    }
    return {};
}

/// Tries each place of a game partition.
std::optional<u64> find_xdvdfs(BlockSource& source) {
    Descriptor descriptor{};
    for (const u64 partition : kXdvdfsPartitions) {
        if (read_descriptor(source, partition, descriptor)) {
            return partition;
        }
    }
    return std::nullopt;
}

/// Reads the descriptor, then opens each folder one time. add_record() makes the list grow, so one loop over the
/// records reaches all folders.
Result<XdvdfsVolume> open_xdvdfs(BlockSource& source) {
    const auto partition = find_xdvdfs(source);
    Descriptor descriptor{};
    if (!partition || !read_descriptor(source, *partition, descriptor)) {
        return fail(ErrorCode::parse, "The source has no XDVDFS (Xbox) volume");
    }
    XdvdfsVolume volume(source);
    volume.info_.partition = *partition;
    volume.info_.created = date_from_filetime(le64(&descriptor[0x1C]));
    volume.root_.folder = true;
    volume.root_.modified = volume.info_.created;
    const u64 root_bytes = le32(&descriptor[0x18]);
    std::unordered_set<u64> opened;
    /// Opens a folder that is not empty and was not opened before.
    const auto open_folder = [&](u64 offset, u64 bytes, u64 id) -> Result<void> {
        if (bytes == 0) {
            return {};
        }
        if (!opened.insert(offset).second) {
            volume.info_.damaged = true;
            return {};
        }
        return volume.read_folder(offset, bytes, id);
    };
    if (auto r = open_folder(*partition + u64{le32(&descriptor[0x14])} * kSector, root_bytes, 0); !r.ok()) {
        return r.error();
    }
    for (usize i = 0; i < volume.records_.size(); ++i) {
        const Entry entry = volume.records_[i].entry;
        if (entry.folder) {
            if (auto r = open_folder(entry.extents.front().block, entry.size, entry.id); !r.ok()) {
                return r.error();
            }
        }
    }
    return volume;
}

}  // namespace dc::fs
