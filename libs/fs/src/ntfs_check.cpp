// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The read-only consistency check of an NTFS volume, from public documentation of the NTFS 3.1 on-disk format: the
// boot sector, the MFT file records with their update sequence arrays, the attributes, the run lists, the $I30
// B+ tree indexes and the system files.

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "ntfs_checker.hpp"
#include "report_text.hpp"

#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace dc::fs {

namespace detail {

using namespace ntfs_check;

namespace {

/// Gives the bytes of a record or an index block from the signed size byte of the boot sector.
u64 size_of_field(u8 raw, u64 cluster_bytes) noexcept {
    const auto v = static_cast<s8>(raw);
    if (v > 0) {
        return static_cast<u64>(v) * cluster_bytes;
    }
    const int shift = -static_cast<int>(v);
    return shift >= 9 && shift <= 16 ? u64{1} << static_cast<unsigned>(shift) : 0;
}

/// Tells if a value is a power of two.
bool power_of_two(u64 v) noexcept {
    return v != 0 && (v & (v - 1)) == 0;
}

}  // namespace

/// Gives UTF-8 text of a UTF-16 name for a finding. An unpaired surrogate becomes '?'.
std::string ntfs_text_of(std::u16string_view units) {
    std::string out;
    for (usize i = 0; i < units.size(); ++i) {
        u32 c = units[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10U) + (static_cast<u32>(units[i + 1]) - 0xDC00);
            ++i;
        } else if (c >= 0xD800 && c < 0xE000) {
            c = '?';
        }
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
    return out;
}

/// Gives the UTF-16 code units of little-endian bytes.
std::u16string ntfs_units_of(const u8* p, usize count) {
    std::u16string out(count, u'\0');
    for (usize i = 0; i < count; ++i) {
        out[i] = static_cast<char16_t>(le16(p + 2 * i));
    }
    return out;
}


/// Runs each pass; a pass that cannot go on fails the check, the others give findings. The order follows the
/// open-source NTFS checkers: $MFT and its bitmap, each record, the system files, the indexes from the root, the view
/// indexes of $Secure and $Extend, the records that no index reaches, then the clusters of all files.
Result<void> NtfsChecker::check() {
    if (auto r = check_boot(); !r.ok()) {
        return r;
    }
    if (auto r = load_mft_runs(); !r.ok()) {
        return r;
    }
    if (auto r = scan_records(); !r.ok()) {
        return r;
    }
    if (stopped()) {
        return {};
    }
    check_parts();
    check_extensions();
    if (auto r = check_mft_bitmap(); !r.ok()) {
        return r;
    }
    if (auto r = check_mirror(); !r.ok()) {
        return r;
    }
    if (auto r = check_system_files(); !r.ok()) {
        return r;
    }
    check_record_flags();
    check_indexes();
    if (stopped()) {
        return {};
    }
    check_secure();
    check_extend();
    check_reachability();
    check_hibernation();
    check_names();
    if (options().deep) {
        check_compressed_data();
    }
    if (stopped()) {
        return {};
    }
    return check_clusters();
}

/// Reads the fields as the reader does, then compares the backup boot sector after the last sector.
Result<void> NtfsChecker::check_boot() {
    std::vector<u8> boot(512);
    if (auto r = read(0, boot); !r.ok()) {
        return r;
    }
    if (std::memcmp(boot.data() + 3, "NTFS    ", 8) != 0 || boot[510] != 0x55 || boot[511] != 0xAA) {
        return fail(ErrorCode::parse, "The volume has no NTFS boot sector");
    }
    sector_bytes_ = le16(boot.data() + 11);
    const u8 spc = boot[13];
    const u64 sectors_per_cluster = spc <= 0x80 ? spc : (u64{1} << static_cast<unsigned>(256 - spc));
    if (!power_of_two(sector_bytes_) || sector_bytes_ < 256 || sector_bytes_ > 4096 ||
        !power_of_two(sectors_per_cluster) || sectors_per_cluster * sector_bytes_ > (u64{1} << 21U)) {
        return fail(ErrorCode::parse, "The NTFS boot sector has a sector or a cluster size that is not valid");
    }
    cluster_bytes_ = sectors_per_cluster * sector_bytes_;
    total_sectors_ = le64(boot.data() + 0x28);
    clusters_ = total_sectors_ / sectors_per_cluster;
    mft_lcn_ = le64(boot.data() + 0x30);
    mirror_lcn_ = le64(boot.data() + 0x38);
    record_bytes_ = size_of_field(boot[0x40], cluster_bytes_);
    index_bytes_ = size_of_field(boot[0x44], cluster_bytes_);
    if (clusters_ == 0 || mft_lcn_ >= clusters_ || !power_of_two(record_bytes_) || record_bytes_ < kNtfsStride ||
        record_bytes_ > 65536 || !power_of_two(index_bytes_) || index_bytes_ < kNtfsStride || index_bytes_ > 65536) {
        return fail(ErrorCode::parse, "The NTFS boot sector has no valid place or size for $MFT");
    }
    report_.stats.cluster_bytes = cluster_bytes_;
    report_.stats.clusters = clusters_;
    if (mirror_lcn_ >= clusters_) {
        add(FindingLevel::problem, "boot-mirror-place",
            "The boot sector gives $MFTMirr at cluster " + std::to_string(mirror_lcn_) + ", after the end of the volume",
            0x38);
    }
    if (sector_bytes_ != source().block_size() && source().block_size() <= 4096) {
        add(FindingLevel::info, "boot-sector-size",
            "The boot sector gives sectors of " + std::to_string(sector_bytes_) + " bytes; the source has blocks of " +
                std::to_string(source().block_size()) + " bytes");
    }
    const u64 volume_bytes = total_sectors_ * sector_bytes_;
    if (volume_bytes > source_bytes()) {
        add(FindingLevel::problem, "boot-size",
            "The boot sector gives " + std::to_string(volume_bytes) + " bytes, but the source has only " +
                std::to_string(source_bytes()) + " bytes: the end of the volume is missing",
            0x28);
        return {};
    }
    if (volume_bytes + 512 > source_bytes()) {
        add(FindingLevel::info, "boot-backup-missing",
            "The source ends before the backup boot sector (after the last sector of the volume)", volume_bytes);
        return {};
    }
    std::vector<u8> backup(512);
    if (auto r = read(volume_bytes, backup); !r.ok()) {
        return r;
    }
    if (backup != boot) {
        add(FindingLevel::warning, "boot-backup-differs",
            "The backup boot sector after the last sector of the volume is not the same as the boot sector",
            volume_bytes);
    }
    return {};
}

/// Reads record 0 at the place of the boot sector and takes the runs of its unnamed $DATA. When record 0 has an
/// attribute list, the parts of $DATA in the extension records follow, read through the runs known so far.
Result<void> NtfsChecker::load_mft_runs() {
    /// Reads a record at a byte offset, applies the fixups and gives the parts of the unnamed $DATA.
    const auto data_parts = [&](std::vector<u8>& r, std::vector<std::pair<u64, std::vector<NtfsRun>>>& parts,
                                std::vector<u8>* list_value) -> Result<void> {
        if (auto f = apply_ntfs_fixups(r, "FILE"); !f.ok()) {
            return f;
        }
        const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
        for (usize at = le16(r.data() + 0x14); at + 24 <= used;) {
            const u8* a = r.data() + at;
            const u32 type = le32(a);
            const usize length = le32(a + 4);
            if (type == kAttrEnd || length < 24 || length > used - at) {
                break;
            }
            if (type == kAttrData && a[9] == 0 && a[8] != 0 && length >= 64) {
                const u64 start = le64(a + 16);
                if (start == 0) {
                    mft_bytes_ = le64(a + 48);
                    mft_allocated_ = le64(a + 40);
                }
                const usize runs_at = le16(a + 32);
                if (runs_at <= length) {
                    auto runs = decode_ntfs_runs(std::span<const u8>(a + runs_at, length - runs_at), start, clusters_,
                                                 static_cast<u32>(cluster_bytes_));
                    if (!runs.ok()) {
                        return runs.error();
                    }
                    parts.emplace_back(start, std::move(runs).value());
                }
            } else if (type == kAttrAttributeList && a[8] == 0 && list_value != nullptr) {
                const usize value_at = le16(a + 20);
                const usize value_length = le32(a + 16);
                if (value_at <= length && value_length <= length - value_at) {
                    list_value->assign(a + value_at, a + value_at + value_length);
                }
            }
            at += length;
        }
        return {};
    };
    std::vector<u8> r0(static_cast<usize>(record_bytes_));
    if (auto r = read(mft_lcn_ * cluster_bytes_, r0); !r.ok()) {
        return r;
    }
    std::vector<std::pair<u64, std::vector<NtfsRun>>> parts;
    std::vector<u8> list;
    if (auto r = data_parts(r0, parts, &list); !r.ok()) {
        return fail(ErrorCode::parse, "Record 0 of $MFT cannot be read: " + r.error().message);
    }
    const auto join = [&]() {
        std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        mft_runs_.clear();
        for (const auto& p : parts) {
            mft_runs_.insert(mft_runs_.end(), p.second.begin(), p.second.end());
        }
    };
    join();
    if (mft_runs_.empty() || mft_runs_.front().sparse || mft_runs_.front().lcn != mft_lcn_) {
        return fail(ErrorCode::parse, "Record 0 of $MFT does not start at the cluster that the boot sector gives");
    }
    std::set<u64> extensions;
    for (usize at = 0; at + 26 <= list.size();) {
        const usize length = le16(list.data() + at + 4);
        if (length < 26 || length > list.size() - at) {
            break;
        }
        if (le32(list.data() + at) == kAttrData) {
            const u64 record = le64(list.data() + at + 16) & kRecordMask;
            if (record != kRecordMft) {
                extensions.insert(record);
            }
        }
        at += length;
    }
    for (const u64 record : extensions) {
        NtfsStream mft;
        mft.size = mft_bytes_;
        mft.initialized = mft_bytes_;
        mft.runs = mft_runs_;
        std::vector<u8> r(static_cast<usize>(record_bytes_));
        u64 unit = ~u64{0};
        std::vector<u8> cache;
        auto n = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), mft, record * record_bytes_, r, unit,
                                  cache);
        if (!n.ok() || n.value() != r.size()) {
            return fail(ErrorCode::parse, "An extension record of $MFT is outside the runs that record 0 gives");
        }
        if (auto d = data_parts(r, parts, nullptr); !d.ok()) {
            return fail(ErrorCode::parse, "An extension record of $MFT cannot be read: " + d.error().message);
        }
        join();
    }
    if (mft_bytes_ < record_bytes_ * kSystemRecords) {
        return fail(ErrorCode::parse, "$MFT is too small to hold the system files");
    }
    if (mft_bytes_ > options().max_metadata_bytes) {
        return fail(ErrorCode::unsupported, "$MFT is larger than the limit of the check (CheckOptions)");
    }
    record_count_ = mft_bytes_ / record_bytes_;
    return {};
}

