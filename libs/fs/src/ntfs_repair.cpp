// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The repair mode of the NTFS checker, from public documentation of the NTFS 3.1 on-disk format: the edits of the MFT
// records and their attributes, the clusters, the attribute lists, the system files, and the end of a pass (the lists,
// the bitmaps, $LogFile, the dirty flag and $MFTMirr). ntfs_repair_index.cpp has the indexes and the lost files.

#include "le_bytes.hpp"
#include "ntfs_blocks.hpp"
#include "ntfs_build.hpp"
#include "ntfs_checker.hpp"
#include "ntfs_records.hpp"
#include "report_text.hpp"

#include <deckcast/fs/ntfs.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <tuple>

namespace dc::fs::detail {

using namespace ntfs_check;
namespace build = ntfs_detail;

namespace {

/// The most runs that allocate() gives for one stream: the run list must fit in a record.
constexpr usize kMaxNewRuns = 24;
/// The bytes of a new $LogFile.
constexpr u64 kNewLogBytes = u64{2} << 20U;
/// The records that one growth of $MFT adds.
constexpr u64 kGrowRecords = 16;
/// The bytes of a fixed part of an attribute list entry: the name follows.
constexpr usize kListEntry = 26;
/// The largest value of an attribute list that stays in the base record.
constexpr usize kMaxResidentList = 480;

/// Calls the function for the offset of each attribute of a record, until it gives false.
template <typename F>
void each_attribute(std::span<const u8> r, const F& f) {
    const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
    for (usize at = le16(r.data() + 0x14); at + 24 <= used;) {
        const usize length = le32(r.data() + at + 4);
        if (le32(r.data() + at) == kAttrEnd || length < 24 || length > used - at || !f(at)) {
            return;
        }
        at += length;
    }
}

/// Gives the value of the resident attribute at an offset, or an empty span when it is outside the attribute.
std::span<u8> resident_value(std::span<u8> r, usize at) {
    const usize length = le32(r.data() + at + 4);
    const usize offset = le16(r.data() + at + 20);
    const usize bytes = le32(r.data() + at + 16);
    return r[at + 8] == 0 && offset <= length && bytes <= length - offset ? r.subspan(at + offset, bytes)
                                                                          : std::span<u8>{};
}

/// Tells if two files own a cluster range: the range is shared when it meets a range of the list.
bool meets(const std::vector<LedgerExtent>& ranges, u64 first, u64 count) {
    return std::any_of(ranges.begin(), ranges.end(),
                       [&](const LedgerExtent& e) { return e.first < first + count && first < e.first + e.count; });
}

/// Tells how a file gives its shared clusters up: 0 for a file whose clusters can move, 1 for a system file that the
/// repair writes again at another place, and 2 for a file whose clusters must stay.
int place_rank(u64 owner) noexcept {
    if (owner == kRecordMft || owner == kRecordBoot || owner == kRecordBadClus || owner == ~u64{0}) {
        return 2;
    }
    return owner == kRecordMirror || owner == kRecordLog || owner == kRecordBitmap ? 1 : 0;
}

}  // namespace

/// Makes the checker; repair_volume() turns on its repair mode.
std::unique_ptr<VolumeChecker> make_ntfs_checker(BlockSource& source, const CheckOptions& options) {
    return std::make_unique<NtfsChecker>(source, options);
}

// The records.

/// Reads the record through the runs of $MFT.
Result<std::vector<u8>> NtfsChecker::raw_record(u64 n) {
    std::vector<u8> r(static_cast<usize>(record_bytes_));
    NtfsStream mft;
    mft.size = (mft_runs_.back().vcn + mft_runs_.back().length) * cluster_bytes_;
    mft.initialized = mft.size;
    mft.runs = mft_runs_;
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    auto got = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), mft, n * record_bytes_, r, unit, cache);
    if (!got.ok()) {
        return got.error();
    }
    if (got.value() != r.size()) {
        return fail(ErrorCode::not_found, "The MFT has no record " + std::to_string(n));
    }
    return r;
}

/// First gives the record its own signature, update sequence array and header again; when its attributes are not valid
/// then, the record becomes free. A system file cannot become free: check_system_files() makes it again.
bool NtfsChecker::rescue_record(u64 n, std::span<u8> out) {
    auto raw = raw_record(n);
    if (!raw.ok()) {
        unresolved_ = true;
        return false;
    }
    auto& r = raw.value();
    const usize count = r.size() / kNtfsStride + 1;
    std::memcpy(r.data(), "FILE", 4);
    if (const usize usa = le16(r.data() + 4); usa != 0x2A && usa != 0x30) {
        put_le16(r.data() + 4, 0x30);
    }
    const usize usa = le16(r.data() + 4);
    put_le16(r.data() + 6, static_cast<u32>(count));
    for (usize i = 1; i < count; ++i) {
        std::copy_n(r.data() + usa + 2 * i, 2, r.data() + i * kNtfsStride - 2);
    }
    const usize first_place = (usa + 2 * count + 7) / 8 * 8;
    if (const usize first = le16(r.data() + 0x14); (first & 7U) != 0 || first < first_place || first >= r.size() - 8 ||
                                                   le32(r.data() + first) != kAttrStandardInformation) {
        put_le16(r.data() + 0x14, static_cast<u32>(first_place));
    }
    put_le32(r.data() + 0x1C, static_cast<u32>(r.size()));
    put_le32(r.data() + 0x18, static_cast<u32>(r.size()));
    usize end = 0;
    each_attribute(r, [&](usize at) {
        end = at + le32(r.data() + at + 4);
        return true;
    });
    if (end != 0 && end + 8 <= r.size() && le32(r.data() + end) == kAttrEnd) {
        put_le32(r.data() + 0x18, static_cast<u32>(end + 8));
        if (usa >= 0x30) {
            put_le32(r.data() + 0x2C, static_cast<u32>(n));
        }
        if ((le16(r.data() + 0x16) & kRecordInUse) != 0 && record_valid(r)) {
            write_record(n, r);
            fix("record-header", "Wrote the header of MFT record " + std::to_string(n) + " again", record_offset(n));
            std::copy(r.begin(), r.end(), out.begin());
            return true;
        }
    }
    if (n >= kSystemRecords - 4 && n < kSystemRecords) {
        if (rebuild_system_record(n)) {
            fix("system-record", "Made MFT record " + std::to_string(n) + " again", record_offset(n));
        }
    } else if (n >= kSystemRecords) {
        clear_record(n);
        fix("record-damaged", "Freed MFT record " + std::to_string(n) + ", which is damaged", record_offset(n));
    }
    return false;
}

/// Reads the copy and checks it as record_valid() does.
std::optional<std::vector<u8>> NtfsChecker::mirror_record(u64 n) {
    std::vector<u8> r(static_cast<usize>(record_bytes_));
    if (mirror_lcn_ >= clusters_ || !read(mirror_lcn_ * cluster_bytes_ + n * record_bytes_, r).ok() ||
        !apply_ntfs_fixups(r, "FILE").ok() || !record_valid(r) ||
        (le16(r.data() + 4) >= 0x30 && le32(r.data() + 0x2C) != static_cast<u32>(n))) {
        return std::nullopt;
    }
    return r;
}

