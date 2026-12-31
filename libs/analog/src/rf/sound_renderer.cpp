// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "sound_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dc::analog::detail {

namespace {

/// The video samples for one sample of the sound signal.
constexpr f64 kStep = static_cast<f64>(BlockShape::sound_step) / static_cast<f64>(BlockShape::video_step);
/// The places between two samples that the filter table has.
constexpr usize kPlaces = 64;
/// The bands of the filter.
constexpr f64 kPass = 19.0e3;
constexpr f64 kStop = 24.0e3;
/// The time constant of the pre-emphasis (clause 8.3 of both standards).
constexpr f64 kEmphasis = 75.0e-6;
/// The time constant of the filter that removes a constant error.
constexpr f64 kDrift = 0.08;
/// A larger deviation is an error of the carrier (clause 8.1 permits 150 kHz).
constexpr f32 kMaxDeviation = 1.6F;
/// The lines before and after a line that give the speed of the disc there.
constexpr usize kSpeedLines = 12;
/// The sound level of a deviation of 100 kHz. The peaks can have 150 kHz.
constexpr f32 kFullLevel = 32767.0F / 1.5F;

}  // namespace

/// Makes the filter table: a low-pass with a Blackman-Harris window.
SoundRenderer::SoundRenderer(const DiscStandard& standard, f64 video_rate)
    // 44.1 kHz is a fixed multiple of the line rate: 1764 / 625 for PAL and 7007 / 2500 for NTSC.
    : samples_per_line_(standard.system == VideoSystem::pal ? 1764.0 / 625.0 : 7007.0 / 2500.0),
      usual_line_(video_rate / standard.line_rate),
      carrier_{static_cast<f32>(standard.sound[0] / 1.0e5), static_cast<f32>(standard.sound[1] / 1.0e5)},
      rate_(video_rate / kStep) {
    taps_ = static_cast<usize>(4.0 * rate_ / (kStop - kPass) / 8.0) * 8;
    filter_.resize(kPlaces * taps_);
    const f64 cut = (kPass + kStop) / rate_;
    const f64 half = static_cast<f64>(taps_) / 2.0;
    for (usize place = 0; place < kPlaces; ++place) {
        f64 sum = 0.0;
        std::vector<f64> group(taps_);
        for (usize i = 0; i < taps_; ++i) {
            const f64 x = static_cast<f64>(i) - (half - 1.0) - static_cast<f64>(place) / static_cast<f64>(kPlaces);
            const f64 sinc = std::abs(x) < 1e-9 ? cut : std::sin(std::numbers::pi * cut * x) / (std::numbers::pi * x);
            const f64 angle = std::numbers::pi * std::clamp(x / half, -1.0, 1.0);
            const f64 window =
                0.35875 + 0.48829 * std::cos(angle) + 0.14128 * std::cos(2.0 * angle) + 0.01168 * std::cos(3.0 * angle);
            group[i] = sinc * window;
            sum += group[i];
        }
        for (usize i = 0; i < taps_; ++i) {
            filter_[place * taps_ + i] = static_cast<f32>(group[i] / sum);
        }
    }
    smooth_ = static_cast<f32>(1.0 - std::exp(-1.0 / (kEmphasis * rate_)));
    drift_ = static_cast<f32>(1.0 / (kDrift * rate_));
}

/// Replaces the errors with the last good value and removes the pre-emphasis.
void SoundRenderer::push(const RfChunk& chunk) {
    if (signal_[0].empty()) {
        origin_ = static_cast<s64>(chunk.start / BlockShape::sound_step);
    }
    for (usize channel = 0; channel < signal_.size(); ++channel) {
        std::vector<f32>& to = signal_[channel];
        const usize first = to.size();
        to.resize(first + chunk.sound[channel].size());
        f32 last = last_[channel];
        f32 level = level_[channel];
        f32 centre = centre_[channel];
        if (first == 0 && !chunk.sound[channel].empty()) {
            // The mean of the first chunk is a good first value.
            f64 sum = 0.0;
            for (const f32 one : chunk.sound[channel]) {
                sum += static_cast<f64>(std::clamp(one, -kMaxDeviation, kMaxDeviation));
            }
            centre = level = last = static_cast<f32>(sum / static_cast<f64>(chunk.sound[channel].size()));
        }
        for (usize i = 0; i < chunk.sound[channel].size(); ++i) {
            const f32 now = chunk.sound[channel][i];
            last = std::fabs(now) < kMaxDeviation ? now : last;
            level += smooth_ * (last - level);
            centre += drift_ * (level - centre);
            to[first + i] = level - centre;
        }
        last_[channel] = last;
        level_[channel] = level;
        centre_[channel] = centre;
    }
}