/// Reads $MFT in chunks of 1 MiB through its runs and checks each record.
Result<void> NtfsChecker::scan_records() {
    NtfsStream mft;
    mft.size = mft_bytes_;
    mft.initialized = mft_bytes_;
    mft.runs = mft_runs_;
    records_.assign(static_cast<usize>(record_count_), NtfsRecordInfo{});
    report_.stats.records = record_count_;
    const u64 chunk_records = std::max<u64>(1, kMftChunk / record_bytes_);
    std::vector<u8> chunk(static_cast<usize>(chunk_records * record_bytes_));
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    for (u64 first = 0; first < record_count_; first += chunk_records) {
        if (stopped()) {
            return {};
        }
        const u64 count = std::min(chunk_records, record_count_ - first);
        std::span<u8> bytes(chunk.data(), static_cast<usize>(count * record_bytes_));
        auto n = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), mft, first * record_bytes_, bytes, unit,
                                  cache);
        if (!n.ok()) {
            return n.error();
        }
        for (u64 i = 0; i < count; ++i) {
            check_record(first + i,
                         bytes.subspan(static_cast<usize>(i * record_bytes_), static_cast<usize>(record_bytes_)));
        }
        progress(0.6 * static_cast<f64>(first + count) / static_cast<f64>(record_count_));
    }
    return {};
}

