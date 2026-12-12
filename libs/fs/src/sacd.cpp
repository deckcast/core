// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/sacd.hpp>

#include <algorithm>
#include <cstring>

namespace dc::fs {

namespace {

/// The size of the data of one sector.
constexpr u32 kSector = 2048;
/// The first sector of the master TOC.
constexpr u64 kMasterToc = 510;
/// The DSD64 rate, the only rate that SACD defines.
constexpr u32 kDsd64 = 2'822'400;
/// The largest DST frame.
constexpr usize kMaxFrame = 65'536;

/// Reads a big-endian 16-bit value.
u16 be16(const u8* p) noexcept {
    return static_cast<u16>((p[0] << 8) | p[1]);
}

/// Reads a big-endian 32-bit value.
u32 be32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | p[3];
}

/// Gives the frame number of a time code: minutes, seconds and frames as binary bytes.
u32 time_code(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) * 60 + p[1]) * kSacdFramesPerSecond + p[2];
}

/// Gives a parse error.
Error parse_error(const char* message) {
    return Error{ErrorCode::parse, message};
}

/// Reads sectors of 2048 data bytes from an image with any stored sector size.
class SectorReader {
public:
    /// Keeps the source, the stored size and the offset of the data in a stored sector.
    SectorReader(BlockSource& source, u32 stored, u32 offset) noexcept
        : source_(source), stored_(stored), offset_(offset) {}

    /// Gives the number of sectors in the image.
    [[nodiscard]] u64 count() const noexcept { return source_.block_count() * source_.block_size() / stored_; }

    /// Reads the data of sector lsn into out, which holds 2048 bytes.
    Result<void> read(u64 lsn, u8* out) {
        if (lsn >= count()) {
            return parse_error("An SACD sector is past the end of the image.");
        }
        return source_.read_bytes(lsn * stored_ + offset_, std::span<u8>(out, kSector));
    }

    /// Reads count sectors from lsn into one buffer.
    Result<std::vector<u8>> read_many(u64 lsn, u32 n) {
        std::vector<u8> out(static_cast<usize>(n) * kSector);
        if (stored_ == kSector) {
            if (lsn + n > count()) {
                return parse_error("An SACD structure is past the end of the image.");
            }
            if (auto ok = source_.read_bytes(lsn * kSector, out); !ok.ok()) {
                return ok.error();
            }
            return out;
        }
        for (u32 i = 0; i < n; ++i) {
            if (auto ok = read(lsn + i, out.data() + static_cast<usize>(i) * kSector); !ok.ok()) {
                return ok.error();
            }
        }
        return out;
    }

private:
    BlockSource& source_;
    u32 stored_;
    u32 offset_;
};

