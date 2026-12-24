// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/byte_order.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/cd/toc.hpp>

#include <algorithm>
#include <array>
#include <cstdio>

namespace dc::cd {

namespace {

using endian::be16;
using endian::be32;

/// Sets the flags of a track from the CONTROL field (the low four bits of the ADR/CONTROL byte).
void set_control(TocTrack& track, u8 adr_control) noexcept {
    const unsigned control = adr_control & 0x0FU;
    track.audio = (control & 0x04U) == 0;
    track.copy_permitted = (control & 0x02U) != 0;
    track.pre_emphasis = track.audio && (control & 0x01U) != 0;
    track.four_channel = track.audio && (control & 0x08U) != 0;
}

/// Gives the data of a TOC response after its 4-byte header, limited by the length in the header.
Result<std::span<const u8>> body(std::span<const u8> response, usize entry) {
    if (response.size() < 4) {
        return fail(ErrorCode::parse, "The TOC response is shorter than its header");
    }
    const usize length = std::min<usize>(be16(response, 0) + 2U, response.size());
    if (length < 4 || (length - 4) % entry != 0) {
        return fail(ErrorCode::parse, "The TOC response has a bad length");
    }
    return response.subspan(4, length - 4);
}

}  // namespace

/// Reads the header and the one descriptor.
Result<SessionInfo> parse_session_info(std::span<const u8> response) {
    auto data = body(response, 8);
    if (!data.ok()) {
        return data.error();
    }
    if (data.value().size() != 8) {
        return fail(ErrorCode::parse, "The session information has no track descriptor");
    }
    const auto d = data.value();
    SessionInfo info;
    info.first_session = response[2];
    info.last_session = response[3];
    info.first_track = d[2];
    info.data = (d[1] & 0x04U) != 0;
    info.start = static_cast<s32>(be32(d, 4));
    return info;
}

/// Gives the sector after the last sector of a track.
s32 Toc::track_end(usize index) const noexcept {
    if (index >= tracks.size()) {
        return 0;
    }
    const int session = tracks[index].session;
    if (index + 1 < tracks.size() && tracks[index + 1].session == session) {
        return tracks[index + 1].lba;
    }
    const auto s = static_cast<usize>(session - 1);
    if (s < session_leadouts.size()) {
        return session_leadouts[s];
    }
    if (index + 1 < tracks.size()) {
        return tracks[index + 1].lba - session_gap_sectors;
    }
    return leadout;
}

/// Gives the indexes of the audio tracks.
std::vector<usize> Toc::audio_tracks() const {
    std::vector<usize> out;
    for (usize i = 0; i < tracks.size(); ++i) {
        if (tracks[i].audio) {
            out.push_back(i);
        }
    }
    return out;
}

/// Gives the end of the audio.
s32 Toc::audio_leadout() const noexcept {
    for (usize i = tracks.size(); i > 0; --i) {
        if (tracks[i - 1].audio) {
            if (i < tracks.size() && tracks[i].session == tracks[i - 1].session) {
                return tracks[i].lba;  // A data track in the same session (mixed mode).
            }
            return track_end(i - 1);
        }
    }
    return leadout;
}

/// Tells if the TOC is usable.
bool Toc::valid() const noexcept {
    if (tracks.empty() || tracks.size() > 99) {
        return false;
    }
    for (usize i = 0; i < tracks.size(); ++i) {
        const auto& t = tracks[i];
        if (t.number < 1 || t.number > 99 || t.lba < 0) {
            return false;
        }
        if (i > 0 && (t.number != tracks[i - 1].number + 1 || t.lba <= tracks[i - 1].lba)) {
            return false;
        }
    }
    return leadout > tracks.back().lba;
}

/// Reads the response of READ TOC format 0.
Result<Toc> parse_toc(std::span<const u8> response) {
    auto data = body(response, 8);
    if (!data.ok()) {
        return data.error();
    }
    Toc toc;
    bool have_leadout = false;
    for (usize i = 0; i < data.value().size(); i += 8) {
        const auto d = data.value().subspan(i, 8);
        const int number = d[2];
        const auto lba = static_cast<s32>(be32(d, 4));
        if (number == 0xAA) {
            toc.leadout = lba;
            have_leadout = true;
            continue;
        }
        TocTrack track;
        track.number = number;
        track.lba = lba;
        set_control(track, d[1]);
        toc.tracks.push_back(track);
    }
    if (!have_leadout || !toc.valid()) {
        return fail(ErrorCode::parse, "The TOC is not valid");
    }
    // Format 0 has no session numbers. A data track after audio tracks is the second session of
    // an enhanced CD; a data track first is a mixed-mode disc, with one session.
    const usize n = toc.tracks.size();
    if (n >= 2 && !toc.tracks[n - 1].audio && toc.tracks[n - 2].audio) {
        toc.tracks[n - 1].session = 2;
    }
    return toc;
}

/// Names the types of the A0h entry.
const char* to_string(DiscType type) noexcept {
    switch (type) {
        case DiscType::cd_da_or_rom: return "CD-DA or CD-ROM";
        case DiscType::cd_i: return "CD-i";
        case DiscType::cd_rom_xa: return "CD-ROM XA";
        case DiscType::unknown: break;
    }
    return "unknown";
}

/// Reads the response of READ TOC format 2.
Result<Toc> parse_full_toc(std::span<const u8> response) {
    auto data = body(response, 11);
    if (!data.ok()) {
        return data.error();
    }
    Toc toc;
    for (usize i = 0; i < data.value().size(); i += 11) {
        const auto d = data.value().subspan(i, 11);
        const int session = d[0];
        const unsigned adr = d[1] >> 4U;
        const int point = d[3];
        if (adr != 1 || session < 1) {
            continue;  // ADR 5 entries (multi-session pointers) and others are not needed.
        }
        const s32 lba = msf_to_lba(d[8], d[9], d[10]);
        if (point >= 1 && point <= 99) {
            TocTrack track;
            track.number = point;
            track.session = session;
            track.lba = lba;
            set_control(track, d[1]);
            toc.tracks.push_back(track);
        } else if (point == 0xA0 && session == 1) {
            const auto type = d[9];
            toc.disc_type =
                type == 0x00 || type == 0x10 || type == 0x20 ? static_cast<DiscType>(type) : DiscType::unknown;
        } else if (point == 0xA2) {
            const auto s = static_cast<usize>(session);
            if (toc.session_leadouts.size() < s) {
                toc.session_leadouts.resize(s, 0);
            }
            toc.session_leadouts[s - 1] = lba;
        }
    }
    std::sort(toc.tracks.begin(), toc.tracks.end(),
              [](const TocTrack& a, const TocTrack& b) { return a.number < b.number; });
    if (!toc.session_leadouts.empty()) {
        toc.leadout = toc.session_leadouts.back();
    }
    if (std::find(toc.session_leadouts.begin(), toc.session_leadouts.end(), 0) != toc.session_leadouts.end() ||
        !toc.valid()) {
        return fail(ErrorCode::parse, "The full TOC is not valid");
    }
    return toc;
}

/// Splits the sectors into minutes, seconds and sectors, and prints them.
std::string format_sector_time(s64 sectors) {
    constexpr u64 kSectorsPerSecond = 75;
    const bool negative = sectors < 0;
    // Use an unsigned value so that the smallest s64 does not overflow.
    const u64 magnitude = negative ? 0 - static_cast<u64>(sectors) : static_cast<u64>(sectors);
    const u64 seconds = magnitude / kSectorsPerSecond;
    std::array<char, 48> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%s%llu:%02llu.%02llu", negative ? "-" : "",
                  static_cast<unsigned long long>(seconds / 60), static_cast<unsigned long long>(seconds % 60),
                  static_cast<unsigned long long>(magnitude % kSectorsPerSecond));
    return buffer.data();
}

}  // namespace dc::cd
