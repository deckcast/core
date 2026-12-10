// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// An effect unit: a chain of up to four effects for one deck or one bus, with a click-free on and
/// off switch for each effect, a dry/wet mix for the unit, and one beat clock for all effects.

#include <deckcast/base/result.hpp>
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
    static constexpr std::size_t max_slots = 4;

    /// The time of the on and off crossfade, in milliseconds.
    static constexpr double switch_ms = 10.0;

    /// Makes an empty unit with the mix at 1 (all wet).
    FxUnit() = default;

    /// Adds an effect at the end of the chain, switched off. When the unit is prepared, the effect
    /// is prepared too. It gives the slot index. It fails when the unit is full or the effect is
    /// null, or when prepare() of the effect fails.
    [[nodiscard]] Result<std::size_t> add(std::unique_ptr<Effect> effect);

    /// Allocates the buffers and prepares all effects. This is not real-time safe.
    [[nodiscard]] Result<void> prepare(const ProcessSpec& spec);

    /// Gives the number of effects.
    [[nodiscard]] std::size_t size() const noexcept { return count_; }

    /// Gives the effect in a slot, or null when the slot is empty.
    [[nodiscard]] Effect* effect(std::size_t slot) noexcept;

    /// Gives the effect in a slot, or null when the slot is empty.
    [[nodiscard]] const Effect* effect(std::size_t slot) const noexcept;

    /// Switches an effect on or off with a short crossfade. When an effect is fully off, its state
    /// is cleared, so it starts clean the next time.
    void set_enabled(std::size_t slot, bool on) noexcept;

    /// Tells if an effect is switched on.
    [[nodiscard]] bool enabled(std::size_t slot) const noexcept;

    /// Sets the dry/wet mix of the unit, 0 (dry) to 1 (wet). The change is smoothed.
    void set_mix(float mix) noexcept;

    /// Gives the target dry/wet mix of the unit.
    [[nodiscard]] float mix() const noexcept { return mix_target_; }

    /// Sets the tempo of all effects, in beats per minute.
    void set_tempo(double bpm) noexcept;

    /// Sets the beat position of the next frame for all effects.
    void sync_beat(double beat) noexcept;

    /// Clears the state of all effects.
    void reset() noexcept;

    /// Processes interleaved audio in place through the chain. Audio with a channel count that is
    /// not the prepared count is not changed.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

private:
    /// The state of one slot.
    struct Slot {
        std::unique_ptr<Effect> effect;
        double level{0.0};
        double target{0.0};
    };

    /// Processes one block of at most max_frames frames.
    void process_block(std::span<float> block, std::size_t channels) noexcept;

    std::array<Slot, max_slots> slots_;
    std::size_t count_{0};
    std::vector<float> unit_dry_;
    std::vector<float> slot_dry_;
    ProcessSpec spec_{};
    double step_{1.0};
    double bpm_{BeatClock::default_bpm};
    double mix_{1.0};
    float mix_target_{1.0F};
    bool prepared_{false};
};

}  // namespace dc::fx
