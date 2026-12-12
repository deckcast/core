// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/hdcd.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

namespace {

/// The sync word of format A (8-bit payload).
constexpr u32 kSyncA = 0x7E0FA005U;
/// The sync word of format B (16-bit payload: the control byte and its complement).
constexpr u32 kSyncB = 0x7E0FA006U;
/// The largest attenuation, in 1/256 dB: -7.5 dB.
constexpr u32 kMaxAttenuation = 1920;
/// The smallest 16-bit magnitude that peak extension changes.
constexpr u32 kPeakThreshold = 22913;
/// The number of peak extension levels: one for each magnitude from 22913 to 32768.
constexpr u32 kPeakLevels = 32768 - kPeakThreshold + 1;
/// The attenuation steps of each sample: 1 when the attenuation grows, 8 when it falls.
constexpr u32 kRecoverStep = 8;

/// The attenuations where the gain coefficient is one less than the formula gives.
constexpr std::array<u16, 42> kCoefficientLess{1543, 1545, 1550, 1562, 1571, 1579, 1604, 1606, 1610, 1617, 1643,
                                               1649, 1658, 1660, 1663, 1665, 1693, 1696, 1703, 1708, 1739, 1741,
                                               1743, 1759, 1764, 1793, 1794, 1803, 1821, 1842, 1847, 1851, 1858,
                                               1865, 1867, 1869, 1872, 1885, 1892, 1901, 1914, 1918};

/// A straight segment of the peak extension curve, in units of 256 on the 32-bit output.
struct PeakSegment {
    u32 x0;     ///< The first magnitude of the segment.
    u32 q0;     ///< The level at x0.
    u32 slope;  ///< The level step for each magnitude step.
};

/// The segments of the peak extension curve. The last segment ends at 32768.
constexpr std::array<PeakSegment, 27> kPeakSegments{{
    {22913, 2932867, 131},  {23424, 2999808, 135},  {24448, 3138048, 150},  {25472, 3291647, 165},
    {25984, 3376127, 168},  {26496, 3462144, 187},  {27008, 3557888, 192},  {27520, 3656192, 216},
    {28032, 3766783, 234},  {28544, 3886592, 256},  {29056, 4017664, 290},  {29568, 4166143, 340},
    {30080, 4340223, 414},  {30592, 4552191, 484},  {30848, 4676095, 576},  {31104, 4823551, 692},
    {31232, 4912128, 716},  {31360, 5003775, 888},  {31488, 5117439, 1024}, {31616, 5248511, 1144},
    {31680, 5321728, 1384}, {31744, 5410304, 1472}, {31808, 5504511, 1888}, {31872, 5625343, 2208},
    {31936, 5766655, 2688}, {32000, 5938687, 3080}, {32064, 6135808, 3200},
}};

/// A step of the peak extension curve that is one more or one less than the slope of its segment.
struct PeakCorrection {
    u32 x;      ///< The step from x to x + 1.
    s32 delta;  ///< The change of the step.
};

/// The corrections of the peak extension curve.
constexpr std::array<PeakCorrection, 10> kPeakCorrections{{
    {25045, -1},
    {26111, 1},
    {27712, -1},
    {28458, 1},
    {29312, -1},
    {31162, 1},
    {31301, -1},
    {31637, 1},
    {31752, -1},
    {32063, 1},
}};

/// Gives the table of gain coefficients, made once.
const std::array<u32, kMaxAttenuation + 1>& coefficients() noexcept {
    static const auto table = [] {
        std::array<u32, kMaxAttenuation + 1> t{};
        for (u32 g = 0; g <= kMaxAttenuation; ++g) {
            const f64 c = std::floor(8388608.0 * std::pow(10.0, -static_cast<f64>(g) / 5120.0) + 0.25);
            t[g] = static_cast<u32>(c);
        }
        for (const u16 g : kCoefficientLess) {
            --t[g];
        }
        return t;
    }();
    return table;
}

/// Gives the table of peak extension levels, made once. Entry i is the level of magnitude 22913 + i.
const std::array<u32, kPeakLevels>& peak_levels() noexcept {
    static const auto table = [] {
        std::array<u32, kPeakLevels> t{};
        u32 segment = 0;
        u32 corr = 0;
        u32 q = kPeakSegments[0].q0;
        for (u32 x = kPeakThreshold; x <= 32768; ++x) {
            t[x - kPeakThreshold] = q * 256U;
            while (segment + 1 < kPeakSegments.size() && kPeakSegments[segment + 1].x0 <= x) {
                ++segment;
            }
            s32 step = static_cast<s32>(kPeakSegments[segment].slope);
            if (corr < kPeakCorrections.size() && kPeakCorrections[corr].x == x) {
                step += kPeakCorrections[corr].delta;
                ++corr;
            }
            q = static_cast<u32>(static_cast<s32>(q) + step);
        }
        return t;
    }();
    return table;
}

}  // namespace

