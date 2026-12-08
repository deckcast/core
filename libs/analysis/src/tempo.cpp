// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/tempo.hpp>

#include <deckcast/dsp/fft.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

#include "framer.hpp"

namespace dc::analysis {

namespace {

/// The count of onset values each second.
constexpr double frames_per_second = 100.0;

/// The shortest audio that gives a tempo, in seconds.
constexpr double min_seconds = 4.0;

/// The tempo that the autocorrelation prefers when two tempos score the same (Ellis 2007).
constexpr double preferred_bpm = 120.0;

/// The width of the tempo preference, in octaves.
constexpr double preference_octaves = 1.0;

/// How strongly the beat tracker keeps the beats at the tempo (Ellis 2007: "tightness").
constexpr double tightness = 100.0;

/// The upper limit of the low band, where the kick drum of most dance music is.
constexpr double low_band_hz = 200.0;

/// The factor of the log compression of the spectrum.
constexpr float compression = 1000.0F;

/// Removes the local mean (over about 0.5 s) and scales the values to a standard deviation of 1.
/// It gives false when the values do not change (for example silence).
bool normalise(std::vector<double>& values) {
    const std::size_t n = values.size();
    const std::size_t half = 25;
    std::vector<double> prefix(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        prefix[i + 1] = prefix[i] + values[i];
    }
    std::vector<double> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t from = i > half ? i - half : 0;
        const std::size_t to = std::min(n, i + half + 1);
        out[i] = values[i] - (prefix[to] - prefix[from]) / static_cast<double>(to - from);
    }
    const double mean = std::accumulate(out.begin(), out.end(), 0.0) / static_cast<double>(n);
    double var = 0.0;
    for (double& v : out) {
        v -= mean;
        var += v * v;
    }
    const double sd = std::sqrt(var / static_cast<double>(n));
    if (!(sd > 1e-9)) {
        return false;
    }
    for (double& v : out) {
        v /= sd;
    }
    values = std::move(out);
    return true;
}

/// Gives the autocorrelation of values at a lag, as a mean of the products.
double autocorrelation(const std::vector<double>& values, std::size_t lag) {
    if (lag >= values.size()) {
        return 0.0;
    }
    double sum = 0.0;
    for (std::size_t i = 0; i + lag < values.size(); ++i) {
        sum += values[i] * values[i + lag];
    }
    return sum / static_cast<double>(values.size() - lag);
}

/// Finds the beats with dynamic programming (Ellis 2007): each beat adds its onset strength, and a
/// gap that is not one period costs a penalty. Gives the frame indices of the beats, in order.
std::vector<std::size_t> track_beats(const std::vector<double>& onset, double period) {
    const std::size_t n = onset.size();
    const auto min_gap = static_cast<std::size_t>(std::max(1.0, std::round(period / 2.0)));
    const auto max_gap = static_cast<std::size_t>(std::round(period * 2.0));
    std::vector<double> penalty(max_gap + 1, 0.0);
    for (std::size_t gap = min_gap; gap <= max_gap; ++gap) {
        const double x = std::log(static_cast<double>(gap) / period);
        penalty[gap] = tightness * x * x;
    }
    std::vector<double> score(n);
    std::vector<std::ptrdiff_t> previous(n, -1);
    for (std::size_t t = 0; t < n; ++t) {
        double best = 0.0;
        std::ptrdiff_t best_from = -1;
        for (std::size_t gap = min_gap; gap <= max_gap && gap <= t; ++gap) {
            const double candidate = score[t - gap] - penalty[gap];
            if (best_from < 0 || candidate > best) {
                best = candidate;
                best_from = static_cast<std::ptrdiff_t>(t - gap);
            }
        }
        score[t] = onset[t] + std::max(best, 0.0);
        if (best > 0.0) {
            previous[t] = best_from;
        }
    }
    // The last beat is the best score in the last period.
    const std::size_t last_from = n > max_gap / 2 ? n - max_gap / 2 : 0;
    std::size_t last = last_from;
    for (std::size_t t = last_from; t < n; ++t) {
        if (score[t] > score[last]) {
            last = t;
        }
    }
    std::vector<std::size_t> beats;
    for (std::ptrdiff_t t = static_cast<std::ptrdiff_t>(last); t >= 0; t = previous[static_cast<std::size_t>(t)]) {
        beats.push_back(static_cast<std::size_t>(t));
    }
    std::reverse(beats.begin(), beats.end());
    return beats;
}

}  // namespace

