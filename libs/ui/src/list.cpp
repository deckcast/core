// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/ui/list.hpp>

#include <algorithm>
#include <cmath>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/context.hpp>
#include <deckcast/ui/painter.hpp>

#include "draw_util.hpp"

namespace dc::ui {

namespace {

/// The vertical space above and below the text of a row.
constexpr f32 kRowPadY = 8;
/// The space on the right of the rows for the scroll bar, when the rows scroll.
constexpr f32 kBarSpace = 14;
/// The width of the accent bar on the left of a selected row.
constexpr f32 kSelectBar = 3;
/// The indent of each tree level.
constexpr f32 kIndent = 20;
/// The side of the tree arrow and icon.
constexpr f32 kIconSide = 14;
/// The space between the arrow, the icon and the text of a tree row.
constexpr f32 kIconGap = 8;
/// The space on the left and right of a tree row.
constexpr f32 kTreePadX = 8;

/// Tells if the shortcut modifier is held: Ctrl, or Command on macOS.
bool shortcut(u8 modifiers) noexcept {
    return (modifiers & (mod_control | mod_super)) != 0;
}

}  // namespace

// --- RowList::Body ----------------------------------------------------------------------

/// The content of the scroll view: a widget as tall as all rows, that paints only the rows in view.
class RowList::Body final : public Widget {
public:
    /// Stores the list that owns the body.
    explicit Body(RowList& list) : list_(list) {}

    /// Gives the hovered row, or no_row when the pointer is not on the body.
    [[nodiscard]] usize hover_row() const noexcept { return hovered() ? hover_ : no_row; }

protected:
    /// Gives the available width and the height of all rows.
    Size measure_content(Context& ctx, Size available) override {
        const f32 rh = list_.row_height(ctx.theme());
        return {available.width, rh * static_cast<f32>(list_.row_count())};
    }

    /// Paints the rows that touch the visible part of the view.
    void paint(Painter& p, Context& ctx) const override {
        const Rect& b = bounds();
        const Rect visible = parent() != nullptr ? b.intersect(parent()->bounds()) : b;
        const usize count = list_.row_count();
        if (visible.empty() || count == 0) {
            return;
        }
        const f32 rh = list_.row_height(ctx.theme());
        const auto first = static_cast<usize>(std::max(0.0f, std::floor((visible.y - b.y) / rh)));
        const auto last = std::min(count, static_cast<usize>(std::ceil((visible.bottom() - b.y) / rh)));
        const f32 width = list_.content_width();
        const bool focused = list_.focused();
        for (usize row = first; row < last; ++row) {
            const Rect r{b.x, b.y + static_cast<f32>(row) * rh, width, rh};
            RowState s;
            s.selected = list_.is_selected(row);
            s.cursor = focused && row == list_.cursor_;
            s.hovered = row == hover_row();
            list_.paint_row(p, ctx, row, r, s);
        }
    }

