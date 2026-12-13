// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_disc_image: shows the layout of a disc image, or writes it as another container. CI uses it to give images to
// other programs, which check them as black boxes.
//
// Usage: dc_disc_image info IMAGE
//        dc_disc_image convert IMAGE OUTPUT
// The extension of OUTPUT selects the container: .ccd (CloneCD), .dmg (Apple disk image, zlib), .dmgraw (Apple disk
// image without compression, written as OUTPUT with .dmg), or .iso, .toast and .cdr (the user data of the first data
// track).

#include <deckcast/base/path.hpp>
#include <deckcast/fs/clonecd.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>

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

}  // namespace

/// Runs the command of the command line.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::fputs("Usage: dc_disc_image info IMAGE | convert IMAGE OUTPUT\n", stderr);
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
    if (command == "convert" && argc >= 4) {
        auto out = path_from_utf8(argv[3]);
        const auto ext = out.extension().string();
        Result<void> written;
        if (ext == ".ccd") {
            written = write_clonecd(out, *image.value());
        } else if (ext == ".dmg" || ext == ".dmgraw") {
            DmgOptions options;
            options.compression = ext == ".dmg" ? DmgCompression::zlib : DmgCompression::raw;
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
    std::fputs("Usage: dc_disc_image info IMAGE | convert IMAGE OUTPUT\n", stderr);
    return 2;
}
