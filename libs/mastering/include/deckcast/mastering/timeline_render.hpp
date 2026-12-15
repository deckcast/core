// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The audio of a disc timeline: a render plan from the timeline and the audio of its media, a
/// renderer that mixes the events with their fades, crossfades, envelopes and effects, a player with
/// a shuttle (-2 to +2 times, reverse too), and the clip check before the export.
///
/// The output is 44.1 kHz stereo float. Make the plan on a worker thread: it allocates. The renderer
/// and the player do not allocate after they are made, so the audio thread can use them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dsp/biquad.hpp>
#include <deckcast/formats/pcm.hpp>
#include <deckcast/fx/effect.hpp>
#include <deckcast/mastering/timeline.hpp>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace dc::mastering {

/// The audio of the media files, by media identifier: 44.1 kHz, 1 or 2 channels.
using MediaAudio = std::map<u64, std::shared_ptr<const formats::PcmAudio>>;

/// The fixed settings of the "eq3" event effect: a low shelf, a peaking band and a high shelf.
inline constexpr f64 eq3_low_hz = 200.0;

/// The centre of the middle band of "eq3".
inline constexpr f64 eq3_mid_hz = 1000.0;

/// The corner of the high shelf of "eq3".
inline constexpr f64 eq3_high_hz = 5000.0;

/// One event, ready to render. All positions are in samples.
struct RenderEvent {
    u64 id{0};                                       ///< The event identifier.
    s64 start{0};                                    ///< The first sample on the timeline.
    s64 end{0};                                      ///< The first sample after the event.
    s64 offset{0};                                   ///< The first sample of the media.
    std::shared_ptr<const formats::PcmAudio> audio;  ///< The media audio.
    f32 gain{1.0F};                                  ///< The linear gain, 0 when muted.
    FadeShape fade_in_shape{FadeShape::linear};      ///< The curve of the fade-in.
    s64 fade_in{0};                                  ///< The fade-in, crossfade included.
    FadeShape fade_out_shape{FadeShape::linear};     ///< The curve of the fade-out.
    s64 fade_out{0};                                 ///< The fade-out, crossfade included.
    std::vector<EnvelopePoint> volume;               ///< The volume envelope, offsets in samples.
    std::vector<EnvelopePoint> pan;                  ///< The pan envelope, offsets in samples.
    std::vector<EventEffect> effects;                ///< The effects that are not bypassed.
};

/// An immutable copy of a timeline for the renderer: the events in start order with their audio, and
/// the crossfades. Where an event on one layer starts inside an event on the other layer and ends
/// after it, the earlier event fades out and the later event fades in over the overlap, each with its
/// own fade shape. A fade that is longer than the overlap stays.
class RenderPlan {
public:
    /// Makes a plan. It fails with not_found when the audio of a media file is missing, with
    /// invalid_argument when an audio is not 44.1 kHz mono or stereo, or when an effect is not known.
    [[nodiscard]] static Result<std::shared_ptr<const RenderPlan>> make(const TimelineState& state,
                                                                        const MediaAudio& media);

    /// Gives the events, by start.
    [[nodiscard]] const std::vector<RenderEvent>& events() const noexcept { return events_; }

    /// Gives the first sample after the last event.
    [[nodiscard]] s64 end() const noexcept { return end_; }

    /// Gives the longest event, in samples.
    [[nodiscard]] s64 longest_event() const noexcept { return longest_; }

    /// Gives the number of effects of all events.
    [[nodiscard]] usize effect_count() const noexcept { return effect_count_; }

private:
    std::vector<RenderEvent> events_;  ///< The events.
    s64 end_{0};                       ///< The end.
    s64 longest_{0};                   ///< The longest event.
    usize effect_count_{0};            ///< The effects.
};

/// Mixes a plan from a position, block after block. The effects of an event keep their state while
/// the renderer plays on; a seek clears them. The tail of an effect (an echo, a reverb) stops at the
/// end of its event.
class Renderer {
public:
    /// The frames that the renderer processes in one step.
    static constexpr usize block_frames = 1024;

    /// Makes a renderer for a plan: it makes and prepares the effects. This allocates. It fails when
    /// an effect does not prepare.
    [[nodiscard]] static Result<std::unique_ptr<Renderer>> make(std::shared_ptr<const RenderPlan> plan);

    /// Gives the plan.
    [[nodiscard]] const RenderPlan& plan() const noexcept { return *plan_; }

    /// Gives the next sample to render.
    [[nodiscard]] s64 position() const noexcept { return position_; }

