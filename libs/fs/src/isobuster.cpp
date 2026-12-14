// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/isobuster.hpp>
#include <deckcast/fs/raw_image.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace dc::fs {
namespace {

/// The signature at the start of an IBP file: "IBP file", two zeros, AA BB CC DD EE FF.
constexpr std::array<u8, 16> kIbpSignature{'I', 'B', 'P',  ' ',  'f',  'i',  'l',  'e',
                                           0,   0,   0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
/// The start of the header block, its bytes, and the start of the track records.
constexpr usize kHeaderStart = 0x58;
constexpr usize kHeaderBytes = 0xE8;
constexpr usize kTrackTable = 0x140;
/// The bytes of a track record and of a bitmap index entry.
constexpr usize kRecordBytes = 100;
constexpr usize kIndexBytes = 16;
/// The key bytes of the prefix as IsoBuster writes them: selector A8h (key 2), then the candidates DEh, 14h and F6h.
constexpr std::array<u8, 4> kKeyBytes{0xA8, 0xDE, 0x14, 0xF6};
/// The seed of the header checksum.
constexpr u32 kChecksumSeed = 0x22B;
/// The largest part of an IBQ file.
constexpr u64 kMaxPartBytes = 0x3FFFF800;
/// The signatures of the two files of a debug dump.
constexpr std::string_view kDumpData = "ISOBUSTER DEBUG DUMP FILE ";
constexpr std::string_view kDumpAddresses = "ISOBUSTER DEBUG AD DUMP FILE";
/// The bytes of the header of an .ibdat file.
constexpr u64 kDumpHeader = 0x30;

/// Gives a little-endian integer of n bytes at an offset.
u64 get_le(std::span<const u8> b, usize at, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v |= u64{b[at + i]} << (8 * i);
    }
    return v;
}

/// Puts a little-endian integer of n bytes at an offset.
void put_le(std::span<u8> b, usize at, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        b[at + i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives the reflected CRC-32 table (polynomial EDB88320h).
const std::array<u32, 256>& crc_table() {
    /// Makes the table once.
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
            }
            t[i] = c;
        }
        return t;
    }();
    return table;
}

/// Gives a file name with its extension changed, keeping the case of the old extension: ".IBP" gives ".IBQ".
std::filesystem::path with_extension(const std::filesystem::path& file, std::string_view lower) {
    const std::string old = file.extension().string();
    std::string ext(lower);
    if (old.size() > 1 && old[1] >= 'A' && old[1] <= 'Z') {
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
    }
    auto out = file;
    return out.replace_extension(ext);
}

/// Gives the extension of a file in lower case.
std::string lower_extension(const std::filesystem::path& file) {
    std::string e = file.extension().string();
    std::transform(e.begin(), e.end(), e.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return e;
}

/// Reads a whole file.
Result<std::vector<u8>> read_whole(const std::filesystem::path& file, u64 limit) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    if (size > limit) {
        return fail(ErrorCode::parse, path_to_utf8(file) + " is too large");
    }
    std::vector<u8> bytes(static_cast<usize>(size));
    std::ifstream in(file, std::ios::binary);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return bytes;
}

/// Gives the two-digit number of a part: "01" for 1.
std::string two_digits(u32 n) {
    std::array<char, 8> text{};
    std::snprintf(text.data(), text.size(), "%02u", n);
    return text.data();
}

/// Finds the IBQ file of an IBP file and its parts: name.ibq, then name.ibq01, name.ibq02, ..., or name01.ibq,
/// name02.ibq, ... when the first numbering is not there.
std::vector<std::filesystem::path> find_ibq_parts(const std::filesystem::path& ibp) {
    std::vector<std::filesystem::path> parts;
    auto first = with_extension(ibp, ".ibq");
    if (!std::filesystem::exists(first)) {
        first = with_extension(ibp, ".IBQ");
        if (!std::filesystem::exists(first)) {
            return parts;
        }
    }
    parts.push_back(first);
    for (u32 n = 1; n < 100; ++n) {
        auto next = first;
        next += two_digits(n);
        if (!std::filesystem::exists(next)) {
            break;
        }
        parts.push_back(next);
    }
    if (parts.size() == 1) {
        const auto stem = first.stem().string();
        const auto ext = first.extension().string();
        for (u32 n = 1; n < 100; ++n) {
            const auto next = first.parent_path() / path_from_utf8(stem + two_digits(n) + ext);
            if (!std::filesystem::exists(next)) {
                break;
            }
            parts.push_back(next);
        }
    }
    return parts;
}

/// The files of a split stream, read as one stream of bytes. Each file is opened on its first read.
class PartStream {
public:
    /// Keeps the parts and their sizes.
    explicit PartStream(std::vector<std::filesystem::path> parts) : parts_(std::move(parts)) {
        u64 at = 0;
        for (const auto& p : parts_) {
            starts_.push_back(at);
            std::error_code error;
            at += std::filesystem::file_size(p, error);
        }
        size_ = at;
        streams_.resize(parts_.size());
    }

    /// Gives the bytes of all parts.
    [[nodiscard]] u64 size() const noexcept { return size_; }

    /// Reads bytes from an offset of the stream. All bytes must be in the parts.
    Result<void> read(u64 offset, std::span<u8> out) {
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const auto it = std::upper_bound(starts_.begin(), starts_.end(), at);
            const auto part = static_cast<usize>(it - starts_.begin()) - 1;
            const u64 end = part + 1 < starts_.size() ? starts_[part + 1] : size_;
            if (at >= end) {
                return fail(ErrorCode::io, "The read is past the end of the IBQ file");
            }
            const usize n = static_cast<usize>(std::min<u64>(out.size() - done, end - at));
            auto& s = streams_[part];
            if (!s) {
                s = std::make_unique<std::ifstream>(parts_[part], std::ios::binary);
            }
            s->clear();
            s->seekg(static_cast<std::streamoff>(at - starts_[part]));
            s->read(reinterpret_cast<char*>(out.data() + done), static_cast<std::streamsize>(n));
            if (!*s) {
                return fail(ErrorCode::io, "Cannot read " + path_to_utf8(parts_[part]));
            }
            done += n;
        }
        return {};
    }

