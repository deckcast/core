// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Lists of rows that scroll: the base RowList, and the Tree of a library side bar.
/// Only the visible rows are painted, so a list of 100 000 rows costs the same per frame as a list of 20.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <deckcast/ui/icon.hpp>
#include <deckcast/ui/scroll.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// How many rows a list lets the user select.
enum class SelectionMode {
    single,    ///< One row at most.
    multiple,  ///< Any rows: Shift selects a range, Ctrl (Command on macOS) adds or removes one row.
};

/// The state of a row, for painting.
struct RowState {
    bool selected{false};  ///< The row is selected.
    bool cursor{false};    ///< The row has the keyboard cursor, and the list has the keyboard focus.
    bool hovered{false};   ///< The pointer is on the row.
};

/// The base class of lists, tables and trees. It keeps the selection and the keyboard cursor, scrolls, and paints
/// only the rows in view. A subclass gives the number of rows and paints one row.
///
/// Pointer: a click selects a row, Shift+click selects a range, Ctrl+click adds or removes a row, a double click
/// calls the activate function. Keys: Up, Down, Page Up, Page Down, Home and End move the cursor (with Shift they
/// select a range), Ctrl+A selects all, Enter calls the activate function.
class RowList : public Widget {
public:
    /// A row index that means "no row".
    static constexpr std::size_t no_row = static_cast<std::size_t>(-1);

    /// Makes an empty list.
    explicit RowList(SelectionMode mode);

    /// Tells the list that the rows changed: the number of rows, or their order. The selection is cleared when the
    /// number of rows changes.
    void rows_changed(Context& ctx);

    /// Gives the row with the keyboard cursor, or no_row.
    [[nodiscard]] std::size_t cursor() const noexcept { return cursor_; }
    /// Tells if a row is selected.
    [[nodiscard]] bool is_selected(std::size_t row) const noexcept;
    /// Gives the selected rows in order.
    [[nodiscard]] std::vector<std::size_t> selected_rows() const;
    /// Selects one row, puts the cursor on it and scrolls it into view. no_row clears the selection.
    void select(Context& ctx, std::size_t row);
    /// Selects one row and puts the cursor on it before the list has a layout, without a scroll or a call to the
    /// selection function. Use it to show a start state.
    void preselect(std::size_t row);
    /// Scrolls so that a row is in view.
    void scroll_to_row(Context& ctx, std::size_t row);

    /// Sets the function to call when the selection changes.
    void on_selection_change(std::function<void()> fn) { on_selection_change_ = std::move(fn); }
    /// Sets the function to call on a double click or Enter, with the row.
    void on_activate(std::function<void(std::size_t)> fn) { on_activate_ = std::move(fn); }

    /// Gives the number of rows.
    [[nodiscard]] virtual std::size_t row_count() const = 0;

    /// Takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::list.
    [[nodiscard]] Role role() const noexcept override { return Role::list; }
    /// Gives the number of selected rows for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

    /// Gives the scroll view that holds the rows. Tests use it.
    [[nodiscard]] ScrollView& view() noexcept { return *view_; }

protected:
    /// Gives the height of one row. The default is the body text with 8 pixels above and below.
    [[nodiscard]] virtual float row_height(const Theme& theme) const noexcept;
    /// Paints one row in its rectangle.
    virtual void paint_row(Painter& painter, Context& ctx, std::size_t row, const Rect& r, RowState state) const = 0;
    /// Gives the height of the header above the rows. The default is 0: no header.
    [[nodiscard]] virtual float header_height(const Theme& theme) const noexcept;
    /// Paints the header. The default paints nothing.
    virtual void paint_header(Painter& painter, Context& ctx, const Rect& r) const;
    /// Handles a pointer event on the header. The default uses no event.
    virtual bool on_header_pointer(Context& ctx, const PointerEvent& event, const Rect& r);
    /// Handles a click on a row before the selection changes, for example on the expand arrow of a tree. Returns
    /// true when it used the click. The default uses no click.
    virtual bool on_row_click(Context& ctx, std::size_t row, Point position);
    /// Handles keys that the list does not use, for example Left and Right in a tree. The default uses no key.
    virtual bool on_row_key(Context& ctx, const KeyEvent& event);
    /// Gives the area of the rows: the bounds below the header.
    [[nodiscard]] Rect rows_area(const Theme& theme) const noexcept;
    /// Gives the width of the content area, without the space of the scroll bar.
    [[nodiscard]] float content_width() const noexcept;

