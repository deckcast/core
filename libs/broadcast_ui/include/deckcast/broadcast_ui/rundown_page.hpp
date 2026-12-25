// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the rundown: the items of one day with their times. Air and Roll show the same page.

#include <deckcast/broadcast/rundown.hpp>
#include <deckcast/broadcast_ui/station_page.hpp>

#include <functional>
#include <optional>
#include <vector>

namespace dc::broadcast_ui {

/// Shows and changes the rundown of a day.
///
/// The items that started do not change. After a change, the soft items move and the hard items stay.
class RundownPage final : public DayPage {
public:
    /// Builds the page in a column.
    RundownPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options = {});

    /// Shows which item plays now, by its planned start. Without a call, the page finds the item from the planned
    /// times.
    void set_on_air(std::optional<s64> starts_ms);

    /// Selects the item that plays now, and shows it with the next items.
    void go_to_present();

    /// Opens the dialog for an item of the rundown, by its row.
    void edit_item(usize row);
    /// Opens the dialog that inserts an item of the library after the selected item.
    void insert_media();
    /// Opens the dialog that inserts a live source or a graphic after the selected item.
    void insert_live();
    /// Moves the selected item before the item before it (-1) or after the item after it (1). Its graphics move with
    /// it.
    void move_selected(int by);
    /// Removes the selected item with its graphics.
    void remove_selected();

protected:
    /// Fills the table and the notes.
    void show_view() override;
    /// Moves the mark of the present item.
    void show_time(s64 now_ms) override;
    /// Keeps the selection.
    void change_failed() override { table_->keep_selection(); }

private:
    /// Gives the row of the item that plays now, by the program or by the planned times.
    [[nodiscard]] std::optional<usize> present_row(s64 now_ms) const;
    /// Fills the table.
    void show_rows();
    /// Permits only the buttons that can do something for the selected item.
    void show_buttons();
    /// Gives the selected item, or nullptr.
    [[nodiscard]] const broadcast::RundownItem* selected() const;
    /// Inserts an item after the selected item, or at the end.
    void insert(broadcast::RundownItem item);
    /// Changes one item, which a different program possibly changed before. The function gets the items and the index
    /// of the item, and gives the index of the first item that needs a new time.
    void change_item(const broadcast::RundownItem& item,
                     std::function<Result<usize>(std::vector<broadcast::RundownItem>&, usize)> change);

    StateTable* table_;
    ui::Label* summary_;
    ui::Label* note_;
    std::vector<ui::Button*> item_buttons_;  ///< The buttons that need an item that did not start.
    std::vector<ui::Button*> move_buttons_;  ///< The buttons that need such an item that is not a graphic.
    std::optional<s64> on_air_;              ///< The planned start of the item that plays, from the program.
    std::optional<usize> present_;           ///< The row that has the mark of the present item.
    s64 shown_day_{-1};                      ///< The day for which the table went to the present item.
};

}  // namespace dc::broadcast_ui
