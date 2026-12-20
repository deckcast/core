// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/cd_sector.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

namespace dc::fs {

namespace {

constexpr usize kHeaderBytes = 0x58;
constexpr usize kSessionBytes = 24;
constexpr usize kEntryBytes = 80;
constexpr usize kExtraBytes = 8;
constexpr usize kFooterBytes = 16;
/// The pregap of track 1 (00:00:00 to 00:02:00), which an MDF file does not hold.
constexpr u32 kFirstPregap = 150;

/// Reads a little-endian value of n bytes.
u64 get_le(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v |= u64{p[i]} << (8 * i);
    }
    return v;
}

/// Writes a little-endian value of n bytes.
void put_le(u8* p, u64 v, usize n) noexcept {
    for (usize i = 0; i < n; ++i) {
        p[i] = static_cast<u8>(v >> (8 * i));
    }
}

/// Gives the mode byte of a track entry: A9h audio, AAh Mode 1, ABh Mode 2.
u8 mode_byte(TrackMode mode) noexcept {
    switch (mode) {
        case TrackMode::audio: return 0xA9;
        case TrackMode::mode1: return 0xAA;
        case TrackMode::mode2: return 0xAB;
    }
    return 0xA9;
}

/// Gives the control bits of the ADR/control byte: ADR in the high 4 bits and the control in the low 4 bits. A byte
/// whose low 4 bits are 1 and whose high 4 bits are not 1 has the other order.
u8 control_of(u8 adr_ctl) noexcept {
    if ((adr_ctl & 0x0FU) == 1 && (adr_ctl >> 4U) != 1) {
        return static_cast<u8>(adr_ctl >> 4U);
    }
    return static_cast<u8>(adr_ctl & 0x0FU);
}

/// Gives the stored pregap of a track: its pregap, less the 150 sectors before LBA 0 for the first track.
u32 stored_pregap(u32 pregap, bool first) noexcept {
    return first ? (pregap > kFirstPregap ? pregap - kFirstPregap : 0) : pregap;
}

}  // namespace

