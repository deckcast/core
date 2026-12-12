// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dsd_edit.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace dc::dsp {

namespace {

/// The frames on each side of the range that the decoder reads and the modulator runs over.
constexpr u64 kSettleFrames = 2;
/// The bytes of DSD64 on each side of a join that the measurement decodes. The 44.1 kHz filter of DsdToPcm reaches
/// about 512 bytes.
constexpr u64 kWindow64 = 2048;
/// The bytes of DSD64 that the decoder reads past the last measurement window, so that the ends of the decoder and
/// of the modulator stay out of the window.
constexpr u64 kMargin64 = kWindow64 + 512;
/// The samples on each side of the response of the base-rate decoder to one DSD sample.
constexpr s64 kResponseHalf = 128;
/// The base-rate samples at each end of a decoded window that the measurements do not use: there the decoder sees
/// the cut of the window, which differs between two bit streams.
constexpr usize kEdge = 96;
/// The charge offsets that the search tries first, over one period.
constexpr usize kGridSteps = 8;
/// The golden-section steps that refine the best charge offset.
constexpr usize kRefineSteps = 14;
/// The correction impulses at the start of the range: one at each of the first DXD frames.
constexpr usize kCorrections = 24;
/// The DXD frames from the range start to the first correction. A correction there changes no bit before the range,
/// so the modulator state at the join stays the same and the effect of the corrections stays linear.
constexpr usize kCorrectionDelay = 1;
/// The size of the test impulse that measures the effect of a correction.
constexpr f64 kCorrectionTest = 0.05;
/// The passes of the least-squares solution of the corrections: the first, then refinements.
constexpr usize kCorrectionPasses = 4;
/// The other offsets that the join before the range tries when its corrections do not reach kGoodJoin.
constexpr usize kHeadRetries = 8;
/// The join error below which the join before the range needs no other attempt.
constexpr f64 kGoodJoin = 1e-5;
/// The offsets near the best one that the search tries in addition, because the join error is not smooth at small
/// scales.
constexpr usize kExtraOffsets = 16;
/// The top of the band of the DXD. It removes the ultrasonic noise of the old bits, which can otherwise push the
/// modulator into its clip limit.
constexpr f64 kLowpassHz = 50'000.0;
/// The taps of the DXD low-pass.
constexpr usize kLowpassTaps = 141;
/// The bytes of DSD64 next to each end of the range where the DXD keeps its full band. There the new bits stay
/// near the old bits, which makes the joins clean and the corrections linear.
constexpr u64 kFullBand64 = kMargin64 + 512;
/// The bytes of DSD64 over which the DXD changes from the full band to the low-pass.
constexpr u64 kBandRamp64 = 4096;

/// Gives bit k of a DSD byte stream (first sample in bit 7) as 1 or 0.
s32 bit_at(const u8* bytes, u64 k) noexcept {
    return (bytes[k / 8] >> (7U - k % 8)) & 1;
}

/// Sets bit k of a DSD byte stream.
void set_bit(u8* bytes, u64 k, s32 bit) noexcept {
    const auto mask = static_cast<u8>(0x80U >> (k % 8));
    bytes[k / 8] = static_cast<u8>(bit != 0 ? bytes[k / 8] | mask : bytes[k / 8] & ~mask);
}

/// Gives the modified Bessel function I0, for the Kaiser window.
f64 bessel_i0(f64 x) noexcept {
    f64 sum = 1.0;
    f64 term = 1.0;
    const f64 q = x * x / 4.0;
    for (s32 k = 1; k < 64 && term > sum * 1e-17; ++k) {
        term *= q / (static_cast<f64>(k) * static_cast<f64>(k));
        sum += term;
    }
    return sum;
}

/// Gives the taps of a linear-phase low-pass with a Kaiser window (beta 10) and a gain of 1. cutoff is a fraction of
/// the sample rate.
std::vector<f32> lowpass_taps(usize length, f64 cutoff) {
    constexpr f64 kBeta = 10.0;
    std::vector<f64> h(length);
    const f64 centre = static_cast<f64>(length - 1) / 2.0;
    f64 sum = 0.0;
    for (usize i = 0; i < length; ++i) {
        const f64 t = static_cast<f64>(i) - centre;
        const f64 sinc =
            t == 0.0 ? 2.0 * cutoff : std::sin(2.0 * std::numbers::pi * cutoff * t) / (std::numbers::pi * t);
        const f64 r = t / centre;
        h[i] = sinc * bessel_i0(kBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / bessel_i0(kBeta);
        sum += h[i];
    }
    std::vector<f32> taps(length);
    for (usize i = 0; i < length; ++i) {
        taps[i] = static_cast<f32>(h[i] / sum);
    }
    return taps;
}

/// Decodes one channel of DSD bytes to the base rate.
void decode_one(DsdToPcm& decoder, const u8* bytes, u64 size, std::vector<f32>& out) {
    decoder.reset();
    out.clear();
    const std::span<const u8> one(bytes, static_cast<usize>(size));
    decoder.process(std::span<const std::span<const u8>>(&one, 1), out);
    decoder.finish(out);
}

/// The response of the base-rate decoder to a change of +1 (in the ±1 scale) of one DSD sample. The decoder is
/// linear in the samples, and its response depends only on the phase of the sample in the base-rate period.
struct BitResponse {
    u64 period{64};         ///< DSD samples in one base-rate sample.
    std::vector<f64> taps;  ///< 2 × kResponseHalf values for each phase, from sample -kResponseHalf.

    /// Gives the values for the phase of DSD sample k.
    [[nodiscard]] const f64* at(u64 k) const noexcept {
        return taps.data() + (k % period) * static_cast<u64>(2 * kResponseHalf);
    }
};

/// Measures the response of the decoder for each phase: it changes one bit of a test stream and decodes it again.
BitResponse measure_response(DsdToPcm& decoder, u64 period) {
    BitResponse r;
    r.period = period;
    const u64 centre = static_cast<u64>(kResponseHalf) + 128;  // The sample of the changed bit.
    std::vector<u8> base(static_cast<usize>(2 * centre * period / 8), 0x69);
    std::vector<f32> a;
    std::vector<f32> b;
    decode_one(decoder, base.data(), base.size(), a);
    r.taps.resize(static_cast<usize>(period * static_cast<u64>(2 * kResponseHalf)));
    for (u64 p = 0; p < period; ++p) {
        std::vector<u8> t = base;
        const u64 k = centre * period + p;
        const f64 step = bit_at(t.data(), k) != 0 ? -2.0 : 2.0;
        set_bit(t.data(), k, bit_at(t.data(), k) ^ 1);
        decode_one(decoder, t.data(), t.size(), b);
        for (s64 i = -kResponseHalf; i < kResponseHalf; ++i) {
            const u64 at = static_cast<u64>(static_cast<s64>(centre) + i);
            r.taps[static_cast<usize>(p * static_cast<u64>(2 * kResponseHalf) + static_cast<u64>(i + kResponseHalf))] =
                (static_cast<f64>(b[static_cast<usize>(at)]) - static_cast<f64>(a[static_cast<usize>(at)])) / step;
        }
    }
    return r;
}

/// The best join of one channel.
struct JoinChoice {
    u64 bit{0};         ///< The first bit after the join, from the start of the window.
    f64 energy{1e300};  ///< The sum of the squares of the base-rate difference from the new bits in the window.
};

/// The tools and buffers of the join search.
struct JoinScanner {
    DsdToPcm decoder;      ///< A one-channel decoder to the base rate.
    BitResponse response;  ///< Its response to one bit.
    std::vector<u8> joined;
    std::vector<f32> a;
    std::vector<f32> b;
    std::vector<f64> error;

    /// Finds the join in bits z0 to z1 of the window that gives the least energy of difference from the new bits
    /// (both pointers at the first byte of the window). Before the range (head), the old bits come before the join
    /// and the new bits after it. After the range, the new bits come first. The scan starts with the join at z1 and
    /// moves it one bit at a time, and updates the difference with the response of each bit that changes.
    JoinChoice scan(const u8* old_bits, const u8* new_bits, u64 size, u64 z0, u64 z1, bool head) {
        const u8* first = head ? old_bits : new_bits;
        const u8* second = head ? new_bits : old_bits;
        joined.assign(first, first + size);
        for (u64 k = z1; k < size * 8; ++k) {
            set_bit(joined.data(), k, bit_at(second, k));
        }
        decode_one(decoder, joined.data(), size, a);
        decode_one(decoder, new_bits, size, b);
        error.resize(a.size());
        f64 energy = 0.0;
        const usize lo = kEdge;
        const usize hi = a.size() - kEdge;
        for (usize i = 0; i < a.size(); ++i) {
            error[i] = static_cast<f64>(a[i]) - static_cast<f64>(b[i]);
            energy += i >= lo && i < hi ? error[i] * error[i] : 0.0;
        }
        JoinChoice best{z1, energy};
        for (u64 q = z1; q-- > z0;) {
            // Bit q moves to the other side of the join: before the range it becomes new, after it becomes old.
            const s32 change = 2 * (bit_at(new_bits, q) - bit_at(old_bits, q)) * (head ? 1 : -1);
            if (change != 0) {
                const f64 d = static_cast<f64>(change);
                const f64* taps = response.at(q);
                const auto s0 = static_cast<usize>(q / response.period) - static_cast<usize>(kResponseHalf);
                for (usize i = 0; i < static_cast<usize>(2 * kResponseHalf); ++i) {
                    const f64 v = d * taps[i];
                    f64& e = error[s0 + i];
                    if (s0 + i >= lo && s0 + i < hi) {
                        energy += v * (2.0 * e + v);
                    }
                    e += v;
                }
            }
            if (energy < best.energy) {
                best = {q, energy};
            }
        }
        return best;
    }

    /// Gives the largest base-rate difference between the joined bits and the new bits, both over the window.
    f64 largest_difference(const u8* joined_bits, const u8* new_bits, u64 size) {
        decode_one(decoder, joined_bits, size, a);
        decode_one(decoder, new_bits, size, b);
        f64 worst = 0.0;
        for (usize i = kEdge; i + kEdge < a.size(); ++i) {
            worst = std::max(worst, std::fabs(static_cast<f64>(a[i]) - static_cast<f64>(b[i])));
        }
        return worst;
    }
};

/// Finds for each channel the charge offset (a small DC in the zone before a join) that gives the best join. The
/// difference of the running sums of the old and the new bits at the join is the largest part of the join error.
/// Its mean changes linearly with the offset, and its parity repeats with a period of 2 bit charges, so the search
/// tries the offsets of one period on a grid and refines the best one with golden sections. eval gives the best join
/// of each channel for one offset of each channel.
template <typename Eval>
std::vector<f64> search_offsets(usize channels, f64 period, Eval&& eval) {
    std::vector<f64> best(channels, 0.0);
    std::vector<f64> best_energy(channels, 1e300);
    const auto keep = [&](const std::vector<f64>& offsets, const std::vector<JoinChoice>& joins) {
        for (usize c = 0; c < channels; ++c) {
            if (joins[c].energy < best_energy[c]) {
                best_energy[c] = joins[c].energy;
                best[c] = offsets[c];
            }
        }
    };
    const f64 step = period / static_cast<f64>(kGridSteps);
    for (usize g = 0; g < kGridSteps; ++g) {
        const std::vector<f64> offsets(channels, -period / 2.0 + step * static_cast<f64>(g));
        keep(offsets, eval(offsets));
    }
    // Golden sections in [best - step, best + step] of each channel, all channels in each evaluation.
    constexpr f64 kGolden = 0.6180339887498949;
    std::vector<f64> lo(channels);
    std::vector<f64> hi(channels);
    std::vector<f64> x1(channels);
    std::vector<f64> x2(channels);
    for (usize c = 0; c < channels; ++c) {
        lo[c] = best[c] - step;
        hi[c] = best[c] + step;
        x1[c] = hi[c] - kGolden * (hi[c] - lo[c]);
        x2[c] = lo[c] + kGolden * (hi[c] - lo[c]);
    }
    std::vector<JoinChoice> f1 = eval(x1);
    keep(x1, f1);
    std::vector<JoinChoice> f2 = eval(x2);
    keep(x2, f2);
    std::vector<f64> next(channels);
    std::vector<bool> left(channels);
    for (usize i = 0; i < kRefineSteps; ++i) {
        for (usize c = 0; c < channels; ++c) {
            left[c] = f1[c].energy < f2[c].energy;
            if (left[c]) {
                hi[c] = x2[c];
                x2[c] = x1[c];
                f2[c] = f1[c];
                x1[c] = hi[c] - kGolden * (hi[c] - lo[c]);
                next[c] = x1[c];
            } else {
                lo[c] = x1[c];
                x1[c] = x2[c];
                f1[c] = f2[c];
                x2[c] = lo[c] + kGolden * (hi[c] - lo[c]);
                next[c] = x2[c];
            }
        }
        const std::vector<JoinChoice> f = eval(next);
        keep(next, f);
        for (usize c = 0; c < channels; ++c) {
            (left[c] ? f1[c] : f2[c]) = f[c];
        }
    }
    // Offsets spread over ±0.3 steps around the best one, in a fixed order.
    const std::vector<f64> centre = best;
    for (usize i = 0; i < kExtraOffsets; ++i) {
        const f64 t = 2.0 * static_cast<f64>((i * 7919U + 13U) % 997U) / 997.0 - 1.0;
        for (usize c = 0; c < channels; ++c) {
            next[c] = centre[c] + 0.3 * step * t;
        }
        keep(next, eval(next));
    }
    return best;
}

/// Solves min |e + R a| for a by the normal equations, where R has one column for each correction. A very small
/// ridge keeps the system regular.
std::vector<f64> least_squares(const std::vector<std::vector<f64>>& columns, const std::vector<f64>& e) {
    const usize k = columns.size();
    std::vector<std::vector<f64>> m(k, std::vector<f64>(k + 1, 0.0));
    f64 trace = 0.0;
    for (usize i = 0; i < k; ++i) {
        for (usize j = 0; j < k; ++j) {
            f64 sum = 0.0;
            for (usize t = 0; t < e.size(); ++t) {
                sum += columns[i][t] * columns[j][t];
            }
            m[i][j] = sum;
        }
        f64 sum = 0.0;
        for (usize t = 0; t < e.size(); ++t) {
            sum -= columns[i][t] * e[t];
        }
        m[i][k] = sum;
        trace += m[i][i];
    }
    for (usize i = 0; i < k; ++i) {
        m[i][i] += 1e-9 * trace / static_cast<f64>(k) + 1e-30;
    }
    for (usize c = 0; c < k; ++c) {
        usize pivot = c;
        for (usize r = c + 1; r < k; ++r) {
            if (std::fabs(m[r][c]) > std::fabs(m[pivot][c])) {
                pivot = r;
            }
        }
        std::swap(m[c], m[pivot]);
        for (usize r = 0; r < k; ++r) {
            if (r != c) {
                const f64 f = m[r][c] / m[c][c];
                for (usize t = c; t <= k; ++t) {
                    m[r][t] -= f * m[c][t];
                }
            }
        }
    }
    std::vector<f64> a(k);
    for (usize c = 0; c < k; ++c) {
        a[c] = m[c][k] / m[c][c];
    }
    return a;
}

/// Gives the DXD frames of the window in order: it decodes the old bytes a frame at a time, low-passes them at
/// kLowpassHz with no delay inside the range, away from its ends, and gives each frame in the range to the processor
/// once. Near the ends of the range the DXD keeps the full band, with a linear change between the two.
class DxdSource {
public:
    /// Keeps the settings. from and to are the bytes of the window, first and end the bytes of the range.
    DxdSource(DsdToPcm& decoder, std::span<std::vector<u8>> channels, u64 from, u64 to, u64 frame, u64 per_dxd,
              u64 first, u64 end, const DxdProcessor& processor, u32 dxd_rate, u64 full_band, u64 ramp)
        : decoder_(decoder),
          channels_(channels),
          read_(from),
          to_(to),
          frame_(frame),
          from_(from),
          per_dxd_(per_dxd),
          first_(first),
          end_(end),
          processor_(processor),
          dxd_rate_(dxd_rate),
          full_band_(full_band),
          ramp_(ramp),
          in_(channels.size()),
          taps_(lowpass_taps(kLowpassTaps, kLowpassHz / static_cast<f64>(dxd_rate))),
          history_(channels.size(), std::vector<f32>(2 * kLowpassTaps, 0.0F)) {}

    /// Appends the next count DXD frames (fewer at the end of the window) to out.
    void pull(u64 count, std::vector<f32>& out) {
        const usize n = channels_.size();
        while ((pending_.size() - used_) / n < count && !done_) {
            decode_more();
        }
        const u64 frames = std::min<u64>(count, (pending_.size() - used_) / n);
        f32* block = pending_.data() + used_;
        // The frames of the block in the range, from its first DXD frame.
        const u64 region_first = (first_ - from_) / per_dxd_;
        const u64 region_end = (end_ - from_) / per_dxd_;
        const u64 a = std::clamp(region_first, next_, next_ + frames);
        const u64 b = std::clamp(region_end, next_, next_ + frames);
        if (b > a) {
            processor_(std::span<f32>(block + static_cast<usize>(a - next_) * n, static_cast<usize>(b - a) * n), n,
                       a - region_first, dxd_rate_);
        }
        const auto values = static_cast<usize>(frames) * n;
        out.insert(out.end(), block, block + values);
        used_ += values;
        next_ += frames;
        if (used_ > (1U << 20U)) {
            pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(used_));
            used_ = 0;
        }
    }

private:
    /// Decodes the next frame of old bytes, or finishes the decoder at the end of the window, and low-passes the new
    /// frames into pending_.
    void decode_more() {
        raw_.clear();
        if (read_ >= to_) {
            decoder_.finish(raw_);
            // Silence after the end gives the last frames of the filter.
            raw_.resize(raw_.size() + (kLowpassTaps / 2) * channels_.size(), 0.0F);
            done_ = true;
        } else {
            const u64 len = std::min(frame_, to_ - read_);
            for (usize c = 0; c < channels_.size(); ++c) {
                in_[c] = std::span<const u8>(channels_[c].data() + read_, static_cast<usize>(len));
            }
            decoder_.process(in_, raw_);
            read_ += len;
        }
        const usize n = channels_.size();
        for (usize i = 0; i + n <= raw_.size(); i += n) {
            place_ = place_ == 0 ? kLowpassTaps - 1 : place_ - 1;
            for (usize c = 0; c < n; ++c) {
                history_[c][place_] = raw_[i + c];
                history_[c][place_ + kLowpassTaps] = raw_[i + c];
            }
            // The output of the frame kLowpassTaps / 2 back, which is at the centre of the taps.
            if (++filled_ > kLowpassTaps / 2) {
                const f32 w = band_weight(from_ + (filled_ - 1 - kLowpassTaps / 2) * per_dxd_);
                for (usize c = 0; c < n; ++c) {
                    const f32* x = history_[c].data() + place_;
                    f32 sum = 0.0F;
                    if (w > 0.0F) {
                        for (usize k = 0; k < kLowpassTaps; ++k) {
                            sum += taps_[k] * x[k];
                        }
                    }
                    pending_.push_back(w * sum + (1.0F - w) * x[kLowpassTaps / 2]);
                }
            }
        }
    }

    /// Gives the part of the low-passed DXD in the frame at a byte: 0 near the ends of the range and outside it, 1
    /// further inside.
    [[nodiscard]] f32 band_weight(u64 at) const noexcept {
        if (at < first_ + full_band_ || at + full_band_ >= end_) {
            return 0.0F;
        }
        const u64 inside = std::min(at - (first_ + full_band_), end_ - full_band_ - at);
        return static_cast<f32>(std::min<f64>(1.0, static_cast<f64>(inside) / static_cast<f64>(ramp_)));
    }

    DsdToPcm& decoder_;
    std::span<std::vector<u8>> channels_;
    u64 read_;   // The next byte to decode.
    u64 to_;     // The byte after the window.
    u64 frame_;  // The bytes of one SACD frame.
    u64 from_;   // The first byte of the window.
    u64 per_dxd_;
    u64 first_;
    u64 end_;
    const DxdProcessor& processor_;
    u32 dxd_rate_;
    u64 full_band_;  // The bytes next to each end of the range with the full band.
    u64 ramp_;       // The bytes of the change to the low-pass.
    std::vector<std::span<const u8>> in_;
    std::vector<f32> taps_;                  // The low-pass taps.
    std::vector<std::vector<f32>> history_;  // The last raw frames of each channel, twice.
    usize place_{0};                         // The newest place in history_.
    u64 filled_{0};                          // The raw frames since the start.
    std::vector<f32> raw_;                   // The decoded frames before the low-pass.
    std::vector<f32> pending_;
    usize used_{0};  // Values of pending_ that are given out.
    u64 next_{0};    // The DXD frame of pending_[used_], from the start of the window.
    bool done_{false};
};

/// Runs a copy of the encoder over DXD frames, with a DC offset for each channel on the first zone frames, and gives
/// the bytes of each channel.
std::vector<std::vector<u8>> run_trial(const PcmToDsd& encoder, const std::vector<f32>& dxd, usize n, u64 zone,
                                       const std::vector<f64>& offsets) {
    PcmToDsd e = encoder;
    std::vector<f32> head(dxd.begin(), dxd.begin() + static_cast<std::ptrdiff_t>(zone * n));
    for (usize i = 0; i < static_cast<usize>(zone); ++i) {
        for (usize c = 0; c < n; ++c) {
            head[i * n + c] += static_cast<f32>(offsets[c]);
        }
    }
    std::vector<std::vector<u8>> out(n);
    e.process(head, out);
    e.process(std::span<const f32>(dxd).subspan(static_cast<usize>(zone) * n), out);
    return out;
}

/// Writes the bits from first_bit to end_bit (counted from the start of the channel) of src, which starts at byte
/// at, over the channel, and counts the bits outside the range that change.
void put_bits(std::vector<u8>& channel, const std::vector<u8>& src, u64 at, u64 first_bit, u64 end_bit, u64 range_first,
              u64 range_end, u64& changed_outside) {
    u64 k = first_bit;
    while (k < end_bit) {
        if (k % 8 == 0 && k + 8 <= end_bit && k >= range_first * 8 && k + 8 <= range_end * 8) {
            // A whole byte in the range.
            const u64 run = std::min(end_bit / 8, range_end) - k / 8;
            std::copy_n(src.begin() + static_cast<std::ptrdiff_t>(k / 8 - at), run,
                        channel.begin() + static_cast<std::ptrdiff_t>(k / 8));
            k += run * 8;
            continue;
        }
        const s32 b = bit_at(src.data(), k - at * 8);
        if ((k < range_first * 8 || k >= range_end * 8) && bit_at(channel.data(), k) != b) {
            ++changed_outside;
        }
        set_bit(channel.data(), k, b);
        ++k;
    }
}

}  // namespace

