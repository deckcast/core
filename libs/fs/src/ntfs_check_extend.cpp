// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The checks of the NTFS checker that use the system files of NTFS 3.0 and later, from public documentation of the
// NTFS on-disk format: $Secure ($SDS with its copy of each 256 KiB block, and the $SII and $SDH indexes), the files of
// $Extend ($Reparse, $ObjId, $Quota, $UsnJrnl and $Deleted), the reparse points, the extended attributes, the folder
// tree from the root, hiberfil.sys and the compressed data.

#include "le_bytes.hpp"
#include "ntfs_checker.hpp"
#include "report_text.hpp"

#include <deckcast/fs/ntfs.hpp>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace dc::fs::detail {

using namespace ntfs_check;

namespace {

/// The bytes of the header of an $SDS entry: the hash, the security ID, the offset and the length.
constexpr usize kSdsHeader = 20;
/// The largest $SDS that the check reads.
constexpr u64 kMaxSds = u64{256} << 20U;
/// The bytes of the data of an $SII or $SDH entry: a copy of the $SDS header.
constexpr usize kSecureData = 20;
/// The bit of a reparse tag of Microsoft: a tag without it has a GUID after the header.
constexpr u32 kReparseMicrosoft = 0x80000000;
/// The flag of an extended attribute that a program must know to open the file.
constexpr u8 kEaNeed = 0x80;

/// The header of an $SDS entry, or of the data of an $SII or $SDH entry.
struct SecureHeader {
    u32 hash{0};
    u32 id{0};
    u64 offset{0};
    u32 length{0};
};

/// Reads a header of 20 bytes.
SecureHeader secure_header(const u8* p) noexcept {
    return SecureHeader{le32(p), le32(p + 4), le64(p + 8), le32(p + 16)};
}

/// Tells if two headers are the same.
bool same(const SecureHeader& a, const SecureHeader& b) noexcept {
    return a.hash == b.hash && a.id == b.id && a.offset == b.offset && a.length == b.length;
}

}  // namespace

/// Reads $SDS, then walks $SII (by security ID) and $SDH (by hash and ID): each entry must give the header of an
/// $SDS entry whose hash is the hash of its descriptor and whose copy 256 KiB later is the same. Each file must have
/// a security ID that $SII has.
void NtfsChecker::check_secure() {
    if (!live_base(kRecordSecure)) {
        return;
    }
    const u64 at_record = record_offset(kRecordSecure);
    const auto sds_attribute = kept(kRecordSecure, kAttrData, u"$SDS");
    if (!sds_attribute) {
        add(FindingLevel::problem, "secure-sds-missing", "$Secure has no $SDS stream", at_record);
        return;
    }
    auto sds_value = value_of(*sds_attribute, kMaxSds);
    if (!sds_value.ok()) {
        add(FindingLevel::problem, "secure-sds-read", "$SDS of $Secure cannot be read: " + sds_value.error().message,
            at_record);
        return;
    }
    const auto& sds = sds_value.value();
    std::map<u32, SecureHeader> ids;
    /// Checks the $SDS entry that an index entry names; gives false (with a finding) when it is not valid.
    const auto check_sds = [&](const SecureHeader& h, const std::string& index, u64 offset) -> bool {
        if (h.length < kSdsHeader || h.offset > sds.size() || h.length > sds.size() - h.offset) {
            add(FindingLevel::problem, "secure-sds-entry",
                "$Secure " + index + " names an $SDS entry (ID " + std::to_string(h.id) + ") outside $SDS", offset);
            return false;
        }
        const SecureHeader stored = secure_header(sds.data() + h.offset);
        if (!same(stored, h)) {
            add(FindingLevel::problem, "secure-sds-entry",
                "$Secure " + index + " does not agree with the header of $SDS entry ID " + std::to_string(h.id),
                offset);
            return false;
        }
        const std::span<const u8> descriptor(sds.data() + h.offset + kSdsHeader, h.length - kSdsHeader);
        if (ntfs_security_hash(descriptor) != h.hash) {
            add(FindingLevel::problem, "secure-sds-hash",
                "$SDS entry ID " + std::to_string(h.id) + " has a hash that is not the hash of its descriptor", offset);
        }
        const u64 copy = h.offset + kSdsBlock;
        if (copy + h.length <= sds.size() && std::memcmp(sds.data() + h.offset, sds.data() + copy, h.length) != 0) {
            add(FindingLevel::problem, "secure-sds-mirror",
                "$SDS entry ID " + std::to_string(h.id) + " is not the same as its copy 256 KiB later", offset);
        }
        return true;
    };
    walk_index(kRecordSecure, u"$SII", [&](const NtfsIndexEntry& e) {
        if (e.key.size() < 4 || e.data.size() < kSecureData) {
            add(FindingLevel::problem, "secure-sii", "$Secure $SII has an entry that is too short", e.offset);
            return;
        }
        const SecureHeader h = secure_header(e.data.data());
        if (h.id != le32(e.key.data())) {
            add(FindingLevel::problem, "secure-sii",
                "$Secure $SII has the key " + std::to_string(le32(e.key.data())) + " for ID " + std::to_string(h.id),
                e.offset);
            return;
        }
        if (check_sds(h, "$SII", e.offset)) {
            ids.emplace(h.id, h);
        }
    });
    std::set<u32> hashed;
    walk_index(kRecordSecure, u"$SDH", [&](const NtfsIndexEntry& e) {
        if (e.key.size() < 8 || e.data.size() < kSecureData) {
            add(FindingLevel::problem, "secure-sdh", "$Secure $SDH has an entry that is too short", e.offset);
            return;
        }
        const SecureHeader h = secure_header(e.data.data());
        const auto it = ids.find(h.id);
        if (h.hash != le32(e.key.data()) || h.id != le32(e.key.data() + 4) || it == ids.end() || !same(it->second, h)) {
            add(FindingLevel::problem, "secure-sdh",
                "$Secure $SDH has an entry for ID " + std::to_string(h.id) + " that $SII does not have the same way",
                e.offset);
            return;
        }
        hashed.insert(h.id);
    });
    for (const auto& [id, h] : ids) {
        if (hashed.count(id) == 0) {
            add(FindingLevel::problem, "secure-sdh",
                "$Secure $SDH has no entry for ID " + std::to_string(id) + " of $SII", at_record);
        }
    }
    for (u64 n = 0; n < record_count_; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (live_base(n) && info.security_id != 0 && ids.count(info.security_id) == 0) {
            add(FindingLevel::problem, "security-id-dangling",
                describe(n) + " has the security ID " + std::to_string(info.security_id) +
                    ", which $Secure does not have",
                record_offset(n));
        }
    }
}

