// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the app icon files: the .ico and .icns structure, the layouts, and the committed files in
// resources/app-icons.

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/app_icon.hpp>
#include <deckcast/ui/image.hpp>

namespace dc::ui {
namespace {

/// Reads a little-endian 16-bit value.
u32 le16(const std::vector<std::byte>& d, usize at) {
    return static_cast<u32>(d[at]) | (static_cast<u32>(d[at + 1]) << 8);
}

/// Reads a little-endian 32-bit value.
u32 le32(const std::vector<std::byte>& d, usize at) {
    return le16(d, at) | (le16(d, at + 2) << 16);
}

/// Reads a big-endian 32-bit value.
u32 be32(const std::vector<std::byte>& d, usize at) {
    return (static_cast<u32>(d[at]) << 24) | (static_cast<u32>(d[at + 1]) << 16) | (static_cast<u32>(d[at + 2]) << 8) |
           static_cast<u32>(d[at + 3]);
}

/// Tells if the data at an offset starts with the PNG signature.
bool is_png(const std::vector<std::byte>& d, usize at) {
    static constexpr unsigned char magic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return at + 8 <= d.size() && std::memcmp(d.data() + at, magic, 8) == 0;
}

/// Checks the names that the programs, the .desktop files and the icon files use.
TEST(AppIcon, Names) {
    EXPECT_EQ(app_icon_name(Mark::air), "deckcast-air");
    EXPECT_EQ(app_icon_name(Mark::label), "deckcast-label");
    EXPECT_EQ(app_icon_name(Mark::deckcast), "deckcast");
    EXPECT_EQ(IcoFile{}.path(Mark::dub), "deckcast-dub.ico");
    EXPECT_EQ(IcnsFile{}.path(Mark::dub), "deckcast-dub.icns");
    EXPECT_EQ(HicolorPng{48}.path(Mark::keep), std::filesystem::path("hicolor/48x48/apps/deckcast-keep.png"));
}

/// Checks that the full layout fills the image and that the macOS layout leaves a clear border.
TEST(AppIcon, Layouts) {
    const Image full = render_app_icon(Mark::air, 128);
    const Image mac = render_app_icon(Mark::air, 128, IconLayout::macos);
    ASSERT_EQ(full.width, 128);
    ASSERT_EQ(mac.width, 128);
    EXPECT_EQ(full.at(64, 1).a, 255);  // The top edge of the tile.
    EXPECT_EQ(full.at(0, 0).a, 0);     // The round corner.
    EXPECT_EQ(mac.at(64, 5).a, 0);     // The border of the macOS grid.
    EXPECT_EQ(mac.at(64, 64).a, 255);
}

/// Checks the ICONDIR header, each entry, the DIB headers and the PNG image of 256 pixels.
TEST(AppIcon, IcoStructure) {
    IconSet set(Mark::label);
    auto data = IcoFile{}.encode(set);
    ASSERT_TRUE(data.ok());
    const auto& d = data.value();
    ASSERT_GE(d.size(), 6u);
    EXPECT_EQ(le16(d, 0), 0u);
    EXPECT_EQ(le16(d, 2), 1u);
    ASSERT_EQ(le16(d, 4), IcoFile::kSides.size());
    for (usize i = 0; i < IcoFile::kSides.size(); ++i) {
        const usize e = 6 + i * 16;
        const auto side = static_cast<u32>(IcoFile::kSides[i]);
        EXPECT_EQ(static_cast<u32>(d[e]), side % 256);
        EXPECT_EQ(le16(d, e + 6), 32u);
        const u32 size = le32(d, e + 8);
        const u32 offset = le32(d, e + 12);
        ASSERT_LE(static_cast<usize>(offset) + size, d.size());
        if (side >= 256) {
            EXPECT_TRUE(is_png(d, offset));
        } else {
            EXPECT_EQ(le32(d, offset), 40u);
            EXPECT_EQ(le32(d, offset + 4), side);
            EXPECT_EQ(le32(d, offset + 8), side * 2);
            EXPECT_EQ(size, 40 + side * side * 4 + ((side + 31) / 32) * 4 * side);
        }
    }
}

/// Checks the icns header length and that each element holds a PNG image of the side its type tells.
TEST(AppIcon, IcnsStructure) {
    IconSet set(Mark::dub);
    auto data = IcnsFile{}.encode(set);
    ASSERT_TRUE(data.ok());
    const auto& d = data.value();
    ASSERT_GE(d.size(), 8u);
    EXPECT_EQ(std::memcmp(d.data(), "icns", 4), 0);
    EXPECT_EQ(be32(d, 4), d.size());
    usize at = 8;
    int elements = 0;
    bool has_1024 = false;
    while (at < d.size()) {
        const u32 len = be32(d, at + 4);
        ASSERT_GE(len, 8u);
        ASSERT_LE(at + len, d.size());
        EXPECT_TRUE(is_png(d, at + 8));
        has_1024 = has_1024 || std::memcmp(d.data() + at, "ic10", 4) == 0;
        at += len;
        ++elements;
    }
    EXPECT_EQ(at, d.size());
    EXPECT_EQ(elements, 11);
    EXPECT_TRUE(has_1024);
}

/// Checks that the committed hicolor files agree with the brand marks. When a test fails here, build the target
/// dc_update_app_icons and commit the files.
TEST(AppIcon, CommittedFilesMatchTheMarks) {
    const std::filesystem::path root = DC_APP_ICONS_DIR;
    for (const Mark mark :
         {Mark::deckcast, Mark::air, Mark::floor, Mark::dub, Mark::label, Mark::vox, Mark::roll, Mark::keep}) {
        for (const int side : {32, 256}) {
            const auto file = root / app_icon_name(mark) / HicolorPng{side}.path(mark);
            auto committed = read_png(file);
            ASSERT_TRUE(committed.ok()) << file;
            const ImageDiff diff = compare_images(committed.value(), render_app_icon(mark, side), 8);
            EXPECT_TRUE(diff.same_size) << file;
            EXPECT_LT(diff.over_fraction, 0.01) << file;
        }
    }
}

}  // namespace
}  // namespace dc::ui
