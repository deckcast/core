// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the day log: what the channel played on one day, and how far it was from the plan. Air and Roll show the
/// same page.

#include <deckcast/broadcast/day_summary.hpp>
#include <deckcast/broadcast_ui/drift_chart.hpp>
#include <deckcast/broadcast_ui/station_page.hpp>

namespace dc::broadcast_ui {

/// Shows the as-run log of a day with its summary. The log does not change here: the playout writes it.
class DayLogPage final : public DayPage {
public:
    /// Builds the page in a column.
    DayLogPage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options = {});

    /// Shows all the entries, or only those that a person should look at.
    void show_only_differences(bool only);

    /// Gives the numbers on the screen.
    [[nodiscard]] const broadcast::DaySummary& summary() const noexcept { return summary_; }

protected:
    /// Fills the table and the summary.
    void show_view() override;

private:
    /// Fills the table.
    void show_rows();

    bool only_differences_{false};
    broadcast::DaySummary summary_;
    ui::SegmentedControl* filter_;
    StateTable* table_;
    ui::Label* note_;
    StateTable* numbers_;
    DriftChart* drift_;
};

}  // namespace dc::broadcast_ui