/// Finds each file of $Extend by its name and checks it.
void NtfsChecker::check_extend() {
    if (!live_base(kRecordExtend)) {
        add(FindingLevel::problem, "system-record", "MFT record 11 ($Extend) is not in use",
            record_offset(kRecordExtend));
        return;
    }
    if (const auto r = child_of(kRecordExtend, u"$Reparse")) {
        check_reparse_index(*r);
    }
    if (const auto r = child_of(kRecordExtend, u"$ObjId")) {
        check_object_id_index(*r);
    }
    if (const auto r = child_of(kRecordExtend, u"$Quota"); r && live_base(*r)) {
        load_attributes(*r);
        walk_index(*r, u"$O", [](const NtfsIndexEntry&) {});
        walk_index(*r, u"$Q", [](const NtfsIndexEntry&) {});
    }
    if (const auto r = child_of(kRecordExtend, u"$UsnJrnl")) {
        check_usn(*r);
    }
    if (const auto r = child_of(kRecordExtend, u"$Deleted"); r && live_base(*r)) {
        const auto it = children_.find(*r);
        if (it != children_.end()) {
            for (const u64 child : it->second) {
                add(FindingLevel::info, "deleted-pending",
                    describe(child) + " is in $Extend/$Deleted: a delete of a file that was still open did not end",
                    record_offset(child));
            }
        }
    }
}

/// Walks $R: each entry (reparse tag and file reference) must name a record whose reparse point has the tag. Each
/// record with a reparse point must have an entry.
void NtfsChecker::check_reparse_index(u64 record) {
    if (!live_base(record)) {
        return;
    }
    load_attributes(record);
    std::set<u64> found;
    walk_index(record, u"$R", [&](const NtfsIndexEntry& e) {
        if (e.key.size() < 12) {
            add(FindingLevel::problem, "reparse-entry-stale", "$Reparse has an entry that is too short", e.offset);
            return;
        }
        const u32 tag = le32(e.key.data());
        const u64 target = le64(e.key.data() + 4) & kRecordMask;
        const auto& t = records_[static_cast<usize>(target)];
        // A tag of 0 is a reparse point in clusters, whose tag the scan did not read.
        if (!live_base(target) || !t.has_reparse || (t.reparse_tag != 0 && t.reparse_tag != tag)) {
            add(FindingLevel::problem, "reparse-entry-stale",
                "$Reparse has an entry (tag " + hex(tag, 8) + "h) for MFT record " + std::to_string(target) +
                    ", which has no such reparse point",
                e.offset);
            return;
        }
        found.insert(target);
    });
    for (u64 n = 0; n < record_count_; ++n) {
        if (live_base(n) && records_[static_cast<usize>(n)].has_reparse && found.count(n) == 0) {
            add(FindingLevel::problem, "reparse-entry-missing",
                describe(n) + " has a reparse point that $Extend/$Reparse does not have", record_offset(n));
        }
    }
}

