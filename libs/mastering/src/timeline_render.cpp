// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/mastering/timeline_render.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace dc::mastering {

namespace {

/// The source frames of the window of the player.
constexpr s64 player_window = 4096;

/// The lowest gain of the "eq3" bands, in dB.
constexpr f32 eq3_min_db = -24.0F;

/// The highest gain of the "eq3" bands, in dB.
constexpr f32 eq3_max_db = 12.0F;

/// The 16-bit full scale as a float: 32767/32768.
constexpr f32 full_scale = 32767.0F / 32768.0F;

/// Converts dB to a linear gain. silence_db and lower give 0.
f32 db_to_gain(f64 db) noexcept {
    if (db <= silence_db) {
        return 0.0F;
    }
    return static_cast<f32>(std::pow(10.0, db / 20.0));
}

/// Gives the value of an envelope at an offset. The cursor holds the index of the last point at or
/// before the offset from the previous call, so a forward walk costs O(1) for each sample.
f64 envelope_value(const std::vector<EnvelopePoint>& points, s64 t, usize& cursor) noexcept {
    if (cursor >= points.size() || points[cursor].offset > t) {
        cursor = 0;
    }
    while (cursor + 1 < points.size() && points[cursor + 1].offset <= t) {
        ++cursor;
    }
    const auto& a = points[cursor];
    if (t <= a.offset || cursor + 1 >= points.size()) {
        return a.value;
    }
    const auto& b = points[cursor + 1];
    const f64 x = static_cast<f64>(t - a.offset) / static_cast<f64>(b.offset - a.offset);
    return a.value + (b.value - a.value) * x;
}

/// Gives the gain values of "eq3" from the parameters of an effect: low, mid and high in dB.
std::array<f32, 3> eq3_gains(const EventEffect& e) noexcept {
    std::array<f32, 3> g{0.0F, 0.0F, 0.0F};
    for (const auto& [id, value] : e.params) {
        const f32 v = std::clamp(value, eq3_min_db, eq3_max_db);
        if (id == "low") {
            g[0] = v;
        } else if (id == "mid") {
            g[1] = v;
        } else if (id == "high") {
            g[2] = v;
        }
    }
    return g;
}

/// Makes and prepares a dc_fx effect with the parameters of an event effect. It fails for an unknown
/// kind or parameter.
Result<std::unique_ptr<fx::Effect>> make_fx(const EventEffect& e) {
    const auto kind = fx::parse_effect_kind(e.kind);
    if (!kind) {
        return fail(ErrorCode::invalid_argument, "The effect \"" + e.kind + "\" is not known.");
    }
    auto effect = fx::make_effect(*kind);
    if (!effect) {
        return fail(ErrorCode::internal, "The effect \"" + e.kind + "\" could not be made.");
    }
    if (auto r = effect->prepare(fx::ProcessSpec{static_cast<f64>(samples_per_second), Renderer::block_frames, 2});
        !r.ok()) {
        return r.error();
    }
    for (const auto& [id, value] : e.params) {
        const auto index = effect->find_param(id);
        if (!index) {
            return fail(ErrorCode::invalid_argument, "The effect \"" + e.kind + "\" has no parameter \"" + id + "\".");
        }
        effect->set_param(*index, value);
    }
    effect->reset();
    return effect;
}

/// Converts the offsets of an envelope from sectors to samples.
std::vector<EnvelopePoint> to_samples(const std::vector<EnvelopePoint>& points) {
    std::vector<EnvelopePoint> out = points;
    for (auto& p : out) {
        p.offset = sector_to_samples(p.offset);
    }
    return out;
}

}  // namespace

