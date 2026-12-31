// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analog/colour.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dc::analog {

namespace {

constexpr f64 kTurn = 2.0 * std::numbers::pi;
/// The bandwidth of the chroma in Hz, at half the level.
constexpr f64 kChromaBandwidth = 1.3e6;
/// The field lines on each side that the mean of the burst uses.
constexpr u32 kBurstReach = 4;
/// A burst that is weaker than this part of the nominal burst turns the colour off.
constexpr f64 kKillLevel = 0.12;
/// A burst that is less steady than this turns the colour off.
constexpr f64 kKillSteadiness = 0.5;
/// The difference between two lines, from black to white, that stops the comb filter between them.
constexpr f32 kCombLimit = 0.12F;
/// The strength of U and V in the composite signal, and the change to Cb and Cr (BT.601).
constexpr f32 kUToCb = static_cast<f32>(1.0 / (0.492111 * 1.772));
constexpr f32 kVToCr = static_cast<f32>(1.0 / (0.877283 * 1.402));

/// Changes a level to a 10-bit number with a limit at the legal range of the video interface.
u16 to_10_bit(f32 value) noexcept {
    return static_cast<u16>(std::clamp(value, 4.0F, 1019.0F) + 0.5F);
}

/// Gives the smooth value between two samples (Catmull-Rom).
/// @param p  The samples. The function reads p[-1] to p[2].
/// @param t  The place between p[0] and p[1].
f32 between(const f32* p, f32 t) noexcept {
    return p[0] +
           0.5F * t *
               (p[1] - p[-1] +
                t * (2.0F * p[-1] - 5.0F * p[0] + 4.0F * p[1] - p[2] + t * (3.0F * (p[0] - p[1]) + p[2] - p[-1])));
}

}  // namespace

/// Makes the low-pass filter for the chroma and the work memory.
ColourDecoder::ColourDecoder(const CaptureInfo& info, const ColourOptions& options)
    : info_(info), options_(options), traits_(traits_of(info.system)) {
    width_ = (info_.active_end - info_.active_start) & ~1U;
    const u32 last = std::min(traits_.first_active_row + traits_.active_rows, info_.lines);
    height_ = last > traits_.first_active_row ? last - traits_.first_active_row : 0;
    // A sinc with a Hann window. Its length grows with the sample rate.
    // Metadata without a possible rate gets the rate of NTSC at four times the subcarrier.
    const bool known = info_.sample_rate > 8.0e6 && info_.sample_rate < 80.0e6;
    const f64 rate = known ? info_.sample_rate : 4.0 * 3.579545e6;
    const f64 cut = kChromaBandwidth / rate;
    const auto half = static_cast<usize>(std::lround(0.8 / cut));
    f64 sum = 0;
    std::vector<f64> taps(half + 1);
    for (usize i = 0; i <= half; ++i) {
        const f64 x = kTurn * cut * static_cast<f64>(i);
        const f64 window = 0.5 + 0.5 * std::cos(std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(half + 1));
        taps[i] = (i == 0 ? 1.0 : std::sin(x) / x) * window;
        sum += (i == 0 ? 1.0 : 2.0) * taps[i];
    }
    for (const f64 tap : taps) {
        taps_.push_back(static_cast<f32>(tap / sum));
    }
}

