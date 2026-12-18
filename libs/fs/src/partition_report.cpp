// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/partition_report.hpp>

#include "le_bytes.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <string_view>
#include <utility>

namespace dc::fs {

namespace {

using detail::le16;
using detail::le32;
using detail::le64;

/// The largest GPT entry array that the report reads (bytes).
constexpr u64 kMaxArray = 1U << 20U;
/// The largest number of extended boot records that the report follows.
constexpr usize kMaxRecords = 128;
/// The bytes that the scan of the free space reads at each place outside deep mode.
constexpr usize kQuickProbe = 4096;
/// The bytes that the deep scan reads at one time.
constexpr u64 kDeepChunk = 1U << 20U;
/// The range at the start of a free range where the scan also tries each multiple of 63 sectors.
constexpr u64 kCylinderZone = 64ULL << 20U;

/// Gives the bytes of a source.
u64 source_bytes(const BlockSource& source) noexcept {
    return source.block_count() * source.block_size();
}

/// Reads bytes at an offset; a range past the end is cut at the end.
Result<std::vector<u8>> read_range(BlockSource& source, u64 offset, u64 size) {
    const u64 total = source_bytes(source);
    if (offset >= total) {
        return std::vector<u8>{};
    }
    std::vector<u8> out(static_cast<usize>(std::min(size, total - offset)));
    if (auto r = source.read_bytes(offset, out); !r.ok()) {
        return r.error();
    }
    return out;
}

/// Gives hexadecimal text of a value with a width.
std::string hex(u64 v, int width) {
    std::array<char, 24> t{};
    std::snprintf(t.data(), t.size(), "%0*llX", width, static_cast<unsigned long long>(v));
    return t.data();
}

/// Gives hexadecimal text of bytes.
std::string hex_bytes(std::span<const u8> b) {
    std::string out;
    for (const u8 x : b) {
        out += hex(x, 2);
    }
    return out;
}

/// Gives a size as bytes, KB, MB, GB or TB with one decimal (powers of 1000), with the bytes in parentheses.
std::string size_text(u64 bytes) {
    constexpr const char* kUnits[] = {"bytes", "KB", "MB", "GB", "TB"};
    auto value = static_cast<f64>(bytes);
    usize unit = 0;
    while (value >= 1000.0 && unit + 1 < std::size(kUnits)) {
        value /= 1000.0;
        ++unit;
    }
    std::array<char, 48> t{};
    if (unit == 0) {
        std::snprintf(t.data(), t.size(), "%llu bytes", static_cast<unsigned long long>(bytes));
    } else {
        std::snprintf(t.data(), t.size(), "%.1f %s", value, kUnits[unit]);
    }
    return t.data();
}

/// Tells if CHS bytes agree with an LBA for 255 heads and 63 sectors. After the CHS limit, FEh FFh FFh and FFh FFh
/// FFh agree.
bool chs_agrees(const std::array<u8, 3>& chs, u64 lba) noexcept {
    constexpr u64 kHeads = 255;
    constexpr u64 kSectors = 63;
    if (lba >= 1024 * kHeads * kSectors) {
        return chs[1] == 0xFF && chs[2] == 0xFF && chs[0] >= 0xFE;
    }
    const u64 c = lba / (kHeads * kSectors);
    const std::array<u8, 3> expected{static_cast<u8>((lba / kSectors) % kHeads),
                                     static_cast<u8>((lba % kSectors + 1) | ((c >> 2U) & 0xC0U)),
                                     static_cast<u8>(c & 0xFFU)};
    return chs == expected;
}

/// Reads the record facts of one MBR or extended boot record.
MbrFacts record_facts(std::span<const u8> s, u64 lba, bool mbr) {
    MbrFacts f;
    f.lba = lba;
    f.signature = s[510] == 0x55 && s[511] == 0xAA;
    if (mbr) {
        f.disk_signature = le32(&s[440]);
        f.reserved = le16(&s[444]);
        f.boot_code = std::any_of(s.begin(), s.begin() + 440, [](u8 b) { return b != 0; });
        f.boot_code_sha256 = [&] {
            Sha256 sha;
            sha.update(s.first(440));
            return sha.finish();
        }();
    }
    for (u8 i = 0; i < 4; ++i) {
        const u8* e = &s[446 + 16 * usize{i}];
        if (e[4] == 0) {
            continue;
        }
        MbrEntryFacts m;
        m.slot = i;
        m.status = e[0];
        m.type = e[4];
        std::copy_n(e + 1, 3, m.chs_first.begin());
        std::copy_n(e + 5, 3, m.chs_last.begin());
        m.first_lba = le32(e + 8);
        m.sectors = le32(e + 12);
        const u64 base = mbr ? 0 : lba;
        m.chs_agrees = chs_agrees(m.chs_first, base + m.first_lba) &&
                       chs_agrees(m.chs_last, base + m.first_lba + (m.sectors == 0 ? 0 : m.sectors - 1));
        f.entries.push_back(m);
    }
    return f;
}

/// One raw GPT entry that has a type.
struct RawGptEntry {
    u32 number{0};
    u64 first{0};
    u64 last{0};
};

/// Reads a GPT header at a sector and its entry array. Gives nothing when the sector has no "EFI PART".
Result<std::optional<std::pair<GptFacts, std::vector<RawGptEntry>>>> read_gpt_facts(BlockSource& disk, u32 sb,
                                                                                    u64 lba) {
    using Found = std::optional<std::pair<GptFacts, std::vector<RawGptEntry>>>;
    auto h = read_range(disk, lba * sb, 512);
    if (!h.ok()) {
        return h.error();
    }
    const auto& b = h.value();
    if (b.size() < 512 || std::memcmp(b.data(), "EFI PART", 8) != 0) {
        return Found{};
    }
    GptFacts g;
    g.lba = lba;
    g.signature = true;
    g.revision = le32(&b[8]);
    g.header_bytes = le32(&b[12]);
    g.header_crc = le32(&b[16]);
    if (g.header_bytes >= 92 && g.header_bytes <= 512) {
        std::vector<u8> copy(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(g.header_bytes));
        std::fill_n(copy.begin() + 16, 4, u8{0});
        g.header_crc_computed = gpt_crc32(copy);
    } else {
        g.header_crc_computed = ~g.header_crc;
    }
    g.my_lba = le64(&b[24]);
    g.alternate_lba = le64(&b[32]);
    g.first_usable = le64(&b[40]);
    g.last_usable = le64(&b[48]);
    std::memcpy(g.disk_guid.data(), &b[56], 16);
    g.entries_lba = le64(&b[72]);
    g.entry_count = le32(&b[80]);
    g.entry_bytes = le32(&b[84]);
    g.entries_crc = le32(&b[88]);
    std::vector<RawGptEntry> entries;
    const u64 array_bytes = u64{g.entry_count} * g.entry_bytes;
    if (g.entry_bytes >= 128 && array_bytes <= kMaxArray && g.entries_lba < source_bytes(disk) / sb) {
        auto a = read_range(disk, g.entries_lba * sb, array_bytes);
        if (!a.ok()) {
            return a.error();
        }
        const auto& arr = a.value();
        g.entries_crc_computed = gpt_crc32(arr);
        Sha256 sha;
        sha.update(arr);
        g.entries_sha256 = sha.finish();
        for (u32 i = 0; i < g.entry_count && (u64{i} + 1) * g.entry_bytes <= arr.size(); ++i) {
            const u8* e = arr.data() + u64{i} * g.entry_bytes;
            if (std::all_of(e, e + 16, [](u8 x) { return x == 0; })) {
                continue;
            }
            entries.push_back({i + 1, le64(e + 32), le64(e + 40)});
        }
    } else {
        g.entries_crc_computed = ~g.entries_crc;
    }
    return Found{std::make_pair(g, std::move(entries))};
}

/// Collects the findings and keeps the report.
class Analyzer {
public:
    /// Keeps the disk and the options.
    Analyzer(BlockSource& disk, const PartitionScanOptions& options) : disk_(disk), options_(options) {}

