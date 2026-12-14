// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/exfat_reader.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The bytes of one directory entry.
constexpr usize kEntryBytes = 32;
/// The entry types (with the InUse bit) that the reader uses.
constexpr u8 kTypeEnd = 0x00;
constexpr u8 kTypeBitmap = 0x81;
constexpr u8 kTypeVolumeLabel = 0x83;
constexpr u8 kTypeFile = 0x85;
constexpr u8 kTypeStream = 0xC0;
constexpr u8 kTypeFileName = 0xC1;
/// The InUse bit of an entry type, which a delete clears.
constexpr u8 kInUse = 0x80;
/// The free clusters after the first cluster that deleted() reads to complete a file with a FAT chain.
constexpr u64 kProbeClusters = 65536;
/// The file attributes.
constexpr u16 kAttrHidden = 0x0002;
constexpr u16 kAttrSystem = 0x0004;
constexpr u16 kAttrDirectory = 0x0010;
/// The NoFatChain flag of a Stream Extension entry.
constexpr u8 kNoFatChain = 0x02;
/// The UTF-16 characters of one File Name entry.
constexpr usize kNameChars = 15;
/// The FAT values from the bad cluster mark up end a chain.
constexpr u32 kBadCluster = 0xFFFFFFF7;
/// The largest number of FAT sectors that the cache keeps before it starts again.
constexpr usize kFatCacheSectors = 4096;

/// Reads a little-endian u16.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (p[1] << 8U));
}

/// Reads a little-endian u32.
u32 le32(const u8* p) noexcept {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8U) | (static_cast<u32>(p[2]) << 16U) |
           (static_cast<u32>(p[3]) << 24U);
}

/// Reads a little-endian u64.
u64 le64(const u8* p) noexcept {
    return static_cast<u64>(le32(p)) | (static_cast<u64>(le32(p + 4)) << 32U);
}

/// Appends a code point to UTF-8 text.
void put_utf8(std::string& out, u32 c) {
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6U)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3FU)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12U)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18U)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3FU)));
    }
}

/// Gives UTF-8 text of UTF-16 code units. An unpaired surrogate becomes U+FFFD.
std::string utf16_to_utf8(const std::vector<u16>& units) {
    std::string out;
    out.reserve(units.size());
    for (usize i = 0; i < units.size(); ++i) {
        const u32 c = units[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
            put_utf8(out, 0x10000 + ((c - 0xD800) << 10U) + (static_cast<u32>(units[i + 1]) - 0xDC00));
            ++i;
        } else if (c >= 0xD800 && c < 0xE000) {
            put_utf8(out, 0xFFFD);
        } else {
            put_utf8(out, c);
        }
    }
    return out;
}

