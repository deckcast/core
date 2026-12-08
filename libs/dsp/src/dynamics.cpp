// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/dynamics.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

namespace {

/// The Q of a 2nd-order Butterworth section. Two in series make a 4th-order Linkwitz-Riley filter.
constexpr double butterworth_q = 0.70710678118654752;

/// The decibels of one neper of amplitude: 20 / ln(10).
constexpr double db_per_neper = 8.6858896380650366;

/// Gives the coefficient of a one-pole smoother with a time constant in milliseconds.
double smoothing_coeff(double time_ms, double sample_rate) noexcept {
    const double samples = std::max(time_ms, 0.0) * 0.001 * sample_rate;
    return samples < 1e-9 ? 0.0 : std::exp(-1.0 / samples);
}

/// Sets the two sections of a 4th-order Linkwitz-Riley filter.
void set_lr4(std::array<Biquad, 2>& sections, BiquadType type, double sample_rate, double freq_hz) noexcept {
    const BiquadCoeffs coeffs = make_biquad(type, sample_rate, freq_hz, butterworth_q);
    sections[0].set(coeffs);
    sections[1].set(coeffs);
}

/// Runs the two sections of a 4th-order Linkwitz-Riley filter in place.
void run_lr4(std::array<Biquad, 2>& sections, std::span<float> audio, std::size_t channels) noexcept {
    sections[0].process(audio, channels);
    sections[1].process(audio, channels);
}

/// Clears the state of the two sections.
void reset_lr4(std::array<Biquad, 2>& sections) noexcept {
    sections[0].reset();
    sections[1].reset();
}

/// Makes the three band compressors.
std::array<Compressor, 3> three_compressors(double sample_rate) noexcept {
    return {Compressor(sample_rate), Compressor(sample_rate), Compressor(sample_rate)};
}

}  // namespace

/// Gives the static gain change of a compressor for an input level, with a quadratic soft knee.
double compressor_gain_db(const CompressorSettings& settings, double input_db) noexcept {
    const double ratio = std::max(settings.ratio, 1.0);
    const double slope = 1.0 / ratio - 1.0;
    const double over = input_db - settings.threshold_db;
    const double knee = std::max(settings.knee_db, 0.0);
    if (2.0 * over < -knee) {
        return 0.0;
    }
    if (2.0 * std::abs(over) <= knee && knee > 0.0) {
        const double x = over + knee / 2.0;
        return slope * x * x / (2.0 * knee);
    }
    return slope * over;
}

/// Makes a compressor for a sample rate.
Compressor::Compressor(double sample_rate) noexcept : sample_rate_(sample_rate) {
    set(settings_);
}

/// Sets new settings.
void Compressor::set(const CompressorSettings& settings) noexcept {
    settings_ = settings;
    attack_coeff_ = smoothing_coeff(settings.attack_ms, sample_rate_);
    release_coeff_ = smoothing_coeff(settings.release_ms, sample_rate_);
    makeup_ = std::pow(10.0, settings.makeup_db / 20.0);
}

/// Compresses interleaved audio in place.
void Compressor::process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (channels == 0) {
        return;
    }
    const std::size_t used = std::min<std::size_t>(channels, 8);
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; ++f) {
        float* frame = interleaved.data() + f * channels;
        float level = 0.0F;
        for (std::size_t c = 0; c < used; ++c) {
            level = std::max(level, std::abs(frame[c]));
        }
        const double level_db = db_per_neper * std::log(static_cast<double>(level) + 1e-12);
        const double target = -compressor_gain_db(settings_, level_db);
        const double coeff = target > reduction_db_ ? attack_coeff_ : release_coeff_;
        reduction_db_ = target + coeff * (reduction_db_ - target);
        const auto gain = static_cast<float>(makeup_ * std::exp(-reduction_db_ / db_per_neper));
        for (std::size_t c = 0; c < used; ++c) {
            frame[c] *= gain;
        }
    }
}

/// Makes a crossover with the two crossover frequencies.
ThreeBandCrossover::ThreeBandCrossover(double sample_rate, double low_hz, double high_hz) noexcept
    : sample_rate_(sample_rate) {
    set_frequencies(low_hz, high_hz);
}

