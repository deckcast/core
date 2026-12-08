// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/deck.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include <deckcast/ui/access.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/painter.hpp>
#include <deckcast/ui/root.hpp>

namespace dc::ui {

namespace {

constexpr float kBarStep = 3;                   ///< The distance from one peak bar to the next, in pixels.
constexpr float kBarWidth = 2;                  ///< The width of one peak bar.
constexpr float kFlag = 15;                     ///< The side of a hot cue flag.
constexpr float kHead = 6;                      ///< Half the width of the play head triangle.
constexpr float kFastCut = 0.06f;               ///< The part of the travel where the fast cut curve changes.
constexpr double kMaxBeatLines = 4000;          ///< The most beat lines that one frame draws.
constexpr const char* kMinus = "\xE2\x88\x92";  ///< U+2212 MINUS SIGN.

/// Gives a dark color for text on a bright flag or pad.
constexpr Color ink() noexcept {
    return Color::hex(0x0E0F13);
}

/// Gives the color of the played part of a waveform.
Color played_color(const Palette& c) noexcept {
    return c.text_muted.with_alpha(0.7f);
}

/// Adds the peak bars of a time span to two paths: played is the part before the play position.
/// Each bar is kBarWidth wide and kBarStep apart. t_left is the time at the left edge; px_per_s is the scale.
/// peak_of(i, t0, t1) gives the peak of bar i, which spans the time from t0 to t1.
template <class PeakFn>
void add_bars(const Rect& b, double t_left, double px_per_s, double position, Path& played, Path& upcoming,
              PeakFn&& peak_of) {
    const float mid = b.center().y;
    const float max_h = std::max(1.0f, b.height - 16);
    const double span = static_cast<double>(kBarStep) / px_per_s;
    const auto count = static_cast<int>(b.width / kBarStep);
    for (int i = 0; i < count; ++i) {
        const float x = b.x + static_cast<float>(i) * kBarStep;
        const double t0 = t_left + static_cast<double>(i) * span;
        const float peak = peak_of(i, t0, t0 + span);
        if (peak <= 0) {
            continue;
        }
        const float h = std::max(1.0f, peak * max_h);
        (t0 + span <= position ? played : upcoming).add_rect({x, mid - h / 2, kBarWidth, h});
    }
}

/// Draws a hot cue: a line over the full height and a flag with the number at the top.
void paint_cue(Painter& p, Context& ctx, const Rect& b, float x, const HotCue& cue, bool flag) {
    p.fill_rect({x - 1, b.y, 2, b.height}, cue.color);
    if (!flag) {
        return;
    }
    const Rect f{x - 1, b.y, kFlag, kFlag};
    p.fill_rect(f, cue.color, 2);
    const TextRun& run = ctx.font().shape(std::to_string(cue.number), {11, 700, 100, true});
    p.draw_text(run, {f.x + (f.width - run.width) / 2, f.y + (f.height + run.ascent - run.descent) / 2}, ink());
}

/// Draws the play head: a line over the full height with a triangle at the top.
void paint_head(Painter& p, const Rect& b, float x, Color color) {
    p.fill_rect({x - 1, b.y, 2, b.height}, color);
    Path head;
    head.move_to({x - kHead, b.y}).line_to({x + kHead, b.y}).line_to({x, b.y + kHead + 2}).close();
    p.fill_path(head, color);
}

/// Gives the angle from a to b in degrees, from -180 to 180.
double wrap_degrees(double d) noexcept {
    d = std::fmod(d + 180.0, 360.0);
    if (d < 0) {
        d += 360.0;
    }
    return d - 180.0;
}

}  // namespace

// --- Track data ---------------------------------------------------------------------------

/// Gives the highest peak from time t0 to time t1.
float WaveformData::max_peak(double t0, double t1) const noexcept {
    if (peaks.empty() || peak_seconds <= 0 || t1 <= 0) {
        return 0;
    }
    const auto n = static_cast<double>(peaks.size());
    const double i0 = std::clamp(std::floor(t0 / peak_seconds), 0.0, n);
    double i1 = std::clamp(std::ceil(t1 / peak_seconds), 0.0, n);
    if (i1 <= i0) {
        // A span that is shorter than one block still shows the block that it is in.
        if (i0 >= n) {
            return 0;
        }
        i1 = i0 + 1;
    }
    const auto first = peaks.begin() + static_cast<std::ptrdiff_t>(i0);
    const auto last = peaks.begin() + static_cast<std::ptrdiff_t>(i1);
    return *std::max_element(first, last);
}

/// Gives the time of beat n.
double BeatGrid::beat_time(long long n) const noexcept {
    return first_beat + static_cast<double>(n) * beat_seconds();
}

/// Gives the number of the last beat at or before time t.
long long BeatGrid::beat_at(double t) const noexcept {
    if (!valid()) {
        return 0;
    }
    // A small tolerance keeps a time that is on a beat on that beat after rounding errors.
    return static_cast<long long>(std::floor((t - first_beat) / beat_seconds() + 1e-9));
}

/// Tells if beat n is the first beat of a bar.
bool BeatGrid::is_bar(long long n) const noexcept {
    const long long per_bar = std::max(1, beats_per_bar);
    return ((n % per_bar) + per_bar) % per_bar == 0;
}

/// Gives the standard color of hot cue n.
Color hot_cue_color(int number) noexcept {
    static constexpr std::array<std::uint32_t, 8> colors{0xFF3B5C, 0xFF5A1F, 0xFFC21A, 0x2EE6A6,
                                                         0x2BC7E8, 0x4D8DFF, 0x9B6BFF, 0xFF4FC8};
    const int i = ((number - 1) % 8 + 8) % 8;
    return Color::hex(colors[static_cast<std::size_t>(i)]);
}

/// Gives a time as text, such as "1:42", "1:42.8" or "−2:11".
std::string format_time(double seconds, int decimals) {
    decimals = std::clamp(decimals, 0, 3);
    if (!std::isfinite(seconds)) {
        seconds = 0;
    }
    long long scale = 1;
    for (int i = 0; i < decimals; ++i) {
        scale *= 10;
    }
    // Truncate, as a clock does: 1:42.89 shows as 1:42.8. The small value keeps 0.3 at 0.3 after rounding errors.
    const auto units = static_cast<long long>(std::floor(std::abs(seconds) * static_cast<double>(scale) + 1e-6));
    const long long whole = units / scale;
    const long long fraction = units % scale;
    const long long h = whole / 3600;
    const long long m = (whole / 60) % 60;
    const long long s = whole % 60;
    std::string text = units > 0 && seconds < 0 ? kMinus : "";
    /// Adds a number with at least two digits.
    const auto two = [&text](long long v) {
        if (v < 10) {
            text += '0';
        }
        text += std::to_string(v);
    };
    if (h > 0) {
        text += std::to_string(h) + ":";
        two(m);
    } else {
        text += std::to_string(m);
    }
    text += ':';
    two(s);
    if (decimals > 0) {
        std::string digits = std::to_string(fraction);
        text += '.' + std::string(static_cast<std::size_t>(decimals) - digits.size(), '0') + digits;
    }
    return text;
}

// --- TrackView ----------------------------------------------------------------------------

/// Sets the peaks.
void TrackView::set_waveform(std::shared_ptr<const WaveformData> data) {
    data_ = std::move(data);
    ++data_version_;
}

/// Gives the position as a time for screen readers.
std::string TrackView::accessible_value() const {
    return format_time(position_);
}

/// Adds the position in seconds from 0 to the length of the track.
void TrackView::describe(AccessNode& node) const {
    Widget::describe(node);
    node.number = AccessNumber{position_, 0.0, duration(), key_step()};
}

/// Sets the position from user input, clamped to the track, and calls the seek function.
void TrackView::seek(Context& ctx, double seconds) {
    const double next = std::clamp(seconds, 0.0, std::max(0.0, duration()));
    if (next == position_) {
        return;
    }
    position_ = next;
    ctx.invalidate();
    if (on_seek_) {
        on_seek_(position_);
    }
}

/// Gives the step of the arrow keys.
double TrackView::key_step() const noexcept {
    return grid_.valid() ? grid_.beat_seconds() : 1.0;
}

/// Moves the position with the keys: one beat with the arrows, one bar with Page Up and Page Down.
bool TrackView::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    const double bar = key_step() * std::max(1, grid_.beats_per_bar);
    switch (e.key) {
        case Key::right:
        case Key::up: seek(ctx, position_ + key_step()); return true;
        case Key::left:
        case Key::down: seek(ctx, position_ - key_step()); return true;
        case Key::page_up: seek(ctx, position_ + bar); return true;
        case Key::page_down: seek(ctx, position_ - bar); return true;
        case Key::home: seek(ctx, 0); return true;
        case Key::end: seek(ctx, duration()); return true;
        default: return false;
    }
}

