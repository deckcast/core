// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dsp/loudness.hpp>

#include <ebur128.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

namespace dc::dsp {

namespace {

/// Gives the libebur128 channel value of a channel role.
int ebur128_channel_of(LoudnessChannel role) noexcept {
    switch (role) {
        case LoudnessChannel::unused: return EBUR128_UNUSED;
        case LoudnessChannel::left: return EBUR128_LEFT;
        case LoudnessChannel::right: return EBUR128_RIGHT;
        case LoudnessChannel::center: return EBUR128_CENTER;
        case LoudnessChannel::left_surround: return EBUR128_LEFT_SURROUND;
        case LoudnessChannel::right_surround: return EBUR128_RIGHT_SURROUND;
        case LoudnessChannel::dual_mono: return EBUR128_DUAL_MONO;
    }
    return EBUR128_UNUSED;
}

/// Gives the default layout for a channel count. See LoudnessOptions::layout.
std::vector<LoudnessChannel> default_layout(std::size_t channels, bool mono_twice) {
    using enum LoudnessChannel;
    if (channels == 1) {
        return {mono_twice ? dual_mono : left};
    }
    if (channels == 6) {
        return {left, right, center, unused, left_surround, right_surround};
    }
    static constexpr LoudnessChannel first_five[] = {left, right, center, left_surround, right_surround};
    std::vector<LoudnessChannel> layout(channels, unused);
    for (std::size_t i = 0; i < channels && i < 5; ++i) {
        layout[i] = first_five[i];
    }
    return layout;
}

/// Gives a libebur128 loudness value, or silence_lufs when the call fails.
template <typename Fn>
double loudness_or_silence(Fn&& fn) noexcept {
    double out = silence_lufs;
    if (fn(&out) != EBUR128_SUCCESS) {
        return silence_lufs;
    }
    return out;
}

}  // namespace

/// The state of a meter: the libebur128 state and the values for other threads.
struct LoudnessMeter::State {
    ebur128_state* st{nullptr};
    double sample_rate{0.0};
    std::size_t channels{0};
    int mode{0};
    std::vector<LoudnessChannel> layout;
    std::uint64_t frames{0};
    std::uint64_t frames_since_publish{0};
    std::uint64_t publish_interval{0};
    bool publish{true};
    std::atomic<float> momentary{static_cast<float>(silence_lufs)};
    std::atomic<float> short_term{static_cast<float>(silence_lufs)};
    std::atomic<float> integrated{static_cast<float>(silence_lufs)};
    std::atomic<float> peak{0.0F};

    /// Releases the libebur128 state.
    ~State() {
        if (st != nullptr) {
            ebur128_destroy(&st);
        }
    }

    /// Makes a new libebur128 state with the settings of this state. It gives false when no memory is available.
    bool open() {
        ebur128_state* fresh =
            ebur128_init(static_cast<unsigned int>(channels), static_cast<unsigned long>(sample_rate), mode);
        if (fresh == nullptr) {
            return false;
        }
        for (std::size_t i = 0; i < layout.size(); ++i) {
            ebur128_set_channel(fresh, static_cast<unsigned int>(i), ebur128_channel_of(layout[i]));
        }
        if (st != nullptr) {
            ebur128_destroy(&st);
        }
        st = fresh;
        frames = 0;
        frames_since_publish = 0;
        momentary.store(static_cast<float>(silence_lufs), std::memory_order_relaxed);
        short_term.store(static_cast<float>(silence_lufs), std::memory_order_relaxed);
        integrated.store(static_cast<float>(silence_lufs), std::memory_order_relaxed);
        peak.store(0.0F, std::memory_order_relaxed);
        return true;
    }

