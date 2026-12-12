// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Choices: check boxes, radio groups and segmented controls.

#include <functional>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/button.hpp>

namespace dc::ui {

/// A check box with a text on its right.
class CheckBox : public Pressable {
public:
    /// Makes a check box with a text and a start state.
    explicit CheckBox(std::string text, bool checked = false);

    /// Sets the state without a call to the change function.
    void set_checked(bool checked) noexcept { checked_ = checked; }
    /// Tells if the box is checked.
    [[nodiscard]] bool checked() const noexcept { return checked_; }
    /// Sets the function to call when the user changes the state.
    void on_change(std::function<void(bool)> fn) { on_change_ = std::move(fn); }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::check_box; }
    /// Gives the text as the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return text_; }
    /// Gives "checked" or "not checked" for screen readers.
    [[nodiscard]] std::string accessible_value() const override { return checked_ ? "checked" : "not checked"; }
    /// Adds the check state to the accessibility node.
    void describe(AccessNode& node) const override {
        Widget::describe(node);
        node.toggled = checked_;
    }

protected:
    /// Changes the state and calls the functions.
    void activate(Context& ctx) override;
    /// Gives the box, the gap and the text width.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the box and the text.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string text_;
    bool checked_;
    std::function<void(bool)> on_change_;
};

/// A column of radio buttons. One option is selected. The arrow keys move the selection.
class RadioGroup : public Widget {
public:
    /// Makes a group with options and the index of the selected option.
    explicit RadioGroup(std::vector<std::string> options, int selected = 0);

    /// Selects an option without a call to the change function.
    void set_selected(int index) noexcept;
    /// Gives the index of the selected option.
    [[nodiscard]] int selected() const noexcept { return selected_; }
    /// Sets the function to call when the user selects an option.
    void on_change(std::function<void(int)> fn) { on_change_ = std::move(fn); }

    /// The group takes the focus as one stop.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::radio_group; }
    /// Gives the selected option for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the size of the column of options.
    Size measure_content(Context& ctx, Size available) override;
    /// Selects the option under the pointer.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the selection with the arrow keys.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Paints the options.
    void paint(Painter& painter, Context& ctx) const override;

private:
    /// Selects an option from user input and calls the change function when it changed.
    void select(Context& ctx, int index);
    /// Gives the height of one option.
    [[nodiscard]] f32 row_height(const Theme& theme) const noexcept;
    std::vector<std::string> options_;
    int selected_;
    std::function<void(int)> on_change_;
};

/// A row of options in one frame, such as "2 decks | 4 decks | Stems". One option is selected.
class SegmentedControl : public Widget {
public:
    /// Makes a control with options and the index of the selected option.
    explicit SegmentedControl(std::vector<std::string> options, int selected = 0);

    /// Selects an option without a call to the change function.
    void set_selected(int index) noexcept;
    /// Gives the index of the selected option.
    [[nodiscard]] int selected() const noexcept { return selected_; }
    /// Sets the function to call when the user selects an option.
    void on_change(std::function<void(int)> fn) { on_change_ = std::move(fn); }

    /// The control takes the focus as one stop.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::tab_list; }
    /// Gives the selected option for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the widest option times the number of options, and a height of 38 pixels.
    Size measure_content(Context& ctx, Size available) override;
    /// Selects the option under the pointer.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the selection with the left and right arrow keys.
    bool on_key(Context& ctx, const KeyEvent& event) override;
    /// Paints the frame and the options.
    void paint(Painter& painter, Context& ctx) const override;

private:
    /// Selects an option from user input and calls the change function when it changed.
    void select(Context& ctx, int index);
    /// Gives the rectangle of one segment.
    [[nodiscard]] Rect segment(int index) const noexcept;
    std::vector<std::string> options_;
    int selected_;
    std::function<void(int)> on_change_;
};

}  // namespace dc::ui
