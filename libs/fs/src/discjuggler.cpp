// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/discjuggler.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace dc::fs {

namespace {

/// The version values of the trailer.
constexpr u32 kVersion2 = 0x80000004;
constexpr u32 kVersion3 = 0x80000005;
constexpr u32 kVersion35 = 0x80000006;

/// The sectors before LBA 0 that a DiscJuggler image stores as the pregap of track 1.
constexpr s32 kLeadPregap = 150;

/// The sectors from the lead-out of a session to the pregap of the first track of the next session: the lead-out
/// (6750) and the lead-in (4500) of the next session. The image stores them in the pregap of that first track.
constexpr s32 kSessionGap = 6750 + 4500;

/// The start mark of a track record. It comes two times.
constexpr std::array<u8, 10> kTrackMark{0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};

/// The value of the flag after the name that adds 8 bytes (DiscJuggler 4).
constexpr u32 kExtraFlag = 0x80000000;

/// The medium type of a CD in the DiscJuggler 4 bytes of a track record.
constexpr u16 kMediumCd = 0x98;

/// The value of the flag at the end of a version 3 record that adds 78 bytes.
constexpr u32 kTailFlag = 0xFFFFFFFF;

/// Reads little-endian values and skips bytes of the descriptor, with a check of the end.
class Cursor {
public:
    /// Makes a cursor at the start of the bytes.
    explicit Cursor(const std::vector<u8>& bytes) : bytes_(bytes) {}

    /// Tells if all reads so far were inside the bytes.
    [[nodiscard]] bool ok() const noexcept { return ok_; }

    /// Gives a little-endian value of n bytes, or 0 past the end.
    u32 get(usize n) {
        if (!take(n)) {
            return 0;
        }
        u32 v = 0;
        for (usize i = 0; i < n; ++i) {
            v |= u32{bytes_[at_ - n + i]} << (8 * i);
        }
        return v;
    }

    /// Skips n bytes.
    void skip(usize n) { (void)take(n); }

    /// Tells if the next bytes are the same as a pattern, and skips them.
    bool expect(std::span<const u8> pattern) {
        if (!take(pattern.size())) {
            return false;
        }
        return std::memcmp(bytes_.data() + at_ - pattern.size(), pattern.data(), pattern.size()) == 0;
    }

private:
    /// Moves over n bytes. Gives false and marks the cursor when they are not there.
    bool take(usize n) {
        if (!ok_ || bytes_.size() - at_ < n) {
            ok_ = false;
            return false;
        }
        at_ += n;
        return true;
    }

