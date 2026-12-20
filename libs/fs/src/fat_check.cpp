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
#include <memory>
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
    fat_need_ = need;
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
                if (repairing()) {
                    // fsck.fat -a takes the first FAT.
                    fat_mark_all();
                    fix("fat-copies-differ", "Wrote FAT 1 to FAT " + std::to_string(copy + 1), offset + copy * stride);
                }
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

// ----- FatTableChecker: the repair mode -----

/// Grows the list to the owner and keeps the entry.
void FatTableChecker::set_ref(u64 owner, OwnerRef ref) {
    if (refs_.size() <= owner) {
        refs_.resize(static_cast<usize>(owner) + 1);
    }
    refs_[static_cast<usize>(owner)] = std::move(ref);
}

/// An owner without records has no entry.
const FatTableChecker::OwnerRef* FatTableChecker::ref_of(u64 owner) const noexcept {
    if (owner >= refs_.size() || refs_[static_cast<usize>(owner)].slots.empty()) {
        return nullptr;
    }
    return &refs_[static_cast<usize>(owner)];
}

/// FAT12 and FAT16 end marks have all bits set; FAT32 keeps the high 4 bits clear; exFAT uses FFFFFFFFh.
u32 FatTableChecker::end_mark() const noexcept {
    if (entry_bits_ == 12) {
        return 0xFFF;
    }
    if (entry_bits_ == 16) {
        return 0xFFFF;
    }
    return bad_mark_ == 0x0FFFFFF7 ? 0x0FFFFFFFU : 0xFFFFFFFFU;
}

/// Marks the 512-byte parts of the FAT that hold the bytes of the entry.
void FatTableChecker::fat_set(u32 cluster, u32 value) {
    if (cluster >= fat_.size()) {
        return;
    }
    fat_[cluster] = value;
    const u64 from = entry_bits_ == 12 ? cluster + cluster / 2 : u64{cluster} * (entry_bits_ / 8);
    const u64 to = from + (entry_bits_ == 12 ? 2 : entry_bits_ / 8);
    if (fat_dirty_.empty()) {
        fat_dirty_.assign(static_cast<usize>((fat_need_ + 511) / 512), 0);
    }
    for (u64 part = from / 512; part <= (to - 1) / 512 && part < fat_dirty_.size(); ++part) {
        fat_dirty_[static_cast<usize>(part)] = 1;
    }
}

/// Follows fat_ until an end, a value that is not a cluster or clusters_ steps.
u64 FatTableChecker::chain_length(u32 first) const noexcept {
    u64 n = 0;
    for (u32 c = first; in_heap(c) && n <= clusters_; c = fat_[c]) {
        ++n;
    }
    return n;
}

/// Puts each entry whose bytes are in the sector; a FAT12 entry can have one byte in the next sector, and FAT32 keeps
/// the high 4 bits that the volume has.
void FatTableChecker::encode_sector(u64 from, std::span<u8> sector) const {
    const u64 to = from + sector.size();
    const auto put = [&](u64 at, u8 value, u8 mask) {
        if (at >= from && at < to) {
            u8& b = sector[static_cast<usize>(at - from)];
            b = static_cast<u8>((b & ~mask) | (value & mask));
        }
    };
    if (entry_bits_ == 12) {
        const u64 first = from * 2 / 3 == 0 ? 0 : from * 2 / 3 - 1;
        for (u64 i = first; i < fat_.size() && i + i / 2 < to; ++i) {
            const u32 v = fat_[static_cast<usize>(i)];
            const u64 at = i + i / 2;
            if ((i & 1U) != 0) {
                put(at, static_cast<u8>(v << 4U), 0xF0);
                put(at + 1, static_cast<u8>(v >> 4U), 0xFF);
            } else {
                put(at, static_cast<u8>(v), 0xFF);
                put(at + 1, static_cast<u8>(v >> 8U), 0x0F);
            }
        }
        return;
    }
    const u64 width = entry_bits_ / 8;
    for (u64 i = from / width; i < fat_.size() && i * width < to; ++i) {
        u32 v = fat_[static_cast<usize>(i)];
        if (bad_mark_ == 0x0FFFFFF7 && i * width + 4 <= to) {
            v |= le32(sector.data() + (i * width - from)) & 0xF0000000U;
        }
        for (u64 k = 0; k < width; ++k) {
            put(i * width + k, static_cast<u8>(v >> (8 * k)), 0xFF);
        }
    }
}

