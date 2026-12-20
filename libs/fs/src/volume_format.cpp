// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/volume_format.hpp>

#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/ntfs.hpp>

#include "exfat_util.hpp"
#include "le_bytes.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstring>
#include <memory>

namespace dc::fs {

namespace {

using detail::le16;
using detail::le64;
using detail::put_le16;
using detail::put_le32;
using detail::put_le64;

/// The bytes that the exFAT writer gives to the drive in one write.
constexpr usize kWriteChunk = 1U << 20U;

/// Gives a serial number from the clock when the options give none.
u32 serial_or_clock(u32 serial) {
    if (serial != 0) {
        return serial;
    }
    const auto now = std::chrono::system_clock::now().time_since_epoch().count();
    return static_cast<u32>(now ^ (now >> 32U)) | 1U;
}

/// Writes a new volume of one file system. Each kind of file system has one subclass.
class VolumeWriter {
public:
    /// Frees the writer.
    virtual ~VolumeWriter() = default;
    /// Writes the volume.
    [[nodiscard]] virtual Result<FormatReport> write(RawDrive& drive, u64 offset, u64 bytes,
                                                     const FormatOptions& options,
                                                     const std::function<void(f64)>& progress,
                                                     const std::atomic<bool>* cancel) const = 0;
};

/// FAT32 through write_fat32(), with no files.
class Fat32Writer final : public VolumeWriter {
public:
    /// Writes the volume.
    [[nodiscard]] Result<FormatReport> write(RawDrive& drive, u64 offset, u64 bytes, const FormatOptions& options,
                                             const std::function<void(f64)>& progress,
                                             const std::atomic<bool>* cancel) const override {
        Fat32Options o;
        o.label = options.label.empty() ? std::string("NO NAME") : options.label;
        o.volume_id = serial_or_clock(options.serial);
        o.cluster_bytes = options.cluster_bytes;
        o.hidden_sectors = static_cast<u32>(options.hidden_sectors);
        auto r = write_fat32(drive, offset, bytes, {}, o, progress, cancel);
        if (!r.ok()) {
            return r.error();
        }
        return FormatReport{
            VolumeKind::fat32,         offset,     bytes, static_cast<u32>(r.value().layout.cluster_bytes()),
            r.value().layout.clusters, o.volume_id};
    }
};

/// NTFS through write_ntfs(), with no files.
class NtfsWriter final : public VolumeWriter {
public:
    /// Writes the volume.
    [[nodiscard]] Result<FormatReport> write(RawDrive& drive, u64 offset, u64 bytes, const FormatOptions& options,
                                             const std::function<void(f64)>& progress,
                                             const std::atomic<bool>* cancel) const override {
        NtfsOptions o;
        o.label = options.label;
        const u32 serial = serial_or_clock(options.serial);
        o.serial = (u64{serial} << 32U) | serial;
        o.cluster_bytes = options.cluster_bytes;
        o.hidden_sectors = static_cast<u32>(options.hidden_sectors);
        auto r = write_ntfs(drive, offset, bytes, {}, o, progress, cancel);
        if (!r.ok()) {
            return r.error();
        }
        return FormatReport{VolumeKind::ntfs,          offset, bytes, r.value().layout.cluster_bytes,
                            r.value().layout.clusters, serial};
    }
};

/// Adds a byte to an exFAT checksum: rotate right by one bit, then add.
constexpr u32 checksum_step(u32 sum, u8 byte) noexcept {
    return detail::exfat_sum32_step(sum, byte);
}

/// exFAT, from the specification of Microsoft.
class ExfatWriter final : public VolumeWriter {
public:
    /// Writes the boot regions, the FAT, the bitmap, the up-case table and the root directory.
    [[nodiscard]] Result<FormatReport> write(RawDrive& drive, u64 offset, u64 bytes, const FormatOptions& options,
                                             const std::function<void(f64)>& progress,
                                             const std::atomic<bool>* cancel) const override {
        const u32 sb = drive.sector_size();
        auto planned = plan_exfat(bytes, sb, options.cluster_bytes);
        if (!planned.ok()) {
            return planned.error();
        }
        const ExfatLayout l = planned.value();
        if (options.label.size() > 11 * 3) {
            return fail(ErrorCode::invalid_argument, "An exFAT label has 11 characters at most");
        }
        std::array<u8, 22> label{};
        usize label_units = 0;
        for (const char c : options.label) {
            if (label_units == 11) {
                return fail(ErrorCode::invalid_argument, "An exFAT label has 11 characters at most");
            }
            // The writer keeps the label as Latin-1 code units; other UTF-8 bytes become '_'.
            const auto b = static_cast<u8>(c);
            put_le16(&label[label_units * 2], b < 0x80 ? b : u16{'_'});
            ++label_units;
        }
        const u64 cluster = u64{l.sectors_per_cluster} * sb;
        const u32 serial = serial_or_clock(options.serial);
        u32 upcase_sum = 0;
        const auto& upcase = exfat_upcase_table(&upcase_sum);
        const u64 bitmap_bytes = (u64{l.clusters} + 7) / 8;
        const u32 bitmap_clusters = static_cast<u32>((bitmap_bytes + cluster - 1) / cluster);
        const u32 upcase_clusters = static_cast<u32>((upcase.size() + cluster - 1) / cluster);
        const u32 bitmap_first = 2;
        const u32 upcase_first = bitmap_first + bitmap_clusters;
        const u32 root_first = upcase_first + upcase_clusters;
        const u32 used = bitmap_clusters + upcase_clusters + 1;
        if (used > l.clusters) {
            return fail(ErrorCode::invalid_argument, "The volume is too small for exFAT");
        }
        const auto check = [&]() -> Result<void> {
            if (cancel != nullptr && cancel->load()) {
                return fail(ErrorCode::conflict, "The format was stopped");
            }
            return {};
        };
        const auto put = [&](u64 at, std::span<const u8> data) { return drive.write(offset + at, data); };

        // The boot regions: the main one at sector 0 and the backup at sector 12.
        std::vector<u8> boot(12 * u64{sb}, 0);
        u8* b = boot.data();
        b[0] = 0xEB;
        b[1] = 0x76;
        b[2] = 0x90;
        std::memcpy(b + 3, "EXFAT   ", 8);
        put_le64(b + 64, options.hidden_sectors);
        put_le64(b + 72, l.sectors);
        put_le32(b + 80, l.fat_offset);
        put_le32(b + 84, l.fat_sectors);
        put_le32(b + 88, l.heap_offset);
        put_le32(b + 92, l.clusters);
        put_le32(b + 96, root_first);
        put_le32(b + 100, serial);
        put_le16(b + 104, 0x0100);
        b[108] = static_cast<u8>(std::countr_zero(sb));
        b[109] = static_cast<u8>(std::countr_zero(l.sectors_per_cluster));
        b[110] = 1;
        b[111] = 0x80;
        b[112] = static_cast<u8>(u64{used} * 100 / l.clusters);
        std::fill(b + 120, b + 510, u8{0xF4});
        b[510] = 0x55;
        b[511] = 0xAA;
        for (u32 s = 1; s <= 8; ++s) {
            // The extended boot sectors end with the signature AA550000h.
            u8* e = b + u64{s} * sb;
            e[sb - 2] = 0x55;
            e[sb - 1] = 0xAA;
        }
        const u32 sum = exfat_boot_checksum(std::span<const u8>(boot.data(), 11 * u64{sb}), sb);
        for (u32 i = 0; i < sb / 4; ++i) {
            put_le32(b + 11 * u64{sb} + 4 * u64{i}, sum);
        }
        for (const u64 at : {u64{0}, 12 * u64{sb}}) {
            if (auto w = put(at, boot); !w.ok()) {
                return w.error();
            }
        }

        // The FAT: the media entry, then a chain for the bitmap, the up-case table and the root directory.
        const u64 fat_bytes = u64{l.fat_sectors} * sb;
        std::vector<u8> chunk;
        for (u64 at = 0; at < fat_bytes; at += kWriteChunk) {
            if (auto c = check(); !c.ok()) {
                return c.error();
            }
            chunk.assign(static_cast<usize>(std::min<u64>(kWriteChunk, fat_bytes - at)), 0);
            const auto set = [&](u32 index, u32 value) {
                const u64 pos = u64{index} * 4;
                if (pos >= at && pos + 4 <= at + chunk.size()) {
                    put_le32(chunk.data() + (pos - at), value);
                }
            };
            set(0, 0xFFFFFFF8);
            set(1, 0xFFFFFFFF);
            const auto chain = [&](u32 first, u32 count) {
                for (u32 c = first; c < first + count; ++c) {
                    set(c, c + 1 == first + count ? 0xFFFFFFFF : c + 1);
                }
            };
            chain(bitmap_first, bitmap_clusters);
            chain(upcase_first, upcase_clusters);
            chain(root_first, 1);
            if (auto w = put(u64{l.fat_offset} * sb + at, chunk); !w.ok()) {
                return w.error();
            }
            if (progress) {
                progress(0.8 * static_cast<f64>(at + chunk.size()) / static_cast<f64>(fat_bytes));
            }
        }

        // The allocation bitmap: one bit for each cluster of the heap, set for the clusters that are used.
        const u64 heap = u64{l.heap_offset} * sb;
        const u64 bitmap_area = u64{bitmap_clusters} * cluster;
        for (u64 at = 0; at < bitmap_area; at += kWriteChunk) {
            chunk.assign(static_cast<usize>(std::min<u64>(kWriteChunk, bitmap_area - at)), 0);
            for (u32 c = 0; c < used; ++c) {
                const u64 byte = c / 8;
                if (byte >= at && byte < at + chunk.size()) {
                    chunk[static_cast<usize>(byte - at)] |= static_cast<u8>(1U << (c % 8));
                }
            }
            if (auto w = put(heap + at, chunk); !w.ok()) {
                return w.error();
            }
        }

        // The up-case table.
        std::vector<u8> up(static_cast<usize>(u64{upcase_clusters} * cluster), 0);
        std::copy(upcase.begin(), upcase.end(), up.begin());
        if (auto w = put(heap + u64{upcase_first - 2} * cluster, up); !w.ok()) {
            return w.error();
        }

        // The root directory: the volume label, the allocation bitmap and the up-case table entries.
        std::vector<u8> root(static_cast<usize>(cluster), 0);
        u8* e = root.data();
        e[0] = label_units > 0 ? 0x83 : 0x03;
        e[1] = static_cast<u8>(label_units);
        std::copy(label.begin(), label.end(), e + 2);
        e += 32;
        e[0] = 0x81;
        put_le32(e + 20, bitmap_first);
        put_le64(e + 24, bitmap_bytes);
        e += 32;
        e[0] = 0x82;
        put_le32(e + 4, upcase_sum);
        put_le32(e + 20, upcase_first);
        put_le64(e + 24, upcase.size());
        if (auto w = put(heap + u64{root_first - 2} * cluster, root); !w.ok()) {
            return w.error();
        }
        if (auto f = drive.flush(); !f.ok()) {
            return f.error();
        }
        if (progress) {
            progress(1.0);
        }
        return FormatReport{VolumeKind::exfat, offset, l.sectors * sb, static_cast<u32>(cluster), l.clusters, serial};
    }
};

/// Gives the writer of a kind.
const VolumeWriter& writer_of(VolumeKind kind) {
    static const Fat32Writer fat32;
    static const ExfatWriter exfat;
    static const NtfsWriter ntfs;
    switch (kind) {
        case VolumeKind::fat32: return fat32;
        case VolumeKind::exfat: return exfat;
        case VolumeKind::ntfs: return ntfs;
    }
    return fat32;
}

}  // namespace

/// Gives the name of the kind.
const char* to_string(VolumeKind kind) noexcept {
    switch (kind) {
        case VolumeKind::fat32: return "FAT32";
        case VolumeKind::exfat: return "exFAT";
        case VolumeKind::ntfs: return "NTFS";
    }
    return "FAT32";
}

/// Compares the name without case.
Result<VolumeKind> parse_volume_kind(std::string_view name) {
    std::string lower;
    for (const char c : name) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (lower == "fat32") {
        return VolumeKind::fat32;
    }
    if (lower == "exfat") {
        return VolumeKind::exfat;
    }
    if (lower == "ntfs") {
        return VolumeKind::ntfs;
    }
    return fail(ErrorCode::invalid_argument, "The file system is fat32, exfat or ntfs, not " + std::string(name));
}

/// Gives "fat32" for FAT32 and "ntfs" for the others.
const PartitionKind& partition_kind_of(VolumeKind kind) noexcept {
    return *find_partition_kind(kind == VolumeKind::fat32 ? "fat32" : "ntfs");
}

/// Asks the writer of the kind.
Result<FormatReport> format_volume(RawDrive& drive, u64 offset, u64 bytes, const FormatOptions& options,
                                   const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const u32 sb = drive.sector_size();
    if (offset % sb != 0 || bytes % sb != 0 || bytes == 0 || offset > drive.size() || bytes > drive.size() - offset) {
        return fail(ErrorCode::invalid_argument, "The volume must be whole sectors inside the drive");
    }
    return writer_of(options.kind).write(drive, offset, bytes, options, progress, cancel);
}

/// Formats the range of the partition, and gives its entry with the type of the file system.
Result<LayoutEntry> format_partition(RawDrive& drive, const PartitionLayout& layout, u32 number, FormatOptions options,
                                     const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const LayoutEntry* entry = layout.find(number);
    if (entry == nullptr) {
        return fail(ErrorCode::not_found, "The table has no partition " + std::to_string(number));
    }
    if (layout.sector_bytes() != drive.sector_size()) {
        return fail(ErrorCode::invalid_argument, "The layout and the drive have other sector sizes");
    }
    options.hidden_sectors = entry->first;
    auto report = format_volume(drive, entry->first * layout.sector_bytes(), entry->sectors * layout.sector_bytes(),
                                options, progress, cancel);
    if (!report.ok()) {
        return report.error();
    }
    return with_volume_type(*entry, options.kind);
}

/// Sets the MBR type and the GPT type of the partition kind, and clears the type of the label.
LayoutEntry with_volume_type(LayoutEntry entry, VolumeKind kind) {
    const auto& k = partition_kind_of(kind);
    entry.mbr_type = k.mbr_type;
    entry.type_guid = *parse_guid(k.gpt_type);
    entry.type_code = 0;
    entry.type_id.clear();
    return entry;
}

/// Picks the cluster size, puts the FAT after both boot regions, and the heap at a whole cluster.
Result<ExfatLayout> plan_exfat(u64 bytes, u32 sector_bytes, u32 cluster_bytes) {
    if (sector_bytes < 512 || sector_bytes > 4096 || (sector_bytes & (sector_bytes - 1)) != 0) {
        return fail(ErrorCode::invalid_argument, "The sector size is 512, 1024, 2048 or 4096 bytes");
    }
    if (bytes < 1024 * 1024) {
        return fail(ErrorCode::invalid_argument, "An exFAT volume has 1 MiB at least");
    }
    if (cluster_bytes == 0) {
        cluster_bytes = bytes <= 256ULL * 1000 * 1000 ? 4096 : bytes <= 32ULL * 1000 * 1000 * 1000 ? 32768 : 131072;
    }
    if (cluster_bytes < sector_bytes || cluster_bytes > 32U * 1024 * 1024 ||
        (cluster_bytes & (cluster_bytes - 1)) != 0) {
        return fail(ErrorCode::invalid_argument,
                    "The exFAT cluster size is a power of two from the sector size to "
                    "32 MiB");
    }
    ExfatLayout l;
    l.sector_bytes = sector_bytes;
    l.sectors = bytes / sector_bytes;
    l.sectors_per_cluster = cluster_bytes / sector_bytes;
    const u64 spc = l.sectors_per_cluster;
    // The FAT starts after the main and the backup boot regions (24 sectors), at a whole cluster or 1 MiB.
    const u64 align = std::min<u64>(spc, 1024 * 1024 / sector_bytes);
    const u64 fat_offset = (24 + align - 1) / align * align;
    const u64 estimate = (l.sectors - fat_offset) / spc;
    const u64 fat_sectors = ((estimate + 2) * 4 + sector_bytes - 1) / sector_bytes;
    const u64 heap = (fat_offset + fat_sectors + spc - 1) / spc * spc;
    if (heap >= l.sectors) {
        return fail(ErrorCode::invalid_argument, "The volume is too small for exFAT with this cluster size");
    }
    const u64 clusters = std::min<u64>((l.sectors - heap) / spc, 0xFFFFFFF5ULL);
    if (l.sectors > 0xFFFFFFFFULL * spc + heap || clusters < 4) {
        return fail(ErrorCode::invalid_argument, "The volume size does not fit exFAT with this cluster size");
    }
    l.fat_offset = static_cast<u32>(fat_offset);
    l.fat_sectors = static_cast<u32>(fat_sectors);
    l.heap_offset = static_cast<u32>(heap);
    l.clusters = static_cast<u32>(clusters);
    return l;
}

/// Adds each byte of the first 11 sectors, without bytes 106, 107 and 112 of the boot sector.
u32 exfat_boot_checksum(std::span<const u8> eleven_sectors, u32 sector_bytes) noexcept {
    u32 sum = 0;
    const usize n = std::min<usize>(eleven_sectors.size(), 11 * usize{sector_bytes});
    for (usize i = 0; i < n; ++i) {
        if (i == 106 || i == 107 || i == 112) {
            continue;
        }
        sum = checksum_step(sum, eleven_sectors[i]);
    }
    return sum;
}

namespace {

/// Reads one sector of a volume.
Result<std::vector<u8>> read_volume_sector(RawDrive& drive, u64 sector) {
    std::vector<u8> data(drive.sector_size());
    if (auto read = drive.read(sector * drive.sector_size(), data); !read.ok()) {
        return read.error();
    }
    return data;
}

/// Sets the 32-bit hidden sectors field (offset 1Ch) of a FAT or NTFS boot sector at a sector, when it has the 55h AAh
/// signature.
Result<void> set_hidden_sectors(RawDrive& drive, u64 sector, u32 hidden) {
    auto data = read_volume_sector(drive, sector);
    if (!data.ok()) {
        return data.error();
    }
    auto& d = data.value();
    if (d[510] != 0x55 || d[511] != 0xAA) {
        return {};
    }
    put_le32(d.data() + 0x1C, hidden);
    return drive.write(sector * drive.sector_size(), d);
}

/// Sets PartitionOffset in one exFAT boot region at a sector and writes the checksum sector again.
Result<void> set_exfat_offset(RawDrive& drive, u64 region, u64 offset) {
    const u32 sb = drive.sector_size();
    std::vector<u8> sectors(12 * usize{sb});
    if (auto read = drive.read(region * sb, sectors); !read.ok()) {
        return read;
    }
    if (std::memcmp(sectors.data() + 3, "EXFAT   ", 8) != 0) {
        return {};
    }
    put_le64(sectors.data() + 0x40, offset);
    const u32 sum = exfat_boot_checksum(std::span<const u8>(sectors.data(), 11 * usize{sb}), sb);
    for (usize i = 11 * usize{sb}; i + 4 <= sectors.size(); i += 4) {
        put_le32(sectors.data() + i, sum);
    }
    return drive.write(region * sb, sectors);
}

}  // namespace

/// Reads the boot sector, finds the file system by its OEM name and BIOS parameter block, and changes the start
/// fields in the boot sector and in its backups.
Result<bool> relocate_volume(RawDrive& drive, u64 first_sector, u64 sectors) {
    const u32 sb = drive.sector_size();
    if (sb < 512 || sectors == 0) {
        return false;
    }
    auto boot = read_volume_sector(drive, first_sector);
    if (!boot.ok()) {
        return boot.error();
    }
    const auto& b = boot.value();
    if (std::memcmp(b.data() + 3, "EXFAT   ", 8) == 0) {
        if (b[0x6C] >= 31 || (u32{1} << b[0x6C]) != sb || sectors < 24) {
            return false;
        }
        for (const u64 region : {first_sector, first_sector + 12}) {
            if (auto set = set_exfat_offset(drive, region, first_sector); !set.ok()) {
                return set.error();
            }
        }
        if (auto flushed = drive.flush(); !flushed.ok()) {
            return flushed.error();
        }
        return true;
    }
    const u32 bytes_per_sector = le16(b.data() + 11);
    const bool jump = b[0] == 0xEB || b[0] == 0xE9;
    if (!jump || bytes_per_sector != sb || b[510] != 0x55 || b[511] != 0xAA || first_sector > 0xFFFFFFFFULL) {
        return false;
    }
    const auto hidden = static_cast<u32>(first_sector);
    std::vector<u64> places{first_sector};
    if (std::memcmp(b.data() + 3, "NTFS    ", 8) == 0) {
        const u64 total = le64(b.data() + 0x28);
        if (total < sectors) {
            places.push_back(first_sector + total);
        }
    } else {
        const u16 reserved = le16(b.data() + 0x0E);
        const u8 fats = b[0x10];
        if (reserved == 0 || fats == 0 || fats > 2 || b[0x0D] == 0 || (b[0x0D] & (b[0x0D] - 1)) != 0) {
            return false;
        }
        const u16 backup = le16(b.data() + 0x32);
        if (le16(b.data() + 0x16) == 0 && backup != 0 && backup < reserved) {
            places.push_back(first_sector + backup);
        }
    }
    for (const u64 place : places) {
        if (auto set = set_hidden_sectors(drive, place, hidden); !set.ok()) {
            return set.error();
        }
    }
    if (auto flushed = drive.flush(); !flushed.ok()) {
        return flushed.error();
    }
    return true;
}

/// Compresses the NTFS up-case table once: identity runs become FFFFh and the length.
const std::vector<u8>& exfat_upcase_table(u32* checksum) {
    struct Table {
        std::vector<u8> bytes;
        u32 sum{0};
    };
    static const Table table = [] {
        const auto& upper = ntfs_upcase_table();
        std::vector<u16> units;
        for (u32 i = 0; i < 65536;) {
            u32 run = 0;
            while (i + run < 65536 && run < 0xFFFF && upper[i + run] == i + run) {
                ++run;
            }
            if (run > 1 || (run == 1 && i == 0xFFFF)) {
                units.push_back(0xFFFF);
                units.push_back(static_cast<u16>(run));
                i += run;
                continue;
            }
            units.push_back(upper[i]);
            ++i;
        }
        Table t;
        t.bytes.resize(units.size() * 2);
        for (usize i = 0; i < units.size(); ++i) {
            put_le16(&t.bytes[i * 2], units[i]);
        }
        for (const u8 byte : t.bytes) {
            t.sum = checksum_step(t.sum, byte);
        }
        return t;
    }();
    if (checksum != nullptr) {
        *checksum = table.sum;
    }
    return table.bytes;
}

}  // namespace dc::fs
