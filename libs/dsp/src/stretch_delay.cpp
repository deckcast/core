// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/stretch_delay.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace dc::dsp {

namespace {

/// Gives a time as a number of frames, at least 1.
usize frames_of(f64 sample_rate, f64 seconds) {
    return std::max<usize>(1, static_cast<usize>(std::lround(sample_rate * seconds)));
}

/// Gives how similar two sounds are, from -1 to 1. Only each step-th frame counts. Silence gives 0.
f32 similarity(const f32* a, const f32* b, usize count, usize step) noexcept {
    f32 both = 0.0F;
    f32 power_a = 0.0F;
    f32 power_b = 0.0F;
    for (usize i = 0; i < count; i += step) {
        both += a[i] * b[i];
        power_a += a[i] * a[i];
        power_b += b[i] * b[i];
    }
    const f32 power = power_a * power_b;
    return power > 1e-12F ? both / std::sqrt(power) : 0.0F;
}

}  // namespace

/// The history has the longest jump and the sound that find_jump() compares.
StretchDelay::StretchDelay(f64 sample_rate, usize channels, usize max_frames)
    : channels_(std::max<usize>(1, channels)),
      max_frames_(std::min<usize>(max_frames, std::numeric_limits<u32>::max())),
      min_jump_(frames_of(sample_rate, 0.0025)),
      max_jump_(frames_of(sample_rate, 0.020)),
      window_(frames_of(sample_rate, 0.010)),
      fade_frames_(frames_of(sample_rate, 0.010)),
      still_frames_(frames_of(sample_rate, 0.25)),
      block_frames_(fade_frames_),
      capacity_(max_frames_ + 2 * (max_jump_ + window_ + fade_frames_ + block_frames_)),
      buffer_(capacity_ * channels_, 0.0F),
      compare_(max_jump_ + window_, 0.0F) {}

