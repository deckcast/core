// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/alarm_log.hpp>

#include "fit_text.hpp"
#include "schema.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/db/read_rows.hpp>

#include <algorithm>
#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using db::column_enum;
using db::enum_value;
using detail::fit;

constexpr std::string_view alarm_columns =
    "SELECT id, channel_id, kind, source_name, starts_ms, ends_ms, person_name, answered_ms, note FROM "
    "broadcast_alarm ";

/// Reads an alarm from a row of alarm_columns.
Alarm read_alarm(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1), column_enum<AlarmKind>(s, 2),
            s.column_text(3), s.column_int(4), s.column_int(5),
            s.column_text(6), s.column_int(7), s.column_text(8)};
}

}  // namespace

/// Opens the connection, then the log.
Result<std::unique_ptr<AlarmLog>> AlarmLog::open(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), origin);
}

/// Has the same tables as LocalPlanStore and DayLog, so that they can use one database.
Result<std::unique_ptr<AlarmLog>> AlarmLog::open(std::unique_ptr<db::Connection> connection, std::string_view origin) {
    const auto steps = connection ? detail::schema_of(connection->backend()) : std::span<const db::Migration>{};
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<AlarmLog>(new AlarmLog(std::move(opened).value()));
}

/// Keeps the connection and the change log.
AlarmLog::AlarmLog(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Looks for the open alarm in the same transaction.
Result<bool> AlarmLog::record(ChannelId channel, const AlarmChange& change) {
    const std::string source = fit(change.source);
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto open = db::read_rows(*db_, alarm_columns,
                                    "WHERE channel_id = ? AND ends_ms = 0 AND kind = ? AND source_name = ? ORDER BY id",
                                    {channel, enum_value(change.kind), source}, read_alarm);
    if (!open) {
        return open.error();
    }
    if (open.value().empty() != change.raised) {
        return false;
    }
    if (change.raised) {
        if (auto ran = db_->run("INSERT INTO broadcast_alarm (channel_id, kind, source_name, starts_ms) "
                                "VALUES (?, ?, ?, ?)",
                                {channel, enum_value(change.kind), source, change.at_ms});
            !ran) {
            return ran.error();
        }
        if (auto logged = changed("alarm", db_->last_insert_id(), ChangeType::insert); !logged) {
            return logged.error();
        }
    }
    for (const Alarm& alarm : open.value()) {
        // The clock of a computer can go back, but an alarm must not end before its start.
        if (auto ran = logged_one("UPDATE broadcast_alarm SET ends_ms = ? WHERE id = ?",
                                  {std::max(change.at_ms, alarm.starts_ms), alarm.id}, "The alarm does not exist.",
                                  "alarm", alarm.id, ChangeType::update);
            !ran) {
            return ran.error();
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return true;
}

/// The condition of the UPDATE makes sure that only one of two persons at the same time is in the log.
Result<void> AlarmLog::answer(AlarmId alarm, std::string_view person, s64 now_ms, std::string_view note) {
    if (person.empty()) {
        return fail(ErrorCode::invalid_argument, "An answer to an alarm needs the name of a person.");
    }
    const auto known =
        db::read_row<Alarm>(*db_, alarm_columns, "WHERE id = ?", {alarm}, read_alarm, "The alarm does not exist.");
    if (!known) {
        return known.error();
    }
    auto answered = logged_one(
        "UPDATE broadcast_alarm SET person_name = ?, answered_ms = ?, note = ? WHERE id = ? AND answered_ms = 0",
        {fit(person), now_ms, fit(note), alarm}, "", "alarm", alarm, ChangeType::update);
    if (!answered && answered.error().code == ErrorCode::not_found) {
        return fail(ErrorCode::conflict, "A different person already answered the alarm.");
    }
    return answered;
}

/// An open alarm has the end 0.
Result<std::vector<Alarm>> AlarmLog::open_alarms(ChannelId channel) {
    return db::read_rows(*db_, alarm_columns, "WHERE channel_id = ? AND ends_ms = 0 ORDER BY starts_ms, id", {channel},
                         read_alarm);
}

/// Uses the unique key with the start.
Result<std::vector<Alarm>> AlarmLog::alarms(ChannelId channel, s64 from_ms, s64 to_ms) {
    return db::read_rows(*db_, alarm_columns,
                         "WHERE channel_id = ? AND starts_ms >= ? AND starts_ms < ? ORDER BY starts_ms, id",
                         {channel, from_ms, to_ms}, read_alarm);
}

}  // namespace dc::broadcast