    /// Reads all parts of the report in their order.
    Result<PartitionReport> run() {
        r_.disk_bytes = source_bytes(disk_);
        if (r_.disk_bytes < 512) {
            return fail(ErrorCode::invalid_argument, "The disk is smaller than one sector");
        }
        auto table = read_partitions(disk_);
        if (!table.ok()) {
            return table.error();
        }
        r_.table = std::move(table).value();
        const auto scheme = r_.table.scheme;
        r_.sector_bytes =
            scheme == PartitionScheme::gpt || scheme == PartitionScheme::apple ? r_.table.sector_bytes : 512;
        // The other labels can have AA55h at the end of sector 0 (PC-98) without an MBR.
        const bool pc_disk =
            scheme == PartitionScheme::none || scheme == PartitionScheme::mbr || scheme == PartitionScheme::gpt;
        if (!pc_disk) {
            add(FindingLevel::info, "label", std::string("The disk has a ") + to_string(scheme));
        } else if (auto m = read_mbr(); !m.ok()) {
            return m.error();
        }
        if (!r_.table.checksum_ok) {
            add(FindingLevel::problem, "label-checksum",
                std::string("The checksum of the ") + to_string(scheme) +
                    " does not agree with its bytes: the label is damaged, or a tool changed it without its "
                    "checksum");
        }
        if (auto g = read_gpts(); !g.ok()) {
            return g.error();
        }
        take_rejected_mbr();
        if (auto p = read_partition_details(); !p.ok()) {
            return p.error();
        }
        check_overlaps();
        build_map();
        if (options_.scan_free_space) {
            if (auto s = scan_free_space(); !s.ok()) {
                return s.error();
            }
        }
        std::stable_sort(r_.findings.begin(), r_.findings.end(), [](const auto& a, const auto& b) {
            return a.level != b.level ? a.level > b.level : a.offset < b.offset;
        });
        return std::move(r_);
    }

private:
    /// Adds a finding.
    void add(FindingLevel level, std::string code, std::string text, u64 offset = 0) {
        r_.findings.push_back({level, std::move(code), std::move(text), offset});
    }

    /// Reads the MBR and the chain of extended boot records.
    Result<void> read_mbr() {
        auto s = read_range(disk_, 0, 512);
        if (!s.ok()) {
            return s.error();
        }
        if (s.value().size() < 512 || s.value()[510] != 0x55 || s.value()[511] != 0xAA) {
            if (r_.table.scheme == PartitionScheme::none) {
                add(FindingLevel::info, "no-table", "The disk has no partition table");
            }
            return {};
        }
        r_.mbr = record_facts(s.value(), 0, true);
        const u64 disk_sectors = r_.disk_bytes / 512;
        bool protective = false;
        bool other = false;
        for (const auto& e : r_.mbr->entries) {
            protective = protective || e.type == 0xEE;
            other = other || e.type != 0xEE;
            if (!e.chs_agrees && e.type != 0xEE) {
                add(FindingLevel::info, "mbr-chs",
                    "MBR entry " + std::to_string(e.slot + 1) +
                        " has CHS addresses that do not agree with its LBA "
                        "values (a tool other than a PC system wrote it, or it was changed)");
            }
            if (e.type != 0xEE && u64{e.first_lba} + e.sectors > disk_sectors) {
                add(FindingLevel::problem, "mbr-past-end",
                    "MBR entry " + std::to_string(e.slot + 1) + " ends after the end of the disk (" +
                        std::to_string(u64{e.first_lba} + e.sectors) + " sectors, the disk has " +
                        std::to_string(disk_sectors) +
                        "): the disk is smaller than the disk that the table was made "
                        "for",
                    u64{e.first_lba} * 512);
            }
            if (e.status != 0x00 && e.status != 0x80) {
                add(FindingLevel::problem, "mbr-status",
                    "MBR entry " + std::to_string(e.slot + 1) + " has the status byte " + hex(e.status, 2) +
                        "h, which is not 00h or 80h");
            }
            if (is_extended_mbr_type(e.type)) {
                read_chain(e.first_lba, e.sectors);
            }
        }
        if (protective && other) {
            add(FindingLevel::warning, "hybrid-mbr",
                "The MBR is a hybrid MBR: it has the GPT protective entry and other entries. Systems that read the "
                "MBR and systems that read the GPT can see other partitions");
        }
        if (r_.mbr->reserved == 0x5A5A) {
            add(FindingLevel::info, "mbr-copy-protected", "The MBR has 5A5Ah at byte 444 (copy-protected)");
        }
        return {};
    }

