// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "rf_demodulator.hpp"

#include "kernels.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace dc::analog::detail {

namespace {

using Shape = BlockShape;
using Complex = std::complex<f64>;

constexpr f64 kTurn = 2.0 * std::numbers::pi;

/// The sizes of the inverse transforms.
constexpr usize kVideoSize = Shape::input / Shape::video_step;
constexpr usize kSyncSize = Shape::input / Shape::sync_step;
constexpr usize kSoundSize = Shape::input / Shape::sound_step;
constexpr usize kDigitalSize = Shape::input / Shape::digital_step;

/// The pass band and the stop band of a sound channel, from its carrier. The deviation is not more than 150 kHz.
constexpr f64 kSoundPass = 170.0e3;
constexpr f64 kSoundStop = 240.0e3;
/// The deviation of the sound at full level.
constexpr f64 kSoundDeviation = 100.0e3;

/// The bands of the synchronisation signal. The pulses keep their edges, and the colour and the pilot burst go away.
constexpr f64 kSyncPass = 0.4e6;
constexpr f64 kSyncStop = 1.6e6;

/// The recording filters of the digital track (Amendment 2 of both standards, clause 13.1).
constexpr f64 kDigitalPole = 5.0e-6;
constexpr f64 kDigitalZero = 318.0e-9;
/// The optics lose a part of the high frequencies. This gain at 1 MHz gave the smallest errors with six discs.
constexpr f64 kDigitalBoost = 0.4;
constexpr f64 kDigitalPass = 1.3e6;
constexpr f64 kDigitalStop = 1.75e6;
constexpr std::array<std::array<f64, 2>, 6> kDigitalDelay = {
    {{0.0, 0.0}, {0.5, 0.0}, {0.8, -50.0}, {1.0, -100.0}, {1.2, -180.0}, {1.4, -350.0}}};

/// The part of the usual power of the carrier below which the signal is not usable. The power is a mean, with kWeakSide
/// samples at each side, because strong fine detail also changes the power of the carrier for a very short time.
constexpr f32 kWeakPower = 0.12F;
constexpr usize kWeakSide = 4;
/// The levels that a correct video signal does not have. A short loss of the carrier gives such a level.
constexpr f32 kLevelMin = -1.3F;
constexpr f32 kLevelMax = 1.8F;
/// The video samples that a weak part gets at each end, because the filters spread the error.
constexpr usize kWeakMargin = 6;
/// Weak parts with a smaller distance become one part.
constexpr usize kWeakJoin = 24;

/// Gives a smooth step from 0 at one frequency to 1 at another.
f64 rise(f64 f, f64 from, f64 to) noexcept {
    return 0.5 - 0.5 * std::cos(std::numbers::pi * std::clamp((f - from) / (to - from), 0.0, 1.0));
}

/// Gives the phase that removes a delay which the disc has.
/// @param table  Pairs of a frequency in MHz and the delay in ns. The last delay is used after the last pair.
/// @param f      The frequency in hertz.
template <usize count>
f64 delay_phase(const std::array<std::array<f64, 2>, count>& table, f64 f) noexcept {
    // The delay is the derivative of the phase. The integral of straight lines has trapezoids.
    const f64 end = f / 1.0e6;
    f64 area = 0.0;  // In MHz × ns, which is 1/1000 of a turn.
    f64 x = table[0][0];
    f64 y = table[0][1];
    for (usize i = 1; i < count && x < end; ++i) {
        const f64 next = std::min(end, table[i][0]);
        const f64 slope = (table[i][1] - table[i - 1][1]) / (table[i][0] - table[i - 1][0]);
        const f64 value = table[i - 1][1] + slope * (next - table[i - 1][0]);
        area += (next - x) * (value + y) / 2.0;
        x = next;
        y = value;
    }
    area += std::max(0.0, end - x) * y;
    return kTurn * area * 1.0e-3;
}

/// The NTSC standard. The white level is 100 IRE, and the pulses are at -40 IRE.
constexpr DiscStandard kNtsc{
    VideoSystem::ntsc,
    4.5e6 / 286.0,
    8.1e6,
    8.1e6 + 1.7e6 * 100.0 / 140.0,
    -0.4,
    320.0e-9,
    120.0e-9,
    {3.2e6, 3.8e6, 12.5e6, 14.5e6},
    4.2e6,
    5.6e6,
    {146.25 * 4.5e6 / 286.0, 178.75 * 4.5e6 / 286.0},
    {{{0.0, 0.0}, {0.5, 0.0}, {2.0, -15.0}, {3.0, -45.0}, {3.58, -80.0}, {4.0, -135.0}, {4.2, -200.0}}}};

/// The PAL standard.
constexpr DiscStandard kPal{
    VideoSystem::pal,
    15625.0,
    7.1e6,
    7.9e6,
    -3.0 / 7.0,
    400.0e-9,
    100.0e-9,
    {1.9e6, 2.8e6, 12.5e6, 14.5e6},
    4.9e6,
    6.2e6,
    {43.75 * 15625.0, 68.25 * 15625.0},
    {{{0.0, 0.0}, {0.5, 0.0}, {2.0, -10.0}, {3.0, -35.0}, {4.0, -85.0}, {4.43, -135.0}, {4.8, -200.0}}}};

/// Changes a complex number to single precision.
std::complex<f32> narrow(const Complex& value) noexcept {
    return {static_cast<f32>(value.real()), static_cast<f32>(value.imag())};
}

/// Gives complex numbers as floats, two for each number. The C++ standard permits this for std::complex.
const f32* floats(const std::complex<f32>* values) noexcept {
    return reinterpret_cast<const f32*>(values);
}

/// See floats() for constant values.
f32* floats(std::complex<f32>* values) noexcept {
    return reinterpret_cast<f32*>(values);
}

/// Copies the useful part of the output of a transform to its place in the chunk.
/// @param block   The number of the block.
/// @param step    The samples of the capture for one sample of the signal.
/// @param signal  The output of the transform.
/// @param out     The signal of the chunk.
void keep_net(usize block, usize step, const f32* signal, std::vector<f32>& out) {
    const usize net = Shape::net / step;
    std::copy_n(signal + Shape::guard / step, net, out.begin() + static_cast<std::ptrdiff_t>(block * net));
}

}  // namespace