private:
    std::vector<std::filesystem::path> parts_;
    std::vector<u64> starts_;
    std::vector<std::unique_ptr<std::ifstream>> streams_;
    u64 size_{0};
};

/// The sector map of an IBP file: which sectors the IBQ file holds.
struct SectorMap {
    u32 kind{3};           ///< The index kind: 0 none missing, 1 all missing, 2 a range missing, 3 the bitmap.
    u64 range_first{0};    ///< The first bit of the missing range (kind 2).
    u64 range_bits{0};     ///< The bits of the missing range (kind 2).
    std::vector<u8> bits;  ///< The bitmap (kind 3): a set bit is a missing sector.
    u64 covered{0};        ///< The bits of the bitmap.
    u32 per_bit{1};        ///< The sectors of one bit.
    u64 scan_range{0};     ///< The sectors that IsoBuster processed, or 0.
    u64 stored{0};         ///< The sectors in the IBQ file.

    /// Tells if the bit of a sector is set (the sector is missing).
    [[nodiscard]] bool bit_set(u64 sector) const noexcept {
        const u64 bit = sector / per_bit;
        if (bit >= covered) {
            return true;
        }
        switch (kind) {
            case 0: return false;
            case 1: return true;
            case 2: return bit >= range_first && bit - range_first < range_bits;
            default: break;
        }
        const u64 byte = bit / 8;
        return byte >= bits.size() || (bits[static_cast<usize>(byte)] >> (bit % 8) & 1U) != 0;
    }

    /// Tells if the IBQ file holds a sector: inside the file, below the scan range and with a clear bit.
    [[nodiscard]] bool present(u64 sector) const noexcept {
        return sector < stored && (scan_range == 0 || sector < scan_range) && !bit_set(sector);
    }
};

/// The parts of an IBP file that open_ibp() needs.
struct ParsedIbp {
    IbpInfo info;
    SectorMap map;
};