/// Walks $O: each entry (an object ID with the file reference in its data) must name a record with that object ID.
/// Each record with an object ID must have an entry.
void NtfsChecker::check_object_id_index(u64 record) {
    if (!live_base(record)) {
        return;
    }
    load_attributes(record);
    std::set<u64> found;
    walk_index(record, u"$O", [&](const NtfsIndexEntry& e) {
        if (e.key.size() < 16 || e.data.size() < 8) {
            add(FindingLevel::problem, "object-id-stale", "$ObjId has an entry that is too short", e.offset);
            return;
        }
        const u64 target = le64(e.data.data()) & kRecordMask;
        if (!live_base(target) || !records_[static_cast<usize>(target)].has_object_id ||
            !std::equal(e.key.begin(), e.key.begin() + 16, records_[static_cast<usize>(target)].object_id.begin())) {
            add(FindingLevel::problem, "object-id-stale",
                "$ObjId has an entry for MFT record " + std::to_string(target) + ", which has no such object ID",
                e.offset);
            return;
        }
        found.insert(target);
    });
    for (u64 n = 0; n < record_count_; ++n) {
        if (live_base(n) && records_[static_cast<usize>(n)].has_object_id && found.count(n) == 0) {
            add(FindingLevel::warning, "object-id-missing",
                describe(n) + " has an object ID that $Extend/$ObjId does not have", record_offset(n));
        }
    }
}

/// Reads the size of the $J stream of $UsnJrnl; the USN of a file is an offset in $J, so it must be before its end.
void NtfsChecker::check_usn(u64 record) {
    if (!live_base(record)) {
        return;
    }
    load_attributes(record);
    const auto journal = kept(record, kAttrData, u"$J");
    if (!journal) {
        add(FindingLevel::problem, "usn-journal", "$UsnJrnl has no $J stream", record_offset(record));
        return;
    }
    for (u64 n = 0; n < record_count_; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (live_base(n) && info.usn > journal->size) {
            add(FindingLevel::warning, "usn-past-journal",
                describe(n) + " has the USN " + std::to_string(info.usn) + ", after the end of the change journal (" +
                    std::to_string(journal->size) + " bytes)",
                record_offset(n));
        }
    }
}

/// Goes through the folders from the root by the entries of their $I30 indexes. A base record with names, each of
/// them in the index of its parent, that the walk does not reach is in a part of the tree that is cut from the root
/// (for example a loop of folders). Names that no index has are findings of check_names().
void NtfsChecker::check_reachability() {
    if (!live_base(kRecordRoot)) {
        return;
    }
    std::vector<u64> todo{kRecordRoot};
    records_[static_cast<usize>(kRecordRoot)].reached = true;
    while (!todo.empty()) {
        const u64 folder = todo.back();
        todo.pop_back();
        const auto it = children_.find(folder);
        if (it == children_.end()) {
            continue;
        }
        for (const u64 child : it->second) {
            auto& c = records_[static_cast<usize>(child)];
            if (!c.reached) {
                c.reached = true;
                if (c.has_index) {
                    todo.push_back(child);
                }
            }
        }
    }
    for (u64 n = 0; n < record_count_; ++n) {
        const auto& info = records_[static_cast<usize>(n)];
        if (!live_base(n) || info.reached || info.names.empty() || (n >= kSystemRecords && n < kFirstUserRecord)) {
            continue;
        }
        const bool all_indexed =
            std::all_of(info.names.begin(), info.names.end(), [](const NtfsNameInfo& name) { return name.indexed; });
        if (all_indexed) {
            add(FindingLevel::problem, "unreachable",
                describe(n) +
                    " is in a folder that the root folder does not reach (a loop of folders, or a folder "
                    "that no folder lists)",
                record_offset(n));
        }
    }
}

