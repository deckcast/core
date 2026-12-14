// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_disc_image: shows the layout of a disc image, or writes it as another container. CI uses it to give images to
// other programs, which check them as black boxes.
//
// Usage: dc_disc_image info IMAGE
//        dc_disc_image tracks IMAGE
//        dc_disc_image convert IMAGE OUTPUT
// "tracks" writes one line for each track: the number, the mode, the start (index 1), the end and the FNV-1a 64-bit
// hash of the user data (2048 bytes of each data sector, 2352 bytes of each audio sector) from the start to the end.
// The extension of OUTPUT selects the container: .ccd (CloneCD), .mds (Alcohol 120%), .nrg (Nero), .cdi (DiscJuggler),
// .dmg (Apple disk image, zlib), .dmgraw (Apple disk image without compression, written as OUTPUT with .dmg), or .iso,
// .toast and .cdr (the user data of the first data track).

#include <deckcast/base/path.hpp>
#include <deckcast/fs/alcohol.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/discjuggler.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/nero.hpp>

#include <cstdio>
#include <string>

namespace {

using namespace dc;
using namespace dc::fs;

/// Writes the sessions and the tracks of an image.
void print_layout(const DiscLayout& l) {
    for (const auto& s : l.sessions) {
        std::printf("Session %d: lead-out %d, disc type %02Xh\n", s.number, s.leadout, s.disc_type);
    }
    for (const auto& t : l.tracks) {
        std::printf("Track %02d: session %d, %s, control %X, pregap %d, start %d, end %d%s%s\n", t.number, t.session,
                    to_string(t.mode), t.control, t.pregap, t.start, t.end, t.isrc.empty() ? "" : ", ISRC ",
                    t.isrc.c_str());
    }
    if (!l.catalog.empty()) {
        std::printf("Catalog: %s\n", l.catalog.c_str());
    }
}

/// Writes the number, the mode, the start, the end and the hash of the user data of each track.
int print_tracks(DiscImage& image) {
    std::vector<u8> raw(kRawSectorBytes);
    for (const auto& t : image.layout().tracks) {
        u64 hash = 0xCBF29CE484222325ULL;
        for (s32 lba = t.start; lba < t.end; ++lba) {
            if (auto r = image.read_raw(lba, 1, raw); !r.ok()) {
                std::fprintf(stderr, "%s\n", r.error().message.c_str());
                return 1;
            }
            // Mode 1 and Mode 2 Form 1 user data start at byte 16 and 24; audio is all 2352 bytes.
            usize at = 0;
            usize n = kRawSectorBytes;
            if (t.mode == TrackMode::mode1) {
                at = 16;
                n = kUserSectorBytes;
            } else if (t.mode == TrackMode::mode2) {
                at = 24;
                n = kUserSectorBytes;
            }
            for (usize i = at; i < at + n; ++i) {
                hash = (hash ^ raw[i]) * 0x100000001B3ULL;
            }
        }
        std::printf("%d %s %d %d %016llx\n", t.number, t.mode == TrackMode::audio ? "audio" : "data", t.start, t.end,
                    static_cast<unsigned long long>(hash));
    }
    return 0;
}

}  // namespace

/// Runs the command of the command line.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs("Usage: dc_disc_image info IMAGE | tracks IMAGE | convert IMAGE OUTPUT\n", stderr);
        return 2;
    }
    const std::string command = argv[1];
    auto image = open_disc_image(path_from_utf8(argv[2]));
    if (!image.ok()) {
        std::fprintf(stderr, "%s\n", image.error().message.c_str());
        return 1;
    }
    if (command == "info") {
        std::printf("Format: %s\n", to_string(detect_image_format(path_from_utf8(argv[2]))));
        print_layout(image.value()->layout());
        return 0;
    }
    if (command == "tracks") {
        return print_tracks(*image.value());
    }
    if (command == "convert" && argc >= 4) {
        auto out = path_from_utf8(argv[3]);
        const auto ext = out.extension().string();
        Result<void> written;
        if (ext == ".ccd") {
            written = write_clonecd(out, *image.value());
        } else if (ext == ".nrg") {
            written = write_nero(out, *image.value());
        } else if (ext == ".cdi") {
            written = write_discjuggler(out, *image.value());
        } else if (ext == ".mds") {
            written = write_alcohol(out, *image.value());
        } else if (ext.rfind(".dmg", 0) == 0) {
            // .dmg is zlib; .dmgraw, .dmgbz2, .dmglzfse and .dmglzma name the other chunk types.
            DmgOptions options;
            options.compression = ext == ".dmgraw"     ? DmgCompression::raw
                                  : ext == ".dmgbz2"   ? DmgCompression::bzip2
                                  : ext == ".dmglzfse" ? DmgCompression::lzfse
                                  : ext == ".dmglzma"  ? DmgCompression::lzma
                                                       : DmgCompression::zlib;
            written = write_dmg(out.replace_extension(".dmg"), *image.value(), options);
        } else {
            written = write_user_data_image(out, *image.value());
        }
        if (!written.ok()) {
            std::fprintf(stderr, "%s\n", written.error().message.c_str());
            return 1;
        }
        return 0;
    }
    std::fputs("Usage: dc_disc_image info IMAGE | tracks IMAGE | convert IMAGE OUTPUT\n", stderr);
    return 2;
}
