// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/cue_points.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace dc::analysis {

namespace {

/// Gives a level in dBFS from a linear RMS value.
f64 db_of(f64 rms) noexcept {
    return 20.0 * std::log10(std::max(rms, 1e-10));
}

/// Gives the time of the bar line at or before a time (or the first bar line, when the time is
/// before it).
f64 bar_before(const TrackStructure& s, f64 time_s) {
    const BeatGrid bars = s.downbeat_grid();
    const f64 bar_s = bars.beat_length_s() * s.beats_per_bar;
    const f64 n = std::floor((time_s - bars.first_beat_s) / bar_s + 1e-6);
    return bars.first_beat_s + std::max(n, 0.0) * bar_s;
}

/// Finds the fade-out: the time after which the level (a moving mean of the RMS) stays more than
/// fade_drop_db below the median level. Gives no value when the time is not in the last part of the
/// track, or less than 2 s before the end.
std::optional<f64> find_fade(const Waveform& w, f64 start_s, f64 end_s, const CueOptions& o) {
    const f64 bins_per_s = w.sample_rate / w.frames_per_bin;
    const usize n = w.bins.size();
    const auto half = static_cast<usize>(std::max(1.0, o.fade_window_s * bins_per_s / 2.0));
    std::vector<f64> prefix(n + 1, 0.0);
    for (usize i = 0; i < n; ++i) {
        prefix[i + 1] = prefix[i] + static_cast<f64>(w.bins[i].rms) * w.bins[i].rms;
    }
    std::vector<f32> level(n);
    for (usize i = 0; i < n; ++i) {
        const usize from = i > half ? i - half : 0;
        const usize to = std::min(n, i + half + 1);
        level[i] = static_cast<f32>(db_of(std::sqrt((prefix[to] - prefix[from]) / static_cast<f64>(to - from))));
    }
    const auto first = static_cast<usize>(std::clamp(start_s * bins_per_s, 0.0, static_cast<f64>(n)));
    const auto last = static_cast<usize>(std::clamp(end_s * bins_per_s, 0.0, static_cast<f64>(n)));
    if (last <= first + 2) {
        return std::nullopt;
    }
    std::vector<f32> audible;
    for (usize i = first; i < last; ++i) {
        if (level[i] > o.start_dbfs) {
            audible.push_back(level[i]);
        }
    }
    if (audible.empty()) {
        return std::nullopt;
    }
    const usize mid = audible.size() / 2;
    std::nth_element(audible.begin(), audible.begin() + static_cast<ssize>(mid), audible.end());
    const f64 limit = audible[mid] - o.fade_drop_db;
    usize i = last;
    while (i > first && level[i - 1] < limit) {
        --i;
    }
    const f64 fade = static_cast<f64>(i) / bins_per_s;
    const f64 duration = w.duration_s();
    if (i == last || fade < duration * (1.0 - o.max_fade_part) || end_s - fade < 2.0) {
        return std::nullopt;
    }
    return fade;
}

/// Finds where the vocals start: the first time where the mean activity over vocal_hold_s is at
/// least vocal_threshold. Gives the time and the mean activity.
std::optional<std::pair<f64, f64>> find_vocals(const VocalActivity& v, const CueOptions& o) {
    if (!(v.values_per_second > 0.0) || v.values.empty()) {
        return std::nullopt;
    }
    const auto hold = std::max<usize>(1, static_cast<usize>(o.vocal_hold_s * v.values_per_second));
    if (v.values.size() < hold) {
        return std::nullopt;
    }
    f64 sum = 0.0;
    for (usize i = 0; i < hold; ++i) {
        sum += v.values[i];
    }
    for (usize i = 0;; ++i) {
        const f64 mean = sum / static_cast<f64>(hold);
        if (mean >= o.vocal_threshold) {
            // The vocals start at the first value of the window that is above half the threshold.
            usize at = i;
            while (at < i + hold && v.values[at] < 0.5 * o.vocal_threshold) {
                ++at;
            }
            return std::make_pair(static_cast<f64>(at) / v.values_per_second, std::min(mean, 1.0));
        }
        if (i + hold >= v.values.size()) {
            return std::nullopt;
        }
        sum += v.values[i + hold] - v.values[i];
    }
}

/// Gives the kind of a section start from the section before it.
SuggestedCueKind kind_of(const Section& previous, const Section& current, bool first, bool last, f64 duration_s) {
    if (last && current.start_s >= 0.6 * duration_s &&
        (current.energy < 0.85F * previous.energy || current.low < 0.7F * previous.low)) {
        return SuggestedCueKind::outro;
    }
    if (current.low < 0.5F * previous.low && previous.low > 0.4F) {
        return SuggestedCueKind::breakdown;
    }
    if (previous.low < 0.5F * current.low && current.low > 0.5F) {
        return first ? SuggestedCueKind::intro_end : SuggestedCueKind::drop;
    }
    if (first && previous.energy < 0.85F * current.energy) {
        return SuggestedCueKind::intro_end;
    }
    return SuggestedCueKind::section;
}

/// Tells if a kind goes on a pad.
bool is_hot(SuggestedCueKind kind) noexcept {
    switch (kind) {
        case SuggestedCueKind::intro_end:
        case SuggestedCueKind::vocal_in:
        case SuggestedCueKind::breakdown:
        case SuggestedCueKind::drop:
        case SuggestedCueKind::section:
        case SuggestedCueKind::outro: return true;
        default: return false;
    }
}

}  // namespace

