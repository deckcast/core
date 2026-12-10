// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// The Firebird back end, through the ISC C API of fbclient. dc_db loads fbclient when the first
// connection opens, so the build needs no Firebird files. fbclient connects to a server, or opens a
// database file with the embedded engine when the engine plug-in is next to it.
//
// Firebird runs each statement in a transaction. When no transaction of the API is open, the
// connection keeps its own transaction: it commits after each statement, so each statement is
// permanent at once, as in the other back ends. While a query has rows to read, it uses a
// "commit retaining", which keeps the open cursors.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "common.hpp"
#include "firebird_api.hpp"

namespace dc::db::detail {

namespace {

using fb::Api;
using fb::Handle;
using fb::ISC_STATUS;
using fb::XSQLDA;
using fb::XSQLVAR;

/// A status vector of fbclient.
using Status = ISC_STATUS[fb::status_length];

/// The part of a BLOB that one call writes or reads.
constexpr unsigned short blob_part = 32768;

/// The longest text that a VARCHAR parameter can hold, in bytes.
constexpr std::size_t max_varchar = 32765;

/// A loaded fbclient and its functions. It stays loaded until the process ends.
struct Library {
    Api api{};  ///< The functions.
};

/// Opens a shared library. Gives nullptr when it cannot be opened.
void* open_library(const std::filesystem::path& path) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(LoadLibraryW(path.c_str()));
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

/// Finds a function in a shared library and stores its address. Gives false when it is missing.
template <typename Function>
bool find_function(void* library, const char* name, Function& function) {
#if defined(_WIN32)
    const FARPROC address = GetProcAddress(static_cast<HMODULE>(library), name);
#else
    void* address = dlsym(library, name);
#endif
    if (address == nullptr) {
        return false;
    }
    static_assert(sizeof(function) == sizeof(address));
    std::memcpy(&function, &address, sizeof(function));
    return true;
}

/// Gives the names to try when the configuration does not name a client library.
std::vector<std::filesystem::path> default_client_names() {
#if defined(_WIN32)
    return {"fbclient.dll"};
#elif defined(__APPLE__)
    return {"libfbclient.dylib", "/Library/Frameworks/Firebird.framework/Firebird"};
#else
    return {"libfbclient.so.2", "libfbclient.so"};
#endif
}

/// Loads fbclient one time for each path and finds its functions.
Result<const Api*> load_api(const std::filesystem::path& client) {
    static std::mutex mutex;
    static std::map<std::filesystem::path, std::unique_ptr<Library>> loaded;
    const std::lock_guard lock(mutex);
    if (const auto it = loaded.find(client); it != loaded.end()) {
        return &it->second->api;
    }
    const std::vector<std::filesystem::path> names =
        client.empty() ? default_client_names() : std::vector<std::filesystem::path>{client};
    void* handle = nullptr;
    for (const auto& name : names) {
        handle = open_library(name);
        if (handle != nullptr) {
            break;
        }
    }
    if (handle == nullptr) {
        return Error{ErrorCode::unsupported,
                     "Cannot load the Firebird client library (fbclient). Install the Firebird client, or set "
                     "Config::firebird_client."};
    }
    auto library = std::make_unique<Library>();
    Api& a = library->api;
    const bool complete =
        find_function(handle, "isc_attach_database", a.attach_database) &&
        find_function(handle, "isc_detach_database", a.detach_database) &&
        find_function(handle, "isc_start_multiple", a.start_multiple) &&
        find_function(handle, "isc_commit_transaction", a.commit_transaction) &&
        find_function(handle, "isc_commit_retaining", a.commit_retaining) &&
        find_function(handle, "isc_rollback_transaction", a.rollback_transaction) &&
        find_function(handle, "isc_rollback_retaining", a.rollback_retaining) &&
        find_function(handle, "isc_dsql_allocate_statement", a.dsql_allocate_statement) &&
        find_function(handle, "isc_dsql_prepare", a.dsql_prepare) &&
        find_function(handle, "isc_dsql_describe", a.dsql_describe) &&
        find_function(handle, "isc_dsql_describe_bind", a.dsql_describe_bind) &&
        find_function(handle, "isc_dsql_execute", a.dsql_execute) &&
        find_function(handle, "isc_dsql_execute2", a.dsql_execute2) &&
        find_function(handle, "isc_dsql_execute_immediate", a.dsql_execute_immediate) &&
        find_function(handle, "isc_dsql_fetch", a.dsql_fetch) &&
        find_function(handle, "isc_dsql_free_statement", a.dsql_free_statement) &&
        find_function(handle, "isc_dsql_sql_info", a.dsql_sql_info) &&
        find_function(handle, "isc_create_blob2", a.create_blob2) &&
        find_function(handle, "isc_open_blob2", a.open_blob2) &&
        find_function(handle, "isc_get_segment", a.get_segment) &&
        find_function(handle, "isc_put_segment", a.put_segment) &&
        find_function(handle, "isc_close_blob", a.close_blob) && find_function(handle, "fb_interpret", a.interpret) &&
        find_function(handle, "fb_sqlstate", a.sqlstate) && find_function(handle, "isc_vax_integer", a.vax_integer);
    if (!complete) {
        return Error{ErrorCode::unsupported, "The Firebird client library is too old. Use Firebird 3 or later."};
    }
    const Api* api = &library->api;
    loaded.emplace(client, std::move(library));
    return api;
}

/// Converts a SQLSTATE code to an error code.
ErrorCode error_code_of(std::string_view s) noexcept {
    if (s.size() != 5) {
        return ErrorCode::internal;
    }
    if (s.starts_with("23") || s == "40001") {
        return ErrorCode::conflict;  // Constraint, lock conflict, lock timeout, deadlock.
    }
    if (s.starts_with("42") || s.starts_with("22") || s.starts_with("0A") || s.starts_with("07") ||
        s.starts_with("21") || s.starts_with("HY")) {
        return ErrorCode::invalid_argument;  // Syntax, unknown name, bad value, not supported, bad parameter.
    }
    if (s.starts_with("08") || s.starts_with("28")) {
        return ErrorCode::io;  // Connection and login.
    }
    return ErrorCode::internal;
}

/// Makes an Error from a status vector, with all the messages of the vector.
Error error_of(const Api& api, const Status& status, std::string_view what) {
    char state[6] = {};
    api.sqlstate(state, status);
    std::string message(what);
    message += ":";
    const ISC_STATUS* cursor = status;
    char text[512];
    while (api.interpret(text, sizeof(text), &cursor) > 0) {
        message += ' ';
        message += text;
    }
    return Error{error_code_of(std::string_view(state)), std::move(message)};
}

/// Adds an item with a text value to a parameter block. The length of the value is one byte.
void add_text(std::string& block, char item, std::string_view value) {
    block += item;
    block += static_cast<char>(std::min<std::size_t>(value.size(), 255));
    block.append(value.substr(0, 255));
}

/// Adds an item with a 32-bit value to a parameter block, in little-endian order.
void add_int(std::string& block, char item, std::int32_t value) {
    block += item;
    block += static_cast<char>(4);
    const auto u = static_cast<std::uint32_t>(value);
    for (int shift = 0; shift < 32; shift += 8) {
        block += static_cast<char>((u >> shift) & 0xFF);
    }
}

/// An XSQLDA with its items, and the data and NULL indicator of each item.
class Sqlda {
public:
    /// Makes room for count items.
    explicit Sqlda(int count = 1) { resize(count); }

