// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "tape_colour.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "kernels.hpp"

namespace dc::analog::detail {

namespace {

constexpr f64 kTurn = 2.0 * std::numbers::pi;

/// The first row that has a burst for certain, and the rows at the end of the field that can be before or after the
/// change of the heads.
constexpr usize kFirstBurst = 12;
constexpr usize kLastRows = 12;
/// The rows at each side whose bursts correct the phase of a row. The number is even, so that the part of the burst
/// that alternates in PAL goes away.
constexpr usize kReach = 4;
/// A burst with a smaller part of the usual size does not correct the phase.
constexpr f32 kWeakBurst = 0.3F;
/// The samples at each end of the burst that do not have its full size.
constexpr usize kBurstEdge = 6;
/// The smallest steadiness of the burst for a picture with colour.
constexpr f64 kSteady = 0.25;
/// The smallest part of the burst that has the same phase on all rows after the correction. The tapes with colour had
/// more than 0.78, and a MESECAM tape had less than 0.37.
constexpr f64 kSamePhase = 0.6;
/// The smallest burst for a picture with colour, against the sum of the noise in all rows.
constexpr f64 kSmallestBurst = 1.0e-4;
/// The samples before and after the burst that have a part of it, because the filter of the colour makes it longer.
constexpr usize kBurstMargin = 14;

/// Gives a complex number of size 1.
/// @param cycles  The angle in cycles.
std::complex<f64> phasor(f64 cycles) {
    return std::polar(1.0, kTurn * (cycles - std::floor(cycles)));
}

/// Gives a number with the same angle and the size 1, or 0.
std::complex<f32> unit(std::complex<f32> value) {
    const f32 size = std::abs(value);
    return size > 0.0F ? value / size : std::complex<f32>();
}

/// Turns the phase of a row and gives the conjugate values. The turn changes with a fixed step from sample to sample.
/// The loop works on groups, so that the compiler can use vector instructions.
/// @param re     The real parts.
/// @param im     The imaginary parts.
/// @param start  The turn of the first sample, in cycles.
/// @param step   The change of the turn from sample to sample, in cycles.
void turn_row(std::span<f32> re, std::span<f32> im, f64 start, f64 step) {
    constexpr usize kGroup = 16;
    std::array<f32, kGroup> c{};
    std::array<f32, kGroup> s{};
    const usize count = re.size();
    for (usize i = 0; i < kGroup; ++i) {
        const auto offset = std::complex<f32>(phasor(step * static_cast<f64>(i)));
        c[i] = offset.real();
        s[i] = offset.imag();
    }
    for (usize at = 0; at < count; at += kGroup) {
        const auto base = std::complex<f32>(phasor(start + step * static_cast<f64>(at)));
        const f32 base_c = base.real();
        const f32 base_s = base.imag();
        f32* x = re.data() + at;
        f32* y = im.data() + at;
        const usize size = std::min(kGroup, count - at);
        for (usize i = 0; i < size; ++i) {
            const f32 turn_c = base_c * c[i] - base_s * s[i];
            const f32 turn_s = base_c * s[i] + base_s * c[i];
            const f32 real = x[i] * turn_c - y[i] * turn_s;
            y[i] = -(x[i] * turn_s + y[i] * turn_c);
            x[i] = real;
        }
    }
}

}  // namespace

/// Keeps the numbers.
TapeColour::TapeColour(const RfStandard& standard)
    : standard_(standard), layout_(TbcLayout::of(standard.system)), shape_(FieldShape::of(standard.system)) {}

/// Does the steps one after the other. A field without a steady burst has no colour.
void TapeColour::run(const ChunkWindow& window, RenderedField& out) {
    rows_ = shape_.rows(out.first);
    out.colour.assign(usize{shape_.stored_rows} * layout_.width, 32768);
    out.burst = 0.0;
    read_rows(window, out);
    measure_bursts();
    out.steadiness = remove_turns();
    if (out.steadiness < kSteady) {
        return;
    }
    find_references();
    const BurstSize size = measure_size();
    if (size.mean < kSmallestBurst || size.same_phase < kSamePhase) {
        return;
    }
    out.burst = layout_.burst_level;
    write_rows(layout_.burst_level / size.amplitude, layout_.burst_level / size.mean, out);
}

/// The carrier is a whole number of cycles in a line, or 1/8 of a cycle more. The recorder made it with a mixer whose
/// other frequency is higher, so the phase of the colour has the opposite direction on the tape.
void TapeColour::read_rows(const ChunkWindow& window, const RenderedField& out) {
    constexpr f64 kRatio = static_cast<f64>(BlockShape::colour_step) / static_cast<f64>(BlockShape::video_step);
    const usize width = layout_.width;
    const f64 margin = static_cast<f64>(kInterpolationTaps);
    const auto origin = static_cast<s64>(std::floor(out.lines.front() / kRatio - margin));
    signal_.resize(static_cast<usize>((out.lines[rows_] - out.lines.front()) / kRatio + 3.0 * margin));
    f64 carrier = 0.0;
    for (usize part = 0; part < 2; ++part) {
        window.copy([part](const RfChunk& chunk) -> const std::vector<f32>& { return chunk.colour[part]; },
                    BlockShape::colour_step, origin, signal_);
        std::vector<f32>& to = part == 0 ? real_ : imag_;
        to.resize(rows_ * width + 3);
        for (usize row = 0; row < rows_; ++row) {
            const f64 start = out.lines[row] / kRatio - static_cast<f64>(origin);
            const f64 step = (out.lines[row + 1] - out.lines[row]) / kRatio / static_cast<f64>(width);
            interpolate(signal_, start, step, std::span(to).subspan(row * width, width));
        }
    }
    if (!window.chunks.empty()) {
        carrier = window.chunks.front()->colour_carrier;
    }
    for (usize row = 0; row < rows_; ++row) {
        const f64 step = (out.lines[row + 1] - out.lines[row]) / static_cast<f64>(width);
        // The place of the first chunk does not change the result, but a small number keeps the phase exact.
        const f64 place = out.lines[row] - std::floor(out.lines.front());
        const auto move = [&](f64 x) {
            return carrier * (place + x * step) -
                   standard_.colour.cycles * (static_cast<f64>(row) + x / static_cast<f64>(width));
        };
        turn_row(std::span(real_).subspan(row * width, width), std::span(imag_).subspan(row * width, width), move(0.0),
                 move(1.0) - move(0.0));
    }
}

/// Uses the mean of the samples in the burst. Its edges are not steady.
void TapeColour::measure_bursts() {
    bursts_.assign(rows_, Phasor());
    const usize from = layout_.burst_start + kBurstEdge;
    const usize to = layout_.burst_end - kBurstEdge;
    for (usize row = 0; row < rows_; ++row) {
        Phasor sum;
        for (usize x = from; x < to; ++x) {
            sum += Phasor(real_[row * layout_.width + x], imag_[row * layout_.width + x]);
        }
        bursts_[row] = sum / static_cast<f32>(to - from);
    }
}

/// In NTSC the burst has the same phase on each line, so the difference of two lines gives the turn: a quarter forward
/// or back. In PAL the burst alternates, and the difference of a line and the second line after it tells if the track
/// turns the phase.
f64 TapeColour::remove_turns() {
    const usize distance = standard_.colour.quarter_turns ? 1 : 2;
    Phasor sum;
    f32 sizes = 0.0F;
    for (usize row = kFirstBurst; row + distance + kLastRows < rows_; ++row) {
        const Phasor step = bursts_[row + distance] * std::conj(bursts_[row]);
        sum += step;
        sizes += std::abs(step);
    }
    // The quarters that the phase turns from line to line on the tape, after the change of the direction.
    int quarters = 0;
    f32 steady = 0.0F;
    if (standard_.colour.quarter_turns) {
        quarters = sum.imag() > 0.0F ? 1 : -1;
        steady = std::abs(sum.imag());
    } else {
        quarters = sum.real() > 0.0F ? 0 : 1;
        steady = std::abs(sum.real());
    }
    constexpr std::array<Phasor, 4> kQuarters{Phasor(1, 0), Phasor(0, -1), Phasor(-1, 0), Phasor(0, 1)};
    turns_.resize(rows_);
    for (usize row = 0; row < rows_; ++row) {
        turns_[row] = kQuarters[(row * static_cast<usize>(quarters + 4)) % 4];
        bursts_[row] *= turns_[row];
    }
    return sizes > 0.0F ? static_cast<f64>(steady / sizes) : 0.0;
}

/// Puts the mean burst on the negative U axis, as the standards tell. A row without good bursts uses its neighbour.
void TapeColour::find_references() {
    std::vector<f32> sizes;
    for (usize row = kFirstBurst; row + kLastRows < rows_; ++row) {
        sizes.push_back(std::abs(bursts_[row]));
    }
    const auto middle = sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2);
    std::nth_element(sizes.begin(), middle, sizes.end());
    const f32 limit = kWeakBurst * *middle;
    // -(U axis) is j times the real axis, because the sine of the subcarrier carries U.
    constexpr Phasor kBurstAxis(0.0F, 1.0F);
    references_.assign(rows_, Phasor());
    usize first = rows_;
    for (usize row = 0; row < rows_; ++row) {
        Phasor sum;
        for (usize i = 0; i <= 2 * kReach; ++i) {
            const auto at = static_cast<s64>(row + i) - static_cast<s64>(kReach);
            if (at < s64{9} || at >= static_cast<s64>(rows_)) {
                continue;
            }
            const Phasor burst = bursts_[static_cast<usize>(at)];
            const f32 size = std::abs(burst);
            if (size > limit) {
                // A very strong burst is a fault of the tape. It must not have more weight than the others.
                const f32 weight = i == 0 || i == 2 * kReach ? 1.0F : 2.0F;
                sum += burst * (weight * std::min(1.0F, 2.0F * *middle / size));
            }
        }
        if (std::abs(sum) > limit * static_cast<f32>(kReach)) {
            references_[row] = std::conj(unit(sum)) * kBurstAxis;
            first = std::min(first, row);
        } else if (row > 0) {
            references_[row] = references_[row - 1];
        }
    }
    for (usize row = 0; row < first && first < rows_; ++row) {
        references_[row] = references_[first];
    }
}