/// Sets the crossover frequencies.
void ThreeBandCrossover::set_frequencies(double low_hz, double high_hz) noexcept {
    const double nyquist = sample_rate_ / 2.0;
    high_hz = std::clamp(high_hz, 20.0, nyquist * 0.9);
    low_hz = std::clamp(low_hz, 10.0, high_hz / 2.0);
    set_lr4(low_lp_, BiquadType::lowpass, sample_rate_, low_hz);
    set_lr4(low_hp_, BiquadType::highpass, sample_rate_, low_hz);
    set_lr4(low_ap_lp_, BiquadType::lowpass, sample_rate_, high_hz);
    set_lr4(low_ap_hp_, BiquadType::highpass, sample_rate_, high_hz);
    set_lr4(mid_lp_, BiquadType::lowpass, sample_rate_, high_hz);
    set_lr4(high_hp_, BiquadType::highpass, sample_rate_, high_hz);
}

/// Clears the state.
void ThreeBandCrossover::reset() noexcept {
    for (auto* sections : {&low_lp_, &low_hp_, &low_ap_lp_, &low_ap_hp_, &mid_lp_, &high_hp_}) {
        reset_lr4(*sections);
    }
}

/// Splits interleaved audio into three bands.
void ThreeBandCrossover::split(std::span<const float> input, std::span<float> low, std::span<float> mid,
                               std::span<float> high, std::size_t channels) noexcept {
    const std::size_t n = std::min({input.size(), low.size(), mid.size(), high.size()});
    // Copy the input to the mid buffer first, because the input can be one of the outputs.
    std::copy_n(input.begin(), n, mid.begin());
    std::copy_n(mid.begin(), n, low.begin());
    const auto low_band = low.first(n);
    const auto mid_band = mid.first(n);
    const auto high_band = high.first(n);
    run_lr4(low_lp_, low_band, channels);
    run_lr4(low_hp_, mid_band, channels);  // The rest above low_hz.
    std::copy_n(mid_band.begin(), n, high_band.begin());
    run_lr4(mid_lp_, mid_band, channels);
    run_lr4(high_hp_, high_band, channels);
    // The all-pass of the upper crossover for the low band: the sum of the LP and the HP of the same
    // Linkwitz-Riley pair. The other buffers are in use, so use a small stack buffer for the HP part.
    for (std::size_t i = 0; i < n; i += channels * 64) {
        const std::size_t count = std::min(n - i, channels * 64);
        std::array<float, 8 * 64> part{};
        const std::size_t size = std::min(count, part.size());
        auto lp = low_band.subspan(i, size);
        std::copy_n(lp.begin(), size, part.begin());
        run_lr4(low_ap_lp_, lp, channels);
        auto hp = std::span<float>(part.data(), size);
        run_lr4(low_ap_hp_, hp, channels);
        for (std::size_t k = 0; k < size; ++k) {
            lp[k] += hp[k];
        }
    }
}

/// Makes a three-band compressor.
MultibandCompressor::MultibandCompressor(double sample_rate, std::size_t max_channels, std::size_t block_frames)
    : crossover_(sample_rate, 120.0, 2500.0),
      compressors_(three_compressors(sample_rate)),
      max_channels_(std::clamp<std::size_t>(max_channels, 1, 8)),
      block_frames_(std::max<std::size_t>(block_frames, 1)),
      low_(block_frames_ * max_channels_),
      mid_(block_frames_ * max_channels_),
      high_(block_frames_ * max_channels_) {
    set(MultibandSettings{});
}

/// Sets new settings.
void MultibandCompressor::set(const MultibandSettings& settings) noexcept {
    crossover_.set_frequencies(settings.low_hz, settings.high_hz);
    for (std::size_t b = 0; b < 3; ++b) {
        compressors_[b].set(settings.bands[b]);
    }
}

/// Clears the state.
void MultibandCompressor::reset() noexcept {
    crossover_.reset();
    for (auto& compressor : compressors_) {
        compressor.reset();
    }
}

/// Compresses interleaved audio in place, in blocks.
void MultibandCompressor::process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (channels == 0) {
        return;
    }
    if (channels > max_channels_) {
        std::fill(interleaved.begin(), interleaved.end(), 0.0F);
        return;
    }
    const std::size_t frames = interleaved.size() / channels;
    for (std::size_t f = 0; f < frames; f += block_frames_) {
        const std::size_t count = std::min(block_frames_, frames - f) * channels;
        auto block = interleaved.subspan(f * channels, count);
        auto low = std::span<float>(low_).first(count);
        auto mid = std::span<float>(mid_).first(count);
        auto high = std::span<float>(high_).first(count);
        crossover_.split(block, low, mid, high, channels);
        compressors_[0].process(low, channels);
        compressors_[1].process(mid, channels);
        compressors_[2].process(high, channels);
        for (std::size_t i = 0; i < count; ++i) {
            block[i] = low[i] + mid[i] + high[i];
        }
    }
}

