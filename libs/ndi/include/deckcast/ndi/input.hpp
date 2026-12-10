// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Receives an NDI source into the layouts of core: interleaved audio and 0xAARRGGBB pictures.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <deckcast/base/result.hpp>
#include <deckcast/ndi/metadata.hpp>
#include <deckcast/ndi/runtime.hpp>

namespace dc::ndi {

/// The settings of an input.
struct InputOptions {
    Source source;                            ///< The source to connect to. An empty name waits for connect().
    std::string name{"DeckCast"};             ///< The name of the receiver, for the sender's list.
    Bandwidth bandwidth{Bandwidth::highest};  ///< The data to ask for. audio_only stops the video.
};

/// The last audio block of an input.
struct InputAudio {
    int sample_rate{0};                   ///< The samples per second.
    int channels{0};                      ///< The number of channels.
    std::vector<float> interleaved;       ///< The samples (L R L R ...).
    std::int64_t timecode{0};             ///< The timecode in units of 100 ns.
};

/// The last picture of an input.
struct InputVideo {
    int width{0};                         ///< The width in pixels.
    int height{0};                        ///< The height in pixels.
    int frame_rate_n{0};                  ///< The numerator of the frame rate.
    int frame_rate_d{1};                  ///< The denominator of the frame rate.
    std::vector<std::uint32_t> argb;      ///< The pixels as 0xAARRGGBB values, row by row from the top.
    std::int64_t timecode{0};             ///< The timecode in units of 100 ns.
};

/// Receives one NDI source. Call its functions from one thread.
class ProgramInput {
public:
    /// Makes the receiver.
    [[nodiscard]] static Result<ProgramInput> make(Runtime& runtime, InputOptions options);

    /// Waits up to timeout_ms for one item and converts it. Gives the kind of the item.
    /// After video, audio or metadata, video(), audio() or metadata() has the new item.
    FrameKind poll(std::uint32_t timeout_ms);

    /// Gives the last audio block.
    [[nodiscard]] const InputAudio& audio() const noexcept { return audio_; }

    /// Gives the last picture.
    [[nodiscard]] const InputVideo& video() const noexcept { return video_; }

    /// Gives the last metadata text.
    [[nodiscard]] const std::string& metadata() const noexcept { return metadata_; }

    /// Gives the last now-playing metadata from a DeckCast source, if one came.
    [[nodiscard]] const std::optional<NowPlaying>& now_playing() const noexcept { return now_playing_; }

    /// Connects to another source, or disconnects when the name is empty.
    void connect(const Source& source);

    /// Tells the source if this input is on program or on preview.
    void set_tally(Tally tally);

    /// Gives the number of connections to the source.
    [[nodiscard]] int connections();

    /// Gives the number of video frames that had a layout that the input cannot convert.
    [[nodiscard]] std::uint64_t unconverted_frames() const noexcept { return unconverted_; }

private:
    /// Takes the receiver.
    explicit ProgramInput(std::unique_ptr<Receiver> receiver);

    std::unique_ptr<Receiver> receiver_;
    InputAudio audio_;
    InputVideo video_;
    std::string metadata_;
    std::optional<NowPlaying> now_playing_;
    std::uint64_t unconverted_{0};
};

}  // namespace dc::ndi
