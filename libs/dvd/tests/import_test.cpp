// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/authoring.hpp>
#include <deckcast/dvd/import.hpp>

#include "synthetic_stream.hpp"

#include <gtest/gtest.h>

#include <fstream>

namespace dc::dvd {
namespace {

using synthetic::make_stream;

/// Writes bytes into a file of a folder.
std::filesystem::path write_file(const std::filesystem::path& dir, const std::string& name,
                                 const std::vector<u8>& bytes) {
    std::filesystem::create_directories(dir);
    const auto file = dir / name;
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return file;
}

/// Gives the sum of the sectors of the parts of a stream.
u64 sectors_of(const ImportedStream& stream) {
    u64 sum = 0;
    for (const auto& span : stream.spans) {
        sum += span.sectors;
    }
    return sum;
}

/// Authors a disc with a main menu of two title buttons, a chapter menu and two titles, and imports it again: the
/// titles and chapters, the menus with their buttons and links, the first play and the parts of the VOB files.
TEST(DvdImport, ImportsAnAuthoredDisc) {
    auto project = new_project("Trip", VideoStandard::pal, Aspect::widescreen);
    const u64 a = add_video_title(project, "A", "a.mpg");
    const u64 b = add_video_title(project, "B", "b.mpg");
    const u64 second = add_chapter(project, a, 2 * kTicksPerSecond, "Second");
    for (const u64 t : {a, b}) {
        MenuItem item;
        item.id = project.new_id();
        item.rect = {0.2, t == a ? 0.4 : 0.6, 0.6, t == a ? 0.5 : 0.7};
        ButtonItem button;
        button.label = t == a ? "A" : "B";
        button.link = {LinkKind::title, t, 0, 0};
        item.content = button;
        project.menus[0].pages[0].items.push_back(item);
    }
    Menu scenes;
    scenes.id = project.new_id();
    scenes.name = "Scenes";
    MenuItem item;
    item.id = project.new_id();
    item.rect = {0.1, 0.1, 0.3, 0.2};
    item.content = ButtonItem{"Second", {}, {}, {LinkKind::chapter, a, 0, second}, {}};
    scenes.pages[0].items.push_back(item);
    project.menus.push_back(scenes);

    const auto work = std::filesystem::temp_directory_path() / "dc_dvd_import_test";
    std::filesystem::remove_all(work);
    AuthorInput input;
    input.pages.push_back({project.menus[0].id, 0, write_file(work, "menu.mpg", make_stream(1, 15, 3600))});
    input.pages.push_back({scenes.id, 0, write_file(work, "scenes.mpg", make_stream(1, 15, 3600))});
    input.titles.push_back({a, write_file(work, "a.mpg", make_stream(8, 15, 3600))});
    input.titles.push_back({b, write_file(work, "b.mpg", make_stream(2, 15, 3600))});
    auto report = author_video_ts(project, input, work / "disc");
    ASSERT_TRUE(report.ok()) << report.error().message;

    auto imported = import_video_ts(work / "disc");  // The folder that holds VIDEO_TS.
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    const auto& r = imported.value();
    const auto& p = r.project;
    EXPECT_EQ(p.standard, VideoStandard::pal);
    EXPECT_EQ(p.aspect, Aspect::widescreen);

    ASSERT_EQ(p.titles.size(), 2U);
    const auto& ta = p.titles[0];
    ASSERT_EQ(ta.chapters.size(), 2U);
    EXPECT_EQ(ta.chapters[0].time, 0);
    EXPECT_NEAR(static_cast<f64>(ta.chapters[1].time), 2.0 * kTicksPerSecond, 0.6 * kTicksPerSecond);
    ASSERT_EQ(ta.clips.size(), 1U);
    EXPECT_EQ(ta.clips[0].path, "TITLE_01.mpg");
    const auto& sa = r.titles.at(ta.id);
    EXPECT_EQ(sa.name, "TITLE_01.mpg");
    const auto& sb = r.titles.at(p.titles[1].id);
    EXPECT_EQ(sectors_of(sa) + sectors_of(sb),
              std::filesystem::file_size(work / "disc" / "VIDEO_TS" / "VTS_01_1.VOB") / 2048);
    EXPECT_NEAR(static_cast<f64>(sa.length), 4.8 * kTicksPerSecond, 0.1 * kTicksPerSecond);  // 8 × 15 frames at 25 fps.

    ASSERT_EQ(p.menus.size(), 2U);
    const auto& main = p.menus[0];
    EXPECT_EQ(p.first_play.kind, LinkKind::menu);
    EXPECT_EQ(p.first_play.target, main.id);
    ASSERT_EQ(main.pages[0].items.size(), 2U);
    const auto* first = main.pages[0].items[0].button();
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->link.kind, LinkKind::title);
    EXPECT_EQ(first->link.target, ta.id);
    EXPECT_EQ(first->neighbours[1], main.pages[0].items[1].id);  // Down goes to the second button.
    EXPECT_NEAR(main.pages[0].items[0].rect.left, 0.2, 0.01);
    EXPECT_NEAR(main.pages[0].items[1].rect.top, 0.6, 0.01);
    EXPECT_TRUE(r.menus.at(main.id).still);
    EXPECT_GT(sectors_of(r.menus.at(main.id)), 0U);
    EXPECT_EQ(main.background, r.menus.at(main.id).name);