/// Keeps the settings and computes the length of the code timer in samples.
HdcdDecoder::HdcdDecoder(u32 sample_rate, u32 channels, HdcdOptions options) noexcept
    : channel_count_(std::clamp<u32>(channels, 1, kMaxChannels)), timeout_(0), options_(options) {
    const u64 ms = std::clamp<u32>(options.code_detect_ms, 100, 60000);
    timeout_ = static_cast<u32>(ms * sample_rate / 1000U);
    (void)coefficients();
    (void)peak_levels();
}

/// Clears the state of each channel and the shared gain target.
void HdcdDecoder::reset() noexcept {
    channels_ = {};
    shared_target_ = 0;
    detected_ = false;
}

/// Uses the coefficient table.
u32 HdcdDecoder::gain_coefficient(u32 attenuation) noexcept {
    return coefficients()[std::min(attenuation, kMaxAttenuation)];
}

/// Uses the peak level table.
u32 HdcdDecoder::peak_extend_level(u32 magnitude) noexcept {
    return peak_levels()[std::clamp<u32>(magnitude, kPeakThreshold, 32768) - kPeakThreshold];
}

/// Descrambles the low bit, adds it to the window, and reads a payload when one is complete.
void HdcdDecoder::take_bit(Channel& ch, s32 sample) const noexcept {
    // The timer is checked before the bit of this sample, so a code that ends on the expiry sample wins.
    if (ch.timer > 0 && --ch.timer == 0) {
        ch.control = 0;
        ++ch.stats.expirations;
    }
    const u32 raw = static_cast<u32>(sample) & 1U;
    const u32 bit = raw ^ ((ch.history >> 4U) & 1U) ^ ((ch.history >> 22U) & 1U);
    ch.history = ((ch.history << 1U) | raw) & 0x7FFFFFU;
    ch.window = (ch.window << 1U) | bit;
    if (ch.bits < 32) {
        ++ch.bits;
    }
    if (ch.payload_left > 0) {
        if (--ch.payload_left > 0) {
            return;
        }
        u8 control = 0;
        bool valid = false;
        if (ch.format_b) {
            const u32 code = (ch.window >> 8U) & 0xFFU;
            if ((ch.window & 0xFFU) == (code ^ 0xFFU)) {
                control = static_cast<u8>(code & 0x3FU);
                ++ch.stats.packets_b;
                valid = true;
            } else {
                ++ch.stats.check_failed;
            }
        } else {
            const u32 code = ch.window & 0xFFU;
            if ((code & 0xC8U) == 0) {
                control = static_cast<u8>((code & 0x30U) | ((code & 0x07U) << 1U));
                ++ch.stats.packets_a;
                valid = true;
            } else {
                ++ch.stats.almost_a;
            }
        }
        if (valid) {
            ch.control = control;
            ch.timer = timeout_;
            ch.stats.expirations = std::max(ch.stats.expirations, 0);
            ch.stats.peak_extend += (control & 0x10U) != 0 ? 1U : 0U;
            ch.stats.transient_filter += (control & 0x20U) != 0 ? 1U : 0U;
            ++ch.stats.gains[control & 0x0FU];
        }
        // The window at the end of a payload can also be a sync word.
    } else if (ch.bits < 32) {
        return;
    }
    if (ch.window == kSyncA || ch.window == kSyncB) {
        ++ch.stats.syncs;
        ch.format_b = ch.window == kSyncB;
        ch.payload_left = ch.format_b ? 16 : 8;
    }
}