/// Makes ASCII letters small, for a comparison that ignores their case.
std::string fold(std::string_view text) {
    std::string out(text);
    for (auto& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// Gives the date of an exFAT timestamp: the year from 1980, the month, the day and the time in 2-second steps, with
/// the 10 ms increments and the offset from UTC in 15-minute steps when its valid bit is set.
DateTime exfat_date(u32 stamp, u8 increment, u8 utc_offset) noexcept {
    DateTime d;
    if (stamp == 0) {
        return d;
    }
    d.year = 1980 + static_cast<int>(stamp >> 25U);
    d.month = static_cast<int>(std::clamp((stamp >> 21U) & 0x0FU, 1U, 12U));
    d.day = static_cast<int>(std::clamp((stamp >> 16U) & 0x1FU, 1U, 31U));
    d.hour = static_cast<int>(std::min((stamp >> 11U) & 0x1FU, 23U));
    d.minute = static_cast<int>(std::min((stamp >> 5U) & 0x3FU, 59U));
    d.second = static_cast<int>(std::min((stamp & 0x1FU) * 2U + std::min<u32>(increment, 199U) / 100U, 59U));
    if ((utc_offset & 0x80U) != 0) {
        int quarters = utc_offset & 0x7F;
        if ((quarters & 0x40) != 0) {
            quarters -= 0x80;  // The offset is a signed 7-bit value.
        }
        d.utc_offset_min = quarters * 15;
    }
    return d;
}

/// Gives the checksum of an entry set: each byte, except bytes 2 and 3 of the File entry (where the checksum is),
/// added to the checksum rotated right by one bit.
u16 set_checksum(std::span<const u8> set) noexcept {
    u16 sum = 0;
    for (usize i = 0; i < set.size(); ++i) {
        if (i == 2 || i == 3) {
            continue;
        }
        sum = static_cast<u16>(((sum & 1U) != 0 ? 0x8000U : 0U) + (sum >> 1U) + set[i]);
    }
    return sum;
}

/// The fields of the main boot sector.
struct Boot {
    u32 sector_bytes{0};
    u32 cluster_bytes{0};
    u64 fat_offset{0};
    u64 heap_offset{0};
    u32 clusters{0};
    u32 root_cluster{0};
    u32 serial{0};
    u16 revision{0};
};

/// Checks the main boot sector and gives its fields, as the specification asks: the name, the zero bytes where FAT
/// keeps its BIOS parameter block, the sector and cluster shifts, and the places of the FAT and the cluster heap.
Result<Boot> parse_boot(std::span<const u8> s) {
    if (std::memcmp(s.data() + 3, "EXFAT   ", 8) != 0) {
        return fail(ErrorCode::parse, "No exFAT boot sector: the file system name is not EXFAT");
    }
    if (s[510] != 0x55 || s[511] != 0xAA || !std::all_of(s.begin() + 11, s.begin() + 64, [](u8 b) { return b == 0; })) {
        return fail(ErrorCode::parse, "No exFAT boot sector: the signature or the zero bytes are not valid");
    }
    const unsigned sector_shift = s[108];
    const unsigned cluster_shift = s[109];
    const unsigned fats = s[110];
    if (sector_shift < 9 || sector_shift > 12 || cluster_shift > 25 - sector_shift || fats < 1 || fats > 2) {
        return fail(ErrorCode::parse, "The exFAT boot sector has shifts or a FAT count that are not valid");
    }
    Boot b;
    b.sector_bytes = u32{1} << sector_shift;
    b.cluster_bytes = u32{1} << (sector_shift + cluster_shift);
    const u64 fat_sector = le32(s.data() + 80);
    const u64 fat_sectors = le32(s.data() + 84);
    const u64 heap_sector = le32(s.data() + 88);
    b.clusters = le32(s.data() + 92);
    b.root_cluster = le32(s.data() + 96);
    b.serial = le32(s.data() + 100);
    b.revision = le16(s.data() + 104);
    if (fat_sector < 24 || fat_sectors == 0 || heap_sector < fat_sector + fat_sectors * fats || b.clusters == 0 ||
        b.clusters > 0xFFFFFFF5U || (u64{b.clusters} + 2) * 4 > fat_sectors * b.sector_bytes) {
        return fail(ErrorCode::parse, "The exFAT boot sector has a FAT or a cluster heap that is not valid");
    }
    if (b.root_cluster < 2 || b.root_cluster >= u64{b.clusters} + 2) {
        return fail(ErrorCode::parse, "The exFAT boot sector has a root cluster that is not valid");
    }
    if ((b.revision >> 8U) != 1) {
        return fail(ErrorCode::unsupported, "The exFAT volume has revision " + std::to_string(b.revision >> 8U) +
                                                ", and the reader knows revision 1");
    }
    b.fat_offset = fat_sector * b.sector_bytes;
    b.heap_offset = heap_sector * b.sector_bytes;
    return b;
}

}  // namespace

/// Keeps the source and the limits.
ExfatVolume::ExfatVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

/// Gives the offset of cluster 2 plus the clusters before this one.
u64 ExfatVolume::cluster_offset(u32 cluster) const noexcept {
    return heap_offset_ + static_cast<u64>(cluster - 2) * info_.cluster_bytes;
}

/// Tells if a FAT value is not a next cluster in the volume.
bool ExfatVolume::chain_ends(u32 value) const noexcept {
    return value < 2 || value >= kBadCluster || value >= u64{info_.clusters} + 2;
}

/// Reads the FAT entry of the cluster from the first FAT, through the sector cache.
Result<u32> ExfatVolume::next_cluster(u32 cluster) {
    const u64 at = fat_offset_ + static_cast<u64>(cluster) * 4;
    const u64 sector = at / info_.sector_bytes;
    auto it = fat_cache_.find(sector);
    if (it == fat_cache_.end()) {
        if (fat_cache_.size() >= kFatCacheSectors) {
            fat_cache_.clear();
        }
        std::vector<u8> data(info_.sector_bytes);
        if (auto r = source_->read_bytes(sector * info_.sector_bytes, data); !r.ok()) {
            return r.error();
        }
        it = fat_cache_.emplace(sector, std::move(data)).first;
    }
    return le32(it->second.data() + static_cast<usize>(at % info_.sector_bytes));
}

/// Reads the clusters of a folder: the contiguous run of its data length, or its FAT chain (the root folder always
/// has a chain), up to the limit of folder bytes.
Result<std::vector<u8>> ExfatVolume::folder_bytes(const Entry& folder) {
    if (folder.id < 2 || folder.id >= u64{info_.clusters} + 2) {
        return std::vector<u8>{};
    }
    const auto known = streams_.find(static_cast<u32>(folder.id));
    const bool contiguous = folder.id != root_.id && known != streams_.end() && known->second.contiguous;
    const u64 size = folder.id != root_.id && known != streams_.end() ? known->second.size : limits_.max_folder_bytes;
    std::vector<u8> out;
    if (contiguous) {
        const u64 clusters = (std::min(size, limits_.max_folder_bytes) + info_.cluster_bytes - 1) / info_.cluster_bytes;
        if (folder.id + clusters > u64{info_.clusters} + 2) {
            return fail(ErrorCode::parse, "The folder " + folder.name + " goes past the end of the cluster heap");
        }
        out.resize(static_cast<usize>(clusters * info_.cluster_bytes));
        if (auto r = source_->read_bytes(cluster_offset(static_cast<u32>(folder.id)), out); !r.ok()) {
            return r.error();
        }
        return out;
    }
    std::set<u32> seen;
    u32 cluster = static_cast<u32>(folder.id);
    while (out.size() < std::min(size, limits_.max_folder_bytes) && seen.insert(cluster).second) {
        const usize at = out.size();
        out.resize(at + info_.cluster_bytes);
        if (auto r = source_->read_bytes(cluster_offset(cluster), std::span<u8>(out).subspan(at)); !r.ok()) {
            return r.error();
        }
        auto next = next_cluster(cluster);
        if (!next.ok()) {
            return next.error();
        }
        if (chain_ends(next.value())) {
            break;
        }
        cluster = next.value();
    }
    return out;
}

/// Reads the entry sets: a File entry, its Stream Extension entry and its File Name entries, with a valid checksum.
Result<std::vector<Entry>> ExfatVolume::list(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, folder.name + " is not a folder");
    }
    auto bytes = folder_bytes(folder);
    if (!bytes.ok()) {
        return bytes.error();
    }
    const auto& b = bytes.value();
    std::vector<Entry> out;
    for (usize at = 0; at + kEntryBytes <= b.size(); at += kEntryBytes) {
        const u8 type = b[at];
        if (type == kTypeEnd) {
            break;
        }
        if (type != kTypeFile) {
            continue;
        }
        const usize secondary = b[at + 1];
        if (secondary < 2 || secondary > 18 || at + (secondary + 1) * kEntryBytes > b.size()) {
            continue;
        }
        const auto set = std::span<const u8>(b).subspan(at, (secondary + 1) * kEntryBytes);
        const u8* stream = set.data() + kEntryBytes;
        if (le16(set.data() + 2) != set_checksum(set) || stream[0] != kTypeStream) {
            continue;
        }
        const usize name_length = stream[3];
        std::vector<u16> name;
        for (usize i = 2; i <= secondary && name.size() < name_length; ++i) {
            const u8* n = set.data() + i * kEntryBytes;
            if (n[0] != kTypeFileName) {
                break;
            }
            for (usize c = 0; c < kNameChars && name.size() < name_length; ++c) {
                name.push_back(le16(n + 2 + 2 * c));
            }
        }
        if (name_length == 0 || name.size() != name_length) {
            continue;
        }
        const u16 attributes = le16(set.data() + 4);
        Entry e;
        e.name = utf16_to_utf8(name);
        e.folder = (attributes & kAttrDirectory) != 0;
        e.hidden = (attributes & (kAttrHidden | kAttrSystem)) != 0;
        e.modified = exfat_date(le32(set.data() + 12), set[21], set[23]);
        e.id = le32(stream + 20);
        const u64 size = le64(stream + 24);
        e.size = e.folder ? 0 : size;
        if (e.id >= 2 && e.id < u64{info_.clusters} + 2) {
            streams_[static_cast<u32>(e.id)] =
                Stream{(stream[1] & kNoFatChain) != 0, std::min(le64(stream + 8), size), size};
        } else {
            e.id = 0;
        }
        if (out.size() >= limits_.max_entries) {
            return fail(ErrorCode::parse, "The folder " + folder.name + " has too many entries");
        }
        out.push_back(std::move(e));
        at += secondary * kEntryBytes;
    }
    std::stable_sort(out.begin(), out.end(), [](const Entry& x, const Entry& y) { return x.folder && !y.folder; });
    return out;
}

