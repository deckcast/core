// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// dc_dvd_sample: authors a sample DVD-Video folder (author_video_ts()) from encoded streams. The disc has a menu with
// three buttons (title 1, chapter 2 of title 1, and a playlist of title 1 and title 2), title 1 with chapters at 0,
// 7 and 14 s, and title 2 with one chapter. The menu loops and the titles go back to the calling menu. A fourth
// button runs the script "Choose" (registers, a system register and compares, then chapter 3 of title 1). The menu
// has a start script, and the playlist ends in the script "Back" (no jump: back to the menu through the router).
// CI plays the folder with lsdvd and libdvdnav (tools/dvd_check.py) to check the IFO files, the NAV packs, the
// navigation and the scripts.
//
// Usage: dc_dvd_sample ntsc|pal MENU TITLE1 TITLE2 FOLDER
//   MENU, TITLE1, TITLE2  DVD program streams (as the DVD muxer of FFmpeg writes them).
//   FOLDER                the folder that gets VIDEO_TS and AUDIO_TS.

#include <deckcast/dvd/authoring.hpp>
#include <deckcast/dvd/script_text.hpp>

#include <cstdio>
#include <string>

namespace {

namespace dvd = dc::dvd;

/// Adds a button with a link at a rectangle to the first page of a menu.
void add_button(dvd::Project& project, dvd::Menu& menu, dvd::Rect rect, std::string label, dvd::Link link) {
    menu.pages[0].items.push_back({project.new_id(), rect, dvd::ButtonItem{std::move(label), {}, {}, link, {}}});
}

}  // namespace

/// Reads the arguments, makes the project and authors the folder. Gives 0 on success, 1 on an error and 2 on a usage
/// error.
int main(int argc, char** argv) {
    if (argc != 6 || (std::string(argv[1]) != "ntsc" && std::string(argv[1]) != "pal")) {
        std::fprintf(stderr, "usage: dc_dvd_sample ntsc|pal MENU TITLE1 TITLE2 FOLDER\n");
        return 2;
    }
    const auto standard = std::string(argv[1]) == "ntsc" ? dvd::VideoStandard::ntsc : dvd::VideoStandard::pal;
    auto project = dvd::new_project("Sample", standard, dvd::Aspect::standard);
    const auto one = dvd::add_video_title(project, "One", argv[3]);
    const auto chapter_two = dvd::add_chapter(project, one, 7 * dvd::kTicksPerSecond);
    dvd::add_chapter(project, one, 14 * dvd::kTicksPerSecond);
    const auto two = dvd::add_video_title(project, "Two", argv[4]);
    dvd::Playlist playlist;
    playlist.id = project.new_id();
    playlist.name = "All";
    playlist.titles = {one, two};
    const auto third = project.find_title(one)->chapters[2].id;
    const auto choose = dvd::add_script(project, "Choose");
    // r1 = r0 + 2 = 7 tests a register source; s8 is 4096 when button 4 runs the script; r1 > r0 is a register
    // compare. A wrong command gives stop or another chapter.
    const auto text =
        "r0 = 5\nr1 = r0\nr1 += 2\nr2 = s8\nif r2 != 4096 go stop\nif r1 == r0 go stop\n"
        "if r1 > r0 go chapter " +
        std::to_string(one) + " " + std::to_string(third) + "\ngo stop\n";
    project.find_script(choose)->commands = dvd::parse_script(text).value();
    const auto back = dvd::add_script(project, "Back");
    project.find_script(back)->commands = dvd::parse_script("r3 = 1\n").value();
    const auto start = dvd::add_script(project, "Start");
    project.find_script(start)->commands = dvd::parse_script("r13 += 1\n").value();
    playlist.end_action = {dvd::LinkKind::script, back, 0, 0};
    project.playlists.push_back(playlist);
    auto& menu = project.menus[0];
    menu.start_script = start;
    add_button(project, menu, {0.15, 0.40, 0.45, 0.50}, "Play", {dvd::LinkKind::title, one, 0, 0});
    add_button(project, menu, {0.55, 0.40, 0.85, 0.50}, "Chapter 2", {dvd::LinkKind::chapter, one, 0, chapter_two});
    add_button(project, menu, {0.15, 0.60, 0.45, 0.70}, "Play all", {dvd::LinkKind::playlist, playlist.id, 0, 0});
    add_button(project, menu, {0.55, 0.60, 0.85, 0.70}, "Choose", {dvd::LinkKind::script, choose, 0, 0});

    dvd::AuthorInput input;
    input.pages.push_back({menu.id, 0, argv[2], true});  // A moving menu: it plays again at its end.
    input.titles.push_back({one, argv[3]});
    input.titles.push_back({two, argv[4]});
    auto report = dvd::author_video_ts(project, input, argv[5]);
    if (!report.ok()) {
        std::fprintf(stderr, "dc_dvd_sample: %s\n", report.error().message.c_str());
        return 1;
    }
    for (const auto& file : report.value().files) {
        std::printf("%s\n", file.string().c_str());
    }
    return 0;
}