/// Copies the events with their audio and adds the crossfades of overlaps between the layers.
Result<std::shared_ptr<const RenderPlan>> RenderPlan::make(const TimelineState& state, const MediaAudio& media) {
    auto plan = std::make_shared<RenderPlan>();
    for (const auto& e : state.events) {
        const auto it = media.find(e.media);
        if (it == media.end() || !it->second) {
            return fail(ErrorCode::not_found, "The audio of a media file is not loaded.");
        }
        const auto& audio = *it->second;
        if (audio.sample_rate != samples_per_second || (audio.channels != 1 && audio.channels != 2)) {
            return fail(ErrorCode::invalid_argument, "The audio of a media file is not 44.1 kHz mono or stereo.");
        }
        RenderEvent r;
        r.id = e.id;
        r.start = sector_to_samples(e.start);
        r.end = sector_to_samples(e.end());
        r.offset = e.offset;
        r.audio = it->second;
        r.gain = e.mute ? 0.0F : db_to_gain(e.gain_db);
        r.fade_in_shape = e.fade_in.shape;
        r.fade_in = sector_to_samples(e.fade_in.length);
        r.fade_out_shape = e.fade_out.shape;
        r.fade_out = sector_to_samples(e.fade_out.length);
        r.volume = to_samples(e.volume);
        r.pan = to_samples(e.pan);
        for (const auto& fx : e.effects) {
            if (fx.bypass) {
                continue;
            }
            if (fx.kind != "eq3") {
                auto check = make_fx(fx);
                if (!check.ok()) {
                    return check.error();
                }
            }
            r.effects.push_back(fx);
        }
        plan->effect_count_ += r.effects.size();
        plan->longest_ = std::max(plan->longest_, r.end - r.start);
        plan->end_ = std::max(plan->end_, r.end);
        plan->events_.push_back(std::move(r));
    }
    // Crossfades: an event that starts inside an event of the other layer and ends after it.
    auto& ev = plan->events_;
    for (usize i = 0; i < ev.size(); ++i) {
        const s32 layer_i = state.events[i].layer;
        for (usize j = i + 1; j < ev.size() && ev[j].start < ev[i].end; ++j) {
            if (state.events[j].layer == layer_i || ev[j].start <= ev[i].start || ev[j].end < ev[i].end) {
                continue;
            }
            const s64 overlap = ev[i].end - ev[j].start;
            ev[i].fade_out = std::max(ev[i].fade_out, overlap);
            ev[j].fade_in = std::max(ev[j].fade_in, overlap);
        }
    }
    return std::shared_ptr<const RenderPlan>(std::move(plan));
}

/// Makes the effects of each event and the scratch buffer.
Result<std::unique_ptr<Renderer>> Renderer::make(std::shared_ptr<const RenderPlan> plan) {
    if (!plan) {
        return fail(ErrorCode::invalid_argument, "The renderer needs a plan.");
    }
    std::unique_ptr<Renderer> r(new Renderer());
    r->fx_.resize(plan->events().size());
    for (usize i = 0; i < plan->events().size(); ++i) {
        for (const auto& e : plan->events()[i].effects) {
            if (e.kind == "eq3") {
                const auto g = eq3_gains(e);
                std::array<dsp::Biquad, 3> bands{};
                const auto rate = static_cast<f64>(samples_per_second);
                bands[0].set(dsp::make_biquad(dsp::BiquadType::low_shelf, rate, eq3_low_hz, 0.707, g[0]));
                bands[1].set(dsp::make_biquad(dsp::BiquadType::peaking, rate, eq3_mid_hz, 0.7, g[1]));
                bands[2].set(dsp::make_biquad(dsp::BiquadType::high_shelf, rate, eq3_high_hz, 0.707, g[2]));
                r->fx_[i].eq.push_back(bands);
                r->fx_[i].effects.push_back(nullptr);
                continue;
            }
            auto effect = make_fx(e);
            if (!effect.ok()) {
                return effect.error();
            }
            r->fx_[i].effects.push_back(std::move(effect).value());
        }
    }
    r->scratch_.resize(block_frames * 2);
    r->plan_ = std::move(plan);
    return r;
}

/// Releases the effects.
Renderer::~Renderer() = default;

/// Moves the position and clears the effect state.
void Renderer::seek(s64 sample) noexcept {
    position_ = sample;
    for (auto& f : fx_) {
        for (auto& e : f.effects) {
            if (e) {
                e->reset();
            }
        }
        for (auto& bands : f.eq) {
            for (auto& b : bands) {
                b.reset();
            }
        }
    }
}

/// Renders the output in blocks.
void Renderer::render(std::span<f32> stereo) noexcept {
    usize done = 0;
    const usize whole = stereo.size() & ~usize{1};
    while (done < whole) {
        const usize n = std::min(block_frames * 2, whole - done);
        render_block(stereo.subspan(done, n));
        done += n;
    }
    if (whole < stereo.size()) {
        stereo.back() = 0.0F;
    }
}

