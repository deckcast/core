// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The WIM splitter, from the Microsoft document "Windows Imaging File Format (WIM)": the WIMHEADER_V1_PACKED header,
// the RESHDR_DISK_SHORT resource headers, the lookup table of RESHDR_DISK entries and the section "Split (Spanned)
// WIM". The order of the resources in the parts and the fields of the part headers were compared with parts that
// DISM /Split-Image made.

#include <deckcast/fs/wim_split.hpp>

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace dc::fs {

namespace {

/// The size of the header.
constexpr usize kHeaderBytes = 0xD0;
/// The size of a lookup table entry (RESHDR_DISK).
constexpr usize kEntryBytes = 50;
/// The header flags.
constexpr u32 kHeaderSpanned = 0x08;
/// The resource flags.
constexpr u8 kResourceFree = 0x01;
constexpr u8 kResourceMetadata = 0x02;
constexpr u8 kResourceCompressed = 0x04;
constexpr u8 kResourceSpanned = 0x08;
/// The offsets of the header fields.
constexpr usize kFlagsAt = 0x10;
constexpr usize kGuidAt = 0x18;
constexpr usize kPartAt = 0x28;
constexpr usize kTotalAt = 0x2A;
constexpr usize kLookupAt = 0x30;
constexpr usize kXmlAt = 0x48;
constexpr usize kBootAt = 0x60;
constexpr usize kBootIndexAt = 0x78;
constexpr usize kIntegrityAt = 0x7C;

/// Reads a little-endian value of n bytes.
u64 get(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v |= u64{p[i]} << (8 * i);
    }
    return v;
}

/// Writes a little-endian value of n bytes.
void put(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
    }
}

/// A resource header (RESHDR_DISK_SHORT): the stored size, the flags, the offset and the original size.
struct ResourceHeader {
    u64 size{0};      ///< The stored (compressed) size.
    u8 flags{0};      ///< The RESHDR_FLAG values.
    u64 offset{0};    ///< The offset in the file.
    u64 original{0};  ///< The original size.
};

/// Reads a resource header of 24 bytes.
ResourceHeader read_header(const u8* p) noexcept {
    return {get(p, 7), p[7], get(p + 8, 8), get(p + 16, 8)};
}

/// Writes a resource header of 24 bytes.
void write_header(u8* p, const ResourceHeader& h) noexcept {
    put(p, h.size, 7);
    p[7] = h.flags;
    put(p + 8, h.offset, 8);
    put(p + 16, h.original, 8);
}

/// A piece of a part: bytes of the part itself, or a range of the image.
struct Segment {
    u64 at{0};              ///< The offset in the part.
    u64 length{0};          ///< The size.
    u64 source{0};          ///< The offset in the image, when bytes is empty.
    std::vector<u8> bytes;  ///< The bytes, for the header, the lookup table and the XML data.
};

/// The pieces of one part, in order, and the reader of the image.
struct Plan {
    std::vector<Segment> segments;  ///< The pieces, without gaps.
    FatReader image;                ///< Reads the image.
};

/// Reads bytes of a part from its plan.
Result<void> read_part(const Plan& plan, u64 offset, std::span<u8> out) {
    auto it = std::upper_bound(plan.segments.begin(), plan.segments.end(), offset,
                               [](u64 o, const Segment& s) { return o < s.at; });
    if (it == plan.segments.begin()) {
        return fail(ErrorCode::invalid_argument, "The read is outside the WIM part");
    }
    --it;
    usize done = 0;
    while (done < out.size()) {
        if (it == plan.segments.end()) {
            return fail(ErrorCode::invalid_argument, "The read is outside the WIM part");
        }
        const u64 inside = offset + done - it->at;
        const usize n = static_cast<usize>(std::min<u64>(it->length - inside, out.size() - done));
        if (it->bytes.empty()) {
            if (auto r = plan.image(it->source + inside, out.subspan(done, n)); !r.ok()) {
                return r;
            }
        } else {
            std::memcpy(out.data() + done, it->bytes.data() + inside, n);
        }
        done += n;
        ++it;
    }
    return {};
}