/// Finds each part of the path in its folder, without regard to the case of ASCII letters.
Result<Entry> ExfatVolume::find(std::string_view path) {
    Entry current = root_;
    usize at = 0;
    int depth = 0;
    while (at < path.size()) {
        while (at < path.size() && path[at] == '/') {
            ++at;
        }
        if (at >= path.size()) {
            break;
        }
        const usize end = std::min(path.find('/', at), path.size());
        const std::string part = fold(path.substr(at, end - at));
        at = end;
        if (++depth > limits_.max_depth) {
            return fail(ErrorCode::not_found, "The path is too deep");
        }
        auto items = list(current);
        if (!items.ok()) {
            return items.error();
        }
        auto it = std::find_if(items.value().begin(), items.value().end(),
                               [&](const Entry& e) { return fold(e.name) == part; });
        if (it == items.value().end()) {
            return fail(ErrorCode::not_found, "No entry " + std::string(path));
        }
        current = *it;
    }
    return current;
}

/// Copies the clusters of the file: one after the other without a FAT chain, else along the chain from its first
/// cluster or from the cluster of the last read of the same file. The bytes after the valid data length are zeros.
Result<usize> ExfatVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, file.name + " is a folder");
    }
    if (offset >= file.size || out.empty()) {
        return usize{0};
    }
    const u64 want = std::min<u64>(out.size(), file.size - offset);
    const auto known = streams_.find(static_cast<u32>(file.id));
    if (file.id < 2 || file.id >= u64{info_.clusters} + 2 || known == streams_.end()) {
        return fail(ErrorCode::parse, "The file " + file.name + " has no valid first cluster");
    }
    const Stream& stream = known->second;
    // The part that has data on the volume; the rest is zeros.
    const u64 valid = offset < stream.valid ? std::min(want, stream.valid - offset) : 0;
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(valid), out.begin() + static_cast<std::ptrdiff_t>(want), u8{0});
    if (valid == 0) {
        return static_cast<usize>(want);
    }
    if (stream.contiguous) {
        const u64 end_cluster = file.id + (offset + valid + info_.cluster_bytes - 1) / info_.cluster_bytes;
        if (end_cluster > u64{info_.clusters} + 2) {
            return fail(ErrorCode::parse, "The file " + file.name + " goes past the end of the cluster heap");
        }
        if (auto r = source_->read_bytes(cluster_offset(static_cast<u32>(file.id)) + offset,
                                         out.first(static_cast<usize>(valid)));
            !r.ok()) {
            return r.error();
        }
        return static_cast<usize>(want);
    }
    const u64 index = offset / info_.cluster_bytes;
    u32 cluster = static_cast<u32>(file.id);
    u64 at = 0;
    if (last_first_ == file.id && last_index_ <= index) {
        cluster = last_cluster_;
        at = last_index_;
    }
    for (; at < index; ++at) {
        auto next = next_cluster(cluster);
        if (!next.ok()) {
            return next.error();
        }
        if (chain_ends(next.value())) {
            return fail(ErrorCode::parse, "The cluster chain of " + file.name + " is shorter than the file");
        }
        cluster = next.value();
    }
    u64 done = 0;
    u64 inside = offset % info_.cluster_bytes;
    while (done < valid) {
        const u64 n = std::min<u64>(valid - done, info_.cluster_bytes - inside);
        if (auto r = source_->read_bytes(cluster_offset(cluster) + inside,
                                         out.subspan(static_cast<usize>(done), static_cast<usize>(n)));
            !r.ok()) {
            return r.error();
        }
        done += n;
        inside = 0;
        last_first_ = static_cast<u32>(file.id);
        last_index_ = at;
        last_cluster_ = cluster;
        if (done < valid) {
            auto next = next_cluster(cluster);
            if (!next.ok()) {
                return next.error();
            }
            if (chain_ends(next.value())) {
                return fail(ErrorCode::parse, "The cluster chain of " + file.name + " is shorter than the file");
            }
            cluster = next.value();
            ++at;
        }
    }
    return static_cast<usize>(want);
}

