// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/vocals.hpp>

#include <deckcast/base/types.hpp>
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
constexpr f64 frame_seconds = 0.085;

/// The pitch candidates for each octave: 1/8 semitone steps.
constexpr f64 steps_per_octave = 96.0;

/// The highest frequency that the harmonic sum uses.
constexpr f64 max_harmonic_hz = 4000.0;

/// The most harmonics that the harmonic sum uses.
constexpr int max_harmonics = 10;

/// The weight of each harmonic, relative to the one below it.
constexpr f32 harmonic_decay = 0.85F;

/// The half length of the pitch movement window, in seconds.
constexpr f64 movement_half_s = 0.2;

/// The length of the history that removes held sounds, in seconds.
constexpr f64 history_s = 0.5;

/// A pitch change larger than this (in cents) is a new note or an octave error, not movement.
constexpr f64 max_step_cents = 150.0;

/// Gives the value at a fraction of a sorted copy of values (0.5 is the median).
f32 quantile(std::vector<f32> values, f64 fraction) {
    if (values.empty()) {
        return 0.0F;
    }
    const auto at = static_cast<usize>(std::clamp(fraction, 0.0, 1.0) * static_cast<f64>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<ssize>(at), values.end());
    return values[at];
}

/// Gives the mean of values in a moving window of 2 × half + 1 values.
std::vector<f32> moving_mean(const std::vector<f32>& values, usize half) {
    const usize n = values.size();
    std::vector<f64> prefix(n + 1, 0.0);
    for (usize i = 0; i < n; ++i) {
        prefix[i + 1] = prefix[i] + values[i];
    }
    std::vector<f32> out(n);
    for (usize i = 0; i < n; ++i) {
        const usize from = i > half ? i - half : 0;
        const usize to = std::min(n, i + half + 1);
        out[i] = static_cast<f32>((prefix[to] - prefix[from]) / static_cast<f64>(to - from));
    }
    return out;
}

}  // namespace

/// Gives the 90th percentile of the activity in a time range.
f32 vocal_level(const VocalActivity& activity, f64 from_s, f64 to_s) {
    if (!(activity.values_per_second > 0.0) || !(to_s > from_s)) {
        return 0.0F;
    }
    const auto n = static_cast<f64>(activity.values.size());
    const auto first = static_cast<usize>(std::clamp(std::floor(from_s * activity.values_per_second), 0.0, n));
    const auto last = static_cast<usize>(std::clamp(std::ceil(to_s * activity.values_per_second), 0.0, n));
    if (last <= first) {
        return 0.0F;
    }
    return quantile(std::vector<f32>(activity.values.begin() + static_cast<ssize>(first),
                                     activity.values.begin() + static_cast<ssize>(last)),
                    0.9);
}

/// The analysis state: the framer, the FFT, the pitch candidates and the result of each frame.
struct VocalAnalyzer::State {
    /// One bin of the harmonic sum of a pitch candidate.
    struct Tap {
        u32 bin;     ///< The FFT bin below the harmonic.
        f32 weight;  ///< The weight of the harmonic, divided by the sum of the weights.
    };

    f64 rate;
    usize channels;
    usize length;
    usize hop;
    VocalOptions options;
    detail::MonoFramer framer;
    dsp::RealFft fft;
    std::vector<f32> window;
    std::vector<f32> frame;
    std::vector<f32> magnitudes;
    usize used_bins;             ///< The bins up to max_harmonic_hz, and two more.
    usize history_frames;        ///< The frame count of the history.
    std::vector<f32> history;    ///< The magnitudes of the last frames, history_frames × used_bins.
    usize history_next{0};       ///< The row of the history that the next frame replaces.
    usize history_count{0};      ///< The count of rows that have data.
    std::vector<u32> tap_start;  ///< The first tap of each candidate; one more value at the end.
    std::vector<Tap> taps;
    std::vector<f32> scores;
    f32 silence_rms;
    std::vector<f32> pitch_cents;  ///< The pitch of each frame in cents above min_f0, or NaN.
    std::vector<f32> harmonicity;  ///< From 0 to 1 for each frame: how clear the pitch is.