/// Reads the header, the session blocks, the entry blocks and their extra blocks, then the name of the data file.
Result<std::unique_ptr<DiscImage>> open_alcohol(const std::filesystem::path& mds) {
    std::ifstream in(mds, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(mds));
    }
    const std::vector<u8> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < kHeaderBytes || std::memcmp(file.data(), "MEDIA DESCRIPTOR", 16) != 0) {
        return fail(ErrorCode::parse, path_to_utf8(mds) + " is not an MDS file");
    }
    if (file[0x10] >= 2) {
        return fail(ErrorCode::unsupported, path_to_utf8(mds) + " is an MDS version 2 file");
    }
    const auto fits = [&file](u64 at, u64 n) { return at + n <= file.size(); };
    const u64 sessions = get_le(&file[0x14], 2);
    const u64 sessions_at = get_le(&file[0x50], 4);
    if (sessions == 0 || !fits(sessions_at, sessions * kSessionBytes)) {
        return fail(ErrorCode::parse, path_to_utf8(mds) + " has no session blocks");
    }
    DiscLayout layout;
    std::vector<ImageExtent> extents;
    u64 footer_at = 0;
    bool first_track = true;
    for (u64 s = 0; s < sessions; ++s) {
        const u8* sb = &file[static_cast<usize>(sessions_at + s * kSessionBytes)];
        ImageSession session;
        session.leadout = static_cast<s32>(get_le(sb + 4, 4));
        session.number = static_cast<int>(get_le(sb + 8, 2));
        const u64 entries = sb[0x0A];
        const u64 entries_at = get_le(sb + 0x14, 4);
        if (!fits(entries_at, entries * kEntryBytes)) {
            return fail(ErrorCode::parse, path_to_utf8(mds) + " has a session outside the file");
        }
        for (u64 e = 0; e < entries; ++e) {
            const u8* b = &file[static_cast<usize>(entries_at + e * kEntryBytes)];
            const u8 point = b[4];
            if (point == 0xA0) {
                session.disc_type = b[0x0A];
                continue;
            }
            if (point < 1 || point > 99) {
                continue;
            }
            const u64 extra_at = get_le(b + 0x0C, 4);
            const auto sector_size = static_cast<u32>(get_le(b + 0x10, 2));
            if (!fits(extra_at, kExtraBytes) ||
                (sector_size != 2048 && sector_size != kRawSectorBytes && sector_size != 2448)) {
                return fail(ErrorCode::parse, "Track " + std::to_string(point) + " of the MDS file is damaged");
            }
            const auto pregap = static_cast<u32>(get_le(&file[static_cast<usize>(extra_at)], 4));
            const auto length = static_cast<u32>(get_le(&file[static_cast<usize>(extra_at) + 4], 4));
            if (footer_at == 0) {
                footer_at = get_le(b + 0x34, 4);
            }
            ImageTrack t;
            t.number = point;
            t.session = session.number;
            t.control = control_of(b[2]);
            const u8 mode = b[0] & 0x0FU;
            t.mode = mode == 0x09                          ? TrackMode::audio
                     : mode >= 0x0B && mode <= 0x0D        ? TrackMode::mode2
                     : mode == 0x0A || sector_size == 2048 ? TrackMode::mode1
                                                           : TrackMode::audio;
            if (t.mode != TrackMode::audio) {
                t.control = static_cast<u8>(t.control | kControlData);
            }
            t.start = static_cast<s32>(get_le(b + 0x24, 4));
            const u32 stored = stored_pregap(pregap, first_track);
            t.pregap = t.start - static_cast<s32>(stored);
            t.end = t.start + static_cast<s32>(length);
            ImageExtent x;
            x.first = t.pregap;
            x.count = stored + length;
            // The start offset is the place of index 1. The stored pregap is just before it.
            const u64 index1_at = get_le(b + 0x28, 8);
            if (index1_at < u64{stored} * sector_size) {
                return fail(ErrorCode::parse, "Track " + std::to_string(point) + " of the MDS file is damaged");
            }
            x.offset = index1_at - u64{stored} * sector_size;
            x.sector_bytes = sector_size == 2048 ? kUserSectorBytes : kRawSectorBytes;
            x.stride = sector_size;
            x.mode = t.mode;
            if (sector_size == 2448) {
                x.sub_file = 0;
                x.sub_offset = x.offset + kRawSectorBytes;
                x.sub_stride = sector_size;
                x.sub_format = SubFormat::raw;
            }
            extents.push_back(x);
            layout.tracks.push_back(std::move(t));
            first_track = false;
        }
        layout.sessions.push_back(session);
    }
    std::sort(layout.tracks.begin(), layout.tracks.end(),
              [](const ImageTrack& a, const ImageTrack& b) { return a.number < b.number; });
    for (auto& session : layout.sessions) {
        for (const auto& t : layout.tracks) {
            if (t.session == session.number) {
                session.leadout = std::max(session.leadout, t.end);
            }
        }
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(mds) + " has no usable layout");
    }

    // The name of the data file: "*.mdf" means the name of the MDS file with .mdf.
    auto data = mds;
    data.replace_extension(".mdf");
    if (footer_at != 0 && fits(footer_at, kFooterBytes)) {
        const u64 name_at = get_le(&file[static_cast<usize>(footer_at)], 4);
        const bool wide = get_le(&file[static_cast<usize>(footer_at) + 4], 4) != 0;
        std::string name;
        for (u64 i = name_at; i < file.size(); i += wide ? 2 : 1) {
            const u32 c = wide && i + 1 < file.size() ? static_cast<u32>(get_le(&file[static_cast<usize>(i)], 2))
                                                      : file[static_cast<usize>(i)];
            if (c == 0) {
                break;
            }
            name += c < 0x80 ? static_cast<char>(c) : '_';
        }
        if (!name.empty() && name.rfind("*.", 0) == 0) {
            data.replace_extension(name.substr(1));
        } else if (!name.empty()) {
            data = mds.parent_path() / path_from_utf8(name);
        }
    }
    if (!std::filesystem::exists(data)) {
        auto upper = data;
        upper.replace_extension(".MDF");
        if (!std::filesystem::exists(upper)) {
            return fail(ErrorCode::not_found, "Cannot find the data file " + path_to_utf8(data));
        }
        data = upper;
    }
    auto image =
        std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{data}, std::move(extents));
    // The DPM blocks: a count, the offset of each block, then for each block its number, start sector, resolution,
    // entry count and entries. Only the first block is used.
    const u64 dpm_at = get_le(&file[0x54], 4);
    if (dpm_at != 0 && fits(dpm_at, 8) && get_le(&file[static_cast<usize>(dpm_at)], 4) >= 1) {
        const u64 block_at = get_le(&file[static_cast<usize>(dpm_at) + 4], 4);
        if (fits(block_at, 16)) {
            const u8* b = &file[static_cast<usize>(block_at)];
            cd::DpmData dpm;
            dpm.start = static_cast<s32>(get_le(b + 4, 4));
            dpm.resolution = static_cast<u32>(get_le(b + 8, 4));
            const u64 count = get_le(b + 12, 4);
            if (dpm.resolution != 0 && fits(block_at + 16, count * 4)) {
                dpm.entries.resize(static_cast<usize>(count));
                for (usize i = 0; i < dpm.entries.size(); ++i) {
                    dpm.entries[i] = static_cast<u32>(get_le(b + 16 + i * 4, 4));
                }
                image->set_dpm(std::move(dpm));
            }
        }
    }
    return image;
}