/// Checks what check_record_header() and check_attributes() check, without findings.
bool NtfsChecker::record_valid(std::span<const u8> r) const {
    const usize used = le32(r.data() + 0x18);
    usize at = le16(r.data() + 0x14);
    if ((le16(r.data() + 0x16) & kRecordInUse) == 0 || (at & 7U) != 0 || at < 0x30 || used > r.size() ||
        (used & 7U) != 0 || at + 8 > used) {
        return false;
    }
    u32 previous = kAttrStandardInformation;
    while (at + 4 <= used) {
        const u8* a = r.data() + at;
        const u32 type = le32(a);
        if (type == kAttrEnd) {
            return true;
        }
        const usize length = at + 24 <= used ? le32(a + 4) : 0;
        if (type < previous || type > kAttrLast || type % 0x10 != 0 || length < 24 || length > used - at ||
            (length & 7U) != 0 || a[8] > 1 || (a[9] != 0 && le16(a + 10) + 2 * usize{a[9]} > length)) {
            return false;
        }
        previous = type;
        if (a[8] == 0) {
            const usize value = le16(a + 20);
            if (value > length || le32(a + 16) > length - value) {
                return false;
            }
        } else {
            const usize runs_at = length >= 64 ? le16(a + 32) : 0;
            if (runs_at < 64 || runs_at > length) {
                return false;
            }
            const u64 start = le64(a + 16);
            const auto runs = decode_ntfs_runs(std::span<const u8>(a + runs_at, length - runs_at), start, clusters_,
                                               static_cast<u32>(cluster_bytes_));
            if (!runs.ok() || start + clusters_of(runs.value()) != le64(a + 24) + 1) {
                return false;
            }
        }
        at += length;
    }
    return false;
}

/// Gives the update sequence number the next value, as NTFS does at each write.
void NtfsChecker::write_record(u64 n, std::span<const u8> r) {
    std::vector<u8> out(r.begin(), r.end());
    const usize usa = le16(out.data() + 4);
    u16 usn = static_cast<u16>(le16(out.data() + usa) + 1);
    usn = usn == 0 || usn == 0xFFFF ? 1 : usn;
    protect_ntfs_block(out, usa, usn);
    patch_runs(mft_runs_, n * record_bytes_, out);
}

/// Reads the record with the changes of the pass before this one.
bool NtfsChecker::edit_record(u64 n, const std::function<bool(std::span<u8>)>& change) {
    auto r = read_record(n);
    if (!r.ok() || !change(r.value())) {
        return false;
    }
    write_record(n, r.value());
    return true;
}

/// Finds the part, then changes it.
bool NtfsChecker::edit_attribute(u64 record, u32 type, std::u16string_view name, u64 start_vcn,
                                 const std::function<bool(std::span<u8>, usize)>& change) {
    return edit_record(record, [&](std::span<u8> r) {
        const usize at = NtfsMft::find_part(r, type, name, start_vcn);
        return at != 0 && change(r, at);
    });
}

/// The attribute list of the file needs a new form then.
bool NtfsChecker::drop_attribute(u64 record, u32 type, std::u16string_view name, u64 start_vcn) {
    return edit_attribute(record, type, name, start_vcn, [](std::span<u8> r, usize at) {
        NtfsMft::remove_attribute(r, at);
        return true;
    });
}

/// Removes the attribute from each record until no part is left.
bool NtfsChecker::drop_all(u64 base, u32 type, std::u16string_view name) {
    bool dropped = false;
    for (const u64 n : records_of(base)) {
        dropped =
            edit_record(n,
                        [&](std::span<u8> r) {
                            bool changed = false;
                            for (usize at = NtfsMft::find(r, type, name); at != 0; at = NtfsMft::find(r, type, name)) {
                                NtfsMft::remove_attribute(r, at);
                                changed = true;
                            }
                            return changed;
                        }) ||
            dropped;
    }
    if (dropped) {
        touch(base);
    }
    return dropped;
}

/// Keeps the order of the attributes with equal keys, such as the names of a file.
void NtfsChecker::sort_attributes(std::span<u8> r) const {
    struct Item {
        u32 type;
        std::u16string name;
        u64 start_vcn;
        std::vector<u8> bytes;
    };
    std::vector<Item> all;
    each_attribute(r, [&](usize at) {
        const auto a = r.subspan(at, le32(r.data() + at + 4));
        const usize name_at = le16(a.data() + 10);
        const usize units = name_at + 2 * usize{a[9]} <= a.size() ? a[9] : 0;
        all.push_back({le32(a.data()), ntfs_units_of(a.data() + name_at, units), a[8] != 0 ? le64(a.data() + 16) : 0,
                       std::vector<u8>(a.begin(), a.end())});
        return true;
    });
    std::stable_sort(all.begin(), all.end(), [this](const Item& a, const Item& b) {
        if (a.type != b.type) {
            return a.type < b.type;
        }
        const int names = collate(a.name, b.name);
        return names != 0 ? names < 0 : a.start_vcn < b.start_vcn;
    });
    usize at = le16(r.data() + 0x14);
    for (const auto& a : all) {
        std::copy(a.bytes.begin(), a.bytes.end(), r.begin() + static_cast<std::ptrdiff_t>(at));
        at += a.bytes.size();
    }
}

/// Moves the value down when the name leaves room for it, else up, with a longer attribute when it needs one.
bool NtfsChecker::align_value(std::span<u8> r, usize at) {
    const usize length = le32(r.data() + at + 4);
    const usize offset = le16(r.data() + at + 20);
    const usize bytes = le32(r.data() + at + 16);
    const usize names = r[at + 9];
    const usize header = std::max<usize>(24, names == 0 ? 0 : le16(r.data() + at + 10) + 2 * names);
    usize place = offset / 8 * 8;
    if (place < header) {
        place += 8;
    }
    const usize used = le32(r.data() + 0x18);
    const usize wanted = (place + bytes + 7) / 8 * 8;
    const usize grow = wanted > length ? wanted - length : 0;
    if (used + grow > r.size()) {
        return false;
    }
    if (grow != 0) {
        std::memmove(r.data() + at + length + grow, r.data() + at + length, used - at - length);
        std::memset(r.data() + at + length, 0, grow);
        put_le32(r.data() + at + 4, static_cast<u32>(length + grow));
        put_le32(r.data() + 0x18, static_cast<u32>(used + grow));
    }
    std::memmove(r.data() + at + place, r.data() + at + offset, bytes);
    put_le16(r.data() + at + 20, static_cast<u32>(place));
    return true;
}

/// Corrects the next attribute ID of the record before NtfsMft::insert_attribute() uses it.
bool NtfsChecker::put_attribute(std::span<u8> r, const std::vector<u8>& attribute) const {
    u32 next = le16(r.data() + 0x28);
    each_attribute(r, [&](usize at) {
        next = std::max<u32>(next, le16(r.data() + at + 14) + 1U);
        return true;
    });
    put_le16(r.data() + 0x28, next);
    if (next >= 0xFFFF || !NtfsMft::insert_attribute(r, attribute).ok()) {
        return false;
    }
    sort_attributes(r);  // The insertion puts it after the last attribute of its type.
    return true;
}

/// Tries the base record, then each extension record, then a new extension record.
bool NtfsChecker::insert_attribute(u64 base, const std::vector<u8>& attribute) {
    const auto put = [&](std::span<u8> r) { return put_attribute(r, attribute); };
    for (const u64 n : records_of(base)) {
        if (edit_record(n, put)) {
            touch(base);
            return true;
        }
    }
    const auto n = new_record();
    if (!n) {
        return false;
    }
    start_record(*n, kRecordInUse, 0);
    const u64 reference = build::reference(base, records_[static_cast<usize>(base)].sequence);
    records_[static_cast<usize>(*n)].base = reference;
    if (!edit_record(*n, [&](std::span<u8> r) {
            put_le64(r.data() + 0x20, reference);
            put_le16(r.data() + 0x12, 0);
            return put(r);
        })) {
        clear_record(*n);
        return false;
    }
    extensions_[base].push_back(*n);
    touch(base);
    return true;
}

