// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/crypto.hpp>
#include <deckcast/db/portable_schema.hpp>
#include <deckcast/db/read_rows.hpp>
#include <deckcast/server/tokens.hpp>

#include <openssl/rand.h>

#include <array>
#include <chrono>
#include <utility>

namespace dc::server {

namespace {

using db::Statement;
using db::Value;

/// Version 1 (see db::PortableStep for the marks): the tokens of all the services.
constexpr std::string_view v1 = R"sql(
{TABLE} server_token (
    id {ID},
    service_name {TEXT}(60) NOT NULL,
    token_name {TEXT}(1000) NOT NULL,
    token_hash {TEXT}(64) NOT NULL,
    role_name {TEXT}(60) NOT NULL,
    subject_id BIGINT DEFAULT 0 NOT NULL,
    created_ms BIGINT NOT NULL,
    last_used_ms BIGINT DEFAULT 0 NOT NULL,
    revoked INTEGER DEFAULT 0 NOT NULL,
    UNIQUE (token_hash)
){END};
)sql";

/// The columns in the order of read_token().
constexpr std::string_view select_tokens =
    "SELECT id, token_name, role_name, subject_id, created_ms, last_used_ms, revoked FROM server_token ";

/// The last use changes at most once in this time, so that a busy program does not write for each request.
constexpr s64 last_use_step_ms = 60000;

/// Reads one row of select_tokens.
TokenInfo read_token(const Statement& s) {
    return TokenInfo{s.column_int(0), s.column_text(1), s.column_text(2),    s.column_int(3),
                     s.column_int(4), s.column_int(5),  s.column_int(6) != 0};
}

/// Gives the time in ms since 1970.
s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

/// Runs the steps of the module "server".
Result<void> install_server_schema(db::Connection& connection) {
    static const db::PortableSchema schema{{1, "Tokens", v1, ""}};
    const auto version = db::migrate(connection, "server", schema.steps(connection.backend()));
    if (!version) {
        return version.error();
    }
    return {};
}

/// A token has 256 random bits, so a hash with no salt and no delay is sufficient.
std::string token_hash(std::string_view token) {
    return to_hex(sha256(token));
}

/// Keeps the name and makes the prefix.
TokenStore::TokenStore(std::string service) : service_(std::move(service)), prefix_(service_ + "_") {}

/// Makes 32 random bytes and keeps the hash.
Result<std::string> TokenStore::create(db::Connection& connection, std::string_view name, std::string_view role,
                                       s64 subject) const {
    std::array<u8, 32> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) {
        return fail(ErrorCode::internal, "The random source of OpenSSL failed.");
    }
    std::string token = prefix_ + to_hex(bytes);
    const auto ran = connection.run(
        "INSERT INTO server_token (service_name, token_name, token_hash, role_name, subject_id, created_ms) "
        "VALUES (?, ?, ?, ?, ?, ?)",
        {service_, std::string(name), token_hash(token), std::string(role), subject, now_ms()});
    if (!ran) {
        return ran.error();
    }
    return token;
}

/// Searches for the hash. The search time tells nothing about the token, because the caller cannot select the hash.
Result<TokenInfo> TokenStore::find(db::Connection& connection, std::string_view token) const {
    constexpr const char* unknown = "The token is not known.";
    if (!token.starts_with(prefix_)) {
        return fail(ErrorCode::not_found, unknown);
    }
    auto found = db::read_row<TokenInfo>(connection, select_tokens, "WHERE token_hash = ? AND service_name = ?",
                                         {token_hash(token), service_}, read_token, unknown);
    if (!found) {
        return found;
    }
    TokenInfo& info = found.value();
    if (info.revoked) {
        return fail(ErrorCode::not_found, "The token was revoked.");
    }
    if (const s64 now = now_ms(); now - info.last_used_ms > last_use_step_ms) {
        // A failure does not stop the request, because the last use is only information for people.
        (void)connection.run("UPDATE server_token SET last_used_ms = ? WHERE id = ?", {now, info.id});
        info.last_used_ms = now;
    }
    return found;
}

/// Sets the mark.
Result<void> TokenStore::revoke(db::Connection& connection, s64 id) const {
    return db::run_one(connection, "UPDATE server_token SET revoked = 1 WHERE id = ? AND service_name = ?",
                       {id, service_}, "The token does not exist.");
}

/// Reads in the order of the IDs.
Result<std::vector<TokenInfo>> TokenStore::list(db::Connection& connection) const {
    return db::read_rows<TokenInfo>(connection, select_tokens, "WHERE service_name = ? ORDER BY id", {service_},
                                    read_token);
}

}  // namespace dc::server
