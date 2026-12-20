// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "hfs_checker.hpp"
#include "le_bytes.hpp"
#include "report_text.hpp"
#include "text_codec.hpp"
#include "vdisk_internal.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

namespace dc::fs {

using detail::be16;
using detail::be32;
using detail::be64;
using detail::le32;
using detail::le64;
using detail::utf16_bytes_to_utf8;

namespace detail {

namespace {

/// The signatures of the volume header: "H+" (HFS+) and "HX" (HFSX).
constexpr u16 kHfsPlusSignature = 0x482B;
constexpr u16 kHfsxSignature = 0x4858;
/// The byte offset of the volume header.
constexpr u64 kHeaderOffset = 1024;
/// The bits of the volume attributes.
constexpr u32 kUnmounted = 1U << 8U;
constexpr u32 kInconsistent = 1U << 11U;
constexpr u32 kIdsReused = 1U << 12U;
constexpr u32 kJournaled = 1U << 13U;
/// The catalog node IDs of the special files.
constexpr u32 kExtentsFile = 3;
constexpr u32 kCatalogFile = 4;
constexpr u32 kAllocationFile = 6;
constexpr u32 kStartupFile = 7;
constexpr u32 kAttributesFile = 8;
/// The catalog record types.
constexpr u16 kFolderRecord = 1;
constexpr u16 kFileRecord = 2;
constexpr u16 kFolderThread = 3;
constexpr u16 kFileThread = 4;
/// The bytes of a folder record and of a file record.
constexpr usize kFolderBytes = 88;
constexpr usize kFileBytes = 248;
/// The folder flag of an HFSX folder record with a folder count (kHFSHasFolderCountMask).
constexpr u16 kHasFolderCount = 0x0010;
/// The key compare type of HFSX with binary order (kHFSBinaryCompare).
constexpr u8 kBinaryCompare = 0xBC;
/// The attribute record types.
constexpr u32 kInlineData = 0x10;
constexpr u32 kForkData = 0x20;
constexpr u32 kExtentsData = 0x30;
/// The magic number and the endian mark of the journal header.
constexpr u32 kJournalMagic = 0x4A4E4C78;
constexpr u32 kJournalEndian = 0x12345678;
/// The name of the private folder of file hard links (as ASCII; the catalog has it in UTF-16BE).
constexpr std::string_view kPrivateFiles("\0\0\0\0HFS+ Private Data", 21);
/// The name of the private folder of folder hard links.
constexpr std::string_view kPrivateFolders(".HFS+ Private Directory Data\r", 29);

/// Gives the UTF-16BE bytes of ASCII text.
std::string utf16be(std::string_view text) {
    std::string out;
    for (const char c : text) {
        out += '\0';
        out += c;
    }
    return out;
}

/// Reads the eight extents of an HFS+ extent record.
HfsTreeChecker::BlockRuns extent_record(const u8* p) {
    HfsTreeChecker::BlockRuns runs;
    for (int i = 0; i < 8; ++i) {
        runs.emplace_back(be32(p + 8 * i), be32(p + 8 * i + 4));
    }
    return runs;
}

/// The facts of an HFS+ fork data record.
struct ForkData {
    u64 size{0};                        ///< The logical size.
    u32 blocks{0};                      ///< The allocation blocks.
    HfsTreeChecker::BlockRuns extents;  ///< The first eight extents.
};

/// Reads a fork data record (80 bytes).
ForkData fork_data(const u8* p) {
    return ForkData{be64(p), be32(p + 12), extent_record(p + 16)};
}

/// Folds a UTF-16 unit for the case-insensitive order of HFS+ (FastUnicodeCompare of TN1150). 0 is a character to
/// ignore. Letters with a case that the fold does not know set unknown.
u16 fold(u16 c, bool& unknown) noexcept {
    if (c == 0) {
        return 0xFFFF;  // TN1150: the NUL character sorts after all others.
    }
    if (c < 0x80) {
        return c >= 'A' && c <= 'Z' ? static_cast<u16>(c + 0x20) : c;
    }
    if ((c >= 0x200C && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x206A && c <= 0x206F) || c == 0xFEFF) {
        return 0;
    }
    if (c < 0x100) {
        return c >= 0xC0 && c <= 0xDE && c != 0xD7 ? static_cast<u16>(c + 0x20) : c;
    }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) {
        return static_cast<u16>(c + 0x20);
    }
    if (c >= 0x410 && c <= 0x42F) {
        return static_cast<u16>(c + 0x20);
    }
    if (c >= 0x400 && c <= 0x40F) {
        return static_cast<u16>(c + 0x50);
    }
    if ((c >= 0x100 && c <= 0x24F) || (c >= 0x370 && c <= 0x3FF) || (c >= 0x400 && c <= 0x52F) ||
        (c >= 0x531 && c <= 0x556) || (c >= 0x10A0 && c <= 0x10FF) || (c >= 0x1E00 && c <= 0x1FFF) ||
        (c >= 0x2160 && c <= 0x216F) || (c >= 0x24B6 && c <= 0x24E9) || (c >= 0xFF21 && c <= 0xFF5A)) {
        unknown = true;
    }
    return c;
}

/// Compares two values: -1, 0 or 1.
template <typename T>
int order(T a, T b) noexcept {
    return a < b ? -1 : (a > b ? 1 : 0);
}

}  // namespace

/// Compares two UTF-16BE names: with the case fold of HFS+, or unit by unit for binary order.
int HfsPlusChecker::compare_names(std::span<const u8> a, std::span<const u8> b, bool binary) {
    if (binary) {
        // HFSX binary order: unit by unit, a NUL unit included, then the shorter name first.
        const usize n = std::min(a.size(), b.size()) / 2;
        for (usize i = 0; i < n; ++i) {
            if (const u16 x = be16(a.data() + 2 * i), y = be16(b.data() + 2 * i); x != y) {
                return x < y ? -1 : 1;
            }
        }
        return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
    }
    usize i = 0;
    usize j = 0;
    bool unknown = false;
    while (true) {
        u16 x = 0;
        u16 y = 0;
        while (i + 1 < a.size() && x == 0) {
            x = fold(be16(a.data() + i), unknown);
            i += 2;
        }
        while (j + 1 < b.size() && y == 0) {
            y = fold(be16(b.data() + j), unknown);
            j += 2;
        }
        if (x != y) {
            if (unknown) {
                return HfsTreeChecker::kOrderUnknown;
            }
            return x < y ? -1 : 1;
        }
        if (x == 0) {
            return unknown ? HfsTreeChecker::kOrderUnknown : 0;
        }
    }
}

namespace {

/// Gives the name bytes of a catalog key (parent u32, then a length and UTF-16BE units), or nothing.
std::optional<std::span<const u8>> catalog_name(std::span<const u8> key) {
    if (key.size() < 8) {
        return std::nullopt;
    }
    const usize units = be16(key.data() + 6);
    if (units > 255 || 8 + 2 * units > key.size()) {
        return std::nullopt;
    }
    return key.subspan(8, 2 * units);
}

}  // namespace

/// Reads the volume header, then runs the phases of fsck_hfs.
Result<void> HfsPlusChecker::check() {
    std::array<u8, 512> vh{};
    if (auto r = read(kHeaderOffset, vh); !r.ok()) {
        return r;
    }
    const u16 signature = be16(vh.data());
    if (signature != kHfsPlusSignature && signature != kHfsxSignature) {
        return fail(ErrorCode::parse, "The volume has no HFS+ volume header");
    }
    hfsx_ = signature == kHfsxSignature;
    report_.file_system = hfsx_ ? "HFSX" : "HFS+";
    const u16 version = be16(vh.data() + 2);
    report_.version = std::to_string(version);
    if (version != (hfsx_ ? 5 : 4)) {
        add(FindingLevel::warning, "header-version",
            "The volume header gives the version " + std::to_string(version) + " for the signature " +
                (hfsx_ ? "HX" : "H+"),
            kHeaderOffset);
    }
    block_size_ = be32(vh.data() + 40);
    blocks_ = be32(vh.data() + 44);
    if (block_size_ < 512 || (block_size_ & (block_size_ - 1)) != 0 || blocks_ == 0) {
        return fail(ErrorCode::parse, "The HFS+ volume header gives the block size " + std::to_string(block_size_));
    }
    report_.stats.clusters = blocks_;
    report_.stats.cluster_bytes = block_size_;
    const u64 volume_bytes = u64{blocks_} * block_size_;
    if (volume_bytes > source_bytes()) {
        add(FindingLevel::problem, "boot-size",
            "The volume header gives " + std::to_string(volume_bytes) + " bytes, but the source has only " +
                std::to_string(source_bytes()) + " bytes: the end of the volume is missing",
            kHeaderOffset);
    }
    const u32 attributes = be32(vh.data() + 4);
    if ((attributes & kUnmounted) == 0) {
        add(FindingLevel::warning, "volume-dirty", "The volume was not unmounted correctly", kHeaderOffset);
    }
    if ((attributes & kInconsistent) != 0) {
        add(FindingLevel::warning, "volume-errors", "The system found errors on the volume", kHeaderOffset);
    }
    check_backup_header(vh, volume_bytes);
    if ((attributes & kJournaled) != 0) {
        check_journal(be32(vh.data() + 12));
    }
    if (stopped()) {
        return {};
    }

    // The extents overflow file: its own runs are only in the volume header.
    progress(0.05);
    const ForkData extents = fork_data(vh.data() + 192);
    extents_.kind = TreeKind::extents;
    extents_.name = "extents overflow";
    const BlockRuns extent_runs = add_fork(kExtentsFile, kDataFork, extents.size, extents.blocks, extents.extents);
    if (extents.size != 0 && load_tree(extents_, extent_runs, extents.size)) {
        check_tree(extents_);
    }

    // The catalog file, the allocation file and the startup file, with their overflow extents.
    progress(0.15);
    const ForkData catalog = fork_data(vh.data() + 272);
    catalog_.kind = TreeKind::catalog;
    catalog_.name = "catalog";
    const BlockRuns catalog_runs = add_fork(kCatalogFile, kDataFork, catalog.size, catalog.blocks, catalog.extents);
    const ForkData allocation = fork_data(vh.data() + 112);
    const BlockRuns allocation_runs =
        add_fork(kAllocationFile, kDataFork, allocation.size, allocation.blocks, allocation.extents);
    const ForkData startup = fork_data(vh.data() + 432);
    (void)add_fork(kStartupFile, kDataFork, startup.size, startup.blocks, startup.extents);
    const ForkData attrs = fork_data(vh.data() + 352);
    attributes_.kind = TreeKind::attributes;
    attributes_.name = "attributes";
    const BlockRuns attribute_runs = add_fork(kAttributesFile, kDataFork, attrs.size, attrs.blocks, attrs.extents);
    if (!load_tree(catalog_, catalog_runs, catalog.size)) {
        return fail(ErrorCode::parse, "The HFS+ catalog file cannot be read");
    }
    binary_ = hfsx_ && catalog_.compare_type == kBinaryCompare;
    check_tree(catalog_);
    if (stopped()) {
        return {};
    }
    if (const auto root = items_.find(kRootFolder); root != items_.end()) {
        report_.label = name_text(root->second.name);
    }

    // fsck_hfs repairs a clump size of 0, and an encodings bitmap without the encoding of a name of the catalog.
    if (be32(vh.data() + 56) == 0 || be32(vh.data() + 60) == 0) {
        add(FindingLevel::warning, "header-field", "The volume header gives a default clump size of 0", kHeaderOffset);
    }
    if (const u64 missing = encodings_ & ~be64(vh.data() + 72); missing != 0) {
        add(FindingLevel::warning, "header-field",
            "The encodings bitmap of the volume header (" + hex(be64(vh.data() + 72), 16) +
                "h) does not have the encodings of all names (" + hex(encodings_, 16) + "h)",
            kHeaderOffset);
    }

    progress(0.6);
    check_hard_links();
    check_hierarchy(be32(vh.data() + 32), be32(vh.data() + 36), be32(vh.data() + 64), (attributes & kIdsReused) != 0);

    progress(0.7);
    if (attrs.size != 0 && load_tree(attributes_, attribute_runs, attrs.size)) {
        check_tree(attributes_);
        finish_attribute_fork();
    }
    check_overflow_orphans();
    if (stopped()) {
        return {};
    }

    // The volume bitmap. The blocks of the first 1536 bytes and of the last 1024 bytes are used without an owner.
    progress(0.85);
    std::vector<u8> bitmap(static_cast<usize>(std::min<u64>(allocation.size, (u64{blocks_} + 7) / 8)), 0);
    u64 done = 0;
    for (const auto& [start, count] : allocation_runs) {
        if (done >= bitmap.size() || u64{start} + count > blocks_) {
            break;
        }
        const u64 n = std::min<u64>(u64{count} * block_size_, bitmap.size() - done);
        if (!read(block_offset(start), std::span<u8>(bitmap).subspan(static_cast<usize>(done), static_cast<usize>(n)))
                 .ok()) {
            add(FindingLevel::problem, "bitmap-read", "The allocation file cannot be read", block_offset(start));
            return {};
        }
        done += n;
    }
    if (done < (u64{blocks_} + 7) / 8) {
        add(FindingLevel::problem, "bitmap-read",
            "The allocation file has " + std::to_string(done) + " bytes, but the volume needs " +
                std::to_string((u64{blocks_} + 7) / 8));
        return {};
    }
    const u64 head_blocks = (1536 + block_size_ - 1) / block_size_;
    const u64 tail_first = (volume_bytes - 1024) / block_size_;
    const std::vector<LedgerExtent> reserved{{0, std::min<u64>(head_blocks, blocks_), ~u64{0}},
                                             {tail_first, blocks_ - tail_first, ~u64{0}}};
    check_bitmap(bitmap, reserved, be32(vh.data() + 48));
    progress(1.0);
    return {};
}

/// Compares the fields of the backup volume header that do not change while the volume is in use.
void HfsPlusChecker::check_backup_header(std::span<const u8> vh, u64 volume_bytes) {
    std::array<u8, 512> backup{};
    if (volume_bytes < 2048 || !read(volume_bytes - 1024, backup).ok()) {
        add(FindingLevel::info, "backup-header-missing", "The source ends before the backup volume header");
        return;
    }
    if (std::memcmp(backup.data(), vh.data(), 4) != 0 || std::memcmp(backup.data() + 40, vh.data() + 40, 8) != 0 ||
        std::memcmp(backup.data() + 272 + 16, vh.data() + 272 + 16, 8) != 0) {
        add(FindingLevel::warning, "backup-header-differs",
            "The backup volume header does not give the signature, the block size, the size or the first extent of "
            "the catalog of the volume header",
            volume_bytes - 1024);
    }
}

/// Reads the journal info block and the journal header: the header must have its magic number, and its start and
/// end must be the same when no transaction waits.
void HfsPlusChecker::check_journal(u32 info_block) {
    std::array<u8, 512> info{};
    if (info_block >= blocks_ || !read(block_offset(info_block), info).ok()) {
        add(FindingLevel::problem, "journal-invalid", "The journal info block cannot be read");
        return;
    }
    const u32 flags = be32(info.data());
    if ((flags & 1U) == 0) {
        add(FindingLevel::info, "journal-external", "The journal is on another device", block_offset(info_block));
        return;
    }
    if ((flags & 4U) != 0) {
        return;  // kJIJournalNeedInitMask: the next mount makes a new, empty journal.
    }
    const u64 offset = be64(info.data() + 36);
    std::array<u8, 512> header{};
    if (!read(offset, header).ok()) {
        add(FindingLevel::problem, "journal-invalid", "The journal header cannot be read", offset);
        return;
    }
    const bool big = be32(header.data()) == kJournalMagic && be32(header.data() + 4) == kJournalEndian;
    const bool little = le32(header.data()) == kJournalMagic && le32(header.data() + 4) == kJournalEndian;
    if (!big && !little) {
        add(FindingLevel::problem, "journal-invalid", "The journal header does not have the magic number JNLx", offset);
        return;
    }
    const u64 start = big ? be64(header.data() + 8) : le64(header.data() + 8);
    const u64 end = big ? be64(header.data() + 16) : le64(header.data() + 16);
    if (start != end) {
        add(FindingLevel::warning, "journal-needs-recovery",
            "The journal has transactions that are not written to the volume: a mount or fsck_hfs writes them", offset);
    }
}

/// The keys of the extents tree (file ID, fork type, first file block), of the catalog (parent ID, name) and of the
/// attributes tree (file ID, name, first block).
int HfsPlusChecker::compare_keys(const BTree& tree, std::span<const u8> a, std::span<const u8> b) const {
    switch (tree.kind) {
        case TreeKind::extents: {
            if (a.size() < 12 || b.size() < 12) {
                return kOrderUnknown;
            }
            if (const int c = order(be32(a.data() + 4), be32(b.data() + 4)); c != 0) {
                return c;
            }
            if (const int c = order(a[2], b[2]); c != 0) {
                return c;
            }
            return order(be32(a.data() + 8), be32(b.data() + 8));
        }
        case TreeKind::catalog: {
            const auto na = catalog_name(a);
            const auto nb = catalog_name(b);
            if (!na || !nb) {
                return kOrderUnknown;
            }
            if (const int c = order(be32(a.data() + 2), be32(b.data() + 2)); c != 0) {
                return c;
            }
            return compare_names(*na, *nb, binary_);
        }
        case TreeKind::attributes: {
            if (a.size() < 14 || b.size() < 14) {
                return kOrderUnknown;
            }
            if (const int c = order(be32(a.data() + 4), be32(b.data() + 4)); c != 0) {
                return c;
            }
            const usize la = std::min<usize>(2 * usize{be16(a.data() + 12)}, a.size() - 14);
            const usize lb = std::min<usize>(2 * usize{be16(b.data() + 12)}, b.size() - 14);
            if (const int c = compare_names(a.subspan(14, la), b.subspan(14, lb), true); c != 0) {
                return c;
            }
            return order(be32(a.data() + 8), be32(b.data() + 8));
        }
    }
    return kOrderUnknown;
}

/// Sends each leaf record to the decoder of its tree.
void HfsPlusChecker::leaf_record(BTree& tree, std::span<const u8> key, std::span<const u8> data, u64 offset) {
    switch (tree.kind) {
        case TreeKind::extents: extent_leaf(key, data, offset); break;
        case TreeKind::catalog: catalog_leaf(key, data, offset); break;
        case TreeKind::attributes: attribute_leaf(key, data, offset); break;
    }
}

/// Keeps the eight extents of an overflow record under its fork and its first file block.
void HfsPlusChecker::extent_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset) {
    if (key.size() < 12 || data.size() < 64) {
        add(FindingLevel::problem, "extent-record", "The extents overflow file has a record that is too short", offset);
        return;
    }
    const u8 fork = key[2];
    if (fork != kDataFork && fork != kResourceFork) {
        add(FindingLevel::problem, "extent-record",
            "The extents overflow file has a record with the fork type " + std::to_string(fork), offset);
        return;
    }
    overflow_[{be32(key.data() + 4), fork}][be32(key.data() + 8)] = extent_record(data.data());
}

