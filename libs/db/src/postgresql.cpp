// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The PostgreSQL back end, through libpq.

#include <libpq-fe.h>

#include <atomic>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"

namespace dc::db::detail {

namespace {

// Type OIDs from the pg_type catalogue. They are fixed for the built-in types.
constexpr Oid oid_bool = 16;
constexpr Oid oid_bytea = 17;
constexpr Oid oid_int8 = 20;
constexpr Oid oid_int2 = 21;
constexpr Oid oid_int4 = 23;
constexpr Oid oid_oid = 26;
constexpr Oid oid_float4 = 700;
constexpr Oid oid_float8 = 701;
constexpr Oid oid_numeric = 1700;

/// Frees a PGresult when it goes out of scope.
struct ResultDeleter {
    /// Calls PQclear().
    void operator()(PGresult* r) const noexcept { PQclear(r); }
};

/// A PGresult that frees itself.
using ResultPtr = std::unique_ptr<PGresult, ResultDeleter>;

/// Converts a SQLSTATE code to an error code.
ErrorCode error_code_of(const char* sqlstate) noexcept {
    if (sqlstate == nullptr || std::strlen(sqlstate) != 5) {
        return ErrorCode::internal;
    }
    const std::string_view s(sqlstate, 5);
    if (s.starts_with("23") || s == "40001" || s == "40P01" || s == "55P03") {
        return ErrorCode::conflict;  // Constraint, serialization failure, deadlock, lock timeout.
    }
    if (s.starts_with("42") || s.starts_with("22") || s.starts_with("0A")) {
        return ErrorCode::invalid_argument;  // Syntax, unknown name, bad value, not supported.
    }
    if (s.starts_with("08") || s.starts_with("28") || s.starts_with("53") || s.starts_with("57")) {
        return ErrorCode::io;  // Connection, authorisation, resources, operator intervention.
    }
    if (s == "3D000") {
        return ErrorCode::not_found;  // The database does not exist.
    }
    return ErrorCode::internal;
}

/// Makes an Error from a failed result, or from the connection when there is no result.
Error error_of(PGconn* conn, const PGresult* result, std::string_view what) {
    const char* sqlstate = result != nullptr ? PQresultErrorField(result, PG_DIAG_SQLSTATE) : nullptr;
    std::string message(what);
    message += ": ";
    const char* text = result != nullptr ? PQresultErrorMessage(result) : PQerrorMessage(conn);
    message += text != nullptr && text[0] != '\0' ? text : PQerrorMessage(conn);
    while (!message.empty() && (message.back() == '\n' || message.back() == ' ')) {
        message.pop_back();
    }
    return Error{error_code_of(sqlstate), std::move(message)};
}

/// Tells if the status of a result is a success.
bool succeeded(const PGresult* r) noexcept {
    const auto status = PQresultStatus(r);
    return status == PGRES_COMMAND_OK || status == PGRES_TUPLES_OK || status == PGRES_EMPTY_QUERY;
}

/// Gives a name that is unique in the process, for a prepared statement.
std::string next_statement_name() {
    static std::atomic<std::uint64_t> counter{0};
    return "dc_s" + std::to_string(++counter);
}

/// Reads a text value of a column as the Value of its type.
Value value_of(const PGresult* r, int row, int column) {
    if (PQgetisnull(r, row, column) != 0) {
        return nullptr;
    }
    const char* text = PQgetvalue(r, row, column);
    const auto length = static_cast<std::size_t>(PQgetlength(r, row, column));
    switch (PQftype(r, column)) {
        case oid_int2:
        case oid_int4:
        case oid_int8:
        case oid_oid: return parse_int(std::string_view(text, length));
        case oid_bool: return std::int64_t{text[0] == 't' ? 1 : 0};
        case oid_float4:
        case oid_float8:
        case oid_numeric: return parse_double(std::string_view(text, length));
        case oid_bytea: {
            std::size_t size = 0;
            unsigned char* bytes = PQunescapeBytea(reinterpret_cast<const unsigned char*>(text), &size);
            Blob blob(size);
            if (bytes != nullptr && size > 0) {
                std::memcpy(blob.data(), bytes, size);
            }
            PQfreemem(bytes);
            return blob;
        }
        default: return std::string(text, length);
    }
}

class PgConnection;

/// A prepared PostgreSQL statement. The server keeps the plan with a unique name.
class PgStatement final : public BufferedStatement {
public:
    /// Keeps the connection, the name and the number of parameters, and reads the column names.
    PgStatement(PgConnection& owner, PGconn* conn, std::string name, int params, const PGresult* description);

    /// Removes the prepared statement from the server.
    ~PgStatement() override;

    PgStatement(const PgStatement&) = delete;
    PgStatement& operator=(const PgStatement&) = delete;

