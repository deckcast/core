// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/structure.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <numeric>

#include "features.hpp"

namespace dc::analysis {

namespace {

/// Gives the 95th percentile of one feature of all beats, so that the loud parts are about 1.
float level_of(std::span<const BeatFeature> beats, float BeatFeature::*member) {
    std::vector<float> values;
    values.reserve(beats.size());
    for (const BeatFeature& b : beats) {
        values.push_back(b.*member);
    }
    const auto at = static_cast<std::size_t>(0.95 * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(at), values.end());
    return std::max(values[at], 1e-6F);
}

/// Gives the change of sound at a beat: the mean distance between the scaled features of the
/// beats [at - span, at) and the beats [at, at + span). Gives 0 when one side has no beats.
double change_at(const std::vector<detail::Scaled>& f, std::int64_t at, std::int64_t span) {
    const auto n = static_cast<std::int64_t>(f.size());
    const std::int64_t from = std::max<std::int64_t>(0, at - span);
    const std::int64_t to = std::min(n, at + span);
    if (at <= from || to <= at) {
        return 0.0;
    }
    std::array<double, 4> before{};
    std::array<double, 4> after{};
    for (std::int64_t i = from; i < at; ++i) {
        for (std::size_t d = 0; d < 4; ++d) {
            before[d] += f[static_cast<std::size_t>(i)][d];
        }
    }
    for (std::int64_t i = at; i < to; ++i) {
        for (std::size_t d = 0; d < 4; ++d) {
            after[d] += f[static_cast<std::size_t>(i)][d];
        }
    }
    double sum = 0.0;
    for (std::size_t d = 0; d < 4; ++d) {
        sum += std::fabs(before[d] / static_cast<double>(at - from) - after[d] / static_cast<double>(to - at));
    }
    return sum / 4.0;
}

/// Gives the downbeat (0 to beats_per_bar - 1) and its confidence. Each beat position in the bar
/// scores the squared change from the previous beat, because sections start on bar lines. The
/// squares make a few large changes count more than many small changes in each bar.
std::pair<std::int64_t, double> find_downbeat(const std::vector<detail::Scaled>& f, int beats_per_bar) {
    const auto bpb = static_cast<std::size_t>(beats_per_bar);
    std::vector<double> score(bpb, 0.0);
    for (std::size_t k = 1; k < f.size(); ++k) {
        const double c = detail::distance(f[k], f[k - 1]);
        score[k % bpb] += c * c;
    }
    const auto best = static_cast<std::size_t>(std::max_element(score.begin(), score.end()) - score.begin());
    double second = 0.0;
    for (std::size_t p = 0; p < bpb; ++p) {
        if (p != best) {
            second = std::max(second, score[p]);
        }
    }
    const double confidence = score[best] > 0.0 ? (score[best] - second) / score[best] : 0.0;
    return {static_cast<std::int64_t>(best), confidence};
}

}  // namespace

/// Gives the mean waveform levels of each complete beat.
std::vector<BeatFeature> beat_features(const Waveform& waveform, const BeatGrid& grid) {
    std::vector<BeatFeature> out;
    if (!(grid.bpm > 0.0) || waveform.bins.empty() || !(waveform.frames_per_bin > 0.0) ||
        !(waveform.sample_rate > 0.0)) {
        return out;
    }
    const double bins_per_s = waveform.sample_rate / waveform.frames_per_bin;
    const double duration = waveform.duration_s();
    const auto bin_count = static_cast<double>(waveform.bins.size());
    for (std::int64_t n = 0;; ++n) {
        const double start = grid.beat_time_s(n);
        const double end = grid.beat_time_s(n + 1);
        if (end > duration) {
            break;
        }
        const auto first = static_cast<std::size_t>(std::clamp(std::floor(start * bins_per_s), 0.0, bin_count));
        const auto last = static_cast<std::size_t>(std::clamp(std::floor(end * bins_per_s), 0.0, bin_count));
        BeatFeature b;
        b.start_s = start;
        b.end_s = end;
        if (last > first) {
            double rms = 0.0;
            double low = 0.0;
            double mid = 0.0;
            double high = 0.0;
            for (std::size_t i = first; i < last; ++i) {
                const WaveformBin& w = waveform.bins[i];
                rms += w.rms;
                low += w.low;
                mid += w.mid;
                high += w.high;
            }
            const auto count = static_cast<double>(last - first);
            b.rms = static_cast<float>(rms / count);
            b.low = static_cast<float>(low / count);
            b.mid = static_cast<float>(mid / count);
            b.high = static_cast<float>(high / count);
        }
        out.push_back(b);
    }
    return out;
}

/// Finds the downbeat and the sections.
std::optional<TrackStructure> analyze_structure(const Waveform& waveform, const BeatGrid& grid,
                                                const StructureOptions& options) {
    const int bpb = std::max(options.beats_per_bar, 1);
    TrackStructure result;
    result.grid = grid;
    result.beats_per_bar = bpb;
    result.beats = beat_features(waveform, grid);
    const auto n = static_cast<std::int64_t>(result.beats.size());
    if (n < 2 * bpb) {
        return std::nullopt;
    }
    result.norm = {level_of(result.beats, &BeatFeature::rms), level_of(result.beats, &BeatFeature::low),
                   level_of(result.beats, &BeatFeature::mid), level_of(result.beats, &BeatFeature::high)};
    const auto f = detail::scale(result.beats, result.norm);

    const auto [downbeat, confidence] = find_downbeat(f, bpb);
    result.downbeat = downbeat;
    result.downbeat_confidence = confidence;

    // The change at each bar line, then the peaks that are far enough from each other.
    const std::int64_t span = static_cast<std::int64_t>(std::max(options.window_bars, 1)) * bpb;
    const std::int64_t min_gap = static_cast<std::int64_t>(std::max(options.min_section_bars, 1)) * bpb;
    struct Line {
        std::int64_t beat;
        double change;
    };
    std::vector<Line> lines;
    for (std::int64_t k = downbeat + bpb; k < n; k += bpb) {
        lines.push_back({k, change_at(f, k, span)});
    }
    std::vector<Line> peaks;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const double c = lines[i].change;
        const bool left = i == 0 || c >= lines[i - 1].change;
        const bool right = i + 1 == lines.size() || c > lines[i + 1].change;
        if (c >= options.threshold && left && right) {
            peaks.push_back(lines[i]);
        }
    }
    std::sort(peaks.begin(), peaks.end(), [](const Line& a, const Line& b) { return a.change > b.change; });
    std::vector<Line> chosen;
    for (const Line& p : peaks) {
        if (p.beat < min_gap / 2 || n - p.beat < min_gap / 2) {
            continue;
        }
        const bool near = std::any_of(chosen.begin(), chosen.end(),
                                      [&](const Line& c) { return std::llabs(c.beat - p.beat) < min_gap; });
        if (!near) {
            chosen.push_back(p);
        }
    }
    std::sort(chosen.begin(), chosen.end(), [](const Line& a, const Line& b) { return a.beat < b.beat; });

    std::int64_t from = 0;
    double change = 0.0;
    // Adds the section [from, to).
    const auto add = [&](std::int64_t to) {
        Section s;
        s.first_beat = from;
        s.end_beat = to;
        s.start_s = result.beats[static_cast<std::size_t>(from)].start_s;
        s.end_s = result.beats[static_cast<std::size_t>(to - 1)].end_s;
        double energy = 0.0;
        double low = 0.0;
        for (std::int64_t i = from; i < to; ++i) {
            energy += f[static_cast<std::size_t>(i)][0];
            low += f[static_cast<std::size_t>(i)][1];
        }
        s.energy = static_cast<float>(energy / static_cast<double>(to - from));
        s.low = static_cast<float>(low / static_cast<double>(to - from));
        s.change = change;
        result.sections.push_back(s);
    };
    for (const Line& c : chosen) {
        add(c.beat);
        from = c.beat;
        change = std::min(c.change, 1.0);
    }
    add(n);
    return result;
}

}  // namespace dc::analysis