/// Compares the length of the lines around a row with the usual length.
f64 SoundRenderer::speed_error(std::span<const f64> lines, usize row) const noexcept {
    const usize first = row > kSpeedLines ? row - kSpeedLines : 0;
    const usize last = std::min(row + kSpeedLines, lines.size() - 1);
    return (lines[last] - lines[first]) / (static_cast<f64>(last - first) * usual_line_) - 1.0;
}

/// Finds the time of each sample from the starts of the lines. A disc that is not exactly round changes its speed at
/// each turn, and then also the carriers of the sound change. The length of the lines gives this error.
u32 SoundRenderer::run(std::span<const f64> lines, u32 rows, std::vector<s16>& out) {
    u32 count = 0;
    usize speed_row = ~usize{0};
    f64 speed = 0.0;
    f64 speed_step = 0.0;
    const auto last = static_cast<s64>(signal_[0].size()) - static_cast<s64>(taps_);
    for (;; ++count) {
        const f64 line = static_cast<f64>(sample_count_) / samples_per_line_ - static_cast<f64>(line_count_);
        if (line >= rows) {
            break;
        }
        const auto row = static_cast<usize>(std::max(0.0, line));
        const f64 time = lines[row] + (line - static_cast<f64>(row)) * (lines[row + 1] - lines[row]);
        const f64 place = time / kStep - static_cast<f64>(origin_) - (static_cast<f64>(taps_) / 2.0 - 1.0);
        const auto whole = static_cast<s64>(std::floor(place));
        const auto part = static_cast<usize>((place - std::floor(place)) * static_cast<f64>(kPlaces));
        const f32* factors = filter_.data() + std::min(part, kPlaces - 1) * taps_;
        if (row != speed_row) {
            speed_row = row;
            speed = speed_error(lines, row);
            speed_step = speed_error(lines, row + 1) - speed;
        }
        const auto slow = static_cast<f32>(speed + speed_step * (line - static_cast<f64>(row)));
        for (usize channel = 0; channel < signal_.size(); ++channel) {
            const std::vector<f32>& signal = signal_[channel];
            f32 sum = 0.0F;
            if (whole >= 0 && whole <= last) {
                const f32* from = signal.data() + whole;
                std::array<f32, 8> parts{};
                for (usize i = 0; i < taps_; i += parts.size()) {
                    for (usize k = 0; k < parts.size(); ++k) {
                        parts[k] += from[i + k] * factors[i + k];
                    }
                }
                for (const f32 one : parts) {
                    sum += one;
                }
            }
            sum += slow * (sum + carrier_[channel]);
            out.push_back(static_cast<s16>(std::lrint(std::clamp(sum * kFullLevel, -32768.0F, 32767.0F))));
        }
        ++sample_count_;
    }
    line_count_ += rows;
    drop_before(lines[rows]);
    return count;
}

/// Keeps the samples that the filter needs before a time.
void SoundRenderer::drop_before(f64 place) {
    const s64 keep = static_cast<s64>(place / kStep) - static_cast<s64>(taps_) - 8;
    const s64 drop = std::min(keep - origin_, static_cast<s64>(signal_[0].size()));
    if (drop > 0) {
        for (std::vector<f32>& signal : signal_) {
            signal.erase(signal.begin(), signal.begin() + static_cast<std::ptrdiff_t>(drop));
        }
        origin_ += drop;
    }
}

}  // namespace dc::analog::detail
