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

using namespace hfsplus;

/// The signatures of the volume header: "H+" (HFS+) and "HX" (HFSX).
constexpr u16 kHfsPlusSignature = 0x482B;
constexpr u16 kHfsxSignature = 0x4858;
/// The bits of the volume attributes.
constexpr u32 kIdsReused = 1U << 12U;
constexpr u32 kJournaled = 1U << 13U;
/// The catalog node IDs of the special files.
constexpr u32 kExtentsFile = 3;
constexpr u32 kCatalogFile = 4;
constexpr u32 kAllocationFile = 6;
constexpr u32 kStartupFile = 7;
constexpr u32 kAttributesFile = 8;
/// The bytes of a folder record and of a file record.
constexpr usize kFolderBytes = 88;
constexpr usize kFileBytes = 248;
/// The key compare type of HFSX with binary order (kHFSBinaryCompare).
constexpr u8 kBinaryCompare = 0xBC;
/// The flags of a catalog record with extended attributes and with an access control list.
constexpr u16 kHasAttributes = 0x0004;
constexpr u16 kHasSecurity = 0x0008;
/// The flags that a folder record can have: attributes, security, folder count, link chain, child link and date
/// added.
constexpr u16 kFolderFlags = 0x00FC;
/// The flag of a file record in a chain of hard links (kHFSHasLinkChainMask).
constexpr u16 kHasLinkChain = 0x0020;
/// The file type bits of a BSD mode, and the file types.
constexpr u16 kModeType = 0170000;
constexpr u16 kModeFifo = 0010000;
constexpr u16 kModeCharacter = 0020000;
constexpr u16 kModeFolder = 0040000;
constexpr u16 kModeBlock = 0060000;
constexpr u16 kModeFile = 0100000;
constexpr u16 kModeLink = 0120000;
constexpr u16 kModeSocket = 0140000;
/// The name lock of the Finder flags of a folder.
constexpr u16 kNameLocked = 0x1000;
/// The name of the attribute of an access control list.
constexpr std::string_view kSecurityAttribute = "com.apple.system.Security";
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

/// Gives the bit of the encodings bitmap of the volume header for a text encoding, or 64 for none.
u32 encoding_bit(u32 encoding) noexcept {
    if (encoding < 64) {
        return encoding;
    }
    if (encoding == 0x8C) {
        return 49;
    }
    if (encoding == 0x98) {
        return 48;
    }
    return encoding >= 128 && encoding < 192 ? encoding - 128 : 64;
}

/// A UTF-16 unit after the case fold of HFS+, with the range of units that the fold of a letter with a case can
/// give when the fold does not know the letter.
struct Folded {
    u16 unit{0};  ///< The unit after the fold. 0 is a character to ignore.
    u16 low{0};   ///< The lowest unit that the true fold can give.
    u16 high{0};  ///< The highest unit that the true fold can give.
};

/// The blocks of letters with a case that the fold does not know. The fold of a letter in a block gives a letter of
/// the same block (or ÿ for the block of Latin letters).
constexpr std::array<std::pair<u16, u16>, 9> kCaseBlocks{{{0x100, 0x24F},
                                                          {0x370, 0x3FF},
                                                          {0x400, 0x52F},
                                                          {0x531, 0x586},
                                                          {0x10A0, 0x10FF},
                                                          {0x1E00, 0x1FFF},
                                                          {0x2160, 0x217F},
                                                          {0x24B6, 0x24E9},
                                                          {0xFF21, 0xFF5A}}};

