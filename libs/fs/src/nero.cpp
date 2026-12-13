// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/nero.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <string>

namespace dc::fs {

namespace {

/// The sectors before LBA 0 that a Nero image stores as the pregap of track 1.
constexpr s32 kLeadPregap = 150;
constexpr usize kDaoHeaderBytes = 22;
constexpr usize kDaoxTrackBytes = 42;
constexpr usize kDaoiTrackBytes = 30;

/// Reads a big-endian value of n bytes.
u64 get_be(const u8* p, usize n) noexcept {
    u64 v = 0;
    for (usize i = 0; i < n; ++i) {
        v = (v << 8U) | p[i];
    }
    return v;
}

/// Appends a big-endian value of n bytes.
void put_be(std::vector<u8>& out, u64 v, usize n) {
    for (usize i = n; i > 0; --i) {
        out.push_back(static_cast<u8>(v >> (8 * (i - 1))));
    }
}

/// Gives the value of a BCD byte.
int from_bcd(u8 b) noexcept {
    return (b >> 4) * 10 + (b & 0x0F);
}

/// Gives the BCD byte of a value from 0 to 99.
u8 to_bcd(int v) noexcept {
    return static_cast<u8>(((v / 10) << 4) | (v % 10));
}

/// Gives the mode of a DAO mode byte: 07h and 10h audio, 02h, 03h, 06h and 11h Mode 2, others Mode 1.
TrackMode mode_of(u8 mode) noexcept {
    switch (mode) {
        case 0x07:
        case 0x10: return TrackMode::audio;
        case 0x02:
        case 0x03:
        case 0x06:
        case 0x11: return TrackMode::mode2;
        default: return TrackMode::mode1;
    }
}

/// Gives the DAO mode byte of a track of raw sectors, with or without the sub-channel.
u8 mode_byte(TrackMode mode, bool sub) noexcept {
    switch (mode) {
        case TrackMode::audio: return sub ? 0x10 : 0x07;
        case TrackMode::mode1: return sub ? 0x0F : 0x05;
        case TrackMode::mode2: return sub ? 0x11 : 0x06;
    }
    return 0x07;
}

/// The indexes of one track from a CUEX or CUES chunk: index number to sector address.
struct CueIndexes {
    u8 adr_ctl{0};
    std::map<int, s32> index;
};

/// One track of a DAOX, DAOI, ETN2 or ETNF chunk.
struct DaoTrack {
    int number{0};
    int session{1};
    std::string isrc;
    u32 sector_size{2352};
    u8 mode{0x07};
    u64 index0{0};
    u64 index1{0};
    u64 end{0};
};

/// Makes the extent of a track from its stored bytes, without the part before LBA 0.
ImageExtent extent_of(const DaoTrack& d, s32 first) {
    ImageExtent x;
    const u64 stored = (d.end - d.index0) / d.sector_size;
    x.first = first;
    x.count = static_cast<u32>(stored);
    x.offset = d.index0;
    x.sector_bytes = d.sector_size == 2448 ? kRawSectorBytes : std::min<u32>(d.sector_size, kRawSectorBytes);
    x.stride = d.sector_size;
    x.mode = mode_of(d.mode);
    if (first < 0) {
        const auto skip = static_cast<u32>(std::min<s64>(-static_cast<s64>(first), x.count));
        x.first = 0;
        x.count -= skip;
        x.offset += u64{skip} * d.sector_size;
    }
    if (d.sector_size == 2448) {
        x.sub_file = 0;
        x.sub_offset = x.offset + kRawSectorBytes;
        x.sub_stride = d.sector_size;
        x.sub_format = SubFormat::raw;
    }
    return x;
}

}  // namespace

/// Finds the chunks from the footer, then reads the CUE, DAO, TAO, SINF and CDTX chunks.
Result<std::unique_ptr<DiscImage>> open_nero(const std::filesystem::path& nrg) {
    std::ifstream in(nrg, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(nrg));
    }
    in.seekg(0, std::ios::end);
    const auto size = static_cast<u64>(in.tellg());
    std::array<u8, 12> foot{};
    if (size < foot.size()) {
        return fail(ErrorCode::parse, path_to_utf8(nrg) + " is not a Nero image");
    }
    in.seekg(static_cast<std::streamoff>(size - foot.size()));
    in.read(reinterpret_cast<char*>(foot.data()), foot.size());
    u64 chunks_at = 0;
    if (std::memcmp(foot.data(), "NER5", 4) == 0) {
        chunks_at = get_be(&foot[4], 8);
    } else if (std::memcmp(&foot[4], "NERO", 4) == 0) {
        chunks_at = get_be(&foot[8], 4);
    } else {
        return fail(ErrorCode::parse, path_to_utf8(nrg) + " has no Nero footer");
    }
    if (chunks_at >= size) {
        return fail(ErrorCode::parse, path_to_utf8(nrg) + " has a damaged Nero footer");
    }
    std::vector<u8> c(static_cast<usize>(size - chunks_at));
    in.seekg(static_cast<std::streamoff>(chunks_at));
    in.read(reinterpret_cast<char*>(c.data()), static_cast<std::streamsize>(c.size()));
    if (!in) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(nrg));
    }

    DiscLayout layout;
    std::map<int, CueIndexes> cues;
    std::vector<DaoTrack> daos;
    std::vector<int> session_tracks;
    std::vector<u8> disc_types;
    int dao_session = 0;
    for (usize at = 0; at + 8 <= c.size();) {
        const std::string id(reinterpret_cast<const char*>(&c[at]), 4);
        const auto n = static_cast<usize>(get_be(&c[at + 4], 4));
        const usize body = at + 8;
        if (id == "END!" || body + n > c.size()) {
            break;
        }
        const u8* b = &c[body];
        if (id == "CUEX" || id == "CUES") {
            for (usize i = 0; i + 8 <= n; i += 8) {
                const u8* e = b + i;
                if (e[1] == 0 || e[1] == 0xAA) {
                    continue;  // The lead-in and the lead-out.
                }
                const int track = from_bcd(e[1]);
                const int index = from_bcd(e[2]);
                const s32 lba = id == "CUEX"
                                    ? static_cast<s32>(static_cast<u32>(get_be(e + 4, 4)))
                                    : from_bcd(e[5]) * 4500 + from_bcd(e[6]) * 75 + from_bcd(e[7]) - kLeadPregap;
                cues[track].adr_ctl = e[0];
                cues[track].index[index] = lba;
            }
        } else if ((id == "DAOX" || id == "DAOI") && n >= kDaoHeaderBytes) {
            ++dao_session;
            const usize entry = id == "DAOX" ? kDaoxTrackBytes : kDaoiTrackBytes;
            const usize field = id == "DAOX" ? 8 : 4;
            std::string upc(reinterpret_cast<const char*>(b + 4), 13);
            if (std::all_of(upc.begin(), upc.end(), [](char ch) { return ch >= '0' && ch <= '9'; }) &&
                upc != "0000000000000") {
                layout.catalog = upc;
            }
            const auto toc = static_cast<u8>(get_be(b + 18, 2));
            disc_types.push_back(toc == 0x10 || toc == 0x20 ? toc : 0);
            const int first = b[20];
            for (usize i = kDaoHeaderBytes; i + entry <= n; i += entry) {
                const u8* e = b + i;
                DaoTrack d;
                d.number = first + static_cast<int>((i - kDaoHeaderBytes) / entry);
                d.session = dao_session;
                d.isrc.assign(reinterpret_cast<const char*>(e), 12);
                d.isrc.erase(std::find(d.isrc.begin(), d.isrc.end(), '\0'), d.isrc.end());
                d.sector_size = static_cast<u32>(get_be(e + 12, 2));
                d.mode = e[14];
                d.index0 = get_be(e + 18, field);
                d.index1 = get_be(e + 18 + field, field);
                d.end = get_be(e + 18 + 2 * field, field);
                daos.push_back(std::move(d));
            }
        } else if (id == "ETN2" || id == "ETNF") {
            // Track-at-once tracks: offset, size, mode, start sector.
            const usize field = id == "ETN2" ? 8 : 4;
            const usize entry = id == "ETN2" ? 32 : 20;
            for (usize i = 0; i + entry <= n; i += entry) {
                const u8* e = b + i;
                DaoTrack d;
                d.number = static_cast<int>(daos.size()) + 1;
                d.session = std::max(dao_session, 1);
                d.index0 = get_be(e, field);
                d.index1 = d.index0;
                d.end = d.index0 + get_be(e + field, field);
                const auto mode = static_cast<u32>(get_be(e + 2 * field, 4));
                d.mode = mode == 0 ? 0x00 : mode == 3 ? 0x03 : mode == 7 ? 0x07 : static_cast<u8>(mode);
                d.sector_size = mode == 0 ? kUserSectorBytes : mode == 3 ? 2336 : kRawSectorBytes;
                auto& cue = cues[d.number];
                cue.adr_ctl = mode_of(d.mode) == TrackMode::audio ? 0x01 : 0x41;
                cue.index[1] = static_cast<s32>(get_be(e + 2 * field + 4, 4));
                daos.push_back(std::move(d));
            }
        } else if (id == "SINF" && n >= 4) {
            session_tracks.push_back(static_cast<int>(get_be(b, 4)));
        } else if (id == "CDTX") {
            layout.cd_text.assign(b, b + n);
        }
        at = body + n;
    }
    if (daos.empty()) {
        return fail(ErrorCode::parse, path_to_utf8(nrg) + " has no tracks");
    }
    // SINF gives the sessions of track-at-once images and checks the DAO sessions.
    if (!session_tracks.empty()) {
        usize i = 0;
        for (usize s = 0; s < session_tracks.size(); ++s) {
            for (int k = 0; k < session_tracks[s] && i < daos.size(); ++k, ++i) {
                daos[i].session = static_cast<int>(s) + 1;
            }
        }
    }

    std::vector<ImageExtent> extents;
    for (const auto& d : daos) {
        if (d.sector_size != kUserSectorBytes && d.sector_size != 2336 && d.sector_size != kRawSectorBytes &&
            d.sector_size != 2448) {
            return fail(ErrorCode::parse, "Track " + std::to_string(d.number) + " has an unknown sector size");
        }
        if (d.index1 < d.index0 || d.end < d.index1 || d.end > chunks_at) {
            return fail(ErrorCode::parse, "Track " + std::to_string(d.number) + " is outside the file");
        }
        const auto found = cues.find(d.number);
        if (found == cues.end() || !found->second.index.contains(1)) {
            return fail(ErrorCode::parse, "Track " + std::to_string(d.number) + " has no index 1");
        }
        const auto& cue = found->second;
        ImageTrack t;
        t.number = d.number;
        t.session = d.session;
        t.mode = mode_of(d.mode);
        t.control = static_cast<u8>((cue.adr_ctl >> 4U) & 0x0FU);
        if (t.mode != TrackMode::audio) {
            t.control = static_cast<u8>(t.control | kControlData);
        }
        t.isrc = d.isrc;
        t.start = cue.index.at(1);
        const auto stored_pregap = static_cast<s32>((d.index1 - d.index0) / d.sector_size);
        t.pregap = std::max<s32>(t.start - stored_pregap, 0);
        if (const auto i0 = cue.index.find(0); i0 != cue.index.end()) {
            t.pregap = std::min(t.pregap, std::max<s32>(i0->second, 0));
        }
        t.end = t.start + static_cast<s32>((d.end - d.index1) / d.sector_size);
        for (const auto& [number, lba] : cue.index) {
            if (number >= 2) {
                t.indexes.push_back(lba);
            }
        }
        extents.push_back(extent_of(d, t.start - stored_pregap));
        layout.tracks.push_back(std::move(t));
    }
    for (const auto& t : layout.tracks) {
        if (layout.sessions.empty() || layout.sessions.back().number != t.session) {
            ImageSession s;
            s.number = t.session;
            const auto i = static_cast<usize>(t.session - 1);
            s.disc_type = i < disc_types.size() ? disc_types[i] : 0;
            layout.sessions.push_back(s);
        }
        layout.sessions.back().leadout = std::max(layout.sessions.back().leadout, t.end);
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(nrg) + " has no usable layout");
    }
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{nrg}, std::move(extents));
}