/// Lists each folder once, depth first.
Result<void> ExfatVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) {
    bool stop = false;
    std::set<u64> seen;
    std::function<Result<void>(const Entry&, const std::string&, int)> go =
        [&](const Entry& folder, const std::string& base, int depth) -> Result<void> {
        if (depth > limits_.max_depth || !seen.insert(folder.id).second) {
            return {};
        }
        auto items = list(folder);
        if (!items.ok()) {
            return items.error();
        }
        for (const auto& e : items.value()) {
            if (stop) {
                break;
            }
            const std::string path = base + "/" + e.name;
            if (!visit(path, e)) {
                stop = true;
                break;
            }
            if (e.folder && e.id != 0) {
                if (auto r = go(e, path, depth + 1); !r.ok()) {
                    return r;
                }
            }
        }
        return {};
    };
    return go(root_, "", 0);
}

/// Finds the Allocation Bitmap entry of the root folder and reads the bitmap of the first FAT.
Result<void> ExfatVolume::load_bitmap() {
    if (bitmap_loaded_) {
        return {};
    }
    bitmap_loaded_ = true;
    auto root = folder_bytes(root_);
    if (!root.ok()) {
        return root.error();
    }
    const auto& r = root.value();
    for (usize at = 0; at + kEntryBytes <= r.size() && r[at] != kTypeEnd; at += kEntryBytes) {
        // Bit 0 of the flags is 0 for the bitmap of the first FAT.
        if (r[at] != kTypeBitmap || (r[at + 1] & 1U) != 0) {
            continue;
        }
        const u32 first = le32(r.data() + at + 20);
        const u64 size = le64(r.data() + at + 24);
        const u64 needed = (u64{info_.clusters} + 7) / 8;
        if (first < 2 || first >= u64{info_.clusters} + 2 || size < needed || size > (u64{1} << 30U)) {
            break;
        }
        // The bitmap is in a chain of the FAT (or one cluster after the other); read it cluster by cluster.
        bitmap_.resize(static_cast<usize>(needed));
        std::set<u32> seen;
        u32 cluster = first;
        for (u64 done = 0; done < needed;) {
            const u64 n = std::min<u64>(info_.cluster_bytes, needed - done);
            if (auto rd = source_->read_bytes(
                    cluster_offset(cluster),
                    std::span<u8>(bitmap_).subspan(static_cast<usize>(done), static_cast<usize>(n)));
                !rd.ok()) {
                return rd.error();
            }
            done += n;
            if (done >= needed) {
                break;
            }
            auto next = next_cluster(cluster);
            if (!next.ok()) {
                return next.error();
            }
            cluster = chain_ends(next.value()) ? cluster + 1 : next.value();
            if (cluster >= u64{info_.clusters} + 2 || !seen.insert(cluster).second) {
                bitmap_.clear();
                break;
            }
        }
        break;
    }
    return {};
}