/// Parses an IBP file: the prefix, the header block (with its checksum), the track records, the CD-TEXT and the
/// sector map.
Result<ParsedIbp> parse_ibp(const std::filesystem::path& file) {
    auto ibp = lower_extension(file).rfind(".ibq", 0) == 0 ? with_extension(file, ".ibp") : file;
    if (!std::filesystem::exists(ibp)) {
        ibp = with_extension(file, ".IBP");
    }
    auto bytes = read_whole(ibp, u64{1} << 30U);
    if (!bytes.ok()) {
        return bytes.error();
    }
    const auto& b = bytes.value();
    const auto name = path_to_utf8(ibp);
    if (b.size() < kTrackTable || !std::equal(kIbpSignature.begin(), kIbpSignature.end(), b.begin())) {
        return fail(ErrorCode::parse, name + " is not an IsoBuster IBP file");
    }
    ParsedIbp out;
    auto& info = out.info;
    info.version = static_cast<u32>(get_le(b, 0x10, 4));
    info.sub_version = static_cast<u32>(get_le(b, 0x28, 4));
    if (info.version < 2) {
        return fail(ErrorCode::unsupported, name + " is an IBP file of version " + std::to_string(info.version) +
                                                ", which has no header block");
    }
    if (info.version > 5) {
        return fail(ErrorCode::unsupported, name + " is an IBP file of version " + std::to_string(info.version));
    }
    const u8 select = b[0x24] ^ 0xAA;
    const u8 key = select == 2 ? b[0x26] : select == 3 ? b[0x27] : b[0x25];
    std::vector<u8> h(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(kTrackTable));
    for (usize i = kHeaderStart; i < kTrackTable; ++i) {
        h[i] ^= key;
    }
    if (ibp_checksum(std::span<const u8>(h).subspan(kHeaderStart, kHeaderBytes)) != get_le(b, 0x1C, 4)) {
        return fail(ErrorCode::parse, name + " has a damaged header: its checksum does not agree");
    }
    info.block_bytes = static_cast<u32>(get_le(h, 0xA8, 4));
    info.read_mode = static_cast<u32>(get_le(h, 0xAC, 4));
    info.sectors = get_le(h, 0xB8, 8);
    info.sessions = static_cast<u32>(get_le(h, 0xC0, 4));
    info.disc_variant = static_cast<u32>(get_le(h, 0xC8, 4));
    info.session_format = h[0xCC];
    info.disc_status = h[0xCD];
    info.layers = h[0xCF];
    info.generic_device = h[0xA7] != 0;
    info.clone_device = info.version == 4 ? static_cast<u32>(get_le(h, 0xFC, 4)) : 0;
    info.scan_range = get_le(h, 0x80, 8);
    info.sectors_per_bit = std::max<u32>(1, static_cast<u32>(get_le(h, 0x74, 4)));

    // The track records.
    const u32 tracks = info.generic_device ? 0 : static_cast<u32>(get_le(h, 0xC4, 4));
    const u64 table = get_le(h, 0x90, 8);
    if (tracks > 99 || table > b.size() || u64{tracks} * kRecordBytes > b.size() - table) {
        return fail(ErrorCode::parse, name + " has a damaged track table");
    }
    for (u32 i = 0; i < tracks; ++i) {
        std::array<u8, kRecordBytes> r{};
        const auto at = static_cast<usize>(table + u64{i} * kRecordBytes);
        std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(at), kRecordBytes, r.begin());
        for (usize k = 1; k < 0x63; ++k) {
            r[k] ^= r[0];
        }
        IbpTrack t;
        t.number = static_cast<u32>(get_le(r, 0x04, 4));
        t.start = get_le(r, 0x08, 8);
        t.length = get_le(r, 0x10, 8);
        t.session = std::max<u32>(1, static_cast<u32>(get_le(r, 0x18, 4)));
        t.mode_code = r[0x1C];
        t.adr_control = r[0x1D];
        // Version 5: the first track was stored from LBA 0, with its real start at 34h.
        const u64 moved = get_le(r, 0x34, 4);
        if (t.start == 0 && moved != 0 && t.length > moved) {
            t.start = moved;
            t.length -= moved;
        }
        info.tracks.push_back(t);
    }

    // The CD-TEXT: a READ TOC format 5 response with its 4-byte header.
    const u64 text_at = get_le(h, 0x9C, 8);
    const u64 text_bytes = get_le(h, 0xA4, 2);
    if (text_bytes > 4 && text_at <= b.size() && text_bytes <= b.size() - text_at) {
        const u64 packs = (text_bytes - 4) / 18;
        const auto from = b.begin() + static_cast<std::ptrdiff_t>(text_at + 4);
        info.cd_text.assign(from, from + static_cast<std::ptrdiff_t>(packs * 18));
    }

    // The sector map: the bitmap index entry, else the raw bitmap.
    auto& map = out.map;
    map.per_bit = info.sectors_per_bit;
    map.scan_range = info.scan_range;
    const u64 bitmap_at = get_le(h, 0x60, 8);
    const u64 bitmap_bytes = info.version >= 3 ? get_le(h, 0xE8, 8) : get_le(h, 0x68, 4);
    map.covered = std::min((get_le(h, 0x6C, 8) + map.per_bit - 1) / map.per_bit, bitmap_bytes * 8);
    const u64 index_at = get_le(h, 0xF0, 8);
    const u64 entries = get_le(h, 0xF8, 4);
    map.kind = 3;
    if (info.sub_version > 2 && entries == 1 && index_at <= b.size() && b.size() - index_at >= kIndexBytes &&
        get_le(b, static_cast<usize>(index_at + 4), 4) == bitmap_bytes) {
        const auto at = static_cast<usize>(index_at);
        map.kind = std::min<u32>(b[at], 3);
        map.range_first = get_le(b, at + 8, 4);
        map.range_bits = get_le(b, at + 12, 4);
    }
    if (map.kind == 3) {
        if (bitmap_at > b.size()) {
            return fail(ErrorCode::parse, name + " has no sector bitmap");
        }
        const u64 n = std::min<u64>(bitmap_bytes, b.size() - bitmap_at);
        const auto from = b.begin() + static_cast<std::ptrdiff_t>(bitmap_at);
        map.bits.assign(from, from + static_cast<std::ptrdiff_t>(n));
    }

    // The data files, and the sectors that are missing.
    info.data_files = find_ibq_parts(ibp);
    u64 data_bytes = 0;
    for (const auto& p : info.data_files) {
        std::error_code error;
        data_bytes += std::filesystem::file_size(p, error);
    }
    map.stored = info.block_bytes == 0 ? 0 : data_bytes / info.block_bytes;
    const u64 tried = std::min(info.scan_range == 0 ? info.sectors : info.scan_range, map.stored);
    for (u64 s = 0; s < info.sectors; ++s) {
        if (!map.present(s)) {
            ++(s < tried ? info.unreadable : info.not_read);
        }
    }
    return out;
}

/// Reads the IBQ stream through the sector map: a missing sector gives zeros.
class IbqReader {
public:
    /// Keeps the parts, the block size and the map.
    IbqReader(std::vector<std::filesystem::path> parts, u32 block, SectorMap map)
        : stream_(std::move(parts)), block_(block), map_(std::move(map)) {}

    /// Reads bytes of the IBQ stream: runs of present sectors from the files, the other sectors as zeros.
    Result<void> read(u64 offset, std::span<u8> out) {
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const u64 sector = at / block_;
            const bool present = map_.present(sector);
            u64 end = (sector + 1) * block_;
            while (end < offset + out.size() && map_.present(end / block_) == present) {
                end += block_;
            }
            const usize n = static_cast<usize>(std::min<u64>(end, offset + out.size()) - at);
            auto part = out.subspan(done, n);
            if (present) {
                if (auto r = stream_.read(at, part); !r.ok()) {
                    return r;
                }
            } else {
                std::fill(part.begin(), part.end(), u8{0});
            }
            done += n;
        }
        return {};
    }

private:
    PartStream stream_;
    u64 block_;
    SectorMap map_;
};

/// Gives the mode of a raw data sector from its header: Mode 2 for byte 15 = 2, else Mode 1.
TrackMode raw_sector_mode(std::span<const u8> raw) {
    return find_cd_sync(raw.first(16)) == usize{0} && raw[15] == 2 ? TrackMode::mode2 : TrackMode::mode1;
}

/// Makes one data track of 2048-byte sectors in one session.
DiscLayout one_track_layout(s32 sectors, TrackMode mode) {
    DiscLayout layout;
    layout.sessions.push_back({1, sectors, 0});
    ImageTrack t;
    t.mode = mode;
    t.control = mode == TrackMode::audio ? u8{0} : u8{kControlData};
    t.end = sectors;
    layout.tracks.push_back(t);
    return layout;
}

