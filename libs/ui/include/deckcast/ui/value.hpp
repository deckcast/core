// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Controls that set a value from 0 to 1: sliders, knobs and faders.

#include <functional>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// The base of controls with a value from 0 to 1.
/// Keys: arrows change the value by one step (a tenth of a step with Shift), Page Up and Page Down by ten steps,
/// Home and End go to 0 and 1. A double click sets the default value.
class ValueControl : public Widget {
public:
    /// Sets the value, clamped to 0 to 1, without a call to the change function.
    void set_value(f32 value) noexcept;
    /// Gives the value.
    [[nodiscard]] f32 value() const noexcept { return value_; }
    /// Sets the value that a double click gives. A bipolar control fills from this value.
    void set_default(f32 value) noexcept;
    /// Gives the default value.
    [[nodiscard]] f32 default_value() const noexcept { return default_; }
    /// Sets the change of one key step. The default is 0.01.
    void set_step(f32 step) noexcept { step_ = step; }
    /// Makes the fill start at the default value instead of 0, as on EQ knobs and the tempo fader.
    void set_bipolar(bool bipolar) noexcept { bipolar_ = bipolar; }
    /// Tells if the fill starts at the default value.
    [[nodiscard]] bool bipolar() const noexcept { return bipolar_; }
    /// Sets the function to call when the user changes the value.
    void on_change(std::function<void(f32)> fn) { on_change_ = std::move(fn); }

    /// Value controls take the focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::slider; }
    /// Gives the value in percent for screen readers.
    [[nodiscard]] std::string accessible_value() const override;
    /// Adds the value from 0 to 1 and the step to the accessibility node.
    void describe(AccessNode& node) const override;

protected:
    /// Sets the value from user input and calls the change function when it changed.
    void change(Context& ctx, f32 value);
    /// Changes the value with the keyboard.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Sets the value for the set_value action, and runs the other actions with the keys.
    bool on_access_action(Context& ctx, const AccessRequest& request) override;
    /// Sets the default value on a double click. Subclasses call this first.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;

private:
    f32 value_{0};
    f32 default_{0};
    f32 step_{0.01f};
    bool bipolar_{false};
    std::function<void(f32)> on_change_;
};

/// A horizontal slider with a round thumb, such as Master volume.
class Slider : public ValueControl {
public:
    /// Makes a slider with a start value.
    explicit Slider(f32 value = 0);

protected:
    /// Gives a height of 18 pixels and a width of 160 pixels, or the available width.
    Size measure_content(Context& ctx, Size available) override;
    /// Moves the thumb to the pointer while the button is down.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Paints the track, the fill and the thumb.
    void paint(Painter& painter, Context& ctx) const override;
};

/// A rotary knob of the mixer, such as the EQ and gain knobs of Floor.
/// Drag up or down to turn it: 200 pixels go from 0 to 1, or 2000 pixels with Shift.
class Knob : public ValueControl {
public:
    /// Makes a knob with a start value and a diameter.
    explicit Knob(f32 value = 0.5f, f32 diameter = 76);

protected:
    /// Gives the square size.
    Size measure_content(Context& ctx, Size available) override;
    /// Turns the knob with a vertical drag.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Paints the track arc, the value arc, the body and the pointer line.
    void paint(Painter& painter, Context& ctx) const override;

private:
    f32 diameter_;
    f32 drag_start_y_{0};
    f32 drag_start_value_{0};
};

/// The kinds of Fader.
enum class FaderKind {
    channel,     ///< A vertical channel fader: fill from the bottom.
    tempo,       ///< A vertical tempo fader: bipolar, fill from the middle.
    crossfader,  ///< A horizontal crossfader with a center mark and a tall cap.
};

/// A fader with a cap: a channel fader, a tempo fader or a crossfader.
/// For vertical faders, value 1 is at the top.
class Fader : public ValueControl {
public:
    /// Makes a fader of a kind with a start value. length is the travel of the cap in pixels.
    explicit Fader(FaderKind kind = FaderKind::channel, f32 value = 0.75f, f32 length = 170);

    /// Gives the kind.
    [[nodiscard]] FaderKind kind() const noexcept { return kind_; }
    /// Sets the scale marks of a vertical fader, from the top to the bottom, for example "+8%", "+4%", "0", "−4%" and
    /// "−8%" on a tempo fader. The marks are spread evenly along the travel, on the right of the track.
    void set_marks(std::vector<std::string> marks) { marks_ = std::move(marks); }
    /// Gives the scale marks.
    [[nodiscard]] const std::vector<std::string>& marks() const noexcept { return marks_; }

protected:
    /// Gives 34 × length for vertical faders, plus the width of the marks, and length × 30 for the crossfader.
    Size measure_content(Context& ctx, Size available) override;
    /// Moves the cap with the pointer while the button is down.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Paints the track, the fill and the cap.
    void paint(Painter& painter, Context& ctx) const override;

private:
    /// Tells if the fader moves up and down.
    [[nodiscard]] bool vertical() const noexcept { return kind_ != FaderKind::crossfader; }
    /// Gives the value for a cap center at a point.
    [[nodiscard]] f32 value_at(Point p) const noexcept;
    /// Paints the scale marks on the right of the track.
    void paint_marks(Painter& painter, Context& ctx, const Rect& track) const;
    FaderKind kind_;
    f32 length_;
    f32 grab_offset_{0};
    std::vector<std::string> marks_;
};

}  // namespace dc::ui