/// Gives the text of a fixed field without the padding spaces and zeros at its end.
std::string fixed_text(const u8* p, usize n) {
    std::string s(reinterpret_cast<const char*>(p), n);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

/// Gives the zero-terminated string at position pos of a buffer, or an empty string when pos is 0 or outside.
std::string string_at(const std::vector<u8>& buf, usize pos, u8 charset) {
    if (pos == 0 || pos >= buf.size()) {
        return {};
    }
    const auto* begin = buf.data() + pos;
    const auto* end = std::find(begin, buf.data() + buf.size(), u8{0});
    return sacd_text_to_utf8(std::string_view(reinterpret_cast<const char*>(begin), static_cast<usize>(end - begin)),
                             charset);
}

/// Reads a genre entry.
SacdGenre genre_at(const u8* p) noexcept {
    return {p[0], p[3]};
}

/// Reads the track text of one SACDTTxt sector into the tracks.
void read_track_text(const std::vector<u8>& toc, usize at, SacdArea& area) {
    // The positions are from the start of the SACDTTxt sector. The strings can run to the end of the area TOC.
    const std::vector<u8> view(toc.begin() + static_cast<std::ptrdiff_t>(at), toc.end());
    for (usize i = 0; i < area.tracks.size(); ++i) {
        const usize pos = be16(view.data() + 8 + 2 * i);
        if (pos == 0 || pos + 4 > view.size()) {
            continue;
        }
        const u8 items = view[pos];
        usize p = pos + 4;
        for (u8 k = 0; k < items && p + 2 < view.size(); ++k) {
            const u8 type = view[p];
            std::string text = string_at(view, p + 2, area.charset);
            // The next item starts at the first byte that is not zero after the terminator.
            usize q = p + 2;
            while (q < view.size() && view[q] != 0) {
                ++q;
            }
            while (q < view.size() && view[q] == 0) {
                ++q;
            }
            p = q;
            SacdTrackText& t = area.tracks[i].text;
            switch (type) {
                case 0x01: t.title = std::move(text); break;
                case 0x02: t.performer = std::move(text); break;
                case 0x03: t.songwriter = std::move(text); break;
                case 0x04: t.composer = std::move(text); break;
                case 0x05: t.arranger = std::move(text); break;
                case 0x06: t.message = std::move(text); break;
                case 0x07: t.extra_message = std::move(text); break;
                default: break;  // Phonetic items and unknown items are not kept.
            }
        }
    }
}

/// Reads one area TOC.
Result<SacdArea> read_area(SectorReader& reader, u32 lsn, u32 sectors, bool multichannel) {
    if (sectors == 0 || sectors > 128) {
        return parse_error("The size of an SACD area TOC is not valid.");
    }
    auto data = reader.read_many(lsn, sectors);
    if (!data.ok()) {
        return data.error();
    }
    const std::vector<u8>& toc = data.value();
    const u8* h = toc.data();
    const char* want = multichannel ? "MULCHTOC" : "TWOCHTOC";
    if (std::memcmp(h, want, 8) != 0) {
        return parse_error("An SACD area TOC has a wrong signature.");
    }
    if (h[8] != 1) {
        return Error{ErrorCode::unsupported, "The SACD area TOC version is not supported."};
    }
    SacdArea area;
    area.multichannel = multichannel;
    area.toc_lsn = lsn;
    area.toc_sectors = sectors;
    area.max_byte_rate = be32(h + 16);
    if (h[20] != 4) {
        return Error{ErrorCode::unsupported, "The SACD sample rate is not supported."};
    }
    area.sample_rate = kDsd64;
    const u8 format = h[21] & 0x0FU;
    if (format != 0 && format != 2 && format != 3) {
        return Error{ErrorCode::unsupported, "The SACD frame format is not supported."};
    }
    area.format = static_cast<SacdFrameFormat>(format);
    area.channels = h[32];
    if (area.channels == 0 || area.channels > 6) {
        return parse_error("An SACD area has a wrong channel count.");
    }
    area.speaker_config = h[33];
    area.play_frames = time_code(h + 64);
    area.track_offset = h[68];
    const u32 track_count = h[69];
    area.first_lsn = be32(h + 72);
    area.last_lsn = be32(h + 76);
    if (area.last_lsn < area.first_lsn || area.last_lsn >= reader.count()) {
        return parse_error("The audio sectors of an SACD area are outside the image.");
    }
    area.charset = static_cast<u8>(h[90] & 0x07U);
    area.description = string_at(toc, be16(h + 144), area.charset);
    area.copyright = string_at(toc, be16(h + 146), area.charset);
    area.tracks.resize(track_count);
    for (u32 i = 0; i < track_count; ++i) {
        area.tracks[i].number = i + 1;
    }

    // Walk the sub-structures from the second sector. An unknown signature ends the walk.
    bool have_lsns = false;
    bool have_times = false;
    std::vector<usize> text_sectors;
    for (u32 s = 1; s < sectors;) {
        const usize at = static_cast<usize>(s) * kSector;
        const u8* p = toc.data() + at;
        if (std::memcmp(p, "SACDTTxt", 8) == 0) {
            text_sectors.push_back(at);
            s += 1;
        } else if (std::memcmp(p, "SACD_IGL", 8) == 0 && s + 2 <= sectors) {
            for (u32 i = 0; i < track_count; ++i) {
                area.tracks[i].isrc = fixed_text(p + 8 + 12 * i, 12);
                area.tracks[i].genre = genre_at(p + 3072 + 4 * i);
            }
            s += 2;
        } else if (std::memcmp(p, "SACD_ACC", 8) == 0) {
            s += 32;
        } else if (std::memcmp(p, "SACDTRL1", 8) == 0) {
            for (u32 i = 0; i < track_count; ++i) {
                area.tracks[i].start_lsn = be32(p + 8 + 4 * i);
                area.tracks[i].sectors = be32(p + 1028 + 4 * i);
            }
            have_lsns = true;
            s += 1;
        } else if (std::memcmp(p, "SACDTRL2", 8) == 0) {
            for (u32 i = 0; i < track_count; ++i) {
                area.tracks[i].start_frame = time_code(p + 8 + 4 * i);
                area.tracks[i].frames = time_code(p + 1028 + 4 * i);
            }
            have_times = true;
            s += 1;
        } else {
            break;
        }
    }
    if (!have_lsns || !have_times) {
        return parse_error("An SACD area TOC has no track list.");
    }
    if (!text_sectors.empty()) {
        read_track_text(toc, text_sectors.front(), area);
    }
    return area;
}

/// Splits the audio sectors of an area into frames, from a start sector, and calls emit for each complete frame
/// until emit gives false or the area ends.
template <typename Emit>
Result<void> demux(SectorReader& reader, const SacdArea& area, u32 start_lsn, Emit&& emit) {
    std::vector<u8> sector(kSector);
    SacdFrame frame;
    bool open = false;  // A frame is being collected.
    u32 dst_left = 0;   // The DST packets that the open frame still needs.
    const usize plain = area.frame_bytes();
    // Gives the open frame to emit when it is complete. Returns false when emit wants no more frames.
    const auto close = [&]() -> bool {
        bool more = true;
        if (open && (frame.dst ? dst_left == 0 : frame.bytes.size() == plain)) {
            more = emit(std::move(frame));
        }
        frame = SacdFrame{};
        open = false;
        return more;
    };
    for (u64 lsn = start_lsn; lsn <= area.last_lsn; ++lsn) {
        if (auto ok = reader.read(lsn, sector.data()); !ok.ok()) {
            return ok;
        }
        const u8 head = sector[0];
        const u32 packets = head >> 5U;
        const u32 frames = (head >> 2U) & 0x07U;
        const bool dst = (head & 0x01U) != 0;
        const usize record = dst ? 4 : 3;
        const usize records_at = 1 + 2 * static_cast<usize>(packets);
        usize data = records_at + record * frames;
        u32 next_record = 0;
        for (u32 k = 0; k < packets; ++k) {
            const u16 word = be16(sector.data() + 1 + 2 * k);
            const bool start = (word & 0x8000U) != 0;
            const u32 type = (word >> 11U) & 0x07U;
            const usize length = word & 0x07FFU;
            if (data + length > kSector) {
                return parse_error("An SACD audio sector has packets past its end. The audio can be encrypted.");
            }
            const u8* bytes = sector.data() + data;
            data += length;
            if (type != 2) {
                continue;  // Supplementary data and padding.
            }
            if (start) {
                if (!close()) {
                    return {};
                }
                if (next_record >= frames) {
                    return parse_error("An SACD audio sector has more frame starts than frame records.");
                }
                const u8* r = sector.data() + records_at + record * next_record++;
                frame.time = time_code(r);
                frame.dst = dst;
                dst_left = dst ? std::max<u32>(1U, (r[3] >> 2U) & 0x1FU) : 0;
                open = true;
            }
            if (!open) {
                continue;  // The end of a frame that started before the first sector read.
            }
            if (frame.bytes.size() + length > kMaxFrame) {
                return parse_error("An SACD frame is too large.");
            }
            frame.bytes.insert(frame.bytes.end(), bytes, bytes + length);
            if (frame.dst && dst_left > 0) {
                --dst_left;
            }
        }
    }
    close();
    return {};
}

/// Finds the stored sector size from the place of the master TOC signature.
Result<std::pair<u32, u32>> detect_format(BlockSource& source) {
    static constexpr std::array<std::pair<u32, u32>, 3> kFormats{{{2048, 0}, {2064, 12}, {2054, 6}}};
    const u64 bytes = source.block_count() * source.block_size();
    for (const auto& [stored, offset] : kFormats) {
        const u64 at = kMasterToc * stored + offset;
        if (at + 8 > bytes) {
            continue;
        }
        std::array<u8, 8> sig{};
        if (auto ok = source.read_bytes(at, sig); !ok.ok()) {
            return ok.error();
        }
        if (std::memcmp(sig.data(), "SACDMTOC", 8) == 0) {
            return std::pair<u32, u32>{stored, offset};
        }
    }
    return parse_error("The image is not an SACD image: it has no master TOC.");
}

}  // namespace

