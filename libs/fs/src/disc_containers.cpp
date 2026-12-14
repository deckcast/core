// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_containers.hpp>
#include <deckcast/fs/raw_image.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

namespace {

/// The largest descriptor that the BlindWrite reader reads.
constexpr u64 kMaxDescriptorBytes = u64{16} << 20U;
/// The bytes of the fixed part of a BlindWrite data block, before the name.
constexpr usize kBlockFixedBytes = 52;
/// The bytes of a BlindWrite session header.
constexpr usize kSessionHeaderBytes = 16;
/// The bytes of a WinOnCD track block.
constexpr usize kC2dBlockBytes = 44;
/// The largest number of WinOnCD track blocks.
constexpr u32 kC2dMaxBlocks = 400;
/// The highest first LBA of a BlindWrite data block.
constexpr s32 kMaxBlockLba = 10'000'000;

/// Gives a little-endian u16.
u16 le16(const u8* p) noexcept {
    return static_cast<u16>(p[0] | (u32{p[1]} << 8U));
}

/// Gives a little-endian u32.
u32 le32(const u8* p) noexcept {
    return p[0] | (u32{p[1]} << 8U) | (u32{p[2]} << 16U) | (u32{p[3]} << 24U);
}

/// Gives a little-endian s32.
s32 les32(const u8* p) noexcept {
    return static_cast<s32>(le32(p));
}

/// Gives a little-endian u64.
u64 le64(const u8* p) noexcept {
    return le32(p) | (u64{le32(p + 4)} << 32U);
}

/// Gives a text in lower case (ASCII letters only).
std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return text;
}

/// Tells if a text ends with a suffix, without case.
bool ends_with_nocase(const std::string& text, std::string_view suffix) {
    return text.size() >= suffix.size() && lower(text.substr(text.size() - suffix.size())) == suffix;
}

/// Tells if a sector size is one that the containers store: 2048, 2336, 2352 or 2448.
bool known_sector_size(u32 size) noexcept {
    return size == kUserSectorBytes || size == 2336 || size == kRawSectorBytes || size == kRawSubSectorBytes;
}

/// Reads a whole file of at most limit bytes.
Result<std::vector<u8>> read_all(const std::filesystem::path& file, u64 limit) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    if (size > limit) {
        return fail(ErrorCode::parse, path_to_utf8(file) + " is too large for a descriptor");
    }
    std::vector<u8> bytes(static_cast<usize>(size));
    std::ifstream in(file, std::ios::binary);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(file));
    }
    return bytes;
}

/// Finds a file of a folder by its name, without case.
std::optional<std::filesystem::path> find_in_folder(const std::filesystem::path& folder, const std::string& name) {
    const auto exact = folder / path_from_utf8(name);
    if (std::filesystem::exists(exact)) {
        return exact;
    }
    const auto wanted = lower(name);
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder.empty() ? "." : folder, error)) {
        if (lower(path_to_utf8(entry.path().filename())) == wanted) {
            return entry.path();
        }
    }
    return std::nullopt;
}

