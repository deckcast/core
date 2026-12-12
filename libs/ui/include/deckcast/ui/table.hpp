// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The track table: rows and columns from a model, with a header that sorts and resizes the columns.

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/label.hpp>
#include <deckcast/ui/list.hpp>

namespace dc::ui {

/// One column of a Table.
struct Column {
    std::string title;                 ///< The header text.
    f32 width{120};                    ///< The width in logical pixels. A flex column uses it as its smallest width.
    f32 flex{0};                       ///< A share of the free width. 0 keeps the width fixed.
    TextAlign align{TextAlign::left};  ///< The place of the text in the cells and the header.
    bool numeric{false};               ///< Uses digits of equal width, for BPM, times and track numbers.
    bool sortable{true};               ///< A click on the header sorts by this column.
};

/// The grid lines that a Table paints between its cells.
enum class GridLines {
    none,        ///< No lines. Rows are separated by space only. This is the default.
    horizontal,  ///< A line below each row.
    vertical,    ///< A line between each two columns, in the header and the rows.
    both,        ///< Horizontal and vertical lines.
};

/// The data of a Table. The table asks only for the rows in view, so a model can hold a whole library.
/// Call Table::rows_changed after the rows change.
class TableModel {
public:
    /// Frees the model.
    virtual ~TableModel() = default;
    /// Gives the number of rows.
    [[nodiscard]] virtual usize row_count() const = 0;
    /// Gives the text of a cell. The text must stay valid until the next call to the model.
    [[nodiscard]] virtual std::string_view cell(usize row, usize column) const = 0;
    /// Gives a special text color for a cell, for example the color of a musical key. The default is none.
    [[nodiscard]] virtual std::optional<Color> cell_color(usize row, usize column) const;
    /// Gives a progress from 0 to 1 for a cell, for example the rip progress of a track. The table then paints a
    /// progress bar in the cell, with the cell text on its right, and the fill in the cell color when there is one.
    /// The default is none.
    [[nodiscard]] virtual std::optional<f32> cell_progress(usize row, usize column) const;
    /// Sorts the rows by a column. The default does nothing.
    virtual void sort(usize column, bool ascending);
};

/// A model that holds rows of strings. It sorts numbers by value and text without case.
class StringTableModel : public TableModel {
public:
    /// Makes a model with rows of cells.
    explicit StringTableModel(std::vector<std::vector<std::string>> rows = {}) : rows_(std::move(rows)) {}

    /// Gives the rows.
    [[nodiscard]] const std::vector<std::vector<std::string>>& rows() const noexcept { return rows_; }
    /// Replaces the rows.
    void set_rows(std::vector<std::vector<std::string>> rows) { rows_ = std::move(rows); }
    /// Sets one text color for all cells of a column.
    void set_column_color(usize column, Color color);
    /// Shows the cells of a column as progress bars. A cell text such as "42%" or "42" gives 0.42. An empty cell, or
    /// a text that is not a number, shows only the text.
    void set_progress_column(usize column, bool progress = true);

    /// Gives the number of rows.
    [[nodiscard]] usize row_count() const override { return rows_.size(); }
    /// Gives the text of a cell, or an empty text for a short row.
    [[nodiscard]] std::string_view cell(usize row, usize column) const override;
    /// Gives the color of the column, if it has one.
    [[nodiscard]] std::optional<Color> cell_color(usize row, usize column) const override;
    /// Gives the progress of a cell in a progress column, from its text.
    [[nodiscard]] std::optional<f32> cell_progress(usize row, usize column) const override;
    /// Sorts the rows by a column. The sort is stable, so equal cells keep their order.
    void sort(usize column, bool ascending) override;

private:
    std::vector<std::vector<std::string>> rows_;
    std::vector<std::optional<Color>> colors_;
    std::vector<bool> progress_;
};

/// A table with a header, from a TableModel. Rows are selected as in RowList. A click on a sortable header sorts
/// by that column, and a second click reverses the order. Drag the right edge of a fixed-width header cell to
/// change its width.
class Table : public RowList {
public:
    /// Makes a table with columns and a model.
    Table(std::vector<Column> columns, std::shared_ptr<TableModel> model, SelectionMode mode = SelectionMode::multiple);

    /// Gives the columns.
    [[nodiscard]] const std::vector<Column>& columns() const noexcept { return columns_; }
    /// Gives the model.
    [[nodiscard]] TableModel& model() const noexcept { return *model_; }
    /// Replaces the model and clears the selection.
    void set_model(Context& ctx, std::shared_ptr<TableModel> model);
    /// Sorts by a column, as a click on its header does.
    void sort_by(Context& ctx, usize column, bool ascending);
    /// Gives the sort column, if the table is sorted.
    [[nodiscard]] std::optional<usize> sort_column() const noexcept { return sort_column_; }
    /// Tells if the sort order is ascending.
    [[nodiscard]] bool sort_ascending() const noexcept { return sort_ascending_; }
    /// Sets the function to call after the table sorts, with the column and the order.
    void on_sort(std::function<void(usize, bool)> fn) { on_sort_ = std::move(fn); }

    /// Sets the grid lines. The lines use the line color of the theme.
    void set_grid_lines(GridLines lines) noexcept { grid_lines_ = lines; }
    /// Gives the grid lines.
    [[nodiscard]] GridLines grid_lines() const noexcept { return grid_lines_; }

    /// Gives the left edge and the width of each column at the present width.
    [[nodiscard]] std::vector<std::pair<f32, f32>> column_spans() const;

    /// Gives the number of rows of the model.
    [[nodiscard]] usize row_count() const override { return model_->row_count(); }
    /// Gives Role::table.
    [[nodiscard]] Role role() const noexcept override { return Role::table; }

protected:
    /// Gives the sum of the column widths.
    Size measure_content(Context& ctx, Size available) override;
    /// Gives the caption text with padding.
    [[nodiscard]] f32 header_height(const Theme& theme) const noexcept override;
    /// Paints the column titles, the sort arrow and the line below.
    void paint_header(Painter& painter, Context& ctx, const Rect& r) const override;
    /// Sorts on a click, and changes a column width on a drag of its right edge.
    bool on_header_pointer(Context& ctx, const PointerEvent& event, const Rect& r) override;
    /// Paints the cells of a row.
    void paint_row(Painter& painter, Context& ctx, usize row, const Rect& r, RowState state) const override;

private:
    /// Gives the column whose right edge is near an x position, for resizing.
    [[nodiscard]] std::optional<usize> edge_at(f32 x) const;
    /// Paints a vertical line at the right edge of each column but the last, from top to bottom.
    void paint_column_lines(Painter& painter, const Palette& colors, f32 top, f32 bottom) const;
    /// Paints a progress bar and the cell text in a cell.
    void paint_progress_cell(Painter& painter, Context& ctx, usize row, usize column, const Rect& cell,
                             f32 progress) const;

    std::vector<Column> columns_;
    std::shared_ptr<TableModel> model_;
    std::optional<usize> sort_column_;
    bool sort_ascending_{true};
    GridLines grid_lines_{GridLines::none};
    std::optional<usize> resizing_;
    f32 resize_start_x_{0};
    f32 resize_start_width_{0};
    std::function<void(usize, bool)> on_sort_;
};

}  // namespace dc::ui
