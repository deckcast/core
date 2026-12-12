// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dsd.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define DC_DSD_SSE 1
#elif defined(__ARM_NEON) || defined(_M_ARM64)
#include <arm_neon.h>
#define DC_DSD_NEON 1
#endif

namespace dc::dsp {

namespace {

/// The DSD byte of silence: 01101001 has as many ones as zeros.
constexpr u8 kSilence = 0x69;
/// The cut-off of stage 1.
constexpr f64 kStage1Cutoff = 100'000.0;
/// The stage-1 centre is this many stage-1 samples back, less one DSD sample.
constexpr u32 kStage1Centre = 11;
/// The Kaiser window parameter of both stages: about 100 dB of stop-band attenuation.
constexpr f64 kKaiserBeta = 10.0;

/// Gives the modified Bessel function of order 0, from its power series.
f64 bessel_i0(f64 x) noexcept {
    f64 sum = 1.0;
    f64 term = 1.0;
    const f64 q = x * x / 4.0;
    for (s32 k = 1; k < 64; ++k) {
        term *= q / (static_cast<f64>(k) * static_cast<f64>(k));
        sum += term;
        if (term < sum * 1e-17) {
            break;
        }
    }
    return sum;
}

/// Gives a low-pass FIR of odd length n with a Kaiser window and a cut-off as a fraction of the rate. The sum of the
/// taps is gain.
std::vector<f64> kaiser_lowpass(usize n, f64 cutoff, f64 gain) {
    std::vector<f64> h(n);
    const f64 centre = static_cast<f64>(n - 1) / 2.0;
    const f64 norm = bessel_i0(kKaiserBeta);
    f64 sum = 0.0;
    for (usize i = 0; i < n; ++i) {
        const f64 t = static_cast<f64>(i) - centre;
        const f64 sinc =
            t == 0.0 ? 2.0 * cutoff : std::sin(2.0 * std::numbers::pi * cutoff * t) / (std::numbers::pi * t);
        const f64 r = centre == 0.0 ? 0.0 : t / centre;
        const f64 w = bessel_i0(kKaiserBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / norm;
        h[i] = sinc * w;
        sum += h[i];
    }
    for (auto& v : h) {
        v *= gain / sum;
    }
    return h;
}

/// Gives the dot product of two float arrays. It uses SSE or NEON with four vector sums, because compilers do not
/// vectorise a float sum without fast-math. Other targets use four scalar sums.
f32 dot(const f32* a, const f32* b, usize n) noexcept {
    usize k = 0;
    f32 total = 0.0F;
#if defined(DC_DSD_SSE)
    __m128 s0 = _mm_setzero_ps();
    __m128 s1 = _mm_setzero_ps();
    __m128 s2 = _mm_setzero_ps();
    __m128 s3 = _mm_setzero_ps();
    for (; k + 16 <= n; k += 16) {
        s0 = _mm_add_ps(s0, _mm_mul_ps(_mm_loadu_ps(a + k), _mm_loadu_ps(b + k)));
        s1 = _mm_add_ps(s1, _mm_mul_ps(_mm_loadu_ps(a + k + 4), _mm_loadu_ps(b + k + 4)));
        s2 = _mm_add_ps(s2, _mm_mul_ps(_mm_loadu_ps(a + k + 8), _mm_loadu_ps(b + k + 8)));
        s3 = _mm_add_ps(s3, _mm_mul_ps(_mm_loadu_ps(a + k + 12), _mm_loadu_ps(b + k + 12)));
    }
    alignas(16) f32 lanes[4];
    _mm_store_ps(lanes, _mm_add_ps(_mm_add_ps(s0, s1), _mm_add_ps(s2, s3)));
    total = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);
#elif defined(DC_DSD_NEON)
    float32x4_t s0 = vdupq_n_f32(0.0F);
    float32x4_t s1 = vdupq_n_f32(0.0F);
    float32x4_t s2 = vdupq_n_f32(0.0F);
    float32x4_t s3 = vdupq_n_f32(0.0F);
    for (; k + 16 <= n; k += 16) {
        s0 = vmlaq_f32(s0, vld1q_f32(a + k), vld1q_f32(b + k));
        s1 = vmlaq_f32(s1, vld1q_f32(a + k + 4), vld1q_f32(b + k + 4));
        s2 = vmlaq_f32(s2, vld1q_f32(a + k + 8), vld1q_f32(b + k + 8));
        s3 = vmlaq_f32(s3, vld1q_f32(a + k + 12), vld1q_f32(b + k + 12));
    }
    const float32x4_t s = vaddq_f32(vaddq_f32(s0, s1), vaddq_f32(s2, s3));
    total = (vgetq_lane_f32(s, 0) + vgetq_lane_f32(s, 1)) + (vgetq_lane_f32(s, 2) + vgetq_lane_f32(s, 3));
#else
    f32 s0 = 0.0F;
    f32 s1 = 0.0F;
    f32 s2 = 0.0F;
    f32 s3 = 0.0F;
    for (; k + 4 <= n; k += 4) {
        s0 += a[k] * b[k];
        s1 += a[k + 1] * b[k + 1];
        s2 += a[k + 2] * b[k + 2];
        s3 += a[k + 3] * b[k + 3];
    }
    total = (s0 + s1) + (s2 + s3);
#endif
    for (; k < n; ++k) {
        total += a[k] * b[k];
    }
    return total;
}

}  // namespace

/// Checks the rates, designs both filters and makes the stage-1 byte tables.
Result<DsdToPcm> DsdToPcm::make(u32 dsd_rate, u32 out_rate, usize channels) {
    if (channels == 0 || channels > 16) {
        return Error{ErrorCode::invalid_argument, "The converter takes 1 to 16 channels."};
    }
    u32 base = 0;
    if (dsd_rate % 2'822'400 == 0) {
        base = 44'100;
    } else if (dsd_rate % 3'072'000 == 0) {
        base = 48'000;
    }
    const u32 m = base == 0 ? 0 : dsd_rate / (base * 64);
    if (m == 0 || m > 16 || (m & (m - 1)) != 0) {
        return Error{ErrorCode::invalid_argument, "The DSD rate must be DSD64 to DSD1024."};
    }
    if (out_rate % base != 0 ||
        (out_rate / base != 1 && out_rate / base != 2 && out_rate / base != 4 && out_rate / base != 8)) {
        return Error{ErrorCode::invalid_argument, "The output rate must be 1, 2, 4 or 8 times the base rate."};
    }
    DsdToPcm c;
    c.m_ = m;
    c.d1_ = 8 * m;
    c.r2_ = 8 * base / out_rate;
    // Stage 1: the centre is kStage1Centre × d1 - 1 DSD samples back, so stage-1 sample i is at input time
    // (i - kStage1Centre + 1) × d1. The length is a multiple of 8, and the last tap is 0.
    const usize centre1 = static_cast<usize>(kStage1Centre) * c.d1_ - 1;
    const usize len1 = 2 * centre1 + 1;
    const std::vector<f64> h1 = kaiser_lowpass(len1, kStage1Cutoff / dsd_rate, 1.0);
    c.groups_ = (len1 + 1) / 8;
    c.table_.assign(c.groups_ * 256, 0.0F);
    for (usize g = 0; g < c.groups_; ++g) {
        for (u32 b = 0; b < 256; ++b) {
            f64 sum = 0.0;
            for (u32 k = 0; k < 8; ++k) {
                // Age 8g + k is bit k of the byte that is g bytes old: bit 0 is the newest sample.
                const usize age = 8 * g + k;
                if (age < len1) {
                    sum += h1[age] * (((b >> k) & 1U) != 0 ? 1.0 : -1.0);
                }
            }
            c.table_[g * 256 + b] = static_cast<f32>(sum);
        }
    }
    // Stage 2: 1023 taps at 21 kHz for 44.1 kHz, and fewer taps for higher rates. The gain is +6 dB.
    const usize len2 = c.r2_ == 1 ? 1 : static_cast<usize>(128) * c.r2_ - 1;
    const f64 cutoff2 = 0.476 * out_rate / (8.0 * base);
    const std::vector<f64> h2 = len2 == 1 ? std::vector<f64>{2.0} : kaiser_lowpass(len2, cutoff2, 2.0);
    c.taps2_.resize(h2.size());
    std::transform(h2.begin(), h2.end(), c.taps2_.begin(), [](f64 v) { return static_cast<f32>(v); });
    c.delay_ = (kStage1Centre - 1) + (len2 - 1) / 2;
    c.state_.resize(channels);
    c.frame_.resize(channels);
    c.reset();
    return c;
}

/// Fills the byte windows with silence and the stage-1 windows with zeros.
void DsdToPcm::reset() {
    for (auto& ch : state_) {
        ch.bytes.assign(2 * groups_, kSilence);
        ch.byte_pos = 0;
        ch.mid.assign(2 * taps2_.size(), 0.0F);
        ch.mid_pos = 0;
    }
    byte_phase_ = 0;
    mid_count_ = 0;
    bytes_in_ = 0;
    frames_out_ = 0;
}

/// Writes the byte into both halves of the window. After m bytes, sums the table values of the window for stage 1.
/// When the stage-1 index is on an output instant, runs the stage-2 dot product.
void DsdToPcm::push_byte(std::span<const u8> bytes, std::vector<f32>& out) {
    for (usize c = 0; c < state_.size(); ++c) {
        Channel& ch = state_[c];
        ch.bytes[ch.byte_pos] = bytes[c];
        ch.bytes[ch.byte_pos + groups_] = bytes[c];
        ch.byte_pos = ch.byte_pos + 1 == groups_ ? 0 : ch.byte_pos + 1;
    }
    ++bytes_in_;
    if (++byte_phase_ < m_) {
        return;
    }
    byte_phase_ = 0;
    const usize n2 = taps2_.size();
    const bool emit = mid_count_ >= delay_ && (mid_count_ - delay_) % r2_ == 0;
    for (usize c = 0; c < state_.size(); ++c) {
        Channel& ch = state_[c];
        // The window starts at the oldest byte: byte_pos. Group g is the byte that is g bytes old.
        const u8* window = ch.bytes.data() + ch.byte_pos;
        // groups_ is a multiple of 2 (22 × m). Two sums break the add chain.
        f32 sum_a = 0.0F;
        f32 sum_b = 0.0F;
        const f32* table = table_.data();
        const u8* newest = window + groups_ - 1;
        for (usize g = 0; g < groups_; g += 2) {
            sum_a += table[g * 256 + newest[-static_cast<std::ptrdiff_t>(g)]];
            sum_b += table[(g + 1) * 256 + newest[-static_cast<std::ptrdiff_t>(g) - 1]];
        }
        const f32 sum = sum_a + sum_b;
        ch.mid[ch.mid_pos] = sum;
        ch.mid[ch.mid_pos + n2] = sum;
        ch.mid_pos = ch.mid_pos + 1 == n2 ? 0 : ch.mid_pos + 1;
        if (emit) {
            const f32* w = ch.mid.data() + ch.mid_pos;
            frame_[c] = dot(w, taps2_.data(), n2);
        }
    }
    ++mid_count_;
    if (emit) {
        out.insert(out.end(), frame_.begin(), frame_.end());
        ++frames_out_;
    }
}

/// Runs each byte position of all channels through the filters.
void DsdToPcm::process(std::span<const std::span<const u8>> channels, std::vector<f32>& out) {
    if (channels.size() != state_.size() || channels.empty()) {
        return;
    }
    usize n = channels[0].size();
    for (const auto& c : channels) {
        n = std::min(n, c.size());
    }
    std::vector<u8> bytes(state_.size());
    for (usize i = 0; i < n; ++i) {
        for (usize c = 0; c < state_.size(); ++c) {
            bytes[c] = channels[c][i];
        }
        push_byte(bytes, out);
    }
}

/// Feeds silence until the output has a frame for each ratio() input samples, rounded up.
void DsdToPcm::finish(std::vector<f32>& out) {
    const u64 samples = bytes_in_ * 8;
    const u64 wanted = (samples + ratio() - 1) / ratio();
    const std::vector<u8> silence(state_.size(), kSilence);
    while (frames_out_ < wanted) {
        push_byte(silence, out);
    }
}

namespace {

/// The positive roots of the Legendre polynomials of order 5 and 7. The NTF zeros at these places, as fractions of
/// the band edge, give the least integrated noise in the band.
constexpr std::array<f64, 2> kLegendre5{0.5384693101056831, 0.9061798459386640};
/// See kLegendre5.
constexpr std::array<f64, 3> kLegendre7{0.4058451513773972, 0.7415311855993945, 0.9491079123427585};
/// The top of the audio band, which the NTF zeros cover.
constexpr f64 kAudioBand = 20'000.0;
/// The taps of each stage-1 phase. The pass band ends at 0.4535 × the input rate and the stop band starts at 0.5 ×
/// the input rate, about 100 dB down.
constexpr usize kTapsPerPhase = 140;
/// The largest PCM input: +1.5 dB, which is 59 % modulation. The order-7 modulator with a noise gain of 1.4 is
/// stable to about +2 dB.
constexpr f64 kMaxInput = 1.1885022274370185;
/// A modulator state above this level is unstable.
constexpr f64 kUnstable = 100.0;

/// Multiplies out the polynomial with the given roots: the product of (1 - r z^-1). Gives the real coefficients of
/// the powers of z^-1.
std::vector<f64> poly_from_roots(const std::vector<std::complex<f64>>& roots) {
    std::vector<std::complex<f64>> c{1.0};
    for (const auto& r : roots) {
        c.push_back(0.0);
        for (usize k = c.size() - 1; k > 0; --k) {
            c[k] -= r * c[k - 1];
        }
    }
    std::vector<f64> out(c.size());
    for (usize k = 0; k < c.size(); ++k) {
        out[k] = c[k].real();
    }
    return out;
}

/// Gives the poles of a digital Butterworth high-pass of an order with a cut-off in radians each sample.
std::vector<std::complex<f64>> butterworth_highpass_poles(u32 order, f64 cutoff) {
    const f64 warped = std::tan(cutoff / 2.0);
    std::vector<std::complex<f64>> poles;
    for (u32 k = 1; k <= order; ++k) {
        const f64 angle = std::numbers::pi * static_cast<f64>(2 * k + order - 1) / static_cast<f64>(2 * order);
        const std::complex<f64> prototype = std::polar(1.0, angle);  // A low-pass pole in the left half-plane.
        const std::complex<f64> analog = warped / prototype;         // The high-pass pole.
        poles.push_back((1.0 + analog) / (1.0 - analog));            // The bilinear transform.
    }
    return poles;
}

/// Gives the largest magnitude of B(z)/A(z) on the unit circle.
f64 max_gain(const std::vector<f64>& b, const std::vector<f64>& a) {
    f64 worst = 0.0;
    constexpr usize kPoints = 2048;
    for (usize i = 0; i <= kPoints; ++i) {
        const f64 w = std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(kPoints);
        const std::complex<f64> zi = std::polar(1.0, -w);
        std::complex<f64> num = 0.0;
        std::complex<f64> den = 0.0;
        std::complex<f64> p = 1.0;
        for (usize k = 0; k < b.size(); ++k) {
            num += b[k] * p;
            den += a[k] * p;
            p *= zi;
        }
        worst = std::max(worst, std::abs(num / den));
    }
    return worst;
}

/// Designs the NTF of the modulator: the zeros at the Legendre places in the band, and Butterworth poles with a
/// cut-off that gives the largest gain. The cut-off is found by bisection, because the largest gain grows with it.
void design_ntf(u32 order, f64 band, f64 largest, std::vector<f64>& b, std::vector<f64>& a) {
    std::vector<std::complex<f64>> zeros{1.0};
    const auto add = [&](f64 x) {
        zeros.push_back(std::polar(1.0, band * x));
        zeros.push_back(std::polar(1.0, -band * x));
    };
    if (order == 5) {
        std::for_each(kLegendre5.begin(), kLegendre5.end(), add);
    } else {
        std::for_each(kLegendre7.begin(), kLegendre7.end(), add);
    }
    b = poly_from_roots(zeros);
    f64 lo = 1e-6;
    f64 hi = std::numbers::pi - 1e-6;
    for (s32 i = 0; i < 80; ++i) {
        const f64 mid = (lo + hi) / 2.0;
        a = poly_from_roots(butterworth_highpass_poles(order, mid));
        (max_gain(b, a) < largest ? lo : hi) = mid;
    }
    a = poly_from_roots(butterworth_highpass_poles(order, lo));
}

}  // namespace

/// Checks the rates, designs the stage-1 filter and the NTF.
Result<PcmToDsd> PcmToDsd::make(u32 pcm_rate, u32 dsd_rate, usize channels, PcmToDsdOptions options) {
    if (channels == 0 || channels > 16) {
        return Error{ErrorCode::invalid_argument, "The converter takes 1 to 16 channels."};
    }
    if (options.order != 5 && options.order != 7) {
        return Error{ErrorCode::invalid_argument, "The modulator order must be 5 or 7."};
    }
    if (!(options.max_noise_gain >= 1.2 && options.max_noise_gain <= 2.0)) {
        return Error{ErrorCode::invalid_argument, "The largest noise gain must be 1.2 to 2.0."};
    }
    u32 base = 0;
    if (dsd_rate % 2'822'400 == 0) {
        base = 44'100;
    } else if (dsd_rate % 3'072'000 == 0) {
        base = 48'000;
    }
    const u32 m = base == 0 ? 0 : dsd_rate / (base * 64);
    if (m == 0 || m > 8 || (m & (m - 1)) != 0) {
        return Error{ErrorCode::invalid_argument, "The DSD rate must be DSD64 to DSD512."};
    }
    const u32 up = pcm_rate % base == 0 ? pcm_rate / base : 0;
    if (up != 1 && up != 2 && up != 4 && up != 8) {
        return Error{ErrorCode::invalid_argument,
                     "The PCM rate must be 1, 2, 4 or 8 times the base rate of the DSD rate."};
    }
    PcmToDsd c;
    c.l1_ = 8 / up;
    c.l2_ = 8 * m;
    c.order_ = options.order;
    // Stage 1: an odd-length low-pass at the stage-1 rate (none when the input is at that rate), then a 3-tap boost
    // of the high frequencies that cancels the droop of the linear interpolation (sinc², -0.09 dB at 20 kHz): 1 + 2c -
    // 2c cos(w) is about 1 + c w², and sinc² is about 1 - w² / 12, so c = 1/12.
    std::vector<f64> h{1.0};
    if (c.l1_ > 1) {
        h = kaiser_lowpass(static_cast<usize>(c.l1_) * kTapsPerPhase + 1, 0.4767 / static_cast<f64>(c.l1_),
                           static_cast<f64>(c.l1_));
    }
    constexpr std::array<f64, 3> kBoost{-1.0 / 12.0, 1.0 + 2.0 / 12.0, -1.0 / 12.0};
    std::vector<f64> taps(h.size() + 2, 0.0);
    for (usize i = 0; i < h.size(); ++i) {
        for (usize k = 0; k < kBoost.size(); ++k) {
            taps[i + k] += h[i] * kBoost[k];
        }
    }
    c.taps_per_phase_ = (taps.size() + c.l1_ - 1) / c.l1_;
    c.phases_.assign(static_cast<usize>(c.l1_) * c.taps_per_phase_, 0.0F);
    for (u32 p = 0; p < c.l1_; ++p) {
        for (usize k = 0; k < c.taps_per_phase_; ++k) {
            const usize i = p + k * c.l1_;
            // Newest input first: tap k of phase p multiplies the input k samples back.
            c.phases_[p * c.taps_per_phase_ + k] = i < taps.size() ? static_cast<f32>(taps[i]) : 0.0F;
        }
    }
    c.delay_ = (taps.size() - 1) / 2;
    // The NTF, for the band edge as a fraction of the DSD rate.
    std::vector<f64> b;
    std::vector<f64> a;
    design_ntf(c.order_, 2.0 * std::numbers::pi * kAudioBand / static_cast<f64>(dsd_rate), options.max_noise_gain, b,
               a);
    std::copy(b.begin(), b.end(), c.b_.begin());
    std::copy(a.begin(), a.end(), c.a_.begin());
    for (u32 k = 0; k < c.order_; ++k) {
        c.f_[k] = c.b_[k + 1] - c.a_[k + 1];
    }
    c.state_.resize(channels);
    c.reset();
    return c;
}

/// Clears the state of each channel and the counters.
void PcmToDsd::reset() {
    for (Channel& ch : state_) {
        ch = Channel{};
        ch.history.assign(2 * taps_per_phase_, 0.0F);
    }
    frames_in_ = 0;
    stage1_ = 0;
    dsd_out_ = 0;
    resets_ = 0;
}

/// Runs the modulator of order N on count samples that go in a straight line from start by step, and appends the
/// bytes. The state stays in local arrays during the block, so that the compiler unrolls the filter.
template <u32 N>
void PcmToDsd::modulate(Channel& ch, f64 start, f64 step, u32 count, std::vector<u8>& out) noexcept {
    std::array<f64, N> e{};
    std::array<f64, N> fb{};
    std::array<f64, N> f{};
    std::array<f64, N> a{};
    for (u32 k = 0; k < N; ++k) {
        e[k] = ch.errors[k];
        fb[k] = ch.feedback[k];
        f[k] = f_[k];
        a[k] = a_[k + 1];
    }
    u32 byte = ch.byte;
    u32 bits = ch.bits;
    for (u32 j = 0; j < count; ++j) {
        const f64 input = start + step * static_cast<f64>(j);
        f64 w = 0.0;
        for (u32 k = 0; k < N; ++k) {
            w += f[k] * e[k] - a[k] * fb[k];
        }
        f64 v = input + w;
        if (!(std::fabs(v) < kUnstable)) {
            // The modulator is unstable: clear its state. This is a click, so the count is reported.
            e.fill(0.0);
            fb.fill(0.0);
            w = 0.0;
            v = input;
            ++resets_;
        }
        const bool one = v >= 0.0;
        for (u32 k = N - 1; k > 0; --k) {
            e[k] = e[k - 1];
            fb[k] = fb[k - 1];
        }
        e[0] = (one ? 1.0 : -1.0) - v;
        fb[0] = w;
        byte = (byte << 1U) | (one ? 1U : 0U);
        if (++bits == 8) {
            out.push_back(static_cast<u8>(byte));
            byte = 0;
            bits = 0;
        }
    }
    for (u32 k = 0; k < N; ++k) {
        ch.errors[k] = e[k];
        ch.feedback[k] = fb[k];
    }
    ch.byte = byte;
    ch.bits = bits;
}

/// Puts the frame in the history of each channel, then makes l1 stage-1 samples and interpolates each to l2 DSD
/// samples.
void PcmToDsd::push_frame(const f32* frame, std::span<std::vector<u8>> out) {
    const usize n = state_.size();
    const u64 total = frames_in_ * ratio();
    for (usize c = 0; c < n; ++c) {
        Channel& ch = state_[c];
        const f64 x = static_cast<f64>(frame[c]) * 0.5;
        ch.pos = ch.pos == 0 ? taps_per_phase_ - 1 : ch.pos - 1;
        ch.history[ch.pos] = static_cast<f32>(x);
        ch.history[ch.pos + taps_per_phase_] = static_cast<f32>(x);
    }
    for (u32 p = 0; p < l1_; ++p) {
        const u64 index = stage1_++;
        if (index < delay_) {
            continue;
        }
        const u64 time = index - delay_;  // The stage-1 time of this sample.
        for (usize c = 0; c < n; ++c) {
            Channel& ch = state_[c];
            // The filtered sample, limited so that the modulator stays stable.
            const f64 next = std::clamp(static_cast<f64>(dot(phases_.data() + p * taps_per_phase_,
                                                             ch.history.data() + ch.pos, taps_per_phase_)),
                                        -kMaxInput * 0.5, kMaxInput * 0.5);
            if (time > 0) {
                // The DSD samples from the last stage-1 sample up to this one.
                const u64 first = (time - 1) * l2_;
                const f64 step = (next - ch.last) / static_cast<f64>(l2_);
                const auto count = static_cast<u32>(std::min<u64>(l2_, total > first ? total - first : 0));
                if (order_ == 5) {
                    modulate<5>(ch, ch.last, step, count, out[c]);
                } else {
                    modulate<7>(ch, ch.last, step, count, out[c]);
                }
            }
            ch.last = next;
        }
        if (time > 0) {
            dsd_out_ = std::min(total, time * l2_);
        }
    }
}

/// Converts frame by frame.
void PcmToDsd::process(std::span<const f32> interleaved, std::span<std::vector<u8>> out) {
    const usize n = state_.size();
    for (usize i = 0; i + n <= interleaved.size(); i += n) {
        ++frames_in_;
        push_frame(interleaved.data() + i, out);
    }
}

/// Pushes silent frames until all DSD samples of the input are out.
void PcmToDsd::finish(std::span<std::vector<u8>> out) {
    const std::vector<f32> silence(state_.size(), 0.0F);
    // Silence is not input: frames_in_ stays the same, so the total of DSD samples stays the same.
    const u64 total = frames_in_ * ratio();
    while (dsd_out_ < total) {
        push_frame(silence.data(), out);
    }
}

/// Packs two bytes of each channel and a marker into each sample.
usize dop_pack(std::span<const std::span<const u8>> channels, std::span<s32> out, bool& marker_high) noexcept {
    if (channels.empty()) {
        return 0;
    }
    usize bytes = channels[0].size();
    for (const auto& c : channels) {
        bytes = std::min(bytes, c.size());
    }
    const usize frames = std::min(bytes / 2, out.size() / channels.size());
    for (usize f = 0; f < frames; ++f) {
        const u32 marker = marker_high ? 0xFAU : 0x05U;
        for (usize c = 0; c < channels.size(); ++c) {
            const u32 v = (marker << 16U) | (static_cast<u32>(channels[c][2 * f]) << 8U) | channels[c][2 * f + 1];
            // Sign-extend the 24-bit value.
            out[f * channels.size() + c] = static_cast<s32>(v << 8U) >> 8;
        }
        marker_high = !marker_high;
    }
    return frames;
}

/// Checks the marker of each sample, and appends the two DSD bytes to each channel.
Result<void> dop_unpack(std::span<const s32> in, std::span<std::vector<u8>> channels) {
    const usize n = channels.size();
    if (n == 0 || in.size() % n != 0) {
        return Error{ErrorCode::invalid_argument, "The samples are not whole frames."};
    }
    for (usize f = 0; f < in.size() / n; ++f) {
        const u32 first = (static_cast<u32>(in[f * n]) >> 16U) & 0xFFU;
        if (first != 0x05U && first != 0xFAU) {
            return Error{ErrorCode::parse, "The stream has no DoP markers."};
        }
        for (usize c = 0; c < n; ++c) {
            const auto v = static_cast<u32>(in[f * n + c]);
            if (((v >> 16U) & 0xFFU) != first) {
                return Error{ErrorCode::parse, "The DoP markers of the channels are not the same."};
            }
            channels[c].push_back(static_cast<u8>(v >> 8U));
            channels[c].push_back(static_cast<u8>(v));
        }
    }
    return {};
}

}  // namespace dc::dsp
