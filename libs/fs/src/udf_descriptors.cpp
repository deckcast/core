// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "udf_descriptors.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace dc::fs::udf {

namespace {

/// The tag identifiers of ECMA-167.
enum Tag : u16 {
    kPrimary = 1,
    kAnchorTag = 2,
    kImplementationUse = 4,
    kPartition = 5,
    kLogicalVolume = 6,
    kUnallocated = 7,
    kTerminating = 8,
    kIntegrityTag = 9,
    kFileSet = 256,
    kFileId = 257,
    kFileEntry = 261,
};

/// The implementation identifier of DeckCast.
constexpr std::string_view kImplementation = "*DeckCast";
/// The domain identifier of UDF.
constexpr std::string_view kDomain = "*OSTA UDF Compliant";
/// The name of the character set CS0.
constexpr std::string_view kCs0 = "OSTA Compressed Unicode";
/// The permissions of a folder: read and execute for the owner, the group and others.
constexpr u32 kFolderPermissions = 0x2529;
/// The permissions of a file: read for the owner, the group and others.
constexpr u32 kFilePermissions = 0x2108;
/// The ICB strategy type 4: one direct entry.
constexpr u16 kStrategy4 = 4;
/// The file type of a folder in the ICB tag.
constexpr u8 kTypeFolder = 4;
/// The file type of a file in the ICB tag.
constexpr u8 kTypeFile = 5;
/// The size of most volume descriptors.
constexpr usize kDescriptorBytes = 512;

/// Writes a little-endian 16-bit value.
void le16(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8U);
}

/// Writes a little-endian 32-bit value.
void le32(u8* p, u32 v) noexcept {
    le16(p, v & 0xFFFFU);
    le16(p + 2, v >> 16U);
}

/// Writes a little-endian 64-bit value.
void le64(u8* p, u64 v) noexcept {
    le32(p, static_cast<u32>(v));
    le32(p + 4, static_cast<u32>(v >> 32U));
}

/// Fills the 16-byte tag of a descriptor of size bytes: the CRC of the bytes after the tag, then the checksum of
/// the tag.
void finish_tag(u8* d, usize size, u16 id, const Volume& v, u32 location) noexcept {
    le16(d, id);
    le16(d + 2, v.descriptor_version());
    d[5] = 0;
    le16(d + 6, 1);
    le16(d + 8, crc16(std::span<const u8>(d + 16, size - 16)));
    le16(d + 10, static_cast<u32>(size - 16));
    le32(d + 12, location);
    u32 sum = 0;
    for (usize i = 0; i < 16; ++i) {
        if (i != 4) {
            sum += d[i];
        }
    }
    d[4] = static_cast<u8>(sum);
}

/// Writes a 32-byte entity identifier with an 8-byte suffix.
void put_regid(u8* p, std::string_view id, std::span<const u8> suffix) noexcept {
    p[0] = 0;
    std::memcpy(p + 1, id.data(), std::min<usize>(id.size(), 23));
    std::memcpy(p + 24, suffix.data(), std::min<usize>(suffix.size(), 8));
}

/// Writes the domain identifier: "*OSTA UDF Compliant" with the revision.
void put_domain(u8* p, const Volume& v) noexcept {
    std::array<u8, 8> suffix{};
    le16(suffix.data(), v.revision);
    put_regid(p, kDomain, suffix);
}

/// Writes the implementation identifier of DeckCast.
void put_implementation(u8* p) noexcept {
    put_regid(p, kImplementation, {});
}

/// Writes a UDF identifier, such as "*UDF LV Info", with the revision.
void put_udf_id(u8* p, std::string_view id, const Volume& v) noexcept {
    std::array<u8, 8> suffix{};
    le16(suffix.data(), v.revision);
    put_regid(p, id, suffix);
}

/// Writes a 64-byte character set specification of CS0.
void put_charspec(u8* p) noexcept {
    p[0] = 0;
    std::memcpy(p + 1, kCs0.data(), kCs0.size());
}

