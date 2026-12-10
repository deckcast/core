// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/vocals.hpp>

#include <deckcast/dsp/fft.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

#include "framer.hpp"

namespace dc::analysis {

namespace {

/// The frame length in seconds: about 11 Hz for each FFT bin at 44.1 kHz.
constexpr double frame_seconds = 0.085;

/// The pitch candidates for each octave: 1/8 semitone steps.
constexpr double steps_per_octave = 96.0;

/// The highest frequency that the harmonic sum uses.
constexpr double max_harmonic_hz = 4000.0;

/// The most harmonics that the harmonic sum uses.
constexpr int max_harmonics = 10;

/// The weight of each harmonic, relative to the one below it.
constexpr float harmonic_decay = 0.85F;

/// The half length of the pitch movement window, in seconds.
constexpr double movement_half_s = 0.2;

/// The length of the history that removes held sounds, in seconds.
constexpr double history_s = 0.5;

/// A pitch change larger than this (in cents) is a new note or an octave error, not movement.
constexpr double max_step_cents = 150.0;

/// Gives the value at a fraction of a sorted copy of values (0.5 is the median).
float quantile(std::vector<float> values, double fraction) {
    if (values.empty()) {
        return 0.0F;
    }
    const auto at = static_cast<std::size_t>(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(at), values.end());
    return values[at];
}

/// Gives the mean of values in a moving window of 2 × half + 1 values.
std::vector<float> moving_mean(const std::vector<float>& values, std::size_t half) {
    const std::size_t n = values.size();
    std::vector<double> prefix(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        prefix[i + 1] = prefix[i] + values[i];
    }
    std::vector<float> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t from = i > half ? i - half : 0;
        const std::size_t to = std::min(n, i + half + 1);
        out[i] = static_cast<float>((prefix[to] - prefix[from]) / static_cast<double>(to - from));
    }
    return out;
}

}  // namespace

/// Gives the 90th percentile of the activity in a time range.
float vocal_level(const VocalActivity& activity, double from_s, double to_s) {
    if (!(activity.values_per_second > 0.0) || !(to_s > from_s)) {
        return 0.0F;
    }
    const auto n = static_cast<double>(activity.values.size());
    const auto first = static_cast<std::size_t>(std::clamp(std::floor(from_s * activity.values_per_second), 0.0, n));
    const auto last = static_cast<std::size_t>(std::clamp(std::ceil(to_s * activity.values_per_second), 0.0, n));
    if (last <= first) {
        return 0.0F;
    }
    return quantile(std::vector<float>(activity.values.begin() + static_cast<std::ptrdiff_t>(first),
                                       activity.values.begin() + static_cast<std::ptrdiff_t>(last)),
                    0.9);
}

/// The analysis state: the framer, the FFT, the pitch candidates and the result of each frame.
struct VocalAnalyzer::State {
    /// One bin of the harmonic sum of a pitch candidate.
    struct Tap {
        std::uint32_t bin;  ///< The FFT bin below the harmonic.
        float weight;       ///< The weight of the harmonic, divided by the sum of the weights.
    };

    double rate;
    std::size_t channels;
    std::size_t length;
    std::size_t hop;
    VocalOptions options;
    detail::MonoFramer framer;
    dsp::RealFft fft;
    std::vector<float> window;
    std::vector<float> frame;
    std::vector<float> magnitudes;
    std::size_t used_bins;                 ///< The bins up to max_harmonic_hz, and two more.
    std::size_t history_frames;            ///< The frame count of the history.
    std::vector<float> history;            ///< The magnitudes of the last frames, history_frames × used_bins.
    std::size_t history_next{0};           ///< The row of the history that the next frame replaces.
    std::size_t history_count{0};          ///< The count of rows that have data.
    std::vector<std::uint32_t> tap_start;  ///< The first tap of each candidate; one more value at the end.
    std::vector<Tap> taps;
    std::vector<float> scores;
    float silence_rms;
    std::vector<float> pitch_cents;  ///< The pitch of each frame in cents above min_f0, or NaN.
    std::vector<float> harmonicity;  ///< From 0 to 1 for each frame: how clear the pitch is.