/// Gives the standard of a system.
const DiscStandard& disc_standard(VideoSystem system) noexcept {
    return system == VideoSystem::pal ? kPal : kNtsc;
}

/// Samples each filter at the frequencies of its bins.
RfFilters::RfFilters(const DiscStandard& standard, f64 rate_in, f64 detail) : rate(rate_in) {
    const f64 bin = rate / static_cast<f64>(Shape::input);
    const f64 subcarrier = traits_of(standard.system).cycles_per_line * standard.line_rate;
    const auto& band = standard.radio_band;
    radio.resize(kVideoSize);
    for (usize k = 0; k < radio.size(); ++k) {
        const f64 f = static_cast<f64>(k) * bin;
        radio[k] = static_cast<f32>(rise(f, band[0], band[1]) * (1.0 - rise(f, band[2], band[3])));
    }

    const f64 video_rate = rate / static_cast<f64>(Shape::video_step);
    video_scale = static_cast<f32>(video_rate / kTurn / (standard.white - standard.blanking));
    turn = narrow(std::polar(1.0, -kTurn * standard.blanking / video_rate));
    video.resize(kVideoSize / 2 + 1);
    sync.resize(kSyncSize / 2 + 1);
    for (usize k = 0; k < video.size(); ++k) {
        const f64 f = static_cast<f64>(k) * bin;
        const f64 w = kTurn * f;
        // The angle between two samples is the mean frequency between them. This is a small loss of detail and a delay
        // of half a sample.
        const f64 x = std::numbers::pi * f / video_rate;
        const Complex mean = k == 0 ? Complex(1.0) : std::polar(std::sin(x) / x, -x);
        const Complex emphasis = Complex(1.0, w * standard.emphasis_1) / Complex(1.0, w * standard.emphasis_2);
        const f64 ratio = f / subcarrier;
        const f64 gain = (1.0 + detail * ratio * ratio) * (1.0 - rise(f, standard.video_pass, standard.video_stop));
        // The disc has the detail too early, so the filter makes it later.
        const Complex delay = std::polar(1.0, delay_phase(standard.delay, f));
        video[k] = narrow(gain * delay / (emphasis * mean));
        if (k < sync.size()) {
            // This filter works on the result of the video filter. The low frequencies have no gain and no delay there.
            sync[k] = static_cast<f32>((1.0 - rise(f, kSyncPass, kSyncStop)) * static_cast<f64>(kSyncSize) /
                                       static_cast<f64>(kVideoSize));
        }
    }

    const f64 sound_rate = rate / static_cast<f64>(Shape::sound_step);
    sound_scale = static_cast<f32>(sound_rate / kTurn / kSoundDeviation);
    sound.resize(kSoundSize);
    for (usize k = 0; k < sound.size(); ++k) {
        const f64 f = (static_cast<f64>(k) - static_cast<f64>(kSoundSize / 2)) * bin;
        sound[k] = static_cast<f32>(1.0 - rise(std::abs(f), kSoundPass, kSoundStop));
    }
    for (usize i = 0; i < sound_bin.size(); ++i) {
        sound_bin[i] = static_cast<usize>(standard.sound[i] / bin + 0.5);
        sound_offset[i] =
            static_cast<f32>((standard.sound[i] - static_cast<f64>(sound_bin[i]) * bin) / kSoundDeviation);
    }

    digital.resize(kDigitalSize / 2 + 1);
    for (usize k = 0; k < digital.size(); ++k) {
        const f64 f = static_cast<f64>(k) * bin;
        const f64 w = kTurn * f;
        const Complex emphasis = Complex(1.0, w * kDigitalZero) / Complex(1.0, w * kDigitalPole);
        const f64 boost = 1.0 + kDigitalBoost * (f / 1.0e6) * (f / 1.0e6);
        digital[k] = narrow(boost * (1.0 - rise(f, kDigitalPass, kDigitalStop)) *
                            std::polar(1.0, delay_phase(kDigitalDelay, f)) / emphasis);
    }
}

