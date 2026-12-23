// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads the rows of a query into structures. A store gives one function that makes its structure from a row.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>

#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::db {

/// Gives an enumeration as the number for the database.
template <class Enum>
[[nodiscard]] Value enum_value(Enum value) {
    return static_cast<s64>(value);
}

/// Reads a column as an enumeration.
template <class Enum>
[[nodiscard]] Enum column_enum(const Statement& s, int column) {
    return static_cast<Enum>(s.column_int(column));
}

/// Runs the query select + where with the values, and reads each row with the function.
template <class Row>
[[nodiscard]] Result<std::vector<Row>> read_rows(Connection& db, std::string_view select, std::string_view where,
                                                 std::initializer_list<Value> values, Row (*read)(const Statement&)) {
    auto statement = db.prepare(std::string(select) += where);
    if (!statement) {
        return statement.error();
    }
    Statement& s = *statement.value();
    if (auto bound = s.bind_all(std::span<const Value>(values.begin(), values.size())); !bound) {
        return bound.error();
    }
    std::vector<Row> rows;
    for (;;) {
        auto more = s.step();
        if (!more) {
            return more.error();
        }
        if (!more.value()) {
            return rows;
        }
        rows.push_back(read(s));
    }
}

/// Reads the first row of the query, or gives ErrorCode::not_found with the message.
template <class Row>
[[nodiscard]] Result<Row> read_row(Connection& db, std::string_view select, std::string_view where,
                                   std::initializer_list<Value> values, Row (*read)(const Statement&),
                                   const char* not_found) {
    auto rows = read_rows(db, select, where, values, read);
    if (!rows) {
        return rows.error();
    }
    if (rows.value().empty()) {
        return fail(ErrorCode::not_found, not_found);
    }
    return std::move(rows.value().front());
}

}  // namespace dc::db
