// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for tests that run on database servers. A test server is named by an environment
/// variable for each back end:
///
///   DC_TEST_MYSQL, DC_TEST_POSTGRESQL, DC_TEST_SQLSERVER and DC_TEST_FIREBIRD
///
/// The value is "key=value;" pairs with the keys host, port, database, user, password, driver (the
/// ODBC driver), trust (1 accepts a self-signed certificate) and client (the fbclient library).

#include <deckcast/db/connection.hpp>

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dc::db::test {

/// Gives the value of an environment variable, or nothing.
inline std::optional<std::string> environment(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    usize size = 0;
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
inline const char* variable_of(Backend backend) {
    switch (backend) {
        case Backend::mysql: return "DC_TEST_MYSQL";
        case Backend::postgresql: return "DC_TEST_POSTGRESQL";
        case Backend::sqlserver: return "DC_TEST_SQLSERVER";
        case Backend::firebird: return "DC_TEST_FIREBIRD";
        case Backend::sqlite: break;
    }
    return "";
}

/// Reads the "key=value;" pairs of a test server into a configuration.
inline Config parse_config(Backend backend, std::string_view text) {
    Config config;
    config.backend = backend;
    config.busy_timeout = std::chrono::milliseconds(1000);
    while (!text.empty()) {
        const usize end = text.find(';');
        const std::string_view pair = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const usize eq = pair.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = pair.substr(0, eq);
        const std::string value(pair.substr(eq + 1));
        if (key == "host") {
            config.host = value;
        } else if (key == "port") {
            config.port = static_cast<u16>(std::stoi(value));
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
        } else if (key == "client") {
            config.firebird_client = value;
        }
    }
    return config;
}

/// Gives the SQL that removes a table when it exists. Firebird does not have DROP TABLE IF EXISTS.
inline std::string drop_sql(Backend backend, const std::string& table) {
    if (backend == Backend::firebird) {
        std::string upper = table;
        for (char& c : upper) {
            if (c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
        }
        return "EXECUTE BLOCK AS BEGIN IF (EXISTS (SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = '" + upper +
               "')) THEN EXECUTE STATEMENT 'DROP TABLE " + table + "'; END";
    }
    return "DROP TABLE IF EXISTS " + table;
}

/// Gives the configuration of the test server of a back end, or the reason to skip the test: the build
/// does not have the back end, or no environment variable names a server.
inline std::variant<Config, std::string> server_config(Backend backend) {
    if (!has_backend(backend)) {
        return std::string(to_string(backend)) + " is not in this build.";
    }
    const auto text = environment(variable_of(backend));
    if (!text) {
        return std::string("Set ") + variable_of(backend) + " to run this test.";
    }
    return parse_config(backend, *text);
}

/// Gives the name of a back end for the test names.
inline std::string backend_name(const ::testing::TestParamInfo<Backend>& param_info) {
    switch (param_info.param) {
        case Backend::sqlite: return "Sqlite";
        case Backend::mysql: return "MySql";
        case Backend::postgresql: return "PostgreSql";
        case Backend::sqlserver: return "SqlServer";
        case Backend::firebird: return "Firebird";
    }
    return "Unknown";
}

/// Gives all the back ends, SQLite first.
inline auto all_backends() {
    return ::testing::Values(Backend::sqlite, Backend::mysql, Backend::postgresql, Backend::sqlserver,
                             Backend::firebird);
}

/// Gives the server back ends, without SQLite.
inline auto server_backends() {
    return ::testing::Values(Backend::mysql, Backend::postgresql, Backend::sqlserver, Backend::firebird);
}

/// Runs a test on one back end: SQLite in memory, or a test server that an environment variable
/// names. The test is skipped when the build or the environment does not have the back end. On a
/// server, the set-up removes the tables of the module, so that each test starts empty. A derived
/// fixture gives the tables in its constructor and opens its own store with config_.
class BackendTest : public ::testing::TestWithParam<Backend> {
protected:
    /// Keeps the tables to remove, in an order that the foreign keys accept.
    explicit BackendTest(std::initializer_list<const char*> tables) : tables_(tables) {}

    /// Gets the configuration and removes the tables of an earlier run.
    void SetUp() override {
        if (GetParam() == Backend::sqlite) {
            return;
        }
        auto server = server_config(GetParam());
        if (const auto* reason = std::get_if<std::string>(&server)) {
            GTEST_SKIP() << *reason;
        }
        config_ = std::get<Config>(std::move(server));
        auto connection = Connection::open(config_);
        ASSERT_TRUE(connection.ok()) << connection.error().message;
        for (const char* table : tables_) {
            auto dropped = connection.value()->execute(drop_sql(GetParam(), table));
            ASSERT_TRUE(dropped.ok()) << table << ": " << dropped.error().message;
        }
    }

    Config config_;  ///< The configuration of the back end.

private:
    std::vector<const char*> tables_;
};

}  // namespace dc::db::test
