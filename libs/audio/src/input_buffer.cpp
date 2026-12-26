// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/audio/input_buffer.hpp>

#include <algorithm>
#include <cmath>

namespace dc::audio {

namespace {

/// The largest change of the speed. It changes the pitch by 5 cents, which people do not hear in speech.
constexpr f64 max_speed_change = 0.003;

/// The length of the fades at the ends of a gap.
constexpr usize gap_fade_frames = 128;

/// Gives the value between b and c, on a cubic curve through four samples.
/// @param t  The place, from 0 (b) to 1 (c).
f32 cubic(f32 a, f32 b, f32 c, f32 d, f32 t) noexcept {
    const f32 c1 = 0.5F * (c - a);
    const f32 c2 = a - 2.5F * b + 2.0F * c - 0.5F * d;
    const f32 c3 = 0.5F * (d - a) + 1.5F * (b - c);
    return ((c3 * t + c2) * t + c1) * t + b;
}

/// Gives settings that the buffer can use.
InputBufferConfig clean(InputBufferConfig config) {
    config.channels = std::clamp<usize>(config.channels, 1, 2);
    config.target_frames = std::max<usize>(config.target_frames, 64);
    return config;
}

}  // namespace

/// The ring has space for 8 times the target, so a late output does not lose audio.
InputBuffer::InputBuffer(const InputBufferConfig& config)
    : config_(clean(config)),
      ring_(config_.target_frames * 8 * config_.channels),
      picked_(block_frames * config_.channels, 0.0F),
      work_((history_frames + block_frames + 8) * config_.channels, 0.0F),
      ramp_(0.0F, gap_fade_frames) {}

/// Writes only full frames to the ring.
void InputBuffer::capture(std::span<const f32> interleaved, usize channels) noexcept {
    if (channels == 0) {
        return;
    }
    const usize frames = interleaved.size() / channels;
    for (usize done = 0; done < frames; done += block_frames) {
        const usize count = std::min(block_frames, frames - done);
        for (usize f = 0; f < count; ++f) {
            for (usize c = 0; c < config_.channels; ++c) {
                const usize from = config_.first_channel + c;
                picked_[f * config_.channels + c] = from < channels ? interleaved[(done + f) * channels + from] : 0.0F;
            }
        }
        const usize samples = count * config_.channels;
        if (ring_.free_space() < samples) {
            overruns_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ring_.write(std::span<const f32>(picked_.data(), samples));
    }
}

/// Renders in parts that fit the work memory.
void InputBuffer::render(std::span<f32> interleaved, usize channels) noexcept {
    if (channels == 0) {
        return;
    }
    dsp::for_each_block(interleaved, channels, block_frames,
                        [&](std::span<f32> block) { render_block(block, channels); });
}

/// A buffer that has 4 times the target is too late, so it goes back to the target.
bool InputBuffer::prepare() noexcept {
    usize fill = ring_.size() / config_.channels;
    if (!playing_ && fill < config_.target_frames) {
        return false;
    }
    if (!playing_ || fill > config_.target_frames * 4) {
        if (playing_) {
            overruns_.fetch_add(1, std::memory_order_relaxed);
        }
        while (fill > config_.target_frames) {
            const usize extra = std::min(fill - config_.target_frames, block_frames);
            ring_.read(std::span<f32>(work_.data(), extra * config_.channels));
            fill -= extra;
        }
        std::fill(work_.begin(), work_.end(), 0.0F);
        place_ = 0.0;
        mean_fill_ = static_cast<f64>(config_.target_frames);
        ramp_.reset(0.0F);
        ramp_.set_target(1.0F);
        playing_ = true;
    }
    return true;
}

/// The mean is over approximately 0.25 s, so that the sizes of the device blocks do not change the speed.
void InputBuffer::set_speed(usize out_frames) noexcept {
    const f64 weight =
        std::min(1.0, 4.0 * static_cast<f64>(out_frames) / static_cast<f64>(std::max<u32>(1, config_.sample_rate)));
    const auto target = static_cast<f64>(config_.target_frames);
    mean_fill_ += (static_cast<f64>(ring_.size() / config_.channels) - mean_fill_) * weight;
    const f64 change = std::clamp(0.01 * (mean_fill_ - target) / target, -max_speed_change, max_speed_change);
    speed_.store(1.0 + change, std::memory_order_relaxed);
}

/// Reads the input frames that the block needs, and interpolates between them.
void InputBuffer::render_block(std::span<f32> out, usize channels) noexcept {
    const usize frames = out.size() / channels;
    if (!prepare()) {
        render_gap(out, channels);
        return;
    }
    set_speed(frames);
    const usize width = config_.channels;
    const f64 speed = speed_.load(std::memory_order_relaxed);
    const f64 end = place_ + speed * static_cast<f64>(frames);
    const auto needed = static_cast<usize>(end);
    if (ring_.size() < needed * width) {
        underruns_.fetch_add(1, std::memory_order_relaxed);
        playing_ = false;
        render_gap(out, channels);
        return;
    }
    ring_.read(std::span<f32>(work_.data() + history_frames * width, needed * width));
    for (usize f = 0; f < frames; ++f) {
        const f64 at = place_ + speed * static_cast<f64>(f);
        const auto whole = static_cast<usize>(at);
        const auto part = static_cast<f32>(at - static_cast<f64>(whole));
        const f32* const s = work_.data() + whole * width;
        f32 frame[2] = {0.0F, 0.0F};
        for (usize c = 0; c < width; ++c) {
            frame[c] = cubic(s[c], s[width + c], s[2 * width + c], s[3 * width + c], part);
            last_[c] = frame[c];
        }
        put(frame, width, out.data() + f * channels, channels);
    }
    std::copy_n(work_.data() + needed * width, history_frames * width, work_.data());
    place_ = end - static_cast<f64>(needed);
    if (!ramp_.settled()) {
        ramp_.process(out, channels);
    }
}

/// The last frame becomes 0 at the end of the fade.
void InputBuffer::render_gap(std::span<f32> out, usize channels) noexcept {
    std::fill(out.begin(), out.end(), 0.0F);
    const usize fade = std::min(out.size() / channels, gap_fade_frames);
    for (usize f = 0; f < fade; ++f) {
        const f32 gain = 1.0F - static_cast<f32>(f + 1) / static_cast<f32>(fade);
        const f32 frame[2] = {last_[0] * gain, last_[1] * gain};
        put(frame, config_.channels, out.data() + f * channels, channels);
    }
    last_[0] = 0.0F;
    last_[1] = 0.0F;
}

/// Mono goes to all the channels. Stereo goes to two channels, or to one as the mean.
void InputBuffer::put(const f32* frame, usize from, f32* out, usize to) noexcept {
    if (from == 1) {
        std::fill_n(out, to, frame[0]);
    } else if (to == 1) {
        out[0] = 0.5F * (frame[0] + frame[1]);
    } else {
        out[0] = frame[0];
        out[1] = frame[1];
        std::fill_n(out + 2, to - 2, 0.0F);
    }
}

}  // namespace dc::audio