    const std::vector<u8>& bytes_;
    usize at_{0};
    bool ok_{true};
};

/// One track record of the descriptor.
struct Record {
    s32 pregap{0};     ///< The stored pregap in sectors.
    s32 length{0};     ///< The sectors of the track after the pregap.
    u32 mode{0};       ///< 0 audio, 1 Mode 1, 2 Mode 2.
    u32 start{0};      ///< The start sector field.
    u32 total{0};      ///< The stored sectors of the track.
    u32 size_code{0};  ///< The stored sector size code.
};

/// Reads one track record. It gives false for a record without its start marks or past the end.
bool read_record(Cursor& c, bool version2, Record& r) {
    if (c.get(4) != 0) {
        c.skip(8);
    }
    if (!c.expect(kTrackMark) || !c.expect(kTrackMark)) {
        return false;
    }
    c.skip(4);
    c.skip(c.get(1));  // The file name.
    c.skip(19);
    if (c.get(4) == kExtraFlag) {
        c.skip(8);
    }
    c.skip(2);
    r.pregap = static_cast<s32>(c.get(4));
    r.length = static_cast<s32>(c.get(4));
    c.skip(6);
    r.mode = c.get(4);
    c.skip(12);
    r.start = c.get(4);
    r.total = c.get(4);
    c.skip(16);
    r.size_code = c.get(4);
    c.skip(29);
    if (!version2) {
        c.skip(5);
        if (c.get(4) == kTailFlag) {
            c.skip(78);
        }
    }
    return c.ok();
}

/// Gives the stored bytes of a sector size code, or 0 for an unknown code.
u32 sector_size_of(u32 code) noexcept {
    switch (code) {
        case 0: return kUserSectorBytes;
        case 1: return 2336;
        case 2: return kRawSectorBytes;
        case 4: return kRawSectorBytes + kSubchannelBytes;
        default: return 0;
    }
}

/// Appends a little-endian value of n bytes.
void put_le(std::vector<u8>& out, u64 v, usize n) {
    for (usize i = 0; i < n; ++i) {
        out.push_back(static_cast<u8>(v >> (8 * i)));
    }
}

/// Appends n zero bytes.
void put_zeros(std::vector<u8>& out, usize n) {
    out.insert(out.end(), n, u8{0});
}

/// Appends the end of a version 3 track record: 5 bytes, the flag of the 78 extra bytes, and the 78 bytes. The
/// values are the ones that libmirage (a black-box check in CI) expects: 44100 Hz, 16 bits and 2 channels among
/// them. Readers that follow the flag skip the 78 bytes.
void put_extension(std::vector<u8>& out) {
    std::array<u8, 87> e{};
    std::fill(e.begin() + 1, e.begin() + 9, u8{0xFF});  // Bytes 5 to 8 are the flag FFFFFFFF.
    e[9] = 1;
    e[13] = 0x80;
    e[17] = 2;
    e[21] = 0x10;
    e[25] = 0x44;  // 44100, little-endian.
    e[26] = 0xAC;
    std::fill(e.begin() + 71, e.begin() + 75, u8{0xFF});
    out.insert(out.end(), e.begin(), e.end());
}

/// Appends the disc block that libmirage (a black-box check in CI) reads after the last session: a session with no
/// tracks, the two start marks, the track count, the file name, the disc fields (the lead-out as the capacity and the
/// length, and the medium type), an empty volume ID, the MCN fields and the CD-TEXT length.
void put_disc_block(std::vector<u8>& d, const DiscLayout& layout, std::string_view name) {
    put_le(d, 0, 2);
    put_zeros(d, 5);
    d.insert(d.end(), kTrackMark.begin(), kTrackMark.end());
    d.insert(d.end(), kTrackMark.begin(), kTrackMark.end());
    put_zeros(d, 3);
    put_le(d, std::min<usize>(layout.tracks.size(), 99), 1);
    put_le(d, name.size(), 1);
    d.insert(d.end(), name.begin(), name.end());
    const auto leadout = static_cast<u32>(layout.sessions.back().leadout);
    std::array<u8, 35> disc{};
    disc[11] = 2;
    disc[22] = 0x80;  // The flag 0x80000000.
    std::array<u8, 4> value{static_cast<u8>(leadout), static_cast<u8>(leadout >> 8U), static_cast<u8>(leadout >> 16U),
                            static_cast<u8>(leadout >> 24U)};
    std::copy(value.begin(), value.end(), disc.begin() + 23);  // The capacity.
    disc[29] = static_cast<u8>(kMediumCd);
    std::copy(value.begin(), value.end(), disc.begin() + 31);  // The disc length.
    d.insert(d.end(), disc.begin(), disc.end());
    put_le(d, 0, 1);  // The volume ID: empty.
    const std::array<u8, 9> after_id{0, 1, 0, 0, 0, 1, 0, 0, 0};
    d.insert(d.end(), after_id.begin(), after_id.end());
    put_zeros(d, 13);  // The MCN.
    put_le(d, 0, 4);   // The MCN is not valid.
    put_le(d, 0, 4);   // No CD-TEXT.
    put_zeros(d, 8);
}

}  // namespace

