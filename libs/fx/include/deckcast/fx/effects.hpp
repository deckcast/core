// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DJ effects: filter, echo, reverb, flanger, phaser, gate, bitcrusher and beat roll.
/// Each class gives its parameter indexes as an enum. See docs/modules/fx.md for the ranges.

#include <deckcast/fx/effect.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace dc::fx {

namespace detail {

/// Moves a value to a target with a one-pole curve, to prevent clicks.
class Smoother {
public:
    /// Sets the time constant in milliseconds at a sample rate.
    void configure(double sample_rate, double time_ms) noexcept;

    /// Sets a new target.
    void set_target(double target) noexcept { target_ = target; }

    /// Jumps to a value at once.
    void reset(double value) noexcept {
        value_ = value;
        target_ = value;
    }

    /// Moves one step and gives the new value.
    double next() noexcept;

    /// Gives the current value.
    [[nodiscard]] double value() const noexcept { return value_; }

    /// Gives the target.
    [[nodiscard]] double target() const noexcept { return target_; }

    /// Tells if the value has reached the target.
    [[nodiscard]] bool settled() const noexcept { return value_ == target_; }

private:
    double value_{0.0};
    double target_{0.0};
    double coeff_{1.0};
};

/// A topology-preserving state-variable filter for up to two channels. It stays stable when its
/// frequency changes on each sample.
class StateVariableFilter {
public:
    /// Sets the cutoff (Hz) and the damping k = 1/Q at a sample rate.
    void set(double sample_rate, double cutoff_hz, double k) noexcept;

    /// Filters one sample of a channel. It gives the low-pass output and sets high to the
    /// high-pass output.
    double tick(std::size_t channel, double in, double& high) noexcept;

    /// Clears the state.
    void reset() noexcept;

private:
    double a1_{0.0};
    double a2_{0.0};
    double a3_{0.0};
    double k_{1.0};
    std::array<double, 2> ic1_{};
    std::array<double, 2> ic2_{};
};

}  // namespace detail

/// A DJ filter with one knob. Negative positions make a low-pass filter, positive positions make a
/// high-pass filter, and the centre passes the audio with no change.
class Filter final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        position,   ///< -1 (low-pass, 50 Hz) to 1 (high-pass, 8 kHz). 0 is off.
        resonance,  ///< 0 (Q 0.5) to 1 (Q 10).
    };

    /// Makes a filter at the centre position.
    Filter();

    /// Gives EffectKind::filter.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::filter; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

private:
    /// Sets the smoothing for the sample rate.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Clears the filter.
    void on_reset() noexcept override;
    /// Filters one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;
    /// Calculates the coefficients for a position.
    void update(double pos) noexcept;

    detail::Smoother position_;
    detail::StateVariableFilter svf_;
    double k_{1.0};
    double last_pos_{2.0};
    double wet_{0.0};
    bool high_{false};
};

/// A tempo-synced echo (delay) with feedback, a tone filter in the feedback loop and a ping-pong
/// mode. The dry signal is kept; the echoes are added at the wet level. When the send is 0, the
/// echoes continue and decay, so the effect can "spill over" after a transition.
class Echo final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        beats,      ///< The delay time in beats, 1/16 to 4.
        feedback,   ///< 0 to 0.95.
        wet,        ///< The level of the echoes, 0 to 1.
        tone,       ///< -1 (dark) to 1 (thin). 0 is a flat loop.
        ping_pong,  ///< 1 sends the echoes from left to right and back.
        send,       ///< The input level into the delay, 0 to 1.
    };

    /// The longest delay, in seconds.
    static constexpr double max_delay_seconds = 8.0;

    /// Makes an echo of 3/4 beat.
    Echo();

    /// Gives EffectKind::echo.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::echo; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