/// Writes bytes to a file of parts of at most part_bytes each: name, name01, name02, ... Each part is written under
/// a temporary name (".part" added) until commit() renames them all.
class PartWriter {
public:
    /// Opens the first part.
    PartWriter(std::filesystem::path first, u64 part_bytes) : first_(std::move(first)), part_bytes_(part_bytes) {}

    /// Removes the temporary files when commit() was not called.
    ~PartWriter() {
        if (!committed_) {
            out_.close();
            for (const auto& p : names_) {
                std::error_code ignored;
                std::filesystem::remove(temp_of(p), ignored);
            }
        }
    }
    PartWriter(const PartWriter&) = delete;
    PartWriter& operator=(const PartWriter&) = delete;

    /// Writes bytes, starting new parts at the part size.
    Result<void> write(std::span<const u8> bytes) {
        usize done = 0;
        while (done < bytes.size() || names_.empty()) {
            if (names_.empty() || (part_bytes_ != 0 && in_part_ == part_bytes_)) {
                if (auto r = next_part(); !r.ok()) {
                    return r;
                }
            }
            const u64 room = part_bytes_ == 0 ? bytes.size() - done : part_bytes_ - in_part_;
            const usize n = static_cast<usize>(std::min<u64>(room, bytes.size() - done));
            out_.write(reinterpret_cast<const char*>(bytes.data() + done), static_cast<std::streamsize>(n));
            if (!out_) {
                return fail(ErrorCode::io, "Cannot write " + path_to_utf8(names_.back()));
            }
            in_part_ += n;
            done += n;
        }
        return {};
    }

    /// Closes the last part, renames all parts, and removes old parts with higher numbers (up to 99).
    Result<void> commit() {
        out_.close();
        if (!out_) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(names_.back()));
        }
        for (const auto& p : names_) {
            std::error_code error;
            std::filesystem::rename(temp_of(p), p, error);
            if (error) {
                return fail(ErrorCode::io, "Cannot rename the file to " + path_to_utf8(p));
            }
        }
        committed_ = true;
        for (auto n = static_cast<u32>(names_.size()); n < 100; ++n) {
            auto old = first_;
            old += two_digits(n);
            std::error_code ignored;
            std::filesystem::remove(old, ignored);
        }
        return {};
    }

private:
    /// Gives the temporary name of a part.
    static std::filesystem::path temp_of(const std::filesystem::path& p) {
        auto t = p;
        t += ".part";
        return t;
    }

    /// Closes the current part and opens the next one.
    Result<void> next_part() {
        out_.close();
        auto name = first_;
        if (!names_.empty()) {
            name += two_digits(static_cast<u32>(names_.size()));
        }
        names_.push_back(name);
        out_.open(temp_of(name), std::ios::binary | std::ios::trunc);
        in_part_ = 0;
        if (!out_) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(name));
        }
        return {};
    }

    std::filesystem::path first_;
    u64 part_bytes_;
    std::vector<std::filesystem::path> names_;
    std::ofstream out_;
    u64 in_part_{0};
    bool committed_{false};
};

/// Writes a whole file under a temporary name and renames it.
Result<void> write_whole(const std::filesystem::path& file, std::span<const u8> bytes) {
    auto temp = file;
    temp += ".part";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            std::error_code ignored;
            std::filesystem::remove(temp, ignored);
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
        }
    }
    std::error_code error;
    std::filesystem::rename(temp, file, error);
    if (error) {
        return fail(ErrorCode::io, "Cannot rename the file to " + path_to_utf8(file));
    }
    return {};
}

}  // namespace

/// Runs the left-shifting CRC over the block.
u32 ibp_checksum(std::span<const u8> block) noexcept {
    const auto& table = crc_table();
    u32 c = kChecksumSeed;
    for (const u8 v : block) {
        c ^= u32{v} << 8U;
        c = (c << 8U) ^ table[(c >> 8U) & 0xFFU];
    }
    return c;
}

/// Parses the IBP file and gives its facts.
Result<IbpInfo> read_ibp(const std::filesystem::path& file) {
    auto parsed = parse_ibp(file);
    if (!parsed.ok()) {
        return parsed.error();
    }
    return std::move(parsed.value().info);
}

