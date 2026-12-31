// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Writes video files for editing and for archives: 10-bit 4:2:2 pictures with sound tracks that are not compressed.
/// dvd_video.hpp has the writer for discs. All the encoders are in the LGPL build of FFmpeg.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/media/video_picture.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dc::media {

/// The kinds of video file.
enum class VideoFileKind : u8 {
    ffv1,    ///< FFV1 in Matroska (.mkv). It is lossless, so it is the best choice for an archive.
    prores,  ///< ProRes 422 HQ in QuickTime (.mov). Editors on all platforms read it.
};

/// Gives the file extension of a kind, with the dot.
[[nodiscard]] const char* file_extension(VideoFileKind kind) noexcept;

/// A sound track of a video file.
struct VideoSoundTrack {
    u32 rate{48000};   ///< The samples in a second.
    u16 channels{2};   ///< The channels.
    u16 bits{16};      ///< The bits of a sample in the file: 16 or 24.
    std::string name;  ///< The name of the track that players show.
};

/// The settings of a VideoWriter.
struct VideoWriterOptions {
    VideoFileKind kind{VideoFileKind::ffv1};
    u32 width{720};              ///< The width of the pictures. It must be even.
    u32 height{576};             ///< The height of the pictures.
    u32 rate_num{25};            ///< The pictures in a second: rate_num / rate_den.
    u32 rate_den{1};             ///< See rate_num.
    f64 pixel_aspect{1.0};       ///< The width of a pixel when its height is 1.
    bool top_field_first{true};  ///< The field with the first row is the first in time. The video is interlaced.
    bool lines_525{false};       ///< The colours of the 525-line systems (SMPTE 170M), and not of the 625-line systems.
    int threads{0};              ///< The threads of the encoder. 0 uses the number of the hardware.
    std::vector<VideoSoundTrack> sound;                     ///< The sound tracks.
    std::vector<std::pair<std::string, std::string>> tags;  ///< Metadata, for example {"title", "..."}.
};

/// Writes one video file. One thread at a time can use a writer. Give the sound of each picture near the picture, so
/// that the parts of the file are in a good order.
class VideoWriter {
public:
    /// Makes the file and writes its header.
    /// @param file     The path. Its extension is not used: the kind selects the container.
    /// @param options  The settings.
    /// It fails with invalid_argument, with unsupported when FFmpeg does not have the encoder, and with io.
    [[nodiscard]] static Result<std::unique_ptr<VideoWriter>> create(const std::filesystem::path& file,
                                                                     const VideoWriterOptions& options);
    /// Closes the file. Without finish(), the file is not complete.
    ~VideoWriter();
    VideoWriter(const VideoWriter&) = delete;
    VideoWriter& operator=(const VideoWriter&) = delete;

    /// Adds a picture. Its size must be the size in the settings.
    [[nodiscard]] Result<void> write_picture(const VideoPicture& picture);

    /// Adds sound to a track.
    /// @param track        The index of the track in the settings.
    /// @param interleaved  The samples from -1 to 1, in whole sample frames.
    [[nodiscard]] Result<void> write_sound(usize track, std::span<const f32> interleaved);

    /// Writes the end of the file and closes it.
    [[nodiscard]] Result<void> finish();

private:
    struct Impl;
    /// Keeps the state. Use create().
    explicit VideoWriter(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

}  // namespace dc::media