/// Decodes a folder, file or thread record of the catalog.
void HfsPlusChecker::catalog_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset) {
    const auto name = catalog_name(key);
    if (!name || data.size() < 2) {
        add(FindingLevel::problem, "catalog-key", "The catalog has a record with a key that is not valid", offset);
        return;
    }
    const u32 parent = be32(key.data() + 2);
    const std::string name_bytes(reinterpret_cast<const char*>(name->data()), name->size());
    const u16 type = be16(data.data());
    if (type == kFolderThread || type == kFileThread) {
        const auto tname = data.size() >= 10 ? catalog_name(data.subspan(2)) : std::nullopt;
        if (!tname || !name->empty()) {
            add(FindingLevel::problem, "thread-invalid", "The catalog has a thread record that is not valid", offset);
            return;
        }
        add_thread(parent,
                   ThreadRecord{be32(data.data() + 4),
                                std::string(reinterpret_cast<const char*>(tname->data()), tname->size()), 0,
                                type == kFolderThread},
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
    const u32 cnid = be32(d + 8);
    const u32 special = be32(d + 44);
    // The bit of the text encoding of the name. macOS does not set a bit for Mac Unicode (7Eh) or the other
    // encodings from 64, so the check requires only the bits of the encodings below 64.
    if (const u32 encoding = be32(d + 80); encoding < 64) {
        encodings_ |= u64{1} << encoding;
    }
    std::vector<std::pair<u8, ForkData>> forks;
    if (folder) {
        item.valence = be32(d + 4);
        item.has_folder_count = (be16(d + 2) & kHasFolderCount) != 0;
        item.folder_count = be32(d + 84);
        link_counts_[cnid] = special;
    } else {
        const ForkData data_fork = fork_data(d + 88);
        const ForkData resource_fork = fork_data(d + 168);
        forks.push_back({kDataFork, data_fork});
        forks.push_back({kResourceFork, resource_fork});
        if (std::memcmp(d + 48, "hlnk", 4) == 0 && std::memcmp(d + 52, "hfs+", 4) == 0) {
            ++links_["iNode" + std::to_string(special)];
            link_records_.emplace_back(cnid, "iNode" + std::to_string(special));
        } else if (std::memcmp(d + 48, "fdrp", 4) == 0 && std::memcmp(d + 52, "MACS", 4) == 0) {
            ++links_["dir_" + std::to_string(special)];
            link_records_.emplace_back(cnid, "dir_" + std::to_string(special));
        }
        link_counts_[cnid] = special;
    }
    // The item goes in first, so that a finding about a fork can give its path.
    add_item(cnid, std::move(item));
    for (const auto& [fork, f] : forks) {
        (void)add_fork(cnid, fork, f.size, f.blocks, f.extents);
    }
}

/// The "multi-linked files" phase: each hard link must name an inode in the private folder, and the link count of
/// each inode must be the number of links.
void HfsPlusChecker::check_hard_links() {
    u32 private_files = 0;
    u32 private_folders = 0;
    const std::string files_name = utf16be(kPrivateFiles);
    const std::string folders_name = utf16be(kPrivateFolders);
    for (const auto& [cnid, item] : items_) {
        if (item.parent == kRootFolder && item.folder && item.name == files_name) {
            private_files = cnid;
        } else if (item.parent == kRootFolder && item.folder && item.name == folders_name) {
            private_folders = cnid;
        }
    }
    std::unordered_map<std::string, u32> inodes;  // "iNode12" or "dir_34" to the catalog node ID.
    for (const auto& [cnid, item] : items_) {
        if ((item.parent == private_files && private_files != 0) ||
            (item.parent == private_folders && private_folders != 0)) {
            inodes[name_text(item.name)] = cnid;
        }
    }
    for (const auto& [link, target] : link_records_) {
        if (!inodes.contains(target)) {
            add(FindingLevel::problem, "hard-link-target",
                "The hard link " + describe(link) + " names " + target + ", which is not in the private folder",
                items_.at(link).offset);
        }
    }
    for (const auto& [text, cnid] : inodes) {
        const bool file = text.rfind("iNode", 0) == 0;
        if (!file && text.rfind("dir_", 0) != 0) {
            continue;
        }
        const auto links = links_.find(text);
        const u32 found = links == links_.end() ? 0 : links->second;
        const u32 count = link_counts_[cnid];
        if (found != count) {
            add(FindingLevel::warning, "hard-link-count",
                "The " + std::string(file ? "file" : "folder") + " " + text + " of the private folder gives " +
                    std::to_string(count) + " links, but " + std::to_string(found) + " hard links name it",
                items_.at(cnid).offset);
        }
    }
}

/// Decodes an attribute record: inline data, a fork, or more extents of the fork before it.
void HfsPlusChecker::attribute_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset) {
    if (key.size() < 14 || data.size() < 4) {
        add(FindingLevel::problem, "xattr-record", "The attributes file has a record that is too short", offset);
        return;
    }
    const u32 file = be32(key.data() + 4);
    const usize name_bytes = std::min<usize>(2 * usize{be16(key.data() + 12)}, key.size() - 14);
    const std::string name(reinterpret_cast<const char*>(key.data() + 14), name_bytes);
    const u32 type = be32(data.data());
    if (!items_.contains(file)) {
        add(FindingLevel::warning, "xattr-orphan",
            "The attributes file has an attribute of ID " + std::to_string(file) + ", which has no catalog record",
            offset);
    }
    if (type == kInlineData) {
        if (data.size() < 16 || be32(data.data() + 12) > data.size() - 16) {
            add(FindingLevel::problem, "xattr-record",
                "The inline attribute " + name_text(name) + " of " + describe(file) + " is longer than its record",
                offset);
        }
        return;
    }
    if (type == kForkData) {
        finish_attribute_fork();
        if (data.size() < 88) {
            add(FindingLevel::problem, "xattr-record", "The attributes file has a fork record that is too short",
                offset);
            return;
        }
        const ForkData fork = fork_data(data.data() + 8);
        pending_ = PendingFork{file, name, fork.size, fork.blocks, {}, 0, true};
        for (const auto& r : fork.extents) {
            if (r.second != 0) {
                pending_.runs.push_back(r);
                pending_.counted += r.second;
            }
        }
        return;
    }
    if (type == kExtentsData && data.size() >= 72) {
        if (!pending_.open || pending_.file != file || pending_.name != name ||
            be32(key.data() + 8) != pending_.counted) {
            add(FindingLevel::problem, "xattr-record",
                "The attributes file has an extents record of " + describe(file) +
                    " that does not follow its fork record",
                offset);
            return;
        }
        for (const auto& r : extent_record(data.data() + 8)) {
            if (r.second != 0) {
                pending_.runs.push_back(r);
                pending_.counted += r.second;
            }
        }
        return;
    }
    add(FindingLevel::problem, "xattr-record",
        "The attributes file has a record of the type " + hex(type, 8) + "h, which is not valid", offset);
}

/// Checks the attribute fork that the records before gave, and adds its runs to the ledger.
void HfsPlusChecker::finish_attribute_fork() {
    if (!pending_.open) {
        return;
    }
    pending_.open = false;
    const std::string what = "The attribute " + name_text(pending_.name) + " of " + describe(pending_.file);
    if (pending_.counted != pending_.blocks) {
        add(FindingLevel::problem, "fork-extents",
            what + " gives " + std::to_string(pending_.blocks) + " allocation blocks, but its extents hold " +
                std::to_string(pending_.counted));
    }
    if (pending_.size > u64{pending_.blocks} * block_size_) {
        add(FindingLevel::problem, "fork-size",
            what + " has " + std::to_string(pending_.size) + " bytes, but only " + std::to_string(pending_.blocks) +
                " allocation blocks");
    }
    for (const auto& [start, count] : pending_.runs) {
        if (u64{start} + count > blocks_) {
            add(FindingLevel::problem, "block-invalid",
                what + " uses blocks from block " + std::to_string(start) + ", which are not in the volume");
            continue;
        }
        ledger_.add(start, count, pending_.file);
    }
}

/// Turns UTF-16BE name bytes into UTF-8.
std::string HfsPlusChecker::name_text(const std::string& name) const {
    std::string out =
        utf16_bytes_to_utf8(std::span<const u8>(reinterpret_cast<const u8*>(name.data()), name.size()), true, true);
    std::replace(out.begin(), out.end(), '\0', '?');
    return out;
}

}  // namespace detail

/// Runs the HFS+ checker.
Result<ConsistencyReport> check_hfsplus(BlockSource& volume, const CheckOptions& options) {
    detail::HfsPlusChecker checker(volume, options);
    return checker.run();
}

/// Reads the signature of the volume header at byte 1024.
bool has_hfsplus_volume(BlockSource& volume) {
    std::array<u8, 2> signature{};
    if (volume.block_count() * volume.block_size() < detail::kHeaderOffset + 512 ||
        !volume.read_bytes(detail::kHeaderOffset, signature).ok()) {
        return false;
    }
    const u16 s = be16(signature.data());
    return s == detail::kHfsPlusSignature || s == detail::kHfsxSignature;
}

}  // namespace dc::fs