/// Writes an empty record with the next sequence number, so that an old reference to the record does not find it.
void NtfsChecker::clear_record(u64 n) {
    extensions_.erase(n);
    const auto old = raw_record(n);
    u16 sequence = old.ok() ? static_cast<u16>(le16(old.value().data() + 0x10) + 1) : u16{1};
    sequence = sequence == 0 ? 1 : sequence;
    build::Record empty(static_cast<u32>(record_bytes_), n, 0);
    empty.set_sequence(sequence);
    patch_runs(mft_runs_, n * record_bytes_, empty.finish());
    records_[static_cast<usize>(n)] = NtfsRecordInfo{};
    kept_.erase(n);
    touched_.erase(n);
    mark_record(n, false);
}

/// Writes a record in use without attributes. A sequence number of 0 keeps the number of the free record.
void NtfsChecker::start_record(u64 n, u16 flags, u16 sequence) {
    if (sequence == 0) {
        const auto old = raw_record(n);
        const bool file = old.ok() && std::memcmp(old.value().data(), "FILE", 4) == 0;
        sequence = file ? std::max<u16>(1, le16(old.value().data() + 0x10)) : u16{1};
    }
    build::Record r(static_cast<u32>(record_bytes_), n, flags);
    r.set_sequence(sequence);
    patch_runs(mft_runs_, n * record_bytes_, r.finish());
    auto& info = records_[static_cast<usize>(n)];
    info = NtfsRecordInfo{};
    info.in_use = true;
    info.folder_flag = (flags & kRecordDirectory) != 0;
    info.sequence = sequence;
    info.links = 1;
    kept_.erase(n);
    loaded_.erase(n);
    extensions_.erase(n);
    mark_record(n, true);
}

/// Does nothing for a file whose attributes are not in memory.
void NtfsChecker::reload(u64 base) {
    loaded_.erase(base);
    if (base < kSystemRecords || kept_.count(base) != 0) {
        load_attributes(base);
    }
}

/// finish_repair() writes the list.
void NtfsChecker::touch(u64 base) {
    touched_.insert(base);
}

/// The allocated size comes from the runs; the data size and the initialized size cannot be larger.
void NtfsChecker::fix_sizes(const NtfsPart& head, u64 end_vcn, u64 real_clusters) {
    const u64 allocated = end_vcn * cluster_bytes_;
    const u64 size = std::min(head.size, allocated);
    const u64 initialized = fully_initialized(head) ? size : std::min(head.initialized, size);
    edit_attribute(head.record, head.type, head.name, 0, [&](std::span<u8> r, usize at) {
        u8* a = r.data() + at;
        put_le64(a + 40, allocated);
        put_le64(a + 48, size);
        put_le64(a + 56, initialized);
        if (head.compressed != 0) {
            put_le64(a + 64, real_clusters * cluster_bytes_);
        }
        return true;
    });
    if (head.type == kAttrData && head.name.empty()) {
        records_[static_cast<usize>(head.base)].data_size = size;
    }
    if (head.base == kRecordMft && head.type == kAttrData) {
        mft_allocated_ = allocated;
        mft_bytes_ = std::min(mft_bytes_, size);
    }
    reload(head.base);
}

// The names and the flags.

/// Changes the values and makes the facts of the names again in the order of the records. A name keeps its index mark.
bool NtfsChecker::edit_names(u64 base, const std::function<bool(std::span<u8>)>& change) {
    bool any = false;
    std::vector<NtfsNameInfo> names;
    const auto& old = records_[static_cast<usize>(base)].names;
    for (const u64 n : records_of(base)) {
        any = edit_record(n,
                          [&](std::span<u8> r) {
                              bool changed = false;
                              each_attribute(r, [&](usize at) {
                                  const auto v =
                                      le32(r.data() + at) == kAttrFileName ? resident_value(r, at) : std::span<u8>{};
                                  if (v.size() < 0x42 || 0x42 + 2 * usize{v[0x40]} > v.size()) {
                                      return true;
                                  }
                                  NtfsNameInfo name;
                                  name.name = ntfs_units_of(v.data() + 0x42, v[0x40]);
                                  name.indexed = std::any_of(old.begin(), old.end(), [&](const NtfsNameInfo& o) {
                                      return o.indexed && o.name == name.name && o.parent == le64(v.data()) &&
                                             o.space == v[0x41];
                                  });
                                  changed = change(v) || changed;
                                  name.parent = le64(v.data());
                                  name.created = le64(v.data() + 8);
                                  name.flags = le32(v.data() + 0x38);
                                  name.space = v[0x41];
                                  names.push_back(std::move(name));
                                  return true;
                              });
                              return changed;
                          }) ||
              any;
    }
    records_[static_cast<usize>(base)].names = std::move(names);
    return any;
}

/// Adds the attribute with the mark that an index uses it, then reads the facts of the names again.
bool NtfsChecker::insert_name(u64 base, const std::vector<u8>& value) {
    if (!insert_attribute(base, build::resident_attribute(kAttrFileName, {}, value, true, 0))) {
        return false;
    }
    edit_names(base, [](std::span<u8>) { return false; });
    return true;
}

/// Compares the whole value.
bool NtfsChecker::remove_name(u64 base, std::span<const u8> value) {
    for (const u64 n : records_of(base)) {
        const bool removed = edit_record(n, [&](std::span<u8> r) {
            usize place = 0;
            each_attribute(r, [&](usize at) {
                const auto v = resident_value(r, at);
                if (le32(r.data() + at) == kAttrFileName &&
                    std::equal(v.begin(), v.end(), value.begin(), value.end())) {
                    place = at;
                }
                return place == 0;
            });
            if (place != 0) {
                NtfsMft::remove_attribute(r, place);
            }
            return place != 0;
        });
        if (removed) {
            touch(base);
            edit_names(base, [](std::span<u8>) { return false; });
            return true;
        }
    }
    return false;
}

/// The attribute is always in the base record.
bool NtfsChecker::edit_standard_information(u64 base, const std::function<bool(std::span<u8>)>& change) {
    return edit_attribute(base, kAttrStandardInformation, {}, 0, [&](std::span<u8> r, usize at) {
        const auto v = resident_value(r, at);
        return v.size() >= 48 && change(v);
    });
}

/// Writes the flags and keeps them in the facts.
void NtfsChecker::set_si_flags(u64 base, u32 flags) {
    edit_standard_information(base, [&](std::span<u8> v) {
        put_le32(v.data() + 0x20, flags);
        return true;
    });
    records_[static_cast<usize>(base)].si_flags = flags;
}

/// A name with a DOS name next to it is a Win32 name; a name in the 8.3 form next to a Win32 name is its DOS name; a
/// name alone in the 8.3 form has the two name spaces; another name is a POSIX name.
void NtfsChecker::fix_name_spaces() {
    for (const u64 base : bad_spaces_) {
        const auto names = records_[static_cast<usize>(base)].names;
        const auto has = [&](u8 space) {
            return std::any_of(names.begin(), names.end(), [&](const NtfsNameInfo& n) { return n.space == space; });
        };
        const bool changed = edit_names(base, [&](std::span<u8> v) {
            if (v[0x41] <= kNamespaceLast) {
                return false;
            }
            const bool dos = build::dos_name(ntfs_units_of(v.data() + 0x42, v[0x40]));
            v[0x41] = has(kNamespaceDos)            ? kNamespaceWin32
                      : has(kNamespaceWin32) && dos ? kNamespaceDos
                      : dos                         ? kNamespaceLast
                                                    : kNamespacePosix;
            return true;
        });
        if (changed) {
            fix("file-name-namespace", "Corrected the name space of a name of " + describe(base), record_offset(base));
        }
    }
}

