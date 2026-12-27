// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// One database API for all back ends: connections, prepared statements with bound values and
/// transactions. SQLite is the default back end. The public headers do not include the headers of a
/// database client.
///
/// These classes are not for the audio thread: they allocate and do file or network I/O.
/// A Connection and its statements are for one thread at a time. Use a ConnectionPool to share a
/// database between threads.

#include <deckcast/base/result.hpp>

#include <deckcast/base/types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dc::db {

/// The bytes of a BLOB value.
using Blob = std::vector<std::byte>;

/// One value of a column or a parameter: NULL, a 64-bit integer, a double, UTF-8 text or a BLOB.
using Value = std::variant<std::nullptr_t, s64, f64, std::string, Blob>;

/// The database servers and engines of the API.
enum class Backend {
    sqlite,      ///< SQLite: a file on this computer. The default.
    mysql,       ///< MySQL or MariaDB server, through MariaDB Connector/C. Build option DC_WITH_MYSQL.
    postgresql,  ///< PostgreSQL server, through libpq. Build option DC_WITH_POSTGRESQL.
    sqlserver,   ///< Microsoft SQL Server, through ODBC. Build option DC_WITH_SQLSERVER.
    firebird,    ///< Firebird server or embedded engine, through fbclient. Build option DC_WITH_FIREBIRD.
};

/// Gives the English name of a back end, for example "SQLite".
[[nodiscard]] const char* to_string(Backend backend) noexcept;

/// Tells if this build has the back end.
[[nodiscard]] bool has_backend(Backend backend) noexcept;

/// The settings of a connection.
struct Config {
    Backend backend{Backend::sqlite};  ///< The back end.

    /// SQLite: the database file. An empty path gives a private database in memory.
    /// Firebird: the database file for the embedded engine, when host is empty.
    std::filesystem::path file;
    bool read_only{false};  ///< SQLite: open the file for reading only.
    bool create{true};      ///< SQLite and embedded Firebird: make the file when it does not exist.
    /// SQLite: use write-ahead logging, so that readers do not stop a writer. Not for files on a
    /// network share.
    bool wal{true};
    /// How long a statement waits for a lock that another connection holds, before it fails with
    /// ErrorCode::conflict.
    std::chrono::milliseconds busy_timeout{5000};

    std::string host;      ///< Server back ends: the host name or address.
    u16 port{0};           ///< Server back ends: the port. 0 gives the default port of the back end.
    std::string database;  ///< Server back ends: the database name.
    std::string user;      ///< Server back ends: the user name.
    std::string password;  ///< Server back ends: the password.
    /// Server back ends: how long to wait for the server when the connection opens.
    std::chrono::seconds connect_timeout{10};

    /// Firebird: the fbclient library to load, for example a copy next to the program. Empty gives
    /// the default name of the platform: fbclient.dll, libfbclient.dylib or libfbclient.so.2.
    std::filesystem::path firebird_client;

    /// SQL Server: the name of the ODBC driver. Empty gives "ODBC Driver 18 for SQL Server".
    std::string odbc_driver;
    /// SQL Server: accept the TLS certificate of the server without a check. Use it only for a test
    /// server with a self-signed certificate.
    bool trust_server_certificate{false};
};

/// A prepared SQL statement. Get one from Connection::prepare(). Destroy it before its connection.
///
/// Parameters are "?" in the SQL text, for all back ends. Indexes start at 1 for parameters and at 0
/// for columns.
class Statement {
public:
    /// Releases the statement.
    virtual ~Statement();

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    /// Binds a value to the parameter at the index, from 1.
    [[nodiscard]] virtual Result<void> bind(int index, const Value& value) = 0;

    /// Binds the values to the parameters 1, 2, 3 and so on.
    [[nodiscard]] Result<void> bind_all(std::span<const Value> values);

    /// Runs the statement to the next row. Gives true when a row is ready, and false at the end.
    [[nodiscard]] virtual Result<bool> step() = 0;

    /// Makes the statement ready to run again, and removes the bound values.
    [[nodiscard]] virtual Result<void> reset() = 0;

    /// Gives the number of columns of the result.
    [[nodiscard]] virtual int column_count() const = 0;

    /// Gives the name of a column, from 0.
    [[nodiscard]] virtual std::string column_name(int column) const = 0;

    /// Gives the value of a column of the current row, from 0.
    [[nodiscard]] virtual Value column(int column) const = 0;

    /// Gives a column as an integer. NULL gives 0. Text is converted.
    [[nodiscard]] virtual s64 column_int(int column) const = 0;

    /// Gives a column as a double. NULL gives 0.0. Text is converted.
    [[nodiscard]] virtual f64 column_double(int column) const = 0;

    /// Gives a column as UTF-8 text. NULL gives an empty text. Numbers are converted.
    [[nodiscard]] virtual std::string column_text(int column) const = 0;

    /// Tells if a column of the current row is NULL.
    [[nodiscard]] virtual bool is_null(int column) const = 0;

protected:
    /// Makes the base part of a statement.
    Statement() = default;
};