/// Makes the layout from the track records and reads the sectors through the sector map.
Result<std::unique_ptr<DiscImage>> open_ibp(const std::filesystem::path& file) {
    auto parsed = parse_ibp(file);
    if (!parsed.ok()) {
        return parsed.error();
    }
    auto& info = parsed.value().info;
    if (info.data_files.empty()) {
        if (info.clone_device != 0) {
            return fail(ErrorCode::not_found,
                        "The IBP file is a managed clone: its data is on the destination drive "
                        "of the clone (IsoBuster device id " +
                            std::to_string(info.clone_device) + "), not in an IBQ file");
        }
        return fail(ErrorCode::not_found, "The IBQ file of " + path_to_utf8(file) + " is missing");
    }
    const u32 block = info.block_bytes;
    if (block != 512 && block != 2048 && block != 2336 && block != 2352 && block != 2448) {
        return fail(ErrorCode::unsupported, "IBQ sectors of " + std::to_string(block) + " bytes are not supported");
    }
    if (info.sectors > static_cast<u64>(std::numeric_limits<s32>::max() / 2)) {
        return fail(ErrorCode::parse, "The IBP file gives a disc that is too large");
    }
    auto reader = std::make_shared<IbqReader>(info.data_files, block, parsed.value().map);
    ImageReader read = [reader](u64 offset, std::span<u8> out) { return reader->read(offset, out); };
    const std::vector<std::filesystem::path> files{info.data_files.front()};

    // A block device, or a disc without track records: one data track.
    if (info.generic_device || info.tracks.empty() || block == 512) {
        if (block == 2336 || block == 2352 || block == 2448) {
            return fail(ErrorCode::unsupported, "A block device in an IBP file must have 512 or 2048-byte sectors");
        }
        const u64 bytes = info.sectors * block;
        const auto sectors = static_cast<s32>((bytes + kUserSectorBytes - 1) / kUserSectorBytes);
        if (sectors == 0) {
            return fail(ErrorCode::parse, "The IBP file gives an empty disc");
        }
        ImageExtent e;
        e.count = static_cast<u32>(sectors);
        e.sector_bytes = kUserSectorBytes;
        e.stride = kUserSectorBytes;
        e.mode = TrackMode::mode1;
        return std::make_unique<DiscImage>(one_track_layout(sectors, TrackMode::mode1), files,
                                           std::vector<ImageReader>{std::move(read)}, std::vector<ImageExtent>{e});
    }

    DiscLayout layout;
    std::vector<ImageExtent> extents;
    const u32 user_stride = block == 2448 ? 2448 : block;
    std::vector<u8> raw(kRawSectorBytes);
    for (usize i = 0; i < info.tracks.size(); ++i) {
        const auto& r = info.tracks[i];
        if (r.start + r.length > static_cast<u64>(std::numeric_limits<s32>::max() / 2) || r.length == 0) {
            return fail(ErrorCode::parse, "Track record " + std::to_string(i + 1) + " of the IBP file is damaged");
        }
        ImageTrack t;
        t.number = static_cast<int>(r.number);
        t.session = static_cast<int>(r.session);
        t.start = static_cast<s32>(r.start);
        t.end = static_cast<s32>(r.start + r.length);
        const bool data = (r.adr_control & 0x04U) != 0 || r.mode_code == 0xA0 || r.mode_code == 0x01 ||
                          r.mode_code == 0x02 || r.mode_code == 0x32;
        t.control = static_cast<u8>((r.adr_control & 0x0FU) | (data ? u32{kControlData} : 0U));
        if (!data) {
            t.mode = TrackMode::audio;
        } else if (r.mode_code == 0x02 || r.mode_code == 0x32 || block == 2336) {
            t.mode = TrackMode::mode2;
        } else if (r.mode_code == 0x01 || r.mode_code == 0xA0 || block == 2048) {
            t.mode = TrackMode::mode1;
        } else {
            // The mode is not known yet: the header of the first sector of the track tells it.
            std::array<u8, kRawSectorBytes> first{};
            const bool ok = read(u64(t.start) * user_stride, std::span<u8>(first)).ok();
            t.mode = ok ? raw_sector_mode(first) : TrackMode::mode1;
        }
        if (t.mode == TrackMode::audio && (block == 2048 || block == 2336)) {
            return fail(ErrorCode::unsupported, "An audio track in IBQ sectors of " + std::to_string(block) + " bytes");
        }
        // The pregap: the gap after the track before in the same session, or 150 sectors in a later session.
        const ImageTrack* before = layout.tracks.empty() ? nullptr : &layout.tracks.back();
        if (before == nullptr) {
            t.pregap = 0;
        } else if (before->session == t.session) {
            t.pregap = before->end;
        } else {
            t.pregap = std::max(before->end, t.start - 150);
        }
        if (before != nullptr && (t.session < before->session || t.start < before->end)) {
            return fail(ErrorCode::parse, "The track records of the IBP file are not in order");
        }
        if (layout.sessions.empty() || layout.sessions.back().number != t.session) {
            layout.sessions.push_back({t.session, t.end, info.session_format});
        }
        layout.sessions.back().leadout = t.end;
        ImageExtent e;
        e.first = t.pregap;
        e.count = static_cast<u32>(t.end - t.pregap);
        e.offset = u64(t.pregap) * user_stride;
        e.sector_bytes = block == 2448 ? kRawSectorBytes : block;
        e.stride = user_stride;
        e.mode = t.mode;
        if (block == 2448) {
            e.sub_file = 0;
            e.sub_offset = e.offset + kRawSectorBytes;
            e.sub_stride = 2448;
            e.sub_format = SubFormat::raw;
        }
        extents.push_back(e);
        layout.tracks.push_back(std::move(t));
    }
    layout.cd_text = info.cd_text;
    if (!layout.valid()) {
        return fail(ErrorCode::parse, "The track records of the IBP file do not give a valid disc");
    }
    return std::make_unique<DiscImage>(std::move(layout), files, std::vector<ImageReader>{std::move(read)},
                                       std::move(extents));
}

