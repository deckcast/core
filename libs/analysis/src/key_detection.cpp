// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/key_detection.hpp>

#include <deckcast/dsp/fft.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <utility>
#include <vector>

#include "framer.hpp"

namespace dc::analysis {

namespace {

/// The major key profile of Krumhansl and Kessler (1982), from the tonic up.
constexpr std::array<double, 12> major_profile = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09,
                                                  2.52, 5.19, 2.39, 3.66, 2.29, 2.88};

/// The minor key profile of Krumhansl and Kessler (1982), from the tonic up.
constexpr std::array<double, 12> minor_profile = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53,
                                                  2.54, 4.75, 3.98, 2.69, 3.34, 3.17};

/// The lowest MIDI note that the chromagram uses (E2, 82 Hz). Lower notes are too close together
/// for the frequency resolution.
constexpr double lowest_note = 40.0;

/// The highest MIDI note that the chromagram uses (C7, 2093 Hz). Higher energy is mostly overtones.
constexpr double highest_note = 96.0;

/// The frame length in seconds: about 5.5 Hz for each FFT bin.
constexpr double frame_seconds = 0.18;

/// Gives the Pearson correlation of a chromagram with a profile that starts at a tonic.
double correlation(const std::array<double, 12>& chroma, const std::array<double, 12>& profile, int tonic) {
    const double mean_c = std::accumulate(chroma.begin(), chroma.end(), 0.0) / 12.0;
    const double mean_p = std::accumulate(profile.begin(), profile.end(), 0.0) / 12.0;
    double cov = 0.0;
    double var_c = 0.0;
    double var_p = 0.0;
    for (int pc = 0; pc < 12; ++pc) {
        const double c = chroma[static_cast<std::size_t>(pc)] - mean_c;
        const double p = profile[static_cast<std::size_t>(((pc - tonic) % 12 + 12) % 12)] - mean_p;
        cov += c * p;
        var_c += c * c;
        var_p += p * p;
    }
    return var_c > 0.0 ? cov / std::sqrt(var_c * var_p) : 0.0;
}

}  // namespace

/// The analysis state: the framer, the FFT, the bin weights and the chromagram.
struct KeyAnalyzer::State {
    std::size_t length;
    detail::MonoFramer framer;
    dsp::RealFft fft;
    std::vector<float> window;
    std::vector<float> frame;
    std::vector<float> magnitudes;
    std::vector<int> bin_pitch_class;  ///< The pitch class of each bin, or -1 when the bin is not used.
    std::vector<float> bin_weight;     ///< The weight of each bin: 1 at a note centre, 0 between notes.
    std::array<double, 12> chroma{};
    std::size_t frames{0};

    /// Makes the state for a frame length and the weights of the bins.
    State(double rate, std::size_t channels, std::size_t frame_length, double tuning_hz, dsp::RealFft&& transform)
        : length(frame_length),
          framer(channels, frame_length, frame_length / 2),
          fft(std::move(transform)),
          window(dsp::hann_window(frame_length)),
          frame(frame_length),
          magnitudes(frame_length / 2 + 1),
          bin_pitch_class(frame_length / 2 + 1, -1),
          bin_weight(frame_length / 2 + 1, 0.0F) {
        for (std::size_t k = 1; k < magnitudes.size(); ++k) {
            const double freq = static_cast<double>(k) * rate / static_cast<double>(frame_length);
            const double note = 69.0 + 12.0 * std::log2(freq / tuning_hz);
            if (note < lowest_note || note > highest_note) {
                continue;
            }
            const double nearest = std::round(note);
            const double c = std::cos(std::numbers::pi * (note - nearest));
            bin_pitch_class[k] = static_cast<int>(nearest) % 12;
            bin_weight[k] = static_cast<float>(c * c);
        }
    }

