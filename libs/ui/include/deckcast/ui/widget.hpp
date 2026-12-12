// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of all widgets: the widget tree, layout, painting, input and accessibility.

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/access.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/event.hpp>
#include <deckcast/ui/geometry.hpp>
#include <deckcast/ui/painter.hpp>

namespace dc::ui {

class Root;

/// The role of a widget for screen readers. The names follow the AccessKit roles.
enum class Role {
    none,         ///< A container or decoration with no role.
    label,        ///< Static text.
    button,       ///< A push button.
    toggle,       ///< A button that stays on or off.
    check_box,    ///< A check box.
    radio,        ///< One option of a radio group.
    radio_group,  ///< A group of radio buttons.
    slider,       ///< A slider, fader or knob.
    meter,        ///< A level meter.
    progress,     ///< A progress bar.
    tab_list,     ///< A segmented control or a tab bar.
    group,        ///< A card or a group box.
    text_field,   ///< A field for one line of text.
    text_area,    ///< A field for several lines of text.
    scroll_view,  ///< An area that scrolls its content.
    list,         ///< A list of rows.
    table,        ///< A table of rows and columns.
    tree,         ///< A tree of rows.
    menu,         ///< A popup menu.
    menu_bar,     ///< A bar of menu titles.
    combo_box,    ///< A drop-down list.
    dialog,       ///< A modal dialog.
    tooltip,      ///< A tooltip.
    toolbar,      ///< A row of tools.
    status,       ///< A status bar or a status message.
    alert,        ///< An urgent message.
    splitter,     ///< The bar between two panes.
    grid,         ///< A grid of cells, such as a calendar.
    image,        ///< A picture, such as a cover.
};

/// The base class of all widgets.
/// Positions are in logical pixels from the top-left of the window.
class Widget {
public:
    /// Makes an empty widget with a new accessibility id.
    Widget();
    /// Frees the widget and its children, and tells Root to forget it.
    virtual ~Widget();
    Widget(const Widget&) = delete;
    Widget& operator=(const Widget&) = delete;

    // --- Tree ---------------------------------------------------------------------------

    /// Adds a child at the end and gives a reference to it.
    template <class T>
    T& add(std::unique_ptr<T> child) {
        T& ref = *child;
        adopt(std::move(child));
        return ref;
    }

    /// Makes a child of type T at the end and gives a reference to it.
    template <class T, class... Args>
    T& emplace(Args&&... args) {
        return add(std::make_unique<T>(std::forward<Args>(args)...));
    }

    /// Removes all children.
    void clear_children() noexcept;

    /// Takes a child out of the widget and gives it to the caller, or gives nullptr when it is not a child. Root
    /// forgets the focus, hover and capture in the child first.
    std::unique_ptr<Widget> remove_child(Widget* child) noexcept;

    /// Gives the parent, or nullptr for the top widget.
    [[nodiscard]] Widget* parent() const noexcept { return parent_; }

    /// Gives the Root that shows the widget, or nullptr when the widget is not in a window.
    [[nodiscard]] Root* root() const noexcept { return root_; }

    /// Gives the children in order.
    [[nodiscard]] std::span<const std::unique_ptr<Widget>> children() const noexcept { return children_; }

    // --- Layout -------------------------------------------------------------------------

    /// Gives the size that the widget wants. available is the space that the parent can give.
    /// Widgets with a fixed size give that size.
    [[nodiscard]] Size measure(Context& ctx, Size available);

    /// Puts the widget, and then its children, in a rectangle.
    void arrange(Context& ctx, const Rect& r);

    /// Gives the rectangle that the last arrange gave.
    [[nodiscard]] const Rect& bounds() const noexcept { return bounds_; }

    /// Sets a fixed size. A value of 0 in a dimension means "use the measured value".
    void set_fixed_size(Size size) noexcept { fixed_ = size; }