    /// Makes room for count items and removes the old items.
    void resize(int count) {
        count = std::max(count, 1);
        const std::size_t bytes = offsetof(XSQLDA, sqlvar) + sizeof(XSQLVAR) * static_cast<std::size_t>(count);
        storage_.assign((bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t), std::max_align_t{});
        get()->version = fb::sqlda_version1;
        get()->sqln = static_cast<fb::ISC_SHORT>(count);
        data_.assign(static_cast<std::size_t>(count), {});
        indicators_.assign(static_cast<std::size_t>(count), 0);
    }

    /// Gives the XSQLDA.
    [[nodiscard]] XSQLDA* get() noexcept { return reinterpret_cast<XSQLDA*>(storage_.data()); }

    /// Gives the XSQLDA, or nullptr when the statement has no items, as fbclient expects.
    [[nodiscard]] XSQLDA* get_or_null() noexcept { return count() > 0 ? get() : nullptr; }

    /// Gives the number of items that the statement has.
    [[nodiscard]] int count() noexcept { return get()->sqld; }

    /// Tells if fbclient needs more items than there is room for.
    [[nodiscard]] bool too_small() noexcept { return get()->sqld > get()->sqln; }

    /// Gives an item, from 0.
    [[nodiscard]] XSQLVAR& var(int index) noexcept {
        auto* first = reinterpret_cast<XSQLVAR*>(reinterpret_cast<char*>(get()) + offsetof(XSQLDA, sqlvar));
        return first[index];
    }

    /// Makes a data buffer of the size and connects the item to it and to its NULL indicator.
    char* buffer(int index, std::size_t size) {
        auto& data = data_[static_cast<std::size_t>(index)];
        data.assign(std::max<std::size_t>(size, 8), 0);
        XSQLVAR& v = var(index);
        v.sqldata = data.data();
        v.sqlind = &indicators_[static_cast<std::size_t>(index)];
        return data.data();
    }

    /// Makes the data buffers for the items as fbclient described them.
    void allocate() {
        for (int i = 0; i < count(); ++i) {
            XSQLVAR& v = var(i);
            const int type = v.sqltype & ~1;
            const auto length = static_cast<std::size_t>(static_cast<std::uint16_t>(v.sqllen));
            buffer(i, type == fb::sql_varying ? length + 2 : length);
        }
    }