/// Encodes UTF-16 text in OSTA compressed Unicode, cut to at most max_bytes with the compression ID.
std::vector<u8> encode(const std::u16string& text, usize max_bytes) {
    if (text.empty() || max_bytes < 2) {
        return {};
    }
    const bool wide = std::any_of(text.begin(), text.end(), [](char16_t c) { return c > 0xFF; });
    std::vector<u8> out{static_cast<u8>(wide ? 16 : 8)};
    for (const char16_t c : text) {
        const usize need = wide ? 2 : 1;
        if (out.size() + need > max_bytes) {
            break;
        }
        if (wide) {
            out.push_back(static_cast<u8>(c >> 8U));
        }
        out.push_back(static_cast<u8>(c));
    }
    return out;
}

/// Writes a d-string field of n bytes: the encoded text, then its length in the last byte.
void put_dstring(u8* p, usize n, std::string_view text) {
    const std::vector<u8> bytes = encode(utf8_to_utf16(text), n - 1);
    std::memcpy(p, bytes.data(), bytes.size());
    p[n - 1] = static_cast<u8>(bytes.size());
}

/// Writes a 12-byte timestamp in local time with the offset from UTC. A date that is not set gives the
/// recording date of the volume.
void put_timestamp(u8* p, const DateTime& date, const Volume& v) noexcept {
    const DateTime& d = date.valid() ? date : v.recorded;
    if (!d.valid()) {
        return;
    }
    le16(p, (1U << 12U) | (static_cast<u32>(d.utc_offset_min) & 0x0FFFU));
    le16(p + 2, static_cast<u32>(d.year));
    p[4] = static_cast<u8>(d.month);
    p[5] = static_cast<u8>(d.day);
    p[6] = static_cast<u8>(d.hour);
    p[7] = static_cast<u8>(d.minute);
    p[8] = static_cast<u8>(d.second);
}

/// Writes an extent descriptor: a length in bytes and a block of the session, as an absolute sector.
void put_extent(u8* p, u64 bytes, u64 block, const Volume& v) noexcept {
    le32(p, static_cast<u32>(bytes));
    le32(p + 4, static_cast<u32>(v.session_start + block));
}

/// Writes a long allocation descriptor of one block in a partition, with the unique ID in its implementation use.
void put_long_ad(u8* p, u32 block, u64 unique_id, u16 partition) noexcept {
    le32(p, kBlock);
    le32(p + 4, block);
    le16(p + 8, partition);
    le32(p + 12, static_cast<u32>(unique_id));
}

/// Gives the 128-byte volume set identifier: 16 hex digits from the recording date and the label, then the
/// volume set of the header, as UDF asks.
std::string volume_set_id(const Volume& v) {
    const DateTime& d = v.recorded;
    const u32 time =
        static_cast<u32>((((d.year * 12 + d.month) * 31 + d.day) * 24 + d.hour) * 3600 + d.minute * 60 + d.second);
    const std::string& label = v.header.label;
    const u16 a = crc16(std::span<const u8>(reinterpret_cast<const u8*>(label.data()), label.size()));
    const std::string& set = v.header.volume_set;
    const u16 b = crc16(std::span<const u8>(reinterpret_cast<const u8*>(set.data()), set.size()));
    std::array<char, 17> hex{};
    (void)std::snprintf(hex.data(), hex.size(), "%08X%04X%04X", time, a, b);
    return std::string(hex.data(), 16) + (set.empty() ? label : set);
}

}  // namespace