/// Scales the sample to 32 bits or extends its peak, moves the attenuation one step to the target, and applies it.
s32 HdcdDecoder::decode_sample(Channel& ch, s32 sample, u32 target, bool peak_extend) noexcept {
    const u32 magnitude = static_cast<u32>(sample < 0 ? -sample : sample);
    s64 v = 0;
    if (peak_extend && magnitude >= kPeakThreshold) {
        const s64 level = peak_levels()[magnitude - kPeakThreshold];
        v = sample < 0 ? -level : level;
    } else {
        v = static_cast<s64>(sample) * 32768;
    }
    if (ch.attenuation < target) {
        ++ch.attenuation;
    } else if (ch.attenuation > target) {
        ch.attenuation = ch.attenuation > target + kRecoverStep ? ch.attenuation - kRecoverStep : target;
    }
    if (ch.attenuation > 0) {
        v = (v * static_cast<s64>(coefficients()[ch.attenuation])) >> 23;
    }
    return static_cast<s32>(v);
}

/// Reads the codes of all channels of a frame, then selects the gain target and decodes the samples.
void HdcdDecoder::process(std::span<const s16> input, std::span<s32> output) noexcept {
    const usize n = channel_count_;
    const usize frames = std::min(input.size(), output.size()) / n;
    const bool shared = n == 2 && options_.process_stereo;
    for (usize i = 0; i < frames; ++i) {
        const s16* in = input.data() + i * n;
        s32* out = output.data() + i * n;
        for (usize c = 0; c < n; ++c) {
            take_bit(channels_[c], in[c]);
        }
        if (shared) {
            const u32 left = channels_[0].control & 0x0FU;
            if (left == (channels_[1].control & 0x0FU)) {
                shared_target_ = left;
            }
        }
        bool all_active = true;
        for (usize c = 0; c < n; ++c) {
            Channel& ch = channels_[c];
            all_active = all_active && ch.timer > 0;
            const u32 index = shared ? shared_target_ : ch.control & 0x0FU;
            const bool pe = options_.force_peak_extend || (ch.control & 0x10U) != 0;
            out[c] = decode_sample(ch, in[c], index * 128U, pe);
        }
        detected_ = detected_ || all_active;
    }
}

/// Adds up the counters of the channels.
HdcdReport HdcdDecoder::report() const noexcept {
    HdcdReport r;
    r.detected = detected_;
    bool permanent = false;
    bool intermittent = false;
    u32 max_index = 0;
    for (u32 c = 0; c < channel_count_; ++c) {
        const HdcdChannelStats& s = channels_[c].stats;
        const u32 valid = s.packets_a + s.packets_b;
        r.format_a = r.format_a || s.packets_a > 0;
        r.format_b = r.format_b || s.packets_b > 0;
        r.packets += valid;
        r.transient_filter = r.transient_filter || s.transient_filter > 0;
        r.errors += s.almost_a + s.check_failed;
        if (s.peak_extend > 0) {
            (s.peak_extend == valid ? permanent : intermittent) = true;
        }
        for (u32 g = 0; g < s.gains.size(); ++g) {
            if (s.gains[g] > 0) {
                max_index = std::max(max_index, g);
            }
        }
    }
    r.peak_extend = intermittent ? HdcdPeakExtend::intermittent
                    : permanent  ? HdcdPeakExtend::permanent
                                 : HdcdPeakExtend::never;
    r.max_gain_db = -0.5F * static_cast<f32>(max_index);
    return r;
}

}  // namespace dc::dsp