/// The analysis state: the framer, the FFT and the onset envelope.
struct TempoAnalyzer::State {
    double sample_rate;
    TempoOptions options;
    std::size_t hop;
    std::size_t window_length;
    detail::MonoFramer framer;
    dsp::RealFft fft;
    std::vector<float> window;
    std::vector<float> frame;
    std::vector<float> magnitudes;
    std::vector<float> previous;
    std::vector<double> onset;
    std::vector<double> low_onset;
    std::size_t low_bins;

    /// Makes the state for a sample rate, a channel count and options.
    State(double rate, std::size_t channels, const TempoOptions& opts, std::size_t hop_length, std::size_t length,
          dsp::RealFft&& transform)
        : sample_rate(rate),
          options(opts),
          hop(hop_length),
          window_length(length),
          framer(channels, length, hop_length),
          fft(std::move(transform)),
          window(dsp::hann_window(length)),
          frame(length),
          magnitudes(length / 2 + 1),
          previous(length / 2 + 1, 0.0F),
          low_bins(static_cast<std::size_t>(low_band_hz * static_cast<double>(length) / rate)) {}

    /// Adds the spectral flux of one frame to the onset envelope: the sum of the increases of the
    /// log-compressed magnitudes.
    void add_frame(std::span<const float> samples) {
        for (std::size_t i = 0; i < window_length; ++i) {
            frame[i] = samples[i] * window[i];
        }
        fft.magnitudes(frame, magnitudes);
        const float scale = compression / static_cast<float>(window_length);
        double flux = 0.0;
        double low_flux = 0.0;
        for (std::size_t k = 1; k < magnitudes.size(); ++k) {
            const float c = std::log1p(scale * magnitudes[k]);
            const float rise = std::max(0.0F, c - previous[k]);
            flux += rise;
            if (k <= low_bins) {
                low_flux += rise;
            }
            previous[k] = c;
        }
        onset.push_back(onset.empty() ? 0.0 : flux);
        low_onset.push_back(low_onset.empty() ? 0.0 : low_flux);
    }

    /// Gives the time of the centre of onset frame i, in seconds.
    [[nodiscard]] double time_of(double i) const noexcept {
        return (i * static_cast<double>(hop) + static_cast<double>(window_length) / 2.0) / sample_rate;
    }
};

/// Makes an analyser: 100 frames each second, with a window of four hops.
TempoAnalyzer::TempoAnalyzer(double sample_rate, std::size_t channels, const TempoOptions& options) {
    const double rate = std::max(sample_rate, 1000.0);
    const auto hop = static_cast<std::size_t>(std::max(1.0, std::round(rate / frames_per_second)));
    const std::size_t length = dsp::RealFft::next_valid_size(hop * 4);
    auto fft = dsp::RealFft::create(length);
    s_ = std::make_unique<State>(rate, channels, options, hop, length, std::move(fft).value());
}

/// Releases the analyser.
TempoAnalyzer::~TempoAnalyzer() = default;

/// Moves an analyser.
TempoAnalyzer::TempoAnalyzer(TempoAnalyzer&& other) noexcept = default;

/// Moves an analyser into this one.
TempoAnalyzer& TempoAnalyzer::operator=(TempoAnalyzer&& other) noexcept = default;

/// Adds interleaved audio to the onset envelope.
void TempoAnalyzer::add(std::span<const float> interleaved) {
    State& s = *s_;
    s.framer.add(interleaved, [&s](std::span<const float> frame) { s.add_frame(frame); });
}