/// Writes the IBQ parts sector by sector from LBA 0, then the IBP file with the records, the CD-TEXT and the bitmap.
Result<void> write_ibp(const std::filesystem::path& ibp, DiscImage& image, const IbpWriteOptions& options,
                       const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    if (!layout.valid()) {
        return fail(ErrorCode::invalid_argument, "The image has no valid layout");
    }
    if (layout.tracks.front().pregap < 0) {
        return fail(ErrorCode::invalid_argument, "The first track starts before LBA 0");
    }
    const bool user_only = std::all_of(layout.tracks.begin(), layout.tracks.end(),
                                       [](const ImageTrack& t) { return t.mode == TrackMode::mode1; });
    const u32 block = user_only ? kUserSectorBytes : kRawSectorBytes;
    const auto sectors = static_cast<u64>(layout.end());
    const u64 part_bytes = options.part_bytes == 0 ? 0 : std::min(options.part_bytes, kMaxPartBytes);

    // The bitmap: a set bit is a sector outside the tracks (from their pregaps).
    const u64 bitmap_bytes = (sectors + 7) / 8;
    std::vector<u8> bitmap(static_cast<usize>(bitmap_bytes), 0xFF);
    for (const auto& t : layout.tracks) {
        for (s32 lba = t.pregap; lba < t.end; ++lba) {
            bitmap[static_cast<usize>(lba) / 8] &= static_cast<u8>(~(1U << (static_cast<u32>(lba) % 8)));
        }
    }
    if (sectors % 8 != 0) {
        bitmap.back() &= static_cast<u8>((1U << (sectors % 8)) - 1);
    }
    u64 gaps = 0;
    for (u64 s = 0; s < sectors; ++s) {
        gaps += (bitmap[static_cast<usize>(s / 8)] >> (s % 8)) & 1U;
    }

    // The IBQ file.
    PartWriter data(with_extension(ibp, ".ibq"), part_bytes);
    constexpr u32 kRun = 64;
    std::vector<u8> raw(usize{kRun} * kRawSectorBytes);
    std::vector<u8> out(usize{kRun} * block);
    for (u64 lba = 0; lba < sectors;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        const bool missing = ((bitmap[static_cast<usize>(lba / 8)] >> (lba % 8)) & 1U) != 0;
        u32 count = 1;
        while (count < kRun && lba + count < sectors &&
               (((bitmap[static_cast<usize>((lba + count) / 8)] >> ((lba + count) % 8)) & 1U) != 0) == missing) {
            ++count;
        }
        const auto bytes = std::span<u8>(out).first(usize{count} * block);
        if (missing) {
            std::fill(bytes.begin(), bytes.end(), u8{0});
        } else {
            if (auto r = image.read_raw(static_cast<s32>(lba), count, raw); !r.ok()) {
                return r.error();
            }
            if (user_only) {
                for (u32 i = 0; i < count; ++i) {
                    std::memcpy(bytes.data() + usize{i} * block, raw.data() + usize{i} * kRawSectorBytes + 16,
                                kUserSectorBytes);
                }
            } else {
                std::memcpy(bytes.data(), raw.data(), bytes.size());
            }
        }
        if (auto r = data.write(bytes); !r.ok()) {
            return r.error();
        }
        lba += count;
        if (progress) {
            progress(static_cast<f64>(lba) / static_cast<f64>(sectors));
        }
    }

    // The IBP file: prefix, header block, track records, CD-TEXT, bitmap and the index entry.
    const s32 first_start = layout.tracks.front().start;
    const u32 version = first_start > 0 ? 5 : 2;
    const usize tracks = layout.tracks.size();
    const usize text_at = kTrackTable + tracks * kRecordBytes;
    const usize text_bytes = layout.cd_text.empty() ? 0 : 4 + layout.cd_text.size();
    const usize bitmap_at = text_at + text_bytes;
    const usize bitmap_end = bitmap_at + bitmap.size() + (version < 3 ? 3 : 0);
    const usize index_at = (bitmap_end + 0x18) & ~usize{7};
    std::vector<u8> f(index_at + kIndexBytes, 0);
    std::copy(kIbpSignature.begin(), kIbpSignature.end(), f.begin());
    put_le(f, 0x10, version, 4);
    put_le(f, 0x20, kChecksumSeed, 4);
    std::copy(kKeyBytes.begin(), kKeyBytes.end(), f.begin() + 0x24);
    put_le(f, 0x28, 5, 4);
    put_le(f, 0x58, f.size(), 8);
    put_le(f, 0x60, bitmap_at, 8);
    put_le(f, 0x68, bitmap.size(), 4);
    put_le(f, 0x6C, sectors, 8);
    put_le(f, 0x74, 1, 4);
    put_le(f, 0x80, sectors, 8);
    put_le(f, 0x88, gaps, 8);
    put_le(f, 0x90, kTrackTable, 8);
    put_le(f, 0x98, tracks * kRecordBytes, 4);
    put_le(f, 0x9C, text_at, 8);
    put_le(f, 0xA4, text_bytes, 2);
    put_le(f, 0xA8, block, 4);
    put_le(f, 0xAC, user_only ? 2 : 3, 4);
    put_le(f, 0xB0, 0x105, 8);
    put_le(f, 0xB8, sectors, 8);
    put_le(f, 0xC0, layout.sessions.size(), 4);
    put_le(f, 0xC4, tracks, 4);
    const bool mode2 = std::any_of(layout.tracks.begin(), layout.tracks.end(),
                                   [](const ImageTrack& t) { return t.mode == TrackMode::mode2; });
    const u8 disc_type = layout.sessions.front().disc_type;
    f[0xCC] = disc_type != 0 ? disc_type : mode2 ? u8{0x20} : u8{0};
    f[0xCD] = 2;
    f[0xCF] = 1;
    put_le(f, 0xE8, bitmap.size(), 8);
    put_le(f, 0xF0, index_at, 8);
    put_le(f, 0xF8, 1, 4);
    put_le(f, 0x1C, ibp_checksum(std::span<const u8>(f).subspan(kHeaderStart, kHeaderBytes)), 4);
    const u8 key = kKeyBytes[2];
    for (usize i = kHeaderStart; i < kTrackTable; ++i) {
        f[i] ^= key;
    }
    for (usize i = 0; i < tracks; ++i) {
        const auto& t = layout.tracks[i];
        auto r = std::span<u8>(f).subspan(kTrackTable + i * kRecordBytes, kRecordBytes);
        u64 start = static_cast<u64>(t.start);
        u64 length = static_cast<u64>(t.end - t.start);
        if (i == 0 && version == 5) {
            put_le(r, 0x34, start, 4);
            length += start;
            start = 0;
        }
        put_le(r, 0x04, static_cast<u64>(t.number), 4);
        put_le(r, 0x08, start, 8);
        put_le(r, 0x10, length, 8);
        put_le(r, 0x18, static_cast<u64>(t.session), 4);
        r[0x1C] = t.mode == TrackMode::audio ? u8{0xF0} : t.mode == TrackMode::mode1 ? u8{0x01} : u8{0x02};
        r[0x1D] = static_cast<u8>(0x10U | (t.control & 0x0FU));
        put_le(r, 0x24, length, 4);
        r[0] = static_cast<u8>(length);
        for (usize k = 1; k < 0x63; ++k) {
            r[k] ^= r[0];
        }
    }
    if (text_bytes != 0) {
        f[text_at] = static_cast<u8>((text_bytes - 2) >> 8U);
        f[text_at + 1] = static_cast<u8>(text_bytes - 2);
        std::copy(layout.cd_text.begin(), layout.cd_text.end(), f.begin() + static_cast<std::ptrdiff_t>(text_at + 4));
    }
    std::copy(bitmap.begin(), bitmap.end(), f.begin() + static_cast<std::ptrdiff_t>(bitmap_at));
    f[index_at] = gaps == 0 ? 0 : 3;
    put_le(f, index_at + 4, bitmap.size(), 4);

    if (auto r = data.commit(); !r.ok()) {
        return r;
    }
    return write_whole(ibp, f);
}

