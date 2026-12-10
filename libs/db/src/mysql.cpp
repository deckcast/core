// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The MySQL and MariaDB back end, through MariaDB Connector/C.

#include <mysql.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"

namespace dc::db::detail {

namespace {

/// The character set number of binary data in MYSQL_FIELD::charsetnr.
constexpr unsigned int binary_charset = 63;

/// Converts a MySQL or MariaDB error number to an error code.
ErrorCode error_code_of(unsigned int number) noexcept {
    switch (number) {
        case 1022:                                      // Duplicate key on write.
        case 1048:                                      // Column cannot be NULL.
        case 1062:                                      // Duplicate entry.
        case 1169:                                      // Unique constraint.
        case 1205:                                      // Lock wait timeout.
        case 1213:                                      // Deadlock.
        case 1216:                                      // Foreign key: no parent row (old number).
        case 1217:                                      // Foreign key: row is a parent (old number).
        case 1451:                                      // Foreign key: row is a parent.
        case 1452:                                      // Foreign key: no parent row.
        case 3819:                                      // MySQL: CHECK constraint failed.
        case 4025: return ErrorCode::conflict;          // MariaDB: CHECK constraint failed.
        case 1049: return ErrorCode::not_found;         // Unknown database.
        case 1044:                                      // Access denied to the database.
        case 1045:                                      // Access denied for the user.
        case 2002:                                      // Cannot connect through the socket.
        case 2003:                                      // Cannot connect to the server.
        case 2005:                                      // Unknown host.
        case 2006:                                      // Server has gone away.
        case 2013: return ErrorCode::io;                // Lost connection.
        case 1054:                                      // Unknown column.
        case 1064:                                      // Syntax error.
        case 1146:                                      // Table does not exist.
        case 1406:                                      // Data too long.
        case 2031:                                      // No data for a parameter.
        case 2034: return ErrorCode::invalid_argument;  // Invalid parameter number.
        default: return ErrorCode::internal;
    }
}

/// Makes an Error from the last failure of the connection.
Error error_of(MYSQL* db, std::string_view what) {
    return Error{error_code_of(mysql_errno(db)), std::string(what) + ": " + mysql_error(db)};
}

/// Makes an Error from the last failure of a statement.
Error error_of(MYSQL_STMT* stmt, std::string_view what) {
    return Error{error_code_of(mysql_stmt_errno(stmt)), std::string(what) + ": " + mysql_stmt_error(stmt)};
}

/// Calls mysql_library_init() one time, because it is not thread-safe.
void init_library() {
    static std::once_flag once;
    std::call_once(once, [] { mysql_library_init(0, nullptr, nullptr); });
}

class MyConnection;

/// A prepared MySQL statement.
class MyStatement final : public BufferedStatement {
public:
    /// Takes the statement handle and reads the column names from its metadata.
    MyStatement(MyConnection& owner, MYSQL_STMT* stmt);

    /// Closes the statement.
    ~MyStatement() override { mysql_stmt_close(stmt_); }

    MyStatement(const MyStatement&) = delete;
    MyStatement& operator=(const MyStatement&) = delete;

    /// Keeps the value for the next run.
    Result<void> bind(int index, const Value& value) override {
        if (index < 1 || index > static_cast<int>(values_.size())) {
            return Error{ErrorCode::invalid_argument,
                         "The parameter index " + std::to_string(index) + " is out of range."};
        }
        values_[static_cast<std::size_t>(index - 1)] = value;
        return {};
    }

    /// Runs the statement on the first call, then fetches the rows one by one.
    Result<bool> step() override;

    /// Frees the result and removes the bound values.
    Result<void> reset() override {
        if (executed_) {
            mysql_stmt_free_result(stmt_);
            mysql_stmt_reset(stmt_);
        }
        executed_ = false;
        clear_row();
        for (auto& v : values_) {
            v = nullptr;
        }
        return {};
    }

private:
    /// Binds the values and runs the statement.
    Result<void> execute();

    /// Reads one column of the fetched row with the right buffer type.
    Value fetch_column(unsigned int column);