/// Sets the position from assistive technology.
bool TrackView::on_access_action(Context& ctx, const AccessRequest& request) {
    if (request.action == AccessAction::set_value) {
        seek(ctx, request.value);
        return true;
    }
    return Widget::on_access_action(ctx, request);
}

// --- ScrollingWaveform --------------------------------------------------------------------

/// Makes a waveform that shows a time span across its width.
ScrollingWaveform::ScrollingWaveform(double visible_seconds, float height) : height_(height) {
    set_visible_seconds(visible_seconds);
}

/// Sets the time span across the width, from 2 to 64 seconds.
void ScrollingWaveform::set_visible_seconds(double seconds) noexcept {
    visible_ = std::clamp(seconds, 2.0, 64.0);
}

/// Gives the horizontal position of a time in the track.
float ScrollingWaveform::x_of(double seconds) const noexcept {
    const Rect b = bounds();
    const double px_per_s = static_cast<double>(b.width) / visible_;
    return b.x + b.width / 2 + static_cast<float>((seconds - position()) * px_per_s);
}

/// Gives "Waveform", or the name from set_accessible_name.
std::string ScrollingWaveform::accessible_name() const {
    const std::string name = Widget::accessible_name();
    return name.empty() ? "Waveform" : name;
}

/// Gives the available width and the height.
Size ScrollingWaveform::measure_content(Context&, Size available) {
    return {std::max(available.width, 120.0f), height_};
}

