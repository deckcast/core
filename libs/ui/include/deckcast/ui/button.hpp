// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Buttons: push buttons, toggle buttons, icon buttons and pads.

#include <functional>
#include <optional>
#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/icon.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A widget that does an action on a click, or on Space or Enter while it has the focus.
class Pressable : public Widget {
public:
    /// Sets the function to call on each click.
    void on_click(std::function<void()> fn) { on_click_ = std::move(fn); }

    /// Pressable widgets take the focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }

protected:
    /// Does the action of the widget. The default calls the click function.
    virtual void activate(Context& ctx);
    /// Clicks when the left button goes up over the widget after it went down on it.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Clicks on Space or Enter.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    std::function<void()> on_click_;
};

/// The look of a Button.
enum class ButtonKind {
    primary,    ///< Accent fill, for the main action of a dialog or a screen: "Start ripping".
    secondary,  ///< Control fill with a border: "Cancel".
};

/// A push button with a text.
class Button : public Pressable {
public:
    /// Makes a button with a text and a look.
    explicit Button(std::string text, ButtonKind kind = ButtonKind::secondary);

    /// Changes the text.
    void set_text(std::string text);
    /// Gives the text.
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::button; }
    /// Gives the text as the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override {
        std::string name = Widget::accessible_name();
        return name.empty() ? text_ : name;
    }

protected:
    /// Gives the text width plus padding, and the control height.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the button.
    void paint(Painter& painter, Context& ctx) const override;

    /// Paints a button face. lit draws the accent border and text of a button that is on.
    void paint_face(Painter& painter, Context& ctx, bool lit) const;

private:
    std::string text_;
    ButtonKind kind_;
};

/// A button that stays on or off, such as Key lock or Quantize. It is lit when it is on.
class ToggleButton : public Button {
public:
    /// Makes a toggle button with a text and a start state.
    explicit ToggleButton(std::string text, bool on = false);

    /// Sets the state without a call to the change function.
    void set_on(bool on) noexcept { on_ = on; }
    /// Tells if the button is on.
    [[nodiscard]] bool on() const noexcept { return on_; }
    /// Sets the function to call when the user changes the state.
    void on_change(std::function<void(bool)> fn) { on_change_ = std::move(fn); }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::toggle; }
    /// Gives "on" or "off" for screen readers.
    [[nodiscard]] std::string accessible_value() const override { return on_ ? "on" : "off"; }
    /// Adds the toggle state to the accessibility node.
    void describe(AccessNode& node) const override {
        Widget::describe(node);
        node.toggled = on_;
    }

protected:
    /// Changes the state and calls the functions.
    void activate(Context& ctx) override;
    /// Paints the button, lit when it is on.
    void paint(Painter& painter, Context& ctx) const override;

private:
    bool on_;
    std::function<void(bool)> on_change_;
};

/// A square button with an icon and no text.
class IconButton : public Pressable {
public:
    /// Makes an icon button. primary gives the accent fill, as on the Play button.
    explicit IconButton(Icon icon, bool primary = false, f32 size = 36);

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::button; }
    /// Gives the icon name, or the name from set_accessible_name.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the square size.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the button and the icon.
    void paint(Painter& painter, Context& ctx) const override;

private:
    Icon icon_;
    bool primary_;
    f32 size_;
};

/// A performance pad of Floor or a desk button of Air: a large button with a title and a detail line.
/// A pad with a color is lit in that color; a pad with no color has the control look.
class Pad : public Pressable {
public:
    /// Makes a pad with a title, a detail text and an optional color.
    Pad(std::string title, std::string detail, std::optional<Color> color = std::nullopt);

    /// Sets the detail text, for example the time of a cue point.
    void set_detail(std::string detail);
    /// Sets or removes the color. A pad with a color is lit.
    void set_color(std::optional<Color> color) noexcept { color_ = color; }
    /// Uses the accent as the color, as on the playing desk button.
    void set_accent(bool accent) noexcept { accent_ = accent; }
    /// Shows the pad as an empty slot: a dashed border and muted text, as on a desk button with no file.
    void set_empty(bool empty) noexcept { empty_ = empty; }
    /// Tells if the pad is an empty slot.
    [[nodiscard]] bool empty() const noexcept { return empty_; }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::button; }
    /// Gives the title as the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return title_; }

protected:
    /// Gives a height of 52 pixels and the width of the longer text.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the pad.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string title_;
    std::string detail_;
    std::optional<Color> color_;
    bool accent_{false};
    bool empty_{false};
};

}  // namespace dc::ui
