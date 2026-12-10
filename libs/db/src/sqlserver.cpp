// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The SQL Server back end, through ODBC. Text goes to and from the driver as UTF-16, so that all
// Unicode text works with every client code page.

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <sql.h>
#include <sqlext.h>

#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"

namespace dc::db::detail {

namespace {

static_assert(sizeof(SQLWCHAR) == sizeof(char16_t), "ODBC must use 16-bit wide characters.");

/// Tells if an ODBC return code is a success.
bool ok(SQLRETURN rc) noexcept {
    return rc == SQL_SUCCESS || rc == SQL_SUCCESS_WITH_INFO;
}

/// Gives a pointer to UTF-16 text in the form that the ODBC functions take.
SQLWCHAR* wide(std::u16string& text) noexcept {
    return reinterpret_cast<SQLWCHAR*>(text.data());
}

/// Converts the SQLSTATE and native error of a diagnostic record to an error code.
ErrorCode error_code_of(const std::string& sqlstate, SQLINTEGER native) noexcept {
    if (native == 1222 || native == 1205) {
        return ErrorCode::conflict;  // Lock timeout, deadlock.
    }
    if (sqlstate.starts_with("23") || sqlstate == "40001" || sqlstate == "HYT00") {
        return ErrorCode::conflict;
    }
    if (native == 4060 || native == 911) {
        return ErrorCode::not_found;  // The database does not exist.
    }
    if (sqlstate.starts_with("08") || sqlstate.starts_with("28") || sqlstate == "HYT01") {
        return ErrorCode::io;
    }
    if (sqlstate.starts_with("42") || sqlstate.starts_with("22") || sqlstate == "07002" || sqlstate == "07009") {
        return ErrorCode::invalid_argument;
    }
    return ErrorCode::internal;
}

/// Reads the diagnostic records of a handle and makes an Error. The first record gives the code.
Error error_of(SQLSMALLINT type, SQLHANDLE handle, std::string_view what) {
    std::string message(what);
    ErrorCode code = ErrorCode::internal;
    for (SQLSMALLINT record = 1; record <= 4; ++record) {
        SQLWCHAR state[6] = {};
        SQLINTEGER native = 0;
        SQLWCHAR text[1024] = {};
        SQLSMALLINT length = 0;
        if (!ok(SQLGetDiagRecW(type, handle, record, state, &native, text, 1024, &length))) {
            break;
        }
        const std::string sqlstate = utf16_to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(state), 5));
        if (record == 1) {
            code = error_code_of(sqlstate, native);
        }
        message += record == 1 ? ": " : " ";
        message += utf16_to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(text),
                                                     static_cast<std::size_t>(std::min<SQLSMALLINT>(length, 1023))));
    }
    return Error{code, std::move(message)};
}

/// Reads a whole text or binary column with SQLGetData, in parts when it is long.
template <class Unit>
bool read_parts(SQLHSTMT stmt, SQLUSMALLINT column, SQLSMALLINT c_type, std::basic_string<Unit>& out, bool& is_null) {
    out.clear();
    is_null = false;
    Unit buffer[2048];
    for (;;) {
        SQLLEN indicator = 0;
        const SQLRETURN rc = SQLGetData(stmt, column, c_type, buffer, sizeof buffer, &indicator);
        if (rc == SQL_NO_DATA) {
            return true;
        }
        if (!ok(rc)) {
            return false;
        }
        if (indicator == SQL_NULL_DATA) {
            is_null = true;
            return true;
        }
        // For text the driver ends each part with a null character, which is not data.
        const std::size_t room = sizeof buffer - (c_type == SQL_C_WCHAR ? sizeof(Unit) : 0);
        const std::size_t bytes = (indicator == SQL_NO_TOTAL || static_cast<std::size_t>(indicator) > room)
                                      ? room
                                      : static_cast<std::size_t>(indicator);
        out.append(buffer, bytes / sizeof(Unit));
        if (rc == SQL_SUCCESS) {
            return true;
        }
    }
}

class OdbcConnection;

