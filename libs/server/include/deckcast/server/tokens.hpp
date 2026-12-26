// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The tokens of programs and screens. The database keeps only the SHA-256 hash of a token, so a copy of the database
/// gives no access.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/server/router.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace dc::server {

/// Makes or updates the tables of dc_server. More than one server can use the same database.
[[nodiscard]] Result<void> install_server_schema(db::Connection& connection);

/// What the database knows about a token.
struct TokenInfo {
    s64 id{0};            ///< The row ID.
    std::string name;     ///< The name for people, for example "Studio 1".
    std::string role;     ///< The role.
    s64 subject{0};       ///< What the token belongs to, for example a Keep host. 0 for nothing.
    s64 created_ms{0};    ///< When it was made, in ms since 1970.
    s64 last_used_ms{0};  ///< The last use, with an accuracy of one minute. 0 for a token with no use.
    bool revoked{false};  ///< A revoked token does not work.
};

/// Gives the hash of a token as the database keeps it.
[[nodiscard]] std::string token_hash(std::string_view token);

/// The tokens of one service in the shared database. A token of one service does not work for a different service.
class TokenStore {
public:
    /// Takes the name of the service, for example "keep". A token starts with the name and "_".
    explicit TokenStore(std::string service);

    /// Makes a token and gives its text. This is the only time that the text is available.
    [[nodiscard]] Result<std::string> create(db::Connection& connection, std::string_view name, std::string_view role,
                                             s64 subject = 0) const;

    /// Finds a token and updates its last use. Gives ErrorCode::not_found for an unknown and for a revoked token.
    [[nodiscard]] Result<TokenInfo> find(db::Connection& connection, std::string_view token) const;

    /// Stops a token. The row stays, so that people see its name.
    [[nodiscard]] Result<void> revoke(db::Connection& connection, s64 id) const;

    /// Gives all the tokens of the service.
    [[nodiscard]] Result<std::vector<TokenInfo>> list(db::Connection& connection) const;

    /// Gives the start of each token, for example "keep_".
    [[nodiscard]] const std::string& prefix() const noexcept { return prefix_; }

private:
    std::string service_;
    std::string prefix_;
};

}  // namespace dc::server