    /// Adds one frame to the chromagram. Each frame has the same total weight, so quiet parts of
    /// the track count as much as loud parts.
    void add_frame(std::span<const float> samples) {
        for (std::size_t i = 0; i < length; ++i) {
            frame[i] = samples[i] * window[i];
        }
        fft.magnitudes(frame, magnitudes);
        std::array<double, 12> c{};
        for (std::size_t k = 1; k < magnitudes.size(); ++k) {
            if (bin_pitch_class[k] >= 0) {
                c[static_cast<std::size_t>(bin_pitch_class[k])] += bin_weight[k] * magnitudes[k];
            }
        }
        const double peak = *std::max_element(c.begin(), c.end());
        if (peak > 1e-6) {
            for (std::size_t pc = 0; pc < 12; ++pc) {
                chroma[pc] += c[pc] / peak;
            }
            ++frames;
        }
    }
};

/// Makes an analyser with frames of about 0.18 s and half-frame hops.
KeyAnalyzer::KeyAnalyzer(double sample_rate, std::size_t channels, const KeyOptions& options) {
    const double rate = std::max(sample_rate, 1000.0);
    const std::size_t length = dsp::RealFft::next_valid_size(static_cast<std::size_t>(rate * frame_seconds));
    auto fft = dsp::RealFft::create(length);
    const double tuning = options.tuning_hz > 0.0 ? options.tuning_hz : 440.0;
    s_ = std::make_unique<State>(rate, channels, length, tuning, std::move(fft).value());
}

/// Releases the analyser.
KeyAnalyzer::~KeyAnalyzer() = default;

/// Moves an analyser.
KeyAnalyzer::KeyAnalyzer(KeyAnalyzer&& other) noexcept = default;

/// Moves an analyser into this one.
KeyAnalyzer& KeyAnalyzer::operator=(KeyAnalyzer&& other) noexcept = default;

/// Adds interleaved audio to the chromagram.
void KeyAnalyzer::add(std::span<const float> interleaved) {
    State& s = *s_;
    s.framer.add(interleaved, [&s](std::span<const float> frame) { s.add_frame(frame); });
}

/// Gives the chromagram so far, scaled so the largest value is 1.
std::array<double, 12> KeyAnalyzer::chroma() const noexcept {
    std::array<double, 12> out = s_->chroma;
    const double peak = *std::max_element(out.begin(), out.end());
    if (peak > 0.0) {
        for (double& v : out) {
            v /= peak;
        }
    }
    return out;
}

/// Gives the key and starts again.
std::optional<KeyEstimate> KeyAnalyzer::finish() {
    const std::array<double, 12> c = chroma();
    const bool any = s_->frames > 0;
    s_->chroma = {};
    s_->frames = 0;
    if (!any) {
        return std::nullopt;
    }
    return key_of_chroma(c);
}

/// Gives the key whose profile correlates best with a chromagram.
std::optional<KeyEstimate> key_of_chroma(const std::array<double, 12>& chroma) {
    const auto [lo, hi] = std::minmax_element(chroma.begin(), chroma.end());
    if (!(*hi - *lo > 1e-9)) {
        return std::nullopt;
    }
    KeyEstimate result;
    for (int tonic = 0; tonic < 12; ++tonic) {
        result.scores[static_cast<std::size_t>(tonic)] = correlation(chroma, major_profile, tonic);
        result.scores[static_cast<std::size_t>(12 + tonic)] = correlation(chroma, minor_profile, tonic);
    }
    std::size_t best = 0;
    for (std::size_t i = 1; i < result.scores.size(); ++i) {
        if (result.scores[i] > result.scores[best]) {
            best = i;
        }
    }
    double second = -1.0;
    for (std::size_t i = 0; i < result.scores.size(); ++i) {
        if (i != best) {
            second = std::max(second, result.scores[i]);
        }
    }
    result.key = Key{static_cast<int>(best % 12), best < 12 ? Mode::major : Mode::minor};
    const double top = result.scores[best];
    result.confidence = top > 0.0 ? std::clamp((top - second) / top, 0.0, 1.0) : 0.0;
    return result;
}

}  // namespace dc::analysis