/// Keeps the sum of the dumps.
void StretchDelay::set_target(usize frames) noexcept {
    const u64 target = std::min(frames, max_frames_);
    u64 old = orders_.load(std::memory_order_relaxed);
    while (!orders_.compare_exchange_weak(old, (old & ~u64{0xFFFF'FFFF}) | target, std::memory_order_relaxed)) {
    }
}

/// The sum starts again after 2^32 frames. The audio thread uses only its change.
void StretchDelay::dump(usize frames) noexcept {
    const u64 removed = std::min(frames, max_frames_);
    u64 old = orders_.load(std::memory_order_relaxed);
    u64 next = 0;
    do {
        const u64 target = old & 0xFFFF'FFFF;
        next = (((old >> 32U) + removed) << 32U) | (target - std::min(target, removed));
    } while (!orders_.compare_exchange_weak(old, next, std::memory_order_relaxed));
}

/// The old audio in the buffer is not used again, because oldest_ is after it.
void StretchDelay::reset() noexcept {
    read_ = write_;
    oldest_ = write_;
    fade_left_ = 0;
    fade_in_ = 0;
    rest_ = 0;
    depth_.store(0, std::memory_order_relaxed);
}

/// Cuts the audio into blocks of the length of a crossfade.
void StretchDelay::process(std::span<f32> interleaved, usize channels) noexcept {
    if (channels != channels_) {
        return;
    }
    take_orders();
    for_each_block(interleaved, channels, block_frames_, [this](std::span<f32> block) { process_block(block); });
    depth_.store(static_cast<usize>(write_ - read_), std::memory_order_relaxed);
}

/// The dump comes first, because the new target counts from it.
void StretchDelay::take_orders() noexcept {
    const u64 orders = orders_.load(std::memory_order_relaxed);
    const u32 sum = static_cast<u32>(orders >> 32U);
    if (sum != dumped_) {
        drop_newest(sum - dumped_);
        dumped_ = sum;
    }
    if (const auto target = static_cast<usize>(orders & 0xFFFF'FFFF); target != target_) {
        target_ = target;
        still_ = 0;
    }
}

/// Fades the two ends at the cut, so that it does not click.
void StretchDelay::drop_newest(usize frames) noexcept {
    fade_left_ = 0;
    const auto depth = static_cast<usize>(write_ - read_);
    const usize removed = std::min(frames, depth);
    write_ -= removed;
    const usize fade = std::min(depth - removed, fade_frames_);
    for (usize i = 0; i < fade; ++i) {
        const f32 gain = static_cast<f32>(i) / static_cast<f32>(fade);
        const usize sample = at(write_ - 1 - i);
        for (usize c = 0; c < channels_; ++c) {
            buffer_[sample + c] *= gain;
        }
    }
    fade_in_ = fade_frames_;
}

/// Writes the input first, so that a delay of 0 gives the input back.
void StretchDelay::process_block(std::span<f32> block) noexcept {
    const usize frames = block.size() / channels_;
    if (read_ == write_ && target_ == 0 && fade_left_ == 0 && fade_in_ == 0) {
        // No delay: only the history is necessary.
        for (usize f = 0; f < frames; ++f) {
            std::copy_n(block.data() + f * channels_, channels_, buffer_.data() + at(write_ + f));
        }
        write_ += frames;
        read_ = write_;
        oldest_ = std::max(oldest_, write_ - std::min<u64>(write_, capacity_));
        return;
    }
    for (usize f = 0; f < frames; ++f) {
        f32 gain = 1.0F;
        if (fade_in_ > 0) {
            gain = 1.0F - static_cast<f32>(fade_in_) / static_cast<f32>(fade_frames_);
            --fade_in_;
        }
        const usize sample = at(write_ + f);
        for (usize c = 0; c < channels_; ++c) {
            buffer_[sample + c] = block[f * channels_ + c] * gain;
        }
    }
    write_ += frames;
    oldest_ = std::max(oldest_, write_ - std::min<u64>(write_, capacity_));
    still_ += frames;
    correct_length(frames);
    for (usize f = 0; f < frames; ++f) {
        const f32* const now = buffer_.data() + at(read_ + f);
        f32* const out = block.data() + f * channels_;
        if (fade_left_ == 0) {
            std::copy_n(now, channels_, out);
            continue;
        }
        const f32* const before = buffer_.data() + at(fade_from_);
        const f32 old_gain = static_cast<f32>(fade_left_) / static_cast<f32>(fade_frames_);
        for (usize c = 0; c < channels_; ++c) {
            out[c] = before[c] * old_gain + now[c] * (1.0F - old_gain);
        }
        ++fade_from_;
        --fade_left_;
    }
    read_ += frames;
}

/// While the target moves, it waits until the longest jump is possible. Then find_jump() has the largest choice.
void StretchDelay::correct_length(usize block_frames) noexcept {
    rest_ -= std::min(rest_, block_frames);
    if (fade_left_ > 0 || rest_ > 0) {
        return;
    }
    const auto depth = static_cast<usize>(write_ - read_) - block_frames;
    const bool longer = target_ > depth;
    const usize wrong = longer ? target_ - depth : depth - target_;
    const usize start = still_ >= still_frames_ ? min_jump_ : max_jump_;
    if (longer) {
        const u64 history = read_ - oldest_;
        if (wrong >= start && history >= max_jump_ + window_) {
            jump_to(read_ - find_jump(std::min(wrong, max_jump_), true));
        }
    } else if (wrong > still_frames_) {
        jump_to(read_ + wrong);  // The program wants no slow change.
    } else if (wrong >= start && read_ - oldest_ >= window_) {
        jump_to(read_ + find_jump(std::min(wrong, max_jump_), false));
    } else if (wrong > 0 && target_ == 0 && still_ >= still_frames_) {
        jump_to(read_ + wrong);  // The last small part of the delay.
    }
}

/// Compares the sound before the two places, because the sound after the present place is not always there. First it
/// looks at each fourth place with each fourth frame, and then at the places near the best one.
usize StretchDelay::find_jump(usize longest, bool back) noexcept {
    constexpr usize step = 4;
    const usize count = longest + window_;
    const u64 first = back ? read_ - count : read_ - window_;
    for (usize i = 0; i < count; ++i) {
        const f32* const frame = buffer_.data() + at(first + i);
        f32 sum = 0.0F;
        for (usize c = 0; c < channels_; ++c) {
            sum += frame[c];
        }
        compare_[i] = sum;
    }
    const f32* const here = compare_.data() + (back ? longest : 0);
    const auto score = [&](usize jump, usize each) {
        return similarity(here, back ? here - jump : here + jump, window_, each);
    };
    usize best = longest;
    f32 best_score = score(longest, step);
    for (usize jump = longest; jump >= min_jump_ + step;) {
        jump -= step;
        if (const f32 s = score(jump, step); s > best_score) {
            best_score = s;
            best = jump;
        }
    }
    const usize from = std::max(min_jump_, best - std::min(best, step - 1));
    const usize to = std::min(longest, best + step - 1);
    best_score = -2.0F;
    usize exact = best;
    for (usize jump = to + 1; jump-- > from;) {
        if (const f32 s = score(jump, 1); s > best_score) {
            best_score = s;
            exact = jump;
        }
    }
    return exact;
}

/// The two sounds are similar, so a linear crossfade keeps the level.
void StretchDelay::jump_to(u64 place) noexcept {
    constexpr u64 rest_per_frame = 3;
    const u64 length = place > read_ ? place - read_ : read_ - place;
    rest_ = static_cast<usize>(std::min<u64>(length, max_jump_) * rest_per_frame);
    fade_from_ = read_;
    fade_left_ = fade_frames_;
    read_ = place;
}

}  // namespace dc::dsp
