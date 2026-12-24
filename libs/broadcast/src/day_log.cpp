// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/day_log.hpp>

#include "schema.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/db/read_rows.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using db::column_enum;
using db::enum_value;
using db::Value;

constexpr std::string_view rundown_columns =
    "SELECT id, kind, start_mode, starts_ms, ends_ms, show_id, show_time_id, media_id, title, artist, album, "
    "source_name FROM broadcast_rundown_item ";
constexpr std::string_view as_run_columns =
    "SELECT id, kind, state, planned_ms, starts_ms, ends_ms, show_id, show_time_id, media_id, title, artist, album, "
    "source_name, person_name, listeners FROM broadcast_as_run ";

/// The texts of the library can be longer than the columns.
constexpr usize max_text = 200;

/// Gives a text that fits in a column. It does not cut a UTF-8 character.
std::string fit(const std::string& text) {
    usize size = text.size();
    if (size > max_text) {
        size = max_text;
        while (size > 0 && (static_cast<u8>(text[size]) & 0xC0U) == 0x80U) {
            --size;
        }
    }
    return text.substr(0, size);
}

/// Reads an item from a row of rundown_columns.
RundownItem read_item(const db::Statement& s) {
    return {s.column_int(0),
            column_enum<ItemKind>(s, 1),
            column_enum<StartMode>(s, 2),
            s.column_int(3),
            s.column_int(4),
            s.column_int(5),
            s.column_int(6),
            s.column_int(7),
            s.column_text(8),
            s.column_text(9),
            s.column_text(10),
            s.column_text(11)};
}

/// Reads an entry from a row of as_run_columns.
AsRunEntry read_entry(const db::Statement& s) {
    return {s.column_int(0),
            column_enum<ItemKind>(s, 1),
            column_enum<AsRunState>(s, 2),
            s.column_int(3),
            s.column_int(4),
            s.column_int(5),
            s.column_int(6),
            s.column_int(7),
            s.column_int(8),
            s.column_text(9),
            s.column_text(10),
            s.column_text(11),
            s.column_text(12),
            s.column_text(13),
            s.column_int(14)};
}

/// Runs one INSERT for each row. values(row) gives the values.
template <class Row, class Values>
Result<void> insert_rows(db::Connection& db, std::string_view sql, std::span<const Row> rows, const Values& values) {
    auto statement = db.prepare(sql);
    if (!statement) {
        return statement.error();
    }
    for (const Row& row : rows) {
        const auto bound_values = values(row);
        if (auto bound = statement.value()->bind_all(bound_values); !bound) {
            return bound;
        }
        if (auto ran = statement.value()->step(); !ran) {
            return ran.error();
        }
        if (auto ready = statement.value()->reset(); !ready) {
            return ready;
        }
    }
    return {};
}

}  // namespace

/// Opens the connection, then the log.
Result<std::unique_ptr<DayLog>> DayLog::open(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), origin);
}

/// Has the same tables as LocalPlanStore, so that the two can use one database.
Result<std::unique_ptr<DayLog>> DayLog::open(std::unique_ptr<db::Connection> connection, std::string_view origin) {
    const auto steps = connection ? detail::schema_of(connection->backend()) : std::span<const db::Migration>{};
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<DayLog>(new DayLog(std::move(opened).value()));
}

/// Keeps the connection and the change log.
DayLog::DayLog(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Checks the channel first, because the error of a foreign key is different on each back end.
Result<void> DayLog::save(ChannelId channel, const Rundown& rundown) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto known = db::read_row<s64>(
        *db_, "SELECT id FROM broadcast_channel ", "WHERE id = ?", {channel},
        [](const db::Statement& s) { return s.column_int(0); }, "The channel does not exist.");
    if (!known) {
        return known.error();
    }
    // Late adverts can start after the last hour.
    const s64 to_ms =
        rundown.items.empty() ? rundown.to_ms : std::max(rundown.to_ms, rundown.items.back().starts_ms + 1);
    if (auto ran = db_->run("DELETE FROM broadcast_rundown_item WHERE channel_id = ? AND starts_ms >= ? "
                            "AND starts_ms < ?",
                            {channel, rundown.from_ms, to_ms});
        !ran) {
        return ran.error();
    }
    const auto values = [channel](const RundownItem& i) {
        return std::vector<Value>{
            channel, enum_value(i.kind), enum_value(i.start), i.starts_ms,  i.ends_ms,    i.show, i.show_time,
            i.media, fit(i.title),       fit(i.artist),       fit(i.album), fit(i.source)};
    };
    if (auto ran = insert_rows(*db_,
                               "INSERT INTO broadcast_rundown_item (channel_id, kind, start_mode, starts_ms, ends_ms, "
                               "show_id, show_time_id, media_id, title, artist, album, source_name) "
                               "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                               std::span<const RundownItem>(rundown.items), values);
        !ran) {
        return ran;
    }
    if (auto logged = changed("rundown", channel, ChangeType::update); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// The key keeps the order of a graphic that starts with its item.
Result<std::vector<RundownItem>> DayLog::rundown(ChannelId channel, s64 from_ms, s64 to_ms) {
    return db::read_rows(*db_, rundown_columns,
                         "WHERE channel_id = ? AND starts_ms >= ? AND starts_ms < ? ORDER BY starts_ms, id",
                         {channel, from_ms, to_ms}, read_item);
}

/// Writes nothing for an empty list.
Result<void> DayLog::append(ChannelId channel, std::span<const AsRunEntry> entries) {
    if (entries.empty()) {
        return {};
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto values = [channel](const AsRunEntry& e) {
        return std::vector<Value>{channel,       enum_value(e.kind), enum_value(e.state),
                                  e.planned_ms,  e.starts_ms,        e.ends_ms,
                                  e.show,        e.show_time,        e.media,
                                  fit(e.title),  fit(e.artist),      fit(e.album),
                                  fit(e.source), fit(e.person),      e.listeners};
    };
    if (auto ran = insert_rows(*db_,
                               "INSERT INTO broadcast_as_run (channel_id, kind, state, planned_ms, starts_ms, ends_ms, "
                               "show_id, show_time_id, media_id, title, artist, album, source_name, person_name, "
                               "listeners) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                               entries, values);
        !ran) {
        return ran;
    }
    if (auto logged = changed("as_run", channel, ChangeType::insert); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Two entries can have the same start, for example an item and its graphic.
Result<std::vector<AsRunEntry>> DayLog::as_run(ChannelId channel, s64 from_ms, s64 to_ms) {
    return db::read_rows(*db_, as_run_columns,
                         "WHERE channel_id = ? AND starts_ms >= ? AND starts_ms < ? ORDER BY starts_ms, id",
                         {channel, from_ms, to_ms}, read_entry);
}

}  // namespace dc::broadcast
