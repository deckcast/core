// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/venue/night_store.hpp>

#include "schema.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <utility>

namespace dc::venue {

namespace {

using db::Batch;
using db::ChangeType;
using db::Value;

/// The entity of all the changes.
constexpr std::string_view night_entity = "night";

/// The longest text of a title or a name, in bytes. The columns hold 200 characters.
constexpr usize max_text = 200;

/// The longest name of a program, in bytes.
constexpr usize max_app = 100;

constexpr std::string_view night_columns = "SELECT id, title, venue_name, starts_ms, ends_ms FROM venue_night ";
constexpr std::string_view block_columns =
    "SELECT id, night_id, kind, app_name, title, person, starts_ms, ends_ms FROM venue_block ";
constexpr std::string_view moment_columns =
    "SELECT id, night_id, kind, app_name, title, at_ms, state FROM venue_moment ";
constexpr std::string_view handover_columns =
    "SELECT id, night_id, from_block_id, to_block_id, start_mode, fade_ms, first_item, state, changed_ms "
    "FROM venue_handover ";

/// Converts an enumeration to the number in the database.
template <class Enum>
Value number_of(Enum value) {
    return static_cast<s64>(value);
}

/// Reads an enumeration.
template <class Enum>
Enum column_enum(const db::Statement& s, int column) {
    return static_cast<Enum>(s.column_int(column));
}

/// Reads a night from a row of night_columns.
Night read_night(const db::Statement& s) {
    return {s.column_int(0), s.column_text(1), s.column_text(2), s.column_int(3), s.column_int(4)};
}

/// Reads a block from a row of block_columns.
NightBlock read_block(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1),  column_enum<BlockKind>(s, 2),
            s.column_text(3), s.column_text(4), s.column_text(5),
            s.column_int(6),  s.column_int(7)};
}

/// Reads a moment from a row of moment_columns.
NightMoment read_moment(const db::Statement& s) {
    return {s.column_int(0),  s.column_int(1), column_enum<MomentKind>(s, 2), s.column_text(3),
            s.column_text(4), s.column_int(5), column_enum<MomentState>(s, 6)};
}

/// Reads a handover from a row of handover_columns.
Handover read_handover(const db::Statement& s) {
    return {s.column_int(0),
            s.column_int(1),
            s.column_int(2),
            s.column_int(3),
            column_enum<HandoverStart>(s, 4),
            s.column_int(5),
            s.column_text(6),
            column_enum<HandoverState>(s, 7),
            s.column_int(8)};
}

/// Runs a query and reads each row with the function.
template <class Row>
Result<std::vector<Row>> read_all(db::Connection& db, std::string_view columns, std::string_view where,
                                  std::initializer_list<Value> values, Row (*read)(const db::Statement&)) {
    auto statement = db.prepare(std::string(columns) += where);
    if (!statement) {
        return statement.error();
    }
    db::Statement& s = *statement.value();
    if (auto bound = s.bind_all(std::span<const Value>(values.begin(), values.size())); !bound) {
        return bound.error();
    }
    std::vector<Row> rows;
    for (;;) {
        auto more = s.step();
        if (!more) {
            return more.error();
        }
        if (!more.value()) {
            return rows;
        }
        rows.push_back(read(s));
    }
}

/// Reads the one row of a query, or gives ErrorCode::not_found with the message.
template <class Row>
Result<Row> read_one(db::Connection& db, std::string_view columns, std::string_view where,
                     std::initializer_list<Value> values, Row (*read)(const db::Statement&), const char* not_found) {
    auto rows = read_all(db, columns, where, values, read);
    if (!rows) {
        return rows.error();
    }
    if (rows.value().empty()) {
        return fail(ErrorCode::not_found, not_found);
    }
    return std::move(rows.value().front());
}