    /// Gives the NULL indicator of an item.
    [[nodiscard]] fb::ISC_SHORT& indicator(int index) noexcept { return indicators_[static_cast<std::size_t>(index)]; }

private:
    std::vector<std::max_align_t> storage_;
    std::vector<std::vector<char>> data_;
    std::vector<fb::ISC_SHORT> indicators_;
};

/// Gives the civil date of a day number, counted from 1970-01-01. The algorithm of Howard Hinnant.
void civil_from_days(std::int64_t z, int& year, unsigned& month, unsigned& day) noexcept {
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    day = doy - (153 * mp + 2) / 5 + 1;
    month = mp < 10 ? mp + 3 : mp - 9;
    year = static_cast<int>(static_cast<std::int64_t>(yoe) + era * 400 + (month <= 2 ? 1 : 0));
}

/// Writes a Firebird date as YYYY-MM-DD. Firebird counts days from 1858-11-17.
std::string format_date(fb::ISC_DATE date) {
    int year = 0;
    unsigned month = 0;
    unsigned day = 0;
    civil_from_days(static_cast<std::int64_t>(date) - 40587, year, month, day);
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02u-%02u", year, month, day);
    return text;
}

/// Writes a Firebird time of day as HH:MM:SS.ffff. Firebird counts units of 100 microseconds.
std::string format_time(fb::ISC_TIME time) {
    char text[32];
    std::snprintf(text, sizeof(text), "%02u:%02u:%02u.%04u", time / 36000000U, (time / 600000U) % 60U,
                  (time / 10000U) % 60U, time % 10000U);
    return text;
}

/// Gives the name of a column. A name with no lower-case letters becomes lower case, because
/// Firebird gives unquoted names in upper case and the other back ends do not.
std::string column_name_of(const XSQLVAR& v) {
    std::string name(v.aliasname, static_cast<std::size_t>(std::clamp<int>(v.aliasname_length, 0, 31)));
    if (std::none_of(name.begin(), name.end(), [](char c) { return c >= 'a' && c <= 'z'; })) {
        for (char& c : name) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
    }
    return name;
}

/// Finds the table of an "INSERT INTO table ... VALUES" statement that has no RETURNING clause.
/// Gives the table name as Firebird stores it: upper case for an unquoted name.
std::optional<std::string> insert_table_of(std::string_view sql) {
    std::size_t i = 0;
    const auto skip_space = [&] {
        while (i < sql.size()) {
            if (sql[i] == ' ' || sql[i] == '\t' || sql[i] == '\r' || sql[i] == '\n') {
                ++i;
            } else if (sql.substr(i, 2) == "--") {
                const std::size_t end = sql.find('\n', i);
                i = end == std::string_view::npos ? sql.size() : end;
            } else if (sql.substr(i, 2) == "/*") {
                const std::size_t end = sql.find("*/", i + 2);
                i = end == std::string_view::npos ? sql.size() : end + 2;
            } else {
                break;
            }
        }
    };
    const auto word = [&]() -> std::string {
        std::string w;
        while (i < sql.size() && ((sql[i] >= 'A' && sql[i] <= 'Z') || (sql[i] >= 'a' && sql[i] <= 'z') ||
                                  (sql[i] >= '0' && sql[i] <= '9') || sql[i] == '_' || sql[i] == '$')) {
            char c = sql[i++];
            if (c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
            w += c;
        }
        return w;
    };
    skip_space();
    if (word() != "INSERT") {
        return std::nullopt;
    }
    skip_space();
    if (word() != "INTO") {
        return std::nullopt;
    }
    skip_space();
    std::string table;
    if (i < sql.size() && sql[i] == '"') {
        const std::size_t end = sql.find('"', i + 1);
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        table = std::string(sql.substr(i + 1, end - i - 1));
        i = end + 1;
    } else {
        table = word();
    }
    if (table.empty()) {
        return std::nullopt;
    }
    // Look at the words outside quotes and brackets: VALUES must come, and RETURNING must not.
    bool values = false;
    int depth = 0;
    while (i < sql.size()) {
        const char c = sql[i];
        if (c == '\'' || c == '"') {
            const std::size_t end = sql.find(c, i + 1);
            i = end == std::string_view::npos ? sql.size() : end + 1;
        } else if (c == '(') {
            ++depth;
            ++i;
        } else if (c == ')') {
            --depth;
            ++i;
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            const std::string w = word();
            if (depth == 0 && w == "VALUES") {
                values = true;
            } else if (depth == 0 && (w == "RETURNING" || w == "SELECT" || w == "MATCHING")) {
                return std::nullopt;
            }
        } else {
            ++i;
        }
    }
    return values ? std::optional<std::string>(table) : std::nullopt;
}

class FbConnection;

/// A prepared Firebird statement.
class FbStatement final : public BufferedStatement {
public:
    /// Takes the statement handle and reads its type, columns and parameters.
    FbStatement(FbConnection& owner, Handle stmt, bool hidden_returning);

    /// Closes the cursor and frees the statement handle.
    ~FbStatement() override;

    FbStatement(const FbStatement&) = delete;
    FbStatement& operator=(const FbStatement&) = delete;

    /// Reads the type, the columns and the parameters. Gives an error when fbclient fails.
    Result<void> describe();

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
        close_cursor();
        executed_ = false;
        clear_row();
        for (auto& v : values_) {
            v = nullptr;
        }
        return {};
    }

    /// Tells if the statement changes the schema.
    [[nodiscard]] bool is_ddl() const noexcept { return type_ == 5; }

private:
    /// Puts the bound values into the parameter items, with a type that fits each value.
    Result<void> bind_parameters();

    /// Writes bytes to a new BLOB and gives its ID.
    Result<fb::ISC_QUAD> write_blob(std::string_view bytes);

    /// Reads a whole BLOB.
    Result<std::string> read_blob(fb::ISC_QUAD id);

    /// Reads the values of the current row from the column items.
    Result<std::vector<Value>> read_row();

    /// Gives the number of rows that the last run inserted, changed or deleted.
    std::int64_t records();

    /// Closes the open cursor and ends the statement in the transaction of the connection.
    void close_cursor();

    FbConnection& owner_;
    const Api& api_;
    Handle stmt_;
    bool hidden_returning_;
    int type_{0};
    Sqlda in_;
    Sqlda out_;
    /// The parameter items as fbclient described them, before bind_parameters() changed them.
    std::vector<XSQLVAR> described_;
    std::vector<Value> values_;
    bool executed_{false};
    bool cursor_open_{false};
    std::uint64_t generation_{0};
};

/// A connection to a Firebird database.
class FbConnection final : public Connection {
public:
    /// Takes the client functions, the attachment and the transaction parameters.
    FbConnection(const Api& api, Handle db, std::string tpb) noexcept : api_(api), db_(db), tpb_(std::move(tpb)) {}

    /// Rolls back the open transaction and detaches.
    ~FbConnection() override {
        Status status{};
        if (tr_ != 0) {
            api_.rollback_transaction(status, &tr_);
        }
        api_.detach_database(status, &db_);
    }

    FbConnection(const FbConnection&) = delete;
    FbConnection& operator=(const FbConnection&) = delete;

    /// Gives Backend::firebird.
    Backend backend() const noexcept override { return Backend::firebird; }