    /// Sets the next sample to render and clears the state of the effects. A negative position gives silence
    /// until 0.
    void seek(s64 sample) noexcept;

    /// Renders interleaved stereo from the position and moves the position on. Any size is permitted;
    /// an odd last value is set to 0. It does not allocate.
    void render(std::span<f32> stereo) noexcept;

    /// Releases the effects.
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

private:
    /// The state of the effects of one event.
    struct EventFx {
        std::vector<std::unique_ptr<fx::Effect>> effects;  ///< The dc_fx effects, in order. Null for "eq3".
        std::vector<std::array<dsp::Biquad, 3>> eq;        ///< The filters of each "eq3" effect.
    };

    /// Makes an empty renderer.
    Renderer() = default;

    /// Renders one block of at most block_frames frames.
    void render_block(std::span<f32> stereo) noexcept;

    std::shared_ptr<const RenderPlan> plan_;  ///< The plan.
    std::vector<EventFx> fx_;                 ///< The effect state, by event index.
    std::vector<f32> scratch_;                ///< One block of the audio of one event.
    s64 position_{0};                         ///< The next sample.
};

/// Plays a plan with a shuttle: the rate is from -2 to +2. 1 is normal play, 0 is stopped, a negative
/// rate plays backwards. A rate other than 1 resamples with linear interpolation. Reverse play clears
/// the effects for each block. It does not allocate after make().
class TimelinePlayer {
public:
    /// The lowest rate.
    static constexpr f64 min_rate = -2.0;

    /// The highest rate.
    static constexpr f64 max_rate = 2.0;

    /// Makes a player for a plan. This allocates.
    [[nodiscard]] static Result<std::unique_ptr<TimelinePlayer>> make(std::shared_ptr<const RenderPlan> plan);

    /// Sets the play position, in samples.
    void seek(f64 sample) noexcept;

    /// Gives the play position, in samples.
    [[nodiscard]] f64 position() const noexcept { return position_; }

    /// Sets the rate. It is clamped to min_rate and max_rate.
    void set_rate(f64 rate) noexcept;

    /// Gives the rate.
    [[nodiscard]] f64 rate() const noexcept { return rate_; }

    /// Fills interleaved stereo at the rate and moves the position. Rate 0 gives silence.
    void process(std::span<f32> stereo) noexcept;

private:
    /// Makes an empty player.
    TimelinePlayer() = default;

    /// Renders the window of source samples that starts at a sample.
    void fill_window(s64 start) noexcept;

    /// Gives one frame of the source (left, right), from the window.
    std::pair<f32, f32> frame_at(s64 sample) noexcept;

    std::unique_ptr<Renderer> renderer_;  ///< The renderer.
    std::vector<f32> window_;             ///< Rendered source frames, stereo.
    s64 window_start_{0};                 ///< The first sample of the window.
    s64 window_frames_{0};                ///< The valid frames of the window. 0: empty.
    f64 position_{0.0};                   ///< The play position.
    f64 rate_{1.0};                       ///< The rate.
};

/// The result of the clip check.
struct ClipCheck {
    std::vector<s64> positions;  ///< The first sample of each clip, up to max_positions, in order.
    s64 clips{0};                ///< The count of clips (runs of full-scale samples).
    f32 peak{0.0F};              ///< The highest absolute sample value.
};

/// The settings of the clip check.
struct ClipCheckOptions {
    s64 from{0};               ///< The first sample to check.
    s64 to{-1};                ///< The first sample after the check. -1: the end of the plan.
    usize run{3};              ///< A clip is this many full-scale samples in a row in one channel.
    usize max_positions{100};  ///< The most positions to keep.
};

/// Renders a plan and finds clips: runs of samples at or above 16-bit full scale (32767/32768), as
/// "Possible digital clipping" of the reference design. The progress gives 0 to 1; false cancels with
/// ErrorCode::conflict.
[[nodiscard]] Result<ClipCheck> check_clips(std::shared_ptr<const RenderPlan> plan,
                                            const ClipCheckOptions& options = {},
                                            const std::function<bool(f64)>& progress = {});

/// Renders a part of a plan to stereo audio in memory: from `from` to `to` (samples). The effects run
/// from the start of the part.
[[nodiscard]] Result<formats::PcmAudio> render_range(std::shared_ptr<const RenderPlan> plan, s64 from, s64 to,
                                                     const std::function<bool(f64)>& progress = {});

}  // namespace dc::mastering
