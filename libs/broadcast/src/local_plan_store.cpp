// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/local_plan_store.hpp>

#include "schema.hpp"

#include <deckcast/db/read_rows.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using db::column_enum;
using db::enum_value;
using db::read_row;
using db::read_rows;
using db::Value;

/// The entity of all the changes.
constexpr std::string_view channel_entity = "channel";

constexpr std::string_view channel_columns = "SELECT id, kind, channel_name, time_zone FROM broadcast_channel ";
constexpr std::string_view show_columns =
    "SELECT id, channel_id, title, host_name, about_text, color FROM broadcast_show ";
constexpr std::string_view time_columns =
    "SELECT t.id, t.show_id, t.starts_local_s, t.length_s, t.repeat_rule, t.show_priority "
    "FROM broadcast_show_time t JOIN broadcast_show s ON s.id = t.show_id ";
constexpr std::string_view change_columns =
    "SELECT c.id, c.show_time_id, c.original_local_s, c.kind, c.starts_local_s, c.length_s, c.title, c.host_name "
    "FROM broadcast_show_change c JOIN broadcast_show_time t ON t.id = c.show_time_id "
    "JOIN broadcast_show s ON s.id = t.show_id ";

/// The SQL and the message of each kind of row.
struct PartText {
    std::string_view channel_of;  ///< Finds the channel of a row.
    std::string_view remove;      ///< Removes a row.
    const char* missing;          ///< The message when the row does not exist.
};

/// The texts in the order of PlanPart.
constexpr std::array<PartText, 4> part_texts = {{
    {"SELECT id FROM broadcast_channel ", "DELETE FROM broadcast_channel WHERE id = ?", "The channel does not exist."},
    {"SELECT channel_id FROM broadcast_show ", "DELETE FROM broadcast_show WHERE id = ?", "The show does not exist."},
    {"SELECT s.channel_id FROM broadcast_show_time x JOIN broadcast_show s ON s.id = x.show_id ",
     "DELETE FROM broadcast_show_time WHERE id = ?", "The show time does not exist."},
    {"SELECT s.channel_id FROM broadcast_show_change x JOIN broadcast_show_time t ON t.id = x.show_time_id "
     "JOIN broadcast_show s ON s.id = t.show_id ",
     "DELETE FROM broadcast_show_change WHERE id = ?", "The show change does not exist."},
}};

/// Gives the texts of a kind of row.
constexpr const PartText& text_of(PlanPart part) {
    return part_texts[static_cast<usize>(part)];
}

/// Reads a key.
s64 read_id(const db::Statement& s) {
    return s.column_int(0);
}

/// Reads a channel from a row of channel_columns.
Channel read_channel(const db::Statement& s) {
    return {s.column_int(0), column_enum<ChannelKind>(s, 1), s.column_text(2), s.column_text(3)};
}

/// Reads a show from a row of show_columns.
Show read_show(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1),  s.column_text(2),
            s.column_text(3), s.column_text(4), static_cast<u32>(s.column_int(5))};
}

/// Reads a show time from a row of time_columns.
ShowTime read_time(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1),  s.column_int(2),
            s.column_int(3), s.column_text(4), static_cast<int>(s.column_int(5))};
}

/// Reads a show change from a row of change_columns.
ShowChange read_change(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1), s.column_int(2),  column_enum<ShowChangeKind>(s, 3),
            s.column_int(4), s.column_int(5), s.column_text(6), s.column_text(7)};
}

}  // namespace

/// Opens the connection, then the store.
Result<std::unique_ptr<LocalPlanStore>> LocalPlanStore::open(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), origin);
}

/// Runs the migrations of the module "broadcast" and opens the change log.
Result<std::unique_ptr<LocalPlanStore>> LocalPlanStore::open(std::unique_ptr<db::Connection> connection,
                                                             std::string_view origin) {
    const auto steps = connection ? detail::schema_of(connection->backend()) : std::span<const db::Migration>{};
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<LocalPlanStore>(new LocalPlanStore(std::move(opened).value()));
}

/// Keeps the connection and the change log.
LocalPlanStore::LocalPlanStore(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Sorts by the name.
Result<std::vector<Channel>> LocalPlanStore::channels() {
    return read_rows(*db_, channel_columns, "ORDER BY channel_name, id", {}, read_channel);
}

/// In a transaction of the caller, it reads what the caller sees.
Result<ChannelPlan> LocalPlanStore::plan(ChannelId channel) {
    std::optional<db::Transaction> snapshot;
    if (!db_->in_transaction()) {
        auto begun = db::Transaction::begin_read(*db_);
        if (!begun) {
            return begun.error();
        }
        snapshot.emplace(std::move(begun).value());
    }
    auto head =
        read_row(*db_, channel_columns, "WHERE id = ?", {channel}, read_channel, text_of(PlanPart::channel).missing);
    if (!head) {
        return head.error();
    }
    auto shows = read_rows(*db_, show_columns, "WHERE channel_id = ? ORDER BY title, id", {channel}, read_show);
    if (!shows) {
        return shows.error();
    }
    auto times = read_rows(*db_, time_columns, "WHERE s.channel_id = ? ORDER BY t.id", {channel}, read_time);
    if (!times) {
        return times.error();
    }
    auto changes = read_rows(*db_, change_columns, "WHERE s.channel_id = ? ORDER BY c.id", {channel}, read_change);
    if (!changes) {
        return changes.error();
    }
    if (snapshot) {
        if (auto done = snapshot->commit(); !done) {
            return done.error();
        }
    }
    return ChannelPlan{std::move(head).value(), std::move(shows).value(), std::move(times).value(),
                       std::move(changes).value()};
}

/// Runs the query of the kind of row.
Result<ChannelId> LocalPlanStore::channel_of(PlanPart part, s64 id) {
    const PartText& text = text_of(part);
    // Only the queries with a JOIN need the name of the table.
    const bool joined = part == PlanPart::show_time || part == PlanPart::show_change;
    return read_row(*db_, text.channel_of, joined ? "WHERE x.id = ?" : "WHERE id = ?", {id}, read_id, text.missing);
}

/// Finds the channel first, because the row is then gone.
Result<void> LocalPlanStore::remove(PlanPart part, s64 id) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto channel = channel_of(part, id);
    if (!channel) {
        return channel.error();
    }
    const ChangeType type = part == PlanPart::channel ? ChangeType::remove : ChangeType::update;
    if (auto removed =
            logged_one(text_of(part).remove, {id}, text_of(part).missing, channel_entity, channel.value(), type);
        !removed) {
        return removed;
    }
    return batch.value().commit();
}

