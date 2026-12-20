// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "ewf_internal.hpp"
#include "le_bytes.hpp"
#include "text_codec.hpp"

#include <deckcast/base/cancel.hpp>
#include <deckcast/base/crypto.hpp>
#include <deckcast/base/hash.hpp>
#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/ewf.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>

namespace dc::fs {

using detail::le16;
using detail::le32;
using detail::le64;
using detail::put_le64;
using detail::utf16_bytes_to_utf8;

using namespace ewf;

namespace {

/// How a chunk is stored.
enum class ChunkKind : u8 {
    stored,   ///< The data, then an Adler-32 checksum.
    zlib,     ///< zlib data with its own checksum.
    pattern,  ///< No data: an 8-byte pattern fills the chunk (EWF2).
    bzip2,    ///< bzip2 data (EWF2); not read.
};

/// Where one chunk is.
struct ChunkRef {
    u32 segment{0};                     ///< The segment file.
    u64 offset{0};                      ///< The byte offset in the segment file, or the fill pattern.
    u32 size{0};                        ///< The stored bytes (with the checksum of a stored chunk), when known.
    ChunkKind kind{ChunkKind::stored};  ///< How the chunk is stored.
};

/// One open segment file.
struct SegmentFile {
    std::filesystem::path path;  ///< The path.
    std::ifstream stream;        ///< The open file.
    u64 size{0};                 ///< The size of the file.
};

/// Opens a segment file and gives its size.
Result<std::unique_ptr<SegmentFile>> open_segment(const std::filesystem::path& path) {
    auto seg = std::make_unique<SegmentFile>();
    seg->path = path;
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return fail(ErrorCode::not_found, "The EWF segment file " + path_to_utf8(path) + " was not found");
    }
    seg->size = size;
    seg->stream.open(path, std::ios::binary);
    if (!seg->stream) {
        return fail(ErrorCode::io, "Cannot open " + path_to_utf8(path));
    }
    return seg;
}

/// Reads bytes of a segment file. A read past the end gives parse (a short or damaged file).
Result<void> read_at(SegmentFile& seg, u64 offset, std::span<u8> out) {
    if (offset > seg.size || out.size() > seg.size - offset) {
        return fail(ErrorCode::parse, "The EWF segment file " + path_to_utf8(seg.path) + " is too short");
    }
    seg.stream.clear();
    seg.stream.seekg(static_cast<std::streamoff>(offset));
    seg.stream.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!seg.stream || static_cast<usize>(seg.stream.gcount()) != out.size()) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(seg.path));
    }
    return {};
}

/// Reads a metadata section of a known size into a new buffer.
Result<std::vector<u8>> read_block(SegmentFile& seg, u64 offset, u64 size) {
    if (size > kMaxMetadataBytes) {
        return fail(ErrorCode::parse, "A section of the EWF image is too large");
    }
    std::vector<u8> data(static_cast<usize>(size));
    if (auto r = read_at(seg, offset, data); !r.ok()) {
        return r.error();
    }
    return data;
}

/// Tells which kind of file a signature belongs to: 1 or 2 for the version, 0 for none. logical is set for L01 and
/// Lx01.
int signature_version(std::span<const u8> head, bool& logical) {
    logical = false;
    if (head.size() < 8) {
        return 0;
    }
    if (std::equal(kEvf1.begin(), kEvf1.end(), head.begin())) {
        return 1;
    }
    if (std::equal(kLvf1.begin(), kLvf1.end(), head.begin())) {
        logical = true;
        return 1;
    }
    if (std::equal(kEvf2.begin(), kEvf2.end(), head.begin())) {
        return 2;
    }
    if (std::equal(kLef2.begin(), kLef2.end(), head.begin())) {
        logical = true;
        return 2;
    }
    return 0;
}

/// Gives the path of segment file number of a set, with the case of the letters of the first file.
std::filesystem::path segment_path(const std::filesystem::path& first, usize number, int version, bool logical,
                                   bool smart) {
    std::string ext = ewf_segment_extension(number, version, logical, smart);
    const std::string first_ext = path_to_utf8(first.extension());
    const bool lower = first_ext.size() > 1 && first_ext[1] >= 'a' && first_ext[1] <= 'z';
    if (lower && !smart) {
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
    }
    auto path = first;
    path.replace_extension(path_from_utf8(ext));
    return path;
}

/// Gives the ltree text of an L01 ltree section: a 48-byte header, then UTF-16 little-endian text.
std::string ltree_text(std::span<const u8> data) {
    if (data.size() < 48) {
        return {};
    }
    const u64 size = le64(data.data() + 16);
    auto text = data.subspan(48);
    if (size > 0 && size < text.size()) {
        text = text.first(static_cast<usize>(size));
    }
    return utf16_bytes_to_utf8(text, false);
}

