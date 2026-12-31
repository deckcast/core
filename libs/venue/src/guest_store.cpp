// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/guest_store.hpp>

#include "checks.hpp"

#include <deckcast/db/read_rows.hpp>

#include <utility>

namespace dc::venue {

namespace {

using db::Batch;
using db::enum_value;

/// The entity of all the changes.
constexpr std::string_view guests_entity = "guests";

/// The longest key of a phone, in bytes.
constexpr usize max_key = 100;

constexpr const char* no_phone = "The phone is not in the night.";
constexpr const char* no_message = "The message is not in the night.";

constexpr std::string_view phone_columns =
    "SELECT id, night_id, phone_key, guest_name, singer_id, is_blocked FROM venue_phone ";
constexpr std::string_view message_columns =
    "SELECT id, night_id, phone_id, guest_name, message_text, at_ms, state, problem, changed_ms FROM venue_message ";

/// Reads a phone from a row of phone_columns.
GuestPhone read_phone(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1), s.column_text(2),
            s.column_text(3), s.column_int(4), s.column_int(5) != 0};
}

/// Reads a message from a row of message_columns.
GuestMessage read_message(const db::Statement& s) {
    GuestMessage m;
    m.id = s.column_int(0);
    m.night = s.column_int(1);
    m.phone = s.column_int(2);
    m.name = s.column_text(3);
    m.text = s.column_text(4);
    m.at_ms = s.column_int(5);
    m.state = db::column_enum<TextState>(s, 6);
    m.problem = db::column_enum<TextProblem>(s, 7);
    m.changed_ms = s.column_int(8);
    return m;
}

/// Reads the first column as a number.
s64 read_number(const db::Statement& s) {
    return s.column_int(0);
}

}  // namespace

/// Names the entity.
GuestStore::GuestStore(Opened opened) : OpenVenueStore(std::move(opened), guests_entity) {}

/// A key that is too long is in no row.
Result<std::optional<GuestPhone>> GuestStore::find(NightId night, std::string_view key) {
    auto rows = db::read_rows(*db_, phone_columns, "WHERE night_id = ? AND phone_key = ?", {night, std::string(key)},
                              read_phone);
    if (!rows) {
        return rows.error();
    }
    return rows.value().empty() ? std::optional<GuestPhone>{} : std::move(rows.value().front());
}

/// Looks with no lock first, because most visits are of a phone that is there.
Result<GuestPhone> GuestStore::visit(NightId night, std::string_view key) {
    if (key.empty() || key.size() > max_key) {
        return fail(ErrorCode::invalid_argument, "The key of the phone is empty or too long.");
    }
    auto found = find(night, key);
    if (!found || found.value()) {
        return found ? Result<GuestPhone>(*std::move(found).value()) : Result<GuestPhone>(found.error());
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked.error();
    }
    // A second page of the same phone can add it before the lock.
    found = find(night, key);
    if (!found || found.value()) {
        return found ? Result<GuestPhone>(*std::move(found).value()) : Result<GuestPhone>(found.error());
    }
    const std::string text(key);
    auto id = insert_row(night,
                         "INSERT INTO venue_phone (night_id, phone_key, guest_name, singer_id, is_blocked) "
                         "VALUES (?, ?, '', 0, 0)",
                         {night, text});
    if (!id) {
        return id.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return GuestPhone{id.value(), night, text, {}, 0, false};
}

/// Compares the night too, so that an ID of a different night finds nothing.
Result<GuestPhone> GuestStore::phone(NightId night, PhoneId phone) {
    return db::read_row(*db_, phone_columns, "WHERE id = ? AND night_id = ?", {phone, night}, read_phone, no_phone);
}

/// The messages keep the name that they had.
Result<void> GuestStore::set_name(NightId night, PhoneId phone, std::string_view name) {
    if (auto ok = detail::check_text({name}); !ok) {
        return ok;
    }
    return change_row(night, "UPDATE venue_phone SET guest_name = ? WHERE id = ? AND night_id = ?",
                      {std::string(name), phone, night}, no_phone);
}

/// The singer list tells if the singer is still there.
Result<void> GuestStore::set_singer(NightId night, PhoneId phone, SingerId singer) {
    return change_row(night, "UPDATE venue_phone SET singer_id = ? WHERE id = ? AND night_id = ?",
                      {singer, phone, night}, no_phone);
}

/// Declines the messages in the same transaction, so that no message of a blocked phone stays on a screen.
Result<void> GuestStore::set_blocked(NightId night, PhoneId phone, bool blocked, s64 now_ms) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (blocked) {
        auto declined = db_->run(
            "UPDATE venue_message SET state = ?, changed_ms = ? WHERE phone_id = ? AND night_id = ? AND state <> ?",
            {enum_value(TextState::declined), now_ms, phone, night, enum_value(TextState::declined)});
        if (!declined) {
            return declined.error();
        }
    }
    if (auto changed = change_row(night, "UPDATE venue_phone SET is_blocked = ? WHERE id = ? AND night_id = ?",
                                  {s64{blocked}, phone, night}, no_phone);
        !changed) {
        return changed;
    }
    return batch.value().commit();
}

