// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The editor of an NTFS volume on a drive, from public documentation of the NTFS 3.1 on-disk format (the Linux-NTFS
// project documentation): the MFT records, $Bitmap, the bitmap of $MFT, the $I30 indexes of the folders with their
// INDX blocks, and the restart area of $LogFile.

#include "ntfs_editor.hpp"

#include <deckcast/fs/ntfs.hpp>

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "ntfs_build.hpp"
#include "udf_descriptors.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <set>
#include <unordered_set>

namespace dc::fs::detail {

namespace {

namespace nb = ntfs_detail;

/// Orders two index names as NTFS does: by the upper-case key, then by the name.
constexpr auto name_less = [](const auto& a, const auto& b) {
    return a.key != b.key ? a.key < b.key : a.name < b.name;
};

/// Puts the name into the sorted list at its place, without a sort of the full list.
template <typename Item>
void insert_sorted(std::vector<Item>& list, Item item) {
    const auto at = std::upper_bound(list.begin(), list.end(), item, name_less);
    list.insert(at, std::move(item));
}

/// The first record that the editor gives to a new file: records 0 to 26 belong to the system.
constexpr u64 kFirstUserRecord = 27;
/// The records that grow_mft() adds.
constexpr u64 kGrowRecords = 64;
/// The largest $MFT that the editor keeps in memory.
constexpr u64 kMaxMft = u64{1} << 30U;
/// The most runs of a new file, so that its run list fits in its record.
constexpr usize kMaxRuns = 64;
/// The bytes of an INDX block that the editor writes.
constexpr u64 kIndexBytes = 4096;
/// The name of the file name index.
constexpr std::u16string_view kI30 = u"$I30";
/// The flags of $VOLUME_INFORMATION and of a $LogFile restart area.
constexpr u16 kVolumeDirty = 0x0001;
constexpr u16 kRestartClean = 0x0002;
constexpr u16 kNoClient = 0xFFFF;
/// The flag of a record in use.
constexpr u16 kRecordInUse = 0x0001;

/// Gives the time now as a date in UTC.
DateTime now_utc() {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    return DateTime{tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, 0};
}

/// Gives the run specs of runs, for a run list.
std::vector<NtfsRunSpec> specs_of(const std::vector<NtfsRun>& runs) {
    std::vector<NtfsRunSpec> out;
    out.reserve(runs.size());
    for (const auto& r : runs) {
        out.push_back({r.sparse ? std::nullopt : std::optional<u64>(r.lcn), r.length});
    }
    return out;
}

/// Gives the clusters of runs.
u64 clusters_of(const std::vector<NtfsRun>& runs) noexcept {
    u64 n = 0;
    for (const auto& r : runs) {
        n += r.length;
    }
    return n;
}

/// Adds runs after other runs, and joins the first new run with the last old run when they follow each other.
void append_runs(std::vector<NtfsRun>& runs, const std::vector<NtfsRun>& more) {
    for (const auto& r : more) {
        if (!runs.empty() && !runs.back().sparse && !r.sparse && runs.back().lcn + runs.back().length == r.lcn) {
            runs.back().length += r.length;
        } else {
            NtfsRun next = r;
            next.vcn = runs.empty() ? 0 : runs.back().vcn + runs.back().length;
            runs.push_back(next);
        }
    }
}

/// Gives the value of the resident attribute at an offset.
std::span<u8> value_of(std::span<u8> r, usize at) {
    return r.subspan(at + le16(r.data() + at + 0x14), le32(r.data() + at + 0x10));
}

}  // namespace

/// Reads the boot sector and $MFT, and checks the system records.
Result<std::unique_ptr<NtfsEditor>> NtfsEditor::load(RawDrive& drive, u64 offset, u64 bytes) {
    std::vector<u8> boot(std::max<u32>(drive.sector_size(), 512));
    if (auto r = drive.read(offset, boot); !r.ok()) {
        return r.error();
    }
    NtfsGeometry g;
    if (!read_ntfs_boot(boot, drive.sector_size(), bytes, g)) {
        return fail(ErrorCode::parse, "The volume has no NTFS boot sector that fits the drive");
    }
    if (g.index_bytes != kIndexBytes || g.cluster_bytes > kIndexBytes || g.clusters > 0xFFFFFFFFULL) {
        return fail(ErrorCode::unsupported,
                    "Dub can write only to NTFS volumes with clusters of 4 KiB or less and 4 KiB index blocks");
    }
    std::unique_ptr<NtfsEditor> e(new NtfsEditor(drive, offset, g));
    e->sector_bytes_ = g.bps;
    if (auto r = e->mft_.load(kMaxMft); !r.ok()) {
        return r.error();
    }
    for (const u64 n : {NtfsMft::kRecordMft, NtfsMft::kRecordMirror, NtfsMft::kRecordLog, NtfsMft::kRecordVolume,
                        NtfsMft::kRecordRoot, NtfsMft::kRecordBitmap}) {
        if (!e->mft_.in_use(n)) {
            return fail(ErrorCode::parse, "The NTFS volume has no system record " + std::to_string(n));
        }
    }
    return e;
}

/// Loads the records, then tells if the check of the log and the dirty flag passes.
Result<bool> NtfsEditor::clean(RawDrive& drive, u64 offset, u64 bytes) {
    auto e = load(drive, offset, bytes);
    if (!e.ok()) {
        return e.error();
    }
    auto checked = e.value()->check_clean();
    if (!checked.ok() && checked.error().code != ErrorCode::unsupported) {
        return checked.error();
    }
    return checked.ok();
}

/// Loads the records, checks that the volume is clean, then reads the bitmaps and $UpCase.
Result<std::unique_ptr<NtfsEditor>> NtfsEditor::open(RawDrive& drive, u64 offset, u64 bytes) {
    auto loaded = load(drive, offset, bytes);
    if (!loaded.ok()) {
        return loaded.error();
    }
    auto e = std::move(loaded).value();
    const NtfsGeometry& g = e->g_;
    if (auto r = e->check_clean(); !r.ok()) {
        return r.error();
    }

    // $Bitmap: one bit for each cluster.
    auto bitmap = e->system_stream(NtfsMft::kRecordBitmap, NtfsMft::kData);
    if (!bitmap.ok()) {
        return bitmap.error();
    }
    e->bitmap_stream_ = std::move(bitmap).value();
    if (e->bitmap_stream_.size * 8 < g.clusters) {
        return fail(ErrorCode::parse, "The NTFS $Bitmap is smaller than the volume");
    }
    e->bitmap_.assign(static_cast<usize>((e->bitmap_stream_.size + g.bps - 1) / g.bps * g.bps), 0);
    if (auto r = e->mft_.stream_io(e->bitmap_stream_.runs, 0, e->bitmap_, false); !r.ok()) {
        return r.error();
    }
    e->bitmap_dirty_.reset(e->bitmap_.size() / g.bps);
    for (u64 c = 0; c < g.clusters; ++c) {
        e->free_ += e->used(c) ? 0U : 1U;
    }

    // The bitmap of $MFT: resident or not.
    auto r0 = e->mft_.record(NtfsMft::kRecordMft);
    const usize bits = NtfsMft::find(r0, NtfsMft::kBitmap, {});
    if (bits == 0) {
        return fail(ErrorCode::parse, "The NTFS $MFT has no $BITMAP");
    }
    if (r0[bits + 8] == 0) {
        const auto v = value_of(r0, bits);
        e->record_bits_.assign(v.begin(), v.end());
    } else {
        auto s = e->system_stream(NtfsMft::kRecordMft, NtfsMft::kBitmap);
        if (!s.ok()) {
            return s.error();
        }
        e->mft_bits_ = std::move(s).value();
        e->record_bits_.assign(static_cast<usize>(e->mft_bits_->size), 0);
        if (auto rd = e->mft_.stream_io(e->mft_bits_->runs, 0, e->record_bits_, false); !rd.ok()) {
            return rd.error();
        }
    }

    // $MFTMirr and $UpCase.
    auto mirror = e->system_stream(NtfsMft::kRecordMirror, NtfsMft::kData);
    if (!mirror.ok()) {
        return mirror.error();
    }
    e->mirror_runs_ = std::move(mirror).value().runs;
    e->upcase_ = ntfs_upcase_table();
    if (e->mft_.in_use(NtfsMft::kRecordUpcase)) {
        auto up = e->system_stream(NtfsMft::kRecordUpcase, NtfsMft::kData);
        if (up.ok() && up.value().size == 131072) {
            std::vector<u8> table(131072);
            if (e->mft_.stream_io(up.value().runs, 0, table, false).ok()) {
                for (usize i = 0; i < 65536; ++i) {
                    e->upcase_[i] = le16(table.data() + i * 2);
                }
            }
        }
    }
    return e;
}

/// Cluster 0 is at the start of the volume.
u64 NtfsEditor::cluster_offset(u32 cluster) const noexcept {
    return u64{cluster} * g_.cluster_bytes;
}

/// Reads the dirty flag of $Volume, then the restart area of $LogFile: a log of FFh only is empty, and a restart
/// area is clean when no client is in use or its clean flag is set (as ntfs-3g checks).
Result<void> NtfsEditor::check_clean() {
    auto v = mft_.record(NtfsMft::kRecordVolume);
    if (const usize at = NtfsMft::find(v, NtfsMft::kVolumeInformation, {}); at != 0 && v[at + 8] == 0) {
        const auto value = value_of(v, at);
        if (value.size() >= 12 && (le16(value.data() + 0x0A) & kVolumeDirty) != 0) {
            return fail(ErrorCode::unsupported,
                        "The NTFS volume is marked dirty: check it with chkdsk on Windows before Dub writes to it");
        }
    }
    auto log = system_stream(NtfsMft::kRecordLog, NtfsMft::kData);
    if (!log.ok()) {
        return log.error();
    }
    std::vector<u8> page(static_cast<usize>(std::min<u64>(4096, log.value().size)));
    if (page.size() < 512) {
        return {};
    }
    if (auto r = mft_.stream_io(log.value().runs, 0, page, false); !r.ok()) {
        return r.error();
    }
    if (std::all_of(page.begin(), page.end(), [](u8 b) { return b == 0xFF; })) {
        return {};
    }
    const auto unclean = fail(ErrorCode::unsupported,
                              "Windows did not close this NTFS volume (hibernation or Fast Startup): shut Windows "
                              "down fully or check the volume with chkdsk before Dub writes to it");
    if (std::memcmp(page.data(), "RSTR", 4) != 0 || !apply_ntfs_fixups(page, "RSTR").ok()) {
        return unclean;
    }
    const usize area = le16(page.data() + 0x18);
    if (area + 0x10 > page.size()) {
        return unclean;
    }
    const u16 in_use = le16(page.data() + area + 0x0C);
    const u16 flags = le16(page.data() + area + 0x0E);
    if (in_use != kNoClient && (flags & kRestartClean) == 0) {
        return unclean;
    }
    return {};
}

/// Finds the non-resident unnamed attribute of the type and reads its runs and sizes.
Result<NtfsEditor::Stream> NtfsEditor::system_stream(u64 record, u32 type) {
    auto r = mft_.record(record);
    const usize at = NtfsMft::find(r, type, {});
    if (at == 0 || r[at + 8] == 0) {
        return fail(ErrorCode::parse, "The NTFS system record " + std::to_string(record) + " has no stream");
    }
    auto runs = mft_.runs_of(r, at);
    if (!runs.ok()) {
        return runs.error();
    }
    return Stream{std::move(runs).value(), le64(r.data() + at + 0x30), le64(r.data() + at + 0x28)};
}

/// Reads the sequence number of the record header.
u16 NtfsEditor::sequence(u64 record) noexcept {
    return le16(mft_.record(record).data() + 0x10);
}

/// Puts the sequence number in the high 16 bits.
u64 NtfsEditor::reference_of(u64 record) noexcept {
    return nb::reference(record, sequence(record));
}

/// Multiplies the free clusters by the cluster size.
u64 NtfsEditor::free_bytes() const {
    return free_ * g_.cluster_bytes;
}

/// Bit c of $Bitmap.
bool NtfsEditor::used(u64 cluster) const noexcept {
    return (bitmap_[static_cast<usize>(cluster / 8)] & (1U << (cluster % 8))) != 0;
}

/// Changes the bit, the free count and the dirty mark of its sector.
void NtfsEditor::set_used(u64 cluster, bool on) {
    u8& byte = bitmap_[static_cast<usize>(cluster / 8)];
    const auto bit = static_cast<u8>(1U << (cluster % 8));
    if (((byte & bit) != 0) == on) {
        return;
    }
    byte = on ? static_cast<u8>(byte | bit) : static_cast<u8>(byte & ~bit);
    free_ = on ? free_ - 1 : free_ + 1;
    bitmap_dirty_.mark(static_cast<usize>(cluster / 8 / g_.bps));
}

/// Looks for one run from the cluster after the last allocation (then from the start); else takes the free runs in
/// order, up to kMaxRuns runs.
Result<std::vector<NtfsRun>> NtfsEditor::allocate(u64 count, u64 vcn) {
    if (count > free_) {
        return fail(ErrorCode::io, "The disk is full");
    }
    std::vector<NtfsRun> out;
    if (count == 0) {
        return out;
    }
    const u64 end = g_.clusters;
    const auto scan = [&](u64 from, u64 to) -> u64 {
        u64 run = 0;
        for (u64 c = from; c < to; ++c) {
            if ((c & 7U) == 0 && c + 8 <= to && bitmap_[static_cast<usize>(c / 8)] == 0xFF) {
                run = 0;
                c += 7;
                continue;
            }
            run = used(c) ? 0 : run + 1;
            if (run == count) {
                return c + 1 - count;
            }
        }
        return end;
    };
    const u64 hint = next_ < end ? next_ : 0;
    u64 start = scan(hint, end);
    if (start == end && hint != 0) {
        start = scan(0, std::min(end, hint + count));
    }
    if (start != end) {
        out.push_back({vcn, start, count, false});
    } else {
        u64 left = count;
        for (u64 c = 0; c < end && left > 0; ++c) {
            if (used(c)) {
                continue;
            }
            if (!out.empty() && out.back().lcn + out.back().length == c) {
                ++out.back().length;
            } else {
                if (out.size() == kMaxRuns) {
                    return fail(ErrorCode::io, "The free space of the NTFS volume is in too many pieces");
                }
                out.push_back({vcn + (count - left), c, 1, false});
            }
            --left;
        }
    }
    for (const auto& r : out) {
        for (u64 c = r.lcn; c < r.lcn + r.length; ++c) {
            set_used(c, true);
        }
    }
    next_ = out.back().lcn + out.back().length;
    return out;
}

/// Clears the bits of each run that has clusters.
void NtfsEditor::release(const std::vector<NtfsRun>& runs) {
    for (const auto& r : runs) {
        if (r.sparse) {
            continue;
        }
        for (u64 c = r.lcn; c < r.lcn + r.length && c < g_.clusters; ++c) {
            set_used(c, false);
        }
    }
}

/// Bit n of the bitmap of $MFT.
bool NtfsEditor::record_used(u64 record) const noexcept {
    const auto i = static_cast<usize>(record / 8);
    return i < record_bits_.size() && (record_bits_[i] & (1U << (record % 8))) != 0;
}

/// Changes bit n of the bitmap of $MFT.
void NtfsEditor::set_record_used(u64 record, bool on) {
    u8& byte = record_bits_[static_cast<usize>(record / 8)];
    const auto bit = static_cast<u8>(1U << (record % 8));
    byte = on ? static_cast<u8>(byte | bit) : static_cast<u8>(byte & ~bit);
    record_bits_dirty_ = true;
}

/// Takes the first record that the bitmap and the record flags give as free.
Result<u64> NtfsEditor::new_record() {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const u64 limit = std::min<u64>(mft_.count(), u64{record_bits_.size()} * 8);
        for (u64 n = kFirstUserRecord; n < limit; ++n) {
            if (!record_used(n) && !mft_.in_use(n)) {
                return n;
            }
        }
        if (auto r = grow_mft(); !r.ok()) {
            return r.error();
        }
    }
    return fail(ErrorCode::io, "The NTFS $MFT has no free record");
}