/// Uses the dates of the first name. check_secure() then gives the file a security ID.
void NtfsChecker::add_standard_information(u64 base) {
    auto& info = records_[static_cast<usize>(base)];
    const u64 time =
        !info.names.empty() ? info.names.front().created : records_[static_cast<usize>(kRecordRoot)].si_created;
    u32 flags = info.names.empty() ? 0 : info.names.front().flags & ~(kFileDirectory | build::kViewIndexFlag);
    if (base < kSystemRecords) {
        flags |= build::kHidden | build::kSystem;
    }
    if (!insert_attribute(base, build::resident_attribute(kAttrStandardInformation, {},
                                                          build::standard_information(time, flags, 0), false, 0))) {
        return;
    }
    info.has_si = true;
    info.si_created = time;
    info.si_flags = flags;
    info.security_id = ~u32{0};  // No descriptor has this ID: check_secure() finds it.
    fix("standard-information-missing", "Gave " + describe(base) + " a $STANDARD_INFORMATION from its name",
        record_offset(base));
}

/// A record with an index is a folder, except when it has data and neither the flag nor a name of a folder. A record
/// with only the flag is a folder when it has no data.
void NtfsChecker::fix_folder_flag(u64 base) {
    auto& info = records_[static_cast<usize>(base)];
    const u64 offset = record_offset(base);
    const bool named_folder = std::any_of(info.names.begin(), info.names.end(),
                                          [](const NtfsNameInfo& n) { return (n.flags & kFileDirectory) != 0; });
    if (info.has_index && info.has_data && !named_folder) {
        for (const u32 type : {kAttrIndexRoot, kAttrIndexAllocation, kAttrBitmap}) {
            drop_all(base, type, u"$I30");
        }
        info.has_index = false;
        fix("folder-flag", "Removed the $I30 index from the file " + describe(base), offset);
        return;
    }
    if (!info.has_index && !info.has_data) {
        info.has_index = true;
        mark_index(base, u"$I30", "folder-flag");
        return;
    }
    edit_record(base, [&](std::span<u8> r) {
        const u32 flags = le16(r.data() + 0x16);
        put_le16(r.data() + 0x16, info.has_index ? flags | kRecordDirectory : flags & ~u32{kRecordDirectory});
        return true;
    });
    info.folder_flag = info.has_index;
    fix("folder-flag", "Corrected the directory flag of " + describe(base), offset);
}

/// Without keys, the encryption is the damage. Else the compression unit in the header of the attribute tells which of
/// the two flags is correct.
void NtfsChecker::fix_data_flags(u64 base) {
    const auto records = records_of(base);
    const bool keys =
        std::any_of(records.begin(), records.end(), [&](u64 n) { return records_[static_cast<usize>(n)].has_efs; });
    for (const u64 n : records) {
        u16 good = 0;
        const bool changed = edit_attribute(n, kAttrData, {}, 0, [&](std::span<u8> r, usize at) {
            const u16 flags = le16(r.data() + at + 12);
            const bool compressed = !keys || (r[at + 8] != 0 && r[at + 34] != 0);
            good = static_cast<u16>(compressed ? flags & ~kAttrEncrypted : flags & ~kAttrCompressionMask);
            put_le16(r.data() + at + 12, good);
            return true;
        });
        if (changed) {
            records_[static_cast<usize>(base)].data_flags = good;
            fix("data-flags", "Corrected the flags of the $DATA of " + describe(base), record_offset(n));
            return;
        }
    }
}

// The system files.

/// Makes the record with $STANDARD_INFORMATION and its name, then its contents. $MFT has contents that no other
/// structure gives. check_secure() makes the contents of $Secure.
bool NtfsChecker::rebuild_system_record(u64 n) {
    if (n == kRecordMft || n >= kSystemRecords) {
        return false;
    }
    const bool folder = n == kRecordRoot || n == kRecordExtend;
    const bool view = n == kRecordSecure;
    start_record(
        n, static_cast<u16>(kRecordInUse | (folder ? kRecordDirectory : 0) | (view ? build::kViewIndexRecord : 0)),
        build::sequence_of(n));
    auto& info = records_[static_cast<usize>(n)];
    u64 time = 0;
    for (const auto& r : records_) {
        time = r.si_created != 0 ? r.si_created : time;
        if (time != 0) {
            break;
        }
    }
    const auto si = build::standard_information(time, build::kHidden | build::kSystem, 0);
    if (!insert_attribute(n, build::resident_attribute(kAttrStandardInformation, {}, si, false, 0))) {
        return false;
    }
    info.has_si = true;
    info.si_created = time;
    info.si_flags = build::kHidden | build::kSystem;
    info.security_id = security_ids_.empty() ? ~u32{0} : security_ids_.begin()->first;
    if (n >= kSystemRecords - 4) {
        edit_record(n, [](std::span<u8> r) {
            put_le16(r.data() + 0x12, 0);
            return true;
        });
        info.links = 0;
        info.has_data = true;
        return insert_attribute(n, build::resident_attribute(kAttrData, {}, {}, false, 0));
    }
    if (!insert_name(n, system_name_value(n))) {
        return false;
    }
    if (folder) {
        info.has_index = true;
        mark_index(n, u"$I30", "system-record");
        return true;
    }
    if (view) {
        info.view_flag = true;
        return true;
    }
    info.has_data = true;
    return rebuild_system_data(n);
}

/// Each case has the contents that NTFS gives the file. $Bitmap gets its bits at the end of the pass.
bool NtfsChecker::rebuild_system_data(u64 n) {
    const auto plain = [&](u32 type, std::u16string_view name, std::span<const u8> value) {
        drop_all(n, type, name);
        const bool ok = insert_attribute(n, build::resident_attribute(type, name, value, false, 0));
        reload(n);
        return ok;
    };
    switch (n) {
        case kRecordMirror: {
            const u64 bytes = std::max(kMirrorRecords * record_bytes_, cluster_bytes_);
            if (!store_stream(n, kAttrData, u"", std::vector<u8>(static_cast<usize>(bytes)))) {
                return false;
            }
            const auto mirror = kept(n, kAttrData, u"");
            if (!mirror || mirror->runs.empty()) {
                return false;
            }
            mirror_lcn_ = mirror->runs.front().lcn;
            patch_boot(0x38, mirror_lcn_);
            return true;
        }
        case kRecordLog: {
            const u64 clusters = build::round_up(kNewLogBytes, cluster_bytes_) / cluster_bytes_;
            const auto runs = allocate(clusters);
            if (runs.empty()) {
                return false;
            }
            const u64 bytes = clusters * cluster_bytes_;
            for (const auto& run : runs) {
                fill_later(run.lcn * cluster_bytes_, run.length * cluster_bytes_, 0xFF);
            }
            drop_all(n, kAttrData, u"");
            const bool ok = insert_attribute(
                n, build::non_resident_attribute(kAttrData, {}, specs_of(runs), bytes, bytes, cluster_bytes_, 0));
            reload(n);
            return ok;
        }
        case kRecordVolume: {
            std::vector<u8> info(12);
            info[8] = 3;
            info[9] = 1;
            const auto data = kept(n, kAttrData, u"");
            return plain(kAttrVolumeInformation, u"", info) && (data || plain(kAttrData, u"", {}));
        }
        case kRecordAttrDef: return store_stream(n, kAttrData, u"", build::attribute_definitions());
        case kRecordBitmap:
            load_bitmap();
            if (!store_stream(n, kAttrData, u"", std::vector<u8>(bitmap_.size()))) {
                return false;
            }
            bitmap_before_.clear();
            return true;
        case kRecordBoot: {
            const u64 clusters = build::round_up(kBootFileBytes, cluster_bytes_) / cluster_bytes_;
            drop_all(n, kAttrData, u"");
            const std::vector<NtfsRunSpec> run{{u64{0}, clusters}};
            const bool ok = insert_attribute(n, build::non_resident_attribute(kAttrData, {}, run, kBootFileBytes,
                                                                              kBootFileBytes, cluster_bytes_, 0));
            load_bitmap();
            mark_clusters(0, clusters, true);
            ledger_.add(0, clusters, n);
            reload(n);
            return ok;
        }
        case kRecordBadClus: {
            drop_all(n, kAttrData, u"$Bad");
            const std::vector<NtfsRunSpec> run{{std::nullopt, clusters_}};
            const u64 bytes = clusters_ * cluster_bytes_;
            const auto data = kept(n, kAttrData, u"");
            const bool ok = insert_attribute(
                n, build::non_resident_attribute(kAttrData, u"$Bad", run, bytes, 0, cluster_bytes_, 0));
            reload(n);
            return ok && (data || plain(kAttrData, u"", {}));
        }
        case kRecordUpcase: {
            const auto& table = ntfs_upcase_table();
            std::vector<u8> bytes(2 * table.size());
            for (usize i = 0; i < table.size(); ++i) {
                put_le16(bytes.data() + 2 * i, table[i]);
            }
            return store_stream(n, kAttrData, u"", bytes);
        }
        default: return false;
    }
}

