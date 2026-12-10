// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base of all DJ effects: the process settings, the parameter list, the beat clock and the
/// Effect interface. prepare() allocates. All other functions are real-time safe.

#include <deckcast/base/result.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace dc::fx {

/// The settings that an effect gets before real-time use.
struct ProcessSpec {
    double sample_rate{48000.0};   ///< The sample rate in Hz. It must be from 8000 to 384000.
    std::size_t max_frames{1024};  ///< The largest block, in frames, that one process call gets.
    std::size_t channels{2};       ///< The channel count: 1 (mono) or 2 (stereo).
};

/// The unit of a parameter value, for display.
enum class ParamUnit {
    none,     ///< A number with no unit, from min to max.
    ratio,    ///< A proportion, usually from 0 to 1 (or -1 to 1).
    beats,    ///< A length in beats. 0.25 is a sixteenth note in 4/4.
    ms,       ///< A time in milliseconds.
    bits,     ///< A bit depth.
    toggle,   ///< 0 is off and 1 is on.
    pattern,  ///< A 16-step bit pattern. Bit 0 is the first step.
};

/// The description of one effect parameter.
struct ParamInfo {
    std::string_view id;              ///< A stable identifier for presets and mappings, for example "feedback".
    std::string_view name;            ///< The English name for people.
    float min{0.0F};                  ///< The smallest value.
    float max{1.0F};                  ///< The largest value.
    float initial{0.0F};              ///< The value of a new effect.
    ParamUnit unit{ParamUnit::none};  ///< The unit of the value.
    bool integer{false};              ///< True when only whole numbers are valid. Other values are rounded.
};

/// Follows the tempo and the beat position, so that effects can lock to the beat grid.
class BeatClock {
public:
    /// The tempo of a new clock, in beats per minute.
    static constexpr double default_bpm = 120.0;

    /// Sets the sample rate. Values at or below 0 are ignored.
    void set_sample_rate(double sample_rate) noexcept;

    /// Sets the tempo. Values outside 20 to 999 BPM are clamped.
    void set_tempo(double bpm) noexcept;

    /// Sets the beat position of the next frame, for example from the beat grid of the deck.
    void sync(double beat) noexcept { beat_ = beat; }

    /// Moves the beat position forward by a number of frames.
    void advance(std::size_t frames) noexcept;

    /// Gives the tempo in beats per minute.
    [[nodiscard]] double bpm() const noexcept { return bpm_; }

    /// Gives the beat position of the next frame.
    [[nodiscard]] double beat() const noexcept { return beat_; }

    /// Gives the number of beats in one frame.
    [[nodiscard]] double beats_per_frame() const noexcept { return bpm_ / 60.0 / sample_rate_; }

    /// Gives the number of frames in a number of beats.
    [[nodiscard]] double frames_for(double beats) const noexcept { return beats * 60.0 / bpm_ * sample_rate_; }

private:
    double sample_rate_{48000.0};
    double bpm_{default_bpm};
    double beat_{0.0};
};

/// The kinds of effect that make_effect() can make.
enum class EffectKind { filter, echo, reverb, flanger, phaser, gate, bitcrusher, beat_roll };

/// The base of all effects. An effect processes interleaved audio in place.
///
/// Call prepare() once before real-time use. Then call set_param(), set_tempo(), sync_beat(),
/// reset() and process() from the audio thread only. They do not allocate, lock or do I/O.
class Effect {
public:
    /// The largest channel count that an effect can process.
    static constexpr std::size_t max_channels = 2;

    /// The largest parameter count of one effect.
    static constexpr std::size_t max_params = 8;

    /// Releases the effect.
    virtual ~Effect();

    Effect(const Effect&) = delete;
    Effect& operator=(const Effect&) = delete;

    /// Gives the kind of the effect.
    [[nodiscard]] virtual EffectKind kind() const noexcept = 0;

    /// Gives the descriptions of the parameters, in index order.
    [[nodiscard]] virtual std::span<const ParamInfo> params() const noexcept = 0;

    /// Gives the index of the parameter with an identifier, if the effect has it.
    [[nodiscard]] std::optional<std::size_t> find_param(std::string_view id) const noexcept;

    /// Gives the current value of a parameter. An index that is not valid gives 0.
    [[nodiscard]] float param(std::size_t index) const noexcept;

    /// Sets a parameter. The value is clamped to the range of the parameter, and rounded when the
    /// parameter is an integer. An index that is not valid is ignored. Changes are smoothed.
    void set_param(std::size_t index, float value) noexcept;

    /// Allocates the buffers for the settings and clears the state. This is not real-time safe.
    /// It fails when the sample rate, the block size or the channel count is not valid.
    [[nodiscard]] Result<void> prepare(const ProcessSpec& spec);

    /// Tells if prepare() succeeded.
    [[nodiscard]] bool prepared() const noexcept { return prepared_; }

    /// Gives the settings from prepare().
    [[nodiscard]] const ProcessSpec& spec() const noexcept { return spec_; }

    /// Clears the state (delay lines, filter memory), for example after a seek.
    void reset() noexcept;

    /// Sets the tempo for beat-synced parameters, in beats per minute.
    void set_tempo(double bpm) noexcept;

    /// Sets the beat position of the next frame, so that the effect locks to the beat grid.
    void sync_beat(double beat) noexcept { clock_.sync(beat); }

    /// Gives the beat clock of the effect.
    [[nodiscard]] const BeatClock& clock() const noexcept { return clock_; }

    /// Processes interleaved audio in place. Audio with a channel count that is not the prepared
    /// count, or audio before prepare(), is not changed. Blocks of any size are permitted.
    void process(std::span<float> interleaved, std::size_t channels) noexcept;

    /// Moves the beat clock forward without processing, when the effect is bypassed.
    void skip(std::size_t frames) noexcept { clock_.advance(frames); }

protected:
    /// Makes an effect with the initial values of its parameters. Subclasses call init_params().
    Effect() = default;

    /// Sets each parameter to its initial value. Call this in the constructor of a subclass.
    void init_params() noexcept;

    /// Allocates the buffers of a subclass. The default does nothing.
    [[nodiscard]] virtual Result<void> on_prepare(const ProcessSpec& spec);

    /// Applies a parameter change. Called only after prepare().
    virtual void on_param(std::size_t index, float value) noexcept = 0;

    /// Applies a tempo change. The default does nothing.
    virtual void on_tempo() noexcept {}

    /// Clears the state of a subclass.
    virtual void on_reset() noexcept = 0;

    /// Processes one block. The channel count is the prepared count.
    virtual void on_process(std::span<float> interleaved, std::size_t channels) noexcept = 0;

private:
    std::array<float, max_params> values_{};
    ProcessSpec spec_{};
    BeatClock clock_{};
    bool prepared_{false};
};

/// Makes a new effect of a kind, with the initial values of its parameters. This allocates.
[[nodiscard]] std::unique_ptr<Effect> make_effect(EffectKind kind);

/// Gives the stable identifier of an effect kind, for example "beat_roll".
[[nodiscard]] std::string_view to_string(EffectKind kind) noexcept;

/// Gives the effect kind with an identifier from to_string(), if there is one.
[[nodiscard]] std::optional<EffectKind> parse_effect_kind(std::string_view id) noexcept;

}  // namespace dc::fx