/// Writes the MDF file track by track, then the MDS file: the header, the session blocks, the entry blocks of each
/// session (A0h, A1h, A2h, then the tracks), the extra blocks, one footer, the name "*.mdf" and the DPM block when the
/// image has DPM data.
Result<void> write_alcohol(const std::filesystem::path& mds, DiscImage& image, const std::function<void(f64)>& progress,
                           const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    if (!layout.valid()) {
        return fail(ErrorCode::invalid_argument, "The image has no valid layout");
    }
    if (layout.tracks.front().pregap < 0) {
        return fail(ErrorCode::invalid_argument, "The first track starts before LBA 0");
    }
    const bool sub = image.has_subchannel();
    const u32 sector_size = sub ? 2448 : kRawSectorBytes;
    auto mdf = mds;
    mdf.replace_extension(".mdf");
    const auto temp = [](const std::filesystem::path& p) {
        auto t = p;
        t += ".part";
        return t;
    };
    std::ofstream data(temp(mdf), std::ios::binary | std::ios::trunc);
    const auto abandon = [&](Error error) -> Result<void> {
        data.close();
        std::error_code ignored;
        std::filesystem::remove(temp(mdf), ignored);
        std::filesystem::remove(temp(mds), ignored);
        return error;
    };
    if (!data) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(mdf)));
    }
    std::vector<u64> offsets;
    u64 written = 0;
    u64 total = 0;
    for (const auto& t : layout.tracks) {
        total += static_cast<u64>(t.end - t.pregap);
    }
    u64 done = 0;
    constexpr u32 kRun = 64;
    std::vector<u8> raw(usize{kRun} * kRawSectorBytes);
    std::vector<u8> subs(usize{kRun} * kSubchannelBytes);
    std::vector<u8> out(usize{kRun} * sector_size);
    for (const auto& t : layout.tracks) {
        offsets.push_back(written);
        for (s32 lba = t.pregap; lba < t.end;) {
            if (cancel != nullptr && cancel->load()) {
                return abandon(fail(ErrorCode::conflict, "The write was cancelled"));
            }
            const auto n = static_cast<u32>(std::min<s32>(static_cast<s32>(kRun), t.end - lba));
            if (auto r = image.read_raw(lba, n, raw); !r.ok()) {
                return abandon(r.error());
            }
            if (sub) {
                if (auto r = image.read_subchannel(lba, n, subs); !r.ok()) {
                    return abandon(r.error());
                }
                for (u32 i = 0; i < n; ++i) {
                    u8* o = out.data() + usize{i} * sector_size;
                    std::memcpy(o, raw.data() + usize{i} * kRawSectorBytes, kRawSectorBytes);
                    unpack_subchannel(std::span<const u8, kSubchannelBytes>(subs.data() + usize{i} * kSubchannelBytes,
                                                                            kSubchannelBytes),
                                      std::span<u8, kSubchannelBytes>(o + kRawSectorBytes, kSubchannelBytes));
                }
                data.write(reinterpret_cast<const char*>(out.data()),
                           static_cast<std::streamsize>(usize{n} * sector_size));
            } else {
                data.write(reinterpret_cast<const char*>(raw.data()),
                           static_cast<std::streamsize>(usize{n} * kRawSectorBytes));
            }
            if (!data) {
                return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(mdf)));
            }
            written += u64{n} * sector_size;
            lba += static_cast<s32>(n);
            done += n;
            if (progress) {
                progress(static_cast<f64>(done) / static_cast<f64>(total));
            }
        }
    }
    data.close();

    // The places of the blocks in the MDS file.
    const usize sessions = layout.sessions.size();
    const usize tracks = layout.tracks.size();
    const usize entries_at = kHeaderBytes + sessions * kSessionBytes;
    const usize entries = sessions * 3 + tracks;
    const usize extras_at = entries_at + entries * kEntryBytes;
    const usize footer_at = extras_at + tracks * kExtraBytes;
    const usize name_at = footer_at + kFooterBytes;
    // The DPM data after the name: a count of 1, the offset of the block, then the block.
    const auto& dpm = image.dpm();
    const usize dpm_at = name_at + 8;
    const usize dpm_bytes = dpm.empty() ? 0 : 8 + 16 + dpm.entries.size() * 4;
    std::vector<u8> m(dpm.empty() ? name_at + 6 : dpm_at + dpm_bytes, 0);
    std::memcpy(m.data(), "MEDIA DESCRIPTOR", 16);
    m[0x10] = 1;
    m[0x11] = 3;
    put_le(&m[0x14], sessions, 2);
    put_le(&m[0x50], kHeaderBytes, 4);
    usize entry = 0;
    usize track_index = 0;
    for (usize s = 0; s < sessions; ++s) {
        const auto& session = layout.sessions[s];
        std::vector<usize> own;
        for (usize i = 0; i < tracks; ++i) {
            if (layout.tracks[i].session == session.number) {
                own.push_back(i);
            }
        }
        if (own.empty()) {
            return abandon(fail(ErrorCode::invalid_argument, "A session has no tracks"));
        }
        const auto& first = layout.tracks[own.front()];
        const auto& last = layout.tracks[own.back()];
        u8* sb = &m[kHeaderBytes + s * kSessionBytes];
        put_le(sb, static_cast<u64>(static_cast<s64>(s == 0 ? -static_cast<s32>(kFirstPregap) : first.pregap)), 4);
        put_le(sb + 4, static_cast<u64>(static_cast<s64>(session.leadout)), 4);
        put_le(sb + 8, static_cast<u64>(session.number), 2);
        sb[0x0A] = static_cast<u8>(3 + own.size());
        sb[0x0B] = 3;
        put_le(sb + 0x0C, static_cast<u64>(first.number), 2);
        put_le(sb + 0x0E, static_cast<u64>(last.number), 2);
        put_le(sb + 0x14, entries_at + entry * kEntryBytes, 4);
        const auto pointer = [&](u8 point, u8 control, u8 pmin, u8 psec, u8 pframe) {
            u8* b = &m[entries_at + entry * kEntryBytes];
            b[2] = static_cast<u8>(0x10U | control);
            b[4] = point;
            b[9] = pmin;
            b[0x0A] = psec;
            b[0x0B] = pframe;
            ++entry;
        };
        pointer(0xA0, first.control, static_cast<u8>(first.number), session.disc_type, 0);
        pointer(0xA1, last.control, static_cast<u8>(last.number), 0, 0);
        const auto leadout = lba_to_msf(session.leadout);
        pointer(0xA2, last.control, leadout[0], leadout[1], leadout[2]);
        for (const usize i : own) {
            const auto& t = layout.tracks[i];
            u8* b = &m[entries_at + entry * kEntryBytes];
            b[0] = mode_byte(t.mode);
            b[1] = sub ? 0x08 : 0x00;
            b[2] = static_cast<u8>(0x10U | t.control);
            b[4] = static_cast<u8>(t.number);
            const auto msf = lba_to_msf(t.start);
            b[9] = msf[0];
            b[0x0A] = msf[1];
            b[0x0B] = msf[2];
            const usize extra = extras_at + track_index * kExtraBytes;
            put_le(b + 0x0C, extra, 4);
            put_le(b + 0x10, sector_size, 2);
            put_le(b + 0x24, static_cast<u64>(t.start), 4);
            put_le(b + 0x28, offsets[i] + u64(static_cast<u32>(t.start - t.pregap)) * sector_size, 8);
            put_le(b + 0x30, 1, 4);
            put_le(b + 0x34, footer_at, 4);
            const auto stored = static_cast<u32>(t.start - t.pregap);
            put_le(&m[extra], i == 0 ? stored + kFirstPregap : stored, 4);
            put_le(&m[extra + 4], static_cast<u64>(t.end - t.start), 4);
            ++entry;
            ++track_index;
        }
    }
    put_le(&m[footer_at], name_at, 4);
    std::memcpy(&m[name_at], "*.mdf", 5);
    if (!dpm.empty()) {
        put_le(&m[0x54], dpm_at, 4);
        put_le(&m[dpm_at], 1, 4);
        put_le(&m[dpm_at + 4], dpm_at + 8, 4);
        u8* b = &m[dpm_at + 8];
        put_le(b + 4, static_cast<u64>(static_cast<s64>(dpm.start)), 4);
        put_le(b + 8, dpm.resolution, 4);
        put_le(b + 12, dpm.entries.size(), 4);
        for (usize i = 0; i < dpm.entries.size(); ++i) {
            put_le(b + 16 + i * 4, dpm.entries[i], 4);
        }
    }
    {
        std::ofstream text(temp(mds), std::ios::binary | std::ios::trunc);
        text.write(reinterpret_cast<const char*>(m.data()), static_cast<std::streamsize>(m.size()));
        if (!text) {
            return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(mds)));
        }
    }
    std::error_code error;
    std::filesystem::rename(temp(mdf), mdf, error);
    if (!error) {
        std::filesystem::rename(temp(mds), mds, error);
    }
    if (error) {
        return abandon(fail(ErrorCode::io, "Cannot rename the Alcohol image files: " + error.message()));
    }
    if (progress) {
        progress(1.0);
    }
    return {};
}

}  // namespace dc::fs
