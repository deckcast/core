// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The frames that hold the controls of a window: the toolbar, the status bar, panels with a title bar, group
/// boxes, the splitter and notices.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/layout.hpp>
#include <deckcast/ui/popup.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A row of tools below the menu bar, with a line at the bottom. Add buttons, fields and separators in order.
class Toolbar : public Stack {
public:
    /// Makes an empty toolbar.
    Toolbar();

    /// Adds a thin vertical line between groups of tools.
    void add_separator();

    /// Gives Role::toolbar.
    [[nodiscard]] Role role() const noexcept override { return Role::toolbar; }

protected:
    /// Paints the line at the bottom.
    void paint(Painter& painter, Context& ctx) const override;
};

/// A line of status text at the bottom of a window: a message on the left and a summary on the right.
class StatusBar : public Widget {
public:
    /// Makes a status bar with the left and the right text.
    explicit StatusBar(std::string left = {}, std::string right = {});

    /// Changes the text on the left, for example "Ready".
    void set_left(std::string text);
    /// Changes the text on the right, for example "12 of 248 files selected".
    void set_right(std::string text);

    /// Gives the text on the left.
    [[nodiscard]] const std::string& left() const noexcept { return left_; }
    /// Gives the text on the right.
    [[nodiscard]] const std::string& right() const noexcept { return right_; }

    /// Gives Role::status.
    [[nodiscard]] Role role() const noexcept override { return Role::status; }
    /// Gives the two texts.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the width of the two texts and the bar height.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the line at the top and the two texts.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string left_;
    std::string right_;
};

/// The handle on the left of the title bar of a panel that the user can move. The handle does not know the layout: it
/// gives its events to the owner of the panel. A locked handle shows a lock and takes no input.
class PanelGrip final : public Widget {
public:
    /// Makes the handle. title is the name of the panel for screen readers.
    explicit PanelGrip(const std::string& title);

    /// Sets the function that gets each press, move and release of a drag.
    void on_drag(std::function<void(Context&, const PointerEvent&)> fn) { on_drag_ = std::move(fn); }
    /// Sets the function that gets the keys while the handle has the focus. It gives true when it used the key.
    void on_drag_key(std::function<bool(Context&, const KeyEvent&)> fn) { on_drag_key_ = std::move(fn); }

    /// Shows the lock in place of the dots, and stops the input.
    void set_locked(bool locked);
    /// Tells if the handle shows the lock.
    [[nodiscard]] bool locked() const noexcept { return locked_; }

    /// Gives true while the handle is not locked.
    [[nodiscard]] bool focusable() const noexcept override { return !locked_; }
    /// Gives Role::button.
    [[nodiscard]] Role role() const noexcept override { return Role::button; }

    /// The size of the handle, in logical pixels.
    static constexpr f32 size = 22;

protected:
    /// Paints the dots or the lock.
    void paint(Painter& painter, Context& ctx) const override;
    /// Gives the events of a drag with the left button to the owner.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Gives the key to the owner.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    std::function<void(Context&, const PointerEvent&)> on_drag_;
    std::function<bool(Context&, const KeyEvent&)> on_drag_key_;
    bool locked_{false};
    bool dragging_{false};
};

/// A box with a title bar and one body widget, such as the singer rotation of Vox. The title bar can have a menu
/// button on the right, with three dots, and a handle on the left that moves the panel.
class Panel : public Widget {
public:
    /// Makes a panel with a title.
    explicit Panel(std::string title);

    /// Sets the body widget and gives a reference to it.
    template <class T>
    T& set_body(std::unique_ptr<T> body) {
        T& ref = *body;
        set_body_widget(std::move(body));
        return ref;
    }

    /// Sets the items of the menu button. With no items, the panel has no menu button.
    void set_menu(std::vector<MenuItem> items);

    /// Gives the menu button, or nullptr.
    [[nodiscard]] Widget* menu_button() const noexcept { return menu_button_; }

    /// Adds the handle on the first call, and gives it. The panel then clips its content, because the user can make it
    /// smaller than the content.
    PanelGrip& add_grip();
    /// Gives the handle, or nullptr.
    [[nodiscard]] PanelGrip* grip() const noexcept { return grip_; }

    /// Gives the title.
    [[nodiscard]] const std::string& title() const noexcept { return title_; }

    /// Gives Role::group.
    [[nodiscard]] Role role() const noexcept override { return Role::group; }
    /// Gives the title.
    [[nodiscard]] std::string accessible_name() const override { return title_; }

protected:
    /// Gives the size of the title bar and the body.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the body below the title bar, and the menu button in the title bar.
    void arrange_content(Context& ctx) override;
    /// Paints the frame, the title bar and the title.
    void paint(Painter& painter, Context& ctx) const override;
    /// Clips the content of a panel with a handle.
    [[nodiscard]] bool clips_children() const noexcept override { return grip_ != nullptr; }

private:
    /// Replaces the body widget.
    void set_body_widget(std::unique_ptr<Widget> body);
    /// Gives the height of the title bar.
    [[nodiscard]] static f32 bar_height(const Theme& t) noexcept;
    /// Gives the distance from the left edge to the title.
    [[nodiscard]] f32 title_start() const noexcept;

