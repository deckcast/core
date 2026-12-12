// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>

#include "common.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using dc::f64;
using dc::s64;

namespace {

using namespace dc::db::detail;

/// Checks that "?" changes to "$n" only outside quotes and comments.
TEST(DbCommon, NumberedParameters) {
    int count = -1;
    EXPECT_EQ(numbered_parameters("SELECT 1", count), "SELECT 1");
    EXPECT_EQ(count, 0);

    EXPECT_EQ(numbered_parameters("INSERT INTO t (a, b) VALUES (?, ?)", count), "INSERT INTO t (a, b) VALUES ($1, $2)");
    EXPECT_EQ(count, 2);

    EXPECT_EQ(numbered_parameters("SELECT '?', 'it''s ?', \"a?\" FROM t WHERE x = ?", count),
              "SELECT '?', 'it''s ?', \"a?\" FROM t WHERE x = $1");
    EXPECT_EQ(count, 1);

    EXPECT_EQ(numbered_parameters("SELECT ? -- what?\n, ? /* why? */ , ?", count),
              "SELECT $1 -- what?\n, $2 /* why? */ , $3");
    EXPECT_EQ(count, 3);

    EXPECT_EQ(numbered_parameters("SELECT [a?]]b], ? FROM t", count, "@P", true), "SELECT [a?]]b], @P1 FROM t");
    EXPECT_EQ(count, 1);
    EXPECT_EQ(numbered_parameters("SELECT a[?]", count), "SELECT a[$1]");
    EXPECT_EQ(count, 1);

    // A quote with no end and a comment with no end keep the rest of the text.
    EXPECT_EQ(numbered_parameters("SELECT 'open ?", count), "SELECT 'open ?");
    EXPECT_EQ(count, 0);
    EXPECT_EQ(numbered_parameters("SELECT ? /* open ?", count), "SELECT $1 /* open ?");
    EXPECT_EQ(count, 1);
}

/// Checks the split of a script, also with blocks, quotes and comments that hold ";".
TEST(DbCommon, SplitStatements) {
    using List = std::vector<std::string_view>;
    EXPECT_EQ(split_statements(""), List{});
    EXPECT_EQ(split_statements(" ; ;\n"), List{});
    EXPECT_EQ(split_statements("SELECT 1"), List{"SELECT 1"});
    EXPECT_EQ(split_statements("CREATE TABLE t (a INT);\nINSERT INTO t VALUES (1) ; "),
              (List{"CREATE TABLE t (a INT)", "INSERT INTO t VALUES (1)"}));
    EXPECT_EQ(split_statements("INSERT INTO t VALUES ('a;b'); -- c;d\nSELECT \"x;y\" /* e;f */ FROM t"),
              (List{"INSERT INTO t VALUES ('a;b')", "-- c;d\nSELECT \"x;y\" /* e;f */ FROM t"}));
    const std::string_view trigger =
        "CREATE TRIGGER t_bi FOR t BEFORE INSERT AS BEGIN "
        "IF (NEW.a IS NULL) THEN NEW.a = CASE WHEN 1 = 1 THEN 1 ELSE 2 END; "
        "BEGIN NEW.b = 'end;'; END END";
    EXPECT_EQ(split_statements(std::string(trigger) + "; SELECT weekend FROM t"),
              (List{trigger, "SELECT weekend FROM t"}));
}

/// Checks that doubles keep all their digits and that the special values have names.
TEST(DbCommon, FormatDouble) {
    EXPECT_EQ(format_double(0.0), "0");
    EXPECT_EQ(format_double(-2.5), "-2.5");
    EXPECT_EQ(parse_double(format_double(0.1)), 0.1);
    EXPECT_EQ(parse_double(format_double(1.0 / 3.0)), 1.0 / 3.0);
    EXPECT_EQ(parse_double(format_double(std::numeric_limits<f64>::max())), std::numeric_limits<f64>::max());
    EXPECT_EQ(format_double(std::numeric_limits<f64>::quiet_NaN()), "NaN");
    EXPECT_EQ(format_double(std::numeric_limits<f64>::infinity()), "Infinity");
    EXPECT_EQ(format_double(-std::numeric_limits<f64>::infinity()), "-Infinity");
}

/// Checks the number parsers, also with text that is not a number.
TEST(DbCommon, ParseNumbers) {
    EXPECT_EQ(parse_int("42"), 42);
    EXPECT_EQ(parse_int("-9223372036854775808"), std::numeric_limits<s64>::min());
    EXPECT_EQ(parse_int(" +7"), 7);
    EXPECT_EQ(parse_int("12.75"), 12);
    EXPECT_EQ(parse_int("abc"), 0);
    EXPECT_EQ(parse_int(""), 0);

    EXPECT_EQ(parse_double("3.25"), 3.25);
    EXPECT_EQ(parse_double("-1e-3"), -0.001);
    EXPECT_EQ(parse_double("x"), 0.0);
    EXPECT_TRUE(std::isnan(parse_double("NaN")));
    EXPECT_EQ(parse_double("Infinity"), std::numeric_limits<f64>::infinity());
    EXPECT_EQ(parse_double("-Infinity"), -std::numeric_limits<f64>::infinity());
}

/// Checks UTF-8 to UTF-16 and back, with characters of each length.
TEST(DbCommon, Utf16RoundTrip) {
    const std::string text = "A \xC3\xA9 \xE2\x99\xAB \xF0\x9F\x8E\xA7";  // A, e acute, a note and headphones.
    const std::u16string wide = utf8_to_utf16(text);
    EXPECT_EQ(wide, u"A é ♫ \U0001F3A7");
    EXPECT_EQ(utf16_to_utf8(wide), text);
    EXPECT_EQ(utf8_to_utf16(""), u"");
}

/// Checks that bytes that are not valid become U+FFFD.
TEST(DbCommon, Utf16Invalid) {
    EXPECT_EQ(utf8_to_utf16("a\xFF"
                            "b"),
              u"a�b");
    EXPECT_EQ(utf8_to_utf16("a\xC3"), u"a�");
    EXPECT_EQ(utf8_to_utf16("\xE2\x28\xA1"), u"�(�");
    const char16_t lone[] = {u'a', static_cast<char16_t>(0xD800), u'b'};
    EXPECT_EQ(utf16_to_utf8(std::u16string_view(lone, 3)),
              "a\xEF\xBF\xBD"
              "b");
}

/// Checks the braces of ODBC connection string values.
TEST(DbCommon, OdbcBraces) {
    EXPECT_EQ(odbc_braces("plain"), "{plain}");
    EXPECT_EQ(odbc_braces("a;b=c"), "{a;b=c}");
    EXPECT_EQ(odbc_braces("x}y"), "{x}}y}");
    EXPECT_EQ(odbc_braces(""), "{}");
}

}  // namespace
