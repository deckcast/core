// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once
/// \file
/// Synthetic DVD program streams for the dc_dvd tests and benchmarks. The streams have the pack layout that the DVD
/// muxer of FFmpeg writes, so that the scan and the authoring can run without an encoder.

#include <deckcast/base/types.hpp>
#include <deckcast/dvd/vob.hpp>

#include <array>
#include <cstring>
#include <vector>

namespace dc::dvd::synthetic {

/// Writes a pack header with an SCR and the DVD mux rate.
inline void pack_header(u8* p, s64 scr) {
    const u64 v = static_cast<u64>(scr);
    p[0] = 0;
    p[1] = 0;
    p[2] = 1;
    p[3] = 0xba;
    p[4] = static_cast<u8>(0x44 | ((v >> 27) & 0x38) | ((v >> 28) & 0x03));
    p[5] = static_cast<u8>(v >> 20);
    p[6] = static_cast<u8>(((v >> 12) & 0xf8) | 0x04 | ((v >> 13) & 0x03));
    p[7] = static_cast<u8>(v >> 5);
    p[8] = static_cast<u8>(((v << 3) & 0xf8) | 0x04);
    p[9] = 0x01;
    p[10] = 0x01;
    p[11] = 0x89;
    p[12] = 0xc3;
    p[13] = 0xf8;
}

/// Writes a PTS with the marker bits.
inline void pts_field(u8* p, s64 pts) {
    const u64 v = static_cast<u64>(pts);
    p[0] = static_cast<u8>(0x21 | ((v >> 29) & 0x0e));
    p[1] = static_cast<u8>(v >> 22);
    p[2] = static_cast<u8>(((v >> 14) & 0xfe) | 1);
    p[3] = static_cast<u8>(v >> 7);
    p[4] = static_cast<u8>(((v << 1) & 0xfe) | 1);
}

/// Makes a program stream like the DVD muxer of FFmpeg: each VOBU starts with a NAV pack (pack header, system header,
/// empty PCI and DSI), then one audio pack and one video pack for each frame with a picture start code (I, then P).
inline std::vector<u8> make_stream(usize vobus, usize frames_per_vobu, s64 frame) {
    std::vector<u8> out;
    s64 scr = 0;
    s64 pts = 45000;
    for (usize v = 0; v < vobus; ++v) {
        std::array<u8, kSectorSize> nav{};
        pack_header(nav.data(), scr++);
        const u8 system[] = {0x00, 0x00, 0x01, 0xbb, 0x00, 0x12};
        std::memcpy(nav.data() + 14, system, sizeof system);
        const u8 pci[] = {0x00, 0x00, 0x01, 0xbf, 0x03, 0xd4, 0x00};
        std::memcpy(nav.data() + 0x26, pci, sizeof pci);
        const u8 dsi[] = {0x00, 0x00, 0x01, 0xbf, 0x03, 0xfa, 0x01};
        std::memcpy(nav.data() + 0x400, dsi, sizeof dsi);
        out.insert(out.end(), nav.begin(), nav.end());

        std::array<u8, kSectorSize> audio{};
        pack_header(audio.data(), scr++);
        u8* a = audio.data() + 14;
        a[2] = 1;
        a[3] = 0xbd;
        a[4] = static_cast<u8>((kSectorSize - 20) >> 8);
        a[5] = static_cast<u8>(kSectorSize - 20);
        a[6] = 0x81;
        a[7] = 0x80;
        a[8] = 5;
        pts_field(a + 9, pts);
        a[14] = 0x80;
        out.insert(out.end(), audio.begin(), audio.end());

        for (usize f = 0; f < frames_per_vobu; ++f) {
            std::array<u8, kSectorSize> video{};
            pack_header(video.data(), scr++);
            u8* p = video.data() + 14;
            p[2] = 1;
            p[3] = 0xe0;
            p[4] = static_cast<u8>((kSectorSize - 20) >> 8);
            p[5] = static_cast<u8>(kSectorSize - 20);
            p[6] = 0x81;
            p[7] = 0x80;
            p[8] = 5;
            pts_field(p + 9, pts);
            const u8 picture[] = {0x00, 0x00, 0x01, 0x00, 0x00, static_cast<u8>((f == 0 ? 1 : 2) << 3)};
            std::memcpy(p + 14, picture, sizeof picture);
            out.insert(out.end(), video.begin(), video.end());
            pts += frame;
        }
    }
    return out;
}

}  // namespace dc::dvd::synthetic