/// Gives the English name of a cue kind.
std::string_view cue_kind_name(SuggestedCueKind kind) noexcept {
    switch (kind) {
        case SuggestedCueKind::start: return "Start";
        case SuggestedCueKind::mix_in: return "Mix in";
        case SuggestedCueKind::intro_end: return "Intro end";
        case SuggestedCueKind::vocal_in: return "Vocals";
        case SuggestedCueKind::breakdown: return "Breakdown";
        case SuggestedCueKind::drop: return "Drop";
        case SuggestedCueKind::section: return "Section";
        case SuggestedCueKind::outro: return "Outro";
        case SuggestedCueKind::mix_out: return "Mix out";
        case SuggestedCueKind::fade_out: return "Fade out";
        case SuggestedCueKind::end: return "End";
    }
    return "Cue";
}

/// Gives the suggested cue points in time order.
std::vector<SuggestedCue> suggest_cues(const Waveform& waveform, const TrackStructure* structure,
                                       const VocalActivity* vocals, const CueOptions& options) {
    std::vector<SuggestedCue> cues;
    if (waveform.bins.empty() || !(waveform.frames_per_bin > 0.0) || !(waveform.sample_rate > 0.0)) {
        return cues;
    }
    const f64 bins_per_s = waveform.sample_rate / waveform.frames_per_bin;
    const f64 duration = waveform.duration_s();
    const f64 start_rms = std::pow(10.0, options.start_dbfs / 20.0);
    const f64 end_rms = std::pow(10.0, options.end_dbfs / 20.0);
    const auto first = std::find_if(waveform.bins.begin(), waveform.bins.end(),
                                    [&](const WaveformBin& b) { return b.rms >= start_rms; });
    if (first == waveform.bins.end()) {
        return cues;
    }
    const auto last = std::find_if(waveform.bins.rbegin(), waveform.bins.rend(),
                                   [&](const WaveformBin& b) { return b.rms >= end_rms; });
    const f64 start_s = static_cast<f64>(first - waveform.bins.begin()) / bins_per_s;
    const f64 end_s = std::min(duration, static_cast<f64>(waveform.bins.rend() - last) / bins_per_s);
    cues.push_back({SuggestedCueKind::start, start_s, -1, 1.0});
    if (const auto fade = find_fade(waveform, start_s, end_s, options)) {
        cues.push_back({SuggestedCueKind::fade_out, *fade, -1, 0.8});
    }
    cues.push_back({SuggestedCueKind::end, end_s, -1, 1.0});

    if (structure != nullptr && !structure->beats.empty()) {
        const TrackStructure& s = *structure;
        const BeatGrid bars = s.downbeat_grid();
        const f64 bar_s = bars.beat_length_s() * s.beats_per_bar;
        // The mix-in: the first bar line at or after the start (a small tolerance for a soft attack).
        const f64 k = std::ceil((start_s - 0.05 - bars.first_beat_s) / bar_s);
        const f64 mix_in = bars.first_beat_s + std::max(k, 0.0) * bar_s;
        cues.push_back({SuggestedCueKind::mix_in, mix_in, 0, s.downbeat_confidence});

        std::vector<SuggestedCue> sections;
        for (usize i = 1; i < s.sections.size(); ++i) {
            const SuggestedCueKind kind =
                kind_of(s.sections[i - 1], s.sections[i], i == 1, i + 1 == s.sections.size(), duration);
            sections.push_back({kind, s.sections[i].start_s, -1, s.sections[i].change});
        }
        if (vocals != nullptr) {
            if (const auto v = find_vocals(*vocals, options)) {
                // The nearest bar line: a singer often starts a little before or after it.
                const f64 at = bar_before(s, v->first + 0.5 * bar_s);
                const auto same = std::find_if(sections.begin(), sections.end(), [&](const SuggestedCue& c) {
                    return std::fabs(c.time_s - at) < 0.5 * bars.beat_length_s();
                });
                if (same != sections.end() && same->kind == SuggestedCueKind::section) {
                    same->kind = SuggestedCueKind::vocal_in;
                    same->confidence = std::max(same->confidence, v->second);
                } else if (same == sections.end()) {
                    sections.push_back({SuggestedCueKind::vocal_in, at, -1, v->second});
                }
            }
        }
        // The pads: the most certain section cues get a pad, in time order. The others stay memory cues.
        std::vector<usize> order(sections.size());
        for (usize i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::stable_sort(order.begin(), order.end(),
                         [&](usize a, usize b) { return sections[a].confidence > sections[b].confidence; });
        const usize pads = options.hot_cues > 0 ? options.hot_cues - 1 : 0;
        std::vector<bool> on_pad(sections.size(), false);
        for (usize i = 0; i < order.size() && i < pads; ++i) {
            on_pad[order[i]] = is_hot(sections[order[i]].kind);
        }
        std::vector<usize> by_time(order);
        std::sort(by_time.begin(), by_time.end(),
                  [&](usize a, usize b) { return sections[a].time_s < sections[b].time_s; });
        int pad = 1;
        std::optional<f64> outro;
        for (const usize i : by_time) {
            SuggestedCue c = sections[i];
            if (on_pad[i]) {
                c.hot_cue = pad++;
            }
            if (c.kind == SuggestedCueKind::outro) {
                outro = c.time_s;
            }
            cues.push_back(c);
        }
        if (options.hot_cues == 0) {
            for (SuggestedCue& c : cues) {
                c.hot_cue = -1;
            }
        }
        // The mix-out: the outro, or mix_out_bars before the last bar line of the beats.
        f64 mix_out = 0.0;
        f64 confidence = 0.8;
        if (outro) {
            mix_out = *outro;
        } else {
            const f64 last_line = bar_before(s, std::min(s.beats.back().end_s, end_s));
            mix_out = std::max(mix_in, last_line - options.mix_out_bars * bar_s);
            confidence = 0.5;
        }
        cues.push_back({SuggestedCueKind::mix_out, mix_out, -1, confidence});
    }
    std::stable_sort(cues.begin(), cues.end(),
                     [](const SuggestedCue& a, const SuggestedCue& b) { return a.time_s < b.time_s; });
    return cues;
}

}  // namespace dc::analysis
