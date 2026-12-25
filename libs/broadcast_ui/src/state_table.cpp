// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast_ui/state_table.hpp>

#include <string_view>

namespace dc::broadcast_ui {

/// Keeps the rows. It finds the color at each paint, because a person can change the theme.
class StateTable::Model final : public ui::TableModel {
public:
    /// Refers to the root for its theme.
    explicit Model(ui::Root& root) : root_(root) {}

    /// Gives the number of rows.
    [[nodiscard]] usize row_count() const override { return rows.size(); }
    /// Gives the text of a cell.
    [[nodiscard]] std::string_view cell(usize row, usize column) const override { return rows[row][column].text; }
    /// Gives the color of a cell in the present theme.
    [[nodiscard]] std::optional<ui::Color> cell_color(usize row, usize column) const override {
        const auto token = rows[row][column].color;
        return token ? std::optional(readable(root_.context().theme().colors, *token)) : std::nullopt;
    }

    std::vector<StateRow> rows;  ///< Each row has a cell for each column.

private:
    /// Gives a color that is easy to read as text. The meter colors of a light theme are too light for text, so they
    /// get a part of the text color.
    [[nodiscard]] static ui::Color readable(const ui::Palette& palette, ui::ColorToken token) noexcept {
        constexpr f64 least_contrast = 4.5;  // WCAG 2, level AA.
        const ui::Color color = ui::color_of(palette, token);
        if (token == ui::ColorToken::text_muted) {
            return color;
        }
        for (f32 part = 0; part < 1; part += 0.1F) {
            const ui::Color mixed = ui::Color::mix(color, palette.text, part);
            if (ui::contrast_ratio(mixed, palette.surface) >= least_contrast) {
                return mixed;
            }
        }
        return palette.text;
    }

    ui::Root& root_;
};

/// Makes the model first, because the base class needs it.
StateTable::StateTable(ui::Root& root, std::string name, std::vector<ui::Column> columns)
    : StateTable(root, std::move(name), std::move(columns), std::make_shared<Model>(root)) {}

/// Gives the model to the base class.
StateTable::StateTable(ui::Root& root, std::string name, std::vector<ui::Column> columns, std::shared_ptr<Model> model)
    : ui::Table(std::move(columns), model, ui::SelectionMode::single), root_(root), model_(std::move(model)) {
    set_accessible_name(std::move(name));
}

/// Moves the selection up when the selected row is no longer there. A table without a selection stays so.
void StateTable::show(std::vector<StateRow> rows) {
    const auto wanted = next_ ? next_ : row();
    const bool same = wanted == row() && rows.size() == model_->rows.size();
    model_->rows = std::move(rows);
    rows_changed(root_.context());
    next_.reset();
    if (wanted && !same && !model_->rows.empty()) {
        select(root_.context(), std::min(*wanted, model_->rows.size() - 1));
    }
}

/// The table has one selected row at most.
std::optional<usize> StateTable::row() const noexcept {
    return cursor() != no_row && is_selected(cursor()) ? std::optional(cursor()) : std::nullopt;
}

/// Reads the model.
const std::string& StateTable::text(usize row, usize column) const {
    return model_->rows.at(row).at(column).text;
}

/// The columns do not sort.
ui::Column fixed_column(std::string title, f32 width, bool numeric) {
    return {std::move(title), width, 0, ui::TextAlign::left, numeric, false};
}

/// The columns do not sort.
ui::Column free_column(std::string title, f32 least_width) {
    return {std::move(title), least_width, 1, ui::TextAlign::left, false, false};
}

}  // namespace dc::broadcast_ui
