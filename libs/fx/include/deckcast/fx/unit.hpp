// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An effect unit: a chain of up to four effects for one deck or one bus, with a click-free on and
/// off switch for each effect, a dry/wet mix for the unit, and one beat clock for all effects.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fx/effect.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace dc::fx {

/// A chain of effects. add() and prepare() allocate. All other functions are real-time safe and
/// must be called from the audio thread only.
class FxUnit {
public:
    /// The largest number of effects in one unit.
    static constexpr usize max_slots = 4;

    /// The time of the on and off crossfade, in milliseconds.
    static constexpr f64 switch_ms = 10.0;

    /// Makes an empty unit with the mix at 1 (all wet).
    FxUnit() = default;

    /// Adds an effect at the end of the chain, switched off. When the unit is prepared, the effect
    /// is prepared too. It gives the slot index. It fails when the unit is full or the effect is
    /// null, or when prepare() of the effect fails.
    [[nodiscard]] Result<usize> add(std::unique_ptr<Effect> effect);

    /// Allocates the buffers and prepares all effects. This is not real-time safe.
    [[nodiscard]] Result<void> prepare(const ProcessSpec& spec);

    /// Gives the number of effects.
    [[nodiscard]] usize size() const noexcept { return count_; }

    /// Gives the effect in a slot, or null when the slot is empty.
    [[nodiscard]] Effect* effect(usize slot) noexcept;

    /// Gives the effect in a slot, or null when the slot is empty.
    [[nodiscard]] const Effect* effect(usize slot) const noexcept;

    /// Switches an effect on or off with a short crossfade. When an effect is fully off, its state
    /// is cleared, so it starts clean the next time.
    void set_enabled(usize slot, bool on) noexcept;

    /// Tells if an effect is switched on.
    [[nodiscard]] bool enabled(usize slot) const noexcept;

    /// Sets the dry/wet mix of the unit, 0 (dry) to 1 (wet). The change is smoothed.
    void set_mix(f32 mix) noexcept;

    /// Gives the target dry/wet mix of the unit.
    [[nodiscard]] f32 mix() const noexcept { return mix_target_; }

    /// Sets the tempo of all effects, in beats per minute.
    void set_tempo(f64 bpm) noexcept;

    /// Sets the beat position of the next frame for all effects.
    void sync_beat(f64 beat) noexcept;

    /// Clears the state of all effects.
    void reset() noexcept;

    /// Processes interleaved audio in place through the chain. Audio with a channel count that is
    /// not the prepared count is not changed.
    void process(std::span<f32> interleaved, usize channels) noexcept;

private:
    /// The state of one slot.
    struct Slot {
        std::unique_ptr<Effect> effect;
        f64 level{0.0};
        f64 target{0.0};
    };

    /// Processes one block of at most max_frames frames.
    void process_block(std::span<f32> block, usize channels) noexcept;

    std::array<Slot, max_slots> slots_;
    usize count_{0};
    std::vector<f32> unit_dry_;
    std::vector<f32> slot_dry_;
    ProcessSpec spec_{};
    f64 step_{1.0};
    f64 bpm_{BeatClock::default_bpm};
    f64 mix_{1.0};
    f32 mix_target_{1.0F};
    bool prepared_{false};
};

}  // namespace dc::fx