/// A prepared SQL Server statement.
class OdbcStatement final : public BufferedStatement {
public:
    /// Takes the statement handle, and reads the parameter count and the columns.
    OdbcStatement(OdbcConnection& owner, SQLHSTMT stmt, std::string_view sql);

    /// Frees the statement handle.
    ~OdbcStatement() override { SQLFreeHandle(SQL_HANDLE_STMT, stmt_); }

    OdbcStatement(const OdbcStatement&) = delete;
    OdbcStatement& operator=(const OdbcStatement&) = delete;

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

    /// Closes the cursor and removes the bound values.
    Result<void> reset() override {
        SQLFreeStmt(stmt_, SQL_CLOSE);
        SQLFreeStmt(stmt_, SQL_RESET_PARAMS);
        executed_ = false;
        pending_.clear();
        clear_row();
        for (auto& v : values_) {
            v = nullptr;
        }
        return {};
    }

private:
    /// Binds the values and runs the statement.
    Result<void> execute();

    /// Reads the names and types of the result columns.
    void describe_columns();

    /// Fetches the next row into the current row. Gives false at the end.
    Result<bool> fetch();

    /// Gives the SQL type to bind a NULL to a parameter, from 0.
    SQLSMALLINT null_type(std::size_t index);

    OdbcConnection& owner_;
    SQLHSTMT stmt_;
    std::string sql_;
    std::vector<Value> values_;
    /// The SQL types for NULL values, when the statement has looked for them.
    std::vector<SQLSMALLINT> null_types_;
    std::vector<SQLSMALLINT> column_types_;
    bool executed_{false};
    /// The rows that step() has not given yet.
    std::deque<std::vector<Value>> pending_;
};

/// A connection to SQL Server through ODBC.
class OdbcConnection final : public Connection {
public:
    /// Takes the environment and connection handles.
    OdbcConnection(SQLHENV env, SQLHDBC dbc) noexcept : env_(env), dbc_(dbc) {}

    /// Disconnects and frees the handles.
    ~OdbcConnection() override {
        SQLDisconnect(dbc_);
        SQLFreeHandle(SQL_HANDLE_DBC, dbc_);
        SQLFreeHandle(SQL_HANDLE_ENV, env_);
    }

    OdbcConnection(const OdbcConnection&) = delete;
    OdbcConnection& operator=(const OdbcConnection&) = delete;

    /// Gives Backend::sqlserver.
    Backend backend() const noexcept override { return Backend::sqlserver; }

    /// Runs the batch with SQLExecDirectW and reads every result, so that an error in a later
    /// statement is reported.
    Result<void> execute(std::string_view sql) override {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        if (!ok(SQLAllocHandle(SQL_HANDLE_STMT, dbc_, &stmt))) {
            return error_of(SQL_HANDLE_DBC, dbc_, "Cannot make a statement");
        }
        std::u16string text = utf8_to_utf16(sql);
        SQLRETURN rc = SQLExecDirectW(stmt, wide(text), static_cast<SQLINTEGER>(text.size()));
        Result<void> result;
        while (rc != SQL_NO_DATA) {
            if (!ok(rc)) {
                result = error_of(SQL_HANDLE_STMT, stmt, "The SQL script failed");
                break;
            }
            SQLLEN rows = -1;
            if (ok(SQLRowCount(stmt, &rows)) && rows >= 0) {
                changes_ = rows;
            }
            rc = SQLMoreResults(stmt);
        }
        SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return result;
    }

    /// Prepares the statement with SQLPrepareW.
    Result<std::unique_ptr<Statement>> prepare(std::string_view sql) override {
        SQLHSTMT stmt = SQL_NULL_HSTMT;
        if (!ok(SQLAllocHandle(SQL_HANDLE_STMT, dbc_, &stmt))) {
            return error_of(SQL_HANDLE_DBC, dbc_, "Cannot make a statement");
        }
        std::u16string text = utf8_to_utf16(sql);
        if (!ok(SQLPrepareW(stmt, wide(text), static_cast<SQLINTEGER>(text.size())))) {
            Error error = error_of(SQL_HANDLE_STMT, stmt, "Cannot prepare the statement");
            SQLFreeHandle(SQL_HANDLE_STMT, stmt);
            return error;
        }
        return std::unique_ptr<Statement>(std::make_unique<OdbcStatement>(*this, stmt, sql));
    }