/// Writes the bytes to the clusters that allocate() gives.
std::vector<u8> NtfsChecker::stream_attribute(u32 type, std::u16string_view name, std::span<const u8> bytes) {
    const auto runs = allocate(build::round_up(bytes.size(), cluster_bytes_) / cluster_bytes_);
    if (runs.empty()) {
        return {};
    }
    std::vector<u8> padded(static_cast<usize>(clusters_of(runs) * cluster_bytes_));
    std::copy(bytes.begin(), bytes.end(), padded.begin());
    patch_runs(runs, 0, padded);
    return build::non_resident_attribute(type, name, specs_of(runs), bytes.size(), bytes.size(), cluster_bytes_, 0);
}

/// Keeps the clusters of the stream when no other file uses them and they are enough.
bool NtfsChecker::store_stream(u64 base, u32 type, std::u16string_view name, std::span<const u8> bytes) {
    const auto old = kept(base, type, name);
    const bool plain = old && !old->resident &&
                       std::none_of(old->runs.begin(), old->runs.end(), [](const NtfsRun& r) { return r.sparse; });
    if (plain && exclusive(old->runs) && clusters_of(old->runs) * cluster_bytes_ >= bytes.size() &&
        patch_runs(old->runs, 0, bytes)) {
        for (const u64 n : records_of(base)) {
            edit_attribute(n, type, name, 0, [&](std::span<u8> r, usize at) {
                put_le16(r.data() + at + 12, 0);
                put_le64(r.data() + at + 48, bytes.size());
                put_le64(r.data() + at + 56, bytes.size());
                return true;
            });
        }
        reload(base);
        return true;
    }
    const auto attribute = stream_attribute(type, name, bytes);
    if (attribute.empty()) {
        return false;
    }
    drop_all(base, type, name);
    if (plain) {
        release(old->runs);
    }
    const bool ok = insert_attribute(base, attribute);
    reload(base);
    return ok;
}

/// Changes a resident value in its record, and another value through its runs.
bool NtfsChecker::patch_value(u64 base, u32 type, std::u16string_view name, u64 at, std::span<const u8> bytes) {
    const auto a = kept(base, type, name);
    if (!a) {
        return false;
    }
    const u64 end = at + bytes.size();
    if (!a->resident && end > a->initialized && end <= a->size) {
        // A program reads zeros after the initialized size, thus the change needs a larger one.
        for (const u64 n : records_of(base)) {
            edit_attribute(n, type, name, 0, [&](std::span<u8> r, usize place) {
                put_le64(r.data() + place + 56, end);
                return true;
            });
        }
        reload(base);
    }
    if (!a->resident) {
        return patch_runs(a->runs, at, bytes);
    }
    bool ok = false;
    for (const u64 n : records_of(base)) {
        ok = edit_attribute(n, type, name, 0,
                            [&](std::span<u8> r, usize place) {
                                const auto v = resident_value(r, place);
                                if (at > v.size() || bytes.size() > v.size() - at) {
                                    return false;
                                }
                                std::copy(bytes.begin(), bytes.end(), v.begin() + static_cast<std::ptrdiff_t>(at));
                                return true;
                            }) ||
             ok;
    }
    return ok;
}

/// Finds the run of each part of the bytes. A sparse run has no place for them.
bool NtfsChecker::patch_runs(const std::vector<NtfsRun>& runs, u64 at, std::span<const u8> bytes) {
    usize done = 0;
    for (const auto& run : runs) {
        const u64 start = run.vcn * cluster_bytes_;
        const u64 end = start + run.length * cluster_bytes_;
        const u64 place = at + done;
        if (done == bytes.size()) {
            break;
        }
        if (place < start || place >= end) {
            continue;
        }
        const auto part = bytes.subspan(done, static_cast<usize>(std::min<u64>(end - place, bytes.size() - done)));
        if (run.sparse || !patch(run.lcn * cluster_bytes_ + (place - start), part).ok()) {
            return false;
        }
        done += part.size();
    }
    return done == bytes.size();
}

/// Writes the field to the two sectors.
void NtfsChecker::patch_boot(usize field, u64 value) {
    std::vector<u8> bytes(8);
    put_le64(bytes.data(), value);
    (void)patch(field, bytes);
    if (volume_bytes_ != 0) {
        (void)patch(volume_bytes_ + field, bytes);
    }
}

// The clusters.

/// Uses the runs of the files when $Bitmap has no valid value; the bits after the last cluster are set then.
void NtfsChecker::load_bitmap() {
    if (!bitmap_.empty()) {
        return;
    }
    const usize bytes = static_cast<usize>((clusters_ + 63) / 64 * 8);
    if (const auto a = kept(kRecordBitmap, kAttrData, u""); a && a->size * 8 >= clusters_) {
        if (auto v = value_of(*a, bytes); v.ok() && v.value().size() * 8 >= clusters_) {
            bitmap_ = std::move(v).value();
            bitmap_before_ = bitmap_;
            mark_clusters(clusters_, u64{bytes} * 8 - clusters_, true);
            return;
        }
    }
    bitmap_.assign(bytes, 0);
    for (const auto& e : ledger_.used()) {
        mark_clusters(e.first, e.count, true);
    }
    mark_clusters(0, build::round_up(kBootFileBytes, cluster_bytes_) / cluster_bytes_, true);
    mark_clusters(clusters_, u64{bytes} * 8 - clusters_, true);
}

/// Sets whole bytes in the middle of the range.
void NtfsChecker::mark_clusters(u64 first, u64 count, bool used) {
    const u64 end = std::min<u64>(first + count, u64{bitmap_.size()} * 8);
    for (u64 c = first; c < end;) {
        if (c % 8 == 0 && end - c >= 8) {
            const u64 bytes = (end - c) / 8;
            std::memset(bitmap_.data() + c / 8, used ? 0xFF : 0, static_cast<usize>(bytes));
            c += bytes * 8;
        } else {
            set_bit(bitmap_, c++, used);
        }
    }
}

/// Looks for clusters that $Bitmap gives as free and that no file uses, because a damaged bitmap can give the clusters
/// of a file as free. $Boot always has the first clusters.
std::vector<NtfsRun> NtfsChecker::allocate(u64 count, u64 vcn) {
    if (count == 0 || finished_) {
        return {};
    }
    load_bitmap();
    const u64 from = build::round_up(kBootFileBytes, cluster_bytes_) / cluster_bytes_;
    std::vector<NtfsRun> runs;
    if (const auto lcn = find_free_run(bitmap_, ledger_.used(), from, clusters_, count)) {
        runs.push_back(NtfsRun{vcn, *lcn, count, false});
    } else {
        // Halves of the count find the larger free runs first.
        u64 left = count;
        for (u64 step = std::bit_floor(count); step != 0 && left != 0 && runs.size() < kMaxNewRuns;) {
            const auto part = find_free_run(bitmap_, ledger_.used(), from, clusters_, std::min(step, left));
            if (!part) {
                step /= 2;
                continue;
            }
            const u64 length = std::min(step, left);
            runs.push_back(NtfsRun{vcn + (count - left), *part, length, false});
            mark_clusters(*part, length, true);
            left -= length;
        }
        if (left != 0) {
            for (const auto& run : runs) {
                mark_clusters(run.lcn, run.length, false);
            }
            return {};
        }
    }
    for (const auto& run : runs) {
        mark_clusters(run.lcn, run.length, true);
        allocated_.push_back({run.lcn, run.length, 0});
    }
    return runs;
}

