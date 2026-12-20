// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "hfs_checker.hpp"
#include "le_bytes.hpp"

#include <deckcast/fs/hfs.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <tuple>

namespace dc::fs {

namespace detail {

namespace {

/// The signature of the master directory block: "BD".
constexpr u16 kHfsSignature = 0x4244;
/// The signature of an HFS+ volume in an HFS wrapper: "H+".
constexpr u16 kEmbeddedHfsPlus = 0x482B;
/// The byte offset of the master directory block.
constexpr u64 kMdbOffset = 1024;
/// The bits of the volume attributes.
constexpr u16 kUnmounted = 1U << 8U;
constexpr u16 kInconsistent = 1U << 11U;
/// The catalog node IDs of the special files.
constexpr u32 kExtentsFile = 3;
constexpr u32 kCatalogFile = 4;
/// The catalog record types.
constexpr u8 kFolderRecord = 1;
constexpr u8 kFileRecord = 2;
constexpr u8 kFolderThread = 3;
constexpr u8 kFileThread = 4;
/// The bytes of a folder record, a file record and a thread record.
constexpr usize kFolderBytes = 70;
constexpr usize kFileBytes = 102;
constexpr usize kThreadBytes = 46;
/// The file flag of a file with a thread record (kHFSThreadExistsMask).
constexpr u8 kThreadExists = 0x02;

/// Reads the three extents of an HFS extent record.
HfsTreeChecker::BlockRuns extent_record(const u8* p) {
    HfsTreeChecker::BlockRuns runs;
    for (int i = 0; i < 3; ++i) {
        runs.emplace_back(be16(p + 4 * i), be16(p + 4 * i + 2));
    }
    return runs;
}

/// Compares two values: -1, 0 or 1.
template <typename T>
int order(T a, T b) noexcept {
    return a < b ? -1 : (a > b ? 1 : 0);
}

/// Folds a Mac Roman byte for the case-insensitive order of HFS names: lower-case letters sort as upper-case letters.
/// The bytes whose place in the order of the Mac OS the check does not know set unknown.
u8 fold(u8 c, bool& unknown) noexcept {
    if (c >= 'a' && c <= 'z') {
        return static_cast<u8>(c - 0x20);
    }
    if (c >= 0x80 || (c >= 0x5B && c <= 0x60) || c >= 0x7B) {
        unknown = true;
    }
    return c;
}

/// Compares two HFS names (Mac Roman bytes).
int compare_names(std::span<const u8> a, std::span<const u8> b) {
    bool unknown = false;
    const usize n = std::min(a.size(), b.size());
    for (usize i = 0; i < n; ++i) {
        const u8 x = fold(a[i], unknown);
        const u8 y = fold(b[i], unknown);
        if (x != y) {
            return unknown ? HfsTreeChecker::kOrderUnknown : (x < y ? -1 : 1);
        }
    }
    if (unknown) {
        return HfsTreeChecker::kOrderUnknown;
    }
    return order(a.size(), b.size());
}

/// Gives the name bytes of a catalog key (length, reserved, parent u32, then a Pascal string), or nothing.
std::optional<std::span<const u8>> catalog_name(std::span<const u8> key) {
    if (key.size() < 7 || key[6] > 31 || 7U + key[6] > key.size()) {
        return std::nullopt;
    }
    return key.subspan(7, key[6]);
}

}  // namespace

/// Reads the master directory block, then runs the phases of fsck_hfs.
Result<void> HfsChecker::check() {
    std::array<u8, 512> mdb{};
    if (auto r = read(kMdbOffset, mdb); !r.ok()) {
        return r;
    }
    if (be16(mdb.data()) != kHfsSignature) {
        return fail(ErrorCode::parse, "The volume has no HFS master directory block");
    }
    block_size_ = be32(mdb.data() + 20);
    blocks_ = be16(mdb.data() + 18);
    first_block_ = u64{be16(mdb.data() + 28)} * 512;
    if (block_size_ < 512 || block_size_ % 512 != 0 || blocks_ == 0) {
        return fail(ErrorCode::parse,
                    "The HFS master directory block gives the block size " + std::to_string(block_size_));
    }
    report_.stats.clusters = blocks_;
    report_.stats.cluster_bytes = block_size_;
    report_.label = mac_roman_to_utf8(std::span<const u8>(mdb.data() + 37, std::min<usize>(mdb[36], 27)));
    const u64 volume_end = first_block_ + u64{blocks_} * block_size_;
    if (volume_end > source_bytes()) {
        add(FindingLevel::problem, "boot-size",
            "The master directory block gives " + std::to_string(volume_end) + " bytes, but the source has only " +
                std::to_string(source_bytes()) + " bytes: the end of the volume is missing",
            kMdbOffset);
    }
    const u16 attributes = be16(mdb.data() + 10);
    if ((attributes & kUnmounted) == 0) {
        add(FindingLevel::warning, "volume-dirty", "The volume was not unmounted correctly", kMdbOffset);
    }
    if ((attributes & kInconsistent) != 0) {
        add(FindingLevel::warning, "volume-errors", "The system found errors on the volume", kMdbOffset);
    }
    // The backup master directory block is in the second-to-last sector of the volume.
    std::array<u8, 512> backup{};
    if (source_bytes() < 2048 || !read(source_bytes() - 1024, backup).ok() || be16(backup.data()) != kHfsSignature) {
        add(FindingLevel::info, "backup-header-missing", "The volume has no backup master directory block");
    } else if (std::memcmp(backup.data() + 18, mdb.data() + 18, 6) != 0 ||
               std::memcmp(backup.data() + 28, mdb.data() + 28, 2) != 0) {
        add(FindingLevel::warning, "backup-header-differs",
            "The backup master directory block does not give the blocks and the block size of the main one",
            source_bytes() - 1024);
    }

    // The extents overflow file, then the catalog file with its overflow extents.
    progress(0.05);
    const u32 extents_size = be32(mdb.data() + 130);
    extents_.kind = TreeKind::extents;
    extents_.name = "extents overflow";
    const BlockRuns extent_runs =
        add_fork(kExtentsFile, kDataFork, extents_size, extents_size / block_size_, extent_record(mdb.data() + 134));
    if (extents_size != 0 && load_tree(extents_, extent_runs, extents_size)) {
        check_tree(extents_);
    }
    progress(0.15);
    const u32 catalog_size = be32(mdb.data() + 146);
    catalog_.kind = TreeKind::catalog;
    catalog_.name = "catalog";
    const BlockRuns catalog_runs =
        add_fork(kCatalogFile, kDataFork, catalog_size, catalog_size / block_size_, extent_record(mdb.data() + 150));
    if (!load_tree(catalog_, catalog_runs, catalog_size)) {
        return fail(ErrorCode::parse, "The HFS catalog file cannot be read");
    }
    check_tree(catalog_);
    if (stopped()) {
        return {};
    }

    progress(0.7);
    check_hierarchy(be32(mdb.data() + 84), be32(mdb.data() + 88), be32(mdb.data() + 30), false);
    if (const auto root = items_.find(kRootFolder); root != items_.end()) {
        u32 files = 0;
        u32 folders = 0;
        for (const auto& [cnid, item] : items_) {
            if (item.parent == kRootFolder && cnid != kRootFolder) {
                (item.folder ? folders : files) += 1;
            }
        }
        if (files != be16(mdb.data() + 12) || folders != be16(mdb.data() + 82)) {
            add(FindingLevel::warning, "root-counts",
                "The master directory block gives " + std::to_string(be16(mdb.data() + 12)) + " files and " +
                    std::to_string(be16(mdb.data() + 82)) + " folders in the root, but the root has " +
                    std::to_string(files) + " and " + std::to_string(folders),
                kMdbOffset);
        }
    }
    check_overflow_orphans();

    // The volume bitmap is in the sectors from drVBMSt, before the allocation blocks.
    progress(0.85);
    std::vector<u8> bitmap((usize{blocks_} + 7) / 8, 0);
    const u64 bitmap_at = u64{be16(mdb.data() + 14)} * 512;
    if (!read(bitmap_at, bitmap).ok()) {
        add(FindingLevel::problem, "bitmap-read", "The volume bitmap cannot be read", bitmap_at);
        return {};
    }
    check_bitmap(bitmap, {}, be16(mdb.data() + 34));
    progress(1.0);
    return {};
}

/// The keys of the extents tree (file ID, fork type, first file block) and of the catalog (parent ID, name).
int HfsChecker::compare_keys(const BTree& tree, std::span<const u8> a, std::span<const u8> b) const {
    if (tree.kind == TreeKind::extents) {
        if (a.size() < 8 || b.size() < 8) {
            return kOrderUnknown;
        }
        if (const int c = order(be32(a.data() + 2), be32(b.data() + 2)); c != 0) {
            return c;
        }
        if (const int c = order(a[1], b[1]); c != 0) {
            return c;
        }
        return order(be16(a.data() + 6), be16(b.data() + 6));
    }
    const auto na = catalog_name(a);
    const auto nb = catalog_name(b);
    if (!na || !nb) {
        return kOrderUnknown;
    }
    if (const int c = order(be32(a.data() + 2), be32(b.data() + 2)); c != 0) {
        return c;
    }
    return compare_names(*na, *nb);
}

/// Keeps the overflow extents, or decodes a catalog record.
void HfsChecker::leaf_record(BTree& tree, std::span<const u8> key, std::span<const u8> data, u64 offset) {
    if (tree.kind == TreeKind::catalog) {
        catalog_leaf(key, data, offset);
        return;
    }
    if (key.size() < 8 || data.size() < 12 || (key[1] != kDataFork && key[1] != kResourceFork)) {
        add(FindingLevel::problem, "extent-record", "The extents overflow file has a record that is not valid", offset);
        return;
    }
    overflow_[{be32(key.data() + 2), key[1]}][be16(key.data() + 6)] = extent_record(data.data());
}

/// Decodes a folder, file or thread record. A file fork has a physical length that must be a whole number of
/// allocation blocks.
void HfsChecker::catalog_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset) {
    const auto name = catalog_name(key);
    if (!name || data.empty()) {
        add(FindingLevel::problem, "catalog-key", "The catalog has a record with a key that is not valid", offset);
        return;
    }
    const u32 parent = be32(key.data() + 2);
    const std::string name_bytes(reinterpret_cast<const char*>(name->data()), name->size());
    const u8 type = data[0];
    if (type == kFolderThread || type == kFileThread) {
        if (data.size() < kThreadBytes || data[14] > 31 || !name->empty()) {
            add(FindingLevel::problem, "thread-invalid", "The catalog has a thread record that is not valid", offset);
            return;
        }
        add_thread(
            parent,
            ThreadRecord{be32(data.data() + 10), std::string(reinterpret_cast<const char*>(data.data() + 15), data[14]),
                         0, type == kFolderThread},
            offset);
        return;
    }
    if (type != kFolderRecord && type != kFileRecord) {
        add(FindingLevel::problem, "catalog-record",
            "The catalog has a record of the type " + std::to_string(type) + ", which is not valid", offset);
        return;
    }
    const bool folder = type == kFolderRecord;
    if (data.size() < (folder ? kFolderBytes : kFileBytes)) {
        add(FindingLevel::problem, "catalog-record", "The catalog has a record that is too short", offset);
        return;
    }
    const u8* d = data.data();
    CatalogItem item;
    item.parent = parent;
    item.name = name_bytes;
    item.folder = folder;
    item.offset = offset;
    u32 cnid = 0;
    if (folder) {
        cnid = be32(d + 6);
        item.valence = be16(d + 4);
    } else {
        cnid = be32(d + 20);
        item.needs_thread = (d[2] & kThreadExists) != 0;
        add_item(cnid, std::move(item));
        for (const auto& [fork, logical, physical, extents] :
             {std::tuple{kDataFork, be32(d + 26), be32(d + 30), d + 74},
              std::tuple{kResourceFork, be32(d + 36), be32(d + 40), d + 86}}) {
            if (physical % block_size_ != 0) {
                add(FindingLevel::problem, "fork-size",
                    fork_text(cnid, fork) + " has a physical length of " + std::to_string(physical) +
                        " bytes, which is not a whole number of allocation blocks",
                    offset);
            }
            (void)add_fork(cnid, fork, logical, physical / block_size_, extent_record(extents));
        }
        return;
    }
    add_item(cnid, std::move(item));
}

/// Turns Mac Roman name bytes into UTF-8.
std::string HfsChecker::name_text(const std::string& name) const {
    return mac_roman_to_utf8(std::span<const u8>(reinterpret_cast<const u8*>(name.data()), name.size()));
}

}  // namespace detail