/// The filter of the colour makes the burst longer and lower, but the sum of its samples stays the same. The standards
/// give the length, so the sum gives the correct size.
TapeColour::BurstSize TapeColour::measure_size() const {
    std::array<std::complex<f64>, 2> means{};
    std::array<std::complex<f64>, 2> sums{};
    f64 sizes = 0.0;
    for (usize row = kFirstBurst; row + kLastRows < rows_; ++row) {
        Phasor sum;
        for (usize x = layout_.burst_start - kBurstMargin; x < layout_.burst_end + kBurstMargin; ++x) {
            sum += Phasor(real_[row * layout_.width + x], imag_[row * layout_.width + x]);
        }
        // In PAL, the burst has a different phase on each second row.
        sums[row % 2] += std::complex<f64>(sum * turns_[row] * references_[row]);
        means[row % 2] += std::complex<f64>(bursts_[row] * references_[row]);
        sizes += static_cast<f64>(std::abs(bursts_[row]));
    }
    const auto rows = static_cast<f64>(rows_ - kFirstBurst - kLastRows);
    const f64 mean = std::abs(means[0]) + std::abs(means[1]);
    const f64 length = 4.0 * layout_.burst_cycles;
    return {(std::abs(sums[0]) + std::abs(sums[1])) / rows / length, mean / rows, sizes > 0.0 ? mean / sizes : 0.0};
}