    /// Splits the script into statements and runs each one, because Firebird runs one statement at
    /// a time.
    Result<void> execute(std::string_view sql) override {
        for (const std::string_view part : split_statements(sql)) {
            auto statement = prepare_internal(part, false);
            if (!statement) {
                return statement.error();
            }
            for (;;) {
                auto row = statement.value()->step();
                if (!row) {
                    return row.error();
                }
                if (!row.value()) {
                    break;
                }
            }
        }
        return {};
    }

    /// Prepares one statement. An INSERT ... VALUES into a table with an identity column gets a
    /// hidden RETURNING clause, so that last_insert_id() works as in the other back ends.
    Result<std::unique_ptr<Statement>> prepare(std::string_view sql) override { return prepare_internal(sql, true); }

    /// Gives the identity value of the last INSERT ... VALUES.
    std::int64_t last_insert_id() const override { return last_insert_id_; }

    /// Gives the row count of the last statement.
    std::int64_t changes() const override { return changes_; }

    /// Tells if begin() started a transaction that is still open.
    bool in_transaction() const override { return explicit_; }

    /// Starts a transaction of the API. Fails when one is open.
    Result<void> begin() override {
        if (explicit_) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        if (auto started = transaction(); !started) {
            return started.error();
        }
        explicit_ = true;
        return {};
    }

    /// Starts a read-only snapshot transaction (isc_tpb_concurrency).
    Result<void> begin_read() override {
        if (explicit_) {
            return Error{ErrorCode::invalid_argument, "A transaction is already open on this connection."};
        }
        if (tr_ != 0) {
            // A statement outside a transaction of the API left its transaction open: end it.
            Status status{};
            if (api_.commit_transaction(status, &tr_) != 0) {
                return error_of(api_, status, "The commit failed");
            }
            end_transaction();
        }
        std::string tpb(1, fb::tpb_version3);
        tpb += fb::tpb_read;
        tpb += fb::tpb_concurrency;
        tpb += fb::tpb_wait;
        fb::TransactionBlock block{&db_, static_cast<int>(tpb.size()), tpb.data()};
        Status status{};
        if (api_.start_multiple(status, &tr_, 1, &block) != 0) {
            tr_ = 0;
            return error_of(api_, status, "Cannot start a transaction");
        }
        explicit_ = true;
        return {};
    }

    /// Commits the transaction of the API. Open cursors close.
    Result<void> commit() override {
        if (!explicit_) {
            return Error{ErrorCode::invalid_argument, "No transaction is open on this connection."};
        }
        Status status{};
        if (api_.commit_transaction(status, &tr_) != 0) {
            return error_of(api_, status, "The commit failed");
        }
        end_transaction();
        return {};
    }

    /// Rolls back the transaction of the API. Open cursors close.
    Result<void> rollback() override {
        if (tr_ != 0) {
            Status status{};
            if (api_.rollback_transaction(status, &tr_) != 0) {
                Error error = error_of(api_, status, "The rollback failed");
                end_transaction();
                return error;
            }
        }
        end_transaction();
        return {};
    }

    /// Gives the client functions.
    [[nodiscard]] const Api& api() const noexcept { return api_; }

    /// Gives the attachment handle.
    [[nodiscard]] Handle* database() noexcept { return &db_; }

    /// Gives the open transaction, and starts the transaction of the connection when none is open.
    Result<Handle*> transaction() {
        if (tr_ == 0) {
            fb::TransactionBlock block{&db_, static_cast<int>(tpb_.size()), tpb_.data()};
            Status status{};
            if (api_.start_multiple(status, &tr_, 1, &block) != 0) {
                tr_ = 0;
                return error_of(api_, status, "Cannot start a transaction");
            }
        }
        return &tr_;
    }

    /// Ends a statement: outside a transaction of the API, commits its work, or rolls it back after
    /// an error. With open cursors, the "retaining" forms keep the cursors open.
    void end_statement(bool success) {
        if (explicit_ || tr_ == 0) {
            return;
        }
        Status status{};
        if (cursors_ > 0) {
            if (success) {
                api_.commit_retaining(status, &tr_);
            } else {
                api_.rollback_retaining(status, &tr_);
            }
            return;
        }
        if (!success || api_.commit_transaction(status, &tr_) != 0) {
            api_.rollback_transaction(status, &tr_);
        }
        tr_ = 0;
        ++generation_;
    }

    /// Gives the number of the current transaction. A cursor of an older number is closed.
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }

    /// Counts a cursor that opened.
    void cursor_opened() noexcept { ++cursors_; }

    /// Counts a cursor that closed.
    void cursor_closed() noexcept {
        if (cursors_ > 0) {
            --cursors_;
        }
    }

    /// Keeps the row count of the last statement.
    void set_changes(std::int64_t rows) noexcept { changes_ = rows; }

    /// Keeps the identity value of the last INSERT.
    void set_last_insert_id(std::int64_t id) noexcept { last_insert_id_ = id; }

