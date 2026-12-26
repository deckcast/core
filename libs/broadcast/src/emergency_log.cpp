// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/emergency_log.hpp>

#include "fit_text.hpp"
#include "open_store.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/db/read_rows.hpp>

#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using db::column_enum;
using db::enum_value;
using detail::fit;

constexpr const char* missing = "The alert does not exist.";
constexpr std::string_view alert_columns =
    "SELECT id, channel_id, outside_key, alert_level, event_name, area_name, alert_text, file_path, received_ms, "
    "expires_ms, alert_state, starts_ms, ends_ms, person_name, changed_ms FROM broadcast_alert ";

/// Reads an alert from a row of alert_columns.
Alert read_alert(const db::Statement& s) {
    return {s.column_int(0),
            s.column_int(1),
            s.column_text(2),
            column_enum<AlertLevel>(s, 3),
            s.column_text(4),
            s.column_text(5),
            s.column_text(6),
            s.column_text(7),
            s.column_int(8),
            s.column_int(9),
            column_enum<AlertState>(s, 10),
            s.column_int(11),
            s.column_int(12),
            s.column_text(13),
            s.column_int(14)};
}

}  // namespace

/// Opens the connection, then the log.
Result<std::unique_ptr<AlertLog>> AlertLog::open(const db::Config& config, std::string_view origin) {
    return detail::open_store<AlertLog>(config, origin);
}

/// Has the same tables as the other stores of the library.
Result<std::unique_ptr<AlertLog>> AlertLog::open(std::unique_ptr<db::Connection> connection, std::string_view origin) {
    const auto steps = detail::schema_for(connection);
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<AlertLog>(new AlertLog(std::move(opened).value()));
}

/// Keeps the connection and the change log.
AlertLog::AlertLog(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Looks for the same alert in the transaction of the INSERT.
Result<Alert> AlertLog::receive(const Alert& alert, const AlertRules& rules) {
    if (alert.event.empty() || alert.expires_ms <= alert.received_ms) {
        return fail(ErrorCode::invalid_argument, "An alert needs an event and an expiry after its start.");
    }
    Alert a = alert;
    a.outside_id = fit(a.outside_id);
    a.event = fit(a.event);
    a.area = fit(a.area, 500);
    a.text = fit(a.text, 2000);
    a.file = fit(a.file, 500);
    a.state = rules.first_state(a.level);
    a.starts_ms = 0;
    a.ends_ms = 0;
    a.person.clear();
    a.changed_ms = 0;
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (!a.outside_id.empty()) {
        auto same = db::read_rows(*db_, alert_columns, "WHERE channel_id = ? AND outside_key = ? ORDER BY id",
                                  {a.channel, a.outside_id}, read_alert);
        if (!same) {
            return same.error();
        }
        if (!same.value().empty()) {
            return same.value().front();
        }
    }
    if (auto ran = db_->run("INSERT INTO broadcast_alert (channel_id, outside_key, alert_level, event_name, area_name, "
                            "alert_text, file_path, received_ms, expires_ms, alert_state) "
                            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                            {a.channel, a.outside_id, enum_value(a.level), a.event, a.area, a.text, a.file,
                             a.received_ms, a.expires_ms, enum_value(a.state)});
        !ran) {
        return ran.error();
    }
    a.id = db_->last_insert_id();
    if (auto logged = changed("alert", a.id, ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return a;
}

/// The condition of the UPDATE stops a change after the change of a different program.
Result<void> AlertLog::change(AlertId alert, AlertState state, std::string_view person, s64 now_ms) {
    const auto known = db::read_row<Alert>(*db_, alert_columns, "WHERE id = ?", {alert}, read_alert, missing);
    if (!known) {
        return known.error();
    }
    const Alert& a = known.value();
    const auto refuse = [] {
        return fail(ErrorCode::conflict, "The alert does not have a state that permits this change.");
    };
    if (!can_change(a.state, state)) {
        return refuse();
    }
    const s64 starts_ms = state == AlertState::on_air ? now_ms : a.starts_ms;
    const s64 ends_ms = a.state == AlertState::on_air ? now_ms : a.ends_ms;
    auto ran = logged_one(
        "UPDATE broadcast_alert SET alert_state = ?, starts_ms = ?, ends_ms = ?, person_name = ?, changed_ms = ? "
        "WHERE id = ? AND alert_state = ?",
        {enum_value(state), starts_ms, ends_ms, fit(person), now_ms, alert, enum_value(a.state)}, missing, "alert",
        alert, ChangeType::update);
    if (!ran && ran.error().code == ErrorCode::not_found) {
        return refuse();
    }
    return ran;
}

/// Uses the unique key with the state.
Result<std::vector<Alert>> AlertLog::open_alerts(ChannelId channel, s64 now_ms) {
    return db::read_rows(*db_, alert_columns,
                         "WHERE channel_id = ? AND alert_state <= ? AND (expires_ms > ? OR alert_state = ?) "
                         "ORDER BY received_ms, id",
                         {channel, enum_value(AlertState::on_air), now_ms, enum_value(AlertState::on_air)}, read_alert);
}

/// Uses the unique key with the time.
Result<std::vector<Alert>> AlertLog::alerts(ChannelId channel, s64 from_ms, s64 to_ms) {
    return db::read_rows(*db_, alert_columns,
                         "WHERE channel_id = ? AND received_ms >= ? AND received_ms < ? ORDER BY received_ms, id",
                         {channel, from_ms, to_ms}, read_alert);
}

}  // namespace dc::broadcast
