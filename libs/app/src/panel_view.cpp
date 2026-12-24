// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/app/panel_view.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <utility>

namespace dc::app {

namespace {

/// A drag starts after the pointer moved this distance, so that a click does not move a panel.
constexpr f32 kDragStart = 4.0F;

/// The number of layout units for one press of an arrow key.
constexpr int kKeyStep = 4;

/// Gives the part of a point in one direction.
f32 along(LayoutAxis axis, ui::Point p) noexcept {
    return axis == LayoutAxis::x ? p.x : p.y;
}

/// Writes the ids of views with a space between them.
std::string join_ids(const std::vector<NamedView>& views) {
    std::string out;
    for (const NamedView& v : views) {
        out.append(out.empty() ? "" : " ").append(v.layout.id());
    }
    return out;
}

/// Reads a text of join_ids. It ignores an id with a dot, because the settings cannot have it as one key.
std::vector<std::string> split_ids(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream words(text);
    for (std::string word; words >> word;) {
        if (word.find('.') == std::string::npos) {
            out.push_back(word);
        }
    }
    return out;
}

}  // namespace

/// Connects the handle of the panel. The panel stays hidden until a view shows it.
ui::Panel& PanelView::add_panel(std::string id, const std::string& title) {
    auto& panel = emplace<ui::Panel>(title);
    panel.set_visible(false);
    ui::PanelGrip& grip = panel.add_grip();
    grip.set_locked(locked_);
    grip.on_drag([this, id](ui::Context& ctx, const ui::PointerEvent& e) { drag_panel(id, ctx, e); });
    grip.on_drag_key([this, id](ui::Context& ctx, const ui::KeyEvent& e) { return panel_key(id, ctx, e); });
    panels_.push_back({std::move(id), &panel});
    return panel;
}

/// Keeps a second copy for reset.
void PanelView::add_view(std::string name, const ViewLayout& layout) {
    if (views_.size() >= kMaxViews) {
        return;
    }
    NamedView view{std::move(name), layout};
    add_missing_panels(view.layout);
    originals_.push_back(view);
    views_.push_back(std::move(view));
    if (views_.size() == 1) {
        refresh(false);
    }
}

/// The new list can have panels in a view that this program does not have. They stay in the layout and do nothing.
void PanelView::set_views(std::vector<NamedView> views) {
    std::vector<NamedView> next;
    for (NamedView& v : views) {
        const auto same_id = [&v](const NamedView& other) { return other.layout.id() == v.layout.id(); };
        if (next.size() < kMaxViews && std::ranges::none_of(next, same_id)) {
            add_missing_panels(v.layout);
            next.push_back(std::move(v));
        }
    }
    if (next.empty()) {
        return;
    }
    const std::string shown = views_.empty() ? std::string() : layout().id();
    views_ = std::move(next);
    const auto it = std::ranges::find_if(views_, [&](const NamedView& v) { return v.layout.id() == shown; });
    current_ = it != views_.end() ? static_cast<usize>(it - views_.begin()) : std::min(current_, views_.size() - 1);
    stop_drag();
    refresh(true);
}

/// There are few views, so a search from the start is fast.
const NamedView* PanelView::original(std::string_view id) const noexcept {
    const auto it = std::ranges::find_if(originals_, [id](const NamedView& v) { return v.layout.id() == id; });
    return it == originals_.end() ? nullptr : &*it;
}

/// Lets the user show each panel in each view.
void PanelView::add_missing_panels(ViewLayout& layout) const {
    for (const Entry& e : panels_) {
        layout.add_hidden(e.id);
    }
}

/// Forgets the panel and the edges that the user holds.
void PanelView::stop_drag() {
    move_.reset();
    edges_.clear();
    resizing_ = false;
}

/// Stops a drag, because it belongs to the old view.
bool PanelView::show(usize index) {
    if (index >= views_.size()) {
        return false;
    }
    current_ = index;
    stop_drag();
    refresh(false);
    return true;
}

/// Copies the ids.
std::vector<std::string> PanelView::panel_ids() const {
    std::vector<std::string> out;
    out.reserve(panels_.size());
    for (const Entry& e : panels_) {
        out.push_back(e.id);
    }
    return out;
}

/// Looks at each panel. There are few.
ui::Panel* PanelView::panel(std::string_view id) const noexcept {
    const auto it = std::ranges::find(panels_, id, &Entry::id);
    return it == panels_.end() ? nullptr : it->panel;
}

/// Changes the present layout.
void PanelView::set_panel_shown(std::string_view id, bool shown) {
    if (locked_ || views_.empty()) {
        return;
    }
    ViewLayout& layout = views_[current_].layout;
    if (shown ? layout.show(id) : layout.hide(id)) {
        refresh(true);
    }
}

/// Compares the layout with the layout of the program.
bool PanelView::can_reset() const {
    const NamedView* from = views_.empty() ? nullptr : original(layout().id());
    return from != nullptr && from->layout != layout();
}

/// Copies the layout of the program.
void PanelView::reset() {
    if (!locked_ && can_reset()) {
        views_[current_].layout = original(layout().id())->layout;
        refresh(true);
    }
}

/// Shows the lock in each panel. A drag that runs stops with no change.
void PanelView::set_locked(bool locked) {
    if (locked == locked_) {
        return;
    }
    locked_ = locked;
    stop_drag();
    for (const Entry& e : panels_) {
        e.panel->grip()->set_locked(locked);
    }
    refresh(true);
}

/// A name is in the settings only when it is not the name in the program. Thus a program can change its own names.
void PanelView::save(Settings& to) const {
    to.set("locked", locked_);
    to.set("view_list", join_ids(views_));
    to.set("program_views", join_ids(originals_));
    for (const NamedView& v : views_) {
        const NamedView* from = original(v.layout.id());
        if (from == nullptr || from->name != v.name) {
            to.set("view_names." + v.layout.id(), v.name);
        }
        v.layout.save(to);
    }
}

/// Starts with the views in the list, then adds the views that the program did not have at the last save.
void PanelView::load(const Settings& from) {
    const std::vector<std::string> known = split_ids(from.get_string("program_views", {}));
    std::vector<NamedView> next;
    for (const std::string& id : split_ids(from.get_string("view_list", {}))) {
        const NamedView* own = original(id);
        if (own == nullptr && !id.starts_with(kUserView)) {
            continue;  // A view of a different version of the program.
        }
        next.push_back(own != nullptr ? *own : NamedView{id, ViewLayout(id, {})});
        next.back().name = from.get_string("view_names." + id, next.back().name);
        add_missing_panels(next.back().layout);
        (void)next.back().layout.load(from);
    }
    for (const NamedView& v : originals_) {
        if (std::ranges::find(known, v.layout.id()) == known.end()) {
            next.push_back(v);
        }
    }
    const std::function<void()> on_change = std::exchange(on_change_, {});
    set_views(std::move(next));
    set_locked(from.get_bool("locked", false));
    on_change_ = on_change;
}

/// Changes only the visible flags here. The next layout of the window moves the panels.
void PanelView::refresh(bool changed) {
    for (const Entry& e : panels_) {
        e.panel->set_visible(!views_.empty() && layout().shows(e.id));
    }
    if (root() != nullptr) {
        root()->context().invalidate_layout();
    }
    if (changed && on_change_) {
        on_change_();
    }
}

/// The size does not depend on the panels.
ui::Size PanelView::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return available;
}