/// Scrubs on a drag and zooms on the wheel.
bool ScrollingWaveform::on_pointer(Context& ctx, const PointerEvent& e) {
    switch (e.type) {
        case PointerType::down:
            if (e.button != PointerButton::left) {
                return false;
            }
            drag_x_ = e.position.x;
            drag_position_ = position();
            return true;
        case PointerType::move:
            if (!pressed()) {
                return false;
            }
            {
                // The track follows the hand: a drag to the right moves back in the track.
                const double px_per_s = static_cast<double>(std::max(1.0f, bounds().width)) / visible_;
                seek(ctx, drag_position_ - static_cast<double>(e.position.x - drag_x_) / px_per_s);
            }
            return true;
        case PointerType::wheel:
            // Wheel down shows more of the track; wheel up zooms in.
            set_visible_seconds(visible_ * std::pow(1.25, static_cast<double>(e.wheel.y)));
            ctx.invalidate();
            return true;
        case PointerType::up: return pressed();
        default: return false;
    }
}

/// Paints the beat lines, the peaks, the cue flags and the play head.
void ScrollingWaveform::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    p.fill_rect(b, c.page, t.metrics.radius);
    p.push_clip(b);
    const double px_per_s = static_cast<double>(std::max(1.0f, b.width)) / visible_;
    const double t_left = position() - visible_ / 2;
    const double t_right = position() + visible_ / 2;
    const BeatGrid& grid = beat_grid();
    if (grid.valid() && (t_right - t_left) / grid.beat_seconds() < kMaxBeatLines) {
        Path beats;
        Path bars;
        for (long long n = grid.beat_at(t_left) + 1; n <= grid.beat_at(t_right); ++n) {
            const double bt = grid.beat_time(n);
            if (bt < 0 || bt > duration()) {
                continue;
            }
            const float x = std::round(x_of(bt)) + 0.5f;
            (grid.is_bar(n) ? bars : beats).move_to({x, b.y}).line_to({x, b.bottom()});
        }
        p.stroke_path(beats, Stroke{c.line_strong, 1});
        p.stroke_path(bars, Stroke{c.text_muted.with_alpha(0.6f), 1});
    }
    if (const WaveformData* data = waveform(); data != nullptr) {
        Path played;
        Path upcoming;
        /// Gives the highest peak of the span of a bar.
        const auto peak_of = [data](int, double t0, double t1) { return data->max_peak(t0, t1); };
        add_bars(b, t_left, px_per_s, position(), played, upcoming, peak_of);
        p.fill_path(played, played_color(c));
        p.fill_path(upcoming, enabled() ? c.accent : c.line_strong);
    }
    for (const HotCue& cue : cues()) {
        if (cue.time >= t_left - 1 && cue.time <= t_right) {
            paint_cue(p, ctx, b, x_of(cue.time), cue, true);
        }
    }
    paint_head(p, b, b.x + b.width / 2, c.text);
    p.pop_clip();
}