    /// Makes the state and the taps of each pitch candidate.
    State(double sample_rate, std::size_t channel_count, std::size_t frame_length, const VocalOptions& o,
          dsp::RealFft&& transform)
        : rate(sample_rate),
          channels(channel_count),
          length(frame_length),
          hop(frame_length / 4),
          options(o),
          framer(channel_count, frame_length, frame_length / 4),
          fft(std::move(transform)),
          window(dsp::hann_window(frame_length)),
          frame(frame_length),
          magnitudes(frame_length / 2 + 1),
          used_bins(std::min(magnitudes.size(),
                             static_cast<std::size_t>(max_harmonic_hz * static_cast<double>(frame_length) / rate) + 3)),
          history_frames(std::max<std::size_t>(
              1, static_cast<std::size_t>(history_s * rate / static_cast<double>(frame_length / 4)))),
          history(history_frames * used_bins, 0.0F),
          silence_rms(static_cast<float>(std::pow(10.0, o.silence_dbfs / 20.0))) {
        const double bin_hz = rate / static_cast<double>(length);
        const double low = std::max(options.min_f0_hz, 2.0 * bin_hz);
        const double high = std::max(options.max_f0_hz, low * 1.5);
        const auto count = static_cast<std::size_t>(std::log2(high / low) * steps_per_octave) + 1;
        for (std::size_t c = 0; c < count; ++c) {
            tap_start.push_back(static_cast<std::uint32_t>(taps.size()));
            const double f0 = low * std::exp2(static_cast<double>(c) / steps_per_octave);
            const std::size_t first = taps.size();
            float sum = 0.0F;
            float w = 1.0F;
            for (int h = 1; h <= max_harmonics; ++h) {
                const double f = f0 * h;
                const double bin = f / bin_hz;
                if (f > max_harmonic_hz || bin + 1.0 >= static_cast<double>(magnitudes.size())) {
                    break;
                }
                taps.push_back(Tap{static_cast<std::uint32_t>(bin), w});
                sum += w;
                w *= harmonic_decay;
            }
            for (std::size_t t = first; t < taps.size(); ++t) {
                taps[t].weight /= sum;
            }
        }
        tap_start.push_back(static_cast<std::uint32_t>(taps.size()));
        scores.resize(count);
    }

    /// Gives the frequency of the spectral peak near a bin, with a parabola through three bins.
    [[nodiscard]] double peak_hz(std::size_t bin, double bin_hz) const noexcept {
        std::size_t k = bin;
        for (std::size_t j = bin > 1 ? bin - 1 : 1; j <= bin + 1 && j + 1 < magnitudes.size(); ++j) {
            if (magnitudes[j] > magnitudes[k]) {
                k = j;
            }
        }
        if (k < 1 || k + 1 >= magnitudes.size()) {
            return static_cast<double>(k) * bin_hz;
        }
        const double a = std::log(magnitudes[k - 1] + 1e-9);
        const double b = std::log(magnitudes[k] + 1e-9);
        const double c = std::log(magnitudes[k + 1] + 1e-9);
        const double den = a - 2.0 * b + c;
        const double offset = std::fabs(den) > 1e-12 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
        return (static_cast<double>(k) + offset) * bin_hz;
    }