/// Checks the signature, the fixups and the header, then the attributes of a record in use.
void NtfsChecker::check_record(u64 n, std::span<u8> r) {
    const u64 at = record_offset(n);
    const bool zeros = std::all_of(r.begin(), r.end(), [](u8 b) { return b == 0; });
    if (zeros) {
        return;
    }
    if (std::memcmp(r.data(), "BAAD", 4) == 0) {
        add(FindingLevel::problem, "record-baad",
            "MFT record " + std::to_string(n) + " has the BAAD signature: a write of several sectors did not end",
            at);
        return;
    }
    if (std::memcmp(r.data(), "FILE", 4) != 0) {
        add(FindingLevel::problem, "record-signature", "MFT record " + std::to_string(n) + " has no FILE signature",
            at);
        return;
    }
    const bool in_use_flag = (le16(r.data() + 0x16) & kRecordInUse) != 0;
    const usize usa_offset = le16(r.data() + 4);
    const usize usa_count = le16(r.data() + 6);
    if (usa_count != record_bytes_ / kNtfsStride + 1 || usa_offset < 0x28 || (usa_offset & 1U) != 0 ||
        usa_offset + 2 * usa_count > r.size()) {
        if (in_use_flag) {
            add(FindingLevel::problem, "record-usa",
                "MFT record " + std::to_string(n) + " has an update sequence array header that is not valid", at);
        }
        return;
    }
    if (auto f = apply_ntfs_fixups(r, "FILE"); !f.ok()) {
        if (in_use_flag) {
            add(FindingLevel::problem, "record-torn",
                "MFT record " + std::to_string(n) + " (in use) was not written in full: " + f.error().message, at);
        }
        return;
    }
    if (first_records_.size() == n && n < kSystemRecords) {
        first_records_.emplace_back(r.begin(), r.end());
    }
    if (!in_use_flag) {
        return;
    }
    const usize first = le16(r.data() + 0x14);
    const usize used = le32(r.data() + 0x18);
    const usize allocated = le32(r.data() + 0x1C);
    if (usa_offset >= 0x30 && le32(r.data() + 0x2C) != static_cast<u32>(n)) {
        add(FindingLevel::problem, "record-number",
            "MFT record " + std::to_string(n) + " gives its own number as " + std::to_string(le32(r.data() + 0x2C)),
            at);
    }
    if (allocated != record_bytes_) {
        add(FindingLevel::problem, "record-allocated-size",
            "MFT record " + std::to_string(n) + " gives " + std::to_string(allocated) + " allocated bytes, not " +
                std::to_string(record_bytes_),
            at);
    }
    if ((first & 7U) != 0) {
        add(FindingLevel::problem, "record-attribute-offset",
            "MFT record " + std::to_string(n) + " has its first attribute at an offset that is not a multiple of 8",
            at);
        return;
    }
    if (used > r.size() || first < 0x30 || first + 8 > used || (used & 7U) != 0) {
        add(FindingLevel::problem, "record-used-size",
            "MFT record " + std::to_string(n) + " gives " + std::to_string(used) +
                " bytes in use, which do not agree with the record",
            at);
        return;
    }
    auto& info = records_[static_cast<usize>(n)];
    info.in_use = true;
    info.folder_flag = (le16(r.data() + 0x16) & kRecordDirectory) != 0;
    info.view_flag = (le16(r.data() + 0x16) & 0x0008U) != 0;
    info.sequence = le16(r.data() + 0x10);
    info.links = le16(r.data() + 0x12);
    info.base = le64(r.data() + 0x20);
    if (info.sequence == 0 && n >= kSystemRecords) {
        add(FindingLevel::warning, "record-sequence-zero",
            "MFT record " + std::to_string(n) + " is in use with the sequence number 0", at);
    }
    ++report_.stats.records_in_use;
    check_attributes(n, r, first, used);
}

