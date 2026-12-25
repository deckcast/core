// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/inbox.hpp>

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

constexpr usize max_message = 2000;
constexpr const char* missing = "The message does not exist.";
constexpr std::string_view message_columns =
    "SELECT id, channel_id, kind, outside_key, sender, sender_name, message_text, file_path, request_id, received_ms, "
    "message_state, hold_reason, person_name, changed_ms FROM broadcast_message ";

/// Reads a message from a row of message_columns.
Message read_message(const db::Statement& s) {
    return {s.column_int(0),
            s.column_int(1),
            column_enum<MessageKind>(s, 2),
            s.column_text(3),
            s.column_text(4),
            s.column_text(5),
            s.column_text(6),
            s.column_text(7),
            s.column_int(8),
            s.column_int(9),
            column_enum<MessageState>(s, 10),
            column_enum<HoldReason>(s, 11),
            s.column_text(12),
            s.column_int(13)};
}

}  // namespace

/// Opens the connection, then the inbox.
Result<std::unique_ptr<Inbox>> Inbox::open(const db::Config& config, std::string_view origin) {
    return detail::open_store<Inbox>(config, origin);
}

/// Has the same tables as the other stores of the library.
Result<std::unique_ptr<Inbox>> Inbox::open(std::unique_ptr<db::Connection> connection, std::string_view origin) {
    const auto steps = detail::schema_for(connection);
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<Inbox>(new Inbox(std::move(opened).value()));
}

/// Keeps the connection and the change log.
Inbox::Inbox(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Looks for the same message and counts the earlier ones in the transaction of the INSERT.
Result<Message> Inbox::receive(const Message& message, const Moderator& moderator) {
    Message m = message;
    m.outside_id = fit(m.outside_id);
    m.sender = fit(m.sender);
    m.name = fit(m.name);
    m.text = fit(m.text, max_message);
    m.file = fit(m.file, 500);
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto known = detail::require_channel(*db_, m.channel); !known) {
        return known.error();
    }
    if (!m.outside_id.empty()) {
        auto same =
            db::read_rows(*db_, message_columns, "WHERE channel_id = ? AND outside_key = ? AND kind = ? ORDER BY id",
                          {m.channel, m.outside_id, enum_value(m.kind)}, read_message);
        if (!same) {
            return same.error();
        }
        if (!same.value().empty()) {
            return same.value().front();
        }
    }
    const auto earlier = db::read_rows(
        *db_, "SELECT COUNT(*) FROM broadcast_message ",
        "WHERE channel_id = ? AND received_ms > ? AND received_ms <= ? AND sender = ?",
        {m.channel, m.received_ms - moderator.rules().window_ms, m.received_ms, m.sender}, detail::read_key);
    if (!earlier) {
        return earlier.error();
    }
    // The rules get the full text, because a cut text could hide a word.
    m.reason = moderator.check(message, earlier.value().empty() ? 0 : earlier.value().front());
    m.state = m.reason == HoldReason::none ? MessageState::waiting : MessageState::held;
    m.person.clear();
    m.changed_ms = 0;
    if (auto ran = db_->run("INSERT INTO broadcast_message (channel_id, kind, outside_key, sender, sender_name, "
                            "message_text, file_path, request_id, received_ms, message_state, hold_reason) "
                            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                            {m.channel, enum_value(m.kind), m.outside_id, m.sender, m.name, m.text, m.file, m.request,
                             m.received_ms, enum_value(m.state), enum_value(m.reason)});
        !ran) {
        return ran.error();
    }
    m.id = db_->last_insert_id();
    if (auto logged = changed("inbox", m.channel, ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return m;
}

/// The condition of the UPDATE stops a change after the change of a different program.
Result<void> Inbox::change(MessageId message, MessageState state, std::string_view person, s64 now_ms) {
    const auto known = db::read_row<Message>(*db_, message_columns, "WHERE id = ?", {message}, read_message, missing);
    if (!known) {
        return known.error();
    }
    const Message& m = known.value();
    const auto refuse = [] {
        return fail(ErrorCode::conflict, "The message does not have a state that permits this change.");
    };
    if (!can_change(m.state, state)) {
        return refuse();
    }
    auto ran = logged_one(
        "UPDATE broadcast_message SET message_state = ?, person_name = ?, changed_ms = ? "
        "WHERE id = ? AND message_state = ?",
        {enum_value(state), fit(person), now_ms, message, enum_value(m.state)}, missing, "inbox", m.channel,
        ChangeType::update);
    if (!ran && ran.error().code == ErrorCode::not_found) {
        return refuse();
    }
    return ran;
}

/// Uses the index with the time.
Result<std::vector<Message>> Inbox::messages(ChannelId channel, s64 from_ms, s64 to_ms,
                                             std::optional<MessageState> state) {
    const std::string where = "WHERE channel_id = ? AND received_ms >= ? AND received_ms < ? ";
    const std::string order = "ORDER BY received_ms DESC, id DESC";
    if (state) {
        return db::read_rows(*db_, message_columns, where + "AND message_state = ? " + order,
                             {channel, from_ms, to_ms, enum_value(*state)}, read_message);
    }
    return db::read_rows(*db_, message_columns, where + order, {channel, from_ms, to_ms}, read_message);
}

/// Uses the index with the time.
Result<s64> Inbox::remove_before(ChannelId channel, s64 before_ms) {
    return remove_where("DELETE FROM broadcast_message WHERE channel_id = ? AND received_ms < ?", channel, before_ms);
}

/// The sender must be the same as in the message.
Result<s64> Inbox::remove_sender(ChannelId channel, std::string_view sender) {
    return remove_where("DELETE FROM broadcast_message WHERE channel_id = ? AND sender = ?", channel, fit(sender));
}

/// Records one change for all the rows.
Result<s64> Inbox::remove_where(std::string_view sql, ChannelId channel, const db::Value& value) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto removed = db_->run(sql, {channel, value});
    if (!removed) {
        return removed.error();
    }
    if (removed.value() > 0) {
        if (auto logged = changed("inbox", channel, ChangeType::remove); !logged) {
            return logged.error();
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return removed.value();
}

}  // namespace dc::broadcast
