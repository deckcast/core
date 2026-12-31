// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "field_renderer.hpp"

#include <deckcast/analog/disc_codes.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

#include "kernels.hpp"

namespace dc::analog::detail {

namespace {

constexpr f64 kTurn = 2.0 * std::numbers::pi;

/// The points of the interpolation filter, and the places between two samples that the table has.
constexpr usize kTaps = kInterpolationTaps;
constexpr usize kPlaces = kInterpolationPlaces;

/// The lines with the codes: lines 16 to 18, as rows.
constexpr u32 kFirstCodeRow = 15;

/// The interpolation filter: a sine cardinal with a Kaiser window. The video has no signal above 60 % of the highest
/// possible frequency, so this short filter is almost exact.
struct Interpolator {
    std::vector<f32> table;  ///< kPlaces + 1 groups of kTaps factors.

    /// Calculates the table.
    Interpolator() : table((kPlaces + 1) * kTaps) {
        constexpr f64 kBeta = 6.5;
        const auto bessel = [](f64 x) {
            f64 sum = 1.0;
            f64 term = 1.0;
            for (int k = 1; k < 30; ++k) {
                term *= (x / 2.0 / k) * (x / 2.0 / k);
                sum += term;
            }
            return sum;
        };
        constexpr f64 kHalf = static_cast<f64>(kTaps) / 2.0;
        for (usize place = 0; place <= kPlaces; ++place) {
            const f64 part = static_cast<f64>(place) / static_cast<f64>(kPlaces);
            f64 sum = 0.0;
            std::array<f64, kTaps> group{};
            for (usize i = 0; i < kTaps; ++i) {
                const f64 x = static_cast<f64>(i) - (kHalf - 1.0) - part;
                const f64 sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
                const f64 edge = std::max(0.0, 1.0 - (x / kHalf) * (x / kHalf));
                group[i] = sinc * bessel(kBeta * std::sqrt(edge)) / bessel(kBeta);
                sum += group[i];
            }
            for (usize i = 0; i < kTaps; ++i) {
                table[place * kTaps + i] = static_cast<f32>(group[i] / sum);
            }
        }
    }
};

/// Gives the table. All threads use one table.
const Interpolator& interpolator() {
    static const Interpolator one;
    return one;
}

/// Gives the median of a list, which it changes. An empty list gives 0.
f64 median(std::vector<f64>& values) {
    if (values.empty()) {
        return 0.0;
    }
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

/// The layout of NTSC: 910 samples in a line.
constexpr TbcLayout kNtsc{910, 315.0e6 / 88.0, 74, 110, 134, 894, 240.0 * 64.0, 282.0 * 64.0, 800.0 * 64.0, 0.2};
/// The layout of PAL: 1135 samples in a line.
constexpr TbcLayout kPal{1135, 4433618.75, 98, 138, 185, 1107, 256.0 * 64.0, 256.0 * 64.0, 844.0 * 64.0, 3.0 / 14.0};

}  // namespace

/// Gives the layout of a system.
const TbcLayout& TbcLayout::of(VideoSystem system) noexcept {
    return system == VideoSystem::pal ? kPal : kNtsc;
}

/// Keeps the numbers.
FieldRenderer::FieldRenderer(const DiscStandard& standard, f64 video_rate)
    : standard_(standard),
      layout_(TbcLayout::of(standard.system)),
      shape_(FieldShape::of(standard.system)),
      rate_(video_rate),
      row_(layout_.width) {}

/// Copies the video of the field, corrects the lines, and makes the rows.
void FieldRenderer::run(const FieldPlan& plan, const ChunkWindow& window, RenderedField& out) {
    const f64 line = rate_ / standard_.line_rate;
    out.first = plan.first;
    out.found = plan.found;
    out.good_lines = plan.good_lines;
    out.lines = plan.lines;
    out.place = static_cast<u64>(std::max(0.0, plan.lines.front())) * BlockShape::video_step;
    origin_ = static_cast<s64>(std::floor(plan.lines.front() - line));
    signal_.resize(static_cast<usize>(plan.lines.back() - plan.lines.front() + 3.0 * line));
    window.copy([](const RfChunk& chunk) -> const std::vector<f32>& { return chunk.video; }, BlockShape::video_step,
                origin_, signal_);
    lock_to_burst(out);
    const f32 blanking = measure_blanking(out, out.noise);

    const auto scale = static_cast<f32>(layout_.white - layout_.blanking);
    const f32 bias = static_cast<f32>(layout_.blanking) - blanking * scale + 0.5F;
    const u32 rows = shape_.rows(plan.first);
    out.samples.assign(usize{shape_.stored_rows} * layout_.width, static_cast<u16>(layout_.blanking));
    for (u32 row = 0; row < rows; ++row) {
        resample_row(out, row);
        u16* to = out.samples.data() + usize{row} * layout_.width;
        for (usize i = 0; i < row_.size(); ++i) {
            to[i] = static_cast<u16>(static_cast<s32>(std::clamp(row_[i] * scale + bias, 0.0F, 65535.0F)));
        }
        if (row >= kFirstCodeRow && row < kFirstCodeRow + out.codes.size()) {
            for (f32& level : row_) {
                level -= blanking;
            }
            out.codes[row - kFirstCodeRow] = read_biphase_code(row_, layout_.subcarrier * 4.0);
        }
    }
    add_dropouts(window, out);
}

/// The burst has the same phase in each line of NTSC. In PAL the phase changes between two values, one for the even and
/// one for the odd lines. The difference of the phase of a line from the usual phase is a time error of that line.
void FieldRenderer::lock_to_burst(RenderedField& out) {
    const f64 cycles = layout_.subcarrier / standard_.line_rate;
    const usize count = out.lines.size() - 1;
    std::vector<std::complex<f64>> bursts(count);
    std::vector<f64> sizes;
    for (usize row = 0; row < count; ++row) {
        const f64 step = (out.lines[row + 1] - out.lines[row]) / layout_.width;
        const f64 from = out.lines[row] + (layout_.burst_start + 2.0) * step - static_cast<f64>(origin_);
        const f64 to = out.lines[row] + (layout_.burst_end - 2.0) * step - static_cast<f64>(origin_);
        const f64 speed = cycles / layout_.width / step;
        std::complex<f64> sum;
        f64 weights = 0.0;
        f64 mean = 0.0;
        const auto first = static_cast<usize>(std::max(0.0, std::ceil(from)));
        const usize end = std::min(static_cast<usize>(std::max(0.0, to)), signal_.size());
        for (usize i = first; i < end; ++i) {
            mean += static_cast<f64>(signal_[i]);
        }
        mean /= static_cast<f64>(std::max<usize>(end - std::min(first, end), 1));
        for (usize i = first; i < end; ++i) {
            const f64 place = (static_cast<f64>(i) - from) / (to - from);
            const f64 weight = 0.5 - 0.5 * std::cos(kTurn * place);
            const f64 phase = (static_cast<f64>(i) + static_cast<f64>(origin_) - out.lines[row]) * speed +
                              static_cast<f64>(row) * cycles;
            sum +=
                (static_cast<f64>(signal_[i]) - mean) * weight * std::polar(1.0, -kTurn * (phase - std::floor(phase)));
            weights += weight;
        }
        bursts[row] = weights > 0.0 ? 2.0 * sum / weights : 0.0;
        if (row >= 24 && row + 8 < count) {
            sizes.push_back(std::abs(bursts[row]));
        }
    }
    const f64 size = median(sizes);
    out.burst = size > 0.25 * layout_.burst_level ? size : 0.0;
    if (out.burst == 0.0) {
        return;
    }
    const auto usable = [&](usize row) {
        const f64 one = std::abs(bursts[row]);
        return one > 0.5 * size && one < 1.6 * size;
    };
    const usize kinds = standard_.system == VideoSystem::pal ? 2 : 1;
    for (usize kind = 0; kind < kinds; ++kind) {
        std::complex<f64> usual;
        for (usize row = kind; row < count; row += kinds) {
            usual += usable(row) ? bursts[row] / std::abs(bursts[row]) : 0.0;
        }
        for (usize row = kind; row < count; row += kinds) {
            if (usable(row) && std::abs(usual) > 0.0) {
                // A line start that is too late gives a phase that is too large.
                const f64 turns = std::arg(bursts[row] * std::conj(usual)) / kTurn;
                out.lines[row] -= turns * rate_ / layout_.subcarrier;
            }
        }
    }
}

/// Uses the front porch before each line pulse: from 1.3 µs to 0.4 µs before the line starts.
f32 FieldRenderer::measure_blanking(const RenderedField& out, f64& noise) const {
    std::vector<f64> levels;
    std::vector<f64> noises;
    const auto length = static_cast<usize>(0.9e-6 * rate_);
    for (usize row = 24; row + 8 < out.lines.size(); ++row) {
        const auto from = static_cast<s64>(out.lines[row] - 1.3e-6 * rate_) - origin_;
        if (from < 0 || static_cast<usize>(from) + length > signal_.size()) {
            continue;
        }
        const f32* values = signal_.data() + from;
        f64 sum = 0.0;
        f64 squares = 0.0;
        for (usize i = 0; i < length; ++i) {
            const auto value = static_cast<f64>(values[i]);
            sum += value;
            squares += value * value;
        }
        const f64 mean = sum / static_cast<f64>(length);
        levels.push_back(mean);
        noises.push_back(std::sqrt(std::max(0.0, squares / static_cast<f64>(length) - mean * mean)));
    }
    noise = median(noises);
    return static_cast<f32>(std::clamp(median(levels), -0.1, 0.1));
}

/// Moves along the line with a fixed step. Between two line starts the time is a straight line.
void FieldRenderer::resample_row(const RenderedField& out, usize row) {
    const f64 step = (out.lines[row + 1] - out.lines[row]) / layout_.width;
    const f64 start = out.lines[row] - static_cast<f64>(origin_) - (static_cast<f64>(kTaps) / 2.0 - 1.0);
    const auto limit = static_cast<f64>(signal_.size() - kTaps - 1);
    kernels().interpolate(signal_.data(), interpolator().table.data(), start, step, limit, row_.data(), row_.size());
}

/// A weak part that is longer than a line gives one entry for each row.
void FieldRenderer::add_dropouts(const ChunkWindow& window, RenderedField& out) const {
    out.dropouts.clear();
    const usize rows = shape_.rows(out.first);
    for (const auto& chunk : window.chunks) {
        for (const WeakSpan& weak : chunk->weak) {
            const auto start = static_cast<f64>(weak.start);
            const auto end = static_cast<f64>(weak.end);
            if (end <= out.lines.front() || start >= out.lines[rows]) {
                continue;
            }
            const auto after = std::upper_bound(out.lines.begin(), out.lines.end(), start);
            usize row = after == out.lines.begin() ? 0 : static_cast<usize>(after - out.lines.begin()) - 1;
            for (; row < rows && out.lines[row] < end; ++row) {
                const f64 scale = layout_.width / (out.lines[row + 1] - out.lines[row]);
                const f64 from = std::max(0.0, (start - out.lines[row]) * scale);
                const f64 to = std::min<f64>(layout_.width, (end - out.lines[row]) * scale + 1.0);
                if (from < to) {
                    out.dropouts.push_back({static_cast<u32>(row), static_cast<u32>(from), static_cast<u32>(to)});
                }
            }
        }
    }
}

}  // namespace dc::analog::detail