/// Reads each changed part of the first FAT, puts the entries of fat_ in it and writes it to each copy.
Result<void> FatTableChecker::write_fat(u64 offset, u32 copies, u64 stride) {
    if (!fat_all_ && fat_dirty_.empty()) {
        return {};
    }
    const u64 parts = (fat_need_ + 511) / 512;
    std::vector<u8> sector;
    for (u64 part = 0; part < parts; ++part) {
        if (!fat_all_ && (part >= fat_dirty_.size() || fat_dirty_[static_cast<usize>(part)] == 0)) {
            continue;
        }
        sector.resize(static_cast<usize>(std::min<u64>(512, fat_need_ - part * 512)));
        if (auto r = read(offset + part * 512, sector); !r.ok()) {
            return r;
        }
        encode_sector(part * 512, sector);
        for (u32 copy = 0; copy < copies; ++copy) {
            if (auto r = patch(offset + copy * stride + part * 512, sector); !r.ok()) {
                return r;
            }
        }
    }
    fat_dirty_.clear();
    fat_all_ = false;
    return {};
}

/// A file keeps its entry with no cluster and size 0; a folder loses its entry, since a folder needs a cluster.
void FatTableChecker::clear_start(u64 owner, std::string_view code) {
    const OwnerRef* ref = repairing() ? ref_of(owner) : nullptr;
    if (ref == nullptr) {
        return;
    }
    const u64 at = ref->slots.back();
    if (ref->folder) {
        drop_entry(owner);
        fix(code, "Deleted the entry of the folder " + describe(owner) + ", which has no valid first cluster", at);
    } else {
        set_entry(owner, 0, 0);
        fix(code, "Set " + describe(owner) + " to an empty file, since its first cluster is not valid", at);
    }
}

/// Picks the owner to cut: never one without an entry (the root folder) or a reserved range, a file before a
/// folder, else the second owner. The same owner twice is a loop, which follow_chain() repairs.
void FatTableChecker::on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) {
    if (first_owner == second_owner) {
        return;
    }
    constexpr u64 kReserved = ~u64{0};
    const auto cuttable = [&](u64 owner) { return owner != kReserved && ref_of(owner) != nullptr; };
    u64 victim = second_owner;
    if (!cuttable(second_owner) ||
        (cuttable(first_owner) && ref_of(second_owner)->folder && !ref_of(first_owner)->folder)) {
        victim = first_owner;
    }
    if (!cuttable(victim)) {
        return;
    }
    shared_.push_back(SharedRange{victim, first, count});
}

/// Sorts the ranges by owner and cluster; walks the chain (or the run) of each owner once and cuts it at its first
/// cluster that is in one of its ranges, so that the clusters after it stay with the other owner.
void FatTableChecker::cut_shared() {
    std::sort(shared_.begin(), shared_.end(), [](const SharedRange& a, const SharedRange& b) {
        return a.owner != b.owner ? a.owner < b.owner : a.first < b.first;
    });
    for (usize i = 0; i < shared_.size();) {
        usize end = i;
        while (end < shared_.size() && shared_[end].owner == shared_[i].owner) {
            ++end;
        }
        const auto ranges = std::span<const SharedRange>(shared_).subspan(i, end - i);
        const auto inside = [&](u64 cluster) {
            auto it = std::upper_bound(ranges.begin(), ranges.end(), cluster,
                                       [](u64 c, const SharedRange& r) { return c < r.first; });
            return it != ranges.begin() && cluster < std::prev(it)->first + std::prev(it)->count;
        };
        const u64 owner = shared_[i].owner;
        const OwnerRef ref = *ref_of(owner);
        const u64 at = ref.slots.back();
        if (ref.contiguous) {
            const u64 keep = ranges.front().first > ref.first ? ranges.front().first - ref.first : 0;
            if (keep == 0) {
                clear_start(owner, "cross-link");
            } else {
                set_entry(owner, ref.first, keep * cluster_bytes_);
                fix("cross-link",
                    "Cut " + describe(owner) + " to " + std::to_string(keep) +
                        " clusters before the clusters that another file uses",
                    at);
            }
        } else if (inside(ref.first)) {
            clear_start(owner, "cross-link");
        } else {
            u64 steps = 0;
            for (u32 c = ref.first; in_heap(c) && steps <= clusters_; c = fat_[c], ++steps) {
                if (in_heap(fat_[c]) && inside(fat_[c])) {
                    fat_set(c, end_mark());
                    fix("cross-link",
                        "Ended the cluster chain of " + describe(owner) + " at cluster " + std::to_string(c) +
                            ", before the clusters that another file uses",
                        at);
                    break;
                }
            }
        }
        i = end;
    }
    shared_.clear();
}