/// Takes clusters after the last run of $MFT (or other free clusters), writes empty records there and changes the
/// runs and the sizes of $MFT and of its bitmap in record 0.
Result<void> NtfsEditor::grow_mft() {
    const u64 rb = g_.record_bytes;
    const u64 cb = g_.cluster_bytes;
    const u64 old_count = mft_.count();
    const u64 new_count = old_count + kGrowRecords;
    const u64 need = (new_count * rb + cb - 1) / cb;
    auto runs = mft_.runs();
    const u64 have = clusters_of(runs);
    if (need > have) {
        const u64 more = need - have;
        const NtfsRun& last = runs.back();
        std::vector<NtfsRun> got;
        bool after = last.lcn + last.length + more <= g_.clusters;
        for (u64 c = last.lcn + last.length; after && c < last.lcn + last.length + more; ++c) {
            after = !used(c);
        }
        if (after) {
            got.push_back({0, last.lcn + last.length, more, false});
            for (u64 c = got[0].lcn; c < got[0].lcn + more; ++c) {
                set_used(c, true);
            }
        } else {
            auto taken = allocate(more);
            if (!taken.ok()) {
                return taken.error();
            }
            got = std::move(taken).value();
        }
        append_runs(runs, got);
        if (auto r = mft_.put_runs(NtfsMft::kRecordMft, NtfsMft::kData, {}, runs); !r.ok()) {
            release(got);
            return r;
        }
    }
    mft_.put_sizes(NtfsMft::kRecordMft, NtfsMft::kData, {}, runs, clusters_of(runs) * cb, new_count * rb);
    mft_.set_runs(runs);
    mft_.grow(kGrowRecords);
    for (u64 n = old_count; n < new_count; ++n) {
        auto bytes = nb::Record(static_cast<u32>(rb), n, 0).finish();
        if (auto r = apply_ntfs_fixups(bytes, "FILE"); !r.ok()) {
            return r;
        }
        auto rec = mft_.record(n);
        std::copy(bytes.begin(), bytes.end(), rec.begin());
        mft_.mark(n);
    }
    // The bitmap of $MFT keeps whole 8-byte words.
    const u64 bits_bytes = (new_count + 63) / 64 * 8;
    if (bits_bytes > record_bits_.size()) {
        record_bits_.resize(static_cast<usize>(bits_bytes), 0);
        auto r0 = mft_.record(NtfsMft::kRecordMft);
        if (mft_bits_) {
            if (bits_bytes > mft_bits_->allocated) {
                auto more = allocate(1);
                if (!more.ok()) {
                    return more.error();
                }
                append_runs(mft_bits_->runs, more.value());
                if (auto r = mft_.put_runs(NtfsMft::kRecordMft, NtfsMft::kBitmap, {}, mft_bits_->runs); !r.ok()) {
                    return r;
                }
                mft_bits_->allocated = clusters_of(mft_bits_->runs) * cb;
            }
            mft_bits_->size = bits_bytes;
            mft_.put_sizes(NtfsMft::kRecordMft, NtfsMft::kBitmap, {}, mft_bits_->runs, mft_bits_->allocated,
                           bits_bytes);
        } else {
            const usize at = NtfsMft::find(r0, NtfsMft::kBitmap, {});
            NtfsMft::remove_attribute(r0, at);
            if (auto r = NtfsMft::insert_attribute(r0, nb::resident_attribute(nb::kBitmap, {}, record_bits_, false, 0));
                !r.ok()) {
                return r;
            }
            mft_.mark(NtfsMft::kRecordMft);
        }
    }
    record_bits_dirty_ = true;
    return {};
}

