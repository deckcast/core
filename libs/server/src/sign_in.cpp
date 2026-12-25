// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/server/sign_in.hpp>

#include <string_view>
#include <utility>

namespace dc::server {

namespace {

/// Tells if a text starts with "Bearer ". The scheme can have upper-case and lower-case letters.
bool is_bearer(std::string_view text) {
    constexpr std::string_view scheme = "bearer ";
    if (text.size() < scheme.size()) {
        return false;
    }
    for (usize i = 0; i < scheme.size(); ++i) {
        const char c = text[i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != scheme[i]) {
            return false;
        }
    }
    return true;
}

}  // namespace

/// Takes a lease for each call.
UseConnection connections_of(db::ConnectionPool& pool) {
    return [&pool](const std::function<Result<void>(db::Connection&)>& use) -> Result<void> {
        auto lease = pool.acquire();
        if (!lease) {
            return lease.error();
        }
        return use(*lease.value());
    };
}

/// Moves both.
TokenSignIn::TokenSignIn(TokenStore tokens, UseConnection use) : tokens_(std::move(tokens)), use_(std::move(use)) {}

/// Leaves other schemes to other methods.
Result<std::optional<Caller>> TokenSignIn::sign_in(const HttpRequest& request) {
    std::string_view text = request.header("authorization");
    if (!is_bearer(text)) {
        return std::optional<Caller>();
    }
    text.remove_prefix(7);
    std::optional<Caller> caller;
    const auto used = use_([&](db::Connection& connection) -> Result<void> {
        auto token = tokens_.find(connection, text);
        if (!token) {
            return token.error();
        }
        TokenInfo& t = token.value();
        caller = Caller{t.id, std::move(t.name), std::move(t.role), t.subject};
        return {};
    });
    if (!used) {
        return used.error();
    }
    return caller;
}

}  // namespace dc::server