    /// Uses the primary MBR entries when read_partitions() refused the MBR (for example, because its entries overlap),
    /// so that the report still shows and checks them.
    void take_rejected_mbr() {
        if (r_.table.scheme != PartitionScheme::none || !r_.mbr || r_.gpt_primary || r_.gpt_backup) {
            return;
        }
        r_.table.scheme = PartitionScheme::mbr;
        r_.table.disk_signature = r_.mbr->disk_signature;
        for (const auto& e : r_.mbr->entries) {
            const u64 offset = u64{e.first_lba} * 512;
            if (is_extended_mbr_type(e.type) || e.sectors == 0 || offset >= r_.disk_bytes) {
                continue;
            }
            Partition p;
            p.number = e.slot + 1U;
            p.offset = offset;
            p.bytes = std::min<u64>(u64{e.sectors} * 512, r_.disk_bytes - offset);
            p.mbr_type = e.type;
            p.bootable = e.status == 0x80;
            p.type = mbr_type_text(e.type);
            r_.table.partitions.push_back(std::move(p));
        }
        add(FindingLevel::problem, "mbr-invalid",
            "The MBR breaks the rules of a partition table (entries that overlap, or a bad status byte): systems can "
            "ignore it and see an empty disk");
    }

    /// Follows the extended boot records of an extended partition, as read_partitions() does.
    void read_chain(u64 extended_first, u64 extended_sectors) {
        std::set<u64> seen;
        u64 record = extended_first;
        for (usize n = 0; n < kMaxRecords; ++n) {
            if (!seen.insert(record).second) {
                add(FindingLevel::problem, "ebr-loop", "The chain of extended boot records comes back to a record",
                    record * 512);
                return;
            }
            auto s = read_range(disk_, record * 512, 512);
            if (!s.ok() || s.value().size() < 512) {
                add(FindingLevel::problem, "ebr-read", "An extended boot record cannot be read", record * 512);
                return;
            }
            auto facts = record_facts(s.value(), record, false);
            if (!facts.signature) {
                add(FindingLevel::problem, "ebr-signature",
                    "An extended boot record has no 55h AAh signature: the chain of logical partitions stops here",
                    record * 512);
                return;
            }
            r_.extended.push_back(facts);
            const u8* link = s.value().data() + 446 + 16;
            if (!is_extended_mbr_type(link[4]) || le32(link + 8) == 0 || le32(link + 8) >= extended_sectors) {
                return;
            }
            record = extended_first + le32(link + 8);
        }
    }

    /// Reads both GPT copies, compares them, and checks the protective MBR.
    Result<void> read_gpts() {
        const u32 sb = r_.sector_bytes;
        const u64 last = r_.disk_bytes / sb - 1;
        auto primary = read_gpt_facts(disk_, sb, 1);
        if (!primary.ok()) {
            return primary.error();
        }
        std::vector<RawGptEntry> entries;
        u64 backup_lba = last;
        if (primary.value()) {
            r_.gpt_primary = primary.value()->first;
            entries = primary.value()->second;
            if (r_.gpt_primary->alternate_lba != 0 && r_.gpt_primary->alternate_lba <= last) {
                backup_lba = r_.gpt_primary->alternate_lba;
            }
        }
        auto backup = read_gpt_facts(disk_, sb, backup_lba);
        if (!backup.ok()) {
            return backup.error();
        }
        if (!backup.value() && backup_lba != last) {
            backup = read_gpt_facts(disk_, sb, last);
            if (!backup.ok()) {
                return backup.error();
            }
        }
        if (backup.value()) {
            r_.gpt_backup = backup.value()->first;
            if (!r_.gpt_primary || !r_.gpt_primary->valid()) {
                entries = backup.value()->second;
            }
        }
        if (!r_.gpt_primary && !r_.gpt_backup) {
            if (r_.mbr && std::any_of(r_.mbr->entries.begin(), r_.mbr->entries.end(),
                                      [](const auto& e) { return e.type == 0xEE; })) {
                add(FindingLevel::problem, "gpt-missing",
                    "The MBR protects a GPT, but neither GPT header is on the disk");
            }
            return {};
        }
        check_gpt_copy(r_.gpt_primary, "primary", 1);
        check_gpt_copy(r_.gpt_backup, "backup", last);
        if (r_.gpt_primary && r_.gpt_backup && r_.gpt_primary->valid() && r_.gpt_backup->valid()) {
            const auto& p = *r_.gpt_primary;
            const auto& b = *r_.gpt_backup;
            if (p.entries_sha256 != b.entries_sha256 || p.disk_guid != b.disk_guid ||
                p.first_usable != b.first_usable || p.last_usable != b.last_usable) {
                add(FindingLevel::problem, "gpt-copies-differ",
                    "The primary and the backup GPT are not the same: one copy was changed without the other",
                    b.lba * sb);
            }
        }
        if (r_.gpt_primary && !r_.gpt_backup) {
            add(FindingLevel::problem, "gpt-backup-missing",
                "The backup GPT header is not on the disk (the last sector, or the sector that the primary header "
                "gives)",
                backup_lba * sb);
        }
        if (!r_.mbr) {
            add(FindingLevel::warning, "gpt-no-protective-mbr",
                "The disk has a GPT but sector 0 has no MBR: old systems can see the disk as empty");
        } else if (std::none_of(r_.mbr->entries.begin(), r_.mbr->entries.end(),
                                [](const auto& e) { return e.type == 0xEE; })) {
            add(FindingLevel::warning, "gpt-no-protective-entry",
                "The disk has a GPT but the MBR has no protective entry (EEh): a system that reads the MBR can "
                "overwrite the GPT partitions");
        }
        const GptFacts& g = r_.gpt_primary && r_.gpt_primary->valid() ? *r_.gpt_primary : *r_.gpt_backup;
        for (const auto& e : entries) {
            if (e.last < e.first) {
                add(FindingLevel::problem, "gpt-entry-order",
                    "GPT entry " + std::to_string(e.number) + " ends before it starts", e.first * sb);
            } else if (e.last > last) {
                add(FindingLevel::problem, "gpt-past-end",
                    "GPT entry " + std::to_string(e.number) + " ends after the end of the disk", e.first * sb);
            } else if (e.first < g.first_usable || e.last > g.last_usable) {
                add(FindingLevel::problem, "gpt-outside-usable",
                    "GPT entry " + std::to_string(e.number) + " is outside the usable sectors of the header",
                    e.first * sb);
            }
        }
        return {};
    }