/// Maps each unit through the table.
std::u16string NtfsEditor::upcase(std::u16string_view name) const {
    std::u16string out(name);
    for (auto& c : out) {
        c = static_cast<char16_t>(upcase_[static_cast<u16>(c)]);
    }
    return out;
}

/// Collects the keys of the folder once, then tries the tails until one is free.
std::u16string NtfsEditor::dos_name_for(const std::vector<Name>& entries, std::u16string_view name) const {
    if (!nb::needs_dos_name(name, upcase(name))) {
        return {};
    }
    std::unordered_set<std::u16string> taken;
    taken.reserve(entries.size());
    for (const auto& e : entries) {
        taken.insert(e.key);
    }
    u32 first_tail = 1;
    return nb::make_dos_name(name, first_tail, [&taken](const std::u16string& c) { return taken.contains(c); });
}

/// Reads the name, the name space and the folder flag of the $FILE_NAME key.
NtfsEditor::Name NtfsEditor::make_name(u64 record, std::span<const u8> file_name) const {
    Name n;
    n.entry = nb::name_entry(record, file_name).bytes;
    n.record = record & 0x0000FFFFFFFFFFFFULL;
    const usize length = file_name.size() >= 0x42 ? file_name[0x40] : 0;
    n.space = file_name.size() >= 0x42 ? file_name[0x41] : 0;
    for (usize i = 0; i < length && 0x42 + i * 2 + 1 < file_name.size(); ++i) {
        n.name += static_cast<char16_t>(le16(file_name.data() + 0x42 + i * 2));
    }
    n.key = upcase(n.name);
    n.folder = file_name.size() >= 0x3C && (le32(file_name.data() + 0x38) & nb::kDirectoryFlag) != 0;
    return n;
}