/// Gives the UTF-8 text of a code unit of a name (UTF-16LE or one byte).
void append_unit(std::string& out, u32 unit) {
    if (unit < 0x80) {
        out.push_back(static_cast<char>(unit));
    } else if (unit < 0x800) {
        out.push_back(static_cast<char>(0xC0U | (unit >> 6U)));
        out.push_back(static_cast<char>(0x80U | (unit & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xE0U | (unit >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((unit >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (unit & 0x3FU)));
    }
}

/// Decodes the name of a data file (n bytes, UTF-16LE or one byte for each character) and gives its last path
/// part when it ends with .b5i or .b6i. A zero character makes the name not valid.
std::optional<std::string> decode_name(const u8* p, usize n, bool utf16) {
    std::string name;
    const usize step = utf16 ? 2 : 1;
    if (n % step != 0) {
        return std::nullopt;
    }
    for (usize i = 0; i < n; i += step) {
        const u32 unit = utf16 ? le16(p + i) : p[i];
        if (unit == 0) {
            return std::nullopt;
        }
        append_unit(name, unit);
    }
    if (!ends_with_nocase(name, ".b5i") && !ends_with_nocase(name, ".b6i")) {
        return std::nullopt;
    }
    const usize slash = name.find_last_of("\\/");
    return slash == std::string::npos ? name : name.substr(slash + 1);
}

/// A BlindWrite data block: a range of sectors in a data file.
struct BwBlock {
    std::string name;  ///< The name of the data file (the last path part).
    u32 bytes{0};      ///< The byte length of the stored data, or 0.
    u64 offset{0};     ///< The byte offset of the first sector in the data file.
    s32 first{0};      ///< The LBA of the first sector.
    u32 count{0};      ///< The sectors.
    u32 sector{0};     ///< The sector size, or 0 when the block does not state it.
    usize file{0};     ///< The data file (an index into the files of the image).
};

/// Reads a BlindWrite data block at an offset of the descriptor. It gives the block and the offset after it.
std::optional<std::pair<BwBlock, usize>> parse_block(const std::vector<u8>& d, usize at) {
    if (at + kBlockFixedBytes > d.size()) {
        return std::nullopt;
    }
    const u8* p = d.data() + at;
    BwBlock b;
    b.bytes = le32(p + 4);
    b.offset = le32(p + 24);
    b.first = les32(p + 40);
    b.count = le32(p + 44);
    const u32 length = le32(p + 48);
    if (b.count == 0 || b.first < -kLbaOffset || b.first >= kMaxBlockLba || length < 5 || length > 520) {
        return std::nullopt;
    }
    if (b.bytes != 0 && b.bytes % b.count == 0) {
        b.sector = b.bytes / b.count;
        if (!known_sector_size(b.sector)) {
            return std::nullopt;
        }
    }
    // The name: UTF-16LE with the length in characters, ASCII, or UTF-16LE with the length in bytes.
    const std::array<std::pair<usize, bool>, 3> forms{{{usize{length} * 2, true}, {length, false}, {length, true}}};
    for (const auto& [n, utf16] : forms) {
        if (at + kBlockFixedBytes + n + 4 > d.size()) {
            continue;
        }
        if (auto name = decode_name(p + kBlockFixedBytes, n, utf16)) {
            b.name = std::move(*name);
            return std::make_pair(b, at + kBlockFixedBytes + n + 4);
        }
    }
    return std::nullopt;
}

/// A BlindWrite track record.
struct BwTrack {
    int number{0};    ///< The track number.
    int session{0};   ///< The session.
    u8 type{0};       ///< The track type, 1 to 6.
    bool sub{false};  ///< The stored sectors have a sub-channel.
    u32 pregap{0};    ///< The pregap in sectors.
    s32 start{0};     ///< The LBA of index 1.
    u32 length{0};    ///< The sectors from index 1.
};

/// Reads a BlindWrite session with its records at an offset, with a step from one record to the next. It gives the
/// tracks and the offset after the session.
std::optional<std::pair<std::vector<BwTrack>, usize>> parse_session(const std::vector<u8>& d, usize at, int number,
                                                                    usize step) {
    const u8* h = d.data() + at;
    const usize entries = h[2];
    const s32 first = les32(h + 4);
    const s32 end = les32(h + 8);
    const int first_track = le16(h + 12);
    const int last_track = le16(h + 14);
    if (le16(h) != number || entries < 1 || entries > 103 || end <= first || first_track < 1 ||
        last_track < first_track || last_track > 99 || at + kSessionHeaderBytes + entries * step > d.size()) {
        return std::nullopt;
    }
    std::vector<BwTrack> tracks;
    for (usize k = 0; k < entries; ++k) {
        const u8* r = h + kSessionHeaderBytes + k * step;
        const u8 point = r[12];
        if (point == 0 || point == 0xA0 || point == 0xA1 || point == 0xA2) {
            continue;
        }
        if (point > 99) {
            return std::nullopt;
        }
        BwTrack t;
        t.number = point;
        t.session = static_cast<int>(le32(r + 58));
        t.type = r[0];
        t.sub = r[8] != 0;
        t.pregap = le32(r + 22);
        t.start = les32(r + 42);
        t.length = le32(r + 46);
        if (t.session != number || t.type < 1 || t.type > 6 || t.length == 0 || t.start < first || t.start > end) {
            return std::nullopt;
        }
        tracks.push_back(t);
    }
    std::sort(tracks.begin(), tracks.end(), [](const BwTrack& a, const BwTrack& b) { return a.number < b.number; });
    if (tracks.size() != static_cast<usize>(last_track - first_track + 1)) {
        return std::nullopt;
    }
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].number != first_track + static_cast<int>(i)) {
            return std::nullopt;
        }
    }
    return std::make_pair(std::move(tracks), at + kSessionHeaderBytes + entries * step);
}

/// Gives the mode of a BlindWrite track type: 1 audio, 2 and 6 Mode 1, 3 to 5 Mode 2.
TrackMode bw_mode(u8 type) noexcept {
    switch (type) {
        case 1: return TrackMode::audio;
        case 3:
        case 4:
        case 5: return TrackMode::mode2;
        default: return TrackMode::mode1;
    }
}

/// Sets the stored size of an extent from a sector size: 2448 is a raw sector with 96 bytes of sub-channel after it.
void set_sector_size(ImageExtent& e, u32 size, TrackMode mode) {
    e.stride = size;
    e.sector_bytes = size == kRawSubSectorBytes ? kRawSectorBytes : size;
    e.mode = mode == TrackMode::audio ? TrackMode::mode1 : mode;
    if (size == 2336) {
        e.mode = TrackMode::mode2;
    }
}

/// Fills in the sessions of a layout from the sessions of its tracks: the lead-out of a session is the end of its
/// last track. A stored pregap that starts after the end of the track before it, in the same session, starts at
/// that end.
void finish_layout(DiscLayout& l) {
    std::sort(l.tracks.begin(), l.tracks.end(),
              [](const ImageTrack& a, const ImageTrack& b) { return a.number < b.number; });
    for (usize i = 0; i < l.tracks.size(); ++i) {
        auto& t = l.tracks[i];
        if (i > 0 && l.tracks[i - 1].session == t.session && l.tracks[i - 1].end < t.pregap) {
            t.pregap = l.tracks[i - 1].end;
        }
        if (l.sessions.empty() || l.sessions.back().number != t.session) {
            l.sessions.push_back({t.session, t.end, 0});
        }
        l.sessions.back().leadout = std::max(l.sessions.back().leadout, t.end);
    }
}

/// Reads the tables of a BlindWrite descriptor and gives the image, or nothing when they are not usable.
std::unique_ptr<DiscImage> read_blindwrite(const std::filesystem::path& descriptor, const std::vector<u8>& d) {
    // The data blocks: a search for each place that holds a usable block.
    std::vector<BwBlock> blocks;
    usize at = 16;
    while (at + kBlockFixedBytes <= d.size()) {
        if (auto b = parse_block(d, at)) {
            blocks.push_back(std::move(b->first));
            at = b->second;
        } else {
            ++at;
        }
        if (blocks.size() > 1000) {
            return nullptr;
        }
    }
    if (blocks.empty()) {
        return nullptr;
    }
    // The sessions, in order, after the data blocks are found anywhere in the descriptor.
    std::vector<BwTrack> tracks;
    int number = 1;
    for (usize p = 16; p + kSessionHeaderBytes <= d.size(); ++p) {
        std::optional<std::pair<std::vector<BwTrack>, usize>> s;
        for (const usize step : {usize{64}, usize{72}}) {
            if (!s) {
                s = parse_session(d, p, number, step);
            }
        }
        if (s) {
            tracks.insert(tracks.end(), s->first.begin(), s->first.end());
            p = s->second - 1;
            ++number;
        }
    }
    if (tracks.empty()) {
        return nullptr;
    }
    // The data files, and the sector size of each block that does not state it.
    std::vector<std::filesystem::path> files;
    const auto folder = descriptor.parent_path();
    for (auto& b : blocks) {
        const auto file = find_in_folder(folder, b.name);
        if (!file) {
            return nullptr;
        }
        // On a file system without case (macOS, Windows), two names that differ in case are one file.
        const auto known = std::find_if(files.begin(), files.end(), [&](const std::filesystem::path& f) {
            std::error_code same_error;
            return f == *file || std::filesystem::equivalent(f, *file, same_error);
        });
        b.file = static_cast<usize>(known - files.begin());
        if (known == files.end()) {
            files.push_back(*file);
        }
        std::error_code error;
        const u64 size = std::filesystem::file_size(*file, error);
        if (error) {
            return nullptr;
        }
        if (b.sector == 0) {
            for (const u32 s : {kRawSectorBytes, kRawSubSectorBytes, kUserSectorBytes, u32{2336}}) {
                if (b.offset + u64{b.count} * s <= size && size >= b.offset && (size - b.offset) % s == 0) {
                    b.sector = s;
                    break;
                }
            }
        }
        if (b.sector == 0 || b.offset + u64{b.count} * b.sector > size) {
            return nullptr;
        }
    }
    DiscLayout layout;
    std::vector<ImageExtent> extents;
    for (const auto& t : tracks) {
        const auto block = std::find_if(blocks.begin(), blocks.end(), [&](const BwBlock& b) {
            return t.start >= b.first && s64{t.start} + t.length <= s64{b.first} + b.count;
        });
        if (block == blocks.end() || t.start < 0) {
            return nullptr;
        }
        const auto stored = static_cast<s32>(std::min<s64>({s64{t.pregap}, s64{t.start} - block->first, t.start}));
        ImageTrack it;
        it.number = t.number;
        it.session = t.session;
        it.mode = bw_mode(t.type);
        it.control = it.mode == TrackMode::audio ? 0 : kControlData;
        it.pregap = t.start - stored;
        it.start = t.start;
        it.end = static_cast<s32>(s64{t.start} + t.length);
        if (it.mode == TrackMode::audio && block->sector < kRawSectorBytes) {
            return nullptr;
        }
        ImageExtent e;
        e.first = it.pregap;
        e.count = static_cast<u32>(stored) + t.length;
        e.file = block->file;
        e.offset = block->offset + static_cast<u64>(it.pregap - block->first) * block->sector;
        set_sector_size(e, block->sector, it.mode);
        if (block->sector == kRawSubSectorBytes && t.sub) {
            e.sub_file = block->file;
            e.sub_offset = e.offset + kRawSectorBytes;
            e.sub_stride = kRawSubSectorBytes;
            e.sub_format = SubFormat::raw;
        }
        layout.tracks.push_back(it);
        extents.push_back(e);
    }
    finish_layout(layout);
    if (!layout.valid()) {
        return nullptr;
    }
    return std::make_unique<DiscImage>(std::move(layout), std::move(files), std::move(extents));
}

/// Finds the descriptor of a BlindWrite data file: the same name with .b6t or .b5t, also without a "-NN" part
/// number.
std::optional<std::filesystem::path> descriptor_of(const std::filesystem::path& data) {
    std::vector<std::filesystem::path> stems{data};
    const std::string stem = path_to_utf8(data.stem());
    if (stem.size() > 3 && stem[stem.size() - 3] == '-' && std::isdigit(static_cast<unsigned char>(stem.back())) &&
        std::isdigit(static_cast<unsigned char>(stem[stem.size() - 2]))) {
        stems.push_back(data.parent_path() / path_from_utf8(stem.substr(0, stem.size() - 3) + ".b6i"));
    }
    for (const auto& s : stems) {
        for (const char* ext : {".b6t", ".B6T", ".b5t", ".B5T"}) {
            auto d = s;
            d.replace_extension(ext);
            if (std::filesystem::exists(d)) {
                return d;
            }
        }
    }
    return std::nullopt;
}

/// A WinOnCD track block: one index of one track.
struct C2dBlock {
    u32 first{0};    ///< The LBA of the first sector.
    u32 last{0};     ///< The LBA of the last sector.
    u64 offset{0};   ///< The byte offset of the first sector.
    u32 sector{0};   ///< The sector size.
    int session{1};  ///< The session.
    int track{0};    ///< The track number.
    int index{0};    ///< The index: 0 for a pregap.
    u8 mode{0};      ///< 0 audio, 1 Mode 1, others Mode 2.

    /// Gives the sectors of the block.
    [[nodiscard]] u32 count() const noexcept { return last - first + 1; }
};

/// Reads the header and the track blocks of a WinOnCD file. It gives nothing for a file without the signature or a
/// usable table, and fails with unsupported for compressed data.
Result<std::optional<std::vector<C2dBlock>>> read_c2d_blocks(std::ifstream& in, u64 size) {
    std::array<u8, 512> header{};
    in.read(reinterpret_cast<char*>(header.data()), header.size());
    if (!in) {
        return std::optional<std::vector<C2dBlock>>{};
    }
    constexpr std::string_view kAdaptec = "Adaptec CeQuadrat VirtualCD File";
    constexpr std::string_view kRoxio = "Roxio Image File Format";
    if (std::memcmp(header.data(), kAdaptec.data(), kAdaptec.size()) != 0 &&
        std::memcmp(header.data(), kRoxio.data(), kRoxio.size()) != 0) {
        return std::optional<std::vector<C2dBlock>>{};
    }
    const u32 count = le16(header.data() + 36);
    const u32 table = le32(header.data() + 42);
    if (count < 1 || count > kC2dMaxBlocks || u64{table} + u64{count} * kC2dBlockBytes > size) {
        return std::optional<std::vector<C2dBlock>>{};
    }
    std::vector<u8> bytes(usize{count} * kC2dBlockBytes);
    in.seekg(static_cast<std::streamoff>(table));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) {
        return std::optional<std::vector<C2dBlock>>{};
    }
    std::vector<C2dBlock> blocks;
    for (u32 i = 0; i < count; ++i) {
        const u8* p = bytes.data() + usize{i} * kC2dBlockBytes;
        if (p[41] != 0) {
            return fail(ErrorCode::unsupported, "The WinOnCD image has compressed track data");
        }
        C2dBlock b;
        b.first = le32(p + 4);
        b.last = le32(p + 8);
        b.offset = le64(p + 12);
        b.sector = le32(p + 20);
        b.session = p[37] == 0 ? 1 : p[37];
        b.track = p[38];
        b.index = p[39];
        b.mode = p[40];
        if (le32(p) != kC2dBlockBytes || b.last < b.first || b.first > 0x7FFFFFFF - 1 - (b.last - b.first) ||
            !known_sector_size(b.sector) || b.track < 1 || b.track > 99 ||
            b.offset + u64{b.count()} * b.sector > size) {
            return std::optional<std::vector<C2dBlock>>{};
        }
        blocks.push_back(b);
    }
    return std::optional<std::vector<C2dBlock>>{std::move(blocks)};
}

