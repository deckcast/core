// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The FAT32 writer, from the Microsoft FAT specification (FAT32 File System Specification 1.03): the BPB of a
// FAT32 boot sector, the FSInfo sector, the FAT entries, the 32-byte directory entries and the long name entries.

#include <deckcast/fs/fat32.hpp>

#include "boot/boot_code.hpp"
#include "udf_descriptors.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The smallest and the largest count of clusters of a FAT32 volume.
constexpr u32 kMinClusters = 65525;
constexpr u32 kMaxClusters = 0x0FFFFFF5 - 2;
/// The end of a cluster chain.
constexpr u32 kEndOfChain = 0x0FFFFFFF;
/// The size of a directory entry.
constexpr usize kEntry = 32;
/// The characters of a long name entry.
constexpr usize kLongChars = 13;
/// The most entries of a folder.
constexpr usize kMaxFolderEntries = 65536;
/// The bytes of a part of a file or of the FAT for one write.
constexpr usize kPart = usize{4} << 20;

/// Puts a 16-bit little-endian value.
void put16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
}

/// Puts a 32-bit little-endian value.
void put32(u8* p, u32 v) noexcept {
    put16(p, v & 0xFFFF);
    put16(p + 2, v >> 16);
}

/// Tells if a value is a power of two.
bool power_of_two(u64 v) noexcept {
    return v != 0 && (v & (v - 1)) == 0;
}

/// Tells if a character can be in a short name (other than the letters, which are upper case there).
bool short_char(char c) noexcept {
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return true;
    }
    return std::string_view("$%'-_@~`!(){}^#&").find(c) != std::string_view::npos;
}

/// Puts an ASCII letter in upper case.
char upper(char c) noexcept {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

/// Gives a name in ASCII upper case, to compare names as FAT does.
std::string fold(std::string_view name) {
    std::string out(name);
    for (auto& c : out) {
        c = upper(c);
    }
    return out;
}

/// Tells if a long name has a character that FAT does not allow.
bool bad_long_name(std::string_view name) noexcept {
    if (name.empty() || name == "." || name == "..") {
        return true;
    }
    return std::any_of(name.begin(), name.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x20 ||
               std::string_view("\\/:*?\"<>|").find(c) != std::string_view::npos;
    });
}

/// Gives the FAT date of a date: the years from 1980, the month and the day.
u32 fat_date(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980) {
        return (1U << 5) | 1U;
    }
    if (d.year > 2107) {
        return (127U << 9) | (12U << 5) | 31U;
    }
    return (static_cast<u32>(d.year - 1980) << 9) | (static_cast<u32>(std::clamp(d.month, 1, 12)) << 5) |
           static_cast<u32>(std::clamp(d.day, 1, 31));
}

/// Gives the FAT time of a date: the hours, the minutes and the seconds divided by 2.
u32 fat_time(const DateTime& d) noexcept {
    if (!d.valid() || d.year < 1980 || d.year > 2107) {
        return 0;
    }
    return (static_cast<u32>(std::clamp(d.hour, 0, 23)) << 11) | (static_cast<u32>(std::clamp(d.minute, 0, 59)) << 5) |
           static_cast<u32>(std::clamp(d.second, 0, 59) / 2);
}

/// One file or folder of the tree.
struct Item {
    std::string name;                   ///< The long name.
    bool folder{false};                 ///< True for a folder.
    u64 size{0};                        ///< The bytes of a file.
    DateTime modified;                  ///< The date.
    s64 node{-1};                       ///< The index of the node, or -1 for a folder that a path made.
    std::vector<usize> children;        ///< The items in the folder, in the order of the nodes.
    std::array<char, 11> short_name{};  ///< The short name.
    bool long_name{false};              ///< The item has long name entries.
    std::u16string utf16;               ///< The long name in UTF-16.
    u32 first_cluster{0};               ///< The first cluster, or 0.
    u32 cluster_count{0};               ///< The clusters.
    std::vector<u8> records;            ///< The directory entries of a folder.
};