/// Gives the text of a serialized object of EWF2: zlib data or plain bytes, then UTF-16 with or without a byte
/// order mark.
std::string object_text(std::span<const u8> data) {
    if (data.size() >= 2 && data[0] == 0x78) {
        if (auto plain = ewf::inflate(data); plain.ok()) {
            return decode_text(plain.value());
        }
    }
    return decode_text(data);
}

}  // namespace

/// The open segment files and the place of each chunk.
struct EwfImage::Impl {
    std::vector<std::unique_ptr<SegmentFile>> segments;  ///< The segment files.
    std::vector<ChunkRef> chunks;                        ///< The chunks, in order.
    std::vector<u8> packed;                              ///< The stored bytes of the chunk that is read.
    std::vector<u8> cache;                               ///< The bytes of the chunk in the cache.
    u64 cached{std::numeric_limits<u64>::max()};         ///< The chunk in the cache.
    usize cached_bytes{0};                               ///< The bytes of the chunk in the cache.
    u64 media_bytes{0};                                  ///< The bytes of the media data.
    usize chunk_bytes{0};                                ///< The bytes of one chunk.

    /// Gives the bytes of a chunk of the media data: the chunk size, or less for the last chunk.
    [[nodiscard]] usize length_of(u64 chunk) const noexcept {
        const u64 start = chunk * chunk_bytes;
        if (start >= media_bytes) {
            return 0;
        }
        return static_cast<usize>(std::min<u64>(chunk_bytes, media_bytes - start));
    }
};

