// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The consistency check of an NTFS volume, from public documentation of the NTFS 3.1 on-disk format: the
// boot sector, the MFT file records with their update sequence arrays, the attributes, the run lists, the $I30
// B+ tree indexes and the system files. In the repair mode, the same steps correct what they find with the functions of
// ntfs_repair.cpp and ntfs_repair_index.cpp.

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "ntfs_build.hpp"
#include "ntfs_checker.hpp"
#include "ntfs_records.hpp"
#include "report_text.hpp"
#include "text_codec.hpp"

#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/ntfs_reader.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

namespace dc::fs {

using detail::le16;
using detail::le32;
using detail::le64;
using detail::utf16_to_utf8;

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

/// The largest attribute list that the check reads.
constexpr u64 kMaxList = u64{4} << 20U;

/// The names of the system files 0 to 11.
constexpr std::array<std::u16string_view, 12> kSystemNames{u"$MFT",     u"$MFTMirr", u"$LogFile", u"$Volume",
                                                           u"$AttrDef", u".",        u"$Bitmap",  u"$Boot",
                                                           u"$BadClus", u"$Secure",  u"$UpCase",  u"$Extend"};

/// Tells if NTFS has an attribute type.
bool known_type(u32 type) noexcept {
    return type >= kAttrStandardInformation && type <= kAttrLast && type % 0x10 == 0;
}

/// Tells if an attribute type has its value always in the record.
bool resident_type(u32 type) noexcept {
    return type == kAttrStandardInformation || type == kAttrFileName || type == kAttrObjectId ||
           type == kAttrVolumeName || type == kAttrVolumeInformation || type == kAttrIndexRoot ||
           type == kAttrEaInformation;
}

/// Gives the length of an attribute from its value or its run list, for an attribute whose length field is damaged. It
/// gives 0 when no attribute and no end marker follows at that length.
usize length_from_value(std::span<const u8> r, usize at, usize used) {
    if (at + 24 > used || !known_type(le32(r.data() + at)) || r[at + 8] > 1) {
        return 0;
    }
    usize length = 0;
    if (r[at + 8] == 0) {
        const u64 value = u64{le32(r.data() + at + 16)};
        if (value > r.size()) {
            return 0;
        }
        length = (le16(r.data() + at + 20) + static_cast<usize>(value) + 7) / 8 * 8;
    } else {
        usize p = at + 0x40 <= used ? at + le16(r.data() + at + 32) : used;
        while (p < used && r[p] != 0) {
            p += 1 + (r[p] & 0x0FU) + (r[p] >> 4U);
        }
        length = (p + 1 - at + 7) / 8 * 8;
    }
    if (length < 24 || at + length + 4 > used) {
        return 0;
    }
    const u32 next = le32(r.data() + at + length);
    return next == kAttrEnd || (known_type(next) && next >= le32(r.data() + at)) ? length : 0;
}

}  // namespace

/// Gives UTF-8 text of a UTF-16 name for a finding. An unpaired surrogate becomes '?'.
std::string ntfs_text_of(std::u16string_view units) {
    return utf16_to_utf8(units.size(), [units](usize k) { return u32{units[k]}; }, u32{'?'});
}

/// Gives the UTF-16 code units of little-endian bytes.
std::u16string ntfs_units_of(const u8* p, usize count) {
    std::u16string out(count, u'\0');
    if constexpr (std::endian::native == std::endian::little) {
        std::memcpy(out.data(), p, 2 * count);  // The checks read each name of the volume: see BM_NtfsCheck.
    } else {
        for (usize i = 0; i < count; ++i) {
            out[i] = static_cast<char16_t>(le16(p + 2 * i));
        }
    }
    return out;
}

/// Runs the passes. In the repair mode it then writes the lists, the bitmaps and $LogFile of the pass; a pass that was
/// paused also writes them, for the changes before the pause.
Result<void> NtfsChecker::check() {
    const bool repair = repairing();
    if (auto r = run_passes(); !r.ok()) {
        return r;
    }
    if (repair && !stopped()) {
        resume_repair();
        finish_repair();
    }
    return {};
}