private:
    /// Allocates the delay lines.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Recalculates the delay time.
    void on_tempo() noexcept override;
    /// Clears the delay lines.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;
    /// Sets the target delay from the beats and the tempo.
    void update_delay() noexcept;
    /// Calculates the loop filter coefficients from the tone.
    void update_tone() noexcept;
    /// Reads a delay line at a fractional delay.
    [[nodiscard]] double read(std::size_t channel, double delay) const noexcept;

    std::array<std::vector<float>, max_channels> lines_;
    std::size_t write_{0};
    detail::Smoother delay_;
    detail::Smoother wet_;
    detail::Smoother send_;
    double feedback_{0.5};
    double lp_coeff_{1.0};
    double hp_coeff_{0.0};
    std::array<double, max_channels> lp_state_{};
    std::array<double, max_channels> hp_state_{};
    bool ping_pong_{false};
};

/// A stereo room reverb, from the public-domain Freeverb design by Jezar at Dreampoint: eight
/// parallel comb filters and four series all-pass filters for each channel.
class Reverb final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        size,     ///< The room size, 0 to 1.
        damping,  ///< The loss of high frequencies, 0 to 1.
        width,    ///< The stereo width, 0 to 1.
        wet,      ///< The level of the reverb, 0 to 1.
        send,     ///< The input level into the reverb, 0 to 1.
    };

    /// Makes a medium room.
    Reverb();

    /// Gives EffectKind::reverb.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::reverb; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

private:
    /// One feedback comb filter with a damping filter.
    struct Comb {
        std::vector<float> buffer;
        std::size_t index{0};
        float store{0.0F};
    };
    /// One all-pass filter.
    struct AllPass {
        std::vector<float> buffer;
        std::size_t index{0};
    };

    /// Allocates the filters.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Clears the filters.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;
    /// Gives the reverb of one input sample for one channel.
    float tick(std::size_t channel, float in) noexcept;

    std::array<std::array<Comb, 8>, max_channels> combs_;
    std::array<std::array<AllPass, 4>, max_channels> allpasses_;
    detail::Smoother wet_;
    detail::Smoother send_;
    float feedback_{0.84F};
    float damp_{0.2F};
    float width_{1.0F};
};

/// A tempo-synced flanger: a short delay that a sine LFO moves, with feedback.
class Flanger final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        rate,      ///< The LFO period in beats, 1 to 32.
        depth,     ///< The sweep depth, 0 to 1.
        feedback,  ///< -0.95 to 0.95.
        mix,       ///< The wet proportion, 0 to 1.
    };

    /// Makes a flanger with an 8-beat sweep.
    Flanger();

    /// Gives EffectKind::flanger.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::flanger; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

private:
    /// Allocates the delay lines.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Clears the delay lines.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;

    std::array<std::vector<float>, max_channels> lines_;
    std::size_t write_{0};
    detail::Smoother depth_;
    detail::Smoother mix_;
    double feedback_{0.5};
};

/// A tempo-synced phaser: a chain of first-order all-pass filters that an LFO sweeps, with
/// feedback.
class Phaser final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        rate,      ///< The LFO period in beats, 1 to 32.
        depth,     ///< The sweep depth, 0 to 1.
        feedback,  ///< 0 to 0.9.
        stages,    ///< The number of all-pass stages: 2 to 12.
        mix,       ///< The wet proportion, 0 to 1.
    };

    /// The largest stage count.
    static constexpr std::size_t max_stages = 12;

    /// Makes a six-stage phaser with a 4-beat sweep.
    Phaser();

    /// Gives EffectKind::phaser.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::phaser; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

private:
    /// Sets the smoothing for the sample rate.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Clears the filters.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;

    std::array<std::array<double, max_stages>, max_channels> state_{};
    std::array<double, max_channels> last_{};
    detail::Smoother depth_;
    detail::Smoother mix_;
    double feedback_{0.5};
    std::size_t stages_{6};
};