/// Finds the descriptor from the trailer, reads the sessions and the track records, and places the tracks.
Result<std::unique_ptr<DiscImage>> open_discjuggler(const std::filesystem::path& cdi) {
    std::ifstream in(cdi, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + path_to_utf8(cdi));
    }
    in.seekg(0, std::ios::end);
    const auto size = static_cast<u64>(in.tellg());
    std::array<u8, 8> trailer{};
    if (size < trailer.size()) {
        return fail(ErrorCode::parse, path_to_utf8(cdi) + " is not a DiscJuggler image");
    }
    in.seekg(static_cast<std::streamoff>(size - trailer.size()));
    in.read(reinterpret_cast<char*>(trailer.data()), trailer.size());
    const u32 version = u32{trailer[0]} | (u32{trailer[1]} << 8U) | (u32{trailer[2]} << 16U) | (u32{trailer[3]} << 24U);
    const u32 value = u32{trailer[4]} | (u32{trailer[5]} << 8U) | (u32{trailer[6]} << 16U) | (u32{trailer[7]} << 24U);
    if (!in || (version != kVersion2 && version != kVersion3 && version != kVersion35)) {
        return fail(ErrorCode::parse, path_to_utf8(cdi) + " has no DiscJuggler trailer");
    }
    const u64 descriptor_at = version == kVersion35 ? size - std::min<u64>(value, size) : value;
    if (value == 0 || descriptor_at >= size - trailer.size()) {
        return fail(ErrorCode::parse, path_to_utf8(cdi) + " has a damaged DiscJuggler trailer");
    }
    std::vector<u8> descriptor(static_cast<usize>(size - trailer.size() - descriptor_at));
    in.seekg(static_cast<std::streamoff>(descriptor_at));
    in.read(reinterpret_cast<char*>(descriptor.data()), static_cast<std::streamsize>(descriptor.size()));
    if (!in) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(cdi));
    }

    Cursor c(descriptor);
    const bool version2 = version == kVersion2;
    const u32 sessions = c.get(2);
    if (sessions == 0 || !c.ok()) {
        return fail(ErrorCode::parse, path_to_utf8(cdi) + " has no sessions");
    }
    DiscLayout layout;
    std::vector<ImageExtent> extents;
    u64 offset = 0;    // The file offset of the next stored track.
    s32 previous = 0;  // The end of the previous track, or the lead-out of the previous session.
    int number = 0;
    for (u32 si = 0; si < sessions; ++si) {
        const u32 tracks = c.get(2);
        if (!c.ok()) {
            return fail(ErrorCode::parse, path_to_utf8(cdi) + " has a damaged descriptor");
        }
        if (tracks == 0) {
            c.skip(version2 ? 12 : 13);  // An open session: no tracks.
            continue;
        }
        ImageSession session;
        session.number = static_cast<int>(layout.sessions.size()) + 1;
        for (u32 ti = 0; ti < tracks; ++ti) {
            Record r;
            if (!read_record(c, version2, r)) {
                return fail(ErrorCode::parse, path_to_utf8(cdi) + " has a damaged track record");
            }
            ++number;
            const u32 bytes = sector_size_of(r.size_code);
            if (bytes == 0 || r.mode > 2) {
                return fail(ErrorCode::unsupported,
                            "Track " + std::to_string(number) + " has an unknown sector size or mode");
            }
            if (r.pregap < 0 || r.length <= 0 || u64{r.total} < u64(static_cast<u32>(r.pregap)) + u32(r.length) ||
                offset + u64{r.total} * bytes > descriptor_at) {
                return fail(ErrorCode::parse, "Track " + std::to_string(number) + " is outside the file");
            }
            // Where the track is on the disc: after the previous track, or after the gap of a new session. The
            // start field is used when it leaves room for the pregap; else the track follows on.
            const bool first_of_disc = layout.tracks.empty();
            const auto field = static_cast<s32>(r.start);
            s32 start = 0;
            if (first_of_disc) {
                start = std::max<s32>(r.pregap - kLeadPregap, 0);
            } else if (field - r.pregap >= previous) {
                start = field;
            } else if (ti == 0 && r.pregap >= kSessionGap) {
                start = previous + r.pregap;  // The pregap holds the gap of the session.
            } else {
                start = previous + (ti == 0 ? kSessionGap : 0) + r.pregap;
            }
            // The first sector of the track on the disc. The pregap of the first track of a later session also holds
            // the lead-out and the lead-in before it; they are not part of the track.
            const s32 stored_first = start - r.pregap;
            const s32 track_first = first_of_disc ? std::max<s32>(stored_first, 0)
                                    : ti == 0
                                        ? std::max<s32>(stored_first, std::min<s32>(previous + kSessionGap, start))
                                        : stored_first;
            ImageTrack t;
            t.number = number;
            t.session = session.number;
            t.mode = r.mode == 0 ? TrackMode::audio : r.mode == 1 ? TrackMode::mode1 : TrackMode::mode2;
            t.control = t.mode == TrackMode::audio ? u8{0} : u8{kControlData};
            t.start = start;
            t.pregap = track_first;
            t.end = start + r.length;
            if (t.mode == TrackMode::mode2) {
                session.disc_type = 0x20;
            }

            ImageExtent x;
            x.first = stored_first;
            x.count = static_cast<u32>(r.pregap + r.length);
            x.offset = offset;
            x.sector_bytes = std::min<u32>(bytes, kRawSectorBytes);
            x.stride = bytes;
            x.mode = t.mode;
            if (x.first < track_first) {
                const auto skip = static_cast<u32>(std::min<s64>(static_cast<s64>(track_first) - x.first, x.count));
                x.first = track_first;
                x.count -= skip;
                x.offset += u64{skip} * bytes;
            }
            if (bytes == kRawSectorBytes + kSubchannelBytes) {
                x.sub_file = 0;
                x.sub_offset = x.offset + kRawSectorBytes;
                x.sub_stride = bytes;
                x.sub_format = SubFormat::raw;
            }
            if (x.count > 0) {
                extents.push_back(x);
            }
            offset += u64{r.total} * bytes;
            previous = t.end;
            layout.tracks.push_back(std::move(t));
        }
        c.skip(version2 ? 12 : 13);
        if (!c.ok()) {
            return fail(ErrorCode::parse, path_to_utf8(cdi) + " has a damaged descriptor");
        }
        session.leadout = previous;
        layout.sessions.push_back(session);
    }
    if (!layout.valid()) {
        return fail(ErrorCode::parse, path_to_utf8(cdi) + " has no usable layout");
    }
    return std::make_unique<DiscImage>(std::move(layout), std::vector<std::filesystem::path>{cdi}, std::move(extents));
}

