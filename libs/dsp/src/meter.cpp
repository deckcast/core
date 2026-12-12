// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/meter.hpp>

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/gain.hpp>

#include <algorithm>
#include <cmath>

namespace dc::dsp {

/// Gives the largest absolute sample value.
f32 peak(std::span<const f32> samples) noexcept {
    f32 result = 0.0F;
    for (const f32 s : samples) {
        result = std::max(result, std::fabs(s));
    }
    return result;
}

/// Gives the root mean square of the samples. An empty span gives 0.
f32 rms(std::span<const f32> samples) noexcept {
    if (samples.empty()) {
        return 0.0F;
    }
    f64 sum = 0.0;
    for (const f32 s : samples) {
        sum += static_cast<f64>(s) * s;
    }
    return static_cast<f32>(std::sqrt(sum / static_cast<f64>(samples.size())));
}

/// Makes a meter with a hold time and a release speed.
PeakMeter::PeakMeter(f64 sample_rate, f64 hold_ms, f64 release_db_per_s) noexcept
    : sample_rate_(std::max(sample_rate, 1.0)),
      hold_frames_(hold_ms * sample_rate_ / 1000.0),
      release_db_per_s_(release_db_per_s) {
    reset();
}

/// Measures one block of interleaved audio.
void PeakMeter::process(std::span<const f32> interleaved, usize channels) noexcept {
    if (channels == 0) {
        return;
    }
    const usize active = std::min(channels, max_channels);
    const usize frames = interleaved.size() / channels;
    const auto fall = static_cast<f32>(release_db_per_s_ * static_cast<f64>(frames) / sample_rate_);
    for (usize ch = 0; ch < active; ++ch) {
        f32 block_peak = 0.0F;
        for (usize f = 0; f < frames; ++f) {
            block_peak = std::max(block_peak, std::fabs(interleaved[f * channels + ch]));
        }
        const f32 block_db = gain_to_db(block_peak);
        level_db_[ch] = std::max(block_db, level_db_[ch] - fall);
        if (block_db >= peak_db_[ch]) {
            peak_db_[ch] = block_db;
            held_for_[ch] = 0.0;
        } else {
            held_for_[ch] += static_cast<f64>(frames);
            if (held_for_[ch] > hold_frames_) {
                peak_db_[ch] = std::max(level_db_[ch], peak_db_[ch] - fall);
            }
        }
        level_out_[ch].store(db_to_gain(level_db_[ch]), std::memory_order_relaxed);
        peak_out_[ch].store(db_to_gain(peak_db_[ch]), std::memory_order_relaxed);
    }
}

/// Gives the displayed level of a channel, as a linear gain.
f32 PeakMeter::level(usize channel) const noexcept {
    return channel < max_channels ? level_out_[channel].load(std::memory_order_relaxed) : 0.0F;
}

/// Gives the held peak of a channel, as a linear gain.
f32 PeakMeter::held_peak(usize channel) const noexcept {
    return channel < max_channels ? peak_out_[channel].load(std::memory_order_relaxed) : 0.0F;
}

/// Clears the levels and the held peaks.
void PeakMeter::reset() noexcept {
    level_db_.fill(silence_db);
    peak_db_.fill(silence_db);
    held_for_.fill(0.0);
    for (usize ch = 0; ch < max_channels; ++ch) {
        level_out_[ch].store(0.0F, std::memory_order_relaxed);
        peak_out_[ch].store(0.0F, std::memory_order_relaxed);
    }
}

}  // namespace dc::dsp
