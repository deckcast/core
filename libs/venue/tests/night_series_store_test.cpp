// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/changes.hpp>
#include <deckcast/venue/night_store.hpp>
#include <deckcast/venue/singer_store.hpp>

#include "venue_db_test.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace dc::venue;
using dc::ErrorCode;
using dc::s64;
using dc::venue::test::at;
using dc::venue::test::evening;
using dc::venue::test::open_store;

constexpr s64 day_ms = 86'400'000;

/// The day number of the sample night in UTC.
constexpr s64 first_day = evening / day_ms;

/// Runs a test on one back end with the sample night, one block and one moment.
class Series : public dc::venue::test::VenueTest {
protected:
    /// Opens the store and adds the night.
    void SetUp() override {
        VenueTest::SetUp();
        if (IsSkipped() || HasFatalFailure()) {
            return;
        }
        store_ = open_store<NightStore>(config_, "vox");
        ASSERT_NE(store_, nullptr);
        night_ = store_->add_night(dc::venue::test::sample_night()).value();
        NightBlock block = dc::venue::test::block(0, "vox", 0, 120, BlockKind::karaoke);
        block.night = night_;
        ASSERT_TRUE(store_->add_block(block).ok());
        NightMoment moment = dc::venue::test::moment(0, "vox", 30);
        moment.night = night_;
        ASSERT_TRUE(store_->add_moment(moment).ok());
    }

    /// Repeats the sample night each week.
    SeriesId repeat() {
        auto id = store_->add_series(night_, "UTC", "FREQ=WEEKLY");
        EXPECT_TRUE(id.ok()) << (id.ok() ? "" : id.error().message);
        return id.ok() ? id.value() : 0;
    }

    /// Gives the days that are planned in the three weeks from the sample night.
    std::vector<s64> planned_days() {
        auto planned = store_->planned_nights(evening, evening + 20 * day_ms);
        EXPECT_TRUE(planned.ok()) << (planned.ok() ? "" : planned.error().message);
        std::vector<s64> days;
        if (planned.ok()) {
            for (const PlannedNight& p : planned.value()) {
                days.push_back(p.day);
            }
        }
        return days;
    }

    /// Gives the number of nights in the year after the sample night.
    dc::usize night_count() { return store_->nights(evening, evening + 365 * day_ms).value().size(); }

    std::unique_ptr<NightStore> store_;
    NightId night_{0};
};

/// Checks that the night becomes the first of the series, and that the model night is not in the list.
TEST_P(Series, RepeatsANight) {
    const SeriesId id = repeat();
    const auto all = store_->series();
    ASSERT_TRUE(all.ok()) << all.error().message;
    ASSERT_EQ(all.value().size(), 1U);
    const NightSeries& series = all.value()[0];
    EXPECT_EQ(series.id, id);
    EXPECT_EQ(series.zone, "UTC");
    EXPECT_EQ(series.rule, "FREQ=WEEKLY");
    EXPECT_NE(series.model.id, night_);
    EXPECT_EQ(series.model.title, "Friday Night");
    EXPECT_EQ(series.model.starts_ms, evening);
    EXPECT_EQ(night_count(), 1U);
    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 7, first_day + 14}));
}

/// Checks the errors for a series that is not possible. Nothing stays in the database.
TEST_P(Series, RefusesABadSeries) {
    EXPECT_EQ(store_->add_series(999, "UTC", "FREQ=WEEKLY").error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->add_series(night_, "Mars/Base", "FREQ=WEEKLY").error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->add_series(night_, "UTC", "weekly").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->add_series(night_, "UTC", std::string(501, 'x')).error().code, ErrorCode::invalid_argument);
    EXPECT_TRUE(store_->series().value().empty());
    EXPECT_EQ(night_count(), 1U);
}

/// Checks that a night, or a model night, is in one series only.
TEST_P(Series, ANightIsInOneSeries) {
    repeat();
    const NightId model = store_->series().value()[0].model.id;
    EXPECT_EQ(store_->add_series(night_, "UTC", "FREQ=DAILY").error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->add_series(model, "UTC", "FREQ=DAILY").error().code, ErrorCode::conflict);
}

/// Checks that a new night has the blocks, the moments and the turn settings of the model night.
TEST_P(Series, MakesANight) {
    auto singers = open_store<SingerStore>(config_, "vox");
    ASSERT_NE(singers, nullptr);
    TurnSettings settings;
    settings.kind = TurnKind::between_tracks;
    settings.tracks_between = 5;
    ASSERT_TRUE(singers->set_turns(night_, settings).ok());

    const SeriesId id = repeat();
    const auto made = store_->make_night(id, first_day + 7);
    ASSERT_TRUE(made.ok()) << made.error().message;
    const auto plan = store_->plan(made.value());
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().night.starts_ms, evening + 7 * day_ms);
    ASSERT_EQ(plan.value().blocks.size(), 1U);
    EXPECT_EQ(plan.value().blocks[0].ends_ms, at(120) + 7 * day_ms);
    ASSERT_EQ(plan.value().moments.size(), 1U);
    EXPECT_EQ(plan.value().moments[0].at_ms, at(30) + 7 * day_ms);
    const auto list = singers->list(made.value());
    ASSERT_TRUE(list.ok()) << list.error().message;
    EXPECT_EQ(list.value().settings.kind, TurnKind::between_tracks);
    EXPECT_EQ(list.value().settings.tracks_between, 5);

    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 14}));
    EXPECT_EQ(store_->make_night(id, first_day + 7).value(), made.value());
    EXPECT_EQ(store_->make_night(id, first_day).value(), night_);
    EXPECT_EQ(night_count(), 2U);
    EXPECT_EQ(store_->make_night(id, first_day + 8).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->make_night(999, first_day + 7).error().code, ErrorCode::not_found);
}