/// Finds the tempo, the beats and the grid.
std::optional<TempoEstimate> TempoAnalyzer::finish() {
    State& s = *s_;
    std::vector<double> onset = std::move(s.onset);
    std::vector<double> low_onset = std::move(s.low_onset);
    s.onset.clear();
    s.low_onset.clear();
    std::fill(s.previous.begin(), s.previous.end(), 0.0F);

    const double fps = s.sample_rate / static_cast<double>(s.hop);
    if (static_cast<double>(onset.size()) < min_seconds * fps || !normalise(onset)) {
        return std::nullopt;
    }
    // The onsets of all frequencies and of the low band, with the same weight. The low band keeps
    // loud hi-hats and snares from moving the tempo to a beat and a half.
    if (normalise(low_onset)) {
        for (std::size_t i = 0; i < onset.size(); ++i) {
            onset[i] += low_onset[i];
        }
        normalise(onset);
    }
    const double min_bpm = std::clamp(s.options.min_bpm, 20.0, 400.0);
    const double max_bpm = std::clamp(s.options.max_bpm, min_bpm * 2.0, 800.0);

    // The tempo: the lag with the best autocorrelation, with a mild preference for 120 BPM.
    const auto min_lag = static_cast<std::size_t>(std::max(2.0, std::floor(60.0 * fps / max_bpm)));
    const auto max_lag = static_cast<std::size_t>(std::ceil(60.0 * fps / min_bpm));
    std::vector<double> ac(max_lag + 2, 0.0);
    for (std::size_t lag = min_lag - 1; lag <= max_lag + 1; ++lag) {
        ac[lag] = autocorrelation(onset, lag);
    }
    std::size_t best_lag = min_lag;
    double best_score = -1e300;
    for (std::size_t lag = min_lag; lag <= max_lag; ++lag) {
        const double bpm = 60.0 * fps / static_cast<double>(lag);
        const double octaves = std::log2(bpm / preferred_bpm) / preference_octaves;
        const double score = ac[lag] * std::exp(-0.5 * octaves * octaves);
        if (score > best_score) {
            best_score = score;
            best_lag = lag;
        }
    }
    // A parabola through the three autocorrelation values gives a lag between frames.
    double lag = static_cast<double>(best_lag);
    const double left = ac[best_lag - 1];
    const double mid = ac[best_lag];
    const double right = ac[best_lag + 1];
    const double curve = left - 2.0 * mid + right;
    if (curve < 0.0) {
        lag += std::clamp(0.5 * (left - right) / curve, -0.5, 0.5);
    }
    double bpm = 60.0 * fps / lag;
    while (bpm < min_bpm) {
        bpm *= 2.0;
    }
    while (bpm > max_bpm) {
        bpm /= 2.0;
    }

    const double period = 60.0 * fps / bpm;
    const auto frames = track_beats(onset, period);
    TempoEstimate result;
    result.confidence = std::clamp(mid / autocorrelation(onset, 0), 0.0, 1.0);
    result.beats.reserve(frames.size());
    for (const std::size_t f : frames) {
        result.beats.push_back(s.time_of(static_cast<double>(f)));
    }
    auto grid = fit_grid(result.beats, 60.0 / bpm, s.options.snap_to_whole);
    if (!grid) {
        return std::nullopt;
    }
    result.grid = *grid;
    return result;
}

/// Fits a constant-tempo grid to beat times.
std::optional<BeatGrid> fit_grid(std::span<const double> beats_s, double period_s, bool snap_to_whole) {
    if (beats_s.size() < 2 || !(period_s > 0.0)) {
        return std::nullopt;
    }
    std::vector<double> index(beats_s.size(), 0.0);
    for (std::size_t k = 1; k < beats_s.size(); ++k) {
        const double steps = std::max(1.0, std::round((beats_s[k] - beats_s[k - 1]) / period_s));
        index[k] = index[k - 1] + steps;
    }
    const auto n = static_cast<double>(beats_s.size());
    const double mean_i = std::accumulate(index.begin(), index.end(), 0.0) / n;
    const double mean_t = std::accumulate(beats_s.begin(), beats_s.end(), 0.0) / n;
    double cov = 0.0;
    double var = 0.0;
    for (std::size_t k = 0; k < beats_s.size(); ++k) {
        cov += (index[k] - mean_i) * (beats_s[k] - mean_t);
        var += (index[k] - mean_i) * (index[k] - mean_i);
    }
    if (!(var > 0.0) || !(cov > 0.0)) {
        return std::nullopt;
    }
    double period = cov / var;
    double bpm = 60.0 / period;
    if (snap_to_whole && std::fabs(bpm - std::round(bpm)) < 0.05) {
        bpm = std::round(bpm);
        period = 60.0 / bpm;
    }
    const double offset = mean_t - period * mean_i;
    BeatGrid grid;
    grid.bpm = bpm;
    grid.first_beat_s = offset - std::floor(offset / period) * period;
    return grid;
}

}  // namespace dc::analysis