/// Walks the attributes up to the end marker; each damaged attribute gives a finding and stops the walk. The
/// values of the resident attributes go to check_resident(); the runs of the non-resident attributes go to the
/// cluster ledger and to the list of parts.
void NtfsChecker::check_attributes(u64 n, std::span<const u8> r, usize first, usize used) {
    const u64 at_record = record_offset(n);
    auto& info = records_[static_cast<usize>(n)];
    // A base reference outside $MFT is damage that check_extensions() finds; the attributes stay with this record.
    const u64 base = info.base == 0 || (info.base & kRecordMask) >= record_count_ ? n : (info.base & kRecordMask);
    const bool keep_all = base < kSystemRecords;
    std::span<const u8> ea_info;
    std::span<const u8> ea;
    bool ea_resident = true;
    u32 previous_type = 0;
    bool ended = false;
    usize at = first;
    while (at + 4 <= used) {
        const u8* a = r.data() + at;
        const u32 type = le32(a);
        if (type == kAttrEnd) {
            ended = true;
            break;
        }
        const usize length = at + 8 <= used ? le32(a + 4) : 0;
        if (length < 24 || length > used - at || (length & 7U) != 0) {
            add(FindingLevel::problem, "attribute-length",
                "MFT record " + std::to_string(n) + " has an attribute (type " + hex(type, 2) +
                    "h) with a length that is not valid",
                at_record + at);
            return;
        }
        if (type < previous_type) {
            add(FindingLevel::warning, "attribute-order",
                "MFT record " + std::to_string(n) + " has its attributes out of the order of their types",
                at_record + at);
        }
        previous_type = type;
        const bool resident = a[8] == 0;
        const usize name_length = a[9];
        const usize name_offset = le16(a + 10);
        const u16 flags = le16(a + 12);
        if (name_length != 0 && (name_offset + 2 * name_length > length || name_offset < 16)) {
            add(FindingLevel::problem, "attribute-name",
                "MFT record " + std::to_string(n) + " has an attribute name outside its attribute", at_record + at);
            return;
        }
        const std::u16string name = name_length != 0 ? ntfs_units_of(a + name_offset, name_length) : std::u16string{};
        const bool index_attribute = type == kAttrIndexRoot || type == kAttrIndexAllocation || type == kAttrBitmap;
        const bool keep = keep_all || (index_attribute && !name.empty());
        NtfsKeptAttribute kept_attribute;
        kept_attribute.type = type;
        kept_attribute.name = name;
        kept_attribute.resident = resident;
        kept_attribute.flags = flags;
        if (resident) {
            const usize value_length = le32(a + 16);
            const usize value_offset = le16(a + 20);
            if (value_offset > length || value_length > length - value_offset || value_offset < 24) {
                add(FindingLevel::problem, "attribute-value",
                    "MFT record " + std::to_string(n) + " has a resident value outside its attribute (type " +
                        hex(type, 2) + "h)",
                    at_record + at);
                return;
            }
            if ((value_offset & 7U) != 0) {
                add(FindingLevel::warning, "attribute-alignment",
                    "MFT record " + std::to_string(n) + " has a resident value (type " + hex(type, 2) +
                        "h) at an offset that is not a multiple of 8",
                    at_record + at);
            }
            const std::span<const u8> v(a + value_offset, value_length);
            if (type == kAttrEaInformation) {
                ea_info = v;
            } else if (type == kAttrEa) {
                ea = v;
            } else if (type == kAttrData && name.empty()) {
                auto& b = records_[static_cast<usize>(base)];
                b.has_data = true;
                b.data_size = v.size();
                b.data_flags = flags;
            }
            if (name.empty()) {
                check_resident(n, base, type, v, at_record + at);
            }
            if (type == kAttrIndexRoot && name == u"$I30") {
                records_[static_cast<usize>(base)].has_index = true;
            }
            if (keep) {
                kept_attribute.value.assign(v.begin(), v.end());
                kept_attribute.size = v.size();
                kept_attribute.initialized = v.size();
                kept_[base].push_back(std::move(kept_attribute));
            }
        } else {
            if (length < 64) {
                add(FindingLevel::problem, "attribute-length",
                    "MFT record " + std::to_string(n) + " has a non-resident attribute that is too short",
                    at_record + at);
                return;
            }
            const u64 start_vcn = le64(a + 16);
            const u64 last_vcn = le64(a + 24);
            const usize runs_offset = le16(a + 32);
            const u8 unit = a[34];
            const u64 allocated = le64(a + 40);
            const u64 size = le64(a + 48);
            const u64 initialized = le64(a + 56);
            const bool compressed = (flags & kAttrCompressionMask) != 0;
            const u64 compressed_size = (compressed || (flags & kAttrSparse) != 0) && length >= 72 ? le64(a + 64) : 0;
            if (type == kAttrEaInformation || type == kAttrEa) {
                ea_resident = false;
            }
            if (type == kAttrReparsePoint) {
                records_[static_cast<usize>(base)].has_reparse = true;  // The tag is in the clusters: not read.
            }
            if (runs_offset < 64 || runs_offset > length) {
                add(FindingLevel::problem, "runs-invalid",
                    "MFT record " + std::to_string(n) + " has a run list outside its attribute", at_record + at);
                return;
            }
            if (compressed && start_vcn == 0 && unit != 4) {
                add(FindingLevel::problem, "compression-unit",
                    "MFT record " + std::to_string(n) + " has a compressed attribute (type " + hex(type, 2) +
                        "h) with a compression unit of 2^" + std::to_string(unit) + " clusters, not 16",
                    at_record + at);
            }
            auto runs = decode_ntfs_runs(std::span<const u8>(a + runs_offset, length - runs_offset), start_vcn,
                                         clusters_, static_cast<u32>(cluster_bytes_));
            if (!runs.ok()) {
                add(FindingLevel::problem, "runs-invalid",
                    "MFT record " + std::to_string(n) + " has a run list that is not valid (type " + hex(type, 2) +
                        "h): " + runs.error().message,
                    at_record + at);
            } else {
                u64 end_vcn = start_vcn;
                u64 real = 0;
                for (const auto& run : runs.value()) {
                    if (!run.sparse) {
                        ledger_.add(run.lcn, run.length, base);
                        real += run.length;
                    }
                    end_vcn = run.vcn + run.length;
                }
                // An empty attribute has a last VCN of -1 (all ones).
                if (end_vcn != last_vcn + 1) {
                    add(FindingLevel::problem, "runs-vcn",
                        "MFT record " + std::to_string(n) + " has runs that end at VCN " + std::to_string(end_vcn) +
                            ", but its attribute (type " + hex(type, 2) + "h) gives the last VCN as " +
                            std::to_string(static_cast<s64>(last_vcn)),
                        at_record + at);
                }
                if (start_vcn == 0 && (size > allocated || allocated % cluster_bytes_ != 0)) {
                    add(FindingLevel::problem, "attribute-sizes",
                        "MFT record " + std::to_string(n) + " has an attribute (type " + hex(type, 2) +
                            "h) whose data size is larger than its allocated size",
                        at_record + at);
                }
                if (start_vcn == 0 && initialized > size) {
                    add(FindingLevel::problem, "attribute-initialized",
                        "MFT record " + std::to_string(n) + " has an attribute (type " + hex(type, 2) +
                            "h) whose initialized size is larger than its data size",
                        at_record + at);
                }
                if (type == kAttrData && name.empty() && start_vcn == 0) {
                    auto& b = records_[static_cast<usize>(base)];
                    b.has_data = true;
                    b.data_size = size;
                    b.data_flags = flags;
                    if (size == 0 && !runs.value().empty()) {
                        add(FindingLevel::warning, "data-empty-runs",
                            describe(base) + " has an empty $DATA that still has runs of clusters", at_record + at);
                    }
                    if (compressed) {
                        compressed_.push_back(base);
                    }
                }
                parts_.push_back(NtfsPart{base, n, type, name, start_vcn, end_vcn, allocated, size, compressed_size,
                                          real, flags});
                if (keep) {
                    kept_attribute.size = size;
                    kept_attribute.initialized = std::min(initialized, size);
                    kept_attribute.start_vcn = start_vcn;
                    kept_attribute.compression_unit = unit;
                    kept_attribute.runs = std::move(runs).value();
                    kept_[base].push_back(std::move(kept_attribute));
                }
            }
        }
        at += length;
    }
    if (!ended) {
        add(FindingLevel::problem, "attribute-end",
            "MFT record " + std::to_string(n) + " has no end marker after its attributes", at_record + at);
    }
    if ((!ea_info.empty() || !ea.empty()) && ea_resident) {
        check_ea(n, ea_info, ea);
    }
}

/// Reads the facts of $STANDARD_INFORMATION, $FILE_NAME, $ATTRIBUTE_LIST, $OBJECT_ID and $REPARSE_POINT.
void NtfsChecker::check_resident(u64 n, u64 base, u32 type, std::span<const u8> v, u64 offset) {
    auto& info = records_[static_cast<usize>(n)];
    auto& b = records_[static_cast<usize>(base)];
    switch (type) {
        case kAttrStandardInformation:
            if (v.size() < 48) {
                add(FindingLevel::problem, "standard-information",
                    "MFT record " + std::to_string(n) + " has a $STANDARD_INFORMATION that is too short", offset);
                return;
            }
            b.has_si = true;
            b.si_created = le64(v.data());
            b.si_flags = le32(v.data() + 0x20);
            if (v.size() >= kStandardInformationV3) {
                b.security_id = le32(v.data() + 0x34);
                b.usn = le64(v.data() + 0x40);
            }
            return;
        case kAttrFileName: {
            if (v.size() < 0x42 || v[0x40] == 0 || 0x42 + 2 * static_cast<usize>(v[0x40]) > v.size()) {
                add(FindingLevel::problem, "file-name-invalid",
                    "MFT record " + std::to_string(n) + " has a $FILE_NAME that is not valid", offset);
                return;
            }
            NtfsNameInfo name;
            name.parent = le64(v.data());
            name.created = le64(v.data() + 8);
            name.flags = le32(v.data() + 0x38);
            name.space = v[0x41];
            name.name = ntfs_units_of(v.data() + 0x42, v[0x40]);
            if (name.space > kNamespaceLast) {
                add(FindingLevel::problem, "file-name-namespace",
                    "MFT record " + std::to_string(n) + " has a $FILE_NAME with the name space " +
                        std::to_string(name.space) + ", which is not valid",
                    offset);
            }
            b.names.push_back(std::move(name));
            return;
        }
        case kAttrAttributeList:
            info.has_list = true;
            for (usize e = 0; e + 26 <= v.size();) {
                const usize entry_length = le16(v.data() + e + 4);
                if (entry_length < 26 || entry_length > v.size() - e || (entry_length & 7U) != 0) {
                    add(FindingLevel::problem, "attribute-list-invalid",
                        "MFT record " + std::to_string(n) + " has an attribute list entry that is not valid", offset);
                    return;
                }
                info.list.push_back(le64(v.data() + e + 16));
                e += entry_length;
            }
            return;
        case kAttrObjectId:
            if (v.size() < 16) {
                add(FindingLevel::problem, "object-id-invalid",
                    "MFT record " + std::to_string(n) + " has an $OBJECT_ID that is too short", offset);
                return;
            }
            b.has_object_id = true;
            std::copy_n(v.begin(), 16, b.object_id.begin());
            return;
        case kAttrReparsePoint:
            check_reparse_value(base, v, offset);
            return;
        default:
            return;
    }
}