/// Refuses a text that is longer than its column.
Result<void> check_text(std::initializer_list<std::string_view> texts, std::string_view app = {}) {
    for (const std::string_view text : texts) {
        if (text.size() > max_text) {
            return fail(ErrorCode::invalid_argument, "A text of the night plan is longer than 200 bytes.");
        }
    }
    if (app.size() > max_app) {
        return fail(ErrorCode::invalid_argument, "The program name is longer than 100 bytes.");
    }
    return {};
}

/// Refuses a time span that is empty or negative.
Result<void> check_span(s64 starts_ms, s64 ends_ms) {
    if (ends_ms <= starts_ms) {
        return fail(ErrorCode::invalid_argument, "The end must be after the start.");
    }
    return {};
}

/// Checks the fields of a night.
Result<void> check(const Night& n) {
    auto text = check_text({n.title, n.venue});
    return text ? check_span(n.starts_ms, n.ends_ms) : text;
}

/// Checks the fields of a block.
Result<void> check(const NightBlock& b) {
    auto text = check_text({b.title, b.person}, b.app);
    return text ? check_span(b.starts_ms, b.ends_ms) : text;
}

/// Checks the fields of a moment.
Result<void> check(const NightMoment& m) {
    return check_text({m.title}, m.app);
}

constexpr const char* no_night = "The night does not exist.";
constexpr const char* no_block = "The block is not in the night.";
constexpr const char* no_moment = "The moment is not in the night.";
constexpr const char* no_handover = "The handover is not in the night.";

}  // namespace

/// Opens the connection, then the store.
Result<std::unique_ptr<NightStore>> NightStore::open(const db::Config& config, std::string_view origin) {
    auto connection = db::Connection::open(config);
    if (!connection) {
        return connection.error();
    }
    return open(std::move(connection).value(), origin);
}

/// Runs the migrations of the module "venue" and opens the change log.
Result<std::unique_ptr<NightStore>> NightStore::open(std::unique_ptr<db::Connection> connection,
                                                     std::string_view origin) {
    const auto steps = connection ? detail::schema_of(connection->backend()) : std::span<const db::Migration>{};
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<NightStore>(new NightStore(std::move(opened).value()));
}

