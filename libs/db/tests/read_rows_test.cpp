// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/db/read_rows.hpp>

#include "db_test_util.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace dc::db;
using dc::ErrorCode;

/// A kind for the enumeration columns.
enum class Kind : dc::u8 { none, song };

/// One row of the test table.
struct Item {
    std::string title;
    Kind kind{Kind::none};
};

/// Reads an item from a row.
Item read_item(const Statement& s) {
    return {s.column_text(0), column_enum<Kind>(s, 1)};
}

/// The functions read all the rows or one row, and give the errors of the database.
TEST(ReadRows, RowsAndErrors) {
    auto db = test::open_memory();
    ASSERT_TRUE(db->execute("CREATE TABLE item (title TEXT, kind INTEGER)").ok());
    ASSERT_TRUE(db->run("INSERT INTO item VALUES (?, ?)", {std::string("A"), enum_value(Kind::song)}).ok());
    ASSERT_TRUE(db->run("INSERT INTO item VALUES (?, ?)", {std::string("B"), enum_value(Kind::none)}).ok());
    constexpr std::string_view select = "SELECT title, kind FROM item ";

    auto all = read_rows(*db, select, "ORDER BY title", {}, read_item);
    ASSERT_TRUE(all.ok());
    ASSERT_EQ(all.value().size(), 2U);
    EXPECT_EQ(all.value()[0].kind, Kind::song);

    auto one = read_row(*db, select, "WHERE title = ?", {std::string("B")}, read_item, "No item.");
    ASSERT_TRUE(one.ok());
    EXPECT_EQ(one.value().title, "B");

    auto none = read_row(*db, select, "WHERE title = ?", {std::string("C")}, read_item, "No item.");
    ASSERT_FALSE(none.ok());
    EXPECT_EQ(none.error().code, ErrorCode::not_found);
    EXPECT_EQ(none.error().message, "No item.");
    EXPECT_FALSE(read_rows(*db, "SELECT nothing FROM nowhere ", "", {}, read_item).ok());
}

}  // namespace