/// Makes the tracks of the WinOnCD blocks: the index 1 block gives the start, the mode and the sector size, the
/// blocks from index 1 give the length and the indexes, and an index 0 block whose data ends where the index 1 data
/// starts is the stored pregap.
std::unique_ptr<DiscImage> c2d_image(const std::filesystem::path& file, std::ifstream& in,
                                     const std::vector<C2dBlock>& blocks) {
    std::map<int, std::vector<C2dBlock>> by_track;
    for (const auto& b : blocks) {
        by_track[b.track].push_back(b);
    }
    DiscLayout layout;
    std::vector<ImageExtent> extents;
    for (const auto& [number, list] : by_track) {
        const auto one = std::find_if(list.begin(), list.end(), [](const C2dBlock& b) { return b.index >= 1; });
        const C2dBlock& main = one == list.end() ? list.front() : *one;
        u64 length = 0;
        ImageTrack t;
        for (const auto& b : list) {
            if (b.index >= 1) {
                length += b.count();
                if (b.index >= 2 && b.first > main.first) {
                    t.indexes.push_back(static_cast<s32>(b.first));
                }
            }
        }
        length = std::max<u64>(length, main.count());
        if (u64{main.first} + length > 0x7FFFFFFF) {
            return nullptr;
        }
        std::sort(t.indexes.begin(), t.indexes.end());
        t.number = number;
        t.session = main.session;
        t.mode = main.mode == 0 ? TrackMode::audio : (main.mode == 1 ? TrackMode::mode1 : TrackMode::mode2);
        t.control = t.mode == TrackMode::audio ? 0 : kControlData;
        t.start = static_cast<s32>(main.first);
        t.pregap = t.start;
        t.end = static_cast<s32>(main.first + length);
        if (t.mode == TrackMode::audio && main.sector < kRawSectorBytes) {
            return nullptr;
        }
        ImageExtent e;
        e.first = t.start;
        e.count = static_cast<u32>(length);
        e.offset = main.offset;
        const auto zero = std::find_if(list.begin(), list.end(), [](const C2dBlock& b) { return b.index == 0; });
        if (one != list.end() && zero != list.end() && zero->sector == main.sector &&
            zero->offset + u64{zero->count()} * zero->sector == main.offset && zero->first < main.first) {
            t.pregap = static_cast<s32>(zero->first);
            e.first = t.pregap;
            e.count += zero->count();
            e.offset = zero->offset;
        }
        set_sector_size(e, main.sector, t.mode);
        if (main.sector == kRawSubSectorBytes) {
            std::array<u8, kSubchannelBytes> sub{};
            in.clear();
            in.seekg(static_cast<std::streamoff>(e.offset + kRawSectorBytes));
            in.read(reinterpret_cast<char*>(sub.data()), sub.size());
            e.sub_file = 0;
            e.sub_offset = e.offset + kRawSectorBytes;
            e.sub_stride = kRawSubSectorBytes;
            e.sub_format = subchannel_format(sub).value_or(SubFormat::raw);
        }
        layout.tracks.push_back(t);
        extents.push_back(e);
    }
    finish_layout(layout);
    if (!layout.valid()) {
        return nullptr;
    }
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{file}, std::move(extents));
}

}  // namespace

