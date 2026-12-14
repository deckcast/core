// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/raw_image.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

namespace {

/// The 12 bytes of sync at the start of a raw data sector (ECMA-130, 14.1).
constexpr std::array<u8, 12> kSync{0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
/// The sectors that one read of a scan holds.
constexpr u32 kChunkSectors = 1024;
/// A run of other sectors after the last data sector of a container, with fewer sectors than this (4 seconds), is
/// taken as the descriptor of the container, not as an audio track.
constexpr u32 kMinTailSectors = 300;
/// A run of other sectors between two data runs, with fewer sectors than this, is the pregap of the next track.
constexpr u32 kMaxGapSectors = 300;
/// A data run with fewer sectors than this is taken as a sync pattern in audio by chance.
constexpr u32 kMinDataRun = 4;
/// The byte offset of the first volume descriptor of a disc of 2048-byte sectors (sector 16).
constexpr u64 kVolumeDescriptorOffset = 16 * u64{kUserSectorBytes};

/// Tells if a file name ends with an extension, without case.
bool has_ext(const std::filesystem::path& file, std::string_view ext) {
    std::string e = file.extension().string();
    std::transform(e.begin(), e.end(), e.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return e == ext;
}

/// Gives the value of a BCD byte, or -1 when a digit is not 0 to 9.
int from_bcd(u8 b) noexcept {
    const int hi = b >> 4U;
    const int lo = b & 0x0FU;
    return hi > 9 || lo > 9 ? -1 : hi * 10 + lo;
}

/// Gives the LBA of a BCD time, or kNoHeader for a time that is not valid.
s32 bcd_time(const u8* msf) noexcept {
    const int m = from_bcd(msf[0]);
    const int s = from_bcd(msf[1]);
    const int f = from_bcd(msf[2]);
    if (m < 0 || s < 0 || s > 59 || f < 0 || f > 74) {
        return kNoHeader;
    }
    return msf_to_lba(static_cast<u8>(m), static_cast<u8>(s), static_cast<u8>(f));
}

/// Gives the LBA of the header of the raw sector at p (16 bytes) and puts its mode in mode, or gives kNoHeader.
s32 header_of(const u8* p, u8& mode) noexcept {
    mode = 0;
    if (std::memcmp(p, kSync.data(), kSync.size()) != 0 || (p[15] != 1 && p[15] != 2)) {
        return kNoHeader;
    }
    const s32 lba = bcd_time(p + 12);
    if (lba != kNoHeader) {
        mode = p[15];
    }
    return lba;
}

/// The Q channel of one sector: ADR 1, with a correct CRC.
struct QEntry {
    s32 lba{kNoHeader};  ///< The absolute time as an LBA, or kNoHeader when the Q channel is not usable.
    u8 track{0};         ///< The track number, 1 to 99.
    u8 index{0};         ///< The index, 0 to 99.
    u8 control{0};       ///< The control bits.
};

/// Gives the Q channel of 96 bytes of sub-channel, or an entry with kNoHeader.
QEntry parse_q(const u8* sub, SubFormat format) noexcept {
    std::array<u8, 12> q{};
    if (format == SubFormat::packed) {
        std::memcpy(q.data(), sub + 12, q.size());
    } else {
        for (u32 n = 0; n < kSubchannelBytes; ++n) {
            if (((sub[n] >> 6U) & 1U) != 0) {
                q[n / 8] = static_cast<u8>(q[n / 8] | (1U << (7 - n % 8)));
            }
        }
    }
    QEntry e;
    const u16 crc = cd_crc16(std::span<const u8>(q.data(), 10));
    if ((q[0] & 0x0FU) != 1 || q[10] != (crc >> 8U) || q[11] != (crc & 0xFFU)) {
        return e;
    }
    const int track = from_bcd(q[1]);
    const int index = from_bcd(q[2]);
    if (track < 1 || track > 99 || index < 0) {
        return e;
    }
    e.lba = bcd_time(q.data() + 7);
    e.track = static_cast<u8>(track);
    e.index = static_cast<u8>(index);
    e.control = static_cast<u8>(q[0] >> 4U);
    return e;
}

/// Reads bytes from an offset of a stream. It gives the bytes that it read.
usize read_at(std::ifstream& in, u64 offset, std::span<u8> out) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return static_cast<usize>(in.gcount());
}

/// The sectors of a file, one each stride bytes from an offset, with the header and the Q channel of each.
struct Scan {
    u64 offset{0};                 ///< The byte offset of the first sector.
    u32 stride{kRawSectorBytes};   ///< The bytes from one sector to the next.
    u32 count{0};                  ///< The sectors.
    std::vector<s32> lbas;         ///< The LBA of the header of each sector, or kNoHeader.
    std::vector<u8> modes;         ///< The mode of each data sector, or 0.
    std::optional<SubFormat> sub;  ///< The format of the sub-channel after each sector, when it has one.
    std::vector<QEntry> q;         ///< The Q channel of each sector, when the sectors have a sub-channel.
};

/// Reads all sectors of a file from an offset and examines their headers and Q channels.
Result<Scan> scan_sectors(std::ifstream& in, u64 size, u64 offset, u32 stride, std::optional<SubFormat> sub) {
    Scan scan;
    scan.offset = offset;
    scan.stride = stride;
    scan.sub = sub;
    const u64 count = size > offset ? (size - offset) / stride : 0;
    if (count == 0 || count > 0x7FFFFFFF) {
        return fail(ErrorCode::parse, "The image has no whole sector");
    }
    scan.count = static_cast<u32>(count);
    scan.lbas.resize(scan.count);
    scan.modes.resize(scan.count);
    if (sub) {
        scan.q.resize(scan.count);
    }
    std::vector<u8> buffer(usize{kChunkSectors} * stride);
    for (u32 first = 0; first < scan.count; first += kChunkSectors) {
        const u32 n = std::min(kChunkSectors, scan.count - first);
        const auto bytes = std::span<u8>(buffer.data(), usize{n} * stride);
        if (read_at(in, offset + u64{first} * stride, bytes) != bytes.size()) {
            return fail(ErrorCode::io, "Cannot read the sectors of the image");
        }
        classify_raw_sectors(bytes, stride, std::span<s32>(scan.lbas).subspan(first, n),
                             std::span<u8>(scan.modes).subspan(first, n));
        if (sub) {
            for (u32 i = 0; i < n; ++i) {
                scan.q[first + i] = parse_q(bytes.data() + usize{i} * stride + kRawSectorBytes, *sub);
            }
        }
    }
    return scan;
}

/// Gives the format of the sub-channel after the sectors from an offset, from the Q channels of the first sectors,
/// or nothing when no Q channel is usable.
std::optional<SubFormat> detect_sub(std::ifstream& in, u64 size, u64 offset) {
    std::array<u8, kSubchannelBytes> sub{};
    u32 packed = 0;
    u32 raw = 0;
    for (u32 i = 0; i < 64; ++i) {
        const u64 at = offset + u64{i} * kRawSubSectorBytes + kRawSectorBytes;
        if (at + kSubchannelBytes > size || read_at(in, at, sub) != sub.size()) {
            break;
        }
        packed += parse_q(sub.data(), SubFormat::packed).lba != kNoHeader ? 1U : 0U;
        raw += parse_q(sub.data(), SubFormat::raw).lba != kNoHeader ? 1U : 0U;
    }
    if (packed == 0 && raw == 0) {
        return std::nullopt;
    }
    return packed >= raw ? SubFormat::packed : SubFormat::raw;
}

/// A layout and the extents of its sectors.
struct Built {
    DiscLayout layout;
    std::vector<ImageExtent> extents;
};

/// Gives the extent of sectors of a scan from a sector index.
ImageExtent extent_of(const Scan& scan, u32 index, u32 count, s32 lba) {
    ImageExtent e;
    e.first = lba;
    e.count = count;
    e.offset = scan.offset + u64{index} * scan.stride;
    e.sector_bytes = kRawSectorBytes;
    e.stride = scan.stride;
    if (scan.sub) {
        e.sub_file = 0;
        e.sub_offset = e.offset + kRawSectorBytes;
        e.sub_stride = scan.stride;
        e.sub_format = *scan.sub;
    }
    return e;
}

/// Gives the mode of a data track from the header of its first sector.
TrackMode mode_at(const Scan& scan, s64 index) noexcept {
    if (index < 0 || index >= s64{scan.count}) {
        return TrackMode::mode1;
    }
    return scan.modes[static_cast<usize>(index)] == 2 ? TrackMode::mode2 : TrackMode::mode1;
}

/// Makes the tracks and indexes from the Q channels: a new track where the track number increases, index 1 where the
/// index becomes 1, and the later indexes. It gives nothing when less than half of the Q channels are usable or the
/// layout is not valid.
std::optional<Built> layout_from_q(const Scan& scan) {
    u32 usable = 0;
    std::optional<s64> base;
    for (u32 i = 0; i < scan.count; ++i) {
        if (scan.q[i].lba != kNoHeader) {
            ++usable;
            if (!base) {
                base = s64{scan.q[i].lba} - i;
            }
        }
    }
    if (!base || u64{usable} * 2 < scan.count || *base < -kLbaOffset || *base + scan.count > 0x7FFFFFFF) {
        return std::nullopt;
    }
    Built b;
    auto& tracks = b.layout.tracks;
    std::vector<bool> has_start;
    for (u32 i = 0; i < scan.count; ++i) {
        const auto& e = scan.q[i];
        if (e.lba == kNoHeader) {
            continue;
        }
        const auto lba = static_cast<s32>(*base + i);
        if (tracks.empty() || e.track > tracks.back().number) {
            if (!tracks.empty()) {
                tracks.back().end = lba;
            }
            ImageTrack t;
            t.number = e.track;
            t.control = static_cast<u8>(e.control & 0x0FU);
            t.pregap = lba;
            t.start = lba;
            tracks.push_back(t);
            has_start.push_back(e.index != 0);
        } else if (e.track == tracks.back().number) {
            auto& t = tracks.back();
            if (e.index >= 1 && !has_start.back()) {
                t.start = lba;
                has_start.back() = true;
            } else if (e.index >= 2 && e.index > 1 + t.indexes.size()) {
                t.indexes.push_back(lba);
            }
        }
    }
    const auto end = static_cast<s32>(*base + scan.count);
    tracks.back().end = end;
    for (auto& t : tracks) {
        if ((t.control & kControlData) != 0) {
            t.mode = mode_at(scan, s64{t.start} - *base);
        }
    }
    b.layout.sessions.push_back({1, end, 0});
    b.extents.push_back(extent_of(scan, 0, scan.count, static_cast<s32>(*base)));
    if (!b.layout.valid()) {
        return std::nullopt;
    }
    return b;
}

/// A run of sectors of a scan: data sectors with consecutive headers of one mode, or other sectors.
struct Run {
    u32 first{0};  ///< The first sector index.
    u32 count{0};  ///< The sectors.
    bool data{false};
    u8 mode{0};  ///< The mode of a data run.
    s32 lba{0};  ///< The LBA of the header of the first sector of a data run; then the LBA of the run.
};

/// Puts the sectors of a scan in runs.
std::vector<Run> runs_of(const Scan& scan) {
    std::vector<Run> runs;
    for (u32 i = 0; i < scan.count; ++i) {
        const bool data = scan.lbas[i] != kNoHeader;
        if (!runs.empty()) {
            auto& r = runs.back();
            const bool same =
                data ? r.data && r.mode == scan.modes[i] && s64{scan.lbas[i]} == s64{r.lba} + (i - r.first) : !r.data;
            if (same) {
                ++r.count;
                continue;
            }
        }
        runs.push_back({i, 1, data, scan.modes[i], data ? scan.lbas[i] : 0});
    }
    // A short data run is a sync pattern in audio by chance: join it to the other sectors.
    std::vector<Run> joined;
    for (auto r : runs) {
        if (r.data && r.count < kMinDataRun) {
            r.data = false;
        }
        if (!joined.empty() && !r.data && !joined.back().data) {
            joined.back().count += r.count;
        } else {
            joined.push_back(r);
        }
    }
    return joined;
}

/// Makes the tracks from the runs of a scan: each data run is a data track, each other run is an audio track. A
/// short run between two data runs is the pregap of the second. A jump of the header times of more than a gap
/// starts a new session. For a container, the runs before the first data run and a short run at the end are its
/// descriptor. It gives nothing for a container without a data run.
std::optional<Built> layout_from_runs(const Scan& scan, bool container) {
    auto runs = runs_of(scan);
    if (container) {
        while (!runs.empty() && !runs.front().data) {
            runs.erase(runs.begin());
        }
        if (!runs.empty() && !runs.back().data && runs.back().count < kMinTailSectors) {
            runs.pop_back();
        }
        if (runs.empty()) {
            return std::nullopt;
        }
    }
    // The LBA of sector i is base + i, from the header of the first data run; it moves at a jump of the headers.
    s64 base = -s64{runs.front().first};
    for (const auto& r : runs) {
        if (r.data) {
            base = s64{r.lba} - r.first;
            break;
        }
    }
    Built b;
    auto& l = b.layout;
    int session = 1;
    std::optional<usize> gap;
    for (usize k = 0; k < runs.size(); ++k) {
        auto& r = runs[k];
        const bool new_session = r.data && s64{r.lba} - r.first > base + kMaxGapSectors && !l.tracks.empty();
        if (r.data && s64{r.lba} - r.first > base) {
            base = s64{r.lba} - r.first;
        }
        const s64 lba = base + r.first;
        if (lba < -kLbaOffset || lba + r.count > 0x7FFFFFFF) {
            return std::nullopt;
        }
        r.lba = static_cast<s32>(lba);
        const bool between =
            !r.data && r.count < kMaxGapSectors && k > 0 && runs[k - 1].data && k + 1 < runs.size() && runs[k + 1].data;
        b.extents.push_back(extent_of(scan, r.first, r.count, r.lba));
        if (between) {
            gap = k;
            continue;
        }
        if (new_session) {
            l.sessions.push_back({session, l.tracks.back().end, 0});
            ++session;
            gap.reset();
        }
        ImageTrack t;
        t.number = static_cast<int>(l.tracks.size()) + 1;
        t.session = session;
        t.mode = r.data ? (r.mode == 2 ? TrackMode::mode2 : TrackMode::mode1) : TrackMode::audio;
        t.control = r.data ? kControlData : 0;
        t.pregap = gap ? runs[*gap].lba : r.lba;
        t.start = r.lba;
        t.end = static_cast<s32>(lba + r.count);
        if (!l.tracks.empty() && l.tracks.back().session == session && t.pregap > l.tracks.back().end) {
            t.pregap = l.tracks.back().end;
        }
        gap.reset();
        l.tracks.push_back(t);
    }
    if (l.tracks.empty() || l.tracks.size() > 99) {
        return std::nullopt;
    }
    l.sessions.push_back({session, l.tracks.back().end, 0});
    if (!l.valid()) {
        return std::nullopt;
    }
    return b;
}

/// Finds an ISO 9660 ("\1CD001\1") or UDF ("\0BEA01\1") volume descriptor in the first bytes of a file, at sector 16
/// or later of a run of 2048-byte sectors. It gives a layout of one Mode 1 track of these sectors.
std::optional<Built> layout_from_volume(std::ifstream& in, u64 size) {
    constexpr std::array<std::string_view, 2> kMagic{std::string_view("\1CD001\1", 7),
                                                     std::string_view("\0BEA01\1", 7)};
    constexpr usize kChunk = usize{1} << 20U;
    std::vector<u8> buffer(kChunk + 8);
    const u64 limit = std::min(size, kScanWindowBytes);
    for (u64 at = kVolumeDescriptorOffset; at < limit; at += kChunk) {
        const usize got = read_at(in, at, buffer);
        if (got < 8) {
            break;
        }
        for (usize i = 0; i + 8 <= got && i < kChunk; ++i) {
            if (buffer[i] != 1 && buffer[i] != 0) {
                continue;
            }
            for (const auto magic : kMagic) {
                if (std::memcmp(buffer.data() + i, magic.data(), magic.size()) != 0) {
                    continue;
                }
                const u64 offset = at + i - kVolumeDescriptorOffset;
                u64 sectors = (size - offset) / kUserSectorBytes;
                if (magic[1] == 'C') {
                    std::array<u8, 4> blocks{};
                    if (read_at(in, at + i + 80, blocks) == blocks.size()) {
                        const u64 v =
                            blocks[0] | (u64{blocks[1]} << 8U) | (u64{blocks[2]} << 16U) | (u64{blocks[3]} << 24U);
                        if (v > 16) {
                            sectors = std::min(sectors, v);
                        }
                    }
                }
                if (sectors <= 16 || sectors > 0x7FFFFFFF) {
                    continue;
                }
                Built b;
                const auto end = static_cast<s32>(sectors);
                b.layout.sessions.push_back({1, end, 0});
                ImageTrack t;
                t.mode = TrackMode::mode1;
                t.control = kControlData;
                t.end = end;
                b.layout.tracks.push_back(t);
                ImageExtent e;
                e.count = static_cast<u32>(sectors);
                e.offset = offset;
                e.sector_bytes = kUserSectorBytes;
                e.stride = kUserSectorBytes;
                e.mode = TrackMode::mode1;
                b.extents.push_back(e);
                return b;
            }
        }
    }
    return std::nullopt;
}

/// Finds the first raw sector in the first bytes of a file and gives its offset, or nothing.
std::optional<u64> find_first_sector(std::ifstream& in, u64 size) {
    constexpr usize kChunk = usize{1} << 20U;
    std::vector<u8> buffer(kChunk + 16);
    const u64 limit = std::min(size, kScanWindowBytes);
    for (u64 at = 0; at < limit; at += kChunk) {
        const usize got = read_at(in, at, buffer);
        if (const auto found = find_cd_sync(std::span<const u8>(buffer.data(), got))) {
            if (*found < kChunk) {
                return at + *found;
            }
        }
        if (got < buffer.size()) {
            break;
        }
    }
    return std::nullopt;
}

/// Tells if the raw sector at an offset has a header that is one sector after the header at another offset.
bool next_header(std::ifstream& in, u64 first, u64 second) {
    std::array<u8, 16> a{};
    std::array<u8, 16> b{};
    if (read_at(in, first, a) != a.size() || read_at(in, second, b) != b.size()) {
        return false;
    }
    u8 mode = 0;
    const s32 la = header_of(a.data(), mode);
    const s32 lb = header_of(b.data(), mode);
    return la != kNoHeader && lb != kNoHeader && s64{lb} == s64{la} + 1;
}

/// Gives the size of a file, or fails with not_found.
Result<u64> size_of(const std::filesystem::path& file) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    return size;
}

/// Makes the image of a built layout of one file.
std::unique_ptr<DiscImage> image_of(Built b, const std::filesystem::path& file) {
    return std::make_unique<DiscImage>(std::move(b.layout), std::vector<std::filesystem::path>{file},
                                       std::move(b.extents));
}

/// Gives the data file of a container: for BlindWrite descriptors, the .b6i or .b5i file of the same name.
Result<std::filesystem::path> data_file_of(const std::filesystem::path& file) {
    if (!has_ext(file, ".b5t") && !has_ext(file, ".b6t")) {
        return file;
    }
    for (const char* ext : {".b6i", ".B6I", ".b5i", ".B5I"}) {
        auto data = file;
        data.replace_extension(ext);
        if (std::filesystem::exists(data)) {
            return data;
        }
    }
    return fail(ErrorCode::not_found, "The data file (.b5i or .b6i) of " + path_to_utf8(file) + " is missing");
}

/// Splits a line of a GDI file into fields: spaces separate them, quotes hold a field with spaces.
std::vector<std::string> gdi_fields(std::string_view line) {
    std::vector<std::string> fields;
    usize i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        std::string field;
        if (line[i] == '"') {
            const usize close = line.find('"', i + 1);
            const usize stop = close == std::string_view::npos ? line.size() : close;
            field = std::string(line.substr(i + 1, stop - i - 1));
            i = stop + 1;
        } else {
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
                field.push_back(line[i++]);
            }
        }
        fields.push_back(std::move(field));
    }
    return fields;
}

