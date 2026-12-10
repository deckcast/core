// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "sqlite.hpp"

#include <sqlite3.h>

#include <cstring>
#include <string>
#include <utility>

namespace dc::db::detail {

namespace {

/// Converts a SQLite result code to an error code.
ErrorCode error_code_of(int rc) noexcept {
    switch (rc & 0xff) {
        case SQLITE_CONSTRAINT:
        case SQLITE_BUSY:
        case SQLITE_LOCKED: return ErrorCode::conflict;
        case SQLITE_CANTOPEN:
        case SQLITE_IOERR:
        case SQLITE_FULL:
        case SQLITE_READONLY:
        case SQLITE_PERM:
        case SQLITE_NOTADB:
        case SQLITE_CORRUPT: return ErrorCode::io;
        case SQLITE_RANGE:
        case SQLITE_MISMATCH:
        case SQLITE_TOOBIG:
        case SQLITE_ERROR: return ErrorCode::invalid_argument;
        default: return ErrorCode::internal;
    }
}

/// Makes an Error from the last failure on the database handle.
Error error_of(sqlite3* db, int rc, std::string_view what) {
    std::string message(what);
    message += ": ";
    message += db != nullptr ? sqlite3_errmsg(db) : sqlite3_errstr(rc);
    return Error{error_code_of(rc), std::move(message)};
}

/// A prepared SQLite statement.
class SqliteStatement final : public Statement {
public:
    /// Takes the handles. The statement finalizes stmt.
    SqliteStatement(sqlite3* db, sqlite3_stmt* stmt) noexcept : db_(db), stmt_(stmt) {}

    /// Finalizes the statement.
    ~SqliteStatement() override { sqlite3_finalize(stmt_); }

    SqliteStatement(const SqliteStatement&) = delete;
    SqliteStatement& operator=(const SqliteStatement&) = delete;

    /// Binds the value with the SQLite function for its type. Text and BLOBs are copied.
    Result<void> bind(int index, const Value& value) override {
        int rc = SQLITE_OK;
        if (std::holds_alternative<std::nullptr_t>(value)) {
            rc = sqlite3_bind_null(stmt_, index);
        } else if (const auto* i = std::get_if<std::int64_t>(&value)) {
            rc = sqlite3_bind_int64(stmt_, index, *i);
        } else if (const auto* d = std::get_if<double>(&value)) {
            rc = sqlite3_bind_double(stmt_, index, *d);
        } else if (const auto* s = std::get_if<std::string>(&value)) {
            rc = sqlite3_bind_text64(stmt_, index, s->data(), s->size(), SQLITE_TRANSIENT, SQLITE_UTF8);
        } else if (const auto* b = std::get_if<Blob>(&value)) {
            // A zero-length BLOB is not NULL: bind it as a zero-filled BLOB of length 0.
            rc = b->empty() ? sqlite3_bind_zeroblob(stmt_, index, 0)
                            : sqlite3_bind_blob64(stmt_, index, b->data(), b->size(), SQLITE_TRANSIENT);
        }
        if (rc != SQLITE_OK) {
            return error_of(db_, rc, "Cannot bind parameter " + std::to_string(index));
        }
        return {};
    }

    /// Calls sqlite3_step(). SQLITE_ROW gives true and SQLITE_DONE gives false.
    Result<bool> step() override {
        const int rc = sqlite3_step(stmt_);
        if (rc == SQLITE_ROW) {
            return true;
        }
        if (rc == SQLITE_DONE) {
            return false;
        }
        return error_of(db_, rc, "The statement failed");
    }

    /// Resets the statement and clears the bindings.
    Result<void> reset() override {
        const int rc = sqlite3_reset(stmt_);
        sqlite3_clear_bindings(stmt_);
        if (rc != SQLITE_OK) {
            return error_of(db_, rc, "The statement failed");
        }
        return {};
    }

    /// Gives sqlite3_column_count().
    int column_count() const override { return sqlite3_column_count(stmt_); }

    /// Gives sqlite3_column_name(), or an empty text.
    std::string column_name(int column) const override {
        const char* name = sqlite3_column_name(stmt_, column);
        return name != nullptr ? std::string(name) : std::string();
    }

    /// Reads the column with the function for its storage class.
    Value column(int column) const override {
        switch (sqlite3_column_type(stmt_, column)) {
            case SQLITE_INTEGER: return std::int64_t{sqlite3_column_int64(stmt_, column)};
            case SQLITE_FLOAT: return sqlite3_column_double(stmt_, column);
            case SQLITE_TEXT: return column_text(column);
            case SQLITE_BLOB: {
                const void* data = sqlite3_column_blob(stmt_, column);
                const auto size = static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column));
                Blob blob(size);
                if (size > 0) {
                    std::memcpy(blob.data(), data, size);
                }
                return blob;
            }
            default: return nullptr;
        }
    }

    /// Gives sqlite3_column_int64().
    std::int64_t column_int(int column) const override { return sqlite3_column_int64(stmt_, column); }

    /// Gives sqlite3_column_double().
    double column_double(int column) const override { return sqlite3_column_double(stmt_, column); }

    /// Copies sqlite3_column_text(), with its length from sqlite3_column_bytes().
    std::string column_text(int column) const override {
        const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
        if (text == nullptr) {
            return {};
        }
        return std::string(text, static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column)));
    }

    /// Tells if the storage class is NULL.
    bool is_null(int column) const override { return sqlite3_column_type(stmt_, column) == SQLITE_NULL; }