/// Converts ISO 8859-1 text to UTF-8, and gives other character sets back.
std::string sacd_text_to_utf8(std::string_view text, u8 charset) {
    if (charset != 0 && charset != 1 && charset != 2 && charset != 7) {
        return std::string(text);
    }
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        const auto c = static_cast<u8>(ch);
        if (c < 0x80) {
            out.push_back(c < 0x20 ? ' ' : ch);
        } else {
            out.push_back(static_cast<char>(0xC0U | (c >> 6U)));
            out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
        }
    }
    return out;
}

/// Reads the master TOC sector, the first master text sector, and each area TOC.
Result<SacdDisc> read_sacd(BlockSource& source) {
    auto format = detect_format(source);
    if (!format.ok()) {
        return format.error();
    }
    SectorReader reader(source, format.value().first, format.value().second);
    auto master = reader.read_many(kMasterToc, 2);
    if (!master.ok()) {
        return master.error();
    }
    const std::vector<u8>& m = master.value();
    SacdDisc disc;
    disc.stored_sector_size = format.value().first;
    disc.version_major = m[8];
    disc.version_minor = m[9];
    if (disc.version_major != 1) {
        return Error{ErrorCode::unsupported, "The SACD format version is not supported."};
    }
    disc.set_size = be16(m.data() + 16);
    disc.sequence = be16(m.data() + 18);
    disc.album_catalog = fixed_text(m.data() + 24, 16);
    for (usize i = 0; i < 4; ++i) {
        disc.album_genres[i] = genre_at(m.data() + 40 + 4 * i);
        disc.disc_genres[i] = genre_at(m.data() + 104 + 4 * i);
    }
    disc.hybrid = (m[80] & 0x80U) != 0;
    disc.disc_catalog = fixed_text(m.data() + 88, 16);
    disc.year = be16(m.data() + 120);
    disc.month = m[122];
    disc.day = m[123];
    if (m[128] > 0) {
        disc.language = fixed_text(m.data() + 136, 2);
        disc.charset = static_cast<u8>(m[138] & 0x07U);
    }
    // The first master text sector follows the master TOC sector.
    const std::vector<u8> text(m.begin() + kSector, m.end());
    if (std::memcmp(text.data(), "SACDText", 8) == 0) {
        SacdText* targets[2] = {&disc.album, &disc.disc};
        for (usize t = 0; t < 2; ++t) {
            const usize base = 16 + 16 * t;
            targets[t]->title = string_at(text, be16(text.data() + base), disc.charset);
            targets[t]->artist = string_at(text, be16(text.data() + base + 2), disc.charset);
            targets[t]->publisher = string_at(text, be16(text.data() + base + 4), disc.charset);
            targets[t]->copyright = string_at(text, be16(text.data() + base + 6), disc.charset);
        }
    }
    const u32 stereo_lsn = be32(m.data() + 64);
    const u32 multi_lsn = be32(m.data() + 72);
    if (stereo_lsn != 0) {
        auto area = read_area(reader, stereo_lsn, be16(m.data() + 84), false);
        if (!area.ok()) {
            return area.error();
        }
        disc.stereo = std::move(area.value());
    }
    if (multi_lsn != 0) {
        auto area = read_area(reader, multi_lsn, be16(m.data() + 86), true);
        if (!area.ok()) {
            return area.error();
        }
        disc.multichannel = std::move(area.value());
    }
    return disc;
}

