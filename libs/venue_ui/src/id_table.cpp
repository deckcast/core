// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "id_table.hpp"

#include <algorithm>
#include <utility>

namespace dc::venue_ui::detail {

/// Makes the model first, because the base class needs it.
IdTable::IdTable(std::vector<ui::Column> columns)
    : IdTable(std::move(columns), std::make_shared<ui::StringTableModel>()) {}

/// Keeps the model for set_rows().
IdTable::IdTable(std::vector<ui::Column> columns, std::shared_ptr<ui::StringTableModel> rows)
    : Table(std::move(columns), rows, ui::SelectionMode::single), rows_(std::move(rows)) {}

/// Finds the row of the selected ID in the new list. An ID that is gone leaves no selection.
void IdTable::set_rows(ui::Context& ctx, std::vector<s64> ids, std::vector<std::vector<std::string>> rows) {
    const auto selected = selected_id();
    ids_ = std::move(ids);
    rows_->set_rows(std::move(rows));
    rows_changed(ctx);
    const auto found = selected ? std::ranges::find(ids_, *selected) : ids_.end();
    select(ctx, found == ids_.end() ? no_row : static_cast<usize>(found - ids_.begin()));
}

/// Uses the first selected row, because the table permits only one.
std::optional<s64> IdTable::selected_id() const {
    const auto selected = selected_rows();
    return selected.empty() || selected.front() >= ids_.size() ? std::nullopt : std::optional(ids_[selected.front()]);
}

}  // namespace dc::venue_ui::detail
