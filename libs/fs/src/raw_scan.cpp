// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "raw_scan.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/raw_image.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace dc::fs::detail {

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

}  // namespace

/// The first bytes of the scrambler sequence that change the header: bytes 12 to 15 of a sector.
constexpr std::array<u8, 4> kHeaderScramble{0x01, 0x80, 0x00, 0x60};

/// The scrambler changes the time and the mode, but not the sync.
s32 header_of(const u8* p, u8& mode, SectorForm form) noexcept {
    mode = 0;
    if (std::memcmp(p, kSync.data(), kSync.size()) != 0) {
        return kNoHeader;
    }
    std::array<u8, 4> header{};
    for (usize i = 0; i < header.size(); ++i) {
        header[i] = static_cast<u8>(p[12 + i] ^ (form == SectorForm::scrambled ? kHeaderScramble[i] : 0));
    }
    if (header[3] != 1 && header[3] != 2) {
        return kNoHeader;
    }
    const s32 lba = bcd_time(header.data());
    if (lba != kNoHeader) {
        mode = header[3];
    }
    return lba;
}

/// A search for the sync bytes, then a check of the header after them.
std::optional<usize> find_sector(std::span<const u8> bytes, SectorForm form) noexcept {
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
        if (start >= p && header_of(start, mode, form) != kNoHeader) {
            return static_cast<usize>(start - begin);
        }
        p = start + 1;
    }
    return std::nullopt;
}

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
    if (q[1] == kLeadOutTrack) {
        e.track = kLeadOutTrack;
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

/// Reads all sectors of a file from an offset and examines their headers and Q channels.
Result<Scan> scan_sectors(std::ifstream& in, u64 size, u64 offset, u32 stride, std::optional<SubFormat> sub,
                          SectorForm form) {
    Scan scan;
    scan.offset = offset;
    scan.stride = stride;
    scan.sub = sub;
    scan.form = form;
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
        for (u32 i = 0; i < n; ++i) {
            scan.lbas[first + i] = header_of(bytes.data() + usize{i} * stride, scan.modes[first + i], form);
        }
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

namespace {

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

}  // namespace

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

namespace {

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

}  // namespace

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
        b.extents.back().scrambled = r.data && scan.form == SectorForm::scrambled;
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

/// Gives the size of a file, or fails with not_found.
Result<u64> size_of(const std::filesystem::path& file) {
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(file));
    }
    return size;
}

}  // namespace dc::fs::detail
