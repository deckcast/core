// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Widgets for scheduling: dates, events, the month calendar, the date picker, the day and week time grid and the
/// agenda list. Events show as pills: a rounded box in the event color with the title.

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/color.hpp>
#include <deckcast/ui/widget.hpp>

namespace dc::ui {

/// A day of the proleptic Gregorian calendar.
struct Date {
    int year{1970};  ///< The year, for example 2026.
    int month{1};    ///< The month, from 1 (January) to 12.
    int day{1};      ///< The day of the month, from 1.

    /// Makes a date. The values are not checked: use valid to check them.
    static constexpr Date of(int year, int month, int day) noexcept { return Date{year, month, day}; }

    /// Gives the date for a number of days from 1970-01-01.
    [[nodiscard]] static Date from_days(long long days) noexcept;
    /// Gives the number of days from 1970-01-01.
    [[nodiscard]] long long to_days() const noexcept;
    /// Gives the date a number of days later, or earlier for a negative number.
    [[nodiscard]] Date add_days(long long days) const noexcept { return from_days(to_days() + days); }
    /// Gives the same day in another month, or the last day of that month when it is shorter.
    [[nodiscard]] Date add_months(int months) const noexcept;
    /// Gives the day of the week, from 0 (Monday) to 6 (Sunday), as in ISO 8601.
    [[nodiscard]] int weekday() const noexcept;
    /// Gives the first day of the month.
    [[nodiscard]] Date first_of_month() const noexcept { return Date{year, month, 1}; }
    /// Tells if the month and the day are in range.
    [[nodiscard]] bool valid() const noexcept;
    /// Gives the date as text in ISO 8601 form, for example "2026-12-08".
    [[nodiscard]] std::string iso() const;

    /// Gives the number of days in a month.
    [[nodiscard]] static int days_in_month(int year, int month) noexcept;

    /// Compares two dates.
    friend constexpr auto operator<=>(const Date&, const Date&) noexcept = default;
};

/// Gives the English name of a month, from 1 (January) to 12.
[[nodiscard]] const char* month_name(int month) noexcept;
/// Gives the short English name of a weekday, from 0 (Mon) to 6 (Sun).
[[nodiscard]] const char* weekday_name(int weekday) noexcept;
/// Gives a time of day as text, for example "18:05", from minutes after midnight.
[[nodiscard]] std::string time_text(int minutes);

/// One event on a calendar, such as a gig, a soundcheck or a radio show.
struct ScheduleEvent {
    /// Makes an event on a day, from start to end in minutes after midnight.
    ScheduleEvent(std::string name, Date on, int from, int to);
    /// Makes an event that takes all day.
    ScheduleEvent(std::string name, Date on);

    std::string title;           ///< The name.
    Date date;                   ///< The day.
    int start{0};                ///< The start, in minutes after midnight.
    int end{0};                  ///< The end, in minutes after midnight. Not more than 24 × 60.
    bool all_day{false};         ///< An event with no times, such as a holiday.
    std::optional<Color> color;  ///< The pill color. With no color, the product color.
    std::string notes;           ///< Free text, for the notes panel.
};

/// Paints an event pill: a rounded box with a strong bar on the left and the text on a tint of the color.
void paint_pill(Painter& painter, Context& ctx, const Rect& r, const ScheduleEvent& event, bool selected = false,
                bool show_time = false);

/// A month of days in a grid of 6 weeks, from Monday. Each day shows the pills of its events. A click or the
/// arrow keys select a day. The arrows in the header, or Page Up and Page Down, change the month.
class MonthCalendar : public Widget {
public:
    /// Makes a calendar that shows the month of a date and selects that date.
    explicit MonthCalendar(Date selected);

    /// Sets the events. The calendar keeps a copy.
    void set_events(std::vector<ScheduleEvent> events);
    /// Gives the events.
    [[nodiscard]] const std::vector<ScheduleEvent>& events() const noexcept { return events_; }

    /// Sets the day that has the today mark.
    void set_today(Date today) noexcept { today_ = today; }

    /// Gives the selected date.
    [[nodiscard]] Date selected() const noexcept { return selected_; }
    /// Selects a date and shows its month. The select function is not called.
    void set_selected(Date date) noexcept;

    /// Gives the first day of the month that shows.
    [[nodiscard]] Date month() const noexcept { return month_; }
    /// Shows a month: the month of a date.
    void show_month(Date date) noexcept;

    /// Makes the calendar compact: small cells with no pills, for the date picker. Events show as dots.
    void set_compact(bool compact) noexcept { compact_ = compact; }

    /// Sets the function that is called when the user selects a day.
    void on_select(std::function<void(Date)> fn) { on_select_ = std::move(fn); }
    /// Sets the function that is called when the user clicks a pill, with the event index.
    void on_event(std::function<void(usize)> fn) { on_event_ = std::move(fn); }
    /// Sets the function that is called when the user turns to a different month or moves the selection with the keys,
    /// without a choice. It gets the first day of the month that shows. Use it to give the calendar the events of the
    /// month.
    void on_move(std::function<void(Date)> fn) { on_move_ = std::move(fn); }