/// Keeps the connection and the change log.
NightStore::NightStore(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Uses the one entity of the store.
Result<void> NightStore::night_changed(NightId night, ChangeType type) {
    return changed(night_entity, night, type);
}

/// Reads the new ID before it writes the change log, because the log is an INSERT too.
Result<s64> NightStore::insert(NightId night, std::string_view sql, std::initializer_list<Value> values) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (night != 0) {
        // A check here gives the same error on all back ends, before the foreign key fails.
        auto parent = read_one(*db_, night_columns, "WHERE id = ?", {night}, read_night, no_night);
        if (!parent) {
            return parent.error();
        }
    }
    if (auto ran = db_->run(sql, values); !ran) {
        return ran.error();
    }
    const s64 id = db_->last_insert_id();
    auto logged = night != 0 ? night_changed(night) : night_changed(id, ChangeType::insert);
    if (!logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// Adds the row.
Result<NightId> NightStore::add_night(const Night& n) {
    if (auto ok = check(n); !ok) {
        return ok.error();
    }
    return insert(0, "INSERT INTO venue_night (title, venue_name, starts_ms, ends_ms) VALUES (?, ?, ?, ?)",
                  {n.title, n.venue, n.starts_ms, n.ends_ms});
}

/// Writes all the columns.
Result<void> NightStore::update_night(const Night& n) {
    if (auto ok = check(n); !ok) {
        return ok;
    }
    return logged_one("UPDATE venue_night SET title = ?, venue_name = ?, starts_ms = ?, ends_ms = ? WHERE id = ?",
                      {n.title, n.venue, n.starts_ms, n.ends_ms, n.id}, no_night, night_entity, n.id,
                      ChangeType::update);
}

/// The foreign keys remove the other rows.
Result<void> NightStore::remove_night(NightId night) {
    return logged_one("DELETE FROM venue_night WHERE id = ?", {night}, no_night, night_entity, night,
                      ChangeType::remove);
}

/// Selects the nights that start before the end of the time span and end after its start.
Result<std::vector<Night>> NightStore::nights(s64 from_ms, s64 to_ms) {
    return read_all(*db_, night_columns, "WHERE starts_ms < ? AND ends_ms > ? ORDER BY starts_ms, id", {to_ms, from_ms},
                    read_night);
}

/// Reads the four tables in one snapshot. In a transaction of the caller, it reads what the caller sees.
Result<NightPlan> NightStore::plan(NightId night) {
    std::optional<db::Transaction> snapshot;
    if (!db_->in_transaction()) {
        auto begun = db::Transaction::begin_read(*db_);
        if (!begun) {
            return begun.error();
        }
        snapshot.emplace(std::move(begun).value());
    }
    NightPlan plan;
    auto head = read_one(*db_, night_columns, "WHERE id = ?", {night}, read_night, no_night);
    if (!head) {
        return head.error();
    }
    plan.night = std::move(head).value();
    auto blocks = read_all(*db_, block_columns, "WHERE night_id = ?", {night}, read_block);
    if (!blocks) {
        return blocks.error();
    }
    plan.blocks = std::move(blocks).value();
    auto moments = read_all(*db_, moment_columns, "WHERE night_id = ?", {night}, read_moment);
    if (!moments) {
        return moments.error();
    }
    plan.moments = std::move(moments).value();
    auto handovers = read_all(*db_, handover_columns, "WHERE night_id = ?", {night}, read_handover);
    if (!handovers) {
        return handovers.error();
    }
    plan.handovers = std::move(handovers).value();
    if (snapshot) {
        if (auto done = snapshot->commit(); !done) {
            return done.error();
        }
    }
    plan.sort();
    return plan;
}

/// Adds the row.
Result<BlockId> NightStore::add_block(const NightBlock& b) {
    if (auto ok = check(b); !ok) {
        return ok.error();
    }
    if (b.night == 0) {
        return fail(ErrorCode::not_found, no_night);
    }
    return insert(b.night,
                  "INSERT INTO venue_block (night_id, kind, app_name, title, person, starts_ms, ends_ms) "
                  "VALUES (?, ?, ?, ?, ?, ?, ?)",
                  {b.night, number_of(b.kind), b.app, b.title, b.person, b.starts_ms, b.ends_ms});
}

/// Writes all the columns but the night.
Result<void> NightStore::update_block(const NightBlock& b) {
    if (auto ok = check(b); !ok) {
        return ok;
    }
    return logged_one(
        "UPDATE venue_block SET kind = ?, app_name = ?, title = ?, person = ?, starts_ms = ?, ends_ms = ? "
        "WHERE id = ? AND night_id = ?",
        {number_of(b.kind), b.app, b.title, b.person, b.starts_ms, b.ends_ms, b.id, b.night}, no_block, night_entity,
        b.night, ChangeType::update);
}

/// Removes the closed handovers first, because they have no foreign key to the block.
Result<void> NightStore::remove_block(NightId night, BlockId block) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto handovers = read_all(*db_, handover_columns, "WHERE night_id = ? AND (from_block_id = ? OR to_block_id = ?)",
                              {night, block, block}, read_handover);
    if (!handovers) {
        return handovers.error();
    }
    for (const Handover& h : handovers.value()) {
        if (is_open(h.state)) {
            return fail(ErrorCode::conflict, "The block has an open handover. Cancel it first.");
        }
        if (auto removed = db_->run("DELETE FROM venue_handover WHERE id = ?", {h.id}); !removed) {
            return removed.error();
        }
    }
    if (auto removed = logged_one("DELETE FROM venue_block WHERE id = ? AND night_id = ?", {block, night}, no_block,
                                  night_entity, night, ChangeType::update);
        !removed) {
        return removed;
    }
    return batch.value().commit();
}

/// Adds the row.
Result<MomentId> NightStore::add_moment(const NightMoment& m) {
    if (auto ok = check(m); !ok) {
        return ok.error();
    }
    if (m.night == 0) {
        return fail(ErrorCode::not_found, no_night);
    }
    return insert(m.night,
                  "INSERT INTO venue_moment (night_id, kind, app_name, title, at_ms, state) VALUES (?, ?, ?, ?, ?, ?)",
                  {m.night, number_of(m.kind), m.app, m.title, m.at_ms, number_of(m.state)});
}

/// Writes all the columns but the night.
Result<void> NightStore::update_moment(const NightMoment& m) {
    if (auto ok = check(m); !ok) {
        return ok;
    }
    return logged_one(
        "UPDATE venue_moment SET kind = ?, app_name = ?, title = ?, at_ms = ?, state = ? WHERE id = ? AND night_id = ?",
        {number_of(m.kind), m.app, m.title, m.at_ms, number_of(m.state), m.id, m.night}, no_moment, night_entity,
        m.night, ChangeType::update);
}

/// Removes the row.
Result<void> NightStore::remove_moment(NightId night, MomentId moment) {
    return logged_one("DELETE FROM venue_moment WHERE id = ? AND night_id = ?", {moment, night}, no_moment,
                      night_entity, night, ChangeType::update);
}

/// The condition on the state lets only one program change the row.
Result<bool> NightStore::claim_moment(NightId night, MomentId moment) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto taken = db_->run("UPDATE venue_moment SET state = ? WHERE id = ? AND night_id = ? AND state = ?",
                          {number_of(MomentState::done), moment, night, number_of(MomentState::waiting)});
    if (!taken) {
        return taken.error();
    }
    if (taken.value() == 0) {
        // Tells a moment that is taken from one that does not exist.
        auto row =
            read_one(*db_, moment_columns, "WHERE id = ? AND night_id = ?", {moment, night}, read_moment, no_moment);
        if (!row) {
            return row.error();
        }
        return false;
    }
    if (auto logged = night_changed(night); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return true;
}

/// Uses the block that has the room and not the clock, so that a late block and the block that waits for it move too.
Result<void> NightStore::move_rest(NightId night, s64 now_ms, s64 by_ms) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto read = plan(night);
    if (!read) {
        return read.error();
    }
    const NightPlan& now = read.value();
    const NightBlock* playing = now.current_block(now_ms);
    const NightBlock* next = now.next_block(now_ms);
    if (by_ms < 0) {
        // The rows are in order, so the first later row shows if one of them would go into the past.
        const auto first = std::find_if(now.moments.begin(), now.moments.end(), [&](const NightMoment& m) {
            return m.state == MomentState::waiting && m.at_ms > now_ms;
        });
        if ((playing != nullptr && playing->ends_ms + by_ms <= now_ms) ||
            (next != nullptr && next->starts_ms + by_ms < now_ms) ||
            (first != now.moments.end() && first->at_ms + by_ms < now_ms)) {
            return fail(ErrorCode::invalid_argument, "A part of the night would move into the past.");
        }
    }
    if (playing != nullptr) {
        if (auto moved = db_->run("UPDATE venue_block SET ends_ms = ends_ms + ? WHERE id = ?", {by_ms, playing->id});
            !moved) {
            return moved.error();
        }
    }
    if (next != nullptr) {
        // The next block and all the blocks after it in the order of the plan.
        auto moved = db_->run(
            "UPDATE venue_block SET starts_ms = starts_ms + ?, ends_ms = ends_ms + ? "
            "WHERE night_id = ? AND (starts_ms > ? OR (starts_ms = ? AND id >= ?))",
            {by_ms, by_ms, night, next->starts_ms, next->starts_ms, next->id});
        if (!moved) {
            return moved.error();
        }
    }
    if (auto moved =
            db_->run("UPDATE venue_moment SET at_ms = at_ms + ? WHERE night_id = ? AND at_ms > ? AND state = ?",
                     {by_ms, night, now_ms, number_of(MomentState::waiting)});
        !moved) {
        return moved.error();
    }
    if (auto logged = night_changed(night); !logged) {
        return logged;
    }
    return batch.value().commit();
}

