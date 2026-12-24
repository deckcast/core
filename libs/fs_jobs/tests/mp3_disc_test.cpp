// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs_jobs/data_build.hpp>
#include <deckcast/fs_jobs/mp3_disc.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "test_dir.hpp"

namespace dc::fs_jobs {
namespace {

/// The bytes of an ID3v2.3 tag with a 20-byte body.
std::vector<u8> id3_tag() {
    std::vector<u8> tag = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 20};
    tag.resize(30, 'x');
    return tag;
}

/// Writes an MP3 file of MPEG-1 Layer III frames at 44.1 kHz after an ID3v2 tag. Each bit rate index gives one
/// frame (9 is 128 kbit/s, 11 is 192 kbit/s).
void write_mp3(const std::filesystem::path& file, const std::vector<u32>& rates) {
    std::filesystem::create_directories(file.parent_path());
    std::vector<u8> bytes = id3_tag();
    for (const u32 rate : rates) {
        const u32 kbps = rate == 9 ? 128 : 192;
        const usize size = 144 * kbps * 1000 / 44100;
        const usize at = bytes.size();
        bytes.resize(at + size, 0x55);
        bytes[at] = 0xFF;
        bytes[at + 1] = 0xFB;
        bytes[at + 2] = static_cast<u8>(rate << 4);
        bytes[at + 3] = 0x40;
    }
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

using test::write_text;

/// Checks the level of folder paths.
TEST(Mp3Disc, FolderLevel) {
    EXPECT_EQ(folder_level(""), 1);
    EXPECT_EQ(folder_level("/"), 1);
    EXPECT_EQ(folder_level("/Music"), 2);
    EXPECT_EQ(folder_level("/Music/Album/"), 3);
    EXPECT_EQ(folder_level("/a/b/c/d/e/f/g/h"), 9);
}

/// Checks the .mp3 extension in any case.
TEST(Mp3Disc, Mp3Name) {
    EXPECT_TRUE(is_mp3_name("song.mp3"));
    EXPECT_TRUE(is_mp3_name("/A/SONG.MP3"));
    EXPECT_FALSE(is_mp3_name("song.mp2"));
    EXPECT_FALSE(is_mp3_name("mp3"));
    EXPECT_FALSE(is_mp3_name("song.wmp3x"));
}

/// Checks the natural order: numbers by value, letters without case, and a stable order for equal names.
TEST(Mp3Disc, NaturalOrder) {
    std::vector<std::string> names{"Track 10.mp3", "track 2.mp3", "Track 1.mp3",
                                   "Track 02.mp3", "Intro.mp3",   "Track 1a.mp3"};
    std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return natural_less(a, b); });
    const std::vector<std::string> expected{"Intro.mp3",    "Track 1.mp3", "Track 1a.mp3",
                                            "Track 02.mp3", "track 2.mp3", "Track 10.mp3"};
    EXPECT_EQ(names, expected);
    EXPECT_FALSE(natural_less("a", "a"));
    EXPECT_TRUE(natural_less("a", "ab"));
}

/// Checks the play numbers: the width, and names that have the number already.
TEST(Mp3Disc, NumberedName) {
    EXPECT_EQ(numbered_name("Song.mp3", 0, 12), "01 - Song.mp3");
    EXPECT_EQ(numbered_name("Song.mp3", 11, 12), "12 - Song.mp3");
    EXPECT_EQ(numbered_name("Song.mp3", 4, 150), "005 - Song.mp3");
    EXPECT_EQ(numbered_name("Song.mp3", 4, 1000), "0005 - Song.mp3");
    EXPECT_EQ(numbered_name("03 Song.mp3", 2, 12), "03 Song.mp3");
    EXPECT_EQ(numbered_name("03-Song.mp3", 2, 12), "03-Song.mp3");
    EXPECT_EQ(numbered_name("03 Song.mp3", 3, 12), "04 - 03 Song.mp3");
    EXPECT_EQ(numbered_name("50 Cent - In Da Club.mp3", 0, 12), "01 - 50 Cent - In Da Club.mp3");
    EXPECT_EQ(numbered_name("01", 0, 12), "01 - 01");
}

