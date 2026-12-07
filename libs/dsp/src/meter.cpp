// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/meter.hpp>

#include <deckcast/dsp/gain.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

/// Gives the largest absolute sample value.
float peak(std::span<const float> samples) noexcept {
    float result = 0.0F;
    for (const float s : samples) {
        result = std::max(result, std::fabs(s));
    }
    return result;
}

/// Gives the root mean square of the samples. An empty span gives 0.
float rms(std::span<const float> samples) noexcept {
    if (samples.empty()) {
        return 0.0F;
    }
    double sum = 0.0;
    for (const float s : samples) {
        sum += static_cast<double>(s) * s;
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(samples.size())));
}

/// Makes a meter with a hold time and a release speed.
PeakMeter::PeakMeter(double sample_rate, double hold_ms, double release_db_per_s) noexcept
    : sample_rate_(std::max(sample_rate, 1.0)),
      hold_frames_(hold_ms * sample_rate_ / 1000.0),
      release_db_per_s_(release_db_per_s) {
    reset();
}

/// Measures one block of interleaved audio.
void PeakMeter::process(std::span<const float> interleaved, std::size_t channels) noexcept {
    if (channels == 0) {
        return;
    }
    const std::size_t active = std::min(channels, max_channels);
    const std::size_t frames = interleaved.size() / channels;
    const auto fall = static_cast<float>(release_db_per_s_ * static_cast<double>(frames) / sample_rate_);
    for (std::size_t ch = 0; ch < active; ++ch) {
        float block_peak = 0.0F;
        for (std::size_t f = 0; f < frames; ++f) {
            block_peak = std::max(block_peak, std::fabs(interleaved[f * channels + ch]));
        }
        const float block_db = gain_to_db(block_peak);
        level_db_[ch] = std::max(block_db, level_db_[ch] - fall);
        if (block_db >= peak_db_[ch]) {
            peak_db_[ch] = block_db;
            held_for_[ch] = 0.0;
        } else {
            held_for_[ch] += static_cast<double>(frames);
            if (held_for_[ch] > hold_frames_) {
                peak_db_[ch] = std::max(level_db_[ch], peak_db_[ch] - fall);
            }
        }
        level_out_[ch].store(db_to_gain(level_db_[ch]), std::memory_order_relaxed);
        peak_out_[ch].store(db_to_gain(peak_db_[ch]), std::memory_order_relaxed);
    }
}

/// Gives the displayed level of a channel, as a linear gain.
float PeakMeter::level(std::size_t channel) const noexcept {
    return channel < max_channels ? level_out_[channel].load(std::memory_order_relaxed) : 0.0F;
}

/// Gives the held peak of a channel, as a linear gain.
float PeakMeter::held_peak(std::size_t channel) const noexcept {
    return channel < max_channels ? peak_out_[channel].load(std::memory_order_relaxed) : 0.0F;
}

/// Clears the levels and the held peaks.
void PeakMeter::reset() noexcept {
    level_db_.fill(silence_db);
    peak_db_.fill(silence_db);
    held_for_.fill(0.0);
    for (std::size_t ch = 0; ch < max_channels; ++ch) {
        level_out_[ch].store(0.0F, std::memory_order_relaxed);
        peak_out_[ch].store(0.0F, std::memory_order_relaxed);
    }
}

}  // namespace dc::dsp
