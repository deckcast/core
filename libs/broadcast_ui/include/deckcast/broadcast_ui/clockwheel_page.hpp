// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the clockwheels: the slots of each hour, the weights of the categories and the rotation rules. Air and
/// Roll show the same page.

#include <deckcast/broadcast/clockwheel.hpp>
#include <deckcast/broadcast_ui/hour_strip.hpp>
#include <deckcast/broadcast_ui/station_page.hpp>

#include <functional>
#include <string>
#include <vector>

namespace dc::broadcast_ui {

/// One category of a library.
struct CategoryInfo {
    std::string name;   ///< The name.
    usize items{0};     ///< The number of its items.
    bool songs{false};  ///< It has a song, so it can fill an open time.
};

/// Gives the categories of a library, in the order of their names.
[[nodiscard]] std::vector<CategoryInfo> categories_of(const std::vector<broadcast::MediaItem>& library);

/// Shows and changes the clockwheels of a channel.
class ClockwheelPage final : public StationPage {
public:
    /// Builds the page in a column.
    ClockwheelPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options = {});

    /// Shows a clockwheel.
    void show_wheel(broadcast::ClockwheelId wheel);
    /// Gives the clockwheel on the screen, or nullptr.
    [[nodiscard]] const broadcast::Clockwheel* wheel() const;

    /// Opens the dialog for the name of a clockwheel. A clockwheel with the key 0 is new, with its slots.
    void edit_wheel(broadcast::Clockwheel wheel);
    /// Opens the dialog for a slot, by its row.
    void edit_slot(usize row);
    /// Opens the dialog that adds a slot which picks from a category.
    void add_category_slot();
    /// Opens the dialog that adds a slot with an item that is always the same.
    void add_fixed_slot();
    /// Opens the dialog that adds a live source or a graphic.
    void add_live_slot();
    /// Moves the selected slot before the one before it (-1), or after the one after it (1).
    void move_slot(int by);
    /// Removes the selected slot.
    void remove_slot();
    /// Opens the dialog for the weight of a category, by its row.
    void edit_weight(usize row);
    /// Opens the dialog for the rotation rules and the usual clockwheel.
    void edit_rules();

protected:
    /// Fills all the parts.
    void show_view() override;
    /// Keeps the selected slot.
    void change_failed() override { slots_->keep_selection(); }

private:
    /// Builds the panel with the clockwheel.
    void build_wheel(ui::Stack& row);
    /// Builds the panels with the categories and the rules.
    void build_rules(ui::Stack& row);

    /// Fills the list, the strip and the table of the clockwheel.
    void show_slots();
    /// Fills the table of the categories and the rules.
    void show_rules();
    /// Permits only the buttons that can do something.
    void show_buttons();
    /// Reads the categories again when the program has a new library.
    void read_library();
    /// Gives the text of what a slot picks from.
    [[nodiscard]] std::string source_text(const broadcast::ClockSlot& slot) const;

    /// Opens the dialog for a slot that picks from a category. A row after the last one adds the slot.
    void open_category_slot(usize row, broadcast::ClockSlot slot);
    /// Opens the dialog for the times of a slot with an item that is always the same.
    void open_fixed_slot(usize row, broadcast::ClockSlot slot);
    /// Opens the dialog for a slot with a live source or a graphic.
    void open_live_slot(usize row, broadcast::ClockSlot slot);
    /// Shows the dialog of a slot, with Remove for a slot that exists.
    void open_slot_dialog(usize row, std::unique_ptr<app::FormDialog> dialog);
    /// Adds or replaces a slot.
    void save_slot(usize row, broadcast::ClockSlot slot);
    /// Changes the slots of the clockwheel on the screen. When a different program changed them first, the page shows
    /// an error.
    void change_slots(const std::function<void(std::vector<broadcast::ClockSlot>&)>& change);

    broadcast::ClockwheelId wheel_{0};
    std::string new_name_;  ///< The name of a new clockwheel, which the next view shows.
    Library library_;
    std::vector<CategoryInfo> categories_;
    std::vector<broadcast::CategoryWeight> weights_;  ///< The weight of each row, also when it is 0.

    ui::Dropdown* wheels_{nullptr};
    std::vector<ui::Button*> wheel_buttons_;  ///< The buttons that need a clockwheel.
    std::vector<ui::Button*> slot_buttons_;   ///< The buttons that need a slot.
    HourStrip* strip_{nullptr};
    StateTable* slots_{nullptr};
    ui::Label* total_{nullptr};
    StateTable* category_table_{nullptr};
    ui::Label* rules_{nullptr};
};

}  // namespace dc::broadcast_ui
