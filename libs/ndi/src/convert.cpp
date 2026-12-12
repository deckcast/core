// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <deckcast/base/types.hpp>
#include <deckcast/ndi/convert.hpp>

namespace dc::ndi {

namespace {

/// Limits a value to 0 to 255.
u32 clamp_byte(int value) noexcept {
    return static_cast<u32>(std::clamp(value, 0, 255));
}

/// Converts one BT.709 limited-range YUV pixel to 0xAARRGGBB.
u32 yuv_to_argb(int y, int u, int v, u32 alpha) noexcept {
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
    u8 b0, b1, b2, b3;
};

/// Reads four bytes at p.
Bytes4 read4(const u8* p) noexcept {
    return Bytes4{p[0], p[1], p[2], p[3]};
}

}  // namespace

/// Copies interleaved samples into planes.
void deinterleave(std::span<const f32> interleaved, int channels, std::vector<f32>& planar) {
    if (channels <= 0) {
        planar.clear();
        return;
    }
    const usize ch = static_cast<usize>(channels);
    const usize frames = interleaved.size() / ch;
    planar.resize(frames * ch);
    for (usize c = 0; c < ch; ++c) {
        f32* plane = planar.data() + c * frames;
        for (usize i = 0; i < frames; ++i) {
            plane[i] = interleaved[i * ch + c];
        }
    }
}

/// Copies planes into interleaved samples.
void interleave(const AudioFrame& frame, std::vector<f32>& interleaved) {
    if (frame.planar == nullptr || frame.channels <= 0 || frame.samples <= 0) {
        interleaved.clear();
        return;
    }
    const usize ch = static_cast<usize>(frame.channels);
    const usize frames = static_cast<usize>(frame.samples);
    const usize stride = frame.channel_stride > 0 ? static_cast<usize>(frame.channel_stride) : frames;
    interleaved.resize(frames * ch);
    for (usize c = 0; c < ch; ++c) {
        const f32* plane = frame.planar + c * stride;
        for (usize i = 0; i < frames; ++i) {
            interleaved[i * ch + c] = plane[i];
        }
    }
}

/// Converts a video frame into 0xAARRGGBB pixels.
bool to_argb(const VideoFrame& frame, std::vector<u32>& argb) {
    argb.clear();
    if (frame.data == nullptr || frame.width <= 0 || frame.height <= 0) {
        return false;
    }
    const usize width = static_cast<usize>(frame.width);
    const usize height = static_cast<usize>(frame.height);
    switch (frame.format) {
        case PixelFormat::bgra:
        case PixelFormat::bgrx:
        case PixelFormat::rgba:
        case PixelFormat::rgbx: {
            const usize stride = frame.stride > 0 ? static_cast<usize>(frame.stride) : width * 4;
            const bool rgb_order = frame.format == PixelFormat::rgba || frame.format == PixelFormat::rgbx;
            const bool opaque = frame.format == PixelFormat::bgrx || frame.format == PixelFormat::rgbx;
            argb.resize(width * height);
            for (usize y = 0; y < height; ++y) {
                const u8* row = frame.data + y * stride;
                u32* out = argb.data() + y * width;
                for (usize x = 0; x < width; ++x) {
                    const Bytes4 p = read4(row + x * 4);
                    const u32 r = rgb_order ? p.b0 : p.b2;
                    const u32 b = rgb_order ? p.b2 : p.b0;
                    const u32 a = opaque ? 0xFFu : p.b3;
                    out[x] = (a << 24) | (r << 16) | (static_cast<u32>(p.b1) << 8) | b;
                }
            }
            return true;
        }
        case PixelFormat::uyvy:
        case PixelFormat::uyva: {
            const usize stride = frame.stride > 0 ? static_cast<usize>(frame.stride) : width * 2;
            // UYVA has a plane of alpha bytes after the UYVY plane, with width bytes in each row.
            const u8* alpha_plane = frame.format == PixelFormat::uyva ? frame.data + stride * height : nullptr;
            argb.resize(width * height);
            for (usize y = 0; y < height; ++y) {
                const u8* row = frame.data + y * stride;
                u32* out = argb.data() + y * width;
                for (usize x = 0; x < width; ++x) {
                    const u8* pair = row + (x / 2) * 4;
                    const int u = pair[0];
                    const int v = pair[2];
                    const int luma = (x % 2 == 0) ? pair[1] : pair[3];
                    const u32 a = alpha_plane != nullptr ? alpha_plane[y * width + x] : 0xFFu;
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
VideoFrame frame_from_argb(std::span<const u32> argb, int width, int height, std::vector<u8>& scratch) {
    VideoFrame frame;
    frame.width = width;
    frame.height = height;
    frame.format = PixelFormat::bgra;
    frame.stride = width * 4;
    const usize count = static_cast<usize>(width > 0 ? width : 0) * static_cast<usize>(height > 0 ? height : 0);
    if (count == 0 || argb.size() < count) {
        frame.width = 0;
        frame.height = 0;
        return frame;
    }
    if constexpr (std::endian::native == std::endian::little) {
        // 0xAARRGGBB in little-endian memory is the bytes B, G, R, A.
        frame.data = reinterpret_cast<const u8*>(argb.data());
    } else {
        scratch.resize(count * 4);
        for (usize i = 0; i < count; ++i) {
            const u32 p = argb[i];
            scratch[i * 4 + 0] = static_cast<u8>(p);
            scratch[i * 4 + 1] = static_cast<u8>(p >> 8);
            scratch[i * 4 + 2] = static_cast<u8>(p >> 16);
            scratch[i * 4 + 3] = static_cast<u8>(p >> 24);
        }
        frame.data = scratch.data();
    }
    return frame;
}

}  // namespace dc::ndi