    /// Makes the state and the taps of each pitch candidate.
    State(f64 sample_rate, usize channel_count, usize frame_length, const VocalOptions& o, dsp::RealFft&& transform)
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
                             static_cast<usize>(max_harmonic_hz * static_cast<f64>(frame_length) / rate) + 3)),
          history_frames(std::max<usize>(1, static_cast<usize>(history_s * rate / static_cast<f64>(frame_length / 4)))),
          history(history_frames * used_bins, 0.0F),
          silence_rms(static_cast<f32>(std::pow(10.0, o.silence_dbfs / 20.0))) {
        const f64 bin_hz = rate / static_cast<f64>(length);
        const f64 low = std::max(options.min_f0_hz, 2.0 * bin_hz);
        const f64 high = std::max(options.max_f0_hz, low * 1.5);
        const auto count = static_cast<usize>(std::log2(high / low) * steps_per_octave) + 1;
        for (usize c = 0; c < count; ++c) {
            tap_start.push_back(static_cast<u32>(taps.size()));
            const f64 f0 = low * std::exp2(static_cast<f64>(c) / steps_per_octave);
            const usize first = taps.size();
            f32 sum = 0.0F;
            f32 w = 1.0F;
            for (int h = 1; h <= max_harmonics; ++h) {
                const f64 f = f0 * h;
                const f64 bin = f / bin_hz;
                if (f > max_harmonic_hz || bin + 1.0 >= static_cast<f64>(magnitudes.size())) {
                    break;
                }
                taps.push_back(Tap{static_cast<u32>(bin), w});
                sum += w;
                w *= harmonic_decay;
            }
            for (usize t = first; t < taps.size(); ++t) {
                taps[t].weight /= sum;
            }
        }
        tap_start.push_back(static_cast<u32>(taps.size()));
        scores.resize(count);
    }

    /// Gives the frequency of the spectral peak near a bin, with a parabola through three bins.
    [[nodiscard]] f64 peak_hz(usize bin, f64 bin_hz) const noexcept {
        usize k = bin;
        for (usize j = bin > 1 ? bin - 1 : 1; j <= bin + 1 && j + 1 < magnitudes.size(); ++j) {
            if (magnitudes[j] > magnitudes[k]) {
                k = j;
            }
        }
        if (k < 1 || k + 1 >= magnitudes.size()) {
            return static_cast<f64>(k) * bin_hz;
        }
        const f64 a = std::log(magnitudes[k - 1] + 1e-9);
        const f64 b = std::log(magnitudes[k] + 1e-9);
        const f64 c = std::log(magnitudes[k + 1] + 1e-9);
        const f64 den = a - 2.0 * b + c;
        const f64 offset = std::fabs(den) > 1e-12 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
        return (static_cast<f64>(k) + offset) * bin_hz;
    }

    /// Removes the held sounds (a pad, a long synth note): each bin keeps only the part of its
    /// magnitude that is above the lowest magnitude of the bin in the history. A voice moves its
    /// pitch, so its partials are not in the same bins all the time and most of them stay. Gives
    /// the part of the magnitude that stays, from 0 to 1.
    [[nodiscard]] f32 remove_held() noexcept {
        f64 before = 0.0;
        f64 after = 0.0;
        f32* const row = history.data() + history_next * used_bins;
        for (usize k = 0; k < used_bins; ++k) {
            f32 floor = history_count > 0 ? HUGE_VALF : 0.0F;
            for (usize r = 0; r < history_count; ++r) {
                floor = std::min(floor, history[r * used_bins + k]);
            }
            const f32 m = magnitudes[k];
            row[k] = m;
            magnitudes[k] = m > floor ? m - floor : 0.0F;
            before += m;
            after += magnitudes[k];
        }
        history_next = (history_next + 1) % history_frames;
        history_count = std::min(history_count + 1, history_frames);
        return before > 0.0 ? static_cast<f32>(after / before) : 0.0F;
    }

    /// Finds the pitch and the harmonicity of one frame.
    void add_frame(std::span<const f32> samples) {
        f64 energy = 0.0;
        for (usize i = 0; i < length; ++i) {
            energy += static_cast<f64>(samples[i]) * samples[i];
            frame[i] = samples[i] * window[i];
        }
        const auto rms = static_cast<f32>(std::sqrt(energy / static_cast<f64>(length)));
        if (rms < silence_rms) {
            pitch_cents.push_back(std::numeric_limits<f32>::quiet_NaN());
            harmonicity.push_back(0.0F);
            return;
        }
        fft.magnitudes(frame, magnitudes);
        const f32 moving = remove_held();
        // The harmonic sum of each candidate. The larger of two neighbour bins finds a harmonic
        // that is between bins.
        f64 total = 0.0;
        usize best = 0;
        for (usize c = 0; c + 1 < tap_start.size(); ++c) {
            f32 s = 0.0F;
            for (u32 t = tap_start[c]; t < tap_start[c + 1]; ++t) {
                const Tap tap = taps[t];
                s += tap.weight * std::max(magnitudes[tap.bin], magnitudes[tap.bin + 1]);
            }
            scores[c] = s;
            total += s;
            if (s > scores[best]) {
                best = c;
            }
        }
        const f64 mean = total / static_cast<f64>(scores.size());
        const f64 ratio = mean > 1e-12 ? scores[best] / mean : 0.0;
        // A frame where most of the sound is held has no new pitch to measure.
        const f64 new_part = std::clamp((static_cast<f64>(moving) - 0.15) / 0.2, 0.0, 1.0);
        harmonicity.push_back(static_cast<f32>(new_part * std::clamp((ratio - 1.4) / 1.2, 0.0, 1.0)));

        // A finer pitch from the peaks of the first four harmonics.
        const f64 bin_hz = rate / static_cast<f64>(length);
        const f64 low = std::max(options.min_f0_hz, 2.0 * bin_hz);
        const f64 f0 = low * std::exp2(static_cast<f64>(best) / steps_per_octave);
        f64 sum = 0.0;
        f64 weights = 0.0;
        for (int h = 1; h <= 4; ++h) {
            const auto bin = static_cast<usize>(std::lround(f0 * h / bin_hz));
            if (bin + 1 >= magnitudes.size()) {
                break;
            }
            const f64 w = magnitudes[bin];
            sum += w * peak_hz(bin, bin_hz) / h;
            weights += w;
        }
        const f64 fine = weights > 0.0 ? sum / weights : f0;
        pitch_cents.push_back(static_cast<f32>(1200.0 * std::log2(fine / low)));
    }

    /// Gives the vocal activity of each frame: harmonicity × pitch movement, then a moving mean.
    [[nodiscard]] std::vector<f32> activity() const {
        const usize n = pitch_cents.size();
        const f64 fps = rate / static_cast<f64>(hop);
        const auto half = static_cast<usize>(std::lround(movement_half_s * fps));
        std::vector<f32> raw(n, 0.0F);
        std::vector<f32> steps;
        for (usize i = 0; i < n; ++i) {
            if (harmonicity[i] <= 0.0F) {
                continue;
            }
            const usize from = i > half ? i - half : 0;
            const usize to = std::min(n, i + half + 1);
            steps.clear();
            usize voiced = 0;
            for (usize j = from; j < to; ++j) {
                if (harmonicity[j] > 0.3F) {
                    ++voiced;
                    if (j > from && harmonicity[j - 1] > 0.3F) {
                        const f32 step = std::fabs(pitch_cents[j] - pitch_cents[j - 1]);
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
            const f32 movement = std::clamp((quantile(steps, 0.5) - 3.0F) / 10.0F, 0.0F, 1.0F);
            raw[i] = harmonicity[i] * movement;
        }
        const auto smooth = static_cast<usize>(std::lround(options.smoothing_s * fps / 2.0));
        return moving_mean(raw, smooth);
    }
};

/// Makes an analyser with frames of about 85 ms and quarter-frame hops.
VocalAnalyzer::VocalAnalyzer(f64 sample_rate, usize channels, const VocalOptions& options) {
    const f64 rate = std::max(sample_rate, 8000.0);
    const usize length = dsp::RealFft::next_valid_size(static_cast<usize>(rate * frame_seconds));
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
void VocalAnalyzer::add(std::span<const f32> interleaved) {
    State& s = *s_;
    s.framer.add(interleaved, [&s](std::span<const f32> frame) { s.add_frame(frame); });
}

/// Gives the vocal activity and starts again.
VocalActivity VocalAnalyzer::finish() {
    State& s = *s_;
    VocalActivity result;
    result.values_per_second = s.rate / static_cast<f64>(s.hop);
    // Value i is for the centre of frame i; move it back to the start of the frame's first hop, so
    // that value i is at time i / values_per_second.
    auto values = s.activity();
    const usize lead = s.length / s.hop / 2;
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
VocalActivity vocal_activity_from_stem(std::span<const f32> interleaved, f64 sample_rate, usize channels) {
    VocalActivity result;
    if (!(sample_rate > 0.0) || channels == 0) {
        return result;
    }
    constexpr f64 rate = 50.0;
    result.values_per_second = rate;
    const auto hop = std::max<usize>(1, static_cast<usize>(sample_rate / rate)) * channels;
    for (usize at = 0; at + hop <= interleaved.size(); at += hop) {
        f64 energy = 0.0;
        for (usize i = at; i < at + hop; ++i) {
            energy += static_cast<f64>(interleaved[i]) * interleaved[i];
        }
        const f64 db = 10.0 * std::log10(energy / static_cast<f64>(hop) + 1e-20);
        result.values.push_back(static_cast<f32>(std::clamp((db + 45.0) / 15.0, 0.0, 1.0)));
    }
    return result;
}

}  // namespace dc::analysis
