// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// The base class of the FAT and exFAT checkers, and the FAT12, FAT16 and FAT32 checker (check_fat()).

#include "fat_checker.hpp"

#include "le_bytes.hpp"
#include "report_text.hpp"

#include <deckcast/fs/fat32.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <unordered_set>

namespace dc::fs {

namespace detail {

namespace {

static_assert(std::endian::native == std::endian::little, "load_fat() reads 32-bit FAT entries in place");

/// The bytes of one folder record.
constexpr usize kRecordBytes = 32;
/// The attribute bits of a folder record.
constexpr u8 kAttrVolumeId = 0x08;
constexpr u8 kAttrDirectory = 0x10;
constexpr u8 kAttrLongName = 0x0F;
/// The largest folder of FAT: 65536 records.
constexpr u64 kFolderMaxBytes = 65536 * kRecordBytes;
/// The bytes of a FAT copy that load_fat() compares in one read.
constexpr u64 kCompareChunk = u64{64} << 10U;
/// The FSInfo signatures.
constexpr u32 kFsinfoLead = 0x41615252;
constexpr u32 kFsinfoStruct = 0x61417272;
constexpr u32 kFsinfoTrail = 0xAA550000;

/// Gives the short name of a record as text: the name, then a dot and the extension when there is one.
std::string short_text(const u8* r) {
    std::string name;
    for (usize i = 0; i < 8 && r[i] != ' '; ++i) {
        name += static_cast<char>(i == 0 && r[i] == 0x05 ? 0xE5 : r[i]);
    }
    std::string ext;
    for (usize i = 8; i < 11 && r[i] != ' '; ++i) {
        ext += static_cast<char>(r[i]);
    }
    return ext.empty() ? name : name + "." + ext;
}

/// Tells if the 11 bytes of a short name have only the characters that the specification permits.
bool short_name_valid(const u8* r) noexcept {
    if (r[0] == ' ') {
        return false;
    }
    for (usize i = 0; i < 11; ++i) {
        const u8 c = r[i];
        if ((c < 0x20 && !(i == 0 && c == 0x05)) || (c >= 'a' && c <= 'z') ||
            std::strchr("\"*+,./:;<=>?[\\]|", c) != nullptr) {
            return false;
        }
    }
    return true;
}

}  // namespace

// ----- FatTableChecker -----

/// Encodes each unit as one, two or three bytes; the names of FAT and exFAT are UCS-2.
std::string FatTableChecker::name_text(std::u16string_view units) {
    std::string out;
    for (const char16_t unit : units) {
        const u16 c = static_cast<u16>(unit);
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6U));
            out += static_cast<char>(0x80 | (c & 0x3FU));
        } else {
            const u16 v = (c >= 0xD800 && c < 0xE000) ? 0xFFFD : c;
            out += static_cast<char>(0xE0 | (v >> 12U));
            out += static_cast<char>(0x80 | ((v >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (v & 0x3FU));
        }
    }
    return out;
}

/// Puts a slash between the folder and the name, with one slash after the root folder.
std::string FatTableChecker::child_path(const std::string& folder, const std::string& name) {
    return folder == "/" ? "/" + name : folder + "/" + name;
}

/// Reads the entries of the first FAT: 32-bit entries go straight into fat_ (the volume is little-endian like the
/// systems that DeckCast runs on, which the build checks), 12-bit and 16-bit entries (at most 128 KiB) through a
/// buffer. Then it compares each other copy with the bytes of the first in chunks of 64 KiB, so that no large
/// buffer is needed for the copies.
Result<void> FatTableChecker::load_fat(u64 offset, u64 bytes, u32 copies, u64 stride) {
    const u64 entries = u64{clusters_} + 2;
    u64 need = entry_bits_ == 12 ? (entries * 3 + 1) / 2 : entries * (entry_bits_ / 8);
    need = std::min(need, bytes);
    if (need > options().max_metadata_bytes) {
        return fail(ErrorCode::unsupported, "The FAT has " + std::to_string(need) + " bytes, more than the limit");
    }
    std::vector<u8> raw;
    std::span<const u8> first;
    if (entry_bits_ == 32) {
        fat_.assign(static_cast<usize>(entries), 0);
        const auto out = std::span<u8>(reinterpret_cast<u8*>(fat_.data()), static_cast<usize>(need));
        if (auto r = read(offset, out); !r.ok()) {
            return r.error();
        }
        first = out;
    } else {
        raw.resize(static_cast<usize>(need));
        if (auto r = read(offset, raw); !r.ok()) {
            return r.error();
        }
        first = raw;
    }
    std::vector<u8> chunk;
    for (u32 copy = 1; copy < copies; ++copy) {
        for (u64 at = 0; at < need; at += kCompareChunk) {
            chunk.resize(static_cast<usize>(std::min(kCompareChunk, need - at)));
            if (auto r = read(offset + copy * stride + at, chunk); !r.ok()) {
                add(FindingLevel::problem, "fat-copy-read", "FAT " + std::to_string(copy + 1) + " cannot be read",
                    offset + copy * stride + at);
                break;
            }
            const auto mine = first.subspan(static_cast<usize>(at), chunk.size());
            const auto mismatch = std::mismatch(chunk.begin(), chunk.end(), mine.begin());
            if (mismatch.first != chunk.end()) {
                const u64 byte = at + static_cast<u64>(mismatch.first - chunk.begin());
                const u64 cluster = entry_bits_ == 12 ? byte * 2 / 3 : byte / (entry_bits_ / 8);
                add(FindingLevel::problem, "fat-copies-differ",
                    "FAT " + std::to_string(copy + 1) + " is not the same as FAT 1, first at the entry of cluster " +
                        std::to_string(cluster),
                    offset + copy * stride + byte);
                break;
            }
        }
    }
    const usize n = static_cast<usize>(entries);
    if (entry_bits_ == 32) {
        if (bad_mark_ == 0x0FFFFFF7) {  // FAT32: the high 4 bits are reserved.
            for (auto& v : fat_) {
                v &= 0x0FFFFFFFU;
            }
        }
    } else if (entry_bits_ == 16) {
        fat_.assign(n, 0);
        for (usize i = 0; i < n && 2 * i + 1 < raw.size(); ++i) {
            fat_[i] = le16(raw.data() + 2 * i);
        }
    } else {
        fat_.assign(n, 0);
        for (usize i = 0; i < n; ++i) {
            const usize at = i + i / 2;
            if (at + 1 >= raw.size()) {
                break;
            }
            const u16 v = le16(raw.data() + at);
            fat_[i] = (i & 1U) != 0 ? (v >> 4U) : (v & 0x0FFFU);
        }
    }
    return {};
}

/// Keeps the path and gives its index.
u64 FatTableChecker::add_owner(std::string path) {
    owners_.push_back(std::move(path));
    return owners_.size() - 1;
}

/// Gives the path in quotes.
std::string FatTableChecker::describe(u64 owner) const {
    return owner < owners_.size() ? "\"" + owners_[static_cast<usize>(owner)] + "\"" : "a file";
}

/// Walks the FAT from the first cluster. The search of Brent keeps one cluster (the tortoise) and moves it to the
/// current cluster after 1, 2, 4, ... steps; a loop brings the chain back to it.
u64 FatTableChecker::follow_chain(u32 first, u64 owner, u64 entry_offset, std::vector<u32>* clusters) {
    if (clusters != nullptr) {
        clusters->clear();
    }
    if (!in_heap(first)) {
        add(FindingLevel::problem, "entry-cluster-invalid",
            describe(owner) + " starts at cluster " + std::to_string(first) + ", which is not in the volume",
            entry_offset);
        return 0;
    }
    u64 count = 0;
    u64 run_first = first;
    u64 run_count = 0;
    u32 tortoise = first;
    u64 power = 1;
    u64 steps = 0;
    u32 c = first;
    for (;;) {
        ++count;
        if (clusters != nullptr) {
            clusters->push_back(c);
        }
        if (run_count != 0 && c == run_first + run_count) {
            ++run_count;
        } else {
            ledger_.add(run_first, run_count, owner);
            run_first = c;
            run_count = 1;
        }
        const u32 v = fat_[c];
        if (is_end(v)) {
            break;
        }
        if (v == 0) {
            add(FindingLevel::problem, "chain-free",
                "The cluster chain of " + describe(owner) + " reaches cluster " + std::to_string(c) +
                    ", which the FAT gives as free",
                cluster_offset(c));
            break;
        }
        if (is_bad(v)) {
            add(FindingLevel::problem, "chain-bad",
                "The cluster chain of " + describe(owner) + " has cluster " + std::to_string(c) +
                    ", which the FAT marks as bad",
                cluster_offset(c));
            break;
        }
        if (!in_heap(v)) {
            add(FindingLevel::problem, "chain-invalid",
                "The cluster chain of " + describe(owner) + " goes from cluster " + std::to_string(c) + " to " +
                    hex(v, static_cast<int>(entry_bits_ / 4)) + "h, which is not a cluster of the volume",
                cluster_offset(c));
            break;
        }
        if (steps == power) {
            tortoise = c;
            power *= 2;
            steps = 0;
        }
        c = v;
        ++steps;
        if (c == tortoise) {
            add(FindingLevel::problem, "chain-loop",
                "The cluster chain of " + describe(owner) + " comes back to cluster " + std::to_string(c),
                cluster_offset(c));
            break;
        }
    }
    ledger_.add(run_first, run_count, owner);
    return count;
}

/// Checks that the run is in the volume, then adds it.
bool FatTableChecker::add_run(u32 first, u64 count, u64 owner, u64 entry_offset) {
    if (count == 0) {
        return true;
    }
    if (!in_heap(first) || first + count > u64{clusters_} + 2) {
        add(FindingLevel::problem, "entry-cluster-invalid",
            describe(owner) + " has " + std::to_string(count) + " clusters from cluster " + std::to_string(first) +
                ", past the end of the volume",
            entry_offset);
        return false;
    }
    ledger_.add(first, count, owner);
    return true;
}

/// Compares the bytes of the chain with the size.
void FatTableChecker::check_chain_size(u64 chain_clusters, u64 size, u64 owner, u64 entry_offset) {
    const u64 needed = (size + cluster_bytes_ - 1) / cluster_bytes_;
    if (chain_clusters < needed) {
        add(FindingLevel::problem, "chain-short",
            describe(owner) + " has " + std::to_string(size) + " bytes, but its chain has only " +
                std::to_string(chain_clusters) + " clusters: the end of the file is missing",
            entry_offset);
    } else if (chain_clusters > needed) {
        add(FindingLevel::warning, "chain-long",
            describe(owner) + " has " + std::to_string(size) + " bytes, but its chain has " +
                std::to_string(chain_clusters) + " clusters, more than the " + std::to_string(needed) + " it needs",
            entry_offset);
    }
}

/// Checks the fields of the date and the time; 0 means that the field is not set.
void FatTableChecker::check_dos_time(u16 date, u16 time, u64 owner, const char* what, u64 entry_offset) {
    if (!options().forensic || (date == 0 && time == 0)) {
        return;
    }
    const u32 month = (date >> 5U) & 0x0FU;
    const u32 day = date & 0x1FU;
    const u32 hour = time >> 11U;
    const u32 minute = (time >> 5U) & 0x3FU;
    const u32 second = (time & 0x1FU) * 2;
    if (month == 0 || month > 12 || day == 0 || hour > 23 || minute > 59 || second > 59) {
        add(FindingLevel::info, "date-invalid",
            describe(owner) + " has a " + what + " date or time that is not possible (" + hex(date, 4) + "h " +
                hex(time, 4) + "h): a tool can have written it",
            entry_offset);
    }
}

/// Adds the reserved clusters 0 and 1, then compares.
void FatTableChecker::check_clusters(std::span<const u8> bitmap, std::vector<LedgerExtent> reserved) {
    reserved.push_back({0, 2, 0});
    check_allocation(
        ledger_, bitmap, u64{clusters_} + 2, reserved, [this](u64 owner) { return describe(owner); },
        [this](u64 cluster) { return cluster_offset(cluster); });
    // Clusters 0 and 1 are not clusters of the data region.
    report_.stats.cluster_bytes = cluster_bytes_;
    report_.stats.clusters = clusters_;
    report_.stats.clusters_marked -= std::min<u64>(report_.stats.clusters_marked, 2);
    report_.stats.clusters_found -= std::min<u64>(report_.stats.clusters_found, 2);
}

// ----- FatChecker -----

/// Reads the boot sector, then runs the passes.
Result<void> FatChecker::check() {
    std::array<u8, 512> boot{};
    if (auto r = read(0, boot); !r.ok()) {
        return r.error();
    }
    auto parsed = parse_fat_bpb(boot);
    if (!parsed.ok()) {
        return parsed.error();
    }
    bpb_ = parsed.value();
    report_.file_system = to_string(bpb_.type);
    clusters_ = bpb_.clusters;
    cluster_bytes_ = u64{bpb_.sector_bytes} * bpb_.cluster_sectors;
    fat_offset_ = u64{bpb_.reserved} * bpb_.sector_bytes;
    root_offset_ = fat_offset_ + u64{bpb_.fats} * bpb_.fat_sectors * bpb_.sector_bytes;
    const u64 root_bytes = u64{bpb_.root_entries} * kRecordBytes;
    heap_offset_ = root_offset_ + (root_bytes + bpb_.sector_bytes - 1) / bpb_.sector_bytes * bpb_.sector_bytes;
    entry_bits_ = bpb_.type == FatType::fat12 ? 12 : bpb_.type == FatType::fat16 ? 16 : 32;
    bad_mark_ = bpb_.type == FatType::fat12 ? 0xFF7 : bpb_.type == FatType::fat16 ? 0xFFF7 : 0x0FFFFFF7;
    media_ = boot[21];
    const usize ext = bpb_.type == FatType::fat32 ? 64 : 36;
    if (boot[ext + 2] == 0x29) {
        report_.label = short_text(boot.data() + ext + 7);
    }

    if (auto r = check_boot(boot); !r.ok()) {
        return r.error();
    }
    const u64 fat_bytes = u64{bpb_.fat_sectors} * bpb_.sector_bytes;
    if (auto r = load_fat(fat_offset_, fat_bytes, bpb_.fats, fat_bytes); !r.ok()) {
        return r.error();
    }
    check_fat_entries();
    progress(0.1);

    visited_.assign(static_cast<usize>((u64{clusters_} + 2 + 7) / 8), 0);
    std::vector<Folder> todo;
    const u32 root_cluster = bpb_.type == FatType::fat32 ? bpb_.root_cluster : 0;
    if (root_cluster != 0) {
        visited_[root_cluster / 8] |= static_cast<u8>(1U << (root_cluster % 8));
    }
    todo.push_back(Folder{root_cluster, 0, add_owner("/"), "/"});
    u64 done = 0;
    while (!todo.empty()) {
        if (stopped()) {
            return {};
        }
        const Folder folder = std::move(todo.back());
        todo.pop_back();
        if (auto r = check_folder(folder, todo); !r.ok()) {
            return r.error();
        }
        ++done;
        progress(0.1 + 0.8 * static_cast<f64>(done) / static_cast<f64>(done + todo.size()));
    }
    std::vector<u8> bitmap;
    std::vector<LedgerExtent> reserved;
    scan_fat(bitmap, reserved);
    check_clusters(bitmap, std::move(reserved));
    return {};
}

/// Checks the fields that parse_fat_bpb() does not need, then FSInfo and the backup boot sector of FAT32.
Result<void> FatChecker::check_boot(std::span<const u8> boot) {
    if (boot[510] != 0x55 || boot[511] != 0xAA) {
        add(FindingLevel::warning, "boot-signature", "The boot sector does not end with 55h AAh", 510);
    }
    if (bpb_.sectors * bpb_.sector_bytes > source_bytes()) {
        add(FindingLevel::problem, "boot-size",
            "The boot sector gives " + std::to_string(bpb_.sectors * bpb_.sector_bytes) +
                " bytes, but the source has only " + std::to_string(source_bytes()) +
                " bytes: the end of the volume is missing",
            0);
    }
    if (media_ != 0xF0 && media_ < 0xF8) {
        add(FindingLevel::warning, "boot-media", "The media byte " + hex(media_, 2) + "h is not a valid value", 21);
    }
    if (bpb_.type != FatType::fat32) {
        return {};
    }
    const u32 sb = bpb_.sector_bytes;
    const u32 fsinfo = le16(boot.data() + 48);
    if (fsinfo != 0 && fsinfo != 0xFFFF && fsinfo < bpb_.reserved) {
        std::vector<u8> f(sb);
        if (read(u64{fsinfo} * sb, f).ok() && le32(f.data()) == kFsinfoLead && le32(f.data() + 484) == kFsinfoStruct &&
            le32(f.data() + 508) == kFsinfoTrail) {
            fsinfo_offset_ = u64{fsinfo} * sb;
            fsinfo_free_ = le32(f.data() + 488);
            fsinfo_next_ = le32(f.data() + 492);
            if (fsinfo_next_ != 0xFFFFFFFF && !in_heap(fsinfo_next_)) {
                add(FindingLevel::warning, "fsinfo-next-free",
                    "FSInfo gives cluster " + std::to_string(fsinfo_next_) +
                        " as the next free cluster, which is not in the volume",
                    fsinfo_offset_ + 492);
            }
        } else {
            add(FindingLevel::warning, "fsinfo-invalid", "The FSInfo sector does not have its three signatures",
                u64{fsinfo} * sb);
        }
    }
    const u32 backup = le16(boot.data() + 50);
    if (backup == 0 || backup == 0xFFFF || backup >= bpb_.reserved) {
        add(FindingLevel::info, "boot-backup-missing", "The FAT32 volume has no backup boot sector", 50);
        return {};
    }
    std::array<u8, 512> copy{};
    if (!read(u64{backup} * sb, copy).ok()) {
        add(FindingLevel::warning, "boot-backup-differs", "The backup boot sector cannot be read", u64{backup} * sb);
    } else if (!std::equal(copy.begin(), copy.end(), boot.begin())) {
        add(FindingLevel::warning, "boot-backup-differs",
            "The backup boot sector (sector " + std::to_string(backup) + ") is not the same as the boot sector",
            u64{backup} * sb);
    }
    return {};
}

/// Entry 0 holds the media byte, entry 1 the shutdown bits (FAT16 and FAT32).
void FatChecker::check_fat_entries() {
    const u32 mask = bpb_.type == FatType::fat12 ? 0xFFF : bpb_.type == FatType::fat16 ? 0xFFFF : 0x0FFFFFFF;
    if ((fat_[0] & 0xFFU) != media_ || (fat_[0] | 0xFFU) != mask) {
        add(FindingLevel::warning, "fat-media",
            "FAT entry 0 (" + hex(fat_[0], static_cast<int>(entry_bits_ / 4)) + "h) does not hold the media byte " +
                hex(media_, 2) + "h",
            fat_offset_);
    }
    if (bpb_.type != FatType::fat12) {
        const u32 clean = bpb_.type == FatType::fat16 ? 0x8000 : 0x08000000;
        const u32 no_errors = bpb_.type == FatType::fat16 ? 0x4000 : 0x04000000;
        if ((fat_[1] & clean) == 0) {
            add(FindingLevel::warning, "volume-dirty",
                "The clean shutdown bit of FAT entry 1 is not set: the volume was not unmounted correctly",
                fat_offset_);
        }
        if ((fat_[1] & no_errors) == 0) {
            add(FindingLevel::warning, "volume-io-errors",
                "The hard error bit of FAT entry 1 is set: the system found a read or write error on the volume",
                fat_offset_);
        }
    }
}

/// One pass over the FAT: a cluster with a value that is not 0 is in use, a bad cluster is reserved, a value that is
/// not free, an end mark, bad or a cluster of the volume is not valid. The free count goes to FSInfo.
void FatChecker::scan_fat(std::vector<u8>& bitmap, std::vector<LedgerExtent>& reserved) {
    bitmap.assign(static_cast<usize>((u64{clusters_} + 2 + 7) / 8), 0);
    bitmap[0] |= 0x03;
    u32 free = 0;
    for (u32 c = 2; c < clusters_ + 2; ++c) {
        const u32 v = fat_[c];
        if (v == 0) {
            ++free;
            continue;
        }
        bitmap[c / 8] |= static_cast<u8>(1U << (c % 8));
        if (in_heap(v) || is_end(v)) {
            continue;
        }
        if (is_bad(v)) {
            if (!reserved.empty() && reserved.back().first + reserved.back().count == c) {
                ++reserved.back().count;
            } else {
                reserved.push_back({c, 1, 0});
            }
            continue;
        }
        add(FindingLevel::problem, "fat-entry-invalid",
            "FAT entry " + std::to_string(c) + " has the value " + hex(v, static_cast<int>(entry_bits_ / 4)) +
                "h, which is not free, an end mark, bad or a cluster of the volume",
            fat_offset_ + (entry_bits_ == 12 ? c + c / 2 : u64{c} * (entry_bits_ / 8)));
    }
    if (fsinfo_offset_ != 0 && fsinfo_free_ != 0xFFFFFFFF && free != fsinfo_free_) {
        add(FindingLevel::warning, "fsinfo-free-count",
            "FSInfo gives " + std::to_string(fsinfo_free_) + " free clusters, but the FAT has " + std::to_string(free),
            fsinfo_offset_ + 488);
    }
}

/// Reads the folder, then reads its records in order: long name records, then the short record that they belong to.
Result<void> FatChecker::check_folder(const Folder& folder, std::vector<Folder>& todo) {
    const bool root = folder.path == "/";
    std::vector<u8> bytes;
    std::vector<u32> chain;
    if (folder.cluster == 0) {
        bytes.resize(static_cast<usize>(u64{bpb_.root_entries} * kRecordBytes));
        if (auto r = read(root_offset_, bytes); !r.ok()) {
            add(FindingLevel::problem, "folder-read", "The root folder cannot be read", root_offset_);
            return {};
        }
    } else {
        (void)follow_chain(folder.cluster, folder.owner, cluster_offset(folder.cluster), &chain);
        const u64 max_clusters = std::max<u64>(1, kFolderMaxBytes / cluster_bytes_);
        if (chain.size() > max_clusters) {
            add(FindingLevel::warning, "folder-size",
                describe(folder.owner) + " has more than 65536 records; the check reads the first 65536",
                cluster_offset(folder.cluster));
            chain.resize(static_cast<usize>(max_clusters));
        }
        bytes.resize(static_cast<usize>(chain.size() * cluster_bytes_));
        for (usize i = 0; i < chain.size(); ++i) {
            const auto part = std::span<u8>(bytes).subspan(static_cast<usize>(i * cluster_bytes_),
                                                           static_cast<usize>(cluster_bytes_));
            if (auto r = read(cluster_offset(chain[i]), part); !r.ok()) {
                add(FindingLevel::problem, "folder-read",
                    describe(folder.owner) + " cannot be read at cluster " + std::to_string(chain[i]),
                    cluster_offset(chain[i]));
                bytes.resize(static_cast<usize>(i * cluster_bytes_));
                break;
            }
        }
    }
    const auto offset_of = [&](usize at) -> u64 {
        if (folder.cluster == 0) {
            return root_offset_ + at;
        }
        return cluster_offset(chain[static_cast<usize>(at / cluster_bytes_)]) + at % cluster_bytes_;
    };

    std::unordered_set<std::string> short_names;
    std::unordered_set<std::u16string> long_names;
    bool lfn_active = false;
    u32 lfn_expect = 0;
    u8 lfn_sum = 0;
    usize lfn_at = 0;
    std::vector<std::array<u16, 13>> lfn_parts;
    const auto lfn_orphan = [&] {
        if (lfn_active) {
            add(FindingLevel::warning, "lfn-orphan",
                "In " + describe(folder.owner) + ", long name records have no short record that they belong to",
                offset_of(lfn_at));
        }
        lfn_active = false;
        lfn_parts.clear();
    };
    bool dot = false;
    bool dotdot = false;

    for (usize at = 0; at + kRecordBytes <= bytes.size(); at += kRecordBytes) {
        const u8* r = bytes.data() + at;
        if (r[0] == 0x00) {
            break;
        }
        if (r[0] == 0xE5) {
            lfn_orphan();
            continue;
        }
        const u8 attr = r[11];
        if ((attr & 0x3FU) == kAttrLongName) {
            const u32 seq = r[0] & 0x1FU;
            if ((r[0] & 0x40U) != 0) {
                lfn_orphan();
                if (seq == 0 || seq > 20) {
                    add(FindingLevel::warning, "lfn-sequence",
                        "In " + describe(folder.owner) + ", a long name record has the number " + std::to_string(seq),
                        offset_of(at));
                    continue;
                }
                lfn_active = true;
                lfn_expect = seq;
                lfn_sum = r[13];
                lfn_at = at;
            } else if (!lfn_active || seq != lfn_expect - 1 || r[13] != lfn_sum) {
                if (lfn_active) {
                    add(FindingLevel::warning, "lfn-sequence",
                        "In " + describe(folder.owner) + ", the long name records are not in sequence", offset_of(at));
                } else {
                    lfn_active = true;
                    lfn_at = at;
                    lfn_orphan();
                }
                lfn_active = false;
                lfn_parts.clear();
                continue;
            } else {
                lfn_expect = seq;
            }
            std::array<u16, 13> part{};
            constexpr std::array<usize, 13> kAt{1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
            for (usize i = 0; i < 13; ++i) {
                part[i] = le16(r + kAt[i]);
            }
            lfn_parts.push_back(part);
            continue;
        }

        // A short record.
        std::array<char, 11> raw{};
        std::memcpy(raw.data(), r, 11);
        bool long_ok = false;
        std::u16string long_name;
        if (lfn_active) {
            if (lfn_expect == 1 && fat_short_name_checksum(raw) == lfn_sum) {
                long_ok = true;
                for (auto it = lfn_parts.rbegin(); it != lfn_parts.rend(); ++it) {
                    for (const u16 c : *it) {
                        if (c == 0x0000 || c == 0xFFFF) {
                            break;
                        }
                        long_name += static_cast<char16_t>(c);
                    }
                }
            } else if (lfn_expect == 1) {
                add(FindingLevel::warning, "lfn-checksum",
                    "In " + describe(folder.owner) + ", the long name of \"" + short_text(r) +
                        "\" has a checksum that does not agree with the short name",
                    offset_of(at));
            } else {
                lfn_orphan();
            }
        }
        lfn_active = false;
        lfn_parts.clear();

        if ((attr & (kAttrVolumeId | kAttrDirectory)) == kAttrVolumeId) {
            if (!root) {
                add(FindingLevel::warning, "label-place",
                    describe(folder.owner) + " has a volume label record; only the root folder can have one",
                    offset_of(at));
            } else if (++labels_ > 1) {
                add(FindingLevel::warning, "label-duplicate", "The root folder has more than one volume label record",
                    offset_of(at));
            } else {
                report_.label = short_text(r);
                while (!report_.label.empty() && report_.label.back() == ' ') {
                    report_.label.pop_back();
                }
            }
            continue;
        }
        const u32 cluster = (bpb_.type == FatType::fat32 ? u32{le16(r + 20)} << 16U : 0U) | le16(r + 26);
        const bool is_dot = std::memcmp(r, ".          ", 11) == 0;
        const bool is_dotdot = std::memcmp(r, "..         ", 11) == 0;
        if (is_dot || is_dotdot) {
            if (root) {
                add(FindingLevel::warning, "dot-in-root", "The root folder has a \".\" or \"..\" record",
                    offset_of(at));
                continue;
            }
            const u32 want = is_dot ? folder.cluster : folder.parent;
            if ((is_dot && at != 0) || (is_dotdot && at != kRecordBytes) || cluster != want) {
                add(FindingLevel::problem, "dot-entry",
                    "The \"" + std::string(is_dot ? "." : "..") + "\" record of " + describe(folder.owner) +
                        " points to cluster " + std::to_string(cluster) + ", not " + std::to_string(want),
                    offset_of(at));
            }
            (is_dot ? dot : dotdot) = true;
            continue;
        }

        std::string name;
        if (long_ok) {
            name = name_text(long_name);
        } else {
            name = short_text(r);
        }
        const u64 owner = add_owner(child_path(folder.path, name));
        const u64 off = offset_of(at);
        if (!short_name_valid(r)) {
            add(FindingLevel::warning, "name-short-invalid",
                describe(owner) + " has a short name with characters that FAT does not permit", off);
        }
        if (!short_names.insert(std::string(raw.data(), raw.size())).second) {
            add(FindingLevel::problem, "name-duplicate",
                describe(owner) + " has the same short name as another entry of the folder", off);
        }
        if (long_ok) {
            std::u16string key = long_name;
            for (auto& c : key) {
                if (c >= u'a' && c <= u'z') {
                    c = static_cast<char16_t>(c - 32);
                }
            }
            if (!long_names.insert(key).second) {
                add(FindingLevel::problem, "name-duplicate",
                    describe(owner) + " has the same long name as another entry of the folder", off);
            }
        }
        check_dos_time(le16(r + 16), le16(r + 14), owner, "creation", off);
        check_dos_time(le16(r + 24), le16(r + 22), owner, "modification", off);
        const u32 size = le32(r + 28);
        if ((attr & kAttrDirectory) != 0) {
            ++report_.stats.folders;
            if (size != 0) {
                add(FindingLevel::warning, "folder-size",
                    describe(owner) + " is a folder with the size " + std::to_string(size) + "; a folder has size 0",
                    off);
            }
            if (cluster == 0) {
                add(FindingLevel::problem, "folder-no-cluster", describe(owner) + " is a folder with no cluster", off);
                continue;
            }
            if (!in_heap(cluster)) {
                add(FindingLevel::problem, "entry-cluster-invalid",
                    describe(owner) + " starts at cluster " + std::to_string(cluster) + ", which is not in the volume",
                    off);
                continue;
            }
            if ((visited_[cluster / 8] & (1U << (cluster % 8))) != 0) {
                add(FindingLevel::problem, "folder-loop",
                    describe(owner) + " points to cluster " + std::to_string(cluster) +
                        ", which starts a folder that the check already read",
                    off);
                continue;
            }
            visited_[cluster / 8] |= static_cast<u8>(1U << (cluster % 8));
            todo.push_back(Folder{cluster, root ? 0 : folder.cluster, owner, child_path(folder.path, name)});
            continue;
        }
        ++report_.stats.files;
        if (cluster == 0) {
            if (size != 0) {
                add(FindingLevel::problem, "chain-short",
                    describe(owner) + " has " + std::to_string(size) + " bytes, but no cluster", off);
            }
            continue;
        }
        if (!in_heap(cluster)) {
            add(FindingLevel::problem, "entry-cluster-invalid",
                describe(owner) + " starts at cluster " + std::to_string(cluster) + ", which is not in the volume",
                off);
            continue;
        }
        check_chain_size(follow_chain(cluster, owner, off), size, owner, off);
    }
    lfn_orphan();
    if (!root && (!dot || !dotdot)) {
        add(FindingLevel::problem, "dot-entry",
            describe(folder.owner) + " has no \"" + std::string(!dot ? "." : "..") + "\" record",
            cluster_offset(folder.cluster));
    }
    return {};
}

}  // namespace detail

/// Runs the FAT checker.
Result<ConsistencyReport> check_fat(BlockSource& volume, const CheckOptions& options) {
    detail::FatChecker checker(volume, options);
    return checker.run();
}

}  // namespace dc::fs
