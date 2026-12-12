// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/unit.hpp>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <cmath>

namespace dc::fx {

namespace {

/// Moves a linear ramp one step toward its target.
f64 ramp(f64 value, f64 target, f64 step) noexcept {
    return value < target ? std::min(value + step, target) : std::max(value - step, target);
}

}  // namespace

/// Adds an effect at the end of the chain, switched off.
Result<usize> FxUnit::add(std::unique_ptr<Effect> effect) {
    if (!effect) {
        return fail(ErrorCode::invalid_argument, "The effect is null.");
    }
    if (count_ == max_slots) {
        return fail(ErrorCode::invalid_argument, "The effect unit is full.");
    }
    effect->set_tempo(bpm_);
    if (prepared_) {
        if (auto r = effect->prepare(spec_); !r.ok()) {
            return r.error();
        }
    }
    slots_[count_] = Slot{std::move(effect), 0.0, 0.0};
    return count_++;
}

/// Allocates the buffers and prepares all effects.
Result<void> FxUnit::prepare(const ProcessSpec& spec) {
    if (spec.channels == 0 || spec.channels > Effect::max_channels || spec.max_frames == 0 || spec.max_frames > 65536 ||
        !(spec.sample_rate >= 8000.0 && spec.sample_rate <= 384000.0)) {
        return fail(ErrorCode::invalid_argument, "The process settings are not valid for an effect unit.");
    }
    prepared_ = false;
    for (usize i = 0; i < count_; ++i) {
        if (auto r = slots_[i].effect->prepare(spec); !r.ok()) {
            return r;
        }
    }
    spec_ = spec;
    unit_dry_.assign(spec.max_frames * spec.channels, 0.0F);
    slot_dry_.assign(spec.max_frames * spec.channels, 0.0F);
    step_ = 1.0 / std::max(1.0, switch_ms * 0.001 * spec.sample_rate);
    mix_ = mix_target_;
    prepared_ = true;
    return {};
}

/// Gives the effect in a slot, or null when the slot is empty.
Effect* FxUnit::effect(usize slot) noexcept {
    return slot < count_ ? slots_[slot].effect.get() : nullptr;
}

/// Gives the effect in a slot, or null when the slot is empty.
const Effect* FxUnit::effect(usize slot) const noexcept {
    return slot < count_ ? slots_[slot].effect.get() : nullptr;
}

/// Switches an effect on or off with a short crossfade.
void FxUnit::set_enabled(usize slot, bool on) noexcept {
    if (slot < count_) {
        slots_[slot].target = on ? 1.0 : 0.0;
    }
}

/// Tells if an effect is switched on.
bool FxUnit::enabled(usize slot) const noexcept {
    return slot < count_ && slots_[slot].target > 0.0;
}

/// Sets the dry/wet mix of the unit.
void FxUnit::set_mix(f32 mix) noexcept {
    if (std::isfinite(mix)) {
        mix_target_ = std::clamp(mix, 0.0F, 1.0F);
    }
}

/// Sets the tempo of all effects.
void FxUnit::set_tempo(f64 bpm) noexcept {
    bpm_ = bpm;
    for (usize i = 0; i < count_; ++i) {
        slots_[i].effect->set_tempo(bpm);
    }
}

/// Sets the beat position of the next frame for all effects.
void FxUnit::sync_beat(f64 beat) noexcept {
    for (usize i = 0; i < count_; ++i) {
        slots_[i].effect->sync_beat(beat);
    }
}

/// Clears the state of all effects and ends all crossfades.
void FxUnit::reset() noexcept {
    for (usize i = 0; i < count_; ++i) {
        slots_[i].effect->reset();
        slots_[i].level = slots_[i].target;
    }
    mix_ = mix_target_;
}

/// Processes interleaved audio in place, in blocks of at most max_frames frames.
void FxUnit::process(std::span<f32> interleaved, usize channels) noexcept {
    if (!prepared_ || channels != spec_.channels) {
        return;
    }
    const usize block = spec_.max_frames * channels;
    for (usize start = 0; start < interleaved.size(); start += block) {
        const usize n = std::min(block, interleaved.size() - start);
        process_block(interleaved.subspan(start, n - n % channels), channels);
    }
}

/// Processes one block. A slot that is fully off only moves its beat clock. A slot in a crossfade
/// mixes its dry input and its output.
void FxUnit::process_block(std::span<f32> block, usize channels) noexcept {
    const usize frames = block.size() / channels;
    const bool unit_mix = mix_ < 1.0 || mix_target_ < 1.0F;
    if (unit_mix) {
        std::copy(block.begin(), block.end(), unit_dry_.begin());
    }
    for (usize i = 0; i < count_; ++i) {
        Slot& slot = slots_[i];
        if (slot.level == 0.0 && slot.target == 0.0) {
            slot.effect->skip(frames);
            continue;
        }
        if (slot.level == 1.0 && slot.target == 1.0) {
            slot.effect->process(block, channels);
            continue;
        }
        std::copy(block.begin(), block.end(), slot_dry_.begin());
        slot.effect->process(block, channels);
        for (usize f = 0; f < frames; ++f) {
            slot.level = ramp(slot.level, slot.target, step_);
            const auto g = static_cast<f32>(slot.level);
            for (usize c = 0; c < channels; ++c) {
                const usize k = f * channels + c;
                block[k] = slot_dry_[k] + g * (block[k] - slot_dry_[k]);
            }
        }
        if (slot.level == 0.0 && slot.target == 0.0) {
            slot.effect->reset();
        }
    }
    if (unit_mix) {
        const auto target = static_cast<f64>(mix_target_);
        for (usize f = 0; f < frames; ++f) {
            mix_ = ramp(mix_, target, step_);
            const auto g = static_cast<f32>(mix_);
            for (usize c = 0; c < channels; ++c) {
                const usize k = f * channels + c;
                block[k] = unit_dry_[k] + g * (block[k] - unit_dry_[k]);
            }
        }
    }
}

}  // namespace dc::fx