    MyConnection& owner_;
    MYSQL_STMT* stmt_;
    std::vector<Value> values_;
    std::vector<MYSQL_FIELD> fields_;
    std::vector<unsigned long> lengths_;
    std::vector<my_bool> nulls_;
    std::vector<MYSQL_BIND> results_;
    bool executed_{false};
};

/// A connection to a MySQL or MariaDB server.
class MyConnection final : public Connection {
public:
    /// Takes the connection handle.
    explicit MyConnection(MYSQL* db) noexcept : db_(db) {}

    /// Closes the connection.
    ~MyConnection() override { mysql_close(db_); }

    MyConnection(const MyConnection&) = delete;
    MyConnection& operator=(const MyConnection&) = delete;

    /// Gives Backend::mysql.
    Backend backend() const noexcept override { return Backend::mysql; }

    /// Runs the script and reads every result, so that an error in a later statement is reported.
    Result<void> execute(std::string_view sql) override {
        if (mysql_real_query(db_, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
            return error_of(db_, "The SQL script failed");
        }
        for (;;) {
            MYSQL_RES* result = mysql_store_result(db_);
            if (result != nullptr) {
                mysql_free_result(result);
            } else if (mysql_field_count(db_) == 0) {
                record(static_cast<std::int64_t>(mysql_affected_rows(db_)), mysql_insert_id(db_));
            }
            const int next = mysql_next_result(db_);
            if (next > 0) {
                return error_of(db_, "The SQL script failed");
            }
            if (next < 0) {
                return {};
            }
        }
    }

    /// Prepares one statement on the server.
    Result<std::unique_ptr<Statement>> prepare(std::string_view sql) override {
        MYSQL_STMT* stmt = mysql_stmt_init(db_);
        if (stmt == nullptr) {
            return error_of(db_, "Cannot make a statement");
        }
        if (mysql_stmt_prepare(stmt, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
            Error error = error_of(stmt, "Cannot prepare the statement");
            mysql_stmt_close(stmt);
            return error;
        }
        return std::unique_ptr<Statement>(std::make_unique<MyStatement>(*this, stmt));
    }

    /// Gives the AUTO_INCREMENT value of the last insert.
    std::int64_t last_insert_id() const override { return last_insert_id_; }

    /// Gives the rows that the last statement matched. The connection uses CLIENT_FOUND_ROWS, so an
    /// UPDATE that writes the same values counts the row, as in the other back ends.
    std::int64_t changes() const override { return changes_; }

    /// Reads the server status flag of the connection.
    bool in_transaction() const override {
        unsigned int status = 0;
        mariadb_get_infov(db_, MARIADB_CONNECTION_SERVER_STATUS, &status);
        return (status & SERVER_STATUS_IN_TRANS) != 0;
    }

    /// Runs START TRANSACTION. Fails when a transaction is open, because MySQL would commit it.
    Result<void> begin() override {
        if (in_transaction()) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        return execute("START TRANSACTION");
    }

    /// Starts a read-only transaction with a consistent snapshot (InnoDB).
    Result<void> begin_read() override {
        if (in_transaction()) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        if (auto level = execute("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"); !level) {
            return level;
        }
        return execute("START TRANSACTION WITH CONSISTENT SNAPSHOT, READ ONLY");
    }

    /// Runs COMMIT.
    Result<void> commit() override { return execute("COMMIT"); }

    /// Runs ROLLBACK.
    Result<void> rollback() override { return execute("ROLLBACK"); }

    /// Keeps the counts of the last statement.
    void record(std::int64_t changes, my_ulonglong insert_id) noexcept {
        if (changes >= 0) {
            changes_ = changes;
        }
        if (insert_id != 0) {
            last_insert_id_ = static_cast<std::int64_t>(insert_id);
        }
    }

private:
    MYSQL* db_;
    std::int64_t changes_{0};
    std::int64_t last_insert_id_{0};
};

/// Keeps the statement and the result metadata.
MyStatement::MyStatement(MyConnection& owner, MYSQL_STMT* stmt)
    : owner_(owner), stmt_(stmt), values_(mysql_stmt_param_count(stmt)) {
    std::vector<std::string> names;
    if (MYSQL_RES* meta = mysql_stmt_result_metadata(stmt); meta != nullptr) {
        const unsigned int count = mysql_num_fields(meta);
        const MYSQL_FIELD* fields = mysql_fetch_fields(meta);
        for (unsigned int c = 0; c < count; ++c) {
            fields_.push_back(fields[c]);
            names.emplace_back(fields[c].name);
        }
        mysql_free_result(meta);
    }
    set_names(std::move(names));
    lengths_.resize(fields_.size());
    nulls_.resize(fields_.size());
    results_.resize(fields_.size());
}

/// Makes a MYSQL_BIND for each value and runs the statement. A result set is stored on the client.
Result<void> MyStatement::execute() {
    std::vector<MYSQL_BIND> binds(values_.size());
    std::vector<my_bool> null_flags(values_.size(), 1);
    std::vector<unsigned long> lengths(values_.size(), 0);
    for (std::size_t i = 0; i < values_.size(); ++i) {
        MYSQL_BIND& b = binds[i];
        std::memset(&b, 0, sizeof b);
        Value& v = values_[i];
        if (auto* n = std::get_if<std::int64_t>(&v)) {
            b.buffer_type = MYSQL_TYPE_LONGLONG;
            b.buffer = n;
        } else if (auto* d = std::get_if<double>(&v)) {
            b.buffer_type = MYSQL_TYPE_DOUBLE;
            b.buffer = d;
        } else if (auto* s = std::get_if<std::string>(&v)) {
            b.buffer_type = MYSQL_TYPE_STRING;
            b.buffer = s->data();
            lengths[i] = static_cast<unsigned long>(s->size());
            b.buffer_length = lengths[i];
            b.length = &lengths[i];
        } else if (auto* blob = std::get_if<Blob>(&v)) {
            b.buffer_type = MYSQL_TYPE_BLOB;
            b.buffer = blob->data();
            lengths[i] = static_cast<unsigned long>(blob->size());
            b.buffer_length = lengths[i];
            b.length = &lengths[i];
        } else {
            b.buffer_type = MYSQL_TYPE_NULL;
            b.is_null = &null_flags[i];
        }
    }
    if (!binds.empty() && mysql_stmt_bind_param(stmt_, binds.data()) != 0) {
        return error_of(stmt_, "Cannot bind the parameters");
    }
    if (mysql_stmt_execute(stmt_) != 0) {
        return error_of(stmt_, "The statement failed");
    }
    executed_ = true;
    if (fields_.empty()) {
        owner_.record(static_cast<std::int64_t>(mysql_stmt_affected_rows(stmt_)), mysql_stmt_insert_id(stmt_));
        return {};
    }
    if (mysql_stmt_store_result(stmt_) != 0) {
        return error_of(stmt_, "Cannot read the result");
    }
    // Bind no buffers: each fetch gives the lengths, and fetch_column() reads each value.
    for (std::size_t c = 0; c < fields_.size(); ++c) {
        std::memset(&results_[c], 0, sizeof(MYSQL_BIND));
        results_[c].buffer_type = MYSQL_TYPE_STRING;
        results_[c].length = &lengths_[c];
        results_[c].is_null = &nulls_[c];
    }
    if (mysql_stmt_bind_result(stmt_, results_.data()) != 0) {
        return error_of(stmt_, "Cannot bind the result");
    }
    return {};
}

/// Reads integers as 64-bit integers, floating and decimal types as doubles, binary data as BLOBs and
/// the other types as text.
Value MyStatement::fetch_column(unsigned int column) {
    if (nulls_[column] != 0) {
        return nullptr;
    }
    const MYSQL_FIELD& field = fields_[column];
    MYSQL_BIND b;
    std::memset(&b, 0, sizeof b);
    switch (field.type) {
        case MYSQL_TYPE_TINY:
        case MYSQL_TYPE_SHORT:
        case MYSQL_TYPE_INT24:
        case MYSQL_TYPE_LONG:
        case MYSQL_TYPE_LONGLONG:
        case MYSQL_TYPE_YEAR: {
            long long n = 0;
            b.buffer_type = MYSQL_TYPE_LONGLONG;
            b.buffer = &n;
            b.is_unsigned = (field.flags & UNSIGNED_FLAG) != 0;
            mysql_stmt_fetch_column(stmt_, &b, column, 0);
            return static_cast<std::int64_t>(n);
        }
        case MYSQL_TYPE_FLOAT:
        case MYSQL_TYPE_DOUBLE: {
            double d = 0.0;
            b.buffer_type = MYSQL_TYPE_DOUBLE;
            b.buffer = &d;
            mysql_stmt_fetch_column(stmt_, &b, column, 0);
            return d;
        }
        default: break;
    }
    std::string bytes(lengths_[column], '\0');
    if (!bytes.empty()) {
        unsigned long length = 0;
        b.buffer_type = MYSQL_TYPE_STRING;
        b.buffer = bytes.data();
        b.buffer_length = static_cast<unsigned long>(bytes.size());
        b.length = &length;
        mysql_stmt_fetch_column(stmt_, &b, column, 0);
    }
    if (field.type == MYSQL_TYPE_DECIMAL || field.type == MYSQL_TYPE_NEWDECIMAL) {
        return parse_double(bytes);
    }
    const bool binary =
        field.charsetnr == binary_charset &&
        (field.type == MYSQL_TYPE_BLOB || field.type == MYSQL_TYPE_TINY_BLOB || field.type == MYSQL_TYPE_MEDIUM_BLOB ||
         field.type == MYSQL_TYPE_LONG_BLOB || field.type == MYSQL_TYPE_STRING || field.type == MYSQL_TYPE_VAR_STRING);
    if (binary) {
        Blob blob(bytes.size());
        if (!bytes.empty()) {
            std::memcpy(blob.data(), bytes.data(), bytes.size());
        }
        return blob;
    }
    return bytes;
}

/// Runs the statement on the first call, and fetches the next row of the stored result.
Result<bool> MyStatement::step() {
    if (!executed_) {
        if (auto ran = execute(); !ran) {
            return ran.error();
        }
    }
    if (fields_.empty()) {
        return false;
    }
    const int rc = mysql_stmt_fetch(stmt_);
    if (rc == MYSQL_NO_DATA) {
        clear_row();
        return false;
    }
    if (rc != 0 && rc != MYSQL_DATA_TRUNCATED) {
        return error_of(stmt_, "Cannot read the row");
    }
    std::vector<Value> row;
    row.reserve(fields_.size());
    for (unsigned int c = 0; c < fields_.size(); ++c) {
        row.push_back(fetch_column(c));
    }
    set_row(std::move(row));
    return true;
}

}  // namespace

/// Connects with utf8mb4, more statements in one query and found rows, then sets ANSI SQL mode and the
/// lock timeout.
Result<std::unique_ptr<Connection>> open_mysql(const Config& config) {
    init_library();
    MYSQL* db = mysql_init(nullptr);
    if (db == nullptr) {
        return Error{ErrorCode::internal, "mysql_init() failed."};
    }
    const unsigned int timeout = static_cast<unsigned int>(config.connect_timeout.count());
    mysql_options(db, MYSQL_SET_CHARSET_NAME, "utf8mb4");
    mysql_options(db, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
    const unsigned long flags = CLIENT_MULTI_STATEMENTS | CLIENT_MULTI_RESULTS | CLIENT_FOUND_ROWS;
    if (mysql_real_connect(db, config.host.c_str(), config.user.c_str(), config.password.c_str(),
                           config.database.c_str(), config.port, nullptr, flags) == nullptr) {
        Error error = error_of(db, "Cannot connect to MySQL");
        mysql_close(db);
        return error;
    }
    auto connection = std::make_unique<MyConnection>(db);
    // ANSI_QUOTES: double quotes are names, as in standard SQL. NO_BACKSLASH_ESCAPES: a backslash in a
    // text is a backslash. The lock timeout is in whole seconds, at least 1.
    const auto seconds = std::max<std::int64_t>(1, (config.busy_timeout.count() + 999) / 1000);
    const std::string setup =
        "SET SESSION sql_mode = 'ANSI_QUOTES,PIPES_AS_CONCAT,NO_BACKSLASH_ESCAPES,STRICT_ALL_TABLES,"
        "NO_ZERO_DATE,NO_ENGINE_SUBSTITUTION'; SET SESSION innodb_lock_wait_timeout = " +
        std::to_string(seconds);
    if (auto ok = connection->execute(setup); !ok) {
        return ok.error();
    }
    return std::unique_ptr<Connection>(std::move(connection));
}

}  // namespace dc::db::detail
