// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

/// @file
/// Makes a Video CD or Super Video CD image from MPEG files, with a menu when it gets a still. The black-box checks in
/// tools/ use it: other programs then read the image.
///
/// Usage: dc_vcd_sample vcd|svcd <name> <track.mpg>[@seconds,seconds...] ... [--menu <still.mpg>]

#include <deckcast/vcd/writer.hpp>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace dc;

/// Reads a track argument: a file, then the times of its entries in seconds.
vcd::Track track_of(const std::string& text) {
    vcd::Track track;
    const auto at = text.rfind('@');
    track.file = text.substr(0, at);
    if (at != std::string::npos) {
        std::istringstream times(text.substr(at + 1));
        for (std::string time; std::getline(times, time, ',');) {
            track.entries.push_back(static_cast<s64>(std::strtod(time.c_str(), nullptr) * vcd::kTicksPerSecond));
        }
    }
    return track;
}

/// Adds a menu: number n plays track n and then comes back. The return key ends the disc.
void add_menu(vcd::Disc& disc, const std::string& still) {
    using namespace vcd;
    disc.segments.push_back({still});
    const u32 tracks = static_cast<u32>(disc.tracks.size());
    SelectionList menu;
    menu.item = {PlayRef::Kind::segment, 0, 0};
    for (u32 i = 0; i < tracks; ++i) {
        menu.choices.push_back({i + 1, {static_cast<u8>(20 + i), 20, static_cast<u8>(60 + i), 60}});
    }
    menu.by_default = {1, {}};
    disc.lists.push_back({menu, {}, {1, {}}, {tracks + 1, {}}, false});
    for (u32 i = 0; i < tracks; ++i) {
        disc.lists.push_back({PlayList{{{PlayRef::Kind::track, i, 0}}, 0, 0, 0}, {}, {0, {}}, {0, {}}, false});
    }
    disc.lists.push_back({EndList{}, {}, {}, {}, false});
}

}  // namespace

/// Makes the image.
int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "usage: dc_vcd_sample vcd|svcd <name> <track.mpg>[@seconds,...] ... [--menu <still.mpg>]\n";
        return 2;
    }
    vcd::Disc disc;
    disc.kind = std::string(argv[1]) == "svcd" ? vcd::DiscKind::super_video_cd : vcd::DiscKind::video_cd;
    disc.label = "VIDEOCD";
    std::string menu;
    for (int i = 3; i < argc; ++i) {
        if (std::string(argv[i]) == "--menu" && i + 1 < argc) {
            menu = argv[++i];
        } else {
            disc.tracks.push_back(track_of(argv[i]));
        }
    }
    if (!menu.empty()) {
        add_menu(disc, menu);
    }
    auto writer = vcd::DiscWriter::plan(disc);
    if (!writer.ok()) {
        std::cerr << writer.error().message << '\n';
        return 1;
    }
    for (const auto& problem : writer.value().problems()) {
        std::cerr << "warning: " << problem.text << '\n';
    }
    const std::string name = argv[2];
    auto sink = fs::FileSink::create(name + ".bin", fs::kRawSectorBytes);
    if (!sink.ok()) {
        std::cerr << sink.error().message << '\n';
        return 1;
    }
    if (auto ok = writer.value().write(*sink.value()); !ok.ok()) {
        std::cerr << ok.error().message << '\n';
        return 1;
    }
    std::ofstream(name + ".cue", std::ios::binary)
        << writer.value().cue_sheet(std::filesystem::path(name + ".bin").filename().string());
    return 0;
}