/// Gives the count of long name entries of an item.
usize long_entries(const Item& item) noexcept {
    return item.long_name ? (item.utf16.size() + kLongChars - 1) / kLongChars : 0;
}

/// Puts a short directory entry.
void put_short(u8* e, std::span<const char, 11> name, u8 attributes, u32 cluster, u32 size, const DateTime& when) {
    std::memcpy(e, name.data(), 11);
    e[11] = attributes;
    const u32 date = fat_date(when);
    const u32 time = fat_time(when);
    put16(e + 14, time);
    put16(e + 16, date);
    put16(e + 18, date);
    put16(e + 20, cluster >> 16);
    put16(e + 22, time);
    put16(e + 24, date);
    put16(e + 26, cluster & 0xFFFF);
    put32(e + 28, size);
}

/// Puts the long name entries of an item, the last part first, and gives the next entry.
u8* put_long(u8* e, const Item& item) {
    const usize count = long_entries(item);
    const u8 sum = fat_short_name_checksum(item.short_name);
    static constexpr std::array<usize, kLongChars> kPlace{1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    for (usize k = count; k >= 1; --k) {
        e[0] = static_cast<u8>(k | (k == count ? 0x40U : 0U));
        e[11] = 0x0F;
        e[13] = sum;
        for (usize i = 0; i < kLongChars; ++i) {
            const usize at = (k - 1) * kLongChars + i;
            const u32 c = at < item.utf16.size() ? item.utf16[at] : at == item.utf16.size() ? 0U : 0xFFFFU;
            put16(e + kPlace[i], c);
        }
        e += kEntry;
    }
    return e;
}

/// Makes the boot sector of the volume.
std::vector<u8> boot_sector(const Fat32Layout& l, const Fat32Options& options, std::span<const char, 11> label) {
    std::vector<u8> s(l.sector_size, 0);
    s[0] = 0xEB;
    s[1] = 0x58;
    s[2] = 0x90;
    std::memcpy(&s[3], "MSWIN4.1", 8);
    put16(&s[11], l.sector_size);
    s[13] = static_cast<u8>(l.sectors_per_cluster);
    put16(&s[14], l.reserved_sectors);
    s[16] = 2;
    s[21] = 0xF8;
    put16(&s[24], 63);
    put16(&s[26], 255);
    put32(&s[28], options.hidden_sectors);
    put32(&s[32], static_cast<u32>(l.sectors));
    put32(&s[36], l.fat_sectors);
    put32(&s[44], 2);
    put16(&s[48], 1);
    put16(&s[50], 6);
    s[64] = 0x80;
    s[66] = 0x29;
    put32(&s[67], options.volume_id);
    std::memcpy(&s[71], label.data(), 11);
    std::memcpy(&s[82], "FAT32   ", 8);
    if (options.bios_boot) {
        // Bytes 90 to 509 of the first part of the FAT32 boot code; the BPB above stays.
        std::copy(boot::kFat32Code.begin() + 90, boot::kFat32Code.begin() + 510, s.begin() + 90);
    } else {
        const auto code = no_bios_boot_code();
        std::copy(code.begin(), code.end(), s.begin() + 90);
    }
    s[510] = 0x55;
    s[511] = 0xAA;
    return s;
}

/// Makes the FSInfo sector with the free clusters and the next free cluster.
std::vector<u8> fsinfo_sector(u32 sector_size, u32 free, u32 next) {
    std::vector<u8> s(sector_size, 0);
    put32(&s[0], 0x41615252);
    put32(&s[484], 0x61417272);
    put32(&s[488], free);
    put32(&s[492], next);
    put32(&s[508], 0xAA550000);
    return s;
}

/// Gives the volume label in 11 bytes: upper case, with spaces after it.
std::array<char, 11> volume_label(std::string_view text) {
    std::array<char, 11> label{};
    label.fill(' ');
    usize n = 0;
    for (const char c : text) {
        if (n == label.size()) {
            break;
        }
        const char u = upper(c);
        label[n++] = short_char(u) || u == ' ' ? u : '_';
    }
    if (n == 0) {
        std::memcpy(label.data(), "NO NAME    ", 11);
    }
    return label;
}

/// Builds the tree of the nodes. Item 0 is the root folder.
Result<std::vector<Item>> build_tree(const std::vector<FatNode>& nodes) {
    std::vector<Item> items(1);
    items[0].folder = true;
    std::vector<std::map<std::string, usize>> names(1);
    for (usize n = 0; n < nodes.size(); ++n) {
        const auto& node = nodes[n];
        if (!node.folder && node.size >= (u64{1} << 32)) {
            return fail(ErrorCode::invalid_argument, node.path + " is 4 GiB or larger; FAT32 cannot keep it");
        }
        usize parent = 0;
        std::string_view rest = node.path;
        for (;;) {
            const auto slash = rest.find('/');
            const std::string_view name = rest.substr(0, slash);
            const bool last = slash == std::string_view::npos;
            if (bad_long_name(name) || name.size() > 255) {
                return fail(ErrorCode::invalid_argument,
                            "The path \"" + node.path + "\" has a name that FAT cannot keep");
            }
            const std::string key = fold(name);
            const auto found = names[parent].find(key);
            if (found != names[parent].end()) {
                Item& old = items[found->second];
                if (!last) {
                    if (!old.folder) {
                        return fail(ErrorCode::invalid_argument, "The path \"" + node.path + "\" goes through a file");
                    }
                    parent = found->second;
                    rest = rest.substr(slash + 1);
                    continue;
                }
                if (!node.folder || !old.folder || old.node >= 0) {
                    return fail(ErrorCode::invalid_argument, "Two entries have the name \"" + node.path + "\"");
                }
                old.node = static_cast<s64>(n);
                old.modified = node.modified;
                break;
            }
            Item item;
            item.name = std::string(name);
            item.folder = !last || node.folder;
            if (last) {
                item.node = static_cast<s64>(n);
                item.size = node.folder ? 0 : node.size;
                item.modified = node.modified;
            }
            const usize index = items.size();
            items.push_back(std::move(item));
            names.emplace_back();
            names[parent].emplace(key, index);
            items[parent].children.push_back(index);
            if (last) {
                break;
            }
            parent = index;
            rest = rest.substr(slash + 1);
        }
    }
    return items;
}

/// Gives the short names of the items of each folder and the count of clusters of each folder.
Result<void> name_items(std::vector<Item>& items, u64 cluster_bytes) {
    for (auto& folder : items) {
        if (!folder.folder) {
            continue;
        }
        std::set<std::string> used;
        usize entries = &folder == &items[0] ? 1 : 2;
        for (const usize c : folder.children) {
            Item& item = items[c];
            item.long_name = fat_needs_long_name(item.name);
            item.utf16 = udf::utf8_to_utf16(item.name);
            if (item.utf16.size() > 255) {
                return fail(ErrorCode::invalid_argument,
                            "The name \"" + item.name + "\" is longer than 255 characters");
            }
            // A name that is a valid 8.3 name in upper case keeps that short name without a tail.
            const bool plain = !fat_needs_long_name(fold(item.name));
            for (u32 tail = plain ? 0 : 1;; ++tail) {
                item.short_name = fat_short_name(item.name, tail);
                if (used.insert(std::string(item.short_name.data(), 11)).second) {
                    break;
                }
                if (tail == 0) {
                    item.long_name = true;
                }
            }
            entries += 1 + long_entries(item);
        }
        if (entries > kMaxFolderEntries) {
            return fail(ErrorCode::invalid_argument, "A folder has more entries than FAT allows");
        }
        folder.cluster_count =
            static_cast<u32>(std::max<u64>(1, (entries * kEntry + cluster_bytes - 1) / cluster_bytes));
    }
    return {};
}

/// Makes the directory entries of a folder.
void make_records(std::vector<Item>& items, usize index, usize parent, std::span<const char, 11> label,
                  u64 cluster_bytes) {
    Item& folder = items[index];
    folder.records.assign(static_cast<usize>(folder.cluster_count * cluster_bytes), 0);
    u8* e = folder.records.data();
    if (index == 0) {
        put_short(e, label, 0x08, 0, 0, {});
        put16(e + 18, 0);
        e += kEntry;
    } else {
        static constexpr std::array<char, 11> kDot{'.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
        static constexpr std::array<char, 11> kDotDot{'.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
        put_short(e, kDot, 0x10, folder.first_cluster, 0, folder.modified);
        put_short(e + kEntry, kDotDot, 0x10, parent == 0 ? 0 : items[parent].first_cluster, 0, items[parent].modified);
        e += 2 * kEntry;
    }
    for (const usize c : folder.children) {
        const Item& item = items[c];
        e = put_long(e, item);
        put_short(e, item.short_name, item.folder ? 0x10 : 0x20, item.first_cluster, static_cast<u32>(item.size),
                  item.modified);
        e += kEntry;
    }
}

/// Tells if the cancel flag is set.
bool stopped(const std::atomic<bool>* cancel) noexcept {
    return cancel != nullptr && cancel->load();
}

}  // namespace

/// Takes the cluster size of the Microsoft table, then a smaller one until the count of clusters is large enough,
/// and makes the reserved area end at a whole cluster.
Result<Fat32Layout> plan_fat32(u64 bytes, u32 sector_size, u32 cluster_bytes) {
    if (sector_size != 512 && sector_size != 1024 && sector_size != 2048 && sector_size != 4096) {
        return fail(ErrorCode::invalid_argument, "FAT32 needs sectors of 512, 1024, 2048 or 4096 bytes");
    }
    if (cluster_bytes != 0 && (!power_of_two(cluster_bytes) || cluster_bytes < sector_size || cluster_bytes > 65536)) {
        return fail(ErrorCode::invalid_argument, "The FAT32 cluster size must be a power of two up to 64 KiB");
    }
    const u64 sectors = bytes / sector_size;
    u32 size = cluster_bytes;
    if (size == 0) {
        const u64 mib = bytes >> 20;
        size = mib <= 260 ? 512 : mib <= 8192 ? 4096 : mib <= 16384 ? 8192 : mib <= 32768 ? 16384 : 32768;
        size = std::max(size, sector_size);
    }
    for (;;) {
        Fat32Layout l;
        l.sector_size = sector_size;
        l.sectors = sectors;
        l.sectors_per_cluster = size / sector_size;
        const u64 spc = l.sectors_per_cluster;
        const u64 entries_per_sector = sector_size / 4;
        const u64 rough = sectors > 32 ? (sectors - 32) / spc + 2 : 0;
        l.fat_sectors = static_cast<u32>((rough + entries_per_sector - 1) / entries_per_sector);
        const u64 meta = 32 + 2 * u64{l.fat_sectors};
        l.reserved_sectors = static_cast<u32>(32 + (spc - meta % spc) % spc);
        const u64 used = u64{l.reserved_sectors} + 2 * u64{l.fat_sectors};
        const u64 clusters = sectors > used ? (sectors - used) / spc : 0;
        if (clusters > kMaxClusters) {
            if (cluster_bytes == 0 && size < 65536) {
                size *= 2;
                continue;
            }
            return fail(ErrorCode::invalid_argument, "The volume is too large for FAT32 with this cluster size");
        }
        if (clusters < kMinClusters || sectors > 0xFFFFFFFFULL) {
            if (cluster_bytes == 0 && size > sector_size && clusters >= 1) {
                size /= 2;
                continue;
            }
            return fail(ErrorCode::invalid_argument, sectors > 0xFFFFFFFFULL
                                                         ? "The volume has more sectors than FAT32 allows"
                                                         : "The volume is too small for FAT32 (at least about 33 MB)");
        }
        l.clusters = static_cast<u32>(clusters);
        return l;
    }
}

/// Builds the tree, places the folders and then the files in one run each, and writes the volume.
Result<Fat32Report> write_fat32(RawDrive& drive, u64 offset, u64 bytes, const std::vector<FatNode>& nodes,
                                const Fat32Options& options, const std::function<void(f64)>& progress,
                                const std::atomic<bool>* cancel) {
    const u32 ss = drive.sector_size();
    if (offset % ss != 0 || bytes % ss != 0 || offset + bytes > drive.size()) {
        return fail(ErrorCode::invalid_argument, "The FAT32 volume does not fit on the drive at whole sectors");
    }
    auto planned = plan_fat32(bytes, ss, options.cluster_bytes);
    if (!planned.ok()) {
        return planned.error();
    }
    Fat32Report report;
    report.layout = planned.value();
    const auto& l = report.layout;
    const u64 cb = l.cluster_bytes();
    auto tree = build_tree(nodes);
    if (!tree.ok()) {
        return tree.error();
    }
    auto items = std::move(tree).value();
    if (auto named = name_items(items, cb); !named.ok()) {
        return named.error();
    }

    // The folders first, breadth first from the root at cluster 2, then the files in the order of the nodes.
    std::vector<usize> parent_of(items.size(), 0);
    std::vector<usize> folders{0};
    for (usize i = 0; i < folders.size(); ++i) {
        for (const usize c : items[folders[i]].children) {
            parent_of[c] = folders[i];
            if (items[c].folder) {
                folders.push_back(c);
            }
        }
    }
    u64 next = 2;
    for (const usize f : folders) {
        items[f].first_cluster = static_cast<u32>(next);
        next += items[f].cluster_count;
    }
    std::vector<usize> file_of(nodes.size(), 0);
    std::vector<usize> files;
    for (usize i = 1; i < items.size(); ++i) {
        if (!items[i].folder && items[i].node >= 0) {
            file_of[static_cast<usize>(items[i].node)] = i;
        }
    }
    u64 file_bytes = 0;
    for (usize n = 0; n < nodes.size(); ++n) {
        if (nodes[n].folder) {
            continue;
        }
        Item& item = items[file_of[n]];
        files.push_back(file_of[n]);
        file_bytes += item.size;
        if (item.size == 0) {
            continue;
        }
        item.cluster_count = static_cast<u32>((item.size + cb - 1) / cb);
        item.first_cluster = static_cast<u32>(next);
        next += item.cluster_count;
        if (next - 2 > l.clusters) {
            break;
        }
    }
    if (next - 2 > l.clusters) {
        return fail(ErrorCode::invalid_argument, "The files do not fit on the FAT32 volume");
    }
    report.used_clusters = static_cast<u32>(next - 2);
    const auto label = volume_label(options.label);
    for (const usize f : folders) {
        make_records(items, f, parent_of[f], label, cb);
    }

    // The reserved area: the boot sector, FSInfo, and their copies at sectors 6 and 7. With BIOS boot, sector 2
    // and its copy at sector 8 have the second part of the boot code.
    std::vector<u8> reserved(static_cast<usize>(u64{l.reserved_sectors} * ss), 0);
    const auto boot = boot_sector(l, options, label);
    const auto info = fsinfo_sector(ss, l.clusters - report.used_clusters, static_cast<u32>(next));
    for (const u64 at : {u64{0}, u64{6}}) {
        std::copy(boot.begin(), boot.end(), reserved.begin() + static_cast<std::ptrdiff_t>(at * ss));
        std::copy(info.begin(), info.end(), reserved.begin() + static_cast<std::ptrdiff_t>((at + 1) * ss));
        if (options.bios_boot) {
            std::copy(boot::kFat32Code.begin() + 512, boot::kFat32Code.end(),
                      reserved.begin() + static_cast<std::ptrdiff_t>((at + 2) * ss));
        }
    }
    if (auto w = drive.write(offset, reserved); !w.ok()) {
        return w.error();
    }

    // The two FATs, part by part. Each run of clusters points to the next cluster, and its last one ends the chain.
    struct Run {
        u32 first;
        u32 count;
    };
    std::vector<Run> runs;
    for (const usize f : folders) {
        runs.push_back({items[f].first_cluster, items[f].cluster_count});
    }
    for (const usize f : files) {
        if (items[f].cluster_count > 0) {
            runs.push_back({items[f].first_cluster, items[f].cluster_count});
        }
    }
    const u64 fat_bytes = u64{l.fat_sectors} * ss;
    std::vector<u8> part(static_cast<usize>(std::min<u64>(kPart, fat_bytes)));
    usize run = 0;
    for (u64 at = 0; at < fat_bytes; at += part.size()) {
        const usize length = static_cast<usize>(std::min<u64>(part.size(), fat_bytes - at));
        std::fill(part.begin(), part.end(), u8{0});
        for (usize i = 0; i < length / 4; ++i) {
            const u64 cluster = at / 4 + i;
            u32 value = 0;
            if (cluster == 0) {
                value = 0x0FFFFFF8;
            } else if (cluster == 1) {
                value = kEndOfChain;
            } else {
                while (run < runs.size() && cluster >= u64{runs[run].first} + runs[run].count) {
                    ++run;
                }
                if (run < runs.size() && cluster >= runs[run].first) {
                    value = cluster + 1 < u64{runs[run].first} + runs[run].count ? static_cast<u32>(cluster + 1)
                                                                                 : kEndOfChain;
                }
            }
            put32(&part[i * 4], value);
        }
        for (u64 copy = 0; copy < 2; ++copy) {
            const u64 place = offset + (u64{l.reserved_sectors} + copy * l.fat_sectors) * ss + at;
            if (auto w = drive.write(place, std::span<const u8>(part).first(length)); !w.ok()) {
                return w.error();
            }
        }
    }

    // The folders, then the data of each file.
    for (const usize f : folders) {
        if (auto w = drive.write(offset + l.cluster_offset(items[f].first_cluster), items[f].records); !w.ok()) {
            return w.error();
        }
    }
    std::vector<u8> buffer(static_cast<usize>(std::min<u64>(kPart, std::max<u64>(cb, (kPart / cb) * cb))));
    u64 done = 0;
    for (const usize f : files) {
        const Item& item = items[f];
        const auto& node = nodes[static_cast<usize>(item.node)];
        Fat32Placement place;
        place.path = node.path;
        place.first_cluster = item.first_cluster;
        place.offset = item.first_cluster == 0 ? 0 : l.cluster_offset(item.first_cluster);
        place.size = item.size;
        for (u64 at = 0; at < item.size; at += buffer.size()) {
            if (stopped(cancel)) {
                return fail(ErrorCode::conflict, "The write was cancelled");
            }
            const u64 data = std::min<u64>(buffer.size(), item.size - at);
            const u64 whole = (data + ss - 1) / ss * ss;
            std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(data),
                      buffer.begin() + static_cast<std::ptrdiff_t>(whole), u8{0});
            if (!node.read) {
                return fail(ErrorCode::invalid_argument, node.path + " has no data");
            }
            if (auto r = node.read(at, std::span<u8>(buffer).first(static_cast<usize>(data))); !r.ok()) {
                return r.error();
            }
            if (auto w = drive.write(offset + place.offset + at,
                                     std::span<const u8>(buffer).first(static_cast<usize>(whole)));
                !w.ok()) {
                return w.error();
            }
            done += data;
            if (progress && file_bytes > 0) {
                progress(static_cast<f64>(done) / static_cast<f64>(file_bytes));
            }
        }
        report.files.push_back(std::move(place));
    }
    if (progress) {
        progress(1.0);
    }
    return report;
}

/// Keeps the valid characters in upper case, then cuts the base and the extension.
std::array<char, 11> fat_short_name(std::string_view name, u32 tail) {
    // Spaces and the dots at the start are left out, as Windows does.
    std::string clean;
    bool start = true;
    for (usize i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c == ' ' || (start && c == '.')) {
            continue;
        }
        start = false;
        if (c >= 0x80) {
            if ((c & 0xC0) != 0x80) {
                clean += '_';
            }
            continue;
        }
        const char u = upper(static_cast<char>(c));
        clean += u == '.' || short_char(u) ? u : '_';
    }
    const auto dot = clean.rfind('.');
    std::string base = dot == std::string::npos ? clean : clean.substr(0, dot);
    std::string ext = dot == std::string::npos ? std::string{} : clean.substr(dot + 1);
    std::replace(base.begin(), base.end(), '.', '_');
    if (base.empty()) {
        base = "_";
    }
    if (tail != 0) {
        const std::string suffix = "~" + std::to_string(tail);
        base = base.substr(0, std::min<usize>(base.size(), 8 - std::min<usize>(suffix.size(), 7))) + suffix;
    }
    std::array<char, 11> out{};
    out.fill(' ');
    std::copy_n(base.begin(), std::min<usize>(base.size(), 8), out.begin());
    std::copy_n(ext.begin(), std::min<usize>(ext.size(), 3), out.begin() + 8);
    return out;
}

