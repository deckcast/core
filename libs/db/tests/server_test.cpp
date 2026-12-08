// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
//
// Tests that run on each database server back end. A test runs only when the build has the back end
// and an environment variable names a test server:
//
//   DC_TEST_MYSQL       MySQL or MariaDB
//   DC_TEST_POSTGRESQL  PostgreSQL
//   DC_TEST_SQLSERVER   SQL Server
//
// The value is "key=value;" pairs with the keys host, port, database, user, password, driver (the
// ODBC driver) and trust (1 accepts a self-signed certificate). The tests make tables with names that
// start with "dc_test_" and remove them. Use a database for tests only.
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using dc::ErrorCode;
using dc::db::Backend;
using dc::db::Blob;
using dc::db::Config;
using dc::db::Connection;
using dc::db::Value;

/// Gives the value of an environment variable, or nothing.
std::optional<std::string> environment(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return std::nullopt;
    }
    std::string value(buffer);
    std::free(buffer);
    return value;
#else
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): the tests do not set variables.
    return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
#endif
}

/// Gives the name of the environment variable of a back end.
const char* variable_of(Backend backend) {
    switch (backend) {
        case Backend::mysql: return "DC_TEST_MYSQL";
        case Backend::postgresql: return "DC_TEST_POSTGRESQL";
        case Backend::sqlserver: return "DC_TEST_SQLSERVER";
        case Backend::sqlite: break;
    }
    return "";
}

/// Reads the "key=value;" pairs of a test server into a configuration.
Config parse_config(Backend backend, std::string_view text) {
    Config config;
    config.backend = backend;
    config.busy_timeout = std::chrono::milliseconds(1000);
    while (!text.empty()) {
        const std::size_t end = text.find(';');
        const std::string_view pair = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = pair.substr(0, eq);
        const std::string value(pair.substr(eq + 1));
        if (key == "host") {
            config.host = value;
        } else if (key == "port") {
            config.port = static_cast<std::uint16_t>(std::stoi(value));
        } else if (key == "database") {
            config.database = value;
        } else if (key == "user") {
            config.user = value;
        } else if (key == "password") {
            config.password = value;
        } else if (key == "driver") {
            config.odbc_driver = value;
        } else if (key == "trust") {
            config.trust_server_certificate = value == "1";
        }
    }
    return config;
}

/// The column types of the test tables in the dialect of a back end.
struct Dialect {
    std::string_view id;      ///< A column with an automatic key.
    std::string_view number;  ///< A double column.
    std::string_view text;    ///< A long UTF-8 text column.
    std::string_view blob;    ///< A long binary column.
};

/// Gives the column types of a back end.
Dialect dialect_of(Backend backend) {
    switch (backend) {
        case Backend::mysql: return {"BIGINT AUTO_INCREMENT PRIMARY KEY", "DOUBLE", "LONGTEXT", "LONGBLOB"};
        case Backend::postgresql: return {"BIGSERIAL PRIMARY KEY", "DOUBLE PRECISION", "TEXT", "BYTEA"};
        case Backend::sqlserver:
            return {"BIGINT IDENTITY(1,1) PRIMARY KEY", "FLOAT", "NVARCHAR(MAX)", "VARBINARY(MAX)"};
        case Backend::sqlite: break;
    }
    return {"INTEGER PRIMARY KEY", "REAL", "TEXT", "BLOB"};
}

/// Runs each test on one server back end.
class Server : public ::testing::TestWithParam<Backend> {
protected:
    /// Opens the connection, or skips the test when the back end or the server is not there.
    void SetUp() override {
        if (!dc::db::has_backend(GetParam())) {
            GTEST_SKIP() << dc::db::to_string(GetParam()) << " is not in this build.";
        }
        const auto text = environment(variable_of(GetParam()));
        if (!text) {
            GTEST_SKIP() << "Set " << variable_of(GetParam()) << " to run this test.";
        }
        config_ = parse_config(GetParam(), *text);
        db_ = open();
        ASSERT_TRUE(db_);
        table_ = std::string("dc_test_") + ::testing::UnitTest::GetInstance()->current_test_info()->name();
        for (char& c : table_) {
            if (c == '/') {
                c = '_';
            }
        }
        drop();
    }

    /// Removes the test table.
    void TearDown() override {
        if (db_) {
            drop();
        }
    }

