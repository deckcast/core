// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Builds small SACD images for the dc_fs tests, from the documents of the format: a master TOC with its text and
/// manufacturer sectors and two copies, one area with its TOC (twice), the track lists, ISRCs, the access list, track
/// text, index points, and audio sectors with plain DSD (3 in 14) or DST frames. It also makes the images of the first
/// writer of DeckCast, which had another order of the lists.

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace dc::fs::test {

/// A track of a test image.
struct SacdTestTrack {
    u32 frames{75};              ///< The length in frames.
    std::string title;           ///< The title (text item 1).
    std::string performer;       ///< The performer (text item 2).
    std::string isrc;            ///< The ISRC, 12 characters, or empty.
    std::vector<u32> indexes{};  ///< The frames where index 2 and higher start.
};

/// The content of a test image.
struct SacdTestDisc {
    u32 channels{2};                                        ///< 2, 5 or 6.
    bool multichannel{false};                               ///< True: the area is MULCHTOC in the multi-channel slot.
    bool dst{false};                                        ///< True: the frames are DST frames, from dst_frames.
    std::vector<SacdTestTrack> tracks;                      ///< The tracks, one after the other from frame 0.
    std::vector<std::vector<u8>> dst_frames;                ///< The DST frames, one for each frame of the tracks.
    std::string album_title{"Rip. Tag. Mix. Sing. Cast."};  ///< The album title.
    std::string album_artist{"The DeckCast Band"};          ///< The album artist.
    std::string area_description{"Stereo"};                 ///< The area description.
    std::string catalog{"DC0001"};                          ///< The album and disc catalogue number.
    u32 stored_sector{2048};                                ///< The stored sector size: 2048 or 2064.
    u8 version{1};                                          ///< The major version of the format: 1 or 2.
    bool old_layout{false};  ///< True: the layout of the first writer (area at 540, track text first, no pointers).
};

/// Gives the byte of plain DSD for byte k of channel c of frame f, so that the tests can check every byte.
inline u8 test_dsd_byte(u32 f, u32 k, u32 c) noexcept {
    return static_cast<u8>((f * 31U + k * 7U + c * 101U) & 0xFFU);
}

/// Writes big-endian values into a sector buffer.
class SectorWriter {
public:
    /// Writes a 16-bit value.
    static void be16(u8* p, u32 v) noexcept {
        p[0] = static_cast<u8>(v >> 8U);
        p[1] = static_cast<u8>(v);
    }
    /// Writes a 32-bit value.
    static void be32(u8* p, u32 v) noexcept {
        be16(p, v >> 16U);
        be16(p + 2, v);
    }
    /// Writes a time code: minutes, seconds, frames.
    static void time(u8* p, u32 frame) noexcept {
        p[0] = static_cast<u8>(frame / 4500U);
        p[1] = static_cast<u8>(frame / 75U % 60U);
        p[2] = static_cast<u8>(frame % 75U);
    }
    /// Writes a zero-terminated string at pos and gives the position after it.
    static usize text(u8* base, usize pos, const std::string& s) noexcept {
        std::memcpy(base + pos, s.data(), s.size());
        base[pos + s.size()] = 0;
        return pos + s.size() + 1;
    }
};

/// The audio sectors of an area, with the start sector of each frame.
struct SacdTestAudio {
    std::vector<std::vector<u8>> sectors;  ///< The audio sectors.
    std::vector<u32> frame_sector;         ///< For each frame, the index of the sector where it starts.
};

/// Makes plain DSD 3-in-14 audio sectors: 32 bytes of header, records and supplementary data, then 2016 bytes of
/// audio. The last sector ends with a dummy frame of padding, but not in the old layout.
inline SacdTestAudio plain_audio(u32 frames, u32 channels, bool old_layout) {
    std::vector<u8> stream;
    const u32 per = channels * 4704U;
    stream.reserve(static_cast<usize>(frames) * per);
    for (u32 f = 0; f < frames; ++f) {
        for (u32 k = 0; k < 4704U; ++k) {
            for (u32 c = 0; c < channels; ++c) {
                stream.push_back(test_dsd_byte(f, k, c));
            }
        }
    }
    constexpr usize kAudio = 2016;
    SacdTestAudio out;
    for (usize at = 0; at < stream.size(); at += kAudio) {
        std::vector<u8> s(2048, 0);
        const usize n = std::min(kAudio, stream.size() - at);
        // The frame that starts in this sector, if any.
        const usize next_start = (at + per - 1) / per * per;
        const bool starts = next_start < at + n;
        const usize first_part = starts ? next_start - at : n;
        const usize second_part = n - first_part;
        u32 packets = 1;  // The padding packet.
        packets += first_part > 0 ? 1 : 0;
        packets += starts ? 1 : 0;
        const usize head = 1 + 2 * packets + (starts ? 3 : 0);
        s[0] = static_cast<u8>((packets << 5U) | ((starts ? 1U : 0U) << 2U));
        usize r = 1;
        SectorWriter::be16(s.data() + r, ((old_layout ? 7U : 3U) << 11U) | static_cast<u32>(32 - head));
        r += 2;
        if (first_part > 0) {
            SectorWriter::be16(s.data() + r, (2U << 11U) | static_cast<u32>(first_part));
            r += 2;
        }
        if (starts) {
            SectorWriter::be16(s.data() + r, 0x8000U | (2U << 11U) | static_cast<u32>(second_part));
            r += 2;
            SectorWriter::time(s.data() + r, static_cast<u32>(next_start / per));
            out.frame_sector.push_back(static_cast<u32>(out.sectors.size()));
        }
        std::memcpy(s.data() + 32, stream.data() + at, n);
        out.sectors.push_back(std::move(s));
    }
    if (old_layout) {
        return out;
    }
    // The dummy frame: a padding packet with the frame start bit and a time of FF FF FF.
    const usize rest = stream.size() % kAudio;
    if (rest == 0) {
        out.sectors.emplace_back(2048, u8{0});
    }
    u8* s = out.sectors.back().data();
    const u32 packets = rest == 0 ? 2 : 3;
    const usize head = 1 + 2 * packets + 3;
    s[0] = static_cast<u8>((packets << 5U) | (1U << 2U));
    SectorWriter::be16(s + 1, (3U << 11U) | static_cast<u32>(32 - head));
    if (rest != 0) {
        SectorWriter::be16(s + 3, (2U << 11U) | static_cast<u32>(rest));
    }
    SectorWriter::be16(s + 2 * packets - 1, 0x8000U | (7U << 11U) | static_cast<u32>(kAudio - rest));
    std::memset(s + 2 * packets + 1, 0xFF, 3);
    return out;
}

/// Makes DST audio sectors: the frames back to back, one packet of the current frame in each sector, and the start
/// of the next frame in the same sector when there is space. The frame records give the sectors of each frame.
inline SacdTestAudio dst_audio(const std::vector<std::vector<u8>>& frames, u32 channels) {
    // Pass 1 counts the sectors of each frame; pass 2 writes them with the counts.
    std::vector<u32> counts(frames.size(), 0);
    SacdTestAudio out;
    for (int pass = 0; pass < 2; ++pass) {
        out = SacdTestAudio{};
        usize f = 0;
        usize used = 0;  // Bytes of frame f already written.
        while (f < frames.size()) {
            std::vector<u8> s(2048, 0);
            u32 packets = 0;
            u32 starts = 0;
            std::vector<std::pair<u16, const u8*>> parts;
            usize space = 2048 - 1;
            // The rest of the current frame, or its start.
            while (f < frames.size()) {
                const bool start = used == 0;
                const usize head = 2 + (start ? 4 : 0);
                if (space <= head || packets == 7 || (start && starts == 7)) {
                    break;
                }
                const usize n = std::min(frames[f].size() - used, space - head);
                parts.emplace_back(static_cast<u16>((start ? 0x8000U : 0U) | (2U << 11U) | n), frames[f].data() + used);
                if (start) {
                    out.frame_sector.push_back(static_cast<u32>(out.sectors.size()));
                    ++starts;
                }
                if (pass == 0) {
                    ++counts[f];
                }
                ++packets;
                space -= head + n;
                used += n;
                if (used < frames[f].size()) {
                    break;  // The frame continues in the next sector.
                }
                ++f;
                used = 0;
                if (packets >= 2) {
                    break;  // At most the end of one frame and the start of the next in one sector.
                }
            }
            s[0] = static_cast<u8>((packets << 5U) | (starts << 2U) | 1U);
            usize r = 1;
            for (const auto& [word, data] : parts) {
                SectorWriter::be16(s.data() + r, word);
                r += 2;
            }
            // The frame records, for the packets that start a frame.
            usize rec = r;
            const usize start_index = out.frame_sector.size() - starts;
            for (u32 k = 0; k < starts; ++k) {
                const usize frame_no = start_index + k;
                SectorWriter::time(s.data() + rec, static_cast<u32>(frame_no));
                const u32 channel_bits = channels == 6 ? 2U : channels == 5 ? 1U : 0U;
                s[rec + 3] = static_cast<u8>(((counts[frame_no] & 0x1FU) << 2U) | channel_bits);
                rec += 4;
            }
            usize data_at = rec;
            for (const auto& [word, data] : parts) {
                const usize n = word & 0x07FFU;
                std::memcpy(s.data() + data_at, data, n);
                data_at += n;
            }
            out.sectors.push_back(std::move(s));
        }
    }
    return out;
}

/// Builds an SACD image with one area.
inline std::vector<u8> build_sacd(const SacdTestDisc& d) {
    u32 total = 0;
    for (const auto& t : d.tracks) {
        total += t.frames;
    }
    const SacdTestAudio audio =
        d.dst ? dst_audio(d.dst_frames, d.channels) : plain_audio(total, d.channels, d.old_layout);
    // The places of the lists in the area TOC. The first writer had the track text first and no other lists.
    const u32 toc = d.old_layout ? 540 : 544;
    const u32 trl1_at = d.old_layout ? 4 : 1;
    const u32 igl_at = d.old_layout ? 2 : 3;
    const u32 access_at = d.dst && !d.old_layout ? 5 : 0;
    const u32 text_at = d.old_layout ? 1 : (access_at != 0 ? 37 : 5);
    const u32 index_at = d.old_layout ? 0 : text_at + 3;
    const u32 toc_sectors = d.old_layout ? 6 : index_at + 1;
    const u32 first_audio = toc + toc_sectors;
    const auto audio_count = static_cast<u32>(audio.sectors.size());
    const u32 last_audio = first_audio + audio_count - 1;
    const u32 toc2 = last_audio + 1;
    const u32 sectors = toc2 + toc_sectors;
    std::vector<u8> img(static_cast<usize>(sectors) * 2048, 0);
    const auto sector = [&](u32 lsn) { return img.data() + static_cast<usize>(lsn) * 2048; };

    // Master TOC.
    u8* m = sector(510);
    std::memcpy(m, "SACDMTOC", 8);
    m[8] = d.version;
    m[9] = 20;
    SectorWriter::be16(m + 16, 1);
    SectorWriter::be16(m + 18, 1);
    std::string cat = d.catalog;
    cat.resize(16, ' ');
    std::memcpy(m + 24, cat.data(), 16);
    std::memcpy(m + 88, cat.data(), 16);
    m[40] = 1;
    m[43] = 14;
    const usize slot = d.multichannel ? 72 : 64;
    SectorWriter::be32(m + slot, toc);
    SectorWriter::be32(m + slot + 4, toc2);
    SectorWriter::be16(m + (d.multichannel ? 86 : 84), toc_sectors);
    SectorWriter::be16(m + 120, 2026);
    m[122] = 12;
    m[123] = 12;
    m[128] = 1;
    m[136] = 'e';
    m[137] = 'n';
    m[138] = 2;
    for (u32 i = 0; i < 8; ++i) {
        std::memcpy(sector(511 + i), "SACDText", 8);
    }
    u8* text = sector(511);
    usize pos = 64;
    SectorWriter::be16(text + 16, static_cast<u32>(pos));
    pos = SectorWriter::text(text, pos, d.album_title);
    SectorWriter::be16(text + 18, static_cast<u32>(pos));
    pos = SectorWriter::text(text, pos, d.album_artist);
    SectorWriter::be16(text + 32, 16 + 48);  // The disc title is the same string as the album title.
    std::memcpy(sector(519), "SACD_Man", 8);
    for (const u32 copy : {520U, 530U}) {
        std::memcpy(sector(copy), sector(510), static_cast<usize>(10) * 2048);
    }

    // Area TOC.
    u8* a = sector(toc);
    std::memcpy(a, d.multichannel ? "MULCHTOC" : "TWOCHTOC", 8);
    a[8] = d.version;
    a[9] = 20;
    SectorWriter::be16(a + 10, toc_sectors);
    SectorWriter::be32(a + 16, d.channels * 352'800U);
    a[20] = 4;
    a[21] = d.dst ? 0 : 2;
    a[32] = static_cast<u8>(d.channels);
    a[33] = d.channels == 6 ? 4 : d.channels == 5 ? 3 : 0;
    SectorWriter::time(a + 64, total);
    a[69] = static_cast<u8>(d.tracks.size());
    SectorWriter::be32(a + 72, first_audio);
    SectorWriter::be32(a + 76, last_audio);
    a[80] = 1;
    a[88] = 'e';
    a[89] = 'n';
    a[90] = 2;
    SectorWriter::be16(a + 144, 208);
    SectorWriter::text(a, 208, d.area_description);

    u8* ttxt = sector(toc + text_at);
    std::memcpy(ttxt, "SACDTTxt", 8);
    usize tp = d.old_layout ? 8 + 2 * 255 : 4096;
    u8* igl = sector(toc + igl_at);
    std::memcpy(igl, "SACD_IGL", 8);
    u8* trl1 = sector(toc + trl1_at);
    std::memcpy(trl1, "SACDTRL1", 8);
    u8* trl2 = sector(toc + trl1_at + 1);
    std::memcpy(trl2, "SACDTRL2", 8);
    if (!d.old_layout) {
        SectorWriter::be16(a + 128, text_at);
        SectorWriter::be16(a + 130, index_at);
        SectorWriter::be16(a + 132, access_at);
        std::memcpy(sector(toc + index_at), "SACD_Ind", 8);
    }
    if (access_at != 0) {
        // One entry for each 10 frames: an error limit of 0 and the start sector.
        u8* acc = sector(toc + access_at);
        std::memcpy(acc, "SACD_ACC", 8);
        SectorWriter::be16(acc + 8, (total - 1) / 10 + 1);
        acc[10] = 10;
        for (u32 f = 0; f < total; f += 10) {
            const u32 lsn = first_audio + audio.frame_sector[f];
            u8* entry = acc + 16 + usize{f} / 2;
            entry[2] = static_cast<u8>(lsn >> 16U);
            SectorWriter::be16(entry + 3, lsn);
        }
    }
    usize ip = 524;
    u32 start = 0;
    for (usize i = 0; i < d.tracks.size(); ++i) {
        const SacdTestTrack& t = d.tracks[i];
        if (!d.old_layout && !t.indexes.empty()) {
            u8* list = sector(toc + index_at);
            SectorWriter::be16(list + 8 + 2 * i, static_cast<u32>(ip));
            list[ip++] = static_cast<u8>(t.indexes.size());
            for (const u32 index : t.indexes) {
                SectorWriter::time(list + ip, index);
                ip += 3;
            }
        }
        SectorWriter::be16(ttxt + 8 + 2 * i, static_cast<u32>(tp));
        ttxt[tp] = 2;
        tp += 4;
        ttxt[tp] = 0x01;
        ttxt[tp + 1] = 0x20;
        tp = SectorWriter::text(ttxt, tp + 2, t.title);
        tp = (tp + 3) / 4 * 4;
        ttxt[tp] = 0x02;
        ttxt[tp + 1] = 0x20;
        tp = SectorWriter::text(ttxt, tp + 2, t.performer);
        tp = (tp + 3) / 4 * 4;
        if (!t.isrc.empty()) {
            std::memcpy(igl + 8 + 12 * i, t.isrc.data(), 12);
        }
        igl[3072 + 4 * i] = 1;
        igl[3072 + 4 * i + 3] = 14;
        const u32 first_sector = audio.frame_sector[start];
        const u32 end_frame = start + t.frames;
        const u32 last_sector = end_frame < audio.frame_sector.size() ? audio.frame_sector[end_frame] : audio_count - 1;
        SectorWriter::be32(trl1 + 8 + 4 * i, first_audio + first_sector);
        SectorWriter::be32(trl1 + 1028 + 4 * i, last_sector - first_sector + 1);
        SectorWriter::time(trl2 + 8 + 4 * i, start);
        SectorWriter::time(trl2 + 1028 + 4 * i, t.frames);
        start = end_frame;
    }
    for (u32 i = 0; i < audio_count; ++i) {
        std::memcpy(sector(first_audio + i), audio.sectors[i].data(), 2048);
    }
    std::memcpy(sector(toc2), sector(toc), static_cast<usize>(toc_sectors) * 2048);

    if (d.stored_sector == 2048) {
        return img;
    }
    // Raw sectors: 12 bytes before the data and 4 after.
    std::vector<u8> raw(static_cast<usize>(sectors) * 2064, 0xEE);
    for (u32 i = 0; i < sectors; ++i) {
        std::memcpy(raw.data() + static_cast<usize>(i) * 2064 + 12, sector(i), 2048);
    }
    return raw;
}

}  // namespace dc::fs::test
