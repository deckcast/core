// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Uncompressed audio in memory, and conversion between sample formats.

#include <deckcast/base/types.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dc::formats {

/// A sample format in a file.
enum class SampleFormat {
    uint8,    ///< 8-bit unsigned integer (WAV only).
    int8,     ///< 8-bit signed integer (AIFF only).
    int16,    ///< 16-bit signed integer.
    int24,    ///< 24-bit signed integer, packed in 3 bytes.
    int32,    ///< 32-bit signed integer.
    float32,  ///< 32-bit IEEE float.
    float64,  ///< 64-bit IEEE float.
};

/// Gives the number of bytes of one sample in the format.
[[nodiscard]] usize bytes_per_sample(SampleFormat format) noexcept;

/// Uncompressed audio: interleaved float samples, nominally in [-1, 1].
struct PcmAudio {
    u32 sample_rate{44100};                           ///< Frames per second.
    u16 channels{2};                                  ///< Number of channels.
    SampleFormat source_format{SampleFormat::int16};  ///< The format in the file that the audio came from.
    std::vector<f32> samples;                         ///< Interleaved samples: frames × channels.

    /// Gives the number of frames.
    [[nodiscard]] usize frames() const noexcept { return channels == 0 ? 0 : samples.size() / channels; }
};

/// Converts one integer sample to float. Full scale is 2^(bits-1), so -full scale gives exactly -1.
[[nodiscard]] f32 int_to_float(s32 value, unsigned bits) noexcept;

/// Converts one float sample to an integer with the given bit depth.
/// The value is rounded and clamped, so a value that came from int_to_float gives the same integer again.
[[nodiscard]] s32 float_to_int(f32 value, unsigned bits) noexcept;

}  // namespace dc::formats
