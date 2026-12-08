// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The top of a widget tree: it owns the content, the context, the focus and the pointer state.
/// A window backend owns one Root, sends it the events and paints it when it needs a repaint.

#include <memory>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// The top of a widget tree.
class Root {
public:
    /// Makes a root with a theme. The default font is the built-in Archivo.
    explicit Root(Theme theme, std::shared_ptr<Font> font = Font::builtin());
    /// Frees the content.
    ~Root();
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;

    /// Sets the content widget and gives a reference to it.
    template <class T>
    T& set_content(std::unique_ptr<T> content) {
        T& ref = *content;
        replace_content(std::move(content));
        return ref;
    }

    /// Gives the content widget, or nullptr.
    [[nodiscard]] Widget* content() const noexcept { return content_.get(); }

    /// Gives the context.
    [[nodiscard]] Context& context() noexcept { return ctx_; }

    /// Puts the content in a window of a size, in logical pixels.
    void layout(Size size);

    /// Gives the size from the last layout.
    [[nodiscard]] Size size() const noexcept { return size_; }

    /// Paints the page background, the content and the focus ring. Does a layout first when one is needed.
    void paint(Painter& painter);

    /// Sends a pointer event to the widget under the pointer, or to the widget that has the pointer capture.
    /// Returns true when a widget used the event.
    bool dispatch(const PointerEvent& event);

    /// Sends a key event to the focused widget, then to each of its parents until one uses it. Tab and Shift+Tab
    /// move the focus when no widget uses them.
    /// Returns true when a widget used the event.
    bool dispatch(const KeyEvent& event);

    /// Runs the per-frame animation of all widgets, for example the meter fall-off.
    /// Returns true when the window must be painted again.
    bool tick(double now_seconds);

    /// Gives the focused widget, or nullptr.
    [[nodiscard]] Widget* focused() const noexcept { return focused_; }

    /// Gives the focus to a widget, or removes the focus with nullptr.
    /// keyboard is true when the focus moved with the keyboard; then the focus ring shows.
    void set_focus(Widget* widget, bool keyboard = false);

    /// Moves the focus to the next focusable widget, or to the previous one when backward is true.
    void focus_next(bool backward = false);

    /// Gives the widget under the pointer, or nullptr.
    [[nodiscard]] Widget* hovered() const noexcept { return hovered_; }

    /// Tells if the window must be painted again.
    [[nodiscard]] bool needs_repaint() const noexcept { return ctx_.needs_repaint(); }

private:
    friend class Widget;
    /// Replaces the content widget and resets the focus, hover and capture state.
    void replace_content(std::unique_ptr<Widget> content);
    /// Removes a widget that is being freed from the focus, hover and capture state.
    void forget(Widget* widget) noexcept;
    /// Changes the widget under the pointer and updates the hover flags.
    void set_hovered(Widget* widget);

    Context ctx_;
    std::unique_ptr<Widget> content_;
    Size size_{};
    Widget* focused_{nullptr};
    Widget* hovered_{nullptr};
    Widget* captured_{nullptr};
    bool focus_visible_{false};
};

}  // namespace dc::ui