/// Walks the FAT from the first cluster. The search of Brent keeps one cluster (the tortoise) and moves it to the
/// current cluster after 1, 2, 4, ... steps; a loop brings the chain back to it. In the repair mode each finding cuts
/// the chain: a link to a free cluster or a link that is not valid becomes the end of the chain, and a bad cluster or
/// the link that closes a loop is cut off.
u64 FatTableChecker::follow_chain(u32 first, u64 owner, u64 entry_offset, std::vector<u32>* clusters) {
    if (clusters != nullptr) {
        clusters->clear();
    }
    if (!in_heap(first)) {
        add(FindingLevel::problem, "entry-cluster-invalid",
            describe(owner) + " starts at cluster " + std::to_string(first) + ", which is not in the volume",
            entry_offset);
        clear_start(owner, "entry-cluster-invalid");
        return 0;
    }
    u64 count = 0;
    u64 run_first = first;
    u64 run_count = 0;
    u32 tortoise = first;
    u64 power = 1;
    u64 steps = 0;
    u32 c = first;
    u32 prev = 0;
    bool looped = false;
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
            if (repairing()) {
                fat_set(c, end_mark());
                fix("chain-free", "Ended the cluster chain of " + describe(owner) + " at cluster " + std::to_string(c),
                    cluster_offset(c));
            }
            break;
        }
        if (is_bad(v)) {
            add(FindingLevel::problem, "chain-bad",
                "The cluster chain of " + describe(owner) + " has cluster " + std::to_string(c) +
                    ", which the FAT marks as bad",
                cluster_offset(c));
            if (repairing()) {
                // The bad cluster leaves the chain: the cluster before it ends the chain.
                --count;
                --run_count;
                if (clusters != nullptr) {
                    clusters->pop_back();
                }
                if (count == 0) {
                    clear_start(owner, "chain-bad");
                } else {
                    fat_set(prev, end_mark());
                    fix("chain-bad",
                        "Ended the cluster chain of " + describe(owner) + " before the bad cluster " +
                            std::to_string(c),
                        cluster_offset(prev));
                }
            }
            break;
        }
        if (!in_heap(v)) {
            add(FindingLevel::problem, "chain-invalid",
                "The cluster chain of " + describe(owner) + " goes from cluster " + std::to_string(c) + " to " +
                    hex(v, static_cast<int>(entry_bits_ / 4)) + "h, which is not a cluster of the volume",
                cluster_offset(c));
            if (repairing()) {
                fat_set(c, end_mark());
                fix("chain-invalid",
                    "Ended the cluster chain of " + describe(owner) + " at cluster " + std::to_string(c),
                    cluster_offset(c));
            }
            break;
        }
        if (steps == power) {
            tortoise = c;
            power *= 2;
            steps = 0;
        }
        prev = c;
        c = v;
        ++steps;
        if (c == tortoise) {
            add(FindingLevel::problem, "chain-loop",
                "The cluster chain of " + describe(owner) + " comes back to cluster " + std::to_string(c),
                cluster_offset(c));
            if (repairing()) {
                fat_set(prev, end_mark());
                fix("chain-loop",
                    "Ended the cluster chain of " + describe(owner) + " at cluster " + std::to_string(prev) +
                        ", which linked back to cluster " + std::to_string(c),
                    cluster_offset(prev));
                looped = true;
            }
            break;
        }
    }
    ledger_.add(run_first, run_count, owner);
    if (looped) {
        // The walk went round the loop: count the chain again without it.
        count = chain_length(first);
        if (clusters != nullptr) {
            clusters->clear();
            for (u32 at = first; clusters->size() < count; at = fat_[at]) {
                clusters->push_back(at);
            }
        }
    }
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
        if (repairing() && in_heap(first) && ref_of(owner) != nullptr && !ref_of(owner)->folder) {
            const u64 keep = u64{clusters_} + 2 - first;
            set_entry(owner, first, keep * cluster_bytes_);
            fix("entry-cluster-invalid",
                "Cut " + describe(owner) + " to the " + std::to_string(keep) + " clusters in the volume", entry_offset);
        } else {
            clear_start(owner, "entry-cluster-invalid");
        }
        return false;
    }
    ledger_.add(first, count, owner);
    return true;
}

