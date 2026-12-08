// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The deck widgets: the scrolling waveform, the overview strip, the position bar, the platter, the crossfade curve
/// and the transport buttons. The track data (peaks, beat grid and hot cues) comes from the analysis; the widgets
/// only show it. The application sets the play position on each frame and gets seeks from the user with on_seek.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <deckcast/ui/button.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// The peaks of a track, from the analysis: one value from 0 to 1 for each block of samples.
struct WaveformData {
    std::vector<float> peaks;   ///< The peak of each block, from 0 (silence) to 1 (full scale).
    double peak_seconds{0.01};  ///< The length of one block in seconds.

    /// Gives the length of the track in seconds.
    [[nodiscard]] double duration() const noexcept { return static_cast<double>(peaks.size()) * peak_seconds; }

    /// Gives the highest peak from time t0 to time t1, in seconds. Gives 0 outside the track.
    [[nodiscard]] float max_peak(double t0, double t1) const noexcept;
};

/// The beat grid of a track: a constant tempo from the first beat.
struct BeatGrid {
    double first_beat{0};  ///< The time of the first downbeat in seconds.
    double bpm{0};         ///< The tempo in beats per minute. 0 gives no grid.
    int beats_per_bar{4};  ///< The number of beats in one bar.

    /// Tells if the grid has a tempo.
    [[nodiscard]] bool valid() const noexcept { return bpm > 0; }
    /// Gives the length of one beat in seconds.
    [[nodiscard]] double beat_seconds() const noexcept { return valid() ? 60.0 / bpm : 0.0; }
    /// Gives the time of beat n. Beat 0 is the first downbeat; beats before it are negative.
    [[nodiscard]] double beat_time(long long n) const noexcept;
    /// Gives the number of the last beat at or before time t.
    [[nodiscard]] long long beat_at(double t) const noexcept;
    /// Tells if beat n is the first beat of a bar.
    [[nodiscard]] bool is_bar(long long n) const noexcept;
};

/// A hot cue: a numbered point in the track.
struct HotCue {
    int number{1};   ///< The number on the flag, from 1.
    double time{0};  ///< The time in seconds.
    Color color;     ///< The color of the flag and the line.
};

/// Gives the standard color of hot cue n (1 to 8). The colors repeat after 8.
[[nodiscard]] Color hot_cue_color(int number) noexcept;

/// Gives a time as text: "1:42" with decimals 0, "1:42.8" with decimals 1. A negative time starts with a minus
/// sign (U+2212), as the remaining time does: "−2:11".
[[nodiscard]] std::string format_time(double seconds, int decimals = 0);

/// The base of the waveform displays: the track data, the play position and the seek function.
class TrackView : public Widget {
public:
    /// Sets the peaks. The data is shared, so that the waveform and the overview use one copy. The data must not
    /// change after this call: to show new peaks, set new data.
    void set_waveform(std::shared_ptr<const WaveformData> data);
    /// Sets the beat grid.
    void set_beat_grid(const BeatGrid& grid) noexcept { grid_ = grid; }
    /// Sets the hot cues.
    void set_cues(std::vector<HotCue> cues) { cues_ = std::move(cues); }
    /// Sets the play position in seconds, without a call to the seek function.
    void set_position(double seconds) noexcept { position_ = seconds; }
    /// Sets the function to call when the user moves the play position. It gets the new position in seconds.
    void on_seek(std::function<void(double)> fn) { on_seek_ = std::move(fn); }

    /// Gives the play position in seconds.
    [[nodiscard]] double position() const noexcept { return position_; }
    /// Gives the length of the track in seconds.
    [[nodiscard]] double duration() const noexcept { return data_ ? data_->duration() : 0.0; }
    /// Gives the peaks, or null.
    [[nodiscard]] const WaveformData* waveform() const noexcept { return data_.get(); }
    /// Gives the beat grid.
    [[nodiscard]] const BeatGrid& beat_grid() const noexcept { return grid_; }
    /// Gives the hot cues.
    [[nodiscard]] const std::vector<HotCue>& cues() const noexcept { return cues_; }

    /// Waveform displays take the focus, so that the arrow keys can move the position.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::slider; }
    /// Gives the position as a time, for example "1:32", for screen readers.
    [[nodiscard]] std::string accessible_value() const override;
    /// Adds the position in seconds from 0 to the length of the track.
    void describe(AccessNode& node) const override;

protected:
    /// Gives a number that changes on each set_waveform, so that a subclass can keep values made from the data.
    [[nodiscard]] std::uint64_t data_version() const noexcept { return data_version_; }
    /// Sets the position from user input, clamped to the track, and calls the seek function.
    void seek(Context& ctx, double seconds);
    /// Gives the step of the arrow keys: one beat, or one second when the track has no grid.
    [[nodiscard]] double key_step() const noexcept;
    /// Moves the position with the arrow keys, Page Up, Page Down, Home and End.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Sets the position from assistive technology.
    bool on_access_action(Context& ctx, const AccessRequest& request) override;

private:
    std::shared_ptr<const WaveformData> data_;
    std::uint64_t data_version_{0};
    BeatGrid grid_;
    std::vector<HotCue> cues_;
    double position_{0};
    std::function<void(double)> on_seek_;
};

