// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Encode interleaved float audio to compressed files with FFmpeg.
/// An Encoder is not for the audio thread: it allocates and does file I/O.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/formats/pcm.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dc::media {

/// The codecs that the encoder writes, and their containers.
enum class Codec {
    flac,    ///< FLAC in a .flac file. Lossless.
    alac,    ///< Apple Lossless in an .m4a file. Lossless.
    mp3,     ///< MP3 (LAME) in an .mp3 file, with a gapless header.
    aac,     ///< AAC-LC (FFmpeg encoder) in an .m4a file.
    opus,    ///< Opus (libopus) in an .opus file. The sample rate becomes 48 kHz.
    vorbis,  ///< Vorbis (libvorbis) in an .ogg file.
    wav,     ///< PCM in a .wav file. A file of more than 4 GiB becomes an RF64 file.
};

/// Gives the usual file extension of a codec, with the dot.
[[nodiscard]] const char* file_extension(Codec codec) noexcept;

/// Tells if this FFmpeg build has an encoder for the codec.
[[nodiscard]] bool has_encoder(Codec codec) noexcept;

/// Gives the version text of the FFmpeg libraries.
[[nodiscard]] std::string ffmpeg_version();

/// The settings of an encoder.
struct EncoderOptions {
    Codec codec{Codec::flac};   ///< The codec and its container.
    u32 sample_rate{44100};     ///< The sample rate of the input.
    u16 channels{2};            ///< The channel count of the input.
    s64 bit_rate{0};            ///< Bits per second for lossy codecs. 0 gives the default.
    int bits_per_sample{16};    ///< 16 or 24, for lossless codecs.
    int compression_level{-1};  ///< Codec effort, for example 0 to 12 for FLAC. -1 gives the default.
    std::vector<std::pair<std::string, std::string>> tags;  ///< Metadata, for example {"artist", "..."}.
};

/// Writes one audio file.
class Encoder {
public:
    /// Makes an encoder that writes to the file. The file appears only when finish() succeeds.
    [[nodiscard]] static Result<std::unique_ptr<Encoder>> create(const std::filesystem::path& file,
                                                                 const EncoderOptions& options);

    /// Stops. When finish() was not called, the part-written file is removed.
    ~Encoder();

    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    /// Encodes interleaved float samples, in whole frames.
    [[nodiscard]] Result<void> write(std::span<const f32> interleaved);

    /// Encodes the remaining audio, writes the end of the file and moves it to its name.
    [[nodiscard]] Result<void> finish();

private:
    struct Impl;

    /// Makes an encoder from its state. Use create().
    explicit Encoder(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> impl_;
};

/// Encodes audio that is in memory to a file. The sample rate and the channel count come from the audio.
[[nodiscard]] Result<void> encode_file(const std::filesystem::path& file, const formats::PcmAudio& audio,
                                       EncoderOptions options);

}  // namespace dc::media