    const auto& scene_menu = p.menus[1];
    ASSERT_EQ(scene_menu.pages[0].items.size(), 1U);
    const auto* scene = scene_menu.pages[0].items[0].button();
    EXPECT_EQ(scene->link.kind, LinkKind::chapter);
    EXPECT_EQ(scene->link.target, ta.id);
    EXPECT_EQ(scene->link.chapter, ta.chapters[1].id);

    // The end of a title goes back to the main menu (through the menu router of the disc).
    EXPECT_EQ(ta.end_action.kind, LinkKind::menu);
    EXPECT_EQ(ta.end_action.target, main.id);
    EXPECT_FALSE(p.color_sets[0] == ColorSet{});
    std::string notes;
    for (const auto& n : r.notes) {
        notes += n + "\n";
    }
    EXPECT_EQ(notes, "First play: the command \"GPRM0 = 0\" was not imported\n");  // The page register of Dub.
}

/// Fails for a folder without VIDEO_TS.IFO, and reads the BUP copy when the IFO is damaged.
TEST(DvdImport, UsesBackupsAndRefusesEmptyFolders) {
    const auto work = std::filesystem::temp_directory_path() / "dc_dvd_import_test_bup";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    EXPECT_FALSE(import_video_ts(work).ok());

    auto project = new_project("B", VideoStandard::ntsc, Aspect::standard);
    const u64 t = add_video_title(project, "T", "t.mpg");
    AuthorInput input;
    input.pages.push_back({project.menus[0].id, 0, write_file(work, "menu.mpg", make_stream(1, 15, 3003))});
    input.titles.push_back({t, write_file(work, "t.mpg", make_stream(2, 15, 3003))});
    ASSERT_TRUE(author_video_ts(project, input, work / "disc").ok());
    write_file(work / "disc" / "VIDEO_TS", "VIDEO_TS.IFO", std::vector<u8>(2048, 0));
    write_file(work / "disc" / "VIDEO_TS", "VTS_01_0.IFO", std::vector<u8>(100, 0));
    auto imported = import_video_ts(work / "disc" / "VIDEO_TS");
    ASSERT_TRUE(imported.ok()) << imported.error().message;
    EXPECT_EQ(imported.value().project.titles.size(), 1U);
    std::filesystem::remove(work / "disc" / "VIDEO_TS" / "VTS_01_0.BUP");
    EXPECT_FALSE(import_video_ts(work / "disc").ok());
}

}  // namespace
}  // namespace dc::dvd