/// A shared cluster stays used for its other file.
void NtfsChecker::release(const std::vector<NtfsRun>& runs) {
    load_bitmap();
    for (const auto& run : runs) {
        if (!run.sparse && !meets(shared_, run.lcn, run.length)) {
            mark_clusters(run.lcn, run.length, false);
        }
    }
}

/// Compares the runs with the clusters that two files use.
bool NtfsChecker::exclusive(const std::vector<NtfsRun>& runs) const {
    return std::none_of(runs.begin(), runs.end(),
                        [&](const NtfsRun& r) { return !r.sparse && meets(shared_, r.lcn, r.length); });
}

/// The second file gets a copy of the clusters, except when the first one can move more easily. When the volume has no
/// space for the copy, that file loses the clusters. $MFTMirr, $LogFile and $Bitmap get new contents at another place.
void NtfsChecker::on_shared(u64 first_owner, u64 second_owner, u64 first, u64 count) {
    const bool own = first_owner == second_owner;
    const u64 victim = place_rank(second_owner) <= place_rank(first_owner) ? second_owner : first_owner;
    const auto refs = run_refs_.find(victim);
    if (place_rank(victim) == 2 || refs == run_refs_.end()) {
        return;
    }
    if (place_rank(victim) == 1) {
        if (rewritten_.insert(victim).second && rebuild_system_data(victim)) {
            fix("cross-link", "Wrote " + describe(victim) + " again at another place", first * cluster_bytes_);
        }
        return;
    }
    bool kept_first = false;
    for (const auto& ref : refs->second) {
        const u64 from = std::max(first, ref.run.lcn);
        const u64 to = std::min(first + count, ref.run.lcn + ref.run.length);
        if (from >= to) {
            continue;
        }
        if (own && !kept_first) {  // One of the two uses in the same file keeps the clusters.
            kept_first = true;
            continue;
        }
        const u64 vcn = ref.run.vcn + (from - ref.run.lcn);
        const u64 end = vcn + (to - from);
        if (std::any_of(moved_.begin(), moved_.end(), [&](const auto& m) {
                return m.first == ref.part && m.second.first < end && vcn < m.second.second;
            })) {
            continue;  // An earlier call did a part of it: the next pass does the rest.
        }
        moved_.push_back({ref.part, {vcn, end}});
        const auto& part = repair_parts_[ref.part];
        const MoveResult result = move_clusters(part, vcn, from, to - from);
        const std::string clusters =
            std::to_string(to - from) + " shared clusters from cluster " + std::to_string(from);
        if (result == MoveResult::moved) {
            fix("cross-link", "Gave " + describe(victim) + " its own copy of " + clusters, from * cluster_bytes_);
        } else if (result == MoveResult::no_space) {
            cut_part(part, vcn);
            fix("cross-link", "Cut " + describe(victim) + " before " + clusters, from * cluster_bytes_);
        }
    }
}

/// Frees the clusters in the bitmap in memory. When a record stays damaged, the clusters can be its data.
void NtfsChecker::on_lost(u64 first, u64 count) {
    if (unresolved_) {
        return;
    }
    mark_clusters(first, count, false);
    fix("bitmap-lost", "Freed " + std::to_string(count) + " clusters from cluster " + std::to_string(first),
        first * cluster_bytes_);
}

/// Marks the clusters in the bitmap in memory.
void NtfsChecker::on_free_in_use(u64 first, u64 count) {
    mark_clusters(first, count, true);
    fix("bitmap-free-in-use",
        "Marked " + std::to_string(count) + " clusters from cluster " + std::to_string(first) + " as used",
        first * cluster_bytes_);
}

/// Splits the run that holds the clusters, and puts the new runs in its place. The copy follows in apply().
NtfsChecker::MoveResult NtfsChecker::move_clusters(const NtfsPart& part, u64 vcn, u64 lcn, u64 count) {
    MoveResult result = MoveResult::gone;
    std::vector<NtfsRun> fresh;
    edit_attribute(part.record, part.type, part.name, part.start_vcn, [&](std::span<u8> r, usize at) {
        const usize runs_at = le16(r.data() + at + 32);
        const usize length = le32(r.data() + at + 4);
        const auto old = r[at + 8] != 0 ? decode_ntfs_runs(r.subspan(at + runs_at, length - runs_at), part.start_vcn,
                                                           clusters_, static_cast<u32>(cluster_bytes_))
                                        : Result<std::vector<NtfsRun>>(std::vector<NtfsRun>{});
        if (!old.ok()) {
            return false;
        }
        const auto uses = [&](const NtfsRun& run) {
            return !run.sparse && run.vcn <= vcn && vcn + count <= run.vcn + run.length &&
                   run.lcn + (vcn - run.vcn) == lcn;
        };
        if (std::none_of(old.value().begin(), old.value().end(), uses)) {
            return false;
        }
        result = MoveResult::no_space;
        fresh = allocate(count, vcn);
        if (fresh.empty()) {
            return false;
        }
        std::vector<NtfsRun> runs;
        for (const auto& run : old.value()) {
            if (!uses(run)) {
                runs.push_back(run);
                continue;
            }
            const u64 before = vcn - run.vcn;
            const u64 after = run.vcn + run.length - vcn - count;
            if (before != 0) {
                runs.push_back({run.vcn, run.lcn, before, false});
            }
            runs.insert(runs.end(), fresh.begin(), fresh.end());
            if (after != 0) {
                runs.push_back({vcn + count, lcn + count, after, false});
            }
        }
        if (!NtfsMft::replace_runs(r, at, runs).ok()) {
            return false;
        }
        result = MoveResult::moved;
        return true;
    });
    for (const auto& run : fresh) {
        if (result == MoveResult::moved) {
            copy_later((lcn + (run.vcn - vcn)) * cluster_bytes_, run.lcn * cluster_bytes_, run.length * cluster_bytes_);
        } else {
            mark_clusters(run.lcn, run.length, false);
        }
    }
    return result;
}

/// Keeps the runs before the VCN of the data of a file; the next pass corrects the sizes and removes the later parts.
/// Another attribute is of no use without a part of it.
void NtfsChecker::cut_part(const NtfsPart& part, u64 vcn) {
    if (part.type != kAttrData || vcn == part.start_vcn) {
        drop_attribute(part.record, part.type, part.name, part.start_vcn);
        touch(part.base);
        return;
    }
    edit_attribute(part.record, part.type, part.name, part.start_vcn, [&](std::span<u8> r, usize at) {
        const usize runs_at = le16(r.data() + at + 32);
        const usize length = le32(r.data() + at + 4);
        auto runs = decode_ntfs_runs(r.subspan(at + runs_at, length - runs_at), part.start_vcn, clusters_,
                                     static_cast<u32>(cluster_bytes_));
        if (!runs.ok()) {
            return false;
        }
        auto& list = runs.value();
        while (!list.empty() && list.back().vcn >= vcn) {
            list.pop_back();
        }
        if (list.empty()) {
            return false;
        }
        list.back().length = std::min(list.back().length, vcn - list.back().vcn);
        put_le64(r.data() + at + 24, list.back().vcn + list.back().length - 1);
        return NtfsMft::replace_runs(r, at, list).ok();
    });
}

// The records of $MFT.

/// Changes the bit in memory; finish_repair() writes it.
void NtfsChecker::mark_record(u64 n, bool used) {
    set_bit(mft_bits_, n, used);
}

