// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the dc_media tests: test audio and temporary files.

#include <deckcast/formats/pcm.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <string>

namespace dc::media::test {

/// Makes a stereo test signal: a different sine on each channel, quantised to 16 bits so that
/// lossless codecs give exactly the same values back.
inline formats::PcmAudio make_signal(std::uint32_t sample_rate, std::size_t frames) {
    formats::PcmAudio audio;
    audio.sample_rate = sample_rate;
    audio.channels = 2;
    audio.samples.reserve(frames * 2);
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / sample_rate;
        const double left = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * t);
        const double right = 0.3 * std::sin(2.0 * std::numbers::pi * 1000.0 * t);
        audio.samples.push_back(formats::int_to_float(formats::float_to_int(static_cast<float>(left), 16), 16));
        audio.samples.push_back(formats::int_to_float(formats::float_to_int(static_cast<float>(right), 16), 16));
    }
    return audio;
}

/// Gives the RMS level of one channel of interleaved stereo audio, from frame "from" to frame "to".
inline double channel_rms(const formats::PcmAudio& audio, std::size_t channel, std::size_t from, std::size_t to) {
    double sum = 0.0;
    for (std::size_t f = from; f < to; ++f) {
        const double v = audio.samples[f * audio.channels + channel];
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(to - from));
}

/// Gives a path in the temporary folder for a test file.
inline std::filesystem::path temp_file(const std::string& name) {
    return std::filesystem::temp_directory_path() / ("dc_media_test_" + name);
}

/// Removes a file when the test ends.
class TempFile {
public:
    /// Takes the name of the file.
    explicit TempFile(const std::string& name) : path_(temp_file(name)) {}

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

}  // namespace dc::media::test