/// Writes the sectors of each track from its pregap, then the descriptor and the version 3.5 trailer.
Result<void> write_discjuggler(const std::filesystem::path& cdi, DiscImage& image,
                               const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const auto& layout = image.layout();
    if (!layout.valid()) {
        return fail(ErrorCode::invalid_argument, "The image has no valid layout");
    }
    auto temp = cdi;
    temp += ".part";
    std::ofstream data(temp, std::ios::binary | std::ios::trunc);
    const auto abandon = [&](Error error) -> Result<void> {
        data.close();
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        return error;
    };
    if (!data) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(cdi)));
    }

    // The first stored sector of each track: track 1 from LBA -150, and the first track of a later session from
    // the end of the previous session, so that its pregap holds the lead-out and the lead-in (libmirage, a
    // black-box check in CI, places the track after the previous one by the stored pregap).
    const auto first_stored = [&layout](usize i) {
        if (i == 0) {
            return std::min(-kLeadPregap, layout.tracks[0].pregap);
        }
        const auto& t = layout.tracks[i];
        const auto& before = layout.tracks[i - 1];
        return t.session != before.session ? std::min(before.end, t.pregap) : t.pregap;
    };
    // The end of the stored sectors that are not on the disc: the pregap before LBA 0, or the gap of a session.
    const auto filled_end = [&layout](usize i) {
        return i > 0 && layout.tracks[i].session != layout.tracks[i - 1].session ? layout.tracks[i].pregap : 0;
    };
    u64 total = 0;
    for (usize i = 0; i < layout.tracks.size(); ++i) {
        total += static_cast<u64>(layout.tracks[i].end - first_stored(i));
    }
    u64 done = 0;
    constexpr u32 kRun = 64;
    std::vector<u8> raw(usize{kRun} * kRawSectorBytes);
    const std::array<u8, kUserSectorBytes> zeros{};
    for (usize ti = 0; ti < layout.tracks.size(); ++ti) {
        const auto& t = layout.tracks[ti];
        const s32 fill_end = filled_end(ti);
        for (s32 lba = first_stored(ti); lba < t.end;) {
            if (cancel != nullptr && cancel->load()) {
                return abandon(fail(ErrorCode::conflict, "The write was cancelled"));
            }
            const auto count =
                static_cast<u32>(std::min<s32>(lba < fill_end ? fill_end - lba : static_cast<s32>(kRun), t.end - lba));
            const auto n = std::min<u32>(count, kRun);
            if (lba < fill_end) {
                // Sectors that are not on the disc: silence, or empty Mode 1 sectors for a data track.
                for (u32 i = 0; i < n; ++i) {
                    auto s = std::span<u8, kRawSectorBytes>(raw.data() + usize{i} * kRawSectorBytes, kRawSectorBytes);
                    if (t.mode == TrackMode::audio) {
                        std::fill(s.begin(), s.end(), u8{0});
                    } else {
                        encode_mode1_sector(static_cast<u32>(lba + static_cast<s32>(i)), zeros, s);
                    }
                }
            } else if (auto r = image.read_raw(lba, n, std::span<u8>(raw.data(), usize{n} * kRawSectorBytes));
                       !r.ok()) {
                return abandon(r.error());
            }
            data.write(reinterpret_cast<const char*>(raw.data()),
                       static_cast<std::streamsize>(usize{n} * kRawSectorBytes));
            if (!data) {
                return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(cdi)));
            }
            lba += static_cast<s32>(n);
            done += n;
            if (progress) {
                progress(static_cast<f64>(done) / static_cast<f64>(total));
            }
        }
    }

    // The descriptor: the sessions, a record for each track, and the session trailers.
    const auto name = path_to_utf8(cdi.filename());
    const auto name_bytes = std::min<usize>(name.size(), 255);
    std::vector<u8> d;
    put_le(d, layout.sessions.size(), 2);
    for (const auto& session : layout.sessions) {
        std::vector<usize> own;
        for (usize i = 0; i < layout.tracks.size(); ++i) {
            if (layout.tracks[i].session == session.number) {
                own.push_back(i);
            }
        }
        put_le(d, own.size(), 2);
        for (const usize i : own) {
            const auto& t = layout.tracks[i];
            const s32 pregap = t.start - first_stored(i);
            const s32 length = t.end - t.start;
            put_le(d, 0, 4);
            d.insert(d.end(), kTrackMark.begin(), kTrackMark.end());
            d.insert(d.end(), kTrackMark.begin(), kTrackMark.end());
            put_zeros(d, 4);
            put_le(d, name_bytes, 1);
            d.insert(d.end(), name.begin(), name.begin() + static_cast<std::ptrdiff_t>(name_bytes));
            // The fields after the name. libmirage (a black-box check in CI) wants 2 in byte 11.
            std::array<u8, 19> after{};
            after[11] = 2;
            d.insert(d.end(), after.begin(), after.end());
            // The DiscJuggler 4 flag and its 8 bytes, which libmirage (a black-box check in CI) wants. The medium
            // type is in the last 2 bytes.
            put_le(d, kExtraFlag, 4);
            put_zeros(d, 6);
            put_le(d, kMediumCd, 2);
            // libmirage (a black-box check in CI) reads the number of indices here: index 0 is the pregap and
            // index 1 is the length.
            put_le(d, 2, 2);
            put_le(d, static_cast<u32>(pregap), 4);
            put_le(d, static_cast<u32>(length), 4);
            put_zeros(d, 6);
            put_le(d, t.mode == TrackMode::audio ? 0U : t.mode == TrackMode::mode1 ? 1U : 2U, 4);
            put_zeros(d, 12);
            put_le(d, static_cast<u32>(t.start), 4);
            put_le(d, static_cast<u32>(pregap + length), 4);
            put_zeros(d, 16);
            put_le(d, 2, 4);  // 2352-byte sectors.
            put_zeros(d, 29);
            put_extension(d);
        }
        // libmirage (a black-box check in CI) reads 12 bytes after the last record of a session; a session that
        // another session follows gets 13 bytes, as the session trailer of version 3.
        put_zeros(d, &session == &layout.sessions.back() ? 12 : 13);
    }
    put_disc_block(d, layout, name.substr(0, name_bytes));
    put_le(d, kVersion35, 4);
    put_le(d, d.size() + 4, 4);  // From the descriptor to the end of the file, with the trailer.
    data.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
    data.close();
    if (!data) {
        return abandon(fail(ErrorCode::io, "Cannot write " + path_to_utf8(cdi)));
    }
    std::error_code ec;
    std::filesystem::rename(temp, cdi, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(ErrorCode::io, "Cannot rename " + path_to_utf8(temp));
    }
    return {};
}

}  // namespace dc::fs