/// Mixes each event that sounds in the block into the output.
void Renderer::render_block(std::span<f32> out) noexcept {
    std::fill(out.begin(), out.end(), 0.0F);
    const auto frames = static_cast<s64>(out.size() / 2);
    const s64 p0 = position_;
    const s64 p1 = p0 + frames;
    position_ = p1;
    const auto& events = plan_->events();
    const s64 earliest = p0 - plan_->longest_event();
    auto first =
        std::partition_point(events.begin(), events.end(), [&](const RenderEvent& e) { return e.start < earliest; });
    for (auto it = first; it != events.end() && it->start < p1; ++it) {
        const RenderEvent& e = *it;
        if (e.end <= p0 || e.gain == 0.0F) {
            continue;
        }
        const s64 s0 = std::max(p0, e.start);
        const s64 s1 = std::min(p1, e.end);
        const auto count = static_cast<usize>(s1 - s0);
        const auto& audio = *e.audio;
        const auto media_frames = static_cast<s64>(audio.frames());
        const s64 length = e.end - e.start;
        usize vol_cursor = 0;
        usize pan_cursor = 0;
        for (usize k = 0; k < count; ++k) {
            const s64 t = s0 - e.start + static_cast<s64>(k);
            const s64 m = e.offset + t;
            f32 l = 0.0F;
            f32 r = 0.0F;
            if (m >= 0 && m < media_frames) {
                const auto idx = static_cast<usize>(m) * audio.channels;
                l = audio.samples[idx];
                r = audio.channels == 2 ? audio.samples[idx + 1] : l;
            }
            f32 g = e.gain;
            if (t < e.fade_in) {
                g *= fade_shape_gain(e.fade_in_shape, static_cast<f64>(t) / static_cast<f64>(e.fade_in));
            }
            if (t >= length - e.fade_out) {
                g *= fade_shape_gain(e.fade_out_shape, static_cast<f64>(length - t) / static_cast<f64>(e.fade_out));
            }
            if (!e.volume.empty()) {
                g *= db_to_gain(envelope_value(e.volume, t, vol_cursor));
            }
            f32 gl = g;
            f32 gr = g;
            if (!e.pan.empty()) {
                const auto pan = static_cast<f32>(envelope_value(e.pan, t, pan_cursor));
                if (pan > 0.0F) {
                    gl *= 1.0F - pan;
                } else {
                    gr *= 1.0F + pan;
                }
            }
            scratch_[k * 2] = l * gl;
            scratch_[k * 2 + 1] = r * gr;
        }
        const auto index = static_cast<usize>(it - events.begin());
        std::span<f32> block(scratch_.data(), count * 2);
        usize eq_index = 0;
        for (auto& effect : fx_[index].effects) {
            if (effect) {
                effect->process(block, 2);
            } else {
                for (auto& band : fx_[index].eq[eq_index]) {
                    band.process(block, 2);
                }
                ++eq_index;
            }
        }
        const auto offset = static_cast<usize>(s0 - p0) * 2;
        for (usize k = 0; k < count * 2; ++k) {
            out[offset + k] += scratch_[k];
        }
    }
}

/// Makes a player with its renderer and window.
Result<std::unique_ptr<TimelinePlayer>> TimelinePlayer::make(std::shared_ptr<const RenderPlan> plan) {
    auto renderer = Renderer::make(std::move(plan));
    if (!renderer.ok()) {
        return renderer.error();
    }
    std::unique_ptr<TimelinePlayer> p(new TimelinePlayer());
    p->renderer_ = std::move(renderer).value();
    p->window_.resize(static_cast<usize>(player_window) * 2);
    return p;
}

/// Sets the play position. A negative position becomes 0.
void TimelinePlayer::seek(f64 sample) noexcept {
    position_ = std::max(0.0, sample);
}

/// Sets the rate within its range.
void TimelinePlayer::set_rate(f64 rate) noexcept {
    rate_ = std::clamp(rate, min_rate, max_rate);
}

/// Renders player_window frames from a sample into the window.
void TimelinePlayer::fill_window(s64 start) noexcept {
    start = std::max<s64>(0, start);
    if (renderer_->position() != start) {
        renderer_->seek(start);
    }
    renderer_->render(window_);
    window_start_ = start;
    window_frames_ = player_window;
}

/// Gives one frame from the window, after a refill in the direction of play when needed.
std::pair<f32, f32> TimelinePlayer::frame_at(s64 sample) noexcept {
    if (sample < 0) {
        return {0.0F, 0.0F};
    }
    if (window_frames_ == 0 || sample < window_start_ || sample >= window_start_ + window_frames_) {
        fill_window(rate_ >= 0.0 ? sample : sample - player_window + 2);
    }
    const auto i = static_cast<usize>(sample - window_start_) * 2;
    return {window_[i], window_[i + 1]};
}

