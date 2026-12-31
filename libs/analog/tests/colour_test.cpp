// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/colour.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <memory>

#include "analog_test_util.hpp"

namespace dc::analog {
namespace {

using namespace test;

/// The colours of the bars: 75 % colour bars.
constexpr std::array<std::array<f64, 3>, 8> kBars = {{{0.75, 0.75, 0.75},
                                                      {0.75, 0.75, 0.0},
                                                      {0.0, 0.75, 0.75},
                                                      {0.0, 0.75, 0.0},
                                                      {0.75, 0.0, 0.75},
                                                      {0.75, 0.0, 0.0},
                                                      {0.0, 0.0, 0.75},
                                                      {0.0, 0.0, 0.0}}};

/// Makes a picture of eight colour bars for a shape.
Picture bars(const Shape& shape) {
    return [shape](u32, f64 x) {
        const auto bar = static_cast<usize>((x - shape.active_start) * 8 / (shape.active_end - shape.active_start));
        const auto& rgb = kBars[std::min<usize>(bar, 7)];
        return from_rgb(rgb[0], rgb[1], rgb[2]);
    };
}

/// Reads and decodes frame 1 of a set.
/// @param rgba  Gets the picture.
ColourReport decode(const std::filesystem::path& file, std::vector<u8>& rgba, const ColourOptions& options = {},
                    media::VideoPicture* picture = nullptr) {
    auto capture = open_capture(file);
    EXPECT_TRUE(capture.ok()) << capture.error().message;
    CompositeFrame frame;
    EXPECT_TRUE(capture.value()->read(1, frame).ok());
    ColourDecoder decoder(capture.value()->info(), options);
    media::VideoPicture out;
    const ColourReport report = decoder.decode(frame, out);
    to_rgba(out, rgba);
    if (picture != nullptr) {
        *picture = out;
    }
    return report;
}

/// Checks the middle of each bar in some rows.
void expect_bars(const std::vector<u8>& rgba, const char* what) {
    const usize height = rgba.size() / 4 / 760 == 480 ? 480 : 576;
    const usize width = rgba.size() / 4 / height;
    for (const usize y : {usize{1}, usize{100}, usize{101}, height - 2}) {
        for (usize bar = 0; bar < 8; ++bar) {
            const u8* pixel = rgba.data() + 4 * (y * width + width * (2 * bar + 1) / 16);
            for (usize i = 0; i < 3; ++i) {
                EXPECT_NEAR(pixel[i], kBars[bar][i] * 255, 5)
                    << what << " row " << y << " bar " << bar << " part " << i;
            }
        }
    }
}

/// Tests the colours of composite video and of tapes for each system.
TEST(ColourDecoder, ColourBars) {
    for (const Shape& shape : {kNtsc, kPal, kPalM}) {
        for (const bool tape : {false, true}) {
            const ScratchFolder folder;
            TbcSetOptions options;
            options.shape = shape;
            options.tape = tape;
            std::vector<u8> rgba;
            const auto report = decode(write_tbc_set(folder, "bars", options, bars(shape)), rgba);
            const std::string what = std::string(to_string(shape.system)) + (tape ? " tape" : " disc");
            EXPECT_TRUE(report.colour) << what;
            EXPECT_NEAR(report.burst_level, traits_of(shape.system).burst_level, 0.01) << what;
            EXPECT_GT(report.burst_steadiness, 0.98) << what;
            expect_bars(rgba, what.c_str());
        }
    }
}

/// Tests the CVBS file format, where the rows of a PAL frame start at different places.
TEST(ColourDecoder, CvbsColourBars) {
    for (const bool pal : {false, true}) {
        const ScratchFolder folder;
        std::vector<u8> rgba;
        const auto report = decode(write_cvbs_set(folder, "bars", pal, 2, {}, bars(pal ? kPal : kNtsc)), rgba);
        EXPECT_TRUE(report.colour);
        expect_bars(rgba, pal ? "PAL" : "NTSC");
    }
}

/// Tests that the comb filter keeps luma detail near the subcarrier and gives it no colour.
TEST(ColourDecoder, KeepsLumaDetail) {
    for (const Shape& shape : {kNtsc, kPal}) {
        const ScratchFolder folder;
        TbcSetOptions options;
        options.shape = shape;
        // Vertical stripes at a frequency near the subcarrier.
        const auto stripes = [](u32, f64 x) { return Yuv{0.5 + 0.3 * std::sin(x * 1.45), 0.0, 0.0}; };
        std::vector<u8> rgba;
        media::VideoPicture picture;
        decode(write_tbc_set(folder, "stripes", options, stripes), rgba, {}, &picture);
        u16 low = 1023;
        u16 high = 0;
        for (usize x = 100; x < 600; ++x) {
            const usize at = usize{200} * picture.width + x;
            low = std::min(low, picture.y[at]);
            high = std::max(high, picture.y[at]);
            const usize half = usize{200} * (picture.width / 2) + x / 2;
            EXPECT_NEAR(picture.cb[half], 512, 12);
            EXPECT_NEAR(picture.cr[half], 512, 12);
        }
        EXPECT_GT(high - low, 0.55 * 876);
    }
}

/// Tests that a picture without a burst is grey and keeps its luma, and that the caller can turn the colour off.
TEST(ColourDecoder, GreyPicture) {
    const ScratchFolder folder;
    TbcSetOptions options;
    options.shape.burst_start = 20;  // The generator writes no signal here, so there is no burst to find.
    options.shape.burst_end = 21;
    auto file = write_tbc_set(folder, "grey", options, [](u32, f64) { return Yuv{0.5, 0.2, 0.0}; });
    std::vector<u8> rgba;
    EXPECT_FALSE(decode(file, rgba).colour);
    ColourOptions off;
    off.colour = false;
    media::VideoPicture picture;
    EXPECT_FALSE(decode(write_tbc_set(folder, "bars", {}, bars(kNtsc)), rgba, off, &picture).colour);
    EXPECT_EQ(picture.cb[1000], 512);
}

/// Tests that noise in place of a burst gives a grey picture.
TEST(ColourDecoder, NoiseIsNoBurst) {
    CaptureInfo info;
    info.system = VideoSystem::pal;
    info.sample_rate = 17734475.0;
    info.width = 1135;
    info.lines = 626;
    info.active_start = 185;
    info.active_end = 1107;
    info.burst_start = 98;
    info.burst_end = 138;
    CompositeFrame frame;
    frame.width = 1135;
    frame.rows = 626;
    frame.row_offset.assign(626, 0.0F);
    frame.row_phase.assign(626, 0.0);
    std::minstd_rand random(7);
    for (usize i = 0; i < usize{1135} * 626; ++i) {
        frame.signal.push_back(static_cast<f32>(random() % 1000) / 1000.0F);
    }
    media::VideoPicture picture;
    EXPECT_FALSE(ColourDecoder(info).decode(frame, picture).colour);
}

/// Tests the settings for the strength and the hue.
TEST(ColourDecoder, SaturationAndHue) {
    const ScratchFolder folder;
    const auto file = write_tbc_set(folder, "red", {}, [](u32, f64) { return from_rgb(0.5, 0.2, 0.2); });
    std::vector<u8> rgba;
    media::VideoPicture normal;
    media::VideoPicture strong;
    media::VideoPicture turned;
    ColourOptions options;
    decode(file, rgba, options, &normal);
    options.saturation = 2.0F;
    decode(file, rgba, options, &strong);
    options.saturation = 1.0F;
    options.hue = 180.0F;
    decode(file, rgba, options, &turned);
    const usize at = usize{200} * (normal.width / 2) + 100;
    EXPECT_NEAR(strong.cr[at] - 512, 2 * (normal.cr[at] - 512), 3);
    EXPECT_NEAR(turned.cr[at] - 512, -(normal.cr[at] - 512), 3);
}

/// Tests that a dropout gets the picture of the lines around it.
TEST(ColourDecoder, ConcealsDropouts) {
    const ScratchFolder folder;
    TbcSetOptions options;
    options.field_extra = R"(,"dropOuts":{"fieldLine":[101,102],"startx":[300,300],"endx":[400,400]})";
    const Picture picture = [](u32 row, f64 x) {
        const bool lost = row >= 200 && row < 204 && x >= 300 && x < 400;
        return Yuv{lost ? 1.0 : 0.3, 0.0, 0.0};
    };
    const auto file = write_tbc_set(folder, "lost", options, picture);
    std::vector<u8> rgba;
    media::VideoPicture out;
    decode(file, rgba, {}, &out);
    const usize at = usize{200 - 43} * out.width + (350 - 134);
    EXPECT_NEAR(out.y[at], 64 + 0.3 * 876, 8);
    ColourOptions keep;
    keep.conceal_dropouts = false;
    decode(file, rgba, keep, &out);
    EXPECT_NEAR(out.y[at], 940, 8);
}

}  // namespace
}  // namespace dc::analog