/// Writes the sectors of each track from its pregap, then a CUEX and a DAOX chunk for each session, the SINF
/// chunks, CDTX, MTYP, END! and the NER5 footer.
Result<void> write_nero(const std::filesystem::path& nrg, DiscImage& image, const std::function<void(f64)>& progress,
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
    auto temp = nrg;
    temp += ".part";
    std::ofstream data(temp, std::ios::binary | std::ios::trunc);
    const auto abandon = [&](Error error) -> Result<void> {
        data.close();
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        return error;
    };
    if (!data) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(nrg)));
    }

    // The first stored sector of each track: track 1 from LBA -150.
    const auto first_stored = [&layout](usize i) { return i == 0 ? -kLeadPregap : layout.tracks[i].pregap; };
    u64 total = 0;
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        total += static_cast<u64>(layout.tracks[i].end - first_stored(i));
    }
    struct Offsets {
        u64 index0, index1, end;
    };
    std::vector<Offsets> offsets;
    u64 written = 0;
    u64 done = 0;
    constexpr u32 kRun = 64;
    std::vector<u8> raw(usize{kRun} * kRawSectorBytes);
    std::vector<u8> subs(usize{kRun} * kSubchannelBytes);
    std::vector<u8> out(usize{kRun} * sector_size);
    const std::array<u8, kUserSectorBytes> zeros{};
    for (usize ti = 0; ti < layout.tracks.size(); ++ti) {
        const auto& t = layout.tracks[ti];
        const s32 from = first_stored(ti);
        Offsets o{written, written + u64(static_cast<u32>(t.start - from)) * sector_size, 0};
        for (s32 lba = from; lba < t.end;) {
            if (cancel != nullptr && cancel->load()) {
                return abandon(fail(ErrorCode::conflict, "The write was cancelled"));
            }
            const auto n = static_cast<u32>(std::min<s32>(lba < 0 ? -lba : static_cast<s32>(kRun), t.end - lba));
            const auto count = std::min<u32>(n, kRun);
            if (lba < 0) {
                // The pregap before LBA 0: silence, or empty Mode 1 sectors for a data track.
                for (u32 i = 0; i < count; ++i) {
                    auto s = std::span<u8, kRawSectorBytes>(raw.data() + usize{i} * kRawSectorBytes, kRawSectorBytes);
                    if (t.mode == TrackMode::audio) {
                        std::fill(s.begin(), s.end(), u8{0});
                    } else {
                        encode_mode1_sector(static_cast<u32>(lba + static_cast<s32>(i)), zeros, s);
                    }
                    const auto q = make_q_subchannel(layout, lba + static_cast<s32>(i));
                    std::fill_n(subs.data() + usize{i} * kSubchannelBytes, kSubchannelBytes, u8{0});
                    std::memcpy(subs.data() + usize{i} * kSubchannelBytes + 12, q.data(), q.size());
                }
            } else {
                if (auto r = image.read_raw(lba, count, raw); !r.ok()) {
                    return abandon(r.error());
                }
                if (sub) {
                    if (auto r = image.read_subchannel(lba, count, subs); !r.ok()) {
                        return abandon(r.error());
                    }
                }
            }
            if (sub) {
                for (u32 i = 0; i < count; ++i) {
                    u8* o2 = out.data() + usize{i} * sector_size;
                    std::memcpy(o2, raw.data() + usize{i} * kRawSectorBytes, kRawSectorBytes);
                    unpack_subchannel(std::span<const u8, kSubchannelBytes>(subs.data() + usize{i} * kSubchannelBytes,
                                                                            kSubchannelBytes),
                                      std::span<u8, kSubchannelBytes>(o2 + kRawSectorBytes, kSubchannelBytes));
                }
                data.write(reinterpret_cast<const char*>(out.data()),
                           static_cast<std::streamsize>(usize{count} * sector_size));
            } else {
                data.write(reinterpret_cast<const char*>(raw.data()),
                           static_cast<std::streamsize>(usize{count} * kRawSectorBytes));
            }
            if (!data) {
                return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(nrg)));
            }
            written += u64{count} * sector_size;
            lba += static_cast<s32>(count);
            done += count;
            if (progress) {
                progress(static_cast<f64>(done) / static_cast<f64>(total));
            }
        }
        o.end = written;
        offsets.push_back(o);
    }

    // The chunks.
    std::vector<u8> c;
    const auto chunk = [&c](const char* id, const std::vector<u8>& body) {
        c.insert(c.end(), id, id + 4);
        put_be(c, body.size(), 4);
        c.insert(c.end(), body.begin(), body.end());
    };
    for (const auto& session : layout.sessions) {
        std::vector<usize> own;
        for (usize i = 0; i < layout.tracks.size(); ++i) {
            if (layout.tracks[i].session == session.number) {
                own.push_back(i);
            }
        }
        if (own.empty()) {
            return abandon(fail(ErrorCode::invalid_argument, "A session has no tracks"));
        }
        std::vector<u8> cue;
        const auto entry = [&cue](u8 control, u8 track, u8 index, s32 lba) {
            cue.push_back(static_cast<u8>((u32{control} << 4U) | 1U));
            cue.push_back(track);
            cue.push_back(index);
            cue.push_back(0);
            put_be(cue, static_cast<u32>(lba), 4);
        };
        const auto& first = layout.tracks[own.front()];
        entry(first.control, 0x00, 0x00, own.front() == 0 ? -kLeadPregap : first.pregap);
        for (const usize i : own) {
            const auto& t = layout.tracks[i];
            const u8 number = to_bcd(t.number);
            const s32 index0 = i == 0 ? -kLeadPregap : t.pregap;
            if (index0 < t.start) {
                entry(t.control, number, 0x00, index0);
            }
            entry(t.control, number, 0x01, t.start);
            for (usize k = 0; k < t.indexes.size() && k < 97; ++k) {
                entry(t.control, number, to_bcd(static_cast<int>(k) + 2), t.indexes[k]);
            }
        }
        entry(layout.tracks[own.back()].control, 0xAA, 0x01, session.leadout);
        chunk("CUEX", cue);

        std::vector<u8> dao;
        put_be(dao, kDaoHeaderBytes + own.size() * kDaoxTrackBytes + 8, 4);
        std::string upc = layout.catalog.size() == 13 ? layout.catalog : std::string();
        upc.resize(14, '\0');
        dao.insert(dao.end(), upc.begin(), upc.end());
        put_be(dao, session.disc_type, 2);
        dao.push_back(static_cast<u8>(first.number));
        dao.push_back(static_cast<u8>(layout.tracks[own.back()].number));
        for (const usize i : own) {
            const auto& t = layout.tracks[i];
            std::string isrc = t.isrc.size() == 12 ? t.isrc : std::string();
            isrc.resize(12, '\0');
            dao.insert(dao.end(), isrc.begin(), isrc.end());
            put_be(dao, sector_size, 2);
            dao.push_back(mode_byte(t.mode, sub));
            dao.insert(dao.end(), {0, 0, 0});
            put_be(dao, offsets[i].index0, 8);
            put_be(dao, offsets[i].index1, 8);
            put_be(dao, offsets[i].end, 8);
        }
        chunk("DAOX", dao);
    }
    for (const auto& session : layout.sessions) {
        std::vector<u8> sinf;
        put_be(sinf,
               static_cast<u64>(std::count_if(layout.tracks.begin(), layout.tracks.end(),
                                              [&session](const ImageTrack& t) { return t.session == session.number; })),
               4);
        chunk("SINF", sinf);
    }
    if (!layout.cd_text.empty()) {
        chunk("CDTX", layout.cd_text);
    }
    std::vector<u8> mtyp;
    put_be(mtyp, 1, 4);  // A CD.
    chunk("MTYP", mtyp);
    chunk("END!", {});
    c.insert(c.end(), {'N', 'E', 'R', '5'});
    put_be(c, written, 8);
    data.write(reinterpret_cast<const char*>(c.data()), static_cast<std::streamsize>(c.size()));
    data.close();
    if (!data) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(nrg)));
    }
    std::error_code error;
    std::filesystem::rename(temp, nrg, error);
    if (error) {
        return abandon(fail(ErrorCode::io, "Cannot rename the Nero image: " + error.message()));
    }
    if (progress) {
        progress(1.0);
    }
    return {};
}

}  // namespace dc::fs