/// Reads the entries of the root node and of each INDX block that the $BITMAP marks, then sorts them.
Result<const std::vector<NtfsEditor::Name>*> NtfsEditor::names(u64 folder) const {
    if (const auto* kept = listings_.find(static_cast<u32>(folder)); kept != nullptr) {
        return kept;
    }
    auto& self = const_cast<NtfsEditor&>(*this);  // NOLINT(cppcoreguidelines-pro-type-const-cast): reads only.
    if (!self.mft_.in_use(folder)) {
        return fail(ErrorCode::not_found, "The NTFS folder record is not in use");
    }
    auto r = self.mft_.record(folder);
    std::vector<Name> out;
    const auto take_entries = [&](const u8* header, usize limit) -> Result<void> {
        usize at = le32(header);
        const usize end = std::min<usize>(le32(header + 4), limit);
        while (at + 0x10 <= end) {
            const u8* e = header + at;
            const usize length = le16(e + 8);
            const usize key = le16(e + 10);
            const u16 flags = le16(e + 12);
            if (length < 0x10 || at + length > end) {
                return fail(ErrorCode::parse, "An NTFS index entry is damaged");
            }
            if ((flags & 2U) != 0) {
                break;
            }
            if (0x10 + key > length) {
                return fail(ErrorCode::parse, "An NTFS index entry is damaged");
            }
            out.push_back(make_name(le64(e), std::span<const u8>(e + 0x10, key)));
            at += length;
        }
        return {};
    };
    const usize root = NtfsMft::find(r, NtfsMft::kIndexRoot, kI30);
    if (root == 0 || r[root + 8] != 0) {
        return fail(ErrorCode::parse, "The NTFS folder has no $I30 index root");
    }
    const auto root_value = value_of(r, root);
    if (root_value.size() < 0x20) {
        return fail(ErrorCode::parse, "The NTFS index root is damaged");
    }
    if (auto t = take_entries(root_value.data() + 0x10, root_value.size() - 0x10); !t.ok()) {
        return t.error();
    }
    const usize alloc = NtfsMft::find(r, NtfsMft::kIndexAllocation, kI30);
    if (alloc != 0 && r[alloc + 8] != 0) {
        auto runs = self.mft_.runs_of(r, alloc);
        if (!runs.ok()) {
            return runs.error();
        }
        const u64 blocks = le64(r.data() + alloc + 0x30) / kIndexBytes;
        std::vector<u8> bits;
        if (const usize bm = NtfsMft::find(r, NtfsMft::kBitmap, kI30); bm != 0 && r[bm + 8] == 0) {
            const auto v = value_of(r, bm);
            bits.assign(v.begin(), v.end());
        } else if (bm != 0) {
            auto bm_runs = self.mft_.runs_of(r, bm);
            if (!bm_runs.ok()) {
                return bm_runs.error();
            }
            bits.resize(static_cast<usize>(le64(r.data() + bm + 0x30)));
            if (auto rd = self.mft_.stream_io(bm_runs.value(), 0, bits, false); !rd.ok()) {
                return rd.error();
            }
        }
        std::vector<u8> block(kIndexBytes);
        for (u64 b = 0; b < blocks && b / 8 < bits.size(); ++b) {
            if ((bits[static_cast<usize>(b / 8)] & (1U << (b % 8))) == 0) {
                continue;
            }
            if (auto rd = self.mft_.stream_io(runs.value(), b * kIndexBytes, block, false); !rd.ok()) {
                return rd.error();
            }
            if (auto fx = apply_ntfs_fixups(block, "INDX"); !fx.ok()) {
                return fx.error();
            }
            if (auto t = take_entries(block.data() + 0x18, kIndexBytes - 0x18); !t.ok()) {
                return t.error();
            }
        }
    }
    std::sort(out.begin(), out.end(), name_less);
    return &listings_.store(static_cast<u32>(folder), std::move(out));
}

