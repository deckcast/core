// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/analysis/waveform.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace dc::analysis {

namespace {

/// The quality factor of a Butterworth biquad. Two in series make a Linkwitz-Riley crossover.
constexpr double butterworth_q = std::numbers::sqrt2 / 2.0;

/// The size of the header of the waveform format, in bytes.
constexpr std::size_t header_size = 32;

/// The size of one bin in the waveform format, in bytes.
constexpr std::size_t bin_size = 6;

/// The first four bytes of the waveform format.
constexpr std::uint8_t magic[4] = {'D', 'C', 'W', 'F'};

/// Filters mono audio in place through filters in series.
template <std::size_t N>
void filter(std::array<dsp::Biquad, N>& filters, std::span<float> audio) noexcept {
    for (dsp::Biquad& f : filters) {
        f.process(audio, 1);
    }
}

/// Gives the larger of a value and the absolute value of a sample.
float peak_of(float current, float sample) noexcept {
    return std::max(current, std::fabs(sample));
}

/// Writes an unsigned integer in little-endian order.
template <typename T>
void put(std::vector<std::uint8_t>& out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        out.push_back(static_cast<std::uint8_t>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xFFU));
    }
}

/// Reads an unsigned integer in little-endian order.
template <typename T>
T get(std::span<const std::uint8_t> data, std::size_t at) noexcept {
    T value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        value = static_cast<T>(value | (static_cast<T>(data[at + i]) << (8 * i)));
    }
    return value;
}