/// Goes through the records once in a pass.
std::optional<u64> NtfsChecker::new_record() {
    if (finished_ || mft_bits_.empty()) {
        return std::nullopt;
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        for (u64 n = std::max(next_free_record_, kFirstUserRecord); n < record_count_; ++n) {
            const bool bit = ((mft_bits_[static_cast<usize>(n / 8)] >> (n % 8)) & 1U) != 0;
            // A record that files name as their folder stays free for that folder (adopt_name()).
            if (!bit && !records_[static_cast<usize>(n)].in_use && by_parent_.count(n) == 0) {
                next_free_record_ = n + 1;
                return n;
            }
        }
        if (attempt == 0 && !grow_mft()) {
            break;
        }
    }
    return std::nullopt;
}

/// Uses the clusters that $MFT has after its last record, or adds a run. The new records are empty records.
bool NtfsChecker::grow_mft() {
    const u64 held = (mft_runs_.back().vcn + mft_runs_.back().length) * cluster_bytes_ / record_bytes_;
    u64 count = std::min(held - record_count_, kGrowRecords);
    if (count == 0) {
        const u64 bytes = std::max(kGrowRecords * record_bytes_, cluster_bytes_);
        const u64 end_vcn = mft_runs_.back().vcn + mft_runs_.back().length;
        const auto more = allocate(build::round_up(bytes, cluster_bytes_) / cluster_bytes_, end_vcn);
        if (more.empty()) {
            return false;
        }
        bool grown = false;
        for (const u64 n : records_of(kRecordMft)) {
            grown = grown || edit_record(n, [&](std::span<u8> r) {
                        usize place = 0;
                        each_attribute(r, [&](usize at) {
                            if (le32(r.data() + at) == kAttrData && r[at + 9] == 0 && r[at + 8] != 0 &&
                                le64(r.data() + at + 24) + 1 == end_vcn) {
                                place = at;
                            }
                            return true;
                        });
                        if (place == 0) {
                            return false;
                        }
                        const u64 start = le64(r.data() + place + 16);
                        std::vector<NtfsRun> runs;
                        for (const auto& run : mft_runs_) {
                            if (run.vcn >= start) {
                                runs.push_back(run);
                            }
                        }
                        append_runs(runs, more);
                        put_le64(r.data() + place + 24, runs.back().vcn + runs.back().length - 1);
                        return NtfsMft::replace_runs(r, place, runs).ok();
                    });
        }
        if (!grown) {
            for (const auto& run : more) {
                mark_clusters(run.lcn, run.length, false);
            }
            return false;
        }
        append_runs(mft_runs_, more);
        mft_allocated_ = (mft_runs_.back().vcn + mft_runs_.back().length) * cluster_bytes_;
        count = kGrowRecords;
    }
    for (u64 i = 0; i < count; ++i) {
        const u64 n = record_count_ + i;
        patch_runs(mft_runs_, n * record_bytes_, build::Record(static_cast<u32>(record_bytes_), n, 0).finish());
        records_.emplace_back();
    }
    record_count_ += count;
    mft_bytes_ = record_count_ * record_bytes_;
    edit_attribute(kRecordMft, kAttrData, {}, 0, [&](std::span<u8> r, usize at) {
        put_le64(r.data() + at + 40, mft_allocated_);
        put_le64(r.data() + at + 48, mft_bytes_);
        put_le64(r.data() + at + 56, mft_bytes_);
        return true;
    });
    if (mft_bits_.size() * 8 < record_count_) {
        auto bits = mft_bits_;
        bits.resize(static_cast<usize>((record_count_ + 63) / 64 * 8));
        if (!store_stream(kRecordMft, kAttrBitmap, u"", bits)) {
            return false;
        }
        mft_bits_ = bits;
        mft_bits_before_ = std::move(bits);
    }
    reload(kRecordMft);
    return true;
}

/// A record after the size of $MFT that is in use makes $MFT larger; the plan of changes then stops, because the facts
/// of the pass do not have the record. Else the bits become free.
void NtfsChecker::show_hidden_records(u64 first, u64 end) {
    const u64 held = (mft_runs_.back().vcn + mft_runs_.back().length) * cluster_bytes_ / record_bytes_;
    u64 last = 0;
    for (u64 n = first; n < std::min(end, held); ++n) {
        auto r = raw_record(n);
        if (r.ok() && apply_ntfs_fixups(r.value(), "FILE").ok() && record_valid(r.value())) {
            last = n + 1;
        }
    }
    if (last > mft_bytes_ / record_bytes_) {
        const u64 bytes = last * record_bytes_;
        edit_attribute(kRecordMft, kAttrData, {}, 0, [&](std::span<u8> r, usize at) {
            put_le64(r.data() + at + 48, bytes);
            put_le64(r.data() + at + 56, bytes);
            return true;
        });
        fix("mft-size-hides-records", "Made $MFT larger, to " + std::to_string(last) + " records",
            record_offset(kRecordMft));
        pause_repair();
        return;
    }
    for (u64 n = first; n < end; ++n) {
        mark_record(n, false);
    }
    fix("mft-size-hides-records",
        "Marked " + std::to_string(end - first) + " MFT records from record " + std::to_string(first) + " as free",
        record_offset(kRecordMft));
}

// The attribute lists.

/// Reads each attribute of each record, without the list itself.
std::vector<NtfsListItem> NtfsChecker::list_items(u64 base) {
    std::vector<NtfsListItem> items;
    for (const u64 n : records_of(base)) {
        const auto r = read_record(n);
        if (!r.ok()) {
            continue;
        }
        const auto& bytes = r.value();
        const u64 reference = build::reference(n, le16(bytes.data() + 0x10));
        each_attribute(bytes, [&](usize at) {
            const u8* a = bytes.data() + at;
            if (le32(a) != kAttrAttributeList) {
                items.push_back(
                    {le32(a), NtfsMft::name_of(bytes, at), a[8] == 0 ? 0 : le64(a + 16), reference, le16(a + 14)});
            }
            return true;
        });
    }
    std::sort(items.begin(), items.end());
    return items;
}

/// Reads the list from the base record.
std::vector<u8> NtfsChecker::list_value(u64 base) {
    const auto r = read_record(base);
    if (!r.ok()) {
        return {};
    }
    std::vector<NtfsKeptAttribute> all;
    ntfs_parse_attributes(r.value(), clusters_, static_cast<u32>(cluster_bytes_), all);
    for (const auto& a : all) {
        if (a.type == kAttrAttributeList) {
            auto v = value_of(a, a.size);
            return v.ok() ? std::move(v).value() : std::vector<u8>{};
        }
    }
    return {};
}