/// Resamples the source at the rate with linear interpolation.
void TimelinePlayer::process(std::span<f32> stereo) noexcept {
    const usize frames = stereo.size() / 2;
    if (stereo.size() % 2 != 0) {
        stereo.back() = 0.0F;
    }
    for (usize k = 0; k < frames; ++k) {
        if (rate_ == 0.0) {
            stereo[k * 2] = 0.0F;
            stereo[k * 2 + 1] = 0.0F;
            continue;
        }
        const f64 base = std::floor(position_);
        const auto i = static_cast<s64>(base);
        const auto frac = static_cast<f32>(position_ - base);
        const auto a = frame_at(i);
        if (frac == 0.0F) {
            stereo[k * 2] = a.first;
            stereo[k * 2 + 1] = a.second;
        } else {
            const auto b = frame_at(i + 1);
            stereo[k * 2] = a.first + (b.first - a.first) * frac;
            stereo[k * 2 + 1] = a.second + (b.second - a.second) * frac;
        }
        position_ = std::max(0.0, position_ + rate_);
    }
}

/// Renders the range in blocks and counts the runs of full-scale samples.
Result<ClipCheck> check_clips(std::shared_ptr<const RenderPlan> plan, const ClipCheckOptions& options,
                              const std::function<bool(f64)>& progress) {
    if (!plan) {
        return fail(ErrorCode::invalid_argument, "The clip check needs a plan.");
    }
    const s64 to = options.to < 0 ? plan->end() : options.to;
    auto renderer = Renderer::make(plan);
    if (!renderer.ok()) {
        return renderer.error();
    }
    auto& r = *renderer.value();
    r.seek(options.from);
    ClipCheck out;
    std::vector<f32> block(Renderer::block_frames * 4);
    std::array<usize, 2> run{0, 0};
    std::array<s64, 2> run_start{0, 0};
    const usize need = std::max<usize>(1, options.run);
    for (s64 p = options.from; p < to;) {
        const auto frames = static_cast<usize>(std::min<s64>(static_cast<s64>(block.size() / 2), to - p));
        std::span<f32> part(block.data(), frames * 2);
        r.render(part);
        for (usize k = 0; k < frames; ++k) {
            for (usize c = 0; c < 2; ++c) {
                const f32 v = std::fabs(part[k * 2 + c]);
                out.peak = std::max(out.peak, v);
                if (v >= full_scale) {
                    if (run[c] == 0) {
                        run_start[c] = p + static_cast<s64>(k);
                    }
                    if (++run[c] == need) {
                        ++out.clips;
                        if (out.positions.size() < options.max_positions) {
                            out.positions.push_back(run_start[c]);
                        }
                    }
                } else {
                    run[c] = 0;
                }
            }
        }
        p += static_cast<s64>(frames);
        if (progress &&
            !progress(static_cast<f64>(p - options.from) / static_cast<f64>(std::max<s64>(1, to - options.from)))) {
            return fail(ErrorCode::conflict, "The clip check was cancelled.");
        }
    }
    std::sort(out.positions.begin(), out.positions.end());
    return out;
}

/// Renders the range into one buffer.
Result<formats::PcmAudio> render_range(std::shared_ptr<const RenderPlan> plan, s64 from, s64 to,
                                       const std::function<bool(f64)>& progress) {
    if (!plan) {
        return fail(ErrorCode::invalid_argument, "The render needs a plan.");
    }
    if (to < from) {
        return fail(ErrorCode::invalid_argument, "The end of the render is before its start.");
    }
    auto renderer = Renderer::make(std::move(plan));
    if (!renderer.ok()) {
        return renderer.error();
    }
    auto& r = *renderer.value();
    r.seek(from);
    formats::PcmAudio audio;
    audio.sample_rate = static_cast<u32>(samples_per_second);
    audio.channels = 2;
    audio.source_format = formats::SampleFormat::float32;
    audio.samples.resize(static_cast<usize>(to - from) * 2);
    constexpr usize step = static_cast<usize>(samples_per_second) * 2;  // one second
    for (usize done = 0; done < audio.samples.size(); done += step) {
        const usize n = std::min(step, audio.samples.size() - done);
        r.render(std::span<f32>(audio.samples).subspan(done, n));
        if (progress && !progress(static_cast<f64>(done + n) / static_cast<f64>(audio.samples.size()))) {
            return fail(ErrorCode::conflict, "The render was cancelled.");
        }
    }
    return audio;
}

}  // namespace dc::mastering