/// Starts at the area's first audio sector and keeps the frames in the range of time codes.
Result<std::vector<SacdFrame>> read_sacd_frames(BlockSource& source, const SacdDisc& disc, const SacdArea& area,
                                                u32 first, u32 count) {
    SectorReader reader(source, disc.stored_sector_size,
                        disc.stored_sector_size == 2048   ? 0
                        : disc.stored_sector_size == 2064 ? 12
                                                          : 6);
    // Start a little before the track that holds frame first, as a seek hint. Frames before first are dropped.
    u32 start = area.first_lsn;
    for (const SacdTrack& t : area.tracks) {
        if (t.start_frame <= first && t.start_lsn > area.first_lsn && t.start_lsn - 1 > start &&
            t.start_lsn <= area.last_lsn) {
            start = t.start_lsn - 1;
        }
    }
    std::vector<SacdFrame> out;
    const u64 end = static_cast<u64>(first) + count;
    auto ok = demux(reader, area, start, [&](SacdFrame&& f) {
        if (f.time >= end) {
            return false;
        }
        if (f.time >= first && (out.empty() || f.time > out.back().time)) {
            out.push_back(std::move(f));
        }
        return out.size() < count;
    });
    if (!ok.ok()) {
        return ok.error();
    }
    return out;
}