/// Finds the phase of the burst of each line, and compares it with the lines around it.
ColourReport ColourDecoder::measure_burst(const CompositeFrame& frame, u32 field) {
    const std::vector<f32>& source = frame.chroma.empty() ? frame.signal : frame.chroma;
    const u32 lines = frame.rows / 2;
    // The edges of the burst are not steady. A whole number of cycles removes the DC level.
    const u32 start = info_.burst_start + 6;
    const u32 length = info_.burst_end > start + 6 ? (info_.burst_end - 6 - start) & ~3U : 0;
    // Only the lines of the picture have a burst for certain.
    const u32 from = traits_.first_active_row / 2;
    const u32 to = std::min(lines, (traits_.first_active_row + traits_.active_rows + 1) / 2);
    ColourReport report;
    if (length == 0 || from + 2 * kBurstReach >= to) {
        return report;
    }
    bursts_.assign(lines, Phasor{});
    f64 level = 0;
    f64 swing = 0;
    for (u32 line = from; line < to; ++line) {
        const u32 row = 2 * line + field;
        const f32* p = source.data() + usize{row} * frame.width + start;
        f32 real = 0;
        f32 imaginary = 0;
        for (u32 i = 0; i < length; i += 4) {
            real += p[i] - p[i + 2];
            imaginary += p[i + 3] - p[i + 1];
        }
        // The turn removes the phase that the row has from its place in the field. The factor j moves the U axis to the
        // real numbers.
        const f64 phase = kTurn * (0.25 - frame.row_phase[row] - start * 0.25);
        const Phasor turn(static_cast<f32>(std::cos(phase)), static_cast<f32>(std::sin(phase)));
        bursts_[line] = Phasor(real, imaginary) * (2.0F / static_cast<f32>(length)) * turn;
        level += std::abs(bursts_[line]);
    }
    // The mean of the lines around each line. The weights 1 2 2 ... 2 1 remove the V part, which alternates on PAL.
    const auto reflect = [&](s64 line) {
        const s64 first = from;
        const s64 last = to - 1;
        return static_cast<usize>(line < first ? 2 * first - line : line > last ? 2 * last - line : line);
    };
    f64 mean_level = 0;
    for (u32 line = from; line < to; ++line) {
        Phasor mean{};
        for (s64 k = -s64{kBurstReach}; k <= s64{kBurstReach}; ++k) {
            const f32 weight = std::abs(k) == s64{kBurstReach} ? 1.0F : 2.0F;
            mean += weight * bursts_[reflect(s64{line} + k)];
        }
        mean /= static_cast<f32>(4 * kBurstReach);
        const f32 size = std::abs(mean);
        mean_level += size;
        RowReference& reference = references_[2 * line + field];
        // The burst is on the negative U axis.
        reference.turn = size > 0 ? -std::conj(mean) / size : Phasor(1, 0);
        const f32 v = (bursts_[line] * reference.turn).imag();
        swing += (line & 1U) != 0 ? v : -v;
    }
    const f64 count = to - from;
    level /= count;
    mean_level /= count;
    if (traits_.phase_alternates) {
        const f32 odd = swing >= 0 ? 1.0F : -1.0F;
        for (u32 line = from; line < to; ++line) {
            references_[2 * line + field].v_sign = (line & 1U) != 0 ? odd : -odd;
        }
        // On PAL the burst has the same strength on both axes.
        mean_level = std::sqrt(mean_level * std::abs(swing) / count) * std::numbers::sqrt2;
    }
    report.burst_level = level;
    report.burst_steadiness = level > 0 ? std::min(mean_level / level, 1.0) : 0.0;
    report.colour = mean_level > kKillLevel * traits_.burst_level && report.burst_steadiness > kKillSteadiness;
    return report;
}