/// The colour of the tracks beside the track has the opposite sign on the next line of NTSC, and on the second line
/// after it in PAL. The weights 1, 2 and 1 remove it and do not move the colour up or down.
void TapeColour::write_rows(f64 gain, f64 burst_gain, RenderedField& out) const {
    const usize width = layout_.width;
    const usize distance = standard_.colour.quarter_turns ? 1 : 2;
    const f64 cycles = traits_of(standard_.system).cycles_per_line;
    const f64 range = layout_.white - layout_.blanking;
    const usize burst_end = layout_.burst_end + 4U;
    // The rows have a rest of up to three samples that no group of four has. The buffers have place for it.
    std::vector<f32> sum(width + 3);
    for (usize row = 0; row < rows_; ++row) {
        std::fill(sum.begin(), sum.end(), 0.0F);
        const auto place = Phasor(phasor(cycles * static_cast<f64>(row)));
        for (usize i = 0; i < 3; ++i) {
            const usize from = i == 0 ? (row >= distance ? row - distance : row)
                                      : (i == 2 && row + distance < rows_ ? row + distance : row);
            const Phasor factor = turns_[from] * references_[from] * place * (i == 1 ? 0.5F : 0.25F);
            // The real part of the product with 1, j, -1 and -j: the colour subcarrier at four samples in a cycle.
            const std::array<f32, 4> a{factor.real(), -factor.imag(), -factor.real(), factor.imag()};
            const std::array<f32, 4> b{-factor.imag(), -factor.real(), factor.imag(), factor.real()};
            const f32* re = real_.data() + from * width;
            const f32* im = imag_.data() + from * width;
            for (usize x = 0; x < width; x += 4) {
                for (usize k = 0; k < 4; ++k) {
                    sum[x + k] += re[x + k] * a[k] + im[x + k] * b[k];
                }
            }
        }
        // The burst is stronger on the tape, but the picture is not.
        const auto write = [&](usize begin, usize end, f64 scale) {
            const auto factor = static_cast<f32>(scale);
            u16* to = out.colour.data() + row * width;
            for (usize x = begin; x < end; ++x) {
                to[x] = static_cast<u16>(static_cast<s32>(std::clamp(sum[x] * factor + 32768.5F, 0.0F, 65535.0F)));
            }
        };
        write(0, burst_end, range * burst_gain);
        write(burst_end, width, range * gain * standard_.colour.burst_boost);
    }
}

}  // namespace dc::analog::detail