    /// Finds the row under the pointer and gives the event to the list.
    bool on_pointer(Context& ctx, const PointerEvent& e) override {
        const f32 rh = list_.row_height(ctx.theme());
        const f32 y = e.position.y - bounds().y;
        const usize count = list_.row_count();
        const usize row = (y < 0 || rh <= 0) ? no_row : std::min(static_cast<usize>(y / rh), count == 0 ? 0 : count);
        const usize hit = row < count ? row : no_row;
        if (e.type == PointerType::move) {
            if (hit != hover_) {
                hover_ = hit;
                ctx.invalidate();
            }
            return false;
        }
        return list_.row_pointer(ctx, hit, e);
    }

private:
    RowList& list_;
    usize hover_{no_row};
};

// --- RowList ----------------------------------------------------------------------------

/// Makes an empty list with a scroll view that holds the body.
RowList::RowList(SelectionMode mode) : mode_(mode) {
    view_ = &add(std::make_unique<ScrollView>());
    body_ = &view_->set_content(std::make_unique<Body>(*this));
}

/// Resizes the selection to the rows, clears it when the number changed, and asks for a new layout.
void RowList::rows_changed(Context& ctx) {
    const usize count = row_count();
    if (selected_.size() != count) {
        selected_.assign(count, 0);
        cursor_ = anchor_ = no_row;
        selection_changed(ctx);
    }
    ctx.invalidate_layout();
}

/// Tells if a row is selected.
bool RowList::is_selected(usize row) const noexcept {
    return row < selected_.size() && selected_[row] != 0;
}

/// Gives the selected rows in order.
std::vector<usize> RowList::selected_rows() const {
    std::vector<usize> rows;
    for (usize i = 0; i < selected_.size(); ++i) {
        if (selected_[i] != 0) {
            rows.push_back(i);
        }
    }
    return rows;
}

/// Selects one row, puts the cursor on it and scrolls it into view.
void RowList::select(Context& ctx, usize row) {
    selected_.assign(row_count(), 0);
    if (row < selected_.size()) {
        selected_[row] = 1;
        cursor_ = anchor_ = row;
        scroll_to_row(ctx, row);
    } else {
        cursor_ = anchor_ = no_row;
    }
    selection_changed(ctx);
}

/// Selects one row and puts the cursor on it, with no scroll and no call to the selection function.
void RowList::preselect(usize row) {
    selected_.assign(row_count(), 0);
    if (row < selected_.size()) {
        selected_[row] = 1;
        cursor_ = anchor_ = row;
    }
}

/// Scrolls by the smallest distance that shows the row.
void RowList::scroll_to_row(Context& ctx, usize row) {
    if (row >= row_count()) {
        return;
    }
    const f32 rh = row_height(ctx.theme());
    const f32 top = static_cast<f32>(row) * rh;
    const f32 height = view_->bounds().height;
    const f32 offset = view_->offset();
    if (top < offset) {
        view_->scroll_to(ctx, top);
    } else if (top + rh > offset + height) {
        view_->scroll_to(ctx, top + rh - height);
    }
}

/// Gives the number of selected rows.
std::string RowList::accessible_value() const {
    const auto n = std::count(selected_.begin(), selected_.end(), u8{1});
    return std::to_string(n) + " of " + std::to_string(row_count()) + " selected";
}

/// Gives the body text with padding above and below.
f32 RowList::row_height(const Theme& theme) const noexcept {
    return std::round(theme.metrics.body_size * 1.2f + 2 * kRowPadY);
}

/// Gives no header.
f32 RowList::header_height(const Theme&) const noexcept {
    return 0;
}

/// Paints no header.
void RowList::paint_header(Painter&, Context&, const Rect&) const {}

/// Uses no header event.
bool RowList::on_header_pointer(Context&, const PointerEvent&, const Rect&) {
    return false;
}

/// Uses no row click.
bool RowList::on_row_click(Context&, usize, Point) {
    return false;
}

/// Uses no other key.
bool RowList::on_row_key(Context&, const KeyEvent&) {
    return false;
}

/// Gives the bounds below the header.
Rect RowList::rows_area(const Theme& theme) const noexcept {
    const Rect& b = bounds();
    const f32 h = std::min(header_height(theme), b.height);
    return {b.x, b.y + h, b.width, b.height - h};
}

/// Gives the width for the rows: the bounds, without the scroll bar space when the rows scroll.
f32 RowList::content_width() const noexcept {
    const f32 w = bounds().width;
    return view_->max_offset() > 0 ? std::max(0.0f, w - kBarSpace) : w;
}

/// Gives the available width, and the header plus all rows, up to the available height.
Size RowList::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    const f32 rows = row_height(t) * static_cast<f32>(row_count());
    return {available.width, std::min(available.height, header_height(t) + rows)};
}

/// Makes the selection as long as the rows, and puts the scroll view below the header.
void RowList::arrange_content(Context& ctx) {
    if (selected_.size() != row_count()) {
        selected_.assign(row_count(), 0);
        cursor_ = anchor_ = no_row;
    }
    view_->arrange(ctx, rows_area(ctx.theme()));
}

/// Paints the header.
void RowList::paint(Painter& p, Context& ctx) const {
    const Theme& t = ctx.theme();
    const f32 h = header_height(t);
    if (h > 0) {
        paint_header(p, ctx, {bounds().x, bounds().y, bounds().width, h});
    }
}

/// Sends events on the header to on_header_pointer.
bool RowList::on_pointer(Context& ctx, const PointerEvent& e) {
    const Theme& t = ctx.theme();
    const Rect header{bounds().x, bounds().y, bounds().width, header_height(t)};
    if (header.height > 0 &&
        (header.contains(e.position) || e.type == PointerType::up || e.type == PointerType::move)) {
        return on_header_pointer(ctx, e, header);
    }
    return false;
}

/// Handles a press on a row: the click function of the subclass, then the selection, then activation on a double
/// click.
bool RowList::row_pointer(Context& ctx, usize row, const PointerEvent& e) {
    if (e.type != PointerType::down || e.button != PointerButton::left) {
        return e.type == PointerType::up;
    }
    if (row == no_row) {
        return true;
    }
    if (on_row_click(ctx, row, e.position)) {
        return true;
    }
    if (mode_ == SelectionMode::multiple && (e.modifiers & mod_shift) != 0 && anchor_ != no_row) {
        cursor_ = row;
        select_range(anchor_, row);
        selection_changed(ctx);
    } else if (mode_ == SelectionMode::multiple && shortcut(e.modifiers)) {
        selected_[row] = selected_[row] != 0 ? 0 : 1;
        cursor_ = anchor_ = row;
        selection_changed(ctx);
    } else {
        move_cursor(ctx, row, false);
    }
    if (e.clicks >= 2 && on_activate_) {
        on_activate_(row);
    }
    return true;
}