/// Gives the value of a decimal field, or nothing.
std::optional<s64> number_of(const std::string& field) {
    if (field.empty() || field.size() > 12) {
        return std::nullopt;
    }
    s64 v = 0;
    for (const char c : field) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        v = v * 10 + (c - '0');
    }
    return v;
}

}  // namespace

/// A search for the sync bytes, then a check of the header after them.
std::optional<usize> find_cd_sync(std::span<const u8> bytes) noexcept {
    if (bytes.size() < 16) {
        return std::nullopt;
    }
    const u8* begin = bytes.data();
    const u8* const last = begin + bytes.size() - 16;
    const u8* p = begin;
    while (p <= last) {
        // The sync ends with 10 bytes FFh: find an FFh, then go back to the 00h before the first of them.
        const void* ff = std::memchr(p + 1, 0xFF, static_cast<usize>(last - p) + 1);
        if (ff == nullptr) {
            break;
        }
        const u8* start = static_cast<const u8*>(ff) - 1;
        u8 mode = 0;
        if (start >= p && header_of(start, mode) != kNoHeader) {
            return static_cast<usize>(start - begin);
        }
        p = start + 1;
    }
    return std::nullopt;
}

/// The packed form first, then the raw form.
std::optional<SubFormat> subchannel_format(std::span<const u8> sub) noexcept {
    if (sub.size() < kSubchannelBytes) {
        return std::nullopt;
    }
    if (parse_q(sub.data(), SubFormat::packed).lba != kNoHeader) {
        return SubFormat::packed;
    }
    if (parse_q(sub.data(), SubFormat::raw).lba != kNoHeader) {
        return SubFormat::raw;
    }
    return std::nullopt;
}

