// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Test signals and model paths for the dc_stems tests and benchmarks.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace dc::stems::test {

/// Gives the value of an environment variable, or no value when it is not set or empty. MSVC
/// warns about std::getenv, so it uses _dupenv_s.
inline std::optional<std::string> environment(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::string value(buffer);
    std::free(buffer);
#else
    const char* text = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): the tests do not set variables.
    if (text == nullptr) {
        return std::nullopt;
    }
    std::string value(text);
#endif
    if (value.empty()) {
        return std::nullopt;
    }
    return value;
}

/// Gives the path of a test model in libs/stems/tests/models.
inline std::filesystem::path model(const std::string& name) {
    return std::filesystem::path(DC_STEMS_TEST_MODELS) / name;
}

/// Makes interleaved audio: a sum of sines and seeded noise, different in each channel. The
/// mean is close to 0.
inline std::vector<float> music(std::size_t frames, std::uint16_t channels, std::uint32_t seed = 1) {
    std::vector<float> audio(frames * channels);
    std::uint32_t state = seed;
    for (std::size_t f = 0; f < frames; ++f) {
        const double t = static_cast<double>(f) / 44100.0;
        const double tone = 0.2 * std::sin(2.0 * std::numbers::pi * 220.0 * t) +
                            0.1 * std::sin(2.0 * std::numbers::pi * 1250.0 * t) +
                            0.05 * std::sin(2.0 * std::numbers::pi * 6000.0 * t);
        for (std::size_t c = 0; c < channels; ++c) {
            state = state * 1664525U + 1013904223U;  // A linear congruential generator.
            const double noise = (static_cast<double>(state >> 8) / 16777216.0 - 0.5) * 0.1;
            audio[f * channels + c] = static_cast<float>(tone * (c == 0 ? 1.0 : 0.8) + noise);
        }
    }
    return audio;
}

/// Makes interleaved audio with a sine of a frequency and an amplitude in all channels.
inline std::vector<float> sine(std::size_t frames, std::uint16_t channels, double freq_hz, double amplitude) {
    std::vector<float> audio(frames * channels);
    for (std::size_t f = 0; f < frames; ++f) {
        const auto v = static_cast<float>(
            amplitude * std::sin(2.0 * std::numbers::pi * freq_hz * static_cast<double>(f) / 44100.0));
        for (std::size_t c = 0; c < channels; ++c) {
            audio[f * channels + c] = v;
        }
    }
    return audio;
}

/// Gives the ratio of the energy of a signal to the energy of its difference to a reference, in
/// dB, over the samples from first to last (not included). Larger is closer.
inline double snr_db(const std::vector<float>& reference, const std::vector<float>& signal, std::size_t first,
                     std::size_t last) {
    double power = 0.0;
    double error = 0.0;
    for (std::size_t i = first; i < last && i < reference.size() && i < signal.size(); ++i) {
        power += static_cast<double>(reference[i]) * reference[i];
        const double d = static_cast<double>(signal[i]) - reference[i];
        error += d * d;
    }
    if (error == 0.0) {
        return 200.0;
    }
    return 10.0 * std::log10(power / error);
}

/// Gives the stem that a Demucs test model makes from interleaved stereo with a gain. Demucs
/// removes the mean of the mono mix before the model and adds it to each stem after the model,
/// so the stem is gain × (mix - mean) + mean.
inline std::vector<float> demucs_expected(const std::vector<float>& mix, float gain) {
    double sum = 0.0;
    for (const float v : mix) {
        sum += v;
    }
    const auto mean = static_cast<float>(sum / static_cast<double>(mix.size()));
    std::vector<float> out(mix);
    for (auto& v : out) {
        v = gain * (v - mean) + mean;
    }
    return out;
}

/// Multiplies all values by a factor.
inline std::vector<float> scaled(const std::vector<float>& values, float factor) {
    std::vector<float> out(values);
    for (auto& v : out) {
        v *= factor;
    }
    return out;
}

}  // namespace dc::stems::test