    /// Reads @@IDENTITY, the last identity value of the session. A separate batch cannot use
    /// SCOPE_IDENTITY(), because the scope of the insert has ended.
    std::int64_t last_insert_id() const override {
        auto* self = const_cast<OdbcConnection*>(this);
        auto statement = self->prepare("SELECT CAST(@@IDENTITY AS BIGINT)");
        if (!statement) {
            return 0;
        }
        auto row = statement.value()->step();
        return row && row.value() ? statement.value()->column_int(0) : 0;
    }

    /// Gives the row count of the last statement.
    std::int64_t changes() const override { return changes_; }

    /// Gives the transaction flag that begin(), commit() and rollback() keep.
    bool in_transaction() const override { return in_transaction_; }

    /// Runs BEGIN TRANSACTION. Fails when a transaction is open.
    Result<void> begin() override {
        if (in_transaction()) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        auto r = execute("BEGIN TRANSACTION");
        if (r) {
            in_transaction_ = true;
        }
        return r;
    }

    /// Starts a SNAPSHOT transaction when the database allows it, else a SERIALIZABLE one. The
    /// isolation level goes back to READ COMMITTED when the transaction ends.
    Result<void> begin_read() override {
        if (in_transaction()) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        auto state = query("SELECT snapshot_isolation_state FROM sys.databases WHERE name = DB_NAME()");
        if (!state) {
            return state.error();
        }
        const bool snapshot = !state.value().rows.empty() &&
                              std::holds_alternative<std::int64_t>(state.value().rows[0][0]) &&
                              std::get<std::int64_t>(state.value().rows[0][0]) == 1;
        if (auto level = execute(snapshot ? "SET TRANSACTION ISOLATION LEVEL SNAPSHOT"
                                          : "SET TRANSACTION ISOLATION LEVEL SERIALIZABLE");
            !level) {
            return level;
        }
        reset_isolation_ = true;
        auto started = begin();
        if (!started) {
            end_read();
        }
        return started;
    }

    /// Runs COMMIT. The flag ends in all cases: after a failed COMMIT, the transaction is not usable.
    Result<void> commit() override {
        in_transaction_ = false;
        auto r = execute("IF @@TRANCOUNT > 0 COMMIT TRANSACTION");
        end_read();
        return r;
    }

    /// Runs ROLLBACK when a transaction is open.
    Result<void> rollback() override {
        in_transaction_ = false;
        auto r = execute("IF @@TRANCOUNT > 0 ROLLBACK TRANSACTION");
        end_read();
        return r;
    }

    /// Sets the isolation level back to READ COMMITTED after a transaction of begin_read().
    void end_read() {
        if (reset_isolation_) {
            reset_isolation_ = false;
            (void)execute("SET TRANSACTION ISOLATION LEVEL READ COMMITTED");
        }
    }

    /// Keeps the row count of a statement.
    void record(SQLLEN rows) noexcept {
        if (rows >= 0) {
            changes_ = rows;
        }
    }

private:
    SQLHENV env_;
    SQLHDBC dbc_;
    std::int64_t changes_{0};
    bool in_transaction_{false};
    bool reset_isolation_{false};
};

/// Reads the number of parameters and the names and types of the columns.
OdbcStatement::OdbcStatement(OdbcConnection& owner, SQLHSTMT stmt, std::string_view sql)
    : owner_(owner), stmt_(stmt), sql_(sql) {
    SQLSMALLINT params = 0;
    if (ok(SQLNumParams(stmt, &params))) {
        values_.resize(static_cast<std::size_t>(params));
    }
    describe_columns();
}

