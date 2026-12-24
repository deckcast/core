// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Decode video for playback: files and live network streams, one frame at a time.
///
/// VideoReader opens a file, or a stream that FFmpeg reads (for example MPEG-TS over UDP or RTP multicast, and HLS),
/// and gives its frames in the order of display. VideoScaler converts a frame to RGBA pixels of any size. Both do
/// slow work, so use them on a worker thread. dvd_video.hpp has the video encode.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>

struct AVFrame;

namespace dc::media {

/// What a VideoReader found in its input.
struct VideoStreamInfo {
    std::string codec;        ///< The FFmpeg name of the video codec, for example "h264".
    std::string decoder;      ///< The FFmpeg name of the decoder, for example "h264" or "h264_v4l2m2m".
    u32 width{0};             ///< The width in pixels.
    u32 height{0};            ///< The height in pixels.
    f64 frame_rate{0.0};      ///< The frames in a second, or 0 when the input does not give it.
    f64 display_aspect{0.0};  ///< The shape on the screen: width / height with the pixel shape.
    f64 duration{0.0};        ///< The length in seconds, or 0 when it is not known (a live stream).
};

/// The colour numbers that a display needs to show a YUV frame.
enum class VideoMatrix : u8 {
    bt601,   ///< SD video.
    bt709,   ///< HD video.
    bt2020,  ///< UHD video.
};

/// The pixels of a frame in 8-bit YUV 4:2:0, the format of most H.264 video. Display hardware can show them with no
/// conversion. The planes are Y, U and V. The U and V planes have half the width and half the height, rounded up.
struct VideoPlanes {
    std::array<const u8*, 3> data{};  ///< The first byte of each plane.
    std::array<usize, 3> stride{};    ///< The bytes from the start of one row to the start of the next row.
    u32 width{0};                     ///< The width of the Y plane.
    u32 height{0};                    ///< The height of the Y plane.
    VideoMatrix matrix{VideoMatrix::bt709};
    bool full_range{false};  ///< The values use 0 to 255, and not 16 to 235.
};

/// One decoded frame. A copy shares the same pixels, so it is cheap to keep and to move between threads.
class VideoFrame {
public:
    /// Makes an empty frame.
    VideoFrame() = default;

    /// Tells if the frame has pixels.
    explicit operator bool() const noexcept { return frame_ != nullptr; }
    /// Gives the time of the frame in seconds from the start of the input.
    [[nodiscard]] f64 time() const noexcept { return time_; }
    /// Gives how long the frame shows, in seconds.
    [[nodiscard]] f64 duration() const noexcept { return duration_; }
    /// Gives the width in pixels, or 0 for an empty frame.
    [[nodiscard]] u32 width() const noexcept;
    /// Gives the height in pixels, or 0 for an empty frame.
    [[nodiscard]] u32 height() const noexcept;
    /// Gives the shape on the screen (width / height with the pixel shape), or 0 for an empty frame.
    [[nodiscard]] f64 display_aspect() const noexcept;
    /// Gives the pixels, or nothing when the frame is empty or has a different format. The pointers are valid while
    /// this frame or a copy of it exists.
    [[nodiscard]] std::optional<VideoPlanes> planes() const noexcept;

private:
    friend class VideoReader;
    friend class VideoScaler;
    std::shared_ptr<const AVFrame> frame_;
    f64 time_{0.0};
    f64 duration_{0.0};
};

/// The settings of a VideoReader.
struct VideoReaderOptions {
    int threads{0};       ///< The decoder threads. 0 uses the number of the hardware.
    bool live{false};     ///< A live stream: open fast and do not wait for a full analysis of the input.
    bool looping{false};  ///< Go back to the start at the end. The frame times continue to go up.
    /// Use the video hardware of a Linux board (V4L2), for example of a Raspberry Pi. When it does not have a decoder
    /// for the input, the reader uses the processor. VideoStreamInfo::decoder tells which one it uses.
    bool hardware{false};
    /// The longest wait for data. After it, open() and read() fail with ErrorCode::io.
    std::chrono::milliseconds timeout{5000};
    /// When it becomes true, a call that waits fails with ErrorCode::conflict. It must live longer than the reader.
    const std::atomic<bool>* cancel{nullptr};
};

/// Decodes the best video stream of a file or a network stream. One thread at a time can use a reader.
class VideoReader {
public:
    /// Opens a file.
    [[nodiscard]] static Result<std::unique_ptr<VideoReader>> open(const std::filesystem::path& file,
                                                                   const VideoReaderOptions& options = {});
    /// Opens a URL that FFmpeg reads, for example "udp://239.1.1.1:5000" or "http://server/live.m3u8".
    [[nodiscard]] static Result<std::unique_ptr<VideoReader>> open_url(const std::string& url,
                                                                       const VideoReaderOptions& options = {});
    /// Closes the input.
    ~VideoReader();
    VideoReader(const VideoReader&) = delete;
    VideoReader& operator=(const VideoReader&) = delete;

    /// Gives what the reader found in the input.
    [[nodiscard]] const VideoStreamInfo& info() const noexcept;

    /// Decodes the next frame. It gives an empty frame at the end of the input. It skips damaged data, as players do.
    [[nodiscard]] Result<VideoFrame> read();

    /// Moves to a time in seconds. The next read() gives the frame that shows at that time.
    [[nodiscard]] Result<void> seek(f64 seconds);

private:
    struct Impl;
    /// Keeps the state. Use open() or open_url().
    explicit VideoReader(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

/// A block of RGBA pixels in memory that a VideoScaler writes: 4 bytes for each pixel, rows from the top.
struct RgbaTarget {
    std::span<u8> bytes;  ///< The memory, from the first pixel to the last pixel.
    usize stride{0};      ///< The bytes from the start of one row to the start of the next row.
    u32 width{0};         ///< The width in pixels.
    u32 height{0};        ///< The height in pixels.
};

/// Converts frames to RGBA with a change of size. It keeps its tables between frames of the same shape, so use one
/// scaler for each video on the screen.
class VideoScaler {
public:
    /// Makes a scaler.
    VideoScaler();
    /// Frees the tables.
    ~VideoScaler();
    /// Moves the tables.
    VideoScaler(VideoScaler&&) noexcept;
    /// Moves the tables.
    VideoScaler& operator=(VideoScaler&&) noexcept;

    /// Fills the target with the full frame. The function uses the colour matrix and range of the frame. The alpha
    /// of each pixel is 255.
    [[nodiscard]] Result<void> scale(const VideoFrame& frame, const RgbaTarget& target);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::media