    /// Removes the held sounds (a pad, a long synth note): each bin keeps only the part of its
    /// magnitude that is above the lowest magnitude of the bin in the history. A voice moves its
    /// pitch, so its partials are not in the same bins all the time and most of them stay. Gives
    /// the part of the magnitude that stays, from 0 to 1.
    [[nodiscard]] float remove_held() noexcept {
        double before = 0.0;
        double after = 0.0;
        float* const row = history.data() + history_next * used_bins;
        for (std::size_t k = 0; k < used_bins; ++k) {
            float floor = history_count > 0 ? HUGE_VALF : 0.0F;
            for (std::size_t r = 0; r < history_count; ++r) {
                floor = std::min(floor, history[r * used_bins + k]);
            }
            const float m = magnitudes[k];
            row[k] = m;
            magnitudes[k] = m > floor ? m - floor : 0.0F;
            before += m;
            after += magnitudes[k];
        }
        history_next = (history_next + 1) % history_frames;
        history_count = std::min(history_count + 1, history_frames);
        return before > 0.0 ? static_cast<float>(after / before) : 0.0F;
    }

    /// Finds the pitch and the harmonicity of one frame.
    void add_frame(std::span<const float> samples) {
        double energy = 0.0;
        for (std::size_t i = 0; i < length; ++i) {
            energy += static_cast<double>(samples[i]) * samples[i];
            frame[i] = samples[i] * window[i];
        }
        const auto rms = static_cast<float>(std::sqrt(energy / static_cast<double>(length)));
        if (rms < silence_rms) {
            pitch_cents.push_back(std::numeric_limits<float>::quiet_NaN());
            harmonicity.push_back(0.0F);
            return;
        }
        fft.magnitudes(frame, magnitudes);
        const float moving = remove_held();
        // The harmonic sum of each candidate. The larger of two neighbour bins finds a harmonic
        // that is between bins.
        double total = 0.0;
        std::size_t best = 0;
        for (std::size_t c = 0; c + 1 < tap_start.size(); ++c) {
            float s = 0.0F;
            for (std::uint32_t t = tap_start[c]; t < tap_start[c + 1]; ++t) {
                const Tap tap = taps[t];
                s += tap.weight * std::max(magnitudes[tap.bin], magnitudes[tap.bin + 1]);
            }
            scores[c] = s;
            total += s;
            if (s > scores[best]) {
                best = c;
            }
        }
        const double mean = total / static_cast<double>(scores.size());
        const double ratio = mean > 1e-12 ? scores[best] / mean : 0.0;
        // A frame where most of the sound is held has no new pitch to measure.
        const double new_part = std::clamp((static_cast<double>(moving) - 0.15) / 0.2, 0.0, 1.0);
        harmonicity.push_back(static_cast<float>(new_part * std::clamp((ratio - 1.4) / 1.2, 0.0, 1.0)));

        // A finer pitch from the peaks of the first four harmonics.
        const double bin_hz = rate / static_cast<double>(length);
        const double low = std::max(options.min_f0_hz, 2.0 * bin_hz);
        const double f0 = low * std::exp2(static_cast<double>(best) / steps_per_octave);
        double sum = 0.0;
        double weights = 0.0;
        for (int h = 1; h <= 4; ++h) {
            const auto bin = static_cast<std::size_t>(std::lround(f0 * h / bin_hz));
            if (bin + 1 >= magnitudes.size()) {
                break;
            }
            const double w = magnitudes[bin];
            sum += w * peak_hz(bin, bin_hz) / h;
            weights += w;
        }
        const double fine = weights > 0.0 ? sum / weights : f0;
        pitch_cents.push_back(static_cast<float>(1200.0 * std::log2(fine / low)));
    }