/// The header of each sector at the start of each stride.
void classify_raw_sectors(std::span<const u8> bytes, u32 stride, std::span<s32> lbas, std::span<u8> modes) noexcept {
    const usize count = std::min({bytes.size() / stride, lbas.size(), modes.size()});
    for (usize i = 0; i < count; ++i) {
        lbas[i] = header_of(bytes.data() + i * stride, modes[i]);
    }
}

/// The GDI lines, then one track for each line, in session 1 below LBA 45000 and in session 2 from it.
Result<std::unique_ptr<DiscImage>> open_gdi_image(const std::filesystem::path& gdi) {
    std::ifstream in(gdi, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(gdi));
    }
    std::string line;
    std::optional<s64> declared;
    while (!declared && std::getline(in, line)) {
        const auto f = gdi_fields(line);
        if (!f.empty()) {
            declared = number_of(f[0]);
            if (!declared) {
                return fail(ErrorCode::parse, path_to_utf8(gdi) + " does not start with the number of tracks");
            }
        }
    }
    if (!declared || *declared < 1 || *declared > 99) {
        return fail(ErrorCode::parse, path_to_utf8(gdi) + " has no tracks");
    }
    DiscLayout layout;
    std::vector<std::filesystem::path> files;
    std::vector<ImageExtent> extents;
    while (std::getline(in, line) && layout.tracks.size() < static_cast<usize>(*declared)) {
        const auto f = gdi_fields(line);
        if (f.empty()) {
            continue;
        }
        const auto number = number_of(f[0]);
        const auto lba = f.size() >= 5 ? number_of(f[1]) : std::nullopt;
        const auto type = f.size() >= 5 ? number_of(f[2]) : std::nullopt;
        const auto bytes = f.size() >= 5 ? number_of(f[3]) : std::nullopt;
        if (!number || !lba || !type || !bytes || *lba > 0x7FFFFFFF || (*bytes != 2352 && *bytes != 2048) ||
            *number != static_cast<s64>(layout.tracks.size()) + 1) {
            return fail(ErrorCode::parse, path_to_utf8(gdi) + " has a track line that is not valid: " + line);
        }
        const auto file = gdi.parent_path() / path_from_utf8(f[4]);
        auto size = size_of(file);
        if (!size) {
            return size.error();
        }
        const u64 sectors = size.value() / static_cast<u64>(*bytes);
        if (sectors == 0 || static_cast<u64>(*lba) + sectors > 0x7FFFFFFF) {
            return fail(ErrorCode::parse, path_to_utf8(file) + " has no whole sector");
        }
        ImageTrack t;
        t.number = static_cast<int>(*number);
        t.session = *lba >= kGdromHighDensityLba ? 2 : 1;
        t.control = *type == 4 ? kControlData : 0;
        t.mode = TrackMode::audio;
        if (*type == 4) {
            t.mode = TrackMode::mode1;
            if (*bytes == kRawSectorBytes) {
                std::ifstream data(file, std::ios::binary);
                std::array<u8, 16> head{};
                u8 mode = 0;
                if (read_at(data, 0, head) == head.size() && header_of(head.data(), mode) != kNoHeader && mode == 2) {
                    t.mode = TrackMode::mode2;
                }
            }
        }
        t.start = static_cast<s32>(*lba);
        t.pregap = t.start;
        t.end = static_cast<s32>(*lba + static_cast<s64>(sectors));
        if (!layout.tracks.empty()) {
            auto& prev = layout.tracks.back();
            if (prev.session == t.session && prev.end > t.start) {
                // The track before is longer than the gap to this track: its last sectors are not used.
                const s32 cut = prev.end - t.start;
                prev.end = t.start;
                if (prev.end <= prev.start) {
                    return fail(ErrorCode::parse, path_to_utf8(gdi) + " has tracks that overlap");
                }
                extents.back().count -= static_cast<u32>(cut);
            } else if (prev.session == t.session && prev.end < t.start) {
                t.pregap = prev.end;
            }
        }
        ImageExtent e;
        e.first = t.start;
        e.count = static_cast<u32>(sectors);
        e.file = files.size();
        e.sector_bytes = static_cast<u32>(*bytes);
        e.stride = e.sector_bytes;
        e.mode = t.mode == TrackMode::audio ? TrackMode::mode1 : t.mode;
        if (e.sector_bytes == kUserSectorBytes && t.mode == TrackMode::audio) {
            return fail(ErrorCode::parse, path_to_utf8(gdi) + " has an audio track of 2048-byte sectors");
        }
        files.push_back(file);
        extents.push_back(e);
        layout.tracks.push_back(t);
    }
    if (layout.tracks.size() != static_cast<usize>(*declared)) {
        return fail(ErrorCode::parse, path_to_utf8(gdi) + " has fewer tracks than it declares");
    }
    for (const auto& t : layout.tracks) {
        if (layout.sessions.empty() || layout.sessions.back().number != t.session) {
            layout.sessions.push_back({t.session, t.end, 0});
        }
        layout.sessions.back().leadout = t.end;
    }
    if (layout.sessions.front().number != 1) {
        for (auto& t : layout.tracks) {
            t.session = 1;
        }
        layout.sessions.resize(1);
        layout.sessions.front().number = 1;
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(gdi) + " has a track layout that is not valid");
    }
    return std::make_unique<DiscImage>(std::move(layout), std::move(files), std::move(extents));
}