/// The last panel of a row has no space after it.
ui::Size PanelView::extent() const noexcept {
    return {bounds().width + gap, bounds().height + gap};
}

/// Rounds the edges and not the sizes, so that two panels with the same edge line up.
ui::Rect PanelView::rect_of(const PanelRect& place) const noexcept {
    const ui::Size size = extent();
    const auto pixel = [](int unit, f32 length) {
        return std::round(static_cast<f32>(unit) * length / static_cast<f32>(kLayoutUnits));
    };
    const f32 x = pixel(place.x, size.width);
    const f32 y = pixel(place.y, size.height);
    return {bounds().x + x, bounds().y + y, std::max(0.0F, pixel(place.end(LayoutAxis::x), size.width) - x - gap),
            std::max(0.0F, pixel(place.end(LayoutAxis::y), size.height) - y - gap)};
}

/// Gives the nearest unit.
int PanelView::unit_at(LayoutAxis axis, f32 position) const noexcept {
    const bool x = axis == LayoutAxis::x;
    const f32 length = x ? extent().width : extent().height;
    if (length <= 0) {
        return 0;
    }
    const f32 from = position - (x ? bounds().x : bounds().y);
    return static_cast<int>(std::lround(from * static_cast<f32>(kLayoutUnits) / length));
}