/// Sorts the parts by attribute and VCN; the parts of one attribute must follow each other from VCN 0, the allocated
/// size must cover their VCNs, and the compressed size of a compressed or sparse attribute must be its real clusters.
void NtfsChecker::check_parts() {
    std::sort(parts_.begin(), parts_.end(), [](const NtfsPart& a, const NtfsPart& b) {
        return std::tie(a.base, a.type, a.name, a.start_vcn) < std::tie(b.base, b.type, b.name, b.start_vcn);
    });
    for (usize i = 0; i < parts_.size();) {
        usize j = i + 1;
        u64 real = parts_[i].real_clusters;
        while (j < parts_.size() && parts_[j].base == parts_[i].base && parts_[j].type == parts_[i].type &&
               parts_[j].name == parts_[i].name) {
            real += parts_[j].real_clusters;
            ++j;
        }
        const NtfsPart& head = parts_[i];
        bool gap = head.start_vcn != 0;
        for (usize k = i + 1; k < j; ++k) {
            gap = gap || parts_[k].start_vcn != parts_[k - 1].end_vcn;
        }
        const u64 base_offset = record_offset(head.base);
        if (gap) {
            add(FindingLevel::problem, "runs-gap",
                describe(head.base) + " has an attribute (type " + hex(head.type, 2) +
                    "h) whose parts do not follow each other from VCN 0",
                base_offset);
        } else if (head.allocated / cluster_bytes_ != parts_[j - 1].end_vcn) {
            add(FindingLevel::problem, "attribute-allocated",
                describe(head.base) + " has an attribute (type " + hex(head.type, 2) + "h) with " +
                    std::to_string(head.allocated) + " allocated bytes, but its runs have " +
                    std::to_string(parts_[j - 1].end_vcn) + " clusters",
                base_offset);
        } else if (head.compressed != 0 && head.compressed != real * cluster_bytes_) {
            add(FindingLevel::problem, "compressed-size",
                describe(head.base) + " has an attribute (type " + hex(head.type, 2) + "h) whose compressed size (" +
                    std::to_string(head.compressed) + " bytes) is not the bytes of its clusters (" +
                    std::to_string(real * cluster_bytes_) + ")",
                base_offset);
        }
        i = j;
    }
    parts_.clear();
    parts_.shrink_to_fit();
}

/// An extension record needs a base record in use with the same sequence number and an attribute list that names
/// it; each record of an attribute list must be an extension record of that base.
void NtfsChecker::check_extensions() {
    for (u64 n = 0; n < record_count_; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (!info.in_use) {
            continue;
        }
        if (info.base != 0) {
            const u64 base = info.base & kRecordMask;
            const u16 sequence = static_cast<u16>(info.base >> 48U);
            const bool good = base < record_count_ && records_[static_cast<usize>(base)].in_use &&
                              records_[static_cast<usize>(base)].base == 0 &&
                              (sequence == 0 || records_[static_cast<usize>(base)].sequence == sequence) &&
                              std::any_of(records_[static_cast<usize>(base)].list.begin(),
                                          records_[static_cast<usize>(base)].list.end(),
                                          [&](u64 ref) { return (ref & kRecordMask) == n; });
            if (!good) {
                add(FindingLevel::problem, "extension-orphan",
                    "MFT record " + std::to_string(n) + " is an extension of record " + std::to_string(base) +
                        ", but that record is not in use or its attribute list does not name it",
                    record_offset(n));
            }
            continue;
        }
        ++(info.folder_flag ? report_.stats.folders : report_.stats.files);
        for (const u64 ref : info.list) {
            const u64 r = ref & kRecordMask;
            if (r == n) {
                continue;
            }
            if (r >= record_count_ || !records_[static_cast<usize>(r)].in_use ||
                (records_[static_cast<usize>(r)].base & kRecordMask) != n) {
                add(FindingLevel::problem, "attribute-list-record",
                    describe(n) + " has an attribute list that names record " + std::to_string(r) +
                        ", which is not an extension record of this file",
                    record_offset(n));
            }
        }
    }
}

/// Checks the sizes of $MFT, then reads the $BITMAP of $MFT and compares each bit with the in-use flag of its record.
/// A bit after the last record of $MFT that is set names a record that the size of $MFT hides.
Result<void> NtfsChecker::check_mft_bitmap() {
    if (mft_bytes_ > mft_allocated_) {
        add(FindingLevel::problem, "mft-size-allocation",
            "$MFT gives " + std::to_string(mft_bytes_) + " bytes of data, more than its " +
                std::to_string(mft_allocated_) + " allocated bytes",
            record_offset(kRecordMft));
    }
    const auto bits = kept(kRecordMft, kAttrBitmap, u"");
    if (!bits) {
        add(FindingLevel::problem, "mft-bitmap-missing", "$MFT has no $BITMAP attribute", record_offset(kRecordMft));
        return {};
    }
    auto value = value_of(*bits, std::min<u64>(bits->size, (record_count_ + 7) / 8 + (u64{1} << 20U)));
    if (!value.ok()) {
        add(FindingLevel::problem, "mft-bitmap-read", "The $BITMAP of $MFT cannot be read: " + value.error().message,
            record_offset(kRecordMft));
        return {};
    }
    const auto& v = value.value();
    if (v.size() * 8 < record_count_) {
        add(FindingLevel::problem, "mft-bitmap-size",
            "The $BITMAP of $MFT has fewer bits than $MFT has records", record_offset(kRecordMft));
    }
    for (u64 n = 0; n < record_count_; ++n) {
        const bool bit = n / 8 < v.size() && ((v[static_cast<usize>(n / 8)] >> (n % 8)) & 1U) != 0;
        const bool in_use = records_[static_cast<usize>(n)].in_use;
        if (in_use && !bit) {
            add(FindingLevel::problem, "mft-bitmap-free-in-use",
                "MFT record " + std::to_string(n) + " is in use, but the bitmap of $MFT gives it as free",
                record_offset(n));
        } else if (!in_use && bit && n >= kFirstUserRecord) {
            add(FindingLevel::warning, "mft-bitmap-lost",
                "The bitmap of $MFT gives record " + std::to_string(n) + " as used, but the record is not in use",
                record_offset(n));
        }
    }
    for_each_bit_run(v, record_count_, v.size() * 8, true, [&](u64 first, u64 count) {
        add(FindingLevel::problem, "mft-size-hides-records",
            "The bitmap of $MFT gives " + std::to_string(count) + " records from record " + std::to_string(first) +
                " as used, but the size of $MFT ends before them",
            record_offset(kRecordMft));
    });
    return {};
}