/// Reads the next code point of a UTF-8 text. A bad sequence gives U+FFFD and moves one byte.
u32 next_code_point(std::string_view s, usize& i) noexcept {
    const auto b0 = static_cast<u8>(s[i]);
    usize n = 0;
    u32 cp = 0;
    if (b0 < 0x80) {
        ++i;
        return b0;
    }
    if ((b0 & 0xE0U) == 0xC0) {
        n = 1;
        cp = b0 & 0x1FU;
    } else if ((b0 & 0xF0U) == 0xE0) {
        n = 2;
        cp = b0 & 0x0FU;
    } else if ((b0 & 0xF8U) == 0xF0) {
        n = 3;
        cp = b0 & 0x07U;
    } else {
        ++i;
        return 0xFFFD;
    }
    if (i + n >= s.size()) {
        ++i;
        return 0xFFFD;
    }
    for (usize k = 1; k <= n; ++k) {
        const auto b = static_cast<u8>(s[i + k]);
        if ((b & 0xC0U) != 0x80) {
            ++i;
            return 0xFFFD;
        }
        cp = (cp << 6U) | (b & 0x3FU);
    }
    i += n + 1;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return 0xFFFD;
    }
    return cp;
}

/// Reads each code point and writes it as one or two UTF-16 units.
std::u16string utf8_to_utf16(std::string_view s) {
    std::u16string out;
    usize i = 0;
    while (i < s.size()) {
        const u32 cp = next_code_point(s, i);
        if (cp >= 0x10000) {
            const u32 v = cp - 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (v >> 10U)));
            out.push_back(static_cast<char16_t>(0xDC00 + (v & 0x3FFU)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

/// Computes the CRC a byte at a time with a table of 256 values.
u16 crc16(std::span<const u8> bytes) noexcept {
    static constexpr std::array<u16, 256> kTable = [] {
        std::array<u16, 256> t{};
        for (u32 n = 0; n < 256; ++n) {
            u32 crc = n << 8U;
            for (int i = 0; i < 8; ++i) {
                crc = (crc & 0x8000U) != 0 ? (crc << 1U) ^ 0x1021U : crc << 1U;
            }
            t[n] = static_cast<u16>(crc);
        }
        return t;
    }();
    u16 crc = 0;
    for (const u8 b : bytes) {
        crc = static_cast<u16>((crc << 8U) ^ kTable[((crc >> 8U) ^ b) & 0xFFU]);
    }
    return crc;
}

/// Encodes the name, and gives nothing when it does not fit in 255 bytes.
std::vector<u8> name_bytes(std::string_view name) {
    const std::u16string text = utf8_to_utf16(name);
    std::vector<u8> out = encode(text, 255);
    const usize units = out.empty() ? 0 : (out[0] == 16 ? (out.size() - 1) / 2 : out.size() - 1);
    if (units != text.size()) {
        return {};
    }
    return out;
}

/// Adds the 38 fixed bytes and the name, and rounds up to 4 bytes.
usize file_id_length(usize name_bytes) noexcept {
    return (38 + name_bytes + 3) & ~usize{3};
}

/// Writes the three descriptors of 2048 bytes each.
void write_recognition(std::span<u8> blocks, const Volume& v) {
    const std::array<std::string_view, 3> ids{"BEA01", v.revision >= 0x0200 ? "NSR03" : "NSR02", "TEA01"};
    for (usize i = 0; i < ids.size(); ++i) {
        u8* d = blocks.data() + i * kBlock;
        d[0] = 0;
        std::memcpy(d + 1, ids[i].data(), 5);
        d[6] = 1;
    }
}

/// Points to the main and the reserve sequences.
void write_anchor(std::span<u8> block, u64 at, const Volume& v) {
    u8* d = block.data();
    put_extent(d + 16, kVdsBlocks * kBlock, kMainVds, v);
    put_extent(d + 24, kVdsBlocks * kBlock, kReserveVds, v);
    finish_tag(d, kDescriptorBytes, kAnchorTag, v, static_cast<u32>(v.session_start + at));
}

/// Writes the six descriptors in consecutive blocks, with the sequence numbers 0 to 4.
void write_sequence(std::span<u8> blocks, u64 at, const Volume& v) {
    const VolumeHeader& h = v.header;
    const auto loc = [&](u64 i) { return static_cast<u32>(v.session_start + at + i); };
    const auto block = [&](u64 i) { return blocks.data() + i * kBlock; };

    // The primary volume descriptor.
    u8* d = block(0);
    le32(d + 16, 0);
    le32(d + 20, 0);
    put_dstring(d + 24, 32, h.label);
    le16(d + 56, 1);
    le16(d + 58, 1);
    le16(d + 60, 2);
    le16(d + 62, 3);
    le32(d + 64, 1);
    le32(d + 68, 1);
    put_dstring(d + 72, 128, volume_set_id(v));
    put_charspec(d + 200);
    put_charspec(d + 264);
    put_regid(d + 344, h.application, {});
    put_timestamp(d + 376, h.created, v);
    put_implementation(d + 388);
    finish_tag(d, kDescriptorBytes, kPrimary, v, loc(0));

    // The implementation use volume descriptor with the logical volume information.
    d = block(1);
    le32(d + 16, 1);
    put_udf_id(d + 20, "*UDF LV Info", v);
    put_charspec(d + 52);
    put_dstring(d + 116, 128, h.label);
    put_dstring(d + 244, 36, h.publisher);
    put_dstring(d + 280, 36, h.preparer);
    put_implementation(d + 352);
    finish_tag(d, kDescriptorBytes, kImplementationUse, v, loc(1));

    // The partition descriptor: partition 0, read only, after the first anchor.
    d = block(2);
    le32(d + 16, 2);
    le16(d + 20, 1);
    le16(d + 22, 0);
    put_regid(d + 24, v.revision >= 0x0200 ? "+NSR03" : "+NSR02", {});
    le32(d + 184, 1);
    le32(d + 188, static_cast<u32>(v.session_start + kPartitionStart));
    le32(d + 192, v.partition_length);
    put_implementation(d + 196);
    finish_tag(d, kDescriptorBytes, kPartition, v, loc(2));

    // The logical volume descriptor with one type 1 partition map.
    d = block(3);
    le32(d + 16, 3);
    put_charspec(d + 20);
    put_dstring(d + 84, 128, h.label);
    le32(d + 212, kBlock);
    put_domain(d + 216, v);
    put_long_ad(d + 248, 0, 0, v.entry_partition());
    le32(d + 264, v.metadata() ? 70 : 6);
    le32(d + 268, v.metadata() ? 2 : 1);
    put_implementation(d + 272);
    put_extent(d + 432, kIntegrityBlocks * kBlock, kIntegrity, v);
    d[440] = 1;
    d[441] = 6;
    le16(d + 442, 1);
    le16(d + 444, 0);
    if (v.metadata()) {
        // The type 2 map of the metadata partition on partition 0, with a duplicate (mirror) and no bitmap.
        u8* m = d + 446;
        m[0] = 2;
        m[1] = 64;
        put_udf_id(m + 4, "*UDF Metadata Partition", v);
        le16(m + 36, 1);
        le16(m + 38, 0);
        le32(m + 40, v.metadata_file);
        le32(m + 44, v.metadata_mirror);
        le32(m + 48, 0xFFFFFFFF);
        le32(m + 52, kMetadataUnit);
        le16(m + 56, kMetadataUnit);
        m[58] = 1;
    }
    finish_tag(d, v.metadata() ? 446 + 64 : 446, kLogicalVolume, v, loc(3));

    // The unallocated space descriptor: no free space on a read-only volume.
    d = block(4);
    le32(d + 16, 4);
    finish_tag(d, 24, kUnallocated, v, loc(4));

    d = block(5);
    finish_tag(d, kDescriptorBytes, kTerminating, v, loc(5));
}

/// Writes a closed integrity descriptor with the counts of the volume.
void write_integrity(std::span<u8> blocks, const Volume& v) {
    u8* d = blocks.data();
    put_timestamp(d + 16, v.recorded, v);
    le32(d + 28, 1);
    le64(d + 40, v.next_unique_id);
    le32(d + 72, 1);
    le32(d + 76, 46);
    le32(d + 80, 0);
    le32(d + 84, v.partition_length);
    u8* use = d + 88;
    put_implementation(use);
    le32(use + 32, v.files);
    le32(use + 36, v.folders);
    le16(use + 40, v.revision);
    le16(use + 42, v.revision);
    le16(use + 44, v.revision);
    finish_tag(d, 88 + 46, kIntegrityTag, v, static_cast<u32>(v.session_start + kIntegrity));
    finish_tag(blocks.data() + kBlock, kDescriptorBytes, kTerminating, v,
               static_cast<u32>(v.session_start + kIntegrity + 1));
}

/// Writes the file set descriptor with the root folder, and the terminating descriptor after it.
void write_file_set(std::span<u8> blocks, const Volume& v) {
    const VolumeHeader& h = v.header;
    u8* d = blocks.data();
    put_timestamp(d + 16, v.recorded, v);
    le16(d + 28, 3);
    le16(d + 30, 3);
    le32(d + 32, 1);
    le32(d + 36, 1);
    put_charspec(d + 48);
    put_dstring(d + 112, 128, h.label);
    put_charspec(d + 240);
    put_dstring(d + 304, 32, h.label);
    put_dstring(d + 336, 32, h.copyright_file);
    put_dstring(d + 368, 32, h.abstract_file);
    put_long_ad(d + 400, v.root_entry, 0, v.entry_partition());
    put_domain(d + 416, v);
    finish_tag(d, kDescriptorBytes, kFileSet, v, 0);
    finish_tag(blocks.data() + kBlock, kDescriptorBytes, kTerminating, v, 1);
}

/// Writes the ICB tag, the owner, the permissions, the dates and the short allocation descriptors.
void write_file_entry(std::span<u8> block, const FileEntryInfo& e, const Volume& v) {
    u8* d = block.data();
    le16(d + 16 + 4, kStrategy4);
    le16(d + 16 + 8, 1);
    d[16 + 11] = e.type != 0 ? e.type : (e.folder ? kTypeFolder : kTypeFile);
    const bool long_ads = e.descriptors == Descriptors::long_ad;
    le16(d + 16 + 18, long_ads ? 1 : 0);
    le32(d + 36, 0xFFFFFFFF);
    le32(d + 40, 0xFFFFFFFF);
    le32(d + 44, e.folder ? kFolderPermissions : kFilePermissions);
    le16(d + 48, e.links);
    le64(d + 56, e.size);
    u64 recorded = 0;
    for (const ShortExtent& x : e.extents) {
        recorded += (static_cast<u64>(x.bytes) + kBlock - 1) / kBlock;
    }
    le64(d + 64, recorded);
    put_timestamp(d + 72, e.modified, v);
    put_timestamp(d + 84, e.modified, v);
    put_timestamp(d + 96, e.modified, v);
    le32(d + 108, 1);
    put_implementation(d + 128);
    le64(d + 160, e.unique_id);
    le32(d + 168, 0);
    const usize ad_bytes = long_ads ? 16 : 8;
    le32(d + 172, static_cast<u32>(e.extents.size() * ad_bytes));
    u8* ad = d + kFileEntryBytes;
    for (const ShortExtent& x : e.extents) {
        le32(ad, x.bytes);
        le32(ad + 4, x.block);
        ad += ad_bytes;
    }
    finish_tag(d, kFileEntryBytes + e.extents.size() * ad_bytes, kFileEntry, v, e.location);
}

/// Writes the version, the characteristics, the entry and the name, then the tag.
usize write_file_id(u8* p, const FileIdInfo& f, const Volume& v) {
    const usize len = file_id_length(f.name.size());
    std::memset(p, 0, len);
    le16(p + 16, 1);
    p[18] = f.characteristics;
    p[19] = static_cast<u8>(f.name.size());
    put_long_ad(p + 20, f.entry, f.unique_id, v.entry_partition());
    le16(p + 36, 0);
    std::memcpy(p + 38, f.name.data(), f.name.size());
    finish_tag(p, len, kFileId, v, f.location);
    return len;
}

}  // namespace dc::fs::udf