/// Reads the first bytes of hiberfil.sys in the root folder: "hibr" or "wake" (in any case) mark the memory image of a
/// Windows that is hibernated or was shut down with Fast Startup. Windows expects the volume as it left it.
void NtfsChecker::check_hibernation() {
    const auto file = child_of(kRecordRoot, u"hiberfil.sys");
    if (!file || !live_base(*file)) {
        return;
    }
    load_attributes(*file);
    const auto data = kept(*file, kAttrData, u"");
    if (!data || data->size < 4) {
        return;
    }
    auto head = value_of(*data, 4);
    if (!head.ok() || head.value().size() < 4) {
        return;
    }
    std::string magic(head.value().begin(), head.value().begin() + 4);
    std::transform(magic.begin(), magic.end(), magic.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
    if (magic == "hibr" || magic == "wake") {
        add(FindingLevel::warning, "windows-hibernated",
            "hiberfil.sys holds the memory image of a hibernated Windows (or of Fast Startup): a change of the volume "
            "can be lost or can damage it when Windows starts again",
            record_offset(*file));
    }
}

/// $EA_INFORMATION gives the packed size of the extended attributes and the number that a program must know; the
/// entries of $EA follow each other by their next-entry offsets to the end of the value.
void NtfsChecker::check_ea(u64 n, std::span<const u8> info, std::span<const u8> ea) {
    if (info.empty() != ea.empty() || (!info.empty() && info.size() < 8)) {
        add(FindingLevel::problem, "ea-chain",
            "MFT record " + std::to_string(n) + " has $EA_INFORMATION and $EA that do not go together",
            record_offset(n));
        return;
    }
    u32 need = 0;
    usize at = 0;
    while (at < ea.size()) {
        if (at + 8 > ea.size()) {
            break;
        }
        const u32 next = le32(ea.data() + at);
        const u8 flags = ea[at + 4];
        const usize name_length = ea[at + 5];
        const usize value_length = le16(ea.data() + at + 6);
        const usize used = 8 + name_length + 1 + value_length;
        if (used > ea.size() - at || (next != 0 && next < used)) {
            add(FindingLevel::problem, "ea-chain",
                "MFT record " + std::to_string(n) + " has an extended attribute that is not valid", record_offset(n));
            return;
        }
        need += (flags & kEaNeed) != 0 ? 1U : 0U;
        if (next == 0) {
            at = ea.size();
            break;
        }
        at += next;
    }
    if (at != ea.size() || need != le16(info.data() + 2)) {
        add(FindingLevel::problem, "ea-chain",
            "MFT record " + std::to_string(n) + " has an $EA chain that does not agree with $EA_INFORMATION",
            record_offset(n));
    }
}

/// A reparse point has the tag, the length of its data, two reserved bytes, a GUID for a tag that is not of
/// Microsoft, and the data.
void NtfsChecker::check_reparse_value(u64 n, std::span<const u8> v, u64 offset) {
    auto& info = records_[static_cast<usize>(n)];
    info.has_reparse = true;
    if (v.size() < 8) {
        add(FindingLevel::problem, "reparse-invalid", describe(n) + " has a $REPARSE_POINT that is too short", offset);
        return;
    }
    info.reparse_tag = le32(v.data());
    const usize header = (info.reparse_tag & kReparseMicrosoft) != 0 ? 8 : 24;
    if (header + le16(v.data() + 4) != v.size()) {
        add(FindingLevel::problem, "reparse-invalid",
            describe(n) + " has a $REPARSE_POINT whose data length does not agree with its size", offset);
    }
}

/// Reads each compressed unnamed $DATA through read_ntfs_stream(), which expands each compression unit with LZNT1.
void NtfsChecker::check_compressed_data() {
    std::sort(compressed_.begin(), compressed_.end());
    compressed_.erase(std::unique(compressed_.begin(), compressed_.end()), compressed_.end());
    std::vector<u8> buffer(u64{1} << 16U);
    for (const u64 n : compressed_) {
        if (stopped()) {
            return;
        }
        load_attributes(n);
        const auto data = kept(n, kAttrData, u"");
        if (!data || data->resident) {
            continue;
        }
        NtfsStream s;
        s.size = data->size;
        s.initialized = data->initialized;
        s.runs = data->runs;
        s.compressed = data->compression_unit != 0;
        s.compression_unit = u32{1} << data->compression_unit;
        u64 unit = ~u64{0};
        std::vector<u8> cache;
        for (u64 at = 0; at < s.size; at += buffer.size()) {
            auto got = read_ntfs_stream(source(), static_cast<u32>(cluster_bytes_), s, at, buffer, unit, cache);
            if (!got.ok()) {
                add(FindingLevel::problem, "compressed-unit",
                    describe(n) + " has compressed data that does not expand at byte " + std::to_string(at) + ": " +
                        got.error().message,
                    record_offset(n));
                break;
            }
        }
    }
}

}  // namespace dc::fs::detail