    /// Forgets the identity columns after a schema change.
    void schema_changed() { identity_columns_.clear(); }

private:
    /// Prepares a statement, with or without the hidden RETURNING clause.
    Result<std::unique_ptr<Statement>> prepare_internal(std::string_view sql, bool add_returning) {
        std::string text(sql);
        bool hidden = false;
        if (add_returning) {
            if (const auto table = insert_table_of(sql)) {
                if (const auto column = identity_column(*table); column && !column->empty()) {
                    std::string quoted = "\"";
                    for (const char c : *column) {
                        quoted += c;
                        if (c == '"') {
                            quoted += '"';
                        }
                    }
                    quoted += '"';
                    // Without the ";" at the end, so that the clause is part of the statement.
                    const auto parts = split_statements(sql);
                    text = std::string(parts.empty() ? sql : parts.front());
                    text += " RETURNING " + quoted;
                    hidden = true;
                }
            }
        }
        auto tr = transaction();
        if (!tr) {
            return tr.error();
        }
        Status status{};
        Handle stmt = 0;
        if (api_.dsql_allocate_statement(status, &db_, &stmt) != 0) {
            return error_of(api_, status, "Cannot make a statement");
        }
        if (api_.dsql_prepare(status, tr.value(), &stmt, 0, text.c_str(), fb::dialect_v6, nullptr) != 0) {
            Error error = error_of(api_, status, "Cannot prepare the statement");
            Status ignored{};
            api_.dsql_free_statement(ignored, &stmt, fb::dsql_drop);
            end_statement(false);
            if (hidden) {
                return prepare_internal(sql, false);
            }
            return error;
        }
        auto statement = std::make_unique<FbStatement>(*this, stmt, hidden);
        auto described = statement->describe();
        end_statement(described.ok());
        if (!described) {
            return described.error();
        }
        return std::unique_ptr<Statement>(std::move(statement));
    }

    /// Gives the identity column of a table, or an empty name. Keeps the answer until the schema
    /// changes.
    std::optional<std::string> identity_column(const std::string& table) {
        if (const auto it = identity_columns_.find(table); it != identity_columns_.end()) {
            return it->second;
        }
        auto rows = query(
            "SELECT TRIM(RDB$FIELD_NAME) FROM RDB$RELATION_FIELDS WHERE RDB$RELATION_NAME = ? AND "
            "RDB$IDENTITY_TYPE IS NOT NULL",
            {table});
        if (!rows) {
            return std::nullopt;
        }
        std::string column;
        if (!rows.value().rows.empty()) {
            if (const auto* name = std::get_if<std::string>(&rows.value().rows[0][0])) {
                column = *name;
            }
        }
        identity_columns_[table] = column;
        return column;
    }

    /// Forgets the transaction after a commit or a rollback. Open cursors are closed with it.
    void end_transaction() noexcept {
        tr_ = 0;
        explicit_ = false;
        cursors_ = 0;
        ++generation_;
    }

