// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/sacd/project_file.hpp>

#include <gtest/gtest.h>

#include <filesystem>

namespace dc::sacd {
namespace {

/// Makes a project that uses all fields.
Project full_project() {
    auto p = new_project("Album");
    p.set_size = 2;
    p.catalog = "CAT-1";
    p.genre = {GenreTable::general, 8};
    p.date = {2026, 12, 22};
    p.channels.push_back({CharacterSet::japanese, "ja"});
    set_text(p.texts, 1, TextType::title, "アルバム");
    p.texts[1].push_back({TextType::title, true, "arubamu"});
    auto& disc = p.discs[0];
    disc.image_name = "ALBUM_1";
    disc.catalog = "D1";
    disc.genre = {GenreTable::japanese, 110};
    disc.date = {2026, 1, 2};
    disc.cd_text_channel = 1;
    disc.type = DiscType::dual_layer;
    set_text(disc.texts, 0, TextType::performer, "Band");
    auto& area = *disc.stereo;
    add_clip(p, area, "one.dsf", 75, 900);
    area.clips[0].gain_db = -1.5F;
    area.clips[0].fade_in = 10;
    area.clips[0].fade_out = 20;
    area.clips[0].curve = dsp::FadeCurve::s_curve;
    area.tracks[0].indexes = {100, 200};
    area.tracks[0].isrc = "USABC2600001";
    area.tracks[0].genre = {GenreTable::general, 3};
    set_text(area.tracks[0].texts, 0, TextType::title, "Song");
    area.disallow_digital_copy = true;
    Area multi;
    multi.kind = AreaKind::six;
    add_clip(p, multi, "six.dff", 0, 900);
    multi.tracks[0].groups = {true, true, false, true};
    set_text(multi.texts, 0, TextType::title, "Surround");
    disc.multichannel = multi;
    Disc second;
    second.id = p.new_id();
    second.number = 2;
    second.track_offset = 1;
    p.discs.push_back(second);
    return p;
}

/// A project goes to JSON and back without a change.
TEST(SacdProjectFile, KeepsAllFields) {
    const auto p = full_project();
    const auto back = project_from_json(project_to_json(p));
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), p);
}

/// write_project and read_project use a file.
TEST(SacdProjectFile, WritesAndReadsFiles) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_sacd_project_file_test";
    std::filesystem::create_directories(dir);
    const auto file = dir / "album.dubsacd";
    const auto p = full_project();
    ASSERT_TRUE(write_project(file, p).ok());
    const auto back = read_project(file);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), p);
    EXPECT_EQ(read_project(dir / "missing.dubsacd").error().code, ErrorCode::io);
    std::filesystem::remove_all(dir);
}

/// Bad text, another format and a newer version fail; missing fields get their defaults and next_id moves on.
TEST(SacdProjectFile, RefusesBadFiles) {
    EXPECT_EQ(project_from_json("{").error().code, ErrorCode::parse);
    EXPECT_EQ(project_from_json(R"({"format":"deckcast-dvd-project"})").error().code, ErrorCode::parse);
    EXPECT_EQ(project_from_json(R"({"format":"deckcast-sacd-project","version":99})").error().code,
              ErrorCode::unsupported);
    const auto p = project_from_json(
        R"({"format":"deckcast-sacd-project","discs":[{"id":7,"stereo":{"clips":[{"id":12,"length":5}]}}]})");
    ASSERT_TRUE(p.ok());
    EXPECT_EQ(p.value().set_size, 1U);
    EXPECT_EQ(p.value().next_id, 13U);
    ASSERT_EQ(p.value().discs.size(), 1U);
    EXPECT_EQ(p.value().discs[0].stereo->clips[0].length, 5U);
    EXPECT_EQ(p.value().discs[0].stereo->clips[0].curve, dsp::FadeCurve::equal_power);
}

}  // namespace
}  // namespace dc::sacd
