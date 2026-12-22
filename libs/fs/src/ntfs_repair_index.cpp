// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The repair mode of the NTFS checker for the B+ tree indexes ($I30, $SII, $SDH, $R, $O and $Q), $Secure and the files
// that no folder names, from public documentation of the NTFS 3.1 on-disk format. A damaged index is not corrected in
// place: the pass writes the whole index again from the records that it lists.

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

namespace dc::fs::detail {

using namespace ntfs_check;
namespace build = ntfs_detail;

namespace {

/// The largest bitmap of index blocks that stays in the record.
constexpr usize kMaxResidentBitmap = 128;
/// The bytes of the header of an $SDS entry, and of the data of an $SII or $SDH entry.
using ntfs_detail::kSdsHeader;
/// The bytes of the data of an $O entry of $ObjId: the file reference and three IDs.
constexpr usize kObjectIdData = 56;
/// The name of the folder of the lost files.
constexpr std::u16string_view kLostFolder = u"found.";

/// One entry of a folder index before the sort.
struct FolderEntry {
    std::u16string name;    ///< The name.
    std::vector<u8> value;  ///< The $FILE_NAME value of the record.
    std::vector<u8> entry;  ///< The index entry.
    u64 file{0};            ///< The record of the file.
};

/// Gives a number as decimal digits, with zeros before it.
std::u16string digits(u64 value, usize width) {
    std::string text = std::to_string(value);
    text.insert(0, width - std::min(width, text.size()), '0');
    return {text.begin(), text.end()};
}

/// Compares two names code unit by code unit through a table of upper case letters.
std::u16string upper(std::u16string_view name, const std::vector<u16>& table) {
    std::u16string out(name);
    for (auto& c : out) {
        c = static_cast<char16_t>(table[c]);
    }
    return out;
}

}  // namespace

// The marks.

/// Keeps the code of the first finding.
void NtfsChecker::mark_index(u64 record, std::u16string_view name, std::string_view code) {
    if (repairing()) {
        marked_.emplace(std::pair(record, std::u16string(name)), code);
    }
}

/// A note about an index is not damage.
void NtfsChecker::add_index(u64 record, std::u16string_view name, FindingLevel level, std::string_view code,
                            std::string text, u64 offset) {
    add(level, code, std::move(text), offset);
    if (level != FindingLevel::info) {
        mark_index(record, name, code);
    }
}

/// Writes the folder indexes first: a file that gets a new name does not mark another index.
void NtfsChecker::rebuild_indexes() {
    for (const auto& [key, code] : marked_) {
        const auto& [record, name] = key;
        if (!live_base(record)) {
            continue;
        }
        usize entries = 0;
        const bool written = name == u"$I30" ? rebuild_folder(record, entries) : rebuild_view(record, name, entries);
        if (written) {
            fix(code,
                "Wrote the index " + ntfs_text_of(name) + " of " + describe(record) + " again with " +
                    std::to_string(entries) + " entries",
                record_offset(record));
        } else {
            unresolved_ = true;
        }
    }
    marked_.clear();
}

// The folder indexes.

/// Collects each name of each file in the folder. Two files with the same name: the second gets a new name.
bool NtfsChecker::rebuild_folder(u64 folder, usize& count) {
    std::vector<u64> files;
    if (const auto it = by_parent_.find(folder); it != by_parent_.end()) {
        files = it->second;
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    std::vector<FolderEntry> entries;
    std::set<std::u16string> taken;
    std::set<std::u16string> exact;
    std::vector<FolderEntry> twice;
    for (const u64 file : files) {
        if (!live_base(file)) {
            continue;
        }
        const auto attributes = attributes_of(file);
        for (const auto& a : attributes) {
            if (a.type != kAttrFileName || a.value.size() < 0x42 || (le64(a.value.data()) & kRecordMask) != folder) {
                continue;
            }
            FolderEntry e{ntfs_units_of(a.value.data() + 0x42, a.value[0x40]), a.value,
                          name_entry_of(file, a.value, attributes), file};
            taken.insert(upper(e.name, upcase_));
            (exact.insert(e.name).second ? entries : twice).push_back(std::move(e));
        }
    }
    for (auto& e : twice) {
        const auto value = rename_duplicate(e.file, e.value, taken);
        if (!value.empty()) {
            e.name = ntfs_units_of(value.data() + 0x42, value[0x40]);
            e.entry = name_entry_of(e.file, value, attributes_of(e.file));
            taken.insert(upper(e.name, upcase_));
            entries.push_back(std::move(e));
        }
    }
    std::vector<std::pair<std::u16string, usize>> order;
    order.reserve(entries.size());
    for (usize i = 0; i < entries.size(); ++i) {
        order.emplace_back(upper(entries[i].name, upcase_), i);
    }
    std::sort(order.begin(), order.end(), [&](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : entries[a.second].name < entries[b.second].name;
    });
    std::vector<std::vector<u8>> sorted;
    sorted.reserve(order.size());
    for (const auto& [name, i] : order) {
        sorted.push_back(std::move(entries[i].entry));
    }
    count = sorted.size();
    if (!write_index(folder, u"$I30", kAttrFileName, kCollateFileName, std::move(sorted))) {
        return false;
    }
    for (const u64 file : files) {
        for (auto& name : records_[static_cast<usize>(file)].names) {
            name.indexed = name.indexed || (name.parent & kRecordMask) == folder;
        }
    }
    edit_record(folder, [](std::span<u8> r) {
        const u32 flags = le16(r.data() + 0x16);
        put_le16(r.data() + 0x16, flags | kRecordDirectory);
        return (flags & kRecordDirectory) == 0;
    });
    return true;
}

/// Uses the dates of $STANDARD_INFORMATION and the sizes of the unnamed $DATA, as NTFS writes them in the index. A file
/// without them keeps the values of the $FILE_NAME.
std::vector<u8> NtfsChecker::name_entry_of(u64 file, std::span<const u8> file_name,
                                           const std::vector<NtfsKeptAttribute>& attributes) const {
    std::vector<u8> v(file_name.begin(), file_name.end());
    const auto& info = records_[static_cast<usize>(file)];
    u32 kept_flags = le32(v.data() + 0x38) & build::kViewIndexFlag;
    for (const auto& a : attributes) {
        if (a.type == kAttrStandardInformation && a.value.size() >= 48) {
            std::copy_n(a.value.begin(), 32, v.begin() + 8);
            kept_flags |= le32(a.value.data() + 0x20) & ~kFileDirectory;
            put_le32(v.data() + 0x38, kept_flags | (info.has_index ? kFileDirectory : 0));
        } else if (a.type == kAttrData && a.name.empty() && a.start_vcn == 0) {
            put_le64(v.data() + 0x28, a.resident ? build::align8(a.value.size()) : a.allocated);
            put_le64(v.data() + 0x30, a.size);
        } else if (a.type == kAttrReparsePoint && info.reparse_tag != 0) {
            put_le32(v.data() + 0x3C, info.reparse_tag);
        }
    }
    return build::name_entry(build::reference(file, info.sequence), v).bytes;
}

/// The same file with the same name two times keeps one name. A DOS name gets the next free tail; another name gets a
/// number before its extension.
std::vector<u8> NtfsChecker::rename_duplicate(u64 file, std::span<const u8> file_name,
                                              const std::set<std::u16string>& taken) {
    const std::u16string name = ntfs_units_of(file_name.data() + 0x42, file_name[0x40]);
    const auto& names = records_[static_cast<usize>(file)].names;
    const u64 folder = le64(file_name.data()) & kRecordMask;
    const auto same = std::count_if(names.begin(), names.end(), [&](const NtfsNameInfo& n) {
        return n.name == name && (n.parent & kRecordMask) == folder;
    });
    if (!remove_name(file, file_name)) {
        return {};
    }
    const std::u16string text = same > 1 ? std::u16string() : [&] {
        if (file_name[0x41] == kNamespaceDos) {
            u32 tail = 1;
            return build::make_dos_name(name, tail,
                                        [&](const std::u16string& n) { return taken.count(upper(n, upcase_)) != 0; });
        }
        const usize dot = name.rfind(u'.');
        const std::u16string stem = name.substr(0, dot == 0 ? name.size() : dot);
        const std::u16string extension = name.substr(stem.size());
        for (u64 i = 1;; ++i) {
            const std::u16string tail = u"~" + digits(i, 1);
            const usize room = 255 - std::min<usize>(255, tail.size() + extension.size());
            const std::u16string candidate = stem.substr(0, room) + tail + extension;
            if (taken.count(upper(candidate, upcase_)) == 0) {
                return candidate;
            }
        }
    }();
    std::vector<u8> value;
    if (!text.empty()) {
        value.assign(file_name.begin(), file_name.begin() + 0x42);
        value.resize(0x42 + 2 * text.size());
        value[0x40] = static_cast<u8>(text.size());
        if (value[0x41] == kNamespaceLast && !build::dos_name(upper(text, upcase_))) {
            value[0x41] = kNamespacePosix;
        }
        for (usize i = 0; i < text.size(); ++i) {
            put_le16(value.data() + 0x42 + 2 * i, text[i]);
        }
        if (!insert_name(file, value)) {
            value.clear();
        }
    }
    const auto links = static_cast<u16>(records_[static_cast<usize>(file)].names.size());
    edit_record(file, [&](std::span<u8> r) {
        put_le16(r.data() + 0x12, links);
        return true;
    });
    records_[static_cast<usize>(file)].links = links;
    fix("index-duplicate-name",
        value.empty() ? "Removed the second name \"" + ntfs_text_of(name) + "\" from MFT record " + std::to_string(file)
                      : "Gave MFT record " + std::to_string(file) + " the name \"" + ntfs_text_of(text) +
                            "\", because another file has the name \"" + ntfs_text_of(name) + "\"",
        record_offset(file));
    return value;
}

// The view indexes.

/// Makes the entries of each view index from what they list, or from the valid entries of the old index for $Quota.
bool NtfsChecker::rebuild_view(u64 record, const std::u16string& name, usize& count) {
    std::vector<std::vector<u8>> entries;
    u32 rule = kCollateUlongs;
    if (record == kRecordSecure) {
        const bool by_hash = name == u"$SDH";
        rule = by_hash ? kCollateSecurityHash : kCollateUlong;
        for (const auto& [id, h] : security_ids_) {
            std::vector<u8> header(kSdsHeader);
            put_le32(header.data(), h.hash);
            put_le32(header.data() + 4, h.id);
            put_le64(header.data() + 8, h.offset);
            put_le32(header.data() + 16, h.length);
            entries.push_back(build::security_entry(header, by_hash).bytes);
        }
    } else if (name == u"$R") {
        for (u64 n = 0; n < record_count_; ++n) {
            const auto& info = records_[static_cast<usize>(n)];
            if (!live_base(n) || !info.has_reparse) {
                continue;
            }
            u32 tag = info.reparse_tag;
            if (tag == 0) {  // The reparse point is in clusters.
                for (const auto& a : attributes_of(n)) {
                    if (a.type == kAttrReparsePoint) {
                        const auto v = value_of(a, 4);
                        tag = v.ok() && v.value().size() == 4 ? le32(v.value().data()) : 0;
                    }
                }
            }
            std::vector<u8> key(12);
            put_le32(key.data(), tag);
            put_le64(key.data() + 4, build::reference(n, info.sequence));
            entries.push_back(build::view_entry(key, {}, build::align8(16 + key.size())).bytes);
        }
    } else if (record == child_of(kRecordExtend, u"$ObjId")) {
        std::set<std::array<u8, 16>> ids;
        for (u64 n = 0; n < record_count_; ++n) {
            auto& info = records_[static_cast<usize>(n)];
            if (!live_base(n) || !info.has_object_id) {
                continue;
            }
            if (!ids.insert(info.object_id).second) {
                drop_all(n, kAttrObjectId, u"");
                info.has_object_id = false;
                fix("object-id-stale", "Removed the object ID of " + describe(n) + ", which another file has",
                    record_offset(n));
                continue;
            }
            std::vector<u8> data(kObjectIdData);
            put_le64(data.data(), build::reference(n, info.sequence));
            for (const auto& a : attributes_of(n)) {
                if (a.type == kAttrObjectId && a.value.size() > 16) {
                    std::copy_n(a.value.begin() + 16, std::min<usize>(a.value.size() - 16, 48), data.begin() + 8);
                }
            }
            entries.push_back(
                build::view_entry(info.object_id, data, build::align8(16 + info.object_id.size() + data.size())).bytes);
        }
    } else {
        rule = name == u"$O" ? kCollateSid : kCollateUlong;
        entries = salvage_entries(record, name);
    }
    /// Gives the key of an entry.
    const auto key_of = [](const std::vector<u8>& e) {
        return std::span<const u8>(e).subspan(16, le16(e.data() + 10));
    };
    std::sort(entries.begin(), entries.end(),
              [&](const auto& a, const auto& b) { return collate_keys(rule, key_of(a), key_of(b)) < 0; });
    entries.erase(
        std::unique(entries.begin(), entries.end(),
                    [&](const auto& a, const auto& b) { return collate_keys(rule, key_of(a), key_of(b)) == 0; }),
        entries.end());
    count = entries.size();
    return write_index(record, name, 0, rule, std::move(entries));
}

/// Goes through the entries of the root and of each INDX block that the index bitmap gives as used, up to the first
/// entry of a node that is not valid.
std::vector<std::vector<u8>> NtfsChecker::salvage_entries(u64 record, std::u16string_view name) {
    std::vector<std::vector<u8>> out;
    const auto node = [&](std::span<const u8> e) {
        while (e.size() >= 16) {
            const usize length = le16(e.data() + 8);
            const usize key = le16(e.data() + 10);
            const u16 flags = le16(e.data() + 12);
            const usize child = (flags & 1U) != 0 ? 8 : 0;
            if (length < 16 + key + child || length > e.size() || (length & 7U) != 0 || (flags & 2U) != 0) {
                return;
            }
            if (key != 0 && usize{le16(e.data())} + le16(e.data() + 2) <= length - child) {
                std::vector<u8> entry(e.begin(), e.begin() + static_cast<std::ptrdiff_t>(length - child));
                put_le16(entry.data() + 8, static_cast<u32>(entry.size()));
                put_le16(entry.data() + 12, 0);
                out.push_back(std::move(entry));
            }
            e = e.subspan(length);
        }
    };
    /// Gives the entries of a node from its header.
    const auto entries_at = [](std::span<const u8> v, usize header) -> std::span<const u8> {
        const usize first = header + static_cast<usize>(le32(v.data() + header));
        const usize end = header + static_cast<usize>(le32(v.data() + header + 4));
        return first <= end && end <= v.size() ? v.subspan(first, end - first) : std::span<const u8>{};
    };
    if (const auto root = kept(record, kAttrIndexRoot, name); root && root->value.size() >= 32) {
        node(entries_at(root->value, 16));
    }
    const auto allocation = kept(record, kAttrIndexAllocation, name);
    if (!allocation || allocation->resident) {
        return out;
    }
    const auto blocks = value_of(*allocation, options().max_metadata_bytes);
    const auto bits = kept(record, kAttrBitmap, name);
    const auto bitmap = bits ? value_of(*bits, u64{1} << 20U) : Result<std::vector<u8>>(std::vector<u8>{});
    if (!blocks.ok()) {
        return out;
    }
    const auto& all = blocks.value();
    for (usize b = 0; (b + 1) * index_bytes_ <= all.size(); ++b) {
        if (bitmap.ok() && !bitmap.value().empty() &&
            (b / 8 >= bitmap.value().size() || ((bitmap.value()[b / 8] >> (b % 8)) & 1U) == 0)) {
            continue;
        }
        const auto start = all.begin() + static_cast<std::ptrdiff_t>(b * index_bytes_);
        std::vector<u8> block(start, start + static_cast<std::ptrdiff_t>(index_bytes_));
        if (apply_ntfs_fixups(block, "INDX").ok()) {
            node(entries_at(block, 0x18));
        }
    }
    return out;
}

/// Builds the tree with the room that the base record has without the old index, writes the blocks, then replaces the
/// three attributes of the index.
bool NtfsChecker::write_index(u64 record, std::u16string_view name, u32 indexed_type, u32 rule,
                              std::vector<std::vector<u8>> entries) {
    const auto r = read_record(record);
    if (!r.ok()) {
        return false;
    }
    std::vector<build::IndexEntry> list;
    list.reserve(entries.size());
    for (auto& e : entries) {
        list.push_back({std::move(e), -1});
    }
    // The room for the root: the record without the old index, less the headers of the three attributes.
    constexpr usize kHeaders = 0x20 + 0x18 + 0x40 + 0x18 + 32;
    constexpr usize kLeastRoot = 0x18;
    std::vector<u8> plain = r.value();
    for (const u32 type : {kAttrIndexRoot, kAttrIndexAllocation, kAttrBitmap}) {
        for (usize at = NtfsMft::find(plain, type, name); at != 0; at = NtfsMft::find(plain, type, name)) {
            NtfsMft::remove_attribute(plain, at);
        }
    }
    const usize used = le32(plain.data() + 0x18) + kHeaders + 3 * build::align8(2 * name.size()) + 64;
    const usize room = std::max(kLeastRoot, plain.size() - std::min(plain.size(), used));
    std::vector<build::IndexNode> blocks;
    const auto root = build::build_tree(std::move(list), room, blocks, static_cast<usize>(index_bytes_));
    const u64 vcn_per_block =
        index_bytes_ >= cluster_bytes_ ? index_bytes_ / cluster_bytes_ : index_bytes_ / kNtfsStride;
    const auto old = kept(record, kAttrIndexAllocation, name);
    const auto old_bits = kept(record, kAttrBitmap, name);
    std::vector<std::vector<u8>> attributes;
    attributes.push_back(
        build::resident_attribute(kAttrIndexRoot, name,
                                  build::index_root(indexed_type, rule, root, !blocks.empty(), vcn_per_block,
                                                    static_cast<u32>(cluster_bytes_), static_cast<usize>(index_bytes_)),
                                  false, 0));
    bool reused = false;
    if (!blocks.empty()) {
        const u64 bytes = blocks.size() * index_bytes_;
        const u64 clusters = build::round_up(bytes, cluster_bytes_) / cluster_bytes_;
        std::vector<NtfsRun> runs;
        if (old && !old->resident && clusters_of(old->runs) >= clusters && exclusive(old->runs) &&
            std::none_of(old->runs.begin(), old->runs.end(), [](const NtfsRun& run) { return run.sparse; })) {
            runs = old->runs;
            reused = true;
        } else {
            runs = allocate(clusters);
        }
        if (runs.empty()) {
            return false;
        }
        for (usize b = 0; b < blocks.size(); ++b) {
            if (!patch_runs(runs, b * index_bytes_,
                            build::index_block(blocks[b], b * vcn_per_block, vcn_per_block,
                                               static_cast<usize>(index_bytes_)))) {
                return false;
            }
        }
        attributes.push_back(
            build::non_resident_attribute(kAttrIndexAllocation, name, specs_of(runs), bytes, bytes, cluster_bytes_, 0));
        std::vector<u8> bits(build::align8((blocks.size() + 7) / 8));
        for (usize b = 0; b < blocks.size(); ++b) {
            set_bit(bits, b, true);
        }
        attributes.push_back(bits.size() <= kMaxResidentBitmap
                                 ? build::resident_attribute(kAttrBitmap, name, bits, false, 0)
                                 : stream_attribute(kAttrBitmap, name, bits));
        if (attributes.back().empty()) {
            return false;
        }
    }
    for (const u32 type : {kAttrIndexRoot, kAttrIndexAllocation, kAttrBitmap}) {
        drop_all(record, type, name);
    }
    if (old && !old->resident && !reused) {
        release(old->runs);
    }
    if (old_bits && !old_bits->resident) {
        release(old_bits->runs);
    }
    bool ok = true;
    for (const auto& a : attributes) {
        ok = insert_attribute(record, a) && ok;
    }
    reload(record);
    return ok;
}

// $Secure.

/// Goes through each block of 256 KiB that has a copy after it: an entry comes from the block, or from the copy when
/// the block has no valid entry at its place. The two places then get the same bytes.
void NtfsChecker::repair_secure(std::vector<u8> sds, std::map<u32, NtfsSecureHeader>& ids) {
    ids.clear();
    /// Reads the entry at an offset of $SDS whose header gives the offset at.
    const auto entry_at = [&](u64 place, u64 at, u64 end) -> std::optional<NtfsSecureHeader> {
        if (place + kSdsHeader > sds.size()) {
            return std::nullopt;
        }
        const u8* p = sds.data() + place;
        const NtfsSecureHeader h{le32(p), le32(p + 4), le64(p + 8), le32(p + 16)};
        if (h.offset != at || h.length < kSdsHeader || h.length > end - at || h.length > sds.size() - place ||
            h.id < 0x100 || ntfs_security_hash(std::span<const u8>(p + kSdsHeader, h.length - kSdsHeader)) != h.hash) {
            return std::nullopt;
        }
        return h;
    };
    u64 restored = 0;
    for (u64 block = 0; block < sds.size(); block += 2 * kSdsBlock) {
        const u64 end = block + kSdsBlock;
        for (u64 at = block; at + kSdsHeader <= end && at < sds.size();) {
            auto h = entry_at(at, at, end);
            const bool own = h.has_value();
            if (!own) {
                h = entry_at(at + kSdsBlock, at, end);
            }
            if (!h) {
                at += 16;  // The entries start at multiples of 16 bytes.
                continue;
            }
            const u64 from = own ? at : at + kSdsBlock;
            const u64 to = own ? at + kSdsBlock : at;
            if (to + h->length <= sds.size() && std::memcmp(sds.data() + from, sds.data() + to, h->length) != 0) {
                std::memcpy(sds.data() + to, sds.data() + from, h->length);
                patch_value(kRecordSecure, kAttrData, u"$SDS", to,
                            std::span<const u8>(sds).subspan(static_cast<usize>(to), h->length));
                ++restored;
            }
            ids.emplace(h->id, *h);
            at += build::round_up(h->length, 16);
        }
    }
    if (restored != 0) {
        fix("secure-sds-mirror", "Copied " + std::to_string(restored) + " entries of $SDS between their two places",
            record_offset(kRecordSecure));
    }
}

/// The access rights of the files are lost with $SDS: each file gets the ID of the new descriptor.
void NtfsChecker::new_secure_stream(std::map<u32, NtfsSecureHeader>& ids) {
    const auto stream = build::security_stream();
    if (!store_stream(kRecordSecure, kAttrData, u"$SDS", stream)) {
        return;
    }
    fix("secure-sds-missing", "Wrote a new $SDS with one security descriptor, which lets everyone do all",
        record_offset(kRecordSecure));
    mark_index(kRecordSecure, u"$SII", "secure-sds-missing");
    mark_index(kRecordSecure, u"$SDH", "secure-sds-missing");
    repair_secure(stream, ids);
}

/// Uses the ID of the first folder that names the file, then that of the root folder, then the first ID of $Secure.
void NtfsChecker::fix_security_id(u64 base) {
    if (security_ids_.empty()) {
        return;
    }
    auto& info = records_[static_cast<usize>(base)];
    u32 id = security_ids_.begin()->first;
    for (const u64 folder : {info.names.empty() ? kRecordRoot : info.names.front().parent & kRecordMask, kRecordRoot}) {
        if (live_base(folder) && security_ids_.count(records_[static_cast<usize>(folder)].security_id) != 0) {
            id = records_[static_cast<usize>(folder)].security_id;
            break;
        }
    }
    if (edit_standard_information(base, [&](std::span<u8> v) {
            if (v.size() < kStandardInformationV3) {
                return false;
            }
            put_le32(v.data() + 0x34, id);
            return true;
        })) {
        info.security_id = id;
        fix("security-id-dangling",
            "Gave " + describe(base) + " the security ID " + std::to_string(id) + " of its folder",
            record_offset(base));
    }
}

// The lost files.

/// A name counts for its folder when the sequence number of its parent is correct, or when the parent is not in use:
/// then the folder can come back.
void NtfsChecker::find_parents() {
    for (u64 n = 0; n < record_count_; ++n) {
        if (!live_base(n)) {
            continue;
        }
        for (const auto& name : records_[static_cast<usize>(n)].names) {
            const u64 parent = name.parent & kRecordMask;
            const auto sequence = static_cast<u16>(name.parent >> 48U);
            if (parent >= record_count_ || (parent == n && n == kRecordRoot && name.space == kNamespaceDos)) {
                continue;
            }
            const auto& p = records_[static_cast<usize>(parent)];
            if (!p.in_use || sequence == 0 || p.sequence == sequence) {
                auto& files = by_parent_[parent];
                if (files.empty() || files.back() != n) {
                    files.push_back(n);
                }
            }
        }
    }
}

/// Looks for found.000 in the root folder. When a file has that name, the number becomes higher.
std::optional<u64> NtfsChecker::lost_folder() {
    if (lost_) {
        return lost_;
    }
    for (u64 i = 0; i < 1000 && !lost_; ++i) {
        const std::u16string name = std::u16string(kLostFolder) + digits(i, 3);
        const auto there = child_of(kRecordRoot, name);
        if (!there) {
            lost_ = make_folder(name, kRecordRoot, std::nullopt, 0);
            if (!lost_) {
                return std::nullopt;
            }
        } else if (records_[static_cast<usize>(*there)].has_index) {
            lost_ = there;
        }
    }
    if (lost_) {
        if (const auto it = by_parent_.find(*lost_); it != by_parent_.end()) {
            for (const u64 file : it->second) {
                for (const auto& n : records_[static_cast<usize>(file)].names) {
                    lost_names_.insert(upper(n.name, upcase_));
                }
            }
        }
    }
    return lost_;
}

/// Makes the record, its $STANDARD_INFORMATION and its name; rebuild_indexes() writes the two indexes.
std::optional<u64> NtfsChecker::make_folder(const std::u16string& name, u64 parent, std::optional<u64> record,
                                            u16 sequence) {
    if (!record) {
        record = new_record();
    }
    if (!record) {
        return std::nullopt;
    }
    const u64 n = *record;
    const auto& root = records_[static_cast<usize>(kRecordRoot)];
    const u64 time = root.si_created;
    const u32 security = security_ids_.count(root.security_id) != 0 || security_ids_.empty()
                             ? root.security_id
                             : security_ids_.begin()->first;
    start_record(n, kRecordInUse | kRecordDirectory, sequence);
    auto& info = records_[static_cast<usize>(n)];
    info.has_si = true;
    info.has_index = true;
    info.si_created = time;
    info.security_id = security;
    const auto value = build::file_name(build::reference(parent, records_[static_cast<usize>(parent)].sequence), time,
                                        0, 0, kFileDirectory, name,
                                        build::dos_name(upper(name, upcase_)) ? kNamespaceLast : kNamespacePosix);
    const auto si = build::standard_information(time, 0, security);
    if (!insert_attribute(n, build::resident_attribute(kAttrStandardInformation, {}, si, false, 0)) ||
        !insert_name(n, value)) {
        clear_record(n);
        return std::nullopt;
    }
    by_parent_[parent].push_back(n);
    mark_index(parent, u"$I30", "orphan-parent");
    mark_index(n, u"$I30", "orphan-parent");
    return n;
}

/// Counts from the last number of the pass.
std::u16string NtfsChecker::lost_name(std::u16string_view prefix) {
    for (u64 i = 0;; ++i) {
        const std::u16string number = digits(i, 4);
        const usize letters = std::min(prefix.size(), usize{8} - std::min<usize>(7, number.size()));
        std::u16string name = std::u16string(prefix.substr(0, letters)) + number + u".CHK";
        if (lost_names_.insert(name).second) {
            return name;
        }
    }
}

/// The new folder takes the record of the lost folder when it is free: then each name in the folder is correct again.
/// Else the names get the new folder.
void NtfsChecker::adopt_name(u64 file, const NtfsNameInfo& name) {
    const u64 old = name.parent & kRecordMask;
    const auto sequence = static_cast<u16>(name.parent >> 48U);
    auto it = adopted_.find(name.parent);
    if (it == adopted_.end()) {
        std::optional<u64> record;
        if (old >= kFirstUserRecord && old < record_count_ && !records_[static_cast<usize>(old)].in_use) {
            record = old;
        }
        const auto entry = lost_entries_.find(name.parent);
        const bool known = entry != lost_entries_.end() && live_base(entry->second.first);
        const auto place = known ? std::optional<u64>(entry->second.first) : lost_folder();
        if (!place) {
            return;
        }
        const std::u16string text = known ? entry->second.second : lost_name(u"DIR");
        const auto folder = make_folder(text, *place, record, record ? sequence : u16{0});
        if (!folder) {
            return;
        }
        fix("orphan-parent",
            "Made the folder " + ntfs_text_of(text) + " in the folder " + describe(*place) +
                " for the files of MFT record " + std::to_string(old),
            record_offset(*folder));
        it = adopted_.emplace(name.parent, *folder).first;
    }
    const u64 folder = it->second;
    const u64 parent = build::reference(folder, records_[static_cast<usize>(folder)].sequence);
    if (parent != name.parent) {
        edit_names(file, [&](std::span<u8> v) {
            if (le64(v.data()) != name.parent) {
                return false;
            }
            put_le64(v.data(), parent);
            return true;
        });
    }
    by_parent_[folder].push_back(file);
    mark_index(folder, u"$I30", "orphan-parent");
    fix("orphan-parent", "Put " + describe(file) + " in the folder " + describe(folder), record_offset(file));
}

/// The entry of a folder is a copy of the $FILE_NAME of the file, so that a lost $FILE_NAME can come back from it.
void NtfsChecker::restore_name(u64 folder, u64 file, std::span<const u8> key, u16 sequence) {
    const auto& info = records_[static_cast<usize>(file)];
    const u8 space = key[0x41];
    if (!repairing() || space > kNamespaceLast || sequence != info.sequence ||
        (le64(key.data()) & kRecordMask) != folder || info.names.size() > 1 ||
        (info.names.size() == 1 &&
         (info.names.front().space + space != kNamespaceWin32 + kNamespaceDos ||
          info.names.front().space == kNamespacePosix || (info.names.front().parent & kRecordMask) != folder))) {
        return;
    }
    const usize bytes = 0x42 + 2 * usize{key[0x40]};
    if (!insert_name(file, std::vector<u8>(key.begin(), key.begin() + static_cast<std::ptrdiff_t>(bytes)))) {
        return;
    }
    by_parent_[folder].push_back(file);
    fix("index-entry-stale",
        "Gave MFT record " + std::to_string(file) + " its name \"" +
            ntfs_text_of(ntfs_units_of(key.data() + 0x42, key[0x40])) + "\" from the index of its folder",
        record_offset(file));
}

/// A file with data or an index gets a name; another record has nothing to keep.
void NtfsChecker::name_or_clear(u64 file) {
    const auto& info = records_[static_cast<usize>(file)];
    const u64 offset = record_offset(file);
    if ((!info.has_data || info.data_size == 0) && !info.has_index) {
        for (const u64 n : records_of(file)) {
            clear_record(n);
        }
        fix("record-no-name", "Freed MFT record " + std::to_string(file) + ", which has no name and no data", offset);
        return;
    }
    const auto lost = lost_folder();
    if (!lost) {
        return;
    }
    const std::u16string text = lost_name(info.has_index ? u"DIR" : u"FILE");
    const auto value =
        build::file_name(build::reference(*lost, records_[static_cast<usize>(*lost)].sequence), info.si_created, 0,
                         info.data_size, info.has_index ? kFileDirectory : build::kArchive, text, kNamespaceLast);
    if (!insert_name(file, value)) {
        return;
    }
    edit_record(file, [](std::span<u8> r) {
        put_le16(r.data() + 0x12, 1);
        return true;
    });
    by_parent_[*lost].push_back(file);
    mark_index(*lost, u"$I30", "record-no-name");
    fix("record-no-name", "Gave MFT record " + std::to_string(file) + " the name " + ntfs_text_of(text), offset);
}

/// Follows the folders of the names up. A folder that comes back is a loop: its folder with the lowest record number
/// moves. A folder without a parent in use has its own finding.
void NtfsChecker::repair_unreachable(u64 folder) {
    std::vector<u64> path;
    for (u64 at = folder; live_base(at) && at != kRecordRoot;) {
        if (broken_loops_.count(at) != 0) {
            return;
        }
        if (const auto it = std::find(path.begin(), path.end(), at); it != path.end()) {
            break_loop(*std::min_element(it, path.end()));
            return;
        }
        path.push_back(at);
        const auto& names = records_[static_cast<usize>(at)].names;
        if (names.empty()) {
            return;
        }
        at = names.front().parent & kRecordMask;
    }
}

/// Gives each name of the folder the folder of the lost files as its parent.
void NtfsChecker::break_loop(u64 folder) {
    broken_loops_.insert(folder);
    const auto lost = lost_folder();
    if (!lost) {
        return;
    }
    const u64 parent = build::reference(*lost, records_[static_cast<usize>(*lost)].sequence);
    for (const auto& name : records_[static_cast<usize>(folder)].names) {
        const u64 old = name.parent & kRecordMask;
        std::erase(by_parent_[old], folder);
        mark_index(old, u"$I30", "unreachable");
    }
    edit_names(folder, [&](std::span<u8> v) {
        put_le64(v.data(), parent);
        return true;
    });
    for (auto& name : records_[static_cast<usize>(folder)].names) {
        name.indexed = true;  // rebuild_indexes() writes the entry.
        lost_names_.insert(upper(name.name, upcase_));
    }
    by_parent_[*lost].push_back(folder);
    mark_index(*lost, u"$I30", "unreachable");
    fix("unreachable", "Moved the folder " + describe(folder) + " out of a loop to the folder of the lost files",
        record_offset(folder));
}

/// A name with a wrong sequence number whose folder has its entry gets the correct number. Else a name with a folder in
/// use goes back to the index of the folder, and a name without one goes to the lost files.
void NtfsChecker::repair_names(u64 file) {
    const auto names = records_[static_cast<usize>(file)].names;
    const u64 offset = record_offset(file);
    for (const auto& name : names) {
        const u64 parent = name.parent & kRecordMask;
        const auto sequence = static_cast<u16>(name.parent >> 48U);
        const bool folder = live_base(parent) && records_[static_cast<usize>(parent)].has_index;
        const u16 live = folder ? records_[static_cast<usize>(parent)].sequence : u16{0};
        if (folder && sequence != 0 && sequence != live && (name.indexed || parent < kFirstUserRecord)) {
            edit_names(file, [&](std::span<u8> v) {
                if (le64(v.data()) != name.parent) {
                    return false;
                }
                put_le64(v.data(), build::reference(parent, live));
                return true;
            });
            by_parent_[parent].push_back(file);
            mark_index(parent, u"$I30", "parent-sequence");
            fix("parent-sequence", "Corrected the parent of " + describe(file), offset);
        } else if (name.indexed) {
            continue;
        } else if (folder && (sequence == 0 || sequence == live)) {
            mark_index(parent, u"$I30", "orphan-name");
        } else {
            adopt_name(file, name);
        }
    }
    // A DOS name without its long name becomes the only name of the file.
    const auto now = records_[static_cast<usize>(file)].names;
    const bool alone = edit_names(file, [&](std::span<u8> v) {
        const u64 parent = le64(v.data()) & kRecordMask;
        if (v[0x41] != kNamespaceDos || std::any_of(now.begin(), now.end(), [&](const NtfsNameInfo& n) {
                return n.space == kNamespaceWin32 && (n.parent & kRecordMask) == parent;
            })) {
            return false;
        }
        v[0x41] = kNamespaceLast;
        mark_index(parent, u"$I30", "file-name-dos-only");
        return true;
    });
    if (alone) {
        fix("file-name-dos-only", "Made the DOS name of " + describe(file) + " its only name", offset);
    }
    auto& info = records_[static_cast<usize>(file)];
    const auto links = static_cast<u16>(info.names.size());
    if (info.links != links) {
        edit_record(file, [&](std::span<u8> r) {
            put_le16(r.data() + 0x12, links);
            return true;
        });
        info.links = links;
        fix("link-count", "Set the hard links of " + describe(file) + " to " + std::to_string(links), offset);
    }
}

}  // namespace dc::fs::detail