/// Checks that the two blocks are in the night. The UPDATE of the night row locks it, so that two programs cannot
/// both find no open handover.
Result<HandoverId> NightStore::request_handover(const Handover& h, s64 now_ms) {
    if (auto ok = check_text({h.first_item}); !ok) {
        return ok.error();
    }
    if (h.from == h.to || h.fade_ms < 0) {
        return fail(ErrorCode::invalid_argument, "A handover needs two blocks and a fade that is not negative.");
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto locked =
            db::run_one(*db_, "UPDATE venue_night SET starts_ms = starts_ms WHERE id = ?", {h.night}, no_night);
        !locked) {
        return locked.error();
    }
    auto read = plan(h.night);
    if (!read) {
        return read.error();
    }
    const NightPlan& now = read.value();
    if (now.open_handover() != nullptr) {
        return fail(ErrorCode::conflict, "The night has an open handover.");
    }
    usize found = 0;
    for (const NightBlock& b : now.blocks) {
        found += b.id == h.from || b.id == h.to ? 1 : 0;
    }
    if (found != 2) {
        return fail(ErrorCode::not_found, no_block);
    }
    auto id = insert(h.night,
                     "INSERT INTO venue_handover (night_id, from_block_id, to_block_id, start_mode, fade_ms, "
                     "first_item, state, changed_ms) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                     {h.night, h.from, h.to, number_of(h.start), h.fade_ms, h.first_item,
                      number_of(HandoverState::requested), now_ms});
    if (!id) {
        return id;
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// Keeps the length of a next block that is already over, so that it does not become empty.
Result<void> NightStore::set_handover_times(const Handover& h, s64 now_ms) {
    auto to = read_one(*db_, block_columns, "WHERE id = ?", {h.to}, read_block, no_block);
    if (!to) {
        return to.error();
    }
    const NightBlock& next = to.value();
    const s64 end = next.ends_ms > now_ms ? next.ends_ms : now_ms + (next.ends_ms - next.starts_ms);
    // The start of the first block stays before its end, also when a person takes over before it starts.
    if (auto ran =
            db_->run("UPDATE venue_block SET ends_ms = ? WHERE id = ? AND starts_ms < ?", {now_ms, h.from, now_ms});
        !ran) {
        return ran.error();
    }
    auto ran = db_->run("UPDATE venue_block SET starts_ms = ?, ends_ms = ? WHERE id = ?", {now_ms, end, h.to});
    return ran ? Result<void>{} : Result<void>{ran.error()};
}

/// The condition on the old state lets only one of two programs do the event.
Result<HandoverState> NightStore::handover_event(NightId night, HandoverId handover, HandoverEvent event, s64 now_ms) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    auto row = read_one(*db_, handover_columns, "WHERE id = ? AND night_id = ?", {handover, night}, read_handover,
                        no_handover);
    if (!row) {
        return row.error();
    }
    const Handover& h = row.value();
    const auto next = next_state(h.state, event);
    if (!next) {
        return fail(ErrorCode::conflict, "The handover is in a different state.");
    }
    auto ran = db_->run("UPDATE venue_handover SET state = ?, changed_ms = ? WHERE id = ? AND state = ?",
                        {number_of(*next), now_ms, handover, number_of(h.state)});
    if (!ran) {
        return ran.error();
    }
    if (ran.value() == 0) {
        return fail(ErrorCode::conflict, "A different program changed the handover.");
    }
    if (*next == HandoverState::done) {
        if (auto times = set_handover_times(h, now_ms); !times) {
            return times.error();
        }
    }
    if (auto logged = night_changed(night); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return *next;
}

}  // namespace dc::venue