/// Gives the 64 bits of a double.
std::uint64_t bits_of(double value) noexcept {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

/// Gives the double of 64 bits.
double double_of(std::uint64_t bits) noexcept {
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

/// Quantises a value from 0.0 to 1.0 to a byte from 0 to 255.
std::uint8_t unsigned_byte(float value) noexcept {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

/// Quantises a value from -1.0 to 1.0 to a byte from -127 to 127, in two's complement.
std::uint8_t signed_byte(float value) noexcept {
    const auto v = static_cast<int>(std::lround(std::clamp(value, -1.0F, 1.0F) * 127.0F));
    return static_cast<std::uint8_t>(static_cast<std::int8_t>(v));
}

}  // namespace

/// Makes a builder and its band filters.
WaveformBuilder::WaveformBuilder(double sample_rate, std::size_t channels, const WaveformOptions& options)
    : sample_rate_(std::max(sample_rate, 1.0)),
      channels_(std::max<std::size_t>(channels, 1)),
      frames_per_bin_(
          static_cast<std::size_t>(std::max(1.0, std::round(sample_rate_ / std::max(options.bins_per_second, 1e-3))))) {
    const auto lp_low =
        dsp::make_biquad(dsp::BiquadType::lowpass, sample_rate_, options.low_crossover_hz, butterworth_q);
    const auto hp_low =
        dsp::make_biquad(dsp::BiquadType::highpass, sample_rate_, options.low_crossover_hz, butterworth_q);
    const auto lp_high =
        dsp::make_biquad(dsp::BiquadType::lowpass, sample_rate_, options.high_crossover_hz, butterworth_q);
    const auto hp_high =
        dsp::make_biquad(dsp::BiquadType::highpass, sample_rate_, options.high_crossover_hz, butterworth_q);
    low_[0].set(lp_low);
    low_[1].set(lp_low);
    mid_[0].set(hp_low);
    mid_[1].set(hp_low);
    mid_[2].set(lp_high);
    mid_[3].set(lp_high);
    high_[0].set(hp_high);
    high_[1].set(hp_high);
}

/// Reserves the bin list for audio of a known length.
void WaveformBuilder::reserve(std::uint64_t total_frames) {
    bins_.reserve(static_cast<std::size_t>(total_frames / frames_per_bin_ + 1));
}

/// Mixes the audio to mono, splits it into three bands and adds it to the bins.
void WaveformBuilder::add(std::span<const float> interleaved) {
    const std::size_t frames = interleaved.size() / channels_;
    mono_.resize(frames);
    const float scale = 1.0F / static_cast<float>(channels_);
    for (std::size_t f = 0; f < frames; ++f) {
        float sum = 0.0F;
        for (std::size_t c = 0; c < channels_; ++c) {
            sum += interleaved[f * channels_ + c];
        }
        mono_[f] = sum * scale;
    }
    low_buf_.assign(mono_.begin(), mono_.end());
    mid_buf_.assign(mono_.begin(), mono_.end());
    high_buf_.assign(mono_.begin(), mono_.end());
    filter(low_, low_buf_);
    filter(mid_, mid_buf_);
    filter(high_, high_buf_);

    for (std::size_t f = 0; f < frames; ++f) {
        const float s = mono_[f];
        if (in_bin_ == 0) {
            current_.min = s;
            current_.max = s;
        } else {
            current_.min = std::min(current_.min, s);
            current_.max = std::max(current_.max, s);
        }
        sum_squares_ += static_cast<double>(s) * s;
        current_.low = peak_of(current_.low, low_buf_[f]);
        current_.mid = peak_of(current_.mid, mid_buf_[f]);
        current_.high = peak_of(current_.high, high_buf_[f]);
        if (++in_bin_ == frames_per_bin_) {
            close_bin();
        }
    }
    frames_ += frames;
}

/// Adds the current bin to the list and clears it.
void WaveformBuilder::close_bin() {
    current_.rms = static_cast<float>(std::sqrt(sum_squares_ / static_cast<double>(in_bin_)));
    bins_.push_back(current_);
    current_ = WaveformBin{};
    sum_squares_ = 0.0;
    in_bin_ = 0;
}

/// Gives the waveform data and starts again.
Waveform WaveformBuilder::finish() {
    if (in_bin_ > 0) {
        close_bin();
    }
    Waveform result;
    result.sample_rate = sample_rate_;
    result.frames_per_bin = static_cast<double>(frames_per_bin_);
    result.frames = frames_;
    result.bins = std::move(bins_);
    bins_.clear();
    frames_ = 0;
    for (dsp::Biquad& f : low_) {
        f.reset();
    }
    for (dsp::Biquad& f : mid_) {
        f.reset();
    }
    for (dsp::Biquad& f : high_) {
        f.reset();
    }
    return result;
}

/// Gives a waveform with fewer bins.
Waveform overview(const Waveform& waveform, std::size_t bins) {
    const std::size_t count = waveform.bins.size();
    if (bins == 0 || bins >= count) {
        return waveform;
    }
    Waveform result;
    result.sample_rate = waveform.sample_rate;
    result.frames = waveform.frames;
    result.frames_per_bin = waveform.frames_per_bin * static_cast<double>(count) / static_cast<double>(bins);
    result.bins.resize(bins);
    for (std::size_t i = 0; i < bins; ++i) {
        const std::size_t from = i * count / bins;
        const std::size_t to = (i + 1) * count / bins;
        WaveformBin out = waveform.bins[from];
        double sum_squares = 0.0;
        for (std::size_t j = from; j < to; ++j) {
            const WaveformBin& in = waveform.bins[j];
            out.min = std::min(out.min, in.min);
            out.max = std::max(out.max, in.max);
            out.low = std::max(out.low, in.low);
            out.mid = std::max(out.mid, in.mid);
            out.high = std::max(out.high, in.high);
            sum_squares += static_cast<double>(in.rms) * in.rms;
        }
        out.rms = static_cast<float>(std::sqrt(sum_squares / static_cast<double>(to - from)));
        result.bins[i] = out;
    }
    return result;
}

/// Encodes waveform data in the DeckCast waveform format, version 1.
std::vector<std::uint8_t> encode_waveform(const Waveform& waveform) {
    std::vector<std::uint8_t> out;
    out.reserve(header_size + waveform.bins.size() * bin_size);
    out.insert(out.end(), std::begin(magic), std::end(magic));
    out.push_back(1);  // Version.
    out.push_back(static_cast<std::uint8_t>(bin_size));
    put<std::uint16_t>(out, 0);  // Reserved.
    put<std::uint32_t>(out, static_cast<std::uint32_t>(std::lround(waveform.sample_rate)));
    put<std::uint64_t>(out, bits_of(waveform.frames_per_bin));
    put<std::uint64_t>(out, waveform.frames);
    put<std::uint32_t>(out, static_cast<std::uint32_t>(waveform.bins.size()));
    for (const WaveformBin& b : waveform.bins) {
        out.push_back(signed_byte(b.min));
        out.push_back(signed_byte(b.max));
        out.push_back(unsigned_byte(b.rms));
        out.push_back(unsigned_byte(b.low));
        out.push_back(unsigned_byte(b.mid));
        out.push_back(unsigned_byte(b.high));
    }
    return out;
}

/// Decodes data in the DeckCast waveform format.
Result<Waveform> decode_waveform(std::span<const std::uint8_t> data) {
    if (data.size() < header_size || !std::equal(std::begin(magic), std::end(magic), data.begin())) {
        return fail(ErrorCode::parse, "The data is not in the DeckCast waveform format.");
    }
    if (data[4] != 1 || data[5] != bin_size) {
        return fail(ErrorCode::parse, "The DeckCast waveform version is not supported.");
    }
    const auto count = get<std::uint32_t>(data, 28);
    if (count > (data.size() - header_size) / bin_size || data.size() != header_size + count * bin_size) {
        return fail(ErrorCode::parse, "The DeckCast waveform data has the wrong length.");
    }
    Waveform result;
    result.sample_rate = static_cast<double>(get<std::uint32_t>(data, 8));
    result.frames_per_bin = double_of(get<std::uint64_t>(data, 12));
    result.frames = get<std::uint64_t>(data, 20);
    result.bins.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = header_size + i * bin_size;
        WaveformBin& b = result.bins[i];
        b.min = static_cast<float>(static_cast<std::int8_t>(data[at])) / 127.0F;
        b.max = static_cast<float>(static_cast<std::int8_t>(data[at + 1])) / 127.0F;
        b.rms = static_cast<float>(data[at + 2]) / 255.0F;
        b.low = static_cast<float>(data[at + 3]) / 255.0F;
        b.mid = static_cast<float>(data[at + 4]) / 255.0F;
        b.high = static_cast<float>(data[at + 5]) / 255.0F;
    }
    return result;
}

}  // namespace dc::analysis
