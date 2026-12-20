// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dvd/project.hpp>

#include <gtest/gtest.h>

namespace dc::dvd {
namespace {

/// Gives the frame sizes, the frame times, the disc sizes and the safe areas.
TEST(DvdProject, GivesTheStandards) {
    EXPECT_EQ(frame_width(VideoStandard::ntsc), 720U);
    EXPECT_EQ(frame_height(VideoStandard::ntsc), 480U);
    EXPECT_EQ(frame_height(VideoStandard::pal), 576U);
    EXPECT_EQ(frame_ticks(VideoStandard::ntsc), 3003);
    EXPECT_EQ(frame_ticks(VideoStandard::pal), 3600);
    EXPECT_EQ(disc_sectors(DiscSize::dvd5), 2293520U);
    EXPECT_EQ(disc_sectors(DiscSize::dvd9), 4169040U);
    EXPECT_EQ(safe_area(kTitleSafe), (Rect{0.1, 0.1, 0.9, 0.9}));
    EXPECT_EQ(safe_area(kActionSafe), (Rect{0.05, 0.05, 0.95, 0.95}));
    EXPECT_TRUE((Rect{0.2, 0.2, 0.3, 0.3}).inside(safe_area(kTitleSafe)));
    EXPECT_FALSE((Rect{0.0, 0.2, 0.3, 0.3}).inside(safe_area(kTitleSafe)));
    EXPECT_FALSE((Rect{0.5, 0.2, 0.4, 0.3}).valid());
    EXPECT_FALSE((Rect{0.5, 0.2, 1.1, 0.3}).valid());
}

/// Makes a new project with a main menu and its title, and adds titles, slideshows and chapters.
TEST(DvdProject, MakesProjectsAndTitles) {
    auto p = new_project("Holiday", VideoStandard::pal, Aspect::widescreen);
    ASSERT_EQ(p.menus.size(), 1U);
    EXPECT_EQ(p.menus[0].name, "Main Menu");
    ASSERT_EQ(p.menus[0].pages.size(), 1U);
    ASSERT_EQ(p.menus[0].pages[0].items.size(), 1U);
    const auto* title = std::get_if<TextItem>(&p.menus[0].pages[0].items[0].content);
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->text, "Holiday");
    EXPECT_TRUE(title->style.bold);
    EXPECT_EQ(p.color_sets, default_color_sets());

    const u64 video = add_video_title(p, "Beach", "beach.mp4");
    ASSERT_NE(p.find_title(video), nullptr);
    EXPECT_EQ(p.find_title(video)->chapters.size(), 1U);
    const u64 later = add_chapter(p, video, 10 * kTicksPerSecond);
    const u64 earlier = add_chapter(p, video, 5 * kTicksPerSecond, "Waves");
    const auto& chapters = p.find_title(video)->chapters;
    ASSERT_EQ(chapters.size(), 3U);
    EXPECT_EQ(chapters[1].id, earlier);
    EXPECT_EQ(chapters[1].name, "Waves");
    EXPECT_EQ(chapters[2].id, later);
    EXPECT_EQ(add_chapter(p, 9999, 0), 0U);

    const u64 slides = add_slideshow(p, "Photos", {"a.jpg", "b.jpg", "c.jpg"});
    const auto* show = p.find_title(slides);
    ASSERT_NE(show, nullptr);
    ASSERT_EQ(show->clips.size(), 3U);
    EXPECT_EQ(show->clips[2].kind, ClipKind::picture);
    ASSERT_EQ(show->chapters.size(), 3U);
    EXPECT_EQ(show->chapters[2].time, 2 * kDefaultSlideTime);
}

/// Checks the links: menus with pages, titles, chapters and playlists must exist.
TEST(DvdProject, ChecksLinks) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    const u64 menu = p.menus[0].id;
    const u64 title = add_video_title(p, "Film", "film.mkv");
    const u64 chapter = p.find_title(title)->chapters[0].id;
    EXPECT_TRUE(p.link_valid({LinkKind::menu, menu, 0, 0}));
    EXPECT_FALSE(p.link_valid({LinkKind::menu, menu, 1, 0}));
    EXPECT_TRUE(p.link_valid({LinkKind::chapter, title, 0, chapter}));
    EXPECT_FALSE(p.link_valid({LinkKind::chapter, title, 0, 12345}));
    EXPECT_FALSE(p.link_valid({LinkKind::title, menu, 0, 0}));
    EXPECT_FALSE(p.link_valid({LinkKind::playlist, title, 0, 0}));
    EXPECT_TRUE(p.link_valid({LinkKind::stop, 0, 0, 0}));
}

/// Removes parts and clears the links to them.
TEST(DvdProject, RemovesPartsAndTheirLinks) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    const u64 a = add_video_title(p, "A", "a.mp4");
    const u64 b = add_video_title(p, "B", "b.mp4");
    const u64 chapter = add_chapter(p, a, 3 * kTicksPerSecond);
    p.first_play = {LinkKind::title, a, 0, 0};
    MenuItem button;
    button.id = p.new_id();
    button.rect = {0.2, 0.5, 0.4, 0.6};
    button.content = ButtonItem{"Play", {}, {}, {LinkKind::chapter, a, 0, chapter}, {}};
    p.menus[0].pages[0].items.push_back(button);
    Playlist pl{p.new_id(), "All", {a, b, a}, {}};
    p.playlists.push_back(pl);

    EXPECT_TRUE(remove_part(p, chapter));
    EXPECT_EQ(p.menus[0].pages[0].items[1].button()->link.kind, LinkKind::none);
    EXPECT_EQ(p.first_play.kind, LinkKind::title);
    EXPECT_TRUE(remove_part(p, a));
    EXPECT_EQ(p.find_title(a), nullptr);
    EXPECT_EQ(p.first_play.kind, LinkKind::none);
    EXPECT_EQ(p.playlists[0].titles, std::vector<u64>{b});
    EXPECT_FALSE(remove_part(p, 99999));
}

/// Adds scripts, finds them, and clears the links and start scripts to a removed script and in scripts.
TEST(DvdProject, AddsAndRemovesScripts) {
    auto p = new_project("Disc", VideoStandard::ntsc, Aspect::standard);
    const u64 title = add_video_title(p, "Film", "film.mp4");
    const u64 a = add_script(p, "A");
    const u64 b = add_script(p, "B");
    ASSERT_NE(p.find_script(a), nullptr);
    EXPECT_EQ(p.find_script(b)->name, "B");
    EXPECT_TRUE(p.link_valid({LinkKind::script, a, 0, 0}));
    EXPECT_FALSE(p.link_valid({LinkKind::script, 999, 0, 0}));
    p.find_script(b)->commands = {JumpCommand{{LinkKind::script, a, 0, 0}, std::nullopt},
                                  JumpCommand{{LinkKind::title, title, 0, 0}, std::nullopt}};
    p.menus[0].start_script = a;
    p.first_play = {LinkKind::script, a, 0, 0};
    EXPECT_TRUE(remove_part(p, a));
    EXPECT_EQ(p.find_script(a), nullptr);
    EXPECT_EQ(p.menus[0].start_script, 0U);
    EXPECT_EQ(p.first_play.kind, LinkKind::none);
    EXPECT_EQ(std::get<JumpCommand>(p.find_script(b)->commands[0]).link.kind, LinkKind::none);
    EXPECT_TRUE(remove_part(p, title));
    EXPECT_EQ(std::get<JumpCommand>(p.find_script(b)->commands[1]).link.kind, LinkKind::none);
}

}  // namespace
}  // namespace dc::dvd