/// Decodes the window of the range, processes the DXD samples in the range, modulates the window again, and chooses
/// the joins to the old bits before and after the range.
Result<DsdEditResult> process_dsd_region(std::span<std::vector<u8>> channels, u32 dsd_rate, DsdFrameRange range,
                                         const DxdProcessor& processor, PcmToDsdOptions options) {
    const usize n = channels.size();
    if (n == 0) {
        return Error{ErrorCode::invalid_argument, "A DSD edit needs at least one channel."};
    }
    const u64 total = channels[0].size();
    for (const auto& ch : channels) {
        if (ch.size() != total) {
            return Error{ErrorCode::invalid_argument, "All DSD channels must have the same size."};
        }
    }
    const u32 base = dsd_rate % 2'822'400 == 0 ? 44'100 : 48'000;
    const u32 dxd_rate = 8 * base;
    auto decoder = DsdToPcm::make(dsd_rate, dxd_rate, n);
    if (!decoder.ok()) {
        return decoder.error();
    }
    auto encoder = PcmToDsd::make(dxd_rate, dsd_rate, n, options);
    if (!encoder.ok()) {
        return encoder.error();
    }
    auto checker = DsdToPcm::make(dsd_rate, base, 1);
    if (!checker.ok()) {
        return checker.error();
    }
    const u64 frame = dsd_frame_bytes(dsd_rate);
    if (range.count == 0 || range.first + range.count > total / frame) {
        return Error{ErrorCode::invalid_argument, "The range of frames is outside the DSD audio."};
    }
    const u64 m = dsd_rate / (64U * base);  // The DSD multiple: 1 for DSD64.
    const u64 first = range.first * frame;  // The first byte of the range.
    const u64 end = first + range.count * frame;
    const u64 window = kWindow64 * m;
    const u64 margin = kMargin64 * m;
    const u64 settle = kSettleFrames * frame;
    // A join needs the settle frames and the measurement windows in the audio. Without them, the new bits go to the
    // start or to the end of the audio.
    const bool head_join = first >= settle;
    const bool tail_join = total - end >= settle + margin;
    const u64 start = head_join ? first - settle : 0;
    const u64 stop = tail_join ? end + settle + margin : total;
    const u64 zone = (frame - window) / m;  // DXD frames of the charge offset before a join.
    const f64 period = 4.0 / static_cast<f64>((frame - window) * 8);

    JoinScanner scanner{std::move(checker.value()), {}, {}, {}, {}, {}};
    scanner.response = measure_response(scanner.decoder, 64 * m);
    DxdSource source(decoder.value(), channels, start, stop, frame, m, first, end, processor, dxd_rate, kFullBand64 * m,
                     kBandRamp64 * m);
    DsdEditResult result;
    result.bytes_changed = end - first;
    PcmToDsd main = encoder.value();
    u64 coded = start;  // The byte of each channel that the main encoder gives next.
    std::vector<f32> dxd;

    if (head_join) {
        // The head: the old bits up to the range, then the new bits. A join leaves an error below 20 kHz that is
        // linear in the modulator input after it, so small impulses at the first DXD frames of the range cancel it:
        // their sizes are the least-squares solution for the measured effect of each impulse on the error.
        source.pull((first + window + margin - start) / m, dxd);
        const u64 f0 = (first - start) / m;  // The DXD frame of the range start.
        const u64 w0 = first - window;
        const u64 w1 = first + window;
        // A small DC offset in the first settle frame, whose bits the edit does not keep, sets the modulator state at
        // the join. The search finds the offsets that give the least error at the join before the corrections.
        std::vector<JoinChoice> joins(n);
        const auto eval = [&](const std::vector<f64>& offsets) {
            const auto out = run_trial(encoder.value(), dxd, n, zone, offsets);
            for (usize c = 0; c < n; ++c) {
                joins[c] = scanner.scan(channels[c].data() + w0, out[c].data() + (w0 - start), w1 - w0, window * 8,
                                        window * 8, true);
            }
            return joins;
        };
        std::vector<f64> offsets = search_offsets(n, period, eval);
        // The bytes of the encoder up to two frames before the range, with the offsets, and its state there.
        std::vector<std::vector<u8>> pre(n);
        PcmToDsd warm = encoder.value();
        const auto warm_up = [&](const std::vector<f64>& offs) {
            std::vector<f32> head(dxd.begin(), dxd.begin() + static_cast<std::ptrdiff_t>((f0 - 2) * n));
            for (usize i = 0; i < static_cast<usize>(zone); ++i) {
                for (usize c = 0; c < n; ++c) {
                    head[i * n + c] += static_cast<f32>(offs[c]);
                }
            }
            warm = encoder.value();
            for (auto& v : pre) {
                v.clear();
            }
            warm.process(head, pre);
        };
        // Runs the encoder from two frames before the range with corrections (channel by channel, kCorrections
        // values each), and gives the bytes of each channel from the start of the window.
        const auto run = [&](const std::vector<f64>& a, PcmToDsd& e) {
            e = warm;
            std::vector<f32> rest(dxd.begin() + static_cast<std::ptrdiff_t>((f0 - 2) * n), dxd.end());
            for (usize c = 0; c < n; ++c) {
                for (usize j = 0; j < kCorrections; ++j) {
                    rest[(2 + kCorrectionDelay + j) * n + c] += static_cast<f32>(a[c * kCorrections + j]);
                }
            }
            std::vector<std::vector<u8>> bytes = pre;
            e.process(rest, bytes);
            return bytes;
        };
        // The error of each channel, without the window edges: the old bits up to the range and the new bits after
        // it, against the reference bits.
        std::vector<std::vector<f32>> reference(n);
        std::vector<u8> joined;
        std::vector<f32> decoded;
        const auto errors = [&](const std::vector<std::vector<u8>>& bytes) {
            std::vector<std::vector<f64>> e(n);
            for (usize c = 0; c < n; ++c) {
                joined.assign(channels[c].begin() + static_cast<std::ptrdiff_t>(w0),
                              channels[c].begin() + static_cast<std::ptrdiff_t>(first));
                joined.insert(joined.end(), bytes[c].begin() + static_cast<std::ptrdiff_t>(first - start),
                              bytes[c].begin() + static_cast<std::ptrdiff_t>(w1 - start));
                decode_one(scanner.decoder, joined.data(), joined.size(), decoded);
                e[c].resize(decoded.size() - 2 * kEdge);
                for (usize i = 0; i < e[c].size(); ++i) {
                    e[c][i] = static_cast<f64>(decoded[i + kEdge]) - static_cast<f64>(reference[c][i + kEdge]);
                }
            }
            return e;
        };
        const auto largest = [](const std::vector<f64>& v) {
            f64 worst = 0.0;
            for (const f64 x : v) {
                worst = std::max(worst, std::fabs(x));
            }
            return worst;
        };
        // One attempt with the offsets: the least-squares corrections of each channel and their errors.
        PcmToDsd trial = encoder.value();
        bool short_output = false;
        const auto attempt = [&](const std::vector<f64>& offs, std::vector<f64>& best, std::vector<f64>& best_error) {
            warm_up(offs);
            const auto plain = run(std::vector<f64>(n * kCorrections, 0.0), trial);
            for (usize c = 0; c < n; ++c) {
                if (start + plain[c].size() < w1) {
                    short_output = true;
                    return;
                }
                decode_one(scanner.decoder, plain[c].data() + (w0 - start), w1 - w0, reference[c]);
            }
            const auto e0 = errors(plain);
            // The effect of each correction on the error, measured with a test impulse on all channels at once.
            std::vector<std::vector<std::vector<f64>>> columns(n, std::vector<std::vector<f64>>(kCorrections));
            for (usize j = 0; j < kCorrections; ++j) {
                std::vector<f64> a(n * kCorrections, 0.0);
                for (usize c = 0; c < n; ++c) {
                    a[c * kCorrections + j] = kCorrectionTest;
                }
                const auto e = errors(run(a, trial));
                for (usize c = 0; c < n; ++c) {
                    columns[c][j].resize(e[c].size());
                    for (usize i = 0; i < e[c].size(); ++i) {
                        columns[c][j][i] = (e[c][i] - e0[c][i]) / kCorrectionTest;
                    }
                }
            }
            best.assign(n * kCorrections, 0.0);
            best_error.resize(n);
            for (usize c = 0; c < n; ++c) {
                best_error[c] = largest(e0[c]);
            }
            std::vector<f64> a(n * kCorrections, 0.0);
            auto e = e0;
            for (usize pass = 0; pass < kCorrectionPasses; ++pass) {
                for (usize c = 0; c < n; ++c) {
                    const auto step = least_squares(columns[c], e[c]);
                    for (usize j = 0; j < kCorrections; ++j) {
                        a[c * kCorrections + j] += step[j];
                    }
                }
                e = errors(run(a, trial));
                for (usize c = 0; c < n; ++c) {
                    const f64 worst = largest(e[c]);
                    if (worst < best_error[c]) {
                        best_error[c] = worst;
                        std::copy_n(a.begin() + static_cast<std::ptrdiff_t>(c * kCorrections), kCorrections,
                                    best.begin() + static_cast<std::ptrdiff_t>(c * kCorrections));
                    }
                }
            }
        };
        std::vector<f64> corrections;
        std::vector<f64> join_errors;
        attempt(offsets, corrections, join_errors);
        // The corrections can fail to converge from some modulator states. Then other offsets near the best one give
        // other states. Each channel keeps its best attempt, because a channel depends only on its own offset.
        constexpr std::array<f64, kHeadRetries> kShifts{0.002, -0.003, 0.005, -0.007, 0.011, -0.013, 0.017, -0.019};
        for (usize retry = 0; retry < kHeadRetries && !short_output; ++retry) {
            if (*std::max_element(join_errors.begin(), join_errors.end()) < kGoodJoin) {
                break;
            }
            std::vector<f64> offs = offsets;
            for (usize c = 0; c < n; ++c) {
                offs[c] += kShifts[retry] * period / static_cast<f64>(kGridSteps);
            }
            std::vector<f64> other;
            std::vector<f64> other_errors;
            attempt(offs, other, other_errors);
            for (usize c = 0; c < n && !short_output; ++c) {
                if (other_errors[c] < join_errors[c]) {
                    join_errors[c] = other_errors[c];
                    offsets[c] = offs[c];
                    std::copy_n(other.begin() + static_cast<std::ptrdiff_t>(c * kCorrections), kCorrections,
                                corrections.begin() + static_cast<std::ptrdiff_t>(c * kCorrections));
                }
            }
        }
        if (short_output) {
            return Error{ErrorCode::internal, "The DSD edit did not get enough bits for the join before the range."};
        }
        // When the corrections fail (for example near the clip limit of the modulator), the join can move into the
        // second settle frame before the range, as after the range: offsets in the first settle frame, and a scan
        // for the best join bit. The channels share the encoder, so the method with the smaller worst error is used.
        const f64 corrected = *std::max_element(join_errors.begin(), join_errors.end());
        std::vector<JoinChoice> moved(n);
        f64 moved_worst = 1e300;
        std::vector<f64> moved_offsets;
        const u64 m0 = first - frame - window;  // The window of a moved join.
        const u64 m1 = first + window;
        if (corrected > kGoodJoin) {
            const auto scan_eval = [&](const std::vector<f64>& offs) {
                const auto out = run_trial(encoder.value(), dxd, n, zone, offs);
                for (usize c = 0; c < n; ++c) {
                    moved[c] = scanner.scan(channels[c].data() + m0, out[c].data() + (m0 - start), m1 - m0, window * 8,
                                            (frame + window) * 8, true);
                }
                return moved;
            };
            moved_offsets = search_offsets(n, period, scan_eval);
            const auto out = run_trial(encoder.value(), dxd, n, zone, moved_offsets);
            scan_eval(moved_offsets);
            moved_worst = 0.0;
            for (usize c = 0; c < n; ++c) {
                std::vector<u8> bits(channels[c].begin() + static_cast<std::ptrdiff_t>(m0),
                                     channels[c].begin() + static_cast<std::ptrdiff_t>(m1));
                for (u64 k = moved[c].bit; k < (m1 - m0) * 8; ++k) {
                    set_bit(bits.data(), k, bit_at(out[c].data() + (m0 - start), k));
                }
                moved_worst = std::max(moved_worst,
                                       scanner.largest_difference(bits.data(), out[c].data() + (m0 - start), m1 - m0));
            }
        }
        std::vector<std::vector<u8>> out;
        if (moved_worst < corrected) {
            main = encoder.value();
            std::vector<f32> head(dxd.begin(), dxd.begin() + static_cast<std::ptrdiff_t>(zone * n));
            for (usize i = 0; i < static_cast<usize>(zone); ++i) {
                for (usize c = 0; c < n; ++c) {
                    head[i * n + c] += static_cast<f32>(moved_offsets[c]);
                }
            }
            out.resize(n);
            main.process(head, out);
            main.process(std::span<const f32>(dxd).subspan(static_cast<usize>(zone) * n), out);
            result.join_error = moved_worst;
            for (usize c = 0; c < n; ++c) {
                put_bits(channels[c], out[c], start, m0 * 8 + moved[c].bit, (start + out[c].size()) * 8, first, end,
                         result.join_bits);
            }
        } else {
            warm_up(offsets);
            out = run(corrections, main);
            result.join_error = corrected;
            for (usize c = 0; c < n; ++c) {
                put_bits(channels[c], out[c], start, first * 8, (start + out[c].size()) * 8, first, end,
                         result.join_bits);
            }
        }
        coded = start + out[0].size();
        dxd.clear();
    }

    // The range: from here the new bits replace the old bits.
    const u64 body_end = tail_join ? end : stop;
    u64 fed = head_join ? first + window + margin : start;  // The first byte whose DXD frame is not in the encoder.
    std::vector<std::vector<u8>> out(n);
    // Writes the new bytes of the main encoder over the old bytes.
    const auto write_all = [&](std::vector<std::vector<u8>>& bytes) {
        for (usize c = 0; c < n; ++c) {
            put_bits(channels[c], bytes[c], coded, coded * 8, (coded + bytes[c].size()) * 8, first, end,
                     result.join_bits);
        }
        coded += bytes[0].size();
        for (auto& v : bytes) {
            v.clear();
        }
    };
    while (fed < body_end) {
        const u64 count = std::min(frame, body_end - fed) / m;
        dxd.clear();
        source.pull(count, dxd);
        if (dxd.empty()) {
            break;
        }
        main.process(dxd, out);
        fed += count * m;
        write_all(out);
    }

    if (!tail_join) {
        main.finish(out);
        write_all(out);
        result.modulator_resets = main.modulator_resets();
        return result;
    }

    // The tail: charge offsets in the first settle frame after the range, the join in the second.
    const u64 from = coded;  // The first byte that the tail encoder gives.
    dxd.clear();
    source.pull(stop, dxd);
    const u64 w0 = end + frame - window;
    const u64 w1 = end + settle + window;
    std::vector<JoinChoice> joins(n);
    bool short_output = false;
    const auto eval = [&](const std::vector<f64>& offsets) {
        const auto trial = run_trial(main, dxd, n, zone, offsets);
        for (usize c = 0; c < n; ++c) {
            if (from + trial[c].size() < w1) {
                short_output = true;
                return joins;
            }
            joins[c] = scanner.scan(channels[c].data() + w0, trial[c].data() + (w0 - from), w1 - w0, window * 8,
                                    (frame + window) * 8, false);
        }
        return joins;
    };
    const std::vector<f64> offsets = search_offsets(n, period, eval);
    eval(offsets);
    if (short_output) {
        return Error{ErrorCode::internal, "The DSD edit did not get enough bits for the join after the range."};
    }
    PcmToDsd tail = main;
    std::vector<f32> head(dxd.begin(), dxd.begin() + static_cast<std::ptrdiff_t>(zone * n));
    for (usize i = 0; i < static_cast<usize>(zone); ++i) {
        for (usize c = 0; c < n; ++c) {
            head[i * n + c] += static_cast<f32>(offsets[c]);
        }
    }
    tail.process(head, out);
    tail.process(std::span<const f32>(dxd).subspan(static_cast<usize>(zone) * n), out);
    for (usize c = 0; c < n; ++c) {
        std::vector<u8> joined(channels[c].begin() + static_cast<std::ptrdiff_t>(w0),
                               channels[c].begin() + static_cast<std::ptrdiff_t>(w1));
        for (u64 k = 0; k < joins[c].bit; ++k) {
            set_bit(joined.data(), k, bit_at(out[c].data() + (w0 - from), k));
        }
        result.join_error = std::max(result.join_error,
                                     scanner.largest_difference(joined.data(), out[c].data() + (w0 - from), w1 - w0));
        put_bits(channels[c], out[c], from, from * 8, w0 * 8 + joins[c].bit, first, end, result.join_bits);
    }
    result.modulator_resets = tail.modulator_resets();
    return result;
}