// --- OverviewStrip ------------------------------------------------------------------------

/// Makes a strip with a height in pixels.
OverviewStrip::OverviewStrip(float height) : height_(height) {}

/// Gives the time at a horizontal position.
double OverviewStrip::time_at(float x) const noexcept {
    const Rect b = bounds();
    if (b.width <= 0) {
        return 0;
    }
    return std::clamp(static_cast<double>((x - b.x) / b.width), 0.0, 1.0) * duration();
}

/// Gives "Overview", or the name from set_accessible_name.
std::string OverviewStrip::accessible_name() const {
    const std::string name = Widget::accessible_name();
    return name.empty() ? "Overview" : name;
}

/// Gives the available width and the height.
Size OverviewStrip::measure_content(Context&, Size available) {
    return {std::max(available.width, 120.0f), height_};
}

/// Jumps to the pointer while the button is down.
bool OverviewStrip::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type == PointerType::down && e.button == PointerButton::left) {
        seek(ctx, time_at(e.position.x));
        return true;
    }
    if (e.type == PointerType::move && pressed()) {
        seek(ctx, time_at(e.position.x));
        return true;
    }
    return e.type == PointerType::up && pressed();
}

/// Paints the peaks, the cue lines and the play head.
void OverviewStrip::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    p.fill_rect(b, c.page, t.metrics.radius);
    const double length = duration();
    const WaveformData* data = waveform();
    if (data == nullptr || length <= 0 || b.width <= 0) {
        return;
    }
    p.push_clip(b);
    const double px_per_s = static_cast<double>(b.width) / length;
    const Rect area = b.inset(Insets{0, 4, 0, 4});
    // The peaks of the bars change only with the data and the width, so the strip keeps them between frames.
    const auto count = static_cast<std::size_t>(area.width / kBarStep);
    if (cache_version_ != data_version() || cache_width_ != area.width) {
        cache_version_ = data_version();
        cache_width_ = area.width;
        bar_peaks_.resize(count);
        const double span = static_cast<double>(kBarStep) / px_per_s;
        for (std::size_t i = 0; i < count; ++i) {
            const double t0 = static_cast<double>(i) * span;
            bar_peaks_[i] = data->max_peak(t0, t0 + span);
        }
    }
    Path played;
    Path upcoming;
    /// Gives the kept peak of a bar.
    const auto peak_of = [this](int i, double, double) { return bar_peaks_[static_cast<std::size_t>(i)]; };
    add_bars(area, 0.0, px_per_s, position(), played, upcoming, peak_of);
    p.fill_path(played, played_color(c));
    p.fill_path(upcoming, enabled() ? c.accent : c.line_strong);
    for (const HotCue& cue : cues()) {
        paint_cue(p, ctx, b, b.x + static_cast<float>(cue.time * px_per_s), cue, false);
    }
    const float head = b.x + static_cast<float>(std::clamp(position() / length, 0.0, 1.0)) * b.width;
    p.fill_rect({std::clamp(head - 1, b.x, b.right() - 2), b.y, 2, b.height}, c.text);
    p.pop_clip();
}