/// A tempo-synced trance gate: it opens and closes the audio on a 16-step pattern.
class Gate final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        step,     ///< The step length in beats, 1/16 to 1.
        duty,     ///< The open part of each step, 0.05 to 1.
        depth,    ///< How much a closed step cuts the audio, 0 to 1.
        smooth,   ///< The edge time in milliseconds, 0.5 to 20.
        pattern,  ///< The 16 open (1) or closed (0) steps. Bit 0 is the first step.
    };

    /// Makes a gate of sixteenth notes with all steps open.
    Gate();

    /// Gives EffectKind::gate.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::gate; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

    /// Gives the gain that a beat position gets, with no smoothing. This shows the pattern.
    /// Call it after prepare(), which applies the parameters.
    [[nodiscard]] float gain_at(double beat) const noexcept;

private:
    /// Sets the smoothing for the sample rate.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Clears the smoothing.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;

    detail::Smoother gain_;
    double step_{0.25};
    double duty_{0.5};
    double depth_{1.0};
    unsigned pattern_{0xFFFFU};
};

/// A bitcrusher: it reduces the bit depth and holds samples to reduce the sample rate.
class Bitcrusher final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        bits,        ///< The bit depth, 1 to 24.
        downsample,  ///< Holds each sample for this many frames, 1 to 64.
        mix,         ///< The wet proportion, 0 to 1.
    };

    /// Makes an 8-bit crusher that holds each sample for 4 frames.
    Bitcrusher();

    /// Gives EffectKind::bitcrusher.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::bitcrusher; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

private:
    /// Sets the smoothing for the sample rate.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Clears the held samples.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;

    detail::Smoother mix_;
    std::array<float, max_channels> held_{};
    float levels_{128.0F};
    std::size_t hold_{4};
    std::size_t counter_{0};
};

/// A beat roll (loop roll): when active, it records the audio and repeats a slice of a number of
/// beats. A 2 ms crossfade at the loop point and a short ramp on start and stop prevent clicks.
/// Start it on a beat. The deck keeps its position, so the track continues when the roll stops.
class BeatRoll final : public Effect {
public:
    /// The parameter indexes.
    enum Param : std::size_t {
        beats,   ///< The slice length in beats, 1/32 to 4.
        active,  ///< 1 rolls, 0 plays the live audio.
    };

    /// The longest recording, in seconds. A slice that is longer is shortened.
    static constexpr double max_seconds = 8.0;

    /// Makes an inactive roll of 1/4 beat.
    BeatRoll();

    /// Gives EffectKind::beat_roll.
    [[nodiscard]] EffectKind kind() const noexcept override { return EffectKind::beat_roll; }

    /// Gives the parameter descriptions.
    [[nodiscard]] std::span<const ParamInfo> params() const noexcept override;

    /// Tells if the roll output is audible (active, or still fading out).
    [[nodiscard]] bool rolling() const noexcept { return rolling_; }

    /// Gives the slice length in frames that the roll uses now.
    [[nodiscard]] std::size_t slice_frames() const noexcept { return length_; }

private:
    /// Allocates the recording buffer.
    Result<void> on_prepare(const ProcessSpec& spec) override;
    /// Applies a parameter change.
    void on_param(std::size_t index, float value) noexcept override;
    /// Recalculates the slice length.
    void on_tempo() noexcept override;
    /// Stops the roll.
    void on_reset() noexcept override;
    /// Processes one block.
    void on_process(std::span<float> interleaved, std::size_t channels) noexcept override;
    /// Calculates the wanted slice length from the beats and the tempo.
    void update_length() noexcept;
    /// Starts to record and roll.
    void start() noexcept;

    std::array<std::vector<float>, max_channels> buffer_;
    std::size_t capacity_{0};
    std::size_t fade_{96};
    std::size_t length_{0};
    std::size_t pending_{0};
    std::size_t write_{0};
    std::size_t read_{0};
    detail::Smoother gain_;
    bool active_{false};
    bool rolling_{false};
};

}  // namespace dc::fx