/// Reads the records of $MFTMirr, applies their fixups and compares them with the same records of $MFT.
Result<void> NtfsChecker::check_mirror() {
    const auto mirror = kept(kRecordMirror, kAttrData, u"");
    if (!mirror || mirror->resident || mirror->runs.empty()) {
        add(FindingLevel::problem, "mirror-missing", "$MFTMirr has no data", record_offset(kRecordMirror));
        return {};
    }
    if (mirror->runs.front().sparse || mirror->runs.front().lcn != mirror_lcn_) {
        add(FindingLevel::problem, "boot-mirror-place",
            "The boot sector gives $MFTMirr at cluster " + std::to_string(mirror_lcn_) + ", but its data starts at "
                "another cluster",
            0x38);
    }
    const u64 count = std::min<u64>(mirror->size / record_bytes_, first_records_.size());
    if (mirror->size / record_bytes_ < 4) {
        add(FindingLevel::problem, "mirror-size", "$MFTMirr holds fewer than 4 records", record_offset(kRecordMirror));
    }
    auto value = value_of(*mirror, count * record_bytes_);
    if (!value.ok()) {
        add(FindingLevel::problem, "mirror-read", "$MFTMirr cannot be read: " + value.error().message,
            mirror_lcn_ * cluster_bytes_);
        return {};
    }
    auto& v = value.value();
    for (u64 n = 0; n < count && (n + 1) * record_bytes_ <= v.size(); ++n) {
        std::span<u8> copy(v.data() + n * record_bytes_, static_cast<usize>(record_bytes_));
        const auto offset = mirror_lcn_ * cluster_bytes_ + n * record_bytes_;
        if (!apply_ntfs_fixups(copy, "FILE").ok()) {
            add(FindingLevel::problem, "mirror-record",
                "Record " + std::to_string(n) + " of $MFTMirr is damaged (signature or update sequence array)",
                offset);
            continue;
        }
        if (!std::equal(copy.begin(), copy.end(), first_records_[static_cast<usize>(n)].begin())) {
            add(FindingLevel::problem, "mirror-differs",
                "Record " + std::to_string(n) + " of $MFTMirr is not the same as record " + std::to_string(n) +
                    " of $MFT",
                offset);
        }
    }
    return {};
}

/// Reads the facts of $Volume, the definitions of $AttrDef, the first page of $LogFile and $UpCase.
Result<void> NtfsChecker::check_system_files() {
    for (const u64 n : {kRecordMft, kRecordMirror, kRecordLog, kRecordVolume, kRecordAttrDef, kRecordRoot,
                        kRecordBitmap, kRecordSecure, kRecordUpcase}) {
        if (!records_[static_cast<usize>(n)].in_use) {
            add(FindingLevel::problem, "system-record",
                "MFT record " + std::to_string(n) + " (a system file) is not in use", record_offset(n));
        }
    }
    // $AttrDef: entries of 160 bytes, in the order of their types, from $STANDARD_INFORMATION; a zero type ends it.
    if (const auto defs = kept(kRecordAttrDef, kAttrData, u""); defs && defs->size >= 160) {
        auto value = value_of(*defs, u64{1} << 20U);
        bool good = value.ok() && le32(value.value().data() + 0x80) == kAttrStandardInformation;
        u32 previous = 0;
        for (usize at = 0; good && at + 160 <= value.value().size(); at += 160) {
            const u32 type = le32(value.value().data() + at + 0x80);
            if (type == 0) {
                break;
            }
            good = type > previous;
            previous = type;
        }
        if (!good) {
            add(FindingLevel::problem, "attrdef-invalid",
                "$AttrDef does not hold the attribute definitions in the order of their types",
                record_offset(kRecordAttrDef));
        }
    } else {
        add(FindingLevel::problem, "attrdef-invalid", "$AttrDef has no definitions", record_offset(kRecordAttrDef));
    }
    if (const auto name = kept(kRecordVolume, kAttrVolumeName, u""); name && name->resident) {
        report_.label = ntfs_text_of(ntfs_units_of(name->value.data(), name->value.size() / 2));
    }
    if (const auto vi = kept(kRecordVolume, kAttrVolumeInformation, u""); vi && vi->resident && vi->value.size() >= 12) {
        report_.version = std::to_string(vi->value[8]) + "." + std::to_string(vi->value[9]);
        if ((le16(vi->value.data() + 0x0A) & kVolumeDirty) != 0) {
            add(FindingLevel::warning, "volume-dirty",
                "$Volume has the dirty flag: the system found a change that it did not finish, and runs chkdsk at "
                "the next mount",
                record_offset(kRecordVolume));
        }
    } else {
        add(FindingLevel::problem, "volume-information", "$Volume has no $VOLUME_INFORMATION",
            record_offset(kRecordVolume));
    }
    if (const auto log = kept(kRecordLog, kAttrData, u""); log && !log->resident && log->size >= 512) {
        auto page = value_of(*log, std::min<u64>(4096, log->size));
        if (page.ok()) {
            page.value().resize(static_cast<usize>(std::min<u64>(4096, log->size)));
            if (!ntfs_log_page_clean(page.value())) {
                add(FindingLevel::warning, "log-not-clean",
                    "$LogFile has changes that the system did not apply (the volume was not closed: hibernation, "
                    "Fast Startup or a power cut)",
                    record_offset(kRecordLog));
            }
        }
    }
    const auto& standard = ntfs_upcase_table();
    upcase_ = standard;
    if (const auto up = kept(kRecordUpcase, kAttrData, u""); up && up->size == kUpcaseBytes) {
        auto value = value_of(*up, kUpcaseBytes);
        if (value.ok() && value.value().size() == kUpcaseBytes) {
            for (usize i = 0; i < upcase_.size(); ++i) {
                upcase_[i] = le16(value.value().data() + 2 * i);
            }
            if (upcase_ != standard) {
                add(FindingLevel::info, "upcase-differs",
                    "$UpCase is not the table of current Windows versions (an older version of Windows formatted the "
                    "volume)",
                    record_offset(kRecordUpcase));
            }
        } else {
            add(FindingLevel::problem, "upcase-read", "$UpCase cannot be read", record_offset(kRecordUpcase));
        }
    } else {
        add(FindingLevel::problem, "upcase-size", "$UpCase does not have 131,072 bytes", record_offset(kRecordUpcase));
    }
    return {};
}