    const Api& api_;
    Handle db_;
    Handle tr_{0};
    std::string tpb_;
    bool explicit_{false};
    int cursors_{0};
    std::uint64_t generation_{1};
    std::int64_t changes_{0};
    std::int64_t last_insert_id_{0};
    std::map<std::string, std::string> identity_columns_;
};

/// Keeps the handle. describe() reads the rest.
FbStatement::FbStatement(FbConnection& owner, Handle stmt, bool hidden_returning)
    : owner_(owner), api_(owner.api()), stmt_(stmt), hidden_returning_(hidden_returning) {}

/// Closes the cursor when it is open and drops the statement.
FbStatement::~FbStatement() {
    close_cursor();
    Status status{};
    api_.dsql_free_statement(status, &stmt_, fb::dsql_drop);
}

/// Reads the statement type with isc_dsql_sql_info(), and the columns and parameters with
/// isc_dsql_describe() and isc_dsql_describe_bind().
Result<void> FbStatement::describe() {
    Status status{};
    const char items[] = {fb::info_sql_stmt_type};
    char buffer[16] = {};
    if (api_.dsql_sql_info(status, &stmt_, sizeof(items), items, sizeof(buffer), buffer) != 0) {
        return error_of(api_, status, "Cannot read the statement type");
    }
    if (buffer[0] == fb::info_sql_stmt_type) {
        const short length = static_cast<short>(api_.vax_integer(buffer + 1, 2));
        type_ = api_.vax_integer(buffer + 3, length);
    }
    for (Sqlda* da : {&out_, &in_}) {
        const auto run = [&] {
            return da == &out_ ? api_.dsql_describe(status, &stmt_, fb::sqlda_version1, da->get())
                               : api_.dsql_describe_bind(status, &stmt_, fb::sqlda_version1, da->get());
        };
        if (run() != 0) {
            return error_of(api_, status, "Cannot describe the statement");
        }
        if (da->too_small()) {
            da->resize(da->count());
            if (run() != 0) {
                return error_of(api_, status, "Cannot describe the statement");
            }
        }
    }
    out_.allocate();
    std::vector<std::string> names;
    if (!hidden_returning_) {
        for (int i = 0; i < out_.count(); ++i) {
            names.push_back(column_name_of(out_.var(i)));
        }
    }
    set_names(std::move(names));
    for (int i = 0; i < in_.count(); ++i) {
        described_.push_back(in_.var(i));
    }
    values_.assign(static_cast<std::size_t>(in_.count()), nullptr);
    return {};
}

/// Writes the bytes in parts of 32 KiB.
Result<fb::ISC_QUAD> FbStatement::write_blob(std::string_view bytes) {
    auto tr = owner_.transaction();
    if (!tr) {
        return tr.error();
    }
    Status status{};
    Handle blob = 0;
    fb::ISC_QUAD id{};
    if (api_.create_blob2(status, owner_.database(), tr.value(), &blob, &id, 0, nullptr) != 0) {
        return error_of(api_, status, "Cannot make a BLOB");
    }
    for (std::size_t done = 0; done < bytes.size(); done += blob_part) {
        const auto part = static_cast<unsigned short>(std::min<std::size_t>(blob_part, bytes.size() - done));
        if (api_.put_segment(status, &blob, part, bytes.data() + done) != 0) {
            Error error = error_of(api_, status, "Cannot write a BLOB");
            Status ignored{};
            api_.close_blob(ignored, &blob);
            return error;
        }
    }
    if (api_.close_blob(status, &blob) != 0) {
        return error_of(api_, status, "Cannot write a BLOB");
    }
    return id;
}

/// Reads parts until fbclient reports the end.
Result<std::string> FbStatement::read_blob(fb::ISC_QUAD id) {
    auto tr = owner_.transaction();
    if (!tr) {
        return tr.error();
    }
    Status status{};
    Handle blob = 0;
    if (api_.open_blob2(status, owner_.database(), tr.value(), &blob, &id, 0, nullptr) != 0) {
        return error_of(api_, status, "Cannot open a BLOB");
    }
    std::string bytes;
    std::vector<char> part(blob_part);
    for (;;) {
        unsigned short length = 0;
        const ISC_STATUS rc = api_.get_segment(status, &blob, &length, blob_part, part.data());
        if (rc == 0 || rc == fb::segment) {
            bytes.append(part.data(), length);
            continue;
        }
        if (rc == fb::segstr_eof) {
            break;
        }
        Error error = error_of(api_, status, "Cannot read a BLOB");
        Status ignored{};
        api_.close_blob(ignored, &blob);
        return error;
    }
    api_.close_blob(status, &blob);
    return bytes;
}

/// Sets each parameter item to the type of its value, so that Firebird converts the value to the
/// type of the parameter. BLOB parameters get a new BLOB.
Result<void> FbStatement::bind_parameters() {
    for (int i = 0; i < in_.count(); ++i) {
        const auto index = static_cast<std::size_t>(i);
        XSQLVAR& v = in_.var(i);
        const XSQLVAR& d = described_[index];
        const int described_type = d.sqltype & ~1;
        const Value& value = values_[index];
        v.sqlscale = 0;
        v.sqlsubtype = d.sqlsubtype;
        // A number for a BLOB parameter goes as text.
        std::string number_text;
        if (described_type == fb::sql_blob) {
            if (const auto* n = std::get_if<std::int64_t>(&value)) {
                number_text = std::to_string(*n);
            } else if (const auto* x = std::get_if<double>(&value)) {
                number_text = format_double(*x);
            }
        }
        if (std::holds_alternative<std::nullptr_t>(value)) {
            v.sqltype = static_cast<fb::ISC_SHORT>(d.sqltype | 1);
            v.sqlscale = d.sqlscale;
            v.sqllen = d.sqllen;
            in_.buffer(i, static_cast<std::size_t>(static_cast<std::uint16_t>(d.sqllen)) + 2);
            in_.indicator(i) = -1;
            continue;
        }
        in_.indicator(i) = 0;
        const auto* text = std::get_if<std::string>(&value);
        const auto* blob = std::get_if<Blob>(&value);
        if (described_type == fb::sql_blob) {
            std::string_view bytes = number_text;
            if (text != nullptr) {
                bytes = *text;
            } else if (blob != nullptr) {
                bytes = std::string_view(reinterpret_cast<const char*>(blob->data()), blob->size());
            }
            auto id = write_blob(bytes);
            if (!id) {
                return id.error();
            }
            v.sqltype = fb::sql_blob | 1;
            v.sqllen = sizeof(fb::ISC_QUAD);
            std::memcpy(in_.buffer(i, sizeof(fb::ISC_QUAD)), &id.value(), sizeof(fb::ISC_QUAD));
        } else if (const auto* n = std::get_if<std::int64_t>(&value)) {
            if (described_type == fb::sql_boolean) {
                v.sqltype = fb::sql_boolean | 1;
                v.sqllen = 1;
                in_.buffer(i, 1)[0] = static_cast<char>(*n != 0 ? 1 : 0);
            } else {
                v.sqltype = fb::sql_int64 | 1;
                v.sqllen = sizeof(std::int64_t);
                std::memcpy(in_.buffer(i, sizeof(std::int64_t)), n, sizeof(std::int64_t));
            }
        } else if (const auto* x = std::get_if<double>(&value)) {
            v.sqltype = fb::sql_double | 1;
            v.sqllen = sizeof(double);
            std::memcpy(in_.buffer(i, sizeof(double)), x, sizeof(double));
        } else {
            const std::string_view bytes =
                text != nullptr ? std::string_view(*text)
                                : std::string_view(reinterpret_cast<const char*>(blob->data()), blob->size());
            if (bytes.size() > max_varchar) {
                return Error{ErrorCode::invalid_argument,
                             "Parameter " + std::to_string(i + 1) +
                                 " is longer than 32765 bytes. Use a BLOB column for long values."};
            }
            v.sqltype = fb::sql_varying | 1;
            v.sqlsubtype = text != nullptr ? fb::charset_utf8 : fb::charset_octets;
            v.sqllen = static_cast<fb::ISC_SHORT>(bytes.size());
            char* data = in_.buffer(i, bytes.size() + 2);
            const auto length = static_cast<fb::ISC_SHORT>(bytes.size());
            std::memcpy(data, &length, sizeof(length));
            std::memcpy(data + 2, bytes.data(), bytes.size());
        }
    }
    return {};
}

/// Converts each column item to a Value.
Result<std::vector<Value>> FbStatement::read_row() {
    std::vector<Value> row;
    row.reserve(static_cast<std::size_t>(out_.count()));
    for (int i = 0; i < out_.count(); ++i) {
        const XSQLVAR& v = out_.var(i);
        if ((v.sqltype & 1) != 0 && v.sqlind != nullptr && *v.sqlind < 0) {
            row.emplace_back(nullptr);
            continue;
        }
        const char* data = v.sqldata;
        const int type = v.sqltype & ~1;
        const auto exact = [&](std::int64_t n) -> Value {
            if (v.sqlscale >= 0) {
                return n;
            }
            return static_cast<double>(n) / std::pow(10.0, -v.sqlscale);
        };
        const auto text_or_bytes = [&](const char* p, std::size_t n) -> Value {
            if ((v.sqlsubtype & 0xFF) == fb::charset_octets) {
                const auto* b = reinterpret_cast<const std::byte*>(p);
                return Blob(b, b + n);
            }
            return std::string(p, n);
        };
        switch (type) {
            case fb::sql_short: {
                std::int16_t n = 0;
                std::memcpy(&n, data, sizeof(n));
                row.push_back(exact(n));
                break;
            }
            case fb::sql_long: {
                std::int32_t n = 0;
                std::memcpy(&n, data, sizeof(n));
                row.push_back(exact(n));
                break;
            }
            case fb::sql_int64: {
                std::int64_t n = 0;
                std::memcpy(&n, data, sizeof(n));
                row.push_back(exact(n));
                break;
            }
            case fb::sql_float: {
                float x = 0;
                std::memcpy(&x, data, sizeof(x));
                row.emplace_back(static_cast<double>(x));
                break;
            }
            case fb::sql_double:
            case fb::sql_d_float: {
                double x = 0;
                std::memcpy(&x, data, sizeof(x));
                row.emplace_back(x);
                break;
            }
            case fb::sql_text: row.push_back(text_or_bytes(data, static_cast<std::uint16_t>(v.sqllen))); break;
            case fb::sql_varying: {
                std::uint16_t n = 0;
                std::memcpy(&n, data, sizeof(n));
                row.push_back(text_or_bytes(data + 2, n));
                break;
            }
            case fb::sql_blob: {
                fb::ISC_QUAD id{};
                std::memcpy(&id, data, sizeof(id));
                auto bytes = read_blob(id);
                if (!bytes) {
                    return bytes.error();
                }
                if (v.sqlsubtype == fb::blob_text) {
                    row.emplace_back(std::move(bytes).value());
                } else {
                    const auto* b = reinterpret_cast<const std::byte*>(bytes.value().data());
                    row.emplace_back(Blob(b, b + bytes.value().size()));
                }
                break;
            }
            case fb::sql_boolean: row.emplace_back(std::int64_t{data[0] != 0 ? 1 : 0}); break;
            case fb::sql_type_date: {
                fb::ISC_DATE d = 0;
                std::memcpy(&d, data, sizeof(d));
                row.emplace_back(format_date(d));
                break;
            }
            case fb::sql_type_time: {
                fb::ISC_TIME t = 0;
                std::memcpy(&t, data, sizeof(t));
                row.emplace_back(format_time(t));
                break;
            }
            case fb::sql_timestamp: {
                fb::ISC_TIMESTAMP ts{};
                std::memcpy(&ts, data, sizeof(ts));
                row.emplace_back(format_date(ts.date) + " " + format_time(ts.time));
                break;
            }
            default:
                return Error{ErrorCode::unsupported, "Column " + std::to_string(i) +
                                                         " has a Firebird type that dc_db cannot read (" +
                                                         std::to_string(type) + ")."};
        }
    }
    return row;
}

/// Reads the counts of isc_info_sql_records and adds the inserted, changed and deleted rows.
std::int64_t FbStatement::records() {
    Status status{};
    const char items[] = {fb::info_sql_records};
    char buffer[64] = {};
    if (api_.dsql_sql_info(status, &stmt_, sizeof(items), items, sizeof(buffer), buffer) != 0 ||
        buffer[0] != fb::info_sql_records) {
        return 0;
    }
    std::int64_t total = 0;
    const short length = static_cast<short>(api_.vax_integer(buffer + 1, 2));
    const char* p = buffer + 3;
    const char* end = p + std::min<short>(length, static_cast<short>(sizeof(buffer) - 3));
    while (p < end && *p != fb::info_end) {
        const char item = *p++;
        const short n = static_cast<short>(api_.vax_integer(p, 2));
        p += 2;
        const std::int64_t count = api_.vax_integer(p, n);
        p += n;
        if (item == fb::info_req_insert_count || item == fb::info_req_update_count ||
            item == fb::info_req_delete_count) {
            total += count;
        }
    }
    return total;
}

/// Closes the cursor only when its transaction is still open: a commit or a rollback closed it.
void FbStatement::close_cursor() {
    if (!cursor_open_) {
        return;
    }
    cursor_open_ = false;
    if (generation_ != owner_.generation()) {
        return;
    }
    Status status{};
    api_.dsql_free_statement(status, &stmt_, fb::dsql_close);
    owner_.cursor_closed();
    owner_.end_statement(true);
}

/// A query opens a cursor and fetches. A statement with output but no cursor (RETURNING or EXECUTE
/// PROCEDURE) gives its one row. Other statements give no row.
Result<bool> FbStatement::step() {
    if (cursor_open_ && generation_ != owner_.generation()) {
        cursor_open_ = false;
        clear_row();
        return Error{ErrorCode::invalid_argument, "The transaction of the query has ended."};
    }
    if (!executed_) {
        executed_ = true;
        auto tr = owner_.transaction();
        if (!tr) {
            return tr.error();
        }
        if (auto bound = bind_parameters(); !bound) {
            owner_.end_statement(false);
            return bound.error();
        }
        Status status{};
        if (type_ == fb::stmt_select || type_ == fb::stmt_select_for_update) {
            if (api_.dsql_execute(status, tr.value(), &stmt_, fb::sqlda_version1, in_.get_or_null()) != 0) {
                Error error = error_of(api_, status, "The statement failed");
                owner_.end_statement(false);
                return error;
            }
            cursor_open_ = true;
            generation_ = owner_.generation();
            owner_.cursor_opened();
        } else {
            const bool has_output = out_.count() > 0;
            const ISC_STATUS rc =
                has_output
                    ? api_.dsql_execute2(status, tr.value(), &stmt_, fb::sqlda_version1, in_.get_or_null(), out_.get())
                    : api_.dsql_execute(status, tr.value(), &stmt_, fb::sqlda_version1, in_.get_or_null());
            if (rc != 0) {
                Error error = error_of(api_, status, "The statement failed");
                owner_.end_statement(false);
                return error;
            }
            owner_.set_changes(records());
            if (is_ddl()) {
                owner_.schema_changed();
            }
            if (!has_output) {
                owner_.end_statement(true);
                clear_row();
                return false;
            }
            auto row = read_row();
            owner_.end_statement(row.ok());
            if (!row) {
                return row.error();
            }
            if (hidden_returning_) {
                if (const auto* id = std::get_if<std::int64_t>(&row.value()[0])) {
                    owner_.set_last_insert_id(*id);
                }
                clear_row();
                return false;
            }
            set_row(std::move(row).value());
            return true;
        }
    }
    if (!cursor_open_) {
        clear_row();
        return false;
    }
    Status status{};
    const ISC_STATUS rc = api_.dsql_fetch(status, &stmt_, fb::sqlda_version1, out_.get());
    if (rc == 0) {
        auto row = read_row();
        if (!row) {
            close_cursor();
            return row.error();
        }
        set_row(std::move(row).value());
        return true;
    }
    if (rc == fb::fetch_end) {
        close_cursor();
        clear_row();
        return false;
    }
    Error error = error_of(api_, status, "Cannot read the row");
    close_cursor();
    return error;
}

/// Gives the path as UTF-8 text.
std::string utf8_of(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/// Puts a text in single quotes for SQL.
std::string sql_literal(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        out += c;
        if (c == '\'') {
            out += '\'';
        }
    }
    out += '\'';
    return out;
}

}  // namespace