/// Reads the bit of the cluster, or its FAT entry without a bitmap.
Result<bool> ExfatVolume::cluster_used(u32 cluster) {
    if (!bitmap_.empty()) {
        const u64 bit = cluster - 2ULL;
        return (bitmap_[static_cast<usize>(bit / 8)] & (1U << (bit % 8))) != 0;
    }
    auto next = next_cluster(cluster);
    if (!next.ok()) {
        return next.error();
    }
    return next.value() != 0;
}

/// Takes the run without a FAT chain, the old FAT chain, or the first cluster and the next free clusters.
Result<std::optional<std::pair<std::vector<Extent>, Confidence>>> ExfatVolume::deleted_ranges(u32 first, u64 size,
                                                                                              bool contiguous) {
    using Found = std::optional<std::pair<std::vector<Extent>, Confidence>>;
    const u64 end = u64{info_.clusters} + 2;
    if (size == 0 || first < 2 || first >= end) {
        return Found{};
    }
    const u64 need = (size + info_.cluster_bytes - 1) / info_.cluster_bytes;
    auto first_used = cluster_used(first);
    if (!first_used.ok()) {
        return first_used.error();
    }
    if (first_used.value()) {
        return Found{};  // A live file uses the first cluster now.
    }
    std::vector<Extent> ranges;
    const auto add = [&](u64 cluster) {
        const u64 offset = cluster_offset(static_cast<u32>(cluster));
        if (!ranges.empty() && ranges.back().block + ranges.back().length == offset) {
            ranges.back().length += info_.cluster_bytes;
        } else {
            ranges.push_back({offset, info_.cluster_bytes});
        }
    };
    /// Cuts the last range at the end of the file.
    const auto trim = [&]() { ranges.back().length -= need * info_.cluster_bytes - size; };
    if (contiguous) {
        if (first + need > end) {
            return Found{};
        }
        bool overwritten = false;
        for (u64 c = first; c < first + need; ++c) {
            auto used = cluster_used(static_cast<u32>(c));
            if (!used.ok()) {
                return used.error();
            }
            overwritten = overwritten || used.value();
            add(c);
        }
        trim();
        return Found{{std::move(ranges), overwritten ? Confidence::low : Confidence::high}};
    }
    // The FAT chain, when the delete left it and each of its clusters is free.
    {
        std::set<u32> seen;
        u32 cluster = first;
        bool chain_ok = true;
        for (u64 n = 0; n < need; ++n) {
            auto used = cluster_used(cluster);
            if (!used.ok()) {
                return used.error();
            }
            if (used.value() || !seen.insert(cluster).second) {
                chain_ok = false;
                break;
            }
            add(cluster);
            if (n + 1 == need) {
                break;
            }
            auto next = next_cluster(cluster);
            if (!next.ok()) {
                return next.error();
            }
            if (chain_ends(next.value())) {
                chain_ok = false;
                break;
            }
            cluster = next.value();
        }
        if (chain_ok) {
            trim();
            return Found{{std::move(ranges), Confidence::high}};
        }
        ranges.clear();
    }
    u64 got = 0;
    bool skipped = false;
    for (u64 c = first, probed = 0; got < need && c < end && probed < need + kProbeClusters; ++c, ++probed) {
        auto used = cluster_used(static_cast<u32>(c));
        if (!used.ok()) {
            return used.error();
        }
        if (used.value()) {
            skipped = true;
            continue;
        }
        add(c);
        ++got;
    }
    if (got < need) {
        return Found{};
    }
    trim();
    return Found{{std::move(ranges), skipped ? Confidence::medium : Confidence::high}};
}

