// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "toc_layout.hpp"

#include <deckcast/fs/cd_sector.hpp>

#include "le_bytes.hpp"

#include <algorithm>
#include <string>

namespace dc::fs::detail {

namespace {

/// Gives the descriptors of a READ TOC response without its 4-byte header, or nothing when the size does not agree
/// with descriptors of entry_bytes bytes.
std::span<const u8> descriptors_of(std::span<const u8> bytes, usize entry_bytes) {
    // The header holds the length of the bytes after the length field, and the first and the last number.
    if (bytes.size() > 4) {
        const usize end = usize{be16(bytes, 0)} + 2;
        if (end > 4 && end <= bytes.size() && (end - 4) % entry_bytes == 0) {
            return bytes.subspan(4, end - 4);
        }
    }
    return bytes.size() % entry_bytes == 0 ? bytes : std::span<const u8>{};
}

}  // namespace

/// The lead-outs (A2h) give the sessions; then the disc types (A0h) and the tracks.
DiscLayout layout_of_toc(std::span<const TocEntry> entries) {
    DiscLayout layout;
    for (const auto& e : entries) {
        if (e.adr == 1 && e.point == 0xA2) {
            layout.sessions.push_back({e.session, e.plba, 0});
        }
    }
    std::sort(layout.sessions.begin(), layout.sessions.end(),
              [](const ImageSession& a, const ImageSession& b) { return a.number < b.number; });
    for (const auto& e : entries) {
        if (e.adr != 1) {
            continue;
        }
        if (e.point == 0xA0) {
            if (const auto s = layout.session_index(e.session)) {
                layout.sessions[*s].disc_type = e.psec;
            }
        } else if (e.point >= 1 && e.point <= 99) {
            ImageTrack t;
            t.number = e.point;
            t.session = e.session;
            t.control = static_cast<u8>(e.control & 0x0FU);
            t.mode = (t.control & kControlData) != 0 ? TrackMode::mode1 : TrackMode::audio;
            t.start = e.plba;
            t.pregap = e.plba;
            layout.tracks.push_back(std::move(t));
        }
    }
    std::sort(layout.tracks.begin(), layout.tracks.end(),
              [](const ImageTrack& a, const ImageTrack& b) { return a.number < b.number; });
    return layout;
}

/// The pregaps first, because the end of a track is the pregap of the next track.
Result<void> finish_tracks(DiscLayout& layout) {
    auto& tracks = layout.tracks;
    for (usize i = 1; i < tracks.size(); ++i) {
        if (tracks[i - 1].session != tracks[i].session) {
            tracks[i].pregap = std::min(tracks[i].pregap, tracks[i].start - static_cast<s32>(kSectorAddressOffset));
        }
    }
    for (usize i = 0; i < tracks.size(); ++i) {
        auto& t = tracks[i];
        const auto s = layout.session_index(t.session);
        if (!s) {
            return fail(ErrorCode::parse, "Track " + std::to_string(t.number) + " has no lead-out (point A2h)");
        }
        const bool last = i + 1 == tracks.size() || tracks[i + 1].session != t.session;
        t.end = last ? layout.sessions[*s].leadout : tracks[i + 1].pregap;
    }
    return {};
}

/// Bytes of a descriptor: the session, ADR and control, TNO, the point, the time, zero, PMIN, PSEC and PFRAME.
std::vector<TocEntry> full_toc_entries(std::span<const u8> bytes) {
    constexpr usize kBytes = 11;
    std::vector<TocEntry> entries;
    for (auto d = descriptors_of(bytes, kBytes); !d.empty(); d = d.subspan(kBytes)) {
        TocEntry e;
        e.session = d[0];
        e.adr = d[1] >> 4U;
        e.control = static_cast<u8>(d[1] & 0x0FU);
        e.point = d[3];
        e.pmin = d[8];
        e.psec = d[9];
        e.plba = msf_to_lba(d[8], d[9], d[10]);
        entries.push_back(e);
    }
    return entries;
}

/// Bytes of a descriptor: reserved, ADR and control, the track (AAh for the lead-out), reserved, and a 4-byte address.
std::vector<TocEntry> toc_entries(std::span<const u8> bytes) {
    constexpr usize kBytes = 8;
    /// More sectors than a CD holds. A lead-out time of 7 minutes or more, read as an LBA, is larger than this.
    constexpr u32 kMaxLba = 450000;
    /// The address of 00:02:00 as a time, read as an LBA.
    constexpr u32 kFirstTime = 0x200;
    const auto descriptors = descriptors_of(bytes, kBytes);
    if (descriptors.empty()) {
        return {};
    }
    // The response does not tell if the addresses are times or LBAs. The first track is almost always at 00:02:00.
    const u32 first = be32(descriptors, 4);
    const u32 last = be32(descriptors, descriptors.size() - 4);
    const bool times = first == kFirstTime || last > kMaxLba;
    std::vector<TocEntry> entries;
    for (auto d = descriptors; !d.empty(); d = d.subspan(kBytes)) {
        TocEntry e;
        e.adr = d[1] >> 4U;
        e.control = static_cast<u8>(d[1] & 0x0FU);
        e.point = d[2] == 0xAA ? 0xA2 : d[2];
        e.plba = times ? msf_to_lba(d[5], d[6], d[7]) : static_cast<s32>(be32(d, 4));
        entries.push_back(e);
    }
    return entries;
}

}  // namespace dc::fs::detail