/// Tests the phone in the transaction, so that a phone that was blocked a moment ago adds nothing.
Result<GuestMessageId> GuestStore::add_message(const GuestMessage& m) {
    if (m.text.empty()) {
        return fail(ErrorCode::invalid_argument, "The message has no text.");
    }
    if (auto ok = detail::check_text({m.text, m.name}); !ok) {
        return ok.error();
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(m.night); !locked) {
        return locked.error();
    }
    auto sender = phone(m.night, m.phone);
    if (!sender) {
        return sender.error();
    }
    if (sender.value().blocked) {
        return fail(ErrorCode::conflict, "The phone is blocked.");
    }
    auto id =
        insert_row(m.night,
                   "INSERT INTO venue_message (night_id, phone_id, guest_name, message_text, at_ms, state, "
                   "problem, changed_ms) VALUES (?, ?, ?, ?, ?, ?, ?, 0)",
                   {m.night, m.phone, m.name, m.text, m.at_ms, enum_value(TextState::waiting), enum_value(m.problem)});
    if (!id) {
        return id;
    }
    auto done = batch.value().commit();
    return done ? id : Result<GuestMessageId>(done.error());
}

/// The IDs give the order of two messages at the same time.
Result<std::vector<GuestMessage>> GuestStore::messages(NightId night, TextState state) {
    return db::read_rows(*db_, message_columns, "WHERE night_id = ? AND state = ? ORDER BY at_ms, id",
                         {night, enum_value(state)}, read_message);
}

/// Counts the declined messages too, so that a decline gives no new try.
Result<s64> GuestStore::messages_since(PhoneId phone, s64 at_ms) {
    return db::read_row(*db_, "SELECT COUNT(*) FROM venue_message ", "WHERE phone_id = ? AND at_ms >= ?",
                        {phone, at_ms}, read_number, no_phone);
}

/// Two persons who answer at the same time: the second one with the same answer gets the conflict.
Result<void> GuestStore::set_state(NightId night, GuestMessageId message, TextState state, s64 now_ms,
                                   std::optional<TextState> seen) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked;
    }
    auto found = db::read_row(*db_, message_columns, "WHERE id = ? AND night_id = ?", {message, night}, read_message,
                              no_message);
    if (!found) {
        return found.error();
    }
    if (const TextState present = found.value().state;
        state == TextState::waiting || state == present || (seen && *seen != present)) {
        return fail(ErrorCode::conflict, "The message has a different state now.");
    }
    if (auto changed =
            change_row(night, "UPDATE venue_message SET state = ?, changed_ms = ? WHERE id = ? AND night_id = ?",
                       {enum_value(state), now_ms, message, night}, no_message);
        !changed) {
        return changed;
    }
    return batch.value().commit();
}

/// The messages go first, because they have no foreign key to the phone.
Result<void> GuestStore::forget(NightId night) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked = lock_night(night); !locked) {
        return locked;
    }
    for (const char* sql :
         {"DELETE FROM venue_quiz_answer WHERE night_id = ?", "DELETE FROM venue_message WHERE night_id = ?",
          "DELETE FROM venue_phone WHERE night_id = ?"}) {
        if (auto removed = db_->run(sql, {night}); !removed) {
            return removed.error();
        }
    }
    if (auto logged = night_changed(night); !logged) {
        return logged;
    }
    return batch.value().commit();
}

}  // namespace dc::venue