/// Reads each entry set: deleted sets (and each set of a deleted folder) with a valid checksum give items.
Result<void> ExfatVolume::scan_folder(const ScanFolder& folder, std::vector<ScanFolder>& todo, std::set<u32>& seen,
                                      std::vector<RecoveredFile>& out) {
    const auto& b = folder.bytes;
    for (usize at = 0; at + kEntryBytes <= b.size() && out.size() < limits_.max_entries; at += kEntryBytes) {
        const u8 type = b[at];
        if (type == kTypeEnd) {
            break;
        }
        const bool deleted_set = type == (kTypeFile & ~kInUse);
        if (!deleted_set && !(folder.gone && type == kTypeFile)) {
            continue;
        }
        const usize secondary = b[at + 1];
        if (secondary < 2 || secondary > 18 || at + (secondary + 1) * kEntryBytes > b.size()) {
            continue;
        }
        // The set as it was in use: each type with the InUse bit again.
        std::vector<u8> set(b.begin() + static_cast<std::ptrdiff_t>(at),
                            b.begin() + static_cast<std::ptrdiff_t>(at + (secondary + 1) * kEntryBytes));
        for (usize i = 0; i <= secondary; ++i) {
            set[i * kEntryBytes] |= kInUse;
        }
        const u8* stream = set.data() + kEntryBytes;
        if (le16(set.data() + 2) != set_checksum(set) || stream[0] != kTypeStream) {
            continue;
        }
        const usize name_length = stream[3];
        std::vector<u16> name;
        for (usize i = 2; i <= secondary && name.size() < name_length; ++i) {
            const u8* n = set.data() + i * kEntryBytes;
            if (n[0] != kTypeFileName) {
                break;
            }
            for (usize c = 0; c < kNameChars && name.size() < name_length; ++c) {
                name.push_back(le16(n + 2 + 2 * c));
            }
        }
        if (name_length == 0 || name.size() != name_length) {
            continue;
        }
        at += secondary * kEntryBytes;
        const u16 attributes = le16(set.data() + 4);
        RecoveredFile item;
        item.entry.name = utf16_to_utf8(name);
        item.entry.folder = (attributes & kAttrDirectory) != 0;
        item.entry.hidden = (attributes & (kAttrHidden | kAttrSystem)) != 0;
        item.entry.modified = exfat_date(le32(set.data() + 12), set[21], set[23]);
        item.entry.mode = attributes;
        item.path = folder.path + "/" + item.entry.name;
        item.kind = RecoveredKind::deleted;
        const u32 first = le32(stream + 20);
        const u64 size = le64(stream + 24);
        const bool contiguous = (stream[1] & kNoFatChain) != 0;
        if (item.entry.folder) {
            if (folder.depth >= limits_.max_depth || first < 2 || first >= u64{info_.clusters} + 2 ||
                !seen.insert(first).second) {
                continue;
            }
            auto ranges = deleted_ranges(first, std::min(size, limits_.max_folder_bytes), contiguous);
            if (!ranges.ok()) {
                return ranges.error();
            }
            if (!ranges.value().has_value()) {
                continue;
            }
            std::vector<u8> bytes;
            for (const auto& e : ranges.value()->first) {
                const usize start = bytes.size();
                bytes.resize(start + static_cast<usize>(e.length));
                if (auto rd = source_->read_bytes(e.block, std::span<u8>(bytes).subspan(start)); !rd.ok()) {
                    return rd.error();
                }
            }
            item.entry.id = first;
            item.entry.extents = std::move(ranges.value()->first);
            item.confidence = std::min(ranges.value()->second, Confidence::medium);
            todo.push_back({std::move(bytes), item.path, true, folder.depth + 1, {}});
            out.push_back(std::move(item));
            continue;
        }
        item.entry.size = size;
        auto ranges = deleted_ranges(first, size, contiguous);
        if (!ranges.ok()) {
            return ranges.error();
        }
        if (!ranges.value().has_value()) {
            continue;
        }
        auto meaningful = has_meaningful_data(*source_, ranges.value()->first);
        if (!meaningful.ok()) {
            return meaningful.error();
        }
        if (!meaningful.value()) {
            continue;
        }
        std::array<u8, 16> head{};
        const auto& front = ranges.value()->first.front();
        const usize head_size = static_cast<usize>(std::min<u64>(head.size(), front.length));
        if (auto rd = source_->read_bytes(front.block, std::span<u8>(head.data(), head_size)); !rd.ok()) {
            return rd.error();
        }
        item.entry.id = first;
        item.entry.extents = std::move(ranges.value()->first);
        item.confidence = ranges.value()->second;
        if (header_matches(item.entry.name, std::span<const u8>(head.data(), head_size)) == false) {
            item.confidence = Confidence::low;
        }
        out.push_back(std::move(item));
    }
    return {};
}