/// Reads the names and SQL types of the result columns. Some drivers know them only after the
/// statement has run, for example for EXEC of a procedure.
void OdbcStatement::describe_columns() {
    SQLSMALLINT columns = 0;
    std::vector<std::string> names;
    column_types_.clear();
    if (ok(SQLNumResultCols(stmt_, &columns))) {
        for (SQLUSMALLINT c = 1; c <= static_cast<SQLUSMALLINT>(columns); ++c) {
            SQLWCHAR name[256] = {};
            SQLSMALLINT length = 0;
            SQLSMALLINT type = 0;
            SQLULEN size = 0;
            SQLSMALLINT digits = 0;
            SQLSMALLINT nullable = 0;
            SQLDescribeColW(stmt_, c, name, 256, &length, &type, &size, &digits, &nullable);
            names.push_back(
                utf16_to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(name),
                                                  static_cast<std::size_t>(std::min<SQLSMALLINT>(length, 255)))));
            column_types_.push_back(type);
        }
    }
    set_names(std::move(names));
}

/// Binds each value with the C and SQL types for its kind, and runs the statement.
Result<void> OdbcStatement::execute() {
    std::vector<std::u16string> texts(values_.size());
    std::vector<SQLLEN> indicators(values_.size(), 0);
    for (std::size_t i = 0; i < values_.size(); ++i) {
        const auto number = static_cast<SQLUSMALLINT>(i + 1);
        Value& v = values_[i];
        SQLRETURN rc = SQL_SUCCESS;
        if (auto* n = std::get_if<std::int64_t>(&v)) {
            rc = SQLBindParameter(stmt_, number, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0, n, 0, nullptr);
        } else if (auto* d = std::get_if<double>(&v)) {
            rc = SQLBindParameter(stmt_, number, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, d, 0, nullptr);
        } else if (auto* s = std::get_if<std::string>(&v)) {
            texts[i] = utf8_to_utf16(*s);
            indicators[i] = static_cast<SQLLEN>(texts[i].size() * sizeof(char16_t));
            const SQLULEN chars = texts[i].size();
            // Up to 4000 characters fit NVARCHAR(n). Longer text goes as NVARCHAR(MAX).
            rc = SQLBindParameter(stmt_, number, SQL_PARAM_INPUT, SQL_C_WCHAR,
                                  chars > 4000 ? SQL_WLONGVARCHAR : SQL_WVARCHAR, chars == 0 ? 1 : chars, 0,
                                  wide(texts[i]), indicators[i], &indicators[i]);
        } else if (auto* b = std::get_if<Blob>(&v)) {
            indicators[i] = static_cast<SQLLEN>(b->size());
            const SQLULEN size = b->size();
            rc = SQLBindParameter(stmt_, number, SQL_PARAM_INPUT, SQL_C_BINARY,
                                  size > 8000 ? SQL_LONGVARBINARY : SQL_VARBINARY, size == 0 ? 1 : size, 0, b->data(),
                                  indicators[i], &indicators[i]);
        } else {
            indicators[i] = SQL_NULL_DATA;
            rc = SQLBindParameter(stmt_, number, SQL_PARAM_INPUT, SQL_C_CHAR, null_type(i), 1, 0, nullptr, 0,
                                  &indicators[i]);
        }
        if (!ok(rc)) {
            return error_of(SQL_HANDLE_STMT, stmt_, "Cannot bind parameter " + std::to_string(i + 1));
        }
    }
    const SQLRETURN rc = SQLExecute(stmt_);
    if (!ok(rc) && rc != SQL_NO_DATA) {
        return error_of(SQL_HANDLE_STMT, stmt_, "The statement failed");
    }
    executed_ = true;
    SQLLEN rows = -1;
    if (ok(SQLRowCount(stmt_, &rows))) {
        owner_.record(rows);
    }
    return {};
}

