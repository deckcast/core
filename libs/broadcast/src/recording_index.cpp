// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/broadcast/recording_index.hpp>

#include "fit_text.hpp"
#include "open_store.hpp"

#include <deckcast/broadcast/local_plan_store.hpp>
#include <deckcast/db/read_rows.hpp>

#include <algorithm>
#include <utility>

namespace dc::broadcast {

namespace {

using db::Batch;
using db::ChangeType;
using detail::fit;

constexpr std::string_view recording_columns =
    "SELECT id, channel_id, source_name, file_path, starts_ms, ends_ms, file_bytes, keep_reason "
    "FROM broadcast_recording ";
constexpr const char* missing = "The recording does not exist.";
constexpr usize max_path = 500;

/// Reads a recording from a row of recording_columns.
Recording read_recording(const db::Statement& s) {
    return {s.column_int(0), s.column_int(1), s.column_text(2), s.column_text(3),
            s.column_int(4), s.column_int(5), s.column_int(6),  s.column_text(7)};
}

}  // namespace

/// Goes through the files with the end of the last part.
std::vector<RecordingPart> clip_parts(std::span<const Recording> recordings, s64 from_ms, s64 to_ms) {
    std::vector<RecordingPart> parts;
    s64 at = from_ms;
    for (const Recording& r : recordings) {
        if (r.ends_ms <= at || std::max(r.starts_ms, at) >= to_ms) {
            continue;
        }
        if (r.starts_ms > at) {
            parts.push_back({0, at, r.starts_ms, 0});
            at = r.starts_ms;
        }
        const s64 end = std::min(r.ends_ms, to_ms);
        parts.push_back({r.id, at, end, at - r.starts_ms});
        at = end;
    }
    if (at < to_ms) {
        parts.push_back({0, at, to_ms, 0});
    }
    return parts;
}

/// Opens the connection, then the index.
Result<std::unique_ptr<RecordingIndex>> RecordingIndex::open(const db::Config& config, std::string_view origin) {
    return detail::open_store<RecordingIndex>(config, origin);
}

/// Has the same tables as the other stores of the library.
Result<std::unique_ptr<RecordingIndex>> RecordingIndex::open(std::unique_ptr<db::Connection> connection,
                                                             std::string_view origin) {
    const auto steps = detail::schema_for(connection);
    auto opened = open_tracked(std::move(connection), module, steps, origin);
    if (!opened) {
        return opened.error();
    }
    return std::unique_ptr<RecordingIndex>(new RecordingIndex(std::move(opened).value()));
}

/// Keeps the connection and the change log.
RecordingIndex::RecordingIndex(Opened opened) : ChangeTracked(std::move(opened), module) {}

/// Does not cut a path, because a cut path is a different file.
Result<RecordingId> RecordingIndex::add(const Recording& r) {
    if (r.path.empty() || r.path.size() > max_path) {
        return fail(ErrorCode::invalid_argument, "The path of a recording must have from 1 to 500 bytes.");
    }
    if (r.ends_ms < r.starts_ms) {
        return fail(ErrorCode::invalid_argument, "A recording must not end before its start.");
    }
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    if (auto ran = db_->run("INSERT INTO broadcast_recording (channel_id, source_name, file_path, starts_ms, ends_ms, "
                            "file_bytes, keep_reason) VALUES (?, ?, ?, ?, ?, ?, ?)",
                            {r.channel, fit(r.source), r.path, r.starts_ms, r.ends_ms, r.bytes, fit(r.keep_reason)});
        !ran) {
        return ran.error();
    }
    const RecordingId id = db_->last_insert_id();
    if (auto logged = changed("recording", id, ChangeType::insert); !logged) {
        return logged.error();
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return id;
}

/// The end can only become later.
Result<void> RecordingIndex::extend(RecordingId recording, s64 ends_ms, s64 bytes) {
    return logged_one("UPDATE broadcast_recording SET ends_ms = ?, file_bytes = ? WHERE id = ? AND ends_ms <= ?",
                      {ends_ms, bytes, recording, ends_ms}, "The recording does not exist, or it ends later.",
                      "recording", recording, ChangeType::update);
}

/// Uses the end first, because usual questions are about the last days.
Result<std::vector<Recording>> RecordingIndex::recordings(ChannelId channel, std::string_view source, s64 from_ms,
                                                          s64 to_ms) {
    return db::read_rows(
        *db_, recording_columns,
        "WHERE channel_id = ? AND ends_ms > ? AND starts_ms < ? AND source_name = ? ORDER BY starts_ms, id",
        {channel, from_ms, to_ms, fit(source)}, read_recording);
}

/// Records the change of each recording.
Result<s64> RecordingIndex::keep(ChannelId channel, s64 from_ms, s64 to_ms, std::string_view reason) {
    auto batch = Batch::begin(*db_);
    if (!batch) {
        return batch.error();
    }
    const auto found =
        db::read_rows(*db_, recording_columns, "WHERE channel_id = ? AND ends_ms > ? AND starts_ms < ? ORDER BY id",
                      {channel, from_ms, to_ms}, read_recording);
    if (!found) {
        return found.error();
    }
    for (const Recording& r : found.value()) {
        if (auto ran = logged_one("UPDATE broadcast_recording SET keep_reason = ? WHERE id = ?", {fit(reason), r.id},
                                  missing, "recording", r.id, ChangeType::update);
            !ran) {
            return ran.error();
        }
    }
    if (auto done = batch.value().commit(); !done) {
        return done.error();
    }
    return static_cast<s64>(found.value().size());
}

/// The oldest end is first.
Result<std::vector<Recording>> RecordingIndex::expired(ChannelId channel, s64 before_ms) {
    return db::read_rows(*db_, recording_columns,
                         "WHERE channel_id = ? AND ends_ms < ? AND keep_reason = '' ORDER BY ends_ms, id",
                         {channel, before_ms}, read_recording);
}

/// The condition of the DELETE protects a recording that a person kept after the call of expired().
Result<void> RecordingIndex::remove(RecordingId recording) {
    const auto known =
        db::read_row<Recording>(*db_, recording_columns, "WHERE id = ?", {recording}, read_recording, missing);
    if (!known) {
        return known.error();
    }
    if (known.value().kept()) {
        return fail(ErrorCode::conflict, "The recording must stay: " + known.value().keep_reason);
    }
    return logged_one("DELETE FROM broadcast_recording WHERE id = ? AND keep_reason = ''", {recording}, missing,
                      "recording", recording, ChangeType::remove);
}

}  // namespace dc::broadcast