/// Lays out only the panels on the screen.
void PanelView::arrange_content(ui::Context& ctx) {
    if (views_.empty()) {
        return;
    }
    for (const Entry& e : panels_) {
        if (const PanelPlace* place = layout().find(e.id); place != nullptr && place->shown) {
            e.panel->arrange(ctx, rect_of(place->rect));
        }
    }
}

/// An edge is near when the point is in the space next to it, and between the two ends of the panel.
std::vector<PanelView::Edge> PanelView::edges_at(ui::Point p) const {
    std::vector<Edge> out;
    if (locked_ || views_.empty()) {
        return out;
    }
    for (const LayoutAxis axis : {LayoutAxis::x, LayoutAxis::y}) {
        for (const PanelPlace& place : layout().places()) {
            if (!place.shown) {
                continue;
            }
            const ui::Rect r = rect_of(place.rect);
            const bool x = axis == LayoutAxis::x;
            const f32 position = along(axis, p);
            const f32 from = x ? r.x : r.y;
            const f32 to = x ? r.right() : r.bottom();
            const f32 cross = x ? p.y : p.x;
            const bool beside = cross >= (x ? r.y : r.x) - gap && cross <= (x ? r.bottom() : r.right()) + gap;
            // The border of the view is not an edge that the user can move.
            const bool at_start = position >= from - gap && position <= from && place.rect.start(axis) > 0;
            const bool at_end = position >= to && position <= to + gap && place.rect.end(axis) < kLayoutUnits;
            if (beside && (at_start || at_end)) {
                out.push_back({place.panel, axis, at_end});
                break;
            }
        }
    }
    return out;
}

/// Shows the edge below the pointer, and moves it while the button is down.
bool PanelView::on_pointer(ui::Context& ctx, const ui::PointerEvent& e) {
    if (resizing_) {
        if (e.type == ui::PointerType::move) {
            ViewLayout& layout = views_[current_].layout;
            bool moved = false;
            for (const Edge& edge : edges_) {
                const PanelRect& rect = layout.find(edge.panel)->rect;
                // The middle of the space between two panels is on the edge.
                const int target = unit_at(edge.axis, along(edge.axis, e.position) + gap / 2);
                const int now = edge.end ? rect.end(edge.axis) : rect.start(edge.axis);
                moved = layout.move_edge(edge.panel, edge.axis, edge.end, target - now) || moved;
            }
            if (moved) {
                resized_ = true;
                refresh(false);
            }
            return true;
        }
        if (e.type == ui::PointerType::up) {
            resizing_ = false;
            edges_.clear();
            refresh(std::exchange(resized_, false));  // Save one time, at the end of the drag.
            return true;
        }
        return false;
    }
    if (e.type == ui::PointerType::move) {
        // The panels let their events through to this function, so check that the pointer is between them.
        std::vector<Edge> next = hovered() ? edges_at(e.position) : std::vector<Edge>{};
        if (!next.empty() || !edges_.empty()) {
            ctx.invalidate();
        }
        edges_ = std::move(next);
        return false;
    }
    if (e.type == ui::PointerType::down && e.button == ui::PointerButton::left && hovered()) {
        edges_ = edges_at(e.position);
        resizing_ = !edges_.empty();
        resized_ = false;
        return resizing_;
    }
    return false;
}

/// Paints a bar on each edge below the pointer.
void PanelView::paint(ui::Painter& painter, ui::Context& ctx) const {
    if (!resizing_ && !hovered()) {
        return;
    }
    for (const Edge& edge : edges_) {
        const PanelPlace* place = layout().find(edge.panel);
        const ui::Rect r = rect_of(place->rect);
        const f32 middle = gap / 2;
        const ui::Rect bar = edge.axis == LayoutAxis::x
                                 ? ui::Rect{(edge.end ? r.right() + middle : r.x - middle) - 1.5F, r.y, 3, r.height}
                                 : ui::Rect{r.x, (edge.end ? r.bottom() + middle : r.y - middle) - 1.5F, r.width, 3};
        painter.fill_rect(bar, ctx.theme().colors.accent, 1.5F);
    }
}