/// Checks that a change of the model night changes only the nights that are not made.
TEST_P(Series, TheModelChangesTheNextNights) {
    const SeriesId id = repeat();
    const NightId made = store_->make_night(id, first_day + 7).value();
    Night model = store_->series().value()[0].model;
    model.title = "Karaoke Night";
    model.starts_ms = at(60);
    ASSERT_TRUE(store_->update_night(model).ok());
    EXPECT_EQ(store_->plan(made).value().night.title, "Friday Night");
    const auto planned = store_->planned_nights(evening, evening + 20 * day_ms);
    ASSERT_TRUE(planned.ok()) << planned.error().message;
    ASSERT_EQ(planned.value().size(), 1U);
    EXPECT_EQ(planned.value()[0].night.title, "Karaoke Night");
    EXPECT_EQ(planned.value()[0].night.starts_ms, at(60) + 14 * day_ms);
}

/// Checks a date that a person skips and plans again.
TEST_P(Series, SkipsAndRestoresANight) {
    const SeriesId id = repeat();
    ASSERT_TRUE(store_->skip_night(id, first_day + 7).ok());
    EXPECT_TRUE(store_->skip_night(id, first_day + 7).ok());
    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 14}));
    EXPECT_EQ(store_->make_night(id, first_day + 7).error().code, ErrorCode::conflict);
    EXPECT_EQ(store_->skip_night(id, first_day + 8).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->skip_night(id, first_day).error().code, ErrorCode::conflict);

    ASSERT_TRUE(store_->restore_night(id, first_day + 7).ok());
    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 7, first_day + 14}));
    EXPECT_EQ(store_->restore_night(id, first_day + 7).error().code, ErrorCode::not_found);
    EXPECT_EQ(store_->restore_night(id, first_day).error().code, ErrorCode::conflict);
}

/// Checks that the series does not plan a night again that a person removed, until a person restores it.
TEST_P(Series, ARemovedNightStaysAway) {
    const SeriesId id = repeat();
    const NightId made = store_->make_night(id, first_day + 7).value();
    ASSERT_TRUE(store_->remove_night(made).ok());
    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 14}));
    EXPECT_EQ(store_->make_night(id, first_day + 7).error().code, ErrorCode::conflict);
    ASSERT_TRUE(store_->restore_night(id, first_day + 7).ok());
    EXPECT_TRUE(store_->make_night(id, first_day + 7).ok());
}

/// Checks a new rule, and the errors.
TEST_P(Series, ChangesTheRule) {
    const SeriesId id = repeat();
    ASSERT_TRUE(store_->update_series(id, "+01:00", "FREQ=WEEKLY;INTERVAL=2").ok());
    EXPECT_EQ(store_->series().value()[0].zone, "+01:00");
    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 14}));
    EXPECT_EQ(store_->update_series(id, "UTC", "weekly").error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(store_->update_series(999, "UTC", "FREQ=WEEKLY").error().code, ErrorCode::not_found);
}

/// Checks that the made nights stay when a person removes the series.
TEST_P(Series, RemovesASeries) {
    const SeriesId id = repeat();
    ASSERT_TRUE(store_->make_night(id, first_day + 7).ok());
    ASSERT_TRUE(store_->remove_series(id).ok());
    EXPECT_TRUE(store_->series().value().empty());
    EXPECT_TRUE(planned_days().empty());
    EXPECT_EQ(night_count(), 2U);
    EXPECT_EQ(store_->remove_series(id).error().code, ErrorCode::not_found);
}

/// Checks that the nights of two series are in the order of their start.
TEST_P(Series, MixesTwoSeries) {
    repeat();
    Night other = dc::venue::test::sample_night();
    other.starts_ms += day_ms;
    other.ends_ms += day_ms;
    const NightId sunday = store_->add_night(other).value();
    ASSERT_TRUE(store_->add_series(sunday, "UTC", "FREQ=WEEKLY").ok());
    EXPECT_EQ(planned_days(), (std::vector<s64>{first_day + 7, first_day + 8, first_day + 14, first_day + 15}));
}

/// Checks that a different program reads a change of the series.
TEST_P(Series, RecordsAChange) {
    const SeriesId id = repeat();
    dc::db::ChangeReader reader(dc::db::latest_change_id(store_->connection()).value());
    ASSERT_TRUE(store_->skip_night(id, first_day + 7).ok());
    const auto batch = reader.poll(store_->connection());
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    ASSERT_EQ(batch.value().changes.size(), 1U);
    EXPECT_EQ(batch.value().changes[0].entity, "series");
    EXPECT_EQ(batch.value().changes[0].entity_id, id);
}

/// Checks that two programs that make the same night at the same time get one night.
TEST_P(Series, TwoProgramsMakeOneNight) {
    const SeriesId id = repeat();
    auto floor = open_store<NightStore>(config_, "floor");
    ASSERT_NE(floor, nullptr);
    for (s64 day = first_day + 7; day < first_day + 70; day += 7) {
        EXPECT_EQ(
            dc::venue::test::count_winners(*store_, *floor, [&](NightStore& s) { return s.make_night(id, day).ok(); }),
            2);
    }
    EXPECT_EQ(night_count(), 10U);
}

INSTANTIATE_TEST_SUITE_P(AllBackends, Series, dc::db::test::all_backends(), dc::db::test::backend_name);

}  // namespace