    /// Keeps the value for the next run.
    Result<void> bind(int index, const Value& value) override {
        if (index < 1 || index > static_cast<int>(values_.size())) {
            return Error{ErrorCode::invalid_argument,
                         "The parameter index " + std::to_string(index) + " is out of range."};
        }
        values_[static_cast<std::size_t>(index - 1)] = value;
        return {};
    }

    /// Runs the statement on the first call, then gives the rows one by one.
    Result<bool> step() override;

    /// Discards the result and the bound values.
    Result<void> reset() override {
        result_.reset();
        row_index_ = -1;
        clear_row();
        for (auto& v : values_) {
            v = nullptr;
        }
        return {};
    }

private:
    PgConnection& owner_;
    PGconn* conn_;
    std::string name_;
    std::vector<Value> values_;
    ResultPtr result_;
    int row_index_{-1};
};

/// A connection to a PostgreSQL server.
class PgConnection final : public Connection {
public:
    /// Takes the connection handle.
    explicit PgConnection(PGconn* conn) noexcept : conn_(conn) {}

    /// Closes the connection.
    ~PgConnection() override { PQfinish(conn_); }

    PgConnection(const PgConnection&) = delete;
    PgConnection& operator=(const PgConnection&) = delete;

    /// Gives Backend::postgresql.
    Backend backend() const noexcept override { return Backend::postgresql; }

    /// Runs the script with PQexec(), which accepts more than one statement.
    Result<void> execute(std::string_view sql) override {
        const ResultPtr r(PQexec(conn_, std::string(sql).c_str()));
        if (!succeeded(r.get())) {
            return error_of(conn_, r.get(), "The SQL script failed");
        }
        record(r.get());
        return {};
    }

    /// Numbers the parameters, prepares the statement on the server and reads its description.
    Result<std::unique_ptr<Statement>> prepare(std::string_view sql) override {
        int params = 0;
        const std::string text = numbered_parameters(sql, params);
        std::string name = next_statement_name();
        const ResultPtr prepared(PQprepare(conn_, name.c_str(), text.c_str(), 0, nullptr));
        if (!succeeded(prepared.get())) {
            return error_of(conn_, prepared.get(), "Cannot prepare the statement");
        }
        const ResultPtr description(PQdescribePrepared(conn_, name.c_str()));
        if (!succeeded(description.get())) {
            return error_of(conn_, description.get(), "Cannot describe the statement");
        }
        return std::unique_ptr<Statement>(
            std::make_unique<PgStatement>(*this, conn_, std::move(name), params, description.get()));
    }

    /// Calls the temporary function that wraps lastval(). It gives 0 when no sequence was used yet.
    std::int64_t last_insert_id() const override {
        const ResultPtr r(PQexec(conn_, "SELECT pg_temp.dc_lastval()"));
        if (PQresultStatus(r.get()) != PGRES_TUPLES_OK || PQntuples(r.get()) != 1) {
            return 0;
        }
        return parse_int(PQgetvalue(r.get(), 0, 0));
    }

    /// Gives the row count of the last command.
    std::int64_t changes() const override { return changes_; }

    /// Asks libpq for the transaction status of the connection.
    bool in_transaction() const override {
        const auto status = PQtransactionStatus(conn_);
        return status == PQTRANS_INTRANS || status == PQTRANS_INERROR || status == PQTRANS_ACTIVE;
    }

    /// Runs BEGIN. Fails when a transaction is open.
    Result<void> begin() override {
        if (in_transaction()) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        return execute("BEGIN");
    }

    /// Starts a REPEATABLE READ, READ ONLY transaction: all its reads see one snapshot.
    Result<void> begin_read() override {
        if (in_transaction()) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        return execute("BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY");
    }

    /// Runs COMMIT. After an error in the transaction, PostgreSQL rolls back and reports ROLLBACK.
    Result<void> commit() override {
        const bool failed = PQtransactionStatus(conn_) == PQTRANS_INERROR;
        if (auto r = execute("COMMIT"); !r) {
            return r;
        }
        if (failed) {
            return Error{ErrorCode::conflict, "The transaction had an error and was rolled back."};
        }
        return {};
    }

    /// Runs ROLLBACK.
    Result<void> rollback() override { return execute("ROLLBACK"); }