    /// Checks one GPT copy: its CRC values, its own place, and the place of the other copy.
    void check_gpt_copy(const std::optional<GptFacts>& copy, const char* which, u64 expected_lba) {
        if (!copy) {
            return;
        }
        const u32 sb = r_.sector_bytes;
        const u64 last = r_.disk_bytes / sb - 1;
        const std::string name = which;
        if (copy->header_crc != copy->header_crc_computed) {
            add(FindingLevel::problem, "gpt-" + name + "-header-crc",
                "The " + name + " GPT header has a bad CRC-32 (stored " + hex(copy->header_crc, 8) + "h, computed " +
                    hex(copy->header_crc_computed, 8) + "h)",
                copy->lba * sb);
        }
        if (copy->entries_crc != copy->entries_crc_computed) {
            add(FindingLevel::problem, "gpt-" + name + "-entries-crc",
                "The " + name + " GPT entry array has a bad CRC-32 (stored " + hex(copy->entries_crc, 8) +
                    "h, computed " + hex(copy->entries_crc_computed, 8) + "h)",
                copy->entries_lba * sb);
        }
        if (copy->my_lba != copy->lba) {
            add(FindingLevel::problem, "gpt-" + name + "-my-lba",
                "The " + name + " GPT header gives sector " + std::to_string(copy->my_lba) +
                    " for itself, but it is "
                    "in sector " +
                    std::to_string(copy->lba),
                copy->lba * sb);
        }
        if (name == "primary" && copy->alternate_lba != last) {
            add(FindingLevel::warning, "gpt-backup-not-at-end",
                "The primary GPT header puts the backup header in sector " + std::to_string(copy->alternate_lba) +
                    ", but the last sector is " + std::to_string(last) +
                    ": the disk image was copied to a disk of another size",
                copy->lba * sb);
        }
        if (copy->lba != expected_lba && name == "backup") {
            add(FindingLevel::warning, "gpt-backup-place",
                "The backup GPT header is in sector " + std::to_string(copy->lba) + ", not in the last sector",
                copy->lba * sb);
        }
        if (copy->revision != 0x00010000) {
            add(FindingLevel::info, "gpt-revision",
                "The " + name + " GPT header has revision " + hex(copy->revision, 8) + "h, not 00010000h");
        }
    }

    /// Reads the start of each partition, finds its file system, and checks the type, the size and the backup boot
    /// sector.
    Result<void> read_partition_details() {
        for (const auto& p : r_.table.partitions) {
            if (p.reserved) {
                continue;  // The label keeps it for itself (the Apple map, the SGI volume header).
            }
            PartitionDetail d;
            d.partition = p;
            d.aligned_1mib = p.offset % (1024 * 1024) == 0;
            d.aligned_4k = p.offset % 4096 == 0;
            auto start = read_range(disk_, p.offset, std::min<u64>(p.bytes, kProbeBytes));
            if (!start.ok()) {
                add(FindingLevel::problem, "partition-read",
                    "Partition " + std::to_string(p.number) + " cannot be read: " + start.error().message, p.offset);
                r_.partitions.push_back(std::move(d));
                continue;
            }
            d.volume = probe_volume(start.value());
            if (!d.aligned_4k) {
                add(FindingLevel::warning, "partition-align-4k",
                    "Partition " + std::to_string(p.number) +
                        " does not start at a multiple of 4096 bytes: writes "
                        "are slower on flash memory and on disks with 4096-byte sectors",
                    p.offset);
            } else if (!d.aligned_1mib) {
                add(FindingLevel::info, "partition-align-1mib",
                    "Partition " + std::to_string(p.number) + " does not start at a multiple of 1 MiB", p.offset);
            }
            if (d.volume && d.volume->bytes != 0) {
                if (d.volume->bytes > p.bytes) {
                    add(FindingLevel::problem, "volume-larger",
                        "The " + d.volume->file_system + " volume of partition " + std::to_string(p.number) + " (" +
                            size_text(d.volume->bytes) + ") is larger than the partition (" + size_text(p.bytes) +
                            "): the partition was made smaller without the volume",
                        p.offset);
                } else {
                    d.slack_bytes = p.bytes - d.volume->bytes;
                    // NTFS keeps its backup boot sector in the sector after the volume.
                    const u64 expected = d.volume->file_system == "NTFS" ? 512 : 0;
                    if (d.slack_bytes > std::max<u64>(expected, 1024 * 1024)) {
                        add(FindingLevel::info, "volume-slack",
                            "Partition " + std::to_string(p.number) + " has " + size_text(d.slack_bytes) +
                                " after the end of its " + d.volume->file_system +
                                " volume: data can hide there, or the volume was made smaller",
                            p.offset + d.volume->bytes);
                    }
                }
            }
            check_type(d);
            if (d.volume) {
                if (auto b = check_backup_boot(d, start.value()); !b.ok()) {
                    return b;
                }
            } else if (start.value().size() >= 512 &&
                       std::any_of(start.value().begin(), start.value().end(), [](u8 x) { return x != 0; })) {
                add(FindingLevel::info, "partition-unknown-fs",
                    "Partition " + std::to_string(p.number) + " has data, but no file system that Dub knows", p.offset);
            } else {
                add(FindingLevel::info, "partition-empty",
                    "Partition " + std::to_string(p.number) + " has no file system (its start is zeros)", p.offset);
            }
            if (p.attributes & (1ULL << 62U)) {
                add(FindingLevel::warning, "gpt-hidden",
                    "Partition " + std::to_string(p.number) + " has the GPT attribute \"hidden\" (bit 62)", p.offset);
            }
            if (p.mbr_type >= 0x11 && p.mbr_type <= 0x1E && p.mbr_type != 0x12) {
                add(FindingLevel::warning, "mbr-hidden",
                    "Partition " + std::to_string(p.number) + " has a hidden MBR type (" + mbr_type_text(p.mbr_type) +
                        ")",
                    p.offset);
            }
            r_.partitions.push_back(std::move(d));
        }
        return {};
    }

