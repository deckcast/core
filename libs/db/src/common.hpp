// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers that the server back ends share: text conversions, SQL text changes and a statement base
/// class that keeps the current row as values. Internal to dc_db.

#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <span>

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::db::detail {

/// Changes each "?" parameter outside quotes and comments to the marker and a number: "$1", "$2"
/// and so on for PostgreSQL, or "@P1", "@P2" and so on for SQL Server. With brackets true, a name
/// in square brackets is quoted, as in SQL Server. Gives the number of parameters in count.
[[nodiscard]] std::string numbered_parameters(std::string_view sql, int& count, std::string_view marker = "$",
                                              bool brackets = false);

/// Splits a script into its statements at each ";" outside quotes, comments and BEGIN ... END
/// blocks. CASE ... END also counts as a block, because its END would end a block. The statements
/// do not include the ";" and have no space at the start or the end. Empty statements are left out.
[[nodiscard]] std::vector<std::string_view> split_statements(std::string_view sql);

/// Writes a double with all its digits and a point as the decimal sign, in all locales.
[[nodiscard]] std::string format_double(f64 value);

/// Reads a whole decimal number. Gives 0 for text that is not a number.
[[nodiscard]] s64 parse_int(std::string_view text) noexcept;

/// Reads a decimal number with a point as the decimal sign. Gives 0.0 for text that is not a number.
[[nodiscard]] f64 parse_double(std::string_view text) noexcept;

/// Converts UTF-8 to UTF-16. Bytes that are not valid UTF-8 become U+FFFD.
[[nodiscard]] std::u16string utf8_to_utf16(std::string_view text);

/// Converts UTF-16 to UTF-8. Unpaired surrogates become U+FFFD.
[[nodiscard]] std::string utf16_to_utf8(std::u16string_view text);

/// Puts a value of an ODBC connection string in braces, so that ";" and "}" in it are text.
[[nodiscard]] std::string odbc_braces(std::string_view value);

/// The base of the server statements. The back end reads each row into values with set_row(), and
/// this class gives the columns from those values.
class BufferedStatement : public Statement {
public:
    /// Gives the number of columns.
    [[nodiscard]] int column_count() const override { return static_cast<int>(names_.size()); }

    /// Gives the name of a column, or an empty text for an index out of range.
    [[nodiscard]] std::string column_name(int column) const override;

    /// Gives the value of a column of the current row, or NULL for an index out of range.
    [[nodiscard]] Value column(int column) const override;

    /// Converts the value of a column to an integer.
    [[nodiscard]] s64 column_int(int column) const override;

    /// Converts the value of a column to a double.
    [[nodiscard]] f64 column_double(int column) const override;

    /// Converts the value of a column to text.
    [[nodiscard]] std::string column_text(int column) const override;

    /// Tells if the value of a column is NULL.
    [[nodiscard]] bool is_null(int column) const override;

protected:
    /// Makes an empty statement.
    BufferedStatement() = default;

    /// Sets the column names.
    void set_names(std::vector<std::string> names) { names_ = std::move(names); }

    /// Sets the values of the current row.
    void set_row(std::vector<Value> row) { row_ = std::move(row); }

    /// Removes the values of the current row.
    void clear_row() noexcept { row_.clear(); }

    /// Moves the values of the current row out, and leaves no current row.
    [[nodiscard]] std::vector<Value> take_row() noexcept { return std::exchange(row_, {}); }

private:
    /// Gives a pointer to the value of a column, or nullptr.
    [[nodiscard]] const Value* at(int column) const noexcept;

    std::vector<std::string> names_;
    std::vector<Value> row_;
};

/// Gives the migration steps of the change log (dc.changes) for a back end.
[[nodiscard]] std::span<const Migration> change_log_steps(Backend backend) noexcept;

#if defined(DC_DB_WITH_FIREBIRD)
/// Opens a Firebird connection, to a server or to a database file with the embedded engine.
[[nodiscard]] Result<std::unique_ptr<Connection>> open_firebird(const Config& config);
#endif

#if defined(DC_DB_WITH_MYSQL)
/// Opens a MySQL or MariaDB connection.
[[nodiscard]] Result<std::unique_ptr<Connection>> open_mysql(const Config& config);
#endif

#if defined(DC_DB_WITH_POSTGRESQL)
/// Opens a PostgreSQL connection.
[[nodiscard]] Result<std::unique_ptr<Connection>> open_postgresql(const Config& config);
#endif

#if defined(DC_DB_WITH_SQLSERVER)
/// Opens a SQL Server connection through ODBC.
[[nodiscard]] Result<std::unique_ptr<Connection>> open_sqlserver(const Config& config);
#endif

}  // namespace dc::db::detail