/// Multiplies the samples by the reference of the row, then filters U and V.
void ColourDecoder::demodulate(const CompositeFrame& frame, u32 row) {
    const std::vector<f32>& source = frame.chroma.empty() ? frame.signal : frame.chroma;
    const f32* line = source.data() + usize{row} * frame.width;
    const usize half = taps_.size() - 1;
    // The turn of the row holds the reference of the burst and the place of the row. Four turns repeat along the row.
    const f64 phase = kTurn * (0.25 - frame.row_phase[row]);
    const Phasor turn =
        references_[row].turn * Phasor(static_cast<f32>(std::cos(phase)), static_cast<f32>(std::sin(phase))) * 2.0F;
    const f32 cosine[4] = {turn.real(), turn.imag(), -turn.real(), -turn.imag()};
    const f32 sine[4] = {turn.imag(), -turn.real(), -turn.imag(), turn.real()};
    const f32 sign = references_[row].v_sign;
    const usize padded = width_ + 2 * half;
    for (usize i = 0; i < padded; ++i) {
        const s64 at = s64{info_.active_start} + static_cast<s64>(i) - static_cast<s64>(half);
        const f32 sample = at >= 0 && at < s64{frame.width} ? line[at] : 0.0F;
        wide_u_[i] = sample * cosine[at & 3];
        wide_v_[i] = sample * sine[at & 3] * sign;
    }
    const usize base = usize{row - traits_.first_active_row} * width_;
    f32* u = u_.data() + base;
    f32* v = v_.data() + base;
    const f32* wu = wide_u_.data() + half;
    const f32* wv = wide_v_.data() + half;
    for (usize i = 0; i < width_; ++i) {
        u[i] = wu[i] * taps_[0];
        v[i] = wv[i] * taps_[0];
    }
    for (usize k = 1; k <= half; ++k) {
        const f32 tap = taps_[k];
        for (usize i = 0; i < width_; ++i) {
            u[i] += tap * (wu[i + k] + wu[i - k]);
            v[i] += tap * (wv[i + k] + wv[i - k]);
        }
    }
    if (frame.chroma.empty()) {
        const f32* in = line + info_.active_start;
        f32* low = low_.data() + base;
        // The filter 1 0 2 0 1 has no output at the subcarrier.
        for (usize i = 0; i < width_; ++i) {
            const usize a = i < 2 ? i + 2 : i - 2;
            const usize b = i + 2 < width_ ? i + 2 : i - 2;
            low[i] = 0.25F * (in[a] + 2.0F * in[i] + in[b]);
        }
    }
}

/// Compares the row with its neighbours, and uses the one that agrees better.
void ColourDecoder::comb(u32 row, const f32* base) {
    // The luma has the opposite phase on the next line of NTSC, and on the line after the next one of PAL.
    const u32 step = traits_.phase_alternates ? 4 : 2;
    const u32 y = row - traits_.first_active_row;
    const usize at = usize{y} * width_;
    const usize above = y >= step ? at - usize{step} * width_ : at + usize{step} * width_;
    const usize below = y + step < height_ ? at + usize{step} * width_ : at - usize{step} * width_;
    const f32* u = u_.data();
    const f32* v = v_.data();
    const f32* low = low_.data();
    // The weight of another line. When its chroma is the same, the lines have only chroma, and when it is the opposite,
    // the lines have only luma detail. Both cases are good for the comb. Any other case is an edge in the picture.
    const auto weight = [&](usize i, usize j) {
        const f32 same = std::abs(u[i] - u[j]) + std::abs(v[i] - v[j]);
        const f32 opposite = std::abs(u[i] + u[j]) + std::abs(v[i] + v[j]);
        const f32 difference = std::min(same, opposite) + 0.5F * std::abs(low[i] - low[j]);
        return std::max(0.0F, 1.0F - difference * (1.0F / kCombLimit));
    };
    for (usize i = 0; i < width_; ++i) {
        const f32 a = weight(at + i, above + i);
        const f32 b = weight(at + i, below + i);
        const f32 sum = a + b;
        const f32 share = std::min(sum, 1.0F);  // How much the other lines count: 0 is no comb, 1 is a full comb.
        const f32 scale = share / std::max(sum, 1.0e-6F);
        const f32 own = 1.0F / (1.0F + share);
        row_u_[i] = own * (u[at + i] + scale * (a * u[above + i] + b * u[below + i]));
        row_v_[i] = own * (v[at + i] + scale * (a * v[above + i] + b * v[below + i]));
    }
    std::copy_n(base, width_, luma_.data() + 2);
}