namespace {

/// The state of the parse of a set of segment files.
struct Parse {
    EwfInfo info;                  ///< The facts found so far.
    std::vector<ChunkRef> chunks;  ///< The chunks found so far.
    bool have_volume{false};       ///< A volume section was read.
    bool have_header2{false};      ///< A header2 section was read (it has the Unicode facts).
    bool have_case{false};         ///< An EWF2 case data section was read.
    bool table_bad{false};         ///< The last table section was damaged: use its table2 copy.
    u64 declared_chunks{0};        ///< The number of chunks that the volume or case data gives.
    u64 logical_bytes{0};          ///< The total bytes of logical evidence ("tb" of the "rec" category).
    std::string ltree;             ///< The ltree text.
    bool last{false};              ///< The done section was found.
};

/// Reads the volume section data (EnCase or SMART layout).
void parse_volume(std::span<const u8> d, Parse& p) {
    if (d.size() >= kVolumeBytes || (d.size() >= 64 && d.size() != kSmartVolumeBytes)) {
        p.info.media = static_cast<EwfMedia>(d[0]);
        p.declared_chunks = le32(d.data() + 4);
        p.info.sectors_per_chunk = le32(d.data() + 8);
        p.info.bytes_per_sector = le32(d.data() + 12);
        p.info.sectors = le64(d.data() + 16);
        p.info.media_flags = d[36];
        p.info.compression = d[52];
        if (d.size() >= 80) {
            std::copy_n(d.data() + 64, 16, p.info.set_id.begin());
        }
    } else if (d.size() >= 20) {
        p.declared_chunks = le32(d.data() + 4);
        p.info.sectors_per_chunk = le32(d.data() + 8);
        p.info.bytes_per_sector = le32(d.data() + 12);
        p.info.sectors = le32(d.data() + 16);
        if (d.size() >= 90 && std::memcmp(d.data() + 85, "SMART", 5) == 0) {
            p.info.smart = true;
        }
    }
    p.have_volume = true;
}

/// Reads a table section (version 1) and adds its chunks. sectors_end is the end of the sectors section before the
/// table; table_end is the end of the table section. Gives false when its checksums are bad.
bool parse_table1(std::span<const u8> d, u32 segment, u64 sectors_end, u64 table_start, u64 table_end, Parse& p) {
    if (d.size() < 24) {
        return false;
    }
    const u32 count = le32(d.data());
    const u64 base = le64(d.data() + 8);
    if (adler32(d.first(20)) != le32(d.data() + 20) || count == 0 || d.size() < 24 + usize{count} * 4) {
        return false;
    }
    const auto entries = d.subspan(24, usize{count} * 4);
    if (d.size() >= 28 + usize{count} * 4 && adler32(entries) != le32(d.data() + 24 + usize{count} * 4)) {
        return false;
    }
    std::vector<ChunkRef> found(count);
    for (u32 i = 0; i < count; ++i) {
        const u32 raw = le32(entries.data() + usize{i} * 4);
        found[i].segment = segment;
        found[i].offset = base + (raw & 0x7FFFFFFFU);
        found[i].kind = (raw & 0x80000000U) != 0 ? ChunkKind::zlib : ChunkKind::stored;
    }
    for (u32 i = 0; i < count; ++i) {
        u64 end = 0;
        if (i + 1 < count) {
            end = found[i + 1].offset;
        } else if (found[i].offset >= table_start) {
            end = table_end;  // EnCase 1 and SMART keep the chunks in the table section.
        } else {
            end = sectors_end;
        }
        found[i].size =
            end > found[i].offset ? static_cast<u32>(std::min<u64>(end - found[i].offset, kMaxChunkBytes)) : 0;
    }
    p.chunks.insert(p.chunks.end(), found.begin(), found.end());
    return true;
}

/// Reads the sections of one version 1 segment file.
Result<void> parse_segment1(SegmentFile& seg, u32 segment, Parse& p) {
    u64 off = kHeader1Bytes;
    u64 sectors_end = 0;
    std::array<u8, kDescriptor1Bytes> desc{};
    for (int guard = 0; guard < 1'000'000; ++guard) {
        if (auto r = read_at(seg, off, desc); !r.ok()) {
            return r;
        }
        if (adler32(std::span<const u8>(desc).first(72)) != le32(desc.data() + 72)) {
            return fail(ErrorCode::parse, "A section of " + path_to_utf8(seg.path) + " is damaged");
        }
        std::string type(reinterpret_cast<const char*>(desc.data()), 16);
        type.resize(std::strlen(type.c_str()));
        const u64 next = le64(desc.data() + 16);
        u64 size = le64(desc.data() + 24);
        if (size == 0 && next > off) {
            size = next - off;
        }
        const u64 data_off = off + kDescriptor1Bytes;
        const u64 data_size = size > kDescriptor1Bytes ? size - kDescriptor1Bytes : 0;
        const auto load = [&]() { return read_block(seg, data_off, std::min<u64>(data_size, seg.size - data_off)); };

        if (type == "header2" || type == "header") {
            if (type == "header2" || !p.have_header2) {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                auto plain = ewf::inflate(d.value());
                if (plain.ok()) {
                    apply_case(parse_main(decode_text(plain.value())), p.info.info);
                    p.have_header2 = p.have_header2 || type == "header2";
                } else if (plain.error().code == ErrorCode::unsupported) {
                    return plain.error();
                }
            }
        } else if (type == "volume" || type == "disk" || (type == "data" && !p.have_volume)) {
            if (!p.have_volume) {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                parse_volume(d.value(), p);
            }
        } else if (type == "sectors") {
            sectors_end = off + size;
        } else if (type == "table") {
            auto d = load();
            if (!d.ok()) {
                return d.error();
            }
            p.table_bad = !parse_table1(d.value(), segment, sectors_end, off, next > off ? next : off + size, p);
        } else if (type == "table2") {
            if (p.table_bad) {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                if (!parse_table1(d.value(), segment, sectors_end, off, next > off ? next : off + size, p)) {
                    return fail(ErrorCode::parse, "The chunk table of " + path_to_utf8(seg.path) + " is damaged");
                }
                p.table_bad = false;
            }
        } else if (type == "hash" || type == "digest") {
            auto d = load();
            if (!d.ok()) {
                return d.error();
            }
            const auto& b = d.value();
            if (b.size() >= 16 && !all_zero(std::span<const u8>(b).first(16))) {
                p.info.md5.emplace();
                std::copy_n(b.data(), 16, p.info.md5->begin());
            }
            if (type == "digest" && b.size() >= 36 && !all_zero(std::span<const u8>(b).subspan(16, 20))) {
                p.info.sha1.emplace();
                std::copy_n(b.data() + 16, 20, p.info.sha1->begin());
            }
        } else if (type == "xhash") {
            auto d = load();
            if (!d.ok()) {
                return d.error();
            }
            if (auto plain = ewf::inflate(d.value()); plain.ok()) {
                const std::string xml(plain.value().begin(), plain.value().end());
                const auto tag = [&xml](std::string_view name) {
                    const auto a = xml.find("<" + std::string(name) + ">");
                    const auto b = xml.find("</" + std::string(name) + ">");
                    return a == std::string::npos || b == std::string::npos || b < a
                               ? std::string{}
                               : xml.substr(a + name.size() + 2, b - a - name.size() - 2);
                };
                if (auto md5 = digest_from_hex<16>(tag("md5"))) {
                    p.info.md5 = md5;
                }
                if (auto sha1 = digest_from_hex<20>(tag("sha1"))) {
                    p.info.sha1 = sha1;
                }
            }
        } else if (type == "error2") {
            auto d = load();
            if (!d.ok()) {
                return d.error();
            }
            const auto& b = d.value();
            if (b.size() >= 520 && adler32(std::span<const u8>(b).first(516)) == le32(b.data() + 516)) {
                const u32 n = le32(b.data());
                for (u32 i = 0; i < n && 520 + usize{i} * 8 + 8 <= b.size(); ++i) {
                    p.info.errors.push_back({le32(b.data() + 520 + usize{i} * 8), le32(b.data() + 524 + usize{i} * 8)});
                }
            }
        } else if (type == "session") {
            auto d = load();
            if (!d.ok()) {
                return d.error();
            }
            const auto& b = d.value();
            if (b.size() >= 36 && adler32(std::span<const u8>(b).first(32)) == le32(b.data() + 32)) {
                const u32 n = le32(b.data());
                for (u32 i = 0; i < n && 36 + usize{i} * 32 + 32 <= b.size(); ++i) {
                    const u8* e = b.data() + 36 + usize{i} * 32;
                    p.info.sessions.push_back({le32(e + 4), (le32(e) & 1U) != 0});
                }
            }
        } else if (type == "ltree") {
            auto d = load();
            if (!d.ok()) {
                return d.error();
            }
            p.ltree = ltree_text(d.value());
        } else if (type == "done") {
            p.last = true;
            return {};
        } else if (type == "next") {
            return {};
        }
        if (next == off || next == 0) {
            p.last = true;
            return {};
        }
        if (next < off + kDescriptor1Bytes || next > seg.size) {
            return fail(ErrorCode::parse, "A section of " + path_to_utf8(seg.path) + " points to a bad offset");
        }
        off = next;
    }
    return fail(ErrorCode::parse, "Too many sections in " + path_to_utf8(seg.path));
}

/// One section of a version 2 segment file.
struct Section2Ref {
    u32 type{0};       ///< The section type.
    u32 flags{0};      ///< The data flags.
    u64 data_off{0};   ///< The offset of the data.
    u64 data_size{0};  ///< The bytes of the data, with the padding.
    u32 padding{0};    ///< The padding at the end of the data.
};

/// Reads the section descriptors of a version 2 segment file from the end to the start.
Result<std::vector<Section2Ref>> section_list2(SegmentFile& seg) {
    std::vector<Section2Ref> list;
    if (seg.size < kHeader2Bytes + kDescriptor2Bytes) {
        return fail(ErrorCode::parse, path_to_utf8(seg.path) + " is too short for an EWF2 segment file");
    }
    u64 desc_off = seg.size - kDescriptor2Bytes;
    std::array<u8, kDescriptor2Bytes> d{};
    const auto valid_at = [&](u64 at) {
        return at >= kHeader2Bytes && at + kDescriptor2Bytes <= seg.size && read_at(seg, at, d).ok() &&
               adler32(std::span<const u8>(d).first(60)) == le32(d.data() + 60);
    };
    if (!valid_at(desc_off)) {
        return fail(ErrorCode::parse, "The last section of " + path_to_utf8(seg.path) + " is damaged");
    }
    for (int guard = 0; guard < 1'000'000; ++guard) {
        Section2Ref s;
        s.type = le32(d.data());
        s.flags = le32(d.data() + 4);
        const u64 prev = le64(d.data() + 8);
        s.data_size = le64(d.data() + 16);
        s.padding = le32(d.data() + 28);
        if (s.data_size > desc_off - kHeader2Bytes) {
            return fail(ErrorCode::parse, "A section of " + path_to_utf8(seg.path) + " has a bad size");
        }
        s.data_off = desc_off - s.data_size;
        list.push_back(s);
        if (prev == 0 || s.data_off <= kHeader2Bytes) {
            std::reverse(list.begin(), list.end());
            return list;
        }
        // The previous offset names the descriptor of the previous section; else the previous section ends where
        // this one starts.
        if (prev < desc_off && valid_at(prev)) {
            desc_off = prev;
        } else if (s.data_off >= kHeader2Bytes + kDescriptor2Bytes && valid_at(s.data_off - kDescriptor2Bytes)) {
            desc_off = s.data_off - kDescriptor2Bytes;
        } else {
            return fail(ErrorCode::parse, "A section of " + path_to_utf8(seg.path) + " is damaged");
        }
    }
    return fail(ErrorCode::parse, "Too many sections in " + path_to_utf8(seg.path));
}

/// Reads the sections of one version 2 segment file.
Result<void> parse_segment2(SegmentFile& seg, u32 segment, u16 method, Parse& p) {
    auto list = section_list2(seg);
    if (!list.ok()) {
        return list.error();
    }
    for (const auto& s : list.value()) {
        if ((s.flags & 0x02U) != 0 || s.type == kEncryptionKeys) {
            return fail(ErrorCode::unsupported, "The EWF2 image is encrypted");
        }
        const u64 used = s.data_size >= s.padding ? s.data_size - s.padding : s.data_size;
        const auto load = [&]() { return read_block(seg, s.data_off, used); };
        switch (s.type) {
            case kDeviceInfo: {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                const auto v = parse_main(object_text(d.value()));
                apply_case(v, p.info.info);
                if (const auto ts = parse_int(v.get("ts"), -1); ts >= 0) {
                    p.info.sectors = static_cast<u64>(ts);
                }
                if (const auto bp = parse_int(v.get("bp"), 0); bp > 0) {
                    p.info.bytes_per_sector = static_cast<u32>(bp);
                }
                const auto dt = v.get("dt");
                if (!dt.empty()) {
                    switch (dt[0]) {
                        case 'c': p.info.media = EwfMedia::optical; break;
                        case 'f': p.info.media = EwfMedia::fixed; break;
                        case 'r': p.info.media = EwfMedia::removable; break;
                        case 'l': p.info.media = EwfMedia::logical; break;
                        case 'm': p.info.media = EwfMedia::memory; break;
                        default: break;
                    }
                }
                p.info.media_flags = static_cast<u8>(0x01U | (v.get("ph") == "1" ? 0x02U : 0U));
                p.have_volume = true;
                break;
            }
            case kCaseData: {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                const auto v = parse_main(object_text(d.value()));
                apply_case(v, p.info.info);
                if (const auto tb = parse_int(v.get("tb"), -1); tb >= 0) {
                    p.declared_chunks = static_cast<u64>(tb);
                }
                if (const auto sb = parse_int(v.get("sb"), 0); sb > 0) {
                    p.info.sectors_per_chunk = static_cast<u32>(sb);
                }
                p.info.compression = static_cast<u32>(parse_int(v.get("cp"), method));
                p.have_case = true;
                break;
            }
            case kSectorTable: {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                const auto& b = d.value();
                if (b.size() < 20 || adler32(std::span<const u8>(b).first(16)) != le32(b.data() + 16)) {
                    return fail(ErrorCode::parse, "A chunk table of " + path_to_utf8(seg.path) + " is damaged");
                }
                const u64 first = le64(b.data());
                const u32 count = le32(b.data() + 8);
                const usize start = b.size() >= 32 + usize{count} * 16 ? 32 : 20;
                if (b.size() < start + usize{count} * 16 || first > (u64{1} << 40U)) {
                    return fail(ErrorCode::parse, "A chunk table of " + path_to_utf8(seg.path) + " is too short");
                }
                const auto entries = std::span<const u8>(b).subspan(start, usize{count} * 16);
                if (b.size() >= start + usize{count} * 16 + 4 &&
                    adler32(entries) != le32(b.data() + start + usize{count} * 16)) {
                    return fail(ErrorCode::parse, "A chunk table of " + path_to_utf8(seg.path) + " is damaged");
                }
                if (p.chunks.size() < first + count) {
                    p.chunks.resize(static_cast<usize>(first + count));
                }
                for (u32 i = 0; i < count; ++i) {
                    const u8* e = entries.data() + usize{i} * 16;
                    ChunkRef& c = p.chunks[static_cast<usize>(first + i)];
                    c.segment = segment;
                    c.offset = le64(e);
                    c.size = le32(e + 8);
                    const u32 flags = le32(e + 12);
                    if ((flags & kCompressed) != 0) {
                        c.kind = (flags & kPatternFill) != 0 ? ChunkKind::pattern
                                 : method == 2               ? ChunkKind::bzip2
                                                             : ChunkKind::zlib;
                    } else {
                        c.kind = ChunkKind::stored;
                    }
                }
                break;
            }
            case kErrorTable:
            case kSessionTable: {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                const auto& b = d.value();
                if (b.size() < 32 || adler32(std::span<const u8>(b).first(16)) != le32(b.data() + 16)) {
                    break;
                }
                const u32 n = le32(b.data());
                const usize stride = s.type == kErrorTable ? 16 : 32;
                for (u32 i = 0; i < n && 32 + usize{i} * stride + stride <= b.size(); ++i) {
                    const u8* e = b.data() + 32 + usize{i} * stride;
                    if (s.type == kErrorTable) {
                        p.info.errors.push_back({le64(e), le32(e + 8)});
                    } else {
                        p.info.sessions.push_back({le64(e), (le32(e + 8) & 1U) != 0});
                    }
                }
                break;
            }
            case kMd5Hash: {
                auto d = load();
                if (d.ok() && d.value().size() >= 16 && !all_zero(std::span<const u8>(d.value()).first(16))) {
                    p.info.md5.emplace();
                    std::copy_n(d.value().data(), 16, p.info.md5->begin());
                }
                break;
            }
            case kSha1Hash: {
                auto d = load();
                if (d.ok() && d.value().size() >= 20 && !all_zero(std::span<const u8>(d.value()).first(20))) {
                    p.info.sha1.emplace();
                    std::copy_n(d.value().data(), 20, p.info.sha1->begin());
                }
                break;
            }
            case kSingleFiles: {
                auto d = load();
                if (!d.ok()) {
                    return d.error();
                }
                p.ltree = object_text(d.value());
                break;
            }
            case kDone: p.last = true; break;
            default: break;
        }
    }
    return {};
}

/// Finds the total bytes of the media data of logical evidence: "tb" in the "rec" category of the ltree.
u64 ltree_total_bytes(const std::string& ltree) {
    const auto lines = split_lines(ltree);
    for (usize i = 0; i + 2 < lines.size(); ++i) {
        if (lines[i] == "rec") {
            const auto tags = split_tabs(lines[i + 1]);
            const auto values = split_tabs(lines[i + 2]);
            for (usize t = 0; t < tags.size() && t < values.size(); ++t) {
                if (tags[t] == "tb") {
                    return static_cast<u64>(std::max<s64>(0, parse_int(values[t])));
                }
            }
        }
    }
    return 0;
}

}  // namespace

