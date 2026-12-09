// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The top of a widget tree: it owns the content, the context, the focus and the pointer state.
/// A window backend owns one Root, sends it the events and paints it when it needs a repaint.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <deckcast/ui/context.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// Where a popup goes, next to its anchor rectangle. A popup that does not fit moves to the other side, and stays
/// in the window.
enum class Placement {
    below,      ///< Below the anchor, with the left edges in line. Menus and drop-down lists.
    above,      ///< Above the anchor, with the left edges in line.
    below_end,  ///< Below the anchor, with the right edges in line. Menus of buttons at the right of a bar.
    right,      ///< On the right of the anchor, with the top edges in line. Submenus.
    center,     ///< In the middle of the window. Dialogs.
};

/// How Root shows a popup.
struct PopupOptions {
    Rect anchor;                            ///< The rectangle to put the popup next to, in window coordinates.
    Placement placement{Placement::below};  ///< The side of the anchor.
    bool modal{false};                      ///< Blocks input to the widgets below and dims them. Dialogs.
    bool takes_focus{true};                 ///< Moves the focus to the first focusable widget of the popup.
    float gap{4};                           ///< The space between the anchor and the popup.
    std::function<void()> on_close;         ///< Called when the popup closes, for any reason.
};

/// The state of text input that the window gives to the input method of the system.
struct TextInputState {
    bool active{false};            ///< A widget that takes text has the focus, so the input method is on.
    Rect caret;                    ///< The caret of that widget, in window coordinates.
    const Widget* owner{nullptr};  ///< The widget that takes the text, or nullptr.
    std::uint32_t resets{0};       ///< Goes up each time a widget asks the input method to drop its composition.

    /// Compares all fields.
    friend bool operator==(const TextInputState& a, const TextInputState& b) noexcept = default;
};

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

    /// Sends text that an input method composes to the focused widget. Returns true when the widget used it.
    bool dispatch(const CompositionEvent& event);

    /// Sends a drag of files to the nearest widget under the position, from the widget at the point up, that takes
    /// dropped files. On the drop, that widget gets the files. Returns true when a widget takes the files at this
    /// position, so that the window can tell the other program if a drop is possible.
    bool dispatch(const FileDropEvent& event);

    /// Gives the widget that a drag of files is over now and that takes the files, or nullptr.
    [[nodiscard]] Widget* drop_target() const noexcept { return drop_target_; }

    /// Gives the state of text input: if the focused widget takes text, and where its caret is.
    [[nodiscard]] TextInputState text_input();

    /// Runs an action from assistive technology on the widget with an id. Returns true when the widget did it.
    bool perform(const AccessRequest& request);

    /// Finds the widget with an accessibility id in the content and the popups, or gives nullptr.
    [[nodiscard]] Widget* find_access(AccessId id) const noexcept;

    /// Tells if the popup at an index is modal.
    [[nodiscard]] bool popup_modal(std::size_t index) const noexcept { return popups_[index].options.modal; }

    /// Asks the input method to drop the text that it composes. A widget calls it when the user moves the caret
    /// with the pointer during a composition.
    void cancel_composition() noexcept { ++composition_resets_; }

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

    // --- Popups -------------------------------------------------------------------------

    /// Shows a widget above the content: a menu, a drop-down list, a tooltip or a dialog. Root owns it until it
    /// closes. A press outside all popups closes the popups that are not modal, and Esc closes the top popup.
    template <class T>
    T& open_popup(std::unique_ptr<T> popup, PopupOptions options) {
        T& ref = *popup;
        add_popup(std::move(popup), std::move(options));
        return ref;
    }

    /// Closes a popup and all popups above it. The widgets are freed after the current event, so a popup can close
    /// itself from its own event function. The focus goes back to the widget that had it before the popup opened.
    void close_popup(Widget* popup);

    /// Closes all popups.
    void close_popups();

    /// Gives the number of open popups.
    [[nodiscard]] std::size_t popup_count() const noexcept { return popups_.size(); }

    /// Gives an open popup by index, from the bottom.
    [[nodiscard]] Widget& popup(std::size_t index) const noexcept { return *popups_[index].widget; }

    /// Tells if a widget is an open popup or is in one.
    [[nodiscard]] bool in_popup(const Widget* widget) const noexcept;

    /// The time that the pointer must rest on a widget before its tooltip shows, in seconds.
    static constexpr double tooltip_delay = 0.6;

private:
    friend class Widget;
    /// Replaces the content widget and resets the focus, hover and capture state.
    void replace_content(std::unique_ptr<Widget> content);
    /// Removes a widget that is being freed from the focus, hover and capture state.
    void forget(Widget* widget) noexcept;
    /// Changes the widget under the pointer and updates the hover flags.
    void set_hovered(Widget* widget);

    /// One open popup.
    struct Popup {
        std::unique_ptr<Widget> widget;
        PopupOptions options;
        Widget* restore_focus{nullptr};
        bool tooltip{false};
    };

    /// Adds a popup on top, lays it out and moves the focus into it.
    void add_popup(std::unique_ptr<Widget> popup, PopupOptions options);
    /// Puts a popup next to its anchor, inside the window.
    void place_popup(Popup& p);
    /// Gives the widget under a point: in the top popup that holds the point, else in the content. A modal popup
    /// hides the widgets below it. layer gets the popup index of the result, the index of the modal popup that hid
    /// the point, or -1 for the content.
    [[nodiscard]] Widget* hit(Point p, std::ptrdiff_t& layer) const noexcept;
    /// Gives the index of the open popup that holds a widget, or -1 when the widget is in the content or is null.
    [[nodiscard]] std::ptrdiff_t layer_of(const Widget* widget) const noexcept;
    /// Closes the popups from an index up to the top.
    void close_from(std::size_t index);
    /// Closes the tooltip, when one shows.
    void close_tooltip();
    /// Paints the focus ring around the focused widget.
    void paint_focus_ring(Painter& painter) const;
    /// Changes the widget that a drag of files is over, and its flag.
    void set_drop_target(Widget* widget) noexcept;
    /// Frees the popups that closed during the last event.
    void free_closed() noexcept;
    /// Starts the tooltip timer for the hovered widget, or closes the shown tooltip.
    void update_tooltip();
    /// Gives the nearest widget from the hovered widget up that has a tooltip.
    [[nodiscard]] Widget* tooltip_owner() const noexcept;

    Context ctx_;
    std::unique_ptr<Widget> content_;
    Size size_{};
    Widget* focused_{nullptr};
    Widget* hovered_{nullptr};
    Widget* captured_{nullptr};
    Widget* drop_target_{nullptr};
    bool focus_visible_{false};
    std::vector<Popup> popups_;
    std::vector<std::unique_ptr<Widget>> closed_;
    Widget* tooltip_for_{nullptr};
    double tooltip_since_{0};
    std::uint32_t composition_resets_{0};
};

}  // namespace dc::ui