/// Compares the flags of each base record in use: the directory flag of the header with the $I30 index and the
/// $FILE_NAME flags, a file without an unnamed $DATA, a folder with one, the sparse, compressed and reparse flags of
/// $STANDARD_INFORMATION with the $DATA and $REPARSE_POINT attributes, and the flags of $DATA.
void NtfsChecker::check_record_flags() {
    for (u64 n = 0; n < record_count_; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (!info.in_use || info.base != 0) {
            continue;
        }
        const u64 offset = record_offset(n);
        if (!info.has_si) {
            add(FindingLevel::problem, "standard-information-missing",
                describe(n) + " has no $STANDARD_INFORMATION", offset);
        }
        if (info.has_index != info.folder_flag) {
            add(FindingLevel::warning, "folder-flag",
                describe(n) + (info.has_index ? " has an $I30 index, but no directory flag"
                                              : " has the directory flag, but no $I30 index"),
                offset);
        }
        for (const auto& name : info.names) {
            if (((name.flags & kFileDirectory) != 0) != info.has_index) {
                add(FindingLevel::warning, "file-name-directory-flag",
                    describe(n) + " has a $FILE_NAME whose directory flag does not agree with its $I30 index", offset);
                break;
            }
        }
        if (n < kFirstUserRecord && n != kRecordRoot) {
            continue;
        }
        if (info.has_index && info.has_data) {
            add(FindingLevel::warning, "folder-has-data", describe(n) + " is a folder with an unnamed $DATA", offset);
        }
        if (!info.has_index && !info.view_flag && !info.has_data && !info.names.empty()) {
            add(FindingLevel::problem, "data-missing", describe(n) + " is a file without an unnamed $DATA", offset);
        }
        if (info.has_data) {
            const bool compressed = (info.data_flags & kAttrCompressionMask) != 0;
            const bool encrypted = (info.data_flags & kAttrEncrypted) != 0;
            if (compressed && encrypted) {
                add(FindingLevel::problem, "data-flags", describe(n) + " has a $DATA that is compressed and encrypted",
                    offset);
            }
            if (info.has_si && (((info.si_flags & kFileSparse) != 0) != ((info.data_flags & kAttrSparse) != 0) ||
                                ((info.si_flags & kFileCompressed) != 0) != compressed)) {
                add(FindingLevel::warning, "si-flags",
                    describe(n) + " has sparse or compressed flags in $STANDARD_INFORMATION that do not agree with "
                                  "its $DATA",
                    offset);
            }
        }
        if (info.has_si && ((info.si_flags & kFileReparse) != 0) != info.has_reparse) {
            add(FindingLevel::problem, "reparse-flag",
                describe(n) + (info.has_reparse ? " has a reparse point, but no reparse flag"
                                                : " has the reparse flag, but no reparse point"),
                offset);
        }
    }
}

/// Each name of a base record in use must be in the index of its parent; the link count of the header must be the
/// number of $FILE_NAME attributes; the forensic checks compare the dates.
void NtfsChecker::check_names() {
    for (u64 n = 0; n < record_count_; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (!info.in_use || info.base != 0) {
            continue;
        }
        if (info.names.empty()) {
            if (n >= kFirstUserRecord) {
                add(FindingLevel::warning, "record-no-name",
                    "MFT record " + std::to_string(n) + " is in use, but has no $FILE_NAME", record_offset(n));
            }
            continue;
        }
        // The link count counts each $FILE_NAME, also the DOS name of a Win32 name.
        const auto links = static_cast<u16>(info.names.size());
        const NtfsNameInfo* main = nullptr;
        for (const auto& name : info.names) {
            if (name.space != kNamespaceDos && main == nullptr) {
                main = &name;
            }
            const u64 parent = name.parent & kRecordMask;
            const auto parent_sequence = static_cast<u16>(name.parent >> 48U);
            if (parent < record_count_ && records_[static_cast<usize>(parent)].in_use && parent_sequence != 0 &&
                parent_sequence != records_[static_cast<usize>(parent)].sequence) {
                add(FindingLevel::warning, "parent-sequence",
                    describe(n) + " names its parent folder record " + std::to_string(parent) +
                        " with an old sequence number",
                    record_offset(n));
            }
            if (name.indexed) {
                continue;
            }
            const bool parent_ok = parent < record_count_ && records_[static_cast<usize>(parent)].in_use &&
                                   records_[static_cast<usize>(parent)].has_index;
            add(FindingLevel::problem, parent_ok ? "orphan-name" : "orphan-parent",
                describe(n) + " has the name \"" + ntfs_text_of(name.name) + "\" in " +
                    (parent_ok ? "folder record " + std::to_string(parent) + ", but that folder has no entry for it"
                               : "record " + std::to_string(parent) + ", which is not a folder in use"),
                record_offset(n));
        }
        if (links != info.links) {
            add(FindingLevel::warning, "link-count",
                describe(n) + " gives " + std::to_string(info.links) + " hard links, but has " +
                    std::to_string(links) + " names",
                record_offset(n));
        }
        if (options().forensic && info.has_si && main != nullptr && n >= kFirstUserRecord) {
            if (info.si_created < main->created) {
                add(FindingLevel::info, "time-si-before-fn",
                    describe(n) + " has a creation date in $STANDARD_INFORMATION that is earlier than the date in "
                                  "$FILE_NAME (a program can have changed the dates)",
                    record_offset(n));
            }
            if (info.si_created % 10'000'000ULL == 0 && main->created % 10'000'000ULL != 0) {
                add(FindingLevel::info, "time-si-whole-seconds",
                    describe(n) + " has a creation date in $STANDARD_INFORMATION without fractions of a second, but "
                                  "the date in $FILE_NAME has them (a program can have set the date)",
                    record_offset(n));
            }
        }
    }
}

/// Reads $Bitmap and compares it with the ledger of the runs.
Result<void> NtfsChecker::check_clusters() {
    const auto bitmap = kept(kRecordBitmap, kAttrData, u"");
    if (!bitmap || bitmap->size * 8 < clusters_) {
        add(FindingLevel::problem, "bitmap-size", "$Bitmap has fewer bits than the volume has clusters",
            record_offset(kRecordBitmap));
        return {};
    }
    auto value = value_of(*bitmap, (clusters_ + 7) / 8);
    if (!value.ok()) {
        add(FindingLevel::problem, "bitmap-read", "$Bitmap cannot be read: " + value.error().message,
            record_offset(kRecordBitmap));
        return {};
    }
    check_allocation(
        ledger_, value.value(), clusters_, {}, [this](u64 owner) { return describe(owner); },
        [this](u64 cluster) { return cluster * cluster_bytes_; });
    return {};
}

