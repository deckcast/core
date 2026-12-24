// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The movable panels of a window. The user moves, resizes, hides and locks them.

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/app/page.hpp>
#include <deckcast/app/view_layout.hpp>
#include <deckcast/base/settings.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

namespace dc::app {

/// Shows panels at the places of a view. Each view is one page of the window. All views use the same panels, so a panel
/// that is in two views keeps its state when the view changes.
///
/// The user drags the handle of a panel to move it, and drags the space between two panels to change their size. The
/// arrow keys do the same while the handle has the focus: alone they move the panel, and with Shift they change its
/// size.
class PanelView final : public ui::Widget, public PageHost {
public:
    /// Makes a view with no panels.
    PanelView() = default;

    /// Adds a panel and gives it. id is the fixed name for the settings, with no dot. Set the body of the panel.
    ui::Panel& add_panel(std::string id, const std::string& title);
    /// Adds a view with its default layout. Add the panels first. The first view is on the screen.
    void add_view(ViewLayout layout);

    /// Shows the panels of a view. Gives false when there is no such view.
    bool show(usize index) override;
    /// Gives the number of the view on the screen.
    [[nodiscard]] usize current() const noexcept override { return current_; }
    /// Gives the number of views.
    [[nodiscard]] usize count() const noexcept override { return views_.size(); }

    /// Gives the layout of the view on the screen. There must be a view.
    [[nodiscard]] const ViewLayout& layout() const { return views_.at(current_).layout; }
    /// Gives the ids of all panels, in the order of add_panel.
    [[nodiscard]] std::vector<std::string> panel_ids() const;
    /// Gives a panel, or nullptr.
    [[nodiscard]] ui::Panel* panel(std::string_view id) const noexcept;

    /// Shows or hides a panel in the view on the screen. Does nothing when the layout is locked.
    void set_panel_shown(std::string_view id, bool shown);
    /// Tells if a panel can be in the view on the screen.
    [[nodiscard]] bool has_panel(std::string_view id) const { return !views_.empty() && layout().find(id) != nullptr; }
    /// Puts the default layout back in the view on the screen. Does nothing when the layout is locked.
    void reset();
    /// Stops all changes of the layouts by the user, or permits them again.
    void set_locked(bool locked);
    /// Tells if the user cannot change the layouts.
    [[nodiscard]] bool locked() const noexcept { return locked_; }

    /// Sets the function that runs after the user changed a layout or the lock, for example to save them.
    void on_change(std::function<void()> fn) { on_change_ = std::move(fn); }
    /// Writes the lock and the layouts of all views.
    void save(Settings& to) const;
    /// Reads the lock and the layouts. A view with no or damaged settings keeps its layout. It does not call the
    /// function of on_change.
    void load(const Settings& from);

    /// The space between two panels, in logical pixels.
    static constexpr f32 gap = 12;

protected:
    /// Uses all the space.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Puts the panels at their places.
    void arrange_content(ui::Context& ctx) override;
    /// Paints the edge that a drag would move.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;
    /// Paints the place that a panel goes to when the user releases it.
    void paint_over(ui::Painter& painter, ui::Context& ctx) const override;
    /// Moves the edges between the panels.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) override;

private:
    /// One panel with its id.
    struct Entry {
        std::string id;
        ui::Panel* panel;
    };
    /// The layout of a view, and the layout of the program for reset.
    struct View {
        ViewLayout layout;
        ViewLayout original;
    };
    /// An edge of a panel.
    struct Edge {
        std::string panel;
        LayoutAxis axis{LayoutAxis::x};
        bool end{false};
    };
    /// A panel that the user moves.
    struct Move {
        std::string panel;
        ui::Point grab;       ///< The distance from the corner of the panel to the pointer.
        ui::Point start;      ///< The place of the press.
        bool started{false};  ///< The pointer moved far enough.
        ViewLayout result;    ///< The layout after a release at the present place.
        bool changes{false};  ///< The result is different from the present layout.
    };

    /// Gives the rectangle of a place in the window, without the space around it.
    [[nodiscard]] ui::Rect rect_of(const PanelRect& place) const noexcept;
    /// Gives the size of the view with the space of one panel at the right and at the bottom.
    [[nodiscard]] ui::Size extent() const noexcept;
    /// Gives a position in the window in layout units.
    [[nodiscard]] int unit_at(LayoutAxis axis, f32 position) const noexcept;
    /// Gives the edges near a point in the space between the panels. There is at most one in each direction.
    [[nodiscard]] std::vector<Edge> edges_at(ui::Point p) const;
    /// Moves a panel with the pointer.
    void drag_panel(const std::string& id, ui::Context& ctx, const ui::PointerEvent& event);
    /// Moves a panel or changes its size with the arrow keys. Gives true when it used the key.
    bool panel_key(const std::string& id, ui::Context& ctx, const ui::KeyEvent& event);
    /// Shows the panels of the present layout, asks for a new layout of the window, and tells the owner of a change of
    /// the user.
    void refresh(bool changed);

    std::vector<Entry> panels_;
    std::vector<View> views_;
    usize current_{0};
    bool locked_{false};
    std::function<void()> on_change_;
    std::optional<Move> move_;
    std::vector<Edge> edges_;  ///< The edges that a drag moves, or that the pointer is on.
    bool resizing_{false};     ///< The user drags edges_.
    bool resized_{false};      ///< The drag changed the layout.
};

}  // namespace dc::app