    /// Tells if the type of a partition fits its file system, for the common file systems.
    void check_type(const PartitionDetail& d) {
        if (!d.volume) {
            return;
        }
        const auto& fs = d.volume->file_system;
        const auto& p = d.partition;
        std::string_view family;
        if (fs == "FAT12" || fs == "FAT16" || fs == "FAT32" || fs == "NTFS" || fs == "exFAT" || fs == "BitLocker") {
            family = "windows";
        } else if (fs.rfind("ext", 0) == 0 || fs == "XFS" || fs == "Btrfs" || fs.rfind("LUKS", 0) == 0) {
            family = "linux";
        } else if (fs == "HFS+" || fs == "HFSX" || fs == "APFS") {
            family = "apple";
        } else {
            return;
        }
        bool fits = true;
        if (r_.table.scheme != PartitionScheme::gpt && p.mbr_type != 0) {
            // The other labels give the MBR type that agrees with their own type.
            const u8 t = p.mbr_type;
            static constexpr u8 kWindows[] = {0x01, 0x04, 0x06, 0x07, 0x0B, 0x0C, 0x0E, 0x11, 0x14,
                                              0x16, 0x17, 0x1B, 0x1C, 0x1E, 0x27, 0x42, 0xEF};
            if (family == "windows") {
                fits = std::find(std::begin(kWindows), std::end(kWindows), t) != std::end(kWindows);
            } else if (family == "linux") {
                fits = t == 0x83 || t == 0x8E || t == 0xFD;
            } else {
                fits = t == 0xAF || t == 0xAB;
            }
        } else if (r_.table.scheme == PartitionScheme::gpt) {
            const std::string type = p.type;
            if (family == "windows") {
                fits = type == "Microsoft basic data" || type == "EFI system" || type == "Windows recovery" ||
                       type == "Windows LDM data" || type == "Windows Storage Spaces";
            } else if (family == "linux") {
                fits = type.rfind("Linux", 0) == 0;
            } else {
                fits = type.rfind("Apple", 0) == 0;
            }
        }
        if (!fits) {
            add(FindingLevel::warning, "type-mismatch",
                "Partition " + std::to_string(p.number) + " has the type \"" + p.type + "\" but holds " + fs +
                    ": a tool changed the type, or the volume is from another system",
                p.offset);
        }
    }

    /// Compares the boot sector of a FAT32, NTFS or exFAT volume with its backup copy.
    Result<void> check_backup_boot(const PartitionDetail& d, const std::vector<u8>& start) {
        const auto& fs = d.volume->file_system;
        const auto& p = d.partition;
        if (start.size() < 512) {
            return {};
        }
        const u32 bps = le16(&start[11]);
        u64 backup = 0;
        if (fs == "FAT32") {
            backup = u64{le16(&start[50])} * bps;
        } else if (fs == "NTFS") {
            backup = d.volume->bytes;
        } else if (fs == "exFAT") {
            backup = 12ULL << start[108];
        } else {
            return {};
        }
        if (backup == 0 || backup + 512 > p.bytes) {
            if (fs == "NTFS") {
                add(FindingLevel::warning, "ntfs-no-backup-room",
                    "Partition " + std::to_string(p.number) +
                        " has no room for the NTFS backup boot sector after "
                        "the volume",
                    p.offset);
            }
            return {};
        }
        auto copy = read_range(disk_, p.offset + backup, 512);
        if (!copy.ok()) {
            return copy.error();
        }
        const auto& c = copy.value();
        bool same = c.size() == 512;
        for (usize i = 0; same && i < 512; ++i) {
            // exFAT changes VolumeFlags (106, 107) and PercentInUse (112) only in the main boot sector.
            if (fs == "exFAT" && (i == 106 || i == 107 || i == 112)) {
                continue;
            }
            same = c[i] == start[i];
        }
        if (!same) {
            add(FindingLevel::warning, "backup-boot-differs",
                "The backup boot sector of the " + fs + " volume of partition " + std::to_string(p.number) +
                    " is not the same as the boot sector: one was changed or damaged",
                p.offset + backup);
        }
        return {};
    }

    /// Finds partitions that overlap.
    void check_overlaps() {
        auto parts = r_.table.partitions;
        std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
        for (usize i = 1; i < parts.size(); ++i) {
            for (usize j = 0; j < i; ++j) {
                if (parts[i].offset < parts[j].offset + parts[j].bytes) {
                    add(FindingLevel::problem, "overlap",
                        "Partitions " + std::to_string(parts[j].number) + " and " + std::to_string(parts[i].number) +
                            " overlap: a write to one can destroy the other",
                        parts[i].offset);
                }
            }
        }
    }

