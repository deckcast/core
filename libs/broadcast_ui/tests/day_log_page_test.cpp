// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "station_test.hpp"

#include <array>
#include <string>

namespace {

using namespace dc::broadcast_ui;
using namespace dc::broadcast_ui::test;
using dc::broadcast::AsRunEntry;
using dc::broadcast::AsRunState;
using dc::broadcast::ItemKind;
namespace ui = dc::ui;

/// The page of the day log.
class DayLogPageTest : public StationPageTest<DayLogPage> {
protected:
    /// Writes four entries: on time, late, failed and added by a person.
    void SetUp() override {
        std::array<AsRunEntry, 4> log;
        for (dc::usize i = 0; i < log.size(); ++i) {
            log[i].title = std::string(1, static_cast<char>('A' + i));
            log[i].planned_ms = log[i].starts_ms = friday + static_cast<dc::s64>(i) * 4 * minute;
            log[i].ends_ms = log[i].starts_ms + 4 * minute;
        }
        log[1].starts_ms += 6 * second;
        log[2].kind = ItemKind::advert;
        log[2].state = AsRunState::failed;
        log[3].planned_ms = 0;
        log[3].person = "Sam";
        ASSERT_TRUE(other->log->append(channel, log).ok());
        window.tick();
    }
};

/// Checks the cells.
TEST_F(DayLogPageTest, ShowsTheLog) {
    const auto* table = window.find<StateTable>("As-run log");
    ASSERT_EQ(table->row_count(), 4U);
    EXPECT_EQ(table->text(0, 2), "0");
    EXPECT_EQ(table->text(1, 1), "00:04:06");
    EXPECT_EQ(table->text(1, 2), "+6 s");
    EXPECT_EQ(table->text(1, 5), "3:54");
    EXPECT_EQ(table->text(2, 1), "-");
    EXPECT_EQ(table->text(2, 6), "Failed");
    EXPECT_EQ(table->text(3, 0), "-");
    EXPECT_EQ(table->text(3, 6), "Not in the rundown, by Sam");
}

/// Checks the filter, which stays when the log grows.
TEST_F(DayLogPageTest, FiltersTheDifferences) {
    window.page.show_only_differences(true);
    window.layout();
    const auto* table = window.find<StateTable>("As-run log");
    ASSERT_EQ(table->row_count(), 3U);
    EXPECT_EQ(table->text(0, 3), "B");
    AsRunEntry entry;
    entry.planned_ms = entry.starts_ms = friday + hour;
    entry.ends_ms = entry.starts_ms + minute;
    ASSERT_TRUE(other->log->append(channel, {&entry, 1}).ok());
    window.tick();
    EXPECT_EQ(table->row_count(), 3U);
    EXPECT_EQ(window.page.summary().aired, 4U);
}

/// Checks the numbers and the chart.
TEST_F(DayLogPageTest, ShowsTheSummary) {
    const auto* numbers = window.find<StateTable>("Summary");
    EXPECT_EQ(numbers->text(0, 1), "3");
    EXPECT_EQ(numbers->text(1, 1), "1");
    EXPECT_EQ(numbers->text(2, 1), "1");
    EXPECT_EQ(numbers->text(3, 1), "0 of 1");
    EXPECT_EQ(window.find<DriftChart>("Largest difference in each hour")->accessible_value(), "00:00 +6 s");
}

/// Checks a day without a log.
TEST_F(DayLogPageTest, ShowsAnEmptyDay) {
    ASSERT_TRUE(window.click("Previous day"));
    EXPECT_NE(window.find<ui::Label>("Nothing played on this day."), nullptr);
}

/// Checks the bars: early goes to the left, late to the right, and the largest one fills its side.
TEST(DriftChart, PutsTheBars) {
    ui::Root root(ui::Theme::make(ui::Product::air, ui::Mode::dark));
    auto& chart = root.set_content(std::make_unique<DriftChart>());
    chart.show({{"00:00", -20'000, "-20 s", false}, {"01:00", 10'000, "+10 s", false}, {"02:00", 0, "0", true}});
    root.layout({300, 200});
    EXPECT_FLOAT_EQ(chart.bar_rect(0).right(), chart.bar_rect(1).x);
    EXPECT_FLOAT_EQ(chart.bar_rect(0).width, 2 * chart.bar_rect(1).width);
    EXPECT_FLOAT_EQ(chart.bar_rect(2).width, 2);
}

}  // namespace