/// Puts the luma and the chroma into the 10-bit video levels.
void ColourDecoder::write_row(const CompositeFrame& frame, u32 row, media::VideoPicture& out) {
    const u32 y = row - traits_.first_active_row;
    const f32* line = frame.row(row) + info_.active_start;
    if (!colour_) {
        std::copy_n(line, width_, luma_.data() + 2);
        std::fill(row_u_.begin(), row_u_.end(), 0.0F);
        std::fill(row_v_.begin(), row_v_.end(), 0.0F);
    } else if (frame.chroma.empty()) {
        comb(row, line);
        // The luma is the signal without the chroma. The chroma goes back to the subcarrier with the opposite turn.
        const f64 phase = kTurn * (0.25 - frame.row_phase[row] - (info_.active_start % 4) * 0.25);
        const Phasor back = std::conj(references_[row].turn *
                                      Phasor(static_cast<f32>(std::cos(phase)), static_cast<f32>(std::sin(phase))));
        const f32 sign = references_[row].v_sign;
        const f32 of_u[4] = {back.real(), -back.imag(), -back.real(), back.imag()};
        const f32 of_v[4] = {-back.imag() * sign, -back.real() * sign, back.imag() * sign, back.real() * sign};
        for (usize i = 0; i < width_; ++i) {
            luma_[i + 2] -= row_u_[i] * of_u[i & 3U] + row_v_[i] * of_v[i & 3U];
        }
    } else {
        std::copy_n(line, width_, luma_.data() + 2);
        std::copy_n(u_.data() + usize{y} * width_, width_, row_u_.data());
        std::copy_n(v_.data() + usize{y} * width_, width_, row_v_.data());
    }
    luma_[0] = luma_[1] = luma_[2];
    luma_[width_ + 2] = luma_[width_ + 3] = luma_[width_ + 1];

    // A row that starts after the line start is moved right by the same part of a sample.
    u16* to = out.y.data() + usize{y} * width_;
    const f32 offset = frame.row_offset[row];
    if (offset > 0.001F) {
        const f32 t = 1.0F - offset;
        for (usize i = 0; i < width_; ++i) {
            to[i] = to_10_bit(64.0F + 876.0F * between(luma_.data() + i + 1, t));
        }
    } else {
        for (usize i = 0; i < width_; ++i) {
            to[i] = to_10_bit(64.0F + 876.0F * luma_[i + 2]);
        }
    }
    u16* cb = out.cb.data() + usize{y} * (width_ / 2);
    u16* cr = out.cr.data() + usize{y} * (width_ / 2);
    const f64 angle = options_.hue * std::numbers::pi / 180.0;
    const f32 cosine = static_cast<f32>(std::cos(angle)) * options_.saturation * 896.0F;
    const f32 sine = static_cast<f32>(std::sin(angle)) * options_.saturation * 896.0F;
    for (usize i = 0; i < width_ / 2; ++i) {
        const f32 u = row_u_[2 * i];
        const f32 v = row_v_[2 * i];
        cb[i] = to_10_bit(512.0F + (u * cosine - v * sine) * kUToCb);
        cr[i] = to_10_bit(512.0F + (u * sine + v * cosine) * kVToCr);
    }
}

/// Fills each dropout with the mean of the nearest good rows above and below it in the same field.
void ColourDecoder::conceal(const CompositeFrame& frame, media::VideoPicture& out) const {
    const auto dropped = [&frame](u32 row, u32 from, u32 to) {
        return std::any_of(frame.dropouts.begin(), frame.dropouts.end(),
                           [=](const Dropout& drop) { return drop.row == row && drop.start < to && from < drop.end; });
    };
    const u32 first = traits_.first_active_row;
    for (const Dropout& drop : frame.dropouts) {
        const u32 from = std::max(drop.start, info_.active_start);
        const u32 to = std::min(drop.end, info_.active_start + width_);
        if (drop.row < first || drop.row >= first + height_ || from >= to) {
            continue;
        }
        const u32 y = drop.row - first;
        // The nearest good rows of the same field, up to four lines away.
        s64 above = -1;
        s64 below = -1;
        for (u32 k = 2; k <= 8; k += 2) {
            if (above < 0 && y >= k && !dropped(drop.row - k, from, to)) {
                above = s64{y} - k;
            }
            if (below < 0 && y + k < height_ && !dropped(drop.row + k, from, to)) {
                below = s64{y} + k;
            }
        }
        if (above < 0 && below < 0) {
            continue;
        }
        const auto a = static_cast<usize>(above < 0 ? below : above);
        const auto b = static_cast<usize>(below < 0 ? above : below);
        const auto fill = [&](std::vector<u16>& plane, usize width, usize start, usize end) {
            for (usize x = start; x < end; ++x) {
                plane[y * width + x] = static_cast<u16>((plane[a * width + x] + plane[b * width + x] + 1) / 2);
            }
        };
        const usize x0 = from - info_.active_start;
        const usize x1 = to - info_.active_start;
        fill(out.y, width_, x0, x1);
        fill(out.cb, width_ / 2, x0 / 2, (x1 + 1) / 2);
        fill(out.cr, width_ / 2, x0 / 2, (x1 + 1) / 2);
    }
}

