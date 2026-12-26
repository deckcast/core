// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A table that keeps its selection when the rows change. Internal to dc_venue_ui.

#include <deckcast/base/types.hpp>
#include <deckcast/ui/table.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::venue_ui::detail {

/// A table with one ID for each row. A new list keeps the selection on the same ID, not on the same row, so that a
/// button does not use a row that moved below the selection.
class IdTable final : public ui::Table {
public:
    /// Makes an empty table. Use columns that do not sort, because the IDs have the order of the rows.
    explicit IdTable(std::vector<ui::Column> columns);

    /// Replaces the rows. The two lists must have the same length.
    void set_rows(ui::Context& ctx, std::vector<s64> ids, std::vector<std::vector<std::string>> rows);

    /// Gives the ID of the selected row, or no value.
    [[nodiscard]] std::optional<s64> selected_id() const;

private:
    /// Makes the table with its model.
    IdTable(std::vector<ui::Column> columns, std::shared_ptr<ui::StringTableModel> rows);

    std::shared_ptr<ui::StringTableModel> rows_;
    std::vector<s64> ids_;
};

}  // namespace dc::venue_ui::detail
