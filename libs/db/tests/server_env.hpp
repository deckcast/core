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

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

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

}  // namespace dc::db::test
