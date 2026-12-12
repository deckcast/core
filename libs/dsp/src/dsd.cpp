// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dsd.hpp>

#include <algorithm>
#include <cmath>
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