// --- PositionBar --------------------------------------------------------------------------

namespace {
constexpr float kTrackH = 6;     ///< The height of the position track.
constexpr float kThumbR = 8;     ///< The radius of the position thumb.
constexpr float kBarH = 40;      ///< The height of the position bar.
constexpr double kSeekStep = 5;  ///< The seconds that an arrow key moves.
}  // namespace

/// Makes a bar for a track length in seconds.
PositionBar::PositionBar(double duration) : duration_(duration) {}

/// Gives "Position", or the name from set_accessible_name.
std::string PositionBar::accessible_name() const {
    const std::string name = Widget::accessible_name();
    return name.empty() ? "Position" : name;
}

/// Gives the time played and the length, for example "1:32 of 3:43".
std::string PositionBar::accessible_value() const {
    return format_time(position_) + " of " + format_time(duration_);
}

/// Adds the position in seconds.
void PositionBar::describe(AccessNode& node) const {
    Widget::describe(node);
    node.number = AccessNumber{position_, 0.0, std::max(0.0, duration_), kSeekStep};
}

/// Gives the available width and a height of 40 pixels.
Size PositionBar::measure_content(Context&, Size available) {
    return {std::max(available.width, 160.0f), kBarH};
}

/// Gives the time for a horizontal position.
double PositionBar::time_at(float x) const noexcept {
    const Rect b = bounds();
    if (b.width <= 0) {
        return 0;
    }
    return std::clamp(static_cast<double>((x - b.x) / b.width), 0.0, 1.0) * duration_;
}

/// Sets the position from user input and calls the seek function.
void PositionBar::seek(Context& ctx, double seconds) {
    const double next = std::clamp(seconds, 0.0, std::max(0.0, duration_));
    if (next == position_) {
        return;
    }
    position_ = next;
    ctx.invalidate();
    if (on_seek_) {
        on_seek_(position_);
    }
}

/// Moves the position with the pointer while the button is down.
bool PositionBar::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type == PointerType::down && e.button == PointerButton::left) {
        seek(ctx, time_at(e.position.x));
        return true;
    }
    if (e.type == PointerType::move && pressed()) {
        seek(ctx, time_at(e.position.x));
        return true;
    }
    return e.type == PointerType::up && pressed();
}

/// Moves the position by 5 seconds with the arrow keys.
bool PositionBar::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    switch (e.key) {
        case Key::right:
        case Key::up: seek(ctx, position_ + kSeekStep); return true;
        case Key::left:
        case Key::down: seek(ctx, position_ - kSeekStep); return true;
        case Key::home: seek(ctx, 0); return true;
        case Key::end: seek(ctx, duration_); return true;
        default: return false;
    }
}

/// Sets the position from assistive technology.
bool PositionBar::on_access_action(Context& ctx, const AccessRequest& request) {
    if (request.action == AccessAction::set_value) {
        seek(ctx, request.value);
        return true;
    }
    return Widget::on_access_action(ctx, request);
}