/// Moves the cursor to a row. With extend, the selection goes from the anchor to the row; without it, only the row
/// is selected.
void RowList::move_cursor(Context& ctx, usize row, bool extend) {
    const usize count = row_count();
    if (count == 0) {
        return;
    }
    row = std::min(row, count - 1);
    cursor_ = row;
    if (extend && mode_ == SelectionMode::multiple && anchor_ != no_row) {
        select_range(anchor_, row);
    } else {
        anchor_ = row;
        selected_.assign(count, 0);
        selected_[row] = 1;
    }
    scroll_to_row(ctx, row);
    selection_changed(ctx);
}

/// Selects the rows from one index to another, both included, and no other rows.
void RowList::select_range(usize from, usize to) {
    selected_.assign(row_count(), 0);
    const usize lo = std::min(from, to);
    const usize hi = std::min(std::max(from, to), selected_.size() - 1);
    std::fill(selected_.begin() + static_cast<ssize>(lo), selected_.begin() + static_cast<ssize>(hi) + 1, u8{1});
}

/// Calls the selection function and asks for a repaint.
void RowList::selection_changed(Context& ctx) {
    ctx.invalidate();
    if (on_selection_change_) {
        on_selection_change_();
    }
}

/// Gives the number of whole rows in the view, at least 1.
usize RowList::page_rows(const Theme& theme) const noexcept {
    const f32 rh = row_height(theme);
    return std::max<usize>(1, static_cast<usize>(view_->bounds().height / rh));
}

/// Moves the cursor with the arrow keys, Page Up, Page Down, Home and End. Selects all with Ctrl+A, and activates
/// with Enter.
bool RowList::on_key(Context& ctx, const KeyEvent& e) {
    if (e.type != KeyType::down) {
        return false;
    }
    const usize count = row_count();
    const bool extend = (e.modifiers & mod_shift) != 0;
    const usize page = page_rows(ctx.theme());
    const usize at = cursor_;
    switch (e.key) {
        case Key::up: move_cursor(ctx, at == no_row || at == 0 ? 0 : at - 1, extend); return true;
        case Key::down: move_cursor(ctx, at == no_row ? 0 : at + 1, extend); return true;
        case Key::page_up: move_cursor(ctx, at == no_row || at < page ? 0 : at - page, extend); return true;
        case Key::page_down: move_cursor(ctx, at == no_row ? page - 1 : at + page, extend); return true;
        case Key::home: move_cursor(ctx, 0, extend); return true;
        case Key::end:
            if (count > 0) {
                move_cursor(ctx, count - 1, extend);
            }
            return true;
        case Key::enter:
            if (at != no_row && on_activate_) {
                on_activate_(at);
            }
            return true;
        default: break;
    }
    if (e.character == 'a' && shortcut(e.modifiers) && mode_ == SelectionMode::multiple) {
        selected_.assign(count, 1);
        selection_changed(ctx);
        return true;
    }
    return on_row_key(ctx, e);
}

// --- Tree -------------------------------------------------------------------------------

/// Makes a tree with top-level nodes.
Tree::Tree(std::vector<TreeNode> nodes) : RowList(SelectionMode::single), nodes_(std::move(nodes)) {
    flatten();
}

/// Replaces the nodes and clears the selection.
void Tree::set_nodes(Context& ctx, std::vector<TreeNode> nodes) {
    nodes_ = std::move(nodes);
    flatten();
    select(ctx, no_row);
    rows_changed(ctx);
}

/// Gives the node of a visible row.
const TreeNode* Tree::node_at(usize row) const noexcept {
    return row < rows_.size() ? rows_[row].node : nullptr;
}

/// Gives the index of the node at each level, from the top.
std::vector<usize> Tree::path_at(usize row) const {
    std::vector<usize> path;
    while (row < rows_.size()) {
        const Row& r = rows_[row];
        const std::vector<TreeNode>& siblings = r.parent == no_row ? nodes_ : rows_[r.parent].node->children;
        path.push_back(static_cast<usize>(r.node - siblings.data()));
        row = r.parent;
    }
    std::reverse(path.begin(), path.end());
    return path;
}

/// Expands or collapses a node, and keeps the cursor on the same node.
void Tree::set_expanded(Context& ctx, usize row, bool expanded) {
    if (row >= rows_.size() || rows_[row].node->expanded == expanded || rows_[row].node->children.empty()) {
        return;
    }
    const TreeNode* keep = node_at(cursor());
    rows_[row].node->expanded = expanded;
    flatten();
    usize again = no_row;
    for (usize i = 0; i < rows_.size(); ++i) {
        if (rows_[i].node == keep) {
            again = i;
        }
    }
    rows_changed(ctx);
    if (again != no_row) {
        select(ctx, again);
    }
}