    /// Gives the largest peak of all channels, with the true peak when the mode has it.
    [[nodiscard]] double max_peak() const noexcept {
        const bool true_peak = (mode & EBUR128_MODE_TRUE_PEAK) == EBUR128_MODE_TRUE_PEAK;
        double result = 0.0;
        for (std::size_t ch = 0; ch < channels; ++ch) {
            double value = 0.0;
            const auto index = static_cast<unsigned int>(ch);
            const int rc = true_peak ? ebur128_true_peak(st, index, &value) : ebur128_sample_peak(st, index, &value);
            if (rc == EBUR128_SUCCESS) {
                result = std::max(result, value);
            }
        }
        return result;
    }
};

/// Makes a meter, or gives invalid_argument for settings that are not valid.
Result<LoudnessMeter> LoudnessMeter::create(double sample_rate, std::size_t channels, const LoudnessOptions& options) {
    if (!(sample_rate >= 8000.0 && sample_rate <= 768000.0) || std::floor(sample_rate) != sample_rate) {
        return fail(ErrorCode::invalid_argument, "The sample rate must be a whole number from 8000 to 768000 Hz.");
    }
    if (channels == 0 || channels > 64) {
        return fail(ErrorCode::invalid_argument, "The channel count must be from 1 to 64.");
    }
    if (!options.layout.empty() && options.layout.size() != channels) {
        return fail(ErrorCode::invalid_argument, "The layout must have one role for each channel.");
    }
    auto state = std::make_unique<State>();
    state->sample_rate = sample_rate;
    state->channels = channels;
    state->mode = EBUR128_MODE_M | EBUR128_MODE_S | EBUR128_MODE_I | EBUR128_MODE_LRA | EBUR128_MODE_SAMPLE_PEAK |
                  EBUR128_MODE_HISTOGRAM;
    if (options.true_peak) {
        state->mode |= EBUR128_MODE_TRUE_PEAK;
    }
    state->layout = options.layout.empty() ? default_layout(channels, options.dual_mono) : options.layout;
    state->publish_interval = static_cast<std::uint64_t>(sample_rate) / 10U;
    state->publish = options.publish_readings;
    if (!state->open()) {
        return fail(ErrorCode::internal, "libebur128 could not make a meter.");
    }
    return LoudnessMeter(std::move(state));
}

/// Makes a meter from its state.
LoudnessMeter::LoudnessMeter(std::unique_ptr<State> state) noexcept : s_(std::move(state)) {}

/// Releases the meter.
LoudnessMeter::~LoudnessMeter() = default;

/// Moves a meter.
LoudnessMeter::LoudnessMeter(LoudnessMeter&& other) noexcept = default;

/// Moves a meter into this one.
LoudnessMeter& LoudnessMeter::operator=(LoudnessMeter&& other) noexcept = default;

/// Measures interleaved audio and publishes new readings each 100 ms of audio.
void LoudnessMeter::process(std::span<const float> interleaved) noexcept {
    State& s = *s_;
    std::size_t frames = interleaved.size() / s.channels;
    const float* data = interleaved.data();
    if (!s.publish) {
        ebur128_add_frames_float(s.st, data, frames);
        s.frames += frames;
        return;
    }
    // Feed the audio in parts that end at each publish point, so the readings are exactly 100 ms apart.
    while (frames > 0) {
        const auto until_publish = static_cast<std::size_t>(s.publish_interval - s.frames_since_publish);
        const std::size_t part = std::min(frames, until_publish);
        ebur128_add_frames_float(s.st, data, part);
        data += part * s.channels;
        frames -= part;
        s.frames += part;
        s.frames_since_publish += part;
        if (s.frames_since_publish == s.publish_interval) {
            s.frames_since_publish = 0;
            s.momentary.store(static_cast<float>(momentary_lufs()), std::memory_order_relaxed);
            s.short_term.store(static_cast<float>(short_term_lufs()), std::memory_order_relaxed);
            s.integrated.store(static_cast<float>(integrated_lufs()), std::memory_order_relaxed);
            s.peak.store(static_cast<float>(s.max_peak()), std::memory_order_relaxed);
        }
    }
}

/// Gives the loudness of the last 400 ms.
double LoudnessMeter::momentary_lufs() const noexcept {
    return loudness_or_silence([this](double* out) { return ebur128_loudness_momentary(s_->st, out); });
}

/// Gives the loudness of the last 3 s.
double LoudnessMeter::short_term_lufs() const noexcept {
    return loudness_or_silence([this](double* out) { return ebur128_loudness_shortterm(s_->st, out); });
}

/// Gives the gated loudness of all audio.
double LoudnessMeter::integrated_lufs() const noexcept {
    return loudness_or_silence([this](double* out) { return ebur128_loudness_global(s_->st, out); });
}

/// Gives the loudness range.
double LoudnessMeter::loudness_range_lu() const noexcept {
    double out = 0.0;
    if (ebur128_loudness_range(s_->st, &out) != EBUR128_SUCCESS || !std::isfinite(out)) {
        return 0.0;
    }
    return out;
}

/// Gives the largest sample peak of all channels.
double LoudnessMeter::sample_peak() const noexcept {
    double result = 0.0;
    for (std::size_t ch = 0; ch < s_->channels; ++ch) {
        double value = 0.0;
        if (ebur128_sample_peak(s_->st, static_cast<unsigned int>(ch), &value) == EBUR128_SUCCESS) {
            result = std::max(result, value);
        }
    }
    return result;
}

/// Gives the largest true peak of all channels, or the sample peak without true peak.
double LoudnessMeter::true_peak() const noexcept {
    return s_->max_peak();
}

/// Gives the published values.
LoudnessReading LoudnessMeter::reading() const noexcept {
    LoudnessReading r;
    r.momentary_lufs = s_->momentary.load(std::memory_order_relaxed);
    r.short_term_lufs = s_->short_term.load(std::memory_order_relaxed);
    r.integrated_lufs = s_->integrated.load(std::memory_order_relaxed);
    r.true_peak = s_->peak.load(std::memory_order_relaxed);
    return r;
}

/// Gives the measured frame count.
std::uint64_t LoudnessMeter::frames() const noexcept {
    return s_->frames;
}

/// Gives the sample rate.
double LoudnessMeter::sample_rate() const noexcept {
    return s_->sample_rate;
}

/// Gives the channel count.
std::size_t LoudnessMeter::channels() const noexcept {
    return s_->channels;
}

/// Tells if the meter measures the true peak.
bool LoudnessMeter::measures_true_peak() const noexcept {
    return (s_->mode & EBUR128_MODE_TRUE_PEAK) == EBUR128_MODE_TRUE_PEAK;
}

/// Starts the measurement again with a new libebur128 state.
Result<void> LoudnessMeter::reset() {
    if (!s_->open()) {
        return fail(ErrorCode::internal, "libebur128 could not make a meter.");
    }
    return {};
}

/// Gives the gated loudness of several meters together.
Result<double> LoudnessMeter::integrated_lufs(std::span<const LoudnessMeter* const> meters) {
    if (meters.empty()) {
        return silence_lufs;
    }
    std::vector<ebur128_state*> states;
    states.reserve(meters.size());
    for (const LoudnessMeter* m : meters) {
        if (m == nullptr || !m->s_) {
            return fail(ErrorCode::invalid_argument, "A meter in the list is null.");
        }
        if (m->s_->mode != meters.front()->s_->mode) {
            return fail(ErrorCode::invalid_argument, "All meters must use the same options.");
        }
        states.push_back(m->s_->st);
    }
    double out = silence_lufs;
    if (ebur128_loudness_global_multiple(states.data(), states.size(), &out) != EBUR128_SUCCESS) {
        return fail(ErrorCode::internal, "libebur128 could not calculate the loudness.");
    }
    return out;
}

}  // namespace dc::dsp