/// Walks the folders of the path from the root folder.
Result<std::pair<u64, std::string>> NtfsEditor::parent_of(std::string_view path) const {
    const auto parts = path_names(path);
    if (parts.empty()) {
        return fail(ErrorCode::invalid_argument, "The path names the root folder");
    }
    u64 folder = NtfsMft::kRecordRoot;
    for (usize i = 0; i + 1 < parts.size(); ++i) {
        auto found = lookup(folder, parts[i]);
        if (!found.ok()) {
            return fail(ErrorCode::not_found, "The folder " + parts[i] + " is not on the disk");
        }
        if (!found.value().folder) {
            return fail(ErrorCode::not_found, parts[i] + " is a file, not a folder");
        }
        folder = found.value().record;
    }
    return std::pair<u64, std::string>{folder, parts.back()};
}

/// Compares the names in upper case. A Win32 name comes before the DOS name of the same record.
Result<NtfsEditor::Name> NtfsEditor::lookup(u64 folder, std::string_view name) const {
    auto list = names(folder);
    if (!list.ok()) {
        return list.error();
    }
    const std::u16string want = upcase(udf::utf8_to_utf16(name));
    for (const auto& n : *list.value()) {
        if (n.key == want) {
            return n;
        }
    }
    return fail(ErrorCode::not_found, std::string(name) + " is not on the disk");
}

/// Builds the tree with the space that the record has, takes more INDX clusters when it needs them, writes the
/// blocks that changed, and puts the new $INDEX_ROOT, $INDEX_ALLOCATION and $BITMAP in the record.
Result<void> NtfsEditor::write_index(u64 folder, std::vector<Name> list) {
    listings_.drop(static_cast<u32>(folder));
    const u64 cb = g_.cluster_bytes;
    const u64 vpb = kIndexBytes / cb;
    auto r = mft_.record(folder);
    // The record without its index attributes.
    std::vector<u8> base(r.begin(), r.end());
    Stream alloc;
    if (const usize at = NtfsMft::find(base, NtfsMft::kIndexAllocation, kI30); at != 0 && base[at + 8] != 0) {
        auto runs = mft_.runs_of(base, at);
        if (!runs.ok()) {
            return runs.error();
        }
        alloc = Stream{std::move(runs).value(), le64(base.data() + at + 0x30), le64(base.data() + at + 0x28)};
    }
    for (const u32 type : {NtfsMft::kIndexRoot, NtfsMft::kIndexAllocation, NtfsMft::kBitmap}) {
        if (const usize at = NtfsMft::find(base, type, kI30); at != 0) {
            NtfsMft::remove_attribute(base, at);
        }
    }
    const usize used = le32(base.data() + 0x18);
    const usize rb = base.size();
    std::vector<nb::IndexEntry> entries;
    entries.reserve(list.size());
    for (const auto& n : list) {
        entries.push_back(nb::IndexEntry{n.entry, -1});
    }
    nb::IndexNode root{entries, -1};
    std::vector<nb::IndexNode> blocks;
    const usize root_attribute = 0x40;  // The attribute header with "$I30" and the $INDEX_ROOT header.
    const bool small = used + root_attribute + root.bytes() <= rb;
    // A large index: the root gets the space that $INDEX_ALLOCATION and $BITMAP leave. Their sizes depend on the
    // runs that the blocks take, so the tree is built again when the first guess was too small.
    usize extra = 0x48 + 24 + 0x20 + 8;
    for (int pass = 0; !small; ++pass) {
        if (used + root_attribute + extra + 0x28 > rb || pass == 4) {
            return fail(ErrorCode::io, "The NTFS folder record has no room for a large index");
        }
        blocks.clear();
        root = nb::build_tree(entries, rb - used - root_attribute - extra, blocks);
        const u64 capacity = alloc.allocated / kIndexBytes;
        if (blocks.size() > capacity) {
            // The allocation doubles, so that a growing folder gets few runs.
            const u64 want = std::max<u64>(blocks.size(), std::max<u64>(capacity * 2, 4));
            auto got = allocate((want - capacity) * kIndexBytes / cb);
            if (!got.ok()) {
                got = allocate((blocks.size() - capacity) * kIndexBytes / cb);
            }
            if (!got.ok()) {
                return got.error();
            }
            append_runs(alloc.runs, got.value());
            alloc.allocated = clusters_of(alloc.runs) * cb;
            alloc.size = alloc.allocated;
        }
        const usize ia = nb::align8(0x48 + encode_ntfs_runs(specs_of(alloc.runs)).size());
        const usize bm = 0x20 + static_cast<usize>((alloc.allocated / kIndexBytes + 63) / 64 * 8);
        if (used + root_attribute + root.bytes() + ia + bm <= rb) {
            break;
        }
        extra = ia + bm;
    }
    if (small && !alloc.runs.empty()) {
        release(alloc.runs);
        alloc = Stream{};
        forget_blocks(folder);
    }
    for (usize b = 0; b < blocks.size(); ++b) {
        auto block = nb::index_block(blocks[b], b * vpb, vpb);
        auto& last = written_blocks_[{folder, b}];
        if (last == block) {
            continue;
        }
        if (auto w = mft_.stream_io(alloc.runs, b * kIndexBytes, block, true); !w.ok()) {
            return w;
        }
        last = std::move(block);
    }
    const bool large = !alloc.runs.empty();
    const auto root_value =
        nb::index_root(nb::kFileName, nb::kCollateFileName, root, !blocks.empty(), vpb, static_cast<u32>(cb));
    if (auto a = NtfsMft::insert_attribute(base, nb::resident_attribute(nb::kIndexRoot, kI30, root_value, false, 0));
        !a.ok()) {
        return a;
    }
    if (large) {
        const auto spec = specs_of(alloc.runs);
        if (auto a = NtfsMft::insert_attribute(
                base, nb::non_resident_attribute(nb::kIndexAllocation, kI30, spec, alloc.size, alloc.size, cb, 0));
            !a.ok()) {
            return a;
        }
        std::vector<u8> bits(static_cast<usize>((alloc.allocated / kIndexBytes + 63) / 64 * 8), 0);
        for (usize b = 0; b < blocks.size(); ++b) {
            bits[b / 8] = static_cast<u8>(bits[b / 8] | (1U << (b % 8)));
        }
        if (auto a = NtfsMft::insert_attribute(base, nb::resident_attribute(nb::kBitmap, kI30, bits, false, 0));
            !a.ok()) {
            return a;
        }
    }
    std::copy(base.begin(), base.end(), r.begin());
    mft_.mark(folder);
    // The sorted list is the new content of the folder: the next change does not read the blocks again.
    listings_.store(static_cast<u32>(folder), std::move(list));
    return {};
}

