// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/media/dvd_video.hpp>
#include <deckcast/media/video_reader.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include "media_test_util.hpp"

namespace dc::media {
namespace {

/// The number of frames in the test video.
constexpr u32 kFrames = 60;

/// Gives the grey level of the left half of a test frame. Each frame is a little brighter than the frame before it.
u8 grey_of(u32 frame) {
    return static_cast<u8>(20 + frame * 3);
}

/// The colour of the right half of all test frames.
constexpr std::array<u8, 3> kOrange{200, 100, 30};

/// A PAL video (25 frames a second). The grey level of the left half tells the number of the frame.
class VideoReaderTest : public ::testing::Test {
protected:
    /// Writes the video.
    void SetUp() override {
        auto writer = DvdStreamWriter::create(file_.path(), {TvSystem::pal, false, 6000, 192});
        ASSERT_TRUE(writer.ok()) << writer.error().message;
        const std::vector<f32> silence(1920 * 2, 0.0F);
        for (u32 i = 0; i < kFrames; ++i) {
            RgbFrame frame{720, 576, std::vector<u8>(720 * 576 * 3, grey_of(i))};
            for (usize p = 0; p < frame.pixels.size() / 3; ++p) {
                if (p % 720 >= 360) {
                    std::copy(kOrange.begin(), kOrange.end(), frame.pixels.begin() + static_cast<ssize>(p) * 3);
                }
            }
            ASSERT_TRUE(writer.value()->write_frame(frame).ok());
            ASSERT_TRUE(writer.value()->write_audio(silence).ok());
        }
        ASSERT_TRUE(writer.value()->finish().ok());
    }

    /// Opens the video with one decoder thread: TSan does not see the locks in FFmpeg, so it reports its threads.
    std::unique_ptr<VideoReader> open(VideoReaderOptions options = {}) {
        options.threads = 1;
        auto reader = VideoReader::open(file_.path(), options);
        EXPECT_TRUE(reader.ok()) << reader.error().message;
        return reader.ok() ? std::move(reader).value() : nullptr;
    }