/// The scrolling waveform of a deck: the play position is at the middle and the track moves to the left.
/// The played part is dim and the part to come is in the accent. Beat lines show each beat and are stronger on each
/// bar; numbered flags show the hot cues. A drag moves the track as a hand on a record does; the wheel zooms.
class ScrollingWaveform : public TrackView {
public:
    /// Makes a waveform that shows a time span in seconds across its width.
    explicit ScrollingWaveform(double visible_seconds = 8, float height = 150);

    /// Sets the time span across the width, from 2 to 64 seconds.
    void set_visible_seconds(double seconds) noexcept;
    /// Gives the time span across the width.
    [[nodiscard]] double visible_seconds() const noexcept { return visible_; }
    /// Gives the horizontal position of a time in the track, in window coordinates.
    [[nodiscard]] float x_of(double seconds) const noexcept;

    /// Gives "Waveform", or the name from set_accessible_name.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the available width and the height.
    Size measure_content(Context& ctx, Size available) override;
    /// Scrubs on a drag and zooms on the wheel.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Paints the beat lines, the peaks, the cue flags and the play head.
    void paint(Painter& painter, Context& ctx) const override;

private:
    double visible_;
    float height_;
    float drag_x_{0};
    double drag_position_{0};
};

/// The overview strip: the whole track in one row. The played part is dim. A click or a drag jumps to a point.
class OverviewStrip : public TrackView {
public:
    /// Makes a strip with a height in pixels.
    explicit OverviewStrip(float height = 56);

    /// Gives the time at a horizontal position in window coordinates.
    [[nodiscard]] double time_at(float x) const noexcept;

    /// Gives "Overview", or the name from set_accessible_name.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the available width and the height.
    Size measure_content(Context& ctx, Size available) override;
    /// Jumps to the pointer while the button is down.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Paints the peaks, the cue lines and the play head.
    void paint(Painter& painter, Context& ctx) const override;

private:
    float height_;
    mutable std::vector<float> bar_peaks_;        ///< The peak of each bar, kept between frames.
    mutable std::uint64_t cache_version_{~0ULL};  ///< The data version of bar_peaks_.
    mutable float cache_width_{-1};               ///< The width of bar_peaks_.
};

/// The position bar of Vox and Air: a track with the played part, a thumb, the time played on the left, a caption in
/// the middle (such as the next song) and the time that remains on the right.
class PositionBar : public Widget {
public:
    /// Makes a bar for a track length in seconds.
    explicit PositionBar(double duration = 0);

    /// Sets the length of the track in seconds.
    void set_duration(double seconds) noexcept { duration_ = seconds; }
    /// Sets the play position in seconds, without a call to the seek function.
    void set_position(double seconds) noexcept { position_ = seconds; }
    /// Sets the caption in the middle, for example "Next: Dana K., song 4".
    void set_caption(std::string caption) { caption_ = std::move(caption); }
    /// Sets the function to call when the user moves the position.
    void on_seek(std::function<void(double)> fn) { on_seek_ = std::move(fn); }

    /// Gives the play position in seconds.
    [[nodiscard]] double position() const noexcept { return position_; }
    /// Gives the length of the track in seconds.
    [[nodiscard]] double duration() const noexcept { return duration_; }

    /// The bar takes the focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::slider; }
    /// Gives "Position", or the name from set_accessible_name.
    [[nodiscard]] std::string accessible_name() const override;
    /// Gives the time played and the time that remains, for example "1:32 of 3:43".
    [[nodiscard]] std::string accessible_value() const override;
    /// Adds the position in seconds.
    void describe(AccessNode& node) const override;

protected:
    /// Gives the available width and a height of 40 pixels.
    Size measure_content(Context& ctx, Size available) override;
    /// Moves the position with the pointer while the button is down.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the position by 5 seconds with the arrow keys.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Sets the position from assistive technology.
    bool on_access_action(Context& ctx, const AccessRequest& request) override;
    /// Paints the track, the thumb and the three texts.
    void paint(Painter& painter, Context& ctx) const override;

private:
    /// Sets the position from user input and calls the seek function.
    void seek(Context& ctx, double seconds);
    /// Gives the time for a horizontal position.
    [[nodiscard]] double time_at(float x) const noexcept;
    double duration_;
    double position_{0};
    std::string caption_;
    std::function<void(double)> on_seek_;
};

/// The platter of Floor: a record that turns with the play position. A drag along the edge scrubs the track.
class Platter : public Widget {
public:
    /// Makes a platter with a diameter in pixels.
    explicit Platter(float diameter = 140);