    /// Makes the map: the table sectors, the partitions, and the unallocated ranges between them.
    void build_map() {
        const u32 sb = r_.sector_bytes;
        std::vector<DiskRegion> used;
        if (r_.mbr) {
            used.push_back({RegionKind::table, 0, 512, 0, false});
        }
        for (const auto& e : r_.extended) {
            used.push_back({RegionKind::table, e.lba * 512, 512, 0, false});
        }
        const auto add_gpt = [&](const std::optional<GptFacts>& g) {
            if (!g) {
                return;
            }
            const u64 array = (u64{g->entry_count} * g->entry_bytes + sb - 1) / sb;
            used.push_back({RegionKind::table, g->lba * sb, sb, 0, false});
            if (array * sb <= kMaxArray && g->entries_lba * sb < r_.disk_bytes) {
                used.push_back({RegionKind::table, g->entries_lba * sb,
                                std::min(array * sb, r_.disk_bytes - g->entries_lba * sb), 0, false});
            }
        };
        add_gpt(r_.gpt_primary);
        add_gpt(r_.gpt_backup);
        for (const auto& [offset, bytes] : r_.table.label_ranges) {
            used.push_back({RegionKind::table, offset, bytes, 0, false});
        }
        for (const auto& p : r_.table.partitions) {
            used.push_back({RegionKind::partition, p.offset, p.bytes, p.number, false});
        }
        std::stable_sort(used.begin(), used.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
        u64 cursor = 0;
        for (const auto& u : used) {
            if (u.offset > cursor) {
                r_.map.push_back({RegionKind::unallocated, cursor, u.offset - cursor, 0, false});
            }
            r_.map.push_back(u);
            cursor = std::max(cursor, u.offset + u.bytes);
        }
        if (cursor < r_.disk_bytes) {
            r_.map.push_back({RegionKind::unallocated, cursor, r_.disk_bytes - cursor, 0, false});
        }
    }

    /// Gives the places to probe in one unallocated range.
    std::vector<u64> candidates(const DiskRegion& g) const {
        std::set<u64> out;
        const u64 end = g.offset + g.bytes;
        const u64 first = (g.offset + 511) / 512 * 512;
        if (first < end) {
            out.insert(first);
        }
        constexpr u64 kMiB = 1024 * 1024;
        for (u64 o = (g.offset + kMiB - 1) / kMiB * kMiB; o < end; o += kMiB) {
            out.insert(o);
        }
        constexpr u64 kCylinder = 63 * 512;
        const u64 zone_end = std::min(end, g.offset + kCylinderZone);
        for (u64 o = (g.offset + kCylinder - 1) / kCylinder * kCylinder; o < zone_end; o += kCylinder) {
            out.insert(o);
        }
        return {out.begin(), out.end()};
    }

    /// Tells if a volume was already found (the same file system, size and serial): a backup boot sector.
    bool known_volume(const VolumeSignature& v) const {
        const auto same = [&](const VolumeSignature& w) {
            return w.file_system == v.file_system && w.bytes == v.bytes && w.serial == v.serial && !v.serial.empty();
        };
        return std::any_of(r_.found.begin(), r_.found.end(), [&](const auto& f) { return same(f.volume); }) ||
               std::any_of(r_.partitions.begin(), r_.partitions.end(),
                           [&](const auto& d) { return d.volume && same(*d.volume); });
    }

    /// Records a volume that the scan found at an offset.
    void found_volume(u64 offset, VolumeSignature v) {
        if (known_volume(v)) {
            return;
        }
        add(FindingLevel::warning, "hidden-volume",
            "A " + v.file_system + " volume" + (v.label.empty() ? std::string() : " \"" + v.label + "\"") +
                (v.bytes != 0 ? " of " + size_text(v.bytes) : std::string()) + " starts at byte " +
                std::to_string(offset) + " in unallocated space: a deleted partition, or a hidden one",
            offset);
        r_.found.push_back({offset, std::move(v)});
    }

    /// Probes the unallocated ranges, at the boundaries or at each sector.
    Result<void> scan_free_space() {
        u64 total = 0;
        for (const auto& g : r_.map) {
            total += g.kind == RegionKind::unallocated ? g.bytes : 0;
        }
        u64 done = 0;
        for (auto& g : r_.map) {
            if (g.kind != RegionKind::unallocated) {
                continue;
            }
            if (options_.cancel != nullptr && options_.cancel->load()) {
                r_.cancelled = true;
                break;
            }
            auto scanned = options_.deep ? scan_deep(g, done, total) : scan_quick(g, done, total);
            if (!scanned.ok()) {
                return scanned;
            }
            if (g.data && g.bytes >= 1024 * 1024) {
                add(FindingLevel::info, "unallocated-data",
                    "The unallocated range at byte " + std::to_string(g.offset) + " (" + size_text(g.bytes) +
                        ") has data: old files can be in it",
                    g.offset);
            }
        }
        if (options_.progress) {
            options_.progress(1.0);
        }
        return {};
    }

    /// Reads 4 KiB at each candidate place of a range and probes it.
    Result<void> scan_quick(DiskRegion& g, u64& done, u64 total) {
        const auto places = candidates(g);
        u64 skip_until = 0;
        for (usize i = 0; i < places.size(); ++i) {
            const u64 o = places[i];
            if (o < skip_until) {
                continue;
            }
            if (options_.cancel != nullptr && options_.cancel->load()) {
                r_.cancelled = true;
                return {};
            }
            auto b = read_range(disk_, o, kQuickProbe);
            if (!b.ok()) {
                return b.error();
            }
            g.data = g.data || std::any_of(b.value().begin(), b.value().end(), [](u8 x) { return x != 0; });
            if (auto v = probe_volume(b.value())) {
                skip_until = o + std::max<u64>(v->bytes, 512);
                found_volume(o, std::move(*v));
            }
            if (options_.progress && total != 0 && (i % 256) == 0) {
                options_.progress(static_cast<f64>(done + (o - g.offset)) / static_cast<f64>(total));
            }
        }
        done += g.bytes;
        return {};
    }

    /// Reads all of a range in chunks and probes each sector.
    Result<void> scan_deep(DiskRegion& g, u64& done, u64 total) {
        const u64 end = g.offset + g.bytes;
        u64 skip_until = 0;
        for (u64 chunk = g.offset; chunk < end; chunk += kDeepChunk) {
            if (options_.cancel != nullptr && options_.cancel->load()) {
                r_.cancelled = true;
                return {};
            }
            // The chunk and the bytes after it that a probe at its last sector can need.
            auto b = read_range(disk_, chunk, kDeepChunk + kQuickProbe);
            if (!b.ok()) {
                return b.error();
            }
            const auto& bytes = b.value();
            const u64 limit = std::min<u64>(kDeepChunk, end - chunk);
            g.data =
                g.data || std::any_of(bytes.begin(),
                                      bytes.begin() + static_cast<std::ptrdiff_t>(std::min<u64>(limit, bytes.size())),
                                      [](u8 x) { return x != 0; });
            for (u64 at = 0; at < limit && at < bytes.size(); at += 512) {
                if (chunk + at < skip_until) {
                    continue;
                }
                const std::span<const u8> view(bytes.data() + at, bytes.size() - static_cast<usize>(at));
                if (auto v = probe_volume(view.first(std::min<usize>(view.size(), kQuickProbe)))) {
                    skip_until = chunk + at + std::max<u64>(v->bytes, 512);
                    found_volume(chunk + at, std::move(*v));
                }
            }
            done += limit;
            if (options_.progress && total != 0) {
                options_.progress(static_cast<f64>(done) / static_cast<f64>(total));
            }
        }
        return {};
    }

    BlockSource& disk_;
    const PartitionScanOptions& options_;
    PartitionReport r_;
};

/// Escapes text for a JSON string.
std::string json_text(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<u8>(c) < 0x20) {
                    out += "\\u00" + hex(static_cast<u8>(c), 2);
                } else {
                    out += c;
                }
        }
    }
    return out + "\"";
}