/// Reads the root folder, then each folder of the queue: the deleted sets, then the live subfolders.
Result<std::vector<RecoveredFile>> ExfatVolume::deleted() {
    if (auto r = load_bitmap(); !r.ok()) {
        return r.error();
    }
    std::vector<RecoveredFile> out;
    std::set<u32> seen{static_cast<u32>(root_.id)};
    auto root = folder_bytes(root_);
    if (!root.ok()) {
        return root.error();
    }
    std::vector<ScanFolder> todo;
    todo.push_back({std::move(root.value()), "", false, 0, root_});
    while (!todo.empty() && out.size() < limits_.max_entries) {
        const ScanFolder folder = std::move(todo.back());
        todo.pop_back();
        if (auto r = scan_folder(folder, todo, seen, out); !r.ok()) {
            return r.error();
        }
        if (folder.gone || folder.depth >= limits_.max_depth) {
            continue;
        }
        auto items = list(folder.entry);
        if (!items.ok()) {
            return items.error();
        }
        for (const auto& e : items.value()) {
            if (!e.folder || e.id < 2 || !seen.insert(static_cast<u32>(e.id)).second) {
                continue;
            }
            auto bytes = folder_bytes(e);
            if (!bytes.ok()) {
                return bytes.error();
            }
            todo.push_back({std::move(bytes.value()), folder.path + "/" + e.name, false, folder.depth + 1, e});
        }
    }
    std::sort(out.begin(), out.end(), [](const RecoveredFile& x, const RecoveredFile& y) { return x.path < y.path; });
    return out;
}

