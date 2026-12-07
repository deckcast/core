// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Decode audio files of any format that FFmpeg reads, to interleaved float samples.
/// A Decoder is not for the audio thread: it allocates and does file I/O. Use it on a loader thread
/// and pass the audio to the audio thread through a dc::RingBuffer.

#include <deckcast/base/result.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dc::media {

/// What the decoder found in a file.
struct MediaInfo {
    std::string container;                                  ///< The FFmpeg container name, for example "mp3".
    std::string codec;                                      ///< The FFmpeg codec name, for example "flac".
    std::uint32_t sample_rate{0};                           ///< The sample rate of the file.
    std::uint16_t channels{0};                              ///< The channel count of the file.
    std::optional<double> duration_s;                       ///< The duration, when the file gives it.
    std::int64_t bit_rate{0};                               ///< Bits per second, or 0 when it is not known.
    std::vector<std::pair<std::string, std::string>> tags;  ///< Container and stream metadata.
};

/// The output that the caller wants. A value of 0 keeps the value of the file.
struct DecoderOptions {
    std::uint32_t sample_rate{0};  ///< The output sample rate. FFmpeg resamples when it is different.
    std::uint16_t channels{0};     ///< The output channel count. FFmpeg up-mixes or down-mixes when it is different.
};

/// Decodes the best audio stream of a file.
class Decoder {
public:
    /// Opens a file and its decoder.
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> open(const std::filesystem::path& file,
                                                               DecoderOptions options = {});

    /// Closes the file.
    ~Decoder();

    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    /// Gives what the decoder found in the file.
    [[nodiscard]] const MediaInfo& info() const noexcept;

    /// Gives the sample rate of the output.
    [[nodiscard]] std::uint32_t sample_rate() const noexcept;

    /// Gives the channel count of the output.
    [[nodiscard]] std::uint16_t channels() const noexcept;

    /// Decodes into interleaved float samples. It fills whole frames and gives the number of frames.
    /// 0 frames means the end of the file.
    [[nodiscard]] Result<std::size_t> read(std::span<float> interleaved);

    /// Moves to a position, in output frames. The next read starts exactly at that frame for formats
    /// with exact timestamps (for example WAV, FLAC and AIFF). Lossy formats can be some frames off.
    [[nodiscard]] Result<void> seek(std::int64_t frame);

    /// Gives the position of the next frame that read() gives, in output frames.
    [[nodiscard]] std::int64_t position() const noexcept;

private:
    struct Impl;

    /// Makes a decoder from its state. Use open().
    explicit Decoder(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> impl_;
};

/// Decodes a whole file into memory.
[[nodiscard]] Result<formats::PcmAudio> decode_file(const std::filesystem::path& file, DecoderOptions options = {});

}  // namespace dc::media