    std::string title_;
    Widget* body_{nullptr};
    Widget* menu_button_{nullptr};
    PanelGrip* grip_{nullptr};
};

/// A frame with a legend in its top border, round a group of controls such as the master volume faders.
class GroupBox : public Widget {
public:
    /// Makes a group box with a legend.
    explicit GroupBox(std::string legend);

    /// Sets the body widget and gives a reference to it.
    template <class T>
    T& set_body(std::unique_ptr<T> body) {
        clear_children();
        return add(std::move(body));
    }

    /// Gives the legend.
    [[nodiscard]] const std::string& legend() const noexcept { return legend_; }

    /// Gives Role::group.
    [[nodiscard]] Role role() const noexcept override { return Role::group; }
    /// Gives the legend.
    [[nodiscard]] std::string accessible_name() const override { return legend_; }

protected:
    /// Gives the size of the body plus the frame and the legend.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the body inside the frame.
    void arrange_content(Context& ctx) override;
    /// Paints the frame with a gap for the legend, and the legend.
    void paint(Painter& painter, Context& ctx) const override;

private:
    std::string legend_;
};

/// Two panes with a bar between them that the user can drag, such as the playlist and the video of Vox.
/// With the keyboard focus on the bar, the arrows move it by 10 logical pixels.
class Splitter : public Widget {
public:
    /// Makes a splitter. A horizontal splitter has the panes side by side, and a vertical one has them one above
    /// the other.
    explicit Splitter(Axis axis = Axis::horizontal);

    /// Sets the first pane (left or top) and gives a reference to it.
    template <class T>
    T& set_first(std::unique_ptr<T> pane) {
        T& ref = *pane;
        set_pane(0, std::move(pane));
        return ref;
    }

    /// Sets the second pane (right or bottom) and gives a reference to it.
    template <class T>
    T& set_second(std::unique_ptr<T> pane) {
        T& ref = *pane;
        set_pane(1, std::move(pane));
        return ref;
    }

    /// Sets the part of the space that the first pane takes, from 0 to 1. The minimum pane size limits it.
    void set_ratio(f32 ratio) noexcept;
    /// Gives the part of the space that the first pane takes.
    [[nodiscard]] f32 ratio() const noexcept { return ratio_; }

    /// Sets the smallest size of each pane along the axis, in logical pixels. The default is 60.
    void set_min_pane(f32 size) noexcept { min_pane_ = size; }

    /// Sets the function that is called when the user moves the bar.
    void on_change(std::function<void(f32)> fn) { on_change_ = std::move(fn); }

    /// Gives the rectangle of the bar, in window coordinates.
    [[nodiscard]] Rect bar() const noexcept;

    /// The width of the bar, in logical pixels.
    static constexpr f32 bar_size = 8;

    /// Gives true: the bar takes the focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::splitter.
    [[nodiscard]] Role role() const noexcept override { return Role::splitter; }
    /// Gives the ratio in percent.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the sizes of the panes plus the bar.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the panes on each side of the bar.
    void arrange_content(Context& ctx) override;
    /// Paints the bar and its grip.
    void paint(Painter& painter, Context& ctx) const override;
    /// Takes the points on the bar, so that the panes do not get them.
    [[nodiscard]] bool takes_point(Point p) const noexcept override;
    /// Moves the bar with the pointer.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the bar with the arrows, Home and End.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    /// Puts a pane in its place in the children.
    void set_pane(usize index, std::unique_ptr<Widget> pane);
    /// Gives the length of the space for the two panes along the axis.
    [[nodiscard]] f32 space() const noexcept;
    /// Moves the bar so that the first pane has a size, and calls the change function.
    void move_to(Context& ctx, f32 first);
    /// Limits a ratio with the minimum pane size.
    [[nodiscard]] f32 clamp_ratio(f32 ratio) const noexcept;

    Axis axis_;
    Widget* panes_[2]{nullptr, nullptr};
    std::function<void(f32)> on_change_;
    f32 ratio_{0.5f};
    f32 min_pane_{60};
    f32 grab_{0};
};

/// The kind of a Notice. It sets the color of the bar on the left.
enum class NoticeKind {
    info,     ///< News: the product color.
    success,  ///< A job that ended well: green.
    warning,  ///< A problem that needs attention: amber.
    error,    ///< A failure: red. Screen readers announce it at once.
};

/// A message in the page with a colored bar on the left: a bold title and one line of detail.
class Notice : public Widget {
public:
    /// Makes a notice.
    Notice(NoticeKind kind, std::string title, std::string detail = {});

    /// Changes the texts.
    void set_text(std::string title, std::string detail = {});

    /// Gives the kind.
    [[nodiscard]] NoticeKind kind() const noexcept { return kind_; }

    /// Gives Role::alert for an error, and Role::status for the other kinds.
    [[nodiscard]] Role role() const noexcept override;
    /// Gives the title and the detail.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Gives the size of the texts plus the padding.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the box, the bar and the texts.
    void paint(Painter& painter, Context& ctx) const override;

private:
    NoticeKind kind_;
    std::string title_;
    std::string detail_;
};

}  // namespace dc::ui