/// Makes the transforms with the sizes of BlockShape.
Result<std::unique_ptr<RfDemodulator>> RfDemodulator::create() {
    auto radio = dsp::RealFft::create(Shape::input);
    auto carrier = dsp::ComplexInverseFft::create(kVideoSize);
    auto video = dsp::RealFft::create(kVideoSize);
    auto sync = dsp::RealFft::create(kSyncSize);
    auto sound = dsp::ComplexInverseFft::create(kSoundSize);
    auto digital = dsp::RealFft::create(kDigitalSize);
    if (!radio || !carrier || !video || !sync || !sound || !digital) {
        return fail(ErrorCode::internal, "Cannot make the transforms of the decoder");
    }
    return std::unique_ptr<RfDemodulator>(new RfDemodulator(std::move(radio).value(), std::move(carrier).value(),
                                                            std::move(video).value(), std::move(sync).value(),
                                                            std::move(sound).value(), std::move(digital).value()));
}

/// Keeps the transforms and makes the buffers.
RfDemodulator::RfDemodulator(dsp::RealFft radio, dsp::ComplexInverseFft carrier, dsp::RealFft video, dsp::RealFft sync,
                             dsp::ComplexInverseFft sound, dsp::RealFft digital)
    : radio_fft_(std::move(radio)),
      carrier_fft_(std::move(carrier)),
      video_fft_(std::move(video)),
      sync_fft_(std::move(sync)),
      sound_fft_(std::move(sound)),
      digital_fft_(std::move(digital)),
      bins_(Shape::input / 2 + 1),
      video_bins_(kVideoSize / 2 + 1),
      part_bins_(kVideoSize / 2 + 1),
      signal_(kVideoSize) {}

/// Does the blocks one after the other.
void RfDemodulator::run(std::span<const f32> samples, u64 start, const RfFilters& filters, RfChunk& out) {
    const usize blocks = (samples.size() - 2 * Shape::guard) / Shape::net;
    const usize net = blocks * Shape::net;
    out.start = start;
    out.video.resize(net / Shape::video_step);
    out.sync.resize(net / Shape::sync_step);
    out.sound[0].resize(net / Shape::sound_step);
    out.sound[1].resize(net / Shape::sound_step);
    out.digital.resize(net / Shape::digital_step);
    power_.resize(net / Shape::video_step + 2 * kWeakSide);
    for (usize block = 0; block < blocks; ++block) {
        radio_fft_.forward(samples.subspan(block * Shape::net, Shape::input), bins_);
        run_video(filters, block, out);
        run_sound(filters, block, out);
        run_digital(filters, block, out);
    }
    find_weak(out);
}

/// Makes the complex carrier, measures its frequency, and filters the result.
void RfDemodulator::run_video(const RfFilters& filters, usize block, RfChunk& out) {
    const auto carrier = carrier_fft_.bins();
    const Kernels& fast = kernels();
    fast.scale(floats(bins_.data()), filters.radio.data(), floats(carrier.data()), kVideoSize);
    const auto samples = carrier_fft_.inverse();
    constexpr usize kFirst = Shape::guard / Shape::video_step;
    constexpr usize kNet = Shape::net / Shape::video_step;
    fast.phase_steps(floats(samples.data()), floats(&filters.turn), filters.video_scale, signal_.data(),
                     samples.size());
    fast.power(floats(samples.data() + kFirst), power_.data() + kWeakSide + block * kNet, kNet);

    video_fft_.forward(signal_, video_bins_);
    // Each product needs a place for its result, so part_bins_ and video_bins_ change their roles.
    fast.multiply(floats(video_bins_.data()), floats(filters.video.data()), floats(part_bins_.data()),
                  video_bins_.size());
    std::swap(video_bins_, part_bins_);
    video_fft_.inverse(video_bins_, signal_);
    keep_net(block, Shape::video_step, signal_.data(), out.video);
    const usize count = filters.sync.size();
    fast.scale(floats(video_bins_.data()), filters.sync.data(), floats(part_bins_.data()), count);
    const std::span<f32> sync = std::span(signal_).first(kSyncSize);
    sync_fft_.inverse(std::span<const std::complex<f32>>(part_bins_).first(count), sync);
    keep_net(block, Shape::sync_step, sync.data(), out.sync);
}