namespace {

/// The parts of a debug dump that open_ib_dump() needs.
struct ParsedDump {
    IbDumpInfo info;
    std::filesystem::path data;            ///< The .ibdat file.
    std::vector<std::pair<u64, u64>> map;  ///< The LBA of each block and the block, by LBA; the first block wins.
};

/// Reads the headers of the two files and the address list.
Result<ParsedDump> parse_dump(const std::filesystem::path& file) {
    ParsedDump out;
    const bool given_data = lower_extension(file) != ".ibadr";
    out.data = given_data ? file : with_extension(file, ".ibdat");
    auto addresses = given_data ? with_extension(file, ".ibadr") : file;
    std::ifstream in(out.data, std::ios::binary);
    std::array<u8, kDumpHeader> h{};
    in.read(reinterpret_cast<char*>(h.data()), h.size());
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot read " + path_to_utf8(out.data));
    }
    if (std::memcmp(h.data(), kDumpData.data(), kDumpData.size()) != 0) {
        return fail(ErrorCode::parse, path_to_utf8(out.data) + " is not an IsoBuster debug dump");
    }
    auto& info = out.info;
    info.version = static_cast<u32>(get_le(h, 0x1A, 2));
    info.block_bytes = static_cast<u32>(get_le(h, 0x1C, 4));
    info.raw_bytes = static_cast<u32>(get_le(h, 0x20, 4));
    info.device_type = static_cast<u32>(get_le(h, 0x24, 4));
    info.medium_blocks = get_le(h, 0x28, 8);
    if (info.version != 1 && info.version != 2) {
        return fail(ErrorCode::unsupported,
                    "Debug dumps of version " + std::to_string(info.version) + " are not supported");
    }
    const u32 b = info.block_bytes;
    if (b != 512 && b != 1024 && b != 2048 && b != 2336 && b != 2352 && b != 4096) {
        return fail(ErrorCode::unsupported, "Debug dump blocks of " + std::to_string(b) + " bytes are not supported");
    }
    std::error_code error;
    const u64 data_bytes = std::filesystem::file_size(out.data, error);
    if (!std::filesystem::exists(addresses)) {
        addresses = with_extension(out.data, ".IBADR");
    }
    auto list = read_whole(addresses, u64{1} << 33U);
    if (!list.ok()) {
        return list.error();
    }
    const auto& a = list.value();
    if (a.size() < kDumpAddresses.size() || std::memcmp(a.data(), kDumpAddresses.data(), kDumpAddresses.size()) != 0) {
        return fail(ErrorCode::parse, path_to_utf8(addresses) + " is not the address list of a debug dump");
    }
    const usize entry = info.version == 2 ? 8 : 4;
    const u64 entries = (a.size() - kDumpAddresses.size()) / entry;
    info.blocks = std::min<u64>(entries, (data_bytes - kDumpHeader) / b);
    out.map.reserve(static_cast<usize>(info.blocks));
    for (u64 i = 0; i < info.blocks; ++i) {
        out.map.emplace_back(get_le(a, kDumpAddresses.size() + static_cast<usize>(i) * entry, entry), i);
    }
    std::stable_sort(out.map.begin(), out.map.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    out.map.erase(
        std::unique(out.map.begin(), out.map.end(), [](const auto& x, const auto& y) { return x.first == y.first; }),
        out.map.end());
    info.distinct = out.map.size();
    return out;
}

/// Reads the blocks of a dump by byte offset of the medium: a block that the dump does not hold gives zeros.
class DumpReader {
public:
    /// Keeps the map and opens the .ibdat file on the first read.
    DumpReader(std::filesystem::path data, u32 block, std::vector<std::pair<u64, u64>> map)
        : data_(std::move(data)), block_(block), map_(std::move(map)) {}

