// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/key_detection.hpp>

#include <deckcast/base/types.hpp>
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
constexpr std::array<f64, 12> major_profile = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};

/// The minor key profile of Krumhansl and Kessler (1982), from the tonic up.
constexpr std::array<f64, 12> minor_profile = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};

/// The lowest MIDI note that the chromagram uses (E2, 82 Hz). Lower notes are too close together
/// for the frequency resolution.
constexpr f64 lowest_note = 40.0;

/// The highest MIDI note that the chromagram uses (C7, 2093 Hz). Higher energy is mostly overtones.
constexpr f64 highest_note = 96.0;

/// The frame length in seconds: about 5.5 Hz for each FFT bin.
constexpr f64 frame_seconds = 0.18;

/// Gives the Pearson correlation of a chromagram with a profile that starts at a tonic.
f64 correlation(const std::array<f64, 12>& chroma, const std::array<f64, 12>& profile, int tonic) {
    const f64 mean_c = std::accumulate(chroma.begin(), chroma.end(), 0.0) / 12.0;
    const f64 mean_p = std::accumulate(profile.begin(), profile.end(), 0.0) / 12.0;
    f64 cov = 0.0;
    f64 var_c = 0.0;
    f64 var_p = 0.0;
    for (int pc = 0; pc < 12; ++pc) {
        const f64 c = chroma[static_cast<usize>(pc)] - mean_c;
        const f64 p = profile[static_cast<usize>(((pc - tonic) % 12 + 12) % 12)] - mean_p;
        cov += c * p;
        var_c += c * c;
        var_p += p * p;
    }
    return var_c > 0.0 ? cov / std::sqrt(var_c * var_p) : 0.0;
}

}  // namespace

/// The analysis state: the framer, the FFT, the bin weights and the chromagram.
struct KeyAnalyzer::State {
    usize length;
    detail::MonoFramer framer;
    dsp::RealFft fft;
    std::vector<f32> window;
    std::vector<f32> frame;
    std::vector<f32> magnitudes;
    std::vector<int> bin_pitch_class;  ///< The pitch class of each bin, or -1 when the bin is not used.
    std::vector<f32> bin_weight;       ///< The weight of each bin: 1 at a note centre, 0 between notes.
    std::array<f64, 12> chroma{};
    usize frames{0};

    /// Makes the state for a frame length and the weights of the bins.
    State(f64 rate, usize channels, usize frame_length, f64 tuning_hz, dsp::RealFft&& transform)
        : length(frame_length),
          framer(channels, frame_length, frame_length / 2),
          fft(std::move(transform)),
          window(dsp::hann_window(frame_length)),
          frame(frame_length),
          magnitudes(frame_length / 2 + 1),
          bin_pitch_class(frame_length / 2 + 1, -1),
          bin_weight(frame_length / 2 + 1, 0.0F) {
        for (usize k = 1; k < magnitudes.size(); ++k) {
            const f64 freq = static_cast<f64>(k) * rate / static_cast<f64>(frame_length);
            const f64 note = 69.0 + 12.0 * std::log2(freq / tuning_hz);
            if (note < lowest_note || note > highest_note) {
                continue;
            }
            const f64 nearest = std::round(note);
            const f64 c = std::cos(std::numbers::pi * (note - nearest));
            bin_pitch_class[k] = static_cast<int>(nearest) % 12;
            bin_weight[k] = static_cast<f32>(c * c);
        }
    }

    /// Adds one frame to the chromagram. Each frame has the same total weight, so quiet parts of
    /// the track count as much as loud parts.
    void add_frame(std::span<const f32> samples) {
        for (usize i = 0; i < length; ++i) {
            frame[i] = samples[i] * window[i];
        }
        fft.magnitudes(frame, magnitudes);
        std::array<f64, 12> c{};
        for (usize k = 1; k < magnitudes.size(); ++k) {
            if (bin_pitch_class[k] >= 0) {
                c[static_cast<usize>(bin_pitch_class[k])] += static_cast<f64>(bin_weight[k]) * magnitudes[k];
            }
        }
        const f64 peak = *std::max_element(c.begin(), c.end());
        if (peak > 1e-6) {
            for (usize pc = 0; pc < 12; ++pc) {
                chroma[pc] += c[pc] / peak;
            }
            ++frames;
        }
    }
};

/// Makes an analyser with frames of about 0.18 s and half-frame hops.
KeyAnalyzer::KeyAnalyzer(f64 sample_rate, usize channels, const KeyOptions& options) {
    const f64 rate = std::max(sample_rate, 1000.0);
    const usize length = dsp::RealFft::next_valid_size(static_cast<usize>(rate * frame_seconds));
    auto fft = dsp::RealFft::create(length);
    const f64 tuning = options.tuning_hz > 0.0 ? options.tuning_hz : 440.0;
    s_ = std::make_unique<State>(rate, channels, length, tuning, std::move(fft).value());
}

/// Releases the analyser.
KeyAnalyzer::~KeyAnalyzer() = default;

/// Moves an analyser.
KeyAnalyzer::KeyAnalyzer(KeyAnalyzer&& other) noexcept = default;

/// Moves an analyser into this one.
KeyAnalyzer& KeyAnalyzer::operator=(KeyAnalyzer&& other) noexcept = default;

/// Adds interleaved audio to the chromagram.
void KeyAnalyzer::add(std::span<const f32> interleaved) {
    State& s = *s_;
    s.framer.add(interleaved, [&s](std::span<const f32> frame) { s.add_frame(frame); });
}

/// Gives the chromagram so far, scaled so the largest value is 1.
std::array<f64, 12> KeyAnalyzer::chroma() const noexcept {
    std::array<f64, 12> out = s_->chroma;
    const f64 peak = *std::max_element(out.begin(), out.end());
    if (peak > 0.0) {
        for (f64& v : out) {
            v /= peak;
        }
    }
    return out;
}

/// Gives the key and starts again.
std::optional<KeyEstimate> KeyAnalyzer::finish() {
    const std::array<f64, 12> c = chroma();
    const bool any = s_->frames > 0;
    s_->chroma = {};
    s_->frames = 0;
    if (!any) {
        return std::nullopt;
    }
    return key_of_chroma(c);
}

/// Gives the key whose profile correlates best with a chromagram.
std::optional<KeyEstimate> key_of_chroma(const std::array<f64, 12>& chroma) {
    const auto [lo, hi] = std::minmax_element(chroma.begin(), chroma.end());
    if (!(*hi - *lo > 1e-9)) {
        return std::nullopt;
    }
    KeyEstimate result;
    for (int tonic = 0; tonic < 12; ++tonic) {
        result.scores[static_cast<usize>(tonic)] = correlation(chroma, major_profile, tonic);
        result.scores[static_cast<usize>(12 + tonic)] = correlation(chroma, minor_profile, tonic);
    }
    usize best = 0;
    for (usize i = 1; i < result.scores.size(); ++i) {
        if (result.scores[i] > result.scores[best]) {
            best = i;
        }
    }
    f64 second = -1.0;
    for (usize i = 0; i < result.scores.size(); ++i) {
        if (i != best) {
            second = std::max(second, result.scores[i]);
        }
    }
    result.key = Key{static_cast<int>(best % 12), best < 12 ? Mode::major : Mode::minor};
    const f64 top = result.scores[best];
    result.confidence = top > 0.0 ? std::clamp((top - second) / top, 0.0, 1.0) : 0.0;
    return result;
}

}  // namespace dc::analysis
