// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <deckcast/ndi/convert.hpp>

namespace dc::ndi {

namespace {

/// Limits a value to 0 to 255.
std::uint32_t clamp_byte(int value) noexcept {
    return static_cast<std::uint32_t>(std::clamp(value, 0, 255));
}

/// Converts one BT.709 limited-range YUV pixel to 0xAARRGGBB.
std::uint32_t yuv_to_argb(int y, int u, int v, std::uint32_t alpha) noexcept {
    // Fixed point with 16 fraction bits. The factors are from BT.709 for limited range.
    const int c = (y - 16) * 76309;
    const int d = u - 128;
    const int e = v - 128;
    const int r = (c + 117489 * e + 32768) >> 16;
    const int g = (c - 13975 * d - 34925 * e + 32768) >> 16;
    const int b = (c + 138438 * d + 32768) >> 16;
    return (alpha << 24) | (clamp_byte(r) << 16) | (clamp_byte(g) << 8) | clamp_byte(b);
}

/// Reads four bytes as one pixel. The byte order is (b0, b1, b2, b3) in memory.
struct Bytes4 {
    std::uint8_t b0, b1, b2, b3;
};

/// Reads four bytes at p.
Bytes4 read4(const std::uint8_t* p) noexcept {
    return Bytes4{p[0], p[1], p[2], p[3]};
}

}  // namespace

/// Copies interleaved samples into planes.
void deinterleave(std::span<const float> interleaved, int channels, std::vector<float>& planar) {
    if (channels <= 0) {
        planar.clear();
        return;
    }
    const std::size_t ch = static_cast<std::size_t>(channels);
    const std::size_t frames = interleaved.size() / ch;
    planar.resize(frames * ch);
    for (std::size_t c = 0; c < ch; ++c) {
        float* plane = planar.data() + c * frames;
        for (std::size_t i = 0; i < frames; ++i) {
            plane[i] = interleaved[i * ch + c];
        }
    }
}

/// Copies planes into interleaved samples.
void interleave(const AudioFrame& frame, std::vector<float>& interleaved) {
    if (frame.planar == nullptr || frame.channels <= 0 || frame.samples <= 0) {
        interleaved.clear();
        return;
    }
    const std::size_t ch = static_cast<std::size_t>(frame.channels);
    const std::size_t frames = static_cast<std::size_t>(frame.samples);
    const std::size_t stride = frame.channel_stride > 0 ? static_cast<std::size_t>(frame.channel_stride) : frames;
    interleaved.resize(frames * ch);
    for (std::size_t c = 0; c < ch; ++c) {
        const float* plane = frame.planar + c * stride;
        for (std::size_t i = 0; i < frames; ++i) {
            interleaved[i * ch + c] = plane[i];
        }
    }
}

/// Converts a video frame into 0xAARRGGBB pixels.
bool to_argb(const VideoFrame& frame, std::vector<std::uint32_t>& argb) {
    argb.clear();
    if (frame.data == nullptr || frame.width <= 0 || frame.height <= 0) {
        return false;
    }
    const std::size_t width = static_cast<std::size_t>(frame.width);
    const std::size_t height = static_cast<std::size_t>(frame.height);
    switch (frame.format) {
        case PixelFormat::bgra:
        case PixelFormat::bgrx:
        case PixelFormat::rgba:
        case PixelFormat::rgbx: {
            const std::size_t stride = frame.stride > 0 ? static_cast<std::size_t>(frame.stride) : width * 4;
            const bool rgb_order = frame.format == PixelFormat::rgba || frame.format == PixelFormat::rgbx;
            const bool opaque = frame.format == PixelFormat::bgrx || frame.format == PixelFormat::rgbx;
            argb.resize(width * height);
            for (std::size_t y = 0; y < height; ++y) {
                const std::uint8_t* row = frame.data + y * stride;
                std::uint32_t* out = argb.data() + y * width;
                for (std::size_t x = 0; x < width; ++x) {
                    const Bytes4 p = read4(row + x * 4);
                    const std::uint32_t r = rgb_order ? p.b0 : p.b2;
                    const std::uint32_t b = rgb_order ? p.b2 : p.b0;
                    const std::uint32_t a = opaque ? 0xFFu : p.b3;
                    out[x] = (a << 24) | (r << 16) | (static_cast<std::uint32_t>(p.b1) << 8) | b;
                }
            }
            return true;
        }
        case PixelFormat::uyvy:
        case PixelFormat::uyva: {
            const std::size_t stride = frame.stride > 0 ? static_cast<std::size_t>(frame.stride) : width * 2;
            // UYVA has a plane of alpha bytes after the UYVY plane, with width bytes in each row.
            const std::uint8_t* alpha_plane =
                frame.format == PixelFormat::uyva ? frame.data + stride * height : nullptr;
            argb.resize(width * height);
            for (std::size_t y = 0; y < height; ++y) {
                const std::uint8_t* row = frame.data + y * stride;
                std::uint32_t* out = argb.data() + y * width;
                for (std::size_t x = 0; x < width; ++x) {
                    const std::uint8_t* pair = row + (x / 2) * 4;
                    const int u = pair[0];
                    const int v = pair[2];
                    const int luma = (x % 2 == 0) ? pair[1] : pair[3];
                    const std::uint32_t a = alpha_plane != nullptr ? alpha_plane[y * width + x] : 0xFFu;
                    out[x] = yuv_to_argb(luma, u, v, a);
                }
            }
            return true;
        }
        case PixelFormat::other: return false;
    }
    return false;
}

/// Gives a BGRA frame for 0xAARRGGBB pixels.
VideoFrame frame_from_argb(std::span<const std::uint32_t> argb, int width, int height,
                           std::vector<std::uint8_t>& scratch) {
    VideoFrame frame;
    frame.width = width;
    frame.height = height;
    frame.format = PixelFormat::bgra;
    frame.stride = width * 4;
    const std::size_t count =
        static_cast<std::size_t>(width > 0 ? width : 0) * static_cast<std::size_t>(height > 0 ? height : 0);
    if (count == 0 || argb.size() < count) {
        frame.width = 0;
        frame.height = 0;
        return frame;
    }
    if constexpr (std::endian::native == std::endian::little) {
        // 0xAARRGGBB in little-endian memory is the bytes B, G, R, A.
        frame.data = reinterpret_cast<const std::uint8_t*>(argb.data());
    } else {
        scratch.resize(count * 4);
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint32_t p = argb[i];
            scratch[i * 4 + 0] = static_cast<std::uint8_t>(p);
            scratch[i * 4 + 1] = static_cast<std::uint8_t>(p >> 8);
            scratch[i * 4 + 2] = static_cast<std::uint8_t>(p >> 16);
            scratch[i * 4 + 3] = static_cast<std::uint8_t>(p >> 24);
        }
        frame.data = scratch.data();
    }
    return frame;
}

}  // namespace dc::ndi