/// The descriptor of the file, its signature, its tables; else the scan of the data.
Result<std::unique_ptr<DiscImage>> open_blindwrite(const std::filesystem::path& file) {
    if (!std::filesystem::exists(file)) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    auto descriptor = file;
    if (lower(path_to_utf8(file.extension())) == ".b5i" || lower(path_to_utf8(file.extension())) == ".b6i") {
        const auto found = descriptor_of(file);
        if (!found) {
            return open_scanned_image(file);
        }
        descriptor = *found;
    }
    auto bytes = read_all(descriptor, kMaxDescriptorBytes);
    if (!bytes) {
        return bytes.error();
    }
    const auto& d = bytes.value();
    if (d.size() >= 16 && std::memcmp(d.data(), "BWT5 STREAM SIGN", 16) == 0) {
        if (auto image = read_blindwrite(descriptor, d)) {
            return image;
        }
    }
    return open_scanned_image(descriptor);
}

/// The header and the track blocks; else the scan of the file.
Result<std::unique_ptr<DiscImage>> open_winoncd(const std::filesystem::path& file) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    std::ifstream in(file, std::ios::binary);
    auto blocks = read_c2d_blocks(in, size);
    if (!blocks) {
        return fail(blocks.error().code, path_to_utf8(file) + ": " + blocks.error().message);
    }
    if (blocks.value()) {
        if (auto image = c2d_image(file, in, *blocks.value())) {
            return image;
        }
    }
    return open_scanned_image(file);
}

}  // namespace dc::fs