/// Compares the bytes of the chain with the size. In the repair mode a short chain sets the size of a file to its
/// chain (fsck.fat truncates the file); a long chain of a file frees the clusters after its end, and a folder (exFAT)
/// takes the size of its chain.
void FatTableChecker::check_chain_size(u64 chain_clusters, u64 size, u64 owner, u64 entry_offset) {
    const u64 needed = (size + cluster_bytes_ - 1) / cluster_bytes_;
    const OwnerRef* ref = repairing() ? ref_of(owner) : nullptr;
    if (chain_clusters < needed) {
        add(FindingLevel::problem, "chain-short",
            describe(owner) + " has " + std::to_string(size) + " bytes, but its chain has only " +
                std::to_string(chain_clusters) + " clusters: the end of the file is missing",
            entry_offset);
        if (ref != nullptr) {
            const u64 bytes = std::min<u64>(chain_clusters * cluster_bytes_, size_limit_);
            set_entry(owner, chain_clusters == 0 ? 0 : ref->first, bytes);
            fix("chain-short",
                "Set the size of " + describe(owner) + " to the " + std::to_string(bytes) + " bytes of its chain",
                entry_offset);
        }
    } else if (chain_clusters > needed) {
        add(FindingLevel::warning, "chain-long",
            describe(owner) + " has " + std::to_string(size) + " bytes, but its chain has " +
                std::to_string(chain_clusters) + " clusters, more than the " + std::to_string(needed) + " it needs",
            entry_offset);
        if (ref == nullptr || ref->contiguous) {
            return;
        }
        if (ref->folder) {
            set_entry(owner, ref->first, chain_clusters * cluster_bytes_);
            fix("chain-long", "Set the size of " + describe(owner) + " to its chain", entry_offset);
            return;
        }
        if (needed == 0) {
            u32 c = ref->first;
            for (u64 i = 0; i < chain_clusters && in_heap(c); ++i) {
                const u32 next = fat_[c];
                fat_set(c, 0);
                c = next;
            }
            set_entry(owner, 0, 0);
        } else {
            u32 c = ref->first;
            for (u64 i = 1; i < needed; ++i) {
                c = fat_[c];
            }
            u32 next = fat_[c];
            fat_set(c, end_mark());
            for (u64 i = needed; i < chain_clusters && in_heap(next); ++i) {
                const u32 after = fat_[next];
                fat_set(next, 0);
                next = after;
            }
        }
        fix("chain-long",
            "Freed the " + std::to_string(chain_clusters - needed) + " clusters after the end of " + describe(owner),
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
    if (repairing()) {
        cut_shared();
    }
    check_fsinfo();
    if (repairing()) {
        return write_fat(fat_offset_, bpb_.fats, fat_bytes);
    }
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
                if (repairing()) {
                    constexpr std::array<u8, 4> kUnknown{0xFF, 0xFF, 0xFF, 0xFF};
                    (void)patch(fsinfo_offset_ + 492, kUnknown);
                    fix("fsinfo-next-free", "Set the next free cluster of FSInfo to unknown", fsinfo_offset_ + 492);
                }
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
        if (repairing()) {
            if (auto r = patch(u64{backup} * sb, boot.first(512)); !r.ok()) {
                return r;
            }
            fix("boot-backup-differs", "Wrote the boot sector to the backup boot sector", u64{backup} * sb);
        }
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
        if (repairing()) {
            fat_set(0, (mask & ~0xFFU) | media_);
            fix("fat-media", "Wrote the media byte to FAT entry 0", fat_offset_);
        }
    }
    if (bpb_.type != FatType::fat12) {
        const u32 clean = bpb_.type == FatType::fat16 ? 0x8000 : 0x08000000;
        const u32 no_errors = bpb_.type == FatType::fat16 ? 0x4000 : 0x04000000;
        if ((fat_[1] & clean) == 0) {
            add(FindingLevel::warning, "volume-dirty",
                "The clean shutdown bit of FAT entry 1 is not set: the volume was not unmounted correctly",
                fat_offset_);
            if (repairing()) {
                fat_set(1, fat_[1] | clean);
                fix("volume-dirty", "Set the clean shutdown bit of FAT entry 1", fat_offset_);
            }
        }
        if ((fat_[1] & no_errors) == 0) {
            add(FindingLevel::warning, "volume-io-errors",
                "The hard error bit of FAT entry 1 is set: the system found a read or write error on the volume",
                fat_offset_);
            if (repairing()) {
                fat_set(1, fat_[1] | no_errors);
                fix("volume-io-errors", "Cleared the hard error bit of FAT entry 1", fat_offset_);
            }
        }
    }
}

/// One pass over the FAT: a cluster with a value that is not 0 is in use, a bad cluster is reserved, a value that is
/// not free, an end mark, bad or a cluster of the volume is not valid. No chain uses such a cluster (the walk ended
/// each chain that reached one), so the repair frees it.
void FatChecker::scan_fat(std::vector<u8>& bitmap, std::vector<LedgerExtent>& reserved) {
    bitmap.assign(static_cast<usize>((u64{clusters_} + 2 + 7) / 8), 0);
    bitmap[0] |= 0x03;
    for (u32 c = 2; c < clusters_ + 2; ++c) {
        const u32 v = fat_[c];
        if (v == 0) {
            continue;
        }
        if (!in_heap(v) && !is_end(v) && !is_bad(v)) {
            const u64 at = fat_offset_ + (entry_bits_ == 12 ? c + c / 2 : u64{c} * (entry_bits_ / 8));
            add(FindingLevel::problem, "fat-entry-invalid",
                "FAT entry " + std::to_string(c) + " has the value " + hex(v, static_cast<int>(entry_bits_ / 4)) +
                    "h, which is not free, an end mark, bad or a cluster of the volume",
                at);
            if (repairing()) {
                fat_set(c, 0);
                fix("fat-entry-invalid", "Freed cluster " + std::to_string(c), at);
                continue;
            }
        }
        bitmap[c / 8] |= static_cast<u8>(1U << (c % 8));
        if (is_bad(v)) {
            if (!reserved.empty() && reserved.back().first + reserved.back().count == c) {
                ++reserved.back().count;
            } else {
                reserved.push_back({c, 1, 0});
            }
        }
    }
}

/// Counts the free clusters of fat_ (after the repairs of the pass) and compares the count with FSInfo.
void FatChecker::check_fsinfo() {
    if (fsinfo_offset_ == 0 || fsinfo_free_ == 0xFFFFFFFF) {
        return;
    }
    u32 free = 0;
    for (u32 c = 2; c < clusters_ + 2; ++c) {
        free += fat_[c] == 0 ? 1U : 0U;
    }
    if (free == fsinfo_free_) {
        return;
    }
    add(FindingLevel::warning, "fsinfo-free-count",
        "FSInfo gives " + std::to_string(fsinfo_free_) + " free clusters, but the FAT has " + std::to_string(free),
        fsinfo_offset_ + 488);
    if (repairing()) {
        std::array<u8, 4> bytes{};
        put_le32(bytes.data(), free);
        (void)patch(fsinfo_offset_ + 488, bytes);
        fix("fsinfo-free-count", "Set the free count of FSInfo to " + std::to_string(free), fsinfo_offset_ + 488);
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
    std::vector<u64> lfn_slots;  // The offsets of the long name records of the name that is open.
    // In the repair mode, deletes the long name records that belong to no short record (fsck.fat does the same).
    const auto drop_lfn = [&](std::string_view code) {
        if (repairing() && !lfn_slots.empty()) {
            drop_records(lfn_slots);
            fix(code,
                "In " + describe(folder.owner) + ", deleted " + std::to_string(lfn_slots.size()) +
                    " long name records that belong to no file",
                lfn_slots.front());
        }
        lfn_slots.clear();
    };
    const auto lfn_orphan = [&] {
        if (lfn_active) {
            add(FindingLevel::warning, "lfn-orphan",
                "In " + describe(folder.owner) + ", long name records have no short record that they belong to",
                offset_of(lfn_at));
            drop_lfn("lfn-orphan");
        }
        lfn_active = false;
        lfn_parts.clear();
        lfn_slots.clear();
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
                    lfn_slots.push_back(offset_of(at));
                    drop_lfn("lfn-sequence");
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
                    lfn_slots.push_back(offset_of(at));
                    drop_lfn("lfn-sequence");
                } else {
                    lfn_active = true;
                    lfn_at = at;
                    lfn_slots.push_back(offset_of(at));
                    lfn_orphan();
                }
                lfn_active = false;
                lfn_parts.clear();
                lfn_slots.clear();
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
            lfn_slots.push_back(offset_of(at));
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
                drop_lfn("lfn-checksum");
            } else {
                lfn_orphan();
            }
        }
        lfn_active = false;
        lfn_parts.clear();
        std::vector<u64> slots;
        if (long_ok) {
            slots.swap(lfn_slots);
        }
        lfn_slots.clear();
        slots.push_back(offset_of(at));

        if ((attr & (kAttrVolumeId | kAttrDirectory)) == kAttrVolumeId) {
            if (!root) {
                add(FindingLevel::warning, "label-place",
                    describe(folder.owner) + " has a volume label record; only the root folder can have one",
                    offset_of(at));
                if (repairing()) {
                    drop_records(slots);
                    fix("label-place", "Deleted the volume label record of " + describe(folder.owner), slots.back());
                }
            } else if (++labels_ > 1) {
                add(FindingLevel::warning, "label-duplicate", "The root folder has more than one volume label record",
                    offset_of(at));
                if (repairing()) {
                    drop_records(slots);
                    fix("label-duplicate", "Deleted a second volume label record of the root folder", slots.back());
                }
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
                if (repairing()) {
                    drop_records(slots);
                    fix("dot-in-root", "Deleted a \".\" or \"..\" record of the root folder", slots.back());
                }
                continue;
            }
            const u32 want = is_dot ? folder.cluster : folder.parent;
            const bool place_ok = is_dot ? at == 0 : at == kRecordBytes;
            if (!place_ok || cluster != want) {
                add(FindingLevel::problem, "dot-entry",
                    "The \"" + std::string(is_dot ? "." : "..") + "\" record of " + describe(folder.owner) +
                        " points to cluster " + std::to_string(cluster) + ", not " + std::to_string(want),
                    offset_of(at));
                if (repairing() && place_ok) {
                    std::array<u8, 2> high{};
                    std::array<u8, 2> low{};
                    put_le16(high.data(), static_cast<u16>(want >> 16U));
                    put_le16(low.data(), static_cast<u16>(want));
                    (void)patch(slots.back() + 20, high);
                    (void)patch(slots.back() + 26, low);
                    fix("dot-entry",
                        "Set the \"" + std::string(is_dot ? "." : "..") + "\" record of " + describe(folder.owner) +
                            " to cluster " + std::to_string(want),
                        slots.back());
                }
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
        const bool is_folder = (attr & kAttrDirectory) != 0;
        if (repairing()) {
            set_ref(owner, OwnerRef{slots, cluster, is_folder, false});
        }
        if (!short_name_valid(r)) {
            add(FindingLevel::warning, "name-short-invalid",
                describe(owner) + " has a short name with characters that FAT does not permit", off);
        }
        bool duplicate = !short_names.insert(std::string(raw.data(), raw.size())).second;
        if (duplicate) {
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
                duplicate = true;
            }
        }
        if (duplicate && repairing()) {
            // fsck.fat -a gives the entry a new short name; the long name goes, since its checksum is of the old one.
            const auto fresh = free_short_name(short_names);
            short_names.insert(std::string(fresh.data(), fresh.size()));
            drop_records(std::span<const u64>(slots).first(slots.size() - 1));
            (void)patch(off, std::span<const u8>(reinterpret_cast<const u8*>(fresh.data()), fresh.size()));
            fix("name-duplicate",
                "Renamed " + describe(owner) + " to " + short_text(reinterpret_cast<const u8*>(fresh.data())), off);
            set_ref(owner, OwnerRef{{off}, cluster, is_folder, false});
        }
        check_dos_time(le16(r + 16), le16(r + 14), owner, "creation", off);
        check_dos_time(le16(r + 24), le16(r + 22), owner, "modification", off);
        const u32 size = le32(r + 28);
        if (is_folder) {
            ++report_.stats.folders;
            if (size != 0) {
                add(FindingLevel::warning, "folder-size",
                    describe(owner) + " is a folder with the size " + std::to_string(size) + "; a folder has size 0",
                    off);
                if (repairing()) {
                    const std::array<u8, 4> zero{};
                    (void)patch(off + 28, zero);
                    fix("folder-size", "Set the size of the folder " + describe(owner) + " to 0", off);
                }
            }
            if (cluster == 0) {
                add(FindingLevel::problem, "folder-no-cluster", describe(owner) + " is a folder with no cluster", off);
                clear_start(owner, "folder-no-cluster");
                continue;
            }
            if (!in_heap(cluster)) {
                add(FindingLevel::problem, "entry-cluster-invalid",
                    describe(owner) + " starts at cluster " + std::to_string(cluster) + ", which is not in the volume",
                    off);
                clear_start(owner, "entry-cluster-invalid");
                continue;
            }
            if ((visited_[cluster / 8] & (1U << (cluster % 8))) != 0) {
                add(FindingLevel::problem, "folder-loop",
                    describe(owner) + " points to cluster " + std::to_string(cluster) +
                        ", which starts a folder that the check already read",
                    off);
                if (repairing()) {
                    drop_entry(owner);
                    fix("folder-loop", "Deleted the entry " + describe(owner) + ", a second link to a folder", off);
                }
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
                if (repairing()) {
                    set_entry(owner, 0, 0);
                    fix("chain-short", "Set the size of " + describe(owner) + ", which has no cluster, to 0", off);
                }
            }
            continue;
        }
        if (!in_heap(cluster)) {
            add(FindingLevel::problem, "entry-cluster-invalid",
                describe(owner) + " starts at cluster " + std::to_string(cluster) + ", which is not in the volume",
                off);
            clear_start(owner, "entry-cluster-invalid");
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

/// Counts up from FSCK0000REN until the folder does not have the name.
std::array<char, 11> FatChecker::free_short_name(const std::unordered_set<std::string>& taken) {
    std::array<char, 11> name{'F', 'S', 'C', 'K', '0', '0', '0', '0', 'R', 'E', 'N'};
    for (u32 n = 0; n < 10000; ++n) {
        name[4] = static_cast<char>('0' + n / 1000);
        name[5] = static_cast<char>('0' + n / 100 % 10);
        name[6] = static_cast<char>('0' + n / 10 % 10);
        name[7] = static_cast<char>('0' + n % 10);
        if (taken.count(std::string(name.data(), name.size())) == 0) {
            break;
        }
    }
    return name;
}

/// Writes the high and the low 16 bits of the first cluster and, for a file, the size.
void FatChecker::set_entry(u64 owner, u32 first, u64 size) {
    const OwnerRef* ref = ref_of(owner);
    if (ref == nullptr) {
        return;
    }
    const u64 at = ref->slots.back();
    std::array<u8, 2> high{};
    std::array<u8, 2> low{};
    put_le16(high.data(), static_cast<u16>(bpb_.type == FatType::fat32 ? first >> 16U : 0U));
    put_le16(low.data(), static_cast<u16>(first));
    (void)patch(at + 20, high);
    (void)patch(at + 26, low);
    if (!ref->folder) {
        std::array<u8, 4> bytes{};
        put_le32(bytes.data(), static_cast<u32>(std::min<u64>(size, 0xFFFFFFFFU)));
        (void)patch(at + 28, bytes);
    }
    set_ref(owner, OwnerRef{ref->slots, first, ref->folder, false});
}

/// Deletes each record of the entry.
void FatChecker::drop_entry(u64 owner) {
    if (const OwnerRef* ref = ref_of(owner); ref != nullptr) {
        drop_records(ref->slots);
    }
}

/// Puts E5h in the first byte of each record.
void FatChecker::drop_records(std::span<const u64> slots) {
    constexpr std::array<u8, 1> kDeleted{0xE5};
    for (const u64 at : slots) {
        (void)patch(at, kDeleted);
    }
}

/// Frees each cluster of the range that is not marked bad.
void FatChecker::on_lost(u64 first, u64 count) {
    for (u64 c = first; c < first + count; ++c) {
        if (!is_bad(fat_[static_cast<usize>(c)])) {
            fat_set(static_cast<u32>(c), 0);
        }
    }
    fix("bitmap-lost",
        "Freed " + std::to_string(count) + " clusters from cluster " + std::to_string(first) + " that no file uses",
        cluster_offset(first));
}

/// Makes the FAT checker behind the base class.
std::unique_ptr<VolumeChecker> make_fat_checker(BlockSource& source, const CheckOptions& options) {
    return std::make_unique<FatChecker>(source, options);
}

}  // namespace detail

/// Runs the FAT checker.
Result<ConsistencyReport> check_fat(BlockSource& volume, const CheckOptions& options) {
    detail::FatChecker checker(volume, options);
    return checker.run();
}

}  // namespace dc::fs
