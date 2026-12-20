// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/formats/dpm.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace dc::formats {
namespace {

/// Interpolates the angle between the entries, goes on past the last entry, and finds the sector of an angle.
TEST(Dpm, InterpolatesTheAngles) {
    DpmData d{100, 10, {256, 768, 1280}};
    EXPECT_EQ(d.end(), 140);
    EXPECT_FALSE(d.turns(99));
    EXPECT_FALSE(d.turns(140));
    EXPECT_DOUBLE_EQ(*d.turns(100), 0.0);
    EXPECT_DOUBLE_EQ(*d.turns(105), 0.5);
    EXPECT_DOUBLE_EQ(*d.turns(110), 1.0);
    EXPECT_DOUBLE_EQ(*d.turns(115), 2.0);
    EXPECT_DOUBLE_EQ(*d.turns(135), 6.0);  // Past the last entry: the last interval.
    EXPECT_DOUBLE_EQ(*d.density(115), 0.2);
    EXPECT_DOUBLE_EQ(*d.lba_at(0.5), 105.0);
    EXPECT_DOUBLE_EQ(*d.lba_at(2.0), 115.0);
    EXPECT_DOUBLE_EQ(*d.lba_at(6.0), 135.0);
    EXPECT_FALSE(d.lba_at(-1.0));
}

/// Writes a DPM file next to an image and reads it again; a file that is not a DPM file fails.
TEST(Dpm, WritesAndReadsADpmFile) {
    const auto dir = std::filesystem::temp_directory_path() / "dc_dpm_test";
    std::filesystem::create_directories(dir);
    const auto file = dpm_file_for(dir / "disc.cue");
    EXPECT_EQ(file.filename(), "disc.dpm");
    DpmData d{0, 50, {}};
    for (u32 i = 0; i < 40; ++i) {
        d.entries.push_back(i * 1300);
    }
    ASSERT_TRUE(write_dpm_file(file, d).ok());
    auto back = read_dpm_file(file);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().start, 0);
    EXPECT_EQ(back.value().resolution, 50U);
    EXPECT_EQ(back.value().entries, d.entries);
    std::ofstream(file) << "something else\n";
    EXPECT_EQ(read_dpm_file(file).error().code, ErrorCode::parse);
    EXPECT_EQ(read_dpm_file(dir / "none.dpm").error().code, ErrorCode::not_found);
    std::filesystem::remove_all(dir);
}

}  // namespace
}  // namespace dc::formats