/// Folds a UTF-16 unit for the case-insensitive order of HFS+ (FastUnicodeCompare of TN1150).
Folded fold(u16 c) noexcept {
    /// Gives a unit with a known fold.
    const auto known = [](u16 unit) { return Folded{unit, unit, unit}; };
    if (c == 0) {
        return known(0xFFFF);  // TN1150: the NUL character sorts after all others.
    }
    if (c < 0x80) {
        return known(c >= 'A' && c <= 'Z' ? static_cast<u16>(c + 0x20) : c);
    }
    if ((c >= 0x200C && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x206A && c <= 0x206F) || c == 0xFEFF) {
        return known(0);
    }
    if (c < 0x100) {
        return known(c >= 0xC0 && c <= 0xDE && c != 0xD7 ? static_cast<u16>(c + 0x20) : c);
    }
    if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) {
        return known(static_cast<u16>(c + 0x20));
    }
    if (c >= 0x410 && c <= 0x42F) {
        return known(static_cast<u16>(c + 0x20));
    }
    if (c >= 0x400 && c <= 0x40F) {
        return known(static_cast<u16>(c + 0x50));
    }
    for (const auto& [low, high] : kCaseBlocks) {
        if (c >= low && c <= high) {
            return Folded{c, low == 0x100 ? u16{0xFF} : low, high};
        }
    }
    return known(c);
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
    // Two units with a fold that is not known give a known order when the ranges of their folds do not overlap.
    usize i = 0;
    usize j = 0;
    while (true) {
        Folded x;
        Folded y;
        while (i + 1 < a.size() && x.unit == 0) {
            x = fold(be16(a.data() + i));
            i += 2;
        }
        while (j + 1 < b.size() && y.unit == 0) {
            y = fold(be16(b.data() + j));
            j += 2;
        }
        if (x.unit != y.unit) {
            if (x.high < y.low) {
                return -1;
            }
            if (y.high < x.low) {
                return 1;
            }
            return HfsTreeChecker::kOrderUnknown;
        }
        if (x.unit == 0) {
            return 0;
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
    vh_ = vh;
    vh_read_ = vh;
    extents_tree_ = &extents_;
    hfsx_ = signature == kHfsxSignature;
    report_.file_system = hfsx_ ? "HFSX" : "HFS+";
    const u16 version = be16(vh.data() + 2);
    report_.version = std::to_string(version);
    if (version != (hfsx_ ? 5 : 4)) {
        add(FindingLevel::warning, "header-version",
            "The volume header gives the version " + std::to_string(version) + " for the signature " +
                (hfsx_ ? "HX" : "H+"),
            kHeaderOffset);
        if (repairing()) {
            put_be16(vh_.data() + 2, hfsx_ ? 5 : 4);
            fix("header-version", std::string("Set the version of the volume header to ") + (hfsx_ ? "5" : "4"),
                kHeaderOffset);
        }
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
    if (repairing() && journal_pending_) {
        return fail(ErrorCode::unsupported,
                    "The journal of the volume must be replayed first: mount the volume in macOS, or run fsck_hfs");
    }
    if (stopped()) {
        return {};
    }

    // The extents overflow file: its own runs are only in the volume header.
    progress(0.05);
    const ForkData extents = fork_data(vh.data() + 192);
    extents_.kind = TreeKind::extents;
    extents_.name = "extents overflow";
    extents_.expected_max_key = kExtentKeyBytes;
    const BlockRuns extent_runs = add_fork(kExtentsFile, kDataFork, extents.size, extents.blocks, extents.extents);
    if (extents.size != 0 && load_tree(extents_, extent_runs, extents.size)) {
        check_tree(extents_);
    }

    // The catalog file, the allocation file and the startup file, with their overflow extents.
    progress(0.15);
    const ForkData catalog = fork_data(vh.data() + 272);
    catalog_.kind = TreeKind::catalog;
    catalog_.name = "catalog";
    catalog_.expected_max_key = kCatalogKeyBytes;
    const BlockRuns catalog_runs = add_fork(kCatalogFile, kDataFork, catalog.size, catalog.blocks, catalog.extents);
    const ForkData allocation = fork_data(vh.data() + 112);
    const BlockRuns allocation_runs =
        add_fork(kAllocationFile, kDataFork, allocation.size, allocation.blocks, allocation.extents);
    const ForkData startup = fork_data(vh.data() + 432);
    (void)add_fork(kStartupFile, kDataFork, startup.size, startup.blocks, startup.extents);
    const ForkData attrs = fork_data(vh.data() + 352);
    attributes_.kind = TreeKind::attributes;
    attributes_.name = "attributes";
    attributes_.expected_max_key = kAttributeKeyBytes;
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

    // fsck_hfs repairs a clump size of more than a quarter of the volume (the default clump sizes and the clump
    // sizes of the special files), a default clump size of 0, and an encodings bitmap without the encoding of a name of
    // the catalog.
    const u64 clump_limit = u64{blocks_ / 4} * block_size_;
    const u32 clump_default = static_cast<u32>(
        std::max<u64>(block_size_, std::min<u64>(kDefaultClump, clump_limit) / block_size_ * block_size_));
    for (const usize at : {56U, 60U, 112U + 8U, 192U + 8U, 272U + 8U, 352U + 8U}) {
        const u32 clump = be32(vh.data() + at);
        const bool special = at > 60;
        const bool tree_file = at > 120;
        if (clump <= clump_limit && (clump != 0 || special) && (tree_file || clump % block_size_ == 0)) {
            continue;
        }
        add(FindingLevel::warning, "header-field",
            "The volume header gives the clump size " + std::to_string(clump) + " at byte " + std::to_string(at) +
                ": it is more than a quarter of the volume, not a multiple of the block size, or a default clump "
                "size of 0",
            kHeaderOffset);
        if (may_fix()) {
            put_be32(vh_.data() + at, clump_default);
            fix("header-field",
                "Set the clump size at byte " + std::to_string(at) + " of the volume header to " +
                    std::to_string(clump_default),
                kHeaderOffset);
        }
    }
    if (const u64 missing = encodings_ & ~be64(vh.data() + 72); missing != 0) {
        add(FindingLevel::warning, "header-field",
            "The encodings bitmap of the volume header (" + hex(be64(vh.data() + 72), 16) +
                "h) does not have the encodings of all names (" + hex(encodings_, 16) + "h)",
            kHeaderOffset);
        if (may_fix()) {
            put_be64(vh_.data() + 72, be64(vh.data() + 72) | encodings_);
            fix("header-field", "Added the encodings of the names to the encodings bitmap of the volume header",
                kHeaderOffset);
        }
    }

    progress(0.6);
    check_hard_links();
    check_hierarchy(be32(vh.data() + 32), be32(vh.data() + 36), be32(vh.data() + 64), (attributes & kIdsReused) != 0);

    progress(0.7);
    if (attrs.size != 0 && load_tree(attributes_, attribute_runs, attrs.size)) {
        check_tree(attributes_);
        finish_attribute_fork();
        if (!attributes_.damaged) {
            check_xattr_flags();
        }
    }
    check_overflow_orphans();
    check_tree_clumps(vh);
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
        bitmap_places_.emplace_back(block_offset(start), n);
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
    if (repairing()) {
        for (BTree* tree : {&extents_, &catalog_, &attributes_}) {
            (void)rebuild_tree(*tree);
        }
        write_bitmap();
        write_header(volume_bytes);
    }
    progress(1.0);
    return {};
}

/// Compares the fields of the backup volume header that do not change while the volume is in use. When the backup
/// agrees on the signature and the size, the fields that differ come from the backup.
void HfsPlusChecker::check_backup_header(std::span<u8> vh, u64 volume_bytes) {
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
        backup_differs_ = true;
        return;
    }
    // fsck_hfs repairs the creation date, the default clump sizes and the allocation file of the volume header when
    // they are not the same as in the backup. These fields change only when the volume is formatted or resized.
    for (const auto& [at, bytes] : {std::pair<usize, usize>{16, 4}, {56, 8}, {112, 80}}) {
        if (std::memcmp(backup.data() + at, vh.data() + at, bytes) == 0) {
            continue;
        }
        add(FindingLevel::warning, "backup-header-field",
            "The volume header and its backup give different values in the bytes " + std::to_string(at) + " to " +
                std::to_string(at + bytes - 1),
            kHeaderOffset + at);
        std::memcpy(vh.data() + at, backup.data() + at, bytes);
        if (repairing()) {
            std::memcpy(vh_.data() + at, backup.data() + at, bytes);
            fix("backup-header-field",
                "Copied the bytes " + std::to_string(at) + " to " + std::to_string(at + bytes - 1) +
                    " of the backup volume header to the volume header",
                kHeaderOffset + at);
        }
    }
}

/// Reads the journal info block and the journal header: the header must have its magic number, and its start and
/// end must be the same when no transaction waits.
void HfsPlusChecker::check_journal(u32 info_block) {
    std::array<u8, 512> info{};
    journal_pending_ = true;  // Until the journal is known to be empty.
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
        journal_pending_ = false;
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
        return;
    }
    journal_pending_ = false;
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
            return compare_catalog_keys(a, b, catalog_name,
                                        [this](auto x, auto y) { return compare_names(x, y, binary_); });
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
        drop_bad_record(extents_, "extent-record", offset);
        return;
    }
    const u8 fork = key[2];
    if (fork != kDataFork && fork != kResourceFork) {
        add(FindingLevel::problem, "extent-record",
            "The extents overflow file has a record with the fork type " + std::to_string(fork), offset);
        drop_bad_record(extents_, "extent-record", offset);
        return;
    }
    overflow_[{be32(key.data() + 4), fork}][be32(key.data() + 8)] = extent_record(data.data());
    if (current_record_ != kNoRecord) {
        overflow_records_[{be32(key.data() + 4), fork}][be32(key.data() + 8)] = current_record_;
    }
}