/// Reads the bit of each cluster of the cluster heap.
Result<std::vector<Extent>> ExfatVolume::free_space() {
    if (auto r = load_bitmap(); !r.ok()) {
        return r.error();
    }
    std::vector<Extent> out;
    for (u64 c = 2; c < u64{info_.clusters} + 2; ++c) {
        auto used = cluster_used(static_cast<u32>(c));
        if (!used.ok()) {
            return used.error();
        }
        if (used.value()) {
            continue;
        }
        const u64 offset = cluster_offset(static_cast<u32>(c));
        if (!out.empty() && out.back().block + out.back().length == offset) {
            out.back().length += info_.cluster_bytes;
        } else {
            out.push_back({offset, info_.cluster_bytes});
        }
    }
    return out;
}

/// Reads the main boot sector, sets the regions, and takes the label from the root folder.
Result<ExfatVolume> open_exfat(BlockSource& source, const ReadLimits& limits) {
    std::array<u8, 512> s{};
    if (source.block_count() * source.block_size() < s.size()) {
        return fail(ErrorCode::parse, "The source is too small for an exFAT volume");
    }
    if (auto r = source.read_bytes(0, s); !r.ok()) {
        return r.error();
    }
    auto boot = parse_boot(s);
    if (!boot.ok()) {
        return boot.error();
    }
    const auto& b = boot.value();
    ExfatVolume v(source, limits);
    v.info_.serial = b.serial;
    v.info_.sector_bytes = b.sector_bytes;
    v.info_.cluster_bytes = b.cluster_bytes;
    v.info_.clusters = b.clusters;
    v.info_.revision = b.revision;
    v.fat_offset_ = b.fat_offset;
    v.heap_offset_ = b.heap_offset;
    v.root_.name = "/";
    v.root_.folder = true;
    v.root_.id = b.root_cluster;
    auto root = v.folder_bytes(v.root_);
    if (!root.ok()) {
        return root.error();
    }
    const auto& r = root.value();
    for (usize at = 0; at + kEntryBytes <= r.size() && r[at] != kTypeEnd; at += kEntryBytes) {
        if (r[at] == kTypeVolumeLabel) {
            std::vector<u16> label;
            for (usize i = 0; i < std::min<usize>(r[at + 1], 11); ++i) {
                label.push_back(le16(r.data() + at + 2 + 2 * i));
            }
            v.info_.label = utf16_to_utf8(label);
            break;
        }
    }
    return v;
}

/// Tells if the boot sector passes the checks of open_exfat().
bool has_exfat(BlockSource& source) {
    std::array<u8, 512> s{};
    if (source.block_count() * source.block_size() < s.size() || !source.read_bytes(0, s).ok()) {
        return false;
    }
    return parse_boot(s).ok();
}

}  // namespace dc::fs
