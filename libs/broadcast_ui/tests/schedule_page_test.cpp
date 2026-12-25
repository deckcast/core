// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "station_test.hpp"

#include <algorithm>
#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
using dc::s64;
using dc::usize;
namespace ui = dc::ui;

/// The page of the schedule. The week has a cancelled breakfast on Friday.
class SchedulePageTest : public StationPageTest<SchedulePage> {
protected:
    /// Selects the first event with a title.
    bool pick(const std::string& title) {
        const auto& events = window.page.instances();
        const auto found = std::ranges::find(events, title, &dc::broadcast::ShowInstance::title);
        window.page.select(found == events.end() ? std::nullopt
                                                 : std::optional(static_cast<usize>(found - events.begin())));
        window.layout();
        return found != events.end();
    }

    /// Counts the events with a title.
    s64 count(const std::string& title) {
        return std::ranges::count(window.page.instances(), title, &dc::broadcast::ShowInstance::title);
    }
};

/// Checks the ranges, and that the calendar cuts an event at midnight.
TEST_F(SchedulePageTest, ShowsTheRanges) {
    EXPECT_EQ(count("Breakfast"), 4);
    const auto* grid = window.find<ui::TimeGrid>("Schedule");
    EXPECT_EQ(grid->day_count(), 7);
    EXPECT_EQ(std::ranges::count(grid->events(), "Late night", &ui::ScheduleEvent::title), 2);
    window.page.show_range(ScheduleRange::day, friday_day + 1);
    window.layout();
    EXPECT_EQ(grid->day_count(), 1);
    EXPECT_EQ(count("Football"), 1);
    window.page.show_range(ScheduleRange::month, friday_day);
    window.layout();
    EXPECT_NE(window.find<ui::MonthCalendar>("Schedule"), nullptr);
    EXPECT_EQ(count("Breakfast"), 14);
}

/// Checks that the calendar gets the events of a month that a person turns to.
TEST_F(SchedulePageTest, TurnsTheMonth) {
    window.page.show_range(ScheduleRange::month, friday_day);
    window.layout();
    auto* month = window.find<ui::MonthCalendar>("Schedule");
    window.root.set_focus(month);
    ui::KeyEvent key;
    key.key = ui::Key::page_down;
    (void)window.root.dispatch(key);
    window.layout();
    EXPECT_EQ(month->month(), ui::Date::of(2027, 1, 1));
    EXPECT_EQ(month->selected(), ui::Date::of(2027, 1, 25));
    EXPECT_GT(count("Breakfast"), 20);
}

/// Checks the buttons for the week.
TEST_F(SchedulePageTest, StepsThroughTheWeeks) {
    ASSERT_TRUE(window.click("Next range"));
    EXPECT_EQ(window.find<ui::TimeGrid>("Schedule")->first_day(), ui::Date::of(2026, 12, 28));
    EXPECT_EQ(count("Breakfast"), 5);
    ASSERT_TRUE(window.click("Today"));
    EXPECT_EQ(window.find<ui::TimeGrid>("Schedule")->first_day(), ui::Date::of(2026, 12, 21));
}

/// Checks a new show that goes past midnight and repeats each day.
TEST_F(SchedulePageTest, AddsAShow) {
    window.page.new_show(friday_day, 22 * 60 + 30);
    window.settle();
    ASSERT_TRUE(window.click("Save"));
    window.type("Name", "Night");
    window.type("End", "00:30");
    window.choose("Repeat", 1);
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(count("Night"), 3);
    const auto time = plan().times.back();
    EXPECT_EQ(time.length_s, 7200);
    EXPECT_EQ(time.rule, "FREQ=DAILY");
}

/// Checks that a change of only one event leaves the others, and that a person can take it back.
TEST_F(SchedulePageTest, ChangesOneEvent) {
    ASSERT_TRUE(pick("Drive"));
    ASSERT_TRUE(window.click("Change only this one"));
    window.type("Name", "Drive extra");
    window.type("End", "20:00");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(count("Drive"), 4);
    ASSERT_TRUE(pick("Drive extra"));
    ASSERT_TRUE(window.click("Use the usual time and texts again"));
    EXPECT_EQ(count("Drive"), 5);
}

/// Checks a cancelled event in the list "To check".
TEST_F(SchedulePageTest, CancelsAndPutsBack) {
    ASSERT_TRUE(pick("Drive"));
    ASSERT_TRUE(window.click("Cancel this one"));
    EXPECT_EQ(count("Drive"), 4);
    const auto* checks = window.find<StateTable>("To check");
    EXPECT_EQ(checks->text(0, 1), "Drive: cancelled");
    EXPECT_FALSE(window.click("Put back the usual show"));
    window.select("To check", 0);
    ASSERT_TRUE(window.click("Put back the usual show"));
    EXPECT_EQ(count("Drive"), 5);
    EXPECT_EQ(checks->text(0, 1), "Breakfast: cancelled");
    EXPECT_EQ(checks->text(1, 1), "Midday, Football: same time");
    EXPECT_EQ(checks->text(1, 0), "26 Dec 13:00");
}

/// Checks that a change of the time makes an old change lost, and that a special rule and the length stay.
TEST_F(SchedulePageTest, ChangesATime) {
    auto time = plan().times.front();
    time.rule = "FREQ=WEEKLY;BYDAY=MO,WE,FR";
    time.length_s = 26 * 3600;
    ASSERT_TRUE(other->plans->save(time).ok());
    window.tick();
    ASSERT_TRUE(pick("Breakfast"));
    ASSERT_TRUE(window.click("Change the time"));
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(plan().times.front().rule, time.rule);
    EXPECT_EQ(plan().times.front().length_s, time.length_s);
    ASSERT_TRUE(window.click("Change the time"));
    window.type("Start", "05:00");
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(plan().times.front().length_s, 3 * 3600);
    EXPECT_EQ(window.find<StateTable>("To check")->text(0, 1), "Breakfast: lost change");
}

/// Checks the dialog of a show, and that Remove takes all its times away.
TEST_F(SchedulePageTest, ChangesAndRemovesAShow) {
    ASSERT_TRUE(pick("Drive"));
    ASSERT_TRUE(window.click("Change the show"));
    window.type("Name", "Home run");
    window.choose("Clockwheel", 1);
    ASSERT_TRUE(window.click("Save"));
    EXPECT_EQ(count("Home run"), 5);
    const auto shows = plan().shows;
    const auto show = std::ranges::find(shows, "Home run", &dc::broadcast::Show::title);
    ASSERT_NE(show, shows.end());
    EXPECT_NE(show->clockwheel, 0);
    ASSERT_TRUE(window.click("Change the show"));
    ASSERT_TRUE(window.click("Remove"));
    EXPECT_EQ(count("Home run"), 0);
}

/// Checks that the rundown page opens on the day of the show.
TEST_F(SchedulePageTest, OpensTheRundown) {
    bool opened = false;
    window.page.on_open_rundown([&opened] { opened = true; });
    ASSERT_TRUE(pick("Football"));
    ASSERT_TRUE(window.click("Open the rundown"));
    EXPECT_TRUE(opened);
    EXPECT_EQ(window.page.view().day, friday_day + 1);
}

}  // namespace
