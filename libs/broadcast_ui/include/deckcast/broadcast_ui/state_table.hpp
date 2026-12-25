// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A table whose cells can have a color of the theme, for example red for an advert that did not play.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::broadcast_ui {

/// One cell: a text and a color of the theme. No color is the usual text color.
struct StateCell {
    /// Makes a cell from a text.
    StateCell(std::string cell_text, std::optional<ui::ColorToken> cell_color = {})
        : text(std::move(cell_text)), color(cell_color) {}
    /// Makes a cell from a text that does not change.
    StateCell(const char* cell_text) : text(cell_text) {}

    std::string text;                     ///< The text.
    std::optional<ui::ColorToken> color;  ///< The color of the text.
};

/// The cells of one row.
using StateRow = std::vector<StateCell>;

/// A table with one selected row. The order of the rows is that of the data, so the columns do not sort. The selection
/// stays when the rows are read again.
class StateTable final : public ui::Table {
public:
    /// Makes an empty table with its name for screen readers. The root must live longer than the table.
    StateTable(ui::Root& root, std::string name, std::vector<ui::Column> columns);

    /// Replaces the rows. The same row number stays selected, or the row of select_next().
    void show(std::vector<StateRow> rows);
    /// Selects a row at the next call of show(), for example the new place of an item that moved.
    void select_next(usize row) noexcept { next_ = row; }
    /// Forgets the row of select_next(), because the change failed.
    void keep_selection() noexcept { next_.reset(); }
    /// Gives the selected row, if there is one.
    [[nodiscard]] std::optional<usize> row() const noexcept;

    /// Gives the text of a cell, for the tests.
    [[nodiscard]] const std::string& text(usize row, usize column) const;

private:
    class Model;

    /// Takes the model that the table and this class share.
    StateTable(ui::Root& root, std::string name, std::vector<ui::Column> columns, std::shared_ptr<Model> model);

    ui::Root& root_;
    std::shared_ptr<Model> model_;
    std::optional<usize> next_;
};

/// Makes a column with a fixed width. Numbers have digits of equal width.
[[nodiscard]] ui::Column fixed_column(std::string title, f32 width, bool numeric = false);

/// Makes a column that takes the free width, but not less than a width.
[[nodiscard]] ui::Column free_column(std::string title, f32 least_width);

}  // namespace dc::broadcast_ui