/// Keeps the parsed state.
EwfImage::EwfImage(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

/// Closes the files through the state.
EwfImage::~EwfImage() = default;

/// Opens the first segment, then each next segment until the done section.
Result<std::unique_ptr<EwfImage>> EwfImage::open(const std::filesystem::path& first) {
    auto impl = std::make_unique<Impl>();
    Parse p;
    bool logical = false;
    int version = 0;
    u16 method = 1;
    for (usize number = 1; !p.last; ++number) {
        if (number > 50'000) {
            return fail(ErrorCode::parse, "The EWF image has too many segment files");
        }
        const auto path = number == 1 ? first : segment_path(first, number, version, logical, p.info.smart);
        if (path.empty()) {
            return fail(ErrorCode::parse, "The EWF image has too many segment files");
        }
        auto seg = open_segment(path);
        if (!seg.ok()) {
            if (number > 1) {
                return fail(ErrorCode::not_found,
                            "The EWF segment file " + path_to_utf8(path) + " is missing: the image is not complete");
            }
            return seg.error();
        }
        std::array<u8, kHeader2Bytes> head{};
        const usize head_bytes = version == 2 || number == 1 ? kHeader2Bytes : kHeader1Bytes;
        if (auto r =
                read_at(*seg.value(), 0,
                        std::span<u8>(head).first(static_cast<usize>(std::min<u64>(head_bytes, seg.value()->size))));
            !r.ok()) {
            return fail(ErrorCode::parse, path_to_utf8(path) + " is not an EWF segment file");
        }
        bool seg_logical = false;
        const int seg_version = signature_version(head, seg_logical);
        if (seg_version == 0 || (number > 1 && (seg_version != version || seg_logical != logical))) {
            return fail(ErrorCode::parse, path_to_utf8(path) + " is not an EWF segment file of this image");
        }
        version = seg_version;
        logical = seg_logical;
        const u32 seg_index = static_cast<u32>(impl->segments.size());
        if (version == 1) {
            if (le16(head.data() + 9) != number) {
                return fail(ErrorCode::parse, path_to_utf8(path) + " is not segment " + std::to_string(number));
            }
            if (auto r = parse_segment1(*seg.value(), seg_index, p); !r.ok()) {
                return r.error();
            }
        } else {
            if (head[8] != 2) {
                return fail(ErrorCode::unsupported, "EWF2 version " + std::to_string(head[8]) + " is not supported");
            }
            method = le16(head.data() + 10);
            if (le32(head.data() + 12) != number) {
                return fail(ErrorCode::parse, path_to_utf8(path) + " is not segment " + std::to_string(number));
            }
            if (number == 1) {
                std::copy_n(head.data() + 16, 16, p.info.set_id.begin());
            }
            if (auto r = parse_segment2(*seg.value(), seg_index, method, p); !r.ok()) {
                return r.error();
            }
        }
        p.info.files.push_back(path);
        impl->segments.push_back(std::move(seg.value()));
    }

    auto& info = p.info;
    info.version = version;
    info.logical = logical || info.media == EwfMedia::logical;
    info.segments = impl->segments.size();
    if (!p.have_volume && version == 1) {
        return fail(ErrorCode::parse, "The EWF image has no volume section");
    }
    if (info.bytes_per_sector == 0 || info.sectors_per_chunk == 0 ||
        u64{info.bytes_per_sector} * info.sectors_per_chunk > kMaxChunkBytes) {
        return fail(ErrorCode::parse, "The EWF image has a bad chunk size");
    }
    impl->chunk_bytes = usize{info.bytes_per_sector} * info.sectors_per_chunk;
    info.chunks = p.chunks.size();
    if (info.logical) {
        info.media = EwfMedia::logical;
        const u64 tb = ltree_total_bytes(p.ltree);
        const u64 cap = info.chunks * impl->chunk_bytes;
        info.media_bytes = tb > 0 && tb <= cap ? tb : cap;
        info.sectors = (info.media_bytes + info.bytes_per_sector - 1) / info.bytes_per_sector;
    } else {
        info.media_bytes = info.sectors * info.bytes_per_sector;
        const u64 needed = (info.media_bytes + impl->chunk_bytes - 1) / impl->chunk_bytes;
        if (info.chunks < needed) {
            return fail(ErrorCode::parse, "The EWF image has " + std::to_string(info.chunks) + " chunks of " +
                                              std::to_string(needed) + ": it is not complete");
        }
    }
    impl->chunks = std::move(p.chunks);
    impl->media_bytes = info.media_bytes;
    impl->cache.resize(impl->chunk_bytes);
    auto image = std::unique_ptr<EwfImage>(new EwfImage(std::move(impl)));
    image->info_ = std::move(info);
    image->ltree_ = std::move(p.ltree);
    return image;
}

/// Reads the stored bytes of one chunk and expands them.
Result<usize> EwfImage::read_chunk(u64 chunk, std::span<u8> out) {
    auto& m = *impl_;
    if (chunk >= m.chunks.size() || out.size() < m.chunk_bytes) {
        return fail(ErrorCode::invalid_argument, "The chunk is outside the EWF image");
    }
    const ChunkRef& c = m.chunks[static_cast<usize>(chunk)];
    usize len = m.length_of(chunk);
    auto& seg = *m.segments[c.segment];
    switch (c.kind) {
        case ChunkKind::pattern: {
            std::array<u8, 8> pattern{};
            put_le64(pattern.data(), c.offset);
            for (usize i = 0; i < len; ++i) {
                out[i] = pattern[i % 8];
            }
            return len;
        }
        case ChunkKind::bzip2:
            return fail(ErrorCode::unsupported, "The EWF2 image has bzip2 chunks, which this reader does not read");
        case ChunkKind::stored: {
            if (len == 0) {
                len = c.size >= 4 ? std::min<usize>(c.size - 4, m.chunk_bytes) : 0;  // Logical evidence: from the size.
            }
            m.packed.resize(len + 4);
            if (auto r = read_at(seg, c.offset, m.packed); !r.ok()) {
                return r.error();
            }
            if (adler32(std::span<const u8>(m.packed).first(len)) != le32(m.packed.data() + len)) {
                return fail(ErrorCode::parse, "Chunk " + std::to_string(chunk) + " of the EWF image is damaged");
            }
            std::copy_n(m.packed.data(), len, out.data());
            return len;
        }
        case ChunkKind::zlib: {
            const u64 size = c.size == 0 ? m.chunk_bytes + 1024 : c.size;
            m.packed.resize(static_cast<usize>(std::min<u64>(size, seg.size - std::min(seg.size, c.offset))));
            if (auto r = read_at(seg, c.offset, m.packed); !r.ok()) {
                return r.error();
            }
            auto made = inflate_into(m.packed, out.first(m.chunk_bytes));
            if (!made.ok()) {
                if (made.error().code == ErrorCode::parse) {
                    return fail(ErrorCode::parse, "Chunk " + std::to_string(chunk) + " of the EWF image is damaged");
                }
                return made.error();
            }
            if (len != 0 && made.value() < len) {
                return fail(ErrorCode::parse, "Chunk " + std::to_string(chunk) + " of the EWF image is too short");
            }
            return len != 0 ? len : made.value();
        }
    }
    return fail(ErrorCode::internal, "Unknown chunk kind");
}

/// Copies media bytes from the chunks, through a cache of one chunk.
Result<void> EwfImage::read_media(u64 offset, std::span<u8> out) {
    auto& m = *impl_;
    if (offset > m.media_bytes || out.size() > m.media_bytes - offset) {
        return fail(ErrorCode::invalid_argument, "The read is outside the EWF image");
    }
    usize done = 0;
    while (done < out.size()) {
        const u64 at = offset + done;
        const u64 chunk = at / m.chunk_bytes;
        const usize in_chunk = static_cast<usize>(at % m.chunk_bytes);
        if (m.cached != chunk) {
            m.cached = std::numeric_limits<u64>::max();
            auto n = read_chunk(chunk, m.cache);
            if (!n.ok()) {
                return n.error();
            }
            m.cached = chunk;
            m.cached_bytes = n.value();
        }
        if (in_chunk >= m.cached_bytes) {
            std::fill(out.begin() + static_cast<std::ptrdiff_t>(done), out.end(), u8{0});
            return {};
        }
        const usize n = std::min(out.size() - done, m.cached_bytes - in_chunk);
        std::copy_n(m.cache.data() + in_chunk, n, out.data() + done);
        done += n;
    }
    return {};
}

/// Reads sectors as media bytes.
Result<void> EwfImage::read(u64 first, u32 count, std::span<u8> out) {
    const u64 bytes = u64{count} * info_.bytes_per_sector;
    if (first + count > info_.sectors || out.size() < bytes) {
        return fail(ErrorCode::invalid_argument, "The read is outside the EWF image");
    }
    return read_media(first * info_.bytes_per_sector, out.first(static_cast<usize>(bytes)));
}

/// Hashes the media data chunk by chunk.
Result<EwfVerifyReport> verify_ewf(EwfImage& image, const std::function<void(f64)>& progress,
                                   const std::atomic<bool>* cancel) {
    const auto& info = image.info();
    EwfVerifyReport report;
    Md5 md5;
    Sha1 sha1;
    std::vector<u8> buffer(image.chunk_bytes());
    u64 done = 0;
    for (u64 c = 0; c < info.chunks && done < info.media_bytes; ++c) {
        if (is_cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The check was stopped");
        }
        auto n = image.read_chunk(c, buffer);
        usize len = static_cast<usize>(std::min<u64>(image.chunk_bytes(), info.media_bytes - done));
        if (!n.ok()) {
            if (n.error().code != ErrorCode::parse) {
                return n.error();
            }
            report.bad_chunks.push_back(c);
            std::fill(buffer.begin(), buffer.end(), u8{0});
        } else if (info.logical) {
            len = std::min(len, n.value());
        }
        const auto part = std::span<const u8>(buffer).first(len);
        md5.update(part);
        sha1.update(part);
        done += len;
        ++report.chunks;
        if (progress && (c % 64 == 0)) {
            progress(info.media_bytes == 0 ? 1.0 : static_cast<f64>(done) / static_cast<f64>(info.media_bytes));
        }
    }
    report.md5 = md5.finish();
    report.sha1 = sha1.finish();
    if (info.md5) {
        report.md5_match = *info.md5 == report.md5;
    }
    if (info.sha1) {
        report.sha1_match = *info.sha1 == report.sha1;
    }
    if (progress) {
        progress(1.0);
    }
    return report;
}

/// Gives a DiscImage whose one Mode 1 track reads 2048-byte sectors from the media data.
Result<std::unique_ptr<DiscImage>> open_ewf(const std::filesystem::path& first) {
    auto opened = EwfImage::open(first);
    if (!opened.ok()) {
        return opened.error();
    }
    std::shared_ptr<EwfImage> image(std::move(opened.value()));
    if (image->info().logical) {
        return fail(ErrorCode::unsupported, "Logical evidence (L01, Lx01) holds files, not a disc");
    }
    const u64 bytes = image->info().media_bytes;
    const u64 sectors = (bytes + kUserSectorBytes - 1) / kUserSectorBytes;
    if (sectors == 0 || sectors > static_cast<u64>(std::numeric_limits<s32>::max() / 2)) {
        return fail(ErrorCode::parse, "The EWF image is empty or too large for a disc");
    }
    DiscLayout layout;
    layout.sessions.push_back({1, static_cast<s32>(sectors), 0});
    ImageTrack track;
    track.mode = TrackMode::mode1;
    track.control = kControlData;
    track.end = static_cast<s32>(sectors);
    layout.tracks.push_back(track);
    ImageExtent extent;
    extent.count = static_cast<u32>(sectors);
    extent.sector_bytes = kUserSectorBytes;
    extent.stride = kUserSectorBytes;
    extent.mode = TrackMode::mode1;
    ImageReader reader = [image, bytes](u64 offset, std::span<u8> out) -> Result<void> {
        if (offset >= bytes) {
            std::fill(out.begin(), out.end(), u8{0});
            return {};
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), bytes - offset));
        if (auto r = image->read_media(offset, out.first(n)); !r.ok()) {
            return r;
        }
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(), u8{0});
        return {};
    };
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{first},
                                       std::vector<ImageReader>{std::move(reader)}, std::vector<ImageExtent>{extent});
}

/// Reads the first eight bytes and compares them with the four signatures.
bool is_ewf_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<u8, 8> head{};
    in.read(reinterpret_cast<char*>(head.data()), head.size());
    if (!in) {
        return false;
    }
    bool logical = false;
    return signature_version(head, logical) != 0;
}

}  // namespace dc::fs