    /// Gives the fixed size.
    [[nodiscard]] Size fixed_size() const noexcept { return fixed_; }

    /// Sets how much of the free space of a Stack the widget takes. 0 means none.
    void set_flex(f32 flex) noexcept { flex_ = flex; }

    /// Gives the flex value.
    [[nodiscard]] f32 flex() const noexcept { return flex_; }

    // --- Painting -----------------------------------------------------------------------

    /// Paints the widget and then its children. Hidden widgets paint nothing.
    void paint_tree(Painter& painter, Context& ctx) const;

    // --- State --------------------------------------------------------------------------

    /// Shows or hides the widget. A hidden widget takes no space and gets no input.
    void set_visible(bool visible) noexcept { visible_ = visible; }

    /// Tells if the widget is visible.
    [[nodiscard]] bool visible() const noexcept { return visible_; }

    /// Enables or disables the widget. A disabled widget gets no input and is drawn dim.
    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }

    /// Tells if the widget and all its parents are enabled.
    [[nodiscard]] bool enabled() const noexcept;

    /// Tells if the pointer is over the widget.
    [[nodiscard]] bool hovered() const noexcept { return hovered_; }

    /// Sets the tooltip: a short help text that shows below the widget after the pointer rests on it.
    void set_tooltip(std::string text) { tooltip_ = std::move(text); }
    /// Gives the tooltip, or an empty text.
    [[nodiscard]] const std::string& tooltip() const noexcept { return tooltip_; }

    /// Sets the function that opens the context menu of the widget. Root calls it on a right press, and on the
    /// Menu key or Shift+F10 while the widget or a child has the focus. The point is in window coordinates.
    void set_context_menu(std::function<void(Context&, Point)> open) { context_menu_ = std::move(open); }

    /// Sets the function that gets files that the user drops on the widget or on a child, from a file manager or
    /// another program. While a drag of files is over the widget, Root draws a ring around it.
    void on_drop_files(std::function<void(Context&, const std::vector<std::filesystem::path>&)> fn) {
        drop_files_ = std::move(fn);
    }
    /// Tells if the widget takes dropped files.
    [[nodiscard]] bool accepts_drop() const noexcept { return static_cast<bool>(drop_files_); }
    /// Tells if a drag of files is over the widget now.
    [[nodiscard]] bool drop_hovered() const noexcept { return drop_hovered_; }

    /// Tells if a pointer button went down on the widget and is still down.
    [[nodiscard]] bool pressed() const noexcept { return pressed_; }

    /// Tells if the widget has the keyboard focus.
    [[nodiscard]] bool focused() const noexcept { return focused_; }

    /// Tells if the widget takes text from the keyboard and from input methods. The window turns the input method
    /// on only while such a widget has the focus. The default is false.
    [[nodiscard]] virtual bool takes_text() const noexcept { return false; }

    /// Gives the caret in window coordinates. The input method shows its candidate window next to it. The default is
    /// the bounds of the widget.
    [[nodiscard]] virtual Rect caret_rect(Context& ctx) const;

    /// Tells if the widget can take the keyboard focus. The default is false.
    [[nodiscard]] virtual bool focusable() const noexcept { return false; }

    /// Finds the deepest visible widget at a point, or nullptr.
    [[nodiscard]] Widget* hit_test(Point p) noexcept;

    // --- Accessibility ------------------------------------------------------------------

    /// Gives the role for screen readers.
    [[nodiscard]] virtual Role role() const noexcept { return Role::none; }

    /// Gives the name for screen readers. The default is the name from set_accessible_name.
    [[nodiscard]] virtual std::string accessible_name() const { return accessible_name_; }

    /// Gives the value for screen readers, for example "75%". The default is empty.
    [[nodiscard]] virtual std::string accessible_value() const { return {}; }

    /// Sets the name for screen readers, for a widget with no visible text.
    void set_accessible_name(std::string name) { accessible_name_ = std::move(name); }

