// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The sizes and the decoder that the plan of a CUE sheet and its streams share.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/media/decoder.hpp>

#include <filesystem>
#include <memory>

namespace dc::disc_jobs {

/// The sample frames (44.1 kHz stereo) in one CD sector.
inline constexpr s64 kSectorFrames = static_cast<s64>(cd::samples_per_sector);

/// The CD sample rate.
inline constexpr u32 kCdRate = 44100;

/// The bytes of one sample frame of CD audio.
inline constexpr s64 kFrameBytes = 4;

/// The bytes of one sector of a CDG file: the audio, then the R-W sub-channel.
inline constexpr s64 kCdgSectorBytes = static_cast<s64>(cd::sector_bytes + cd::subcode_bytes);

/// The bytes of the audio of one sector.
inline constexpr s64 kAudioSectorBytes = static_cast<s64>(cd::sector_bytes);

/// The bytes of the R-W sub-channel of one sector.
inline constexpr usize kSubcodeBytes = cd::subcode_bytes;

/// Opens a decoder that gives 44.1 kHz stereo.
/// @param file  The audio file.
[[nodiscard]] inline Result<std::unique_ptr<media::Decoder>> open_decoder(const std::filesystem::path& file) {
    media::DecoderOptions options;
    options.sample_rate = kCdRate;
    options.channels = 2;
    return media::Decoder::open(file, options);
}

}  // namespace dc::disc_jobs