/// A sync at byte 0 selects 2352 or 2448 bytes from the next header; else the size and the Q channel select them.
Result<std::unique_ptr<DiscImage>> open_raw_image(const std::filesystem::path& file) {
    auto size = size_of(file);
    if (!size) {
        return size.error();
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    u32 stride = kRawSectorBytes;
    std::optional<SubFormat> sub;
    if (next_header(in, 0, kRawSubSectorBytes)) {
        stride = kRawSubSectorBytes;
    } else if (!next_header(in, 0, kRawSectorBytes) && size.value() % kRawSubSectorBytes == 0 &&
               (size.value() % kRawSectorBytes != 0 || has_ext(file, ".2448"))) {
        stride = kRawSubSectorBytes;
    }
    if (stride == kRawSubSectorBytes) {
        sub = detect_sub(in, size.value(), 0);
    }
    auto scan = scan_sectors(in, size.value(), 0, stride, sub);
    if (!scan) {
        return fail(scan.error().code, path_to_utf8(file) + ": " + scan.error().message);
    }
    std::optional<Built> built;
    if (sub) {
        built = layout_from_q(scan.value());
    }
    if (!built) {
        built = layout_from_runs(scan.value(), false);
    }
    if (!built) {
        return fail(ErrorCode::parse, path_to_utf8(file) + " has no usable track layout");
    }
    return image_of(std::move(*built), file);
}

/// The first sync in the scan window, the stride from the next header, then the runs; else a volume descriptor.
Result<std::unique_ptr<DiscImage>> open_scanned_image(const std::filesystem::path& file) {
    auto data = data_file_of(file);
    if (!data) {
        return data.error();
    }
    auto size = size_of(data.value());
    if (!size) {
        return size.error();
    }
    std::ifstream in(data.value(), std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(data.value()));
    }
    std::optional<Built> built;
    if (const auto first = find_first_sector(in, size.value())) {
        std::optional<u32> stride;
        if (next_header(in, *first, *first + kRawSubSectorBytes)) {
            stride = kRawSubSectorBytes;
        } else if (next_header(in, *first, *first + kRawSectorBytes)) {
            stride = kRawSectorBytes;
        }
        if (stride) {
            const auto sub = *stride == kRawSubSectorBytes ? detect_sub(in, size.value(), *first) : std::nullopt;
            auto scan = scan_sectors(in, size.value(), *first, *stride, sub);
            if (!scan) {
                return fail(scan.error().code, path_to_utf8(data.value()) + ": " + scan.error().message);
            }
            if (sub) {
                built = layout_from_q(scan.value());
            }
            if (!built) {
                built = layout_from_runs(scan.value(), true);
            }
        }
    }
    if (!built) {
        built = layout_from_volume(in, size.value());
    }
    if (!built) {
        return fail(ErrorCode::parse, path_to_utf8(data.value()) +
                                          " has no sector that a scan can find: the descriptor of this container is "
                                          "not read, and its data can be compressed");
    }
    built->layout.estimated = true;
    return image_of(std::move(*built), data.value());
}

}  // namespace dc::fs