/// The rows of a query, as values.
struct Rows {
    std::vector<std::string> columns;      ///< The column names.
    std::vector<std::vector<Value>> rows;  ///< The rows, each with one value for each column.
};

/// A connection to one database.
class Connection {
public:
    /// Opens a connection. Gives ErrorCode::unsupported when this build does not have the back end.
    [[nodiscard]] static Result<std::unique_ptr<Connection>> open(const Config& config);

    /// Closes the connection. Destroy its statements first.
    virtual ~Connection();

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    /// Gives the back end of the connection.
    [[nodiscard]] virtual Backend backend() const noexcept = 0;

    /// Runs one or more SQL statements that take no parameters, for example a schema script.
    /// Rows that the statements give are discarded.
    [[nodiscard]] virtual Result<void> execute(std::string_view sql) = 0;

    /// Prepares one SQL statement.
    [[nodiscard]] virtual Result<std::unique_ptr<Statement>> prepare(std::string_view sql) = 0;

    /// Gives the row ID or the automatic key of the last row that this connection inserted.
    [[nodiscard]] virtual s64 last_insert_id() const = 0;

    /// Gives the number of rows that the last INSERT, UPDATE or DELETE changed.
    [[nodiscard]] virtual s64 changes() const = 0;

    /// Tells if a transaction is open on this connection.
    [[nodiscard]] virtual bool in_transaction() const = 0;

    /// Starts a transaction. Use Transaction instead, which ends the transaction on all paths.
    [[nodiscard]] virtual Result<void> begin() = 0;

    /// Starts a read-only transaction that sees one snapshot of the database, so that a long read
    /// (for example an export) is consistent while other connections write. The default runs begin().
    ///
    /// SQLite: a deferred transaction, which does not stop writers in WAL mode. PostgreSQL:
    /// REPEATABLE READ. MySQL and MariaDB: a consistent snapshot. SQL Server: SNAPSHOT when the
    /// database allows it, else SERIALIZABLE (writers wait). Firebird: a snapshot transaction.
    [[nodiscard]] virtual Result<void> begin_read();

    /// Commits the open transaction.
    [[nodiscard]] virtual Result<void> commit() = 0;

    /// Rolls back the open transaction.
    [[nodiscard]] virtual Result<void> rollback() = 0;

    /// Prepares and runs one statement with the values, and gives the number of changed rows.
    [[nodiscard]] Result<s64> run(std::string_view sql, std::initializer_list<Value> values = {});

    /// Prepares and runs one query with the values, and gives all its rows.
    [[nodiscard]] Result<Rows> query(std::string_view sql, std::initializer_list<Value> values = {});

protected:
    /// Makes the base part of a connection.
    Connection() = default;
};

/// Starts a transaction and rolls it back on destruction, unless commit() was called.
class Transaction {
public:
    /// Starts a transaction on the connection. The connection must live longer than the Transaction.
    [[nodiscard]] static Result<Transaction> begin(Connection& connection);

    /// Starts a read-only snapshot transaction on the connection (Connection::begin_read()).
    [[nodiscard]] static Result<Transaction> begin_read(Connection& connection);

    /// Rolls back when the transaction is still open.
    ~Transaction();

    /// Moves the transaction. The source no longer ends it.
    Transaction(Transaction&& other) noexcept;

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction& operator=(Transaction&&) = delete;

    /// Commits the transaction.
    [[nodiscard]] Result<void> commit();

    /// Rolls back the transaction.
    [[nodiscard]] Result<void> rollback();

private:
    /// Takes a connection with an open transaction.
    explicit Transaction(Connection& connection) noexcept;

    Connection* connection_;
};

/// A transaction that starts only when the connection has none. Thus a function that writes many rows
/// is one transaction, and it also runs inside a transaction of the caller.
class Batch {
public:
    /// Starts a transaction when the connection has none.
    [[nodiscard]] static Result<Batch> begin(Connection& connection);

    /// Commits the transaction that this Batch started. Does nothing when the caller owns the transaction.
    [[nodiscard]] Result<void> commit();

private:
    /// Keeps the transaction, or no value.
    explicit Batch(std::optional<Transaction> transaction) : transaction_(std::move(transaction)) {}

    std::optional<Transaction> transaction_;
};

/// Runs a statement that gives no rows and must change one row. When it changes no row, gives
/// ErrorCode::not_found with the message.
[[nodiscard]] Result<void> run_one(Connection& connection, std::string_view sql, std::initializer_list<Value> values,
                                   const char* not_found);

/// Locks a row until the end of the transaction. A different program that locks the same row waits, and then reads the
/// changes of this one. Call it first in a transaction that reads rows and then writes them. When the row does not
/// exist, gives ErrorCode::not_found with the message.
/// @param table      The name of the table, a constant of the program. Its key is the column "id".
/// @param id         The ID of the row.
/// @param not_found  The message of the error.
[[nodiscard]] Result<void> lock_row(Connection& connection, std::string_view table, s64 id, const char* not_found);

}  // namespace dc::db