    /// Sets the play position in seconds, without a call to the seek function. The marker turns with it.
    void set_position(double seconds) noexcept { position_ = seconds; }
    /// Sets the length of the track in seconds, for the progress ring. 0 hides the ring.
    void set_duration(double seconds) noexcept { duration_ = seconds; }
    /// Sets the speed in turns per minute. The default is 33⅓.
    void set_rpm(double rpm) noexcept { rpm_ = rpm > 0 ? rpm : rpm_; }
    /// Sets the function to call when the user scrubs. It gets the new position in seconds.
    void on_seek(std::function<void(double)> fn) { on_seek_ = std::move(fn); }

    /// Gives the play position in seconds.
    [[nodiscard]] double position() const noexcept { return position_; }
    /// Gives the angle of the marker in degrees, from 0 to 360. 0 points up; positive angles turn clockwise.
    [[nodiscard]] double marker_angle() const noexcept;
    /// Gives the length of one turn in seconds.
    [[nodiscard]] double turn_seconds() const noexcept { return 60.0 / rpm_; }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::slider; }
    /// Gives "Platter", or the name from set_accessible_name.
    [[nodiscard]] std::string accessible_name() const override;
    /// Gives the position as a time.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the diameter.
    Size measure_content(Context& ctx, Size available) override;
    /// Scrubs while the button is down: one turn of the pointer around the center is one turn of the record. A drag
    /// that starts outside the disc does nothing.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Paints the disc, the grooves, the label, the marker and the progress ring.
    void paint(Painter& painter, Context& ctx) const override;

private:
    /// Gives the angle of a point around the center in degrees. 0 points up.
    [[nodiscard]] double angle_of(Point p) const noexcept;
    /// Tells if a point is on the disc.
    [[nodiscard]] bool on_disc(Point p) const noexcept;
    float diameter_;
    double position_{0};
    double duration_{0};
    double rpm_{100.0 / 3.0};
    double drag_angle_{0};
    bool scrubbing_{false};
    std::function<void(double)> on_seek_;
};

/// The shapes of the crossfade curve.
enum class CrossfadeShape {
    linear,    ///< The levels change in a straight line. The middle is 6 dB down on each side.
    fast_cut,  ///< Both sides are at full level except near the ends: for scratch and cut mixing.
    smooth,    ///< Constant power: the sum of the squares is 1, so the loudness stays the same.
};

/// The gains of the two sides of a crossfader.
struct CrossfadeGains {
    float a{1};  ///< The gain of side A, from 0 to 1.
    float b{0};  ///< The gain of side B, from 0 to 1.
};

/// Gives the gains for a crossfader position x from 0 (side A) to 1 (side B). The audio engine and the curve widget
/// use the same function, so the plot always shows what the mixer does.
[[nodiscard]] CrossfadeGains crossfade_gains(CrossfadeShape shape, float x) noexcept;

/// A plot of the crossfade curve: the gain of side A falls from left to right and the gain of side B rises.
class CrossfadeCurve : public Widget {
public:
    /// Makes a curve with a shape.
    explicit CrossfadeCurve(CrossfadeShape shape = CrossfadeShape::smooth);

    /// Sets the shape.
    void set_shape(CrossfadeShape shape) noexcept { shape_ = shape; }
    /// Gives the shape.
    [[nodiscard]] CrossfadeShape shape() const noexcept { return shape_; }
    /// Sets the names below the two ends. The defaults are "A" and "B".
    void set_labels(std::string a, std::string b);
    /// Shows the position of the crossfader as a line, or hides the line.
    void set_position(std::optional<float> x) noexcept { position_ = x; }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::label; }
    /// Gives "Crossfade curve", or the name from set_accessible_name.
    [[nodiscard]] std::string accessible_name() const override;
    /// Gives the shape: "linear", "fast cut" or "smooth".
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the available width and a height of 112 pixels.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the grid, the two curves, the position and the names.
    void paint(Painter& painter, Context& ctx) const override;

private:
    CrossfadeShape shape_;
    std::string label_a_{"A"};
    std::string label_b_{"B"};
    std::optional<float> position_;
};

/// The kinds of TransportButton.
enum class TransportKind {
    cue,   ///< The Cue button: an amber ring with the word Cue.
    play,  ///< The Play button: an accent disc with a play mark, or a pause mark while the deck plays.
};

/// A round transport button of a deck.
class TransportButton : public Pressable {
public:
    /// Makes a button of a kind with a diameter in pixels.
    explicit TransportButton(TransportKind kind, float diameter = 62);

    /// Shows the pause mark on the Play button, or fills the Cue button while the deck is at its cue point.
    void set_active(bool active) noexcept { active_ = active; }
    /// Tells if the button is active.
    [[nodiscard]] bool active() const noexcept { return active_; }
    /// Gives the kind.
    [[nodiscard]] TransportKind kind() const noexcept { return kind_; }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::button; }
    /// Gives "Cue", "Play" or "Pause".
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the diameter.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the button.
    void paint(Painter& painter, Context& ctx) const override;

private:
    TransportKind kind_;
    float diameter_;
    bool active_{false};
};

}  // namespace dc::ui