/// Runs the HFS checker, or the HFS+ checker on the volume in an HFS wrapper.
Result<ConsistencyReport> check_hfs(BlockSource& volume, const CheckOptions& options) {
    std::array<u8, 512> mdb{};
    if (auto r = volume.read_bytes(detail::kMdbOffset, mdb); !r.ok()) {
        return r.error();
    }
    if (detail::be16(mdb.data() + 124) == detail::kEmbeddedHfsPlus) {
        // The embedded volume starts at drAlBlSt (sectors) plus the first block of drEmbedExtent.
        const u64 block = detail::be32(mdb.data() + 20);
        const u64 start = u64{detail::be16(mdb.data() + 28)} * 512 + detail::be16(mdb.data() + 126) * block;
        const u64 bytes = detail::be16(mdb.data() + 128) * block;
        const u32 bs = volume.block_size();
        if (start % bs != 0 || bytes % bs != 0) {
            return fail(ErrorCode::unsupported, "The HFS+ volume in the HFS wrapper is not on a block of the source");
        }
        RangeSource inner(volume, start / bs, bytes / bs);
        detail::HfsPlusChecker checker(inner, options);
        auto report = checker.run();
        if (report.ok()) {
            report.value().file_system += " (in an HFS wrapper)";
        }
        return report;
    }
    detail::HfsChecker checker(volume, options);
    return checker.run();
}

/// Reads the signature of the master directory block at byte 1024.
bool has_hfs_volume(BlockSource& volume) {
    std::array<u8, 2> signature{};
    return volume.block_count() * volume.block_size() >= detail::kMdbOffset + 512 &&
           volume.read_bytes(detail::kMdbOffset, signature).ok() &&
           detail::be16(signature.data()) == detail::kHfsSignature;
}

}  // namespace dc::fs