/// Reads a range of the image into a vector.
Result<std::vector<u8>> read_range(const FatReader& read, u64 offset, u64 size) {
    std::vector<u8> bytes(static_cast<usize>(size));
    if (size > 0) {
        if (auto r = read(offset, bytes); !r.ok()) {
            return r.error();
        }
    }
    return bytes;
}

/// One resource of the lookup table: its header and the rest of the entry (part, count and hash).
struct Resource {
    ResourceHeader header;      ///< The location in the image.
    std::array<u8, 26> rest{};  ///< The part number, the reference count and the SHA-1 hash.
};

}  // namespace

/// Plans the parts: reads the header, the lookup table and the XML data, and puts the resources in the parts.
Result<std::vector<WimPart>> split_wim(u64 wim_size, FatReader read, std::string_view base_name,
                                       const WimSplitOptions& options) {
    if (!read || wim_size < kHeaderBytes) {
        return fail(ErrorCode::parse, "The file is not a WIM image");
    }
    auto header_bytes = read_range(read, 0, kHeaderBytes);
    if (!header_bytes.ok()) {
        return header_bytes.error();
    }
    const auto& h = header_bytes.value();
    if (std::memcmp(h.data(), "MSWIM\0\0\0", 8) != 0 || get(&h[8], 4) != kHeaderBytes) {
        return fail(ErrorCode::parse, "The file is not a WIM image");
    }
    const u32 flags = static_cast<u32>(get(&h[kFlagsAt], 4));
    if ((flags & kHeaderSpanned) != 0 || get(&h[kTotalAt], 2) > 1) {
        return fail(ErrorCode::unsupported, "The WIM image is already split");
    }
    const auto lookup = read_header(&h[kLookupAt]);
    const auto xml = read_header(&h[kXmlAt]);
    const auto boot = read_header(&h[kBootAt]);
    const u32 boot_index = static_cast<u32>(get(&h[kBootIndexAt], 4));
    if ((lookup.flags & kResourceCompressed) != 0 || lookup.size % kEntryBytes != 0 ||
        lookup.offset + lookup.size > wim_size || (xml.flags & kResourceCompressed) != 0 ||
        xml.offset + xml.size > wim_size) {
        return fail(ErrorCode::parse, "The WIM image has a bad lookup table or XML data");
    }
    auto table = read_range(read, lookup.offset, lookup.size);
    if (!table.ok()) {
        return table.error();
    }
    auto xml_bytes = read_range(read, xml.offset, xml.size);
    if (!xml_bytes.ok()) {
        return xml_bytes.error();
    }

    // The resources: the metadata resources first, then the file resources, each in the order of the table.
    std::vector<Resource> metadata;
    std::vector<Resource> files;
    for (usize at = 0; at < table.value().size(); at += kEntryBytes) {
        Resource r;
        r.header = read_header(&table.value()[at]);
        std::memcpy(r.rest.data(), &table.value()[at + 24], r.rest.size());
        if ((r.header.flags & kResourceFree) != 0) {
            continue;
        }
        if ((r.header.flags & ~(kResourceMetadata | kResourceCompressed | kResourceSpanned)) != 0) {
            return fail(ErrorCode::unsupported, "The WIM image has solid resources (an ESD image); it cannot be split");
        }
        if (r.header.offset + r.header.size > wim_size) {
            return fail(ErrorCode::parse, "A WIM resource is outside the file");
        }
        ((r.header.flags & kResourceMetadata) != 0 ? metadata : files).push_back(r);
    }
    if (metadata.empty()) {
        return fail(ErrorCode::parse, "The WIM image has no image");
    }

    // The parts: a part gets the next resource while the part, with its lookup table and the XML data, fits.
    const auto part_bytes = [&](u64 data, usize entries) {
        return kHeaderBytes + data + entries * kEntryBytes + xml.size;
    };
    std::vector<std::vector<Resource>> parts(1, metadata);
    u64 data = 0;
    for (const auto& r : metadata) {
        data += r.header.size;
    }
    if (part_bytes(data, metadata.size()) > options.max_part_bytes) {
        return fail(ErrorCode::unsupported, "The metadata of the WIM image does not fit in one part");
    }
    for (const auto& r : files) {
        if (part_bytes(r.header.size, 1) > options.max_part_bytes) {
            return fail(ErrorCode::unsupported, "A WIM resource is too large for one part");
        }
        if (part_bytes(data + r.header.size, parts.back().size() + 1) > options.max_part_bytes) {
            parts.emplace_back();
            data = 0;
        }
        parts.back().push_back(r);
        data += r.header.size;
    }
    if (parts.size() > 0xFFFF) {
        return fail(ErrorCode::unsupported, "The WIM image needs too many parts");
    }

    std::array<u8, 16> guid = options.guid;
    if (std::all_of(guid.begin(), guid.end(), [](u8 b) { return b == 0; })) {
        for (usize i = 0; i < guid.size(); ++i) {
            guid[i] = static_cast<u8>(h[kGuidAt + i] ^ 0x5A);
        }
    }

    std::vector<WimPart> out;
    for (usize p = 0; p < parts.size(); ++p) {
        auto plan = std::make_shared<Plan>();
        plan->image = read;
        u64 at = kHeaderBytes;
        std::vector<u8> new_table;
        ResourceHeader new_boot;
        for (const auto& r : parts[p]) {
            if (r.header.size > 0) {
                plan->segments.push_back({at, r.header.size, r.header.offset, {}});
            }
            ResourceHeader moved = r.header;
            moved.offset = at;
            std::array<u8, kEntryBytes> entry{};
            write_header(entry.data(), moved);
            std::memcpy(entry.data() + 24, r.rest.data(), r.rest.size());
            put(entry.data() + 24, p + 1, 2);
            new_table.insert(new_table.end(), entry.begin(), entry.end());
            if (boot_index != 0 && (r.header.flags & kResourceMetadata) != 0 && r.header.offset == boot.offset) {
                new_boot = moved;
            }
            at += r.header.size;
        }
        std::vector<u8> header = h;
        put(&header[kFlagsAt], flags | kHeaderSpanned, 4);
        std::memcpy(&header[kGuidAt], guid.data(), guid.size());
        put(&header[kPartAt], p + 1, 2);
        put(&header[kTotalAt], parts.size(), 2);
        ResourceHeader table_header = lookup;
        table_header.size = new_table.size();
        table_header.original = new_table.size();
        table_header.offset = at;
        write_header(&header[kLookupAt], table_header);
        ResourceHeader xml_header = xml;
        xml_header.offset = at + new_table.size();
        write_header(&header[kXmlAt], xml_header);
        write_header(&header[kBootAt], new_boot);
        write_header(&header[kIntegrityAt], {});
        plan->segments.insert(plan->segments.begin(), Segment{0, kHeaderBytes, 0, std::move(header)});
        const u64 table_size = new_table.size();
        if (table_size > 0) {
            plan->segments.push_back({at, table_size, 0, std::move(new_table)});
        }
        at += table_size;
        if (xml.size > 0) {
            plan->segments.push_back({at, xml.size, 0, xml_bytes.value()});
        }
        at += xml.size;

        WimPart part;
        part.name = std::string(base_name) + (p == 0 ? std::string() : std::to_string(p + 1)) + ".swm";
        part.size = at;
        part.read = [plan](u64 offset, std::span<u8> bytes) -> Result<void> { return read_part(*plan, offset, bytes); };
        out.push_back(std::move(part));
    }
    return out;
}

}  // namespace dc::fs