/// Moves the band of each channel to 0 Hz and measures its frequency.
void RfDemodulator::run_sound(const RfFilters& filters, usize block, RfChunk& out) {
    constexpr usize kHalf = kSoundSize / 2;
    const std::span<f32> signal = std::span(signal_).first(kSoundSize);
    for (usize channel = 0; channel < out.sound.size(); ++channel) {
        const auto bins = sound_fft_.bins();
        const std::complex<f32>* band = bins_.data() + filters.sound_bin[channel] - kHalf;
        const Kernels& fast = kernels();
        // The upper side of the band has the positive frequencies, which are the first bins.
        fast.scale(floats(band + kHalf), filters.sound.data() + kHalf, floats(bins.data()), kHalf);
        fast.scale(floats(band), filters.sound.data(), floats(bins.data() + kHalf), kHalf);
        constexpr std::array<f32, 2> kNoTurn{1.0F, 0.0F};
        fast.phase_steps(floats(sound_fft_.inverse().data()), kNoTurn.data(), filters.sound_scale, signal.data(),
                         signal.size());
        for (f32& value : signal) {
            value -= filters.sound_offset[channel];
        }
        keep_net(block, Shape::sound_step, signal.data(), out.sound[channel]);
    }
}

/// Filters the low band of the capture.
void RfDemodulator::run_digital(const RfFilters& filters, usize block, RfChunk& out) {
    const std::span<std::complex<f32>> bins = std::span(part_bins_).first(filters.digital.size());
    kernels().multiply(floats(bins_.data()), floats(filters.digital.data()), floats(bins.data()), bins.size());
    const std::span<f32> signal = std::span(signal_).first(kDigitalSize);
    digital_fft_.inverse(bins, signal);
    keep_net(block, Shape::digital_step, signal.data(), out.digital);
}

/// Compares the mean power with the median power of the chunk, and the video with the possible levels. Only a small
/// part of a capture is weak, so a fast test finds the groups of samples that need the exact test.
void RfDemodulator::find_weak(RfChunk& out) {
    out.weak.clear();
    const usize count = out.video.size();
    std::vector<f32> some;
    for (usize i = 0; i < count; i += 61) {
        some.push_back(power_[kWeakSide + i]);
    }
    if (some.empty()) {
        return;
    }
    const auto middle = some.begin() + static_cast<std::ptrdiff_t>(some.size() / 2);
    std::nth_element(some.begin(), middle, some.end());
    // Before the start and after the end, the carrier has its usual power.
    std::fill_n(power_.begin(), kWeakSide, *middle);
    std::fill_n(power_.end() - static_cast<std::ptrdiff_t>(kWeakSide), kWeakSide, *middle);
    const std::array<f32, 3> limits{*middle * kWeakPower * static_cast<f32>(2 * kWeakSide + 1), kLevelMin, kLevelMax};

    static_assert(Shape::net / Shape::video_step % kUnusualGroup == 0);
    unusual_.resize(count / kUnusualGroup);
    kernels().find_unusual(power_.data(), out.video.data(), limits.data(), unusual_.size(), unusual_.data());
    const u64 first = out.start / Shape::video_step;
    for (usize group = 0; group < unusual_.size(); ++group) {
        if (unusual_[group] == 0) {
            continue;
        }
        for (usize i = group * kUnusualGroup; i < (group + 1) * kUnusualGroup; ++i) {
            f32 sum = 0.0F;
            for (usize k = 0; k <= 2 * kWeakSide; ++k) {
                sum += power_[i + k];
            }
            const f32 level = out.video[i];
            if (sum >= limits[0] && level > kLevelMin && level < kLevelMax) {
                continue;
            }
            const u64 start = first + (i > kWeakMargin ? i - kWeakMargin : 0);
            const u64 end = first + std::min(i + kWeakMargin + 1, count);
            if (!out.weak.empty() && start <= out.weak.back().end + kWeakJoin) {
                out.weak.back().end = end;
            } else {
                out.weak.push_back({start, end});
            }
        }
    }
}

}  // namespace dc::analog::detail
