// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Sends the program of a DeckCast application as an NDI source: audio, video and now playing.

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/ndi/metadata.hpp>
#include <deckcast/ndi/runtime.hpp>

namespace dc::ndi {

/// The settings of a program output.
struct OutputOptions {
    std::string name{"DeckCast"};  ///< The name of the source. NDI adds the computer name.
    std::string groups;            ///< The groups, separated by commas. Empty means the default group.
    int frame_rate_n{30};          ///< The numerator of the video frame rate.
    int frame_rate_d{1};           ///< The denominator of the video frame rate.
    bool alpha{true};              ///< Send the alpha of the pictures. False sends opaque pictures.
    bool clock_video{true};        ///< send_picture waits for the frame time. Set false without video.
};

/// Sends audio, pictures and now-playing metadata as one NDI source.
/// Call each function from one thread at a time. send_picture can wait for the frame time, so do not
/// call it from the audio thread. send_audio does not wait, but it allocates and locks: feed it from a
/// RingBuffer on a normal thread, not from the audio callback.
class ProgramOutput {
public:
    /// Makes the NDI source.
    [[nodiscard]] static Result<ProgramOutput> make(Runtime& runtime, OutputOptions options);

    /// Sends a block of interleaved samples (L R L R ...).
    void send_audio(std::span<const float> interleaved, int channels, int sample_rate,
                    std::int64_t timecode = synthesize_timecode);

    /// Sends a picture as 0xAARRGGBB values, row by row from the top, for example the pixels of a
    /// dc::ui::SoftwareSurface. With clock_video, it waits for the frame time.
    void send_picture(std::span<const std::uint32_t> argb, int width, int height,
                      std::int64_t timecode = synthesize_timecode);

    /// Sends the track that plays now. Receivers that connect later also get it.
    void set_now_playing(const NowPlaying& track);

    /// Gives the number of connected receivers. It does not wait.
    [[nodiscard]] int connections();

    /// Gives the tally state. It does not wait.
    [[nodiscard]] Tally tally();

    /// Gives the settings.
    [[nodiscard]] const OutputOptions& options() const noexcept { return options_; }

private:
    /// Takes the sender and the settings.
    ProgramOutput(std::unique_ptr<Sender> sender, OutputOptions options);

    std::unique_ptr<Sender> sender_;
    OutputOptions options_;
    std::vector<float> planar_;
    std::vector<std::uint8_t> scratch_;
};

}  // namespace dc::ndi