    /// Opens one more connection to the test server.
    [[nodiscard]] std::unique_ptr<Connection> open() const {
        auto c = Connection::open(config_);
        EXPECT_TRUE(c.ok()) << (c.ok() ? "" : c.error().message);
        return c.ok() ? std::move(c).value() : nullptr;
    }

    /// Makes the test table with an automatic key and one column of each type.
    void create_table() {
        const Dialect d = dialect_of(GetParam());
        const std::string sql = "CREATE TABLE " + table_ + " (id " + std::string(d.id) + ", i BIGINT, d " +
                                std::string(d.number) + ", t " + std::string(d.text) + ", b " + std::string(d.blob) +
                                ")";
        auto made = db_->execute(sql);
        ASSERT_TRUE(made.ok()) << made.error().message;
    }

    /// Removes the test table when it is there.
    void drop() { EXPECT_TRUE(db_->execute("DROP TABLE IF EXISTS " + table_).ok()); }

    Config config_;
    std::unique_ptr<Connection> db_;
    std::string table_;
};

/// Checks that each value type goes in and comes back with the same value, also long values.
TEST_P(Server, ValueTypes) {
    create_table();
    const Blob blob{std::byte{0}, std::byte{1}, std::byte{0x7f}, std::byte{0xff}};
    const std::string unicode = "T\xC3\xABst \xE2\x99\xAB \xF0\x9F\x8E\xA7 'q' \"d\" \\";
    const std::string long_text(70000, 'x');
    Blob long_blob(70000);
    for (std::size_t i = 0; i < long_blob.size(); ++i) {
        long_blob[i] = static_cast<std::byte>(i * 7);
    }
    const std::vector<std::vector<Value>> rows = {
        {std::int64_t{42}, 3.25, std::string("plain"), blob},
        {nullptr, nullptr, nullptr, nullptr},
        {std::numeric_limits<std::int64_t>::min(), -1.0e300, unicode, Blob{std::byte{9}}},
        {std::numeric_limits<std::int64_t>::max(), 0.1, std::string(), Blob{std::byte{0}}},
        {std::int64_t{0}, 1.0 / 3.0, long_text, long_blob},
    };
    auto insert = db_->prepare("INSERT INTO " + table_ + " (i, d, t, b) VALUES (?, ?, ?, ?)");
    ASSERT_TRUE(insert.ok()) << insert.error().message;
    for (const auto& row : rows) {
        ASSERT_TRUE(insert.value()->bind_all(row).ok());
        auto done = insert.value()->step();
        ASSERT_TRUE(done.ok()) << done.error().message;
        ASSERT_TRUE(insert.value()->reset().ok());
    }

    auto got = db_->query("SELECT i, d, t, b FROM " + table_ + " ORDER BY id");
    ASSERT_TRUE(got.ok()) << got.error().message;
    ASSERT_EQ(got.value().columns, (std::vector<std::string>{"i", "d", "t", "b"}));
    ASSERT_EQ(got.value().rows.size(), rows.size());
    for (std::size_t r = 0; r < rows.size(); ++r) {
        for (std::size_t c = 0; c < rows[r].size(); ++c) {
            EXPECT_EQ(got.value().rows[r][c], rows[r][c]) << "row " << r << ", column " << c;
        }
    }
}

/// Checks a statement that runs more than one time, the automatic keys and the typed column functions.
TEST_P(Server, PreparedStatement) {
    create_table();
    auto insert = db_->prepare("INSERT INTO " + table_ + " (t, d) VALUES (?, ?)");
    ASSERT_TRUE(insert.ok()) << insert.error().message;
    std::vector<std::int64_t> ids;
    for (int i = 0; i < 3; ++i) {
        const Value args[] = {std::string("Track ") + std::to_string(i), 120.0 + i};
        ASSERT_TRUE(insert.value()->bind_all(args).ok());
        auto done = insert.value()->step();
        ASSERT_TRUE(done.ok()) << done.error().message;
        EXPECT_FALSE(done.value());
        EXPECT_EQ(db_->changes(), 1);
        ids.push_back(db_->last_insert_id());
        ASSERT_TRUE(insert.value()->reset().ok());
    }
    EXPECT_GT(ids[0], 0);
    EXPECT_EQ(ids[1], ids[0] + 1);
    EXPECT_EQ(ids[2], ids[1] + 1);

    auto select = db_->prepare("SELECT id, t, d, i AS empty FROM " + table_ + " WHERE d > ? ORDER BY id");
    ASSERT_TRUE(select.ok()) << select.error().message;
    auto& s = *select.value();
    for (int pass = 0; pass < 2; ++pass) {
        ASSERT_TRUE(s.bind(1, 120.5).ok());
        ASSERT_EQ(s.column_count(), 4);
        EXPECT_EQ(s.column_name(1), "t");
        EXPECT_EQ(s.column_name(3), "empty");
        int seen = 0;
        while (true) {
            auto row = s.step();
            ASSERT_TRUE(row.ok()) << row.error().message;
            if (!row.value()) {
                break;
            }
            ++seen;
            EXPECT_EQ(s.column_int(0), ids[static_cast<std::size_t>(seen)]);
            EXPECT_EQ(s.column_text(1), "Track " + std::to_string(seen));
            EXPECT_EQ(s.column_double(2), 120.0 + seen);
            EXPECT_EQ(s.column_text(2).substr(0, 3), "12" + std::to_string(seen).substr(0, 1));
            EXPECT_TRUE(s.is_null(3));
            EXPECT_EQ(s.column_int(3), 0);
            EXPECT_EQ(s.column(3), Value{nullptr});
        }
        EXPECT_EQ(seen, 2);
        ASSERT_TRUE(s.reset().ok());
    }
}