/// Runs each pass; a pass that cannot go on fails the check, the others give findings. The order follows the
/// open-source NTFS checkers: $MFT and its bitmap, each record, the system files, the indexes from the root, the view
/// indexes of $Secure and $Extend, the records that no index reaches, then the clusters of all files.
Result<void> NtfsChecker::run_passes() {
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
    if (repairing()) {
        ledger_.finish();
        ledger_.overlaps([this](u64, u64, u64 first, u64 count) { shared_.push_back({first, count, 0}); });
    }
    find_extensions();
    check_extensions();
    check_parts();
    if (auto r = check_mft_bitmap(); !r.ok()) {
        return r;
    }
    if (auto r = check_mirror(); !r.ok()) {
        return r;
    }
    if (auto r = check_system_files(); !r.ok()) {
        return r;
    }
    if (repairing()) {
        fix_name_spaces();
        find_parents();
    }
    check_record_flags();
    check_indexes();
    if (stopped()) {
        return {};
    }
    check_secure();
    check_extend();
    check_reachability();
    if (check_hibernation() && repairing()) {
        return fail(
            ErrorCode::unsupported,
            "The volume has the memory image of a hibernated Windows (or of Fast Startup). Start Windows and shut "
            "it down in full before a repair");
    }
    check_names();
    if (options().deep) {
        check_compressed_data();
    }
    if (stopped()) {
        return {};
    }
    if (repairing()) {
        rebuild_indexes();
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
    if (!std::has_single_bit(sector_bytes_) || sector_bytes_ < 256 || sector_bytes_ > 4096 ||
        !std::has_single_bit(sectors_per_cluster) || sectors_per_cluster * sector_bytes_ > (u64{1} << 21U)) {
        return fail(ErrorCode::parse, "The NTFS boot sector has a sector or a cluster size that is not valid");
    }
    cluster_bytes_ = sectors_per_cluster * sector_bytes_;
    total_sectors_ = le64(boot.data() + 0x28);
    clusters_ = total_sectors_ / sectors_per_cluster;
    mft_lcn_ = le64(boot.data() + 0x30);
    mirror_lcn_ = le64(boot.data() + 0x38);
    record_bytes_ = size_of_field(boot[0x40], cluster_bytes_);
    index_bytes_ = size_of_field(boot[0x44], cluster_bytes_);
    if (clusters_ == 0 || !std::has_single_bit(record_bytes_) || record_bytes_ < kNtfsStride || record_bytes_ > 65536 ||
        !std::has_single_bit(index_bytes_) || index_bytes_ < kNtfsStride || index_bytes_ > 65536) {
        return fail(ErrorCode::parse, "The NTFS boot sector has no valid place or size for $MFT");
    }
    report_.stats.cluster_bytes = cluster_bytes_;
    report_.stats.clusters = clusters_;
    if (mirror_lcn_ >= clusters_) {
        add(FindingLevel::problem, "boot-mirror-place",
            "The boot sector gives $MFTMirr at cluster " + std::to_string(mirror_lcn_) +
                ", after the end of the volume",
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
    volume_bytes_ = volume_bytes;
    if (backup != boot) {
        add(FindingLevel::warning, "boot-backup-differs",
            "The backup boot sector after the last sector of the volume is not the same as the boot sector",
            volume_bytes);
        if (repairing() && patch(volume_bytes, boot).ok()) {
            fix("boot-backup-differs", "Copied the boot sector to the backup boot sector", volume_bytes);
        }
    }
    return {};
}

/// Reads record 0 at the place of the boot sector. When it does not give $MFT, record 0 of $MFTMirr does; the runs of
/// that copy also tell if the place in the boot sector is the damage.
Result<void> NtfsChecker::load_mft_runs() {
    /// Reads record 0 at a cluster and takes its runs.
    const auto use = [this](u64 cluster, u64 first_cluster, std::vector<u8>& r0) -> Result<void> {
        if (cluster >= clusters_) {
            return fail(ErrorCode::parse, "The NTFS boot sector has no valid place for $MFT");
        }
        r0.resize(static_cast<usize>(record_bytes_));
        if (auto r = read(cluster * cluster_bytes_, r0); !r.ok()) {
            return r;
        }
        return use_mft_record(r0, first_cluster);
    };
    std::vector<u8> r0;
    auto used = use(mft_lcn_, mft_lcn_, r0);
    if (used.ok() || mirror_lcn_ >= clusters_) {
        return used;
    }
    std::vector<u8> copy;
    if (!use(mirror_lcn_, ~u64{0}, copy).ok()) {
        return used;
    }
    const u64 place = mft_runs_.front().lcn;
    if (place != mft_lcn_) {
        add(FindingLevel::problem, "boot-mft-place",
            "The boot sector gives $MFT at cluster " + std::to_string(mft_lcn_) +
                ", but its records start at cluster " + std::to_string(place),
            0x30);
        mft_lcn_ = place;
        if (repairing()) {
            patch_boot(0x30, place);
            fix("boot-mft-place", "Wrote the place of $MFT in the boot sector again", 0x30);
        }
        if (use(place, place, r0).ok()) {
            return {};
        }
        if (auto again = use(mirror_lcn_, place, copy); !again.ok()) {
            return again;
        }
    }
    const u64 offset = mft_lcn_ * cluster_bytes_;
    add(FindingLevel::problem, "mft-record-damaged", "Record 0 of $MFT is damaged; the check uses its copy in $MFTMirr",
        offset);
    if (repairing() && patch(offset, copy).ok()) {
        fix("mft-record-damaged", "Copied record 0 of $MFTMirr to $MFT", offset);
    }
    return {};
}

/// Takes the runs of the unnamed $DATA of record 0. When record 0 has an attribute list, the parts of $DATA in the
/// extension records follow, read through the runs known so far.
Result<void> NtfsChecker::use_mft_record(std::vector<u8> r0, u64 first_cluster) {
    mft_runs_.clear();
    mft_bytes_ = 0;
    mft_allocated_ = 0;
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
    if (mft_runs_.empty() || mft_runs_.front().sparse ||
        (first_cluster != ~u64{0} && mft_runs_.front().lcn != first_cluster)) {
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
        auto n =
            read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), mft, record * record_bytes_, r, unit, cache);
        if (!n.ok() || n.value() != r.size()) {
            return fail(ErrorCode::parse, "An extension record of $MFT is outside the runs that record 0 gives");
        }
        if (auto d = data_parts(r, parts, nullptr); !d.ok()) {
            return fail(ErrorCode::parse, "An extension record of $MFT cannot be read: " + d.error().message);
        }
        join();
    }
    // The size of $MFT can be damaged: the check reads only the records that the runs hold.
    if (const u64 held = (mft_runs_.back().vcn + mft_runs_.back().length) * cluster_bytes_; mft_bytes_ > held) {
        add(FindingLevel::problem, "mft-size-allocation",
            "$MFT gives " + std::to_string(mft_bytes_) + " bytes of data, more than the " + std::to_string(held) +
                " bytes of its clusters",
            mft_lcn_ * cluster_bytes_);
        mft_bytes_ = held;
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

/// Checks the signature, the fixups and the header, then the attributes of a record in use. A record of $MFT that is
/// not valid while $MFTMirr has a valid copy gets the copy in the repair mode.
void NtfsChecker::check_record(u64 n, std::span<u8> r) {
    if (n < kMirrorRecords) {
        std::vector<u8> own(r.begin(), r.end());
        if (!apply_ntfs_fixups(own, "FILE").ok() || !record_valid(own)) {
            if (const auto copy = mirror_record(n)) {
                add(FindingLevel::problem, "mft-record-damaged",
                    "Record " + std::to_string(n) + " of $MFT is damaged, but its copy in $MFTMirr is valid",
                    record_offset(n));
                if (repairing()) {
                    write_record(n, *copy);
                    fix("mft-record-damaged", "Copied record " + std::to_string(n) + " of $MFTMirr to $MFT",
                        record_offset(n));
                    if (auto raw = raw_record(n); raw.ok()) {
                        std::copy(raw.value().begin(), raw.value().end(), r.begin());
                    }
                }
            }
        }
    }
    if (std::all_of(r.begin(), r.end(), [](u8 b) { return b == 0; })) {
        return;
    }
    const HeaderState state = check_record_header(n, r);
    if (state == HeaderState::free || (state == HeaderState::damaged && (!repairing() || !rescue_record(n, r)))) {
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
            "MFT record " + std::to_string(n) + " is in use with the sequence number 0", record_offset(n));
        if (repairing()) {
            put_le16(r.data() + 0x10, 1);
            info.sequence = 1;
            write_record(n, r);
            fix("record-sequence-zero", "Gave MFT record " + std::to_string(n) + " the sequence number 1",
                record_offset(n));
        }
    }
    ++report_.stats.records_in_use;
    check_attributes(n, r);
}

/// Checks the fields in the order of the header. The number and the allocated size do not stop the check of the record.
NtfsChecker::HeaderState NtfsChecker::check_record_header(u64 n, std::span<u8> r) {
    const u64 at = record_offset(n);
    if (std::memcmp(r.data(), "BAAD", 4) == 0) {
        add(FindingLevel::problem, "record-baad",
            "MFT record " + std::to_string(n) + " has the BAAD signature: a write of several sectors did not end", at);
        return HeaderState::damaged;
    }
    if (std::memcmp(r.data(), "FILE", 4) != 0) {
        add(FindingLevel::problem, "record-signature", "MFT record " + std::to_string(n) + " has no FILE signature",
            at);
        return HeaderState::damaged;
    }
    const bool in_use_flag = (le16(r.data() + 0x16) & kRecordInUse) != 0;
    const usize usa_offset = le16(r.data() + 4);
    const usize usa_count = le16(r.data() + 6);
    if (usa_count != record_bytes_ / kNtfsStride + 1 || usa_offset < 0x28 || (usa_offset & 1U) != 0 ||
        usa_offset + 2 * usa_count > r.size()) {
        if (!in_use_flag) {
            return HeaderState::free;
        }
        add(FindingLevel::problem, "record-usa",
            "MFT record " + std::to_string(n) + " has an update sequence array header that is not valid", at);
        return HeaderState::damaged;
    }
    if (auto f = apply_ntfs_fixups(r, "FILE"); !f.ok()) {
        if (!in_use_flag) {
            return HeaderState::free;
        }
        add(FindingLevel::problem, "record-torn",
            "MFT record " + std::to_string(n) + " (in use) was not written in full: " + f.error().message, at);
        return HeaderState::damaged;
    }
    if (first_records_.size() == n && n < kSystemRecords) {
        first_records_.emplace_back(r.begin(), r.end());
    }
    if (!in_use_flag) {
        return HeaderState::free;
    }
    const usize first = le16(r.data() + 0x14);
    const usize used = le32(r.data() + 0x18);
    const usize allocated = le32(r.data() + 0x1C);
    if (usa_offset >= 0x30 && le32(r.data() + 0x2C) != static_cast<u32>(n)) {
        add(FindingLevel::problem, "record-number",
            "MFT record " + std::to_string(n) + " gives its own number as " + std::to_string(le32(r.data() + 0x2C)),
            at);
        if (repairing()) {
            put_le32(r.data() + 0x2C, static_cast<u32>(n));
            write_record(n, r);
            fix("record-number", "Wrote the number of MFT record " + std::to_string(n) + " again", at);
        }
    }
    if (allocated != record_bytes_) {
        add(FindingLevel::problem, "record-allocated-size",
            "MFT record " + std::to_string(n) + " gives " + std::to_string(allocated) + " allocated bytes, not " +
                std::to_string(record_bytes_),
            at);
        if (repairing()) {
            put_le32(r.data() + 0x1C, static_cast<u32>(record_bytes_));
            write_record(n, r);
            fix("record-allocated-size", "Wrote the allocated size of MFT record " + std::to_string(n) + " again", at);
        }
    }
    if ((first & 7U) != 0) {
        add(FindingLevel::problem, "record-attribute-offset",
            "MFT record " + std::to_string(n) + " has its first attribute at an offset that is not a multiple of 8",
            at);
        return HeaderState::damaged;
    }
    if (used > r.size() || first < 0x30 || first + 8 > used || (used & 7U) != 0) {
        add(FindingLevel::problem, "record-used-size",
            "MFT record " + std::to_string(n) + " gives " + std::to_string(used) +
                " bytes in use, which do not agree with the record",
            at);
        return HeaderState::damaged;
    }
    return HeaderState::good;
}

/// Walks the attributes up to the end marker. The values of the resident attributes go to check_resident(); the runs of
/// the non-resident attributes go to the cluster ledger and to the list of parts. In the check, a damaged attribute
/// gives a finding and stops the walk. In the repair mode, the walk corrects or removes the attribute in r and
/// continues, and the end of the walk writes the record.
void NtfsChecker::check_attributes(u64 n, std::span<u8> r) {
    const u64 at_record = record_offset(n);
    const auto record_text = [n] { return "MFT record " + std::to_string(n); };  // Only a finding makes the text.
    auto& info = records_[static_cast<usize>(n)];
    // A base reference outside $MFT is damage that check_extensions() finds; the attributes stay with this record.
    const u64 base = info.base == 0 || (info.base & kRecordMask) >= record_count_ ? n : (info.base & kRecordMask);
    const bool keep_all = base < kSystemRecords;
    std::vector<u8> ea_info;
    std::vector<u8> ea;
    bool ea_resident = true;
    u32 previous_type = 0;
    std::u16string previous_name;
    bool ended = false;
    bool changed = false;
    bool unordered = false;
    usize at = le16(r.data() + 0x14);
    usize used = le32(r.data() + 0x18);
    /// Removes the attribute at the current place in the repair mode. It gives false in the check, which stops there.
    const auto drop = [&](std::string_view code) {
        if (!repairing()) {
            return false;
        }
        const u32 type = le32(r.data() + at);
        used -= le32(r.data() + at + 4);
        NtfsMft::remove_attribute(r, at);
        changed = true;
        touch(base);
        fix(code, "Removed a damaged attribute (type " + hex(type, 2) + "h) from " + record_text(), at_record + at);
        return true;
    };
    /// Notes a change of the attribute at the current place.
    const auto corrected = [&](std::string_view code, const std::string& what) {
        changed = true;
        fix(code, what + " of an attribute (type " + hex(le32(r.data() + at), 2) + "h) of " + record_text(),
            at_record + at);
    };
    while (at + 4 <= used) {
        u8* a = r.data() + at;
        const u32 type = le32(a);
        if (type == kAttrEnd) {
            ended = true;
            break;
        }
        usize length = at + 8 <= used ? le32(a + 4) : 0;
        if (length < 24 || length > used - at || (length & 7U) != 0) {
            add(FindingLevel::problem, "attribute-length",
                record_text() + " has an attribute (type " + hex(type, 2) + "h) with a length that is not valid",
                at_record + at);
            if (!repairing()) {
                return;
            }
            length = length_from_value(r, at, used);
            if (length == 0) {
                // No attribute after this one can be found: the record ends here.
                put_le32(a, kAttrEnd);
                put_le32(a + 4, 0);
                used = at + 8;
                put_le32(r.data() + 0x18, static_cast<u32>(used));
                changed = true;
                ended = true;
                touch(base);
                fix("attribute-length",
                    "Ended " + record_text() + " before an attribute (type " + hex(type, 2) +
                        "h) with a length that is not valid",
                    at_record + at);
                break;
            }
            put_le32(a + 4, static_cast<u32>(length));
            corrected("attribute-length", "Corrected the length");
        }
        const bool resident = a[8] == 0;
        if (!known_type(type) || a[8] > 1 || (!resident && resident_type(type)) ||
            (resident && type == kAttrIndexAllocation)) {
            add(FindingLevel::problem, "attribute-type",
                record_text() + " has an attribute (type " + hex(type, 2) +
                    "h) that NTFS does not know, or that is not in the place for its type",
                at_record + at);
            if (!drop("attribute-type")) {
                at += length;
            }
            continue;
        }
        const bool index_attribute = type == kAttrIndexRoot || type == kAttrIndexAllocation || type == kAttrBitmap;
        const usize name_length = a[9];
        const usize name_offset = le16(a + 10);
        const usize contents = resident || length >= 64 ? le16(a + (resident ? 20 : 32)) : length;
        u16 flags = le16(a + 12);
        // Each index has a name; only the bitmap of $MFT has none.
        if (name_length == 0 ? index_attribute && base != kRecordMft
                             : (name_offset + 2 * name_length > std::min(contents, length) || name_offset < 24 ||
                                !(index_attribute || type == kAttrData || type == kAttrLast))) {
            add(FindingLevel::problem, "attribute-name",
                record_text() + " has an attribute (type " + hex(type, 2) +
                    "h) with a name that its type cannot have, or with a name in its contents",
                at_record + at);
            if (!repairing()) {
                return;
            }
            if (index_attribute && base != kRecordMft) {
                (void)drop("attribute-name");
                continue;
            }
            // The contents are more important. When the file has another attribute without a name, this one goes.
            a[9] = 0;
            corrected("attribute-name", "Removed the name");
        }
        const std::u16string name = a[9] != 0 ? ntfs_units_of(a + name_offset, name_length) : std::u16string{};
        // A program stops its search for an attribute at the first one that comes after it in the order.
        if (type < previous_type || (type == previous_type && collate(name, previous_name) < 0)) {
            add(FindingLevel::warning, "attribute-order",
                record_text() + " has its attributes out of the order of their types and names", at_record + at);
            unordered = true;
        }
        const bool can_repeat = unordered || type == previous_type;  // In order, equal attributes are neighbors.
        previous_type = type;
        previous_name = name;
        bool duplicate = false;
        info.has_efs = info.has_efs || (type == kAttrLast && name != u"$TXF_DATA");
        if (can_repeat && type != kAttrFileName) {
            const usize same = NtfsMft::find_part(r, type, name, resident ? 0 : le64(a + 16));
            duplicate = same != 0 && same < at;
        }
        if (duplicate) {
            add(FindingLevel::problem, "attribute-duplicate",
                record_text() + " has an attribute (type " + hex(type, 2) + "h) two times", at_record + at);
            if (!drop("attribute-duplicate")) {
                at += length;
            }
            continue;
        }
        const bool keep = keep_all || (index_attribute && !name.empty()) || (type == kAttrAttributeList && !resident);
        NtfsKeptAttribute kept_attribute;
        kept_attribute.type = type;
        kept_attribute.name = name;
        kept_attribute.resident = resident;
        kept_attribute.flags = flags;
        if (resident) {
            usize value_length = le32(a + 16);
            usize value_offset = le16(a + 20);
            if (value_offset > length || value_length > length - value_offset || value_offset < 24) {
                add(FindingLevel::problem, "attribute-value",
                    record_text() + " has a resident value outside its attribute (type " + hex(type, 2) + "h)",
                    at_record + at);
                if (!repairing()) {
                    return;
                }
                if (type != kAttrData || value_offset < 24 || value_offset > length) {
                    (void)drop("attribute-value");
                    continue;
                }
                // The data of a file: all the bytes of the attribute are better than none.
                value_length = length - value_offset;
                put_le32(a + 16, static_cast<u32>(value_length));
                corrected("attribute-value", "Cut the value");
            }
            if ((value_offset & 7U) != 0) {
                add(FindingLevel::warning, "attribute-alignment",
                    record_text() + " has a resident value (type " + hex(type, 2) +
                        "h) at an offset that is not a multiple of 8",
                    at_record + at);
                if (repairing() && align_value(r, at)) {
                    corrected("attribute-alignment", "Moved the value");
                    length = le32(a + 4);
                    used = le32(r.data() + 0x18);
                    value_offset = le16(a + 20);
                }
            }
            const std::span<const u8> v(a + value_offset, value_length);
            if (type == kAttrFileName && value_length >= 0x42) {
                // The characters that no name space permits: a path cannot name the file.
                const usize units = std::min<usize>(a[value_offset + 0x40], (value_length - 0x42) / 2);
                bool bad = false;
                for (usize i = 0; i < units; ++i) {
                    u8* unit = a + value_offset + 0x42 + 2 * i;
                    if (le16(unit) == 0 || le16(unit) == u'/') {
                        bad = true;
                        if (repairing()) {
                            put_le16(unit, u'_');
                        }
                    }
                }
                if (bad) {
                    add(FindingLevel::problem, "file-name-character",
                        record_text() + " has a $FILE_NAME with a zero or a slash in the name", at_record + at);
                    if (repairing()) {
                        corrected("file-name-character", "Changed the characters to \"_\"");
                    }
                }
            }
            if (type == kAttrEaInformation) {
                ea_info.assign(v.begin(), v.end());
            } else if (type == kAttrEa) {
                ea.assign(v.begin(), v.end());
            }
            if (name.empty() && !check_resident(n, base, type, v, at_record + at) && repairing()) {
                if (const auto data_length = reparse_data_length(v); type == kAttrReparsePoint && data_length) {
                    put_le16(a + value_offset + 4, *data_length);
                    corrected("reparse-invalid", "Corrected the data length");
                    at += length;
                    continue;
                }
                if (type == kAttrReparsePoint) {
                    records_[static_cast<usize>(base)].has_reparse = false;
                }
                (void)drop(type == kAttrStandardInformation ? "standard-information"
                           : type == kAttrFileName          ? "file-name-invalid"
                           : type == kAttrObjectId          ? "object-id-invalid"
                                                            : "reparse-invalid");
                continue;
            }
            if (type == kAttrData && name.empty()) {
                auto& b = records_[static_cast<usize>(base)];
                b.has_data = true;
                b.data_size = v.size();
                b.data_flags = flags;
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
            at += length;
            continue;
        }
        const usize runs_offset = length >= 64 ? le16(a + 32) : 0;
        if (length < 64 || runs_offset < 64 || runs_offset > length) {
            add(FindingLevel::problem, length < 64 ? "attribute-length" : "runs-invalid",
                record_text() + (length < 64 ? " has a non-resident attribute that is too short"
                                             : " has a run list outside its attribute"),
                at_record + at);
            if (!drop(length < 64 ? "attribute-length" : "runs-invalid")) {
                return;
            }
            continue;
        }
        const u64 start_vcn = le64(a + 16);
        const u64 last_vcn = le64(a + 24);
        const u8 unit = a[34];
        const u64 allocated = le64(a + 40);
        const u64 size = le64(a + 48);
        const u64 initialized = le64(a + 56);
        const bool compressed = (flags & kAttrCompressionMask) != 0;
        const bool has_compressed_size = (compressed || (flags & kAttrSparse) != 0) && runs_offset >= 72;
        const u64 compressed_size = has_compressed_size ? le64(a + 64) : 0;
        if (type == kAttrEa) {
            ea_resident = false;
        }
        if (type == kAttrReparsePoint) {
            records_[static_cast<usize>(base)].has_reparse = true;  // The tag is in the clusters: not read.
        }
        if (compressed && start_vcn == 0 && unit != 4) {
            add(FindingLevel::problem, "compression-unit",
                record_text() + " has a compressed attribute (type " + hex(type, 2) +
                    "h) with a compression unit of 2^" + std::to_string(unit) + " clusters, not 16",
                at_record + at);
            if (repairing()) {
                // The header of a compressed attribute has the compressed size: without it, the flag is the damage.
                if (runs_offset >= 72) {
                    a[34] = 4;
                } else {
                    flags = static_cast<u16>(flags & ~kAttrCompressionMask);
                    put_le16(a + 12, flags);
                }
                corrected("compression-unit", "Corrected the compression unit or the compression flag");
            }
        }
        if (!compressed && start_vcn == 0 && unit != 0 && (unit != 4 || base < kSystemRecords)) {
            add(FindingLevel::problem, "compression-unit",
                record_text() + " has an attribute (type " + hex(type, 2) +
                    "h) without compression, but with a compression unit of 2^" + std::to_string(unit) + " clusters",
                at_record + at);
            if (repairing()) {
                a[34] = 0;
                corrected("compression-unit", "Removed the compression unit");
            }
        }
        std::vector<NtfsRun> runs;
        auto decoded = decode_ntfs_runs(std::span<const u8>(a + runs_offset, length - runs_offset), start_vcn,
                                        clusters_, static_cast<u32>(cluster_bytes_), &runs);
        if (!decoded.ok()) {
            add(FindingLevel::problem, "runs-invalid",
                record_text() + " has a run list that is not valid (type " + hex(type, 2) +
                    "h): " + decoded.error().message,
                at_record + at);
            if (!repairing()) {
                at += length;
                continue;
            }
            if (type != kAttrData || runs.empty() || !NtfsMft::replace_runs(r, at, runs).ok()) {
                (void)drop("runs-invalid");
                continue;
            }
            corrected("runs-invalid", "Cut the run list at the first run that is not valid");
        } else {
            runs = std::move(decoded).value();
        }
        u64 end_vcn = runs.empty() ? start_vcn : runs.back().vcn + runs.back().length;
        // An empty attribute has a last VCN of -1 (all ones).
        if (end_vcn != last_vcn + 1) {
            add(FindingLevel::problem, "runs-vcn",
                record_text() + " has runs that end at VCN " + std::to_string(end_vcn) + ", but its attribute (type " +
                    hex(type, 2) + "h) gives the last VCN as " + std::to_string(static_cast<s64>(last_vcn)),
                at_record + at);
            if (repairing()) {
                // The runs are correct when the allocated size agrees with them, or when they are the shorter ones.
                const bool longer = last_vcn != ~u64{0} && last_vcn + 1 > start_vcn && last_vcn + 1 < end_vcn;
                if (longer && !(start_vcn == 0 && allocated / cluster_bytes_ == end_vcn)) {
                    end_vcn = last_vcn + 1;
                    while (!runs.empty() && runs.back().vcn >= end_vcn) {
                        runs.pop_back();
                    }
                    runs.back().length = end_vcn - runs.back().vcn;
                    (void)NtfsMft::replace_runs(r, at, runs);
                }
                put_le64(r.data() + at + 24, end_vcn - 1);
                corrected("runs-vcn", "Made the runs and the last VCN agree");
            }
        }
        length = le32(r.data() + at + 4);
        used = le32(r.data() + 0x18);
        a = r.data() + at;
        if (start_vcn == 0 && (size > allocated || allocated % cluster_bytes_ != 0)) {
            add(FindingLevel::problem, "attribute-sizes",
                record_text() + " has an attribute (type " + hex(type, 2) +
                    "h) whose data size is larger than its allocated size",
                at_record + at);
        }
        if (start_vcn == 0 && initialized > size) {
            add(FindingLevel::problem, "attribute-initialized",
                record_text() + " has an attribute (type " + hex(type, 2) +
                    "h) whose initialized size is larger than its data size",
                at_record + at);
        }
        if (type == kAttrData && name.empty() && start_vcn == 0) {
            auto& b = records_[static_cast<usize>(base)];
            b.has_data = true;
            b.data_size = size;
            b.data_flags = flags;
            if (size == 0 && !runs.empty()) {
                add(FindingLevel::warning, "data-empty-runs",
                    describe(base) + " has an empty $DATA that still has runs of clusters", at_record + at);
            }
            if (compressed) {
                compressed_.push_back(base);
            }
        }
        NtfsPart part{base, n, type, name, start_vcn, end_vcn, allocated, size, initialized, compressed_size, 0, flags};
        for (const auto& run : runs) {
            if (!run.sparse) {
                ledger_.add(run.lcn, run.length, base);
                part.real_clusters += run.length;
                if (repairing()) {
                    run_refs_[base].push_back({repair_parts_.size(), run});
                }
            }
        }
        if (repairing()) {
            repair_parts_.push_back(part);
        }
        parts_.push_back(std::move(part));
        if (keep) {
            kept_attribute.allocated = has_compressed_size ? compressed_size : allocated;
            kept_attribute.size = size;
            kept_attribute.initialized = std::min(initialized, size);
            kept_attribute.start_vcn = start_vcn;
            kept_attribute.compression_unit = unit;
            kept_attribute.runs = std::move(runs);
            if (type == kAttrAttributeList) {
                const auto value = value_of(kept_attribute, kMaxList);
                read_list(base, value.ok() ? std::span<const u8>(value.value()) : std::span<const u8>{},
                          at_record + at);
            }
            kept_[base].push_back(std::move(kept_attribute));
        }
        at += length;
    }
    if (!ended) {
        add(FindingLevel::problem, "attribute-end", record_text() + " has no end marker after its attributes",
            at_record + at);
        if (repairing() && at + 8 <= r.size()) {
            put_le32(r.data() + at, kAttrEnd);
            put_le32(r.data() + at + 4, 0);
            put_le32(r.data() + 0x18, static_cast<u32>(at + 8));
            changed = true;
            fix("attribute-end", "Put the end marker after the attributes of " + record_text(), at_record + at);
        }
    }
    // The two attributes of the extended attributes can be in different records: then the check does not compare them.
    const bool ea_split = (n != base || info.has_list) && ea_info.empty() != ea.empty();
    if ((!ea_info.empty() || !ea.empty()) && ea_resident && !ea_split && !check_ea(n, ea_info, ea) && repairing()) {
        const auto need = count_needed_ea(ea);
        const usize info_at = NtfsMft::find(r, kAttrEaInformation, {});
        if (need && !ea.empty() && ea_info.size() >= 8 && info_at != 0) {
            put_le16(r.data() + info_at + le16(r.data() + info_at + 20) + 2, *need);
            changed = true;
            fix("ea-chain", "Corrected $EA_INFORMATION of " + record_text(), at_record);
        } else {
            for (const u32 type : {kAttrEaInformation, kAttrEa}) {
                if (const usize place = NtfsMft::find(r, type, {}); place != 0) {
                    NtfsMft::remove_attribute(r, place);
                }
            }
            changed = true;
            touch(base);
            fix("ea-chain", "Removed the damaged extended attributes of " + record_text(), at_record);
        }
    }
    if (unordered && repairing()) {
        sort_attributes(r);
        changed = true;
        fix("attribute-order", "Put the attributes of " + record_text() + " in order", at_record);
    }
    if (changed) {
        write_record(n, r);
    }
}

/// Reads the facts of $STANDARD_INFORMATION, $FILE_NAME, $ATTRIBUTE_LIST, $OBJECT_ID and $REPARSE_POINT.
bool NtfsChecker::check_resident(u64 n, u64 base, u32 type, std::span<const u8> v, u64 offset) {
    auto& info = records_[static_cast<usize>(n)];
    auto& b = records_[static_cast<usize>(base)];
    switch (type) {
        case kAttrStandardInformation:
            if (v.size() < 48) {
                add(FindingLevel::problem, "standard-information",
                    "MFT record " + std::to_string(n) + " has a $STANDARD_INFORMATION that is too short", offset);
                return false;
            }
            info.holds_si = true;
            b.has_si = true;
            b.si_created = le64(v.data());
            b.si_flags = le32(v.data() + 0x20);
            if (v.size() >= kStandardInformationV3) {
                b.security_id = le32(v.data() + 0x34);
                b.usn = le64(v.data() + 0x40);
            }
            return true;
        case kAttrFileName: {
            if (v.size() < 0x42 || v[0x40] == 0 || 0x42 + 2 * static_cast<usize>(v[0x40]) > v.size()) {
                add(FindingLevel::problem, "file-name-invalid",
                    "MFT record " + std::to_string(n) + " has a $FILE_NAME that is not valid", offset);
                return false;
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
                if (repairing()) {
                    bad_spaces_.insert(base);
                }
            }
            b.names.push_back(std::move(name));
            return true;
        }
        case kAttrAttributeList: read_list(n, v, offset); return true;
        case kAttrObjectId:
            if (v.size() < 16) {
                add(FindingLevel::problem, "object-id-invalid",
                    "MFT record " + std::to_string(n) + " has an $OBJECT_ID that is too short", offset);
                return false;
            }
            b.has_object_id = true;
            std::copy_n(v.begin(), 16, b.object_id.begin());
            return true;
        case kAttrReparsePoint: return check_reparse_value(base, v, offset);
        default: return true;
    }
}

/// Reads the entries of an attribute list. In the repair mode, a list with a damaged entry gets a new form at the end
/// of the pass.
void NtfsChecker::read_list(u64 n, std::span<const u8> v, u64 offset) {
    auto& info = records_[static_cast<usize>(n)];
    info.has_list = true;
    usize e = 0;
    while (e + 26 <= v.size()) {
        const usize length = le16(v.data() + e + 4);
        if (length < 26 || length > v.size() - e || (length & 7U) != 0) {
            break;
        }
        info.list.push_back(le64(v.data() + e + 16));
        e += length;
    }
    if (e == v.size() && e != 0) {
        return;
    }
    add(FindingLevel::problem, "attribute-list-invalid",
        "MFT record " + std::to_string(n) + " has an attribute list entry that is not valid", offset);
    if (repairing()) {
        touch(n);
        fix("attribute-list-invalid", "Wrote the attribute list of MFT record " + std::to_string(n) + " again", offset);
    }
}

/// An extension record needs a base record in use with the same sequence number and an attribute list that names it. In
/// the repair mode, the list of the base record gets the record when the record adds attributes to the file. Else the
/// record becomes free, and the plan of changes stops: the facts of the pass have its attributes.
void NtfsChecker::find_extensions() {
    bool stale = false;
    for (u64 n = 0; n < record_count_; ++n) {
        auto& info = records_[static_cast<usize>(n)];
        if (!info.in_use || info.base == 0) {
            continue;
        }
        const u64 base = info.base & kRecordMask;
        const auto sequence = static_cast<u16>(info.base >> 48U);
        const bool good =
            base != n && live_base(base) && (sequence == 0 || records_[static_cast<usize>(base)].sequence == sequence);
        const auto* list = base < record_count_ ? &records_[static_cast<usize>(base)].list : nullptr;
        const bool named = list != nullptr &&
                           std::any_of(list->begin(), list->end(), [&](u64 ref) { return (ref & kRecordMask) == n; });
        if (good) {
            extensions_[base].push_back(n);
        }
        if (good && named) {
            continue;
        }
        add(FindingLevel::problem, "extension-orphan",
            "MFT record " + std::to_string(n) + " is an extension of record " + std::to_string(base) +
                ", but that record is not in use or its attribute list does not name it",
            record_offset(n));
        if (!repairing()) {
            continue;
        }
        if (!good && base != n && live_base(base) &&
            std::find(list->begin(), list->end(), ntfs_detail::reference(n, info.sequence)) != list->end()) {
            // The list of the file names this record: only the sequence number of the base reference is damaged.
            const u64 reference = ntfs_detail::reference(base, records_[static_cast<usize>(base)].sequence);
            edit_record(n, [&](std::span<u8> r) {
                put_le64(r.data() + 0x20, reference);
                return true;
            });
            info.base = reference;
            extensions_[base].push_back(n);
            fix("extension-orphan",
                "Corrected the base reference of MFT record " + std::to_string(n) + ", an extension record of " +
                    describe(base),
                record_offset(n));
            continue;
        }
        if (good) {
            auto items = list_items(base);
            const bool twice =
                std::adjacent_find(items.begin(), items.end(), [](const NtfsListItem& a, const NtfsListItem& b) {
                    return a.type != kAttrFileName && a.type == b.type && a.name == b.name &&
                           a.start_vcn == b.start_vcn;
                }) != items.end();
            if (!twice) {
                touch(base);
                fix("extension-orphan",
                    "Put MFT record " + std::to_string(n) + " in the attribute list of " + describe(base),
                    record_offset(base));
                continue;
            }
            extensions_[base].pop_back();
        }
        stale = true;
        if (info.holds_si || n < kFirstUserRecord) {
            // Only a base record has this attribute: the base reference is the damage.
            edit_record(n, [](std::span<u8> r) {
                put_le64(r.data() + 0x20, 0);
                return true;
            });
            fix("extension-orphan", "Made MFT record " + std::to_string(n) + " a base record", record_offset(n));
        } else {
            clear_record(n);
            fix("extension-orphan", "Freed MFT record " + std::to_string(n) + ", an extension record without a file",
                record_offset(n));
        }
    }
    if (stale) {
        pause_repair();
    }
}

/// Each record of an attribute list must be an extension record of the file, and the entries must be the attributes of
/// the records.
void NtfsChecker::check_extensions() {
    for (u64 n = 0; n < record_count_; ++n) {
        auto& info = records_[static_cast<usize>(n)];
        if (!live_base(n)) {
            continue;
        }
        ++(info.folder_flag ? report_.stats.folders : report_.stats.files);
        if (!info.has_list) {
            continue;
        }
        bool wrong = false;
        for (const u64 ref : info.list) {
            const u64 r = ref & kRecordMask;
            if (r == n || (r < record_count_ && records_[static_cast<usize>(r)].in_use &&
                           (records_[static_cast<usize>(r)].base & kRecordMask) == n)) {
                continue;
            }
            wrong = true;
            add(FindingLevel::problem, "attribute-list-record",
                describe(n) + " has an attribute list that names record " + std::to_string(r) +
                    ", which is not an extension record of this file",
                record_offset(n));
        }
        if (!wrong) {
            check_list(n);
        } else if (repairing()) {
            touch(n);
            fix("attribute-list-record", "Wrote the attribute list of " + describe(n) + " again", record_offset(n));
        }
    }
}

/// Reads the entries of the list and compares them with list_items(), without their order.
void NtfsChecker::check_list(u64 base) {
    if (touched_.count(base) != 0) {
        return;
    }
    const auto value = list_value(base);
    std::vector<NtfsListItem> listed;
    for (usize e = 0; e + 26 <= value.size();) {
        const u8* p = value.data() + e;
        const usize length = le16(p + 4);
        if (length < 26 || length > value.size() - e || p[7] + 2 * usize{p[6]} > length) {
            return;  // read_list() gave the finding.
        }
        listed.push_back({le32(p), ntfs_units_of(p + p[7], p[6]), le64(p + 8), le64(p + 16), le16(p + 24)});
        e += length;
    }
    std::sort(listed.begin(), listed.end());
    if (listed == list_items(base)) {
        return;
    }
    add(FindingLevel::problem, "attribute-list-entry",
        describe(base) + " has an attribute list that does not agree with the attributes of its records",
        record_offset(base));
    if (repairing()) {
        touch(base);
        fix("attribute-list-entry", "Wrote the attribute list of " + describe(base) + " again", record_offset(base));
    }
}

/// Sorts the parts by attribute and VCN; the parts of one attribute must follow each other from VCN 0, the allocated
/// size must cover their VCNs, and the compressed size of a compressed or sparse attribute must be its real clusters.
/// The repair mode removes the parts after a gap, and gives the sizes the values of the runs.
void NtfsChecker::check_parts() {
    std::sort(parts_.begin(), parts_.end(), [](const NtfsPart& a, const NtfsPart& b) {
        return std::tie(a.base, a.type, a.name, a.start_vcn) < std::tie(b.base, b.type, b.name, b.start_vcn);
    });
    bool cut = false;
    for (usize i = 0; i < parts_.size();) {
        usize j = i + 1;
        u64 real = parts_[i].real_clusters;
        while (j < parts_.size() && parts_[j].base == parts_[i].base && parts_[j].type == parts_[i].type &&
               parts_[j].name == parts_[i].name) {
            real += parts_[j].real_clusters;
            ++j;
        }
        const NtfsPart& head = parts_[i];
        const auto attribute = [&head] { return " has an attribute (type " + hex(head.type, 2) + "h)"; };
        usize good = head.start_vcn == 0 ? i + 1 : i;  // The first part after a gap.
        while (good > i && good < j && parts_[good].start_vcn == parts_[good - 1].end_vcn) {
            ++good;
        }
        const u64 base_offset = record_offset(head.base);
        const u64 end_vcn = parts_[j - 1].end_vcn;
        std::string_view code;
        if (good < j) {
            code = "runs-gap";
            add(FindingLevel::problem, code,
                describe(head.base) + attribute() + " whose parts do not follow each other from VCN 0", base_offset);
            if (repairing()) {
                for (usize k = good; k < j; ++k) {
                    drop_attribute(parts_[k].record, parts_[k].type, parts_[k].name, parts_[k].start_vcn);
                }
                touch(head.base);
                cut = true;
                fix(code,
                    "Removed the parts after the gap from an attribute (type " + hex(head.type, 2) + "h) of " +
                        describe(head.base),
                    base_offset);
            }
            i = j;
            continue;
        }
        if (head.allocated / cluster_bytes_ != end_vcn) {
            code = "attribute-allocated";
            add(FindingLevel::problem, code,
                describe(head.base) + attribute() + " with " + std::to_string(head.allocated) +
                    " allocated bytes, but its runs have " + std::to_string(end_vcn) + " clusters",
                base_offset);
        } else if (head.compressed != 0 && head.compressed != real * cluster_bytes_) {
            code = "compressed-size";
            add(FindingLevel::problem, code,
                describe(head.base) + attribute() + " whose compressed size (" + std::to_string(head.compressed) +
                    " bytes) is not the bytes of its clusters (" + std::to_string(real * cluster_bytes_) + ")",
                base_offset);
        } else if (head.size > head.allocated || head.allocated % cluster_bytes_ != 0) {
            code = "attribute-sizes";  // check_attributes() gave the finding.
        } else if (head.initialized > head.size) {
            code = "attribute-initialized";
        } else if (fully_initialized(head) && head.initialized != head.size) {
            code = "attribute-initialized";
            add(FindingLevel::problem, code,
                describe(head.base) + attribute() + " of a system file with " + std::to_string(head.initialized) +
                    " initialized bytes, fewer than its data size (" + std::to_string(head.size) + ")",
                base_offset);
        }
        if (!code.empty() && repairing()) {
            fix_sizes(head, end_vcn, real);
            fix(code, "Corrected the sizes of an attribute (type " + hex(head.type, 2) + "h) of " + describe(head.base),
                base_offset);
        }
        i = j;
    }
    parts_.clear();
    parts_.shrink_to_fit();
    if (cut) {
        pause_repair();  // The facts of the pass have the parts that the repair removed.
    }
}

/// Checks the sizes of $MFT, then reads the $BITMAP of $MFT and compares each bit with the in-use flag of its record.
/// A bit after the last record of $MFT that is set names a record that the size of $MFT hides.
Result<void> NtfsChecker::check_mft_bitmap() {
    const u64 at_mft = record_offset(kRecordMft);
    if (mft_bytes_ > mft_allocated_) {
        add(FindingLevel::problem, "mft-size-allocation",
            "$MFT gives " + std::to_string(mft_bytes_) + " bytes of data, more than its " +
                std::to_string(mft_allocated_) + " allocated bytes",
            at_mft);
    }
    /// Writes a new bitmap from the in-use flags in the repair mode.
    const auto write_again = [&](std::string_view code) {
        if (!repairing()) {
            return;
        }
        std::vector<u8> bytes(static_cast<usize>((record_count_ + 63) / 64 * 8));
        for (u64 n = 0; n < record_count_; ++n) {
            if (records_[static_cast<usize>(n)].in_use || n < kSystemRecords) {
                set_bit(bytes, n, true);
            }
        }
        if (store_stream(kRecordMft, kAttrBitmap, u"", bytes)) {
            mft_bits_ = bytes;
            mft_bits_before_ = std::move(bytes);
            fix(code, "Wrote the $BITMAP of $MFT again", at_mft);
        }
    };
    const auto bits = kept(kRecordMft, kAttrBitmap, u"");
    if (!bits) {
        add(FindingLevel::problem, "mft-bitmap-missing", "$MFT has no $BITMAP attribute", at_mft);
        write_again("mft-bitmap-missing");
        return {};
    }
    auto value = value_of(*bits, std::min<u64>(bits->size, (record_count_ + 7) / 8 + (u64{1} << 20U)));
    if (!value.ok()) {
        add(FindingLevel::problem, "mft-bitmap-read", "The $BITMAP of $MFT cannot be read: " + value.error().message,
            at_mft);
        write_again("mft-bitmap-read");
        return {};
    }
    const auto& v = value.value();
    if (v.size() * 8 < record_count_) {
        add(FindingLevel::problem, "mft-bitmap-size", "The $BITMAP of $MFT has fewer bits than $MFT has records",
            at_mft);
        write_again("mft-bitmap-size");
        if (repairing()) {
            return {};
        }
    }
    if (repairing()) {
        mft_bits_ = v;
        mft_bits_before_ = v;
    }
    for (u64 n = 0; n < record_count_; ++n) {
        const bool bit = n / 8 < v.size() && ((v[static_cast<usize>(n / 8)] >> (n % 8)) & 1U) != 0;
        const bool in_use = records_[static_cast<usize>(n)].in_use;
        if (in_use && !bit) {
            add(FindingLevel::problem, "mft-bitmap-free-in-use",
                "MFT record " + std::to_string(n) + " is in use, but the bitmap of $MFT gives it as free",
                record_offset(n));
            if (repairing()) {
                mark_record(n, true);
                fix("mft-bitmap-free-in-use", "Marked MFT record " + std::to_string(n) + " as used", record_offset(n));
            }
        } else if (!in_use && bit && n >= kFirstUserRecord) {
            add(FindingLevel::warning, "mft-bitmap-lost",
                "The bitmap of $MFT gives record " + std::to_string(n) + " as used, but the record is not in use",
                record_offset(n));
            if (repairing()) {
                mark_record(n, false);
                fix("mft-bitmap-lost", "Marked MFT record " + std::to_string(n) + " as free", record_offset(n));
            }
        }
    }
    const u64 records = record_count_;
    for_each_bit_run(v, records, v.size() * 8, true, [&](u64 first, u64 count) {
        add(FindingLevel::problem, "mft-size-hides-records",
            "The bitmap of $MFT gives " + std::to_string(count) + " records from record " + std::to_string(first) +
                " as used, but the size of $MFT ends before them",
            at_mft);
        if (repairing()) {
            show_hidden_records(first, first + count);
        }
    });
    return {};
}

/// Reads the records of $MFTMirr, applies their fixups and compares them with the same records of $MFT. The repair mode
/// writes the records of $MFT to $MFTMirr at the end of the pass (sync_mirror()).
Result<void> NtfsChecker::check_mirror() {
    const auto mirror = kept(kRecordMirror, kAttrData, u"");
    if (!mirror || mirror->resident || mirror->runs.empty() || mirror->runs.front().sparse) {
        add(FindingLevel::problem, "mirror-missing", "$MFTMirr has no data", record_offset(kRecordMirror));
        if (repairing() && live_base(kRecordMirror) && rebuild_system_data(kRecordMirror)) {
            fix("mirror-missing", "Wrote $MFTMirr again", record_offset(kRecordMirror));
        }
        return {};
    }
    if (mirror->runs.front().lcn != mirror_lcn_) {
        add(FindingLevel::problem, "boot-mirror-place",
            "The boot sector gives $MFTMirr at cluster " + std::to_string(mirror_lcn_) +
                ", but its data starts at "
                "another cluster",
            0x38);
        if (repairing()) {
            mirror_lcn_ = mirror->runs.front().lcn;
            patch_boot(0x38, mirror_lcn_);
            fix("boot-mirror-place", "Wrote the place of $MFTMirr in the boot sector again", 0x38);
        }
    }
    const u64 count = std::min<u64>(mirror->size / record_bytes_, first_records_.size());
    if (mirror->size / record_bytes_ < kMirrorRecords) {
        add(FindingLevel::problem, "mirror-size", "$MFTMirr holds fewer than 4 records", record_offset(kRecordMirror));
        if (repairing() && rebuild_system_data(kRecordMirror)) {
            fix("mirror-size", "Wrote $MFTMirr again", record_offset(kRecordMirror));
            return {};
        }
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
        std::string_view code;
        if (!apply_ntfs_fixups(copy, "FILE").ok()) {
            code = "mirror-record";
            add(FindingLevel::problem, code,
                "Record " + std::to_string(n) + " of $MFTMirr is damaged (signature or update sequence array)", offset);
        } else if (!std::equal(copy.begin(), copy.end(), first_records_[static_cast<usize>(n)].begin())) {
            code = "mirror-differs";
            add(FindingLevel::problem, code,
                "Record " + std::to_string(n) + " of $MFTMirr is not the same as record " + std::to_string(n) +
                    " of $MFT",
                offset);
        }
        if (!code.empty() && repairing()) {
            fix(code, "Copied record " + std::to_string(n) + " of $MFT to $MFTMirr", offset);
        }
    }
    return {};
}

/// Checks that the system records are in use, then the contents of the system files. The repair mode makes the records
/// and the contents again where NTFS gives their value.
Result<void> NtfsChecker::check_system_files() {
    for (const u64 n : {kRecordMft, kRecordMirror, kRecordLog, kRecordVolume, kRecordAttrDef, kRecordRoot,
                        kRecordBitmap, kRecordBoot, kRecordBadClus, kRecordSecure, kRecordUpcase, kRecordExtend}) {
        if (live_base(n)) {
            continue;
        }
        add(FindingLevel::problem, "system-record",
            "MFT record " + std::to_string(n) + " (" + ntfs_text_of(kSystemNames[static_cast<usize>(n)]) +
                ") is not in use",
            record_offset(n));
        if (repairing() && rebuild_system_record(n)) {
            fix("system-record", "Made MFT record " + std::to_string(n) + " again", record_offset(n));
        } else {
            unresolved_ = true;
        }
    }
    /// Gives a finding of the contents of a system file, and writes them again in the repair mode.
    const auto damaged = [&](u64 n, std::string_view code, const std::string& text) {
        add(FindingLevel::problem, code, text, record_offset(n));
        if (repairing() && live_base(n) && rebuild_system_data(n)) {
            fix(code, "Wrote the contents of " + describe(n) + " again", record_offset(n));
        }
    };
    // $AttrDef: entries of 160 bytes, in the order of their types, from $STANDARD_INFORMATION; a zero type ends it.
    if (const auto defs = kept(kRecordAttrDef, kAttrData, u""); defs && defs->size >= 160) {
        auto value = value_of(*defs, u64{1} << 20U);
        bool good =
            value.ok() && value.value().size() >= 160 && le32(value.value().data() + 0x80) == kAttrStandardInformation;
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
            damaged(kRecordAttrDef, "attrdef-invalid",
                    "$AttrDef does not hold the attribute definitions in the order of their types");
        }
    } else {
        damaged(kRecordAttrDef, "attrdef-invalid", "$AttrDef has no definitions");
    }
    if (const auto name = kept(kRecordVolume, kAttrVolumeName, u""); name && name->resident) {
        report_.label = ntfs_text_of(ntfs_units_of(name->value.data(), name->value.size() / 2));
    }
    if (const auto vi = kept(kRecordVolume, kAttrVolumeInformation, u"");
        vi && vi->resident && vi->value.size() >= 12) {
        report_.version = std::to_string(vi->value[8]) + "." + std::to_string(vi->value[9]);
        if ((le16(vi->value.data() + 0x0A) & kVolumeDirty) != 0) {
            dirty_ = true;  // finish_repair() clears the flag when nothing else is left to repair.
            add(FindingLevel::warning, "volume-dirty",
                "$Volume has the dirty flag: the system found a change that it did not finish, and runs chkdsk at "
                "the next mount",
                record_offset(kRecordVolume));
        }
    } else {
        damaged(kRecordVolume, "volume-information", "$Volume has no $VOLUME_INFORMATION");
    }
    if (const auto boot = kept(kRecordBoot, kAttrData, u"");
        !boot || boot->resident || boot->runs.empty() || boot->runs.front().sparse || boot->runs.front().lcn != 0) {
        damaged(kRecordBoot, "boot-file", "$Boot does not hold the clusters of the boot sector");
    }
    if (!kept(kRecordBadClus, kAttrData, u"$Bad")) {
        damaged(kRecordBadClus, "badclus-missing", "$BadClus has no $Bad stream");
    }
    check_log();
    check_upcase();
    check_system_names();
    return {};
}

/// Reads the first page of $LogFile.
void NtfsChecker::check_log() {
    const auto log = kept(kRecordLog, kAttrData, u"");
    if (!log || log->resident || log->size < 512) {
        add(FindingLevel::problem, "log-missing", "$LogFile has no data", record_offset(kRecordLog));
        if (repairing() && live_base(kRecordLog) && rebuild_system_data(kRecordLog)) {
            fix("log-missing", "Made a new $LogFile", record_offset(kRecordLog));
        }
        return;
    }
    auto page = value_of(*log, std::min<u64>(4096, log->size));
    if (!page.ok()) {
        return;
    }
    page.value().resize(static_cast<usize>(std::min<u64>(4096, log->size)));
    if (!ntfs_log_page_clean(page.value())) {
        log_unclean_ = true;  // finish_repair() resets the log.
        add(FindingLevel::warning, "log-not-clean",
            "$LogFile has changes that the system did not apply (the volume was not closed: hibernation, "
            "Fast Startup or a power cut)",
            record_offset(kRecordLog));
    }
}

/// Reads the table. A table that does not give the ASCII letters their upper case, or that gives a code unit whose own
/// upper case is another one, is damaged.
void NtfsChecker::check_upcase() {
    const auto& standard = ntfs_upcase_table();
    std::string_view code;
    std::string text;
    if (const auto up = kept(kRecordUpcase, kAttrData, u""); !up || up->size != kUpcaseBytes) {
        code = "upcase-size";
        text = "$UpCase does not have 131,072 bytes";
    } else if (auto value = value_of(*up, kUpcaseBytes); !value.ok() || value.value().size() != kUpcaseBytes) {
        code = "upcase-read";
        text = "$UpCase cannot be read";
    } else {
        std::vector<u16> table(standard.size());
        for (usize i = 0; i < table.size(); ++i) {
            table[i] = le16(value.value().data() + 2 * i);
        }
        if (table == standard) {
            return;
        }
        bool good = std::equal(table.begin(), table.begin() + 0x80, standard.begin());
        for (const u16 upper : table) {
            good = good && table[upper] == upper;
        }
        if (good) {
            add(FindingLevel::info, "upcase-differs",
                "$UpCase is not the table of current Windows versions (an older version of Windows formatted the "
                "volume)",
                record_offset(kRecordUpcase));
            upcase_ = std::move(table);
            return;
        }
        code = "upcase-invalid";
        text = "$UpCase is damaged: it does not give the upper case of each letter";
    }
    add(FindingLevel::problem, code, text, record_offset(kRecordUpcase));
    if (repairing() && live_base(kRecordUpcase) && rebuild_system_data(kRecordUpcase)) {
        fix(code, "Wrote $UpCase again", record_offset(kRecordUpcase));
    }
}

/// Compares the first name of each of the records 0 to 11 with the name that NTFS gives it.
void NtfsChecker::check_system_names() {
    for (u64 n = 0; n < kSystemNames.size(); ++n) {
        const auto& names = records_[static_cast<usize>(n)].names;
        const std::u16string_view name = kSystemNames[static_cast<usize>(n)];
        if (!live_base(n) || std::any_of(names.begin(), names.end(), [&](const NtfsNameInfo& i) {
                return i.name == name && (i.parent & kRecordMask) == kRecordRoot;
            })) {
            continue;
        }
        add(FindingLevel::problem, "system-name",
            "MFT record " + std::to_string(n) + " does not have the name " + ntfs_text_of(name) + " in the root folder",
            record_offset(n));
        if (repairing()) {
            drop_all(n, kAttrFileName, u"");
            records_[static_cast<usize>(n)].names.clear();
            if (insert_name(n, system_name_value(n))) {
                fix("system-name", "Gave MFT record " + std::to_string(n) + " the name " + ntfs_text_of(name),
                    record_offset(n));
            }
        }
    }
}

/// Makes the $FILE_NAME value of a system file, with the date of its $STANDARD_INFORMATION.
std::vector<u8> NtfsChecker::system_name_value(u64 n) const {
    const bool folder = n == kRecordRoot || n == kRecordExtend;
    const u32 flags = ntfs_detail::kHidden | ntfs_detail::kSystem | (folder ? kFileDirectory : 0) |
                      (n == kRecordSecure ? ntfs_detail::kViewIndexFlag : 0);
    const auto& root = records_[static_cast<usize>(kRecordRoot)];
    const u16 sequence = root.sequence != 0 ? root.sequence : ntfs_detail::sequence_of(kRecordRoot);
    return ntfs_detail::file_name(ntfs_detail::reference(kRecordRoot, sequence),
                                  records_[static_cast<usize>(n)].si_created, 0, 0, flags,
                                  kSystemNames[static_cast<usize>(n)], kNamespaceLast);
}

/// Compares the flags of each base record in use: the directory flag of the header with the $I30 index and the
/// $FILE_NAME flags, a file without an unnamed $DATA, a folder with one, the sparse, compressed and reparse flags of
/// $STANDARD_INFORMATION with the $DATA and $REPARSE_POINT attributes, and the flags of $DATA.
void NtfsChecker::check_record_flags() {
    for (u64 n = 0; n < record_count_; ++n) {
        auto& info = records_[static_cast<usize>(n)];
        if (!info.in_use || info.base != 0) {
            continue;
        }
        const u64 offset = record_offset(n);
        if (!info.has_si) {
            add(FindingLevel::problem, "standard-information-missing", describe(n) + " has no $STANDARD_INFORMATION",
                offset);
            if (repairing()) {
                add_standard_information(n);
            }
        }
        if (info.has_index != info.folder_flag) {
            add(FindingLevel::warning, "folder-flag",
                describe(n) + (info.has_index ? " has an $I30 index, but no directory flag"
                                              : " has the directory flag, but no $I30 index"),
                offset);
            if (repairing()) {
                fix_folder_flag(n);
            }
        }
        for (const auto& name : info.names) {
            if (((name.flags & kFileDirectory) != 0) != info.has_index) {
                add(FindingLevel::warning, "file-name-directory-flag",
                    describe(n) + " has a $FILE_NAME whose directory flag does not agree with its $I30 index", offset);
                if (repairing() && edit_names(n, [&](std::span<u8> v) {
                        const u32 flags = le32(v.data() + 0x38);
                        const u32 good = info.has_index ? flags | kFileDirectory : flags & ~kFileDirectory;
                        put_le32(v.data() + 0x38, good);
                        return good != flags;
                    })) {
                    fix("file-name-directory-flag", "Corrected the directory flag in the names of " + describe(n),
                        offset);
                }
                break;
            }
        }
        const bool user = n >= kFirstUserRecord || n == kRecordRoot;
        if (user && info.has_index && info.has_data) {
            add(FindingLevel::warning, "folder-has-data", describe(n) + " is a folder with an unnamed $DATA", offset);
            if (repairing() && drop_all(n, kAttrData, u"")) {
                info.has_data = false;
                fix("folder-has-data", "Removed the unnamed $DATA from the folder " + describe(n), offset);
            }
        }
        if (user && !info.has_index && !info.view_flag && !info.has_data && !info.names.empty()) {
            add(FindingLevel::problem, "data-missing", describe(n) + " is a file without an unnamed $DATA", offset);
            if (repairing() && insert_attribute(n, ntfs_detail::resident_attribute(kAttrData, {}, {}, false, 0))) {
                info.has_data = true;
                info.data_size = 0;
                info.data_flags = 0;
                fix("data-missing", "Gave " + describe(n) + " an empty unnamed $DATA", offset);
            }
        }
        bool keys = false;
        if (((info.data_flags & kAttrEncrypted) | (info.si_flags & kFileEncrypted)) != 0) {
            const auto parts = records_of(n);
            keys =
                std::any_of(parts.begin(), parts.end(), [&](u64 r) { return records_[static_cast<usize>(r)].has_efs; });
        }
        if (info.has_data && (info.data_flags & kAttrEncrypted) != 0 &&
            (!keys || (info.data_flags & kAttrCompressionMask) != 0)) {
            add(FindingLevel::problem, "data-flags",
                describe(n) + (keys ? " has a $DATA that is compressed and encrypted"
                                    : " has an encrypted $DATA, but no $EFS stream with its keys"),
                offset);
            if (repairing()) {
                fix_data_flags(n);
            }
        }
        // A folder has these flags for its new files, thus only a flag without the keys of EFS is wrong there.
        u32 good = info.si_flags;
        const auto agree = [&](u32 flag, bool set) { good = set ? good | flag : good & ~flag; };
        if (info.has_data) {
            agree(kFileSparse, (info.data_flags & kAttrSparse) != 0);
            agree(kFileCompressed, (info.data_flags & kAttrCompressionMask) != 0);
        }
        const bool encrypted = info.has_data && (info.data_flags & kAttrEncrypted) != 0;
        agree(kFileEncrypted, encrypted || (keys && (good & kFileEncrypted) != 0));
        if (info.has_si && good != info.si_flags) {
            add(FindingLevel::warning, "si-flags",
                describe(n) +
                    " has sparse, compressed or encrypted flags in $STANDARD_INFORMATION that do not agree with its "
                    "attributes",
                offset);
            if (repairing()) {
                set_si_flags(n, good);
                fix("si-flags", "Corrected the sparse, compressed and encrypted flags of " + describe(n), offset);
            }
        }
        if (info.has_si && ((info.si_flags & kFileReparse) != 0) != info.has_reparse) {
            add(FindingLevel::problem, "reparse-flag",
                describe(n) + (info.has_reparse ? " has a reparse point, but no reparse flag"
                                                : " has the reparse flag, but no reparse point"),
                offset);
            if (repairing()) {
                set_si_flags(n, info.has_reparse ? info.si_flags | kFileReparse : info.si_flags & ~kFileReparse);
                fix("reparse-flag", "Corrected the reparse flag of " + describe(n), offset);
            }
        }
    }
}

/// Each name of a base record in use must be in the index of its parent; the link count of the header must be the
/// number of $FILE_NAME attributes; the forensic checks compare the dates. The repair of the names follows the findings
/// of a record, because it changes the names.
void NtfsChecker::check_names() {
    const u64 records = record_count_;  // The repair mode can add records.
    for (u64 n = 0; n < records; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (!info.in_use || info.base != 0) {
            continue;
        }
        if (info.names.empty()) {
            if (n >= kFirstUserRecord) {
                add(FindingLevel::warning, "record-no-name",
                    "MFT record " + std::to_string(n) + " is in use, but has no $FILE_NAME", record_offset(n));
                if (repairing()) {
                    name_or_clear(n);
                }
            }
            continue;
        }
        // The link count counts each $FILE_NAME, also the DOS name of a Win32 name.
        const auto links = static_cast<u16>(info.names.size());
        const NtfsNameInfo* main = nullptr;
        bool damaged = links != info.links;
        for (const auto& name : info.names) {
            if (name.space != kNamespaceDos && main == nullptr) {
                main = &name;
            }
            const u64 parent = name.parent & kRecordMask;
            const auto parent_sequence = static_cast<u16>(name.parent >> 48U);
            if (parent < record_count_ && records_[static_cast<usize>(parent)].in_use && parent_sequence != 0 &&
                parent_sequence != records_[static_cast<usize>(parent)].sequence) {
                damaged = true;
                add(FindingLevel::warning, "parent-sequence",
                    describe(n) + " names its parent folder record " + std::to_string(parent) +
                        " with an old sequence number",
                    record_offset(n));
            }
            if (name.indexed) {
                continue;
            }
            damaged = true;
            const bool parent_ok = live_base(parent) && records_[static_cast<usize>(parent)].has_index;
            add(FindingLevel::problem, parent_ok ? "orphan-name" : "orphan-parent",
                describe(n) + " has the name \"" + ntfs_text_of(name.name) + "\" in " +
                    (parent_ok ? "folder record " + std::to_string(parent) + ", but that folder has no entry for it"
                               : "record " + std::to_string(parent) + ", which is not a folder in use"),
                record_offset(n));
        }
        // A DOS name goes with a Win32 name in the same folder.
        if (std::any_of(info.names.begin(), info.names.end(), [&](const NtfsNameInfo& d) {
                return d.space == kNamespaceDos &&
                       std::none_of(info.names.begin(), info.names.end(), [&](const NtfsNameInfo& w) {
                           return w.space == kNamespaceWin32 && (w.parent & kRecordMask) == (d.parent & kRecordMask);
                       });
            })) {
            damaged = true;
            add(FindingLevel::problem, "file-name-dos-only", describe(n) + " has a DOS name without its long name",
                record_offset(n));
        }
        if (links != info.links) {
            add(FindingLevel::warning, "link-count",
                describe(n) + " gives " + std::to_string(info.links) + " hard links, but has " + std::to_string(links) +
                    " names",
                record_offset(n));
        }
        if (options().forensic && info.has_si && main != nullptr && n >= kFirstUserRecord) {
            if (info.si_created < main->created) {
                add(FindingLevel::info, "time-si-before-fn",
                    describe(n) +
                        " has a creation date in $STANDARD_INFORMATION that is earlier than the date in "
                        "$FILE_NAME (a program can have changed the dates)",
                    record_offset(n));
            }
            if (info.si_created % 10'000'000ULL == 0 && main->created % 10'000'000ULL != 0) {
                add(FindingLevel::info, "time-si-whole-seconds",
                    describe(n) +
                        " has a creation date in $STANDARD_INFORMATION without fractions of a second, but "
                        "the date in $FILE_NAME has them (a program can have set the date)",
                    record_offset(n));
            }
        }
        if (damaged && repairing()) {
            repair_names(n);
        }
    }
}

/// Reads $Bitmap and compares it with the ledger of the runs.
Result<void> NtfsChecker::check_clusters() {
    /// Makes $Bitmap again in the repair mode; finish_repair() writes its bits.
    const auto write_again = [&](std::string_view code) {
        if (!repairing() || !live_base(kRecordBitmap)) {
            return;
        }
        load_bitmap();
        if (store_stream(kRecordBitmap, kAttrData, u"", std::vector<u8>(bitmap_.size()))) {
            bitmap_before_.clear();
            fix(code, "Wrote $Bitmap again from the clusters of the files", record_offset(kRecordBitmap));
        }
    };
    const auto bitmap = kept(kRecordBitmap, kAttrData, u"");
    if (!bitmap || bitmap->size * 8 < clusters_) {
        add(FindingLevel::problem, "bitmap-size", "$Bitmap has fewer bits than the volume has clusters",
            record_offset(kRecordBitmap));
        write_again("bitmap-size");
        return {};
    }
    // The bytes after the last cluster let Windows round the size up; a large excess does not need a full read.
    constexpr u64 kExcess = u64{1} << 20U;
    auto value = value_of(*bitmap, std::min(bitmap->size, (clusters_ + 7) / 8 + kExcess));
    if (!value.ok() || value.value().size() * 8 < clusters_) {
        add(FindingLevel::problem, "bitmap-read",
            "$Bitmap cannot be read" + (value.ok() ? std::string() : ": " + value.error().message),
            record_offset(kRecordBitmap));
        write_again("bitmap-read");
        return {};
    }
    bool tail_free = false;
    for_each_bit_run(value.value(), clusters_, value.value().size() * 8, false, [&](u64, u64) { tail_free = true; });
    if (tail_free) {
        add(FindingLevel::warning, "bitmap-tail",
            "$Bitmap gives clusters after the end of the volume as free: a program can put a file there",
            record_offset(kRecordBitmap));
        write_again("bitmap-tail");
    }
    if (repairing()) {
        load_bitmap();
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
            k.allocated =
                le64(a + ((k.flags & (kAttrCompressionMask | kAttrSparse)) != 0 && runs_offset >= 72 ? 64 : 40));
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

/// Keeps the attributes of attributes_of() in place of the attributes that the scan kept.
void NtfsChecker::load_attributes(u64 record) {
    if (!live_base(record) || !loaded_.insert(record).second) {
        return;
    }
    kept_[record] = attributes_of(record);
}

/// Looks in the names that check_folder_index() kept for the root folder and $Extend. In the repair mode, the names of
/// the records give the files that a damaged index does not give.
std::optional<u64> NtfsChecker::child_of(u64 folder, std::u16string_view name) const {
    if (const auto it = named_children_.find(folder); it != named_children_.end()) {
        for (const auto& [child, record] : it->second) {
            if (collate(child, name) == 0) {
                return record;
            }
        }
    }
    if (const auto it = by_parent_.find(folder); it != by_parent_.end()) {
        for (const u64 file : it->second) {
            for (const auto& n : records_[static_cast<usize>(file)].names) {
                if (live_base(file) && (n.parent & kRecordMask) == folder && collate(n.name, name) == 0) {
                    return file;
                }
            }
        }
    }
    return std::nullopt;
}

/// Reads the base record and its extension records.
std::vector<NtfsKeptAttribute> NtfsChecker::attributes_of(u64 base) {
    std::vector<NtfsKeptAttribute> all;
    for (const u64 n : records_of(base)) {
        if (auto r = read_record(n); r.ok()) {
            ntfs_parse_attributes(r.value(), clusters_, static_cast<u32>(cluster_bytes_), all);
        }
    }
    return all;
}

/// Gives the base record, then the extension records that find_extensions() found.
std::vector<u64> NtfsChecker::records_of(u64 base) const {
    std::vector<u64> out{base};
    if (const auto it = extensions_.find(base); it != extensions_.end()) {
        out.insert(out.end(), it->second.begin(), it->second.end());
    }
    return out;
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