/// Checks a disc without issues: the counts, the depth and the bit rate of each MP3 file.
TEST(Mp3Disc, CleanDisc) {
    const test::TestDir dir;
    write_mp3(dir.path() / "a.mp3", {9, 9, 9, 9});
    write_text(dir.path() / "cover.jpg", "jpeg");
    const auto check = check_mp3_disc(
        {"/Album"}, {{"/Album/01 - a.mp3", dir.path() / "a.mp3"}, {"/cover.jpg", dir.path() / "cover.jpg"}});
    EXPECT_TRUE(check.ok());
    EXPECT_EQ(check.folders, 1U);
    EXPECT_EQ(check.files, 2U);
    EXPECT_EQ(check.mp3_files, 1U);
    EXPECT_EQ(check.vbr_files, 0U);
    EXPECT_EQ(check.depth, 2);
}

/// Checks each kind of issue with small limits, and the sentences.
TEST(Mp3Disc, Issues) {
    const test::TestDir dir;
    write_mp3(dir.path() / "cbr.mp3", {9, 9, 9});
    write_mp3(dir.path() / "vbr.mp3", {9, 11, 9, 11});
    write_text(dir.path() / "fake.mp3", std::string(3000, 'a'));
    Mp3DiscLimits limits;
    limits.max_depth = 4;
    limits.some_folders = 2;
    limits.most_folders = 3;
    limits.some_files = 2;
    limits.most_files = 10;
    limits.folder_files = 2;
    const std::vector<std::string> folders{"/A", "/A/B", "/A/B/C", "/A/B/C/D"};
    const std::vector<std::pair<std::string, std::filesystem::path>> files{
        {"/A/B/C/D/1.mp3", dir.path() / "cbr.mp3"},
        {"/A/B/C/D/2.mp3", dir.path() / "vbr.mp3"},
        {"/A/B/C/D/3.mp3", dir.path() / "fake.mp3"},
    };
    const auto check = check_mp3_disc(folders, files, limits);
    ASSERT_EQ(check.issues.size(), 6U);
    EXPECT_EQ(check.depth, 5);
    EXPECT_EQ(check.vbr_files, 1U);

    const auto& deep = check.issues[0];
    EXPECT_EQ(deep.kind, Mp3DiscIssueKind::too_deep);
    EXPECT_EQ(deep.count, 1U);
    EXPECT_EQ(deep.paths, std::vector<std::string>{"/A/B/C/D"});
    EXPECT_EQ(describe_mp3_issue(deep, limits),
              "1 folder is deeper than 4 levels. Players do not show deeper folders: /A/B/C/D.");

    EXPECT_EQ(check.issues[1].kind, Mp3DiscIssueKind::folders);
    EXPECT_EQ(check.issues[1].limit, 3U);
    EXPECT_EQ(describe_mp3_issue(check.issues[1], limits), "The disc has 4 folders. Most players read only 3 folders.");
    EXPECT_EQ(check.issues[2].kind, Mp3DiscIssueKind::files);
    EXPECT_EQ(check.issues[2].limit, 2U);
    EXPECT_EQ(describe_mp3_issue(check.issues[2], limits), "The disc has 3 files. Some players read only 2 files.");
    EXPECT_EQ(check.issues[3].kind, Mp3DiscIssueKind::folder_files);
    EXPECT_EQ(check.issues[3].paths, std::vector<std::string>{"/A/B/C/D"});

    const auto& vbr = check.issues[4];
    EXPECT_EQ(vbr.kind, Mp3DiscIssueKind::vbr);
    EXPECT_EQ(vbr.paths, std::vector<std::string>{"/A/B/C/D/2.mp3"});
    EXPECT_EQ(describe_mp3_issue(vbr, limits),
              "1 MP3 file has a variable bit rate (VBR). Some players show the wrong time or cannot seek in them: "
              "/A/B/C/D/2.mp3.");
    EXPECT_EQ(check.issues[5].kind, Mp3DiscIssueKind::not_mp3);
    EXPECT_EQ(check.issues[5].paths, std::vector<std::string>{"/A/B/C/D/3.mp3"});
}

/// Checks that the paths of an issue stop at 10, and that the sentence gives the first 3 and the rest as a
/// number.
TEST(Mp3Disc, ManyPaths) {
    const test::TestDir dir;
    write_mp3(dir.path() / "vbr.mp3", {9, 11});
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    for (int i = 0; i < 12; ++i) {
        files.emplace_back("/" + std::to_string(i) + ".mp3", dir.path() / "vbr.mp3");
    }
    const auto check = check_mp3_disc({}, files);
    ASSERT_EQ(check.issues.size(), 1U);
    EXPECT_EQ(check.issues[0].count, 12U);
    EXPECT_EQ(check.issues[0].paths.size(), 10U);
    EXPECT_EQ(describe_mp3_issue(check.issues[0]),
              "12 MP3 files have a variable bit rate (VBR). Some players show the wrong time or cannot seek in them: "
              "/0.mp3, /1.mp3, /2.mp3 and 9 more.");
}