/// Checks that DECIMAL gives a double and that an integer literal gives an integer.
TEST_P(Server, NumberTypes) {
    auto rows = db_->query("SELECT CAST(2.5 AS DECIMAL(10,2)) AS v, 7 AS n");
    ASSERT_TRUE(rows.ok()) << rows.error().message;
    ASSERT_EQ(rows.value().rows.size(), 1U);
    EXPECT_EQ(rows.value().rows[0][0], Value{2.5});
    EXPECT_EQ(rows.value().rows[0][1], Value{std::int64_t{7}});
}

/// Checks the count of changed rows, also for rows that an UPDATE sets to the same value.
TEST_P(Server, Changes) {
    create_table();
    ASSERT_TRUE(db_->execute("INSERT INTO " + table_ + " (i) VALUES (1); INSERT INTO " + table_ +
                             " (i) VALUES (1);"
                             " INSERT INTO " +
                             table_ + " (i) VALUES (2)")
                    .ok());
    auto updated = db_->run("UPDATE " + table_ + " SET i = ? WHERE i = ?", {std::int64_t{1}, std::int64_t{1}});
    ASSERT_TRUE(updated.ok()) << updated.error().message;
    EXPECT_EQ(updated.value(), 2);
    auto removed = db_->run("DELETE FROM " + table_ + " WHERE i = ?", {std::int64_t{2}});
    ASSERT_TRUE(removed.ok()) << removed.error().message;
    EXPECT_EQ(removed.value(), 1);
    auto none = db_->run("DELETE FROM " + table_ + " WHERE i = ?", {std::int64_t{99}});
    ASSERT_TRUE(none.ok());
    EXPECT_EQ(none.value(), 0);
}