/// Measures the burst of both fields, then decodes the rows.
ColourReport ColourDecoder::decode(const CompositeFrame& frame, media::VideoPicture& out) {
    out.resize(width_, height_);
    references_.assign(frame.rows, RowReference{});
    const usize size = usize{width_} * height_;
    u_.resize(size);
    v_.resize(size);
    low_.resize(size);
    wide_u_.resize(width_ + 2 * taps_.size());
    wide_v_.resize(width_ + 2 * taps_.size());
    luma_.resize(usize{width_} + 4);
    row_u_.resize(width_);
    row_v_.resize(width_);

    ColourReport report;
    colour_ = false;
    if (options_.colour && info_.system != VideoSystem::secam && info_.system != VideoSystem::other) {
        const ColourReport first = measure_burst(frame, 0);
        const ColourReport second = measure_burst(frame, 1);
        report.burst_level = (first.burst_level + second.burst_level) / 2;
        report.burst_steadiness = std::min(first.burst_steadiness, second.burst_steadiness);
        report.colour = colour_ = first.colour && second.colour;
    }
    const u32 from = traits_.first_active_row;
    if (colour_) {
        for (u32 row = from; row < from + height_; ++row) {
            demodulate(frame, row);
        }
    }
    const f32 saturation = options_.saturation;
    if (colour_ && options_.automatic_gain && report.burst_level > 0) {
        options_.saturation *= static_cast<f32>(std::clamp(traits_.burst_level / report.burst_level, 0.5, 3.0));
    }
    for (u32 row = from; row < from + height_; ++row) {
        write_row(frame, row, out);
    }
    options_.saturation = saturation;
    if (options_.conceal_dropouts) {
        conceal(frame, out);
    }
    return report;
}

/// Uses the BT.601 matrix. Two pixels share one chroma sample.
void to_rgba(const media::VideoPicture& picture, std::vector<u8>& rgba) {
    rgba.resize(usize{picture.width} * picture.height * 4);
    const auto byte = [](f32 value) { return static_cast<u8>(std::clamp(value, 0.0F, 255.0F) + 0.5F); };
    for (u32 row = 0; row < picture.height; ++row) {
        const u16* luma = picture.y.data() + usize{row} * picture.width;
        const u16* cb = picture.cb.data() + usize{row} * (picture.width / 2);
        const u16* cr = picture.cr.data() + usize{row} * (picture.width / 2);
        u8* to = rgba.data() + usize{row} * picture.width * 4;
        for (u32 x = 0; x < picture.width; ++x) {
            const f32 y = (static_cast<f32>(luma[x]) - 64.0F) * (255.0F / 876.0F);
            const f32 b = (static_cast<f32>(cb[x / 2]) - 512.0F) * (255.0F / 896.0F);
            const f32 r = (static_cast<f32>(cr[x / 2]) - 512.0F) * (255.0F / 896.0F);
            to[4 * x] = byte(y + 1.402F * r);
            to[4 * x + 1] = byte(y - 0.344136F * b - 0.714136F * r);
            to[4 * x + 2] = byte(y + 1.772F * b);
            to[4 * x + 3] = 255;
        }
    }
}

}  // namespace dc::analog