/// Paints the track, the thumb and the three texts.
void PositionBar::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    const float mid = b.y + kThumbR + 1;
    const float frac = duration_ > 0 ? static_cast<float>(std::clamp(position_ / duration_, 0.0, 1.0)) : 0.0f;
    const float x = b.x + frac * b.width;
    p.fill_rect({b.x, mid - kTrackH / 2, b.width, kTrackH}, c.control, kTrackH / 2);
    p.fill_rect({b.x, mid - kTrackH / 2, x - b.x, kTrackH}, enabled() ? c.accent : c.line_strong, kTrackH / 2);
    const float thumb = std::clamp(x, b.x + kThumbR, b.right() - kThumbR);
    p.fill_circle({thumb, mid}, kThumbR, enabled() ? c.text : c.text_disabled);
    if (hovered() || pressed()) {
        p.stroke_circle({thumb, mid}, kThumbR + 2, Stroke{c.accent.with_alpha(0.35f), 3});
    }
    const TextStyle value = Label::style_for(TextRole::value, t);
    const TextStyle caption = Label::style_for(TextRole::caption, t);
    const Color text = enabled() ? c.text : c.text_disabled;
    const TextRun& left = ctx.font().shape(format_time(position_), value);
    const TextRun& right = ctx.font().shape(format_time(position_ - std::max(duration_, position_)), value);
    const float base = b.bottom() - 4;
    p.draw_text(left, {b.x, base}, text);
    p.draw_text(right, {b.right() - right.width, base}, text);
    if (!caption_.empty()) {
        const TextRun& mid_run = ctx.font().shape(caption_, caption);
        p.draw_text(mid_run, {b.x + (b.width - mid_run.width) / 2, base}, c.text_muted);
    }
}

// --- Platter ------------------------------------------------------------------------------

/// Makes a platter with a diameter in pixels.
Platter::Platter(float diameter) : diameter_(diameter) {}

/// Gives the angle of the marker in degrees.
double Platter::marker_angle() const noexcept {
    double a = std::fmod(position_ / turn_seconds() * 360.0, 360.0);
    if (a < 0) {
        a += 360.0;
    }
    return a;
}

/// Gives "Platter", or the name from set_accessible_name.
std::string Platter::accessible_name() const {
    const std::string name = Widget::accessible_name();
    return name.empty() ? "Platter" : name;
}

/// Gives the position as a time.
std::string Platter::accessible_value() const {
    return format_time(position_, 1);
}

/// Gives the diameter.
Size Platter::measure_content(Context&, Size) {
    return {diameter_, diameter_};
}

/// Tells if a point is on the disc.
bool Platter::on_disc(Point p) const noexcept {
    const Rect b = bounds();
    const Point c = b.center();
    const float r = std::min(b.width, b.height) / 2;
    const float dx = p.x - c.x;
    const float dy = p.y - c.y;
    return dx * dx + dy * dy <= r * r;
}

/// Gives the angle of a point around the center in degrees. 0 points up.
double Platter::angle_of(Point p) const noexcept {
    const Point c = bounds().center();
    return std::atan2(static_cast<double>(p.x - c.x), static_cast<double>(c.y - p.y)) * 180.0 / std::numbers::pi;
}

/// Scrubs while the button is down.
bool Platter::on_pointer(Context& ctx, const PointerEvent& e) {
    if (e.type == PointerType::down && e.button == PointerButton::left) {
        scrubbing_ = on_disc(e.position);
        drag_angle_ = angle_of(e.position);
        return scrubbing_;
    }
    if (e.type == PointerType::move && pressed() && scrubbing_) {
        const double a = angle_of(e.position);
        const double turned = wrap_degrees(a - drag_angle_);
        drag_angle_ = a;
        double next = position_ + turned / 360.0 * turn_seconds();
        next = std::max(0.0, duration_ > 0 ? std::min(next, duration_) : next);
        if (next != position_) {
            position_ = next;
            ctx.invalidate();
            if (on_seek_) {
                on_seek_(position_);
            }
        }
        return true;
    }
    if (e.type == PointerType::up && scrubbing_) {
        scrubbing_ = false;
        return true;
    }
    return false;
}