/// Checks the preset of the build.
TEST(Mp3Disc, Preset) {
    DataBuildSettings build;
    build.systems = FileSystems::iso9660_udf;
    build.iso_level = 3;
    build.boot.push_back({});
    build.hybrid = true;
    apply_mp3_disc_preset(build);
    EXPECT_EQ(build.systems, FileSystems::iso9660_joliet);
    EXPECT_EQ(build.iso_level, 1);
    EXPECT_TRUE(build.number_files);
    EXPECT_TRUE(build.check_mp3);
    EXPECT_TRUE(build.boot.empty());
    EXPECT_FALSE(build.hybrid);
}

/// Gives the names of the files and folders in a folder of the volume, in disc order. "/" is the root folder.
std::vector<std::string> names_in(fs::IsoVolume& volume, const std::string& path) {
    std::vector<std::string> names;
    fs::Entry folder = volume.root();
    if (path != "/") {
        auto found = volume.find(path);
        if (!found.ok()) {
            return names;
        }
        folder = found.value();
    }
    auto list = volume.list(folder);
    if (list.ok()) {
        for (const auto& e : list.value()) {
            names.push_back(e.name);
        }
    }
    return names;
}

/// Builds an image with the preset: the Joliet names have play numbers in natural order, the root keeps the order
/// of the sources, the file data (with the ID3 tag) is the same, and the report has the check.
TEST(Mp3Disc, BuildsNumberedImage) {
    const test::TestDir dir;
    const auto album = dir.path() / "Album";
    write_mp3(album / "Track 10.mp3", {9, 9});
    write_mp3(album / "Track 2.mp3", {9, 11});
    write_mp3(album / "Track 1.mp3", {9, 9});
    write_mp3(dir.path() / "Zed.mp3", {9, 9});
    write_mp3(dir.path() / "Alpha.mp3", {9, 9});

    DataBuildSettings settings;
    settings.sources = {dir.path() / "Zed.mp3", dir.path() / "Alpha.mp3", album};
    settings.output = dir.path() / "mp3.iso";
    settings.label = "MP3";
    apply_mp3_disc_preset(settings);
    const auto report = DataBuildJob(settings).run();
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_TRUE(report.value().mp3.has_value());
    EXPECT_EQ(report.value().mp3->vbr_files, 1U);
    EXPECT_EQ(report.value().mp3->mp3_files, 5U);
    ASSERT_EQ(report.value().mp3->issues.size(), 1U);
    EXPECT_EQ(report.value().mp3->issues[0].paths, std::vector<std::string>{"/Album/02 - Track 2.mp3"});

    auto source = fs::FileSource::open(settings.output, 2048);
    ASSERT_TRUE(source.ok());
    auto volume = fs::open_iso9660(*source.value());
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    const auto album_names = names_in(volume.value(), "/Album");
    EXPECT_EQ(album_names, (std::vector<std::string>{"01 - Track 1.mp3", "02 - Track 2.mp3", "03 - Track 10.mp3"}));
    const auto root = names_in(volume.value(), "/");
    EXPECT_NE(std::find(root.begin(), root.end(), "01 - Zed.mp3"), root.end());
    EXPECT_NE(std::find(root.begin(), root.end(), "02 - Alpha.mp3"), root.end());

    const auto original = test::read_file(album / "Track 2.mp3");
    auto file = volume.value().find("/Album/02 - Track 2.mp3");
    ASSERT_TRUE(file.ok()) << file.error().message;
    std::vector<u8> data(original.size());
    ASSERT_TRUE(volume.value().read(file.value(), 0, data).ok());
    EXPECT_EQ(data, original);

    // A player that reads only ISO 9660 sees 8.3 names in the same order.
    fs::IsoOptions plain;
    plain.prefer_joliet = false;
    auto iso = fs::open_iso9660(*source.value(), plain);
    ASSERT_TRUE(iso.ok());
    EXPECT_EQ(names_in(iso.value(), "/ALBUM"),
              (std::vector<std::string>{"01___TRA.MP3", "02___TRA.MP3", "03___TRA.MP3"}));
}

}  // namespace
}  // namespace dc::fs_jobs