/// Computes the layout after a release on each move. Only the release changes the layout of the view.
void PanelView::drag_panel(const std::string& id, ui::Context& ctx, const ui::PointerEvent& e) {
    const PanelPlace* place = views_.empty() ? nullptr : layout().find(id);
    if (place == nullptr || !place->shown) {
        return;
    }
    if (e.type == ui::PointerType::down) {
        const ui::Rect r = rect_of(place->rect);
        move_.emplace(Move{
            .panel = id, .grab = {e.position.x - r.x, e.position.y - r.y}, .start = e.position, .result = layout()});
        return;
    }
    if (!move_) {
        return;
    }
    if (e.type == ui::PointerType::up) {
        const Move done = std::move(*move_);
        move_.reset();
        if (done.changes) {
            views_[current_].layout = done.result;
            refresh(true);
        }
        ctx.invalidate();
        return;
    }
    move_->started =
        move_->started || std::hypot(e.position.x - move_->start.x, e.position.y - move_->start.y) >= kDragStart;
    if (!move_->started) {
        return;
    }
    move_->result = layout();
    move_->changes = move_->result.drop(id, unit_at(LayoutAxis::x, e.position.x - move_->grab.x),
                                        unit_at(LayoutAxis::y, e.position.y - move_->grab.y),
                                        unit_at(LayoutAxis::x, e.position.x), unit_at(LayoutAxis::y, e.position.y));
    ctx.invalidate();
}

/// Paints the new place of each panel that the release moves.
void PanelView::paint_over(ui::Painter& painter, ui::Context& ctx) const {
    if (!move_ || !move_->started) {
        return;
    }
    const ui::Color accent = ctx.theme().colors.accent;
    for (const PanelPlace& next : move_->result.places()) {
        const PanelPlace* now = layout().find(next.panel);
        if (next.panel != move_->panel && next == *now) {
            continue;
        }
        const ui::Rect r = rect_of(next.rect);
        painter.fill_rect(r, accent.with_alpha(next.panel == move_->panel ? 0.24F : 0.10F), 8);
        painter.stroke_rect(r.inset(1), ui::Stroke{accent, 2}, 8);
    }
}

/// Esc stops a drag with the pointer.
bool PanelView::panel_key(const std::string& id, ui::Context& ctx, const ui::KeyEvent& e) {
    if (e.type != ui::KeyType::down || views_.empty() || !layout().shows(id)) {
        return false;
    }
    if (e.key == ui::Key::escape && move_) {
        move_.reset();
        ctx.invalidate();
        return true;
    }
    const bool horizontal = e.key == ui::Key::left || e.key == ui::Key::right;
    if ((!horizontal && e.key != ui::Key::up && e.key != ui::Key::down) || (e.modifiers & ~ui::mod_shift) != 0) {
        return false;
    }
    move_.reset();
    ViewLayout& layout = views_[current_].layout;
    const LayoutAxis axis = horizontal ? LayoutAxis::x : LayoutAxis::y;
    const int step = e.key == ui::Key::left || e.key == ui::Key::up ? -kKeyStep : kKeyStep;
    const PanelRect rect = layout.find(id)->rect;
    bool changed = false;
    if ((e.modifiers & ui::mod_shift) != 0) {
        // The last panel of a row changes its size with its other edge.
        changed = layout.move_edge(id, axis, rect.end(axis) < kLayoutUnits, step);
    } else {
        // A panel with a neighbor on that side changes places with it. Else it moves in the free space.
        const int beyond = step < 0 ? rect.start(axis) - 1 : rect.end(axis);
        const int middle_x = rect.x + rect.width / 2;
        const int middle_y = rect.y + rect.height / 2;
        const int px = horizontal ? beyond : middle_x;
        const int py = horizontal ? middle_y : beyond;
        if (layout.at(px, py) != nullptr) {
            changed = layout.drop(id, rect.x, rect.y, px, py);
        } else {
            changed =
                layout.drop(id, rect.x + (horizontal ? step : 0), rect.y + (horizontal ? 0 : step), middle_x, middle_y);
        }
    }
    if (changed) {
        refresh(true);
    }
    return true;
}

}  // namespace dc::app
