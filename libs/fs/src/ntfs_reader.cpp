// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/fs/ntfs_reader.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace dc::fs {

namespace {

/// The attribute types that the reader uses.
constexpr u32 kAttrAttributeList = 0x20;
constexpr u32 kAttrFileName = 0x30;
constexpr u32 kAttrVolumeName = 0x60;
constexpr u32 kAttrVolumeInformation = 0x70;
constexpr u32 kAttrData = 0x80;
constexpr u32 kAttrIndexRoot = 0x90;
constexpr u32 kAttrIndexAllocation = 0xA0;
constexpr u32 kAttrEnd = 0xFFFFFFFF;
/// The attribute flags.
constexpr u16 kFlagCompressed = 0x0001;
constexpr u16 kFlagEncrypted = 0x4000;
/// The file name flags of an index key.
constexpr u32 kNameHidden = 0x0002;
constexpr u32 kNameSystem = 0x0004;
constexpr u32 kNameDirectory = 0x10000000;
/// The DOS name space of a $FILE_NAME: an 8.3 name next to a Win32 name.
constexpr u8 kNamespaceDos = 2;
/// The record number bits of a file reference.
constexpr u64 kRecordMask = 0x0000FFFFFFFFFFFFULL;
/// The MFT records of the system files that the reader uses.
constexpr u64 kRecordMft = 0;
constexpr u64 kRecordVolume = 3;
constexpr u64 kRecordRoot = 5;
constexpr u64 kRecordBitmap = 6;
/// The first record that is not a system file. The root folder does not show the records below it.
constexpr u64 kFirstUserRecord = 16;
/// The bytes of one stride of an update sequence array.
constexpr usize kStride = 512;
/// The bytes of one LZNT1 chunk when it is expanded.
constexpr usize kChunk = 4096;
/// The seconds from 1601-01-01 (the start of NTFS time) to 1970-01-01.
constexpr u64 kSeconds1601To1970 = 11644473600ULL;
/// The largest attribute list and the largest number of extension records of one file.
constexpr u64 kMaxAttributeList = u64{16} << 20U;
constexpr usize kMaxExtensionRecords = 4096;
/// The largest number of runs of one attribute.
constexpr usize kMaxRuns = usize{1} << 20U;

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
std::string utf16_to_utf8(std::u16string_view units) {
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

/// Gives the UTF-16 code units of little-endian bytes.
std::u16string units_of(const u8* p, usize count) {
    std::u16string out(count, u'\0');
    for (usize i = 0; i < count; ++i) {
        out[i] = static_cast<char16_t>(le16(p + 2 * i));
    }
    return out;
}

/// Gives the date (UTC) of an NTFS time: the 100 ns intervals from 1601-01-01. A time before 1970 gives an empty
/// date.
DateTime ntfs_date(u64 time) noexcept {
    DateTime d;
    const u64 seconds = time / 10'000'000ULL;
    if (seconds < kSeconds1601To1970) {
        return d;
    }
    const u64 unix_seconds = seconds - kSeconds1601To1970;
    // The civil date of a day count, from the algorithm of Howard Hinnant (public domain).
    const s64 z = static_cast<s64>(unix_seconds / 86400) + 719468;
    const s64 era = z / 146097;
    const s64 doe = z - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 day = doy - (153 * mp + 2) / 5 + 1;
    const s64 month = mp < 10 ? mp + 3 : mp - 9;
    const s64 year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    const u64 in_day = unix_seconds % 86400;
    d.year = static_cast<int>(year);
    d.month = static_cast<int>(month);
    d.day = static_cast<int>(day);
    d.hour = static_cast<int>(in_day / 3600);
    d.minute = static_cast<int>(in_day / 60 % 60);
    d.second = static_cast<int>(in_day % 60);
    return d;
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

/// Tells if a value is a power of two.
bool power_of_two(u64 v) noexcept {
    return v != 0 && (v & (v - 1)) == 0;
}

/// The fields of the boot sector.
struct Boot {
    u32 sector_bytes{0};
    u32 cluster_bytes{0};
    u64 clusters{0};
    u64 mft_lcn{0};
    u32 record_bytes{0};
    u32 index_bytes{0};
    u64 serial{0};
};

/// Gives the bytes of a record or an index block from the signed size byte of the boot sector: clusters when it is
/// positive, else 2 to the power of its negative value.
u64 size_of_field(u8 raw, u32 cluster_bytes) noexcept {
    const auto v = static_cast<s8>(raw);
    if (v > 0) {
        return static_cast<u64>(v) * cluster_bytes;
    }
    const int shift = -static_cast<int>(v);
    return shift >= 9 && shift <= 16 ? u64{1} << static_cast<unsigned>(shift) : 0;
}

/// Checks the boot sector of an NTFS volume and gives its fields.
Result<Boot> parse_boot(std::span<const u8> s) {
    if (std::memcmp(s.data() + 3, "NTFS    ", 8) != 0) {
        return fail(ErrorCode::parse, "No NTFS boot sector: the OEM name is not NTFS");
    }
    if (s[510] != 0x55 || s[511] != 0xAA) {
        return fail(ErrorCode::parse, "No NTFS boot sector: the signature is missing");
    }
    Boot b;
    b.sector_bytes = le16(s.data() + 11);
    if (!power_of_two(b.sector_bytes) || b.sector_bytes < 256 || b.sector_bytes > 4096) {
        return fail(ErrorCode::parse, "The NTFS boot sector has a sector size that is not valid");
    }
    const u8 spc = s[13];
    const u64 sectors_per_cluster = spc <= 0x80 ? spc : (u64{1} << static_cast<unsigned>(256 - spc));
    if (!power_of_two(sectors_per_cluster) || sectors_per_cluster * b.sector_bytes > (u64{1} << 21U)) {
        return fail(ErrorCode::parse, "The NTFS boot sector has a cluster size that is not valid");
    }
    b.cluster_bytes = static_cast<u32>(sectors_per_cluster * b.sector_bytes);
    b.clusters = le64(s.data() + 0x28) / sectors_per_cluster;
    b.mft_lcn = le64(s.data() + 0x30);
    const u64 record = size_of_field(s[0x40], b.cluster_bytes);
    const u64 index = size_of_field(s[0x44], b.cluster_bytes);
    if (b.clusters == 0 || b.mft_lcn >= b.clusters) {
        return fail(ErrorCode::parse, "The NTFS boot sector has no valid place for $MFT");
    }
    if (!power_of_two(record) || record < kStride || record > 65536 || !power_of_two(index) || index < kStride ||
        index > 65536) {
        return fail(ErrorCode::parse, "The NTFS boot sector has a record or an index size that is not valid");
    }
    b.record_bytes = static_cast<u32>(record);
    b.index_bytes = static_cast<u32>(index);
    b.serial = le64(s.data() + 0x48);
    return b;
}

/// Checks the signature of a record or an index block and puts back the bytes of its update sequence array at the
/// end of each 512-byte stride.
Result<void> apply_fixups(std::span<u8> r, const char* magic) {
    if (std::memcmp(r.data(), magic, 4) != 0) {
        return fail(ErrorCode::parse, std::string("The block has no ") + magic + " signature");
    }
    const usize offset = le16(r.data() + 4);
    const usize count = le16(r.data() + 6);
    if (count < 2 || (count - 1) * kStride != r.size() || offset < 8 || offset + 2 * count > r.size() ||
        (offset & 1U) != 0) {
        return fail(ErrorCode::parse, std::string("The update sequence array of a ") + magic + " block is not valid");
    }
    const u16 usn = le16(r.data() + offset);
    for (usize i = 1; i < count; ++i) {
        u8* end = r.data() + i * kStride - 2;
        if (le16(end) != usn) {
            return fail(ErrorCode::parse, std::string("A ") + magic + " block was not written in full");
        }
        end[0] = r[offset + 2 * i];
        end[1] = r[offset + 2 * i + 1];
    }
    return {};
}

/// One attribute as the record keeps it: a non-resident one can be one part of a longer value.
struct RawAttribute {
    NtfsVolume::Attribute attribute;
    u64 start_vcn{0};
};

/// Reads the run list of a non-resident attribute: for each run, a header byte with the bytes of the length (low
/// nibble) and of the signed LCN change (high nibble). A run without LCN bytes is sparse.
Result<std::vector<NtfsRun>> decode_runs(std::span<const u8> bytes, u64 start_vcn, u64 clusters, u32 cluster_bytes) {
    std::vector<NtfsRun> runs;
    u64 vcn = start_vcn;
    s64 lcn = 0;
    const u64 max_vcn = (u64{1} << 62U) / cluster_bytes;
    usize p = 0;
    while (p < bytes.size()) {
        const u8 h = bytes[p++];
        if (h == 0) {
            break;
        }
        const usize length_bytes = h & 0x0FU;
        const usize offset_bytes = h >> 4U;
        if (length_bytes == 0 || length_bytes > 8 || offset_bytes > 8 ||
            p + length_bytes + offset_bytes > bytes.size()) {
            return fail(ErrorCode::parse, "A run list has a header that is not valid");
        }
        u64 length = 0;
        for (usize i = 0; i < length_bytes; ++i) {
            length |= static_cast<u64>(bytes[p + i]) << (8 * i);
        }
        p += length_bytes;
        if (length == 0 || length > max_vcn || vcn > max_vcn - length) {
            return fail(ErrorCode::parse, "A run list has a length that is not valid");
        }
        NtfsRun run;
        run.vcn = vcn;
        run.length = length;
        if (offset_bytes == 0) {
            run.sparse = true;
        } else {
            u64 delta = 0;
            for (usize i = 0; i < offset_bytes; ++i) {
                delta |= static_cast<u64>(bytes[p + i]) << (8 * i);
            }
            if (offset_bytes < 8 && (bytes[p + offset_bytes - 1] & 0x80U) != 0) {
                delta |= ~u64{0} << (8 * offset_bytes);  // The sign of the change.
            }
            lcn += static_cast<s64>(delta);
            if (lcn < 0 || static_cast<u64>(lcn) >= clusters || length > clusters - static_cast<u64>(lcn)) {
                return fail(ErrorCode::parse, "A run is outside the volume");
            }
            run.lcn = static_cast<u64>(lcn);
        }
        p += offset_bytes;
        if (runs.size() >= kMaxRuns) {
            return fail(ErrorCode::parse, "An attribute has too many runs");
        }
        runs.push_back(run);
        vcn += length;
    }
    return runs;
}

/// Reads the attributes of one file record (after the fixups), up to the end marker.
Result<std::vector<RawAttribute>> parse_attributes(std::span<const u8> r, u64 clusters, u32 cluster_bytes) {
    const usize first = le16(r.data() + 0x14);
    const usize used = std::min<usize>(le32(r.data() + 0x18), r.size());
    if (first < 0x30 || first >= used) {
        return fail(ErrorCode::parse, "A file record has its first attribute outside the record");
    }
    std::vector<RawAttribute> out;
    usize at = first;
    while (at + 8 <= used) {
        const u8* a = r.data() + at;
        const u32 type = le32(a);
        if (type == kAttrEnd) {
            break;
        }
        const usize length = le32(a + 4);
        if (length < 24 || length > used - at || (length & 7U) != 0) {
            return fail(ErrorCode::parse, "A file record has an attribute with a length that is not valid");
        }
        RawAttribute raw;
        auto& attr = raw.attribute;
        attr.type = type;
        attr.resident = a[8] == 0;
        const usize name_length = a[9];
        const usize name_offset = le16(a + 10);
        attr.flags = le16(a + 12);
        if (name_length != 0) {
            if (name_offset + 2 * name_length > length) {
                return fail(ErrorCode::parse, "A file record has an attribute name outside the attribute");
            }
            attr.name = units_of(a + name_offset, name_length);
        }
        if (attr.resident) {
            const usize value_length = le32(a + 16);
            const usize value_offset = le16(a + 20);
            if (value_offset > length || value_length > length - value_offset) {
                return fail(ErrorCode::parse, "A file record has a value outside its attribute");
            }
            attr.value.assign(a + value_offset, a + value_offset + value_length);
            attr.size = value_length;
            attr.initialized = value_length;
        } else {
            if (length < 64) {
                return fail(ErrorCode::parse, "A file record has a non-resident attribute that is too short");
            }
            raw.start_vcn = le64(a + 16);
            const usize runs_offset = le16(a + 32);
            attr.compression_unit = a[34];
            attr.size = le64(a + 48);
            attr.initialized = std::min(le64(a + 56), attr.size);
            if (runs_offset < 64 || runs_offset > length || attr.compression_unit > 16) {
                return fail(ErrorCode::parse, "A file record has a run list outside its attribute");
            }
            auto runs = decode_runs(std::span<const u8>(a + runs_offset, length - runs_offset), raw.start_vcn, clusters,
                                    cluster_bytes);
            if (!runs.ok()) {
                return runs.error();
            }
            attr.runs = std::move(runs).value();
        }
        out.push_back(std::move(raw));
        at += length;
    }
    return out;
}

/// Finds the run that holds a VCN, or gives nullptr.
const NtfsRun* run_at(const std::vector<NtfsRun>& runs, u64 vcn) noexcept {
    auto it = std::upper_bound(runs.begin(), runs.end(), vcn, [](u64 v, const NtfsRun& r) { return v < r.vcn; });
    if (it == runs.begin()) {
        return nullptr;
    }
    --it;
    return vcn - it->vcn < it->length ? &*it : nullptr;
}

/// Gives the index key fields of a $FILE_NAME and the entry of the reader.
struct NameKey {
    u64 record{0};
    u8 name_space{0};
    Entry entry;
};

/// Reads the $FILE_NAME key of an index entry: the parent reference, the dates, the sizes, the flags and the name.
std::optional<NameKey> name_key(u64 reference, std::span<const u8> key) {
    if (key.size() < 0x42) {
        return std::nullopt;
    }
    const usize length = key[0x40];
    if (0x42 + 2 * length > key.size() || length == 0) {
        return std::nullopt;
    }
    NameKey k;
    k.record = reference & kRecordMask;
    k.name_space = key[0x41];
    const u32 flags = le32(key.data() + 0x38);
    k.entry.name = utf16_to_utf8(units_of(key.data() + 0x42, length));
    k.entry.folder = (flags & kNameDirectory) != 0;
    k.entry.hidden = (flags & (kNameHidden | kNameSystem)) != 0;
    k.entry.size = k.entry.folder ? 0 : le64(key.data() + 0x30);
    k.entry.modified = ntfs_date(le64(key.data() + 0x10));
    k.entry.id = k.record;
    return k;
}

}  // namespace

/// Keeps the source and the limits.
NtfsVolume::NtfsVolume(BlockSource& source, ReadLimits limits) noexcept : source_(&source), limits_(limits) {}

/// Reads the record and checks its in-use flag.
Result<std::vector<u8>> NtfsVolume::read_record(u64 number) {
    auto r = read_any_record(number);
    if (!r.ok()) {
        return r.error();
    }
    if ((le16(r.value().data() + 0x16) & 0x0001U) == 0) {
        return fail(ErrorCode::not_found, "MFT record " + std::to_string(number) + " is not in use");
    }
    return r;
}

/// Reads the bytes of the record from the $DATA stream of $MFT, then applies the update sequence array.
Result<std::vector<u8>> NtfsVolume::read_any_record(u64 number) {
    const u64 at = number * info_.record_bytes;
    if (number > mft_bytes_ / info_.record_bytes || at + info_.record_bytes > mft_bytes_) {
        return fail(ErrorCode::not_found, "The MFT has no record " + std::to_string(number));
    }
    NtfsStream mft;
    mft.size = mft_bytes_;
    mft.initialized = mft_bytes_;
    mft.runs = mft_runs_;
    std::vector<u8> r(info_.record_bytes);
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    auto n = read_ntfs_stream(*source_, info_.cluster_bytes, mft, at, r, unit, cache);
    if (!n.ok()) {
        return n.error();
    }
    if (auto f = apply_fixups(r, "FILE"); !f.ok()) {
        return f.error();
    }
    return r;
}

/// Reads the value of an attribute: the bytes in the record, or the bytes of its runs.
Result<std::vector<u8>> NtfsVolume::attribute_value(const Attribute& attribute, u64 limit) {
    if (attribute.resident) {
        return attribute.value;
    }
    if (attribute.size > limit) {
        return fail(ErrorCode::parse, "An attribute is too large");
    }
    std::vector<u8> out(static_cast<usize>(attribute.size));
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    auto n = read_ntfs_stream(*source_, info_.cluster_bytes, stream_of(attribute), 0, out, unit, cache);
    if (!n.ok()) {
        return n.error();
    }
    return out;
}

/// Gives the stream of an attribute.
NtfsStream NtfsVolume::stream_of(const Attribute& attribute) const {
    NtfsStream s;
    s.size = attribute.size;
    s.initialized = attribute.initialized;
    s.resident = attribute.resident;
    s.data = attribute.value;
    s.runs = attribute.runs;
    s.encrypted = (attribute.flags & kFlagEncrypted) != 0;
    if (!attribute.resident && (attribute.flags & kFlagCompressed) != 0 && attribute.compression_unit != 0) {
        s.compressed = true;
        s.compression_unit = u32{1} << attribute.compression_unit;
    }
    return s;
}

/// Reads the base record and, when it has an attribute list, the extension records that the list names. The parts
/// of a non-resident attribute in more than one record become one attribute.
Result<std::vector<NtfsVolume::Attribute>> NtfsVolume::attributes(u64 number) {
    auto base = read_record(number);
    if (!base.ok()) {
        return base.error();
    }
    auto parsed = parse_attributes(base.value(), info_.clusters, info_.cluster_bytes);
    if (!parsed.ok()) {
        return parsed.error();
    }
    std::vector<RawAttribute> raw = std::move(parsed).value();
    const auto list = std::find_if(raw.begin(), raw.end(),
                                   [](const RawAttribute& a) { return a.attribute.type == kAttrAttributeList; });
    if (list != raw.end()) {
        auto value = attribute_value(list->attribute, kMaxAttributeList);
        if (!value.ok()) {
            return value.error();
        }
        raw.erase(list);
        const auto& v = value.value();
        std::set<u64> records;
        for (usize at = 0; at + 26 <= v.size();) {
            const usize length = le16(v.data() + at + 4);
            if (length < 26 || length > v.size() - at) {
                return fail(ErrorCode::parse, "An attribute list has an entry with a length that is not valid");
            }
            const u64 record = le64(v.data() + at + 16) & kRecordMask;
            if (record != number) {
                records.insert(record);
            }
            at += length;
        }
        if (records.size() > kMaxExtensionRecords) {
            return fail(ErrorCode::parse, "An attribute list names too many records");
        }
        for (const u64 record : records) {
            auto extension = read_record(record);
            if (!extension.ok()) {
                return extension.error();
            }
            if ((le64(extension.value().data() + 0x20) & kRecordMask) != number) {
                return fail(ErrorCode::parse, "An extension record belongs to another file");
            }
            auto more = parse_attributes(extension.value(), info_.clusters, info_.cluster_bytes);
            if (!more.ok()) {
                return more.error();
            }
            for (auto& a : more.value()) {
                raw.push_back(std::move(a));
            }
        }
    }
    // Puts the parts of each non-resident attribute together, in the order of their first VCN.
    std::stable_sort(raw.begin(), raw.end(),
                     [](const RawAttribute& x, const RawAttribute& y) { return x.start_vcn < y.start_vcn; });
    std::vector<Attribute> out;
    std::map<std::pair<u32, std::u16string>, usize> nonresident;
    for (auto& r : raw) {
        if (r.attribute.resident) {
            out.push_back(std::move(r.attribute));
            continue;
        }
        const auto key = std::make_pair(r.attribute.type, r.attribute.name);
        const auto it = nonresident.find(key);
        if (it == nonresident.end()) {
            nonresident.emplace(key, out.size());
            out.push_back(std::move(r.attribute));
        } else {
            auto& runs = out[it->second].runs;
            runs.insert(runs.end(), r.attribute.runs.begin(), r.attribute.runs.end());
        }
    }
    return out;
}

/// Gives the stream of the unnamed $DATA attribute, or an empty stream for a record without one.
Result<NtfsStream> NtfsVolume::data_stream(u64 record) {
    auto attrs = attributes(record);
    if (!attrs.ok()) {
        return attrs.error();
    }
    for (const auto& a : attrs.value()) {
        if (a.type == kAttrData && a.name.empty()) {
            return stream_of(a);
        }
    }
    return NtfsStream{};
}

/// Goes through the B+ tree of the $I30 index from the root: the entries of each node, and the INDX block of each
/// sub-node.
Result<std::vector<Entry>> NtfsVolume::list(const Entry& folder) {
    if (!folder.folder) {
        return fail(ErrorCode::invalid_argument, folder.name + " is not a folder");
    }
    auto attrs = attributes(folder.id);
    if (!attrs.ok()) {
        return attrs.error();
    }
    const Attribute* root = nullptr;
    const Attribute* allocation = nullptr;
    for (const auto& a : attrs.value()) {
        if (a.name == u"$I30" && a.type == kAttrIndexRoot && a.resident) {
            root = &a;
        } else if (a.name == u"$I30" && a.type == kAttrIndexAllocation && !a.resident) {
            allocation = &a;
        }
    }
    if (root == nullptr || root->value.size() < 32) {
        return fail(ErrorCode::parse, "The folder " + folder.name + " has no $I30 index");
    }
    const NtfsStream blocks = allocation != nullptr ? stream_of(*allocation) : NtfsStream{};
    const u64 block_bytes = le32(root->value.data() + 8);
    if (allocation != nullptr && (!power_of_two(block_bytes) || block_bytes < kStride || block_bytes > 65536)) {
        return fail(ErrorCode::parse, "The folder " + folder.name + " has an index block size that is not valid");
    }
    // A VCN of an index block counts clusters, or 512-byte units when a block is smaller than a cluster.
    const u64 vcn_bytes = block_bytes >= info_.cluster_bytes ? info_.cluster_bytes : kStride;

    std::vector<Entry> out;
    std::set<u64> seen_blocks;
    std::set<u64> seen_records;
    std::vector<u8> block(static_cast<usize>(block_bytes));
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    const bool is_root = folder.id == kRecordRoot;
    /// Visits the entries of a node: its sub-nodes first, then each entry with a key.
    std::function<Result<void>(std::vector<u8>, int)> node = [&](std::vector<u8> entries, int depth) -> Result<void> {
        for (usize at = 0;;) {
            if (at + 16 > entries.size()) {
                return fail(ErrorCode::parse, "An index node of " + folder.name + " has no last entry");
            }
            const u8* e = entries.data() + at;
            const usize length = le16(e + 8);
            const usize key_length = le16(e + 10);
            const u16 flags = le16(e + 12);
            if (length < 16 || length > entries.size() - at || 16 + key_length > length) {
                return fail(ErrorCode::parse, "An index entry of " + folder.name + " has a length that is not valid");
            }
            if ((flags & 0x0001U) != 0) {
                if (length < 24 || allocation == nullptr || depth >= limits_.max_depth) {
                    return fail(ErrorCode::parse,
                                "An index entry of " + folder.name + " has a sub-node that is not valid");
                }
                const u64 vcn = le64(e + length - 8);
                if (vcn > blocks.size / vcn_bytes) {
                    return fail(ErrorCode::parse, "An index entry of " + folder.name + " points outside its blocks");
                }
                if (seen_blocks.insert(vcn).second) {
                    auto n =
                        read_ntfs_stream(*source_, info_.cluster_bytes, blocks, vcn * vcn_bytes, block, unit, cache);
                    if (!n.ok()) {
                        return n.error();
                    }
                    if (n.value() != block.size()) {
                        return fail(ErrorCode::parse, "An index block of " + folder.name + " is outside its stream");
                    }
                    if (auto f = apply_fixups(block, "INDX"); !f.ok()) {
                        return f.error();
                    }
                    const usize first = 0x18 + static_cast<usize>(le32(block.data() + 0x18));
                    const usize end = 0x18 + static_cast<usize>(le32(block.data() + 0x1C));
                    if (first > end || end > block.size()) {
                        return fail(ErrorCode::parse,
                                    "An index block of " + folder.name + " has a node that is not valid");
                    }
                    if (auto r = node(std::vector<u8>(block.begin() + static_cast<std::ptrdiff_t>(first),
                                                      block.begin() + static_cast<std::ptrdiff_t>(end)),
                                      depth + 1);
                        !r.ok()) {
                        return r;
                    }
                }
            }
            if ((flags & 0x0002U) != 0) {
                return {};
            }
            auto key = name_key(le64(e), std::span<const u8>(e + 16, key_length));
            if (key && key->name_space != kNamespaceDos && key->record != folder.id &&
                !(is_root && key->record < kFirstUserRecord) && seen_records.insert(key->record).second) {
                if (out.size() >= limits_.max_entries) {
                    return fail(ErrorCode::parse, "The folder " + folder.name + " has too many entries");
                }
                out.push_back(std::move(key->entry));
            }
            at += length;
        }
    };
    const auto& v = root->value;
    const usize first = 16 + static_cast<usize>(le32(v.data() + 16));
    const usize end = 16 + static_cast<usize>(le32(v.data() + 20));
    if (first > end || end > v.size()) {
        return fail(ErrorCode::parse, "The index root of " + folder.name + " is not valid");
    }
    if (auto r = node(std::vector<u8>(v.begin() + static_cast<std::ptrdiff_t>(first),
                                      v.begin() + static_cast<std::ptrdiff_t>(end)),
                      0);
        !r.ok()) {
        return r.error();
    }
    // The size in the index can be old: the record of each file has the size of its data.
    for (auto& e : out) {
        if (!e.folder) {
            if (auto s = data_stream(e.id); s.ok()) {
                e.size = s.value().size;
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Entry& x, const Entry& y) { return x.folder && !y.folder; });
    return out;
}

/// Finds each part of the path in its folder, without regard to the case of ASCII letters.
Result<Entry> NtfsVolume::find(std::string_view path) {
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

/// Keeps the stream of the last file, so that reads in parts do not read its record each time.
Result<usize> NtfsVolume::read(const Entry& file, u64 offset, std::span<u8> out) {
    if (file.folder) {
        return fail(ErrorCode::invalid_argument, file.name + " is a folder");
    }
    if (file.id != last_record_) {
        auto s = data_stream(file.id);
        if (!s.ok()) {
            return s.error();
        }
        last_stream_ = std::move(s).value();
        last_record_ = file.id;
        last_unit_ = ~u64{0};
    }
    if (last_stream_.encrypted) {
        return fail(ErrorCode::unsupported, file.name + " is encrypted (EFS), which Dub does not read");
    }
    return read_ntfs_stream(*source_, info_.cluster_bytes, last_stream_, offset, out, last_unit_, last_unit_data_);
}

/// Lists each folder once, depth first.
Result<void> NtfsVolume::walk(const std::function<bool(const std::string& path, const Entry& entry)>& visit) {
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
            if (e.folder) {
                if (auto r = go(e, path, depth + 1); !r.ok()) {
                    return r;
                }
            }
        }
        return {};
    };
    return go(root_, "", 0);
}

namespace {

/// A deleted MFT record that deleted() keeps: its name, its parent and its data.
struct DeadRecord {
    std::string name;                           ///< The Win32 or POSIX name.
    u64 parent{0};                              ///< The record of the parent folder.
    bool folder{false};                         ///< The record is a folder.
    bool hidden{false};                         ///< The hidden or the system flag.
    DateTime modified;                          ///< The date of the $FILE_NAME.
    std::optional<NtfsVolume::Attribute> data;  ///< The unnamed $DATA attribute.
};

/// Gives the path of a folder record: "" for the root, the path of a live folder, or the path of a deleted folder
/// from its parents. "/?" stands for a parent that is neither.
std::string folder_path(u64 record, const std::map<u64, std::string>& live, const std::map<u64, DeadRecord>& dead,
                        int depth) {
    if (record == kRecordRoot) {
        return "";
    }
    if (const auto it = live.find(record); it != live.end()) {
        return it->second;
    }
    const auto it = dead.find(record);
    if (it == dead.end() || !it->second.folder || depth > 64) {
        return "/?";
    }
    return folder_path(it->second.parent, live, dead, depth + 1) + "/" + it->second.name;
}

}  // namespace

/// Reads the unnamed $DATA stream of record 6.
Result<std::vector<u8>> NtfsVolume::cluster_bitmap() {
    auto stream = data_stream(kRecordBitmap);
    if (!stream.ok()) {
        return stream.error();
    }
    const u64 needed = (info_.clusters + 7) / 8;
    if (stream.value().size < needed || needed > (u64{1} << 32U)) {
        return fail(ErrorCode::parse, "The $Bitmap of the NTFS volume is too small");
    }
    std::vector<u8> bitmap(static_cast<usize>(needed));
    u64 unit = ~u64{0};
    std::vector<u8> cache;
    auto n = read_ntfs_stream(*source_, info_.cluster_bytes, stream.value(), 0, bitmap, unit, cache);
    if (!n.ok()) {
        return n.error();
    }
    return bitmap;
}

/// Reads $Bitmap and joins the free clusters.
Result<std::vector<Extent>> NtfsVolume::free_space() {
    auto bitmap = cluster_bitmap();
    if (!bitmap.ok()) {
        return bitmap.error();
    }
    const auto& b = bitmap.value();
    std::vector<Extent> out;
    for (u64 c = 0; c < info_.clusters; ++c) {
        if ((b[static_cast<usize>(c / 8)] & (1U << (c % 8))) != 0) {
            continue;
        }
        const u64 offset = c * info_.cluster_bytes;
        if (!out.empty() && out.back().block + out.back().length == offset) {
            out.back().length += info_.cluster_bytes;
        } else {
            out.push_back({offset, info_.cluster_bytes});
        }
    }
    return out;
}

/// Reads $Bitmap and the live folders, then each record that is not in use, then makes the items.
Result<std::vector<RecoveredFile>> NtfsVolume::deleted() {
    auto loaded = cluster_bitmap();
    if (!loaded.ok()) {
        return loaded.error();
    }
    const std::vector<u8> bitmap = std::move(loaded).value();
    /// Tells if a cluster is in use, or out of the volume.
    const auto used = [&](u64 cluster) {
        return cluster >= info_.clusters || (bitmap[static_cast<usize>(cluster / 8)] & (1U << (cluster % 8))) != 0;
    };
    // The live folders and their paths. A folder that does not open (for example, an index entry of a deleted
    // folder that the delete left) is left out, and the scan goes on.
    std::map<u64, std::string> live;
    std::vector<std::pair<Entry, int>> folders{{root_, 0}};
    while (!folders.empty() && live.size() < limits_.max_entries) {
        const auto [folder, depth] = folders.back();
        folders.pop_back();
        auto items = list(folder);
        if (!items.ok() || depth >= limits_.max_depth) {
            continue;
        }
        const std::string base = folder.id == kRecordRoot ? "" : live[folder.id];
        for (const auto& e : items.value()) {
            if (e.folder && live.emplace(e.id, base + "/" + e.name).second) {
                folders.emplace_back(e, depth + 1);
            }
        }
    }
    std::map<u64, DeadRecord> dead;
    const u64 count = mft_bytes_ / info_.record_bytes;
    for (u64 number = kFirstUserRecord; number < count && dead.size() < limits_.max_entries; ++number) {
        auto r = read_any_record(number);
        if (!r.ok()) {
            continue;  // A record that was never used has no FILE signature.
        }
        const auto& rec = r.value();
        if ((le16(rec.data() + 0x16) & 0x0001U) != 0 || (le64(rec.data() + 0x20) & kRecordMask) != 0) {
            continue;
        }
        auto parsed = parse_attributes(rec, info_.clusters, info_.cluster_bytes);
        if (!parsed.ok()) {
            continue;
        }
        DeadRecord d;
        d.folder = (le16(rec.data() + 0x16) & 0x0002U) != 0;
        bool named = false;
        for (auto& raw : parsed.value()) {
            auto& a = raw.attribute;
            if (a.type == kAttrFileName && a.resident && a.value.size() >= 0x42 && !named) {
                const usize length = a.value[0x40];
                if (a.value[0x41] == kNamespaceDos || length == 0 || 0x42 + 2 * length > a.value.size()) {
                    continue;
                }
                d.name = utf16_to_utf8(units_of(a.value.data() + 0x42, length));
                d.parent = le64(a.value.data()) & kRecordMask;
                d.hidden = (le32(a.value.data() + 0x38) & (kNameHidden | kNameSystem)) != 0;
                d.modified = ntfs_date(le64(a.value.data() + 0x10));
                named = true;
            } else if (a.type == kAttrData && a.name.empty() && raw.start_vcn == 0 && !d.data) {
                d.data = std::move(a);
            }
        }
        if (named) {
            dead.emplace(number, std::move(d));
        }
    }
    std::vector<RecoveredFile> out;
    for (const auto& [number, d] : dead) {
        RecoveredFile item;
        item.entry.name = d.name;
        item.entry.folder = d.folder;
        item.entry.hidden = d.hidden;
        item.entry.modified = d.modified;
        item.entry.id = number;
        item.path = folder_path(d.parent, live, dead, 0) + "/" + d.name;
        item.kind = RecoveredKind::deleted;
        if (d.folder) {
            item.confidence = Confidence::medium;
            out.push_back(std::move(item));
            continue;
        }
        if (!d.data || (d.data->flags & (kFlagCompressed | kFlagEncrypted)) != 0) {
            continue;
        }
        const auto& a = *d.data;
        item.confidence = Confidence::high;
        std::array<u8, 16> head{};
        usize head_size = 0;
        if (a.resident) {
            if (a.value.empty() ||
                std::all_of(a.value.begin(), a.value.end(), [&](u8 b) { return b == a.value.front(); })) {
                continue;
            }
            item.entry.size = a.value.size();
            item.entry.data = a.value;
            head_size = std::min(head.size(), a.value.size());
            std::copy_n(a.value.begin(), head_size, head.begin());
        } else {
            if (a.size == 0 || a.runs.empty() ||
                std::any_of(a.runs.begin(), a.runs.end(), [](const NtfsRun& run) { return run.sparse; })) {
                continue;
            }
            bool first_used = used(a.runs.front().lcn);
            bool any_used = false;
            u64 have = 0;
            for (const auto& run : a.runs) {
                for (u64 c = 0; c < run.length && !any_used; ++c) {
                    any_used = used(run.lcn + c);
                }
                if (run.lcn + run.length > info_.clusters) {
                    first_used = true;  // A run out of the volume: the record is damaged.
                }
                item.entry.extents.push_back({run.lcn * info_.cluster_bytes, run.length * info_.cluster_bytes});
                have += run.length * info_.cluster_bytes;
            }
            if (first_used || have < a.size) {
                continue;
            }
            // The last ranges end at the end of the file.
            u64 extra = have - a.size;
            while (extra > 0) {
                const u64 cut = std::min(extra, item.entry.extents.back().length);
                item.entry.extents.back().length -= cut;
                extra -= cut;
                if (item.entry.extents.back().length == 0) {
                    item.entry.extents.pop_back();
                }
            }
            item.entry.size = a.size;
            auto meaningful = has_meaningful_data(*source_, item.entry.extents);
            if (!meaningful.ok()) {
                return meaningful.error();
            }
            if (!meaningful.value()) {
                continue;
            }
            const auto& front = item.entry.extents.front();
            head_size = static_cast<usize>(std::min<u64>(head.size(), front.length));
            if (auto rd = source_->read_bytes(front.block, std::span<u8>(head.data(), head_size)); !rd.ok()) {
                return rd.error();
            }
            if (any_used) {
                item.confidence = Confidence::low;
            }
        }
        if (header_matches(item.entry.name, std::span<const u8>(head.data(), head_size)) == false) {
            item.confidence = Confidence::low;
        }
        out.push_back(std::move(item));
    }
    std::sort(out.begin(), out.end(), [](const RecoveredFile& x, const RecoveredFile& y) { return x.path < y.path; });
    return out;
}

namespace {

/// Expands one compression unit: no clusters give zeros, all clusters give the data as it is, and fewer clusters
/// hold LZNT1 data.
Result<void> expand_unit(BlockSource& source, u32 cluster_bytes, const NtfsStream& stream, u64 unit,
                         std::vector<u8>& out) {
    const u64 per_unit = stream.compression_unit;
    out.assign(static_cast<usize>(per_unit * cluster_bytes), 0);
    std::vector<u8> packed;
    u64 allocated = 0;
    for (u64 vcn = unit * per_unit; vcn < (unit + 1) * per_unit;) {
        const NtfsRun* run = run_at(stream.runs, vcn);
        if (run == nullptr) {
            break;
        }
        const u64 take = std::min(run->vcn + run->length, (unit + 1) * per_unit) - vcn;
        if (!run->sparse) {
            const usize at = packed.size();
            packed.resize(at + static_cast<usize>(take * cluster_bytes));
            const u64 lcn = run->lcn + (vcn - run->vcn);
            if (auto r = source.read_bytes(lcn * cluster_bytes, std::span<u8>(packed).subspan(at)); !r.ok()) {
                return r;
            }
            allocated += take;
        }
        vcn += take;
    }
    if (allocated == 0) {
        return {};
    }
    if (allocated == per_unit) {
        out = std::move(packed);
        return {};
    }
    auto n = lznt1_decompress(packed, out);
    if (!n.ok()) {
        return n.error();
    }
    return {};
}

}  // namespace

/// Copies from the runs, a compression unit at a time for a compressed stream.
Result<usize> read_ntfs_stream(BlockSource& source, u32 cluster_bytes, const NtfsStream& stream, u64 offset,
                               std::span<u8> out, u64& unit_index, std::vector<u8>& unit_cache) {
    if (offset >= stream.size) {
        return usize{0};
    }
    const auto n = static_cast<usize>(std::min<u64>(out.size(), stream.size - offset));
    if (stream.resident) {
        const usize have =
            offset < stream.data.size() ? static_cast<usize>(std::min<u64>(n, stream.data.size() - offset)) : 0;
        std::copy_n(stream.data.begin() + static_cast<std::ptrdiff_t>(offset), have, out.begin());
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(have), out.begin() + static_cast<std::ptrdiff_t>(n), u8{0});
        return n;
    }
    if (stream.encrypted) {
        return fail(ErrorCode::unsupported, "The stream is encrypted (EFS)");
    }
    usize done = 0;
    while (done < n) {
        const u64 pos = offset + done;
        auto part = out.subspan(done, n - done);
        if (pos >= stream.initialized) {
            std::fill(part.begin(), part.end(), u8{0});
            break;
        }
        const u64 limit = std::min<u64>(part.size(), stream.initialized - pos);
        usize take = 0;
        if (stream.compressed) {
            const u64 unit_bytes = u64{stream.compression_unit} * cluster_bytes;
            const u64 unit = pos / unit_bytes;
            if (unit != unit_index) {
                unit_index = ~u64{0};
                if (auto r = expand_unit(source, cluster_bytes, stream, unit, unit_cache); !r.ok()) {
                    return r.error();
                }
                unit_index = unit;
            }
            const u64 in_unit = pos - unit * unit_bytes;
            take = static_cast<usize>(std::min(limit, unit_bytes - in_unit));
            std::copy_n(unit_cache.begin() + static_cast<std::ptrdiff_t>(in_unit), take, part.begin());
        } else {
            const u64 vcn = pos / cluster_bytes;
            const NtfsRun* run = run_at(stream.runs, vcn);
            if (run == nullptr) {
                return fail(ErrorCode::parse, "The runs of a stream are shorter than its size");
            }
            const u64 run_end = (run->vcn + run->length) * cluster_bytes;
            take = static_cast<usize>(std::min(limit, run_end - pos));
            if (run->sparse) {
                std::fill_n(part.begin(), take, u8{0});
            } else if (auto r = source.read_bytes(run->lcn * cluster_bytes + (pos - run->vcn * cluster_bytes),
                                                  part.first(take));
                       !r.ok()) {
                return r.error();
            }
        }
        done += take;
    }
    return n;
}

/// Goes through the chunks; a compressed chunk has groups of a flag byte and eight literal bytes or back references.
/// The bits of a back reference that give the offset grow with the position in the chunk: 4 bits up to position 16,
/// then one more bit each time the position doubles, up to 12 bits.
Result<usize> lznt1_decompress(std::span<const u8> in, std::span<u8> out) {
    usize ip = 0;
    usize op = 0;
    while (ip + 2 <= in.size() && op < out.size()) {
        const u16 header = le16(in.data() + ip);
        if (header == 0) {
            break;
        }
        ip += 2;
        const usize size = static_cast<usize>(header & 0x0FFFU) + 1;
        if (size > in.size() - ip) {
            return fail(ErrorCode::parse, "An LZNT1 chunk goes past the end of the data");
        }
        const usize start = op;
        const usize end = std::min(out.size(), op + kChunk);
        if ((header & 0x8000U) == 0) {
            const usize take = std::min(size, end - op);
            std::copy_n(in.begin() + static_cast<std::ptrdiff_t>(ip), take,
                        out.begin() + static_cast<std::ptrdiff_t>(op));
            op += take;
        } else {
            usize cp = ip;
            const usize cend = ip + size;
            while (cp < cend && op < end) {
                const u8 flags = in[cp++];
                for (unsigned bit = 0; bit < 8 && cp < cend && op < end; ++bit) {
                    if (((flags >> bit) & 1U) == 0) {
                        out[op++] = in[cp++];
                        continue;
                    }
                    if (cp + 2 > cend) {
                        return fail(ErrorCode::parse, "An LZNT1 back reference is cut");
                    }
                    const u16 token = le16(in.data() + cp);
                    cp += 2;
                    const usize pos = op - start;
                    unsigned offset_bits = 4;
                    for (usize p = pos == 0 ? 0 : pos - 1; p >= 0x10; p >>= 1U) {
                        ++offset_bits;
                    }
                    const unsigned length_bits = 16 - offset_bits;
                    const usize length = static_cast<usize>(token & ((1U << length_bits) - 1)) + 3;
                    const usize back = static_cast<usize>(token >> length_bits) + 1;
                    if (back > pos) {
                        return fail(ErrorCode::parse, "An LZNT1 back reference is before the start of its chunk");
                    }
                    for (usize i = 0; i < length && op < end; ++i, ++op) {
                        out[op] = out[op - back];
                    }
                }
            }
        }
        ip += size;
        // A chunk that is not the last one stands for 4096 bytes.
        const bool more = ip + 2 <= in.size() && le16(in.data() + ip) != 0;
        if (more && op < end) {
            std::fill(out.begin() + static_cast<std::ptrdiff_t>(op), out.begin() + static_cast<std::ptrdiff_t>(end),
                      u8{0});
            op = end;
        }
    }
    return op;
}

/// Reads the boot sector, then $MFT (its first record gives the runs of the whole MFT), $Volume and the root folder.
Result<NtfsVolume> open_ntfs(BlockSource& source, const ReadLimits& limits) {
    std::array<u8, 512> s{};
    if (source.block_count() * source.block_size() < s.size()) {
        return fail(ErrorCode::parse, "The source is too small for an NTFS volume");
    }
    if (auto r = source.read_bytes(0, s); !r.ok()) {
        return r.error();
    }
    auto boot = parse_boot(s);
    if (!boot.ok()) {
        return boot.error();
    }
    const auto& b = boot.value();
    NtfsVolume v(source, limits);
    v.info_.serial = b.serial;
    v.info_.sector_bytes = b.sector_bytes;
    v.info_.cluster_bytes = b.cluster_bytes;
    v.info_.clusters = b.clusters;
    v.info_.record_bytes = b.record_bytes;
    v.info_.index_bytes = b.index_bytes;

    // Record 0 is at the start of $MFT; its $DATA attribute gives the runs that hold the other records.
    std::vector<u8> first(b.record_bytes);
    if (auto r = source.read_bytes(b.mft_lcn * b.cluster_bytes, first); !r.ok()) {
        return r.error();
    }
    if (auto f = apply_fixups(first, "FILE"); !f.ok()) {
        return f.error();
    }
    auto attrs = parse_attributes(first, b.clusters, b.cluster_bytes);
    if (!attrs.ok()) {
        return attrs.error();
    }
    for (const auto& a : attrs.value()) {
        if (a.attribute.type == kAttrData && a.attribute.name.empty() && !a.attribute.resident && a.start_vcn == 0) {
            v.mft_runs_ = a.attribute.runs;
            v.mft_bytes_ = a.attribute.size;
        }
    }
    if (v.mft_runs_.empty() || v.mft_bytes_ < u64{kFirstUserRecord} * b.record_bytes) {
        return fail(ErrorCode::parse, "$MFT has no valid $DATA attribute");
    }
    // A large MFT keeps more runs in extension records: the attribute list of record 0 names them.
    auto mft = v.data_stream(kRecordMft);
    if (!mft.ok()) {
        return mft.error();
    }
    v.mft_runs_ = mft.value().runs;
    v.mft_bytes_ = mft.value().size;

    auto volume = v.attributes(kRecordVolume);
    if (!volume.ok()) {
        return volume.error();
    }
    for (const auto& a : volume.value()) {
        if (a.type == kAttrVolumeName && a.resident) {
            v.info_.label = utf16_to_utf8(units_of(a.value.data(), a.value.size() / 2));
        } else if (a.type == kAttrVolumeInformation && a.resident && a.value.size() >= 10) {
            v.info_.major = a.value[8];
            v.info_.minor = a.value[9];
        }
    }
    v.root_.name = "/";
    v.root_.folder = true;
    v.root_.id = kRecordRoot;
    auto root = v.attributes(kRecordRoot);
    if (!root.ok()) {
        return root.error();
    }
    const bool indexed = std::any_of(root.value().begin(), root.value().end(), [](const NtfsVolume::Attribute& a) {
        return a.type == kAttrIndexRoot && a.name == u"$I30";
    });
    if (!indexed) {
        return fail(ErrorCode::parse, "The NTFS root folder has no $I30 index");
    }
    for (const auto& a : root.value()) {
        if (a.type == kAttrFileName && a.resident && a.value.size() >= 0x18) {
            v.root_.modified = ntfs_date(le64(a.value.data() + 0x10));
            break;
        }
    }
    return v;
}

/// Tells if the boot sector passes the checks of open_ntfs().
bool has_ntfs(BlockSource& source) {
    std::array<u8, 512> s{};
    if (source.block_count() * source.block_size() < s.size() || !source.read_bytes(0, s).ok()) {
        return false;
    }
    return parse_boot(s).ok();
}

}  // namespace dc::fs
