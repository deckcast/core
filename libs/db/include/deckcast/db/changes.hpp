// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The change log of a shared database. When one program changes a row, it records a change. The
/// other programs that use the same database read the new changes, and show the new data without a
/// restart. For example, Ripper adds a track and Floor shows it in its library.
///
/// The log is the table dc_change, which the module "dc.changes" makes on all back ends. A change
/// names the module, the kind of row ("entity", for example "track"), the ID of the row and the
/// type of the change. It does not hold the data: a reader reads the row again.
///
/// A program reads the log with a ChangeReader. On a database server, two transactions can commit
/// their changes in a different order than their IDs. The ChangeReader thus keeps the missing IDs
/// below the last ID that it read, and reads them again for a time (see ChangeReader).

#include <deckcast/base/result.hpp>
#include <deckcast/db/connection.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dc::db {

/// The name of the module of the change log.
inline constexpr std::string_view change_log_module = "dc.changes";

/// The type of a change.
enum class ChangeType : std::uint8_t {
    insert = 1,  ///< A new row.
    update = 2,  ///< A row changed.
    remove = 3,  ///< A row was removed.
};

/// One change in the log.
struct Change {
    std::int64_t id{0};                   ///< The ID in the log. Increases with each change.
    std::string module;                   ///< The module of the row, for example "library".
    std::string entity;                   ///< The kind of row, for example "track" or "playlist".
    std::int64_t entity_id{0};            ///< The ID of the row.
    ChangeType type{ChangeType::update};  ///< The type of the change.
    std::int64_t changed_at_ms{0};        ///< When the change was recorded, in ms since 1970 (UTC).
    std::string origin;                   ///< The program that made the change, for example "ripper".
};

/// Writes changes to the log of one connection. It keeps its prepared statement, so it is fast for
/// many changes. Destroy it before its connection. For one thread at a time.
class ChangeLog {
public:
    /// Makes the table of the log when it is missing, with the module "dc.changes". The origin is
    /// put in each change, for example "ripper" or "floor:deck1".
    [[nodiscard]] static Result<ChangeLog> open(Connection& connection, std::string_view origin);

    /// Releases the prepared statement.
    ~ChangeLog();

    /// Moves the log.
    ChangeLog(ChangeLog&& other) noexcept;

    /// Moves the log.
    ChangeLog& operator=(ChangeLog&& other) noexcept;

    ChangeLog(const ChangeLog&) = delete;
    ChangeLog& operator=(const ChangeLog&) = delete;

    /// Records a change at the current time. Put it in the transaction of the change of the row, so
    /// that both are permanent or neither is. Module and entity are at most 100 bytes.
    [[nodiscard]] Result<void> record(std::string_view module, std::string_view entity, std::int64_t entity_id,
                                      ChangeType type);

    /// Removes the changes that are older than the time, in ms since 1970. Gives the number of
    /// removed changes. A reader that is behind by more than this time misses changes: it must read
    /// all its data again (see ChangeReader::poll()).
    [[nodiscard]] Result<std::int64_t> prune(std::int64_t before_ms);

private:
    /// Takes the connection and the prepared insert.
    ChangeLog(Connection& connection, std::unique_ptr<Statement> insert, std::string origin) noexcept;

    Connection* connection_;
    std::unique_ptr<Statement> insert_;
    std::string origin_;
};

/// The result of ChangeReader::poll().
struct ChangeBatch {
    std::vector<Change> changes;  ///< The new changes, in the order of their IDs.
    /// True when the reader missed changes, because the log was pruned past its position. The
    /// program must then read all its data again.
    bool reload{false};
};

/// Reads the new changes of the log. Keep one reader for each program and call poll() from time to
/// time, for example each second. For one thread at a time.
class ChangeReader {
public:
    /// Makes a reader that starts after the change ID. Use latest_change_id() at the start, after
    /// the program read its data. A gap (an ID that is missing below a newer ID) is read again until
    /// it is older than gap_timeout: it is a transaction that is still open, or one that rolled back.
    explicit ChangeReader(std::int64_t after_id = 0,
                          std::chrono::milliseconds gap_timeout = std::chrono::milliseconds(10000)) noexcept;

    /// Reads at most limit new changes. Changes of the origin of this program are included: the
    /// program can skip them by their origin.
    [[nodiscard]] Result<ChangeBatch> poll(Connection& connection, int limit = 1000);

    /// Gives the ID of the newest change that the reader gave.
    [[nodiscard]] std::int64_t position() const noexcept { return last_id_; }

    /// Gives the number of gaps that the reader still waits for.
    [[nodiscard]] std::size_t pending_gaps() const noexcept { return gaps_.size(); }

private:
    std::int64_t last_id_;
    std::chrono::milliseconds gap_timeout_;
    std::map<std::int64_t, std::chrono::steady_clock::time_point> gaps_;  ///< Missing IDs and when seen.
};

/// Makes the table of the change log when it is missing.
[[nodiscard]] Result<void> install_change_log(Connection& connection);

/// Gives the ID of the newest change, or 0 when the log is empty.
[[nodiscard]] Result<std::int64_t> latest_change_id(Connection& connection);

}  // namespace dc::db