/// Gives the text of the selected node.
std::string Tree::accessible_value() const {
    const TreeNode* n = node_at(cursor());
    return n != nullptr ? n->text : std::string{};
}

/// Makes the list of visible rows again.
void Tree::flatten() {
    rows_.clear();
    for (TreeNode& n : nodes_) {
        add_rows(n, 0, no_row);
    }
}

/// Adds a node, and its children when it is expanded.
void Tree::add_rows(TreeNode& node, int depth, usize parent) {
    rows_.push_back({&node, depth, parent});
    const usize self = rows_.size() - 1;
    if (node.expanded) {
        for (TreeNode& c : node.children) {
            add_rows(c, depth + 1, self);
        }
    }
}

/// Gives the left edge of the arrow: the row padding plus the indent of the level.
f32 Tree::arrow_x(const Row& row) const noexcept {
    return bounds().x + kTreePadX + static_cast<f32>(row.depth) * kIndent;
}

/// Gives the widest row: indent, arrow, icon and text.
Size Tree::measure_content(Context& ctx, Size available) {
    const Theme& t = ctx.theme();
    f32 widest = 0;
    for (const Row& r : rows_) {
        const f32 text = ctx.font().shape(r.node->text, {t.metrics.body_size}).width;
        widest = std::max(widest, static_cast<f32>(r.depth) * kIndent + text);
    }
    const Size base = RowList::measure_content(ctx, available);
    const f32 w = 2 * kTreePadX + 2 * (kIconSide + kIconGap) + widest;
    return {std::min(available.width, w), base.height};
}

/// Paints the selection, the arrow, the icon and the text of a row.
void Tree::paint_row(Painter& p, Context& ctx, usize row, const Rect& r, RowState s) const {
    const Theme& t = ctx.theme();
    const Palette& c = t.colors;
    const Row& item = rows_[row];
    const bool on = enabled();
    if (s.selected) {
        p.fill_rect(r, c.line, 4);
        p.fill_rect({r.x, r.y, kSelectBar, r.height}, on ? c.accent : c.line_strong, 0);
    } else if (s.hovered && on) {
        p.fill_rect(r, c.control, 4);
    }
    if (s.cursor) {
        p.stroke_rect(r, Stroke{c.focus, 1}, 4);
    }
    const Color mark = s.selected && on ? c.text : c.text_muted;
    const f32 cy = r.y + r.height / 2;
    const f32 ax = arrow_x(item);
    if (!item.node->children.empty()) {
        Path arrow;
        if (item.node->expanded) {
            arrow.move_to({ax + 3, cy - 2}).line_to({ax + 7, cy + 2}).line_to({ax + 11, cy - 2});
        } else {
            arrow.move_to({ax + 5, cy - 4}).line_to({ax + 9, cy}).line_to({ax + 5, cy + 4});
        }
        p.stroke_path(arrow, Stroke{mark, 1.5f, LineCap::round});
    }
    const f32 ix = ax + kIconSide + kIconGap;
    draw_icon(p, item.node->icon, {ix, cy - kIconSide / 2, kIconSide, kIconSide}, mark);
    const TextRun& run = ctx.font().shape(item.node->text, {t.metrics.body_size});
    p.draw_text(run, {ix + kIconSide + kIconGap, detail::baseline_in(r, run)}, on ? c.text : c.text_disabled);
}

/// Expands or collapses a node when the click is on its arrow.
bool Tree::on_row_click(Context& ctx, usize row, Point position) {
    const Row& item = rows_[row];
    const f32 ax = arrow_x(item);
    if (!item.node->children.empty() && position.x >= ax - 4 && position.x <= ax + kIconSide + 4) {
        set_expanded(ctx, row, !item.node->expanded);
        return true;
    }
    return false;
}

/// Right expands a node or goes to its first child. Left collapses a node or goes to its parent.
bool Tree::on_row_key(Context& ctx, const KeyEvent& e) {
    const usize at = cursor();
    if (at >= rows_.size()) {
        return false;
    }
    const Row& item = rows_[at];
    if (e.key == Key::right) {
        if (!item.node->children.empty() && !item.node->expanded) {
            set_expanded(ctx, at, true);
        } else if (!item.node->children.empty()) {
            select(ctx, at + 1);
        }
        return true;
    }
    if (e.key == Key::left) {
        if (!item.node->children.empty() && item.node->expanded) {
            set_expanded(ctx, at, false);
        } else if (item.parent != no_row) {
            select(ctx, item.parent);
        }
        return true;
    }
    return false;
}

}  // namespace dc::ui