/// The check of the parent gives the same error on all the back ends, before the foreign key fails.
Result<s64> LocalPlanStore::insert(PlanPart parent, s64 parent_id, std::string_view sql,
                                   std::initializer_list<Value> values) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto channel = channel_of(parent, parent_id);
    if (!channel) {
        return channel.error();
    }
    if (auto ran = db_->run(sql, values); !ran) {
        return ran.error();
    }
    const s64 id = db_->last_insert_id();  // Before the change log, which is an INSERT too.
    if (auto logged = changed(channel_entity, channel.value(), ChangeType::update); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// Finds the channel of the row, because the caller gives only the parent that it knows.
Result<s64> LocalPlanStore::update(PlanPart part, s64 id, std::string_view sql, std::initializer_list<Value> values) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto channel = channel_of(part, id);
    if (!channel) {
        return channel.error();
    }
    if (auto ran = logged_one(sql, values, text_of(part).missing, channel_entity, channel.value(), ChangeType::update);
        !ran) {
        return ran.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// A new channel has no parent, so it does not use insert().
Result<ChannelId> LocalPlanStore::write(const Channel& c) {
    if (c.id != 0) {
        return update(PlanPart::channel, c.id,
                      "UPDATE broadcast_channel SET kind = ?, channel_name = ?, time_zone = ? WHERE id = ?",
                      {enum_value(c.kind), c.name, c.time_zone, c.id});
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run("INSERT INTO broadcast_channel (kind, channel_name, time_zone) VALUES (?, ?, ?)",
                            {enum_value(c.kind), c.name, c.time_zone});
        !ran) {
        return ran.error();
    }
    const s64 id = db_->last_insert_id();
    if (auto logged = changed(channel_entity, id, ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// The condition on the channel stops a move to a different channel.
Result<ShowId> LocalPlanStore::write(const Show& s) {
    const s64 color = s.color;
    if (s.id != 0) {
        return update(PlanPart::show, s.id,
                      "UPDATE broadcast_show SET title = ?, host_name = ?, about_text = ?, color = ? "
                      "WHERE id = ? AND channel_id = ?",
                      {s.title, s.host, s.description, color, s.id, s.channel});
    }
    return insert(PlanPart::channel, s.channel,
                  "INSERT INTO broadcast_show (channel_id, title, host_name, about_text, color) VALUES (?, ?, ?, ?, ?)",
                  {s.channel, s.title, s.host, s.description, color});
}

/// The condition on the show stops a move to a different show.
Result<ShowTimeId> LocalPlanStore::write(const ShowTime& t) {
    const s64 priority = t.priority;
    if (t.id != 0) {
        return update(PlanPart::show_time, t.id,
                      "UPDATE broadcast_show_time SET starts_local_s = ?, length_s = ?, repeat_rule = ?, "
                      "show_priority = ? WHERE id = ? AND show_id = ?",
                      {t.starts_local_s, t.length_s, t.rule, priority, t.id, t.show});
    }
    return insert(PlanPart::show, t.show,
                  "INSERT INTO broadcast_show_time (show_id, starts_local_s, length_s, repeat_rule, show_priority) "
                  "VALUES (?, ?, ?, ?, ?)",
                  {t.show, t.starts_local_s, t.length_s, t.rule, priority});
}

/// The condition on the show time stops a move to a different series.
Result<ShowChangeId> LocalPlanStore::write(const ShowChange& c) {
    if (c.id != 0) {
        return update(
            PlanPart::show_change, c.id,
            "UPDATE broadcast_show_change SET original_local_s = ?, kind = ?, starts_local_s = ?, "
            "length_s = ?, title = ?, host_name = ? WHERE id = ? AND show_time_id = ?",
            {c.original_local_s, enum_value(c.kind), c.starts_local_s, c.length_s, c.title, c.host, c.id, c.show_time});
    }
    return insert(PlanPart::show_time, c.show_time,
                  "INSERT INTO broadcast_show_change (show_time_id, original_local_s, kind, starts_local_s, length_s, "
                  "title, host_name) VALUES (?, ?, ?, ?, ?, ?, ?)",
                  {c.show_time, c.original_local_s, enum_value(c.kind), c.starts_local_s, c.length_s, c.title, c.host});
}

}  // namespace dc::broadcast
