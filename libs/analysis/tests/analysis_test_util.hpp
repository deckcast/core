// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Test signals and files for the dc_analysis tests.

#include <deckcast/formats/pcm.hpp>

#include <deckcast/base/types.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <string>
#include <system_error>
#include <vector>

namespace dc::analysis::test {

/// Gives the linear amplitude of a level in dBFS.
inline f32 amplitude_of(f64 dbfs) {
    return static_cast<f32>(std::pow(10.0, dbfs / 20.0));
}

/// Makes audio with a sine of a frequency and a level in each channel.
inline formats::PcmAudio sine(u32 sample_rate, u16 channels, f64 freq_hz, f64 dbfs, f64 seconds) {
    formats::PcmAudio audio;
    audio.sample_rate = sample_rate;
    audio.channels = channels;
    const auto frames = static_cast<usize>(seconds * sample_rate);
    const f32 amplitude = amplitude_of(dbfs);
    audio.samples.resize(frames * channels);
    for (usize f = 0; f < frames; ++f) {
        const auto v = static_cast<f32>(amplitude *
                                        std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<f64>(f) / sample_rate));
        for (usize c = 0; c < channels; ++c) {
            audio.samples[f * channels + c] = v;
        }
    }
    return audio;
}

/// A file in the temporary folder that is removed when the test ends.
class TempFile {
public:
    /// Takes the name of the file.
    explicit TempFile(const std::string& name)
        : path_(std::filesystem::temp_directory_path() / ("dc_analysis_test_" + name)) {}

    /// Removes the file.
    ~TempFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }

    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    /// Gives the path.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

}  // namespace dc::analysis::test