    /// Gives the width of the widest row and the height of all rows, up to the available height.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the scroll view below the header.
    void arrange_content(Context& ctx) override;
    /// Paints the header.
    void paint(Painter& painter, Context& ctx) const override;
    /// Sends events on the header to on_header_pointer.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the cursor and the selection with the keys.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    class Body;
    friend class Body;

    /// Handles a pointer event on a row.
    bool row_pointer(Context& ctx, std::size_t row, const PointerEvent& event);
    /// Moves the cursor to a row, and selects it or extends the selection to it.
    void move_cursor(Context& ctx, std::size_t row, bool extend);
    /// Selects the rows from the anchor to the cursor, and no other rows.
    void select_range(std::size_t from, std::size_t to);
    /// Calls the selection function and asks for a repaint.
    void selection_changed(Context& ctx);
    /// Gives the number of rows that fit in the view.
    [[nodiscard]] std::size_t page_rows(const Theme& theme) const noexcept;

    SelectionMode mode_;
    ScrollView* view_{nullptr};
    Body* body_{nullptr};
    std::vector<std::uint8_t> selected_;
    std::size_t cursor_{no_row};
    std::size_t anchor_{no_row};
    std::size_t hover_{no_row};
    std::function<void()> on_selection_change_;
    std::function<void(std::size_t)> on_activate_;
};

/// One node of a Tree: a text, an icon and child nodes.
struct TreeNode {
    /// Makes a node with a text, an icon and child nodes. It starts expanded.
    explicit TreeNode(std::string node_text, Icon node_icon = Icon::open_folder, std::vector<TreeNode> nodes = {})
        : text(std::move(node_text)), icon(node_icon), children(std::move(nodes)) {}

    std::string text;                ///< The text of the row.
    Icon icon{Icon::open_folder};    ///< The icon before the text.
    std::vector<TreeNode> children;  ///< The child nodes.
    bool expanded{true};             ///< Shows the children.
};

/// A tree of nodes, such as the crates and playlists of a library. One row is selected at a time.
/// Left collapses a node or goes to its parent, Right expands a node or goes to its first child, and a click on the
/// arrow expands or collapses a node.
class Tree : public RowList {
public:
    /// Makes a tree with top-level nodes.
    explicit Tree(std::vector<TreeNode> nodes = {});

    /// Replaces the nodes and clears the selection.
    void set_nodes(Context& ctx, std::vector<TreeNode> nodes);
    /// Gives the top-level nodes.
    [[nodiscard]] const std::vector<TreeNode>& nodes() const noexcept { return nodes_; }
    /// Gives the node of a visible row, or nullptr.
    [[nodiscard]] const TreeNode* node_at(std::size_t row) const noexcept;
    /// Gives the path of a visible row: the index of the node at each level.
    [[nodiscard]] std::vector<std::size_t> path_at(std::size_t row) const;
    /// Expands or collapses the node of a visible row.
    void set_expanded(Context& ctx, std::size_t row, bool expanded);

    /// Gives the number of visible rows.
    [[nodiscard]] std::size_t row_count() const override { return rows_.size(); }
    /// Gives Role::tree.
    [[nodiscard]] Role role() const noexcept override { return Role::tree; }
    /// Gives the text of the selected node for screen readers.
    [[nodiscard]] std::string accessible_value() const override;

protected:
    /// Gives the indent, the arrow, the icon and the widest text.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the arrow, the icon and the text of a row.
    void paint_row(Painter& painter, Context& ctx, std::size_t row, const Rect& r, RowState state) const override;
    /// Expands or collapses a node on a click on its arrow.
    bool on_row_click(Context& ctx, std::size_t row, Point position) override;
    /// Expands and collapses with Left and Right.
    bool on_row_key(Context& ctx, const KeyEvent& event) override;

private:
    /// A visible row: its node, its depth and its parent row.
    struct Row {
        TreeNode* node;
        int depth;
        std::size_t parent;
    };

    /// Makes the list of visible rows again.
    void flatten();
    /// Adds a node and its visible children to the rows.
    void add_rows(TreeNode& node, int depth, std::size_t parent);
    /// Gives the left edge of the arrow of a row.
    [[nodiscard]] float arrow_x(const Row& row) const noexcept;

    std::vector<TreeNode> nodes_;
    std::vector<Row> rows_;
};

}  // namespace dc::ui