/// Joins the parts of the attribute in the order of their first VCN.
std::optional<NtfsKeptAttribute> NtfsChecker::kept(u64 record, u32 type, std::u16string_view name) const {
    const auto it = kept_.find(record);
    if (it == kept_.end()) {
        return std::nullopt;
    }
    std::vector<const NtfsKeptAttribute*> parts;
    for (const auto& a : it->second) {
        if (a.type == type && a.name == name) {
            parts.push_back(&a);
        }
    }
    if (parts.empty()) {
        return std::nullopt;
    }
    std::sort(parts.begin(), parts.end(),
              [](const NtfsKeptAttribute* a, const NtfsKeptAttribute* b) { return a->start_vcn < b->start_vcn; });
    NtfsKeptAttribute out = *parts.front();
    for (usize i = 1; i < parts.size(); ++i) {
        out.runs.insert(out.runs.end(), parts[i]->runs.begin(), parts[i]->runs.end());
    }
    return out;
}

/// Gives the resident value, or reads the runs (with zeros after the initialized size).
Result<std::vector<u8>> NtfsChecker::value_of(const NtfsKeptAttribute& a, u64 limit) {
    if (a.resident) {
        return a.value;
    }
    std::vector<u8> out(static_cast<usize>(std::min(a.size, limit)));
    NtfsStream s;
    s.size = a.size;
    s.initialized = a.initialized;
    s.runs = a.runs;
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    auto n = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), s, 0, out, unit, cache);
    if (!n.ok()) {
        return n.error();
    }
    out.resize(n.value());
    return out;
}

/// Finds the run of $MFT that holds the record.
u64 NtfsChecker::record_offset(u64 n) const noexcept {
    const u64 at = n * record_bytes_;
    for (const auto& run : mft_runs_) {
        const u64 first = run.vcn * cluster_bytes_;
        if (at >= first && at < first + run.length * cluster_bytes_) {
            return run.sparse ? 0 : run.lcn * cluster_bytes_ + (at - first);
        }
    }
    return 0;
}

/// Adds the first name that is not a DOS name, when the record has one.
std::string NtfsChecker::describe(u64 n) const {
    std::string out = "MFT record " + std::to_string(n);
    if (n < records_.size()) {
        for (const auto& name : records_[static_cast<usize>(n)].names) {
            if (name.space != kNamespaceDos) {
                return out + " (\"" + ntfs_text_of(name.name) + "\")";
            }
        }
    }
    return out;
}

/// Compares the up-case code units, then the lengths.
int NtfsChecker::collate(std::u16string_view a, std::u16string_view b) const noexcept {
    const usize n = std::min(a.size(), b.size());
    for (usize i = 0; i < n; ++i) {
        const u16 x = upcase_[a[i]];
        const u16 y = upcase_[b[i]];
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
}

/// Reads each attribute up to the end marker; a damaged attribute ends the list.
void ntfs_parse_attributes(std::span<const u8> r, u64 clusters, u32 cluster_bytes,
                           std::vector<NtfsKeptAttribute>& out) {
    const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
    for (usize at = le16(r.data() + 0x14); at + 24 <= used;) {
        const u8* a = r.data() + at;
        const u32 type = le32(a);
        const usize length = le32(a + 4);
        if (type == kAttrEnd || length < 24 || length > used - at) {
            return;
        }
        NtfsKeptAttribute k;
        k.type = type;
        k.resident = a[8] == 0;
        k.flags = le16(a + 12);
        const usize name_length = a[9];
        const usize name_offset = le16(a + 10);
        if (name_length != 0) {
            if (name_offset + 2 * name_length > length) {
                return;
            }
            k.name = ntfs_units_of(a + name_offset, name_length);
        }
        if (k.resident) {
            const usize value_length = le32(a + 16);
            const usize value_offset = le16(a + 20);
            if (value_offset > length || value_length > length - value_offset) {
                return;
            }
            k.value.assign(a + value_offset, a + value_offset + value_length);
            k.size = value_length;
            k.initialized = value_length;
        } else {
            if (length < 64) {
                return;
            }
            k.start_vcn = le64(a + 16);
            const usize runs_offset = le16(a + 32);
            k.compression_unit = a[34];
            k.size = le64(a + 48);
            k.initialized = std::min(le64(a + 56), k.size);
            if (runs_offset > length) {
                return;
            }
            auto runs = decode_ntfs_runs(std::span<const u8>(a + runs_offset, length - runs_offset), k.start_vcn,
                                         clusters, cluster_bytes);
            if (!runs.ok()) {
                return;
            }
            k.runs = std::move(runs).value();
        }
        out.push_back(std::move(k));
        at += length;
    }
}

/// Reads the record through the runs of $MFT.
Result<std::vector<u8>> NtfsChecker::read_record(u64 n) {
    if (n >= record_count_) {
        return fail(ErrorCode::not_found, "The MFT has no record " + std::to_string(n));
    }
    NtfsStream mft;
    mft.size = mft_bytes_;
    mft.initialized = mft_bytes_;
    mft.runs = mft_runs_;
    std::vector<u8> r(static_cast<usize>(record_bytes_));
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    auto got = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), mft, n * record_bytes_, r, unit, cache);
    if (!got.ok()) {
        return got.error();
    }
    if (auto f = apply_ntfs_fixups(r, "FILE"); !f.ok()) {
        return f.error();
    }
    return r;
}

/// Reads the base record and the extension records of its attribute list, and keeps all their attributes in place of
/// the attributes that the scan kept.
void NtfsChecker::load_attributes(u64 record) {
    if (!live_base(record) || !loaded_.insert(record).second) {
        return;
    }
    std::vector<NtfsKeptAttribute> all;
    std::vector<u64> records{record};
    for (const u64 ref : records_[static_cast<usize>(record)].list) {
        const u64 r = ref & kRecordMask;
        if (std::find(records.begin(), records.end(), r) == records.end()) {
            records.push_back(r);
        }
    }
    for (const u64 r : records) {
        auto bytes = read_record(r);
        if (bytes.ok()) {
            ntfs_parse_attributes(bytes.value(), clusters_, static_cast<u32>(cluster_bytes_), all);
        }
    }
    kept_[record] = std::move(all);
}

/// Looks in the names that check_folder_index() kept for the root folder and $Extend.
std::optional<u64> NtfsChecker::child_of(u64 folder, std::u16string_view name) const {
    const auto it = named_children_.find(folder);
    if (it == named_children_.end()) {
        return std::nullopt;
    }
    for (const auto& [child, record] : it->second) {
        if (collate(child, name) == 0) {
            return record;
        }
    }
    return std::nullopt;
}

/// Reads the in-use flag and the base reference of the scan.
bool NtfsChecker::live_base(u64 n) const noexcept {
    return n < record_count_ && records_[static_cast<usize>(n)].in_use && records_[static_cast<usize>(n)].base == 0;
}

}  // namespace detail

/// Runs the NTFS checker.
Result<ConsistencyReport> check_ntfs(BlockSource& volume, const CheckOptions& options) {
    detail::NtfsChecker checker(volume, options);
    return checker.run();
}

}  // namespace dc::fs
