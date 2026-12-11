// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fx/effect.hpp>
#include <deckcast/fx/effects.hpp>

#include <algorithm>
#include <cmath>

namespace dc::fx {

/// Sets the sample rate. Values at or below 0 are ignored.
void BeatClock::set_sample_rate(double sample_rate) noexcept {
    if (sample_rate > 0.0) {
        sample_rate_ = sample_rate;
    }
}

/// Sets the tempo. Values outside 20 to 999 BPM are clamped.
void BeatClock::set_tempo(double bpm) noexcept {
    bpm_ = std::isfinite(bpm) ? std::clamp(bpm, 20.0, 999.0) : default_bpm;
}

/// Moves the beat position forward by a number of frames.
void BeatClock::advance(std::size_t frames) noexcept {
    beat_ += static_cast<double>(frames) * beats_per_frame();
}

/// Releases the effect.
Effect::~Effect() = default;

/// Gives the index of the parameter with an identifier, if the effect has it.
std::optional<std::size_t> Effect::find_param(std::string_view id) const noexcept {
    const auto list = params();
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

/// Gives the current value of a parameter. An index that is not valid gives 0.
float Effect::param(std::size_t index) const noexcept {
    return index < params().size() && index < max_params ? values_[index] : 0.0F;
}

/// Sets a parameter, with clamping and rounding, and applies it when the effect is prepared.
void Effect::set_param(std::size_t index, float value) noexcept {
    const auto list = params();
    if (index >= list.size() || index >= max_params || !std::isfinite(value)) {
        return;
    }
    const ParamInfo& info = list[index];
    float v = std::clamp(value, info.min, info.max);
    if (info.integer) {
        v = std::round(v);
    }
    values_[index] = v;
    if (prepared_) {
        on_param(index, v);
    }
}

/// Sets each parameter to its initial value.
void Effect::init_params() noexcept {
    const auto list = params();
    for (std::size_t i = 0; i < list.size() && i < max_params; ++i) {
        values_[i] = list[i].initial;
    }
}

/// Allocates the buffers of a subclass. The default does nothing.
Result<void> Effect::on_prepare(const ProcessSpec& /*spec*/) {
    return {};
}

/// Checks the settings, allocates the buffers, applies all parameters and clears the state.
Result<void> Effect::prepare(const ProcessSpec& spec) {
    if (!(spec.sample_rate >= 8000.0 && spec.sample_rate <= 384000.0)) {
        return fail(ErrorCode::invalid_argument, "The sample rate must be from 8000 to 384000 Hz.");
    }
    if (spec.max_frames == 0 || spec.max_frames > 65536) {
        return fail(ErrorCode::invalid_argument, "The block size must be from 1 to 65536 frames.");
    }
    if (spec.channels == 0 || spec.channels > max_channels) {
        return fail(ErrorCode::invalid_argument, "An effect processes 1 or 2 channels.");
    }
    prepared_ = false;
    spec_ = spec;
    clock_.set_sample_rate(spec.sample_rate);
    if (auto r = on_prepare(spec); !r.ok()) {
        return r;
    }
    prepared_ = true;
    for (std::size_t i = 0; i < params().size() && i < max_params; ++i) {
        on_param(i, values_[i]);
    }
    on_tempo();
    on_reset();
    return {};
}

/// Clears the state of the effect.
void Effect::reset() noexcept {
    if (prepared_) {
        on_reset();
    }
}

/// Sets the tempo for beat-synced parameters.
void Effect::set_tempo(double bpm) noexcept {
    clock_.set_tempo(bpm);
    if (prepared_) {
        on_tempo();
    }
}

/// Processes interleaved audio in place, when the effect is prepared for the channel count.
void Effect::process(std::span<float> interleaved, std::size_t channels) noexcept {
    if (!prepared_ || channels != spec_.channels) {
        return;
    }
    on_process(interleaved, channels);
    clock_.advance(interleaved.size() / channels);
}

/// Makes a new effect of a kind.
std::unique_ptr<Effect> make_effect(EffectKind kind) {
    switch (kind) {
        case EffectKind::filter: return std::make_unique<Filter>();
        case EffectKind::echo: return std::make_unique<Echo>();
        case EffectKind::reverb: return std::make_unique<Reverb>();
        case EffectKind::flanger: return std::make_unique<Flanger>();
        case EffectKind::phaser: return std::make_unique<Phaser>();
        case EffectKind::gate: return std::make_unique<Gate>();
        case EffectKind::bitcrusher: return std::make_unique<Bitcrusher>();
        case EffectKind::beat_roll: return std::make_unique<BeatRoll>();
    }
    return nullptr;
}

namespace {

/// The identifiers of the effect kinds, in enum order.
constexpr std::array<std::string_view, 8> kind_ids{"filter", "echo", "reverb",     "flanger",
                                                   "phaser", "gate", "bitcrusher", "beat_roll"};

}  // namespace

/// Gives the stable identifier of an effect kind.
std::string_view to_string(EffectKind kind) noexcept {
    const auto i = static_cast<std::size_t>(kind);
    return i < kind_ids.size() ? kind_ids[i] : std::string_view{};
}

/// Gives the effect kind with an identifier from to_string(), if there is one.
std::optional<EffectKind> parse_effect_kind(std::string_view id) noexcept {
    for (std::size_t i = 0; i < kind_ids.size(); ++i) {
        if (kind_ids[i] == id) {
            return static_cast<EffectKind>(i);
        }
    }
    return std::nullopt;
}

}  // namespace dc::fx