/// Reads the frames of the track and splits each plain frame into its channels.
Result<formats::DsdAudio> read_sacd_track(BlockSource& source, const SacdDisc& disc, const SacdArea& area,
                                          const SacdTrack& track) {
    auto frames = read_sacd_frames(source, disc, area, track.start_frame, track.frames);
    if (!frames.ok()) {
        return frames.error();
    }
    formats::DsdAudio audio;
    audio.sample_rate = area.sample_rate;
    // A missing frame stays DSD silence, so that the track keeps its length.
    audio.channels.assign(area.channels,
                          std::vector<u8>(static_cast<usize>(track.frames) * kSacdFrameBytes, formats::kDsdSilence));
    const usize n = area.channels;
    for (const SacdFrame& f : frames.value()) {
        const u8* bytes = f.bytes.data();
        usize size = f.bytes.size();
        if (f.dst) {
            // A DST frame whose first bit is 0 holds plain DSD after its first byte.
            if (size == 0 || (bytes[0] & 0x80U) != 0) {
                return Error{ErrorCode::unsupported, "The track has DST-coded frames. Read them as DST frames."};
            }
            ++bytes;
            --size;
        }
        if (size < n * kSacdFrameBytes) {
            return parse_error("An SACD frame is shorter than one frame of audio.");
        }
        const usize at = static_cast<usize>(f.time - track.start_frame) * kSacdFrameBytes;
        for (usize c = 0; c < n; ++c) {
            u8* out = audio.channels[c].data() + at;
            const u8* in = bytes + c;
            for (usize k = 0; k < kSacdFrameBytes; ++k) {
                out[k] = in[k * n];
            }
        }
    }
    audio.samples = static_cast<u64>(track.frames) * kSacdFrameBytes * 8;
    if (area.channels == 2) {
        audio.channel_ids = {"SLFT", "SRGT"};
    }
    return audio;
}

}  // namespace dc::fs
