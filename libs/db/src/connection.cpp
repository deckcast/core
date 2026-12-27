// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/connection.hpp>

#include <deckcast/base/types.hpp>

#include <string>
#include <utility>

#include "common.hpp"
#include "dialect.hpp"
#include "sqlite.hpp"

namespace dc::db {

/// Gives the name of the back end from its dialect.
const char* to_string(Backend backend) noexcept {
    return detail::dialect_of(backend).name().data();
}

/// SQLite is always in the build. The server back ends are in the build when their CMake option is ON.
bool has_backend(Backend backend) noexcept {
    switch (backend) {
        case Backend::sqlite: return true;
#if defined(DC_DB_WITH_MYSQL)
        case Backend::mysql: return true;
#endif
#if defined(DC_DB_WITH_POSTGRESQL)
        case Backend::postgresql: return true;
#endif
#if defined(DC_DB_WITH_SQLSERVER)
        case Backend::sqlserver: return true;
#endif
#if defined(DC_DB_WITH_FIREBIRD)
        case Backend::firebird: return true;
#endif
        default: return false;
    }
}

/// Releases nothing: each back end releases its own handle.
Statement::~Statement() = default;

/// Binds each value at its position, from 1.
Result<void> Statement::bind_all(std::span<const Value> values) {
    for (usize i = 0; i < values.size(); ++i) {
        if (auto bound = bind(static_cast<int>(i) + 1, values[i]); !bound) {
            return bound;
        }
    }
    return {};
}

/// Releases nothing: each back end closes its own handle.
Connection::~Connection() = default;

/// Starts a normal transaction. Back ends with a snapshot mode replace this function.
Result<void> Connection::begin_read() {
    return begin();
}

/// Opens the back end that the configuration names.
Result<std::unique_ptr<Connection>> Connection::open(const Config& config) {
    switch (config.backend) {
        case Backend::sqlite: return detail::open_sqlite(config);
#if defined(DC_DB_WITH_MYSQL)
        case Backend::mysql: return detail::open_mysql(config);
#endif
#if defined(DC_DB_WITH_POSTGRESQL)
        case Backend::postgresql: return detail::open_postgresql(config);
#endif
#if defined(DC_DB_WITH_SQLSERVER)
        case Backend::sqlserver: return detail::open_sqlserver(config);
#endif
#if defined(DC_DB_WITH_FIREBIRD)
        case Backend::firebird: return detail::open_firebird(config);
#endif
        default: break;
    }
    return Error{ErrorCode::unsupported,
                 std::string("This build does not have the ") + to_string(config.backend) + " back end."};
}

/// Prepares, binds and steps to the end, then gives changes().
Result<s64> Connection::run(std::string_view sql, std::initializer_list<Value> values) {
    auto statement = prepare(sql);
    if (!statement) {
        return statement.error();
    }
    Statement& s = *statement.value();
    if (auto bound = s.bind_all(std::span<const Value>(values.begin(), values.size())); !bound) {
        return bound.error();
    }
    for (;;) {
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        if (!row.value()) {
            break;
        }
    }
    return changes();
}

/// Prepares, binds and copies each row into Rows.
Result<Rows> Connection::query(std::string_view sql, std::initializer_list<Value> values) {
    auto statement = prepare(sql);
    if (!statement) {
        return statement.error();
    }
    Statement& s = *statement.value();
    if (auto bound = s.bind_all(std::span<const Value>(values.begin(), values.size())); !bound) {
        return bound.error();
    }
    // The columns are read after the first step: some drivers know them only after the statement has run.
    Rows rows;
    for (;;) {
        auto row = s.step();
        if (!row) {
            return row.error();
        }
        const int count = s.column_count();
        if (rows.columns.empty()) {
            for (int c = 0; c < count; ++c) {
                rows.columns.push_back(s.column_name(c));
            }
        }
        if (!row.value()) {
            break;
        }
        std::vector<Value> values_of_row;
        values_of_row.reserve(static_cast<usize>(count));
        for (int c = 0; c < count; ++c) {
            values_of_row.push_back(s.column(c));
        }
        rows.rows.push_back(std::move(values_of_row));
    }
    return rows;
}

/// Starts the transaction, and keeps the connection only when the start succeeded.
Result<Transaction> Transaction::begin(Connection& connection) {
    if (auto started = connection.begin(); !started) {
        return started.error();
    }
    return Transaction(connection);
}

/// Starts a read-only snapshot transaction, and gives the guard that ends it.
Result<Transaction> Transaction::begin_read(Connection& connection) {
    if (auto started = connection.begin_read(); !started) {
        return started.error();
    }
    return Transaction(connection);
}

/// Keeps the connection, which has an open transaction.
Transaction::Transaction(Connection& connection) noexcept : connection_(&connection) {}

/// Takes the connection from the source.
Transaction::Transaction(Transaction&& other) noexcept : connection_(std::exchange(other.connection_, nullptr)) {}

/// Rolls back when commit() or rollback() was not called. A failure here cannot be reported.
Transaction::~Transaction() {
    if (connection_ != nullptr) {
        (void)connection_->rollback();
    }
}

/// Commits, and then the destructor does nothing.
Result<void> Transaction::commit() {
    if (connection_ == nullptr) {
        return Error{ErrorCode::invalid_argument, "The transaction has already ended."};
    }
    auto result = connection_->commit();
    if (result) {
        connection_ = nullptr;
    }
    return result;
}

/// Rolls back, and then the destructor does nothing.
Result<void> Transaction::rollback() {
    if (connection_ == nullptr) {
        return Error{ErrorCode::invalid_argument, "The transaction has already ended."};
    }
    auto result = connection_->rollback();
    connection_ = nullptr;
    return result;
}

/// Starts a transaction when the connection has none.
Result<Batch> Batch::begin(Connection& connection) {
    if (connection.in_transaction()) {
        return Batch(std::nullopt);
    }
    auto transaction = Transaction::begin(connection);
    if (!transaction) {
        return transaction.error();
    }
    return Batch(std::move(transaction).value());
}

/// Commits the transaction that this Batch started.
Result<void> Batch::commit() {
    if (transaction_) {
        return transaction_->commit();
    }
    return {};
}

/// Runs a statement that must change one row.
Result<void> run_one(Connection& connection, std::string_view sql, std::initializer_list<Value> values,
                     const char* not_found) {
    auto changed = connection.run(sql, values);
    if (!changed) {
        return changed.error();
    }
    if (changed.value() == 0) {
        return Error{ErrorCode::not_found, not_found};
    }
    return {};
}

/// Reads the row with the lock of the dialect. An UPDATE that keeps the value also locks the row, but Firebird then
/// refuses the program that waited.
Result<void> lock_row(Connection& connection, std::string_view table, s64 id, const char* not_found) {
    auto rows = connection.query(detail::dialect_of(connection.backend()).lock_row_sql(table), {id});
    if (!rows) {
        return rows.error();
    }
    return rows.value().rows.empty() ? Result<void>(Error{ErrorCode::not_found, not_found}) : Result<void>{};
}

}  // namespace dc::db