/// Builds the record with $STANDARD_INFORMATION (with the security id of the folder), $FILE_NAME and $DATA or an
/// empty $I30 index, then adds the entry to the folder.
Result<void> NtfsEditor::add_record(u64 folder, const std::u16string& name, bool is_folder, const DateTime& modified,
                                    const std::vector<NtfsRun>& runs, u64 size, std::span<const u8> resident_data) {
    auto list = names(folder);
    if (!list.ok()) {
        return list.error();
    }
    std::vector<Name> entries = *list.value();
    auto number = new_record();
    if (!number.ok()) {
        return number.error();
    }
    const u64 n = number.value();
    const u64 cb = g_.cluster_bytes;
    const u64 time = nb::nt_time(modified, now_utc());
    u32 security = nb::kSecurityId;
    auto parent_record = mft_.record(folder);
    if (const usize si = NtfsMft::find(parent_record, nb::kStandardInformation, {}); si != 0) {
        const auto v = value_of(parent_record, si);
        if (v.size() >= 0x48) {
            security = le32(v.data() + 0x34);
        }
    }
    const bool resident = !is_folder && runs.empty();
    const u64 allocated = is_folder ? 0 : resident ? nb::round_up(size, 8) : clusters_of(runs) * cb;
    const u32 flags = is_folder ? nb::kDirectoryFlag : nb::kArchive;
    // A long name that is not a valid 8.3 name also gets a DOS name, as Windows makes it: chkdsk reports a missing one.
    const std::u16string dos = dos_name_for(entries, name);
    const u8 space = nb::needs_dos_name(name, upcase(name)) ? 1 : 3;
    const auto fn = nb::file_name(reference_of(folder), time, allocated, size, flags, name, space);
    const auto dos_fn =
        dos.empty() ? std::vector<u8>{} : nb::file_name(reference_of(folder), time, allocated, size, flags, dos, 2);
    // A reused record keeps its sequence number, which the delete made larger.
    auto old = mft_.record(n);
    const u16 seq =
        std::memcmp(old.data(), "FILE", 4) == 0 && le16(old.data() + 0x10) != 0 ? le16(old.data() + 0x10) : u16{1};
    nb::Record rec(static_cast<u32>(g_.record_bytes), n, is_folder ? nb::kInUse | nb::kDirectoryRecord : nb::kInUse);
    rec.set_sequence(seq);
    bool ok = rec.resident(nb::kStandardInformation, {},
                           nb::standard_information(time, is_folder ? 0 : nb::kArchive, security))
                  .ok() &&
              rec.resident(nb::kFileName, {}, fn, true).ok();
    if (ok && !dos_fn.empty()) {
        ok = rec.resident(nb::kFileName, {}, dos_fn, true).ok();
        rec.set_links(2);
    }
    if (ok && is_folder) {
        ok = rec.resident(nb::kIndexRoot, kI30,
                          nb::index_root(nb::kFileName, nb::kCollateFileName, nb::IndexNode{}, false, kIndexBytes / cb,
                                         static_cast<u32>(cb)))
                 .ok();
    } else if (ok && resident) {
        ok = rec.resident(nb::kData, {}, resident_data).ok();
    } else if (ok) {
        ok = rec.non_resident(nb::kData, {}, specs_of(runs), size, size, cb).ok();
    }
    if (!ok) {
        return fail(ErrorCode::io, "The NTFS file record has no room for the file");
    }
    auto bytes = rec.finish();
    if (auto fx = apply_ntfs_fixups(bytes, "FILE"); !fx.ok()) {
        return fx;
    }
    std::copy(bytes.begin(), bytes.end(), old.begin());
    mft_.set_in_use(n, true);
    mft_.mark(n);
    set_record_used(n, true);
    insert_sorted(entries, make_name(nb::reference(n, seq), fn));
    if (!dos_fn.empty()) {
        insert_sorted(entries, make_name(nb::reference(n, seq), dos_fn));
    }
    if (auto w = write_index(folder, std::move(entries)); !w.ok()) {
        // The record goes back to free.
        put_le16(old.data() + 0x16, static_cast<u16>(le16(old.data() + 0x16) & ~kRecordInUse));
        mft_.set_in_use(n, false);
        set_record_used(n, false);
        return w;
    }
    listings_.drop(static_cast<u32>(n));
    return {};
}

/// Frees the clusters of each non-resident attribute of the record and of its extension records (from its attribute
/// list), clears their in-use flags, gives them the next sequence number and clears their bits.
Result<void> NtfsEditor::free_record(u64 record) {
    std::set<u64> records{record};
    auto base = mft_.record(record);
    if (const usize list = NtfsMft::find(base, NtfsMft::kAttributeList, {}); list != 0) {
        std::vector<u8> value;
        if (base[list + 8] == 0) {
            const auto v = value_of(base, list);
            value.assign(v.begin(), v.end());
        } else {
            auto runs = mft_.runs_of(base, list);
            if (!runs.ok()) {
                return runs.error();
            }
            value.resize(static_cast<usize>(le64(base.data() + list + 0x30)));
            if (auto rd = mft_.stream_io(runs.value(), 0, value, false); !rd.ok()) {
                return rd.error();
            }
            release(runs.value());
        }
        for (usize at = 0; at + 0x1A <= value.size();) {
            const usize length = le16(value.data() + at + 4);
            if (length < 0x1A) {
                break;
            }
            const u64 ext = le64(value.data() + at + 0x10) & 0x0000FFFFFFFFFFFFULL;
            if (ext < mft_.count() && mft_.in_use(ext)) {
                records.insert(ext);
            }
            at += length;
        }
    }
    for (const u64 n : records) {
        auto r = mft_.record(n);
        usize at = le16(r.data() + 0x14);
        const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
        while (at + 16 <= used) {
            const u32 type = le32(r.data() + at);
            const u32 length = le32(r.data() + at + 4);
            if (type == NtfsMft::kEnd || length < 16 || at + length > used) {
                break;
            }
            if (r[at + 8] != 0 && type != NtfsMft::kAttributeList) {
                auto runs = mft_.runs_of(r, at);
                if (!runs.ok()) {
                    return runs.error();
                }
                release(runs.value());
            }
            at += length;
        }
        put_le16(r.data() + 0x16, static_cast<u16>(le16(r.data() + 0x16) & ~kRecordInUse));
        const auto next = static_cast<u16>(le16(r.data() + 0x10) + 1);
        put_le16(r.data() + 0x10, next == 0 ? u16{1} : next);
        mft_.set_in_use(n, false);
        mft_.mark(n);
        set_record_used(n, false);
        listings_.drop(static_cast<u32>(n));
        forget_blocks(n);
    }
    return {};
}

