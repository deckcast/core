// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The page of the schedule: the shows of a channel on a day, a week or a month. Air and Roll show the same page.

#include <deckcast/app/wall_clock.hpp>
#include <deckcast/broadcast/schedule.hpp>
#include <deckcast/broadcast_ui/station_page.hpp>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::broadcast_ui {

/// The time that the schedule page shows.
enum class ScheduleRange : u8 {
    day,    ///< One day.
    week,   ///< Monday to Sunday.
    month,  ///< Six weeks with the month.
};

/// Shows and changes the shows of a channel.
class SchedulePage final : public StationPage {
public:
    /// Builds the page in a column.
    SchedulePage(ui::Root& root, ui::Stack& column, app::Post post, StationLink& link, PageOptions options = {});

    /// Shows a range that contains a local date, in days since 1970.
    void show_range(ScheduleRange range, s64 day);
    /// Selects an event by its number in instances(), and shows its details.
    void select(std::optional<usize> index);
    /// Gives the events on the screen, in the order of their start.
    [[nodiscard]] const std::vector<broadcast::ShowInstance>& instances() const noexcept { return instances_; }

    /// Sets the function that opens the rundown of a day in the window, for example with app::PageHost::show().
    void on_open_rundown(std::function<void()> fn) { on_open_rundown_ = std::move(fn); }

    /// Opens the dialog for a new show with its first time, on a local date and at a minute of the day.
    void new_show(s64 day, int minute);
    /// Opens the dialog for a show.
    void edit_show(broadcast::Show show);
    /// Opens the dialog for a time of a show. A time with the key 0 is new.
    void edit_time(broadcast::ShowTime time);
    /// Opens the dialog that changes only one event.
    void edit_event(const broadcast::ShowInstance& event);

protected:
    /// Fills the calendar, the details and the list.
    void show_view() override;
    /// Moves the line of the present time.
    void show_time(s64 now_ms) override;

private:
    /// One line of the list "To check".
    struct Check {
        s64 at_ms;                          ///< The time, UTC.
        StateRow row;                       ///< The cells.
        broadcast::ShowChangeId change{0};  ///< The change that a person can remove, or 0.
    };

    /// Builds the parts of the page.
    void build_calendar(ui::Stack& row);
    /// Builds the details of the selected event.
    void build_details(ui::Stack& side);
    /// Builds the list of the problems.
    void build_checks(ui::Stack& side);

    /// Gives the first local date and the number of days on the screen.
    [[nodiscard]] std::pair<s64, int> days() const;
    /// Fills the calendar.
    void show_events();
    /// Shows the details of the selected event.
    void show_details();
    /// Finds the overlaps, the cancelled events and the lost changes.
    void show_checks();
    /// Gives the selected event, or nullptr.
    [[nodiscard]] const broadcast::ShowInstance* selected() const;
    /// Gives a time of a show, or nullptr.
    [[nodiscard]] const broadcast::ShowTime* time_of(broadcast::ShowTimeId id) const;
    /// Gives the title of the show of a show time.
    [[nodiscard]] std::string title_of_time(broadcast::ShowTimeId id) const;
    /// Gives a local time in seconds since 1970 as a date and a time of day.
    [[nodiscard]] std::string local_text(s64 local_s) const;

    ScheduleRange range_{ScheduleRange::week};
    std::optional<s64> day_;  ///< A date in the range. No value is today.
    std::vector<broadcast::ShowInstance> instances_;
    std::vector<usize> event_instance_;            ///< The instance of each event of the calendar.
    std::optional<std::pair<s64, s64>> selected_;  ///< The show time and the original start of the selected event.
    std::vector<Check> checks_;
    std::string error_;  ///< The error of the plan that the notice shows.
    std::function<void()> on_open_rundown_;

    DateSteps* steps_;
    ui::SegmentedControl* ranges_;
    ui::TimeGrid* grid_{nullptr};
    ui::MonthCalendar* month_{nullptr};
    ui::Label* title_{nullptr};
    ui::Label* details_{nullptr};
    ui::Stack* event_buttons_{nullptr};
    ui::Button* restore_{nullptr};
    StateTable* check_table_{nullptr};
    ui::Button* put_back_{nullptr};
};

}  // namespace dc::broadcast_ui