/// Gives the name of a region kind.
const char* region_name(RegionKind kind) noexcept {
    switch (kind) {
        case RegionKind::table: return "table";
        case RegionKind::partition: return "partition";
        case RegionKind::unallocated: return "unallocated";
    }
    return "unallocated";
}

/// Writes the JSON object of a volume signature.
std::string json_volume(const VolumeSignature& v) {
    return "{\"file_system\":" + json_text(v.file_system) + ",\"bytes\":" + std::to_string(v.bytes) +
           ",\"label\":" + json_text(v.label) + ",\"serial\":" + json_text(v.serial) + "}";
}

/// Writes the JSON object of MBR facts.
std::string json_mbr(const MbrFacts& m, bool mbr) {
    std::string out = "{\"lba\":" + std::to_string(m.lba) + ",\"signature\":" + (m.signature ? "true" : "false");
    if (mbr) {
        out += ",\"disk_signature\":\"" + hex(m.disk_signature, 8) + "\",\"reserved\":\"" + hex(m.reserved, 4) +
               "\",\"boot_code\":" + (m.boot_code ? "true" : "false") + ",\"boot_code_sha256\":\"" +
               hex_bytes(m.boot_code_sha256) + "\"";
    }
    out += ",\"entries\":[";
    for (usize i = 0; i < m.entries.size(); ++i) {
        const auto& e = m.entries[i];
        out += (i == 0 ? "" : ",") + std::string("{\"slot\":") + std::to_string(e.slot) + ",\"status\":\"" +
               hex(e.status, 2) + "\",\"type\":\"" + hex(e.type, 2) +
               "\",\"type_name\":" + json_text(mbr_type_text(e.type)) + ",\"chs_first\":\"" + hex_bytes(e.chs_first) +
               "\",\"chs_last\":\"" + hex_bytes(e.chs_last) + "\",\"first_lba\":" + std::to_string(e.first_lba) +
               ",\"sectors\":" + std::to_string(e.sectors) + ",\"chs_agrees\":" + (e.chs_agrees ? "true" : "false") +
               "}";
    }
    return out + "]}";
}

/// Writes the JSON object of GPT facts.
std::string json_gpt(const GptFacts& g) {
    return "{\"lba\":" + std::to_string(g.lba) + ",\"valid\":" + (g.valid() ? "true" : "false") + ",\"revision\":\"" +
           hex(g.revision, 8) + "\",\"header_bytes\":" + std::to_string(g.header_bytes) + ",\"header_crc\":\"" +
           hex(g.header_crc, 8) + "\",\"header_crc_computed\":\"" + hex(g.header_crc_computed, 8) +
           "\",\"my_lba\":" + std::to_string(g.my_lba) + ",\"alternate_lba\":" + std::to_string(g.alternate_lba) +
           ",\"first_usable\":" + std::to_string(g.first_usable) + ",\"last_usable\":" + std::to_string(g.last_usable) +
           ",\"disk_guid\":\"" + guid_text(g.disk_guid) + "\",\"entries_lba\":" + std::to_string(g.entries_lba) +
           ",\"entry_count\":" + std::to_string(g.entry_count) + ",\"entry_bytes\":" + std::to_string(g.entry_bytes) +
           ",\"entries_crc\":\"" + hex(g.entries_crc, 8) + "\",\"entries_crc_computed\":\"" +
           hex(g.entries_crc_computed, 8) + "\",\"entries_sha256\":\"" + hex_bytes(g.entries_sha256) + "\"}";
}

}  // namespace

/// Gives the name of the level.
const char* to_string(FindingLevel level) noexcept {
    switch (level) {
        case FindingLevel::info: return "info";
        case FindingLevel::warning: return "warning";
        case FindingLevel::problem: return "problem";
    }
    return "info";
}

/// Runs the analyzer.
Result<PartitionReport> analyze_partitions(BlockSource& disk, const PartitionScanOptions& options) {
    return Analyzer(disk, options).run();
}

