// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/ndi/convert.hpp>

#include <gtest/gtest.h>

#include <bit>
#include <cstdint>
#include <vector>

namespace {

using dc::ndi::AudioFrame;
using dc::ndi::PixelFormat;
using dc::ndi::VideoFrame;

/// Makes a frame over bytes with a layout and a stride.
VideoFrame make_frame(const std::vector<std::uint8_t>& bytes, int width, int height, PixelFormat format, int stride) {
    VideoFrame frame;
    frame.width = width;
    frame.height = height;
    frame.format = format;
    frame.stride = stride;
    frame.data = bytes.data();
    return frame;
}

/// Deinterleave puts each channel in its own plane.
TEST(NdiConvert, DeinterleaveMakesPlanes) {
    const std::vector<float> in{1, 10, 2, 20, 3, 30};
    std::vector<float> planar;
    dc::ndi::deinterleave(in, 2, planar);
    EXPECT_EQ(planar, (std::vector<float>{1, 2, 3, 10, 20, 30}));
}

/// Deinterleave with no channels gives nothing.
TEST(NdiConvert, DeinterleaveWithNoChannelsIsEmpty) {
    std::vector<float> planar{5};
    dc::ndi::deinterleave(std::vector<float>{1, 2}, 0, planar);
    EXPECT_TRUE(planar.empty());
}

/// Interleave reads planes with a stride that is longer than the samples.
TEST(NdiConvert, InterleaveUsesTheStride) {
    const std::vector<float> planes{1, 2, 3, 0, 10, 20, 30, 0};
    AudioFrame frame;
    frame.channels = 2;
    frame.samples = 3;
    frame.planar = planes.data();
    frame.channel_stride = 4;
    std::vector<float> out;
    dc::ndi::interleave(frame, out);
    EXPECT_EQ(out, (std::vector<float>{1, 10, 2, 20, 3, 30}));
}

/// Interleave and deinterleave give the original samples.
TEST(NdiConvert, RoundTrip) {
    std::vector<float> in(6 * 128);
    for (std::size_t i = 0; i < in.size(); ++i) {
        in[i] = static_cast<float>(i);
    }
    std::vector<float> planar;
    dc::ndi::deinterleave(in, 6, planar);
    AudioFrame frame;
    frame.channels = 6;
    frame.samples = 128;
    frame.planar = planar.data();
    std::vector<float> out;
    dc::ndi::interleave(frame, out);
    EXPECT_EQ(out, in);
}

/// BGRA bytes become 0xAARRGGBB values, and the stride skips the padding.
TEST(NdiConvert, BgraToArgb) {
    const std::vector<std::uint8_t> bytes{0x11, 0x22, 0x33, 0x44, 0, 0, 0, 0,
                                          0x55, 0x66, 0x77, 0x88, 0, 0, 0, 0};
    std::vector<std::uint32_t> argb;
    ASSERT_TRUE(dc::ndi::to_argb(make_frame(bytes, 1, 2, PixelFormat::bgra, 8), argb));
    EXPECT_EQ(argb, (std::vector<std::uint32_t>{0x44332211u, 0x88776655u}));
}

/// BGRX gives opaque pixels.
TEST(NdiConvert, BgrxIsOpaque) {
    const std::vector<std::uint8_t> bytes{0x11, 0x22, 0x33, 0x00};
    std::vector<std::uint32_t> argb;
    ASSERT_TRUE(dc::ndi::to_argb(make_frame(bytes, 1, 1, PixelFormat::bgrx, 0), argb));
    EXPECT_EQ(argb[0], 0xFF332211u);
}

/// RGBA swaps red and blue.
TEST(NdiConvert, RgbaToArgb) {
    const std::vector<std::uint8_t> bytes{0x11, 0x22, 0x33, 0x44};
    std::vector<std::uint32_t> argb;
    ASSERT_TRUE(dc::ndi::to_argb(make_frame(bytes, 1, 1, PixelFormat::rgba, 4), argb));
    EXPECT_EQ(argb[0], 0x44112233u);
}

/// UYVY white, black and gray come out as the same RGB values.
TEST(NdiConvert, UyvyGivesGrays) {
    // Two pixel pairs: white then black, and gray then gray.
    const std::vector<std::uint8_t> bytes{128, 235, 128, 16, 128, 126, 128, 126};
    std::vector<std::uint32_t> argb;
    ASSERT_TRUE(dc::ndi::to_argb(make_frame(bytes, 4, 1, PixelFormat::uyvy, 8), argb));
    ASSERT_EQ(argb.size(), 4u);
    EXPECT_EQ(argb[0], 0xFFFFFFFFu);
    EXPECT_EQ(argb[1], 0xFF000000u);
    EXPECT_EQ(argb[2], 0xFF808080u);
    EXPECT_EQ(argb[3], 0xFF808080u);
}

/// UYVY red is close to pure red.
TEST(NdiConvert, UyvyRed) {
    // BT.709 limited range red: Y 63, U 102, V 240.
    const std::vector<std::uint8_t> bytes{102, 63, 240, 63};
    std::vector<std::uint32_t> argb;
    ASSERT_TRUE(dc::ndi::to_argb(make_frame(bytes, 2, 1, PixelFormat::uyvy, 4), argb));
    const std::uint32_t p = argb[0];
    EXPECT_GE((p >> 16) & 0xFF, 250u);
    EXPECT_LE((p >> 8) & 0xFF, 5u);
    EXPECT_LE(p & 0xFF, 5u);
}

/// UYVA reads the alpha plane after the UYVY plane.
TEST(NdiConvert, UyvaReadsAlpha) {
    const std::vector<std::uint8_t> bytes{128, 235, 128, 235, 0x40, 0x80};
    std::vector<std::uint32_t> argb;
    ASSERT_TRUE(dc::ndi::to_argb(make_frame(bytes, 2, 1, PixelFormat::uyva, 4), argb));
    EXPECT_EQ(argb[0] >> 24, 0x40u);
    EXPECT_EQ(argb[1] >> 24, 0x80u);
}

/// An unknown layout or an empty frame gives false.
TEST(NdiConvert, UnknownLayoutFails) {
    const std::vector<std::uint8_t> bytes(16);
    std::vector<std::uint32_t> argb{1};
    EXPECT_FALSE(dc::ndi::to_argb(make_frame(bytes, 2, 2, PixelFormat::other, 8), argb));
    EXPECT_TRUE(argb.empty());
    EXPECT_FALSE(dc::ndi::to_argb(VideoFrame{}, argb));
}

/// frame_from_argb gives BGRA bytes for 0xAARRGGBB pixels.
TEST(NdiConvert, FrameFromArgb) {
    const std::vector<std::uint32_t> argb{0x44332211u, 0x88776655u};
    std::vector<std::uint8_t> scratch;
    const VideoFrame frame = dc::ndi::frame_from_argb(argb, 2, 1, scratch);
    ASSERT_NE(frame.data, nullptr);
    EXPECT_EQ(frame.format, PixelFormat::bgra);
    EXPECT_EQ(frame.stride, 8);
    EXPECT_EQ(frame.data[0], 0x11);
    EXPECT_EQ(frame.data[3], 0x44);
    EXPECT_EQ(frame.data[4], 0x55);
    if constexpr (std::endian::native == std::endian::little) {
        EXPECT_EQ(static_cast<const void*>(frame.data), static_cast<const void*>(argb.data()));
    }
    std::vector<std::uint32_t> back;
    ASSERT_TRUE(dc::ndi::to_argb(frame, back));
    EXPECT_EQ(back, argb);
}

/// frame_from_argb gives an empty frame when the pixels are too few.
TEST(NdiConvert, FrameFromArgbChecksTheSize) {
    const std::vector<std::uint32_t> argb(3);
    std::vector<std::uint8_t> scratch;
    const VideoFrame frame = dc::ndi::frame_from_argb(argb, 2, 2, scratch);
    EXPECT_EQ(frame.data, nullptr);
    EXPECT_EQ(frame.width, 0);
}

}  // namespace
