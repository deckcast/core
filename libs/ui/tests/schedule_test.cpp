// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the scheduling widgets: date arithmetic, the month calendar, the date picker, the time grid and the
// agenda list.

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/ui/ui.hpp>

#include "test_util.hpp"

namespace dc::ui {
namespace {

using test::click;
using test::key;

/// Checks the day numbers, the weekdays and the month arithmetic against known dates.
TEST(Date, Arithmetic) {
    EXPECT_EQ(Date::of(1970, 1, 1).to_days(), 0);
    EXPECT_EQ(Date::of(2000, 3, 1).to_days(), 11017);
    EXPECT_EQ(Date::from_days(-1), Date::of(1969, 12, 31));
    EXPECT_EQ(Date::of(2026, 12, 8).weekday(), 1);  // A Tuesday.
    EXPECT_EQ(Date::of(1970, 1, 1).weekday(), 3);   // A Thursday.
    EXPECT_EQ(Date::of(2026, 12, 31).add_days(1), Date::of(2027, 1, 1));
    EXPECT_EQ(Date::of(2028, 1, 31).add_months(1), Date::of(2028, 2, 29));
    EXPECT_EQ(Date::of(2027, 1, 31).add_months(1), Date::of(2027, 2, 28));
    EXPECT_EQ(Date::of(2027, 1, 15).add_months(-13), Date::of(2025, 12, 15));
    EXPECT_EQ(Date::days_in_month(1900, 2), 28);
    EXPECT_EQ(Date::days_in_month(2000, 2), 29);
    EXPECT_TRUE(Date::of(2026, 2, 28).valid());
    EXPECT_FALSE(Date::of(2026, 2, 29).valid());
    EXPECT_EQ(Date::of(2026, 12, 8).iso(), "2026-12-08");
    EXPECT_EQ(time_text(18 * 60 + 5), "18:05");
    EXPECT_EQ(DatePicker::format(Date::of(2026, 12, 8)), "Tue 8 December 2026");
    for (long long d = -800000; d <= 800000; d += 997) {
        EXPECT_EQ(Date::from_days(d).to_days(), d);
    }
}

/// A root of 800 × 700 with a month calendar of December 2026.
struct CalendarFixture {
    /// Makes the root and the calendar.
    CalendarFixture() {
        auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
        cal = &col.emplace<MonthCalendar>(Date::of(2026, 12, 9));
        std::vector<ScheduleEvent> events;
        events.emplace_back("Soundcheck", Date::of(2026, 12, 9), 18 * 60, 19 * 60);
        events.emplace_back("Release day", Date::of(2026, 12, 11));
        cal->set_events(std::move(events));
        root.layout({800, 700});
    }