/// Frees the extension records without attributes, then writes the entries in the order of the types, the names
/// (through the up-case table) and the VCNs. When the base record has no room for the list, an attribute moves out of
/// it.
void NtfsChecker::rebuild_list(u64 base) {
    auto& info = records_[static_cast<usize>(base)];
    if (auto it = extensions_.find(base); it != extensions_.end()) {
        std::erase_if(it->second, [&](u64 n) {
            const auto r = read_record(n);
            bool empty = true;
            if (r.ok()) {
                each_attribute(r.value(), [&](usize) { return empty = false; });
            }
            if (empty) {
                clear_record(n);
            }
            return empty;
        });
    }
    /// Removes the list and gives its clusters back.
    const auto drop_list = [&] {
        if (const auto r = read_record(base); r.ok()) {
            std::vector<NtfsKeptAttribute> all;
            ntfs_parse_attributes(r.value(), clusters_, static_cast<u32>(cluster_bytes_), all);
            for (const auto& a : all) {
                if (a.type == kAttrAttributeList && !a.resident) {
                    release(a.runs);
                }
            }
        }
        while (drop_attribute(base, kAttrAttributeList, {}, 0)) {
        }
    };
    if (records_of(base).size() == 1) {
        if (info.has_list) {
            drop_list();
        }
        info.has_list = false;
        info.list.clear();
        return;
    }
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto items = list_items(base);
        std::stable_sort(items.begin(), items.end(), [this](const NtfsListItem& a, const NtfsListItem& b) {
            const int c = collate(a.name, b.name);
            return std::tuple(a.type, c, a.start_vcn) < std::tuple(b.type, 0, b.start_vcn);
        });
        std::vector<u8> value;
        info.list.clear();
        for (const auto& i : items) {
            std::vector<u8> e(build::align8(kListEntry + 2 * i.name.size()));
            put_le32(e.data(), i.type);
            put_le16(e.data() + 4, static_cast<u32>(e.size()));
            e[6] = static_cast<u8>(i.name.size());
            e[7] = static_cast<u8>(kListEntry);
            put_le64(e.data() + 8, i.start_vcn);
            put_le64(e.data() + 16, i.reference);
            put_le16(e.data() + 24, i.id);
            for (usize k = 0; k < i.name.size(); ++k) {
                put_le16(e.data() + kListEntry + 2 * k, i.name[k]);
            }
            value.insert(value.end(), e.begin(), e.end());
            info.list.push_back(i.reference);
        }
        if (value == list_value(base)) {
            return;
        }
        drop_list();
        info.has_list = true;
        const auto put = [&](const std::vector<u8>& attribute) {
            return !attribute.empty() &&
                   edit_record(base, [&](std::span<u8> r) { return put_attribute(r, attribute); });
        };
        if (value.size() <= kMaxResidentList &&
            put(build::resident_attribute(kAttrAttributeList, {}, value, false, 0))) {
            return;
        }
        // The probe has a run list of the usual size, so that no clusters are taken for a record without room.
        bool room = false;
        if (const auto r = read_record(base); r.ok()) {
            room = le32(r.value().data() + 0x18) + 0x60 <= r.value().size();
        }
        if (room && put(stream_attribute(kAttrAttributeList, {}, value))) {
            return;
        }
        if (!move_attribute_out(base)) {
            break;
        }
    }
    unresolved_ = true;
}

/// Takes the longest attribute that NTFS allows in an extension record: not $STANDARD_INFORMATION, the list, or the
/// root of an index. $MFT keeps the first part of its data.
bool NtfsChecker::move_attribute_out(u64 base) {
    std::vector<u8> attribute;
    const bool removed = edit_record(base, [&](std::span<u8> r) {
        usize best = 0;
        usize best_length = 0;
        each_attribute(r, [&](usize at) {
            const u32 type = le32(r.data() + at);
            const usize length = le32(r.data() + at + 4);
            const bool stays = type == kAttrStandardInformation || type == kAttrAttributeList ||
                               type == kAttrIndexRoot || (base == kRecordMft && type == kAttrData);
            if (!stays && length > best_length) {
                best = at;
                best_length = length;
            }
            return true;
        });
        if (best == 0) {
            return false;
        }
        attribute.assign(r.begin() + static_cast<std::ptrdiff_t>(best),
                         r.begin() + static_cast<std::ptrdiff_t>(best + best_length));
        NtfsMft::remove_attribute(r, best);
        return true;
    });
    if (!removed) {
        return false;
    }
    const auto put = [&](std::span<u8> r) { return put_attribute(r, attribute); };
    const auto extensions = extensions_[base];
    if (std::any_of(extensions.begin(), extensions.end(), [&](u64 n) { return edit_record(n, put); })) {
        return true;
    }
    if (const auto n = new_record()) {
        start_record(*n, kRecordInUse, 0);
        const u64 reference = build::reference(base, records_[static_cast<usize>(base)].sequence);
        records_[static_cast<usize>(*n)].base = reference;
        extensions_[base].push_back(*n);
        return edit_record(*n, [&](std::span<u8> r) {
            put_le64(r.data() + 0x20, reference);
            put_le16(r.data() + 0x12, 0);
            return put(r);
        });
    }
    edit_record(base, put);  // No free record: the attribute goes back.
    return false;
}

// The end of a pass.

/// Writes what depends on all the changes of the pass. The dirty flag goes only when nothing else is left to repair, so
/// that Windows runs chkdsk on a volume that the repair did not finish.
void NtfsChecker::finish_repair() {
    // rebuild_list() can touch other files only through new records, which it takes from the free ones.
    while (!touched_.empty()) {
        const u64 base = *touched_.begin();
        touched_.erase(touched_.begin());
        if (live_base(base)) {
            rebuild_list(base);
            touched_.erase(base);
        }
    }
    finished_ = true;
    write_bits(kRecordMft, kAttrBitmap, mft_bits_before_, mft_bits_);
    write_bits(kRecordBitmap, kAttrData, bitmap_before_, bitmap_);
    if (!has_actions() && !log_unclean_) {
        if (!dirty_ || unresolved_ || report_.count(FindingLevel::problem) != 0) {
            return;
        }
        const auto vi = kept(kRecordVolume, kAttrVolumeInformation, u"");
        std::vector<u8> flags(2);
        put_le16(flags.data(), le16(vi->value.data() + 0x0A) & ~u32{kVolumeDirty});
        if (patch_value(kRecordVolume, kAttrVolumeInformation, u"", 0x0A, flags)) {
            fix("volume-dirty", "Cleared the dirty flag of $Volume", record_offset(kRecordVolume));
        }
    }
    reset_log();
    sync_mirror();
}

/// Compares parts of 512 bytes. A bitmap without a value before gets all its bytes.
void NtfsChecker::write_bits(u64 base, u32 type, std::vector<u8>& before, const std::vector<u8>& now) {
    constexpr usize kPart = 512;
    for (usize at = 0; at < now.size(); at += kPart) {
        const auto part = std::span<const u8>(now).subspan(at, std::min(kPart, now.size() - at));
        if (before.size() != now.size() ||
            !std::equal(part.begin(), part.end(), before.begin() + static_cast<std::ptrdiff_t>(at))) {
            patch_value(base, type, u"", at, part);
        }
    }
    before = now;
}

/// A log with changes of the volume before the repair would undo the repair. A log whose clusters another file uses too
/// waits for the pass after on_shared().
void NtfsChecker::reset_log() {
    const auto log = kept(kRecordLog, kAttrData, u"");
    if (!log || log->resident || log->runs.empty() || !exclusive(log->runs)) {
        return;
    }
    const auto page = value_of(*log, 4096);
    if (!page.ok() || std::all_of(page.value().begin(), page.value().end(), [](u8 b) { return b == 0xFF; })) {
        return;
    }
    if (log_unclean_) {
        fix("log-not-clean", "Reset $LogFile", record_offset(kRecordLog));
    }
    for (const auto& run : log->runs) {
        if (!run.sparse && !meets(allocated_, run.lcn, run.length)) {
            fill_later(run.lcn * cluster_bytes_, run.length * cluster_bytes_, 0xFF);
        }
    }
}

/// Copies each valid record of $MFT that $MFTMirr has in another form.
void NtfsChecker::sync_mirror() {
    const auto mirror = kept(kRecordMirror, kAttrData, u"");
    if (!mirror || mirror->resident || !exclusive(mirror->runs)) {
        return;
    }
    const u64 count = std::min({mirror->size / record_bytes_, record_count_, kSystemRecords});
    for (u64 n = 0; n < count; ++n) {
        const auto raw = raw_record(n);
        if (!raw.ok()) {
            continue;
        }
        auto fixed = raw.value();
        if (apply_ntfs_fixups(fixed, "FILE").ok() && (n >= kMirrorRecords || record_valid(fixed))) {
            patch_runs(mirror->runs, n * record_bytes_, raw.value());
        }
    }
}

}  // namespace dc::fs::detail
