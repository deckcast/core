// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/trigger_store.hpp>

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

constexpr const char* missing = "The trigger does not exist.";
constexpr std::string_view trigger_columns =
    "SELECT id, channel_id, source_kind, input_name, on_release, guard_ms, is_enabled, command_kind, media_id, "
    "target_name, length_ms FROM broadcast_trigger ";

/// Reads a trigger from a row of trigger_columns.
Trigger read_trigger(const db::Statement& s) {
    return {s.column_int(0),
            s.column_int(1),
            column_enum<TriggerSource>(s, 2),
            s.column_text(3),
            s.column_int(4) != 0,
            s.column_int(5),
            s.column_int(6) != 0,
            {column_enum<CommandKind>(s, 7), s.column_int(8), s.column_text(9), s.column_int(10)}};
}

}  // namespace

/// Opens the connection, then the store.
Result<std::unique_ptr<TriggerStore>> TriggerStore::open(const db::Config& config, std::string_view origin) {
    return detail::open_store<TriggerStore>(config, origin);
}

/// Has the same tables as the other stores of the library.
Result<std::unique_ptr<TriggerStore>> TriggerStore::open(std::unique_ptr<db::Connection> connection,
                                                         std::string_view origin) {
    const auto steps = detail::schema_for(connection);
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<TriggerStore>(new TriggerStore(std::move(opened).value()));
}

/// Keeps the connection and the change log.
TriggerStore::TriggerStore(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Writes the command in the row of its trigger.
Result<TriggerId> TriggerStore::save(const Trigger& t) {
    if (auto valid = check(t); !valid) {
        return valid.error();
    }
    const s64 release = t.on_release ? 1 : 0;
    const s64 enabled = t.enabled ? 1 : 0;
    const Command& c = t.command;
    if (t.id != 0) {
        if (auto ran = logged_one("UPDATE broadcast_trigger SET source_kind = ?, input_name = ?, on_release = ?, "
                                  "guard_ms = ?, is_enabled = ?, command_kind = ?, media_id = ?, target_name = ?, "
                                  "length_ms = ? WHERE id = ?",
                                  {enum_value(t.source), t.input, release, t.guard_ms, enabled, enum_value(c.kind),
                                   c.media, c.name, c.length_ms, t.id},
                                  missing, "trigger", t.id, ChangeType::update);
            !ran) {
            return ran.error();
        }
        return t.id;
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto known = detail::require_channel(*db_, t.channel); !known) {
        return known.error();
    }
    if (auto ran = db_->run("INSERT INTO broadcast_trigger (channel_id, source_kind, input_name, on_release, guard_ms, "
                            "is_enabled, command_kind, media_id, target_name, length_ms) "
                            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                            {t.channel, enum_value(t.source), t.input, release, t.guard_ms, enabled, enum_value(c.kind),
                             c.media, c.name, c.length_ms});
        !ran) {
        return ran.error();
    }
    const TriggerId id = db_->last_insert_id();
    if (auto logged = changed("trigger", id, ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// Gives an error when the key is not known.
Result<void> TriggerStore::remove(TriggerId trigger) {
    return logged_one("DELETE FROM broadcast_trigger WHERE id = ?", {trigger}, missing, "trigger", trigger,
                      ChangeType::remove);
}

/// Uses the unique key with the channel.
Result<std::vector<Trigger>> TriggerStore::triggers(ChannelId channel) {
    return db::read_rows(*db_, trigger_columns, "WHERE channel_id = ? ORDER BY id", {channel}, read_trigger);
}

}  // namespace dc::broadcast
