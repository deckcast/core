// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the 16-bit video samples of a capture as linear levels, and the header of its sound files.

#include <deckcast/analog/capture.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace dc::analog::detail {

/// How a stored number becomes a level: level = value * scale + bias.
struct LevelMap {
    f64 scale{1.0};
    f64 bias{0.0};
    bool is_signed{false};  ///< The stored numbers are s16 and not u16.

    /// Makes the map that gives 0 for the black number and 1 for the white number.
    [[nodiscard]] static LevelMap between(f64 black, f64 white, bool is_signed = false) noexcept {
        const f64 scale = 1.0 / (white - black);
        return {scale, -black * scale, is_signed};
    }
};

/// A file of 16-bit little-endian video samples.
class SampleFile {
public:
    /// Opens the file. It fails with not_found.
    [[nodiscard]] Result<void> open(const std::filesystem::path& file, const LevelMap& levels);

    /// Gives the number of samples in the file.
    [[nodiscard]] u64 samples() const noexcept { return samples_; }

    /// Reads samples as levels. The part after the end of the file gets the level 0.
    /// @param first  The first sample.
    /// @param out    Gets the levels.
    [[nodiscard]] Result<void> read(u64 first, std::span<f32> out);

private:
    std::ifstream file_;
    LevelMap levels_;
    u64 samples_{0};
    std::vector<u8> bytes_;  // Kept between reads, so that a read does not allocate.
};

/// Reads the header of a WAV or RF64 file with PCM samples.
/// It fails with parse for a damaged header, and with unsupported for samples that are not PCM.
[[nodiscard]] Result<SoundFormat> read_wav_header(const std::filesystem::path& file);

}  // namespace dc::analog::detail