    /// Gives the rectangle of the cell of a date in the grid, or an empty rectangle when the date does not show.
    [[nodiscard]] Rect cell_rect(Date date) const noexcept;
    /// Gives the rectangles of the previous and next month buttons.
    [[nodiscard]] Rect previous_button() const noexcept;
    /// Gives the rectangle of the next month button.
    [[nodiscard]] Rect next_button() const noexcept;

    /// Gives true.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::grid.
    [[nodiscard]] Role role() const noexcept override { return Role::grid; }
    /// Gives the selected date in ISO 8601 form.
    [[nodiscard]] std::string accessible_value() const override { return selected_.iso(); }

protected:
    /// Gives the size of the grid: large cells, or small cells when compact.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the header, the weekday names, the days and the pills.
    void paint(Painter& painter, Context& ctx) const override;
    /// Selects days, changes the month and clicks pills.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Moves the selection with the arrows, Home, End, Page Up and Page Down, and selects with Enter.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    /// Gives the first day of the grid: the Monday on or before the first day of the month.
    [[nodiscard]] Date grid_start() const noexcept;
    /// Gives the area of the day cells.
    [[nodiscard]] Rect grid_area() const noexcept;
    /// Gives the height of the header with the month name and the weekday names.
    [[nodiscard]] f32 header_height() const noexcept;
    /// Gives the indexes of the events on a date, in time order.
    [[nodiscard]] std::vector<usize> events_on(Date date) const;
    /// Gives the indexes of the events on each of the 42 days of the grid, in time order, from one pass over the
    /// events.
    [[nodiscard]] std::vector<std::vector<usize>> events_by_cell() const;
    /// Gives the rectangle of the pill at a row of a cell.
    [[nodiscard]] Rect pill_rect(const Rect& cell, usize row) const noexcept;
    /// Gives the number of pills that fit in a cell, with the "more" line when needed.
    [[nodiscard]] usize pill_rows(const Rect& cell) const noexcept;
    /// Selects a date, shows its month and calls the select function.
    void choose(Context& ctx, Date date);
    /// Shows a month from user input and calls the move function.
    void move_to(Context& ctx, Date date);

    std::vector<ScheduleEvent> events_;
    std::function<void(Date)> on_select_;
    std::function<void(usize)> on_event_;
    std::function<void(Date)> on_move_;
    Date selected_;
    Date month_;
    std::optional<Date> today_;
    bool compact_{false};
};

/// A field that shows a date. A click opens a compact month calendar below it.
class DatePicker : public Widget {
public:
    /// Makes a date picker with a date.
    explicit DatePicker(Date date);
    /// Closes the open calendar.
    ~DatePicker() override;
    DatePicker(const DatePicker&) = delete;
    DatePicker& operator=(const DatePicker&) = delete;

    /// Gives the date.
    [[nodiscard]] Date date() const noexcept { return date_; }
    /// Changes the date. The change function is not called.
    void set_date(Date date) noexcept;
    /// Sets the day that has the today mark in the calendar.
    void set_today(Date today) noexcept { today_ = today; }

    /// Sets the function that is called when the user picks another date.
    void on_change(std::function<void(Date)> fn) { on_change_ = std::move(fn); }

    /// Opens the calendar.
    void open_calendar(Context& ctx);
    /// Gives the open calendar, or nullptr.
    [[nodiscard]] MonthCalendar* calendar() const noexcept { return calendar_; }

    /// Gives the date as text, for example "Tue 8 December 2026".
    [[nodiscard]] static std::string format(Date date);

    /// Gives true.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives Role::combo_box.
    [[nodiscard]] Role role() const noexcept override { return Role::combo_box; }
    /// Gives the date as text.
    [[nodiscard]] std::string accessible_value() const override { return format(date_); }

protected:
    /// Gives the size of the longest date text plus the icon, and the field height.
    Size measure_content(Context& ctx, Size available) override;
    /// Paints the field, the date and the calendar icon.
    void paint(Painter& painter, Context& ctx) const override;
    /// Opens the calendar on a press.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;
    /// Opens the calendar with Space, Enter or Alt+Down, and moves one day with Up and Down.
    bool on_key(Context& ctx, const KeyEvent& event) override;

private:
    /// Sets the date and calls the change function when it changed.
    void choose(Date date);

    std::function<void(Date)> on_change_;
    MonthCalendar* calendar_{nullptr};
    Date date_;
    std::optional<Date> today_;
};

/// Days in columns and hours in rows, with each event as a block pill from its start to its end. Events that
/// overlap share the width of the day. One day shows a day view, and seven days a week view.
class TimeGrid : public Widget {
public:
    /// Makes a grid of a number of days from a first day.
    explicit TimeGrid(Date first, int days = 7);