/// Erases the kept INDX blocks of the folder.
void NtfsEditor::forget_blocks(u64 folder) {
    written_blocks_.erase(written_blocks_.lower_bound({folder, 0}), written_blocks_.lower_bound({folder + 1, 0}));
}

/// Fills $LogFile once, then flushes the drive.
Result<void> NtfsEditor::begin_change() {
    if (log_reset_) {
        return {};
    }
    if (auto r = mft_.reset_log(); !r.ok()) {
        return r;
    }
    log_reset_ = true;
    return drive_.flush();
}

/// Checks the name, takes the clusters, writes the data, then the record and the entry.
Result<void> NtfsEditor::add_file(std::string_view path, u64 size, const FileDataReader& read,
                                  const AddFileOptions& options) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    const auto& [folder, name] = parent.value();
    const std::u16string utf16 = udf::utf8_to_utf16(name);
    if (bad_windows_name(name) || utf16.size() > 255 || (folder == NtfsMft::kRecordRoot && utf16[0] == u'$')) {
        return fail(ErrorCode::invalid_argument, "The name " + name + " is not valid on NTFS");
    }
    if (auto r = begin_change(); !r.ok()) {
        return r;
    }
    if (auto old = lookup(folder, name); old.ok()) {
        if (!options.replace || old.value().folder) {
            return fail(ErrorCode::conflict, name + " is on the disk already");
        }
        if (auto r = remove_now(path); !r.ok()) {
            return r;
        }
    }
    const u64 cb = g_.cluster_bytes;
    // A small file stays in its record, as Windows keeps it: the record must also hold the header, the
    // $STANDARD_INFORMATION, the $FILE_NAME with the name and the $DATA header.
    const u64 name_attribute = nb::align8(0x18 + 0x42 + utf16.size() * 2);
    // A long name also has a DOS name: its $FILE_NAME has at most 12 characters.
    const u64 dos_attribute = nb::dos_name(utf16) ? 0 : nb::align8(0x18 + 0x42 + 12 * 2);
    const u64 fixed = 0x38 + 0x60 + name_attribute + dos_attribute + 0x18 + 16;
    const bool resident =
        fixed < g_.record_bytes && size <= std::min<u64>(g_.record_bytes - fixed, g_.record_bytes / 2);
    std::vector<u8> data;
    std::vector<NtfsRun> runs;
    if (resident) {
        data.resize(static_cast<usize>(size));
        if (size > 0) {
            if (auto r = read(0, data); !r.ok()) {
                return r;
            }
        }
        if (options.progress) {
            options.progress(1.0);
        }
    } else {
        auto got = allocate((size + cb - 1) / cb);
        if (!got.ok()) {
            return got.error();
        }
        runs = std::move(got).value();
        std::vector<u32> clusters;
        clusters.reserve(static_cast<usize>(clusters_of(runs)));
        for (const auto& run : runs) {
            for (u64 c = 0; c < run.length; ++c) {
                clusters.push_back(static_cast<u32>(run.lcn + c));
            }
        }
        if (auto w = write_runs(clusters, cb, size, read, options); !w.ok()) {
            release(runs);
            (void)flush();
            return w;
        }
    }
    if (auto r = add_record(folder, utf16, false, options.modified, runs, size, data); !r.ok()) {
        release(runs);
        (void)flush();
        return r;
    }
    return flush();
}

/// Makes each missing folder of the path (or only the last one).
Result<void> NtfsEditor::make_folder(std::string_view path, const DateTime& modified, bool parents) {
    const auto parts = path_names(path);
    u64 folder = NtfsMft::kRecordRoot;
    for (usize i = 0; i < parts.size(); ++i) {
        auto found = lookup(folder, parts[i]);
        if (found.ok()) {
            if (!found.value().folder) {
                return fail(ErrorCode::conflict, parts[i] + " is a file, not a folder");
            }
            folder = found.value().record;
            continue;
        }
        if (i + 1 < parts.size() && !parents) {
            return fail(ErrorCode::not_found, "The folder " + parts[i] + " is not on the disk");
        }
        const std::u16string utf16 = udf::utf8_to_utf16(parts[i]);
        if (bad_windows_name(parts[i]) || utf16.size() > 255 || (folder == NtfsMft::kRecordRoot && utf16[0] == u'$')) {
            return fail(ErrorCode::invalid_argument, "The name " + parts[i] + " is not valid on NTFS");
        }
        if (auto r = begin_change(); !r.ok()) {
            return r;
        }
        if (auto r = add_record(folder, utf16, true, modified, {}, 0, {}); !r.ok()) {
            (void)flush();
            return r;
        }
        auto made = lookup(folder, parts[i]);
        if (!made.ok()) {
            return made.error();
        }
        folder = made.value().record;
    }
    return flush();
}

/// Deletes the path, then writes the changes.
Result<void> NtfsEditor::remove(std::string_view path) {
    if (auto r = begin_change(); !r.ok()) {
        return r;
    }
    auto removed = remove_now(path);
    auto flushed = flush();
    return removed.ok() ? flushed : removed;
}

