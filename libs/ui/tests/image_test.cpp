// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/image.hpp>
#include <deckcast/ui/surface.hpp>

#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

namespace dc::ui {
namespace {

/// Gives a path in the temporary folder that is unique to the test.
std::filesystem::path temp_file(const char* name) {
    return std::filesystem::temp_directory_path() /
           (std::string("dc_ui_") + ::testing::UnitTest::GetInstance()->current_test_info()->name() + "_" + name);
}

/// Checks that a PNG file gives back the same pixels, alpha included.
TEST(Image, PngRoundTrip) {
    Image img;
    img.width = 3;
    img.height = 2;
    img.pixels = {{255, 0, 0, 255}, {0, 255, 0, 128}, {0, 0, 255, 0}, {1, 2, 3, 4}, {200, 100, 50, 255}, {9, 9, 9, 9}};
    const auto file = temp_file("round.png");
    ASSERT_TRUE(write_png(img, file).ok());
    auto back = read_png(file);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().width, 3);
    EXPECT_EQ(back.value().height, 2);
    EXPECT_EQ(back.value().pixels, img.pixels);
    std::filesystem::remove(file);
}

/// Checks the errors for a missing file, a file that is not a PNG, and an empty image.
TEST(Image, Errors) {
    EXPECT_EQ(read_png("/no/such/file.png").error().code, ErrorCode::not_found);
    const auto file = temp_file("junk.png");
    { std::ofstream(file) << "not a png"; }
    EXPECT_EQ(read_png(file).error().code, ErrorCode::parse);
    std::filesystem::remove(file);
    EXPECT_EQ(write_png(Image{}, file).error().code, ErrorCode::invalid_argument);
}

/// Checks the comparison: the largest difference, the count above the tolerance and a size mismatch.
TEST(Image, Compare) {
    Image a;
    a.width = 2;
    a.height = 1;
    a.pixels = {{10, 10, 10, 255}, {10, 10, 10, 255}};
    Image b = a;
    b.pixels[1].g = 30;
    const ImageDiff d = compare_images(a, b, 8);
    EXPECT_TRUE(d.same_size);
    EXPECT_EQ(d.max_channel_delta, 20);
    EXPECT_EQ(d.over, 1u);
    EXPECT_DOUBLE_EQ(d.over_fraction, 0.5);
    EXPECT_EQ(compare_images(a, b, 25).over, 0u);
    Image c = a;
    c.width = 1;
    c.height = 2;  // The same number of pixels in another shape is not the same size.
    EXPECT_FALSE(compare_images(a, c, 0).same_size);
    EXPECT_EQ(diff_image(a, b, 8).at(1, 0), (Color{255, 0, 0, 255}));
}

/// Checks that the software surface renders a filled rectangle with the right colors at 100% and 200%.
TEST(SoftwareSurface, FillsPixels) {
    for (float scale : {1.0f, 2.0f}) {
        SoftwareSurface s({20, 10}, scale);
        EXPECT_EQ(s.width(), static_cast<int>(20 * scale));
        EXPECT_EQ(s.height(), static_cast<int>(10 * scale));
        Painter& p = s.begin();
        p.fill_rect({0, 0, 20, 10}, Color::hex(0x0E0F13));
        p.fill_rect({10, 0, 10, 10}, Color::hex(0x2EE6A6));
        EXPECT_EQ(p.draw_count(), 2u);
        s.end();
        const Image img = s.to_image();
        EXPECT_EQ(img.at(1, 1), Color::hex(0x0E0F13));
        EXPECT_EQ(img.at(img.width - 2, img.height - 2), Color::hex(0x2EE6A6));
    }
}

/// Checks that a clip limits the drawing.
TEST(SoftwareSurface, ClipLimitsDrawing) {
    SoftwareSurface s({20, 20});
    Painter& p = s.begin();
    p.fill_rect({0, 0, 20, 20}, Color::hex(0x000000));
    p.push_clip({0, 0, 10, 20});
    p.fill_rect({0, 0, 20, 20}, Color::hex(0xFFFFFF));
    p.pop_clip();
    s.end();
    const Image img = s.to_image();
    EXPECT_EQ(img.at(5, 5), Color::hex(0xFFFFFF));
    EXPECT_EQ(img.at(15, 5), Color::hex(0x000000));
}

}  // namespace
}  // namespace dc::ui