    /// Sets the events. The grid keeps a copy, and shows the events on its days.
    void set_events(std::vector<ScheduleEvent> events);
    /// Gives the events.
    [[nodiscard]] const std::vector<ScheduleEvent>& events() const noexcept { return events_; }

    /// Changes the first day and the number of days.
    void set_days(Date first, int days);
    /// Gives the first day.
    [[nodiscard]] Date first_day() const noexcept { return first_; }
    /// Gives the number of days.
    [[nodiscard]] int day_count() const noexcept { return days_; }

    /// Sets the hours that show, from first_hour to last_hour. The default is 8 to 24.
    void set_hours(int first_hour, int last_hour) noexcept;
    /// Sets the time of the now line, or no line with an empty value.
    void set_now(std::optional<Date> day, int minute = 0) noexcept;

    /// Sets the function that is called when the user clicks an event, with the event index.
    void on_event(std::function<void(usize)> fn) { on_event_ = std::move(fn); }
    /// Sets the function that is called when the user clicks an empty slot, with the day and the minute, on the
    /// half hour before the pointer.
    void on_slot(std::function<void(Date, int)> fn) { on_slot_ = std::move(fn); }

    /// Gives the rectangle of the block of an event, or an empty rectangle when it does not show.
    [[nodiscard]] Rect event_rect(usize index) const noexcept;
    /// Gives the y position of a minute in the grid.
    [[nodiscard]] f32 y_of(int minute) const noexcept;
    /// Gives the x range of a day column as a rectangle with the full height of the hours.
    [[nodiscard]] Rect day_rect(int column) const noexcept;

    /// Gives the index of the selected event, or -1.
    [[nodiscard]] int selected_event() const noexcept { return selected_; }
    /// Selects an event without a call to the event function. -1 selects none.
    void select_event(int index) noexcept { selected_ = index; }

    /// Gives Role::grid.
    [[nodiscard]] Role role() const noexcept override { return Role::grid; }

protected:
    /// Gives a height of 44 logical pixels for each hour, and a width of 120 for each day.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the event blocks.
    void arrange_content(Context& ctx) override;
    /// Paints the day header, the hour lines, the blocks and the now line.
    void paint(Painter& painter, Context& ctx) const override;
    /// Clicks events and slots.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;

private:
    /// Puts the events of the days in lanes, so that events that overlap are side by side.
    void place_blocks();
    /// Gives the width of the hour labels on the left.
    [[nodiscard]] static f32 gutter() noexcept { return 52; }
    /// Gives the height of the day names at the top.
    [[nodiscard]] static f32 head() noexcept { return 34; }

    std::vector<ScheduleEvent> events_;
    std::vector<Rect> blocks_;
    std::function<void(usize)> on_event_;
    std::function<void(Date, int)> on_slot_;
    Date first_;
    int days_;
    int first_hour_{8};
    int last_hour_{24};
    std::optional<Date> now_day_;
    int now_minute_{0};
    int selected_{-1};
};

/// The coming events in a list, with a heading for each day: the time, a color dot and the title.
class AgendaList : public Widget {
public:
    /// Makes an empty agenda.
    AgendaList() = default;

    /// Sets the events. The agenda sorts a copy by date and time.
    void set_events(std::vector<ScheduleEvent> events);
    /// Gives the events in the order of the list.
    [[nodiscard]] const std::vector<ScheduleEvent>& events() const noexcept { return events_; }

    /// Sets the day that shows as "Today".
    void set_today(Date today) noexcept { today_ = today; }

    /// Sets the function that is called when the user clicks an event, with its index in events().
    void on_event(std::function<void(usize)> fn) { on_event_ = std::move(fn); }

    /// Gives the rectangle of the row of an event.
    [[nodiscard]] Rect row_rect(usize index) const noexcept { return rows_[index]; }

    /// Gives Role::list.
    [[nodiscard]] Role role() const noexcept override { return Role::list; }

protected:
    /// Gives the height of the headings and the rows.
    Size measure_content(Context& ctx, Size available) override;
    /// Puts the headings and the rows.
    void arrange_content(Context& ctx) override;
    /// Paints the headings and the rows.
    void paint(Painter& painter, Context& ctx) const override;
    /// Clicks rows.
    bool on_pointer(Context& ctx, const PointerEvent& event) override;

private:
    /// Gives the text of a day heading: "Today", "Tomorrow" or the date.
    [[nodiscard]] std::string heading(Date date) const;

    std::vector<ScheduleEvent> events_;
    std::vector<Rect> rows_;
    std::vector<std::pair<Date, f32>> headings_;
    std::function<void(usize)> on_event_;
    std::optional<Date> today_;
    int hover_{-1};
};

}  // namespace dc::ui
