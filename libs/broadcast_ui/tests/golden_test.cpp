// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Golden-image tests of the screens. To make new golden images after an intended change, run the tests with
// DC_UI_UPDATE_GOLDEN=1 and check the new PNG files in tests/golden before you commit them.
//
// Air and Roll show the same station with the same code. Only the theme and the frame rate are different.

#include <deckcast/app/application.hpp>

#include "db_test_util.hpp"
#include "golden_compare.hpp"
#include "sample_station.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
namespace ui = dc::ui;
using dc::broadcast::ChannelKind;

/// One program that uses the screens.
struct Program {
    const char* name;
    ui::Product product;
    ui::Mode mode;
    ChannelKind kind;
    dc::broadcast::TickRate rate;
};

constexpr Program air{"air", ui::Product::air, ui::Mode::dark, ChannelKind::radio, {}};
constexpr Program roll{"roll", ui::Product::roll, ui::Mode::light, ChannelKind::tv, {25, 1}};

/// Does nothing before the picture.
template <class PageType>
void leave(PageWindow<PageType>& /*window*/) {}

/// Compares a page of a program with its golden image, on Friday at 14:20. The rundown is made at the start of the day,
/// and the log has the items until now.
template <class PageType>
void expect_page(const Program& program, const char* page, void (*prepare)(PageWindow<PageType>&) = leave<PageType>) {
    const dc::db::test::TempDatabase file("broadcast_ui_golden");
    const auto theme = ui::Theme::make(program.product, program.mode);
    constexpr dc::s64 present = 14 * hour + 20 * minute;
    auto station = std::move(Station::open(file.config(), "test")).value();
    const auto channel = add_channel(*station->plans, program.kind, program.rate);
    PageWindow<PageType> window(file.config(), 0, theme, {.kind = program.kind}, sample_library(400));
    window.tick();
    window.page_link->make_rundown([](const dc::Error& error) { FAIL() << error.message; });
    window.tick();
    window.now += present;
    const auto items = station->log->rundown(channel, friday, friday + 24 * hour).value();
    ASSERT_TRUE(station->log->append(channel, play(items, window.now)).ok());
    window.tick();
    prepare(window);
    window.settle();
    window.root.set_focus(nullptr);
    ui::expect_golden(dc::app::draw_root(window.root, {1280, 760}, 1.0F), DC_BROADCAST_UI_GOLDEN_DIR,
                      std::string(page) + "_" + program.name + ".png");
}

/// Selects the first event of a show in the calendar.
void select_show(PageWindow<SchedulePage>& window) {
    const auto& events = window.page.instances();
    for (dc::usize i = 0; i < events.size(); ++i) {
        if (events[i].title == "Holiday special") {
            window.page.select(i);
        }
    }
}

/// Selects a slot.
void select_slot(PageWindow<ClockwheelPage>& window) {
    window.select("Slots", 3);
}

/// Checks the same rundown in both programs.
TEST(BroadcastGolden, Rundown) {
    const auto present = [](PageWindow<RundownPage>& window) { window.page.go_to_present(); };
    expect_page<RundownPage>(air, "rundown", present);
    expect_page<RundownPage>(roll, "rundown", present);
}

/// Checks the week in both programs.
TEST(BroadcastGolden, Schedule) {
    expect_page<SchedulePage>(air, "schedule", select_show);
    expect_page<SchedulePage>(roll, "schedule", select_show);
}

/// Checks the month.
TEST(BroadcastGolden, ScheduleMonth) {
    expect_page<SchedulePage>(roll, "schedule_month", [](PageWindow<SchedulePage>& window) {
        window.page.show_range(ScheduleRange::month, friday_day);
    });
}

/// Checks the log with all its entries, and with the differences only.
TEST(BroadcastGolden, DayLog) {
    expect_page<DayLogPage>(air, "day_log",
                            [](PageWindow<DayLogPage>& window) { window.page.show_only_differences(true); });
    expect_page<DayLogPage>(roll, "day_log");
}

/// Checks the clockwheel in both programs.
TEST(BroadcastGolden, Clockwheel) {
    expect_page<ClockwheelPage>(air, "clockwheel", select_slot);
    expect_page<ClockwheelPage>(roll, "clockwheel", select_slot);
}

}  // namespace
