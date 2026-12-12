// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/loop_points.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>

#include "features.hpp"

namespace dc::analysis {

namespace {

/// The mean beat distance that gives a score of 0. Two identical parts have distance 0.
constexpr f32 zero_score_distance = 0.5F;

/// The lowest mean scaled RMS level of a loop. Quieter loops are almost silent.
constexpr f32 min_energy = 0.1F;

/// Gives the mean distance of the beats [a, a + length) and [b, b + length).
f32 repeat_distance(const std::vector<detail::Scaled>& f, s64 a, s64 b, s64 length) {
    f32 sum = 0.0F;
    for (s64 i = 0; i < length; ++i) {
        sum += detail::distance(f[static_cast<usize>(a + i)], f[static_cast<usize>(b + i)]);
    }
    return sum / static_cast<f32>(length);
}

/// Tells if two loops share time.
bool overlaps(const SuggestedLoop& a, const SuggestedLoop& b) noexcept {
    return a.start_s < b.end_s - 1e-6 && b.start_s < a.end_s - 1e-6;
}

}  // namespace

/// Gives the best loops that do not overlap, in time order.
std::vector<SuggestedLoop> suggest_loops(const TrackStructure& structure, const VocalActivity* vocals,
                                         const LoopOptions& options) {
    std::vector<SuggestedLoop> out;
    if (structure.beats.empty() || structure.sections.empty() || options.target_bars < 1) {
        return out;
    }
    const auto f = detail::scale(structure.beats, structure.norm);
    const auto bpb = static_cast<s64>(std::max(structure.beats_per_bar, 1));

    std::vector<int> lengths{options.target_bars};
    if (options.allow_shorter) {
        for (int bars = options.target_bars / 2; bars >= std::max(options.min_bars, 1); bars /= 2) {
            lengths.push_back(bars);
        }
    }

    std::vector<SuggestedLoop> candidates;
    for (usize si = 0; si < structure.sections.size(); ++si) {
        const Section& section = structure.sections[si];
        LoopRole role = LoopRole::body;
        if (structure.sections.size() > 1 && si == 0) {
            role = LoopRole::intro;
        } else if (structure.sections.size() > 1 && si + 1 == structure.sections.size()) {
            role = LoopRole::outro;
        }
        // The first bar line in the section.
        s64 first = structure.downbeat;
        while (first < section.first_beat) {
            first += bpb;
        }
        for (const int bars : lengths) {
            const s64 length = bars * bpb;
            const f64 length_penalty =
                0.1 * std::fabs(std::log2(static_cast<f64>(bars) / static_cast<f64>(options.target_bars)));
            for (s64 k = first; k + length <= section.end_beat; k += bpb) {
                // Compare with the next loop length, or with the one before at the end of the section.
                s64 other = k + length;
                if (other + length > section.end_beat) {
                    other = k - length;
                    if (other < section.first_beat) {
                        continue;
                    }
                }
                f32 energy = 0.0F;
                for (s64 i = k; i < k + length; ++i) {
                    energy += f[static_cast<usize>(i)][0];
                }
                if (energy / static_cast<f32>(length) < min_energy) {
                    continue;
                }
                const f32 d = repeat_distance(f, k, other, length);
                f64 score = std::clamp(1.0 - static_cast<f64>(d / zero_score_distance), 0.0, 1.0);
                score *= 1.0 - length_penalty;
                SuggestedLoop loop;
                loop.first_beat = k;
                loop.bars = bars;
                loop.start_s = structure.beats[static_cast<usize>(k)].start_s;
                loop.end_s = structure.beats[static_cast<usize>(k + length - 1)].end_s;
                loop.role = role;
                if (vocals != nullptr) {
                    loop.vocal = vocal_level(*vocals, loop.start_s, loop.end_s);
                    if (loop.vocal > options.max_vocal) {
                        if (options.vocals == VocalPolicy::avoid) {
                            continue;
                        }
                        loop.needs_vocal_removal = true;
                        score *= 0.9;
                    }
                }
                loop.score = score;
                if (score >= options.min_score) {
                    candidates.push_back(loop);
                }
            }
        }
    }

    // A higher score first; with the same score, the earlier loop first.
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const SuggestedLoop& a, const SuggestedLoop& b) { return a.score > b.score; });
    // Adds a loop when it does not overlap a loop that is already in the result.
    const auto take = [&](const SuggestedLoop& loop) {
        if (out.size() >= options.max_loops) {
            return;
        }
        if (std::none_of(out.begin(), out.end(), [&](const SuggestedLoop& o) { return overlaps(o, loop); })) {
            out.push_back(loop);
        }
    };
    for (const LoopRole role : {LoopRole::intro, LoopRole::outro}) {
        const auto best =
            std::find_if(candidates.begin(), candidates.end(), [&](const SuggestedLoop& l) { return l.role == role; });
        if (best != candidates.end()) {
            take(*best);
        }
    }
    for (const SuggestedLoop& loop : candidates) {
        take(loop);
    }
    std::sort(out.begin(), out.end(),
              [](const SuggestedLoop& a, const SuggestedLoop& b) { return a.start_s < b.start_s; });
    return out;
}

}  // namespace dc::analysis