/// A NULL needs a SQL type that SQL Server can convert to the type of the column. VARCHAR converts to
/// all types except the binary types, and VARBINARY converts to those. The function asks the driver
/// with SQLDescribeParam(). Some drivers, for example FreeTDS, do not have it: then the function asks
/// the server with sp_describe_undeclared_parameters, one time for each statement.
SQLSMALLINT OdbcStatement::null_type(std::size_t index) {
    if (null_types_.empty()) {
        null_types_.assign(values_.size(), SQL_VARCHAR);
        bool described = true;
        for (std::size_t i = 0; i < values_.size() && described; ++i) {
            SQLSMALLINT type = 0;
            SQLULEN size = 0;
            SQLSMALLINT digits = 0;
            SQLSMALLINT nullable = 0;
            described = ok(SQLDescribeParam(stmt_, static_cast<SQLUSMALLINT>(i + 1), &type, &size, &digits, &nullable));
            if (described && (type == SQL_BINARY || type == SQL_VARBINARY || type == SQL_LONGVARBINARY)) {
                null_types_[i] = SQL_VARBINARY;
            }
        }
        if (!described) {
            null_types_.assign(values_.size(), SQL_VARCHAR);
            int count = 0;
            const std::string named = numbered_parameters(sql_, count, "@P", true);
            auto rows = owner_.query("EXEC sp_describe_undeclared_parameters @tsql = ?", {named});
            if (rows) {
                for (const auto& row : rows.value().rows) {
                    const auto* ordinal = std::get_if<std::int64_t>(&row.at(0));
                    const auto* type = std::get_if<std::string>(&row.at(3));
                    if (ordinal != nullptr && type != nullptr && *ordinal >= 1 &&
                        *ordinal <= static_cast<std::int64_t>(values_.size()) &&
                        (type->find("binary") != std::string::npos || type->find("image") != std::string::npos)) {
                        null_types_[static_cast<std::size_t>(*ordinal - 1)] = SQL_VARBINARY;
                    }
                }
            }
        }
    }
    return index < null_types_.size() ? null_types_[index] : SQL_VARCHAR;
}

/// Runs the statement on the first call and reads all its rows, then gives them one by one. Without
/// MARS, SQL Server cannot run another statement on the connection while a result has rows to read,
/// so the rows are read at once, as in the MySQL and PostgreSQL back ends.
Result<bool> OdbcStatement::step() {
    if (!executed_) {
        if (auto ran = execute(); !ran) {
            return ran.error();
        }
        if (column_types_.empty()) {
            describe_columns();
        }
        pending_.clear();
        while (!column_types_.empty()) {
            auto more = fetch();
            if (!more) {
                SQLFreeStmt(stmt_, SQL_CLOSE);
                pending_.clear();
                return more.error();
            }
            if (!more.value()) {
                break;
            }
            pending_.push_back(take_row());
        }
        SQLFreeStmt(stmt_, SQL_CLOSE);
    }
    if (pending_.empty()) {
        clear_row();
        return false;
    }
    set_row(std::move(pending_.front()));
    pending_.pop_front();
    return true;
}