    /// Gives the vocal activity of each frame: harmonicity × pitch movement, then a moving mean.
    [[nodiscard]] std::vector<float> activity() const {
        const std::size_t n = pitch_cents.size();
        const double fps = rate / static_cast<double>(hop);
        const auto half = static_cast<std::size_t>(std::lround(movement_half_s * fps));
        std::vector<float> raw(n, 0.0F);
        std::vector<float> steps;
        for (std::size_t i = 0; i < n; ++i) {
            if (harmonicity[i] <= 0.0F) {
                continue;
            }
            const std::size_t from = i > half ? i - half : 0;
            const std::size_t to = std::min(n, i + half + 1);
            steps.clear();
            std::size_t voiced = 0;
            for (std::size_t j = from; j < to; ++j) {
                if (harmonicity[j] > 0.3F) {
                    ++voiced;
                    if (j > from && harmonicity[j - 1] > 0.3F) {
                        const float step = std::fabs(pitch_cents[j] - pitch_cents[j - 1]);
                        if (step < max_step_cents) {
                            steps.push_back(step);
                        }
                    }
                }
            }
            // A voice has a continuous pitch: most frames are near the pitch of the frame before.
            // Noise and drum hits have a random pitch that jumps.
            if (2 * voiced < to - from || 2 * steps.size() < to - from) {
                continue;
            }
            const float movement = std::clamp((quantile(steps, 0.5) - 3.0F) / 10.0F, 0.0F, 1.0F);
            raw[i] = harmonicity[i] * movement;
        }
        const auto smooth = static_cast<std::size_t>(std::lround(options.smoothing_s * fps / 2.0));
        return moving_mean(raw, smooth);
    }
};

/// Makes an analyser with frames of about 85 ms and quarter-frame hops.
VocalAnalyzer::VocalAnalyzer(double sample_rate, std::size_t channels, const VocalOptions& options) {
    const double rate = std::max(sample_rate, 8000.0);
    const std::size_t length = dsp::RealFft::next_valid_size(static_cast<std::size_t>(rate * frame_seconds));
    auto fft = dsp::RealFft::create(length);
    s_ = std::make_unique<State>(rate, channels, length, options, std::move(fft).value());
}

/// Releases the analyser.
VocalAnalyzer::~VocalAnalyzer() = default;

/// Moves an analyser.
VocalAnalyzer::VocalAnalyzer(VocalAnalyzer&& other) noexcept = default;

/// Moves an analyser into this one.
VocalAnalyzer& VocalAnalyzer::operator=(VocalAnalyzer&& other) noexcept = default;

/// Adds interleaved audio to the analysis.
void VocalAnalyzer::add(std::span<const float> interleaved) {
    State& s = *s_;
    s.framer.add(interleaved, [&s](std::span<const float> frame) { s.add_frame(frame); });
}

/// Gives the vocal activity and starts again.
VocalActivity VocalAnalyzer::finish() {
    State& s = *s_;
    VocalActivity result;
    result.values_per_second = s.rate / static_cast<double>(s.hop);
    // Value i is for the centre of frame i; move it back to the start of the frame's first hop, so
    // that value i is at time i / values_per_second.
    auto values = s.activity();
    const std::size_t lead = s.length / s.hop / 2;
    result.values.assign(lead, 0.0F);
    result.values.insert(result.values.end(), values.begin(), values.end());
    s.pitch_cents.clear();
    s.harmonicity.clear();
    std::fill(s.history.begin(), s.history.end(), 0.0F);
    s.history_next = 0;
    s.history_count = 0;
    s.framer = detail::MonoFramer(s.channels, s.length, s.hop);
    return result;
}

/// Gives the vocal activity of a vocal stem from its RMS level.
VocalActivity vocal_activity_from_stem(std::span<const float> interleaved, double sample_rate, std::size_t channels) {
    VocalActivity result;
    if (!(sample_rate > 0.0) || channels == 0) {
        return result;
    }
    constexpr double rate = 50.0;
    result.values_per_second = rate;
    const auto hop = std::max<std::size_t>(1, static_cast<std::size_t>(sample_rate / rate)) * channels;
    for (std::size_t at = 0; at + hop <= interleaved.size(); at += hop) {
        double energy = 0.0;
        for (std::size_t i = at; i < at + hop; ++i) {
            energy += static_cast<double>(interleaved[i]) * interleaved[i];
        }
        const double db = 10.0 * std::log10(energy / static_cast<double>(hop) + 1e-20);
        result.values.push_back(static_cast<float>(std::clamp((db + 45.0) / 15.0, 0.0, 1.0)));
    }
    return result;
}

}  // namespace dc::analysis