private:
    sqlite3* db_;
    sqlite3_stmt* stmt_;
};

/// A connection to a SQLite database.
class SqliteConnection final : public Connection {
public:
    /// Takes the handle. The connection closes it.
    explicit SqliteConnection(sqlite3* db) noexcept : db_(db) {}

    /// Closes the handle. sqlite3_close_v2() waits for statements that are still open.
    ~SqliteConnection() override { sqlite3_close_v2(db_); }

    SqliteConnection(const SqliteConnection&) = delete;
    SqliteConnection& operator=(const SqliteConnection&) = delete;

    /// Gives Backend::sqlite.
    Backend backend() const noexcept override { return Backend::sqlite; }

    /// Runs the script with sqlite3_exec().
    Result<void> execute(std::string_view sql) override {
        const std::string text(sql);
        char* message = nullptr;
        const int rc = sqlite3_exec(db_, text.c_str(), nullptr, nullptr, &message);
        if (rc != SQLITE_OK) {
            Error error{error_code_of(rc),
                        std::string("The SQL script failed: ") + (message != nullptr ? message : sqlite3_errstr(rc))};
            sqlite3_free(message);
            return error;
        }
        return {};
    }

    /// Prepares the first statement of the text. Text after it gives an error, so that a second
    /// statement is not dropped without a message.
    Result<std::unique_ptr<Statement>> prepare(std::string_view sql) override {
        sqlite3_stmt* stmt = nullptr;
        const char* tail = nullptr;
        const int rc =
            sqlite3_prepare_v3(db_, sql.data(), static_cast<int>(sql.size()), SQLITE_PREPARE_PERSISTENT, &stmt, &tail);
        if (rc != SQLITE_OK) {
            return error_of(db_, rc, "Cannot prepare the statement");
        }
        if (stmt == nullptr) {
            return Error{ErrorCode::invalid_argument, "The SQL text has no statement."};
        }
        for (const char* p = tail; p != nullptr && p < sql.data() + sql.size(); ++p) {
            if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ';') {
                sqlite3_finalize(stmt);
                return Error{ErrorCode::invalid_argument, "prepare() takes one statement. Use execute() for a script."};
            }
        }
        return std::unique_ptr<Statement>(std::make_unique<SqliteStatement>(db_, stmt));
    }

    /// Gives sqlite3_last_insert_rowid().
    std::int64_t last_insert_id() const override { return sqlite3_last_insert_rowid(db_); }

    /// Gives sqlite3_changes64().
    std::int64_t changes() const override { return sqlite3_changes64(db_); }

    /// SQLite is in autocommit mode when no transaction is open.
    bool in_transaction() const override { return sqlite3_get_autocommit(db_) == 0; }

    /// Starts an IMMEDIATE transaction, which takes the write lock at the start. Thus two writers do
    /// not both fail later on a lock upgrade.
    Result<void> begin() override { return execute("BEGIN IMMEDIATE"); }

    /// Starts a DEFERRED transaction. Its first read takes the snapshot, and writers continue in WAL mode.
    Result<void> begin_read() override { return execute("BEGIN DEFERRED"); }

    /// Runs COMMIT.
    Result<void> commit() override { return execute("COMMIT"); }

    /// Runs ROLLBACK.
    Result<void> rollback() override { return execute("ROLLBACK"); }

private:
    sqlite3* db_;
};

/// Converts a path to UTF-8, which sqlite3_open_v2() takes on all platforms.
std::string utf8_path(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

}  // namespace

/// Opens the file or a private database in memory, then sets the busy timeout, foreign keys and the
/// journal mode.
Result<std::unique_ptr<Connection>> open_sqlite(const Config& config) {
    int flags = SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_EXRESCODE;
    if (config.read_only) {
        flags |= SQLITE_OPEN_READONLY;
    } else {
        flags |= SQLITE_OPEN_READWRITE;
        if (config.create) {
            flags |= SQLITE_OPEN_CREATE;
        }
    }
    const bool in_memory = config.file.empty();
    const std::string name = in_memory ? std::string(":memory:") : utf8_path(config.file);

    sqlite3* db = nullptr;
    const int rc = sqlite3_open_v2(name.c_str(), &db, flags, nullptr);
    if (rc != SQLITE_OK) {
        Error error = error_of(db, rc, "Cannot open the database " + name);
        if (!config.create && (rc & 0xff) == SQLITE_CANTOPEN) {
            error.code = ErrorCode::not_found;
        }
        sqlite3_close_v2(db);
        return error;
    }
    auto connection = std::make_unique<SqliteConnection>(db);

    sqlite3_busy_timeout(db, static_cast<int>(config.busy_timeout.count()));
    if (auto fk = connection->execute("PRAGMA foreign_keys = ON"); !fk) {
        return fk.error();
    }
    if (!in_memory && !config.read_only && config.wal) {
        if (auto wal = connection->execute("PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL"); !wal) {
            return wal.error();
        }
    }
    // Read the schema now, so that a file that is not a database fails here and not at the first query.
    if (auto check = connection->execute("SELECT count(*) FROM sqlite_schema"); !check) {
        return check.error();
    }
    return std::unique_ptr<Connection>(std::move(connection));
}

}  // namespace dc::db::detail