/// Deletes the files and folders inside a folder first, then the record, then the entries of the folder.
Result<void> NtfsEditor::remove_now(std::string_view path) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    const u64 folder = parent.value().first;
    auto found = lookup(folder, parent.value().second);
    if (!found.ok()) {
        return found.error();
    }
    const Name f = std::move(found).value();
    if (f.record < kFirstUserRecord) {
        return fail(ErrorCode::invalid_argument, "Dub does not delete the NTFS system files");
    }
    // A file with a name in another folder (a hard link) keeps its record: Dub does not change it.
    auto rec = mft_.record(f.record);
    for (usize at = le16(rec.data() + 0x14); at + 16 <= le32(rec.data() + 0x18);) {
        const u32 type = le32(rec.data() + at);
        const u32 length = le32(rec.data() + at + 4);
        if (type == NtfsMft::kEnd || length < 16) {
            break;
        }
        if (type == nb::kFileName && rec[at + 8] == 0) {
            const auto v = value_of(rec, at);
            if (v.size() >= 8 && (le64(v.data()) & 0x0000FFFFFFFFFFFFULL) != folder) {
                return fail(ErrorCode::unsupported, "The file has names in other folders (hard links)");
            }
        }
        at += length;
    }
    if (f.folder) {
        auto inside = names(f.record);
        if (!inside.ok()) {
            return inside.error();
        }
        const std::vector<Name> children = *inside.value();
        for (const auto& child : children) {
            if (child.space == 2) {
                continue;  // The DOS name of a file that has its Win32 name in the list too.
            }
            if (auto r = remove_now(child_path(path, utf8_of(child.name))); !r.ok()) {
                return r;
            }
        }
    }
    if (auto r = free_record(f.record); !r.ok()) {
        return r;
    }
    auto list = names(folder);
    if (!list.ok()) {
        return list.error();
    }
    std::vector<Name> rest;
    for (const auto& n : *list.value()) {
        if (n.record != f.record) {
            rest.push_back(n);
        }
    }
    return write_index(folder, std::move(rest));
}

/// Writes a new $FILE_NAME with the dates, the sizes and the flags of the old one, then the entries of the folder.
Result<void> NtfsEditor::rename(std::string_view path, std::string_view new_name) {
    auto parent = parent_of(path);
    if (!parent.ok()) {
        return parent.error();
    }
    const u64 folder = parent.value().first;
    auto found = lookup(folder, parent.value().second);
    if (!found.ok()) {
        return found.error();
    }
    const std::u16string utf16 = udf::utf8_to_utf16(new_name);
    if (bad_windows_name(new_name) || utf16.size() > 255 || (folder == NtfsMft::kRecordRoot && utf16[0] == u'$')) {
        return fail(ErrorCode::invalid_argument, "The name " + std::string(new_name) + " is not valid on NTFS");
    }
    const u64 n = found.value().record;
    if (n < kFirstUserRecord) {
        return fail(ErrorCode::invalid_argument, "Dub does not rename the NTFS system files");
    }
    if (auto other = lookup(folder, new_name); other.ok() && other.value().record != n) {
        return fail(ErrorCode::conflict, std::string(new_name) + " is on the disk already");
    }
    if (auto r = begin_change(); !r.ok()) {
        return r;
    }
    auto rec = mft_.record(n);
    std::vector<u8> old_value;
    while (true) {
        const usize at = NtfsMft::find(rec, nb::kFileName, {});
        if (at == 0) {
            break;
        }
        const auto v = value_of(rec, at);
        if (v.size() < 0x42 || (le64(v.data()) & 0x0000FFFFFFFFFFFFULL) != folder) {
            return fail(ErrorCode::unsupported, "The file has names in other folders (hard links)");
        }
        if (old_value.empty() || v[0x41] != 2) {
            old_value.assign(v.begin(), v.begin() + 0x40);
        }
        NtfsMft::remove_attribute(rec, at);
    }
    if (old_value.empty()) {
        return fail(ErrorCode::parse, "The NTFS record has no $FILE_NAME");
    }
    auto list = names(folder);
    if (!list.ok()) {
        return list.error();
    }
    std::vector<Name> entries;
    for (const auto& e : *list.value()) {
        if (e.record != n) {
            entries.push_back(e);
        }
    }
    /// Gives the $FILE_NAME value with the dates and sizes of the old one, and the name and its name space.
    const auto value_with = [&old_value](std::u16string_view name, u8 space) {
        std::vector<u8> fn = old_value;
        fn.push_back(static_cast<u8>(name.size()));
        fn.push_back(space);
        for (const char16_t c : name) {
            fn.push_back(static_cast<u8>(c & 0xFFU));
            fn.push_back(static_cast<u8>(c >> 8U));
        }
        return fn;
    };
    const std::u16string dos = dos_name_for(entries, utf16);
    const auto fn = value_with(utf16, nb::needs_dos_name(utf16, upcase(utf16)) ? 1 : 3);
    if (auto a = NtfsMft::insert_attribute(rec, nb::resident_attribute(nb::kFileName, {}, fn, true, 0)); !a.ok()) {
        return a;
    }
    insert_sorted(entries, make_name(reference_of(n), fn));
    if (!dos.empty()) {
        const auto dos_fn = value_with(dos, 2);
        if (auto a = NtfsMft::insert_attribute(rec, nb::resident_attribute(nb::kFileName, {}, dos_fn, true, 0));
            !a.ok()) {
            return a;
        }
        insert_sorted(entries, make_name(reference_of(n), dos_fn));
    }
    put_le16(rec.data() + 0x12, dos.empty() ? 1 : 2);
    mft_.mark(n);
    if (auto w = write_index(folder, std::move(entries)); !w.ok()) {
        return w;
    }
    return flush();
}

/// Writes the changed sectors of $Bitmap, the bitmap of $MFT, then the records and $MFTMirr.
Result<void> NtfsEditor::flush() {
    const u64 sb = g_.bps;
    for (const usize s : bitmap_dirty_.take()) {
        const auto part = std::span<u8>(bitmap_).subspan(static_cast<usize>(s * sb), static_cast<usize>(sb));
        const u64 at = u64{s} * sb;
        const u64 n = std::min<u64>(sb, bitmap_stream_.size > at ? bitmap_stream_.size - at : 0);
        if (n == 0) {
            continue;
        }
        if (auto w = mft_.stream_io(bitmap_stream_.runs, at, part.first(static_cast<usize>(n)), true); !w.ok()) {
            return w;
        }
    }
    if (record_bits_dirty_) {
        if (mft_bits_) {
            if (auto w = mft_.stream_io(mft_bits_->runs, 0, record_bits_, true); !w.ok()) {
                return w;
            }
        } else {
            auto r0 = mft_.record(NtfsMft::kRecordMft);
            const usize at = NtfsMft::find(r0, NtfsMft::kBitmap, {});
            auto v = value_of(r0, at);
            std::copy_n(record_bits_.begin(), std::min(v.size(), record_bits_.size()), v.begin());
            mft_.mark(NtfsMft::kRecordMft);
        }
        record_bits_dirty_ = false;
    }
    if (auto w = mft_.write_records(mirror_runs_); !w.ok()) {
        return w;
    }
    if (written_blocks_.size() > 4096) {
        written_blocks_.clear();
    }
    return drive_.flush();
}

}  // namespace dc::fs::detail