/// Fetches the next row and reads its columns into the current row. Each column is read in order,
/// because SQLGetData() reads the columns of a row in order.
Result<bool> OdbcStatement::fetch() {
    const SQLRETURN rc = SQLFetch(stmt_);
    if (rc == SQL_NO_DATA) {
        clear_row();
        return false;
    }
    if (!ok(rc)) {
        return error_of(SQL_HANDLE_STMT, stmt_, "Cannot read the row");
    }
    std::vector<Value> row;
    row.reserve(column_types_.size());
    for (std::size_t c = 0; c < column_types_.size(); ++c) {
        const auto column = static_cast<SQLUSMALLINT>(c + 1);
        SQLLEN indicator = 0;
        switch (column_types_[c]) {
            case SQL_BIT:
            case SQL_TINYINT:
            case SQL_SMALLINT:
            case SQL_INTEGER:
            case SQL_BIGINT: {
                SQLBIGINT n = 0;
                if (!ok(SQLGetData(stmt_, column, SQL_C_SBIGINT, &n, sizeof n, &indicator))) {
                    return error_of(SQL_HANDLE_STMT, stmt_, "Cannot read a column");
                }
                row.push_back(indicator == SQL_NULL_DATA ? Value{nullptr} : Value{static_cast<std::int64_t>(n)});
                break;
            }
            case SQL_REAL:
            case SQL_FLOAT:
            case SQL_DOUBLE:
            case SQL_DECIMAL:
            case SQL_NUMERIC: {
                double d = 0.0;
                if (!ok(SQLGetData(stmt_, column, SQL_C_DOUBLE, &d, sizeof d, &indicator))) {
                    return error_of(SQL_HANDLE_STMT, stmt_, "Cannot read a column");
                }
                row.push_back(indicator == SQL_NULL_DATA ? Value{nullptr} : Value{d});
                break;
            }
            case SQL_BINARY:
            case SQL_VARBINARY:
            case SQL_LONGVARBINARY: {
                std::basic_string<unsigned char> bytes;
                bool is_null = false;
                if (!read_parts(stmt_, column, SQL_C_BINARY, bytes, is_null)) {
                    return error_of(SQL_HANDLE_STMT, stmt_, "Cannot read a column");
                }
                if (is_null) {
                    row.emplace_back(nullptr);
                } else {
                    Blob blob(bytes.size());
                    if (!bytes.empty()) {
                        std::memcpy(blob.data(), bytes.data(), bytes.size());
                    }
                    row.emplace_back(std::move(blob));
                }
                break;
            }
            default: {
                std::u16string text;
                bool is_null = false;
                if (!read_parts(stmt_, column, SQL_C_WCHAR, text, is_null)) {
                    return error_of(SQL_HANDLE_STMT, stmt_, "Cannot read a column");
                }
                row.push_back(is_null ? Value{nullptr} : Value{utf16_to_utf8(text)});
                break;
            }
        }
    }
    set_row(std::move(row));
    return true;
}

}  // namespace

/// Makes the ODBC environment, connects with a connection string, and sets the lock timeout.
Result<std::unique_ptr<Connection>> open_sqlserver(const Config& config) {
    SQLHENV env = SQL_NULL_HENV;
    if (!ok(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &env))) {
        return Error{ErrorCode::unsupported, "Cannot start ODBC."};
    }
    SQLSetEnvAttr(env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
    SQLHDBC dbc = SQL_NULL_HDBC;
    if (!ok(SQLAllocHandle(SQL_HANDLE_DBC, env, &dbc))) {
        SQLFreeHandle(SQL_HANDLE_ENV, env);
        return Error{ErrorCode::internal, "Cannot make an ODBC connection handle."};
    }
    SQLSetConnectAttr(dbc, SQL_ATTR_LOGIN_TIMEOUT,
                      reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(config.connect_timeout.count())), 0);

    const std::string driver =
        config.odbc_driver.empty() ? std::string("ODBC Driver 18 for SQL Server") : config.odbc_driver;
    const std::string port = std::to_string(config.port != 0 ? config.port : 1433);
    std::string text = "Driver=" + odbc_braces(driver) + ";Server=" + odbc_braces(config.host + "," + port) +
                       ";Database=" + odbc_braces(config.database) + ";UID=" + odbc_braces(config.user) +
                       ";PWD=" + odbc_braces(config.password) + ";APP=DeckCast;";
    if (config.trust_server_certificate) {
        text += "TrustServerCertificate=yes;";
    }
    std::u16string wide_text = utf8_to_utf16(text);
    const SQLRETURN rc = SQLDriverConnectW(dbc, nullptr, wide(wide_text), static_cast<SQLSMALLINT>(wide_text.size()),
                                           nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT);
    if (!ok(rc)) {
        Error error = error_of(SQL_HANDLE_DBC, dbc, "Cannot connect to SQL Server");
        if (error.code == ErrorCode::internal) {
            error.code = ErrorCode::io;
        }
        SQLFreeHandle(SQL_HANDLE_DBC, dbc);
        SQLFreeHandle(SQL_HANDLE_ENV, env);
        return error;
    }
    auto connection = std::make_unique<OdbcConnection>(env, dbc);
    if (auto set = connection->execute("SET LOCK_TIMEOUT " + std::to_string(config.busy_timeout.count())); !set) {
        return set.error();
    }
    return std::unique_ptr<Connection>(std::move(connection));
}

}  // namespace dc::db::detail