/// Paints the disc, the grooves, the label, the marker and the progress ring.
void Platter::paint(Painter& p, Context& ctx) const {
    const Palette& c = ctx.theme().colors;
    const Rect b = bounds();
    const Point o = b.center();
    const float r = std::min(b.width, b.height) / 2;
    const float disc = r - 4;
    p.fill_circle(o, disc, c.control);
    const Stroke groove{c.line, 1};
    for (int i = 0; i < 5; ++i) {
        p.stroke_circle(o, disc * (0.5f + 0.1f * static_cast<float>(i)), groove);
    }
    p.fill_circle(o, disc * 0.36f, enabled() ? c.accent : c.line_strong);
    p.fill_circle(o, std::max(2.0f, disc * 0.05f), c.page);
    const double rad = marker_angle() * std::numbers::pi / 180.0;
    const auto dx = static_cast<float>(std::sin(rad));
    const auto dy = static_cast<float>(-std::cos(rad));
    p.stroke_line({o.x + dx * disc * 0.62f, o.y + dy * disc * 0.62f},
                  {o.x + dx * disc * 0.92f, o.y + dy * disc * 0.92f}, Stroke{c.text, 3, LineCap::round});
    if (duration_ > 0) {
        const auto progress = static_cast<float>(std::clamp(position_ / duration_, 0.0, 1.0));
        if (progress > 0) {
            p.stroke_arc(o, r - 2, -90, 360 * progress,
                         Stroke{enabled() ? c.accent : c.line_strong, 3, LineCap::round});
        }
    }
}

// --- Crossfade curve ----------------------------------------------------------------------

/// Gives the gains for a crossfader position.
CrossfadeGains crossfade_gains(CrossfadeShape shape, float x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    switch (shape) {
        case CrossfadeShape::linear: return {1 - x, x};
        case CrossfadeShape::fast_cut:
            return {std::clamp((1 - x) / kFastCut, 0.0f, 1.0f), std::clamp(x / kFastCut, 0.0f, 1.0f)};
        case CrossfadeShape::smooth: {
            const float a = x * std::numbers::pi_v<float> / 2;
            return {std::cos(a), std::sin(a)};
        }
    }
    return {1 - x, x};
}

/// Makes a curve with a shape.
CrossfadeCurve::CrossfadeCurve(CrossfadeShape shape) : shape_(shape) {}

/// Sets the names below the two ends.
void CrossfadeCurve::set_labels(std::string a, std::string b) {
    label_a_ = std::move(a);
    label_b_ = std::move(b);
}

/// Gives "Crossfade curve", or the name from set_accessible_name.
std::string CrossfadeCurve::accessible_name() const {
    const std::string name = Widget::accessible_name();
    return name.empty() ? "Crossfade curve" : name;
}

/// Gives the shape as words.
std::string CrossfadeCurve::accessible_value() const {
    switch (shape_) {
        case CrossfadeShape::linear: return "linear";
        case CrossfadeShape::fast_cut: return "fast cut";
        case CrossfadeShape::smooth: return "smooth";
    }
    return {};
}

/// Gives the available width and a height of 112 pixels.
Size CrossfadeCurve::measure_content(Context&, Size available) {
    return {std::max(available.width, 120.0f), 112};
}