    Root root{test::floor_dark()};
    MonthCalendar* cal{nullptr};
};

/// Checks that the grid starts on the Monday before the first day, and that a click selects a day.
TEST(MonthCalendar, ClickSelectsDay) {
    CalendarFixture f;
    Date picked{};
    f.cal->on_select([&picked](Date d) { picked = d; });
    const Rect first = f.cal->cell_rect(Date::of(2026, 11, 30));
    EXPECT_FALSE(first.empty());
    EXPECT_FLOAT_EQ(first.x, f.cal->bounds().x);
    EXPECT_TRUE(f.cal->cell_rect(Date::of(2026, 11, 29)).empty());
    click(f.root, f.cal->cell_rect(Date::of(2026, 12, 24)).center());
    EXPECT_EQ(picked, Date::of(2026, 12, 24));
    EXPECT_EQ(f.cal->selected(), Date::of(2026, 12, 24));
    // A day of the next month shows that month.
    click(f.root, f.cal->cell_rect(Date::of(2027, 1, 2)).center());
    EXPECT_EQ(f.cal->month(), Date::of(2027, 1, 1));
}

/// Checks that a click on a pill calls the event function with the event index.
TEST(MonthCalendar, ClickOnPill) {
    CalendarFixture f;
    usize clicked = 99;
    f.cal->on_event([&clicked](usize i) { clicked = i; });
    const Rect cell = f.cal->cell_rect(Date::of(2026, 12, 11));
    click(f.root, {cell.x + 30, cell.y + 28 + 9});
    EXPECT_EQ(clicked, 1u);
}

/// Checks the month buttons and the keys.
TEST(MonthCalendar, MonthButtonsAndKeys) {
    CalendarFixture f;
    std::vector<Date> moves;
    f.cal->on_move([&moves](Date first) { moves.push_back(first); });
    click(f.root, f.cal->next_button().center());
    EXPECT_EQ(moves, std::vector{Date::of(2027, 1, 1)});
    EXPECT_EQ(f.cal->month(), Date::of(2027, 1, 1));
    click(f.root, f.cal->previous_button().center());
    click(f.root, f.cal->previous_button().center());
    EXPECT_EQ(f.cal->month(), Date::of(2026, 11, 1));
    f.cal->set_selected(Date::of(2026, 12, 9));
    f.root.set_focus(f.cal, true);
    key(f.root, Key::right);
    key(f.root, Key::down);
    EXPECT_EQ(f.cal->selected(), Date::of(2026, 12, 17));
    key(f.root, Key::home);
    EXPECT_EQ(f.cal->selected(), Date::of(2026, 12, 14));
    key(f.root, Key::page_down);
    EXPECT_EQ(f.cal->selected(), Date::of(2027, 1, 14));
    EXPECT_EQ(f.cal->month(), Date::of(2027, 1, 1));
    EXPECT_EQ(f.cal->accessible_value(), "2027-01-14");
    EXPECT_EQ(moves.size(), 7u);
    EXPECT_EQ(moves.back(), Date::of(2027, 1, 1));
}

/// Checks that the date picker opens a compact calendar, and that a click on a day picks it and closes the calendar.
TEST(DatePicker, PicksADay) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    col.set_align(Align::start);
    auto& picker = col.emplace<DatePicker>(Date::of(2026, 12, 9));
    Date changed{};
    picker.on_change([&changed](Date d) { changed = d; });
    root.layout({600, 600});
    click(root, picker.bounds().center());
    ASSERT_NE(picker.calendar(), nullptr);
    EXPECT_GE(picker.calendar()->bounds().y, picker.bounds().bottom());
    click(root, picker.calendar()->cell_rect(Date::of(2026, 12, 19)).center());
    EXPECT_EQ(picker.calendar(), nullptr);
    EXPECT_EQ(root.popup_count(), 0u);
    EXPECT_EQ(changed, Date::of(2026, 12, 19));
    EXPECT_EQ(picker.accessible_value(), "Sat 19 December 2026");
    key(root, Key::up);
    EXPECT_EQ(picker.date(), Date::of(2026, 12, 18));
}

/// Checks that events that overlap share the day, that the blocks follow the times, and the clicks on blocks and
/// on empty slots.
TEST(TimeGrid, LanesAndClicks) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    auto& grid = col.emplace<TimeGrid>(Date::of(2026, 12, 7), 7);
    grid.set_hours(17, 24);
    std::vector<ScheduleEvent> events;
    events.emplace_back("Soundcheck", Date::of(2026, 12, 9), 18 * 60, 19 * 60);
    events.emplace_back("Call", Date::of(2026, 12, 9), 18 * 60 + 30, 19 * 60 + 30);
    events.emplace_back("Gig", Date::of(2026, 12, 9), 21 * 60, 24 * 60);
    events.emplace_back("Next week", Date::of(2026, 12, 14), 18 * 60, 19 * 60);
    grid.set_events(std::move(events));
    root.layout({900, 500});
    const Rect a = grid.event_rect(0);
    const Rect b = grid.event_rect(1);
    const Rect c = grid.event_rect(2);
    const Rect day = grid.day_rect(2);
    EXPECT_LT(a.right(), b.x + 0.01f);  // Side by side.
    EXPECT_LT(a.width, day.width / 2);
    EXPECT_GE(c.width, day.width - 8);  // Alone in its group: the full width.
    EXPECT_NEAR(a.y, grid.y_of(18 * 60) + 1, 1.0f);
    EXPECT_NEAR(c.bottom(), grid.y_of(24 * 60) - 1, 1.0f);
    EXPECT_TRUE(grid.event_rect(3).empty());
    usize clicked = 99;
    grid.on_event([&clicked](usize i) { clicked = i; });
    Date slot_day{};
    int slot = -1;
    grid.on_slot([&](Date d, int m) {
        slot_day = d;
        slot = m;
    });
    click(root, b.center());
    EXPECT_EQ(clicked, 1u);
    EXPECT_EQ(grid.selected_event(), 1);
    const Rect thu = grid.day_rect(3);
    click(root, {thu.center().x, grid.y_of(20 * 60 + 40)});
    EXPECT_EQ(slot_day, Date::of(2026, 12, 10));
    EXPECT_EQ(slot, 20 * 60 + 30);
}

/// Checks that the agenda sorts the events and puts a heading before each day.
TEST(AgendaList, SortsAndClicks) {
    Root root{test::floor_dark()};
    auto& col = root.set_content(std::make_unique<Stack>(Axis::vertical));
    auto& agenda = col.emplace<AgendaList>();
    std::vector<ScheduleEvent> events;
    events.emplace_back("Gig", Date::of(2026, 12, 9), 21 * 60, 24 * 60);
    events.emplace_back("Release day", Date::of(2026, 12, 11));
    events.emplace_back("Soundcheck", Date::of(2026, 12, 9), 18 * 60, 19 * 60);
    agenda.set_events(std::move(events));
    root.layout({400, 400});
    ASSERT_EQ(agenda.events().size(), 3u);
    EXPECT_EQ(agenda.events()[0].title, "Soundcheck");
    EXPECT_EQ(agenda.events()[1].title, "Gig");
    EXPECT_FLOAT_EQ(agenda.row_rect(1).y, agenda.row_rect(0).bottom());  // The same day: no heading.
    EXPECT_GT(agenda.row_rect(2).y, agenda.row_rect(1).bottom() + 20);   // A new day: a heading.
    usize clicked = 99;
    agenda.on_event([&clicked](usize i) { clicked = i; });
    click(root, agenda.row_rect(2).center());
    EXPECT_EQ(clicked, 2u);
}

}  // namespace
}  // namespace dc::ui
