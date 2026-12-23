// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/surface.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "gallery.hpp"
#include "test_images.hpp"
#include "thorvg_painter.hpp"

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
    for (f32 scale : {1.0f, 2.0f}) {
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

/// Gives the bytes of a text, as data that is not an image.
std::vector<std::byte> bytes_of(std::string_view text) {
    std::vector<std::byte> out(text.size());
    std::memcpy(out.data(), text.data(), text.size());
    return out;
}

/// Checks that the first bytes find the format.
TEST(DecodeImage, SniffsTheFormat) {
    const Image cover = gallery::make_cover(8, 8);
    EXPECT_EQ(sniff_image_format(test::encode_png(cover)), ImageFormat::png);
    EXPECT_EQ(sniff_image_format(test::encode_jpeg(cover)), ImageFormat::jpeg);
    EXPECT_EQ(sniff_image_format(bytes_of("GIF89a")), ImageFormat::unknown);
    EXPECT_EQ(sniff_image_format({}), ImageFormat::unknown);
}

/// Checks that PNG data decodes to the same pixels.
TEST(DecodeImage, Png) {
    const Image cover = gallery::make_cover(37, 21);
    auto img = decode_image(test::encode_png(cover), "image/png");
    ASSERT_TRUE(img.ok()) << img.error().message;
    EXPECT_EQ(img.value().width, 37);
    EXPECT_EQ(img.value().height, 21);
    EXPECT_EQ(img.value().pixels, cover.pixels);
}

/// Checks that JPEG data decodes to the right size and nearly the same colors.
TEST(DecodeImage, Jpeg) {
    const Image cover = gallery::make_cover(64, 48);
    auto img = decode_image(test::encode_jpeg(cover, 95));
    ASSERT_TRUE(img.ok()) << img.error().message;
    ASSERT_EQ(img.value().width, 64);
    ASSERT_EQ(img.value().height, 48);
    // JPEG loses some detail at the edges of the ring: most pixels are near, and none are far.
    const ImageDiff d = compare_images(img.value(), cover, 24);
    EXPECT_LT(d.over_fraction, 0.02);
    EXPECT_EQ(img.value().at(1, 1).a, 255);
}

/// Checks the errors for data that is not an image, damaged data, and an image above the limits.
TEST(DecodeImage, Errors) {
    auto other = decode_image(bytes_of("GIF89a and more"), "image/gif");
    ASSERT_FALSE(other.ok());
    EXPECT_EQ(other.error().code, ErrorCode::unsupported);
    EXPECT_NE(other.error().message.find("image/gif"), std::string::npos);
    EXPECT_EQ(decode_image({}).error().code, ErrorCode::unsupported);

    std::vector<std::byte> cut = test::encode_png(gallery::make_cover(16, 16));
    cut.resize(cut.size() / 2);
    auto damaged = decode_image(cut);
    ASSERT_FALSE(damaged.ok());
    EXPECT_EQ(damaged.error().code, ErrorCode::parse);

    std::vector<std::byte> header = test::encode_jpeg(gallery::make_cover(8, 8));
    header.resize(3);
    EXPECT_EQ(decode_image(header).error().code, ErrorCode::parse);

    DecodeLimits small;
    small.max_side = 32;
    auto big = decode_image(test::encode_png(gallery::make_cover(40, 8)), {}, small);
    ASSERT_FALSE(big.ok());
    EXPECT_EQ(big.error().code, ErrorCode::invalid_argument);
    small.max_side = 100;
    small.max_pixels = 100;
    EXPECT_EQ(decode_image(test::encode_png(gallery::make_cover(20, 20)), {}, small).error().code,
              ErrorCode::invalid_argument);
}

/// Checks that many threads can decode at the same time. The TSan build checks for data races.
TEST(DecodeImage, ManyThreads) {
    const std::vector<std::byte> jpeg = test::encode_jpeg(gallery::make_cover(96, 96));
    const std::vector<std::byte> png = test::encode_png(gallery::make_cover(50, 30));
    std::vector<std::thread> threads;
    std::vector<int> good(8, 0);
    for (usize t = 0; t < good.size(); ++t) {
        /// Decodes the two images some times, and counts the good results.
        threads.emplace_back([&, t] {
            for (int i = 0; i < 10; ++i) {
                good[t] += decode_image(jpeg).ok() && decode_image(png).ok() ? 1 : 0;
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    for (int g : good) {
        EXPECT_EQ(g, 10);
    }
}

/// Checks that a smaller image is the average of the source area.
TEST(ScaleImage, AveragesWhenSmaller) {
    Image img;
    img.width = 4;
    img.height = 2;
    img.pixels.assign(8, Color{0, 0, 0, 255});
    img.pixels[1] = img.pixels[5] = Color{200, 100, 40, 255};  // Column 1 of 4.
    const Image half = scale_image(img, 2, 1);
    ASSERT_EQ(half.width, 2);
    ASSERT_EQ(half.height, 1);
    EXPECT_EQ(half.at(0, 0), (Color{100, 50, 20, 255}));
    EXPECT_EQ(half.at(1, 0), (Color{0, 0, 0, 255}));
}

/// Checks that the fast path for opaque images, which halves the image first, gives nearly the colors of the full
/// area mean. One pixel with alpha 254 makes the scaler use the full area mean. Only pixels on sharp edges can differ
/// more, because the halved image moves an edge by up to one source pixel.
TEST(ScaleImage, FastPathMatchesTheAreaMean) {
    const Image fast_source = gallery::make_cover(333, 301);
    Image exact_source = fast_source;
    exact_source.pixels.back().a = 254;
    const Image fast = scale_image(fast_source, 70, 50, ImageSampling::smooth, {10, 5, 300, 290});
    Image exact = scale_image(exact_source, 70, 50, ImageSampling::smooth, {10, 5, 300, 290});
    exact.pixels.back().a = 255;
    const ImageDiff d = compare_images(fast, exact, 8);
    EXPECT_LT(d.over_fraction, 0.1);
    EXPECT_LT(d.max_channel_delta, 64);

    // With no sharp edges, the two are nearly the same everywhere.
    Image ramp;
    ramp.width = 333;
    ramp.height = 301;
    for (int y = 0; y < ramp.height; ++y) {
        for (int x = 0; x < ramp.width; ++x) {
            ramp.pixels.push_back(
                {static_cast<u8>(x * 255 / 332), static_cast<u8>(y * 255 / 300), static_cast<u8>((x + y) / 3), 255});
        }
    }
    Image ramp_exact = ramp;
    ramp_exact.pixels.back().a = 254;
    const Image ramp_fast = scale_image(ramp, 70, 50, ImageSampling::smooth, {10, 5, 300, 290});
    Image ramp_slow = scale_image(ramp_exact, 70, 50, ImageSampling::smooth, {10, 5, 300, 290});
    ramp_slow.pixels.back().a = 255;
    EXPECT_LE(compare_images(ramp_fast, ramp_slow, 0).max_channel_delta, 2);
}

/// Checks that transparent pixels do not darken the average: the scaler works on premultiplied colors.
TEST(ScaleImage, Premultiplied) {
    Image img;
    img.width = 2;
    img.height = 1;
    img.pixels = {{255, 255, 255, 255}, {0, 0, 0, 0}};
    const Image one = scale_image(img, 1, 1);
    EXPECT_EQ(one.at(0, 0), (Color{255, 255, 255, 128}));
}

/// Checks that a larger image blends between pixels, and nearest does not.
TEST(ScaleImage, LargerAndNearest) {
    Image img;
    img.width = 2;
    img.height = 1;
    img.pixels = {{0, 0, 0, 255}, {200, 200, 200, 255}};
    const Image smooth = scale_image(img, 4, 1);
    EXPECT_EQ(smooth.at(0, 0).r, 0);
    EXPECT_EQ(smooth.at(1, 0).r, 50);
    EXPECT_EQ(smooth.at(2, 0).r, 150);
    EXPECT_EQ(smooth.at(3, 0).r, 200);
    const Image near = scale_image(img, 4, 1, ImageSampling::nearest);
    EXPECT_EQ(near.at(1, 0).r, 0);
    EXPECT_EQ(near.at(2, 0).r, 200);
}

/// Checks that an area picks a part of the image, and that bad sizes give an empty image.
TEST(ScaleImage, AreaAndBadSizes) {
    const Image cover = gallery::make_cover(10, 10);
    const Image part = scale_image(cover, 2, 2, ImageSampling::nearest, {4, 6, 2, 2});
    EXPECT_EQ(part.at(0, 0), cover.at(4, 6));
    EXPECT_EQ(part.at(1, 1), cover.at(5, 7));
    EXPECT_EQ(scale_image(cover, 0, 5).width, 0);
    EXPECT_EQ(scale_image(Image{}, 5, 5).width, 0);
}

/// Checks that draw_image fills the destination with the image, at 100% and 200%.
TEST(DrawImage, FillsTheDestination) {
    auto img = std::make_shared<const Image>(gallery::make_cover(16, 16));
    for (f32 scale : {1.0f, 2.0f}) {
        SoftwareSurface s({40, 40}, scale);
        Painter& p = s.begin();
        p.fill_rect({0, 0, 40, 40}, Color::hex(0x000000));
        p.draw_image(img, {10, 10, 16, 16}, {.sampling = ImageSampling::nearest});
        s.end();
        const Image out = s.to_image();
        /// Gives the output pixel at a logical position.
        const auto at = [&](f32 x, f32 y) { return out.at(static_cast<int>(x * scale), static_cast<int>(y * scale)); };
        EXPECT_EQ(at(5, 5), Color::hex(0x000000));
        EXPECT_EQ(at(10, 10), img->at(0, 0));
        EXPECT_EQ(at(25, 25), img->at(15, 15));
        EXPECT_EQ(at(17, 10), img->at(7, 0));
        EXPECT_EQ(at(27, 27), Color::hex(0x000000));
    }
}

/// Checks that round corners make the corner pixels show the background.
TEST(DrawImage, RoundCorners) {
    Image white;
    white.width = 20;
    white.height = 20;
    white.pixels.assign(400, Color{255, 255, 255, 255});
    auto img = std::make_shared<const Image>(std::move(white));
    SoftwareSurface s({20, 20});
    Painter& p = s.begin();
    p.fill_rect({0, 0, 20, 20}, Color::hex(0x000000));
    p.draw_image(img, {0, 0, 20, 20}, {.radius = 6});
    s.end();
    const Image out = s.to_image();
    EXPECT_EQ(out.at(0, 0), Color::hex(0x000000));
    EXPECT_EQ(out.at(19, 19), Color::hex(0x000000));
    EXPECT_EQ(out.at(10, 0), Color::hex(0xFFFFFF));
    EXPECT_EQ(out.at(0, 10), Color::hex(0xFFFFFF));
    EXPECT_EQ(out.at(10, 10), Color::hex(0xFFFFFF));
}

/// Checks that the painter scales an image once and uses the cached pixels on the next frames, and that a new size
/// or a new image scales again.
TEST(DrawImage, CacheScalesOnce) {
    detail::ImageCache& cache = detail::ImageCache::for_this_thread();
    cache.clear();
    auto img = std::make_shared<const Image>(gallery::make_cover(100, 100));
    SoftwareSurface s({60, 60});
    const usize start = cache.scale_count();
    for (int frame = 0; frame < 5; ++frame) {
        Painter& p = s.begin();
        p.draw_image(img, {0, 0, 50, 50});
        s.end();
    }
    EXPECT_EQ(cache.scale_count() - start, 1u);
    EXPECT_EQ(cache.size(), 1u);
    {
        Painter& p = s.begin();
        p.draw_image(img, {0, 0, 40, 40});
        s.end();
    }
    EXPECT_EQ(cache.scale_count() - start, 2u);

    // A freed image goes out of the cache once no recent frame uses it.
    img.reset();
    for (int frame = 0; frame < 4; ++frame) {
        s.begin();
        s.end();
    }
    EXPECT_EQ(cache.size(), 0u);
    EXPECT_EQ(cache.bytes(), 0u);
}

/// Checks that an opaque image at its own size keeps each pixel and is not scaled, and that an image with see-through
/// pixels gives the same result as before.
TEST(DrawImage, CopiesAnOpaqueImageAtItsSize) {
    detail::ImageCache& cache = detail::ImageCache::for_this_thread();
    cache.clear();
    Image source;
    source.width = 40;
    source.height = 30;
    for (int i = 0; i < 40 * 30; ++i) {
        source.pixels.push_back({static_cast<u8>(i), static_cast<u8>(i * 3), static_cast<u8>(i * 7), 255});
    }
    /// Draws an image on a surface of its size and gives the pixels.
    const auto drawn = [](const Image& image) {
        SoftwareSurface s({40, 30});
        s.begin().draw_image(std::make_shared<const Image>(image), {0, 0, 40, 30});
        s.end();
        return s.to_image();
    };
    const usize start = cache.scale_count();
    EXPECT_EQ(drawn(source).pixels, source.pixels);
    EXPECT_EQ(cache.scale_count(), start);

    source.pixels[5].a = 0;
    const Image clear = drawn(source);
    EXPECT_EQ(cache.scale_count(), start + 1);
    EXPECT_EQ(clear.pixels[5].a, 0);
    EXPECT_EQ(clear.pixels[6], source.pixels[6]);
}

/// Does not free the image: the test owns it.
void no_delete(const Image*) {}

/// Checks that a new image at the address of a freed one does not get the old pixels.
TEST(DrawImage, NewImageAtTheSameAddress) {
    detail::ImageCache::for_this_thread().clear();
    Image red;
    red.width = red.height = 4;
    red.pixels.assign(16, Color{255, 0, 0, 255});
    Image blue = red;
    blue.pixels.assign(16, Color{0, 0, 255, 255});
    // Reuse one allocation: a shared_ptr with a no-op deleter over a fixed Image gives the same address twice.
    Image slot = red;
    SoftwareSurface s({4, 4});
    {
        std::shared_ptr<const Image> first(&slot, no_delete);
        s.begin().draw_image(first, {0, 0, 4, 4});
        s.end();
        EXPECT_EQ(s.to_image().at(1, 1), (Color{255, 0, 0, 255}));
    }
    slot = blue;
    std::shared_ptr<const Image> second(&slot, no_delete);
    s.begin().draw_image(second, {0, 0, 4, 4});
    s.end();
    EXPECT_EQ(s.to_image().at(1, 1), (Color{0, 0, 255, 255}));
}

}  // namespace
}  // namespace dc::ui