/// Decodes a folder, file or thread record of the catalog.
void HfsPlusChecker::catalog_leaf(std::span<const u8> key, std::span<const u8> data, u64 offset) {
    const auto name = catalog_name(key);
    if (!name || data.size() < 2) {
        add(FindingLevel::problem, "catalog-key", "The catalog has a record with a key that is not valid", offset);
        drop_bad_record(catalog_, "catalog-key", offset);
        return;
    }
    const u32 parent = be32(key.data() + 2);
    const std::string name_bytes(reinterpret_cast<const char*>(name->data()), name->size());
    const u16 type = be16(data.data());
    if (type == kFolderThread || type == kFileThread) {
        const auto tname = data.size() >= 10 ? catalog_name(data.subspan(2)) : std::nullopt;
        if (!tname || !name->empty()) {
            add(FindingLevel::problem, "thread-invalid", "The catalog has a thread record that is not valid", offset);
            drop_bad_record(catalog_, "thread-invalid", offset);
            return;
        }
        // fsck_hfs requires the exact length of a thread record: 10 bytes and the name.
        if (const usize exact = 10 + tname->size(); data.size() != exact) {
            add(FindingLevel::warning, "record-length",
                "The thread record of ID " + std::to_string(parent) + " has " + std::to_string(data.size()) +
                    " bytes of data, but its name needs " + std::to_string(exact),
                offset);
            if (may_fix() && current_record_ != kNoRecord) {
                trim_record(catalog_, current_record_, exact, "record-length");
                fix("record-length",
                    "Removed the bytes after the end of the thread record of ID " + std::to_string(parent), offset);
            }
        }
        add_thread(parent,
                   ThreadRecord{be32(data.data() + 4),
                                std::string(reinterpret_cast<const char*>(tname->data()), tname->size()), 0,
                                type == kFolderThread, current_record_},
                   offset);
        return;
    }
    if (type != kFolderRecord && type != kFileRecord) {
        add(FindingLevel::problem, "catalog-record",
            "The catalog has a record of the type " + std::to_string(type) + ", which is not valid", offset);
        drop_bad_record(catalog_, "catalog-record", offset);
        return;
    }
    const bool folder = type == kFolderRecord;
    if (data.size() < (folder ? kFolderBytes : kFileBytes)) {
        add(FindingLevel::problem, "catalog-record", "The catalog has a record that is too short", offset);
        drop_bad_record(catalog_, "catalog-record", offset);
        return;
    }
    const u8* d = data.data();
    CatalogItem item;
    item.parent = parent;
    item.name = name_bytes;
    item.folder = folder;
    item.offset = offset;
    item.record = current_record_;
    const u32 cnid = be32(d + 8);
    item_flags_[cnid] = be16(d + 2);
    // fsck_hfs requires zero in the flags of a folder record that have no use for a folder.
    if (const u16 flags = be16(d + 2); folder && (flags & ~kFolderFlags) != 0) {
        add(FindingLevel::warning, "catalog-reserved",
            "The folder record of ID " + std::to_string(cnid) + " has the flags " + hex(flags, 4) +
                "h, which set reserved bits",
            offset);
        item_flags_[cnid] = flags & kFolderFlags;
        if (may_fix() && current_record_ != kNoRecord) {
            edit_record16(catalog_, current_record_, 2, item_flags_[cnid]);
            fix("catalog-reserved", "Cleared the reserved flags of the folder record of ID " + std::to_string(cnid),
                offset);
        }
    }
    // fsck_hfs clears the name lock of the Finder flags of the root folder.
    if (folder && cnid == kRootFolder && (be16(d + 56) & kNameLocked) != 0) {
        add(FindingLevel::warning, "root-locked", "The name of the root folder is locked", offset);
        if (may_fix() && current_record_ != kNoRecord) {
            edit_record16(catalog_, current_record_, 56, static_cast<u16>(be16(d + 56) & ~kNameLocked));
            fix("root-locked", "Cleared the name lock of the root folder", offset);
        }
    }
    // fsck_hfs requires the exact length of a file record and of a folder record.
    if (const usize exact = folder ? kFolderBytes : kFileBytes; data.size() != exact) {
        add(FindingLevel::warning, "record-length",
            "The catalog record of ID " + std::to_string(cnid) + " has " + std::to_string(data.size()) +
                " bytes of data, but a " + (folder ? "folder" : "file") + " record has " + std::to_string(exact),
            offset);
        if (may_fix() && current_record_ != kNoRecord) {
            trim_record(catalog_, current_record_, exact, "record-length");
            fix("record-length", "Removed the bytes after the end of the catalog record of ID " + std::to_string(cnid),
                offset);
        }
    }
    // fsck_hfs requires a file type in the BSD mode that agrees with the kind of the record.
    const u16 mode = be16(d + 42);
    const u16 mode_type = mode & kModeType;
    // A mode of 0 has no BSD information. Any other mode must give a file type.
    const bool type_valid =
        mode == 0 || (folder ? mode_type == kModeFolder
                             : mode_type == kModeFile || mode_type == kModeLink || mode_type == kModeCharacter ||
                                   mode_type == kModeBlock || mode_type == kModeFifo || mode_type == kModeSocket);
    if (!type_valid) {
        add(FindingLevel::warning, "file-type",
            "The catalog record of ID " + std::to_string(cnid) + " has the file type " + hex(mode_type, 6) +
                "h in its mode, which is not valid for a " + (folder ? "folder" : "file"),
            offset);
        if (may_fix() && current_record_ != kNoRecord) {
            edit_record16(catalog_, current_record_, 42,
                          static_cast<u16>((mode & ~kModeType) | (folder ? kModeFolder : kModeFile)));
            fix("file-type",
                "Set the file type of the catalog record of ID " + std::to_string(cnid) + " to " +
                    (folder ? "folder" : "file"),
                offset);
        }
    }
    const u32 special = be32(d + 44);
    // The bit of the text encoding of the name. fsck_hfs gives Mac Farsi (8Ch) the bit 49, Mac Ukrainian (98h) the
    // bit 48, and the other encodings from 128 the bit of the encoding less 128. The encodings from 64 to 127, Mac
    // Unicode (7Eh) included, have no bit.
    if (const u32 bit = encoding_bit(be32(d + 80)); bit < 64) {
        encodings_ |= u64{1} << bit;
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
        if (current_record_ != kNoRecord) {
            fork_refs_[{cnid, kDataFork}] = ForkRef{current_record_, 88};
            fork_refs_[{cnid, kResourceFork}] = ForkRef{current_record_, 168};
        }
        if (std::memcmp(d + 48, "hlnk", 4) == 0 && std::memcmp(d + 52, "hfs+", 4) == 0) {
            ++links_["iNode" + std::to_string(special)];
            link_records_.emplace_back(cnid, "iNode" + std::to_string(special));
        } else if (std::memcmp(d + 48, "fdrp", 4) == 0 && std::memcmp(d + 52, "MACS", 4) == 0) {
            ++links_["dir_" + std::to_string(special)];
            link_records_.emplace_back(cnid, "dir_" + std::to_string(special));
        }
        link_counts_[cnid] = special;
        file_modes_[cnid] = type_valid ? mode : static_cast<u16>((mode & ~kModeType) | kModeFile);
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
    // An ordinary file has one link: only the inodes of the private folders have more. The special field of a
    // device file is its device number.
    std::set<u32> links;
    for (const auto& [link, target] : link_records_) {
        links.insert(link);
    }
    // fsck_hfs clears the link chain flag of a file or folder that is not a hard link and not an inode.
    for (auto& [cnid, flags] : item_flags_) {
        const auto item = items_.find(cnid);
        if ((flags & kHasLinkChain) == 0 || links.contains(cnid) || item == items_.end()) {
            continue;
        }
        const u32 inode_folder = item->second.folder ? private_folders : private_files;
        if (inode_folder != 0 && item->second.parent == inode_folder) {
            continue;
        }
        const char* kind = item->second.folder ? "folder" : "file";
        add(FindingLevel::warning, "link-chain-flag",
            std::string("The ") + kind + " " + describe(cnid) +
                " has the hard link chain flag, but it is not a hard link or an inode",
            item->second.offset);
        if (may_fix() && item->second.record != kNoRecord) {
            flags = static_cast<u16>(flags & ~kHasLinkChain);
            edit_record16(catalog_, item->second.record, 2, flags);
            fix("link-chain-flag",
                std::string("Cleared the hard link chain flag of the ") + kind + " " + describe(cnid),
                item->second.offset);
        }
    }
    for (const auto& [cnid, mode] : file_modes_) {
        const u32 count = link_counts_[cnid];
        const u16 type = mode & kModeType;
        const auto item = items_.find(cnid);
        if (count <= 1 || type == kModeCharacter || type == kModeBlock || links.contains(cnid) ||
            item == items_.end() || (private_files != 0 && item->second.parent == private_files)) {
            continue;
        }
        add(FindingLevel::warning, "file-link-count",
            "The file " + describe(cnid) + " gives " + std::to_string(count) + " links, but it is not a hard link",
            item->second.offset);
        if (may_fix() && item->second.record != kNoRecord) {
            edit_record32(catalog_, item->second.record, 44, 1);
            fix("file-link-count", "Set the link count of the file " + describe(cnid) + " to 1", item->second.offset);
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
        const auto named = links_.find(text);
        const u32 found = named == links_.end() ? 0 : named->second;
        const u32 count = link_counts_[cnid];
        if (found != count) {
            add(FindingLevel::warning, "hard-link-count",
                "The " + std::string(file ? "file" : "folder") + " " + text + " of the private folder gives " +
                    std::to_string(count) + " links, but " + std::to_string(found) + " hard links name it",
                items_.at(cnid).offset);
            if (may_fix() && found != 0 && items_.at(cnid).record != kNoRecord) {
                edit_record32(catalog_, items_.at(cnid).record, 44, found);
                fix("hard-link-count", "Set the link count of " + text + " to " + std::to_string(found),
                    items_.at(cnid).offset);
            }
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
    xattr_files_.insert(file);
    if (name == utf16be(kSecurityAttribute)) {
        security_files_.insert(file);
    }
    if (!items_.contains(file)) {
        add(FindingLevel::warning, "xattr-orphan",
            "The attributes file has an attribute of ID " + std::to_string(file) + ", which has no catalog record",
            offset);
        drop_bad_record(attributes_, "xattr-orphan", offset);
    }
    if (type == kInlineData) {
        if (data.size() < 16 || be32(data.data() + 12) > data.size() - 16) {
            add(FindingLevel::problem, "xattr-record",
                "The inline attribute " + name_text(name) + " of " + describe(file) + " is longer than its record",
                offset);
            drop_bad_record(attributes_, "xattr-record", offset);
        }
        return;
    }
    if (type == kForkData) {
        finish_attribute_fork();
        if (data.size() < 88) {
            add(FindingLevel::problem, "xattr-record", "The attributes file has a fork record that is too short",
                offset);
            drop_bad_record(attributes_, "xattr-record", offset);
            return;
        }
        const ForkData fork = fork_data(data.data() + 8);
        pending_ = PendingFork{file, name, fork.size, fork.blocks, {}, 0, true};
        pending_records_.assign(1, current_record_);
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
            drop_bad_record(attributes_, "xattr-record", offset);
            return;
        }
        pending_records_.push_back(current_record_);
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
    drop_bad_record(attributes_, "xattr-record", offset);
}

/// Checks that the clump sizes of the B-tree files in the volume header are multiples of the block size, and that
/// the next allocation block is on the volume.
void HfsPlusChecker::check_tree_clumps(std::span<const u8> vh) {
    // fsck_hfs sets a clump size of a B-tree file that is not a multiple of the block size to the clump size of the
    // header node of the tree. The two values can be different on a correct volume.
    const u64 limit = u64{blocks_ / 4} * block_size_;
    for (const auto& [tree, at] :
         {std::pair<const BTree*, usize>{&extents_, 200}, {&catalog_, 280}, {&attributes_, 360}}) {
        const u32 clump = be32(vh.data() + at);
        if (clump % block_size_ == 0) {
            continue;
        }
        const bool tree_valid =
            tree->loaded && tree->clump != 0 && tree->clump <= limit && tree->clump % block_size_ == 0;
        const u32 value = tree_valid ? tree->clump : std::max(block_size_, clump / block_size_ * block_size_);
        add(FindingLevel::warning, "header-field",
            "The volume header gives the clump size " + std::to_string(clump) + " for the " + std::string(tree->name) +
                " file, which is not a multiple of the block size",
            kHeaderOffset);
        if (may_fix()) {
            put_be32(vh_.data() + at, value);
            fix("header-field",
                "Set the clump size of the " + std::string(tree->name) + " file in the volume header to " +
                    std::to_string(value),
                kHeaderOffset);
        }
    }

    // fsck_hfs sets a next allocation block that is not on the volume to 0.
    if (const u32 next = be32(vh.data() + 52); next >= blocks_) {
        add(FindingLevel::warning, "header-field",
            "The volume header gives the next allocation block " + std::to_string(next) + ", but the volume has " +
                std::to_string(blocks_) + " blocks",
            kHeaderOffset);
        if (may_fix()) {
            put_be32(vh_.data() + 52, 0);
            fix("header-field", "Set the next allocation block of the volume header to 0", kHeaderOffset);
        }
    }
}

/// fsck_hfs counts the records with the attributes flag and with the security flag, and compares them with the files
/// that have attributes and an access control list in the attributes file.
void HfsPlusChecker::check_xattr_flags() {
    for (const auto& [cnid, flags] : item_flags_) {
        const auto item = items_.find(cnid);
        if (item == items_.end() || (cnid < kFirstUserId && cnid != kRootFolder)) {
            continue;
        }
        u16 want = flags & static_cast<u16>(~(kHasAttributes | kHasSecurity));
        want |= xattr_files_.contains(cnid) ? kHasAttributes : u16{0};
        want |= security_files_.contains(cnid) ? kHasSecurity : u16{0};
        if (want == flags) {
            continue;
        }
        add(FindingLevel::warning, "xattr-flags",
            "The flags of " + describe(cnid) +
                " do not tell if it has extended attributes and an access control list " +
                "as the attributes file does",
            item->second.offset);
        if (may_fix() && item->second.record != kNoRecord) {
            std::array<u8, 2> bytes{};
            put_be16(bytes.data(), want);
            edit_record(catalog_, item->second.record, 2, bytes);
            fix("xattr-flags", "Set the attribute flags of " + describe(cnid) + " from the attributes file",
                item->second.offset);
        }
    }
}

/// Checks the attribute fork that the records before gave, and adds its runs to the ledger.
void HfsPlusChecker::finish_attribute_fork() {
    if (!pending_.open) {
        return;
    }
    pending_.open = false;
    const std::string what = "The attribute " + name_text(pending_.name) + " of " + describe(pending_.file);
    bool outside = false;
    for (const auto& [start, count] : pending_.runs) {
        outside = outside || u64{start} + count > blocks_;
    }
    if (may_fix() &&
        (outside || pending_.counted != pending_.blocks || pending_.size > u64{pending_.blocks} * block_size_)) {
        for (const usize record : pending_records_) {
            drop_record(attributes_, record);
        }
        fix("xattr-record", "Removed " + what + ": its fork is not valid; the next pass frees its blocks", 0);
    }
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
