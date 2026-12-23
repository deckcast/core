// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The functions of NightStore for the nights that repeat.

#include <deckcast/venue/night_store.hpp>

#include "checks.hpp"
#include "night_rows.hpp"

#include <deckcast/db/read_rows.hpp>

#include <algorithm>
#include <iterator>
#include <string>
#include <tuple>
#include <utility>

namespace dc::venue {

namespace {

using db::Batch;
using db::ChangeType;
using db::read_row;
using db::read_rows;

/// The entity of the changes of a series.
constexpr std::string_view series_entity = "series";

constexpr std::string_view series_columns =
    "SELECT s.id, s.zone_name, s.rule_text, n.id, n.title, n.venue_name, n.starts_ms, n.ends_ms "
    "FROM venue_series s JOIN venue_night n ON n.id = s.night_id ";

/// Joins the night, so that night_id is empty when a person removed the night.
constexpr std::string_view made_columns =
    "SELECT m.series_id, m.night_day, n.id FROM venue_series_night m LEFT JOIN venue_night n ON n.id = m.night_id ";

constexpr const char* no_series = "The series does not exist.";
constexpr const char* no_planned_night = "The series has no night on this date.";

/// A night of a series that is made, skipped or removed.
struct MadeNight {
    SeriesId series;  ///< The series.
    s64 day;          ///< The local date.
    NightId night;    ///< The night, or 0 when it is skipped or removed.
};

/// Reads a series from a row of series_columns.
NightSeries read_series(const db::Statement& s) {
    return {s.column_int(0), detail::read_night_at(s, 3), s.column_text(1), s.column_text(2)};
}

/// Reads a row of made_columns.
MadeNight read_made(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1), s.is_null(2) ? 0 : s.column_int(2)};
}

/// Reads the first column.
s64 read_id(const db::Statement& s) {
    return s.column_int(0);
}

/// Checks the time zone and the rule of a series, and gives the calendar.
Result<NightCalendar> check(NightSeries series) {
    if (series.zone.size() > detail::max_zone || series.rule.size() > detail::max_rule) {
        return fail(ErrorCode::invalid_argument, "The time zone or the repeat rule is too long.");
    }
    return NightCalendar::of(std::move(series));
}

/// Finds the row of a series on a local date. Gives an empty list when the night is not made and not skipped.
Result<std::vector<MadeNight>> find_made(db::Connection& db, SeriesId series, s64 day) {
    return read_rows(db, made_columns, "WHERE m.series_id = ? AND m.night_day = ?", {series, day}, read_made);
}

}  // namespace

/// Uses the functions that add one row, so that all the checks are in one place.
Result<NightId> NightStore::add_plan(const NightPlan& plan, NightId turns_from) {
    auto night = add_night(plan.night);
    if (!night) {
        return night;
    }
    for (NightBlock block : plan.blocks) {
        block.night = night.value();
        if (auto added = add_block(block); !added) {
            return added.error();
        }
    }
    for (NightMoment moment : plan.moments) {
        moment.night = night.value();
        if (auto added = add_moment(moment); !added) {
            return added.error();
        }
    }
    // The new night has no singers, so the next singer is 0. The join gives the new ID, because not all back ends
    // know the type of a parameter in the column list of a SELECT.
    auto copied = db_->run(
        "INSERT INTO venue_turns (night_id, rule_kind, next_singer_id, tracks_between, track_ms, change_ms, stop_ms) "
        "SELECT n.id, t.rule_kind, 0, t.tracks_between, t.track_ms, t.change_ms, t.stop_ms "
        "FROM venue_turns t, venue_night n WHERE t.night_id = ? AND n.id = ?",
        {turns_from, night.value()});
    if (!copied) {
        return copied.error();
    }
    return night;
}

/// Adds the row.
Result<void> NightStore::add_series_night(SeriesId series, s64 day, NightId night) {
    auto added = db_->run("INSERT INTO venue_series_night (series_id, night_day, night_id) VALUES (?, ?, ?)",
                          {series, day, night});
    return added ? changed(series_entity, series, ChangeType::update) : Result<void>{added.error()};
}

