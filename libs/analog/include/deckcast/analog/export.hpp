// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The long tasks on a capture: write the video with its sound, write only the sound, and write the digital track as a
/// disc image. Each task is a Job, so the files appear only when the task is complete.

#include <deckcast/analog/capture.hpp>
#include <deckcast/analog/colour.hpp>
#include <deckcast/analog/efm.hpp>
#include <deckcast/base/job.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/media/encoder.hpp>
#include <deckcast/media/video_writer.hpp>

#include <filesystem>
#include <utility>

namespace dc::analog {

/// A range of video frames.
struct FrameRange {
    u64 first{0};        ///< The first frame, from 0.
    u64 count{~u64{0}};  ///< The number of frames. A number that is too large stops at the end of the capture.
};

/// The settings of a VideoExport.
struct VideoExportOptions {
    media::VideoFileKind kind{media::VideoFileKind::ffv1};
    FrameRange range;
    ColourOptions colour;
    bool analogue_sound{true};  ///< Add each pair of analogue channels as a track.
    bool digital_sound{true};   ///< Add the digital sound of a LaserDisc as the first track. Data is not added.
    usize threads{0};           ///< The threads. 0 uses the number of the hardware.
    bool overwrite{false};      ///< Replace a file that exists.
};

/// The result of a VideoExport.
struct VideoExportReport {
    u64 frames{0};          ///< The frames of the video.
    u64 grey_frames{0};     ///< The frames without a colour burst.
    u64 dropouts{0};        ///< The dropouts in the frames.
    usize sound_tracks{0};  ///< The sound tracks.
};

/// Writes the video of a capture and its sound to one file.
class VideoExport final : public Job<VideoExportReport> {
public:
    /// Makes the task.
    /// @param capture  The capture. It must live longer than the task, and nothing else can read it at the same time.
    /// @param file     The file to write. media::file_extension() gives the usual extension.
    /// @param options  The settings.
    VideoExport(Capture& capture, std::filesystem::path file, VideoExportOptions options)
        : capture_(capture), file_(std::move(file)), options_(std::move(options)) {}

protected:
    /// See Job::execute().
    [[nodiscard]] Result<VideoExportReport> execute(const JobControl& control) override;

private:
    Capture& capture_;
    std::filesystem::path file_;
    VideoExportOptions options_;
};

/// The settings of a SoundExport.
struct SoundExportOptions {
    media::Codec codec{media::Codec::wav};
    FrameRange range;
    bool digital{false};    ///< Write the digital sound, and not an analogue sound file.
    usize index{0};         ///< The index of the analogue sound file.
    bool overwrite{false};  ///< Replace a file that exists.
};

/// The result of a SoundExport.
struct SoundExportReport {
    u64 samples{0};  ///< The sample frames.
};

/// Writes one sound of a capture to a file.
class SoundExport final : public Job<SoundExportReport> {
public:
    /// Makes the task. The parameters are the same as for VideoExport.
    SoundExport(const Capture& capture, std::filesystem::path file, SoundExportOptions options)
        : capture_(capture), file_(std::move(file)), options_(options) {}

protected:
    /// See Job::execute().
    [[nodiscard]] Result<SoundExportReport> execute(const JobControl& control) override;

private:
    const Capture& capture_;
    std::filesystem::path file_;
    SoundExportOptions options_;
};

/// The settings of a DigitalImageExport.
struct DigitalImageOptions {
    FrameRange range;
    bool overwrite{false};  ///< Replace files that exist.
};

/// The result of a DigitalImageExport.
struct DigitalImageReport {
    u32 first_sector{0};       ///< The disc time of the first sector of the image, in 1/75 s.
    u32 sectors{0};            ///< The sectors of the image.
    u32 missing{0};            ///< The sectors that the capture does not have. The image has zeros for them.
    u32 damaged{0};            ///< The sectors with bytes that are not correct.
    usize tracks{0};           ///< The tracks.
    usize data_tracks{0};      ///< The tracks with data.
    EfmStatistics statistics;  ///< The errors of the digital track.
};

/// Writes the digital track of a LaserDisc as a BIN file with raw sectors and a CUE sheet. A sector goes to the place
/// that its disc time gives, so a still picture or a repeated part of the capture does no harm. The image starts at the
/// first sector of the programme, or later when the capture starts later.
class DigitalImageExport final : public Job<DigitalImageReport> {
public:
    /// Makes the task.
    /// @param capture  The capture. It must live longer than the task.
    /// @param cue      The CUE sheet to write. The BIN file gets the same name with ".bin".
    /// @param options  The settings.
    DigitalImageExport(const Capture& capture, std::filesystem::path cue, DigitalImageOptions options)
        : capture_(capture), cue_(std::move(cue)), options_(options) {}

protected:
    /// See Job::execute().
    [[nodiscard]] Result<DigitalImageReport> execute(const JobControl& control) override;

private:
    const Capture& capture_;
    std::filesystem::path cue_;
    DigitalImageOptions options_;
};

}  // namespace dc::analog