    /// Reads each block of the range from its place in the .ibdat file.
    Result<void> read(u64 offset, std::span<u8> out) {
        if (!in_.is_open()) {
            in_.open(data_, std::ios::binary);
        }
        usize done = 0;
        while (done < out.size()) {
            const u64 at = offset + done;
            const u64 lba = at / block_;
            const u64 within = at % block_;
            const usize n = static_cast<usize>(std::min<u64>(block_ - within, out.size() - done));
            const auto it = std::lower_bound(map_.begin(), map_.end(), std::pair<u64, u64>{lba, 0},
                                             [](const auto& x, const auto& y) { return x.first < y.first; });
            if (it == map_.end() || it->first != lba) {
                std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(done), n, u8{0});
            } else {
                in_.clear();
                in_.seekg(static_cast<std::streamoff>(kDumpHeader + it->second * block_ + within));
                in_.read(reinterpret_cast<char*>(out.data() + done), static_cast<std::streamsize>(n));
                if (!in_) {
                    return fail(ErrorCode::io, "Cannot read " + path_to_utf8(data_));
                }
            }
            done += n;
        }
        return {};
    }

private:
    std::filesystem::path data_;
    u64 block_;
    std::vector<std::pair<u64, u64>> map_;
    std::ifstream in_;
};

}  // namespace

/// Parses the two files and gives the facts.
Result<IbDumpInfo> read_ib_dump(const std::filesystem::path& file) {
    auto parsed = parse_dump(file);
    if (!parsed.ok()) {
        return parsed.error();
    }
    return parsed.value().info;
}

/// Makes one track from the blocks of the dump.
Result<std::unique_ptr<DiscImage>> open_ib_dump(const std::filesystem::path& file) {
    auto parsed = parse_dump(file);
    if (!parsed.ok()) {
        return parsed.error();
    }
    auto& p = parsed.value();
    const u32 block = p.info.block_bytes;
    const u64 last = p.map.empty() ? 0 : p.map.back().first + 1;
    const u64 blocks = p.info.medium_blocks != 0 ? p.info.medium_blocks : last;
    if (blocks == 0) {
        return fail(ErrorCode::parse, "The debug dump holds no block");
    }
    const bool user = block != 2336 && block != 2352;
    const u64 sectors = user ? (blocks * block + kUserSectorBytes - 1) / kUserSectorBytes : blocks;
    if (sectors > static_cast<u64>(std::numeric_limits<s32>::max() / 2)) {
        return fail(ErrorCode::parse, "The debug dump gives a medium that is too large");
    }
    const u64 first_lba = p.map.empty() ? 0 : p.map.front().first;
    auto reader = std::make_shared<DumpReader>(p.data, block, std::move(p.map));
    /// Reads through the shared reader.
    ImageReader read = [reader](u64 offset, std::span<u8> out) { return reader->read(offset, out); };
    TrackMode mode = user ? TrackMode::mode1 : TrackMode::mode2;
    if (block == 2352) {
        // The mode of the first stored sector: audio without the sync bytes.
        std::array<u8, kRawSectorBytes> first{};
        if (auto r = read(first_lba * block, first); !r.ok()) {
            return r.error();
        }
        mode =
            find_cd_sync(std::span<const u8>(first).first(16)) == usize{0} ? raw_sector_mode(first) : TrackMode::audio;
    }
    ImageExtent e;
    e.count = static_cast<u32>(sectors);
    e.sector_bytes = user ? kUserSectorBytes : block;
    e.stride = e.sector_bytes;
    e.mode = mode;
    return std::make_unique<DiscImage>(one_track_layout(static_cast<s32>(sectors), mode),
                                       std::vector<std::filesystem::path>{p.data},
                                       std::vector<ImageReader>{std::move(read)}, std::vector<ImageExtent>{e});
}

/// Writes the header, then each user sector of the first data track with its LBA in the address list.
Result<void> write_ib_dump(const std::filesystem::path& ibdat, DiscImage& image,
                           const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& tracks = image.layout().tracks;
    const auto data =
        std::find_if(tracks.begin(), tracks.end(), [](const ImageTrack& t) { return t.mode != TrackMode::audio; });
    if (data == tracks.end()) {
        return fail(ErrorCode::invalid_argument, "The image has no data track");
    }
    if (data->start < 0) {
        return fail(ErrorCode::invalid_argument, "The data track starts before LBA 0");
    }
    auto source = image.track_source(static_cast<usize>(data - tracks.begin()));
    if (!source.ok()) {
        return source.error();
    }
    auto& s = *source.value();
    const u64 count = s.block_count();
    PartWriter blocks(ibdat, 0);
    std::array<u8, kDumpHeader> h{};
    std::memcpy(h.data(), kDumpData.data(), kDumpData.size());
    put_le(h, 0x1A, 2, 2);
    put_le(h, 0x1C, kUserSectorBytes, 4);
    put_le(h, 0x20, kRawSectorBytes, 4);
    put_le(h, 0x24, 5, 4);
    put_le(h, 0x28, static_cast<u64>(data->end), 8);
    if (auto r = blocks.write(h); !r.ok()) {
        return r;
    }
    std::vector<u8> list(kDumpAddresses.begin(), kDumpAddresses.end());
    list.resize(kDumpAddresses.size() + static_cast<usize>(count) * 8);
    constexpr u32 kRun = 64;
    std::vector<u8> user(usize{kRun} * kUserSectorBytes);
    for (u64 i = 0; i < count;) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        const auto n = static_cast<u32>(std::min<u64>(kRun, count - i));
        const auto part = std::span<u8>(user).first(usize{n} * kUserSectorBytes);
        if (auto r = s.read(i, n, part); !r.ok()) {
            return r;
        }
        if (auto r = blocks.write(part); !r.ok()) {
            return r;
        }
        for (u32 k = 0; k < n; ++k) {
            put_le(list, kDumpAddresses.size() + static_cast<usize>(i + k) * 8, static_cast<u64>(data->start) + i + k,
                   8);
        }
        i += n;
        if (progress) {
            progress(static_cast<f64>(i) / static_cast<f64>(count));
        }
    }
    if (auto r = blocks.commit(); !r.ok()) {
        return r;
    }
    return write_whole(with_extension(ibdat, ".ibadr"), list);
}

}  // namespace dc::fs