    /// Keeps the row count of a command result.
    void record(const PGresult* r) noexcept {
        const char* tuples = PQcmdTuples(const_cast<PGresult*>(r));
        if (tuples != nullptr && tuples[0] != '\0') {
            changes_ = parse_int(tuples);
        }
    }

private:
    PGconn* conn_;
    std::int64_t changes_{0};
};

/// Keeps the description of the statement.
PgStatement::PgStatement(PgConnection& owner, PGconn* conn, std::string name, int params, const PGresult* description)
    : owner_(owner), conn_(conn), name_(std::move(name)), values_(static_cast<std::size_t>(params)) {
    std::vector<std::string> names;
    for (int c = 0; c < PQnfields(description); ++c) {
        names.emplace_back(PQfname(description, c));
    }
    set_names(std::move(names));
}

/// Sends DEALLOCATE. A failure is ignored: the server frees the plan when the session ends.
PgStatement::~PgStatement() {
    const ResultPtr r(PQexec(conn_, ("DEALLOCATE " + name_).c_str()));
}

/// Sends the values as text, BLOBs as binary, and keeps the whole result.
Result<bool> PgStatement::step() {
    if (!result_) {
        std::vector<std::string> text(values_.size());
        std::vector<const char*> pointers(values_.size(), nullptr);
        std::vector<int> lengths(values_.size(), 0);
        std::vector<int> formats(values_.size(), 0);
        for (std::size_t i = 0; i < values_.size(); ++i) {
            const Value& v = values_[i];
            if (const auto* n = std::get_if<std::int64_t>(&v)) {
                text[i] = std::to_string(*n);
            } else if (const auto* d = std::get_if<double>(&v)) {
                text[i] = format_double(*d);
            } else if (const auto* s = std::get_if<std::string>(&v)) {
                text[i] = *s;
            } else if (const auto* b = std::get_if<Blob>(&v)) {
                text[i].assign(reinterpret_cast<const char*>(b->data()), b->size());
                formats[i] = 1;
            } else {
                continue;  // NULL: the pointer stays nullptr.
            }
            pointers[i] = text[i].data();
            lengths[i] = static_cast<int>(text[i].size());
        }
        result_.reset(PQexecPrepared(conn_, name_.c_str(), static_cast<int>(values_.size()), pointers.data(),
                                     lengths.data(), formats.data(), 0));
        if (!succeeded(result_.get())) {
            Error error = error_of(conn_, result_.get(), "The statement failed");
            result_.reset();
            return error;
        }
        owner_.record(result_.get());
        row_index_ = -1;
    }
    ++row_index_;
    if (row_index_ >= PQntuples(result_.get())) {
        clear_row();
        return false;
    }
    std::vector<Value> row;
    const int columns = PQnfields(result_.get());
    row.reserve(static_cast<std::size_t>(columns));
    for (int c = 0; c < columns; ++c) {
        row.push_back(value_of(result_.get(), row_index_, c));
    }
    set_row(std::move(row));
    return true;
}

/// Ignores notices, so that libpq does not print them to stderr.
void ignore_notice(void* /*arg*/, const char* /*message*/) {}

}  // namespace

/// Connects with keyword parameters, then sets UTF-8, the lock timeout and the lastval() wrapper.
Result<std::unique_ptr<Connection>> open_postgresql(const Config& config) {
    const std::string port = config.port != 0 ? std::to_string(config.port) : std::string("5432");
    const std::string timeout = std::to_string(config.connect_timeout.count());
    const char* keys[] = {
        "host", "port", "dbname", "user", "password", "connect_timeout", "client_encoding", "application_name",
        nullptr};
    const char* values[] = {config.host.c_str(),
                            port.c_str(),
                            config.database.c_str(),
                            config.user.c_str(),
                            config.password.c_str(),
                            timeout.c_str(),
                            "UTF8",
                            "DeckCast",
                            nullptr};
    PGconn* conn = PQconnectdbParams(keys, values, 0);
    if (conn == nullptr || PQstatus(conn) != CONNECTION_OK) {
        Error error{ErrorCode::io, std::string("Cannot connect to PostgreSQL: ") +
                                       (conn != nullptr ? PQerrorMessage(conn) : "out of memory")};
        if (conn != nullptr && error.message.find("does not exist") != std::string::npos) {
            error.code = ErrorCode::not_found;
        }
        PQfinish(conn);
        while (!error.message.empty() && error.message.back() == '\n') {
            error.message.pop_back();
        }
        return error;
    }
    PQsetNoticeProcessor(conn, ignore_notice, nullptr);
    auto connection = std::make_unique<PgConnection>(conn);
    const std::string setup = "SET lock_timeout = " + std::to_string(config.busy_timeout.count()) +
                              ";"
                              // lastval() fails when no sequence was used, and a failure ends the transaction. The
                              // function catches the failure in its own sub-transaction.
                              "CREATE OR REPLACE FUNCTION pg_temp.dc_lastval() RETURNS bigint LANGUAGE plpgsql AS "
                              "$$ BEGIN RETURN lastval(); EXCEPTION WHEN OTHERS THEN RETURN 0; END $$;";
    if (auto ok = connection->execute(setup); !ok) {
        return ok.error();
    }
    return std::unique_ptr<Connection>(std::move(connection));
}

}  // namespace dc::db::detail