/// Checks the base and the extension of an upper case 8.3 name.
bool fat_needs_long_name(std::string_view name) {
    const auto dot = name.find('.');
    const std::string_view base = name.substr(0, dot);
    const std::string_view ext = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
    if (base.empty() || base.size() > 8 || ext.size() > 3 || (dot != std::string_view::npos && ext.empty())) {
        return true;
    }
    const auto valid = [](std::string_view part) { return std::all_of(part.begin(), part.end(), short_char); };
    return !valid(base) || !valid(ext);
}

/// Rotates the sum right by one bit and adds each byte.
u8 fat_short_name_checksum(std::span<const char, 11> short_name) noexcept {
    u8 sum = 0;
    for (const char c : short_name) {
        sum = static_cast<u8>(((sum & 1U) << 7) + (sum >> 1) + static_cast<u8>(c));
    }
    return sum;
}

/// Puts the code, the signature and the entries, with CHS values for 255 heads and 63 sectors.
Result<std::array<u8, 512>> make_mbr(std::span<const MbrPartition> partitions, std::span<const u8> boot_code,
                                     u32 disk_signature) {
    if (partitions.size() > 4 || boot_code.size() > 440) {
        return fail(ErrorCode::invalid_argument, "An MBR has four partitions and 440 bytes of code at most");
    }
    std::array<u8, 512> s{};
    std::copy(boot_code.begin(), boot_code.end(), s.begin());
    put32(&s[440], disk_signature);
    const auto chs = [](u8* p, u64 lba) {
        constexpr u64 kHeads = 255;
        constexpr u64 kSectors = 63;
        if (lba >= 1024 * kHeads * kSectors) {
            p[0] = 0xFE;
            p[1] = 0xFF;
            p[2] = 0xFF;
            return;
        }
        const u64 c = lba / (kHeads * kSectors);
        p[0] = static_cast<u8>((lba / kSectors) % kHeads);
        p[1] = static_cast<u8>((lba % kSectors + 1) | ((c >> 2) & 0xC0));
        p[2] = static_cast<u8>(c & 0xFF);
    };
    for (usize i = 0; i < partitions.size(); ++i) {
        const auto& p = partitions[i];
        u8* e = &s[446 + 16 * i];
        e[0] = p.active ? 0x80 : 0x00;
        chs(e + 1, p.first);
        e[4] = p.type;
        chs(e + 5, u64{p.first} + (p.sectors == 0 ? 0 : p.sectors - 1));
        put32(e + 8, p.first);
        put32(e + 12, p.sectors);
    }
    s[510] = 0x55;
    s[511] = 0xAA;
    return s;
}

/// INT 18h, then HLT in a loop.
std::span<const u8> no_bios_boot_code() noexcept {
    static constexpr std::array<u8, 5> kCode{0xCD, 0x18, 0xF4, 0xEB, 0xFD};
    return kCode;
}

/// The code of mbr.asm.
std::span<const u8> bios_mbr_code() noexcept {
    return boot::kMbrCode;
}

/// Writes zeros over the first and the last 64 KiB of the drive.
Result<void> clear_partition_tables(RawDrive& drive) {
    const u64 size = drive.size();
    const u64 span = std::min<u64>(u64{64} << 10, size / drive.sector_size() * drive.sector_size());
    const std::vector<u8> zeros(static_cast<usize>(span), 0);
    if (auto w = drive.write(0, zeros); !w.ok()) {
        return w;
    }
    return drive.write(size - span, zeros);
}

}  // namespace dc::fs
