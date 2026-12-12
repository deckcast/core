// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// CD-i ADPCM audio (Green Book chapter IV): the quality levels A, B and C, mono and stereo, an
/// encoder and a decoder for the 2304-byte audio block of one Form 2 sector.
///
/// The code is written from the clean-room description `dub/clean-room/cdi-format.md` section 7.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <span>

namespace dc::formats {

/// The audio bytes in one CD-i audio sector.
inline constexpr u32 kCdiAudioBlock = 2304;

/// The CD-i ADPCM quality levels.
enum class CdiAudioLevel : u8 {
    a,  ///< 37.8 kHz, 8 bits.
    b,  ///< 37.8 kHz, 4 bits.
    c,  ///< 18.9 kHz, 4 bits.
};

/// The format of CD-i audio: level, channels and emphasis.
struct CdiAudioFormat {
    CdiAudioLevel level{CdiAudioLevel::c};  ///< The quality level.
    bool stereo{false};                     ///< True for stereo.
    bool emphasis{false};                   ///< True when the source has emphasis.

    /// Gives the coding information byte of the sector subheader.
    [[nodiscard]] u8 coding() const noexcept;
    /// Gives the sample rate: 37800 or 18900.
    [[nodiscard]] u32 sample_rate() const noexcept;
    /// Gives the samples of each channel in one sector: 2016 (level A mono), 1008 (A stereo),
    /// 4032 (B and C mono) or 2016 (B and C stereo).
    [[nodiscard]] u32 samples_per_sector() const noexcept;
    /// Gives the distance between the audio sectors of one channel in a real-time record: 2, 4, 8 or 16.
    [[nodiscard]] u32 sector_interleave() const noexcept;
    /// Compares all fields.
    friend bool operator==(const CdiAudioFormat&, const CdiAudioFormat&) = default;
};

/// Gives the format of a coding information byte, or an error for a reserved value.
[[nodiscard]] Result<CdiAudioFormat> cdi_audio_format(u8 coding);

/// Encodes 16-bit PCM to CD-i audio blocks. It keeps the filter history of each channel from one
/// block to the next, so the blocks of one stream go through one encoder in order.
class CdiAdpcmEncoder {
public:
    /// Makes an encoder for a format.
    explicit CdiAdpcmEncoder(CdiAudioFormat format) noexcept : format_(format) {}

    /// Encodes one block. samples holds samples_per_sector() samples of each channel,
    /// interleaved left and right for stereo; fewer samples are padded with silence. For each
    /// sound unit the encoder tries every filter and range and keeps the one with the smallest
    /// error after decoding, so the decoder output never clips because of the encoder.
    void encode(std::span<const s16> samples, std::span<u8, kCdiAudioBlock> out) noexcept;

    /// Gives the format.
    [[nodiscard]] const CdiAudioFormat& format() const noexcept { return format_; }

private:
    CdiAudioFormat format_;
    std::array<s32, 4> history_{};  ///< y[n-1] and y[n-2] of the left (0, 1) and right (2, 3) channel.
};

/// Decodes CD-i audio blocks to 16-bit PCM, with the filter history from one block to the next.
class CdiAdpcmDecoder {
public:
    /// Makes a decoder for a format.
    explicit CdiAdpcmDecoder(CdiAudioFormat format) noexcept : format_(format) {}

    /// Decodes one block into samples_per_sector() samples of each channel, interleaved for stereo.
    void decode(std::span<const u8, kCdiAudioBlock> block, std::span<s16> out) noexcept;

    /// Clears the filter history, as the player does at the start of a stream.
    void reset() noexcept { history_ = {}; }

private:
    CdiAudioFormat format_;
    std::array<s32, 4> history_{};  ///< y[n-1] and y[n-2] of the left (0, 1) and right (2, 3) channel.
};

}  // namespace dc::formats