/// Loads fbclient, attaches to the database and sets the session. A server database is
/// "host/port:database". A database file without a host uses the embedded engine. When the file
/// does not exist and Config::create is true, the function makes it.
Result<std::unique_ptr<Connection>> open_firebird(const Config& config) {
    auto loaded = load_api(config.firebird_client);
    if (!loaded) {
        return loaded.error();
    }
    const Api& api = *loaded.value();

    std::string target;
    const bool embedded = config.host.empty();
    if (!embedded) {
        target = config.host;
        if (config.port != 0) {
            target += "/" + std::to_string(config.port);
        }
        target += ":" + config.database;
    } else {
        target = config.file.empty() ? config.database : utf8_of(config.file);
    }
    if (target.empty()) {
        return Error{ErrorCode::invalid_argument, "The Firebird configuration names no database."};
    }

    std::string dpb(1, fb::dpb_version1);
    dpb += fb::dpb_utf8_filename;
    dpb += '\0';
    if (!config.user.empty()) {
        add_text(dpb, fb::dpb_user_name, config.user);
    }
    if (!config.password.empty()) {
        add_text(dpb, fb::dpb_password, config.password);
    }
    add_text(dpb, fb::dpb_lc_ctype, "UTF8");
    add_int(dpb, fb::dpb_sql_dialect, fb::dialect_v6);
    if (!embedded) {
        add_int(dpb, fb::dpb_connect_timeout, static_cast<std::int32_t>(config.connect_timeout.count()));
    }

    Status status{};
    Handle db = 0;
    if (api.attach_database(status, 0, target.c_str(), &db, static_cast<short>(dpb.size()), dpb.data()) != 0) {
        std::error_code ec;
        const bool missing = embedded && !config.file.empty() && !std::filesystem::exists(config.file, ec);
        if (!missing || !config.create || config.read_only) {
            Error error = error_of(api, status, "Cannot connect to Firebird");
            if (missing) {
                error.code = ErrorCode::not_found;
            }
            return error;
        }
        std::string create = "CREATE DATABASE " + sql_literal(target);
        if (!config.user.empty()) {
            create += " USER " + sql_literal(config.user);
        }
        if (!config.password.empty()) {
            create += " PASSWORD " + sql_literal(config.password);
        }
        create += " PAGE_SIZE 16384 DEFAULT CHARACTER SET UTF8";
        Handle tr = 0;
        db = 0;
        Status create_status{};
        if (api.dsql_execute_immediate(create_status, &db, &tr, 0, create.c_str(), fb::dialect_v6, nullptr) != 0) {
            return error_of(api, create_status, "Cannot make the Firebird database");
        }
    }

    // Read committed with record versions: a reader does not wait for a writer. A writer waits for
    // a locked row up to the busy timeout, which Firebird counts in whole seconds.
    std::string tpb(1, fb::tpb_version3);
    tpb += fb::tpb_write;
    tpb += fb::tpb_read_committed;
    tpb += fb::tpb_rec_version;
    tpb += fb::tpb_wait;
    const auto seconds = std::max<std::int64_t>(1, (config.busy_timeout.count() + 999) / 1000);
    add_int(tpb, fb::tpb_lock_timeout, static_cast<std::int32_t>(seconds));

    auto connection = std::make_unique<FbConnection>(api, db, std::move(tpb));
    // Firebird 4 and later have types that the other back ends do not have. These statements give
    // them the types of Firebird 3: BIGINT for INT128, DOUBLE PRECISION for DECFLOAT, and times
    // without a time zone. Firebird 3 does not know the statements, so their errors are ignored.
    for (const char* bind :
         {"SET BIND OF INT128 TO LEGACY", "SET BIND OF DECFLOAT TO LEGACY", "SET BIND OF TIME ZONE TO LEGACY"}) {
        (void)connection->execute(bind);
    }
    return std::unique_ptr<Connection>(std::move(connection));
}

}  // namespace dc::db::detail