/// Writes the row before the first read, because a read would start the snapshot of the transaction too early.
Result<NightCalendar> NightStore::lock_series(SeriesId series) {
    if (auto locked =
            db::run_one(*db_, "UPDATE venue_series SET night_id = night_id WHERE id = ?", {series}, no_series);
        !locked) {
        return locked.error();
    }
    auto row = read_row(*db_, series_columns, "WHERE s.id = ?", {series}, read_series, no_series);
    return row ? NightCalendar::of(std::move(row).value()) : Result<NightCalendar>{row.error()};
}

/// The lock of the night lets only one of two programs repeat it.
Result<SeriesId> NightStore::add_series(NightId night, std::string_view zone, std::string_view rule) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked.error();
    }
    auto source = plan(night);
    if (!source) {
        return source.error();
    }
    const auto calendar = check({0, source.value().night, std::string(zone), std::string(rule)});
    if (!calendar) {
        return calendar.error();
    }
    auto used =
        read_rows(*db_, "SELECT night_id FROM venue_series WHERE night_id = ? ",
                  "UNION ALL SELECT night_id FROM venue_series_night WHERE night_id = ?", {night, night}, read_id);
    if (!used) {
        return used.error();
    }
    if (!used.value().empty()) {
        return fail(ErrorCode::conflict, "The night is already in a series.");
    }
    // A copy to the same day has the same times, but the moments wait again.
    const s64 day = calendar.value().day_of(source.value().night.starts_ms);
    auto model = add_plan(calendar.value().copy_to(day, source.value()), night);
    if (!model) {
        return model.error();
    }
    if (auto added = db_->run("INSERT INTO venue_series (night_id, zone_name, rule_text) VALUES (?, ?, ?)",
                              {model.value(), std::string(zone), std::string(rule)});
        !added) {
        return added.error();
    }
    const SeriesId id = db_->last_insert_id();
    if (auto logged = changed(series_entity, id, ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto added = add_series_night(id, day, night); !added) {
        return added.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// The model night is not necessary for the check of the two texts.
Result<void> NightStore::update_series(SeriesId series, std::string_view zone, std::string_view rule) {
    if (const auto ok = check({series, {}, std::string(zone), std::string(rule)}); !ok) {
        return ok.error();
    }
    return logged_one("UPDATE venue_series SET zone_name = ?, rule_text = ? WHERE id = ?",
                      {std::string(zone), std::string(rule), series}, no_series, series_entity, series,
                      ChangeType::update);
}

/// The foreign keys remove the series with its model night.
Result<void> NightStore::remove_series(SeriesId series) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto row = read_row(*db_, series_columns, "WHERE s.id = ?", {series}, read_series, no_series);
    if (!row) {
        return row.error();
    }
    if (auto removed = remove_night(row.value().model.id); !removed) {
        return removed;
    }
    if (auto logged = changed(series_entity, series, ChangeType::remove); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Reads the series with their model nights.
Result<std::vector<NightSeries>> NightStore::series() {
    return read_rows(*db_, series_columns, "ORDER BY s.id", {}, read_series);
}

/// Reads the made nights with one query for all the series. The limits of the days are wide, for all time zones.
Result<std::vector<PlannedNight>> NightStore::planned_nights(s64 from_ms, s64 to_ms) {
    auto snapshot = begin_snapshot();
    if (!snapshot) {
        return snapshot.error();
    }
    auto all = series();
    if (!all) {
        return all.error();
    }
    std::vector<PlannedNight> planned;
    for (NightSeries& one : all.value()) {
        const auto calendar = NightCalendar::of(std::move(one));
        if (!calendar) {
            return calendar.error();
        }
        auto nights = calendar.value().between(from_ms, to_ms);
        std::move(nights.begin(), nights.end(), std::back_inserter(planned));
    }
    if (!planned.empty()) {
        const auto [first, last] = std::minmax_element(planned.begin(), planned.end(),
                                                       [](const auto& a, const auto& b) { return a.day < b.day; });
        auto rows = read_rows(*db_, made_columns,
                              "WHERE m.night_day >= ? AND m.night_day <= ? ORDER BY m.series_id, m.night_day",
                              {first->day, last->day}, read_made);
        if (!rows) {
            return rows.error();
        }
        const auto key = [](const auto& row) { return std::pair(row.series, row.day); };
        std::erase_if(planned, [&, &made = rows.value()](const PlannedNight& p) {
            return std::ranges::binary_search(made, key(p), {}, key);
        });
    }
    if (snapshot.value()) {
        if (auto done = snapshot.value()->commit(); !done) {
            return done.error();
        }
    }
    std::ranges::sort(planned, {}, [](const PlannedNight& p) { return std::tuple(p.night.starts_ms, p.series); });
    return planned;
}

/// Firebird waits for the program that was first, but then gives a conflict. The night exists then, so look for it.
Result<NightId> NightStore::make_night(SeriesId series, s64 day) {
    const bool own_transaction = !db_->in_transaction();
    auto night = make_locked_night(series, day);
    if (night || !own_transaction || night.error().code != ErrorCode::conflict) {
        return night;
    }
    const auto made = find_made(*db_, series, day);
    const bool found = made && !made.value().empty() && made.value().front().night != 0;
    return found ? Result<NightId>{made.value().front().night} : night;
}

/// The lock of the series lets only one of two programs make the night. The other one finds the row.
Result<NightId> NightStore::make_locked_night(SeriesId series, s64 day) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto calendar = lock_series(series);
    if (!calendar) {
        return calendar.error();
    }
    auto made = find_made(*db_, series, day);
    if (!made) {
        return made.error();
    }
    if (!made.value().empty()) {
        const NightId night = made.value().front().night;
        if (night == 0) {
            return fail(ErrorCode::conflict, "A person skipped or removed the night. Restore it first.");
        }
        return night;
    }
    if (!calendar.value().on(day)) {
        return fail(ErrorCode::not_found, no_planned_night);
    }
    const NightId model_id = calendar.value().series().model.id;
    auto model = plan(model_id);
    if (!model) {
        return model.error();
    }
    auto night = add_plan(calendar.value().copy_to(day, model.value()), model_id);
    if (!night) {
        return night;
    }
    if (auto added = add_series_night(series, day, night.value()); !added) {
        return added.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return night;
}

/// A night that is skipped already stays skipped.
Result<void> NightStore::skip_night(SeriesId series, s64 day) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto calendar = lock_series(series);
    if (!calendar) {
        return calendar.error();
    }
    auto made = find_made(*db_, series, day);
    if (!made) {
        return made.error();
    }
    if (!made.value().empty()) {
        if (made.value().front().night != 0) {
            return fail(ErrorCode::conflict, "The night is already made. Remove the night.");
        }
        return {};
    }
    if (!calendar.value().on(day)) {
        return fail(ErrorCode::not_found, no_planned_night);
    }
    if (auto added = add_series_night(series, day, 0); !added) {
        return added;
    }
    return batch.value().commit();
}

/// Removes the row, so that the series plans the night again.
Result<void> NightStore::restore_night(SeriesId series, s64 day) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (const auto calendar = lock_series(series); !calendar) {
        return calendar.error();
    }
    auto made = find_made(*db_, series, day);
    if (!made) {
        return made.error();
    }
    if (!made.value().empty() && made.value().front().night != 0) {
        return fail(ErrorCode::conflict, "The night exists.");
    }
    if (auto removed = logged_one("DELETE FROM venue_series_night WHERE series_id = ? AND night_day = ?", {series, day},
                                  "The night is not skipped.", series_entity, series, ChangeType::update);
        !removed) {
        return removed;
    }
    return batch.value().commit();
}

}  // namespace dc::venue