/// Gives the gain reduction of a band.
double MultibandCompressor::gain_reduction_db(std::size_t band) const noexcept {
    return band < 3 ? compressors_[band].gain_reduction_db() : 0.0;
}

/// Makes a limiter with a look-ahead.
Limiter::Limiter(double sample_rate, std::size_t channels, double lookahead_ms)
    : channels_(std::clamp<std::size_t>(channels, 1, 8)),
      window_(std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(lookahead_ms * 0.001 * sample_rate)))),
      sample_rate_(sample_rate),
      delay_(window_ * channels_, 0.0F),
      required_(window_, 1.0),
      min_queue_(window_, 0),
      smoothed_(window_, 1.0) {
    set(settings_);
    reset();
}

/// Sets new settings.
void Limiter::set(const LimiterSettings& settings) noexcept {
    settings_ = settings;
    ceiling_ = std::pow(10.0, std::min(settings.ceiling_db, 0.0) / 20.0);
    input_gain_ = std::pow(10.0, settings.input_gain_db / 20.0);
    release_coeff_ = smoothing_coeff(settings.release_ms, sample_rate_);
}

/// Clears the state and the delay line.
void Limiter::reset() noexcept {
    std::fill(delay_.begin(), delay_.end(), 0.0F);
    std::fill(required_.begin(), required_.end(), 1.0);
    std::fill(smoothed_.begin(), smoothed_.end(), 1.0);
    head_ = 0;
    queue_first_ = 0;
    queue_size_ = 0;
    frame_ = 0;
    released_ = 1.0;
    sum_ = static_cast<double>(window_);
    gain_ = 1.0;
}

/// Limits interleaved audio in place.
void Limiter::process(std::span<float> interleaved) noexcept {
    const std::size_t frames = interleaved.size() / channels_;
    const auto ceiling = static_cast<float>(ceiling_);
    for (std::size_t f = 0; f < frames; ++f) {
        float* frame = interleaved.data() + f * channels_;
        float* delayed = delay_.data() + head_ * channels_;
        // The gain that the new frame needs, for its loudest channel.
        double peak = 0.0;
        for (std::size_t c = 0; c < channels_; ++c) {
            peak = std::max(peak, std::abs(static_cast<double>(frame[c]) * input_gain_));
        }
        const double required = peak > ceiling_ ? ceiling_ / peak : 1.0;
        required_[head_] = required;

        // The minimum of the required gain over the last window_ frames (a monotonic queue of frame numbers).
        while (queue_size_ > 0 &&
               required_[min_queue_[(queue_first_ + queue_size_ - 1) % window_] % window_] >= required) {
            --queue_size_;
        }
        min_queue_[(queue_first_ + queue_size_) % window_] = frame_;
        ++queue_size_;
        if (min_queue_[queue_first_] + window_ <= frame_) {
            queue_first_ = (queue_first_ + 1) % window_;
            --queue_size_;
        }
        const double minimum = required_[min_queue_[queue_first_] % window_];

        // The release: the gain rises slowly, but falls at once to the minimum.
        released_ = std::min(minimum, minimum + release_coeff_ * (released_ - minimum));
        released_ = std::min(released_, 1.0);
        // The moving average over the window gives a smooth attack that reaches the minimum in time.
        sum_ += released_ - smoothed_[head_];
        smoothed_[head_] = released_;
        gain_ = std::min(sum_ / static_cast<double>(window_), 1.0);

        // The output is the frame from window_ - 1 frames ago. The delay line holds the frames in order
        // of the ring, so swap the new frame in after reading the oldest one.
        const std::size_t oldest = (head_ + 1) % window_;
        float* out = delay_.data() + oldest * channels_;
        const auto g = static_cast<float>(gain_ * input_gain_);
        for (std::size_t c = 0; c < channels_; ++c) {
            const float input = frame[c];
            const float value = window_ == 1 ? input : out[c];
            frame[c] = std::clamp(value * g, -ceiling, ceiling);
            delayed[c] = input;
        }
        head_ = oldest;
        ++frame_;
    }
}

/// Gives the gain reduction of the last frame.
double Limiter::gain_reduction_db() const noexcept {
    return -20.0 * std::log10(std::max(gain_, 1e-12));
}

}  // namespace dc::dsp
