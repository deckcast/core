// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/project_file.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace dc::dvd {
namespace {

/// Makes a project with every kind of part.
Project full_project() {
    auto p = new_project("Family", VideoStandard::pal, Aspect::widescreen);
    p.disc = DiscSize::dvd9;
    const u64 film = add_video_title(p, "Film", "film.mkv");
    add_chapter(p, film, 30 * kTicksPerSecond, "Middle");
    p.titles[0].clips[0].in = 900;
    p.titles[0].clips[0].out = 9000000;
    p.titles[0].end_action = {LinkKind::menu, p.menus[0].id, 0, 0};
    const u64 show = add_slideshow(p, "Photos", {"a.jpg", "b.png"});
    p.find_title(show)->music = "song.flac";
    p.find_title(show)->clips[1].duration = 2 * kTicksPerSecond;
    Menu scenes;
    scenes.id = p.new_id();
    scenes.name = "Scenes";
    scenes.background = "bg.mp4";
    scenes.music = "loop.wav";
    scenes.length = 12 * kTicksPerSecond;
    scenes.pages.resize(2);
    scenes.colors.inactive = 2;
    scenes.colors.activated.reset();
    scenes.end_action = {LinkKind::parent_menu, 0, 0, 0};
    MenuItem pic{p.new_id(), {0.1, 0.1, 0.3, 0.3}, PictureItem{"thumb.png", 0.75}};
    MenuItem next{
        p.new_id(), {0.7, 0.8, 0.9, 0.9}, ButtonItem{"Next", {}, "arrow.png", {LinkKind::next_page, 0, 0, 0}, {}}};
    std::get<ButtonItem>(next.content).neighbours = {next.id, 0, 0, 0};
    std::get<ButtonItem>(next.content).style.italic = true;
    std::get<ButtonItem>(next.content).style.color = {1, 2, 3, 4};
    scenes.pages[0].items = {pic, next};
    p.menus.push_back(scenes);
    p.playlists.push_back({p.new_id(), "All", {film, show}, {LinkKind::stop, 0, 0, 0}});
    p.first_play = {LinkKind::chapter, film, 0, p.titles[0].chapters[1].id};
    p.color_sets[3].colors[1] = {9, 8, 7, 6};
    const u64 pick = add_script(p, "Pick");
    p.find_script(pick)->commands = {
        AssignCommand{2, AssignOp::random, {OperandKind::value, 3}},
        JumpCommand{{LinkKind::title, film, 0, 0},
                    Condition{{OperandKind::reg, 2}, CompareOp::equal, {OperandKind::value, 1}}},
        JumpCommand{{LinkKind::menu, scenes.id, 1, 0}, std::nullopt}};
    p.menus[0].start_script = pick;
    p.menus[0].end_action = {LinkKind::script, pick, 0, 0};
    return p;
}

/// Writes a project as JSON and reads it back the same.
TEST(DvdProjectFile, RoundTrips) {
    const auto p = full_project();
    const auto text = project_to_json(p);
    EXPECT_NE(text.find("\"format\": \"deckcast-dvd-project\""), std::string::npos);
    auto back = project_from_json(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), p);
}

/// Writes and reads a file.
TEST(DvdProjectFile, WritesAndReadsFiles) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dvd_project_file_test";
    std::filesystem::create_directories(dir);
    const auto file = dir / "disc.dubdvd";
    const auto p = full_project();
    ASSERT_TRUE(write_project(file, p).ok());
    EXPECT_FALSE(std::filesystem::exists(dir / "disc.dubdvd.tmp"));
    auto back = read_project(file);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), p);
    EXPECT_EQ(read_project(dir / "none.dubdvd").error().code, ErrorCode::io);
    std::filesystem::remove_all(dir);
}

/// Fills in missing fields, raises next_id above all ids, and refuses other files and newer versions.
TEST(DvdProjectFile, ReadsOldAndBadFiles) {
    auto small = project_from_json(R"({"format":"deckcast-dvd-project","version":1,
        "menus":[{"id":40,"pages":[{"items":[{"id":41,"kind":"button","link":{"kind":"title","target":50}}]}]}],
        "titles":[{"id":50,"clips":[{"path":"x.mp4"}],"chapters":[{"id":51}]}]})");
    ASSERT_TRUE(small.ok()) << small.error().message;
    const auto& p = small.value();
    EXPECT_EQ(p.next_id, 52U);
    EXPECT_EQ(p.standard, VideoStandard::ntsc);
    EXPECT_EQ(p.menus[0].end_action.kind, LinkKind::loop);
    EXPECT_EQ(p.titles[0].end_action.kind, LinkKind::calling_menu);
    EXPECT_EQ(p.titles[0].clips[0].kind, ClipKind::video);
    EXPECT_EQ(p.menus[0].pages[0].items[0].button()->link.target, 50U);
    EXPECT_EQ(p.color_sets, default_color_sets());

    EXPECT_EQ(project_from_json("{}").error().code, ErrorCode::parse);
    EXPECT_EQ(project_from_json("not json").error().code, ErrorCode::parse);
    EXPECT_EQ(project_from_json(R"({"format":"deckcast-dvd-project","version":3})").error().code,
              ErrorCode::unsupported);
    EXPECT_EQ(
        project_from_json(R"({"format":"deckcast-dvd-project","scripts":[{"id":3,"commands":["jump"]}]})").error().code,
        ErrorCode::parse);
    EXPECT_EQ(project_from_json(R"({"format":"deckcast-dvd-project","menus":[{"id":"x"}]})").error().code,
              ErrorCode::parse);
}

}  // namespace
}  // namespace dc::dvd