    /// Gives the id of the widget in the accessibility tree. It stays the same for the life of the widget.
    [[nodiscard]] AccessId access_id() const noexcept { return access_id_; }

    /// Fills the accessibility node of the widget: the role, the name, the value, the bounds and the states. The
    /// children come from the tree. Widgets with a toggle state or a number add them.
    virtual void describe(AccessNode& node) const;

protected:
    /// Moves a widget and all its children by a distance, without a new layout. A scroll view uses it when only
    /// the scroll position changes.
    static void translate(Widget& widget, Point delta) noexcept;

    /// Gives the size that the content wants. The default is the largest child size.
    [[nodiscard]] virtual Size measure_content(Context& ctx, Size available);

    /// Puts the children in the bounds. The default gives each child the full bounds.
    virtual void arrange_content(Context& ctx);

    /// Paints the widget itself, below its children. The default paints nothing.
    virtual void paint(Painter& painter, Context& ctx) const;

    /// Handles a pointer event. Returns true when the widget used the event. The default uses nothing.
    virtual bool on_pointer(Context& ctx, const PointerEvent& event);

    /// Handles a key event while the widget has the focus. Returns true when the widget used it.
    virtual bool on_key(Context& ctx, const KeyEvent& event);

    /// Runs an action that assistive technology asks for. Returns true when the widget did it. The default gives
    /// the focus, clicks with the Space key, increments and decrements with the Up and Down keys, and opens the
    /// context menu.
    virtual bool on_access_action(Context& ctx, const AccessRequest& request);

    /// Handles text that an input method composes while the widget has the focus. Returns true when the widget used
    /// it. The default uses nothing.
    virtual bool on_composition(Context& ctx, const CompositionEvent& event);

    /// Opens the context menu at a point in window coordinates. Returns true when a menu opened. The default calls
    /// the function from set_context_menu.
    virtual bool on_context_menu(Context& ctx, Point p);

    /// Is called on each frame from Root::tick. Returns true when the widget must be painted again.
    virtual bool on_tick(Context& ctx);

    /// Tells if a point must go to this widget and not to its children, for example on a scroll bar that is over the
    /// content. hit_test calls it before it looks at the children. The default is false.
    [[nodiscard]] virtual bool takes_point(Point p) const noexcept;

    /// Tells if paint_tree clips the children to the bounds of this widget. The default is false.
    [[nodiscard]] virtual bool clips_children() const noexcept { return false; }

    /// Paints over the children, for example a scroll bar. The default paints nothing.
    virtual void paint_over(Painter& painter, Context& ctx) const;

    /// Moves the content so that a rectangle in window coordinates is visible. Root calls it on each parent of a
    /// widget that gets the keyboard focus. The default does nothing.
    virtual void reveal(Context& ctx, const Rect& r);

private:
    /// Paints the widget and the children that touch the visible area. A null area means no limit.
    void paint_visible(Painter& painter, Context& ctx, const Rect* visible) const;

    friend class Root;
    /// Adds a child at the end.
    void adopt(std::unique_ptr<Widget> child);
    /// Sets the Root of this widget and of all its children.
    void attach(Root* root) noexcept;
    /// Tells Root to forget this widget and all its children.
    void forget_tree() noexcept;

    Widget* parent_{nullptr};
    Root* root_{nullptr};
    std::vector<std::unique_ptr<Widget>> children_;
    Rect bounds_{};
    Size fixed_{};
    f32 flex_{0};
    std::string accessible_name_;
    AccessId access_id_;
    std::string tooltip_;
    std::function<void(Context&, Point)> context_menu_;
    std::function<void(Context&, const std::vector<std::filesystem::path>&)> drop_files_;
    bool visible_{true};
    bool enabled_{true};
    bool hovered_{false};
    bool pressed_{false};
    bool focused_{false};
    bool drop_hovered_{false};
};

}  // namespace dc::ui