/// Writes the sections of the report, one fact on each line.
std::string partition_report_text(const PartitionReport& r) {
    std::string out;
    const auto line = [&](const std::string& text) { out += text + "\n"; };
    line("Disk: " + size_text(r.disk_bytes) + " (" + std::to_string(r.disk_bytes) + " bytes), sectors of " +
         std::to_string(r.sector_bytes) + " bytes");
    line(std::string("Partition table: ") + to_string(r.table.scheme) +
         (r.table.backup_gpt ? " (from the backup GPT)" : ""));
    if (r.mbr) {
        line("");
        line(
            "MBR: disk signature " + hex(r.mbr->disk_signature, 8) + "h, boot code " +
            (r.mbr->boot_code ? "present (SHA-256 " + hex_bytes(r.mbr->boot_code_sha256) + ")" : std::string("empty")));
        for (const auto& e : r.mbr->entries) {
            line("  Entry " + std::to_string(e.slot + 1) + ": type " + hex(e.type, 2) + "h (" + mbr_type_text(e.type) +
                 "), status " + hex(e.status, 2) + "h, LBA " + std::to_string(e.first_lba) + ", " +
                 std::to_string(e.sectors) + " sectors, CHS " + (e.chs_agrees ? "agrees" : "does not agree"));
        }
    }
    for (const auto& x : r.extended) {
        line("Extended boot record at LBA " + std::to_string(x.lba) + ": " + std::to_string(x.entries.size()) +
             " entries");
    }
    const auto gpt = [&](const std::optional<GptFacts>& g, const char* name) {
        if (!g) {
            return;
        }
        line("");
        line(std::string(name) + " GPT header at LBA " + std::to_string(g->lba) + ": " +
             (g->valid() ? "valid" : "DAMAGED"));
        line("  Disk GUID " + guid_text(g->disk_guid) + ", revision " + hex(g->revision, 8) + "h");
        line("  Header CRC-32 " + hex(g->header_crc, 8) + "h (computed " + hex(g->header_crc_computed, 8) + "h)");
        line("  Entries at LBA " + std::to_string(g->entries_lba) + ": " + std::to_string(g->entry_count) + " of " +
             std::to_string(g->entry_bytes) + " bytes, CRC-32 " + hex(g->entries_crc, 8) + "h (computed " +
             hex(g->entries_crc_computed, 8) + "h)");
        line("  Usable sectors " + std::to_string(g->first_usable) + " to " + std::to_string(g->last_usable) +
             ", other header at LBA " + std::to_string(g->alternate_lba));
    };
    gpt(r.gpt_primary, "Primary");
    gpt(r.gpt_backup, "Backup");
    line("");
    line("Partitions: " + std::to_string(r.partitions.size()));
    for (const auto& d : r.partitions) {
        const auto& p = d.partition;
        std::string text = "  " + std::to_string(p.number) + ": " + p.type + ", byte " + std::to_string(p.offset) +
                           ", " + size_text(p.bytes);
        if (!p.name.empty()) {
            text += ", name \"" + p.name + "\"";
        }
        if (d.volume) {
            text += ", " + d.volume->file_system;
            if (!d.volume->label.empty()) {
                text += " \"" + d.volume->label + "\"";
            }
            if (!d.volume->serial.empty()) {
                text += " serial " + d.volume->serial;
            }
        } else {
            text += ", no known file system";
        }
        if (d.slack_bytes != 0) {
            text += ", slack " + size_text(d.slack_bytes);
        }
        if (r.table.scheme == PartitionScheme::gpt) {
            text += ", GUID " + guid_text(p.guid);
        }
        line(text);
    }
    line("");
    line("Map:");
    for (const auto& m : r.map) {
        std::string text = "  " + std::to_string(m.offset) + " - " + std::to_string(m.offset + m.bytes - 1) + "  " +
                           region_name(m.kind);
        if (m.kind == RegionKind::partition) {
            text += " " + std::to_string(m.partition);
        }
        if (m.kind == RegionKind::unallocated) {
            text += std::string(m.data ? " (has data)" : "");
        }
        line(text + "  " + size_text(m.bytes));
    }
    if (!r.found.empty()) {
        line("");
        line("Volumes in unallocated space:");
        for (const auto& f : r.found) {
            line("  Byte " + std::to_string(f.offset) + ": " + f.volume.file_system +
                 (f.volume.label.empty() ? "" : " \"" + f.volume.label + "\"") +
                 (f.volume.bytes != 0 ? ", " + size_text(f.volume.bytes) : ""));
        }
    }
    line("");
    line("Findings: " + std::to_string(r.findings.size()) + (r.cancelled ? " (the scan was stopped)" : ""));
    for (const auto& f : r.findings) {
        line(std::string("  [") + to_string(f.level) + "] " + f.text);
    }
    return out;
}

/// Writes one JSON object with the same facts as the text.
std::string partition_report_json(const PartitionReport& r) {
    std::string out = "{\"disk_bytes\":" + std::to_string(r.disk_bytes) +
                      ",\"sector_bytes\":" + std::to_string(r.sector_bytes) +
                      ",\"scheme\":" + json_text(to_string(r.table.scheme)) +
                      ",\"from_backup_gpt\":" + (r.table.backup_gpt ? "true" : "false");
    out += ",\"mbr\":" + (r.mbr ? json_mbr(*r.mbr, true) : std::string("null"));
    out += ",\"extended\":[";
    for (usize i = 0; i < r.extended.size(); ++i) {
        out += (i == 0 ? "" : ",") + json_mbr(r.extended[i], false);
    }
    out += "],\"gpt_primary\":" + (r.gpt_primary ? json_gpt(*r.gpt_primary) : std::string("null"));
    out += ",\"gpt_backup\":" + (r.gpt_backup ? json_gpt(*r.gpt_backup) : std::string("null"));
    out += ",\"partitions\":[";
    for (usize i = 0; i < r.partitions.size(); ++i) {
        const auto& d = r.partitions[i];
        const auto& p = d.partition;
        out += (i == 0 ? "" : ",") + std::string("{\"number\":") + std::to_string(p.number) +
               ",\"offset\":" + std::to_string(p.offset) + ",\"bytes\":" + std::to_string(p.bytes) +
               ",\"type\":" + json_text(p.type) + ",\"mbr_type\":\"" + hex(p.mbr_type, 2) + "\",\"type_guid\":\"" +
               guid_text(p.type_guid) + "\",\"guid\":\"" + guid_text(p.guid) + "\",\"attributes\":\"" +
               hex(p.attributes, 16) + "\",\"bootable\":" + (p.bootable ? "true" : "false") +
               ",\"name\":" + json_text(p.name) +
               ",\"volume\":" + (d.volume ? json_volume(*d.volume) : std::string("null")) +
               ",\"aligned_1mib\":" + (d.aligned_1mib ? "true" : "false") +
               ",\"aligned_4k\":" + (d.aligned_4k ? "true" : "false") +
               ",\"slack_bytes\":" + std::to_string(d.slack_bytes) + "}";
    }
    out += "],\"map\":[";
    for (usize i = 0; i < r.map.size(); ++i) {
        const auto& m = r.map[i];
        out += (i == 0 ? "" : ",") + std::string("{\"kind\":\"") + region_name(m.kind) +
               "\",\"offset\":" + std::to_string(m.offset) + ",\"bytes\":" + std::to_string(m.bytes) +
               ",\"partition\":" + std::to_string(m.partition) + ",\"data\":" + (m.data ? "true" : "false") + "}";
    }
    out += "],\"found\":[";
    for (usize i = 0; i < r.found.size(); ++i) {
        out += (i == 0 ? "" : ",") + std::string("{\"offset\":") + std::to_string(r.found[i].offset) +
               ",\"volume\":" + json_volume(r.found[i].volume) + "}";
    }
    out += "],\"findings\":[";
    for (usize i = 0; i < r.findings.size(); ++i) {
        const auto& f = r.findings[i];
        out += (i == 0 ? "" : ",") + std::string("{\"level\":\"") + to_string(f.level) +
               "\",\"code\":" + json_text(f.code) + ",\"text\":" + json_text(f.text) +
               ",\"offset\":" + std::to_string(f.offset) + "}";
    }
    out += "],\"cancelled\":" + std::string(r.cancelled ? "true" : "false") + "}";
    return out;
}

}  // namespace dc::fs