/// Paints the grid, the two curves, the position and the names.
void CrossfadeCurve::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    const TextStyle caption = Label::style_for(TextRole::small, t);
    const Rect plot{b.x, b.y + 2, b.width, b.height - 24};
    const Stroke grid{c.line, 1};
    for (int i = 1; i < 4; ++i) {
        const float x = std::round(plot.x + plot.width * static_cast<float>(i) / 4) + 0.5f;
        p.stroke_line({x, plot.y}, {x, plot.bottom()}, grid);
    }
    p.stroke_line({plot.x, plot.y + 0.5f}, {plot.right(), plot.y + 0.5f}, grid);
    p.stroke_line({plot.x + 0.5f, plot.y}, {plot.x + 0.5f, plot.bottom()}, Stroke{c.line_strong, 1});
    p.stroke_line({plot.x, plot.bottom() - 0.5f}, {plot.right(), plot.bottom() - 0.5f}, Stroke{c.line_strong, 1});
    constexpr int kSteps = 64;
    Path a;
    Path bp;
    for (int i = 0; i <= kSteps; ++i) {
        const float x = static_cast<float>(i) / kSteps;
        const CrossfadeGains g = crossfade_gains(shape_, x);
        const Point pa{plot.x + x * plot.width, plot.bottom() - g.a * plot.height};
        const Point pb{plot.x + x * plot.width, plot.bottom() - g.b * plot.height};
        if (i == 0) {
            a.move_to(pa);
            bp.move_to(pb);
        } else {
            a.line_to(pa);
            bp.line_to(pb);
        }
    }
    p.stroke_path(bp, Stroke{c.text_muted, 2, LineCap::round});
    p.stroke_path(a, Stroke{enabled() ? c.accent : c.line_strong, 2, LineCap::round});
    if (position_) {
        const float x = plot.x + std::clamp(*position_, 0.0f, 1.0f) * plot.width;
        p.stroke_line({x, plot.y}, {x, plot.bottom()}, Stroke{c.text, 1, LineCap::butt, 3});
    }
    const TextRun& ra = ctx.font().shape(label_a_, caption);
    const TextRun& rb = ctx.font().shape(label_b_, caption);
    const float base = b.bottom() - 4;
    p.draw_text(ra, {b.x, base}, c.text_muted);
    p.draw_text(rb, {b.right() - rb.width, base}, c.text_muted);
}

// --- TransportButton ----------------------------------------------------------------------

/// Makes a button of a kind with a diameter in pixels.
TransportButton::TransportButton(TransportKind kind, float diameter) : kind_(kind), diameter_(diameter) {}

/// Gives "Cue", "Play" or "Pause".
std::string TransportButton::accessible_name() const {
    if (kind_ == TransportKind::cue) {
        return "Cue";
    }
    return active_ ? "Pause" : "Play";
}

/// Gives the diameter.
Size TransportButton::measure_content(Context&, Size) {
    return {diameter_, diameter_};
}

/// Paints the button.
void TransportButton::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Rect b = bounds();
    const Point o = b.center();
    const float r = std::min(b.width, b.height) / 2;
    const float d = r * 2;
    if (kind_ == TransportKind::cue) {
        const Color amber = enabled() ? c.meter_mid : c.line_strong;
        Color label = amber;
        if (active_ || pressed()) {
            p.fill_circle(o, r, pressed() ? Color::mix(amber, c.page, 0.25f) : amber);
            label = ink();
        } else {
            if (hovered()) {
                p.fill_circle(o, r, amber.with_alpha(0.12f));
            }
            p.stroke_circle(o, r - 1, Stroke{amber, 2});
        }
        const TextRun& run = ctx.font().shape("Cue", {t.metrics.body_size, 700});
        p.draw_text(run, {o.x - run.width / 2, o.y + (run.ascent - run.descent) / 2}, label);
        return;
    }
    Color fill = enabled() ? c.accent : c.line_strong;
    if (pressed()) {
        fill = Color::mix(fill, c.page, 0.25f);
    } else if (hovered()) {
        fill = Color::mix(fill, c.text, 0.08f);
    }
    p.fill_circle(o, r, fill);
    const Color mark = enabled() ? c.on_accent : c.text_disabled;
    if (active_) {
        const float w = d * 0.09f;
        const float h = d * 0.3f;
        p.fill_rect({o.x - w * 1.5f, o.y - h / 2, w, h}, mark, 1);
        p.fill_rect({o.x + w * 0.5f, o.y - h / 2, w, h}, mark, 1);
    } else {
        Path tri;
        tri.move_to({o.x - d * 0.09f, o.y - d * 0.15f})
            .line_to({o.x + d * 0.15f, o.y})
            .line_to({o.x - d * 0.09f, o.y + d * 0.15f})
            .close();
        p.fill_path(tri, mark);
    }
}

}  // namespace dc::ui
