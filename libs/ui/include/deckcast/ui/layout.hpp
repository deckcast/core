// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Containers that place their children: rows and columns, grids, cards and spacers.

#include <string>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// The direction of a Stack.
enum class Axis {
    horizontal,  ///< A row: children from left to right.
    vertical,    ///< A column: children from top to bottom.
};

/// How children are placed across the axis of a Stack.
enum class Align {
    start,    ///< At the top of a row, or at the left of a column.
    center,   ///< In the middle.
    end,      ///< At the bottom of a row, or at the right of a column.
    stretch,  ///< Across the full height of a row, or the full width of a column.
};

/// How free space along the axis is used when no child has flex.
enum class Justify {
    start,          ///< Children at the start, free space at the end.
    center,         ///< Free space shared between the start and the end.
    end,            ///< Children at the end.
    space_between,  ///< Free space shared between the children.
};

/// A row or a column of children, with gaps and padding.
/// Children with flex share the free space in proportion to their flex values.
class Stack : public Widget {
public:
    /// Makes an empty row or column.
    explicit Stack(Axis axis = Axis::vertical, f32 gap = 0);

    /// Sets the space between children.
    Stack& set_gap(f32 gap) noexcept;
    /// Sets the space inside the edges.
    Stack& set_padding(Insets padding) noexcept;
    /// Sets the placement across the axis.
    Stack& set_align(Align align) noexcept;
    /// Sets the use of free space along the axis.
    Stack& set_justify(Justify justify) noexcept;

    /// Gives the axis.
    [[nodiscard]] Axis axis() const noexcept { return axis_; }

protected:
    /// Gives the sum of the child sizes along the axis and the largest child size across it.
    Size measure_content(Context& ctx, Size available) override;
    /// Places the children.
    void arrange_content(Context& ctx) override;

private:
    Axis axis_;
    f32 gap_;
    Insets padding_{};
    Align align_{Align::stretch};
    Justify justify_{Justify::start};
};

/// A grid of equal columns. Children fill the cells from left to right, then top to bottom.
class Grid : public Widget {
public:
    /// Makes a grid with a number of columns and the space between cells.
    explicit Grid(int columns, f32 gap = 8);

protected:
    /// Gives the size of the grid: the tallest child of each row sets the row height.
    Size measure_content(Context& ctx, Size available) override;
    /// Places the children in the cells.
    void arrange_content(Context& ctx) override;

private:
    int columns_;
    f32 gap_;
};

/// Empty space that takes free space in a Stack.
class Spacer : public Widget {
public:
    /// Makes a spacer with a flex value.
    explicit Spacer(f32 flex = 1);
};

/// A card: a surface with a border, a title, a caption on the right and one body widget.
/// This is the card of the Widget set boards and the panel of Vox and Air.
class Card : public Widget {
public:
    /// Makes a card with a title and a caption. The caption can be empty.
    Card(std::string title, std::string caption = {});

    /// Sets the body widget and gives a reference to it.
    template <class T>
    T& set_body(std::unique_ptr<T> body) {
        clear_children();
        return add(std::move(body));
    }

    /// Gives the role for screen readers.
    [[nodiscard]] Role role() const noexcept override { return Role::group; }
    /// Gives the title as the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return title_; }

protected:
    /// Gives the size of the header and the body, with padding.
    Size measure_content(Context& ctx, Size available) override;
    /// Places the body below the header, centered in the free height.
    void arrange_content(Context& ctx) override;
    /// Paints the surface, the border and the header.
    void paint(Painter& painter, Context& ctx) const override;

private:
    /// Gives the height of the title line.
    [[nodiscard]] f32 header_height(Context& ctx) const;
    std::string title_;
    std::string caption_;
};

}  // namespace dc::ui