    test::TempFile file_{"video_reader.mpg"};
};

/// Gives the colour of the middle of the left half or the right half of a frame.
std::vector<u8> middle(const VideoFrame& frame, bool right) {
    VideoScaler scaler;
    std::vector<u8> pixels(16 * 12 * 4);
    EXPECT_TRUE(scaler.scale(frame, {pixels, 16 * 4, 16, 12}).ok());
    const ssize at = (6 * 16 + (right ? 12 : 4)) * 4;
    return {pixels.begin() + at, pixels.begin() + at + 4};
}

/// Reads all the frames of a file in order, then gives an empty frame.
TEST_F(VideoReaderTest, ReadsAllFramesInOrder) {
    const auto reader = open();
    ASSERT_NE(reader, nullptr);
    EXPECT_EQ(reader->info().codec, "mpeg2video");
    EXPECT_EQ(reader->info().width, 720U);
    EXPECT_NEAR(reader->info().frame_rate, 25.0, 0.01);
    EXPECT_NEAR(reader->info().display_aspect, 4.0 / 3.0, 0.03);
    EXPECT_NEAR(reader->info().duration, kFrames / 25.0, 0.1);
    for (u32 i = 0; i < kFrames; ++i) {
        const auto frame = reader->read();
        ASSERT_TRUE(frame.ok()) << frame.error().message;
        ASSERT_TRUE(frame.value()) << "frame " << i;
        EXPECT_NEAR(frame.value().time(), i / 25.0, 0.001);
        EXPECT_NEAR(frame.value().duration(), 1 / 25.0, 0.001);
    }
    const auto end = reader->read();
    ASSERT_TRUE(end.ok());
    EXPECT_FALSE(end.value());
}

/// A seek gives the frame that shows at the time, also when that frame is not a key frame, and also after the end.
TEST_F(VideoReaderTest, SeeksToTheExactFrame) {
    const auto reader = open();
    ASSERT_NE(reader, nullptr);
    while (reader->read().value()) {
    }
    for (const u32 target : {37U, 5U, 0U}) {
        ASSERT_TRUE(reader->seek(target / 25.0 + 0.01).ok());
        const auto frame = reader->read();
        ASSERT_TRUE(frame.ok() && frame.value());
        EXPECT_NEAR(frame.value().time(), target / 25.0, 0.001);
        EXPECT_NEAR(middle(frame.value(), false)[0], grey_of(target), 4);
    }
}

/// A looping reader starts again at the end, and its times continue to go up by one frame.
TEST_F(VideoReaderTest, LoopsWithContinuousTimes) {
    VideoReaderOptions options;
    options.looping = true;
    const auto reader = open(options);
    ASSERT_NE(reader, nullptr);
    for (u32 i = 0; i < kFrames * 2 + 3; ++i) {
        const auto frame = reader->read();
        ASSERT_TRUE(frame.ok() && frame.value());
        EXPECT_NEAR(frame.value().time(), i / 25.0, 0.002) << "frame " << i;
    }
}

/// The planes have the pixels of the frame: the grey level is in Y, and grey has no colour in U and V.
TEST_F(VideoReaderTest, GivesThePlanes) {
    EXPECT_FALSE(VideoFrame{}.planes());
    const auto reader = open();
    ASSERT_NE(reader, nullptr);
    const auto frame = reader->read();
    ASSERT_TRUE(frame.ok());
    const auto planes = frame.value().planes();
    ASSERT_TRUE(planes);
    EXPECT_EQ(planes->width, 720U);
    EXPECT_EQ(planes->height, 576U);
    EXPECT_EQ(planes->matrix, VideoMatrix::bt601);
    EXPECT_FALSE(planes->full_range);
    // The range 0 to 255 becomes 16 to 235 in the Y plane.
    EXPECT_NEAR(planes->data[0][100 * planes->stride[0] + 100], 16 + grey_of(0) * 219 / 255, 3);
    EXPECT_NEAR(planes->data[1][50 * planes->stride[1] + 50], 128, 3);
    EXPECT_NEAR(planes->data[2][50 * planes->stride[2] + 50], 128, 3);
}

/// A computer with no hardware decoder uses the processor, and gives the same frames.
TEST_F(VideoReaderTest, WorksWithoutTheHardware) {
    if (std::filesystem::exists("/dev/video10")) {
        GTEST_SKIP() << "This computer has a video decoder";
    }
    VideoReaderOptions options;
    options.hardware = true;
    const auto reader = open(options);
    ASSERT_NE(reader, nullptr);
    EXPECT_EQ(reader->info().decoder, "mpeg2video");
    const auto frame = reader->read();
    ASSERT_TRUE(frame.ok() && frame.value());
    EXPECT_NEAR(frame.value().time(), 0.0, 0.001);
}

/// The scaler keeps the colours, sets the alpha and does not write outside a target with a long stride.
TEST_F(VideoReaderTest, ScalesToRgba) {
    const auto reader = open();
    ASSERT_NE(reader, nullptr);
    ASSERT_TRUE(reader->seek(50 / 25.0).ok());
    const VideoFrame frame = reader->read().value();
    const auto color = middle(frame, true);
    for (usize i = 0; i < kOrange.size(); ++i) {
        EXPECT_NEAR(color[i], kOrange[i], 5) << i;
    }
    EXPECT_EQ(color[3], 255);

    constexpr usize stride = 100 * 4;
    std::vector<u8> wide(stride * 40, 7);
    VideoScaler scaler;
    ASSERT_TRUE(scaler.scale(frame, {wide, stride, 64, 40}).ok());
    EXPECT_NEAR(wide[0], grey_of(50), 4);
    for (usize y = 0; y < 40; ++y) {
        for (usize x = 64 * 4; x < stride; ++x) {
            ASSERT_EQ(wide[y * stride + x], 7) << x << ", " << y;
        }
    }
    EXPECT_EQ(scaler.scale(VideoFrame{}, {wide, stride, 64, 40}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(scaler.scale(frame, {wide, stride, 64, 41}).error().code, ErrorCode::invalid_argument);
}

/// Missing files and files with no video give errors.
TEST_F(VideoReaderTest, RefusesBadInputs) {
    EXPECT_EQ(VideoReader::open(test::temp_file("no-such-video.mpg")).error().code, ErrorCode::not_found);
    EXPECT_FALSE(VideoReader::open_url("no-such-protocol://x").ok());
}

/// A stream with no data stops at the time limit, and at once when the caller cancels.
TEST(VideoReaderStream, StopsWhenNoDataComes) {
    VideoReaderOptions options;
    options.live = true;
    options.timeout = std::chrono::milliseconds{300};
    const auto start = std::chrono::steady_clock::now();
    const auto silent = VideoReader::open_url("udp://127.0.0.1:47811", options);
    ASSERT_FALSE(silent.ok());
    EXPECT_EQ(silent.error().code, ErrorCode::io) << silent.error().message;
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds{4});

    std::atomic<bool> cancel{true};
    options.cancel = &cancel;
    options.timeout = std::chrono::seconds{30};
    EXPECT_EQ(VideoReader::open_url("udp://127.0.0.1:47811", options).error().code, ErrorCode::conflict);
}

/// A network stream closes also when the stop comes just after the start. FFmpeg receives UDP on a thread of its own,
/// and the end of that thread is a race, so the test does it many times.
TEST(VideoReaderStream, ClosesWhenItStopsAtOnce) {
    VideoReaderOptions options;
    options.live = true;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 200; ++i) {
        options.timeout = std::chrono::milliseconds{i % 10 == 0 ? 1 : 0};
        EXPECT_FALSE(VideoReader::open_url("udp://127.0.0.1:47812", options).ok());
    }
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds{30});
}

}  // namespace
}  // namespace dc::media
