// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Decode audio files of any format that FFmpeg reads, to interleaved float samples.
/// A Decoder is not for the audio thread: it allocates and does file I/O. Use it on a loader thread
/// and pass the audio to the audio thread through a dc::RingBuffer.

#include <deckcast/base/file_bytes.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::media {

/// What the decoder found in a file.
struct MediaInfo {
    std::string container;  ///< The FFmpeg container name, for example "mp3".
    std::string codec;      ///< The FFmpeg codec name, for example "flac".
    u32 sample_rate{0};     ///< The sample rate of the file.
    u16 channels{0};        ///< The channel count of the file.
    u64 channel_mask{0};    ///< The speakers of the file as ChannelBit flags, or 0 when the file does not name them.
    std::optional<f64> duration_s;                          ///< The duration, when the file gives it.
    s64 bit_rate{0};                                        ///< Bits per second, or 0 when it is not known.
    std::vector<std::pair<std::string, std::string>> tags;  ///< Container and stream metadata.
};

/// The output that the caller wants. A value of 0 keeps the value of the file.
struct DecoderOptions {
    u32 sample_rate{0};  ///< The output sample rate. FFmpeg resamples when it is different.
    u16 channels{0};     ///< The output channel count. FFmpeg up-mixes or down-mixes when it is different.
    /// The output speakers as ChannelBit flags. The channels then come in the order of the bits, from the lowest, and
    /// the mask sets the channel count. 0 uses channels.
    u64 channel_mask{0};
    /// The number of threads. More than 1 helps only with FLAC, and only when the caller reads long parts.
    usize threads{1};
};

/// The speaker flags of a channel mask (the values of the FFmpeg channel layout API, which are also the WAVE
/// speaker positions for the first eleven).
namespace channel_bit {
inline constexpr u64 front_left = 1ULL << 0;     ///< FL.
inline constexpr u64 front_right = 1ULL << 1;    ///< FR.
inline constexpr u64 front_center = 1ULL << 2;   ///< FC.
inline constexpr u64 low_frequency = 1ULL << 3;  ///< LFE.
inline constexpr u64 back_left = 1ULL << 4;      ///< BL.
inline constexpr u64 back_right = 1ULL << 5;     ///< BR.
inline constexpr u64 back_center = 1ULL << 8;    ///< BC.
inline constexpr u64 side_left = 1ULL << 9;      ///< SL.
inline constexpr u64 side_right = 1ULL << 10;    ///< SR.
}  // namespace channel_bit

/// Decodes the best audio stream of a file.
class Decoder {
public:
    /// Opens a file and its decoder.
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> open(const std::filesystem::path& file,
                                                               DecoderOptions options = {});

    /// Opens a decoder for the bytes of a file in memory. The decoder keeps the bytes. It does no file
    /// I/O, so it continues to work when the drive of the file is removed. name is the file name, for
    /// the messages and to help FFmpeg find the format.
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> open_memory(SharedBytes bytes, std::string_view name,
                                                                      DecoderOptions options = {});

    /// Closes the file.
    ~Decoder();

    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    /// Gives what the decoder found in the file.
    [[nodiscard]] const MediaInfo& info() const noexcept;

    /// Gives the sample rate of the output.
    [[nodiscard]] u32 sample_rate() const noexcept;

    /// Gives the channel count of the output.
    [[nodiscard]] u16 channels() const noexcept;

    /// Decodes into interleaved float samples. It fills whole frames and gives the number of frames.
    /// 0 frames means the end of the file.
    [[nodiscard]] Result<usize> read(std::span<f32> interleaved);

    /// Moves to a position, in output frames. The next read starts exactly at that frame for formats
    /// with exact timestamps (for example WAV, FLAC and AIFF). Lossy formats can be some frames off.
    [[nodiscard]] Result<void> seek(s64 frame);

    /// Gives the position of the next frame that read() gives, in output frames.
    [[nodiscard]] s64 position() const noexcept;

private:
    struct Impl;

    /// Makes a decoder from its state. Use open().
    explicit Decoder(std::unique_ptr<Impl> impl) noexcept;

    /// Finds the audio stream of an open input and opens its decoder.
    [[nodiscard]] static Result<std::unique_ptr<Decoder>> finish_open(std::unique_ptr<Impl> impl,
                                                                      const std::string& url, DecoderOptions options);

    std::unique_ptr<Impl> impl_;
};

/// Decodes a whole file into memory.
[[nodiscard]] Result<formats::PcmAudio> decode_file(const std::filesystem::path& file, DecoderOptions options = {});

}  // namespace dc::media
