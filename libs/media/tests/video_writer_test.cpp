// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/video_reader.hpp>
#include <deckcast/media/video_writer.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <vector>

#include "media_test_util.hpp"

namespace dc::media {
namespace {

/// Makes a picture with one colour. The brightness tells the number of the frame.
VideoPicture picture_of(u32 frame) {
    VideoPicture picture;
    picture.resize(320, 240);
    std::fill(picture.y.begin(), picture.y.end(), static_cast<u16>(200 + 40 * frame));
    std::fill(picture.cb.begin(), picture.cb.end(), u16{512});
    std::fill(picture.cr.begin(), picture.cr.end(), u16{512});
    return picture;
}

/// Tests both kinds: the pictures, their shape, and the first of two sound tracks.
TEST(VideoWriter, WritesPicturesAndSound) {
    for (const auto kind : {VideoFileKind::ffv1, VideoFileKind::prores}) {
        const test::TempFile file(file_extension(kind));
        VideoWriterOptions options;
        options.kind = kind;
        options.width = 320;
        options.height = 240;
        options.rate_num = 30000;
        options.rate_den = 1001;
        options.pixel_aspect = 6.0 / 7.0;
        options.top_field_first = false;
        options.lines_525 = true;
        options.threads = 1;
        options.sound = {{44100, 2, 16, "One"}, {48000, 1, 24, "Two"}};
        auto writer = VideoWriter::create(file.path(), options);
        ASSERT_TRUE(writer.ok()) << writer.error().message;
        std::vector<f32> stereo(1470 * 2, 0.25F);
        const std::vector<f32> mono(1601, -0.5F);
        for (u32 i = 0; i < 8; ++i) {
            ASSERT_TRUE(writer.value()->write_picture(picture_of(i)).ok());
            ASSERT_TRUE(writer.value()->write_sound(0, stereo).ok());
            ASSERT_TRUE(writer.value()->write_sound(1, mono).ok());
        }
        EXPECT_FALSE(writer.value()->write_sound(2, mono).ok());
        ASSERT_TRUE(writer.value()->finish().ok());
        EXPECT_FALSE(writer.value()->write_picture(picture_of(0)).ok());

        VideoReaderOptions read;
        read.threads = 1;
        auto reader = VideoReader::open(file.path(), read);
        ASSERT_TRUE(reader.ok()) << reader.error().message;
        EXPECT_NEAR(reader.value()->info().frame_rate, 29.97, 0.01);
        EXPECT_NEAR(reader.value()->info().display_aspect, 320.0 * 6 / 7 / 240, 0.01);
        std::vector<u8> rgba(320 * 240 * 4);
        for (u32 i = 0; i < 8; ++i) {
            auto frame = reader.value()->read();
            ASSERT_TRUE(frame.ok() && frame.value()) << i;
            EXPECT_NEAR(frame.value().display_aspect(), 320.0 * 6 / 7 / 240, 0.01);
            ASSERT_TRUE(VideoScaler().scale(frame.value(), {rgba, 320 * 4, 320, 240}).ok());
            EXPECT_NEAR(rgba[4 * 40000], (200 + 40 * i - 64) * 255.0 / 876, 3);
        }
        EXPECT_FALSE(reader.value()->read().value());
        auto sound = decode_file(file.path());
        ASSERT_TRUE(sound.ok()) << sound.error().message;
        EXPECT_EQ(sound.value().sample_rate, 44100U);
        ASSERT_EQ(sound.value().frames(), 8U * 1470);
        EXPECT_NEAR(sound.value().samples[5000], 0.25F, 1e-4F);
    }
}

/// Tests the settings that are not valid and a picture with another size.
TEST(VideoWriter, RejectsBadSettings) {
    const test::TempFile file(".mkv");
    VideoWriterOptions options;
    options.width = 321;
    EXPECT_EQ(VideoWriter::create(file.path(), options).error().code, ErrorCode::invalid_argument);
    options.width = 640;
    options.sound = {{48000, 2, 20, ""}};
    EXPECT_EQ(VideoWriter::create(file.path(), options).error().code, ErrorCode::invalid_argument);
    options.sound.clear();
    auto writer = VideoWriter::create(file.path(), options);
    ASSERT_TRUE(writer.ok());
    EXPECT_EQ(writer.value()->write_picture(picture_of(0)).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::media