/// Multiplies each DXD sample by the linear gain.
Result<DsdEditResult> apply_dsd_gain(std::span<std::vector<u8>> channels, u32 dsd_rate, DsdFrameRange range,
                                     f32 gain_db) {
    const auto gain = static_cast<f32>(std::pow(10.0, static_cast<f64>(gain_db) / 20.0));
    return process_dsd_region(channels, dsd_rate, range, [gain](std::span<f32> block, usize, u64, u32) {
        for (f32& v : block) {
            v *= gain;
        }
    });
}

/// Multiplies each DXD frame by the fade gain at its place in the range.
Result<DsdEditResult> apply_dsd_fade(std::span<std::vector<u8>> channels, u32 dsd_rate, DsdFrameRange range,
                                     FadeCurve curve, bool fade_in) {
    const u32 base = dsd_rate % 2'822'400 == 0 ? 44'100 : 48'000;
    const u64 length = range.count * 8 * base / kDsdFramesPerSecond;  // DXD frames in the range.
    const f64 last = static_cast<f64>(std::max<u64>(length, 2) - 1);
    return process_dsd_region(channels, dsd_rate, range, [=](std::span<f32> block, usize n, u64 offset, u32) {
        for (usize i = 0; i < block.size() / n; ++i) {
            const auto t = static_cast<f32>(static_cast<f64>(offset + i) / last);
            const f32 g = fade_in ? fade_in_gain(curve, t) : fade_out_gain(curve, t);
            for (usize c = 0; c < n; ++c) {
                block[i * n + c] *= g;
            }
        }
    });
}

}  // namespace dc::dsp