/// Checks the error codes of bad SQL, a missing table, a bad index and a duplicate key.
TEST_P(Server, Errors) {
    create_table();
    auto bad = db_->execute("SELEC 1");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::invalid_argument) << bad.error().message;

    auto missing = db_->query("SELECT x FROM dc_test_no_such_table");
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::invalid_argument) << missing.error().message;

    auto select = db_->prepare("SELECT t FROM " + table_ + " WHERE i = ?");
    ASSERT_TRUE(select.ok()) << select.error().message;
    EXPECT_EQ(select.value()->bind(0, std::int64_t{1}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(select.value()->bind(2, std::int64_t{1}).error().code, ErrorCode::invalid_argument);

    ASSERT_TRUE(db_->execute("CREATE UNIQUE INDEX " + table_ + "_i ON " + table_ + " (i)").ok());
    ASSERT_TRUE(db_->run("INSERT INTO " + table_ + " (i) VALUES (?)", {std::int64_t{5}}).ok());
    auto twice = db_->run("INSERT INTO " + table_ + " (i) VALUES (?)", {std::int64_t{5}});
    ASSERT_FALSE(twice.ok());
    EXPECT_EQ(twice.error().code, ErrorCode::conflict) << twice.error().message;

    // The connection works after the errors.
    auto count = db_->query("SELECT COUNT(*) FROM " + table_);
    ASSERT_TRUE(count.ok()) << count.error().message;
    EXPECT_EQ(count.value().rows.at(0).at(0), Value{std::int64_t{1}});
}

/// Checks that a rollback discards the changes and that a commit keeps them.
TEST_P(Server, Transactions) {
    create_table();
    EXPECT_FALSE(db_->in_transaction());
    {
        auto t = dc::db::Transaction::begin(*db_);
        ASSERT_TRUE(t.ok()) << t.error().message;
        EXPECT_TRUE(db_->in_transaction());
        ASSERT_TRUE(db_->run("INSERT INTO " + table_ + " (i) VALUES (1)").ok());
    }
    EXPECT_FALSE(db_->in_transaction());
    {
        auto t = dc::db::Transaction::begin(*db_);
        ASSERT_TRUE(t.ok());
        ASSERT_TRUE(db_->run("INSERT INTO " + table_ + " (i) VALUES (2)").ok());
        ASSERT_TRUE(t.value().commit().ok());
    }
    EXPECT_FALSE(db_->in_transaction());

    auto other = open();
    ASSERT_TRUE(other);
    auto rows = other->query("SELECT i FROM " + table_);
    ASSERT_TRUE(rows.ok()) << rows.error().message;
    ASSERT_EQ(rows.value().rows.size(), 1U);
    EXPECT_EQ(rows.value().rows[0][0], Value{std::int64_t{2}});

    // A second begin fails while a transaction is open.
    ASSERT_TRUE(db_->begin().ok());
    EXPECT_FALSE(db_->begin().ok());
    ASSERT_TRUE(db_->rollback().ok());
    EXPECT_FALSE(db_->in_transaction());
}

/// Checks that a row that another connection has locked gives ErrorCode::conflict after the wait time.
TEST_P(Server, LockConflict) {
    create_table();
    ASSERT_TRUE(db_->run("INSERT INTO " + table_ + " (i) VALUES (1)").ok());
    ASSERT_TRUE(db_->begin().ok());
    ASSERT_TRUE(db_->run("UPDATE " + table_ + " SET i = 2").ok());

    auto other = open();
    ASSERT_TRUE(other);
    auto blocked = other->run("UPDATE " + table_ + " SET i = 3");
    ASSERT_FALSE(blocked.ok());
    EXPECT_EQ(blocked.error().code, ErrorCode::conflict) << blocked.error().message;

    ASSERT_TRUE(db_->rollback().ok());
    auto after = other->run("UPDATE " + table_ + " SET i = 3");
    EXPECT_TRUE(after.ok()) << (after.ok() ? "" : after.error().message);
}

/// Checks the migrations on a server, with the version table of dc_db.
TEST_P(Server, Migrate) {
    ASSERT_TRUE(db_->execute("DROP TABLE IF EXISTS dc_schema_version").ok());
    const std::string create = "CREATE TABLE " + table_ + " (i BIGINT)";
    const std::string insert = "INSERT INTO " + table_ + " (i) VALUES (7)";
    const dc::db::Migration steps[] = {{1, "table", create}, {2, "row", insert}};

    auto version = dc::db::migrate(*db_, steps);
    ASSERT_TRUE(version.ok()) << version.error().message;
    EXPECT_EQ(version.value(), 2);
    auto again = dc::db::migrate(*db_, steps);
    ASSERT_TRUE(again.ok()) << again.error().message;
    EXPECT_EQ(again.value(), 2);
    auto rows = db_->query("SELECT i FROM " + table_);
    ASSERT_TRUE(rows.ok());
    EXPECT_EQ(rows.value().rows.size(), 1U);
    EXPECT_TRUE(db_->execute("DROP TABLE dc_schema_version").ok());
}

/// Checks that a user that the server does not know gives an error and no connection. A wrong
/// password is not a good test, because a test server can trust local connections.
TEST_P(Server, LoginFails) {
    Config config = config_;
    config.user = "dc_test_no_such_user";
    config.password = "wrong";
    auto c = Connection::open(config);
    EXPECT_FALSE(c.ok());
}

/// Gives the name of a back end for the test names.
std::string backend_name(const ::testing::TestParamInfo<Backend>& param_info) {
    switch (param_info.param) {
        case Backend::mysql: return "MySql";
        case Backend::postgresql: return "PostgreSql";
        case Backend::sqlserver: return "SqlServer";
        case Backend::sqlite: break;
    }
    return "Sqlite";
}

INSTANTIATE_TEST_SUITE_P(Backends, Server, ::testing::Values(Backend::mysql, Backend::postgresql, Backend::sqlserver),
                         backend_name);

}  // namespace
